`timescale 1ns / 1ps
module apple_cycle_capture (
    input  logic                            clk,
    input  logic                            resetn,
    input  logic                            soft_reset,
    input  globals::AppleBus_read           ab_read,
    input  globals::SoftSwitchState         sss,
    input  logic [8:0]                      line_in_frame,
    input  logic [6:0]                      cycle_in_line,
    input  logic                            frame_en,
    /* C029 selects Appletini's synthetic SHR only on a locked legacy host
     * or the isolated ONE//e. Never interpret a physical IIgs C029 write as
     * this IIe-only mode. */
    input  logic                            fake_shr_allowed,
    input  logic                            native_gs_active,
    input  logic                            native_gs_observe,
    input  logic                            native_gs_tick,
    input  logic                            native_gs_phase_locked,
    input  logic [7:0]                      native_gs_c022,
    input  logic [7:0]                      native_gs_c029,
    input  logic [7:0]                      native_gs_c02b,
    input  logic [3:0]                      native_gs_border,

    // Slot-7 linear text overlay capture window. The bank bit matches
    // addr_decode_late[16]; limit is exclusive.
    input  logic                            overlay_devsel_enabled,
    input  logic                            overlay_capture_armed,
    input  logic                            overlay_capture_bank_aux,
    input  logic [15:0]                     overlay_capture_base,
    input  logic [15:0]                     overlay_capture_limit,

    // TURBO bypasses the 1 MHz motherboard mirror for renderer updates.
    // Direct records use the resolved MAIN/AUX address and retain FIFO
    // ordering with frame, softswitch, and overlay command records.
    input  logic                            direct_valid,
    input  logic [16:0]                     direct_addr,
    input  logic [7:0]                      direct_data,
    output logic                            direct_ready,
    // The ARM is far behind with the ring: accept no direct byte. The
    // physical records then keep the ring and this FIFO for themselves.
    input  logic                            direct_hold = 1'b0,
    input  logic                            gs_video_valid = 1'b0,
    input  logic [16:0]                     gs_video_addr = 17'd0,
    input  logic [7:0]                      gs_video_data = 8'd0,
    input  logic                            gs_video_dma = 1'b0,
    output logic                            gs_video_ready,
    input  logic                            suppress_bus_writes,

    output apple_cycle_capture_pkg::AppleCycleRecord cycle_capture_data,
    input  logic                            cycle_capture_rd_en,
    output logic                            cycle_capture_empty,

    // Loss stays pending until the FIFO accepts an ordered zero marker.
    output logic                            capture_drop_sticky,
    output logic                            overlay_capture_drop_sticky,

    // Authoritative fake-SHR capture state, exported so the PS can
    // resynchronize its local C029 mode after a capture drop eats the
    // C029 I/O record itself.
    output logic                            shr_capture_active
);

    import apple_cycle_capture_pkg::*;

    /* 4096 entries hold roughly 4 ms at one record per Apple cycle, or
     * 2 ms with a separate native tick and write on each cycle. An overflow
     * invalidates the renderer's frame. */
    localparam int FIFO_DEPTH = 4096;
    localparam int FIFO_WIDTH = $bits(AppleCycleRecord);

    // Apple-bus video-write ranges: main text 0x000400-0x000BFF, main
    // HGR/SHR 0x002000-0x009FFF, aux text 0x010400-0x010BFF, aux HGR/SHR
    // 0x012000-0x019FFF. Aux text includes page 2 so DLORES/TEXT80 PAGE2
    // frames can render from the captured AUX $0800-$0BFF shadow. Main
    // matches the aux width because SHR interlace keeps its second field
    // in MAIN $2000-$9FFF; a write occupies one
    // bus cycle wherever it lands, so the wider window adds records but
    // no peak rate.
    function automatic logic in_video_range(input logic [23:0] a);
        return ((a >= 24'h000400) && (a <= 24'h000BFF)) ||
               ((a >= 24'h002000) && (a <= 24'h009FFF)) ||
               ((a >= 24'h010400) && (a <= 24'h010BFF)) ||
               ((a >= 24'h012000) && (a <= 24'h019FFF));
    endfunction

    function automatic logic is_vidhd_register_write(input logic [15:0] a);
        return (a == 16'hC022) ||
               (a == 16'hC029) ||
               (a == 16'hC034) ||
               (a == 16'hC035);
    endfunction

    function automatic logic is_video7_an3_access(input logic [15:0] a);
        return (a == 16'hC05E) ||
               (a == 16'hC05F);
    endfunction

    function automatic logic is_native_gs_video_write(input logic [15:0] a);
        return (a == 16'hC022) || (a == 16'hC029) ||
               (a == 16'hC02B) || (a == 16'hC034) ||
               (a == 16'hC068);
    endfunction

    /* ab_read.addr/rw are the authoritative PHI0-high sample (valid for
     * 6502 and DMA masters alike), and sss.addr_decode_late is their
     * translation -- both registered well before the data_en push below.
     * The early-snapshot fields exist only for the INH/PSRAM serving arm
     * and are never used for capture. */
    wire [15:0] cap_addr = ab_read.addr;
    wire        cap_rw   = ab_read.rw;
    wire [23:0] cap_addr_decode    = sss.addr_decode_late;
    wire        cap_addr_decode_en = sss.addr_decode_late_en;
    wire native_access = ab_read.data_en && ab_read.cycle_valid &&
                         !ab_read.m2sel && !soft_reset;
    wire native_io_write = native_gs_active && native_access && !cap_rw &&
                           is_native_gs_video_write(cap_addr);

    // Rule 1: qualifying bus write into video memory (in addr_decode space).
    logic rule1_valid;
    logic overlay_rule_valid;
    assign overlay_rule_valid =
        !native_gs_observe && overlay_capture_armed &&
        !(suppress_bus_writes === 1'b1) &&
        (cap_rw == 1'b0) &&
        cap_addr_decode_en &&
        (cap_addr_decode[23:17] == 7'd0) &&
        (cap_addr_decode[16] == overlay_capture_bank_aux) &&
        (cap_addr_decode[15:0] >= overlay_capture_base) &&
        (cap_addr_decode[15:0] < overlay_capture_limit);
    assign rule1_valid =
        (cap_rw == 1'b0) &&
        !(suppress_bus_writes === 1'b1) &&
        cap_addr_decode_en &&
        (in_video_range(cap_addr_decode) || overlay_rule_valid);

    logic vidhd_register_write;
    assign vidhd_register_write =
        ab_read.data_en &&
        (cap_rw == 1'b0) &&
        is_vidhd_register_write(cap_addr) &&
        ((cap_addr != 16'hC029) || fake_shr_allowed);

    logic video7_softswitch_access;
    assign video7_softswitch_access =
        ab_read.data_en &&
        is_video7_an3_access(cap_addr);

    logic overlay_command_write;
    assign overlay_command_write =
        overlay_devsel_enabled &&
        ab_read.data_en &&
        (cap_rw == 1'b0) &&
        (cap_addr == 16'hC0F3) &&
        (ab_read.data == 8'h02);

    logic io_push_request;
    assign io_push_request =
        native_io_write ||
        (!soft_reset && !native_gs_observe && !native_gs_active &&
         (vidhd_register_write || video7_softswitch_access ||
          overlay_command_write));

    // Fake-SHR on the Apple //e is selected by C029 only. While active,
    // the PS renderer builds complete frames from the captured AUX shadow,
    // so streaming every Apple cycle just overloads the capture path. Keep
    // memory/IO write records, and emit one frame marker per Apple frame.
    logic shr_capture_active_q;
    wire legacy_fake_shr_allowed = fake_shr_allowed &&
                                   !native_gs_observe && !native_gs_active;
    wire c029_write_cycle =
        legacy_fake_shr_allowed &&
        ab_read.data_en &&
        (cap_rw == 1'b0) &&
        (cap_addr == 16'hC029);
    wire c029_write_shr_active = (ab_read.data[7:6] == 2'b11);
    wire shr_capture_active_next = !legacy_fake_shr_allowed ? 1'b0 :
        (c029_write_cycle ? c029_write_shr_active : shr_capture_active_q);
    wire shr_frame_marker =
        shr_capture_active_next &&
        (line_in_frame == 9'd0) &&
        (cycle_in_line == 7'd0);
    wire capture_frame_en =
        frame_en &&
        (!shr_capture_active_next || shr_frame_marker);

    always_ff @(posedge clk) begin
        if (~resetn || soft_reset) begin
            shr_capture_active_q <= 1'b0;
        end else if (!legacy_fake_shr_allowed) begin
            shr_capture_active_q <= 1'b0;
        end else if (c029_write_cycle) begin
            shr_capture_active_q <= c029_write_shr_active;
        end
    end

    assign shr_capture_active = shr_capture_active_q;

    // Before the boot ROM confirms IIgs identity, preserve only the video
    // shadow. Untimed shadow records cannot start a synthetic video mode.
    wire shadow_only = native_gs_observe && !native_gs_active;
    // Local GS video writes use the native beam timestamp and state batch.
    // Block transfers, like physical writes, arrive at one byte per PHI0.
    // The CPU can wait, so reserve room for a full DMA burst and its ticks.
    logic [12:0] fifo_write_count;
    logic gs_room_q;
    always_ff @(posedge clk)
        gs_room_q <= !direct_hold && fifo_write_count < 13'(FIFO_DEPTH - 160);
    assign gs_video_ready = gs_room_q || gs_video_dma;
    wire gs_local_write = gs_video_valid && gs_video_ready && native_gs_observe;
    wire memory_valid = gs_local_write || (rule1_valid &&
        (!(native_gs_observe || native_gs_active) || native_access));
    wire time_valid = native_gs_active ?
        (native_gs_tick || memory_valid) : (!shadow_only && capture_frame_en);
    wire apple_push_request = native_gs_active ?
        (native_gs_tick || memory_valid) :
        (shadow_only ? memory_valid :
         (!soft_reset && ab_read.data_en && (rule1_valid || capture_frame_en)));

    // Apple-bus record (frame and bus-write halves; each gated to zero when
    // its triggering condition isn't met).
    AppleCycleRecord apple_record_din;

    always_comb begin
        apple_record_din = '0;
        apple_record_din.record_kind = shadow_only ?
            RECORD_KIND_GS_SHADOW : RECORD_KIND_LEGACY;

        if (time_valid) begin
            apple_record_din.frame_en      = 1'b1;
            apple_record_din.line_in_frame = line_in_frame;
            apple_record_din.cycle_in_line = cycle_in_line;
            apple_record_din.sw_80store    = sss.sw_80store;
            apple_record_din.sw_ramrd      = sss.sw_ramrd;
            apple_record_din.sw_ramwrt     = sss.sw_ramwrt;
            apple_record_din.sw_altzp      = sss.sw_altzp;
            apple_record_din.sw_text       = sss.sw_text;
            apple_record_din.sw_mixed      = sss.sw_mixed;
            apple_record_din.sw_page2      = sss.sw_page2;
            apple_record_din.sw_hires      = sss.sw_hires;
            apple_record_din.sw_altcharset = sss.sw_altcharset;
            apple_record_din.sw_80col      = sss.sw_80col;
            apple_record_din.sw_dhires     = sss.sw_dhires;
        end

        if (memory_valid) begin
            apple_record_din.addr_decode    = gs_local_write ? {7'd0, gs_video_addr} : cap_addr_decode;
            apple_record_din.addr_decode_en = 1'b1;
            apple_record_din.data           = gs_local_write ? gs_video_data : ab_read.data;
        end
    end

    AppleCycleRecord io_record_din;
    wire [10:0] current_softswitch_bits = {
        sss.sw_80store,
        sss.sw_ramrd,
        sss.sw_ramwrt,
        sss.sw_altzp,
        sss.sw_text,
        sss.sw_mixed,
        sss.sw_page2,
        sss.sw_hires,
        sss.sw_altcharset,
        sss.sw_80col,
        sss.sw_dhires
    };

    always_comb begin
        if (native_io_write) begin
            io_record_din = pack_gs_io_record(
                cap_addr, ab_read.data, line_in_frame, cycle_in_line
            );
        end else if (video7_softswitch_access) begin
            io_record_din = pack_softswitch_access_record(
                cap_addr,
                current_softswitch_bits,
                line_in_frame,
                cycle_in_line
            );
        end else begin
            io_record_din = pack_io_write_record(
                cap_addr,
                ab_read.data,
                line_in_frame,
                cycle_in_line
            );
        end
    end

    logic native_gs_active_q;
    logic native_gs_reset_q;
    logic native_gs_phase_locked_q;
    logic native_reset_hold_q;
    logic native_state_retry_q;
    logic state_push_request_q;
    wire native_state_request = (native_gs_active != native_gs_active_q) ||
        (native_state_retry_q && !state_push_request_q) ||
        (native_gs_active &&
         ((soft_reset != native_gs_reset_q) ||
          (native_gs_phase_locked != native_gs_phase_locked_q) ||
          (native_gs_tick && line_in_frame == 9'd0 && cycle_in_line == 7'd0)));

    // Native reset is part of the ordered stream. Keep its pending records
    // even if the physical profile exits while the reset line is still low.
    wire capture_reset = !resetn ||
        (soft_reset && !native_gs_observe && !native_gs_active &&
         !native_gs_active_q && !native_reset_hold_q);
    always_ff @(posedge clk) begin
        if (!resetn) begin
            native_gs_active_q <= 1'b0;
            native_gs_reset_q <= 1'b0;
            native_gs_phase_locked_q <= 1'b0;
            native_reset_hold_q <= 1'b0;
        end else begin
            native_gs_active_q <= native_gs_active;
            native_gs_reset_q <= soft_reset;
            native_gs_phase_locked_q <= native_gs_phase_locked;
            if (!soft_reset)
                native_reset_hold_q <= 1'b0;
            else if (native_gs_observe || native_gs_active || native_gs_active_q)
                native_reset_hold_q <= 1'b1;
        end
    end

    // Register each cycle's complete record set before FIFO arbitration. This
    // keeps Apple-bus decode and record packing out of the BRAM write path.
    AppleCycleRecord apple_record_q;
    AppleCycleRecord io_record_q;
    AppleCycleRecord state_record_q;
    logic            apple_push_request_q;
    logic            io_push_request_q;
    logic            native_batch_q;
    logic            overlay_drop_source_q;

    always_ff @(posedge clk) begin
        apple_record_q <= apple_record_din;
        io_record_q    <= io_record_din;
        state_record_q <= pack_gs_state_record(
            native_gs_active, line_in_frame, cycle_in_line, current_softswitch_bits,
            native_gs_c022, native_gs_c029, native_gs_c02b,
            native_gs_phase_locked, frame_en, native_gs_border, soft_reset
        );
        native_batch_q <= native_gs_active;

        if (capture_reset) begin
            apple_push_request_q <= 1'b0;
            io_push_request_q    <= 1'b0;
            state_push_request_q <= 1'b0;
            overlay_drop_source_q <= 1'b0;
        end else begin
            apple_push_request_q <= apple_push_request;
            io_push_request_q    <= io_push_request;
            state_push_request_q <= native_state_request;
            overlay_drop_source_q <=
                (apple_push_request && overlay_rule_valid) ||
                (io_push_request && overlay_command_write);
        end
    end

    logic                  fifo_full;
    logic                  fifo_empty;
    logic [FIFO_WIDTH-1:0] fifo_dout;
    logic                  fifo_wr_en;
    logic                  fifo_rd_en;
    AppleCycleRecord       record_din;
    AppleCycleRecord       direct_record;
    AppleCycleRecord       pending_record_q;
    AppleCycleRecord       pending_tail_q;
    logic                  pending_record_valid;
    logic                  pending_tail_valid;

    // Legacy IO precedes the legacy cycle record. Native state precedes
    // the beam tick, and the beam tick precedes a simultaneous IO write.
    wire primary_valid = native_batch_q ? apple_push_request_q : io_push_request_q;
    wire secondary_valid = native_batch_q ? io_push_request_q : apple_push_request_q;
    wire AppleCycleRecord primary_record = native_batch_q ? apple_record_q : io_record_q;
    wire AppleCycleRecord secondary_record = native_batch_q ? io_record_q : apple_record_q;
    wire incoming_valid = state_push_request_q || primary_valid || secondary_valid;
    wire incoming_pair = (state_push_request_q && (primary_valid || secondary_valid)) ||
                         (primary_valid && secondary_valid);
    wire incoming_triple = state_push_request_q && primary_valid && secondary_valid;
    wire AppleCycleRecord incoming_second =
        (state_push_request_q && primary_valid) ? primary_record : secondary_record;

    logic capture_drop_sticky_q;
    wire gap_due = capture_drop_sticky_q && !pending_record_valid && !pending_tail_valid;
    wire insert_gap = gap_due && !fifo_full;
    wire incoming_blocked = pending_record_valid || fifo_full || capture_drop_sticky_q;

    always_comb begin
        direct_record = '0;
        direct_record.addr_decode = {7'd0, direct_addr};
        direct_record.addr_decode_en = 1'b1;
        direct_record.data = direct_data;

        if (pending_record_valid)
            record_din = pending_record_q;
        else if (gap_due)
            record_din = '0;
        else if (state_push_request_q)
            record_din = state_record_q;
        else if (primary_valid)
            record_din = primary_record;
        else if (secondary_valid)
            record_din = secondary_record;
        else
            record_din = direct_record;
    end

    // Reserve space for physical frame/IO records, which cannot wait for
    // the ARM consumer. Reserve every DATA edge for physical capture:
    // a direct byte must not overtake its one-clock packing pipeline.
    // The DATA strobe covers every raw record source without placing the
    // address/overlay decode on the direct-write acceptance path.
    //
    // The mode, hold and fill-level terms are one clock old. The level
    // limit is one lower than before, because the level is one clock old
    // and one clock adds one record at most. At least 32 places stay free.
    // A mode or reset change that arrives in that one clock can admit one
    // more direct record; the capture reset that follows removes it. The
    // terms that keep record order (pending and incoming records, the DATA
    // edge, the GS state record) stay live.
    logic direct_slow_ok_q;
    always_ff @(posedge clk) begin
        direct_slow_ok_q <= resetn && !soft_reset && !native_gs_observe &&
                            !direct_hold &&
                            (fifo_write_count < 13'(FIFO_DEPTH - 33));
    end
    assign direct_ready = direct_slow_ok_q &&
        !native_gs_active && !native_gs_active_q &&
        !native_state_retry_q && !capture_drop_sticky_q &&
        !pending_record_valid && !incoming_valid && !ab_read.data_en;
    wire direct_push = (direct_valid === 1'b1) && direct_ready;

    // Combined push request -- used for the drop-sticky check below.
    wire push_request = pending_record_valid || gap_due || incoming_valid;

    assign fifo_wr_en = (push_request || direct_push) && !fifo_full;
    assign fifo_rd_en = cycle_capture_rd_en && !fifo_empty;

    // Keep the oldest batch together. If another batch arrives before the
    // pending records drain, report the lost batch instead of reordering.
    always_ff @(posedge clk) begin
        if (capture_reset) begin
            capture_drop_sticky_q <= 1'b0;
            pending_record_valid  <= 1'b0;
            pending_record_q      <= '0;
            pending_tail_valid    <= 1'b0;
            pending_tail_q        <= '0;
            native_state_retry_q  <= 1'b0;
        end else begin
            // Publish the current state after a lost snapshot. Inactive
            // mode has no periodic snapshot to repair a dropped exit.
            if (state_push_request_q)
                native_state_retry_q <= incoming_blocked;

            if (pending_record_valid && fifo_wr_en) begin
                pending_record_q <= pending_tail_q;
                pending_record_valid <= pending_tail_valid;
                pending_tail_valid <= 1'b0;
            end

            if (incoming_pair && !incoming_blocked) begin
                pending_record_q     <= incoming_second;
                pending_record_valid <= 1'b1;
                pending_tail_valid   <= incoming_triple;
                pending_tail_q       <= secondary_record;
            end

            // This marker also covers a physical batch on its write edge.
            if (insert_gap)
                capture_drop_sticky_q <= 1'b0;
            else if (incoming_valid && incoming_blocked)
                capture_drop_sticky_q <= 1'b1;
        end
    end
    assign capture_drop_sticky = capture_drop_sticky_q;

    /* Only a lost watched write or overlay command invalidates the overlay.
     * A drop elsewhere still invalidates the Apple renderer through the
     * general sticky bit, but does not create a false overlay STALE state. */
    logic overlay_capture_drop_sticky_q;
    always_ff @(posedge clk) begin
        if (capture_reset) begin
            overlay_capture_drop_sticky_q <= 1'b0;
        end else begin
            if (insert_gap)
                overlay_capture_drop_sticky_q <= 1'b0;
            else if (incoming_blocked && overlay_drop_source_q)
                overlay_capture_drop_sticky_q <= 1'b1;
        end
    end
    // A watched write displaced by the marker must invalidate the overlay too.
    assign overlay_capture_drop_sticky = overlay_capture_drop_sticky_q ||
                                         (insert_gap && overlay_drop_source_q);

    assign cycle_capture_data  = AppleCycleRecord'(fifo_dout);
    assign cycle_capture_empty = fifo_empty;

    // USE_ADV_FEATURES bit 2 enables wr_data_count (per xpm_fifo.sv source:
    // localparam EN_WDC = EN_ADV_FEATURE[2]). Hex "0004" = bit 2.
    xpm_fifo_sync #(
        .FIFO_MEMORY_TYPE   ("block"),
        .FIFO_WRITE_DEPTH   (FIFO_DEPTH),
        .WRITE_DATA_WIDTH   (FIFO_WIDTH),
        .READ_DATA_WIDTH    (FIFO_WIDTH),
        .READ_MODE          ("fwft"),
        .FIFO_READ_LATENCY  (0),
        .USE_ADV_FEATURES   ("0004"),
        .WR_DATA_COUNT_WIDTH(13),
        .FULL_RESET_VALUE   (0),
        .DOUT_RESET_VALUE   ("0"),
        .ECC_MODE           ("no_ecc"),
        .WAKEUP_TIME        (0)
    ) cycle_fifo_inst (
        .rst            (capture_reset),
        .wr_clk         (clk),
        .din            (record_din),
        .wr_en          (fifo_wr_en),
        .rd_en          (fifo_rd_en),
        .dout           (fifo_dout),
        .full           (fifo_full),
        .empty          (fifo_empty),
        .almost_empty   (), .almost_full   (), .data_valid    (),
        .dbiterr        (), .overflow      (), .prog_empty    (),
        .prog_full      (), .rd_data_count (), .rd_rst_busy   (),
        .sbiterr        (), .underflow     (), .wr_ack        (),
        .wr_data_count  (fifo_write_count),
        .wr_rst_busy    (),
        .injectdbiterr  (1'b0), .injectsbiterr (1'b0), .sleep (1'b0)
    );

endmodule
