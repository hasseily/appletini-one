`timescale 1ns / 1ps

// SmartPort slot card with an a2retronet-style data port. The slot ROM
// transfers bytes through DATA unless a IIe shortcut or a B1 IIgs
// block transfer succeeds.
//
// Apple-visible surface:
//   $Cn00-$CnFF : slot ROM (smartport_a2retronet_style_c700.mem)
//   $C800-$CFEF : expansion ROM (.._c800.mem), served only while
//                 soft_switch_manager says we own the C8 window
//   $CFF0 DATA  : read = OUT FIFO head (side-effect-free), write = push
//                 command FIFO
//   $CFF2 DPOP  : write-only, value ignored: advance (pop) the OUT FIFO.
//                 Reads must be side-effect-free because a DMA bus master
//                 (TransWarp) parks the address bus on the last real
//                 access between its shadowed-execution cycles -- every
//                 parked cycle replays the last read, and a pop-on-read
//                 port would drain at bus rate. Writes never replay
//                 (parked R/W reads back as 1), so consumption is an
//                 explicit write.
//   $CFF1 CTRL  : read  = {ready,direct,fast,gs,pio[1:0],2'b0} -- bit7 marks a response;
//                         bit6 means a vTW read block already landed in
//                         shadow memory and has no FIFO payload to drain
//                         bit5 is set only on //e vTW reads, so the ROM may
//                         preflight a write without changing native flow
//                         bit4 offers IIgs block DMA for either CPU
//                 write = EXECUTE: firmware finished streaming the
//                         command (params, plus data for writes) into
//                         DATA; snapshot soft switches, raise the PS
//                         IRQ, clear ready
//   $CFF3..5    : GS block base low/high and command ($D1 to RAM, $D2
//                 from RAM). Extended lists supply the bank. $CFF5 reads
//                 $80 busy, $02 select next bank, $01 success, $00 retry.
//   $CFFF       : never served (standard expansion-ROM release)
//
// Protocol (see 6502_SMARTPORT.S): the firmware streams command bytes
// into DATA, writes CTRL, then polls CTRL bit7. The PS drains the IN
// FIFO, executes against the disk image, pushes retcode + payload into
// the OUT FIFO and sets READY. The firmware then reads each result byte
// from DATA and consumes it with a DPOP write (RDBLOCK is 512
// LDA DATA / STA DPOP pairs). Block writes stream their 512 bytes into
// DATA before the CTRL write. On a physical IIe, CTRL bits 3/2 offer
// native read/write banks at $CB80. Only a store to $CFF8 advances them.
//
// FIFO sizing: a write command = ~16 param bytes + 512 data, so 1K
// covers both directions with margin. Both rings use 256x32 BRAM. The
// Apple side still reads and writes bytes; the PS can move aligned words.
//
// PS AxiSimple map (word index):
//   0 STATUS  (RO): [10:0] in_count, [26:16] out_count,
//                   [28] exec_pending, [29] ready,
//                   [30] reserved, [31] command came from //e vTW
//   1 IN_HEAD (RO): [7:0] oldest unpopped IN byte, [8] valid
//   2 OUT_PUSH(WO): pushes wdata[7:0] into the OUT FIFO
//   3 CONTROL (WO): [0] pop one IN byte     [1] clear IN FIFO
//                   [2] clear OUT FIFO      [3] set READY
//                   [4] ack exec_pending     [5] set vTW direct-copy flag
//                   [6] pop four aligned IN bytes
//   4 SSS     (RO): soft-switch snapshot at EXECUTE; bit 21 is the vTW
//                   private wide-main video flag, bits 20:0 are the normal
//                   switch state
//   5 OUT_PUSH4(WO): push one aligned 32-bit response word, with its
//                    bytes consumed least-significant first
//   6 IN_HEAD4 (RO): oldest four aligned IN bytes, least-significant first
//   20h-28h: linear text overlay PS handoff registers; see
//            linear_text_overlay_card.sv
//
// When slot_assign == 0 the card is disabled: no decode fires, the
// AxiSimple mux returns zero, FIFOs hold their state.

module smartport_card (
    output wire [7:0]               boot_entry_opcode,
    input  logic                     clk,
    input  logic                     rstn,
    input  globals::AppleBus_read    ab_read,
    input  logic                     apple_bus_visible,
    input  logic                     apple_write_visible,
    input  logic                     overlay_bus_visible,
    input  globals::SoftSwitchState  sss,
    input  logic [2:0]               slot_assign,
    input  logic [7:0]               board_model,
    input  globals::AxiSimple_common as_common,
    AxiSimple_if.client              as_client,
    output globals::AppleBus_write   ab_write,
    output logic                     smartport_irq,
    input  logic                     overlay_capture_drop,
    input  logic                     overlay_canvas_shr_active,
    output logic                     overlay_devsel_enabled,
    input  logic                     overlay_replies_drained,
    output logic                     overlay_show_accept,
    output logic [18:0]              overlay_show_number,
    output logic                     overlay_capture_armed,
    output logic                     overlay_capture_bank_aux,
    output logic [15:0]              overlay_capture_base,
    output logic [15:0]              overlay_capture_limit,

    input  logic                     native_enable = 1'b0,
    input  logic                     dma_available = 1'b0,
    output logic                     dma_start,
    output logic                     dma_poll,
    output logic                     dma_to_ram,
    output logic [23:0]              dma_base,
    output logic [7:0]               dma_payload,
    input  logic                     dma_busy = 1'b0,
    input  logic                     dma_next_bank = 1'b0,
    input  logic                     dma_finished = 1'b0,
    input  logic                     dma_success = 1'b0,
    input  logic                     dma_step = 1'b0,
    input  logic [7:0]               dma_ram_byte = 8'd0,

    /* vTW short-circuit port. The accelerator classifies its own core's
     * slot-7 accesses (using its private soft-switch state) and drives
     * this port to reach the card's ROM/FIFO logic at core speed.
     * The master checks slot 7 and C8 ownership before each request.
     * Targets are 0=slot ROM, 1=C8 ROM or GS registers, 2=DATA, 3=CTRL,
     * 4=DPOP. The IIgs uses the physical soft switches and block protocol.
     * The //e supplies its private MMU snapshot for direct copies. */
    input  logic                     vtw_gs = 1'b0,
    output logic                     gs_private_poll,
    input  logic                     vtw_valid,
    input  logic [2:0]               vtw_target,
    input  logic [10:0]              vtw_addr,
    input  logic                     vtw_rw,       // 1 = read, 0 = write
    input  logic [7:0]               vtw_wdata,
    input  logic [22:0]              vtw_sss_snapshot,
    output logic                     vtw_ready,     // combinational accept
    output logic                     vtw_resp_valid,// 1-clk read-data pulse
    output logic [7:0]               vtw_resp_rdata
);

    import globals::*;

    localparam logic [2:0] VTW_TGT_SLOT_ROM = 3'd0;
    localparam logic [2:0] VTW_TGT_C8_ROM   = 3'd1;
    localparam logic [2:0] VTW_TGT_DATA     = 3'd2;
    localparam logic [2:0] VTW_TGT_CTRL     = 3'd3;
    localparam logic [2:0] VTW_TGT_DPOP     = 3'd4;
    localparam logic [7:0] SP_REG_OVERLAY_FIRST = 8'h20;
    localparam logic [7:0] SP_REG_OVERLAY_LAST  = 8'h28;

    // ---- ROMs ----
    logic [7:0] slot_rom [0:255];
    logic [7:0] c8_rom   [0:2047];
    assign boot_entry_opcode = slot_rom[0];

    // $CnB8 follows the eight-byte LINTXT descriptor. Both CPU paths
    // sample the same board revision without running slot code.
    function automatic logic [7:0] slot_byte(input logic [7:0] offset);
        slot_byte = (offset == 8'hB8) ? board_model : slot_rom[offset];
    endfunction

    initial begin
        $readmemh("smartport_a2retronet_style_c700.mem", slot_rom);
        $readmemh("smartport_a2retronet_style_c800.mem", c8_rom);
    end

    // ---- FIFOs (BRAM rings) ----
    localparam int FIFO_AW = 10;                    // 1024 bytes each
    (* ram_style = "block" *)
    logic [31:0] in_fifo  [0:(1<<(FIFO_AW-2))-1];
    (* ram_style = "block" *)
    logic [31:0] out_fifo [0:(1<<(FIFO_AW-2))-1];
    logic [FIFO_AW-1:0] in_wr_q, in_rd_q, out_wr_q, out_rd_q;
    logic [FIFO_AW:0]   in_count_q, out_count_q;
    wire in_full   = in_count_q[FIFO_AW];
    wire out_full  = out_count_q[FIFO_AW];
    wire in_empty  = (in_count_q == '0);
    wire out_empty = (out_count_q == '0);

    // Registered BRAM head read. Byte and packed PS views share this word.
    logic [31:0] in_word_q;
    wire [7:0] in_head = in_word_q[8*in_rd_q[1:0] +: 8];

    logic ready_q;          // CTRL bit7: PS posted a response
    logic direct_q;         // CTRL bit6: vTW shadow already has read payload
    logic exec_pending_q;   // EXECUTE seen, PS has not acked
    logic exec_vtw_q;       // //e direct-copy command
    /* Diagnostic: DPOP writes that found the OUT FIFO empty. Any
     * nonzero here means the firmware consumed more bytes than the PS
     * pushed for some command -- silent zero-fill of block tails,
     * invisible everywhere else. */
    logic [15:0] dry_pop_count_q;
    logic [7:0] ctrl_val_q; // value the firmware wrote to CTRL
                            // ($01 = ProDOS, $02 = SmartPort family)

    // ---- Soft-switch snapshot ----
    logic [22:0] sss_snapshot_q;
    wire [22:0] sss_snapshot_d = {
        1'b0,
        sss.sw_ramworks_bank,
        sss.sw_lcram_write,
        sss.sw_lcram_read,
        sss.sw_lcram_bank2,
        sss.sw_dhires,
        sss.sw_80col,
        sss.sw_altcharset,
        sss.sw_hires,
        sss.sw_page2,
        sss.sw_mixed,
        sss.sw_text,
        sss.sw_altzp,
        sss.sw_ramwrt,
        sss.sw_ramrd,
        sss.sw_80store
    };

    // ---- Apple-bus decode ----
    wire configured = (slot_assign != 3'd0);
    /* The shared input also carries text-overlay DEVSEL cycles. Keep the main
     * SmartPort decoder behind its own visibility bit so an overlay-only
     * access cannot read or change SmartPort state. */
    wire apple_bus_enabled = configured && apple_bus_visible && ab_read.res &&
                             ((slot_assign != 3'h3) || sss.sw_slotc3rom);

    logic [7:0] axi_read_addr_q;
    logic [31:0] overlay_ps_rdata;
    logic overlay_io_read_valid;
    logic [7:0] overlay_io_read_data;
    wire overlay_ps_write_addr =
        (as_common.awaddr >= SP_REG_OVERLAY_FIRST) &&
        (as_common.awaddr <= SP_REG_OVERLAY_LAST);
    wire overlay_ps_read_addr =
        (axi_read_addr_q >= SP_REG_OVERLAY_FIRST) &&
        (axi_read_addr_q <= SP_REG_OVERLAY_LAST);

    linear_text_overlay_card linear_text_overlay_card_i (
        .clk(clk),
        .rstn(rstn),
        .ab_read(ab_read),
        .sss(sss),
        .slot_assign(slot_assign),
        .capture_drop_sticky(overlay_capture_drop),
        .canvas_shr_active(overlay_canvas_shr_active),
        .ps_wr_en(as_client.awvalid && overlay_ps_write_addr &&
                  (|as_common.wstrb)),
        .ps_addr(as_common.awaddr),
        .ps_wdata(as_common.wdata),
        .ps_read_addr(axi_read_addr_q),
        .ps_rdata(overlay_ps_rdata),
        .io_read_valid(overlay_io_read_valid),
        .io_read_data(overlay_io_read_data),
        .devsel_enabled(overlay_devsel_enabled),
        .replies_drained(overlay_replies_drained),
        .show_accept(overlay_show_accept),
        .show_number(overlay_show_number),
        .capture_armed(overlay_capture_armed),
        .capture_bank_aux(overlay_capture_bank_aux),
        .capture_base(overlay_capture_base),
        .capture_limit(overlay_capture_limit)
    );

    /* Read serving keys on a one-clock-delayed serve_en: the ROM lookups
     * below are registered and track ab_read.addr, so their data is valid
     * one clock after the address sample; the delayed strobe consumes it
     * coherently and still registers wr_data before the TAP_DATA_EMIT
     * drive window. */
    logic sp_serve_en_q;
    always_ff @(posedge clk) begin
        sp_serve_en_q <= ab_read.serve_en;
    end

    wire slot_rom_hit = apple_bus_enabled && sss.slot_access &&
                        (ab_read.addr[15:12] == 4'hC) &&
                        (ab_read.addr[11] == 1'b0) &&
                        (ab_read.addr[10:8] == slot_assign);

    // C8 window, gated on ownership (soft_switch_manager latches the
    // owner on the $CnXX instruction fetch; $CFFF never served).
    // INTCXROM=1 hands all of $C100-$CFFF to motherboard internal ROM
    // regardless of a latched claim (the enhanced //e monitor's
    // disassembler executes internal $CBxx this way); driving then
    // contends with the motherboard.
    wire c8_owner = apple_bus_enabled &&
                    !sss.sw_intcxrom &&
                    sss.io_select[slot_assign] &&
                    (ab_read.addr[15:12] == 4'hC) &&
                    (ab_read.addr[11] == 1'b1) &&
                    (ab_read.addr[10:0] != 11'h7FF);

    wire data_reg_hit = c8_owner && (ab_read.addr[10:0] == 11'h7F0);
    wire ctrl_reg_hit = c8_owner && (ab_read.addr[10:0] == 11'h7F1);
    wire pop_reg_hit  = c8_owner && (ab_read.addr[10:0] == 11'h7F2);
    wire c8_rom_hit   = c8_owner && !data_reg_hit && !ctrl_reg_hit &&
                        !pop_reg_hit;

    // The decode is registered: sp_serve_en_q is one clock after the
    // address sample, and data_en is later still. The card enable stays
    // live, so a policy change stops the strobes in the same clock.
    logic slot_rom_hit_q, c8_rom_hit_q;
    logic data_reg_hit_q, ctrl_reg_hit_q, pop_reg_hit_q;
    always_ff @(posedge clk) begin
        slot_rom_hit_q <= slot_rom_hit;
        c8_rom_hit_q   <= c8_rom_hit;
        data_reg_hit_q <= data_reg_hit;
        ctrl_reg_hit_q <= ctrl_reg_hit;
        pop_reg_hit_q  <= pop_reg_hit;
    end
    wire sp_rd = sp_serve_en_q && ab_read.rw && apple_bus_enabled;
    // data_en never coincides with addr_en. Use the saved owner here so
    // the live address mux doesn't drive the PIO write enables. Check the
    // slot and reset live, including when only the text overlay is visible.
    wire sp_wr = ab_read.data_en && !ab_read.rw && configured &&
                 apple_write_visible && ab_read.res &&
                 ((slot_assign != 3'h3) || sss.sw_slotc3rom);
`ifndef SYNTHESIS
    always @(posedge clk) begin
        if (rstn && ab_read.res && ab_read.data_en)
            assert (apple_write_visible === apple_bus_visible)
                else $fatal(1, "SmartPort owner changed during the data phase");
    end
`endif
    wire ab_rom_read   = sp_rd && slot_rom_hit_q;
    wire ab_c8_read    = sp_rd && c8_rom_hit_q;
    wire ab_data_read  = sp_rd && data_reg_hit_q;
    wire ab_ctrl_read  = sp_rd && ctrl_reg_hit_q;
    wire ab_data_write = sp_wr && data_reg_hit_q;
    wire ab_ctrl_write = sp_wr && ctrl_reg_hit_q;
    wire ab_pop_write  = sp_wr && pop_reg_hit_q;

    // ---- vTW short-circuit serve ----
    // One-cycle accept; a two-cycle read serve (registered ROM/FIFO). The
    // write effects below reuse the same FIFO/exec logic as the bus path.
    logic       vtw_busy_q;
    logic [2:0] vtw_tgt_q;
    logic [7:0] vtw_rom_data_q;
    logic [7:0] vtw_data_snap_q;
    logic [7:0] vtw_ctrl_snap_q;
    assign vtw_ready = !vtw_busy_q;
    wire vtw_fire = vtw_valid && vtw_ready;

    // Write-side events: only fire on the one-cycle accept, and only for
    // writes (a DPOP/DATA read must stay side-effect-free -- the parked
    // bus argument holds equally for the accelerator).
    wire vtw_data_write = vtw_fire && !vtw_rw && (vtw_target == VTW_TGT_DATA);
    wire private_ctrl_write = vtw_fire && !vtw_rw && (vtw_target == VTW_TGT_CTRL);
    wire vtw_ctrl_write = private_ctrl_write && !vtw_gs;
    wire vtw_pop_write  = vtw_fire && !vtw_rw && (vtw_target == VTW_TGT_DPOP);

    // Unified access events (bus OR accelerator) driving card state.
    wire        data_write_ev   = ab_data_write || vtw_data_write;
    wire [7:0]  data_write_byte = ab_data_write ? ab_read.data : vtw_wdata;
    wire        ctrl_write_ev   = ab_ctrl_write || private_ctrl_write;
    wire [7:0]  ctrl_write_byte = ab_ctrl_write ? ab_read.data : vtw_wdata;
    wire        pop_write_ev    = ab_pop_write  || vtw_pop_write;

    // Check the command prefix before the PS drains it. Both GS paths
    // share a single setup sequence and a single FIFO commit point.
    logic [1:0] dma_setup_q;
    logic dma_read_frame_q, dma_cap_q, dma_offer_q;
    logic [7:0] dma_status_q;
    logic dma_lo_q, dma_hi_q, dma_cmd_q;
    wire gs_c8 = vtw_gs && vtw_target == VTW_TGT_C8_ROM;
    wire gs_dma_cmd = gs_c8 && vtw_addr == 11'h7F5;
    wire gs_pio_port = gs_c8 && vtw_addr == 11'h7F8;
    wire gs_c8_write = vtw_fire && !vtw_rw && gs_c8;
    wire dma_lo_write = (sp_wr && dma_lo_q) || (gs_c8_write && vtw_addr == 11'h7F3);
    wire dma_hi_write = (sp_wr && dma_hi_q) || (gs_c8_write && vtw_addr == 11'h7F4);
    wire dma_cmd_write = (sp_wr && dma_cmd_q) || (vtw_fire && !vtw_rw && gs_dma_cmd);
    wire [7:0] dma_setup_byte = gs_c8_write ? vtw_wdata : ab_read.data;
    wire [7:0] dma_status_byte = dma_next_bank ? 8'h02 : dma_status_q;
    // Register the private poll to keep slot ownership and GS request
    // decode off the DMA state path. It reaches DMA before the CPU reply.
    always_ff @(posedge clk)
        gs_private_poll <= rstn && ab_read.res && vtw_fire && vtw_rw && gs_dma_cmd;

    // Retain the extended address before the ARM drains the list. Never
    // infer a bank from an old transfer or from the ProDOS block number.
    logic [23:0] dma_list_q;
    logic dma_count_ok_q, dma_ext_read_q;
    always_ff @(posedge clk) begin
        if (data_write_ev) case (in_count_q)
            1: dma_count_ok_q <= data_write_byte == 3;
            3: dma_list_q[7:0] <= data_write_byte;
            4: dma_list_q[15:8] <= data_write_byte;
            5: dma_list_q[23:16] <= data_write_byte;
            default: ;
        endcase
    end
    wire dma_header = in_count_q == 6 || in_count_q == 10;
    wire dma_extended = in_count_q == 11 && dma_count_ok_q;
    wire dma_ext_write = dma_extended && in_head == 8'h42;
    wire dma_read_ok = dma_read_frame_q && ready_q && !direct_q &&
                       in_empty && out_count_q == 512;
    wire dma_write_ok = ((dma_header && in_head == 2) || dma_ext_write) && out_empty;
    wire dma_use_bank = dma_read_ok ? dma_ext_read_q : dma_ext_write;
    assign dma_poll = sp_rd && dma_cmd_q;
    always_ff @(posedge clk) begin
        dma_lo_q <= c8_owner && ab_read.addr == 16'hCFF3;
        dma_hi_q <= c8_owner && ab_read.addr == 16'hCFF4;
        dma_cmd_q <= c8_owner && ab_read.addr == 16'hCFF5;
        dma_cap_q <= dma_available && !sss.sw_ramrd && !sss.sw_ramwrt &&
                     !(sss.sw_80store && sss.sw_page2);
        dma_offer_q <= dma_cap_q && !exec_pending_q && (dma_read_ok || dma_write_ok);
        dma_start <= 0;
        if (!rstn || !ab_read.res) begin
            dma_setup_q <= 0;
            dma_status_q <= 0;
            dma_read_frame_q <= 0;
            dma_ext_read_q <= 0;
            dma_to_ram <= 0;
        end else begin
            if (ctrl_write_ev) begin
                dma_ext_read_q <= dma_extended && in_head == 8'h41;
                dma_read_frame_q <= !vtw_ctrl_write &&
                    ((in_head == 1 && in_count_q == 6 && ctrl_write_byte == 1) ||
                     (in_head == 1 && in_count_q == 10 && ctrl_write_byte == 2) ||
                     (dma_extended && in_head == 8'h41 && ctrl_write_byte == 2));
            end
            if (dma_finished) begin
                dma_status_q <= {7'd0, dma_success};
            end else if (!dma_busy && !dma_start) begin
                if (ctrl_write_ev || data_write_ev || pop_write_ev) begin
                    dma_status_q <= 0;
                    dma_setup_q <= 0;
                end else if (!dma_cap_q) begin
                    dma_setup_q <= 0;
                    if (dma_lo_write || dma_cmd_write)
                        dma_status_q <= 0;
                end else if (dma_lo_write) begin
                    dma_base[7:0] <= dma_setup_byte;
                    dma_setup_q <= 1;
                    dma_status_q <= 0;
                end else if (dma_hi_write && dma_setup_q == 1) begin
                    dma_base[15:8] <= dma_setup_byte;
                    dma_setup_q <= 2;
                end else if (dma_cmd_write) begin
                    dma_setup_q <= 0;
                    dma_status_q <= 0;
                    if (dma_setup_q == 2 && !exec_pending_q &&
                        (!dma_use_bank || dma_base[15:0] == dma_list_q[15:0]) &&
                        ((dma_setup_byte == 8'hD1 && dma_read_ok) ||
                         (dma_setup_byte == 8'hD2 && dma_write_ok))) begin
                        dma_start <= 1;
                        dma_base[23:16] <= dma_use_bank ? dma_list_q[23:16] : 8'd0;
                        dma_to_ram <= dma_setup_byte == 8'hD1;
                        dma_status_q <= 8'h80;
                    end
                end
            end
        end
    end

    // Synchronous ROM reads: the lookups track ab_read.addr (registered
    // at the serve sample), so ROM data is valid one clock later --
    // exactly when sp_serve_en_q consumes it.
    logic [7:0] slot_rom_data_q;
    logic [7:0] c8_rom_data_q;
    always_ff @(posedge clk) begin
        slot_rom_data_q <= slot_byte(ab_read.addr[7:0]);
        c8_rom_data_q   <= c8_rom[ab_read.addr[10:0]];
    end

    // ---- AxiSimple decode ----
    localparam logic [7:0] SP_REG_STATUS   = 8'd0;
    localparam logic [7:0] SP_REG_IN_HEAD  = 8'd1;
    localparam logic [7:0] SP_REG_OUT_PUSH = 8'd2;
    localparam logic [7:0] SP_REG_CONTROL  = 8'd3;
    localparam logic [7:0] SP_REG_SSS      = 8'd4;
    localparam logic [7:0] SP_REG_OUT_PUSH4 = 8'd5;
    localparam logic [7:0] SP_REG_IN_HEAD4 = 8'd6;

    wire axi_out_push = as_client.awvalid &&
                        (as_common.awaddr == SP_REG_OUT_PUSH) &&
                        as_common.wstrb[0];
    wire axi_out_push4 = as_client.awvalid &&
                         (as_common.awaddr == SP_REG_OUT_PUSH4) &&
                         (&as_common.wstrb);
    wire axi_ctrl_wr  = as_client.awvalid &&
                        (as_common.awaddr == SP_REG_CONTROL) &&
                        as_common.wstrb[0];
    wire axi_pop_in    = axi_ctrl_wr && as_common.wdata[0];
    wire axi_pop_in4   = axi_ctrl_wr && as_common.wdata[6];
    wire axi_clear_in  = axi_ctrl_wr && as_common.wdata[1];
    wire axi_clear_out = axi_ctrl_wr && as_common.wdata[2];
    wire axi_set_ready = axi_ctrl_wr && as_common.wdata[3];
    wire axi_ack_exec  = axi_ctrl_wr && as_common.wdata[4];
    wire axi_set_direct = axi_ctrl_wr && as_common.wdata[5];
    wire axi_pop_in4_accept = axi_pop_in4 &&
                              (in_count_q >= 11'd4) &&
                              (in_rd_q[1:0] == 2'b00);
    wire axi_pop_in_accept = axi_pop_in && !in_empty;
    wire [2:0] in_pop_count = axi_pop_in4_accept ? 3'd4 :
                              axi_pop_in_accept  ? 3'd1 : 3'd0;
    wire out_space4 = (out_count_q <= ((1 << FIFO_AW) - 4));
    /* OUT_PUSH4 is a single BRAM write. The response builder starts from
     * byte zero after CLR_OUT and emits all full words before its scalar
     * tail, so every packed write is aligned by contract. */
    wire axi_out_push4_accept = axi_out_push4 && out_space4 &&
                                (out_wr_q[1:0] == 2'b00);
    wire axi_out_push_accept = axi_out_push && !out_full;
    wire [2:0] out_push_count = axi_out_push4_accept ? 3'd4 :
                                axi_out_push_accept  ? 3'd1 : 3'd0;

    logic pio_port_q, pio_window_q, pio_allowed_q;
    logic pio_active, pio_ok, pio_store, pio_read_done, pio_write_done;
    logic [1:0] pio_offer;
    wire [7:0] bus_ctrl_byte = {ready_q, direct_q, 1'b0, dma_offer_q, pio_offer, 2'b0};
    logic [7:0] pio_code, pio_byte;
    logic [9:0] pio_ptr;
    always_ff @(posedge clk) begin
        pio_allowed_q <= native_enable && apple_bus_enabled && !dma_available &&
                         !sss.sw_ramrd && !sss.sw_ramwrt &&
                         !(sss.sw_80store && sss.sw_page2);
        pio_port_q <= c8_owner && ab_read.addr == 16'hCFF8;
        pio_window_q <= pio_active && ab_read.addr >= 16'hCB80 &&
                        ab_read.addr < 16'hCF00;
    end
    smartport_native_pio pio (
        .clk(clk), .reset(!rstn || !ab_read.res),
        .allowed(pio_allowed_q), .ab(ab_read), .step(sp_wr && pio_port_q),
        .data_wr(ab_data_write), .execute(ab_ctrl_write),
        .cancel(vtw_fire || dma_start || dma_busy),
        .in_count(in_count_q), .in_wr(in_wr_q), .in_head(in_head),
        .out_count(out_count_q), .out_wr(out_wr_q), .pending(exec_pending_q),
        .push(axi_out_push_accept), .packed_push(axi_out_push4_accept),
        .payload(as_common.wdata[7:0]), .ready(axi_set_ready),
        .clear_out(axi_clear_out), .clear_in(axi_clear_in),
        .pop(pop_write_ev), .drain(in_pop_count != 0),
        .active(pio_active), .success(pio_ok),
        .offer(pio_offer), .code(pio_code), .store(pio_store),
        .byte_out(pio_byte), .ptr(pio_ptr),
        .read_done(pio_read_done), .write_done(pio_write_done)
    );

    // Walk the BRAM with a private pointer. Commit all 512 bytes only
    // after the final park. On abort the ROM can replay the whole block.
    logic [FIFO_AW-1:0] dma_ptr_q;
    always_ff @(posedge clk) begin
        if (dma_start)
            dma_ptr_q <= dma_to_ram ? out_rd_q : in_wr_q;
        else if (dma_step)
            dma_ptr_q <= dma_ptr_q + 1'b1;
    end
    wire dma_store = dma_step && !dma_to_ram;
    wire [FIFO_AW-1:0] in_addr = dma_store ? dma_ptr_q : pio_store ? pio_ptr : in_wr_q;
    wire [FIFO_AW-1:0] out_addr = dma_busy && dma_to_ram ? dma_ptr_q : out_rd_q;
    logic [3:0]  out_mem_we;
    logic [31:0] out_mem_wdata;
    logic [3:0]  in_mem_we;
    logic [31:0] in_mem_wdata;
    always_comb begin
        out_mem_we    = 4'b0000;
        out_mem_wdata = 32'd0;
        if (axi_out_push4_accept) begin
            out_mem_we    = 4'b1111;
            out_mem_wdata = as_common.wdata;
        end else if (axi_out_push_accept) begin
            out_mem_we[out_wr_q[1:0]] = 1'b1;
            out_mem_wdata[8*out_wr_q[1:0] +: 8] = as_common.wdata[7:0];
        end

        in_mem_we    = 4'b0000;
        // Only the selected byte lane writes. Keep the lane and full checks
        // in its enable instead of adding them to the BRAM data path.
        in_mem_wdata = {4{dma_store ? dma_ram_byte : pio_store ? pio_byte : data_write_byte}};
        if (dma_store || pio_store || (data_write_ev && !in_full)) begin
            in_mem_we[in_addr[1:0]] = 1'b1;
        end
    end

    /* Read from the registered pointer. A pop updates the pointer first, then
     * the BRAM word one clock later. Native and vTW protocols both leave more
     * than one fabric clock before the next DATA access. This keeps the long
     * slot/pop decode off the BRAM address pins. */
    logic [31:0] out_word_q;
    wire [7:0] out_head = out_word_q[8*out_rd_q[1:0] +: 8];
    assign dma_payload = out_word_q[8*dma_ptr_q[1:0] +: 8];
    always_ff @(posedge clk) begin
        for (int lane = 0; lane < 4; lane++) begin
            if (in_mem_we[lane]) begin
                in_fifo[in_addr[FIFO_AW-1:2]][8*lane +: 8] <=
                    in_mem_wdata[8*lane +: 8];
            end
        end
        in_word_q <= in_fifo[in_rd_q[FIFO_AW-1:2]];
        for (int lane = 0; lane < 4; lane++) begin
            if (out_mem_we[lane]) begin
                out_fifo[out_wr_q[FIFO_AW-1:2]][8*lane +: 8] <=
                    out_mem_wdata[8*lane +: 8];
            end
        end
        out_word_q <= out_fifo[out_addr[FIFO_AW-1:2]];
    end

    // ---- Bus write-side (serve) ----
    globals::AppleBus_write ab_write_d;
    globals::AppleBus_write ab_write_q;
    logic overlay_reply_hold_q;
    /* apple_top holds visibility constant from addr_en through data_en. A
     * new owner therefore starts only at a cycle boundary, where the state
     * block below clears any reply before the physical emit window. Keep the
     * registered response direct so ownership policy is not part of every
     * downstream bus-data path. */
    assign ab_write = ab_write_q;

    always_comb begin
        ab_write_d               = ab_write_q;
        ab_write_d.assert_inh    = 1'b0;
        ab_write_d.assert_res    = 1'b0;
        ab_write_d.assert_irq    = 1'b0;
        ab_write_d.assert_rdy    = 1'b0;
        ab_write_d.assert_nmi    = 1'b0;
        ab_write_d.assert_dma    = 1'b0;
        ab_write_d.wr_addr       = 16'h0000;
        ab_write_d.wr_rw         = 1'b0;
        ab_write_d.wr_addr_rw_en = 1'b0;

        if (sp_serve_en_q) begin
            if (ab_rom_read) begin
                ab_write_d.wr_data    = slot_rom_data_q;
                ab_write_d.wr_data_en = 1'b1;
            end
            else if (ab_c8_read) begin
                ab_write_d.wr_data    = dma_cmd_q ? dma_status_byte :
                                        pio_port_q ? {7'd0, pio_ok} :
                                        pio_window_q ? pio_code : c8_rom_data_q;
                ab_write_d.wr_data_en = 1'b1;
            end
            else if (ab_data_read) begin
                // Empty-pop returns $00; the firmware only reads DATA
                // after CTRL signalled ready, so this is a guard, not
                // a protocol case.
                ab_write_d.wr_data    = out_empty ? 8'h00 : out_head;
                ab_write_d.wr_data_en = 1'b1;
            end
            else if (ab_ctrl_read) begin
                ab_write_d.wr_data    = bus_ctrl_byte;
                ab_write_d.wr_data_en = 1'b1;
            end
            else if (!overlay_reply_hold_q) begin
                ab_write_d.wr_data    = 8'h00;
                ab_write_d.wr_data_en = 1'b0;
            end
        end
        else if (ab_read.addr_en || ab_read.data_en || !ab_read.res) begin
            ab_write_d.wr_data    = 8'h00;
            ab_write_d.wr_data_en = 1'b0;
        end

        /* Overlay DEVSEL reads share SmartPort's output register. Keeping
         * this choice before the register avoids a mux on the Apple data
         * output timing path. */
        if (overlay_io_read_valid) begin
            ab_write_d.wr_data    = overlay_io_read_data;
            ab_write_d.wr_data_en = 1'b1;
        end
    end

    // ---- State ----
    always_ff @(posedge clk) begin
        if (!rstn) begin
            ab_write_q      <= '0;
            overlay_reply_hold_q <= 1'b0;
            in_wr_q         <= '0;
            in_rd_q         <= '0;
            out_wr_q        <= '0;
            out_rd_q        <= '0;
            in_count_q      <= '0;
            out_count_q     <= '0;
            ready_q         <= 1'b0;
            direct_q        <= 1'b0;
            exec_pending_q  <= 1'b0;
            exec_vtw_q      <= 1'b0;
            ctrl_val_q      <= 8'd0;
            dry_pop_count_q <= 16'd0;
            sss_snapshot_q  <= 23'd0;
            smartport_irq   <= 1'b0;
            vtw_busy_q      <= 1'b0;
            vtw_resp_valid  <= 1'b0;
            vtw_tgt_q       <= 3'd0;
            vtw_rom_data_q  <= 8'd0;
            vtw_data_snap_q <= 8'd0;
            vtw_ctrl_snap_q <= 8'd0;
        end else begin
            smartport_irq <= 1'b0;
            ab_write_q    <= ab_write_d;

            if (!apple_bus_visible && !overlay_bus_visible) begin
                ab_write_q.wr_data_en <= 1'b0;
                overlay_reply_hold_q <= 1'b0;
            end else begin
                if (overlay_io_read_valid)
                    overlay_reply_hold_q <= 1'b1;
                else if (ab_read.addr_en || ab_read.data_en || !ab_read.res)
                    overlay_reply_hold_q <= 1'b0;
            end

            // Apple side (bus or vTW short-circuit) ---------------------
            if (data_write_ev && !in_full) begin
                in_wr_q          <= in_wr_q + 1'b1;
            end

            if (pop_write_ev && !out_empty) begin
                out_rd_q <= out_rd_q + 1'b1;
            end
            if (pop_write_ev && out_empty &&
                (dry_pop_count_q != 16'hFFFF)) begin
                dry_pop_count_q <= dry_pop_count_q + 16'd1;
            end

            if (ctrl_write_ev) begin
                exec_pending_q <= 1'b1;
                exec_vtw_q     <= vtw_ctrl_write;
                ready_q        <= 1'b0;
                direct_q       <= 1'b0;
                ctrl_val_q     <= ctrl_write_byte;
                sss_snapshot_q <= vtw_ctrl_write
                                    ? vtw_sss_snapshot : sss_snapshot_d;
                smartport_irq  <= 1'b1;
            end

            // vTW short-circuit serve FSM ------------------------------
            vtw_resp_valid <= 1'b0;
            if (vtw_fire) begin
                vtw_busy_q      <= 1'b1;
                vtw_tgt_q       <= (gs_dma_cmd || gs_pio_port) ? VTW_TGT_CTRL : vtw_target;
                vtw_rom_data_q  <= (vtw_target == VTW_TGT_C8_ROM)
                                       ? c8_rom[vtw_addr]
                                       : slot_byte(vtw_addr[7:0]);
                vtw_data_snap_q <= out_empty ? 8'h00 : out_head;
                if (vtw_gs)
                    vtw_ctrl_snap_q <= gs_dma_cmd ? dma_status_byte :
                                       gs_pio_port ? {7'd0, pio_ok} : bus_ctrl_byte;
                else
                    vtw_ctrl_snap_q <= {ready_q, direct_q, 1'b1, 5'b00000};
            end
            else if (vtw_busy_q) begin
                vtw_busy_q     <= 1'b0;
                vtw_resp_valid <= 1'b1;
            end

            // PS side ---------------------------------------------------
            if (out_push_count != 3'd0) begin
                out_wr_q <= out_wr_q + out_push_count;
            end

            if (in_pop_count != 3'd0) begin
                in_rd_q <= in_rd_q + in_pop_count;
            end

            if (dma_success) begin
                if (dma_to_ram)
                    out_rd_q <= dma_ptr_q;
                else
                    in_wr_q <= dma_ptr_q;
            end
            if (pio_read_done) out_rd_q <= out_wr_q;
            if (pio_write_done) in_wr_q <= in_wr_q + 10'd512;
            if (axi_clear_in) begin
                in_rd_q <= '0;
                in_wr_q <= '0;
            end
            if (axi_clear_out) begin
                out_rd_q <= '0;
                out_wr_q <= '0;
            end
            if (axi_set_ready) ready_q        <= 1'b1;
            // Only //e vTW can suppress the ROM's payload drain.
            if (axi_set_direct && exec_vtw_q) direct_q <= 1'b1;
            if (axi_ack_exec) begin
                exec_pending_q <= 1'b0;
                exec_vtw_q     <= 1'b0;
            end

            // Unified counts (Apple and PS sides can move in the same
            // cycle; clears win).
            if (axi_clear_in) begin
                in_count_q <= '0;
            end else if ((dma_success && !dma_to_ram) || pio_write_done) begin
                in_count_q <= in_count_q + 11'd512;
            end else begin
                in_count_q <= in_count_q
                    + ((data_write_ev && !in_full) ? 1'b1 : 1'b0)
                    - in_pop_count;
            end
            if (axi_clear_out) begin
                out_count_q <= '0;
            end else if ((dma_success && dma_to_ram) || pio_read_done) begin
                out_count_q <= '0;
            end else begin
                out_count_q <= out_count_q
                    + out_push_count
                    - ((pop_write_ev && !out_empty) ? 1'b1 : 1'b0);
            end

            /* Apple RES# aborts any in-flight transaction: FIFO pointers,
             * ready, exec-pending, and the control latch clear, like a
             * real device abandoning a command at reset. Mounted media and
             * the slot-7 mapping live elsewhere (PS service + boot_menu)
             * and survive -- a real SmartPort isn't unplugged by
             * CTRL-RESET. Placed last so it overrides any same-cycle FIFO
             * movement, including a PS-side push from a command that was
             * mid-execution when the user hit reset (the PS reset callback
             * cleans up anything that lands after release). dry_pop_count
             * is forensics and deliberately survives. */
            if (!ab_read.res) begin
                in_wr_q        <= '0;
                in_rd_q        <= '0;
                out_wr_q       <= '0;
                out_rd_q       <= '0;
                in_count_q     <= '0;
                out_count_q    <= '0;
                ready_q        <= 1'b0;
                direct_q       <= 1'b0;
                exec_pending_q <= 1'b0;
                exec_vtw_q     <= 1'b0;
                ctrl_val_q     <= 8'd0;
            end
        end
    end

    // ---- vTW short-circuit read response (valid the cycle after accept) ----
    always_comb begin
        unique case (vtw_tgt_q)
            VTW_TGT_SLOT_ROM,
            VTW_TGT_C8_ROM: vtw_resp_rdata = vtw_rom_data_q;
            VTW_TGT_DATA:   vtw_resp_rdata = vtw_data_snap_q;
            VTW_TGT_CTRL:   vtw_resp_rdata = vtw_ctrl_snap_q;
            default:        vtw_resp_rdata = 8'h00;   // DPOP read: harmless
        endcase
    end

    // ---- AxiSimple read mux (registered araddr, axidouble timing) ----
    always_ff @(posedge clk) begin
        axi_read_addr_q <= as_common.araddr;
    end

    always_comb begin
        if (!configured) begin
            as_client.rdata = 32'h0;
        end else begin
            case (axi_read_addr_q)
                SP_REG_STATUS: as_client.rdata = {
                    exec_vtw_q, 1'b0, ready_q, exec_pending_q, 1'b0,
                    out_count_q,            // [26:16]
                    5'b00000,
                    in_count_q              // [10:0]
                };
                SP_REG_CONTROL: as_client.rdata =
                    {8'h0, dry_pop_count_q, ctrl_val_q};
                SP_REG_IN_HEAD: as_client.rdata =
                    {23'h0, !in_empty, in_head};
                SP_REG_IN_HEAD4: as_client.rdata = in_word_q;
                SP_REG_SSS: as_client.rdata = {9'h0, sss_snapshot_q};
                default: as_client.rdata = overlay_ps_read_addr
                    ? overlay_ps_rdata : 32'h00000000;
            endcase
        end
    end

endmodule

// The IIe owns every bus cycle. Generate three read banks of 171/171/170
// stores or two write banks of 256 loads. No byte from disk can become an
// opcode or an address. Banks wrap at the low ten bits of $CC00, so each
// starts at offset $380 in its own 1 KiB page.
module smartport_native_pio (
    input logic clk, reset, allowed,
    input globals::AppleBus_read ab,
    input logic step, data_wr, execute, cancel,
    input logic [10:0] in_count, out_count,
    input logic [9:0] in_wr, out_wr,
    input logic [7:0] in_head,
    input logic pending, push, packed_push,
    input logic [7:0] payload,
    input logic ready, clear_out, clear_in, pop, drain,
    output logic active, success,
    output logic [1:0] offer,
    output logic [7:0] code,
    output logic store,
    output logic [7:0] byte_out,
    output logic [9:0] ptr,
    output logic read_done, write_done
);
    // ProDOS has a six-byte prefix (unit, buffer at 2). SmartPort has
    // ten bytes (parameter count 3, unit, buffer at 3). Require the
    // matching family on EXECUTE and a complete scalar status+block.
    logic smart_q, read_frame_q, good_q;
    logic [15:0] base_q;
    wire safe = base_q >= 16'h0200 && base_q <= 16'hBE00;
    wire prefix = smart_q ? in_count == 10 : in_count == 6;
    wire start_write = data_wr && allowed && !pending && safe && in_head == 2 &&
                       out_count == 0 && (smart_q ? in_count == 9 : in_count == 5);
    wire start_read = ready && read_frame_q && good_q && !clear_out &&
                      out_count == 513 && out_wr == 513;
    logic [7:0] block_data [0:511];
    wire [8:0] push_index = out_wr[8:0] - 1'b1;
    always_ff @(posedge clk) begin
        if (data_wr) begin
            if (in_count == 1) smart_q <= ab.data == 3;
            if (in_count == (smart_q ? 3 : 2)) base_q[7:0] <= ab.data;
            if (in_count == (smart_q ? 4 : 3)) base_q[15:8] <= ab.data;
        end
        if (reset || cancel || !allowed || ready || data_wr) begin
            read_frame_q <= 0;
            good_q <= 0;
        end else if (execute) begin
            read_frame_q <= prefix && safe && !pending && in_head == 1 &&
                            ab.data == (smart_q ? 2 : 1);
            good_q <= 0;
        end else if (clear_out) begin
            good_q <= 0;
        end else if (packed_push || pop) begin
            read_frame_q <= 0;
        end else if (push && out_wr == 0) begin
            good_q <= payload == 0;
        end
        if (push && read_frame_q && out_wr != 0)
            block_data[push_index] <= payload;
    end

    // Link destination offsets by value. $200 terminates each list.
    // Clear one head per clock to keep the lists in distributed RAM.
    typedef enum logic [3:0] {IDLE, CLEAR, FETCH, LINK, SCAN, IMM,
                              OP, LO, HI, RET, BUILT} state_t;
    state_t state;
    logic reading;
    logic [9:0] heads [0:255], links [0:511];
    logic [7:0] value, datum;
    logic [9:0] count, offset, following;
    logic [7:0] left;
    logic [15:0] target;
    logic [1:0] page, bank;
    logic [9:0] pc;
    logic [7:0] opcode;
    logic emit;
    (* ram_style = "block" *) logic [7:0] program_mem [0:4095];
    wire [7:0] key = state == LINK ? datum : value;
    wire [9:0] head = heads[key];
    always_ff @(posedge clk) begin
        datum <= block_data[count[8:0]];
        if (state == CLEAR) heads[key] <= 10'h200;
        if (state == LINK) begin
            links[count[8:0]] <= head;
            heads[key] <= count;
        end
        if (state == OP) begin
            target <= base_q + {7'b0, offset[8:0]};
            following <= links[offset[8:0]];
        end
        if (emit) program_mem[{page,pc}] <= opcode;
        code <= program_mem[{bank,ab.addr[9:0]}];
    end

    always_comb begin
        emit = 1;
        case (state)
            SCAN: begin emit = !head[9]; opcode = 8'hA9; end // LDA #value
            IMM:  opcode = value;
            OP:   opcode = reading ? 8'h8D : 8'hAD; // STA/LDA absolute
            LO:   opcode = target[7:0];
            HI:   opcode = target[15:8];
            RET:  opcode = 8'h60;
            default: begin emit = 0; opcode = 0; end
        endcase
    end

    // Build while the CPU checks the return code or runs WRPREP. READY
    // is unchanged. If the CPU gets here early the ROM uses the FIFO.
    wire last_bank = bank == (reading ? 2 : 1);
    wire finish = active && step && last_bank;
    wire abort_io = reset || cancel || !allowed || execute || data_wr ||
                    clear_out || clear_in || drain || (pop && out_count != 513);
    always_ff @(posedge clk) begin
        if (reset || cancel || !allowed) begin
            state <= IDLE;
        end else if (start_read || start_write) begin
            state <= start_read ? CLEAR : OP;
            reading <= start_read;
            count <= 0;
            offset <= 0;
            value <= 0;
            left <= start_read ? 8'd170 : 8'd255;
            pc <= 10'h380;
            page <= 0;
        end else if (abort_io || finish) begin
            state <= IDLE;
        end else begin
            if (emit) pc <= pc + 1'b1;
            case (state)
                CLEAR: begin
                    value <= value + 1'b1;
                    if (value == 255) state <= FETCH;
                end
                FETCH: state <= LINK;
                LINK: begin
                    count <= count + 1'b1;
                    if (count == 511) begin
                        count <= 0;
                        state <= SCAN;
                    end else state <= FETCH;
                end
                SCAN: begin
                    if (!head[9]) begin
                        offset <= head;
                        state <= IMM;
                    end else if (value == 255) begin
                        state <= IDLE;
                    end else value <= value + 1'b1;
                end
                IMM: state <= OP;
                OP: state <= LO;
                LO: state <= HI;
                HI: begin
                    count <= count + 1'b1;
                    offset <= reading ? following : offset + 1'b1;
                    left <= left - 1'b1;
                    if (left == 0 || count == 511) state <= RET;
                    else if (reading && following[9]) begin
                        value <= value + 1'b1;
                        state <= SCAN;
                    end else state <= OP;
                end
                RET: begin
                    if (count == 512) begin
                        state <= BUILT;
                    end else begin
                        page <= page + 1'b1;
                        pc <= 10'h380;
                        left <= reading ? 8'd170 : 8'd255;
                        if (reading && offset[9]) begin
                            value <= value + 1'b1;
                            state <= SCAN;
                        end else state <= OP;
                    end
                end
                default: ;
            endcase
        end
    end
    // Sample only completed physical CPU cycles. For writes the expected
    // address advances on each accepted load. A missing byte leaves the
    // prefix intact so WRBLOCK can overwrite the uncommitted bytes.
    logic [15:0] expected;
    logic [9:0] seen;
    wire sample = active && ab.data_en && ab.cycle_valid && ab.dma && ab.rdy &&
                  !seen[9] && (reading ? (!ab.rw && ab.addr >= 16'h0200 &&
                  ab.addr < 16'hC000) : (ab.rw && ab.addr == expected));
    always_ff @(posedge clk) begin
        store <= 0;
        read_done <= 0;
        write_done <= 0;
        offer <= 0;
        if (abort_io) begin
            success <= 0;
            active <= 0;
        end else if (step) begin
            success <= 0;
            if (!active) begin
                if (|offer) begin
                    bank <= 0;
                    active <= 1;
                    expected <= base_q;
                    seen <= 0;
                    ptr <= in_wr;
                end
            end else if (last_bank) begin
                active <= 0;
                success <= seen == 512;
                read_done <= seen == 512 && reading;
                write_done <= seen == 512 && !reading;
            end else bank <= bank + 1'b1;
        end else if (active) begin
            if (sample) begin
                seen <= seen + 1'b1;
                expected <= expected + 1'b1;
                byte_out <= ab.data;
                store <= !reading;
            end
            if (store) ptr <= ptr + 1'b1;
        end else if (state == BUILT && !pending) begin
            if (reading && in_count == 0 && out_count == 512) offer <= 2'b10;
            if (!reading && prefix && out_count == 0) offer <= 2'b01;
        end
    end
endmodule
