`timescale 1ns / 1ps
/* Read probe for a physical IIgs on a B1 board.
 *
 * The probe takes the bus through the B1 grant chain, reads up to 32
 * bytes at consecutive addresses, and gives the bus back. It exists to
 * prove /DMA arbitration and timing at the connector before any other
 * IIgs master is allowed. It never writes: R/W is high for every cycle it
 * owns, and it has no data-drive request at all.
 *
 * A slot master supplies 16 address bits. The IIgs adds the bank from its
 * own DMA bank register at $C037, so the bank is whatever the IIgs holds
 * there. Each sample records /M2SEL and M2B0 beside the data byte, which
 * shows whether the cycle went to the Mega II side.
 *
 * Sequence, one step per Apple cycle:
 *   request   late in PHI0 high. The B1 arbiter blocks the outgoing grant
 *             and asserts /DMA when PHI0 falls.
 *   park      as soon as the arbiter reports ownership, drive a read of
 *             PARK_ADDR, and hold it for one whole cycle.
 *   read      one address per cycle, changed when PHI0 falls and sampled
 *             at the wrapper's data snap, late in PHI0 high.
 *   park      one more read of PARK_ADDR.
 *   release   when PHI0 falls, release the address, R/W and /DMA together.
 * Grant loss, reset, a stopped clock or loss of permission ends the
 * transfer at once with every driver released. */
module apple_gs_dma_probe #(
    parameter logic [15:0] PARK_ADDR = 16'hFFFF,
    parameter int GRANT_TIMEOUT_CYCLES = 8
) (
    input  logic clk,
    input  logic rstn,
    // B1, confirmed IIgs, no fault, and armed by the ARM.
    input  logic allowed,
    input  globals::AppleBus_read ab_read,
    // One clock at the wrapper's data snap, on every cycle.
    input  logic data_tick,
    output globals::AppleBus_write ab_write,

    input  logic        go,
    input  logic [15:0] start_addr,
    input  logic [5:0]  count,       // 1 to 32
    output logic        busy,
    output logic        done,
    output logic [2:0]  error,
    output logic [5:0]  done_count,
    input  logic [4:0]  read_index,
    output logic [9:0]  read_sample  // {M2B0, /M2SEL, data}
);
    localparam logic [2:0] ERR_NONE = 3'd0, ERR_DENIED = 3'd1,
        ERR_NO_GRANT = 3'd2, ERR_ABORT = 3'd3, ERR_COUNT = 3'd4;
    typedef enum logic [2:0] {
        IDLE, REQUEST, PARK_IN, READ, PARK_OUT, RELEASE
    } state_t;
    state_t state_q;
    logic        dma_q, drive_q, parked_q, phi0_q;
    logic [15:0] addr_q;
    logic [5:0]  left_q;
    logic [3:0]  wait_q;
    (* ram_style = "distributed" *) logic [9:0] samples [0:31];

    assign read_sample = samples[read_index];
    assign busy = state_q != IDLE;

    always_comb begin
        ab_write = '0;
        ab_write.wr_rw = 1'b1;
        ab_write.wr_addr = addr_q;
        ab_write.wr_addr_rw_en = drive_q;
        ab_write.assert_dma = dma_q;
    end

    wire phi0_fell = phi0_q && !ab_read.phi0;

    always_ff @(posedge clk) begin
        phi0_q <= ab_read.phi0;
        if (!rstn) begin
            state_q <= IDLE;
            dma_q <= 1'b0;
            drive_q <= 1'b0;
            done <= 1'b0;
            error <= ERR_NONE;
            done_count <= '0;
        end else begin
            case (state_q)
                IDLE: begin
                    dma_q <= 1'b0;
                    drive_q <= 1'b0;
                    if (go) begin
                        done <= 1'b0;
                        done_count <= '0;
                        if (!allowed) begin
                            error <= ERR_DENIED;
                            done <= 1'b1;
                        end else if (count == 6'd0 || count > 6'd32) begin
                            error <= ERR_COUNT;
                            done <= 1'b1;
                        end else begin
                            error <= ERR_NONE;
                            addr_q <= PARK_ADDR;
                            left_q <= count;
                            wait_q <= 4'(GRANT_TIMEOUT_CYCLES);
                            state_q <= REQUEST;
                        end
                    end
                end
                REQUEST: begin
                    // Raise the request late in PHI0 high, so the grant
                    // is blocked only shortly before /DMA asserts.
                    if (data_tick) begin
                        dma_q <= 1'b1;
                        if (dma_q) begin
                            if (wait_q == 4'd0) begin
                                error <= ERR_NO_GRANT;
                                state_q <= RELEASE;
                            end else begin
                                wait_q <= wait_q - 4'd1;
                            end
                        end
                    end
                    if (dma_q && !ab_read.b1_dma_wait) begin
                        // The motherboard has let go of the address bus.
                        addr_q <= PARK_ADDR;
                        drive_q <= 1'b1;
                        parked_q <= 1'b0;
                        state_q <= PARK_IN;
                    end
                end
                PARK_IN: begin
                    // Hold the park read through one whole PHI0 high.
                    if (data_tick)
                        parked_q <= 1'b1;
                    if (phi0_fell && parked_q) begin
                        addr_q <= start_addr;
                        state_q <= READ;
                    end
                end
                READ: begin
                    // The wrapper loads ab_read.data on the edge that
                    // raises data_tick, so the byte is valid here.
                    if (data_tick)
                        samples[done_count[4:0]] <= {ab_read.m2b0, ab_read.m2sel, ab_read.data};
                    if (phi0_fell) begin
                        done_count <= done_count + 6'd1;
                        if (left_q == 6'd1) begin
                            addr_q <= PARK_ADDR;
                            parked_q <= 1'b0;
                            state_q <= PARK_OUT;
                        end else begin
                            left_q <= left_q - 6'd1;
                            addr_q <= addr_q + 16'd1;
                        end
                    end
                end
                PARK_OUT: begin
                    if (data_tick)
                        parked_q <= 1'b1;
                    // The address must hold past the end of PHI0 high.
                    if (phi0_fell && parked_q) begin
                        drive_q <= 1'b0;
                        dma_q <= 1'b0;
                        state_q <= RELEASE;
                    end
                end
                RELEASE: begin
                    // The B1 arbiter holds off a new request until it
                    // has seen /DMA high again, so no wait is needed here.
                    drive_q <= 1'b0;
                    dma_q <= 1'b0;
                    done <= 1'b1;
                    state_q <= IDLE;
                end
                default: state_q <= IDLE;
            endcase

            if (state_q != IDLE && state_q != RELEASE &&
                (!allowed || (dma_q && ab_read.b1_dma_abort))) begin
                drive_q <= 1'b0;
                dma_q <= 1'b0;
                error <= allowed ? ERR_ABORT : ERR_DENIED;
                state_q <= RELEASE;
            end
        end
    end
endmodule
