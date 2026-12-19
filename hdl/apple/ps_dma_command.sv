// ps_dma_command: PS-facing register interface that commands the
// apple_dma_engine. The PS programs mc_addr / ddr_addr / length+rw
// and triggers a transfer by writing the length+rw register; a
// status register reports completion.
//
// Register map (AxiSimple, byte addresses are awaddr<<2):
//   0x00  MC_ADDR     [23:0]  : PSRAM byte address
//   0x01  DDR_ADDR    [31:0]  : DDR byte address (8-byte aligned)
//   0x02  LENGTH_RW   [31]=rw, [9:0]=length (1..1023), other bits zero
//                              : writing this register kicks off a DMA
//                                with the currently-latched values
//   0x03  STATUS      [0]=complete, [1]=busy, [2]=aborted, [3]=invalid
//                         Results stay set until the next LENGTH_RW command.
//   0x04  CONTROL     [0]=abort current command. The engine drains any
//                         accepted AXI/PSRAM operation before ABORTED rises.
//
// rw=1 transfers DDR to PSRAM; rw=0 transfers PSRAM to DDR.

module ps_dma_command (
    input  logic                     clk,
    input  logic                     rstn,

    input  globals::AxiSimple_common as_common,
    AxiSimple_if.client              as_client,

    // Client interface to apple_dma_engine
    output logic [23:0]              dma_req_mc_addr,
    output logic [31:0]              dma_req_ddr_addr,
    output logic [9:0]               dma_req_length,
    output logic                     dma_req_rw,
    output logic                     dma_req_valid,
    output logic                     dma_req_abort,
    input  logic                     dma_req_ready,
    input  logic                     dma_req_done,
    input  logic                     dma_req_abort_done
);

    localparam logic [7:0] REG_MC_ADDR   = 8'h00;
    localparam logic [7:0] REG_DDR_ADDR  = 8'h01;
    localparam logic [7:0] REG_LENGTH_RW = 8'h02;
    localparam logic [7:0] REG_STATUS    = 8'h03;
    localparam logic [7:0] REG_CONTROL   = 8'h04;

    logic [31:0] mc_addr_q;
    logic [31:0] ddr_addr_q;
    logic [9:0]  length_q;
    logic        rw_q;
    logic        req_valid_q;
    logic        req_abort_q;
    logic        ps_cmd_busy_q;
    logic        ps_cmd_complete_q;
    logic        ps_cmd_aborted_q;
    logic        ps_cmd_error_q;

    wire [31:0] length_rw_word  = {rw_q, 21'h0, length_q};

    wire [31:0] mc_addr_next    = globals::apply_wstrb(mc_addr_q,   as_common.wdata, as_common.wstrb);
    wire [31:0] ddr_addr_next   = globals::apply_wstrb(ddr_addr_q,     as_common.wdata, as_common.wstrb);
    wire [31:0] length_rw_next  = globals::apply_wstrb(length_rw_word, as_common.wdata, as_common.wstrb);

    // Aligned DDR beats round up at the end. Only the last KiB of
    // either address space can wrap for a legal length.
    wire [9:0] last_offset = length_rw_next[9:0] - 10'd1;
    wire command_ok = !(|length_rw_next[30:10]) && (|length_rw_next[9:0]) &&
                      !(|mc_addr_q[31:24]) && !(|ddr_addr_q[2:0]) &&
                      !((&mc_addr_q[23:10]) && last_offset > ~mc_addr_q[9:0]) &&
                      !((&ddr_addr_q[31:10]) && last_offset > ~ddr_addr_q[9:0]);

    wire abort_write = as_client.awvalid && as_common.awaddr == REG_CONTROL &&
                       as_common.wstrb[0] && as_common.wdata[0] && ps_cmd_busy_q;

    assign dma_req_mc_addr  = mc_addr_q[23:0];
    assign dma_req_ddr_addr = ddr_addr_q;
    assign dma_req_length   = length_q;
    assign dma_req_rw       = rw_q;
    assign dma_req_valid    = req_valid_q;
    assign dma_req_abort    = req_abort_q;

    // Registered rdata mux. axidouble samples rdata one cycle after araddr
    // is presented, so the read path needs a matching one-cycle latency
    // (same pattern as apple_top's debug-register mux).
    logic [31:0] as_client_rdata_q;
    always_ff @(posedge clk) begin
        case (as_common.araddr)
            REG_MC_ADDR:   as_client_rdata_q <= mc_addr_q;
            REG_DDR_ADDR:  as_client_rdata_q <= ddr_addr_q;
            REG_LENGTH_RW: as_client_rdata_q <= length_rw_word;
            REG_STATUS:    as_client_rdata_q <= {
                28'h0, ps_cmd_error_q, ps_cmd_aborted_q, ps_cmd_busy_q, ps_cmd_complete_q
            };
            default:       as_client_rdata_q <= 32'h0000_0000;
        endcase
    end
    assign as_client.rdata = as_client_rdata_q;

    always_ff @(posedge clk) begin
        if (!rstn) begin
            mc_addr_q         <= '0;
            ddr_addr_q        <= '0;
            length_q          <= '0;
            rw_q              <= 1'b0;
            req_valid_q       <= 1'b0;
            req_abort_q       <= 1'b0;
            ps_cmd_busy_q     <= 1'b0;
            ps_cmd_complete_q <= 1'b0;
            ps_cmd_aborted_q  <= 1'b0;
            ps_cmd_error_q    <= 1'b0;
        end else begin
            if (req_valid_q && dma_req_ready)
                req_valid_q <= 1'b0;

            // The shared read address changes during idle cycles and reads
            // to other clients. It cannot acknowledge this owner's result.
            // Retain completion until LENGTH_RW starts the next command so
            // delayed firmware polls cannot miss a finished transfer.
            if (dma_req_done && !abort_write) begin
                ps_cmd_busy_q     <= 1'b0;
                ps_cmd_complete_q <= 1'b1;
            end
            if (dma_req_abort_done) begin
                req_abort_q      <= 1'b0;
                ps_cmd_busy_q    <= 1'b0;
                ps_cmd_aborted_q <= 1'b1;
            end

            if (as_client.awvalid) begin
                case (as_common.awaddr)
                    REG_MC_ADDR:  if (!ps_cmd_busy_q) mc_addr_q  <= mc_addr_next;
                    REG_DDR_ADDR: if (!ps_cmd_busy_q) ddr_addr_q <= ddr_addr_next;
                    REG_LENGTH_RW: if (!ps_cmd_busy_q && |as_common.wstrb) begin
                        length_q          <= length_rw_next[9:0];
                        rw_q              <= length_rw_next[31];
                        req_valid_q       <= command_ok;
                        ps_cmd_error_q    <= !command_ok;
                        req_abort_q       <= 1'b0;
                        ps_cmd_busy_q     <= command_ok;
                        ps_cmd_complete_q <= 1'b0;
                        ps_cmd_aborted_q  <= 1'b0;
                    end
                    REG_CONTROL: begin
                        if (abort_write && !dma_req_abort_done) begin
                            req_valid_q <= 1'b0;
                            req_abort_q <= 1'b1;
                        end
                    end
                    default: ;
                endcase
            end
        end
    end

endmodule
