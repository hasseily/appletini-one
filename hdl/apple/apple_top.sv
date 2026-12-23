module apple_top(
    input wire onee_cpu_source,
    input clk,
    // 4-bit reset bus from proc_sys_reset_0 (C_NUM_PERP_ARESETN=8). Each bit
    // is functionally identical (same source, same deassert cycle) but the
    // placer can put each driver flop near its load cluster, breaking up
    // what would otherwise be a single high-fanout reset broadcast.
    //   [0] memory subsystem (psram_simple, psram_driver, dma_engine,
    //       cycle_capture, cycle_egress)
    //   [1] apple bus path (bus_wrapper, soft_switch_manager,
    //       timing_gen, write_arbiter)
    //   [2] card emulation (mockingboard, smartport, boot_menu, no_slot_clock)
    //   [3] axisimple shim + control register block (ps_dma_command,
    //       card_feature_enable, reset_release_ready, etc.)
    input [3:0] rstn,
    input globals::AxiSimple_common as_common,
    input [31:0] as_vtw_phasor_wdata,
    input [3:0] as_vtw_phasor_wstrb,
    AxiSimple_if.client as_client,
    AxiSimple_if.client smartport_as_client,
    AxiSimple_if.client boot_menu_as_client,
    AxiSimple_if.client ps_dma_as_client,
    AxiSimple_if.client mouse_as_client,
    AxiSimple_if.client disk2_as_client,
    AxiSimple_if.client applicard_as_client,
    AxiSimple_if.client pc_transporter_as_client,
    inout [7:0] apple_data_pin,
    inout [15:0] apple_addr_pin,
    inout apple_rw_pin,
    input apple_phi0_pin,
    input apple_7m_pin,
    input apple_q3_pin,
    input apple_m2sel_pin,
    input apple_m2b0_pin,
    input apple_devsel_n_pin,
    input apple_inh_pin,
    inout apple_res_pin,
    input apple_irq_pin,
    inout apple_rdy_pin,
    input apple_dma_pin,
    inout apple_nmi_pin,
    input board_id_valid,
    input board_is_b1,
    input board_b1_valid,
    input board_park_request,
    input board_pad_isolate,
    input [31:0] board_status,
    input apple_iosel_n_pin,
    input apple_iostrb_n_pin,
    input apple_dma_in_pin,
    output logic apple_irq_drive_low,
    output logic apple_dma_drive_low,
    output logic apple_inh_drive_low,
    output logic apple_rdy_drive_low,
    output logic b1_irq_drive_low,
    output logic b1_dma_drive_low,
    output logic b1_dmao_enable,
    output logic board_parked,
    output logic tini_aux_oe_pin,
    output reg tini_addr_dir_pin,
    output reg tini_data_dir_pin,
    output logic video_mode_50hz_out,
    output logic apple_vblank_start_pulse,
    output logic smartport_irq,
    output logic apple_reset_n_out,
    output logic signed [15:0] mockingboard_audio_l,
    output logic signed [15:0] mockingboard_audio_r,
    output logic signed [15:0] disk2_audio_l,
    output logic signed [15:0] disk2_audio_r,
    output logic signed [15:0] onee_audio_mono,
    output logic onee_menu_audio_mute,
    output logic menu_chime_start,
    input  logic audio_sample_tick,

    // HP1 AXI3 master to PS DDR (used by apple_dma_engine)
    Axi3_read_if.master  axi_hp1_read,
    Axi3_write_if.master axi_hp1_write,

    // HP2 AXI3 read master to PS DDR (dedicated to Disk II audio sample fetch)
    Axi3_read_if.master  axi_audio_read,

    // HP2 AXI3 write master to PS DDR (dedicated to the SuperDuperDisplay
    // bus-event egress; the HP2 read channel above is independent)
    Axi3_write_if.master axi_sdd_write,

    // HP0 AXI3 write master to PS DDR (used by apple_cycle_egress)
    Axi3_write_if.master axi_hp0_write,

    // HP3 AXI3 masters to PS DDR for Disk II track staging. Keeping tracks in
    // DDR leaves the complete 8 MB PSRAM address space available to RamWorks.
    Axi3_read_if.master  axi_hp3_read,
    Axi3_write_if.master axi_hp3_write,

    // Frame-render gate: 1 when current Apple video frame should be streamed
    // to the PS, 0 when the frame is being skipped.
    input  logic                           frame_en,

    // PSRAM physical pins
    output wire psram_ce_n,
    output wire psram_clk,
    output wire [3:0] psram_oe,
    output wire [3:0] psram_a_o,
    output wire [3:0] psram_b_o,
    input wire [3:0] psram_a_i,
    input wire [3:0] psram_b_i,

    // W5100S Ethernet controller parallel MCU bus
    input  wire [7:0] eth_d_i,
    output wire [7:0] eth_d_o,
    output wire       eth_d_oe,
    output wire [1:0] eth_a,
    output wire       eth_rd_n,
    output wire       eth_wr_n,
    output wire       eth_cs_n,
    output wire       eth_rst_n,
    input  wire       eth_int_n
);

    globals::AppleBus_read  ab_read;
    globals::AppleBus_read  physical_ab_read;
    globals::AppleBus_read  virtual_ab_read;
    globals::AppleBus_read  data_phase_ab_read;
    globals::AppleBus_read  slot_data_phase_ab_read, slot7_cycle_read;
    logic b1_slot_select_ok;
    logic [7:1] b1_expansion_claim;
    logic [7:0] virtual_data_phase_data;
    globals::AppleBus_read  onee_softswitch_ab_read;
    globals::AppleBus_read  softswitch_data_phase_ab_read;
    globals::AppleBus_write ab_write;
    globals::AppleBus_write ab_write_arb;
    globals::AppleBus_write virtual_ab_write_arb;
    globals::AppleBus_write onee_motherboard_ab_write;
    globals::SoftSwitchState sss;
    logic native_gs_active, native_gs_observe;
    logic [31:0] video_seed;
    logic video_seed_write, video_state_valid;
    always_ff @(posedge clk) begin
        if (!native_gs_observe)
            video_state_valid <= 1'b0;
        else if (video_seed_write)
            video_state_valid <= 1'b1;
    end
    logic native_gs_phase_locked, native_gs_tick;
    logic [7:0] native_gs_c022, native_gs_c029, native_gs_c02b;
    logic [3:0] native_gs_border;
    logic [8:0] native_gs_line, legacy_timing_line;
    logic [6:0] native_gs_cycle, legacy_timing_cycle;
    logic legacy_timing_update;
    logic iigs_ownership_active, iigs_legacy_bootstrap_slot7;
    logic [7:0] iigs_live_mask, iigs_io_mask, iigs_rom_mask;
    logic iigs_live_mask_valid;
    logic [7:0] boot_menu_iigs_external_slot_mask;
    logic       boot_menu_iigs_external_slot_mask_valid;
    logic [7:0] iigs_early_slot, iigs_late_slot, iigs_data_slot, iigs_reply_slot;
    logic iigs_ownership_q;
    logic [15:0] physical_sample_addr;
    logic physical_sample_early_en, physical_sample_late_en;
    typedef struct packed {
        logic force_off;
        logic qualify;
        logic [7:0] early_slot;
        logic [7:0] late_slot;
        logic [7:0] data_slot;
        logic [7:0] reply_slot;
    } iigs_bus_permissions_t;
    iigs_bus_permissions_t iigs_bus_permissions;
    logic ramworks_en_q;  // RamWorks expansion, card-control register 0x62 bit 0
    logic ramworks_16mb_q; // 16 MB (255 banks) in place of 8 MB, register 0x62 bit 1
    logic ramworks_private_q; // bit 2 arms only the physical //e accelerator

    wire       onee_usb_keyboard_event_valid;
    wire [6:0] onee_usb_keyboard_event_code;
    wire       onee_usb_keyboard_any_down;
    wire [2:0] onee_usb_keyboard_modifiers;
    wire [2:0] onee_usb_pushbuttons;
    wire       onee_usb_cassette_in = 1'b0;
    wire [31:0] onee_usb_paddle_values;
    wire [7:0] onee_floating_bus_data = 8'hFF;
    wire       onee_usb_keyboard_event_ready;
    wire [2:0] onee_keyboard_modifiers_state;
    wire [7:0] onee_keyboard_latch;
    wire       onee_keyboard_strobe;
    wire       onee_cassette_out;
    wire       onee_speaker;
    wire       onee_utility_strobe_pulse;
    wire [3:0] onee_annunciators;
    wire       onee_ioudis;
    wire [3:0] onee_paddle_active;
    wire       onee_paddle_trigger_pulse;
    wire       onee_video_vblank;
    wire       onee_warm_reset_request;
    wire       onee_warm_reset_ack;
    wire       onee_warm_reset_active;
    wire       onee_virtual_res_n;
    logic      onee_video_50hz_desired;
    logic      onee_video_50hz_active;
    logic [31:0] onee_input_ps_rdata;
    logic signed [15:0] onee_audio_mono_raw;

    // ONE//e stand-alone selection. This build has no Apple-slot power-sense
    // pin, so the guard's level veto is tied low and bit 13 of CARD_CTRL 0x5B
    // reports that limit. All available raw clocks and control pins still feed
    // the activity interlock.
    localparam logic ONEE_POWER_SENSE_PRESENT = 1'b0;
    logic onee_request_q = 1'b0;
    wire onee_isolation_state_next;
    logic onee_enable_effective;
    logic onee_boot_target_disk2;
    logic boot_target_disk2;
    logic configured_boot_target_disk2;
    logic onee_force_outputs_off;
    logic physical_bus_isolate;
    logic onee_physical_isolation_hold;
    logic onee_activity_status;
    logic onee_activity_lockout;
    logic onee_reselect_armed;
    logic onee_selected;
    logic onee_activity_quiet;
    logic [2:0] onee_inhibit_reason;
    logic onee_activity_status_q;
    logic [2:0] onee_inhibit_reason_status_q;
    logic virtual_req_ready;
    logic virtual_resp_valid;
    logic [7:0] virtual_resp_rdata;

    onee_mode_safety_guard onee_mode_safety_guard_i (
        .clk                    (clk),
        .resetn                 (rstn[1]),
        .manual_enable_request  (onee_request_q),
        .apple_power_present_raw(1'b0),
        .apple_phi0_raw         (apple_phi0_pin),
        .apple_7m_raw           (apple_7m_pin),
        .apple_q3_raw           (apple_q3_pin),
        .apple_m2sel_raw        (apple_m2sel_pin),
        .apple_m2b0_raw         (apple_m2b0_pin),
        .apple_devsel_n_raw     (apple_devsel_n_pin),
        .apple_reset_n_raw      (apple_res_pin),
        .apple_inh_n_raw        (apple_inh_pin),
        .apple_irq_n_raw        (board_is_b1 ? apple_dma_pin : apple_irq_pin),
        .apple_nmi_n_raw        (apple_nmi_pin),
        .apple_rdy_n_raw        (apple_rdy_pin),
        .apple_dma_n_raw        (board_is_b1 ? apple_irq_pin : apple_dma_pin),
        .onee_enable_effective  (onee_enable_effective),
        .force_outputs_off      (onee_force_outputs_off),
        .physical_bus_isolate   (physical_bus_isolate),
        .isolation_state_next   (onee_isolation_state_next),
        .physical_isolation_hold(onee_physical_isolation_hold),
        .apple_activity_now     (),
        .apple_activity_status  (onee_activity_status),
        .apple_activity_lockout (onee_activity_lockout),
        .reselect_armed         (onee_reselect_armed),
        .onee_selected          (onee_selected),
        .apple_activity_quiet   (onee_activity_quiet),
        .inhibit_reason         (onee_inhibit_reason)
    );

    /* U234 is the bidirectional auxiliary control-line translator. Disable it
     * while ONE//e owns the card so no auxiliary lane can couple to the slot.
     * The main U133-U533 translators remain enabled in forced input direction;
     * U533 must stay live so PHI0, 7M, and Q3 can request a guarded ONE//e
     * stop on the first observed Apple clock edge. */
    assign tini_aux_oe_pin = !physical_bus_isolate;

    // Keep live activity diagnostics out of the large AXI readback mux. These
    // status inputs come only from the guard's synchronized state, so no raw
    // slot pin reaches this flop. Safety captures short events inside the
    // guard; its machine-wide state changes only after that request crosses
    // into the fabric clock domain.
    always_ff @(posedge clk) begin
        if (!rstn[1]) begin
            onee_activity_status_q       <= 1'b0;
            onee_inhibit_reason_status_q <= 3'd1;
        end else begin
            onee_activity_status_q       <= onee_activity_status;
            onee_inhibit_reason_status_q <= onee_inhibit_reason;
        end
    end

    // ONE//e stand-alone request/status. Write bit 0 to request the mode.
    // Read: [0] request, [1] effective, [2] physical isolate, [3] forced off,
    // [4] live activity, [5] lockout, [6] quiet, [7] reselect armed,
    // [8] selected, [9] isolation hold, [12:10] inhibit reason,
    // [13] power-sense pin fitted (0 on this board), [14] sensed power,
    // [15] ONE//e HDL present, [31:24] register signature/version 8'hE1.
    localparam logic [7:0] CARD_CTRL_REG_ONEE          = 8'h5B;
    localparam logic [7:0] CARD_CTRL_REG_ONEE_KEY_FIFO = 8'h5C;
    localparam logic [7:0] CARD_CTRL_REG_ONEE_LIVE     = 8'h5D;
    localparam logic [7:0] CARD_CTRL_REG_ONEE_PADDLES  = 8'h5E;
    localparam logic [7:0] CARD_CTRL_REG_ONEE_CONTROL  = 8'h5F;
    // ONE//e video standard: write bit 0 (0 NTSC, 1 PAL); read bit 0 desired,
    // bit 1 active. Active changes only while stopped or private RES# is low.
    localparam logic [7:0] CARD_CTRL_REG_ONEE_VIDEO    = 8'hA2;

    wire onee_input_ps_wr_en = as_client.awvalid &&
        (as_common.awaddr >= CARD_CTRL_REG_ONEE_KEY_FIFO) &&
        (as_common.awaddr <= CARD_CTRL_REG_ONEE_CONTROL) &&
        (as_common.wstrb != 4'b0000);

    onee_input_bridge onee_input_bridge_i (
        .clk                    (clk),
        .resetn                 (rstn[1]),
        .enabled                (onee_enable_effective),
        .ps_wr_en               (onee_input_ps_wr_en),
        .ps_addr                (as_common.awaddr),
        .ps_wdata               (as_common.wdata),
        .ps_read_addr           (as_common.araddr),
        .ps_rdata               (onee_input_ps_rdata),
        .keyboard_event_valid   (onee_usb_keyboard_event_valid),
        .keyboard_event_ready   (onee_usb_keyboard_event_ready),
        .keyboard_event_code    (onee_usb_keyboard_event_code),
        .keyboard_any_down      (onee_usb_keyboard_any_down),
        .keyboard_modifiers     (onee_usb_keyboard_modifiers),
        .pushbuttons             (onee_usb_pushbuttons),
        .paddle_values          (onee_usb_paddle_values),
        .warm_reset_request     (onee_warm_reset_request),
        .warm_reset_ack         (onee_warm_reset_ack)
    );

    // A warm reset remains on the private bus for eight complete 1 MHz
    // cycles. The acknowledge clears the bridge's held request. This signal
    // never enters apple_bus_wrapper or the physical RESET-pin path.
    onee_warm_reset_ctrl #(
        .MIN_NATIVE_CYCLES(8)
    ) onee_warm_reset_ctrl_i (
        .clk                    (clk),
        .resetn                 (rstn[1]),
        .enabled                (onee_enable_effective),
        .request                (onee_warm_reset_request),
        .native_cycle_tick      (virtual_ab_read.data_en &&
                                 virtual_ab_read.cycle_valid),
        .virtual_res_n          (onee_virtual_res_n),
        .acknowledge            (onee_warm_reset_ack),
        .active                 (onee_warm_reset_active)
    );

    logic pct_virtual_data_hold, pct_virtual_capture_wait;
    apple_virtual_bus #(
        .ENABLE_DATA_CAPTURE_HOLD(1'b1)
    ) apple_virtual_bus_i (
        .clk              (clk),
        .resetn           (rstn[1]),
        .video_mode_50hz  (onee_video_50hz_active),
        .res_n_in         (onee_virtual_res_n),
        .irq_n_in         (1'b1),
        .nmi_n_in         (1'b1),
        .rdy_n_in         (1'b1),
        .dma_n_in         (1'b1),
        .inh_n_in         (1'b1),
        .req_valid        (1'b0),
        .req_ready        (virtual_req_ready),
        .req_addr         (16'hFFFF),
        .req_rw           (1'b1),
        .req_wdata        (8'h00),
        .resp_valid       (virtual_resp_valid),
        .resp_rdata       (virtual_resp_rdata),
        .floating_bus_data(onee_floating_bus_data),
        .data_capture_hold(pct_virtual_data_hold),
        .data_capture_wait(pct_virtual_capture_wait),
        .ab_write         (virtual_ab_write_arb),
        .ab_read          (virtual_ab_read),
        .data_phase_data  (virtual_data_phase_data)
    );

    onee_motherboard_io onee_motherboard_io_i (
        .clk                     (clk),
        .resetn                  (rstn[1]),
        .enabled                 (onee_enable_effective),
        .ab_read                 (ab_read),
        .sss                     (sss),
        .softswitch_ab_read      (onee_softswitch_ab_read),
        .ab_write                (onee_motherboard_ab_write),
        .floating_bus_data       (onee_floating_bus_data),
        .video_vblank            (onee_video_vblank),
        .keyboard_event_valid    (onee_usb_keyboard_event_valid),
        .keyboard_event_ready    (onee_usb_keyboard_event_ready),
        .keyboard_event_code     (onee_usb_keyboard_event_code),
        .keyboard_any_down       (onee_usb_keyboard_any_down),
        .keyboard_modifiers_in   (onee_usb_keyboard_modifiers),
        .keyboard_modifiers_state(onee_keyboard_modifiers_state),
        .keyboard_latch          (onee_keyboard_latch),
        .keyboard_strobe         (onee_keyboard_strobe),
        .pushbuttons              (onee_usb_pushbuttons),
        .cassette_in             (onee_usb_cassette_in),
        .paddle_values           (onee_usb_paddle_values),
        .cassette_out            (onee_cassette_out),
        .speaker                 (onee_speaker),
        .utility_strobe_pulse    (onee_utility_strobe_pulse),
        .annunciators            (onee_annunciators),
        .ioudis                  (onee_ioudis),
        .paddle_active           (onee_paddle_active),
        .paddle_trigger_pulse    (onee_paddle_trigger_pulse)
    );

    onee_speaker_audio onee_speaker_audio_i (
        .clk              (clk),
        .resetn           (rstn[1]),
        .enabled          (onee_enable_effective && !onee_menu_audio_mute),
        .speaker_level    (onee_speaker),
        .audio_sample_tick(audio_sample_tick),
        .audio_mono       (onee_audio_mono_raw)
    );

    // The raw activity guard can remove effective mode between clocks.
    // Mask the audio at the same boundary as the virtual bus outputs.
    assign onee_audio_mono = onee_enable_effective ? onee_audio_mono_raw :
                                                      16'sd0;

    // Isolation asserts on the raw request before the guard may select the
    // virtual bus. The physical wrapper receives no requests while isolated;
    // its own direct kill also clears every pin driver without waiting for
    // another Apple clock edge.
    assign ab_read  = onee_enable_effective ? virtual_ab_read
                                             : physical_ab_read;
    assign ab_write = physical_bus_isolate ? '0 : ab_write_arb;

    // These data consumers require data_en. The private bus captures the byte
    // before that strobe, so they can bypass the unused live-data mux. The
    // vTW core, cycle capture, PSRAM, SuperSprite, AppliCard and the
    // Mockingboard also read data only at data_en. With this copy, no card
    // reply path reaches their data inputs.
    always_comb begin
        data_phase_ab_read = ab_read;
        data_phase_ab_read.data = onee_enable_effective ?
                                  virtual_data_phase_data : physical_ab_read.data;
        softswitch_data_phase_ab_read = onee_softswitch_ab_read;
        softswitch_data_phase_ab_read.data = data_phase_ab_read.data;
        slot_data_phase_ab_read = data_phase_ab_read;
        // Keep the raw address boundary so a card clears its staged reply.
        // The physical tag passes legacy cycles and never gates the private bus.
        slot_data_phase_ab_read.serve_en = onee_enable_effective ?
            virtual_ab_read.serve_en : physical_ab_read.serve_en && b1_slot_select_ok;
        slot_data_phase_ab_read.data_en = onee_enable_effective ?
            virtual_ab_read.data_en : physical_ab_read.data_en && b1_slot_select_ok;
    end

    soft_switch_manager ssm(
        .clk(clk),
        .rstn(rstn[1]),
        .ramworks_en(ramworks_en_q),
        .ramworks_16mb(ramworks_16mb_q),
        .iigs_profile(iigs_ownership_active),
        .iigs_bootstrap_slot7(iigs_legacy_bootstrap_slot7),
        .iigs_boot_mask(boot_menu_iigs_external_slot_mask),
        .iigs_boot_mask_valid(boot_menu_iigs_external_slot_mask_valid),
        .iigs_native_video(native_gs_observe),
        .iigs_bank_latch(native_gs_c029[0]),
        .ab_read(softswitch_data_phase_ab_read),
        .sss(sss),
        .iigs_live_mask(iigs_live_mask),
        .iigs_live_mask_valid(iigs_live_mask_valid),
        .iigs_io_mask(iigs_io_mask),
        .iigs_rom_mask(iigs_rom_mask)
    );

    // Timing generator signals
    logic apple_bus_pulse;
    logic video_mode_50hz;
    logic video_mode_50hz_valid;
    logic set_frame_zero_pulse;
    logic set_vblank_start_pulse;
    logic apple_vblank_lock_seen_q;
    logic apple_reset_prev_q;
    logic apple_reset_release_q;
    logic apple_timing_onee_prev_q;
    logic update_pulse;
    logic [8:0] line_in_frame;
    logic [6:0] cycle_in_line;
    /* ONE//e RDVBLBAR. The //e exposes each VBL edge one native cycle
     * after the raw scanner counter, as the vTW status path models. At
     * cycle 0, classify the previous line: VBL starts at 192:1 and ends at
     * 0:1. The raw level read one cycle early against HGR vapor lock. */
    assign onee_video_vblank = (cycle_in_line == 7'd0) ?
        ((line_in_frame >= 9'd193) || (line_in_frame == 9'd0)) :
        (line_in_frame >= 9'd192);
    logic       video_mode_50hz_detected_q;
    logic       video_mode_50hz_valid_q;
    logic mouse_vblank_start_pulse;
    logic bm_vbl_cmd_pulse;   // boot ROM CMD_VBL_START (software-paced)

    assign apple_bus_pulse = ab_read.phi0_tick;
    // The physical host keeps its measured standard. ONE//e instead uses the
    // standard frozen for the current virtual session.
    assign video_mode_50hz = onee_enable_effective ?
        onee_video_50hz_active :
        (native_gs_observe ? native_gs_c02b[4] :
         (video_mode_50hz_valid_q && video_mode_50hz_detected_q));
    assign video_mode_50hz_valid = onee_enable_effective ||
                                   native_gs_observe || video_mode_50hz_valid_q;
    assign video_mode_50hz_out = video_mode_50hz;
    assign mouse_vblank_start_pulse =
        update_pulse && (line_in_frame == 9'd192) && (cycle_in_line == 7'd0);
    /* HDMI genlock heartbeat. video_timing_gen uses this pulse ONLY for
     * activity detection ("is the Apple running?"), never for phase, so it
     * must be steady whenever PHI0 ticks. The boot ROM's CMD_VBL_START used
     * to feed it directly, but a II/II+ paces that by vapor-lock at one
     * pulse per ~80-200 ms -- far outside the detector's 2-frame tolerance
     * -- so V_TOTAL flapped 1123<->1125 through the whole boot menu (monitor
     * re-lock flicker). Source it from the PL frame flywheel instead: one
     * tick per Apple frame, host-independent, and genlock now also survives
     * the boot->OS handoff instead of stepping to the standard mode. */
    assign apple_vblank_start_pulse = mouse_vblank_start_pulse;
    wire apple_reset_assert_pulse = rstn[1] && apple_reset_prev_q && !ab_read.res;
    // The physical scanner keeps running from PHI0 throughout Apple RES#.
    // Only the stand-alone virtual machine seeds frame zero on reset release.
    assign set_frame_zero_pulse =
        onee_enable_effective && apple_reset_release_q;
    // The first VBL command after FPGA reset, host clock loss, or a clock-
    // source change calibrates the phase. Physical CTRL-RESET retains it.
    // Later commands must not re-phase the Apple timing counters with raw
    // polling jitter (the genlock heartbeat no longer needs them at all).
    assign set_vblank_start_pulse =
        bm_vbl_cmd_pulse && !apple_vblank_lock_seen_q && !native_gs_observe;

    localparam logic [7:0] CARD_CTRL_REG_SLOT_ENABLE_MASK   = 8'h00;
    localparam logic [7:0] CARD_CTRL_REG_FEATURE_ENABLE_MASK = 8'h01;
    localparam logic [7:0] CARD_CTRL_REG_SOFTSW_STATE        = 8'h02;
    localparam logic [7:0] CARD_CTRL_REG_RESET_RELEASE       = 8'h03;
    localparam logic [7:0] CARD_CTRL_REG_NSC_TIME_LO         = 8'h04;
    localparam logic [7:0] CARD_CTRL_REG_NSC_TIME_HI         = 8'h05;
    localparam logic [7:0] CARD_CTRL_REG_NSC_WRITE_SEQ       = 8'h06;
    localparam logic [7:0] CARD_CTRL_REG_MENU_CHIME          = 8'h07;
    localparam logic [7:0] CARD_CTRL_REG_PHASOR_PAN_LO       = 8'h08;
    localparam logic [7:0] CARD_CTRL_REG_APPLE_RESET_STATUS  = 8'h09;
    localparam logic [7:0] CARD_CTRL_REG_PHASOR_PAN_HI       = 8'h0A;
    localparam logic [7:0] CARD_CTRL_REG_PHASOR_AUDIO        = 8'h0C;
    localparam logic [7:0] CARD_CTRL_REG_DISK2_SOUND_BASE    = 8'h10;
    localparam logic [7:0] CARD_CTRL_REG_DISK2_SOUND_CONTROL = 8'h11;
    // SuperSprite (TMS9918 VDP) PS-facing readback window.
    localparam logic [7:0] CARD_CTRL_REG_SS_REGS_LO   = 8'h40; // R0..R3
    localparam logic [7:0] CARD_CTRL_REG_SS_REGS_HI   = 8'h41; // R4..R7
    localparam logic [7:0] CARD_CTRL_REG_SS_STATUS    = 8'h42; // status/frame/switches
    localparam logic [7:0] CARD_CTRL_REG_SS_VRAM_DATA = 8'h43; // read VRAM[addr]
    localparam logic [7:0] CARD_CTRL_REG_SS_VRAM_ADDR = 8'h44; // set VRAM read addr
    localparam logic [7:0] CARD_CTRL_REG_SS_SPR_FLAGS = 8'h45; // PS sprite status
    localparam logic [7:0] CARD_CTRL_REG_ETH_ADDR     = 8'h46; // W5100S host access address
    localparam logic [7:0] CARD_CTRL_REG_ETH_DATA     = 8'h47; // W5100S host access byte
    localparam logic [7:0] CARD_CTRL_REG_ETH_CMD      = 8'h48; // bit0 go, bit1 write, bit2 release
    localparam logic [7:0] CARD_CTRL_REG_ETH_STATUS   = 8'h49; // ready/busy/done/error + read byte
    // Virtual SSC printer FIFO drain window (ssc_card in slot 1).
    localparam logic [7:0] CARD_CTRL_REG_SSC_STATUS   = 8'h4A; // [11:0] count, [16] overflow, [17] enabled
    localparam logic [7:0] CARD_CTRL_REG_SSC_HEAD     = 8'h4B; // [7:0] oldest byte, [8] valid
    localparam logic [7:0] CARD_CTRL_REG_SSC_CTRL     = 8'h4C; // bit0 pop, bit1 clear, bit2 overflow clear
    localparam logic [7:0] CARD_CTRL_REG_SSC_ACIA     = 8'h4D; // [7:0] command, [15:8] control latch
    localparam logic [7:0] CARD_CTRL_REG_VTW_WR_CHECK = 8'h36;
    localparam logic [7:0] CARD_CTRL_REG_VTW_WR_ADDR  = 8'h37;
    localparam logic [7:0] CARD_CTRL_REG_VTW_C000_CTX = 8'h38;
    localparam logic [7:0] CARD_CTRL_REG_VTW_C000_CNT = 8'h39;
    // Virtual TransWarp accelerator (vtw_core_top) control/status window.
    //   VTW_CTRL        : bit0 enable request (gated on //e or II/II+ mode),
    //                     bit1 core_run, [3:2] speed_mode (0=full, 1=divided,
    //                     2=1MHz-locked), bit4 assert Apple RES# (takeover
    //                     machine reset), bit5 II+ Apple-key synthesis,
    //                     bit6 ignore all $C074 speed-switch writes,
    //                     bit7 disable the private Disk II read shortcut,
    //                     bit8 pause the core after its current bus cycle,
    //                     [31:16] pace divider (divided mode).
    //   VTW_SHADOW_ADDR : 18-bit shadow port-B pointer; writing it also
    //                     fetches that byte for VTW_SHADOW_DATA reads.
    //   VTW_SHADOW_DATA : write = store byte at pointer, pointer++ and
    //                     refetch (boot ROM copy is one pointer write then a
    //                     byte stream); read = last fetched byte.
    //   VTW_SHADOW_DATA4: write = queue four little-endian bytes.
    //   VTW_SHADOW_DATA4_STATUS: {ready,busy,accepted_count[29:0]}.
    //   VTW_SHADOW_READ4: write bit0 = fetch four bytes and advance.
    //   VTW_SHADOW_READ4_DATA: last fetched little-endian word.
    //   VTW_SHADOW_READ4_STATUS: {ready,busy,completed_count[29:0]}.
    //   VTW_SYNC_CMD    : [15:0] Apple address, [23:16] write data, [24]
    //                     rw (1=read). Write issues one real bus cycle via
    //                     the vTW engine; honored only while the core is
    //                     held (core_run=0) -- the boot-time ROM copy path.
    //   VTW_SYNC_STATUS : [7:0] read data, [8] busy, [9] done (sticky,
    //                     cleared by the next VTW_SYNC_CMD write).
    //   VTW_STATUS      : [1:0] $C074 state, [2] bus owned, [3] effective
    //                     enable, [4] core_run echo, [31:16] core PC.
    localparam logic [7:0] CARD_CTRL_REG_VTW_CTRL        = 8'h70;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SHADOW_ADDR = 8'h71;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SHADOW_DATA = 8'h72;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SYNC_CMD    = 8'h73;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SYNC_STATUS = 8'h74;
    localparam logic [7:0] CARD_CTRL_REG_VTW_STATUS      = 8'h75;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CNT_CORE    = 8'h76;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CNT_BUS     = 8'h77;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CNT_POSTED  = 8'h78;
    localparam logic [7:0] CARD_CTRL_REG_VTW_POST_STATS  = 8'h79;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CNT_INVALID = 8'h7A;
    //   VTW_LAST_SYNC   : [15:0] address, [23:16] data, [24] rw of the
    //                     last completed vTW bus cycle (bench forensics).
    //   VTW_CXXX_RING_* : last eight $C1xx-$CFFF bus cycles, two 16-bit
    //                     addresses per register, newest first.
    localparam logic [7:0] CARD_CTRL_REG_VTW_LAST_SYNC   = 8'h7B;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CXXX_RING0  = 8'h7C;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CXXX_RING1  = 8'h7D;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CXXX_RING2  = 8'h7E;
    localparam logic [7:0] CARD_CTRL_REG_VTW_CXXX_RING3  = 8'h7F;
    // Event-frozen vTW forensic trace (`busdbg clear` re-arms).
    localparam logic [7:0] CARD_CTRL_REG_VTW_TRACE_STATUS = 8'h80;
    localparam logic [7:0] CARD_CTRL_REG_VTW_BUS_FAULTS   = 8'h81;
    localparam logic [7:0] CARD_CTRL_REG_VTW_IO_TRACE0    = 8'h82;
    localparam logic [7:0] CARD_CTRL_REG_VTW_PC_TRACE0    = 8'h92;
    // CPU0 video-post injection: PUSH={8'b0,data[7:0],addr[15:0]}.
    // STATUS={ready,accepted_count[30:0]}; each accepted PUSH increments it.
    localparam logic [7:0] CARD_CTRL_REG_VTW_POST_PUSH     = 8'h9A;
    localparam logic [7:0] CARD_CTRL_REG_VTW_POST_STATUS   = 8'h9B;
    // RamWorks flush+hold: bit0 freezes the vTW core and flushes its line
    // cache; bit1 releases the frozen core after the PS-DMA copy.
    // STATUS={busy,held,count[29:0]}.
    localparam logic [7:0] CARD_CTRL_REG_VTW_RW_FLUSH      = 8'h9C;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SHADOW_DATA4  = 8'h9D;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SHADOW_DATA4_STATUS = 8'h9E;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SHADOW_READ4 = 8'h9F;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SHADOW_READ4_DATA = 8'hA0;
    localparam logic [7:0] CARD_CTRL_REG_VTW_SHADOW_READ4_STATUS = 8'hA1;
    // A2 belongs to ONE//e video. TURBO counters use the next eight words.
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF0 = 8'hA3;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF1 = 8'hA4;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF2 = 8'hA5;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF3 = 8'hA6;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF4 = 8'hA7;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF5 = 8'hA8;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF6 = 8'hA9;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF7 = 8'hAA;
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF8 = 8'hB8;  // prefetched completions
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF9  = 8'hC2;  // clocks in a bus step
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF10 = 8'hC3;  // bus steps
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF11 = 8'hC4;  // clocks in a slowdown window
    localparam logic [7:0] CARD_CTRL_REG_TURBO_PERF12 = 8'hC5;  // bus steps in $C0xx
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG0 = 8'hB9;  // full video drains
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG1 = 8'hBA;  // clocks in a drain
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG2 = 8'hBB;  // clocks with the record queue full
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG3 = 8'hBC;  // ARM holds
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG4 = 8'hBD;  // clocks in an ARM hold
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG5 = 8'hBE;  // waits for the record queue
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG6 = 8'hBF;  // longest of those waits, clocks
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG7 = 8'hC0;  // longest drain, clocks
    localparam logic [7:0] CARD_CTRL_REG_VIDEO_DIAG8 = 8'hC1;  // video records to the renderer
    localparam logic [7:0] CARD_CTRL_REG_VTW_KEYBOARD = 8'hD0;
    localparam logic [7:0] CARD_CTRL_REG_VTW_JOYSTICK_PADDLES = 8'hAB;
    localparam logic [7:0] CARD_CTRL_REG_VTW_JOYSTICK_CONTROL = 8'hAC;
    localparam logic [7:0] CARD_CTRL_REG_SLOT2_CONTROL = 8'hAD;
    localparam logic [7:0] CARD_CTRL_REG_SLOT2_STATE_LO = 8'hAE;
    localparam logic [7:0] CARD_CTRL_REG_SLOT2_STATE_HI = 8'hAF;
    localparam logic [7:0] CARD_CTRL_REG_VTW_COPY_SOURCE = 8'hB0;
    localparam logic [7:0] CARD_CTRL_REG_VTW_COPY_DEST = 8'hB1;
    localparam logic [7:0] CARD_CTRL_REG_VTW_COPY_LENGTH = 8'hB2;
    localparam logic [7:0] CARD_CTRL_REG_VTW_COPY_COMMAND = 8'hB3;
    localparam logic [7:0] CARD_CTRL_REG_VTW_COPY_COMPLETED = 8'hB4;
    localparam logic [7:0] CARD_CTRL_REG_VTW_COPY_CAPS = 8'hB5;
    localparam logic [7:0] CARD_CTRL_REG_IIGS_LIVE_SLOTS = 8'hB6;
    localparam logic [7:0] CARD_CTRL_REG_IIGS_POLICY = 8'hB7;
    //   VTW_C0_RING_*   : last eight $C00x/$C01x soft-switch cycles with
    //                     latched data ({rw,addr[4:0],data[7:0]} x2/reg).
    localparam logic [7:0] CARD_CTRL_REG_VTW_C0_RING0    = 8'h6C;
    localparam logic [7:0] CARD_CTRL_REG_VTW_C0_RING1    = 8'h6D;
    localparam logic [7:0] CARD_CTRL_REG_VTW_C0_RING2    = 8'h6E;
    localparam logic [7:0] CARD_CTRL_REG_VTW_C0_RING3    = 8'h6F;
    // Per-region slowdown config: [8:0] region enables, [31:16] duration.
    localparam logic [7:0] CARD_CTRL_REG_VTW_SLOWDOWN    = 8'h6B;
    localparam int unsigned CARD_CTRL_FEATURE_NSC_ENABLE_BIT = 0;
    localparam int unsigned CARD_CTRL_FEATURE_SS_ENABLE_BIT  = 1;
    localparam int unsigned CARD_CTRL_FEATURE_SSC_ENABLE_BIT = 2;
    localparam int unsigned CARD_CTRL_DISK2_SOUND_EVENT_SHIFT = 16;
    localparam logic [31:0] CARD_CTRL_DISK2_SOUND_EVENT_MASK  = 32'h000F_0000;
    localparam logic [31:0] CARD_CTRL_ETH_CMD_GO              = 32'h0000_0001;
    localparam logic [31:0] CARD_CTRL_ETH_CMD_WRITE           = 32'h0000_0002;
    localparam logic [31:0] CARD_CTRL_ETH_STATUS_READY        = 32'h0000_0001;
    localparam logic [31:0] CARD_CTRL_ETH_STATUS_BUSY         = 32'h0000_0002;
    localparam logic [31:0] CARD_CTRL_ETH_STATUS_DONE         = 32'h0000_0004;
    localparam logic [31:0] CARD_CTRL_ETH_STATUS_ERROR        = 32'h0000_0008;
    localparam logic [31:0] RESET_RELEASE_CPU0_READY         = 32'h0000_0001;
    localparam logic [31:0] RESET_RELEASE_CPU1_READY         = 32'h0000_0002;
    localparam logic [31:0] RESET_RELEASE_READY_MASK =
        RESET_RELEASE_CPU0_READY | RESET_RELEASE_CPU1_READY;
    // No optional slot is enabled at reset. This matches the PS reset mask
    // and the config-menu defaults; the PS enables slots from saved settings.
    localparam logic [31:0] CARD_CTRL_SLOT_ENABLE_RESET      = 32'h0000_0000;
    localparam logic [31:0] CARD_CTRL_SLOT_ENABLE_VALID_MASK = 32'h0000_007E;
    localparam logic [31:0] CARD_CTRL_SLOT_ENABLE_REQUIRED   = 32'h0000_0080;
    // Top byte holds SSI1/SSI0 pan: hard right / hard left. AY pan is unchanged.
    localparam logic [55:0] PHASOR_PAN_RESET                 = 56'hF05B5B5B5B5B5B;
    // Signed bits 31:27 set SSI gain in dB; start at 0 dB.
    localparam logic [31:0] PHASOR_AUDIO_RESET               = 32'h0204_0000;

    function automatic logic [31:0] card_slot_enable_normalize(input logic [31:0] value);
        card_slot_enable_normalize =
            (value & CARD_CTRL_SLOT_ENABLE_VALID_MASK) | CARD_CTRL_SLOT_ENABLE_REQUIRED;
    endfunction

    wire onee_video_config_write = as_client.awvalid &&
        (as_common.awaddr == CARD_CTRL_REG_ONEE_VIDEO) && as_common.wstrb[0];

    onee_video_standard_ctrl onee_video_standard_ctrl_i (
        .clk            (clk),
        .resetn         (rstn[1]),
        .enabled        (onee_enable_effective),
        // This resolved line includes both onee_warm_reset_ctrl and vTW's
        // ab_write.assert_res cold-reset path.
        .virtual_res_n  (virtual_ab_read.res),
        .write_valid    (onee_video_config_write),
        .write_50hz     (as_common.wdata[0]),
        .desired_50hz   (onee_video_50hz_desired),
        .active_50hz    (onee_video_50hz_active)
    );

    logic [31:0] card_slot_enable_mask_q =
        CARD_CTRL_SLOT_ENABLE_RESET | CARD_CTRL_SLOT_ENABLE_REQUIRED;
    logic [31:0] card_feature_enable_mask_q = 32'h0000_0000;
    logic [31:0] reset_release_ready_q = 32'h0000_0000;
    logic menu_chime_start_q = 1'b0;
    logic [55:0] phasor_pan_q = PHASOR_PAN_RESET;
    logic [31:0] phasor_audio_q = PHASOR_AUDIO_RESET;
    logic [15:0] eth_host_addr_q = 16'h0000;
    logic [7:0]  eth_host_wdata_q = 8'h00;
    logic [7:0]  eth_host_rdata_q = 8'h00;
    logic        eth_host_req_pulse = 1'b0;
    logic        eth_host_release_pulse = 1'b0;
    logic        eth_host_write_q = 1'b0;
    logic        eth_host_busy_q = 1'b0;
    logic        eth_host_done_q = 1'b0;
    logic        eth_host_error_q = 1'b0;
    logic [7:0]  eth_host_seq_q = 8'h00;
    logic        eth_host_ready;
    logic        eth_host_done;
    logic        eth_host_error;
    logic [7:0]  eth_host_rdata;
    logic        ssc_tx_pop_pulse = 1'b0;
    logic        ssc_tx_clear_pulse = 1'b0;
    logic        ssc_tx_ovf_clear_pulse = 1'b0;
    logic [11:0] ssc_tx_count;
    logic [7:0]  ssc_tx_head;
    logic        ssc_tx_head_valid;
    logic        ssc_tx_overflow;
    logic [7:0]  ssc_acia_command;
    logic [7:0]  ssc_acia_control;
    logic [31:0] disk2_sound_sample_base_q = 32'h0000_0000;
    logic [31:0] disk2_sound_control_q = 32'h0000_0000; // bit 0 enable, [11:8] volume 0..10
    Axi3_read_if #(.ADDR_WIDTH(32), .DATA_WIDTH(64)) disk2_sound_read();
    localparam logic [63:0] NSC_TIME_RESET =
        {8'h26, 8'h01, 8'h01, 8'h01, 8'h00, 8'h00, 8'h00, 8'h00};
    logic [63:0] nsc_time_shadow_q = NSC_TIME_RESET;
    logic [63:0] nsc_time_bcd_q = NSC_TIME_RESET;
    logic [31:0] nsc_write_seq_q = 32'h0000_0000;
    logic [7:0] apple_reset_seq_q = 8'h00;
    logic [13:0] ss_vram_addr_q = 14'd0;    // PS-set VRAM read address
    logic        ss_status_write_q;
    logic [6:0]  ss_status_flags_q = 7'd0;  // PS-set sprite status flags

    /* The boot ROM reports machine and IIgs slot ownership straight to the
     * PL. These are safety facts, not PS policy: raw MMIO writes cannot make
     * an unknown host or an IIgs eligible for INH or bus mastering. */
    logic [3:0] boot_menu_machine_id;
    wire [1:0] boot_menu_oa_sample;
    logic       boot_menu_machine_id_fault;
    logic       boot_menu_iigs_policy_fault;
    logic [2:0] boot_menu_slot;
    logic       boot_menu_slot_valid;
    logic [1:0] machine_mode_q;
    logic       machine_m2sel_active_high;
    logic [1:0] machine_mode_effective;
    logic       machine_m2sel_active_high_safe;
    logic       machine_identity_fault;
    logic       machine_identity_fault_q;
    logic       machine_identity_reported;
    logic       machine_identity_legacy;
    logic       machine_identity_iigs;
    logic [7:0] physical_slot_allowed_mask;
    logic       machine_inh_allowed;
    logic       machine_gs_m2_qualify;
    logic       machine_is_iiplus;
    logic       decoded_machine_legacy;
    logic       decoded_machine_iigs;
    logic       decoded_machine_iiplus;
    logic [7:0] decoded_physical_slot_mask;

    apple_machine_safety_policy apple_machine_safety_policy_i (
        .locked_machine_id             (boot_menu_machine_id),
        .machine_id_fault              (boot_menu_machine_id_fault),
        .iigs_slot_policy_fault        (boot_menu_iigs_policy_fault),
        .iigs_external_slot_mask       (iigs_live_mask),
        .iigs_external_slot_mask_valid (iigs_live_mask_valid),
        .requested_machine_mode        (machine_mode_q),
        .requested_m2sel_active_high   (machine_m2sel_active_high),
        .machine_identity_reported     (machine_identity_reported),
        .machine_identity_legacy       (decoded_machine_legacy),
        .machine_identity_iigs         (decoded_machine_iigs),
        .machine_identity_fault        (machine_identity_fault),
        .physical_slot_allowed_mask    (decoded_physical_slot_mask),
        .machine_inh_allowed           (),
        .machine_gs_m2_qualify         (machine_gs_m2_qualify),
        .machine_is_iiplus             (decoded_machine_iiplus),
        .effective_machine_mode        (machine_mode_effective),
        .effective_m2sel_active_high   (
            machine_m2sel_active_high_safe)
    );

    wire pad_identity_iigs;
    apple_machine_policy_latch apple_machine_policy_latch_i (
        .clk(clk), .resetn(rstn[1]), .host_policy_resetn(rstn[2]),
        .onee_enable_effective(onee_enable_effective),
        .machine_id_fault(boot_menu_machine_id_fault),
        .iigs_slot_policy_fault(boot_menu_iigs_policy_fault),
        .decoded_legacy(decoded_machine_legacy),
        .decoded_iigs(decoded_machine_iigs),
        .decoded_iiplus(decoded_machine_iiplus),
        .decoded_slot_mask(decoded_physical_slot_mask),
        .machine_identity_legacy(machine_identity_legacy),
        .machine_identity_iigs(machine_identity_iigs),
        .pad_identity_iigs(pad_identity_iigs),
        .machine_is_iiplus(machine_is_iiplus),
        .physical_slot_allowed_mask(physical_slot_allowed_mask)
    );
    assign machine_inh_allowed = machine_identity_legacy;
    always_ff @(posedge clk) begin
        machine_identity_fault_q <= rstn[2] && machine_identity_fault;
        iigs_ownership_q <= rstn[2] && iigs_ownership_active;
    end
    assign iigs_ownership_active = machine_identity_iigs &&
        !physical_bus_isolate && !board_park_request && !machine_identity_fault_q;
    assign native_gs_observe = iigs_ownership_active;
    assign native_gs_active = native_gs_observe && video_state_valid;
    assign iigs_legacy_bootstrap_slot7 = machine_identity_iigs && !iigs_live_mask_valid;
    // Faults stop the physical pins immediately. Internal card policy is
    // registered so a fault does not traverse every card and the arbiter
    // before reaching the direction pins. Keep the power-up RESET hold
    // independent of the fabric resets while both PS cores start.
    wire physical_bus_fault_isolate = physical_bus_isolate ||
        boot_menu_machine_id_fault || boot_menu_iigs_policy_fault;

    // Use the same write, clear priority and clock edge for the request
    // and each isolation copy. Only bit 0 of the low byte accepts writes.
    wire onee_request_write = as_client.awvalid &&
        as_common.awaddr == CARD_CTRL_REG_ONEE && as_common.wstrb[0];
    wire onee_request_next = rstn[3] && !onee_activity_lockout &&
        (onee_request_write ? as_common.wdata[0] : onee_request_q);
    wire onee_pad_next = onee_request_next || onee_isolation_state_next;
    (* DONT_TOUCH = "TRUE" *) logic onee_addr_q = 1'b0;
    (* DONT_TOUCH = "TRUE" *) logic onee_data_q = 1'b0;
    (* DONT_TOUCH = "TRUE" *) logic onee_dma_q = 1'b0;
    (* DONT_TOUCH = "TRUE" *) logic onee_rdy_q = 1'b0;
    // Keep the guard's request/select/hold OR off the bus arbitration and
    // vTW Disk II paths. Sampling physical_bus_isolate here would be late.
    (* DONT_TOUCH = "TRUE" *) logic onee_bus_q = 1'b0;
    (* DONT_TOUCH = "TRUE" *) logic onee_vtw_q = 1'b0;
    always_ff @(posedge clk) begin
        onee_request_q <= onee_request_next;
        onee_addr_q <= onee_pad_next;
        onee_data_q <= onee_pad_next;
        onee_dma_q <= onee_pad_next;
        onee_rdy_q <= onee_pad_next;
        onee_bus_q <= onee_pad_next;
        onee_vtw_q <= onee_pad_next;
    end

    // Keep every fault, reset and board inhibit live between clock edges.
    wire policy_inhibit = boot_menu_machine_id_fault || boot_menu_iigs_policy_fault ||
        !rstn[1] || !rstn[2];
    wire pad_inhibit = policy_inhibit || board_pad_isolate;
    wire physical_bus_output_isolate = onee_bus_q || pad_inhibit;
    // The address LUT takes the board inhibit on its own input.
    wire addr_isolate = onee_addr_q || policy_inhibit;
    wire data_isolate = onee_data_q || pad_inhibit;
    wire dma_isolate  = onee_dma_q  || pad_inhibit;
    wire rdy_isolate  = onee_rdy_q  || pad_inhibit;
    assign board_parked = board_park_request &&
        (!board_b1_valid || b1_dmao_enable);

    wire card_slot1_enable = card_slot_enable_mask_q[1];
    wire card_slot2_enable = card_slot_enable_mask_q[2];
    wire card_slot4_enable = card_slot_enable_mask_q[4];
    wire card_slot5_enable = card_slot_enable_mask_q[5];
    wire card_slot6_enable = card_slot_enable_mask_q[6];
    // A GS C02D write closes the affected bus windows. It does not
    // reset an enabled card or stop its private clocks and memory.
    wire iigs_virtual_cards_enabled = machine_identity_iigs &&
        iigs_live_mask_valid;
    wire [7:0] card_host_enable_mask = iigs_virtual_cards_enabled ?
        8'hF6 : physical_slot_allowed_mask;
    wire card_slot1_bus_enable = card_slot1_enable &&
        (onee_enable_effective || card_host_enable_mask[1]);
    wire card_slot2_bus_enable = card_slot2_enable &&
        (onee_enable_effective || card_host_enable_mask[2]);
    wire card_slot4_bus_enable = card_slot4_enable &&
        (onee_enable_effective || card_host_enable_mask[4]);
    wire card_slot5_bus_enable = card_slot5_enable &&
        (onee_enable_effective || card_host_enable_mask[5]);
    wire card_slot6_bus_enable = card_slot6_enable &&
        (onee_enable_effective || card_host_enable_mask[6]);
    wire card_slot7_bus_enable = onee_enable_effective ||
                                 card_host_enable_mask[7];
    apple_slot7_cycle_guard slot7_cycle_guard (
        .confirmed_gs(iigs_ownership_q),
        .ab_read_in(slot_data_phase_ab_read), .ab_read_out(slot7_cycle_read)
    );

    wire physical_slot7_io_read =
        physical_ab_read.cycle_valid && physical_ab_read.rw &&
        (physical_ab_read.addr[15:4] == 12'hC0F) &&
        !physical_ab_read.devsel_n;
    // Latch the qualified read until the end of its data phase.
    logic iigs_reply_select_q;
    always_ff @(posedge clk) begin
        if (!(rstn[2] && iigs_ownership_active) || !physical_ab_read.res ||
            physical_sample_early_en || physical_ab_read.addr_en ||
            !physical_ab_read.phi0)
            iigs_reply_select_q <= 1'b0;
        else if (physical_ab_read.serve_en)
            iigs_reply_select_q <= physical_ab_read.rw &&
                |(iigs_late_slot & 8'hF6);
    end
    wire iigs_slave_select_ok = !iigs_ownership_q ||
        (iigs_reply_select_q && physical_ab_read.res);
    logic sampled_iosel_n, sampled_iostrb_n, sampled_devsel_n;
    // A boot-menu C7 probe can be the first access after configuration.
    // The boot card checks C8 ownership and requires entry before commands.
    wire b1_bootstrap_slot7 = !machine_identity_reported || iigs_legacy_bootstrap_slot7;
    wire [7:1] b1_runtime_virtual_slots =
        (machine_identity_legacy || iigs_virtual_cards_enabled) ?
            card_host_enable_mask[7:1] &
            (card_slot_enable_mask_q[7:1] |
             {6'b0, card_feature_enable_mask_q[CARD_CTRL_FEATURE_SSC_ENABLE_BIT]}) : '0;
    logic [7:1] b1_virtual_slots = '0;
    always_ff @(posedge clk)
        b1_virtual_slots <= b1_runtime_virtual_slots | {b1_bootstrap_slot7, 6'b0};
    wire b1_internal_cn = sss.sw_intcxrom ||
        (physical_sample_addr[10:8] == 3'd3 && !sss.sw_slotc3rom);
    apple_b1_slot_decode b1_slot_decode (
        .clk(clk),
        .board_b1(board_b1_valid),
        .enabled(board_b1_valid && !physical_bus_output_isolate),
        .apple_reset_n(physical_ab_read.res),
        .sample_en(physical_sample_late_en && physical_ab_read.cycle_valid),
        .address(physical_sample_addr),
        .iosel_n(sampled_iosel_n),
        .iostrb_n(sampled_iostrb_n),
        .devsel_n(sampled_devsel_n),
        .host_unknown(!machine_identity_reported),
        .internal_cn(b1_internal_cn),
        .internal_c8(sss.sw_intcxrom || sss.c8_internal_rom),
        .virtual_slots(b1_virtual_slots),
        .expansion_claim(sss.io_select[7:1]),
        .slot_expansion_claim(b1_expansion_claim),
        .selected(b1_slot_select_ok)
    );
    wire physical_slave_select_ok = iigs_slave_select_ok && b1_slot_select_ok;
    globals::SoftSwitchState slot_sss;
    always_comb begin
        slot_sss = sss;
        if (!onee_enable_effective)
            slot_sss.io_select = {b1_expansion_claim, 1'b0};
    end
    // Pending device IRQs stay asserted across unrelated Apple accesses.
    wire physical_irq_allowed = machine_identity_legacy ||
        iigs_virtual_cards_enabled;
    apple_iigs_slot_access iigs_slot_access_i (
        .clk(clk),
        .resetn(rstn[2] && iigs_ownership_active),
        .ab_read(physical_ab_read),
        .sample_addr(physical_sample_addr),
        .sample_early_en(physical_sample_early_en),
        .sample_late_en(physical_sample_late_en),
        .io_mask(iigs_io_mask),
        .rom_mask(iigs_rom_mask),
        .c8_owner(sss.c8_select),
        .early_slot(iigs_early_slot),
        .late_slot(iigs_late_slot),
        .data_slot(iigs_data_slot),
        .reply_slot(iigs_reply_slot)
    );
    assign iigs_bus_permissions = {
        machine_identity_fault_q && !onee_enable_effective,
        iigs_ownership_q, iigs_early_slot, iigs_late_slot,
        iigs_data_slot, iigs_reply_slot
    };
    logic onee_slot7_cold_scan_q;
    wire onee_slot7_cards_visible =
        !onee_enable_effective || !onee_slot7_cold_scan_q;

    // A stand-alone Enhanced //e scans down from slot 7. SmartPort must be
    // visible on its first $C7xx probe. Hide slot 7 only for a selected Disk
    // II boot, then release it as soon as the scan reaches $C6xx.
    onee_cold_slot_scan onee_cold_slot_scan_i (
        .clk         (clk),
        .resetn      (rstn[1]),
        .enabled     (onee_enable_effective),
        .manual_enable_request(onee_request_q),
        .boot_target_disk2(
            configured_boot_target_disk2 && card_slot6_enable),
        .warm_reset_active(onee_warm_reset_active),
        .ab_read     (ab_read),
        .session_boot_target_disk2(onee_boot_target_disk2),
        .slot7_hidden(onee_slot7_cold_scan_q)
    );

    // SuperSprite hardware and software require slot 7, which is also the
    // SmartPort slot. The saved feature choice normally gates off SmartPort,
    // except when a SmartPort-selected ONE//e session owns that slot.
    wire card_supersprite_enable =
        card_feature_enable_mask_q[CARD_CTRL_FEATURE_SS_ENABLE_BIT];
    // A SmartPort-selected ONE//e session owns slot 7 even when the saved
    // physical-host profile enables SuperSprite. A Disk II session keeps the
    // saved SuperSprite-vs-SmartPort policy after its $C600 scan completes.
    wire onee_smartport_boot_owner =
        onee_enable_effective && !onee_boot_target_disk2;
    wire no_slot_clock_enabled =
        card_feature_enable_mask_q[CARD_CTRL_FEATURE_NSC_ENABLE_BIT];
    /* The SSC shares slot 1 with the Uthernet II (disjoint decode), so it
     * enables through its own feature bit instead of the slot mask. */
    wire card_ssc_enable =
        card_feature_enable_mask_q[CARD_CTRL_FEATURE_SSC_ENABLE_BIT];
    wire card_ssc_bus_enable = card_ssc_enable &&
        (onee_enable_effective || card_host_enable_mask[1]);
    logic slot2_mouse_selected;
    logic slot2_phasor_selected;
    logic phasor_location2;
    logic phasor_location2_q = 1'b0;
    // A move blocks access immediately and resets the card at the next edge.
    always_ff @(posedge clk)
        phasor_location2_q <= phasor_location2;
    wire phasor_slot4_enabled = card_slot4_bus_enable && !phasor_location2;
    wire phasor_enabled_now = rstn[2] &&
        (phasor_location2 ? (card_slot2_bus_enable && slot2_phasor_selected) :
                            phasor_slot4_enabled);
    // Register the card's own enable, as for slot 5. It keeps the slot
    // policy decode off the card logic and off its IRQ path into the vTW
    // core. apple_bus_client_policy_gate still removes every Phasor output
    // from the physical bus in the same clock when policy disables it.
    // A location move still blocks access in the same clock.
    logic phasor_enabled_q;
    always_ff @(posedge clk) begin
        phasor_enabled_q <= phasor_enabled_now;
    end
    wire phasor_enabled = phasor_enabled_q &&
                          (phasor_location2_q == phasor_location2);
    wire [7:0] no_slot_clock_configured_slots =
        ((card_slot2_bus_enable && (slot2_mouse_selected || slot2_phasor_selected)) ?
            8'h04 : 8'h00) |
        (phasor_slot4_enabled ? 8'h10 : 8'h00) |
        (card_slot6_bus_enable ? 8'h40 : 8'h00) |
        ((onee_slot7_cards_visible && card_slot7_bus_enable) ?
            8'h80 : 8'h00);
    // Registered: the mask gates every No-Slot-Clock strobe.
    logic [7:0] no_slot_clock_slot_mask = 8'h00;
    always_ff @(posedge clk) begin
        no_slot_clock_slot_mask <= iigs_ownership_q ?
            (no_slot_clock_configured_slots & iigs_rom_mask) :
            no_slot_clock_configured_slots;
    end
    // The PS normally releases RESET after 10 ms. The high bit drops
    // on overflow after 2^22 fabric clocks (~31 ms) if CPU0 stalls.
    logic [22:0] gs_reset_timer_q = '0;
    wire gs_reset_hold_q = gs_reset_timer_q[22];
    wire card_reset_request = ab_write_arb.assert_res || gs_reset_hold_q;
    wire apple_reset_release =
        (reset_release_ready_q & RESET_RELEASE_READY_MASK) == RESET_RELEASE_READY_MASK;
    /* A2CTRL.RESET is the sole card-generated RESET assertion path. Merge
     * every virtual-card request with the power-up/boot hold so RESET uses
     * the populated open-collector transistor on every Apple model. The
     * separate A2FPGA.RESET lane remains an input observer. */
    assign apple_reset_n_out = board_id_valid && !board_park_request &&
        (physical_bus_fault_isolate ||
         (apple_reset_release && !card_reset_request));
    assign menu_chime_start = menu_chime_start_q;
    logic smartport_active;
    logic disk2_active;
    logic disk2_active_timing_q;
    logic vtw_core_run_eff_q;
    logic vtw_disk2_boot_scan_q;
    /* Slot-7 ownership may change through PS control or ONE//e boot state.
     * Sample it at the address boundary and hold it for the whole Apple
     * cycle. The address strobe sees the new policy at once; all later phase
     * strobes use the saved choice. This prevents a response owner from
     * disappearing between serve_en and data_en. */
    wire vtw_smartport_visible_desired =
        (!card_supersprite_enable || onee_smartport_boot_owner) &&
        (onee_enable_effective || smartport_active) &&
        !vtw_disk2_boot_scan_q &&
        onee_slot7_cards_visible && card_slot7_bus_enable;
    wire supersprite_visible_desired =
        card_supersprite_enable && !onee_smartport_boot_owner &&
        (onee_enable_effective || smartport_active) &&
        onee_slot7_cards_visible && card_slot7_bus_enable;
    /* LINTXT remains accessible when another slot boots. This grants only
     * selected C0F I/O, not SmartPort ROM/FIFO or boot-command ownership. */
    wire slot7_overlay_devsel_visible =
        !onee_enable_effective && !machine_identity_reported &&
        !machine_identity_fault_q && !boot_menu_slot_valid &&
        !card_supersprite_enable;
    logic vtw_smartport_visible_q;
    logic supersprite_visible_q;
    wire vtw_smartport_visible = ab_read.addr_en
        ? vtw_smartport_visible_desired : vtw_smartport_visible_q;
    // SuperSprite first uses the bus at serve_en. The address latch
    // already holds this cycle's owner by then, on either bus.
    wire supersprite_bus_visible = supersprite_visible_q;

    always_ff @(posedge clk) begin
        if (!rstn[1]) begin
            vtw_smartport_visible_q <= 1'b0;
            supersprite_visible_q   <= 1'b0;
        end else if (ab_read.addr_en) begin
            vtw_smartport_visible_q <= vtw_smartport_visible_desired;
            supersprite_visible_q   <= supersprite_visible_desired;
        end
    end

    /* Keep the proven physical-output policy separate from the ONE//e card
     * input gate. Physical outputs are isolated in ONE//e, while the input
     * gate makes Slot 6 OFF stop all new Disk II activity. */
    wire disk2_bus_visible =
        onee_enable_effective ||
        (card_slot6_bus_enable && disk2_active_timing_q);
    wire disk2_card_enabled =
        card_slot6_bus_enable &&
        (onee_enable_effective || disk2_active_timing_q);
    wire disk2_live_handoff_serve =
        !onee_enable_effective && card_slot6_bus_enable && disk2_active &&
        !disk2_active_timing_q;
    logic vtw_disk2_active;
    logic vtw_d2_req_valid;
    logic [3:0] vtw_d2_req_addr;
    logic vtw_d2_req_ready;
    logic vtw_d2_resp_valid;
    logic [7:0] vtw_d2_resp_rdata;
    logic vtw_d2_cycle_tick;
    logic [3:0] vtw_d2_cycle_ticks;
    logic vtw_d2_native_cycle_active;
    logic vtw_d2_time_ready, vtw_d2_cache_time_ready;
    logic vtw_d2_write_timing_active;
    logic disk2_sound_spinning;
    logic [7:0] disk2_sound_qtrack;
    logic [3:0] disk2_sound_event;
    logic [7:0] disk2_sound_seek_start_qtrack;
    logic [7:0] disk2_sound_seek_distance;
    logic [3:0] disk2_menu_sound_event_q;
    wire [21:0] current_softswitch_state = {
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

    always_ff @(posedge clk) begin
        if (!rstn[1]) begin
            apple_reset_prev_q          <= 1'b1;
            apple_reset_release_q       <= 1'b0;
            apple_vblank_lock_seen_q    <= 1'b0;
            apple_timing_onee_prev_q    <= 1'b0;
        end else begin
            // Apple RES# is not a PSRAM coherency boundary. Cache contents
            // remain valid across CTRL+RESET.
            apple_reset_release_q     <= !apple_reset_prev_q && ab_read.res;
            apple_reset_prev_q <= ab_read.res;
            apple_timing_onee_prev_q <= onee_enable_effective;

            // Clock loss or a clock-source change needs a fresh phase lock.
            // The physical activity guard stays active throughout CTRL-RESET
            // because the motherboard clocks keep running. Its quiet state
            // lets a host power cycle recalibrate without resetting the FPGA.
            if ((onee_enable_effective != apple_timing_onee_prev_q) ||
                (!onee_enable_effective && onee_activity_quiet) ||
                (onee_enable_effective && !ab_read.res)) begin
                apple_vblank_lock_seen_q <= 1'b0;
            end else if (set_vblank_start_pulse) begin
                apple_vblank_lock_seen_q <= 1'b1;
            end
        end
    end

    /* Physical host standard from the PHI0 line period, with a 64-line
     * flip hysteresis: one phantom or missing PHI0 edge must not step the
     * HDMI mode (video_timing_gen latches this at every frame end). */
    apple_video_standard_detect apple_video_standard_detect_i (
        .clk(clk),
        .resetn(rstn[1]),
        .apple_bus_pulse(apple_bus_pulse),
        .video_mode_50hz(video_mode_50hz_detected_q),
        .video_mode_valid(video_mode_50hz_valid_q)
    );

    apple_timing_gen apple_timing_gen_i (
        .clk(clk),
        .resetn(rstn[1]),
        .apple_bus_pulse(apple_bus_pulse),
        .video_mode_50hz(video_mode_50hz),
        .update_pulse(legacy_timing_update),
        .line_in_frame(legacy_timing_line),
        .cycle_in_line(legacy_timing_cycle),
        .set_frame_zero_pulse(set_frame_zero_pulse),
        .set_vblank_start_pulse(set_vblank_start_pulse)
    );
    apple_iigs_video_timing iigs_timing_i (
        .clk(clk),
        .resetn(rstn[1]),
        .enabled(native_gs_observe),
        .ab_read(physical_ab_read),
        .video_seed_write(video_seed_write), .video_seed(video_seed),
        .c022(native_gs_c022),
        .c029(native_gs_c029),
        .c02b(native_gs_c02b),
        .border(native_gs_border),
        .phase_locked(native_gs_phase_locked),
        .update_pulse(native_gs_tick),
        .line_in_frame(native_gs_line),
        .cycle_in_line(native_gs_cycle)
    );
    assign update_pulse = native_gs_observe ? native_gs_tick : legacy_timing_update;
    assign line_in_frame = native_gs_observe ? native_gs_line : legacy_timing_line;
    assign cycle_in_line = native_gs_observe ? native_gs_cycle : legacy_timing_cycle;

    /* psram_simple owns the physical PSRAM command interface. */
    logic        mc_psram_valid;
    logic        mc_psram_ready;
    logic [7:0]  mc_psram_cmd;
    logic [23:0] mc_psram_addr;
    logic [63:0] mc_psram_wdata;
    logic        mc_psram_rvalid;
    logic [63:0] mc_psram_rdata;

    // PS DMA line interface, driven by apple_dma_engine.
    logic [20:0] mc_dma_line_addr;
    logic        mc_dma_rw;
    logic [63:0] mc_dma_wdata;
    logic        mc_dma_valid;
    logic        mc_dma_ready;
    logic [63:0] mc_dma_rdata;
    logic        mc_dma_rvalid;
    logic [20:0] legacy_dma_line_addr;
    logic        legacy_dma_rw, legacy_dma_valid;
    logic [63:0] legacy_dma_wdata;
    logic        legacy_dma_req_ready;
    logic        vtw_copy_busy, vtw_copy_done, vtw_copy_error, vtw_copy_aborted;
    logic        vtw_copy_ps_valid, vtw_copy_ps_rw;
    logic [23:0] vtw_copy_ps_addr;
    logic [63:0] vtw_copy_ps_wdata;
    // A descriptor owns the shared DMA line port until all accepted work
    // drains. The ARM reserves the same port through the PSDMA owner API.
    assign mc_dma_line_addr = vtw_copy_busy ? vtw_copy_ps_addr[23:3] : legacy_dma_line_addr;
    assign mc_dma_rw = vtw_copy_busy ? vtw_copy_ps_rw : legacy_dma_rw;
    assign mc_dma_wdata = vtw_copy_busy ? vtw_copy_ps_wdata : legacy_dma_wdata;
    assign mc_dma_valid = vtw_copy_busy ? vtw_copy_ps_valid : legacy_dma_valid;
    logic [20:0] mc_disk2_line_addr;
    logic        mc_disk2_rw;
    logic [63:0] mc_disk2_wdata;
    logic [7:0]  mc_disk2_wstrb;
    logic        mc_disk2_valid;
    logic        mc_disk2_ready;
    logic        mc_disk2_wready, mc_disk2_bvalid, mc_disk2_berror;
    logic [63:0] mc_disk2_rdata;
    logic        mc_disk2_rvalid;

    // ------------------------------------------------------------------
    // Apple bus cycle capture + PS DDR egress (stages 1 & 2a).
    // capture FIFO is consumed internally by egress; no top-level FIFO ports.
    // ------------------------------------------------------------------
    apple_cycle_capture_pkg::AppleCycleRecord cycle_capture_data_internal;
    logic                                     cycle_capture_empty_internal;
    logic                                     cycle_capture_rd_en_internal;
    logic                                     capture_drop_sticky_internal;
    logic                                     overlay_capture_drop_internal;
    logic                                     vtw_video_record_valid;
    logic [16:0]                              vtw_video_record_addr;
    logic [7:0]                               vtw_video_record_data;
    logic                                     vtw_video_record_ready;
    logic                                     vtw_video_direct_active;
    logic                                     vtw_video_sync_active;
    logic                                     vtw_video_sync_ramwrt;
    logic                                     vtw_video_sync_page2;
    wire gs_video_valid, gs_video_ready, gs_video_local, gs_private_video;
    wire [16:0] gs_video_addr;
    wire [7:0] gs_video_data;
    wire gs_sp_guest_copy;
    globals::SoftSwitchState                  capture_sss;
    logic                                     overlay_devsel_enabled;
    logic                                     overlay_show_accept, overlay_replies_drained;
    logic [18:0]                              overlay_show_number;
    logic                                     overlay_capture_armed;
    logic                                     overlay_capture_bank_aux;
    logic [15:0]                              overlay_capture_base;
    logic [15:0]                              overlay_capture_limit;

    logic        egress_cfg_enable_q;
    logic [31:0] egress_cfg_ring_base_q;
    logic [4:0]  egress_cfg_ring_size_log2_q;
    logic [31:0] egress_cfg_producer_ptr_addr_q;
    logic [31:0] egress_cfg_consumer_ptr_q;
    logic        egress_cfg_reset_pulse;
    logic        egress_reset_pending, egress_reset_toggle;

    logic [31:0] egress_stat_producer_ptr;
    logic [31:0] egress_stat_records_written;
    logic [31:0] egress_stat_gap_markers;
    logic [31:0] egress_stat_bursts_issued;
    logic [31:0] egress_stat_full_stall_cycles;
    logic        egress_ring_busy;


    logic shr_capture_active_w;
    always_comb begin
        capture_sss = sss;
        if (vtw_video_sync_active) begin
            capture_sss.sw_ramwrt = vtw_video_sync_ramwrt;
            capture_sss.sw_page2 = vtw_video_sync_page2;
        end
    end
    apple_cycle_capture apple_cycle_capture_i (
        .clk(clk),
        .resetn(rstn[0] && egress_cfg_enable_q),
        .soft_reset(!ab_read.res),
        .ab_read(data_phase_ab_read),
        .sss(capture_sss),
        .line_in_frame(line_in_frame),
        .cycle_in_line(cycle_in_line),
        .frame_en(frame_en),
        .fake_shr_allowed(machine_identity_legacy || onee_enable_effective),
        .native_gs_active(native_gs_active),
        .native_gs_observe(native_gs_observe),
        .native_gs_tick(native_gs_tick),
        .native_gs_phase_locked(native_gs_phase_locked),
        .native_gs_c022(native_gs_c022),
        .native_gs_c029(native_gs_c029),
        .native_gs_c02b(native_gs_c02b),
        .native_gs_border(native_gs_border),
        .overlay_show_accept(overlay_show_accept),
        .overlay_show_number(overlay_show_number),
        .overlay_capture_armed(overlay_capture_armed),
        .overlay_capture_bank_aux(overlay_capture_bank_aux),
        .overlay_capture_base(overlay_capture_base),
        .overlay_capture_limit(overlay_capture_limit),
        .direct_valid(vtw_video_record_valid),
        .direct_addr(vtw_video_record_addr),
        .direct_data(vtw_video_record_data),
        .direct_ready(vtw_video_record_ready),
        .direct_hold(egress_ring_busy),
        .gs_video_valid, .gs_video_addr, .gs_video_data, .gs_video_ready,
        .gs_video_dma(gs_sp_guest_copy),
        .suppress_bus_writes(vtw_video_direct_active),
        .cycle_capture_data(cycle_capture_data_internal),
        .cycle_capture_rd_en(cycle_capture_rd_en_internal),
        .cycle_capture_empty(cycle_capture_empty_internal),
        .capture_drop_sticky(capture_drop_sticky_internal),
        .overlay_capture_drop_sticky(overlay_capture_drop_internal),
        .shr_capture_active(shr_capture_active_w)
    );

    apple_cycle_egress apple_cycle_egress_i (
        .clk                       (clk),
        .resetn                    (rstn[0]),
        .reset_request             (egress_cfg_reset_pulse),
        .reset_pending             (egress_reset_pending),
        .reset_toggle              (egress_reset_toggle),
        .cycle_capture_data        (cycle_capture_data_internal),
        .cycle_capture_empty       (cycle_capture_empty_internal),
        .cycle_capture_rd_en       (cycle_capture_rd_en_internal),
        .capture_drop_sticky       (1'b0),
        .capture_drop_ack          (),
        .cfg_enable                (egress_cfg_enable_q),
        // Direct records can remain queued after TURBO has drained its
        // motherboard mirror. Ring fullness alone must never erase them.
        .cfg_lossless              (1'b1),
        .cfg_ring_base_addr        (egress_cfg_ring_base_q),
        .cfg_ring_size_log2        (egress_cfg_ring_size_log2_q),
        .cfg_producer_ptr_addr     (egress_cfg_producer_ptr_addr_q),
        .cfg_consumer_ptr          (egress_cfg_consumer_ptr_q),
        .stat_producer_ptr         (egress_stat_producer_ptr),
        .stat_records_written      (egress_stat_records_written),
        .stat_gap_markers          (egress_stat_gap_markers),
        .stat_bursts_issued        (egress_stat_bursts_issued),
        .stat_full_stall_cycles    (egress_stat_full_stall_cycles),
        .replies_drained           (overlay_replies_drained),
        .ring_busy                 (egress_ring_busy),
        .axi_hp0_write             (axi_hp0_write)
    );

    // ------------------------------------------------------------------
    // SuperDuperDisplay full-rate bus-event tap + dedicated egress.
    // Independent of the renderer capture path: its own FIFO, its own
    // DDR ring, its own AXI port (HP2 write). Enabled only while the PS
    // SDD streaming service is active.
    // ------------------------------------------------------------------
    apple_cycle_capture_pkg::AppleCycleRecord sdd_tap_data_internal;
    logic                                     sdd_tap_empty_internal;
    logic                                     sdd_tap_rd_en_internal;
    logic                                     sdd_tap_drop_sticky_internal;
    logic                                     sdd_egress_drop_ack;

    logic        vtw_bus_owned;
    logic        sdd_cfg_enable_q;
    logic [1:0]  sdd_trap_enable_q, sdd_freeze_reason;
    logic [31:0] sdd_cfg_ring_base_q;
    logic [4:0]  sdd_cfg_ring_size_log2_q;
    logic [31:0] sdd_cfg_producer_ptr_addr_q;
    logic [31:0] sdd_cfg_consumer_ptr_q;
    logic        sdd_cfg_reset_pulse;
    logic        sdd_reset_pending, sdd_reset_toggle;

    /* PS-visible machine mode: 0=unknown, 1=II/II+, 2=IIe, 3=IIgs. It may
     * narrow feature policy, but it cannot grant physical-bus ownership.
     * Only the locked direct boot-ROM fact above can do that. */
    /* AUX_PROVIDE: card serves the aux 64K + RamWorks banks from PSRAM.
     * Frontend policy enables this only for a //e with no physical aux card;
     * the fabric interlock itself permits INH on identified //e and II/II+
     * hosts. Reset = 0: snoop-only, GS-safe. */
    logic        aux_provide_en_q;
    /* PSRAM read-capture delay: [4:0] delay taps, [5] sample edge.
     * Writing the register pulses the driver's load strobe. */
    logic [4:0]  psram_dcount_q;
    logic        psram_dcount_edge_q;
    logic        psram_dcount_wr_pulse_q;
    /* Give the wrapper a same-edge copy that the placer can keep near its
     * loads. The wrapper still sees each mode change on its original edge. */
    (* DONT_TOUCH = "TRUE" *) logic machine_inh_allowed_wrapper_q;
    /* Register the direct safety verdict near the wrapper loads. There is
     * no PS write path to this grant. A GS ID or any policy fault drops it. */
    always_ff @(posedge clk) begin
        if (!rstn[1]) begin
            machine_inh_allowed_wrapper_q <= 1'b0;
        end else begin
            machine_inh_allowed_wrapper_q <= machine_inh_allowed;
        end
    end

    /* IIgs DMA probe (apple_gs_dma_probe). Its permission is separate
     * from machine_inh_allowed and opens /DMA and the address drivers for
     * that one client. It needs a validated B1, a confirmed IIgs with no
     * identity or slot-policy fault, and an arm word from the ARM. The
     * ARM cannot supply the first two facts through this register: the
     * board ID has its own keyed handshake and the host comes from the
     * boot ROM report. Any reset, fault, park or ONE//e start disarms. */
    localparam logic [7:0] CARD_CTRL_REG_GS_PROBE_CTRL = 8'hC8;
    localparam logic [7:0] CARD_CTRL_REG_GS_PROBE_CMD  = 8'hC9;
    localparam logic [7:0] CARD_CTRL_REG_GS_PROBE_DATA = 8'hCA;
    localparam logic [7:0] CARD_CTRL_REG_GS_PROBE_FAIL = 8'hCB;
    localparam logic [7:0] GS_BOOT_CTRL = 8'hCC, GS_BOOT_FETCH = 8'hCD, GS_BOOT_COUNT = 8'hCE;
    localparam logic [7:0] GS_TRACE_INDEX = 8'hCF, GS_TRACE_LO = 8'hD1, GS_TRACE_HI = 8'hD2;
    localparam logic [7:0] GS_TRACE_SKIP = 8'hD3, GS_TRACE_FAULT = 8'hD4;
    localparam logic [7:0] GS_TRACE_C068 = 8'hD5;
    logic [23:0] gs_trace_skip_q = '0;
    logic gs_trace_auto_q = 1;
    wire gs_trace_rolling, gs_trace_frozen;
    wire [23:0] gs_trace_base;
    wire [31:0] gs_trace_fault, gs_trace_c068;
    logic [8:0] gs_trace_index_q;
    wire [9:0] gs_trace_count;
    wire [63:0] gs_trace_data;
    localparam logic [15:0] GS_PROBE_ARM_KEY = 16'h65D3;
    logic        gs_probe_armed_q;
    logic        gs_probe_go_q;
    logic [2:0]  gs_probe_mode_q;
    wire [2:0]   gs_command_mode, gs_active_mode;
    wire         gs_command_valid;
    wire [7:0]   gs_scratch_data, gs_cpu_reads;
    wire         gs_cpu_run, gs_cpu_valid, gs_cpu_rw, gs_cpu_vpa, gs_cpu_vda;
    wire         gs_cpu_active, gs_cpu_ack;
    wire [23:0]  gs_cpu_addr;
    wire [7:0]   gs_cpu_wdata, gs_cpu_rdata;
    wire [1:0]   gs_fail_reason;
    gs_probe_command gs_command_i (
        .word(as_common.wdata), .valid(gs_command_valid), .mode(gs_command_mode)
    );
    wire         gs_scratch_cycle, gs_write_attempted;
    logic [15:0] gs_probe_addr_q;
    logic [5:0]  gs_probe_count_q;
    logic [4:0]  gs_probe_index_q;
    wire         gs_probe_busy, gs_probe_done;
    wire [2:0]   gs_probe_error;
    wire [5:0]   gs_probe_done_count;
    wire [9:0]   gs_probe_sample;
    globals::AppleBus_write gs_probe_ab_write;
    globals::AppleBus_write gs_boot_bus;
    logic        vtw_enable_eff;
    wire gs_boot_busy, gs_boot_run, gs_boot_ack, gs_boot_write, gs_boot_finished, gs_vector_n;
    wire [7:0] gs_boot_rdata, gs_boot_wdata;
    wire [31:0] gs_boot_status, gs_boot_fetch, gs_boot_count;
    wire [1:0] gs_ram_mode;
    wire [7:0] gs_pace_divider;
    wire gs_fast_enabled, gs_fast_extended;
    wire gs_sh_en, gs_sh_we, gs_sh_word_we;
    wire [16:0] gs_sh_addr;
    wire [7:0] gs_sh_wdata;
    wire gs_line_valid, gs_line_rw;
    wire [23:0] gs_line_addr;
    wire [63:0] gs_line_wdata;
    wire gs_fast_owner = gs_boot_busy && gs_fast_enabled;
    wire [7:0] vtw_sh_rdata;
    wire vtw_rw_req_ready, vtw_rw_resp_valid;
    wire [63:0] vtw_rw_resp_rline;
    globals::AppleBus_write gs_sp_bus;
    wire gs_sp_start, gs_sp_poll, gs_sp_to_ram, gs_sp_busy, gs_sp_finished;
    wire gs_sp_bank_valid, gs_sp_guest_grant, gs_sp_guest_request;
    wire gs_sp_success, gs_sp_step, gs_sp_write;
    wire [23:0] gs_sp_base, gs_sp_cursor;
    wire [7:0] gs_sp_bank, gs_sp_local_byte;
    wire gs_sp_next_bank, gs_sp_local, gs_sp_local_valid, gs_sp_local_last, gs_sp_local_ready;
    wire [7:0] gs_sp_payload, gs_sp_byte, gs_sp_wdata;
    wire gs_sp_reserved = gs_sp_start || gs_sp_busy;
    wire gs_master_write = gs_boot_busy ? gs_boot_write : gs_sp_busy ? gs_sp_write : gs_scratch_cycle;
    globals::AppleBus_write gs_nonboot_bus;
    assign gs_nonboot_bus = gs_sp_busy ? gs_sp_bus : gs_probe_ab_write;
    logic physical_data_tick;
    wire gs_phi0, gs_reply_tick, gs_disk_timing, gs_scc_cycle;
    globals::AppleBus_read gs_dma_read;
    always_comb begin
        gs_dma_read = physical_ab_read;
        gs_dma_read.phi0 = gs_phi0;
    end
    wire [7:0] gs_reply_data;
    wire gs_probe_host_ok = machine_identity_iigs && !machine_identity_fault &&
                            board_b1_valid && !onee_enable_effective &&
                            !physical_bus_output_isolate;
    wire gs_probe_allowed = gs_probe_host_ok && gs_probe_armed_q;
    wire gs_master_armed = gs_probe_armed_q || gs_sp_busy;
    wire gs_master_allowed = gs_probe_host_ok && gs_master_armed;
    (* DONT_TOUCH = "TRUE" *) logic gs_probe_allowed_wrapper_q;
    wire gs_probe_ps_write = as_client.awvalid && (&as_common.wstrb);
    wire gs_menu_launch;
    logic gs_menu_start_q;
    wire gs_sp_owner_ok = gs_boot_busy ? gs_boot_run && gs_probe_armed_q : !gs_probe_armed_q;
    wire gs_sp_available = gs_probe_host_ok && gs_sp_owner_ok &&
                           !gs_probe_busy && !gs_probe_go_q && !gs_menu_start_q &&
                           !vtw_enable_eff && vtw_smartport_visible &&
                           iigs_rom_mask[7] && !iigs_bus_permissions.force_off;
    wire gs_menu_trigger = gs_menu_launch && gs_probe_host_ok && !gs_boot_busy && !gs_sp_reserved &&
                           !gs_probe_busy && !gs_probe_go_q && physical_ab_read.serve_en &&
                           !physical_ab_read.m2sel && physical_ab_read.rw &&
                           physical_ab_read.addr == 16'hBFD4;
    wire gs_boot_command = gs_probe_ps_write && as_common.awaddr == GS_BOOT_CTRL;
    wire gs_boot_start = gs_menu_start_q || (gs_boot_command && as_common.wdata == 32'h4753_1901 &&
                         !gs_sp_reserved && !gs_probe_busy && !gs_probe_go_q);
    wire gs_boot_stop = gs_boot_command && as_common.wdata == 32'h4753_1900;

    // The IIgs ROM samples Open Apple on reset. Drive only RESET, with
    // no legacy master grant and no DMA writes to a guessed RAM bank.
    wire gs_reset_available = machine_identity_iigs && !physical_bus_output_isolate &&
                              !onee_enable_effective && !machine_identity_fault;
    always_ff @(posedge clk) begin
        if (!gs_reset_available || (gs_boot_command && as_common.wdata == 32'h4753_1903))
            gs_reset_timer_q <= '0;
        else if (gs_reset_hold_q)
            gs_reset_timer_q <= gs_reset_timer_q + 1'b1;
        else if (gs_boot_command && as_common.wdata == 32'h4753_1902 &&
                 !gs_probe_armed_q && !gs_probe_busy && !gs_probe_go_q &&
                 !gs_boot_busy && !gs_sp_reserved && !gs_menu_trigger && !gs_menu_start_q)
            gs_reset_timer_q <= 23'h40_0000;
    end

    always_ff @(posedge clk) begin
        gs_probe_go_q <= 1'b0;
        gs_menu_start_q <= 1'b0;
        if (!rstn[1] || !rstn[2] || !physical_ab_read.res || !gs_probe_host_ok) begin
            gs_probe_armed_q <= 1'b0;
            gs_probe_allowed_wrapper_q <= 1'b0;
        end else begin
            gs_probe_allowed_wrapper_q <= gs_master_allowed;
            if (!gs_sp_reserved && gs_probe_ps_write && as_common.awaddr == CARD_CTRL_REG_GS_PROBE_CTRL &&
                as_common.wdata[31:16] == GS_PROBE_ARM_KEY)
                gs_probe_armed_q <= as_common.wdata[0];
            if (gs_boot_finished) gs_probe_armed_q <= 0;
            if (gs_menu_trigger) begin
                gs_probe_armed_q <= 1;
                gs_menu_start_q <= 1;
            end
        end
        // A command without permission still runs, so that the probe can
        // report it as denied. The probe drives nothing in that case.
        if (rstn[1] && gs_probe_ps_write &&
            as_common.awaddr == CARD_CTRL_REG_GS_PROBE_CMD &&
            !gs_menu_trigger && !gs_menu_start_q && !gs_sp_reserved &&
            !gs_boot_busy && !gs_probe_busy && !gs_probe_go_q && gs_command_valid) begin
            gs_probe_addr_q <= as_common.wdata[15:0];
            gs_probe_count_q <= as_common.wdata[21:16];
            gs_probe_mode_q <= gs_command_mode;
            gs_probe_go_q <= 1'b1;
        end
        if (gs_probe_ps_write && as_common.awaddr == CARD_CTRL_REG_GS_PROBE_DATA)
            gs_probe_index_q <= as_common.wdata[4:0];
        if (gs_probe_ps_write && as_common.awaddr == GS_TRACE_INDEX)
            gs_trace_index_q <= as_common.wdata[8:0];
        if (!rstn[1]) begin
            gs_trace_auto_q <= 1;
            gs_trace_skip_q <= 0;
        end else if (gs_probe_ps_write && as_common.awaddr == GS_TRACE_SKIP) begin
            gs_trace_auto_q <= as_common.wdata[24];
            gs_trace_skip_q <= as_common.wdata[23:0];
        end
    end
    apple_gs_smartport_dma gs_sp_dma_i (
        .clk(clk), .rstn(rstn[1] && rstn[2]), .allowed(gs_sp_available),
        .bus_in(gs_dma_read), .data_tick(physical_data_tick),
        .guest(gs_boot_busy), .guest_bank_valid(gs_sp_bank_valid), .guest_bank(gs_sp_bank), .guest_grant(gs_sp_guest_grant),
        .guest_local(gs_fast_owner), .guest_extended(gs_fast_extended), .guest_byte(vtw_sh_rdata),
        .next_bank(gs_sp_next_bank), .local_active(gs_sp_local), .local_valid(gs_sp_local_valid),
        .local_addr(gs_sp_cursor), .local_last(gs_sp_local_last),
        .local_ready(gs_sp_local_ready), .local_byte(gs_sp_local_byte),
        .guest_private_video(gs_video_local),
        .guest_request(gs_sp_guest_request), .guest_copy(gs_sp_guest_copy),
        .start(gs_sp_start), .poll(gs_sp_poll), .to_ram(gs_sp_to_ram),
        .base(gs_sp_base), .payload(gs_sp_payload),
        .busy(gs_sp_busy), .finished(gs_sp_finished), .success(gs_sp_success),
        .step(gs_sp_step), .ram_byte(gs_sp_byte),
        .bus_out(gs_sp_bus), .write_cycle(gs_sp_write), .write_data(gs_sp_wdata)
    );
    apple_gs_boot_master gs_boot_master_i (
        .scc_cycle(gs_scc_cycle),
        .private_video(gs_private_video), .video_local(gs_video_local),
        .bank_latch(native_gs_c029[0]), .sp_to_ram(gs_sp_to_ram),
        .video_valid(gs_video_valid), .video_addr(gs_video_addr),
        .video_data(gs_video_data), .video_ready(gs_video_ready),
        .ram_mode(gs_ram_mode), .fast_enabled(gs_fast_enabled), .fast_extended(gs_fast_extended),
        .sh_en(gs_sh_en), .sh_we(gs_sh_we), .sh_word_we(gs_sh_word_we),
        .sh_addr(gs_sh_addr), .sh_wdata(gs_sh_wdata), .sh_rdata(vtw_sh_rdata),
        .line_valid(gs_line_valid), .line_rw(gs_line_rw), .line_addr(gs_line_addr),
        .line_wdata(gs_line_wdata), .line_accept(vtw_rw_req_ready),
        .line_done(vtw_rw_resp_valid), .line_rdata(vtw_rw_resp_rline),
        .clk(clk), .rstn(rstn[1]), .start(gs_boot_start), .stop(gs_boot_stop),
        .allowed(gs_probe_allowed && !vtw_enable_eff), .bus_in(gs_dma_read),
        .data_tick(physical_data_tick),
        .disk_tick(gs_reply_tick), .disk_data(gs_reply_data),
        .external_disk(iigs_io_mask[6]), .disk_timing(gs_disk_timing),
        .slot_reply(physical_slave_select_ok && ab_write_arb.wr_data_en),
        .slot_data(ab_write_arb.wr_data),
        .sp_request(gs_sp_guest_request), .sp_copy(gs_sp_guest_copy),
        .sp_finished(gs_sp_finished), .sp_bank_valid(gs_sp_bank_valid), .sp_bank(gs_sp_bank), .sp_grant(gs_sp_guest_grant),
        .sp_local(gs_sp_local), .sp_local_valid(gs_sp_local_valid), .sp_local_last(gs_sp_local_last),
        .sp_local_addr(gs_sp_cursor), .sp_payload(gs_sp_payload),
        .sp_local_ready(gs_sp_local_ready), .sp_local_byte(gs_sp_local_byte),
        .sp_write(gs_sp_write), .sp_addr(gs_sp_bus.wr_addr), .sp_wdata(gs_sp_wdata),
        .bus_out(gs_boot_bus), .write_cycle(gs_boot_write), .write_data(gs_boot_wdata),
        .valid(gs_cpu_valid), .active(gs_cpu_active), .rw(gs_cpu_rw),
        .vpa(gs_cpu_vpa), .vda(gs_cpu_vda), .vector_n(gs_vector_n),
        .address(gs_cpu_addr), .wdata(gs_cpu_wdata), .run(gs_boot_run),
        .ack(gs_boot_ack), .busy(gs_boot_busy), .finished(gs_boot_finished),
        .trace_auto(gs_trace_auto_q), .trace_rolling(gs_trace_rolling), .trace_frozen(gs_trace_frozen),
        .trace_skip(gs_trace_skip_q), .trace_base(gs_trace_base), .trace_fault(gs_trace_fault),
        .trace_c068(gs_trace_c068),
        .trace_index(gs_trace_index_q), .trace_count(gs_trace_count), .trace_data(gs_trace_data),
        .rdata(gs_boot_rdata), .status(gs_boot_status),
        .last_fetch(gs_boot_fetch), .transfers(gs_boot_count)
    );
    apple_gs_dma_probe apple_gs_dma_probe_i (
        .clk(clk), .rstn(rstn[1]), .allowed(gs_probe_allowed),
        .virtual_disk_spinning(disk2_sound_spinning),
        .ab_read(gs_dma_read), .data_tick(physical_data_tick),
        .ab_write(gs_probe_ab_write),
        .go(gs_probe_go_q), .start_addr(gs_probe_addr_q), .count(gs_probe_count_q),
        .mode(gs_probe_mode_q), .active_mode(gs_active_mode),
        .scratch_cycle(gs_scratch_cycle), .scratch_data(gs_scratch_data),
        .cpu_run(gs_cpu_run), .cpu_valid(gs_cpu_valid), .cpu_rw(gs_cpu_rw),
        .cpu_vpa(gs_cpu_vpa), .cpu_vda(gs_cpu_vda), .cpu_active(gs_cpu_active),
        .cpu_addr(gs_cpu_addr), .cpu_wdata(gs_cpu_wdata), .cpu_ack(gs_cpu_ack),
        .cpu_rdata(gs_cpu_rdata), .cpu_reads(gs_cpu_reads),
        .write_attempted(gs_write_attempted),
        .busy(gs_probe_busy), .done(gs_probe_done), .error(gs_probe_error),
        .done_count(gs_probe_done_count),
        .read_index(gs_probe_index_q), .read_sample(gs_probe_sample),
        .fail_reason(gs_fail_reason)
    );
    logic [31:0] sdd_stat_producer_ptr;
    logic [31:0] sdd_stat_records_written;
    logic [31:0] sdd_stat_gap_markers;
    logic [31:0] sdd_stat_bursts_issued;
    logic [31:0] sdd_stat_full_stall_cycles;

    sdd_bus_tap sdd_bus_tap_i (
        .clk                      (clk),
        .resetn                   (rstn[0]),
        .enable                   (sdd_cfg_enable_q),
        .virtual_bus              (onee_enable_effective || vtw_bus_owned),
        .trap_enable              (sdd_trap_enable_q),
        .freeze_reason            (sdd_freeze_reason),
        .ab_read                  (ab_read),
        .route_info               ({
            (sss.route_kind == globals::APPLE_ROUTE_CACHE) && sss.addr_decode_en,
            sss.addr_decode[23:16] != 8'd0,
            sss.route_kind == globals::APPLE_ROUTE_ROM
        }),
        .cycle_capture_data       (sdd_tap_data_internal),
        .cycle_capture_empty      (sdd_tap_empty_internal),
        .cycle_capture_rd_en      (sdd_tap_rd_en_internal),
        .capture_drop_sticky      (sdd_tap_drop_sticky_internal),
        .capture_drop_ack         (sdd_egress_drop_ack)
    );

    apple_cycle_egress sdd_cycle_egress_i (
        .clk                       (clk),
        .resetn                    (rstn[0]),
        .reset_request             (sdd_cfg_reset_pulse),
        .reset_pending             (sdd_reset_pending),
        .reset_toggle              (sdd_reset_toggle),
        .cycle_capture_data        (sdd_tap_data_internal),
        .cycle_capture_empty       (sdd_tap_empty_internal),
        .cycle_capture_rd_en       (sdd_tap_rd_en_internal),
        .capture_drop_sticky       (sdd_tap_drop_sticky_internal),
        .capture_drop_ack          (sdd_egress_drop_ack),
        .cfg_enable                (sdd_cfg_enable_q),
        .cfg_lossless              (1'b0),
        .cfg_ring_base_addr        (sdd_cfg_ring_base_q),
        .cfg_ring_size_log2        (sdd_cfg_ring_size_log2_q),
        .cfg_producer_ptr_addr     (sdd_cfg_producer_ptr_addr_q),
        .cfg_consumer_ptr          (sdd_cfg_consumer_ptr_q),
        .stat_producer_ptr         (sdd_stat_producer_ptr),
        .stat_records_written      (sdd_stat_records_written),
        .stat_gap_markers          (sdd_stat_gap_markers),
        .stat_bursts_issued        (sdd_stat_bursts_issued),
        .stat_full_stall_cycles    (sdd_stat_full_stall_cycles),
        .axi_hp0_write             (axi_sdd_write)
    );

    logic [31:0] dbg_apple_access_count;
    logic [31:0] dbg_apple_miss_count;
    logic [31:0] dbg_aux_write_count;
    logic [31:0] dbg_dma_admit_count;
    logic [31:0] dbg_dma_complete_count;
    logic [31:0] dbg_serve_late_count;
    logic [31:0] dbg_serve_max_latency;
    logic [31:0] dbg_wq_drop_count;
    logic [15:0] dbg_wq_state;
    logic [23:0] dbg_miss_ctx;
    logic        res_filtered_dbg;
    logic [31:0] dbg_lost_cycle_count;

    // Physical PSRAM command/data driver.
    psram_driver psram_driver_i (
        .clk(clk),
        .resetn(rstn[0]),
        .valid(mc_psram_valid),
        .ready(mc_psram_ready),
        .cmd(mc_psram_cmd),
        .addr(mc_psram_addr),
        .wdata(mc_psram_wdata),
        .rvalid(mc_psram_rvalid),
        .rdata(mc_psram_rdata),
        .done(),
        /* The PS boot-time eye scan programs CARD_CTRL 0x63 to center
         * the read-capture point across board and temperature variation. */
        .dcount_wr_en(psram_dcount_wr_pulse_q),
        .dcount_wr(psram_dcount_q),
        .dcount_edge(psram_dcount_edge_q),
        .psram_oe(psram_oe),
        .psram_a_i(psram_a_i),
        .psram_a_o(psram_a_o),
        .psram_b_i(psram_b_i),
        .psram_b_o(psram_b_o),
        .psram_ce_n(psram_ce_n),
        .psram_clk(psram_clk)
    );

    // individual writer interfaces that get arbited into the mux
    globals::AppleBus_write brain_transplant_write;
    globals::AppleBus_write mb1_ab_write;
    wire globals::AppleBus_write phasor_slot4_reply =
        phasor_enabled && !phasor_location2 ? mb1_ab_write : '0;
    globals::AppleBus_read mouse_ab_read;
    globals::AppleBus_write mouse_ab_write;
    globals::AppleBus_write slot2_ab_write;
    logic [31:0] slot2_ps_rdata;
    // Interrupt-chain debug taps (declared here so the card instantiations
    // above the counter block can drive them; see the counters near the
    // mouse_card instance).
    logic [3:0]  mouse_dbg_mode;
    logic        mouse_dbg_vbl_pending;
    logic        mouse_dbg_irq_pending;
    logic        mb1_dbg_ssi_irq;
    logic        mb1_dbg_ssi_backend_done;
    logic        mb1_dbg_ssi_enable_ints;
    globals::AppleBus_write applicard_ab_write;
    globals::AppleBus_write pct_ab_write;
    logic pct_mode;
    wire physical_rdy_n, physical_rdy_fall_n;
    // Register the Transporter's own enable. It keeps the slot policy decode
    // off the card's reply-drive path. apple_bus_client_policy_gate still
    // removes every slot 5 output in the same clock when policy disables it.
    logic pct_bus_enable;
    always_ff @(posedge clk) begin
        pct_bus_enable <= rstn[2] && card_slot5_bus_enable && pct_mode;
    end
    globals::AppleBus_write slot5_ab_write;
    assign slot5_ab_write = pct_mode ? pct_ab_write : applicard_ab_write;

    logic pct_mem_valid, pct_mem_ready, pct_mem_write;
    logic [19:0] pct_mem_addr;
    logic [63:0] pct_mem_wdata, pct_mem_rdata;
    logic [7:0] pct_mem_wstrb;
    logic pct_mem_done, pct_mem_error;
    globals::AppleBus_write uthernet_ab_write;
    globals::AppleBus_write ssc_ab_write;
    globals::AppleBus_write disk2_ab_write;
    globals::AppleBus_write smartport_ab_write;
    globals::AppleBus_write boot_menu_ab_write;
    globals::AppleBus_write no_slot_clock_ab_write;
    globals::AppleBus_write supersprite_ab_write;
    logic signed [15:0] ss_psg_audio;   // SuperSprite AY-3-8910 output
    logic signed [15:0] mb1_audio_l;    // mockingboard pre-mix (SS PSG summed in)
    logic signed [15:0] mb1_audio_r;
    // SuperSprite sound chip bus: the chip is the fifth slot of the bank in mb1.
    logic       ss_psg_bus_ce;
    logic       ss_psg_bus_reset;
    logic       ss_psg_bus_bdir;
    logic       ss_psg_bus_bc;
    logic [7:0] ss_psg_bus_di;
    logic [7:0] ss_psg_bus_dout;
    logic [7:0] ss_psg_bus_channel [3];
    // SuperSprite PS-facing readback (driven by supersprite_card_i).
    logic [63:0] ss_regs;
    logic [7:0]  ss_status;
    logic [15:0] ss_frame;
    logic        ss_apple_video;
    logic        ss_vdp_overlay;
    logic [7:0]  ss_vram_data;
    logic [63:0] nsc_write_time_bcd;
    logic        nsc_write_time_strobe;

    /* Bus-capture forensics (II+ ghost-write investigation). Cleared by
     * writing CARD_CTRL 0x2D; read via 0x2D-0x30 (see decode below). */
    logic [31:0] busdbg_quality;
    logic [31:0] busdbg_tap_mismatch;
    logic [31:0] busdbg_strobe_anom;
    logic [31:0] busdbg_tap_last;
    logic [31:0] busdbg_ghost_write;
    logic        busdbg_clear_pulse;
    logic        vtw_iiplus_dma_refresh_active;
    wire pad_legacy_request, pad_gs_request;
    wire [15:0] pad_addr;
    globals::AppleBus_write pad_write;
    always_comb begin
        pad_write = ab_write;
        pad_write.wr_addr = pad_addr;
    end
`ifndef SYNTHESIS
    always @(posedge clk) if (rstn[1] && ab_write.wr_addr_rw_en)
        assert (pad_addr === ab_write.wr_addr)
            else $fatal(1, "Physical address disagrees with arbitration");
`endif
    apple_bus_wrapper #(
        .EXTERNAL_BOARD_PADS(1'b1), .SEPARATE_ADDR_REQUESTS(1'b1),
        .LOCAL_PAD_ISOLATION(1'b1)
    ) apple_bus_wrapper_i (
        .res_filtered_out(res_filtered_dbg),
        .data_tick_out(physical_data_tick), .gs_phi0(gs_phi0),
        .gs_reply_tick(gs_reply_tick), .gs_reply_data(gs_reply_data),
        .dbg_lost_cycle_count(dbg_lost_cycle_count),
        .dbg_bus_quality(busdbg_quality),
        .dbg_tap_mismatch(busdbg_tap_mismatch),
        .dbg_strobe_anom(busdbg_strobe_anom),
        .dbg_tap_last(busdbg_tap_last),
        .dbg_ghost_write(busdbg_ghost_write),
        .dbg_clear(busdbg_clear_pulse),
        .clk(clk),
        .rstn(rstn[1]),
        .physical_bus_isolate(physical_bus_output_isolate),
        .pad_addr_isolate(addr_isolate),
        .pad_addr_board_isolate(board_pad_isolate),
        .pad_data_isolate(data_isolate),
        .pad_dma_isolate(dma_isolate),
        .pad_legacy_request(pad_legacy_request),
        .pad_gs_request(pad_gs_request),
        .inh_allowed(machine_inh_allowed_wrapper_q && machine_inh_allowed),
        // Fault, park, reset and ONE//e cut the pads through the direct
        // isolate input. Keep that decode out of the permission path.
        .gs_master_allowed(gs_probe_allowed_wrapper_q && gs_master_armed &&
                           pad_identity_iigs && !onee_enable_effective),
        .gs_scratch_cycle(gs_master_write),
        .gs_boot_write(gs_boot_busy && gs_boot_run && gs_boot_write),
        .gs_scc_cycle(gs_scc_cycle),
        .gs_sp_write(!gs_boot_busy && gs_sp_busy && gs_sp_write),
        .gs_sp_bank(gs_sp_cursor[23:16]),
        .gs_scratch_data(gs_boot_busy ? gs_boot_wdata : gs_sp_busy ? gs_sp_wdata : gs_scratch_data),
        .gs_mode(gs_boot_busy ? 3'd7 : gs_sp_busy ? 3'd0 : gs_active_mode),
        .physical_slave_select_ok(physical_slave_select_ok),
        .sampled_rdy_n(physical_rdy_n),
        .sampled_rdy_fall_n(physical_rdy_fall_n),
        .physical_irq_allowed(physical_irq_allowed),
        .gs_m2_qualify(machine_gs_m2_qualify),
        .m2sel_active_high(machine_m2sel_active_high_safe),
        .host_is_iiplus(machine_is_iiplus),
        .iiplus_dma_refresh_active(vtw_iiplus_dma_refresh_active),
        .apple_data_pin(apple_data_pin),
        .apple_addr_pin(apple_addr_pin),
        .apple_rw_pin(apple_rw_pin),
        .apple_phi0_pin(apple_phi0_pin),
        .apple_m2sel_pin(apple_m2sel_pin),
        .apple_m2b0_pin(apple_m2b0_pin),
        .apple_devsel_n_pin(apple_devsel_n_pin),
        .apple_inh_sense_n(apple_inh_pin),
        .apple_res_pin(apple_res_pin),
        .apple_irq_sense_n(apple_irq_pin),
        .apple_rdy_pin(apple_rdy_pin),
        .apple_dma_sense_n(apple_dma_pin),
        .apple_nmi_pin(apple_nmi_pin),
        .tini_5v_pin(1'b0),
        .board_b1_valid(board_b1_valid),
        .board_is_b1(board_is_b1),
        .apple_iosel_n_pin(apple_iosel_n_pin),
        .apple_iostrb_n_pin(apple_iostrb_n_pin),
        .apple_dma_in_pin(apple_dma_in_pin),
        .apple_irq_drive_low(apple_irq_drive_low),
        .apple_dma_drive_low(apple_dma_drive_low),
        .apple_inh_drive_low(apple_inh_drive_low),
        .b1_irq_drive_low(b1_irq_drive_low),
        .b1_dma_pin_drive_low(b1_dma_drive_low),
        .b1_dmao_enable(b1_dmao_enable),
        .sampled_iosel_n(sampled_iosel_n),
        .sampled_iostrb_n(sampled_iostrb_n),
        .sampled_devsel_n(sampled_devsel_n),
        .tini_addr_dir_pin(tini_addr_dir_pin),
        .tini_data_dir_pin(tini_data_dir_pin),
        .ab_read(physical_ab_read),
        .ab_write(pad_write),
        .sample_addr(physical_sample_addr),
        .sample_early_en(physical_sample_early_en),
        .sample_late_en(physical_sample_late_en)
    );

    /* PSRAM serves aux/RamWorks when frontend policy enables AUX_PROVIDE
     * and provides the PS DMA staging port. Main RAM, language-card RAM,
     * and Disk II track staging are owned by other memory paths. */
    /* vTW RamWorks line port (vtw_core_top <-> psram_simple). */
    logic        vtw_video_phase_1mhz;
    logic        vtw_rw_req_valid;
    logic        vtw_rw_req_rw;
    logic [23:0] vtw_rw_req_addr;
    logic [63:0] vtw_rw_req_wline;

    psram_simple psram_simple_i (
        .clk(clk),
        .resetn(rstn[0]),
        .ab_read(data_phase_ab_read),
        .sss(sss),
        .aux_provide_en(aux_provide_en_q),
        .vtw_bus_owned(vtw_bus_owned || gs_fast_owner),
        .ab_write(brain_transplant_write),
        .dma_line_addr(mc_dma_line_addr),
        .dma_rw(mc_dma_rw),
        .dma_wdata(mc_dma_wdata),
        .dma_valid(mc_dma_valid),
        .dma_ready(mc_dma_ready),
        .dma_rdata(mc_dma_rdata),
        .dma_rvalid(mc_dma_rvalid),
        .vtw_valid(gs_fast_owner ? gs_line_valid : vtw_rw_req_valid),
        .vtw_rw(gs_fast_owner ? gs_line_rw : vtw_rw_req_rw),
        .vtw_addr(gs_fast_owner ? gs_line_addr : vtw_rw_req_addr),
        .vtw_wline(gs_fast_owner ? gs_line_wdata : vtw_rw_req_wline),
        .vtw_ready(vtw_rw_req_ready),
        .vtw_rvalid(vtw_rw_resp_valid),
        .vtw_rline(vtw_rw_resp_rline),
        .psram_valid(mc_psram_valid),
        .psram_ready(mc_psram_ready),
        .psram_cmd(mc_psram_cmd),
        .psram_addr(mc_psram_addr),
        .psram_wdata(mc_psram_wdata),
        .psram_rvalid(mc_psram_rvalid),
        .psram_rdata(mc_psram_rdata),
        .dbg_aux_read_count(dbg_apple_access_count),
        .dbg_aux_write_count(dbg_aux_write_count),
        .dbg_deadline_miss_count(dbg_apple_miss_count),
        .dbg_dma_admit_count(dbg_dma_admit_count),
        .dbg_dma_complete_count(dbg_dma_complete_count),
        .dbg_serve_late_count(dbg_serve_late_count),
        .dbg_serve_max_latency(dbg_serve_max_latency),
        .dbg_wq_drop_count(dbg_wq_drop_count),
        .dbg_wq_state(dbg_wq_state),
        .dbg_miss_ctx(dbg_miss_ctx)
    );
    /* Disk II line staging bridge over HP3 DDR. */
    disk2_ddr_bridge disk2_ddr_bridge_i (
        .clk(clk),
        .rstn(rstn[0]),
        .mc_line_addr(mc_disk2_line_addr),
        .mc_rw(mc_disk2_rw),
        .mc_wdata(mc_disk2_wdata),
        .mc_wstrb(mc_disk2_wstrb),
        .mc_valid(mc_disk2_valid),
        .mc_ready(mc_disk2_ready),
        .mc_wready(mc_disk2_wready),
        .mc_bvalid(mc_disk2_bvalid),
        .mc_berror(mc_disk2_berror),
        .mc_rdata(mc_disk2_rdata),
        .mc_rvalid(mc_disk2_rvalid),
        .pct_valid(pct_mem_valid),
        .pct_write(pct_mem_write),
        .pct_addr(pct_mem_addr),
        .pct_wdata(pct_mem_wdata),
        .pct_wstrb(pct_mem_wstrb),
        .pct_ready(pct_mem_ready),
        .pct_done(pct_mem_done),
        .pct_rdata(pct_mem_rdata),
        .pct_error(pct_mem_error),
        .axi_read(axi_hp3_read),
        .axi_write(axi_hp3_write)
    );
    /* Reset forensics: no-reset sticky flops that latch any post-arm
     * dip of the replicated rstn bits or an Apple-reset assertion
     * (post-filter). Writing CARD_CTRL 0x64 clears/arms; reading it returns
     * {external_res_seen, internal_res_seen, res_seen, rstn_dips[3:0]}.
     * The source bits sample the merged Appletini reset request while the
     * filtered line is low, distinguishing our deliberate open-collector
     * pull from a motherboard/keyboard-originated reset. Deliberately never
     * reset -- they must survive the very events they record. */
    logic [3:0]  rstn_dip_sticky = 4'b0;
    logic        res_seen_sticky = 1'b0;
    logic        res_internal_seen_sticky = 1'b0;
    logic        res_external_seen_sticky = 1'b0;
    logic        res_filtered_prev_q = 1'b1;
    logic        forensics_clear_pulse;
    always_ff @(posedge clk) begin
        if (forensics_clear_pulse) begin
            rstn_dip_sticky <= 4'b0;
            res_seen_sticky <= 1'b0;
            res_internal_seen_sticky <= 1'b0;
            res_external_seen_sticky <= 1'b0;
            res_filtered_prev_q <= res_filtered_dbg;
        end else begin
            res_filtered_prev_q <= res_filtered_dbg;
            rstn_dip_sticky <= rstn_dip_sticky | ~rstn;
            if (!res_filtered_dbg) begin
                res_seen_sticky <= 1'b1;
            end
            if (res_filtered_prev_q && !res_filtered_dbg) begin
                if (card_reset_request) begin
                    res_internal_seen_sticky <= 1'b1;
                end
                else begin
                    res_external_seen_sticky <= 1'b1;
                end
            end
        end
    end
    /* Disable a card by suppressing its phase strobes. Assigning slot 0 is
     * invalid because its slot-I/O decode aliases the $C080-$C08F language-
     * card switches and can create phantom device traffic. */
    function automatic globals::AppleBus_read gate_ab(
        input globals::AppleBus_read ab,
        input logic en
    );
        globals::AppleBus_read g;
        g = ab;
        if (!en) begin
            g.phi0_tick     = 1'b0;
            g.addr_en       = 1'b0;
            g.data_en       = 1'b0;
            g.sss_en        = 1'b0;
            g.serve_en      = 1'b0;
        end
        return g;
    endfunction

    function automatic globals::AppleBus_read gate_slot_ab(
        input globals::AppleBus_read ab,
        input logic en,
        input logic [7:0] slots,
        input iigs_bus_permissions_t permissions
    );
        globals::AppleBus_read g;
        g = gate_ab(ab, en);
        if (permissions.force_off) begin
            g = gate_ab(ab, 1'b0);
        end else if (permissions.qualify) begin
            // Keep the address boundary so cards can retire buffered
            // replies. A denied early address cannot start a prefetch.
            g.addr_en = ab.addr_en;
            if (ab.addr_en && !(|(permissions.early_slot & slots)))
                g.cycle_valid = 1'b0;
            if (!(|(permissions.early_slot & slots)))
                g.sss_en = 1'b0;
            if (!(|(permissions.late_slot & slots)))
                g.serve_en = 1'b0;
            if (!(|(permissions.data_slot & slots)))
                g.data_en = 1'b0;
        end
        return g;
    endfunction

    mockingboard mb1(
        .clk(clk),
        .rstn(phasor_enabled),
        .apple_q3_raw(apple_q3_pin),
        .standalone(onee_enable_effective),
        .slot_assign(phasor_location2 ? 3'd2 : 3'd4),
        .pan(phasor_pan_q[47:0]),
        .ssi_pan(phasor_pan_q[55:48]),
        .audio_control(phasor_audio_q),
        .audio_sample_tick(audio_sample_tick),
        .iigs_data_tick(iigs_virtual_cards_enabled && physical_data_tick && phasor_enabled),
        .sss(sss),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, phasor_enabled,
                              phasor_location2 ? 8'h04 : 8'h10, iigs_bus_permissions)),
        .serve_data(ab_read.data),
        .ab_write(mb1_ab_write),
        .audio_l(mb1_audio_l),
        .audio_r(mb1_audio_r),
        .dbg_ssi_irq(mb1_dbg_ssi_irq),
        .dbg_ssi_backend_done(mb1_dbg_ssi_backend_done),
        .dbg_ssi_enable_ints(mb1_dbg_ssi_enable_ints),
        .guest_psg_ce(ss_psg_bus_ce),
        .guest_psg_reset(ss_psg_bus_reset),
        .guest_psg_bdir(ss_psg_bus_bdir),
        .guest_psg_bc(ss_psg_bus_bc),
        .guest_psg_di(ss_psg_bus_di),
        .guest_psg_dout(ss_psg_bus_dout),
        .guest_psg_channel(ss_psg_bus_channel)
    );

    // Mute a disabled Phasor and register the saturated SuperSprite/Phasor
    // sum to break the audio timing path.
    wire signed [16:0] ss_mix_l =
        (phasor_enabled ? mb1_audio_l : 16'sd0) + (ss_psg_audio >>> 1);
    wire signed [16:0] ss_mix_r =
        (phasor_enabled ? mb1_audio_r : 16'sd0) + (ss_psg_audio >>> 1);
    logic signed [15:0] mockingboard_audio_l_q;
    logic signed [15:0] mockingboard_audio_r_q;
    always_ff @(posedge clk) begin
        if (!rstn[2]) begin
            mockingboard_audio_l_q <= 16'sd0;
            mockingboard_audio_r_q <= 16'sd0;
        end else begin
            mockingboard_audio_l_q <=
                (ss_mix_l >  17'sd32767) ?  16'sd32767 :
                (ss_mix_l < -17'sd32768) ? -16'sd32768 : ss_mix_l[15:0];
            mockingboard_audio_r_q <=
                (ss_mix_r >  17'sd32767) ?  16'sd32767 :
                (ss_mix_r < -17'sd32768) ? -16'sd32768 : ss_mix_r[15:0];
        end
    end
    assign mockingboard_audio_l = mockingboard_audio_l_q;
    assign mockingboard_audio_r = mockingboard_audio_r_q;

    slot2_card slot2_card_i (
        .clk(clk),
        .resetn(rstn[3]),
        .card_resetn(rstn[2]),
        .enabled(card_slot2_enable),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, card_slot2_bus_enable, 8'h04, iigs_bus_permissions)),
        .as_common(as_common),
        .ps_wr_en(as_client.awvalid),
        .ps_rdata(slot2_ps_rdata),
        .mouse_selected(slot2_mouse_selected),
        .phasor_selected(slot2_phasor_selected),
        .phasor_location2(phasor_location2),
        .mouse_ab_read(mouse_ab_read),
        .mouse_ab_write(mouse_ab_write),
        .phasor_ab_write(phasor_enabled && phasor_location2 ? mb1_ab_write : '0),
        .ab_write(slot2_ab_write)
    );

    // Keep the existing Mouse instance. Selection also
    // resets the inactive card so held data and pending IRQ cannot return.
    mouse_card mouse_card_i (
        .clk(clk),
        .rstn(slot2_mouse_selected),
        .vblank_start_pulse(mouse_vblank_start_pulse),
        .ab_read(mouse_ab_read),
        .sss(sss),
        .slot_assign(3'd2),
        .as_common(as_common),
        .as_client(mouse_as_client),
        .ab_write(mouse_ab_write),
        .dbg_mode(mouse_dbg_mode),
        .dbg_vbl_pending(mouse_dbg_vbl_pending),
        .dbg_irq_pending(mouse_dbg_irq_pending)
    );

    // ------------------------------------------------------------------
    // Interrupt-chain debug counters (II+ mouse/Phasor freeze diagnosis).
    // All taps are off the vTW critical path. Saturating 8-bit counts of
    // each link in the two interrupt chains, plus mode/flag snapshots,
    // so the UART can see exactly where a chain goes dead. Read via
    // registers 0x2B (mouse) and 0x2C (Phasor/SSI).
    //   mouse chain: VBL pulse -> vbl_pending -> mode-enabled -> assert_irq
    //   speech chain: phoneme plays -> backend_done -> enable_ints -> direct_irq
    // (Debug tap wires are declared above, next to the card ab_write nets.)
    // ------------------------------------------------------------------
    logic [7:0]  irqdbg_mouse_vbl_q;
    logic [7:0]  irqdbg_mouse_irq_q;
    logic [7:0]  irqdbg_ssi_backend_q;
    logic [7:0]  irqdbg_ssi_irq_q;
    logic        irqdbg_mouse_irq_prev_q;
    logic        irqdbg_ssi_backend_prev_q;
    logic        irqdbg_ssi_irq_prev_q;
    wire mouse_irq_asserted = slot2_mouse_selected && slot2_ab_write.assert_irq;
    // CPU IRQ/BRK-vector fetches: the 6502 reads $FFFE (then $FFFF) whenever it
    // takes an IRQ or executes BRK. Counting $FFFE reads tells us whether the
    // CPU services ANY interrupt during a freeze (climbing) or has interrupts
    // masked and never vectors (flat). serve_en is one pulse per bus cycle.
    logic [7:0]  irqdbg_vec_q;

    always_ff @(posedge clk) begin
        if (!rstn[2]) begin
            irqdbg_mouse_vbl_q        <= 8'd0;
            irqdbg_mouse_irq_q        <= 8'd0;
            irqdbg_ssi_backend_q      <= 8'd0;
            irqdbg_ssi_irq_q          <= 8'd0;
            irqdbg_vec_q              <= 8'd0;
            irqdbg_mouse_irq_prev_q   <= 1'b0;
            irqdbg_ssi_backend_prev_q <= 1'b0;
            irqdbg_ssi_irq_prev_q     <= 1'b0;
        end
        else begin
            irqdbg_mouse_irq_prev_q   <= mouse_irq_asserted;
            irqdbg_ssi_backend_prev_q <= mb1_dbg_ssi_backend_done;
            irqdbg_ssi_irq_prev_q     <= mb1_dbg_ssi_irq;
            if (ab_read.serve_en && ab_read.rw &&
                (ab_read.addr == 16'hFFFE) && irqdbg_vec_q != 8'hFF) begin
                irqdbg_vec_q <= irqdbg_vec_q + 8'd1;
            end
            if (mouse_vblank_start_pulse && irqdbg_mouse_vbl_q != 8'hFF) begin
                irqdbg_mouse_vbl_q <= irqdbg_mouse_vbl_q + 8'd1;
            end
            if (mouse_irq_asserted && !irqdbg_mouse_irq_prev_q &&
                irqdbg_mouse_irq_q != 8'hFF) begin
                irqdbg_mouse_irq_q <= irqdbg_mouse_irq_q + 8'd1;
            end
            if (mb1_dbg_ssi_backend_done && !irqdbg_ssi_backend_prev_q &&
                irqdbg_ssi_backend_q != 8'hFF) begin
                irqdbg_ssi_backend_q <= irqdbg_ssi_backend_q + 8'd1;
            end
            if (mb1_dbg_ssi_irq && !irqdbg_ssi_irq_prev_q &&
                irqdbg_ssi_irq_q != 8'hFF) begin
                irqdbg_ssi_irq_q <= irqdbg_ssi_irq_q + 8'd1;
            end
        end
    end

    // {mouse VBL count, mouse assert_irq count, flags, mode}
    wire [31:0] irqdbg_mouse_word = {
        irqdbg_mouse_vbl_q, irqdbg_mouse_irq_q,
        6'b0, mouse_dbg_vbl_pending, mouse_dbg_irq_pending,
        4'b0, mouse_dbg_mode
    };
    // {SSI backend-done count, SSI direct_irq count, CPU $FFFE vec count,
    //  enable_ints flag}
    wire [31:0] irqdbg_phasor_word = {
        irqdbg_ssi_backend_q, irqdbg_ssi_irq_q,
        irqdbg_vec_q, 7'b0, mb1_dbg_ssi_enable_ints
    };

    /* Mouse DEVSEL write ring (II+ ghost-write investigation): the last
     * eight writes the mouse card consumed at $C0A0-$C0AF, exactly as
     * captured (data_en-qualified). Entry = {4'b0, addr[3:0], data[7:0]},
     * newest in the low 16 bits; read via 0x31-0x34, cleared with the
     * bus forensics (write 0x2D). */
    logic [127:0] busdbg_mring_q;
    wire busdbg_mouse_wr = slot2_mouse_selected && ab_read.data_en && !ab_read.rw &&
                           (ab_read.addr[15:4] == 12'hC0A);
    always_ff @(posedge clk) begin
        if (!rstn[2] || busdbg_clear_pulse) begin
            busdbg_mring_q <= 128'd0;
        end else if (busdbg_mouse_wr) begin
            busdbg_mring_q <= {busdbg_mring_q[111:0],
                               4'b0, ab_read.addr[3:0], ab_read.data};
        end
    end

    // Selectable slot-5 coprocessor. The PL owns the PCPI/AD8088 mailbox
    // timing and the AD8088's sparse Apple-memory cycles; either CPU runs in
    // PS software. The two personalities are mutually exclusive.
    applicard_card applicard_card_i (
        .clk(clk),
        .rstn(rstn[2]),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, card_slot5_bus_enable, 8'h20, iigs_bus_permissions)),
        .physical_data_en(physical_ab_read.data_en),
        .card_enabled(card_slot5_bus_enable),
        .disk2_timing_active(disk2_sound_spinning),
        // A stand-alone motherboard owns the only virtual bus even before
        // vTW starts; the AD8088 bus-master path must stay stopped throughout.
        .vtw_enabled(vtw_enable_eff || onee_enable_effective ||
                     machine_gs_m2_qualify),
        .vtw_bus_owned(vtw_bus_owned),
        .slot_assign(3'h5),
        .as_common(as_common),
        .as_client(applicard_as_client),
        .ab_write(applicard_ab_write),
        .pc_transporter_mode(pct_mode)
    );

    // Any II-family motherboard CPU: the II, II+ and //e all honor RDY on
    // a read. The card asserts it for reads only.
    wire native_pct_wait_allowed = !physical_bus_output_isolate && !onee_enable_effective &&
                                   machine_identity_legacy &&
                                   card_slot5_bus_enable && pct_mode && !vtw_bus_owned;
    // Keep slot decoding and the host, slot and DMA permissions out of the
    // pad path: they act one fabric clock later, in PHI1. Isolation alone
    // stays live, as on the other control pads, and the board stage adds
    // its own drive enable.
    logic pct_rdy_low_q = 1'b0;
    always_ff @(posedge clk)
        pct_rdy_low_q <= native_pct_wait_allowed && physical_ab_read.res &&
                         physical_ab_read.dma && pct_ab_write.assert_rdy;
    assign apple_rdy_drive_low = pct_rdy_low_q && !rdy_isolate;

    pc_transporter_card pc_transporter_card_i (
        .clk(clk),
        .rstn(rstn[2]),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, pct_bus_enable, 8'h20, iigs_bus_permissions)),
        .sss(slot_sss),
        .card_enabled(pct_bus_enable),
        .native_wait_allowed(native_pct_wait_allowed),
        .native_rdy_n(physical_rdy_n),
        .native_phi0(physical_ab_read.phi0),
        .native_rdy_fall_n(physical_rdy_fall_n),
        .native_serve_tick(physical_ab_read.serve_en),
        .virtual_bus(onee_enable_effective),
        .own_bus_master(vtw_bus_owned),
        .slot_assign(3'h5),
        .as_common(as_common),
        .as_client(pc_transporter_as_client),
        .mem_req_valid(pct_mem_valid),
        .mem_req_ready(pct_mem_ready),
        .mem_req_write(pct_mem_write),
        .mem_req_addr(pct_mem_addr),
        .mem_req_wdata(pct_mem_wdata),
        .mem_req_wstrb(pct_mem_wstrb),
        .mem_rsp_valid(pct_mem_done),
        .mem_rsp_rdata(pct_mem_rdata),
        .mem_rsp_error(pct_mem_error),
        .virtual_capture_wait(pct_virtual_capture_wait),
        .virtual_data_hold(pct_virtual_data_hold),
        .ab_write(pct_ab_write)
    );

    uthernet2_card uthernet2_card_i (
        .clk(clk),
        .rstn(rstn[2]),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, card_slot1_bus_enable, 8'h02, iigs_bus_permissions)),
        .sss(sss),
        .slot_assign(3'h1),
        .ab_write(uthernet_ab_write),
        .eth_d_i(eth_d_i),
        .eth_d_o(eth_d_o),
        .eth_d_oe(eth_d_oe),
        .eth_a(eth_a),
        .eth_rd_n(eth_rd_n),
        .eth_wr_n(eth_wr_n),
        .eth_cs_n(eth_cs_n),
        .eth_rst_n(eth_rst_n),
        .eth_int_n(eth_int_n),
        .host_req(eth_host_req_pulse),
        .host_release(eth_host_release_pulse),
        .host_write(eth_host_write_q),
        .host_addr(eth_host_addr_q),
        .host_wdata(eth_host_wdata_q),
        .host_ready(eth_host_ready),
        .host_done(eth_host_done),
        .host_error(eth_host_error),
        .host_rdata(eth_host_rdata)
    );

    /* Virtual Super Serial Card (printer duty). Shares slot 1 with the
     * Uthernet II: the SSC owns the slot ROM, the $C800 window, and DEVSEL
     * $C0n1/$C0n2/$C0n8-$C0nF, while the Uthernet II answers only
     * $C0n4-$C0n7. Printed bytes drain through the SSC card-control regs. */
    ssc_card ssc_card_i (
        .clk(clk),
        .rstn(rstn[2]),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, card_ssc_bus_enable, 8'h02, iigs_bus_permissions)),
        .sss(slot_sss),
        .slot_assign(3'h1),
        .ab_write(ssc_ab_write),
        .tx_count(ssc_tx_count),
        .tx_head(ssc_tx_head),
        .tx_head_valid(ssc_tx_head_valid),
        .tx_pop(ssc_tx_pop_pulse),
        .tx_clear(ssc_tx_clear_pulse),
        .tx_overflow(ssc_tx_overflow),
        .tx_overflow_clear(ssc_tx_ovf_clear_pulse),
        .acia_command(ssc_acia_command),
        .acia_control(ssc_acia_control)
    );

    // SuperSprite (TMS9918 VDP) -- PL front end for the PS software VDP.
    // Registers/VRAM/status live here; the PS renders the picture and the
    // compositor overlays it. Use the same frame tick as the mouse.
    supersprite_card supersprite_card_i (
        .clk(clk),
        .rstn(rstn[2]),
        .ab_read(gate_slot_ab(slot7_cycle_read, supersprite_bus_visible, 8'h80, iigs_bus_permissions)),
        .sss(sss),
        .slot_assign(supersprite_bus_visible ? 3'h7 : 3'h0),
        .vblank_tick(mouse_vblank_start_pulse && supersprite_visible_q),
        .ps_status_write(ss_status_write_q),
        .ps_status_flags(ss_status_flags_q),
        .ab_write(supersprite_ab_write),
        .irq_n(),                       // aggregated via ab_write.assert_irq
        .ssp_audio(ss_psg_audio),
        .psg_bus_ce(ss_psg_bus_ce),
        .psg_bus_reset(ss_psg_bus_reset),
        .psg_bus_bdir(ss_psg_bus_bdir),
        .psg_bus_bc(ss_psg_bus_bc),
        .psg_bus_di(ss_psg_bus_di),
        .psg_bus_dout(ss_psg_bus_dout),
        .psg_bus_channel(ss_psg_bus_channel),
        .ps_vram_addr(ss_vram_addr_q),
        .ps_vram_data(ss_vram_data),
        .ps_regs(ss_regs),
        .ps_status(ss_status),
        .ps_frame(ss_frame),
        .ps_status_read(),
        .ps_apple_video(ss_apple_video),
        .ps_vdp_overlay(ss_vdp_overlay)
    );

    disk2_card disk2_card_i (
        .clk(clk),
        .rstn(rstn[2]),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, disk2_card_enabled, 8'h40, iigs_bus_permissions)),
        .rom_serve_en(ab_read.serve_en && disk2_live_handoff_serve &&
                      (!iigs_ownership_q || iigs_late_slot[6])),
        .sss(sss),
        .slot_assign(3'h6),
        .as_common(as_common),
        .as_client(disk2_as_client),
        .mc_line_addr(mc_disk2_line_addr),
        .mc_rw(mc_disk2_rw),
        .mc_wdata(mc_disk2_wdata),
        .mc_wstrb(mc_disk2_wstrb),
        .mc_valid(mc_disk2_valid),
        .mc_ready(mc_disk2_ready),
        .mc_wready(mc_disk2_wready),
        .mc_bvalid(mc_disk2_bvalid),
        .mc_berror(mc_disk2_berror),
        .mc_rdata(mc_disk2_rdata),
        .mc_rvalid(mc_disk2_rvalid),
        .ab_write(disk2_ab_write),
        .vtw_active(vtw_disk2_active),
        .vtw_req_valid(vtw_d2_req_valid),
        .vtw_req_addr(vtw_d2_req_addr),
        .vtw_req_ready(vtw_d2_req_ready),
        .vtw_resp_valid(vtw_d2_resp_valid),
        .vtw_resp_rdata(vtw_d2_resp_rdata),
        .vtw_cycle_tick(vtw_d2_cycle_tick),
        .vtw_cycle_ticks(vtw_d2_cycle_ticks),
        .vtw_native_cycle_active(vtw_d2_native_cycle_active),
        .vtw_time_ready(vtw_d2_time_ready),
        .vtw_cache_time_ready(vtw_d2_cache_time_ready),
        .vtw_write_timing_active(vtw_d2_write_timing_active),
        .sound_spinning(disk2_sound_spinning),
        .sound_qtrack(disk2_sound_qtrack),
        .sound_event(disk2_sound_event),
        .sound_seek_start_qtrack(disk2_sound_seek_start_qtrack),
        .sound_seek_distance(disk2_sound_seek_distance)
    );

    wire [3:0] disk2_player_sound_event =
        (disk2_menu_sound_event_q != 4'd0) ? disk2_menu_sound_event_q : disk2_sound_event;
    wire [7:0] disk2_player_seek_start_qtrack =
        (disk2_menu_sound_event_q != 4'd0) ? 8'd0 : disk2_sound_seek_start_qtrack;
    wire [7:0] disk2_player_seek_distance = disk2_sound_seek_distance;

    disk2_sound_player disk2_sound_player_i (
        .clk(clk),
        .rstn(rstn[2]),
        .enable(disk2_sound_control_q[0]),
        .volume(disk2_sound_control_q[11:8]),
        .audio_tick(audio_sample_tick),
        .sample_base_addr(disk2_sound_sample_base_q),
        .drive_spinning(disk2_sound_spinning),
        .qtrack(disk2_sound_qtrack),
        .sound_event(disk2_player_sound_event),
        .seek_start_qtrack(disk2_player_seek_start_qtrack),
        .seek_distance(disk2_player_seek_distance),
        .sample_read(disk2_sound_read),
        .audio_l(disk2_audio_l),
        .audio_r(disk2_audio_r)
    );

    assign axi_audio_read.araddr = disk2_sound_read.araddr;
    assign axi_audio_read.arlen = disk2_sound_read.arlen;
    assign axi_audio_read.arsize = disk2_sound_read.arsize;
    assign axi_audio_read.arburst = disk2_sound_read.arburst;
    assign axi_audio_read.arvalid = disk2_sound_read.arvalid;
    assign disk2_sound_read.arready = axi_audio_read.arready;
    assign disk2_sound_read.rdata = axi_audio_read.rdata;
    assign disk2_sound_read.rresp = axi_audio_read.rresp;
    assign disk2_sound_read.rlast = axi_audio_read.rlast;
    assign disk2_sound_read.rvalid = axi_audio_read.rvalid;
    assign axi_audio_read.rready = disk2_sound_read.rready;

    /* vTW SmartPort short-circuit port (vtw_core_top <-> smartport_card). */
    // ONE//e uses the private SmartPort port as a physical accelerated host
    // does. The visibility term holds the ONE//e slot-7 rules: the cold scan
    // for a Disk II start and SuperSprite both remove it.
    wire         vtw_sp_active = vtw_smartport_visible;
    wire         vtw_sp_boot_suppress =
        !onee_enable_effective && vtw_disk2_boot_scan_q;
    logic        vtw_sp_req_valid;
    logic [2:0]  vtw_sp_req_target;
    logic [10:0] vtw_sp_req_addr;
    logic        vtw_sp_req_rw;
    logic [7:0]  vtw_sp_req_wdata;
    logic        vtw_sp_req_ready;
    logic        vtw_sp_resp_valid;
    logic [7:0]  vtw_sp_resp_rdata;
    logic [22:0] vtw_sp_sss_snapshot;

    globals::AppleBus_read smartport_ab_read;
    globals::AppleBus_read smartport_late_ab_read;
    always_comb begin
        smartport_late_ab_read = gate_slot_ab(slot7_cycle_read,
            vtw_smartport_visible_q || slot7_overlay_devsel_visible, 8'h80, iigs_bus_permissions);
        smartport_ab_read = gate_slot_ab(slot7_cycle_read,
            vtw_smartport_visible || slot7_overlay_devsel_visible, 8'h80, iigs_bus_permissions);
        // SmartPort and overlay write bytes are consumed only at data_en.
        // Use the already captured virtual byte to avoid the live reply mux.
        smartport_ab_read.data = data_phase_ab_read.data;
        // The bus gives one strobe in a clock, so sss_en, serve_en and
        // data_en never come with addr_en. For them the visible choice is
        // always the saved one; this keeps the addr_en select out of the
        // path to the SmartPort decoders.
        smartport_ab_read.sss_en   = smartport_late_ab_read.sss_en;
        smartport_ab_read.serve_en = smartport_late_ab_read.serve_en;
        smartport_ab_read.data_en  = smartport_late_ab_read.data_en;
        if (!vtw_smartport_visible_q) begin
            // Only selected C0F I/O may reach the independent text overlay.
            // Keep addr_en so a stale reply clears at the next address.
            smartport_ab_read.sss_en = 1'b0;
            if (!ab_read.cycle_valid || ab_read.m2sel ||
                ab_read.devsel_n || (ab_read.addr[15:4] != 12'hC0F)) begin
                smartport_ab_read.serve_en = 1'b0;
                smartport_ab_read.data_en = 1'b0;
            end
        end
    end

    wire [7:0] smartport_boot_opcode;
    smartport_card smartport_card_i (
        .native_enable(machine_identity_legacy && !machine_is_iiplus && !machine_identity_fault_q &&
                       !onee_enable_effective && !onee_selected && !vtw_enable_eff),
        .board_model(!board_id_valid ? 8'h00 : board_b1_valid ? 8'h11 : 8'h10),
        .dma_available(gs_sp_available), .dma_start(gs_sp_start), .dma_poll(gs_sp_poll),
        .dma_to_ram(gs_sp_to_ram), .dma_base(gs_sp_base), .dma_payload(gs_sp_payload),
        .dma_next_bank(gs_sp_next_bank), .dma_busy(gs_sp_busy), .dma_finished(gs_sp_finished), .dma_success(gs_sp_success),
        .dma_step(gs_sp_step), .dma_ram_byte(gs_sp_byte),
        .boot_entry_opcode(smartport_boot_opcode),
        .clk(clk),
        .rstn(rstn[2]),
        .ab_read(smartport_ab_read),
        .apple_bus_visible(vtw_smartport_visible),
        .apple_write_visible(vtw_smartport_visible_q),
        .overlay_bus_visible(slot7_overlay_devsel_visible),
        .sss(slot_sss),
        // SuperSprite wins the shared slot when enabled.
        .slot_assign(3'h7),
        .as_common(as_common),
        .as_client(smartport_as_client),
        .ab_write(smartport_ab_write),
        .smartport_irq(smartport_irq),
        .overlay_capture_drop(overlay_capture_drop_internal),
        .overlay_devsel_enabled(overlay_devsel_enabled),
        .overlay_replies_drained(overlay_replies_drained),
        .overlay_canvas_shr_active(shr_capture_active_w),
        .overlay_show_accept(overlay_show_accept),
        .overlay_show_number(overlay_show_number),
        .overlay_capture_armed(overlay_capture_armed),
        .overlay_capture_bank_aux(overlay_capture_bank_aux),
        .overlay_capture_base(overlay_capture_base),
        .overlay_capture_limit(overlay_capture_limit),
        .vtw_valid(vtw_sp_req_valid),
        .vtw_target(vtw_sp_req_target),
        .vtw_addr(vtw_sp_req_addr),
        .vtw_rw(vtw_sp_req_rw),
        .vtw_wdata(vtw_sp_req_wdata),
        .vtw_sss_snapshot(vtw_sp_sss_snapshot),
        .vtw_ready(vtw_sp_req_ready),
        .vtw_resp_valid(vtw_sp_resp_valid),
        .vtw_resp_rdata(vtw_sp_resp_rdata)
    );

    // PS-driven DMA command interface to apple_dma_engine.
    logic [23:0] dma_req_mc_addr;
    logic [31:0] dma_req_ddr_addr;
    logic [9:0]  dma_req_length;
    logic        dma_req_rw;
    logic        dma_req_valid;
    logic        dma_req_abort;
    logic        dma_req_ready;
    logic        dma_req_done;
    logic        dma_req_abort_done;

    ps_dma_command ps_dma_command_i (
        .clk(clk),
        .rstn(rstn[3]),
        .as_common(as_common),
        .as_client(ps_dma_as_client),
        .dma_req_mc_addr(dma_req_mc_addr),
        .dma_req_ddr_addr(dma_req_ddr_addr),
        .dma_req_length(dma_req_length),
        .dma_req_rw(dma_req_rw),
        .dma_req_valid(dma_req_valid),
        .dma_req_abort(dma_req_abort),
        .dma_req_ready(dma_req_ready),
        .dma_req_done(dma_req_done),
        .dma_req_abort_done(dma_req_abort_done)
    );

    // ps_dma_command validates the full register before issuing a 10-bit length.
    apple_dma_engine #(.LENGTH_W(10)) apple_dma_engine_i (
        .clk(clk),
        .rstn(rstn[0]),
        .req_mc_addr(dma_req_mc_addr),
        .req_ddr_addr(dma_req_ddr_addr),
        .req_length(dma_req_length),
        .req_rw(dma_req_rw),
        .req_valid(dma_req_valid && !vtw_copy_busy),
        .req_abort(dma_req_abort),
        .req_ready(legacy_dma_req_ready),
        .req_done(dma_req_done),
        .req_abort_done(dma_req_abort_done),
        .dma_line_addr(legacy_dma_line_addr),
        .dma_rw(legacy_dma_rw),
        .dma_wdata(legacy_dma_wdata),
        .dma_valid(legacy_dma_valid),
        .dma_ready(mc_dma_ready && !vtw_copy_busy),
        .dma_rdata(mc_dma_rdata),
        .dma_rvalid(mc_dma_rvalid && !vtw_copy_busy),
        .axi_hp1_read(axi_hp1_read),
        .axi_hp1_write(axi_hp1_write)
    );

    logic       bm_aux_probe_pulse;
    logic [1:0] bm_aux_status;
    logic       bm_aux_status_clear;
    globals::AppleBus_read boot_menu_ab_read;

    always_comb begin
        // The boot card owns its command session and normal C7/C8 decode.
        // Include C6 so the selected Disk II can see its first handoff fetch.
        boot_menu_ab_read = gate_slot_ab(slot7_cycle_read,
                                     !onee_enable_effective, 8'hC0, iigs_bus_permissions);
        // ROM 01 reads Open Apple at $C061 on reset. This is a motherboard
        // read, so the slot filter above drops it. Observe only its data phase.
        if (machine_identity_iigs && !iigs_bus_permissions.force_off &&
            !onee_enable_effective && !gs_boot_busy && physical_ab_read.dma &&
            physical_ab_read.rw && physical_ab_read.addr == 16'hC061)
            boot_menu_ab_read.data_en = physical_ab_read.data_en && !physical_ab_read.m2sel;
        // An external master can run the boot ROM with /DMA held low.
        // Its qualified slot accesses use the same physical data phases.
        boot_menu_ab_read.data = physical_ab_read.data;
        boot_menu_ab_read.res = physical_ab_read.res && !physical_bus_output_isolate;
    end

    boot_menu_card boot_menu_card_i (
        .gs_vtw_available(gs_probe_host_ok), .gs_vtw_busy(gs_boot_busy),
        .gs_ram_mode(gs_ram_mode),
        .gs_pace_divider(gs_pace_divider),
        .gs_private_video(gs_private_video),
        .gs_vtw_launch(gs_menu_launch),
        .accelerator_owns_bus(vtw_bus_owned && !onee_enable_effective),
        .clk(clk),
        .rstn(rstn[2]),
        .end_physical_session(physical_bus_isolate || board_park_request),
        .smartport_boot_opcode(smartport_boot_opcode),
        .smartport_handoff_enabled(card_slot7_bus_enable && !card_supersprite_enable),
        .ab_read(boot_menu_ab_read),
        .sss(slot_sss),
        .disk2_enabled(card_slot6_bus_enable),
        .apple_video_mode_valid(video_mode_50hz_valid),
        .apple_video_mode_50hz(video_mode_50hz),
        .as_common(as_common),
        .as_client(boot_menu_as_client),
        .ab_write(boot_menu_ab_write),
        .smartport_active(smartport_active),
        .disk2_active(disk2_active),
        .boot_target_disk2(boot_target_disk2),
        .configured_boot_target_disk2(configured_boot_target_disk2),
        .boot_slot(boot_menu_slot),
        .boot_slot_valid(boot_menu_slot_valid),
        .apple_vblank_start_pulse(bm_vbl_cmd_pulse),
        .machine_id(boot_menu_machine_id),
        .oa_sample(boot_menu_oa_sample),
        .machine_id_fault(boot_menu_machine_id_fault),
        .iigs_external_slot_mask(boot_menu_iigs_external_slot_mask),
        .iigs_external_slot_mask_valid(
            boot_menu_iigs_external_slot_mask_valid),
        .iigs_policy_fault(boot_menu_iigs_policy_fault),
        .video_seed_write(video_seed_write), .video_seed(video_seed),
        .aux_probe_pulse(bm_aux_probe_pulse),
        .aux_status(bm_aux_status),
        .aux_status_clear(bm_aux_status_clear)
    );

    no_slot_clock no_slot_clock_i (
        .clk(clk),
        .rstn(rstn[2]),
        .enabled(no_slot_clock_enabled),
        .slot_mask(no_slot_clock_slot_mask),
        .time_bcd(nsc_time_bcd_q),
        .ab_read(gate_slot_ab(slot_data_phase_ab_read, 1'b1, no_slot_clock_slot_mask, iigs_bus_permissions)),
        .sss(slot_sss),
        .write_time_bcd(nsc_write_time_bcd),
        .write_time_strobe(nsc_write_time_strobe),
        .ab_write(no_slot_clock_ab_write)
    );

    // ------------------------------------------------------------------
    // Virtual TransWarp accelerator. Bus-master client of the arbiter;
    // supported on positively identified //e and II/II+ hosts. The accepted
    // machine verdict is latched for the session so CTRL-RESET cannot drop
    // DMA ownership while the motherboard CPU is stopped.
    // ------------------------------------------------------------------
    globals::AppleBus_write vtw_ab_write;
    logic [31:0] vtw_ctrl_q;
    logic [31:0] vtw_slowdown_q;   // [9:0] region enables, [31:16] duration
    logic [17:0] vtw_sh_addr_q;
    logic [31:0] vtw_sh_rdata32;
    logic        vtw_sh_word_we;
    logic [31:0] vtw_sh_wdata32;
    logic [415:0] vtw_turbo_perf;
    logic [287:0] vtw_video_diag;
    logic [7:0]  vtw_sh_rdata_q;
    logic        vtw_sh_port_en;
    logic        vtw_sh_port_we;
    logic [7:0]  vtw_sh_port_wdata;
    logic [23:0] vtw_copy_source_q, vtw_copy_dest_q;
    logic [15:0] vtw_copy_length_q, vtw_copy_completed;
    logic        vtw_copy_sh_en, vtw_copy_sh_we, vtw_copy_sh_word_we;
    logic [17:0] vtw_copy_sh_addr;
    logic [31:0] vtw_copy_sh_wdata;
    logic        vtw_copy_release_q;
    logic        vtw_sh_word_ready;
    logic        vtw_sh_word_busy;
    logic [29:0] vtw_sh_word_accept_count;
    logic [31:0] vtw_sh_word_read_data;
    logic        vtw_sh_word_read_ready;
    logic        vtw_sh_word_read_busy;
    logic [29:0] vtw_sh_word_read_count;
    logic        vtw_arm_go_pulse_q;
    logic [15:0] vtw_arm_addr_q;
    logic        vtw_arm_rw_q;
    logic [7:0]  vtw_arm_wdata_q;
    logic        vtw_arm_busy;
    logic        vtw_arm_resp_valid;
    logic [7:0]  vtw_arm_rdata;
    logic        vtw_sync_done_q;
    logic        vtw_arm_post_pulse_q;
    logic [15:0] vtw_arm_post_addr_q;
    logic [7:0]  vtw_arm_post_wdata_q;
    logic        vtw_arm_post_ready;
    logic        vtw_arm_post_ready_status_q;
    logic [30:0] vtw_arm_post_accept_count_q;
    logic        vtw_arm_rw_flush_pulse_q;
    logic        vtw_arm_rw_release_pulse_q;
    logic        vtw_arm_rw_flush_done;
    logic        vtw_arm_rw_hold_state;
    logic        vtw_arm_rw_flush_busy_q;
    logic [29:0] vtw_arm_rw_flush_count_q;
    logic [1:0]  vtw_c074_state;
    logic [15:0] vtw_dbg_core_pc;
    logic [31:0] vtw_cnt_core_cycles;
    logic [31:0] vtw_cnt_bus_cycles;
    logic [31:0] vtw_cnt_posted_writes;
    logic [9:0]  vtw_post_fill;
    logic [9:0]  vtw_post_high_water;
    logic [31:0] vtw_cnt_post_drops;
    logic [31:0] vtw_cnt_invalid_routes;
    logic [10:0] vtw_dbg_vsss;
    logic [15:0] vtw_dbg_last_sync_addr;
    logic [7:0]  vtw_dbg_last_sync_data;
    logic        vtw_dbg_last_sync_rw;
    logic [6:0]  vtw_dbg_irq_edges;
    logic [127:0] vtw_dbg_cxxx_ring;
    logic [127:0] vtw_dbg_c0_ring;
    logic [31:0] vtw_dbg_sync_write_check;
    logic [15:0] vtw_dbg_sync_write_addr;
    logic [31:0] vtw_dbg_c000_context;
    logic [31:0] vtw_dbg_c000_counts;
    // The full histories served the II+ keyboard investigation. With no
    // register reader, synthesis removes both shift chains and the PC taps.
    localparam bit VTW_TRACE_HISTORY = 1'b0;
    wire [255:0] vtw_pc_history, vtw_dbg_pc_trace;
    wire [511:0] vtw_io_history, vtw_dbg_io_trace;
    wire [31:0] vtw_history_status, vtw_dbg_trace_status;
    assign vtw_dbg_pc_trace = VTW_TRACE_HISTORY ? vtw_pc_history : '0;
    assign vtw_dbg_io_trace = VTW_TRACE_HISTORY ? vtw_io_history : '0;
    assign vtw_dbg_trace_status = VTW_TRACE_HISTORY ? vtw_history_status : 32'h8000_0000;
    logic [31:0] vtw_dbg_bus_faults;

    wire vtw_sh_addr_set = as_client.awvalid &&
                           !vtw_copy_busy &&
                           (as_common.awaddr == CARD_CTRL_REG_VTW_SHADOW_ADDR) &&
                           (as_vtw_phasor_wstrb != 4'b0000);
    wire vtw_sh_byte_write = as_client.awvalid &&
                             !vtw_copy_busy &&
                             (as_common.awaddr == CARD_CTRL_REG_VTW_SHADOW_DATA) &&
                             as_vtw_phasor_wstrb[0];
    wire vtw_sh_word_write = as_client.awvalid &&
                             !vtw_copy_busy &&
                             (as_common.awaddr == CARD_CTRL_REG_VTW_SHADOW_DATA4) &&
                             (as_vtw_phasor_wstrb == 4'b1111);
    wire vtw_sh_word_read = as_client.awvalid &&
                            !vtw_copy_busy &&
                            (as_common.awaddr == CARD_CTRL_REG_VTW_SHADOW_READ4) &&
                            as_vtw_phasor_wstrb[0] && as_vtw_phasor_wdata[0];

    /* Machine gate, latched for the lifetime of the enable request. The
     * PS re-identifies the machine on every Apple reset (machine_mode
     * passes through UNKNOWN until the boot ROM re-reports), but the
     * session must survive CTRL-RESET with /DMA held (README §2) -- a
     * dropped gate would wake the insane motherboard 6502 mid-session.
     * A machine cannot change type while powered; the verdict only
     * matters at session start. Both //e (mode 2) and II/II+ (mode 1)
     * accelerate as an Enhanced //e: the fixed //e ROM and the core's full
     * MMU model apply regardless of host. */
    logic vtw_machine_ok_q;
    logic vtw_host_is_iiplus_q;
    always_ff @(posedge clk) begin
        if (!rstn[1]) begin
            vtw_machine_ok_q       <= 1'b0;
            vtw_host_is_iiplus_q   <= 1'b0;
        end
        else if (!vtw_ctrl_q[0]) begin
            vtw_machine_ok_q       <= 1'b0;
            vtw_host_is_iiplus_q   <= 1'b0;
        end
        else if (!vtw_machine_ok_q && !onee_vtw_q) begin
            if (machine_is_iiplus) begin
                vtw_machine_ok_q       <= 1'b1;
                vtw_host_is_iiplus_q   <= 1'b1;
            end
            else if (machine_identity_legacy) begin
                vtw_machine_ok_q       <= 1'b1;
                vtw_host_is_iiplus_q   <= 1'b0;
            end
        end
    end
    /* Every II/II+ vTW session refreshes the weak translated /DMA hold. Use
     * the session-latched verdict so refresh remains active while Apple RESET
     * temporarily makes the live machine report UNKNOWN. A //e can never
     * activate this path. */
    assign vtw_iiplus_dma_refresh_active =
        !physical_bus_isolate && vtw_host_is_iiplus_q;
    // Raw vertical-blank level for the core's synthesized $C019 read. The
    // vTW applies its CPU-visible one-cycle lag locally from line/cycle, so
    // native timing consumers remain on the calibrated 192:0 boundary.
    // Same fabric clock as the timing generator, so no synchronizer is needed.
    wire vtw_video_vbl = (line_in_frame >= 9'd192);
    // ONE//e is always an Enhanced //e and needs no physical-machine verdict.
    // During the request-to-effective guard interval, and after an activity
    // kill while isolation remains held, neither virtual nor physical vTW may
    // run.
    assign vtw_enable_eff = vtw_ctrl_q[0] &&
        (onee_enable_effective ||
         (!onee_vtw_q && vtw_machine_ok_q));
    // The config menu uses the vTW pause bit to hold a live ONE//e machine.
    // Export a mute only for that stand-alone case; a normal card-mode vTW
    // pause must not silence audio from the physical Apple. Register this
    // boundary so the safety/run fanout cannot enter either audio transmitter
    // data path. One fabric-clock of mute latency is far below one PCM frame.
    always_ff @(posedge clk) begin
        if (!rstn[1])
            onee_menu_audio_mute <= 1'b0;
        else
            onee_menu_audio_mute <=
                onee_enable_effective && vtw_ctrl_q[8];
    end
    wire vtw_host_is_iiplus_eff =
        !onee_enable_effective && vtw_host_is_iiplus_q;
    wire vtw_core_run_eff = vtw_enable_eff && vtw_ctrl_q[1];
    // Mode terms that change only between sessions. Register them, so the
    // host and identity decode stays out of the accelerator's cache paths.
    // The core flushes its caches when either output changes.
    logic vtw_private_banks = 1'b0;
    logic vtw_ramworks_enabled = 1'b0;
    wire vtw_private_banks_d = ramworks_private_q && vtw_enable_eff &&
                               !onee_enable_effective && !vtw_host_is_iiplus_q &&
                               !machine_identity_iigs && !machine_identity_fault;
    always_ff @(posedge clk) begin
        vtw_private_banks    <= vtw_private_banks_d;
        vtw_ramworks_enabled <= ramworks_en_q || vtw_private_banks_d;
    end

    // The first slot-ROM handoff read needs the live gate. Normal Disk II I/O,
    // timing, and vTW can take it one fabric clock later, cutting the slot-7
    // decode from the controller's rotation and stepper enables.
    always_ff @(posedge clk) begin
        if (!rstn[1])
            disk2_active_timing_q <= 1'b0;
        else
            disk2_active_timing_q <= disk2_active;
    end

    // ONE//e has no boot-menu handoff: Slot 6 ON is its Disk II owner.
    // The slot policy and mode terms are one clock old. Core run and bus
    // ownership stay live, so ownership loss still stops the path at once.
    logic vtw_disk2_policy_q;
    always_ff @(posedge clk) begin
        vtw_disk2_policy_q <= card_slot6_bus_enable &&
                              (onee_enable_effective ||
                               disk2_active_timing_q) &&
                              !vtw_ctrl_q[7];
    end
    assign vtw_disk2_active = vtw_core_run_eff && vtw_bus_owned &&
                              vtw_disk2_policy_q;
    wire vtw_slot6_boot_probe =
        vtw_disk2_boot_scan_q && vtw_bus_owned &&
        ab_read.serve_en && ab_read.rw &&
        (ab_read.addr[15:8] == 8'hC6);

    /* The native boot-menu ROM has already handed off to the selected
     * device before vTW takes the bus. vTW then resets the machine and
     * starts the accelerated core from a fresh //e ROM image, creating a
     * second cold slot scan. If Disk II was selected, hide slot 7 only for
     * that scan so the //e ROM reaches slot 6 instead of rediscovering the
     * normally active SmartPort first. Restore slot 7 immediately when the
     * scan probes slot 6; SmartPort remains available after boot. */
    always_ff @(posedge clk) begin
        if (!rstn[1]) begin
            vtw_core_run_eff_q    <= 1'b0;
            vtw_disk2_boot_scan_q <= 1'b0;
        end else begin
            vtw_core_run_eff_q <= vtw_core_run_eff;
            if (!vtw_core_run_eff) begin
                vtw_disk2_boot_scan_q <= 1'b0;
            end else if (!vtw_core_run_eff_q) begin
                vtw_disk2_boot_scan_q <= boot_target_disk2;
            end else if (vtw_slot6_boot_probe) begin
                vtw_disk2_boot_scan_q <= 1'b0;
            end
        end
    end

    /* SHR paged-mode posting fallback (CARD_CTRL 0x35 bit 0). */
    logic post_main_wide_q;
    /* ONE//e has no motherboard RAM behind the bus, so TURBO video writes
     * are not repeated there. The SDD tap and the text overlay capture read
     * video writes from the bus: with one of them on, the mirror stays. */
    logic vtw_video_no_mirror_q;
    always_ff @(posedge clk)
        vtw_video_no_mirror_q <= onee_enable_effective && !sdd_cfg_enable_q &&
                                 !overlay_capture_armed;

    assign dma_req_ready = legacy_dma_req_ready && !vtw_copy_busy;
    wire vtw_copy_command = as_client.awvalid &&
        as_common.awaddr == CARD_CTRL_REG_VTW_COPY_COMMAND;
    wire vtw_copy_start = vtw_copy_command &&
        as_vtw_phasor_wstrb == 4'b1111 && as_vtw_phasor_wdata[0];
    wire vtw_copy_release = as_client.awvalid &&
        as_common.awaddr == CARD_CTRL_REG_VTW_RW_FLUSH &&
        as_vtw_phasor_wstrb[0] && as_vtw_phasor_wdata[1];
    wire vtw_copy_abort = (vtw_copy_command && as_vtw_phasor_wstrb[0] &&
        as_vtw_phasor_wdata[1]) || vtw_copy_release;
    wire vtw_copy_permit = vtw_enable_eff && vtw_core_run_eff &&
        vtw_bus_owned && ab_read.res && vtw_arm_rw_hold_state &&
        !vtw_arm_rw_flush_busy_q &&
        (vtw_copy_busy || (vtw_sh_word_read_ready && legacy_dma_req_ready &&
                          !dma_req_valid && !vtw_sh_addr_set &&
                          !vtw_sh_byte_write && !vtw_sh_word_write && !vtw_sh_word_read));

    always_ff @(posedge clk) begin
        if (!rstn[3]) begin
            vtw_copy_source_q <= '0;
            vtw_copy_dest_q <= '0;
            vtw_copy_length_q <= '0;
        end else if (as_client.awvalid && !vtw_copy_busy) begin
            case (as_common.awaddr)
                CARD_CTRL_REG_VTW_COPY_SOURCE:
                    vtw_copy_source_q <= 24'(globals::apply_wstrb(
                        {8'd0, vtw_copy_source_q}, as_vtw_phasor_wdata, as_vtw_phasor_wstrb));
                CARD_CTRL_REG_VTW_COPY_DEST:
                    vtw_copy_dest_q <= 24'(globals::apply_wstrb(
                        {8'd0, vtw_copy_dest_q}, as_vtw_phasor_wdata, as_vtw_phasor_wstrb));
                CARD_CTRL_REG_VTW_COPY_LENGTH:
                    vtw_copy_length_q <= 16'(globals::apply_wstrb(
                        {16'd0, vtw_copy_length_q}, as_vtw_phasor_wdata, as_vtw_phasor_wstrb));
                default: ;
            endcase
        end
    end

    vtw_copy_engine vtw_copy_engine_i (
        .clk(clk), .rstn(rstn[3]),
        .start(vtw_copy_start), .abort_req(vtw_copy_abort), .permit(vtw_copy_permit),
        .source(vtw_copy_source_q), .destination(vtw_copy_dest_q),
        .length(vtw_copy_length_q), .fill(as_vtw_phasor_wdata[2]),
        .fill_data(as_vtw_phasor_wdata[15:8]),
        .busy(vtw_copy_busy), .done(vtw_copy_done),
        .error(vtw_copy_error), .aborted(vtw_copy_aborted), .completed(vtw_copy_completed),
        .sh_en(vtw_copy_sh_en), .sh_we(vtw_copy_sh_we), .sh_word_we(vtw_copy_sh_word_we),
        .sh_addr(vtw_copy_sh_addr), .sh_wdata(vtw_copy_sh_wdata), .sh_rdata(vtw_sh_rdata32),
        .ps_valid(vtw_copy_ps_valid), .ps_rw(vtw_copy_ps_rw),
        .ps_addr(vtw_copy_ps_addr), .ps_wdata(vtw_copy_ps_wdata),
        .ps_ready(mc_dma_ready && vtw_copy_busy),
        .ps_rvalid(mc_dma_rvalid && vtw_copy_busy), .ps_rdata(mc_dma_rdata)
    );

    vtw_shadow_host_port #(.WIDE_PORT(1'b1)) vtw_shadow_host_port_i (
        .clk(clk),
        .rstn(rstn[3]),
        .addr_set(vtw_sh_addr_set),
        .addr_value(as_vtw_phasor_wdata[17:0]),
        .byte_write(vtw_sh_byte_write),
        .byte_wdata(as_vtw_phasor_wdata[7:0]),
        .word_write(vtw_sh_word_write),
        .word_wdata(as_vtw_phasor_wdata),
        .word_read(vtw_sh_word_read),
        .pointer(vtw_sh_addr_q),
        .read_data(vtw_sh_rdata_q),
        .word_ready(vtw_sh_word_ready),
        .word_busy(vtw_sh_word_busy),
        .word_accept_count(vtw_sh_word_accept_count),
        .word_read_data(vtw_sh_word_read_data),
        .word_read_ready(vtw_sh_word_read_ready),
        .word_read_busy(vtw_sh_word_read_busy),
        .word_read_count(vtw_sh_word_read_count),
        .sh_en(vtw_sh_port_en),
        .sh_addr(),
        .sh_we(vtw_sh_port_we),
        .sh_wdata(vtw_sh_port_wdata),
        .sh_rdata(vtw_sh_rdata),
        .sh_rdata32(vtw_sh_rdata32),
        .sh_word_we(vtw_sh_word_we),
        .sh_wdata32(vtw_sh_wdata32)
    );

    wire vtw_usb_joystick_active;
    wire [2:0] vtw_usb_joystick_buttons;
    wire [31:0] vtw_usb_joystick_paddles;
    wire [31:0] vtw_joystick_ps_rdata;

    // Keep this state separate from ONE//e keyboard/reset input. The PL
    // boundary prevents a stale ARM report from affecting a physical CPU.
    vtw_joystick_bridge vtw_joystick_bridge_i (
        .clk              (clk),
        .resetn           (rstn[1]),
        .enabled          (vtw_enable_eff && !onee_selected),
        .ps_wr_en         (as_client.awvalid),
        .ps_addr          (as_common.awaddr),
        .ps_wdata         (as_common.wdata),
        .ps_wstrb         (as_common.wstrb),
        .ps_read_addr     (as_common.araddr),
        .ps_rdata         (vtw_joystick_ps_rdata),
        .joystick_active  (vtw_usb_joystick_active),
        .joystick_buttons (vtw_usb_joystick_buttons),
        .joystick_paddles (),
        .committed_paddles(vtw_usb_joystick_paddles)
    );

    // Physical accelerated sessions only. Do not arm keys across reset,
    // ONE//e, the native CPU, or the IIgs test/boot master.
    wire vtw_keyboard_active = vtw_core_run_eff && !onee_selected &&
                               machine_identity_legacy && physical_ab_read.res;
    wire vtw_keyboard_pending;
    wire vtw_keyboard_write = vtw_keyboard_active && as_client.awvalid &&
        as_common.awaddr == CARD_CTRL_REG_VTW_KEYBOARD && (&as_common.wstrb[1:0]);

    vtw_core_top vtw_core_top_i (
        .gs_test_run((gs_cpu_run || gs_boot_run) && gs_probe_allowed && !vtw_enable_eff),
        .gs_boot_run(gs_boot_run), .gs_disk_timing(gs_disk_timing), .gs_vector_n(gs_vector_n),
        .gs_pace_divider(gs_pace_divider),
        .gs_extended(gs_fast_extended),
        .gs_test_valid(gs_cpu_valid), .gs_test_rw(gs_cpu_rw),
        .gs_test_vpa(gs_cpu_vpa), .gs_test_vda(gs_cpu_vda), .gs_test_active(gs_cpu_active),
        .gs_test_addr(gs_cpu_addr), .gs_test_wdata(gs_cpu_wdata),
        .gs_test_ack(gs_boot_busy ? gs_boot_ack : gs_cpu_ack),
        .gs_test_rdata(gs_boot_busy ? gs_boot_rdata : gs_cpu_rdata),
        .clk(clk),
        .rstn(rstn[1]),
        .enable(vtw_enable_eff),
        .host_is_iiplus(vtw_host_is_iiplus_eff),
        .virtual_motherboard(onee_enable_effective),
        .cpu_clock_source(onee_cpu_source),
        .cpu_65c02(vtw_ctrl_q[10] && (onee_enable_effective ||
                    (vtw_machine_ok_q && !machine_identity_iigs && !machine_identity_fault))),
        .core_run(vtw_ctrl_q[1]),
        .pause(vtw_ctrl_q[8]),
        .assert_apple_res(vtw_ctrl_q[4]),
        .speed_mode(vtw_ctrl_q[3:2]),
        .pace_divider(vtw_ctrl_q[31:16]),
        .ignore_c074(vtw_ctrl_q[6]),
        .fuse_disable(vtw_ctrl_q[9]),
        .irq_assert_in(virtual_ab_write_arb.assert_irq),
        .data_drive_in(virtual_ab_write_arb.wr_data_en),
        .data_drive_value_in(virtual_ab_write_arb.wr_data),
        .dbg_clear(busdbg_clear_pulse),
        .iiplus_buttons_zero(vtw_ctrl_q[5]),
        .usb_keyboard_write(vtw_keyboard_write),
        .usb_keyboard_word(as_common.wdata[15:0]),
        .usb_keyboard_pending(vtw_keyboard_pending),
        .usb_joystick_active(vtw_usb_joystick_active),
        .usb_joystick_buttons(vtw_usb_joystick_buttons),
        .usb_joystick_paddles(vtw_usb_joystick_paddles),
        .slow_region_en(vtw_slowdown_q[9:0]),
        .slow_duration(vtw_slowdown_q[31:16]),
        .d2_active(vtw_disk2_active),
        .d2_motor_active(disk2_sound_spinning),
        .d2_req_valid(vtw_d2_req_valid),
        .d2_req_addr(vtw_d2_req_addr),
        .d2_req_ready(vtw_d2_req_ready),
        .d2_resp_valid(vtw_d2_resp_valid),
        .d2_resp_rdata(vtw_d2_resp_rdata),
        .d2_cycle_tick(vtw_d2_cycle_tick),
        .d2_cycle_ticks(vtw_d2_cycle_ticks),
        .d2_native_cycle_active(vtw_d2_native_cycle_active),
        .d2_time_ready(vtw_d2_time_ready),
        .d2_cache_time_ready(!vtw_bus_owned || !vtw_disk2_policy_q || vtw_d2_cache_time_ready),
        .d2_write_timing_active(vtw_d2_write_timing_active),
        .ramworks_en(vtw_ramworks_enabled),
        .ramworks_16mb(ramworks_16mb_q),
        .private_ramworks(vtw_private_banks),
        .video_vbl(vtw_video_vbl),
        .post_main_wide(post_main_wide_q),
        .video_record_valid(vtw_video_record_valid),
        .video_record_enable(1'b1),
        .video_no_mirror(vtw_video_no_mirror_q),
        .video_record_addr(vtw_video_record_addr),
        .video_record_data(vtw_video_record_data),
        .video_record_ready(vtw_video_record_ready && egress_cfg_enable_q),
        .video_sync_active(vtw_video_sync_active),
        .video_sync_ramwrt(vtw_video_sync_ramwrt),
        .video_sync_page2(vtw_video_sync_page2),
        .video_direct_active(vtw_video_direct_active),
        .overlay_capture_armed(overlay_capture_armed),
        .overlay_capture_bank_aux(overlay_capture_bank_aux),
        .overlay_capture_base(overlay_capture_base),
        .overlay_capture_limit(overlay_capture_limit),
        .video_mode_50hz(video_mode_50hz),
        .video_line(line_in_frame),
        .video_cycle(cycle_in_line),
        .ab_read(data_phase_ab_read),
        .ab_write(vtw_ab_write),
        .rw_req_valid(vtw_rw_req_valid),
        .rw_req_rw(vtw_rw_req_rw),
        .rw_req_addr(vtw_rw_req_addr),
        .rw_req_wline(vtw_rw_req_wline),
        .rw_req_ready(vtw_rw_req_ready),
        .rw_resp_valid(vtw_rw_resp_valid),
        .rw_resp_rline(vtw_rw_resp_rline),
        .sp_active(vtw_sp_active),
        // ONE//e hides slot 7 at the card bus gate, so its unclaimed reads
        // still get scanner data. The private suppression is physical-only.
        .sp_boot_suppress(vtw_sp_boot_suppress),
        .sp_req_valid(vtw_sp_req_valid),
        .sp_req_target(vtw_sp_req_target),
        .sp_req_addr(vtw_sp_req_addr),
        .sp_req_rw(vtw_sp_req_rw),
        .sp_req_wdata(vtw_sp_req_wdata),
        .sp_req_ready(vtw_sp_req_ready),
        .sp_resp_valid(vtw_sp_resp_valid),
        .sp_resp_rdata(vtw_sp_resp_rdata),
        .sp_sss_snapshot(vtw_sp_sss_snapshot),
        .sh_en(gs_fast_owner ? gs_sh_en : vtw_copy_busy ? vtw_copy_sh_en : vtw_sh_port_en),
        .sh_addr(gs_fast_owner ? {1'b0, gs_sh_addr} : vtw_copy_busy ? vtw_copy_sh_addr : vtw_sh_addr_q),
        .sh_we(gs_fast_owner ? gs_sh_we : vtw_copy_busy ? vtw_copy_sh_we : vtw_sh_port_we),
        .sh_wdata(gs_fast_owner ? gs_sh_wdata : vtw_copy_busy ? vtw_copy_sh_wdata[7:0] : vtw_sh_port_wdata),
        .sh_rdata(vtw_sh_rdata),
        .sh_rdata32(vtw_sh_rdata32),
        .sh_word_we(gs_fast_owner ? gs_sh_word_we : vtw_copy_busy ? vtw_copy_sh_word_we : vtw_sh_word_we),
        .sh_wdata32(gs_fast_owner ? 32'b0 : vtw_copy_busy ? vtw_copy_sh_wdata : vtw_sh_wdata32),
        .turbo_perf(vtw_turbo_perf),
        .video_diag(vtw_video_diag),
        .arm_req_valid(vtw_arm_go_pulse_q),
        .arm_req_addr(vtw_arm_addr_q),
        .arm_req_rw(vtw_arm_rw_q),
        .arm_req_wdata(vtw_arm_wdata_q),
        .arm_req_busy(vtw_arm_busy),
        .arm_resp_valid(vtw_arm_resp_valid),
        .arm_resp_rdata(vtw_arm_rdata),
        .arm_post_we(vtw_arm_post_pulse_q),
        .arm_post_addr(vtw_arm_post_addr_q),
        .arm_post_wdata(vtw_arm_post_wdata_q),
        .arm_post_ready(vtw_arm_post_ready),
        .arm_rw_flush_req(vtw_arm_rw_flush_pulse_q),
        .arm_rw_hold_release(vtw_arm_rw_release_pulse_q),
        .arm_rw_flush_done(vtw_arm_rw_flush_done),
        .arm_rw_hold_state(vtw_arm_rw_hold_state),
        .c074_state(vtw_c074_state),
        .bus_owned(vtw_bus_owned),
        .video_phase_1mhz(vtw_video_phase_1mhz),
        .dbg_core_pc(vtw_dbg_core_pc),
        .cnt_core_cycles(vtw_cnt_core_cycles),
        .cnt_bus_cycles(vtw_cnt_bus_cycles),
        .cnt_posted_writes(vtw_cnt_posted_writes),
        .post_fill(vtw_post_fill),
        .post_high_water(vtw_post_high_water),
        .cnt_post_drops(vtw_cnt_post_drops),
        .cnt_invalid_routes(vtw_cnt_invalid_routes),
        .dbg_vsss(vtw_dbg_vsss),
        .dbg_last_sync_addr(vtw_dbg_last_sync_addr),
        .dbg_last_sync_data(vtw_dbg_last_sync_data),
        .dbg_last_sync_rw(vtw_dbg_last_sync_rw),
        .dbg_irq_edges(vtw_dbg_irq_edges),
        .dbg_cxxx_ring(vtw_dbg_cxxx_ring),
        .dbg_c0_ring(vtw_dbg_c0_ring),
        .dbg_sync_write_check(vtw_dbg_sync_write_check),
        .dbg_sync_write_addr(vtw_dbg_sync_write_addr),
        .dbg_c000_context(vtw_dbg_c000_context),
        .dbg_c000_counts(vtw_dbg_c000_counts),
        .dbg_pc_trace(vtw_pc_history),
        .dbg_io_trace(vtw_io_history),
        .dbg_trace_status(vtw_history_status),
        .dbg_bus_faults(vtw_dbg_bus_faults)
    );

    // apple_bus_write_arbiter merges virtual-card responses and control-line
    // requests before they reach apple_bus_wrapper. ONE//e is appended at the
    // high index, so every existing client keeps its index. vTW and AD8088 can
    // both drive address/RW, but applicard_card blocks AD8088 whenever vTW or
    // the stand-alone motherboard is enabled.
    localparam int APPLE_BUS_CLIENT_COUNT = 13;
    // The physical bus has one more client, above the rest: the IIgs read
    // probe. The private ONE//e bus keeps the 13.
    localparam int PHYSICAL_BUS_CLIENT_COUNT = APPLE_BUS_CLIENT_COUNT + 1;
    localparam int GS_PROBE_CLIENT = APPLE_BUS_CLIENT_COUNT;
    globals::AppleBus_write [PHYSICAL_BUS_CLIENT_COUNT-1:0]
        policy_gated_client_writes;
    logic [PHYSICAL_BUS_CLIENT_COUNT-1:0] client_write_enable;

    // Slot 1 is shared. Only the Uthernet data registers at C094-C097
    // can return an Ethernet byte. All other slot-1 replies belong to SSC.
    wire iigs_uthernet_window = physical_ab_read.addr[15:2] == 14'h3025;
    wire [7:0] iigs_uthernet_reply_slots = iigs_uthernet_window ? 8'h02 : 8'h00;
    wire [7:0] iigs_ssc_reply_slots = iigs_uthernet_window ? 8'h00 : 8'h02;

    function automatic globals::AppleBus_write gate_iigs_reply(
        input globals::AppleBus_write reply,
        input logic [7:0] slots,
        input logic irq_enabled,
        input iigs_bus_permissions_t permissions
    );
        globals::AppleBus_write g;
        g = reply;
        if (permissions.force_off) begin
            g = '0;
        end else if (permissions.qualify) begin
            g.wr_data_en = reply.wr_data_en && (|(permissions.reply_slot & slots));
            g.assert_irq = reply.assert_irq && irq_enabled;
        end
        return g;
    endfunction



    /* Phase-strobe gating stops new card activity, but a card may still hold
     * an IRQ pending. Gate every output tuple with the same direct slot fact
     * so a C02D/identity fault releases shared lines in the same cycle. */
    assign client_write_enable = {
        gs_master_allowed,
        onee_enable_effective,
        (machine_inh_allowed || onee_enable_effective),
        (machine_inh_allowed || onee_enable_effective),
        phasor_slot4_enabled,
        card_slot2_bus_enable,
        (card_slot5_enable && card_host_enable_mask[5]),
        card_slot1_bus_enable,
        card_ssc_bus_enable,
        supersprite_bus_visible,
        disk2_bus_visible,
        (vtw_smartport_visible ||
         (slot7_overlay_devsel_visible && physical_slot7_io_read &&
          !physical_ab_read.m2sel)),
        !onee_enable_effective,
        (no_slot_clock_enabled && (|no_slot_clock_slot_mask))
    };

    // Mirror the three address grants. The final pad gate covers all
    // physical_bus_output_isolate terms, including ONE//e transitions.
    // Only the Appli-Card can master the address bus in slot 5. Decode
    // PC Transporter mode on the policy side, off the live request path.
    (* KEEP = "TRUE" *) wire slot5_pad_visible = card_host_enable_mask[5] && !pct_mode;
    apple_bus_pad_requests pad_requests_i (
        .legacy(machine_inh_allowed), .vtw_drive(vtw_ab_write.wr_addr_rw_en),
        .slot5_drive(applicard_ab_write.wr_addr_rw_en),
        .slot5_enabled(card_slot5_enable), .slot5_visible(slot5_pad_visible),
        .force_off(iigs_bus_permissions.force_off),
        .iigs(pad_identity_iigs), .identity_fault(machine_identity_fault),
        .b1(board_b1_valid), .onee(onee_enable_effective), .armed(gs_master_armed),
        .boot_busy(gs_boot_busy), .boot_drive(gs_boot_bus.wr_addr_rw_en),
        .probe_drive(gs_nonboot_bus.wr_addr_rw_en),
        .slot5_addr(applicard_ab_write.wr_addr), .vtw_addr(vtw_ab_write.wr_addr),
        .boot_addr(gs_boot_bus.wr_addr), .probe_addr(gs_nonboot_bus.wr_addr),
        .pad_addr(pad_addr),
        .legacy_request(pad_legacy_request), .gs_request(pad_gs_request)
    );

    apple_bus_client_policy_gate #(
        .NUM_CLIENTS(PHYSICAL_BUS_CLIENT_COUNT)
    ) apple_bus_client_policy_gate_i (
        .client_enable(client_write_enable),
        .client_writes({
            (gs_boot_busy ? gs_boot_bus : gs_nonboot_bus),
            onee_motherboard_ab_write,
            vtw_ab_write,
            brain_transplant_write,
            gate_iigs_reply(phasor_slot4_reply, 8'h10, iigs_rom_mask[4], iigs_bus_permissions),
            gate_iigs_reply(slot2_ab_write, 8'h04,
                (slot2_mouse_selected || slot2_phasor_selected) && iigs_rom_mask[2],
                iigs_bus_permissions),
            gate_iigs_reply(slot5_ab_write, 8'h20, pct_mode && iigs_rom_mask[5], iigs_bus_permissions),
            gate_iigs_reply(uthernet_ab_write, iigs_uthernet_reply_slots, 1'b0, iigs_bus_permissions),
            gate_iigs_reply(ssc_ab_write, iigs_ssc_reply_slots, 1'b0, iigs_bus_permissions),
            gate_iigs_reply(supersprite_ab_write, 8'h80, iigs_rom_mask[7], iigs_bus_permissions),
            gate_iigs_reply(disk2_ab_write, 8'h40, 1'b0, iigs_bus_permissions),
            gate_iigs_reply(smartport_ab_write, 8'h80, 1'b0, iigs_bus_permissions),
            gate_iigs_reply(boot_menu_ab_write, 8'h80, 1'b0, iigs_bus_permissions),
            gate_iigs_reply(no_slot_clock_ab_write, no_slot_clock_slot_mask, 1'b0, iigs_bus_permissions)
        }),
        .gated_writes(policy_gated_client_writes)
    );

    /* Keep the private ONE//e bus on the short, original card-response path.
     * Physical policy and live-select gates must never feed back through the
     * virtual bus: that creates a long card-to-card combinational path. This
     * raw branch cannot reach an Apple slot pin. The physical branch below
     * retains every policy gate and the wrapper's final pad interlocks. */
    apple_bus_write_arbiter #(
        .NUM_CLIENTS(APPLE_BUS_CLIENT_COUNT),
        .FAST_DATA_CLIENT(2),
        .FAST_ADDR_CLIENT(-1)
    ) apple_virtual_bus_write_arbiter_i (
        .inh_allowed(1'b1),
        .client_writes({
            onee_motherboard_ab_write,
            vtw_ab_write,
            brain_transplant_write,
            phasor_slot4_reply,
            slot2_ab_write,
            slot5_ab_write,
            uthernet_ab_write,
            ssc_ab_write,
            supersprite_ab_write,
            disk2_ab_write,
            smartport_ab_write,
            boot_menu_ab_write,
            no_slot_clock_ab_write
        }),
        .ab_write(virtual_ab_write_arb)
    );

    apple_bus_write_arbiter #(
        .NUM_CLIENTS(PHYSICAL_BUS_CLIENT_COUNT),
        .FAST_DATA_CLIENT(2),
        .FAST_ADDR_CLIENT(11),
        .GS_MASTER_CLIENT(GS_PROBE_CLIENT)
    )
    apple_bus_write_arbiter_i(
        // Virtual ownership uses the separate raw arbiter above. Physical
        // clients require the host grant even while ONE//e is selected.
        .inh_allowed(machine_inh_allowed),
        .gs_master_allowed(gs_master_allowed),
        .gs_scratch_cycle(gs_master_write),
        .client_writes(policy_gated_client_writes),
        .ab_write(ab_write_arb)
    );

    // AxiSimple card-control and diagnostic register mux.
    //   araddr 0x13: aux/RamWorks reads
    //   araddr 0x14: aux/RamWorks read deadline misses
    //   araddr 0x15: PS DMA requests admitted
    //   araddr 0x16: PS DMA requests completed
    //   araddr 0x17: aux/RamWorks writes
    //   araddr 0x18: late PSRAM serves
    //   araddr 0x1D: maximum PSRAM serve latency
    // Card control registers:
    //   araddr/awaddr 0x00: slot enable mask, bits 1..7 map to Apple slots
    //   araddr/awaddr 0x01: feature enable mask
    //                         bit 0 = DS1216E no-slot clock under this ROM
    //   araddr 0x02: current soft-switch snapshot from soft_switch_manager
    //   awaddr 0x03: reset release latch:
    //                   bit 0 = CPU0/frontend ready
    //                   bit 1 = CPU1/renderer ready
    //                   Apple RESET# releases when both are set
    //   araddr/awaddr 0x04: no-slot clock BCD time bits 31..0
    //   araddr/awaddr 0x05: no-slot clock BCD time bits 63..32
    //                         write low first, then high; high commits.
    //   araddr 0x06: no-slot clock Apple-write sequence counter
    //   awaddr 0x07: menu chime trigger, bit 0 starts the fixed PL chime.
    //   araddr/awaddr 0x08: Phasor pan low, AY0/AY1 six 4-bit values.
    //   araddr 0x09: Apple reset status, bits 7..0 reset assert sequence,
    //                 bit 8 = sampled Apple RES# level.
    //   araddr/awaddr 0x0A: Phasor pan high, AY2/AY3 six 4-bit values.
    //   araddr/awaddr 0x0C: Phasor audio controls, signed 5-bit fields:
    //                         bass, mid, treble, warmth, volume;
    //                         bit 25 selects PSG volume table (0=YM, 1=AY).
    //   araddr/awaddr 0x10: Disk II mechanical sound sample table base address.
    //   araddr/awaddr 0x11: Disk II mechanical sound control, bit 0 enables,
    //                         [11:8] volume, write-only [19:16] menu event.
    //   araddr/awaddr 0x5C-0x5F: ONE//e USB key FIFO, live keys/buttons,
    //                         paddles, and virtual warm-reset control.
    //   araddr/awaddr 0xAD-0xAF: slot-2 selection, presence, and staged
    //                         gamepad buttons; $AD commits the whole state.
    //
    // rdata MUST be registered (not always_comb): the axidouble crossbar's
    // addrdecode is OPT_REGISTERED=1 without OPT_LOWPOWER, so it advances
    // o_addr to next_araddr the cycle after a read fires. axidouble samples
    // M_AXI_RDATA in that already-advanced cycle, so a combinational slave
    // returns the next register's value (off-by-one shift). Registering the
    // mux adds the matching one-cycle latency.
    logic [31:0] as_client_rdata_q;
    always_ff @(posedge clk) begin
        if (!rstn[3]) begin
            card_slot_enable_mask_q <= card_slot_enable_normalize(CARD_CTRL_SLOT_ENABLE_RESET);
            card_feature_enable_mask_q <= 32'h0000_0000;
            reset_release_ready_q <= 32'h0000_0000;
            menu_chime_start_q <= 1'b0;
            phasor_pan_q <= PHASOR_PAN_RESET;
            phasor_audio_q <= PHASOR_AUDIO_RESET;
            eth_host_addr_q <= 16'h0000;
            eth_host_wdata_q <= 8'h00;
            eth_host_rdata_q <= 8'h00;
            eth_host_req_pulse <= 1'b0;
            eth_host_release_pulse <= 1'b0;
            eth_host_write_q <= 1'b0;
            eth_host_busy_q <= 1'b0;
            eth_host_done_q <= 1'b0;
            eth_host_error_q <= 1'b0;
            eth_host_seq_q <= 8'h00;
            disk2_sound_sample_base_q <= 32'h0000_0000;
            disk2_sound_control_q <= 32'h0000_0000;
            disk2_menu_sound_event_q <= 4'd0;
            nsc_time_shadow_q <= NSC_TIME_RESET;
            nsc_time_bcd_q <= NSC_TIME_RESET;
            nsc_write_seq_q <= 32'h0000_0000;
            apple_reset_seq_q <= 8'h00;
            ss_vram_addr_q <= 14'd0;
            ss_status_write_q <= 1'b0;
            ss_status_flags_q <= 7'd0;
            as_client_rdata_q <= 32'h0000_0000;
            egress_cfg_enable_q             <= 1'b0;
            egress_cfg_ring_base_q          <= 32'h0;
            egress_cfg_ring_size_log2_q     <= 5'd19; // 512 KB default
            egress_cfg_producer_ptr_addr_q  <= 32'h0;
            egress_cfg_consumer_ptr_q       <= 32'h0;
            egress_cfg_reset_pulse          <= 1'b0;
            sdd_trap_enable_q               <= 2'b00;
            sdd_cfg_enable_q                <= 1'b0;
            sdd_cfg_ring_base_q             <= 32'h0;
            sdd_cfg_ring_size_log2_q        <= 5'd17; // 128 KB default
            sdd_cfg_producer_ptr_addr_q     <= 32'h0;
            sdd_cfg_consumer_ptr_q          <= 32'h0;
            sdd_cfg_reset_pulse             <= 1'b0;
            machine_mode_q                  <= 2'd0;
            machine_m2sel_active_high       <= 1'b0;
            aux_provide_en_q                <= 1'b0;
            psram_dcount_q                  <= 5'd0;
            ramworks_en_q                   <= 1'b0;
            ramworks_16mb_q                 <= 1'b0;
            ramworks_private_q              <= 1'b0;
            post_main_wide_q                <= 1'b0;
            psram_dcount_edge_q             <= 1'b0;
            psram_dcount_wr_pulse_q         <= 1'b0;
            vtw_ctrl_q                      <= 32'h0000_0000;
            vtw_slowdown_q                  <= 32'h0000_0000;
            vtw_arm_go_pulse_q              <= 1'b0;
            vtw_arm_addr_q                  <= 16'h0000;
            vtw_arm_rw_q                    <= 1'b1;
            vtw_arm_wdata_q                 <= 8'h00;
            vtw_sync_done_q                 <= 1'b0;
            vtw_arm_post_pulse_q            <= 1'b0;
            vtw_arm_post_addr_q             <= 16'h0000;
            vtw_arm_post_wdata_q            <= 8'h00;
            vtw_arm_post_ready_status_q     <= 1'b0;
            vtw_arm_post_accept_count_q     <= 31'd0;
            vtw_arm_rw_flush_pulse_q        <= 1'b0;
            vtw_arm_rw_release_pulse_q      <= 1'b0;
            vtw_copy_release_q             <= 1'b0;
            vtw_arm_rw_flush_busy_q         <= 1'b0;
            vtw_arm_rw_flush_count_q        <= 30'd0;
        end else begin
            // Each writer latches its request until the last B response.
            egress_cfg_reset_pulse <= 1'b0;
            ss_status_write_q <= 1'b0;
            sdd_cfg_reset_pulse <= 1'b0;
            psram_dcount_wr_pulse_q <= 1'b0;
            forensics_clear_pulse <= 1'b0;
            busdbg_clear_pulse <= 1'b0;
            bm_aux_status_clear <= 1'b0;
            menu_chime_start_q <= 1'b0;
            disk2_menu_sound_event_q <= 4'd0;
            eth_host_req_pulse <= 1'b0;
            eth_host_release_pulse <= 1'b0;
            ssc_tx_pop_pulse <= 1'b0;
            ssc_tx_clear_pulse <= 1'b0;
            ssc_tx_ovf_clear_pulse <= 1'b0;
            vtw_arm_go_pulse_q <= 1'b0;
            vtw_arm_post_pulse_q <= 1'b0;
            vtw_arm_rw_flush_pulse_q <= 1'b0;
            vtw_arm_rw_release_pulse_q <= 1'b0;
            if (vtw_copy_release_q && !vtw_copy_busy) begin
                vtw_copy_release_q <= 1'b0;
                vtw_arm_rw_release_pulse_q <= 1'b1;
            end

            // The ready bit is a readback diagnostic only; software polls
            // the accept count. One clock of delay keeps the deep vTW post
            // decode cone out of the AXI readback mux.
            vtw_arm_post_ready_status_q <= vtw_arm_post_ready;
            if (vtw_arm_post_pulse_q && vtw_arm_post_ready) begin
                vtw_arm_post_accept_count_q <=
                    vtw_arm_post_accept_count_q + 31'd1;
            end
            if (vtw_arm_rw_flush_done) begin
                vtw_arm_rw_flush_busy_q  <= 1'b0;
                vtw_arm_rw_flush_count_q <= vtw_arm_rw_flush_count_q + 30'd1;
            end

            if (vtw_arm_resp_valid) begin
                vtw_sync_done_q <= 1'b1;
            end

            if (eth_host_done) begin
                eth_host_rdata_q <= eth_host_rdata;
                eth_host_busy_q <= 1'b0;
                eth_host_done_q <= 1'b1;
                eth_host_error_q <= eth_host_error_q | eth_host_error;
                eth_host_seq_q <= eth_host_seq_q + 8'd1;
            end

            if (apple_reset_assert_pulse) begin
                apple_reset_seq_q <= apple_reset_seq_q + 8'd1;
            end

            if (as_client.awvalid) begin
                case (as_common.awaddr)
                    CARD_CTRL_REG_SLOT_ENABLE_MASK: begin
                        card_slot_enable_mask_q <= card_slot_enable_normalize(
                            globals::apply_wstrb(
                                card_slot_enable_mask_q,
                                as_common.wdata,
                                as_common.wstrb
                            )
                        );
                    end
                    CARD_CTRL_REG_FEATURE_ENABLE_MASK: begin
                        card_feature_enable_mask_q <= globals::apply_wstrb(
                            card_feature_enable_mask_q,
                            as_common.wdata,
                            as_common.wstrb
                        );
                    end
                    CARD_CTRL_REG_RESET_RELEASE: begin
                        automatic logic [31:0] tmp = globals::apply_wstrb(
                            32'h0000_0000, as_common.wdata, as_common.wstrb);
                        reset_release_ready_q <=
                            reset_release_ready_q | (tmp & RESET_RELEASE_READY_MASK);
                    end
                    CARD_CTRL_REG_NSC_TIME_LO: begin
                        nsc_time_shadow_q[31:0] <= globals::apply_wstrb(
                            nsc_time_shadow_q[31:0],
                            as_common.wdata,
                            as_common.wstrb
                        );
                    end
                    CARD_CTRL_REG_NSC_TIME_HI: begin
                        automatic logic [31:0] nsc_hi = globals::apply_wstrb(
                            nsc_time_shadow_q[63:32],
                            as_common.wdata,
                            as_common.wstrb
                        );
                        nsc_time_shadow_q[63:32] <= nsc_hi;
                        nsc_time_bcd_q <= {nsc_hi, nsc_time_shadow_q[31:0]};
                    end
                    CARD_CTRL_REG_MENU_CHIME: begin
                        menu_chime_start_q <= as_common.wstrb[0] && as_common.wdata[0];
                    end
                    CARD_CTRL_REG_PHASOR_PAN_LO: begin
                        automatic logic [31:0] pan_tmp = globals::apply_wstrb(
                            {8'h00, phasor_pan_q[23:0]},
                            as_vtw_phasor_wdata, as_vtw_phasor_wstrb);
                        phasor_pan_q[23:0] <= pan_tmp[23:0];
                    end
                    CARD_CTRL_REG_PHASOR_PAN_HI: begin
                        automatic logic [31:0] pan_tmp = globals::apply_wstrb(
                            phasor_pan_q[55:24],
                            as_vtw_phasor_wdata, as_vtw_phasor_wstrb);
                        phasor_pan_q[55:24] <= pan_tmp;
                    end
                    CARD_CTRL_REG_PHASOR_AUDIO: begin
                        phasor_audio_q <= globals::apply_wstrb(
                            phasor_audio_q, as_vtw_phasor_wdata, as_vtw_phasor_wstrb);
                    end
                    CARD_CTRL_REG_ETH_ADDR: begin
                        automatic logic [31:0] tmp = globals::apply_wstrb(
                            {16'h0000, eth_host_addr_q},
                            as_common.wdata,
                            as_common.wstrb);
                        eth_host_addr_q <= tmp[15:0];
                    end
                    CARD_CTRL_REG_ETH_DATA: begin
                        automatic logic [31:0] tmp = globals::apply_wstrb(
                            {24'h000000, eth_host_wdata_q},
                            as_common.wdata,
                            as_common.wstrb);
                        eth_host_wdata_q <= tmp[7:0];
                    end
                    CARD_CTRL_REG_ETH_CMD: begin
                        eth_host_release_pulse <= as_common.wstrb[0] && as_common.wdata[2];
                        if ((as_common.wstrb[0] != 1'b0) &&
                            ((as_common.wdata & CARD_CTRL_ETH_CMD_GO) != 32'h0000_0000)) begin
                            /* The card latches the request even when it
                             * cannot start this cycle (pending latch),
                             * so done always arrives; only a GO while a
                             * previous op is still in flight is an
                             * error. */
                            if (!eth_host_busy_q) begin
                                eth_host_write_q <=
                                    ((as_common.wdata & CARD_CTRL_ETH_CMD_WRITE) !=
                                     32'h0000_0000);
                                eth_host_done_q <= 1'b0;
                                eth_host_error_q <= 1'b0;
                                eth_host_req_pulse <= 1'b1;
                                eth_host_busy_q <= 1'b1;
                            end else begin
                                eth_host_done_q <= 1'b1;
                                eth_host_error_q <= 1'b1;
                                eth_host_seq_q <= eth_host_seq_q + 8'd1;
                            end
                        end
                    end
                    CARD_CTRL_REG_SSC_CTRL: begin
                        if (as_common.wstrb[0] != 1'b0) begin
                            ssc_tx_pop_pulse       <= as_common.wdata[0];
                            ssc_tx_clear_pulse     <= as_common.wdata[1];
                            ssc_tx_ovf_clear_pulse <= as_common.wdata[2];
                        end
                    end
                    CARD_CTRL_REG_DISK2_SOUND_BASE: begin
                        disk2_sound_sample_base_q <= globals::apply_wstrb(
                            disk2_sound_sample_base_q, as_common.wdata, as_common.wstrb);
                    end
                    CARD_CTRL_REG_DISK2_SOUND_CONTROL: begin
                        automatic logic [31:0] disk2_sound_control_tmp =
                            globals::apply_wstrb(
                                disk2_sound_control_q,
                                as_common.wdata,
                                as_common.wstrb);
                        disk2_sound_control_q <=
                            disk2_sound_control_tmp & ~CARD_CTRL_DISK2_SOUND_EVENT_MASK;
                        if (as_common.wstrb[CARD_CTRL_DISK2_SOUND_EVENT_SHIFT / 8])
                            disk2_menu_sound_event_q <=
                                disk2_sound_control_tmp[
                                    CARD_CTRL_DISK2_SOUND_EVENT_SHIFT +: 4];
                    end
                    8'h20: begin
                        automatic logic [31:0] tmp = globals::apply_wstrb(
                            {31'b0, egress_cfg_enable_q}, as_common.wdata, as_common.wstrb);
                        egress_cfg_enable_q <= tmp[0];
                    end
                    8'h21: egress_cfg_ring_base_q <= globals::apply_wstrb(
                                egress_cfg_ring_base_q, as_common.wdata, as_common.wstrb);
                    8'h22: begin
                        automatic logic [31:0] tmp = globals::apply_wstrb(
                            {27'b0, egress_cfg_ring_size_log2_q},
                            as_common.wdata, as_common.wstrb);
                        egress_cfg_ring_size_log2_q <= tmp[4:0];
                    end
                    8'h23: egress_cfg_producer_ptr_addr_q <= globals::apply_wstrb(
                                egress_cfg_producer_ptr_addr_q, as_common.wdata, as_common.wstrb);
                    8'h24: egress_cfg_consumer_ptr_q <= globals::apply_wstrb(
                                egress_cfg_consumer_ptr_q, as_common.wdata, as_common.wstrb);
                    8'h25: egress_cfg_reset_pulse <= as_common.wstrb[0] && as_common.wdata[0];
                    8'h50: begin
                        automatic logic [31:0] tmp = globals::apply_wstrb(
                            {22'b0, sdd_freeze_reason, 5'b0, sdd_trap_enable_q, sdd_cfg_enable_q}, as_common.wdata, as_common.wstrb);
                        sdd_cfg_enable_q <= tmp[0];
                        sdd_trap_enable_q <= tmp[2:1];
                    end
                    8'h51: sdd_cfg_ring_base_q <= globals::apply_wstrb(
                                sdd_cfg_ring_base_q, as_common.wdata, as_common.wstrb);
                    8'h52: begin
                        automatic logic [31:0] tmp = globals::apply_wstrb(
                            {27'b0, sdd_cfg_ring_size_log2_q},
                            as_common.wdata, as_common.wstrb);
                        sdd_cfg_ring_size_log2_q <= tmp[4:0];
                    end
                    8'h53: sdd_cfg_producer_ptr_addr_q <= globals::apply_wstrb(
                                sdd_cfg_producer_ptr_addr_q, as_common.wdata, as_common.wstrb);
                    8'h54: sdd_cfg_consumer_ptr_q <= globals::apply_wstrb(
                                 sdd_cfg_consumer_ptr_q, as_common.wdata, as_common.wstrb);
                    8'h55: sdd_cfg_reset_pulse <= as_common.wstrb[0] && as_common.wdata[0];
                    8'h60: begin
                        /* A PS command may restrict an unknown/legacy host,
                         * but cannot downgrade a latched GS or invert its
                         * active-low /M2SEL input. */
                        if (boot_menu_machine_id == 4'd4) begin
                            machine_mode_q <= 2'd3;
                            machine_m2sel_active_high <= 1'b0;
                        end else if (machine_identity_fault) begin
                            machine_mode_q <= 2'd0;
                            machine_m2sel_active_high <= 1'b0;
                        end else begin
                            machine_mode_q <= as_common.wdata[1:0];
                            machine_m2sel_active_high <= as_common.wdata[2];
                        end
                    end
                    8'h61: aux_provide_en_q <= as_common.wdata[0];
                    /* (aux_provide is also force-dropped by the boot
                     * ROM's aux probe -- see bm_aux_probe_pulse term
                     * below this case block.) */
                    8'h62: begin
                        ramworks_en_q   <= as_common.wdata[0];
                        ramworks_16mb_q <= as_common.wdata[1];
                        ramworks_private_q <= as_common.wdata[2];
                    end
                    8'h63: begin
                        psram_dcount_q          <= as_common.wdata[4:0];
                        psram_dcount_edge_q     <= as_common.wdata[5];
                        psram_dcount_wr_pulse_q <= 1'b1;
                    end
                    8'h64: forensics_clear_pulse <= 1'b1;
                    /* Bus-capture forensics: any write clears the wrapper
                     * counters and the mouse DEVSEL write ring. */
                    8'h2D: busdbg_clear_pulse <= 1'b1;
                    8'h35: post_main_wide_q <= as_common.wdata[0];
                    8'h6A: bm_aux_status_clear <= 1'b1;
                    CARD_CTRL_REG_SS_VRAM_ADDR: begin
                        automatic logic [31:0] a = globals::apply_wstrb(
                            {18'b0, ss_vram_addr_q}, as_common.wdata, as_common.wstrb);
                        ss_vram_addr_q <= a[13:0];
                    end
                    CARD_CTRL_REG_SS_SPR_FLAGS: begin
                        automatic logic [31:0] f = globals::apply_wstrb(
                            {25'b0, ss_status_flags_q}, as_common.wdata, as_common.wstrb);
                        ss_status_write_q <= as_common.wstrb[0];
                        ss_status_flags_q <= f[6:0];
                    end
                    CARD_CTRL_REG_VTW_CTRL: begin
                        vtw_ctrl_q <= globals::apply_wstrb(
                            vtw_ctrl_q, as_common.wdata, as_common.wstrb);
                    end
                    CARD_CTRL_REG_VTW_SLOWDOWN: begin
                        vtw_slowdown_q <= globals::apply_wstrb(
                            vtw_slowdown_q, as_common.wdata, as_common.wstrb);
                    end
                    CARD_CTRL_REG_VTW_SYNC_CMD: begin
                        vtw_arm_addr_q     <= as_vtw_phasor_wdata[15:0];
                        vtw_arm_wdata_q    <= as_vtw_phasor_wdata[23:16];
                        vtw_arm_rw_q       <= as_vtw_phasor_wdata[24];
                        vtw_arm_go_pulse_q <= 1'b1;
                        vtw_sync_done_q    <= 1'b0;
                    end
                    CARD_CTRL_REG_VTW_POST_PUSH: begin
                        vtw_arm_post_addr_q  <= as_vtw_phasor_wdata[15:0];
                        vtw_arm_post_wdata_q <= as_vtw_phasor_wdata[23:16];
                        vtw_arm_post_pulse_q <= 1'b1;
                    end
                    CARD_CTRL_REG_VTW_RW_FLUSH: begin
                        if (as_common.wdata[0] && !vtw_arm_rw_flush_busy_q) begin
                            vtw_arm_rw_flush_pulse_q <= 1'b1;
                            vtw_arm_rw_flush_busy_q  <= 1'b1;
                        end
                        if (as_common.wstrb[0] && as_common.wdata[1]) begin
                            if (vtw_copy_busy)
                                vtw_copy_release_q <= 1'b1;
                            else
                                vtw_arm_rw_release_pulse_q <= 1'b1;
                        end
                    end
                    default: begin
                    end
                endcase
            end

            if (bm_aux_probe_pulse) begin
                aux_provide_en_q <= 1'b0;
            end

            if (nsc_write_time_strobe) begin
                nsc_time_shadow_q <= nsc_write_time_bcd;
                nsc_time_bcd_q <= nsc_write_time_bcd;
                nsc_write_seq_q <= nsc_write_seq_q + 32'd1;
            end

            case (as_common.araddr)
                8'hC6: as_client_rdata_q <= board_status;
                CARD_CTRL_REG_GS_PROBE_CTRL: as_client_rdata_q <=
                    {23'd0, gs_reset_available, 3'b111, gs_probe_allowed, machine_identity_fault,
                     board_b1_valid, machine_identity_iigs, gs_probe_armed_q};
                CARD_CTRL_REG_GS_PROBE_CMD: as_client_rdata_q <=
                    {gs_probe_busy || gs_probe_go_q, gs_probe_done && !gs_probe_go_q,
                     gs_write_attempted, gs_fail_reason, gs_probe_error,
                     2'b00, gs_probe_done_count, 5'd0, gs_active_mode, gs_cpu_reads};
                CARD_CTRL_REG_GS_PROBE_FAIL: as_client_rdata_q <= 32'd0;
                GS_BOOT_CTRL: as_client_rdata_q <= gs_boot_status;
                GS_BOOT_FETCH: as_client_rdata_q <= gs_boot_fetch;
                GS_BOOT_COUNT: as_client_rdata_q <= gs_boot_count;
                GS_TRACE_INDEX: as_client_rdata_q <= {16'h4754, 2'd0, gs_trace_frozen,
                                                     gs_trace_rolling, boot_menu_oa_sample, gs_trace_count};
                GS_TRACE_LO: as_client_rdata_q <= gs_trace_data[31:0];
                GS_TRACE_HI: as_client_rdata_q <= gs_trace_data[63:32];
                GS_TRACE_SKIP: as_client_rdata_q <= {8'd0, gs_trace_base};
                GS_TRACE_FAULT: as_client_rdata_q <= gs_trace_fault;
                GS_TRACE_C068: as_client_rdata_q <= gs_trace_c068;
                CARD_CTRL_REG_GS_PROBE_DATA: as_client_rdata_q <=
                    {11'd0, gs_probe_index_q, 6'd0, gs_probe_sample};
                CARD_CTRL_REG_SLOT_ENABLE_MASK:   as_client_rdata_q <= card_slot_enable_mask_q;
                CARD_CTRL_REG_FEATURE_ENABLE_MASK: as_client_rdata_q <= card_feature_enable_mask_q;
                CARD_CTRL_REG_SOFTSW_STATE:        as_client_rdata_q <= {10'h000, current_softswitch_state};
                CARD_CTRL_REG_NSC_TIME_LO:         as_client_rdata_q <= nsc_time_bcd_q[31:0];
                CARD_CTRL_REG_NSC_TIME_HI:         as_client_rdata_q <= nsc_time_bcd_q[63:32];
                CARD_CTRL_REG_NSC_WRITE_SEQ:       as_client_rdata_q <= nsc_write_seq_q;
                CARD_CTRL_REG_MENU_CHIME:          as_client_rdata_q <= 32'h0000_0000;
                CARD_CTRL_REG_PHASOR_PAN_LO:       as_client_rdata_q <= {8'h00, phasor_pan_q[23:0]};
                /* CPU1 already polls this word for reset sequencing. Bit 9
                 * marks vTW-owned cycles that need the renderer's selective
                 * one-cycle video-switch lookahead; no extra AXI read is
                 * added to the cycle-render loop. */
                CARD_CTRL_REG_APPLE_RESET_STATUS:  as_client_rdata_q <= {
                    21'h000000, shr_capture_active_w,
                    vtw_video_phase_1mhz,
                    ab_read.res, apple_reset_seq_q
                };
                CARD_CTRL_REG_PHASOR_PAN_HI:       as_client_rdata_q <= phasor_pan_q[55:24];
                CARD_CTRL_REG_PHASOR_AUDIO:        as_client_rdata_q <= phasor_audio_q;
                CARD_CTRL_REG_ETH_ADDR:            as_client_rdata_q <= {16'h0000, eth_host_addr_q};
                CARD_CTRL_REG_ETH_DATA:            as_client_rdata_q <= {24'h000000, eth_host_wdata_q};
                CARD_CTRL_REG_ETH_CMD:             as_client_rdata_q <= {30'h00000000,
                                                                         eth_host_write_q,
                                                                         1'b0};
                CARD_CTRL_REG_ETH_STATUS:          as_client_rdata_q <= {
                    8'h00,
                    eth_host_seq_q,
                    eth_host_rdata_q,
                    4'h0,
                    eth_host_error_q,
                    eth_host_done_q,
                    eth_host_busy_q,
                    eth_host_ready
                };
                CARD_CTRL_REG_SSC_STATUS:          as_client_rdata_q <= {
                    14'h0000, card_ssc_enable, ssc_tx_overflow,
                    4'h0, ssc_tx_count
                };
                CARD_CTRL_REG_SSC_HEAD:            as_client_rdata_q <= {
                    23'h000000, ssc_tx_head_valid, ssc_tx_head
                };
                CARD_CTRL_REG_SSC_ACIA:            as_client_rdata_q <= {
                    16'h0000, ssc_acia_control, ssc_acia_command
                };
                CARD_CTRL_REG_DISK2_SOUND_BASE:    as_client_rdata_q <= disk2_sound_sample_base_q;
                CARD_CTRL_REG_DISK2_SOUND_CONTROL: as_client_rdata_q <= disk2_sound_control_q;
                8'h13:   as_client_rdata_q <= dbg_apple_access_count;
                8'h14:   as_client_rdata_q <= dbg_apple_miss_count;
                8'h15:   as_client_rdata_q <= dbg_dma_admit_count;
                8'h16:   as_client_rdata_q <= dbg_dma_complete_count;
                8'h18:   as_client_rdata_q <= dbg_serve_late_count;
                8'h1D:   as_client_rdata_q <= dbg_serve_max_latency;
                8'h17:   as_client_rdata_q <= dbg_aux_write_count;
                8'h20:   as_client_rdata_q <= {31'b0, egress_cfg_enable_q};
                8'h21:   as_client_rdata_q <= egress_cfg_ring_base_q;
                8'h22:   as_client_rdata_q <= {27'b0, egress_cfg_ring_size_log2_q};
                8'h23:   as_client_rdata_q <= egress_cfg_producer_ptr_addr_q;
                8'h24:   as_client_rdata_q <= egress_cfg_consumer_ptr_q;
                8'h25:   as_client_rdata_q <= {1'b1, 29'b0, egress_reset_pending, egress_reset_toggle};
                8'h26:   as_client_rdata_q <= egress_stat_producer_ptr;
                8'h27:   as_client_rdata_q <= egress_stat_records_written;
                8'h28:   as_client_rdata_q <= egress_stat_gap_markers;
                8'h29:   as_client_rdata_q <= egress_stat_bursts_issued;
                8'h2A:   as_client_rdata_q <= egress_stat_full_stall_cycles;
                8'h2B:   as_client_rdata_q <= irqdbg_mouse_word;
                8'h2C:   as_client_rdata_q <= irqdbg_phasor_word;
                /* Bus-capture forensics (write 0x2D clears all of these). */
                8'h2D:   as_client_rdata_q <= busdbg_quality;
                8'h2E:   as_client_rdata_q <= busdbg_tap_mismatch;
                8'h2F:   as_client_rdata_q <= busdbg_strobe_anom;
                8'h30:   as_client_rdata_q <= busdbg_tap_last;
                8'h31:   as_client_rdata_q <= busdbg_mring_q[31:0];
                8'h32:   as_client_rdata_q <= busdbg_mring_q[63:32];
                8'h33:   as_client_rdata_q <= busdbg_mring_q[95:64];
                8'h34:   as_client_rdata_q <= busdbg_mring_q[127:96];
                8'h35:   as_client_rdata_q <= {31'b0, post_main_wide_q};
                8'h3A:   as_client_rdata_q <= busdbg_ghost_write;
                CARD_CTRL_REG_VTW_WR_CHECK: as_client_rdata_q <=
                    vtw_dbg_sync_write_check;
                CARD_CTRL_REG_VTW_WR_ADDR:  as_client_rdata_q <=
                    {16'b0, vtw_dbg_sync_write_addr};
                CARD_CTRL_REG_VTW_C000_CTX: as_client_rdata_q <=
                    vtw_dbg_c000_context;
                CARD_CTRL_REG_VTW_C000_CNT: as_client_rdata_q <=
                    vtw_dbg_c000_counts;
                8'h50:   as_client_rdata_q <= {22'b0, sdd_freeze_reason, 5'b0, sdd_trap_enable_q, sdd_cfg_enable_q};
                8'h51:   as_client_rdata_q <= sdd_cfg_ring_base_q;
                8'h52:   as_client_rdata_q <= {27'b0, sdd_cfg_ring_size_log2_q};
                8'h53:   as_client_rdata_q <= sdd_cfg_producer_ptr_addr_q;
                8'h54:   as_client_rdata_q <= sdd_cfg_consumer_ptr_q;
                8'h55:   as_client_rdata_q <= {1'b1, 29'b0, sdd_reset_pending, sdd_reset_toggle};
                8'h56:   as_client_rdata_q <= sdd_stat_producer_ptr;
                8'h57:   as_client_rdata_q <= sdd_stat_records_written;
                8'h58:   as_client_rdata_q <= sdd_stat_gap_markers;
                8'h59:   as_client_rdata_q <= sdd_stat_bursts_issued;
                8'h5A:   as_client_rdata_q <= sdd_stat_full_stall_cycles;
                CARD_CTRL_REG_IIGS_LIVE_SLOTS: as_client_rdata_q <=
                    iigs_ownership_active ?
                    {iigs_rom_mask & 8'hF6,
                     iigs_io_mask & 8'hF6, 7'b0,
                     iigs_live_mask_valid, iigs_live_mask} : 32'd0;
                CARD_CTRL_REG_IIGS_POLICY: as_client_rdata_q <=
                    {30'd0, machine_identity_fault, machine_identity_iigs};
                CARD_CTRL_REG_ONEE: as_client_rdata_q <= {
                    8'hE1, 8'h00, 1'b1, 1'b0, ONEE_POWER_SENSE_PRESENT,
                    onee_inhibit_reason_status_q,
                    onee_physical_isolation_hold,
                    onee_selected,
                    onee_reselect_armed,
                    onee_activity_quiet,
                    onee_activity_lockout,
                    onee_activity_status_q,
                    onee_force_outputs_off,
                    physical_bus_isolate,
                    onee_enable_effective,
                    onee_request_q
                };
                CARD_CTRL_REG_ONEE_KEY_FIFO:
                    as_client_rdata_q <= onee_input_ps_rdata;
                CARD_CTRL_REG_ONEE_LIVE:
                    as_client_rdata_q <= onee_input_ps_rdata;
                CARD_CTRL_REG_ONEE_PADDLES:
                    as_client_rdata_q <= onee_input_ps_rdata;
                CARD_CTRL_REG_ONEE_CONTROL:
                    as_client_rdata_q <= onee_input_ps_rdata;
                CARD_CTRL_REG_ONEE_VIDEO:
                    as_client_rdata_q <= {30'b0,
                                          onee_video_50hz_active,
                                          onee_video_50hz_desired};
                8'h60:   as_client_rdata_q <= {29'b0,
                                               machine_m2sel_active_high_safe,
                                               machine_mode_effective};
                8'h61:   as_client_rdata_q <= {31'b0, aux_provide_en_q};
                // Bit 0 reports the RAM available to SmartPort and the memory API.
                8'h62:   as_client_rdata_q <= {29'b0, ramworks_private_q,
                                               ramworks_16mb_q, vtw_ramworks_enabled};
                8'h63:   as_client_rdata_q <= {26'b0,
                                               psram_dcount_edge_q,
                                               psram_dcount_q};
                8'h64:   as_client_rdata_q <= {25'b0,
                                               res_external_seen_sticky,
                                               res_internal_seen_sticky,
                                               res_seen_sticky,
                                               rstn_dip_sticky};
                8'h66:   as_client_rdata_q <= dbg_lost_cycle_count;
                8'h67:   as_client_rdata_q <= dbg_wq_drop_count;
                8'h68:   as_client_rdata_q <= {16'b0, dbg_wq_state};
                8'h69:   as_client_rdata_q <= {8'b0, dbg_miss_ctx};
                8'h6A:   as_client_rdata_q <= {30'b0, bm_aux_status};
                8'h65:   as_client_rdata_q <= {26'b0,
                                               sss.c8_select,
                                               sss.c8_internal_rom,
                                               sss.sw_slotc3rom,
                                               sss.sw_intcxrom};
                CARD_CTRL_REG_SS_REGS_LO:   as_client_rdata_q <= ss_regs[31:0];
                CARD_CTRL_REG_SS_REGS_HI:   as_client_rdata_q <= ss_regs[63:32];
                CARD_CTRL_REG_SS_STATUS:    as_client_rdata_q <=
                    {6'b0, ss_vdp_overlay, ss_apple_video, ss_frame, ss_status};
                CARD_CTRL_REG_SS_VRAM_DATA: as_client_rdata_q <= {24'b0, ss_vram_data};
                CARD_CTRL_REG_VTW_CTRL:        as_client_rdata_q <= vtw_ctrl_q;
                CARD_CTRL_REG_VTW_SLOWDOWN:    as_client_rdata_q <= vtw_slowdown_q;
                CARD_CTRL_REG_VTW_SHADOW_ADDR: as_client_rdata_q <= {14'b0, vtw_sh_addr_q};
                CARD_CTRL_REG_VTW_SHADOW_DATA: as_client_rdata_q <= {24'b0, vtw_sh_rdata_q};
                CARD_CTRL_REG_VTW_SYNC_CMD:    as_client_rdata_q <= {7'b0,
                                                                    vtw_arm_rw_q,
                                                                    vtw_arm_wdata_q,
                                                                    vtw_arm_addr_q};
                CARD_CTRL_REG_VTW_SYNC_STATUS: as_client_rdata_q <= {22'b0,
                                                                    vtw_sync_done_q,
                                                                    vtw_arm_busy,
                                                                    vtw_arm_rdata};
                CARD_CTRL_REG_VTW_STATUS:      as_client_rdata_q <= {vtw_dbg_core_pc,
                                                                    vtw_dbg_vsss,
                                                                    vtw_ctrl_q[1],
                                                                    vtw_enable_eff,
                                                                    vtw_bus_owned,
                                                                    vtw_c074_state};
                CARD_CTRL_REG_VTW_CNT_CORE:    as_client_rdata_q <= vtw_cnt_core_cycles;
                CARD_CTRL_REG_VTW_CNT_BUS:     as_client_rdata_q <= vtw_cnt_bus_cycles;
                CARD_CTRL_REG_VTW_CNT_POSTED:  as_client_rdata_q <= vtw_cnt_posted_writes;
                CARD_CTRL_REG_VTW_POST_STATS:  as_client_rdata_q <= {vtw_cnt_post_drops[5:0],
                                                                    vtw_post_high_water,
                                                                    6'b0,
                                                                    vtw_post_fill};
                CARD_CTRL_REG_VTW_CNT_INVALID: as_client_rdata_q <= vtw_cnt_invalid_routes;
                CARD_CTRL_REG_VTW_LAST_SYNC:   as_client_rdata_q <= {vtw_dbg_irq_edges,
                                                                    vtw_dbg_last_sync_rw,
                                                                    vtw_dbg_last_sync_data,
                                                                    vtw_dbg_last_sync_addr};
                CARD_CTRL_REG_TURBO_PERF0: as_client_rdata_q <= vtw_turbo_perf[31:0];
                CARD_CTRL_REG_TURBO_PERF1: as_client_rdata_q <= vtw_turbo_perf[63:32];
                CARD_CTRL_REG_TURBO_PERF2: as_client_rdata_q <= vtw_turbo_perf[95:64];
                CARD_CTRL_REG_TURBO_PERF3: as_client_rdata_q <= vtw_turbo_perf[127:96];
                CARD_CTRL_REG_TURBO_PERF4: as_client_rdata_q <= vtw_turbo_perf[159:128];
                CARD_CTRL_REG_TURBO_PERF5: as_client_rdata_q <= vtw_turbo_perf[191:160];
                CARD_CTRL_REG_TURBO_PERF6: as_client_rdata_q <= vtw_turbo_perf[223:192];
                CARD_CTRL_REG_TURBO_PERF7: as_client_rdata_q <= vtw_turbo_perf[255:224];
                CARD_CTRL_REG_TURBO_PERF8: as_client_rdata_q <= vtw_turbo_perf[287:256];
                CARD_CTRL_REG_TURBO_PERF9:  as_client_rdata_q <= vtw_turbo_perf[319:288];
                CARD_CTRL_REG_TURBO_PERF10: as_client_rdata_q <= vtw_turbo_perf[351:320];
                CARD_CTRL_REG_TURBO_PERF11: as_client_rdata_q <= vtw_turbo_perf[383:352];
                CARD_CTRL_REG_TURBO_PERF12: as_client_rdata_q <= vtw_turbo_perf[415:384];
                CARD_CTRL_REG_VTW_KEYBOARD:
                    as_client_rdata_q <= {8'h4B, 14'd0, machine_is_iiplus,
                                          vtw_keyboard_active, 7'd0, vtw_keyboard_pending};
                CARD_CTRL_REG_VTW_JOYSTICK_PADDLES,
                CARD_CTRL_REG_VTW_JOYSTICK_CONTROL:
                    as_client_rdata_q <= vtw_joystick_ps_rdata;
                CARD_CTRL_REG_SLOT2_CONTROL,
                CARD_CTRL_REG_SLOT2_STATE_LO,
                CARD_CTRL_REG_SLOT2_STATE_HI:
                    as_client_rdata_q <= slot2_ps_rdata;
                CARD_CTRL_REG_VTW_POST_STATUS: as_client_rdata_q <= {vtw_arm_post_ready_status_q,
                                                                    vtw_arm_post_accept_count_q};
                CARD_CTRL_REG_VTW_RW_FLUSH:    as_client_rdata_q <= {vtw_arm_rw_flush_busy_q,
                                                                    vtw_arm_rw_hold_state,
                                                                    vtw_arm_rw_flush_count_q};
                CARD_CTRL_REG_VTW_SHADOW_DATA4_STATUS:
                    as_client_rdata_q <= {vtw_sh_word_ready && !vtw_copy_busy,
                                          vtw_sh_word_busy,
                                          vtw_sh_word_accept_count};
                CARD_CTRL_REG_VTW_SHADOW_READ4_DATA:
                    as_client_rdata_q <= vtw_sh_word_read_data;
                CARD_CTRL_REG_VTW_SHADOW_READ4_STATUS:
                    as_client_rdata_q <= {vtw_sh_word_read_ready && !vtw_copy_busy,
                                          vtw_sh_word_read_busy,
                                          vtw_sh_word_read_count};
                CARD_CTRL_REG_VTW_COPY_SOURCE:
                    as_client_rdata_q <= {8'd0, vtw_copy_source_q};
                CARD_CTRL_REG_VTW_COPY_DEST:
                    as_client_rdata_q <= {8'd0, vtw_copy_dest_q};
                CARD_CTRL_REG_VTW_COPY_LENGTH:
                    as_client_rdata_q <= {16'd0, vtw_copy_length_q};
                CARD_CTRL_REG_VTW_COPY_COMMAND:
                    as_client_rdata_q <= {28'd0, vtw_copy_aborted, vtw_copy_error,
                                          vtw_copy_done, vtw_copy_busy};
                CARD_CTRL_REG_VTW_COPY_COMPLETED:
                    as_client_rdata_q <= {16'd0, vtw_copy_completed};
                CARD_CTRL_REG_VTW_COPY_CAPS:
                    as_client_rdata_q <= 32'h56435031;
                CARD_CTRL_REG_VTW_CXXX_RING0:  as_client_rdata_q <= vtw_dbg_cxxx_ring[31:0];
                CARD_CTRL_REG_VTW_CXXX_RING1:  as_client_rdata_q <= vtw_dbg_cxxx_ring[63:32];
                CARD_CTRL_REG_VTW_CXXX_RING2:  as_client_rdata_q <= vtw_dbg_cxxx_ring[95:64];
                CARD_CTRL_REG_VTW_CXXX_RING3:  as_client_rdata_q <= vtw_dbg_cxxx_ring[127:96];
                CARD_CTRL_REG_VTW_C0_RING0:    as_client_rdata_q <= vtw_dbg_c0_ring[31:0];
                CARD_CTRL_REG_VTW_C0_RING1:    as_client_rdata_q <= vtw_dbg_c0_ring[63:32];
                CARD_CTRL_REG_VTW_C0_RING2:    as_client_rdata_q <= vtw_dbg_c0_ring[95:64];
                CARD_CTRL_REG_VTW_C0_RING3:    as_client_rdata_q <= vtw_dbg_c0_ring[127:96];
                CARD_CTRL_REG_VTW_TRACE_STATUS: as_client_rdata_q <= vtw_dbg_trace_status;
                CARD_CTRL_REG_VTW_BUS_FAULTS:   as_client_rdata_q <= vtw_dbg_bus_faults;
                8'h82: as_client_rdata_q <= vtw_dbg_io_trace[31:0];
                8'h83: as_client_rdata_q <= vtw_dbg_io_trace[63:32];
                8'h84: as_client_rdata_q <= vtw_dbg_io_trace[95:64];
                8'h85: as_client_rdata_q <= vtw_dbg_io_trace[127:96];
                8'h86: as_client_rdata_q <= vtw_dbg_io_trace[159:128];
                8'h87: as_client_rdata_q <= vtw_dbg_io_trace[191:160];
                8'h88: as_client_rdata_q <= vtw_dbg_io_trace[223:192];
                8'h89: as_client_rdata_q <= vtw_dbg_io_trace[255:224];
                8'h8A: as_client_rdata_q <= vtw_dbg_io_trace[287:256];
                8'h8B: as_client_rdata_q <= vtw_dbg_io_trace[319:288];
                8'h8C: as_client_rdata_q <= vtw_dbg_io_trace[351:320];
                8'h8D: as_client_rdata_q <= vtw_dbg_io_trace[383:352];
                8'h8E: as_client_rdata_q <= vtw_dbg_io_trace[415:384];
                8'h8F: as_client_rdata_q <= vtw_dbg_io_trace[447:416];
                8'h90: as_client_rdata_q <= vtw_dbg_io_trace[479:448];
                8'h91: as_client_rdata_q <= vtw_dbg_io_trace[511:480];
                8'h92: as_client_rdata_q <= vtw_dbg_pc_trace[31:0];
                8'h93: as_client_rdata_q <= vtw_dbg_pc_trace[63:32];
                8'h94: as_client_rdata_q <= vtw_dbg_pc_trace[95:64];
                8'h95: as_client_rdata_q <= vtw_dbg_pc_trace[127:96];
                8'h96: as_client_rdata_q <= vtw_dbg_pc_trace[159:128];
                8'h97: as_client_rdata_q <= vtw_dbg_pc_trace[191:160];
                8'h98: as_client_rdata_q <= vtw_dbg_pc_trace[223:192];
                8'h99: as_client_rdata_q <= vtw_dbg_pc_trace[255:224];
                default: as_client_rdata_q <= 32'h00000000;
            endcase
        end
    end
    assign as_client.rdata = as_client_rdata_q;

endmodule
