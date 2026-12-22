`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Virtual TransWarp core wrapper.
//
// Wraps the physical accelerator and ONE//e CPU with everything that makes it an Apple //e
// CPU running at configurable speed under the physical TransWarp's bus
// contract:
//
//   - vtw_shadow: 144 KB BRAM the core executes from (main/aux/ROM).
//   - A private soft_switch_manager instance fed one synthetic serve_en
//     pulse per core cycle: the vTW tracks //e banking state from its own
//     accesses (it is the CPU -- it sees every $C0xx access before the bus
//     does). Same module, same semantics as the motherboard-facing tracker.
//   - globals::translate_apple_addr against that private state routes every
//     core cycle: CACHE/ROM -> shadow, BUS ($C000-$CFFF) -> a real bus cycle
//     through vtw_bus_engine (core stalled, ~1-2 us, the real card's cost
//     profile), video-window writes -> shadow AND the posted write queue.
//   - Speed control: full-rate bursts (one core cycle per 4 fabric clocks),
//     a divided mode for menu presets, and a cycle-locked 1 MHz mode paced
//     on ab_read.data_en so consecutive core cycles land exactly one Apple
//     cycle apart -- cycle-counting detection probes (A2DeskTop) see a
//     stock machine, which the real TW fails.
//   - $C074 (0=fast, 1=1 MHz, 3=off-until-reset): decoded from the core's
//     own writes; the write still goes to the bus like the real card's.
//     A persisted compatibility override may ignore every write.
//
// Interrupts arrive through the physical pins: virtual cards assert IRQ on
// the real line via the arbiter, the wrapper samples it back, and the core
// sees it here -- one loop through the edge connector, exactly like the
// motherboard 6502 it replaces. Vector fetches route through the shadow
// with correct LC banking (strictly better than the real TW's reboot stub,
// same observable contract for a booted OS).
//
// ARM interface: shadow port B peek/poke, and a synchronous bus-cycle
// request port (active while the core is held) for the boot-time ROM copy
// over real bus reads -- works with any ROM revision, exactly like the
// real card's power-up copy.
//////////////////////////////////////////////////////////////////////////////////

module vtw_core_top (
    input  logic                    cpu_clock_source,
    input  logic                    clk,
    input  logic                    rstn,
    // A physical B1 probe may borrow the idle 65816. Its FIFO terminates
    // in the probe, with the regular vTW controller still held in reset.
    input  logic                    gs_test_run = 1'b0,
    input  logic                    gs_boot_run = 1'b0,
    input  logic [7:0]              gs_pace_divider = 8'd0,
    input  logic                    gs_extended = 1'b0,
    input  logic                    gs_disk_timing = 1'b0,
    output logic                    gs_vector_n,
    input  logic                    gs_test_ack = 1'b0,
    input  logic [7:0]              gs_test_rdata = 8'd0,
    output logic                    gs_test_valid, gs_test_rw,
    output logic                    gs_test_vpa, gs_test_vda, gs_test_active,
    output logic [23:0]             gs_test_addr,
    output logic [7:0]              gs_test_wdata,

    /* Session enable: vTW configured on AND the //e or II/II+ machine gate
     * satisfied. Must be asserted before Apple reset release. */
    input  logic                    enable,
    /* Session-latched physical host type. It selects only the electrically
     * safe parked-bus address; the accelerated personality remains a //e. */
    input  logic                    host_is_iiplus,
    /* The bus is the isolated ONE//e motherboard rather than a physical
     * Apple. Motherboard keyboard/status/button reads must then use the
     * shared responder, and every unclaimed bus read gets scanner data. */
    input  logic                    virtual_motherboard,
    input  logic                    cpu_65c02,
    /* ARM releases the core after the boot ROM copy. While low the core
     * is held in reset and the ARM owns the sync-cycle port. */
    input  logic                    core_run,
    /* Freeze the core without reset. Any in-flight access drains to its
     * completed state; gating only core_en then parks the CPU and access FSM
     * on the same cycle until pause clears. */
    input  logic                    pause,
    /* Pull the Apple RES# line low (open-collector, like CTRL-RESET).
     * The takeover sequence asserts this for ~100 ms so the whole machine
     * -- cards, MMU, PS reset detection -- restarts coherently before
     * the vTW core boots. A //e gets the guarded stock-CPU reset window; a
     * II/II+ keeps /DMA continuously asserted and resumes from shadow. */
    input  logic                    assert_apple_res,

    // Speed configuration (config menu / persisted profile). 16-bit
    // divider: the 0.05 MHz slug mode needs ~2667 fabric clks/cycle.
    input  logic [1:0]              speed_mode,   // 0=full, 1=divided, 2=1MHz, 3=TURBO
    input  logic [15:0]             pace_divider, // divided: min fabric clks/cycle
    /* Ignore every software write to the TransWarp speed register. Raising
     * this live also clears a value that software latched earlier, so the
     * selected menu/USB speed takes effect at once. The physical write still
     * reaches the Apple bus; only its vTW control effect is suppressed. */
    input  logic                    ignore_c074,

    /* Per-region slowdown (physical TransWarp DIP block 2). After the core
     * touches an enabled timing-sensitive region, it drops to cycle-locked
     * 1 MHz for slow_duration Apple cycles (retriggered on each access).
     * slow_region_en: [6:0] slots 1..7, [7] floating-bus/video timing
     * ($C019 and $C030-$C05F), [8] paddle, [9] reserved.
     * slow_duration = 0 disables the feature. */
    input  logic [9:0]              slow_region_en,
    input  logic [15:0]             slow_duration,

    /* Virtual Disk II read shortcut. Even-address reads in $C0E0-$C0EF
     * may run against the private card port. Odd reads, every CPU write,
     * and the whole Q7 write-mode interval retain the proven physical
     * 1 MHz path. The card may hold virtual time while CPU0 stages a track
     * or the DDR line cache catches up. */
    input  logic                    d2_active,
    // TURBO retains the existing MAX execution path while the drive spins,
    // so Disk II still receives one virtual tick per classic CPU cycle.
    input  logic                    d2_motor_active,
    output logic                    d2_req_valid,
    output logic [3:0]              d2_req_addr,
    input  logic                    d2_req_ready,
    input  logic                    d2_resp_valid,
    input  logic [7:0]              d2_resp_rdata,
    output logic                    d2_cycle_tick,
    output logic [3:0]              d2_cycle_ticks,
    output logic                    d2_native_cycle_active,
    input  logic                    d2_time_ready,
    input  logic                    d2_cache_time_ready,
    input  logic                    d2_write_timing_active,

    /* RamWorks 8 MB expansion (card-control register 0x62, i.e. the same
     * config bit that arms the motherboard-side PSRAM aux serving). When
     * set, the private translator emits banks 2..128 (2..255 with
     * ramworks_16mb) and the vTW serves
     * them from PSRAM at core speed through the line port below. When
     * clear, $C071/$C073 writes are ignored (stock 64K-aux //e semantics:
     * RamWorks probes see aliasing and size the machine correctly). */
    input  logic                    ramworks_en,
    /* With ramworks_en: also accept bank values 128..254 (16 MB). */
    input  logic                    ramworks_16mb,
    input  logic                    private_ramworks = 1'b0,

    /* Vertical-blank level from the video timing generator (same fabric
     * clock as this core -- no CDC). Feeds the synthesized $C019 RDVBLBAR
     * status read so accelerated code sees real frame timing regardless of
     * the host machine: an accelerated session is always an Enhanced //e,
     * and a II+ motherboard has no //e IOU to answer $C019. */
    input  logic                    video_vbl,

    /* Native scanner position. Floating-bus reads cannot sample the video
     * byte from the expansion-slot pins: the motherboard scanner fetch is
     * on its private memory bus during PHI1. Instead, the vTW reproduces
     * the //e scanner address and reads that byte from its main shadow. */
    input  logic                    video_mode_50hz,
    input  logic [8:0]              video_line,
    input  logic [6:0]              video_cycle,

    /* PS fallback for the main $6000-$9FFF posted-write window. The core
     * also tracks aux $9DF8 itself so an accelerated second-field load does
     * not race the physical capture and CPU1 service path. */
    input  logic                    post_main_wide,

    /* An armed linear-text buffer is another write-through window. The
     * physical capture path must see these writes even when the accelerated
     * core keeps ordinary program RAM only in its private shadow. */
    input  logic                    overlay_capture_armed,
    input  logic                    overlay_capture_bank_aux,
    input  logic [15:0]             overlay_capture_base,
    input  logic [15:0]             overlay_capture_limit,

    input  logic                    video_record_enable,
    output logic                    video_record_valid,
    output logic [16:0]             video_record_addr,
    output logic [7:0]              video_record_data,
    input  logic                    video_record_ready,
    /* 1 = a TURBO video write goes to the renderer only; it is not repeated
     * on the bus. In ONE//e the bus has no motherboard RAM, and the shadow
     * and the renderer already have the byte. Then no bytes are pending, so
     * no Cxxx access waits for them and no bank flush runs (40% of the time
     * in A2Desktop). The level must be 0 when something on the bus reads
     * video writes: the SDD tap, the text overlay capture. A change of the
     * level is safe at any time: bytes already pending still drain. */
    input  logic                    video_no_mirror = 1'b0,
    // Test switch: no bytes ahead for the core, so no fused fetch.
    input  logic                    fuse_disable = 1'b0,
    output logic                    video_direct_active,
    // During a deferred-bank flush, capture must retain the CPU's display
    // switch snapshot while the physical RAMWRT/PAGE2 steering is temporary.
    output logic                    video_sync_active,
    output logic                    video_sync_ramwrt,
    output logic                    video_sync_page2,

    input  globals::AppleBus_read   ab_read,
    output globals::AppleBus_write  ab_write,

    /* Arbiter-merged virtual-card IRQ assert (pre-pin). The core must not
     * depend on the physical IRQ pin round-trip for interrupts our own
     * cards generate: the open-drain pad -> slot net -> sampler loop has
     * proven electrically unreliable on the II/II+ host. The pin sample
     * term is kept so real slot cards still interrupt the core. */
    input  logic                    irq_assert_in,
    input  logic                    data_drive_in,
    input  logic [7:0]              data_drive_value_in,
    input  logic                    dbg_clear,

    /* Serve $C061-$C063 Apple-key reads internally as $00 (not pressed).
     * An accelerated session presents as an Enhanced //e, so software
     * legitimately polls the Apple keys -- but on a controller-less II/II+
     * host those addresses are the game-connector pushbuttons and FLOAT
     * HIGH ("pressed"). Set by the PS for II/II+ hosts (vtw ctrl bit 5);
     * clear it to restore real reads when a controller is attached. */
    input  logic                    iiplus_buttons_zero,

    /* Physical-host USB joystick takeover. ONE//e keeps its motherboard
     * input responder. The PS publishes presence/buttons/paddles together;
     * loss of presence restores the physical game connector immediately. */
    input  logic                    usb_keyboard_write = 1'b0,
    input  logic [15:0]             usb_keyboard_word = 16'd0,
    output logic                    usb_keyboard_pending,
    input  logic                    usb_joystick_active,
    input  logic [2:0]              usb_joystick_buttons,
    input  logic [31:0]             usb_joystick_paddles,

    /* PSRAM line port (psram_simple vtw client): 8-byte line reads and
     * writes for RamWorks banks. One op per background admission window,
     * so a miss costs up to ~one Apple bus cycle; the single-line cache
     * with write-allocate makes sequential traffic ~8x denser. */
    output logic                    rw_req_valid,
    output logic                    rw_req_rw,      // 1 = read line, 0 = write line
    output logic [23:0]             rw_req_addr,
    output logic [63:0]             rw_req_wline,
    input  logic                    rw_req_ready,
    input  logic                    rw_resp_valid,
    input  logic [63:0]             rw_resp_rline,

    /* SmartPort short-circuit. When the Appletini's own SmartPort card
     * owns slot 7, the core's accesses to its Apple surface (slot ROM,
     * expansion ROM, and the DATA/CTRL/DPOP registers) are served
     * fabric-internally instead of as 1 MHz bus cycles -- disk I/O then
     * runs at core speed. sp_active gates the whole path; the classifier
     * uses the core's private soft-switch state, so it stays correct on
     * a //e (INTCXROM/IOSEL) and a II+ (no MMU). During a vTW cold boot
     * targeting Disk II, sp_boot_suppress makes slot 7 read as an empty
     * slot until the boot scan reaches slot 6. */
    input  logic                    sp_active,   // SmartPort owns slot 7
    input  logic                    sp_boot_suppress,
    output logic                    sp_req_valid,
    output logic [2:0]              sp_req_target, // SP_TGT_* (see vtw_pkg use)
    output logic [10:0]             sp_req_addr,   // ROM offset
    output logic                    sp_req_rw,     // 1 = read, 0 = write
    output logic [7:0]              sp_req_wdata,
    input  logic                    sp_req_ready,
    input  logic                    sp_resp_valid,
    input  logic [7:0]              sp_resp_rdata,
    /* Exact private state for the SmartPort command snapshot. Bit 21 is
     * the effective wide-main video flag; bits 20:0 match SP_REG_SSS. */
    output logic [22:0]             sp_sss_snapshot,

    // ARM shadow access (port B), AxiSimple-mapped in apple_top.
    input  logic                    sh_en,
    input  logic [17:0]             sh_addr,
    input  logic                    sh_we,
    input  logic [7:0]              sh_wdata,
    output logic [7:0]              sh_rdata,
    output logic [31:0]             sh_rdata32,
    input  logic                    sh_word_we,
    input  logic [31:0]             sh_wdata32,

    // ARM synchronous bus access (boot ROM copy; honored only when the
    // core is held).
    input  logic                    arm_req_valid,
    input  logic [15:0]             arm_req_addr,
    input  logic                    arm_req_rw,
    input  logic [7:0]              arm_req_wdata,
    output logic                    arm_req_busy,
    output logic                    arm_resp_valid,  // 1-clk pulse
    output logic [7:0]              arm_resp_rdata,

    /* CPU0 posted-write injection. SmartPort uses this only while the core
     * waits for its command response: shadow RAM receives the block through
     * port B, while video-window bytes enter the same ordered queue used by
     * normal core writes. arm_post_ready is a true per-write handshake. */
    input  logic                    arm_post_we,
    input  logic [15:0]             arm_post_addr,
    input  logic [7:0]              arm_post_wdata,
    output logic                    arm_post_ready,

    /* CPU0 flush+hold for SmartPort direct copies into RamWorks. A
     * flush request freezes the core by gating core_en; once the
     * one-access-lookahead xstate FSM has drained clear of the RamWorks
     * cache states and the PSRAM channel is idle, the dirty line is
     * written back, the cache invalidated, and done pulsed. The core
     * stays frozen until arm_rw_hold_release, so the PS-DMA block write
     * cannot race any core access -- including an IRQ handler's stack
     * pushes into a RamWorks bank. Session end or Apple RES#
     * auto-releases: a wedged CPU0 must never leave the Apple frozen. */
    input  logic                    arm_rw_flush_req,
    input  logic                    arm_rw_hold_release,
    output logic                    arm_rw_flush_done,
    output logic                    arm_rw_hold_state,

    // Status / diagnostics (`:vtw status`).
    output logic [1:0]              c074_state,
    output logic                    bus_owned,
    output logic                    video_phase_1mhz,
    output logic [15:0]             dbg_core_pc,
    output logic [31:0]             cnt_core_cycles,
    output logic [31:0]             cnt_bus_cycles,
    output logic [31:0]             cnt_posted_writes,
    output logic [9:0]              post_fill,
    output logic [9:0]              post_high_water,
    output logic [31:0]             cnt_post_drops,
    output logic [31:0]             cnt_invalid_routes,

    /* Bench forensics: private //e switch state and the last completed
     * bus cycle -- `vtw status` prints both. dbg_vsss packing:
     * {intcxrom, slotc3rom, intc8rom, lc_read, lc_write, lc_bank2,
     *  altzp, ramrd, ramwrt, 80store, text}. */
    output logic [10:0]             dbg_vsss,
    output logic [15:0]             dbg_last_sync_addr,
    output logic [7:0]              dbg_last_sync_data,
    output logic                    dbg_last_sync_rw,
    /* Saturating count of IRQ assertions the core observed (falling
     * edges of the filtered line). Distinguishes "sampling fix worked,
     * no interrupts" from "a card is genuinely pulling IRQ". */
    output logic [6:0]              dbg_irq_edges,
    /* Last eight $C1xx-$CFFF bus cycles, newest in [15:0]. */
    output logic [8*16-1:0]         dbg_cxxx_ring,
    /* Last eight $C00x/$C01x soft-switch cycles with data (see engine). */
    output logic [8*16-1:0]         dbg_c0_ring,
    output logic [31:0]             dbg_sync_write_check,
    output logic [15:0]             dbg_sync_write_addr,
    output logic [31:0]             dbg_c000_context,
    output logic [31:0]             dbg_c000_counts,
    /* Event-frozen forensic traces, re-armed by `busdbg clear`.
     * PC entries are instruction-fetch addresses; I/O entries are packed
     * by vtw_bus_engine. TRACE_STATUS: [0] frozen, [2:1] reason
     * (2=$C000 bit7, 3=internal $C600). RESET source is recorded
     * independently and the rings continue through RESET so they retain
     * the post-reset ROM path. */
    output logic [16*16-1:0]        dbg_pc_trace,
    output logic [16*32-1:0]        dbg_io_trace,
    output logic [31:0]             dbg_trace_status,
    output logic [31:0]             dbg_bus_faults,
    output logic [415:0]            turbo_perf,
    // Diagnostic counters of the video path and the ARM hold:
    // [31:0] full video drains, [63:32] clocks in a drain, [95:64] clocks
    // the CPU waited because the record queue to the ARM was full,
    // [127:96] ARM holds, [159:128] clocks in an ARM hold,
    // [191:160] waits for the record queue (number), [223:192] the longest
    // of those waits in clocks, [255:224] the longest drain in clocks,
    // [287:256] video records sent to the renderer.
    output logic [287:0]            video_diag
);

    import globals::*;
    import vtw_shadow_pkg::*;
    import vtw_pkg::*;

    // ------------------------------------------------------------------
    // Core
    // ------------------------------------------------------------------
    logic        core_en;
    logic [15:0] core_addr;
    logic [7:0]  core_data_out;
    logic        core_sync;
    logic [3:0]  core_cycle_ticks;
    /* Normal CPU response register. Shadow BRAM, bus engine, RamWorks,
     * SmartPort and status responses share this register. TURBO captures
     * into turbo_rdata_q so its cache has a short, separate input path. */
    logic [7:0]  core_data_in_q;
    logic        core_rwb;
    wire         turbo_execute;
    wire         turbo_complete;
    wire         turbo_hit;
    wire         turbo_shadow_write;
    wire [7:0]   turbo_rdata;
    (* DONT_TOUCH = "TRUE" *) logic [7:0] turbo_rdata_q;
    wire [7:0]   core_data_in;
    logic [17:0] turbo_write_phys_q;
    /* TURBO code prefetch. In the clock that completes a cached read, the
     * second cache port reads the byte at the address that PC will most
     * probably have next. If the core then asks for exactly that byte, the
     * cycle completes in one fabric clock, without the lookup clock. The
     * entry lives for one clock only. After a cached write it is used only
     * if the write was to a different byte. */
    wire         core_addr_is_pc;
    wire [1:0]   core_pc_move;
    logic        cycle_is_pc_q;
    logic        pf_valid_q;
    logic        pf_is_code_q;
    logic        pf_expects_fusion_q;
    logic [15:0] pf_addr_q;
    (* DONT_TOUCH = "TRUE" *) logic [7:0] pf_rdata_q;
    logic        pf_tag0_hit, pf_tag1_hit;
    wire         pf_complete;
    wire         pf_accept;
    /* Fused fetch. With an opcode the core also gets the two code bytes
     * after it, when they are in the same cache word, and then does the
     * operand cycles in the opcode step. */
    wire [1:0]   pf_operand_count;
    wire [15:0]  turbo_rahead;
    wire [1:0]   turbo_rahead_valid;
    logic [15:0] turbo_ahead_q;
    logic [1:0]  turbo_ahead_valid_q;
    logic [15:0] pf_ahead_q;
    logic [1:0]  pf_ahead_valid_q;
    logic        pf_op_word1_q;    // the opcode is in the second word
    logic [1:0]  pf_ahead_word1_q; // the same for the two bytes ahead
    logic [1:0]  pf_ahead_in_q;    // the byte ahead is inside the window
    wire [1:0]   core_ahead_valid;
    wire [15:0]  core_ahead_data;

    /* Motherboard RES# resets the core through the shadow's reset vector;
     * /DMA stays held (vtw_bus_engine). CTRL-RESET with the vTW disabled
     * is the cold handback path, handled at the session level. The session
     * global reset asserts asynchronously and releases synchronously. The
     * remaining session gates are already in this clock domain, so register
     * their conjunction before it drives the core's async-clear pins. */
    wire  core_reset_domain_n;
    logic core_res_n;
    logic gs_test_q;

    reset_sync core_reset_sync_i (
        .clk(clk),
        .arst_n(rstn),
        .srst_n(core_reset_domain_n)
    );

    always_ff @(posedge clk) begin
        if (!core_reset_domain_n) begin
            core_res_n <= 1'b0;
        end
        else begin
            core_res_n <= enable && core_run && ab_read.res && !gs_test_q;
        end
    end

    /* Interrupt merge: our own virtual cards' asserts reach the core
     * directly; the sampled physical line keeps real slot cards working.
     * ab_read.irq is the filtered LINE level (1 = released). */
    /* Register the merged level. The card asserts pass the bus reset and
     * permission gates first; unregistered, that chain ran on into the
     * CPU's flag and state logic. An interrupt level may lag one clock. */
    wire raw_core_irq_n = ab_read.irq & ~irq_assert_in;
    logic core_irq_n = 1'b1;
    always_ff @(posedge clk) begin
        core_irq_n <= !rstn || raw_core_irq_n;
    end

    // Select the CPU while both cores are in reset. A live control-register
    // write cannot change the running instruction.
    logic legacy_cpu_q;
    always_ff @(posedge clk) begin
        if (!core_res_n)
            legacy_cpu_q <= cpu_65c02;
    end
    wire legacy_res_n = core_res_n && legacy_cpu_q;
    wire acc_res_n = core_res_n && !legacy_cpu_q;
    wire [15:0] legacy_addr, legacy_pc, acc_pc;
    wire [7:0] legacy_wdata, acc_wdata;
    wire legacy_rw, legacy_sync, legacy_code;
    wire [3:0] legacy_ticks;
    wire [1:0] legacy_prefetch_count;
    wire [23:0] acc_addr;
    wire acc_rw, acc_vda, acc_vpa, acc_active;
    wire [23:0] acc_pin_addr;
    wire [15:0] acc_pin_pc;
    wire [7:0] acc_pin_wdata;
    wire acc_pin_rw, acc_pin_vda, acc_pin_vpa, acc_pin_active;
    logic acc_request_valid;
    wire request_ready = legacy_cpu_q || acc_request_valid;
    wire core_valid = legacy_cpu_q || (acc_active && (acc_vpa || acc_vda));
    wire core_bank_zero = legacy_cpu_q || acc_addr[23:16] == 8'h00;
    wire core_legacy_access = core_valid && core_bank_zero;

    assign core_addr = legacy_cpu_q ? legacy_addr : acc_addr[15:0];
    assign core_rwb = legacy_cpu_q ? legacy_rw : acc_rw;
    assign core_data_out = legacy_cpu_q ? legacy_wdata : acc_wdata;
    assign core_sync = legacy_cpu_q ? legacy_sync : (acc_active && acc_vpa && acc_vda);
    assign core_addr_is_pc = legacy_cpu_q ? legacy_code : (acc_active && acc_rw && acc_vpa);
    // A 65816 request carries the guest cycles since the request before it.
    logic [3:0] acc_ticks_q;
    assign core_cycle_ticks = legacy_cpu_q ? legacy_ticks : acc_ticks_q;
    assign pf_operand_count = legacy_cpu_q ? legacy_prefetch_count : 2'd0;
    assign dbg_core_pc = legacy_cpu_q ? legacy_pc : acc_pc;

    // The 65816 runs in vtw_acc_island on its own clock and sends its bus
    // cycles here through a FIFO. acc_phase steps this side: the request at
    // the head is sampled while it is low and may retire while it is high.
    logic acc_phase = 1'b1;
    always_ff @(posedge clk)
        acc_phase <= !acc_phase;
    wire island_ready, acc_locked, req_valid, req_respond, island_valid;
    always_ff @(posedge clk)
        gs_test_q <= rstn && gs_test_run && !enable && !core_res_n && !virtual_motherboard;
    assign req_valid = island_valid && !gs_test_q;
    assign gs_test_valid = gs_test_q && island_ready && island_valid && req_respond;
    assign gs_test_addr = acc_pin_addr;
    assign gs_test_wdata = acc_pin_wdata;
    assign {gs_test_rw, gs_test_vpa, gs_test_vda, gs_test_active} =
        {acc_pin_rw, acc_pin_vpa, acc_pin_vda, acc_pin_active};
    wire gs_reply = gs_test_valid && gs_test_ack;
    wire [3:0] req_ticks;
    logic acc_respond_q;
    // A request that expects no reply is a cycle the CPU has already
    // finished. It still retires while the core is paused or held.
    wire acc_drain = !legacy_cpu_q && !acc_respond_q;
    wire core_hold;
    wire acc_req_pop;
    wire acc_permit, acc_reply_writable, acc_invalidate;
    wire [3:0] acc_pace_clocks;
    // Cache entry sampled from the live CPU address on the middle edge.
    // Raw outputs are registered there; the tags are checked afterwards.
    logic [7:0] acc_fast_wbyte_q, acc_fast_lbyte_q;
    logic acc_fast_valid_q, acc_fast_lvalid_q;
    logic acc_fast_low_q, acc_fast_region_q, acc_fast_stable_q;
    logic acc_fast_laux_q;
    wire [7:0] acc_fast_data = acc_fast_low_q ? acc_fast_lbyte_q : acc_fast_wbyte_q;
    // The whole sampled words, offered to the CPU's own cache.
    logic [31:0] acc_fast_word_q, acc_fast_lword_q;
    wire acc_fast_complete;
    logic acc_shadow_fill_q;
    // Write-map entry sampled with it, for a store.
    logic [18:0] acc_fast_map_q;
    logic acc_fast_wvalid_q;
    wire [9:0] acc_fast_wpage_q = acc_fast_map_q[9:0];
    wire acc_store_port, acc_fast_store;
    wire acc_store_pending;
    (* KEEP = "TRUE" *) wire cache_store_select;

    // Sample the CPU pins on the fabric edge between CPU clock edges.
    // Hold that request until the bus controller retires it. A reset or
    // retirement discards the old pins before another access can start.
    logic [23:0] acc_addr_q;
    logic [15:0] acc_pc_q;
    logic [7:0] acc_wdata_q;
    logic acc_rw_q, acc_vda_q, acc_vpa_q, acc_active_q;
    always_ff @(posedge clk) begin
        if (!acc_phase) begin
            acc_addr_q <= acc_pin_addr;
            acc_pc_q <= acc_pin_pc;
            acc_wdata_q <= acc_pin_wdata;
            // An empty FIFO shows an old entry. Sample an idle cycle then.
            {acc_rw_q, acc_vda_q, acc_vpa_q, acc_active_q} <= req_valid ?
                {acc_pin_rw, acc_pin_vda, acc_pin_vpa, acc_pin_active} : 4'b1000;
            acc_respond_q <= req_respond;
            acc_ticks_q <= req_ticks;
        end
        if (!island_ready || core_en)
            acc_request_valid <= 1'b0;
        else if (!acc_phase)
            acc_request_valid <= req_valid;
    end
    assign acc_addr = acc_addr_q;
    assign acc_pc = acc_pc_q;
    assign acc_wdata = acc_wdata_q;
    assign {acc_rw, acc_vda, acc_vpa, acc_active} =
        {acc_rw_q, acc_vda_q, acc_vpa_q, acc_active_q};

    // The GS master can let the CPU consume fixed ROM and idle cycles
    // locally. Keep probes locked and keep GS stores on the physical bus.
    // In disk time every CPU cycle, including an idle or ROM hit, must
    // wait for one PHI0. The reply FIFO carries the permit change.
    wire island_permit = gs_test_q ? gs_boot_run && !gs_disk_timing : acc_permit;
    // The GS setting takes effect on the next takeover. Leave the
    // diagnostic CPU unpaced and keep physical DMA on motherboard time.
    logic [7:0] gs_pace_q;
    always_ff @(posedge clk)
        if (!gs_boot_run) gs_pace_q <= gs_pace_divider;
    assign acc_req_pop = core_en && !legacy_cpu_q;
    vtw_acc_island acc_island_i (
        .cclk(cpu_clock_source), .clk(clk), .res_n(acc_res_n || gs_test_q),
        .nmi_n((gs_test_q && !gs_boot_run) || ab_read.nmi),
        .irq_n(gs_test_q ? (!gs_boot_run || ab_read.irq) : core_irq_n),
        .permit(island_permit), .locked(acc_locked), .ready(island_ready),
        .pace_clocks(gs_test_q ? (gs_boot_run ? gs_pace_q : 8'd0) : {4'd0, acc_pace_clocks}),
        .req_valid(island_valid), .req_respond(req_respond),
        .req_addr(acc_pin_addr), .req_pc(acc_pin_pc), .req_wdata(acc_pin_wdata),
        .req_rw(acc_pin_rw), .req_vpa(acc_pin_vpa), .req_vda(acc_pin_vda),
        .req_active(acc_pin_active), .req_vector_n(gs_vector_n), .req_ticks(req_ticks),
        .req_pop(gs_test_q ? gs_reply : acc_req_pop),
        .reply_valid(gs_test_q ? gs_reply : (acc_req_pop && acc_respond_q)),
        .reply_data(gs_test_q ? gs_test_rdata : (acc_fast_complete ? acc_fast_data : core_data_in)),
        // ROM 01 sizing operands differ on code and data reads in 14 MiB
        // mode. Keep the raw page in the controller only. FC is uncached.
        .reply_fill(gs_test_q ? gs_boot_run && !(gs_extended && acc_pin_addr[23:8] == 16'hFF03) :
                    (acc_fast_complete || acc_shadow_fill_q)),
        .reply_gs(gs_test_q && gs_boot_run),
        .reply_word(acc_fast_low_q && !acc_shadow_fill_q ? acc_fast_lword_q : acc_fast_word_q),
        .reply_writable(acc_reply_writable), .reply_free(island_permit),
        .invalidate(acc_invalidate)
    );

    w65c02_core #(.DEBUG_STATE_LOAD(1'b0)) core_i (
        .clk(clk),
        .reset_n(legacy_res_n),
        .enable(core_en),
        .ready(1'b1),
        .turbo(turbo_execute),
        .ahead_valid(core_ahead_valid),
        .ahead_data(core_ahead_data),
        .fused_bytes(),
        .prefetch_operand_count(legacy_prefetch_count),
        .cycle_ticks(legacy_ticks),
        .addr_is_pc(legacy_code),
        .pc_move(core_pc_move),
        .irq_n(core_irq_n),
        .nmi_n(ab_read.nmi),
        .so_n(1'b1),
        .data_in(core_data_in),
        .addr(legacy_addr),
        .data_out(legacy_wdata),
        .rwb(legacy_rw),
        .sync(legacy_sync),
        .vpb_n(),
        .mlb_n(),
        .waiting(),
        .stopped(),
        .instruction_done(),
        .debug_load(1'b0),
        .debug_pc_in('0),
        .debug_s_in('0),
        .debug_a_in('0),
        .debug_x_in('0),
        .debug_y_in('0),
        .debug_p_in('0),
        .debug_pc(legacy_pc),
        .debug_s(),
        .debug_a(),
        .debug_x(),
        .debug_y(),
        .debug_p()
    );

    // ------------------------------------------------------------------
    // Private //e switch state, tracked from the core's own accesses.
    // X_CAPTURE saves the cycle and its pre-access bank state. X_ROUTE then
    // gives the private manager one synthetic serve_en/data_en pulse from
    // that saved tuple. The manager ignores non-$Cxxx addresses, so pulsing
    // every cycle preserves stock //e behavior, including shadow-served C3
    // claims, CFFF releases, and language-card double-access rules. Keeping
    // this apply pulse off the live core state also removes the CPU-state to
    // RamWorks-bank enable path.
    // ------------------------------------------------------------------
    globals::SoftSwitchState vsss;
    logic                    ssm_pulse;
    logic                    ssm_apply_pulse;
    globals::AppleBus_read   core_ab;
    logic [15:0]             cycle_addr_q;
    logic [7:0]              cycle_wdata_q;
    logic                    cycle_rw_q;
    TranslateState           cycle_translate_state_q;
    wire                     video_mirror_pending;

    always_comb begin
        core_ab             = '0;
        core_ab.res         = ab_read.res && (enable || video_mirror_pending);
        core_ab.addr        = cycle_addr_q;
        core_ab.rw          = cycle_rw_q;
        core_ab.data        = cycle_wdata_q;
        core_ab.cycle_valid = 1'b1;
        core_ab.serve_en    = ssm_apply_pulse;
        core_ab.data_en     = ssm_apply_pulse;
    end

    soft_switch_manager vtw_ssm (
        .iigs_profile(1'b0),
        .iigs_bootstrap_slot7(1'b0),
        .iigs_boot_mask(8'h00),
        .iigs_boot_mask_valid(1'b0),
        .iigs_native_video(1'b0), .iigs_bank_latch(1'b0),
        .clk(clk),
        .rstn(rstn),
        .ramworks_en(ramworks_en),
        .ramworks_16mb(ramworks_16mb),
        .ab_read(core_ab),
        .sss(vsss)
    );

    // A re-hold can abort a CPU switch access after the private tracker
    // applies it but before the physical bus accepts it. Save the actual
    // motherboard state for replay, using the same authoritative decoder.
    // Only RAMWRT, PAGE2 and 80STORE are consumed from this instance.
    globals::SoftSwitchState video_physical_sss;
    soft_switch_manager video_physical_ssm (
        .iigs_profile(1'b0),
        .iigs_bootstrap_slot7(1'b0),
        .iigs_boot_mask(8'h00),
        .iigs_boot_mask_valid(1'b0),
        .iigs_native_video(1'b0), .iigs_bank_latch(1'b0),
        .clk(clk), .rstn(rstn), .ramworks_en(ramworks_en),
        .ramworks_16mb(ramworks_16mb),
        .ab_read(ab_read), .sss(video_physical_sss)
    );

    assign dbg_vsss = {vsss.sw_intcxrom, vsss.sw_slotc3rom,
                       vsss.c8_internal_rom, vsss.sw_lcram_read,
                       vsss.sw_lcram_write, vsss.sw_lcram_bank2,
                       vsss.sw_altzp, vsss.sw_ramrd, vsss.sw_ramwrt,
                       vsss.sw_80store, vsss.sw_text};

    logic [6:0] irq_edge_cnt_q;
    logic       irq_prev_q;
    always_ff @(posedge clk) begin
        if (!rstn) begin
            irq_edge_cnt_q <= '0;
            irq_prev_q     <= 1'b1;
        end
        else begin
            irq_prev_q <= ab_read.irq;
            if (irq_prev_q && !ab_read.irq && irq_edge_cnt_q != 7'h7F) begin
                irq_edge_cnt_q <= irq_edge_cnt_q + 7'd1;
            end
        end
    end
    assign dbg_irq_edges = irq_edge_cnt_q;

    // ------------------------------------------------------------------
    // Routing: translate the stable core outputs during X_CAPTURE and save
    // the complete result beside the raw cycle. X_ROUTE maps that registered
    // tuple onto the shadow address, keeping the address/bank decode off the
    // shadow BRAM controls without adding an FSM state or changing which
    // pre-access soft-switch snapshot owns the cycle.
    // ------------------------------------------------------------------
    logic [31:0]       capture_xl_decoded_d;
    apple_route_kind_e capture_xl_route_d;
    logic [31:0]       cycle_xl_decoded_q;
    apple_route_kind_e cycle_xl_route_q;

    wire [31:0]       xl_decoded      = cycle_xl_decoded_q;
    apple_route_kind_e xl_route;
    assign             xl_route        = cycle_xl_route_q;
    logic              xl_shadow_valid;
    logic [17:0]       xl_shadow_phys;

    logic              cycle_video_text_q;
    logic              cycle_video_mixed_q;
    logic              cycle_video_page2_q;
    logic              cycle_video_hires_q;
    logic              cycle_video_80store_q;
    logic              cycle_video_80col_q;
    logic              cycle_video_post_main_wide_q;
    logic              cycle_video_force_active_q;
    logic              cycle_video_mirror_active_q;
    wire               route_video_mirror_active;
    wire               post_main_wide_eff;

    // Classify the captured tuple before direct-video admission. Renderer
    // eligibility and the TURBO cache's write-through permission stay
    // unchanged; only physical drain urgency depends on the display mode.
    // Armed overlays keep the broad policy.
    vtw_video_policy video_policy_i (
        .address(cycle_xl_decoded_q[16:0]),
        .sw_text(cycle_video_text_q), .sw_mixed(cycle_video_mixed_q),
        .sw_page2(cycle_video_page2_q), .sw_hires(cycle_video_hires_q),
        .sw_80store(cycle_video_80store_q), .sw_80col(cycle_video_80col_q),
        .post_main_wide(cycle_video_post_main_wide_q),
        .overlay_match(cycle_video_force_active_q),
        .mirror_active(route_video_mirror_active)
    );

    always_comb begin
        translate_apple_addr(translate_state_from_sss(vsss),
                             core_addr, core_rwb,
                             capture_xl_decoded_d, capture_xl_route_d);
    end

    always_comb begin
        vtw_shadow_map(cycle_xl_route_q, cycle_xl_decoded_q,
                       xl_shadow_valid, xl_shadow_phys);
    end

    wire xl_is_bus   = (xl_route == APPLE_ROUTE_BUS);
    wire xl_is_write = !cycle_rw_q;
    // Both bank-select addresses also strobe the //e paddle timers.
    // Preserve that side effect at $C070 without selecting a real AUX bank.
    wire private_bank_write = private_ramworks && xl_is_write &&
                              (cycle_addr_q == 16'hC071 || cycle_addr_q == 16'hC073);
    wire [15:0] core_bus_addr = {cycle_addr_q[15:2],
                                 private_bank_write ? 2'b00 : cycle_addr_q[1:0]};
    wire xl_is_aux   = (xl_decoded[23:16] == 8'd1);
    /* Paged SHR control lives in aux $9DF8. Track it at the private shadow
     * write, before the posted copy reaches the physical bus. Waiting for
     * CPU1 to see that posted byte can lose the start of a fast main-field
     * load, including its mode magic at $9DFC. */
    logic shr_post_main_wide_q;
    assign post_main_wide_eff = post_main_wide | shr_post_main_wide_q;
    assign sp_sss_snapshot = {
        post_main_wide_eff,
        vsss.sw_ramworks_bank,
        vsss.sw_lcram_write,
        vsss.sw_lcram_read,
        vsss.sw_lcram_bank2,
        vsss.sw_dhires,
        vsss.sw_80col,
        vsss.sw_altcharset,
        vsss.sw_hires,
        vsss.sw_page2,
        vsss.sw_mixed,
        vsss.sw_text,
        vsss.sw_altzp,
        vsss.sw_ramwrt,
        vsss.sw_ramrd,
        vsss.sw_80store
    };
    /* Posted write-through: video-window writes to main (bank 0) AND base
     * aux (bank 1). The bus cycle carries only the Apple address; the
     * motherboard's own 80STORE/PAGE2/RAMWRT state -- which mirrors the
     * core's, since it tracks the same $C0xx cycles -- steers it into the
     * right bank, and the engine's bank-steer flush rule keeps queued
     * writes ordered against switch changes. Without the aux half, the
     * capture shadow's aux banks never update and 80-col/DHGR render
     * empty. The aux window extends to $9FFF (vs $5FFF for main) so the
     * Super Hi-Res framebuffer, SCB ($9D00) and palette ($9E00) -- all in
     * aux $2000-$9FFF -- reach the capture/renderer too. */
    wire xl_is_overlay_post =
        overlay_capture_armed && !xl_is_bus && xl_shadow_valid &&
        xl_is_write && (xl_decoded[23:17] == 7'd0) &&
        (xl_decoded[16] == overlay_capture_bank_aux) &&
        (xl_decoded[15:0] >= overlay_capture_base) &&
        (xl_decoded[15:0] < overlay_capture_limit);
    wire xl_is_posted = !xl_is_bus && xl_shadow_valid && xl_is_write &&
                        (xl_decoded[23:16] <= 8'd1) &&
                        (vtw_is_video_window(cycle_addr_q, xl_is_aux,
                                             post_main_wide_eff) ||
                         xl_is_overlay_post);

    // $D0 holds one USB key until the CPU clears its strobe. Leave the
    // motherboard strobe alone when acknowledging USB, and vice versa.
    logic [6:0] usb_code_q;
    logic [3:0] usb_live_q;  // lower-case II+ letters, key down, CA, OA
    logic       physical_key_q, physical_lower_q, last_usb_q;
    wire keyboard_read = xl_is_bus && cycle_rw_q && cycle_addr_q[15:4] == 12'hC00;
    wire keyboard_clear = xl_is_bus && cycle_addr_q[15:4] == 12'hC01 &&
                          (!cycle_rw_q || cycle_addr_q[3:0] == 0);
    wire usb_key_owned = usb_keyboard_pending && !physical_key_q;
    wire usb_key_access = usb_key_owned && (keyboard_read || keyboard_clear);
    wire [2:0] usb_buttons = (usb_joystick_active ? usb_joystick_buttons : 3'd0) |
                             {1'b0, usb_live_q[1:0]};

    /* Synthesized //e status reads ($C011-$C01F). On a real //e the IOU
     * answers these over the bus; an accelerated II+ has no IOU, so the
     * core serves them internally from its own tracked switch state (and
     * even on a //e this saves a bus round-trip). These addresses have no
     * read side effects. $C000 (keyboard data) and $C010 (strobe clear)
     * keep their real-bus semantics and are excluded. */
    wire xl_c01x_rd = !virtual_motherboard &&
                      xl_is_bus && cycle_rw_q &&
                      (cycle_addr_q[15:4] == 12'hC01) &&
                      (cycle_addr_q[3:0] != 4'h0);

    /* Floating II/II+ pushbuttons: serve $C061-$C063 reads internally as
     * "not pressed" when the PS flags a II/II+ host (see the
     * iiplus_buttons_zero port comment). These reads have no side
     * effects, so skipping the bus cycle is faithful. $C060 (cassette
     * in) keeps real-bus semantics. */
    wire xl_btn_rd = !virtual_motherboard &&
                     xl_is_bus && cycle_rw_q && iiplus_buttons_zero &&
                     (cycle_addr_q[15:2] == 14'h3018) &&
                     (cycle_addr_q[1:0] != 2'b00);

    wire usb_joystick_enabled = usb_joystick_active &&
        !virtual_motherboard && enable && core_run && ab_read.res;
    // The motherboard ignores A3 for C06x: C069-C06F are status aliases.
    // Cassette input and writes still take their normal physical path.
    wire xl_usb_status_rd = usb_joystick_enabled && xl_is_bus && cycle_rw_q &&
        (cycle_addr_q[15:4] == 12'hC06) && (cycle_addr_q[2:0] != 3'd0);
    wire xl_usb_paddle_rd = xl_usb_status_rd && cycle_addr_q[2];
    wire xl_usb_button_rd = (xl_usb_status_rd && !cycle_addr_q[2]) ||
        (xl_is_bus && cycle_rw_q && cycle_addr_q[15:4] == 12'hC06 &&
         (cycle_addr_q[2:0] == 1 || cycle_addr_q[2:0] == 2) && (|usb_live_q[1:0]));
    wire xl_usb_private_rd = xl_usb_paddle_rd ||
        (xl_usb_button_rd && iiplus_buttons_zero);
    wire xl_usb_trigger = usb_joystick_enabled && xl_is_bus &&
        (cycle_addr_q == 16'hC070);
    logic [11:0] usb_paddle_count_q [0:3];
    logic [3:0] usb_paddle_active_q;
    logic usb_paddle_poll_q;
    logic cycle_usb_native_q, cycle_usb_trigger_q;
    logic cycle_usb_button_q, cycle_usb_button_value_q;
    wire usb_status_bit = cycle_addr_q[2] ?
        usb_paddle_active_q[cycle_addr_q[1:0]] :
        usb_buttons[cycle_addr_q[1:0] - 2'd1];

    // Same native-cycle calibration as onee_motherboard_io. The maximum
    // reload is 2809, so each timer needs only twelve bits.
    function automatic logic [11:0] usb_paddle_reload(input logic [7:0] value);
        usb_paddle_reload = 12'd4 + (12'(value) * 12'd11);
    endfunction

    /* $C019 RDVBLBAR bit 7 uses the //e (AppleWin-ported renderer)
     * convention: 1 during active display, 0 during vertical blanking.
     * Hardware exposes the transition one native cycle behind the raw
     * scanner counter. At scanline cycle zero, classify the rewound line;
     * elsewhere the raw VBL level is already stable. */
    wire [15:0] status_video_pos =
        vtw_video_position_rewind(video_mode_50hz, video_line,
                                  video_cycle, 2'd1);
    wire status_video_vbl = (video_cycle == 7'd0)
                          ? (status_video_pos[15:7] >= 9'd192)
                          : video_vbl;
    wire [7:0] status_byte;
    apple_c01x_status_decode c01x_status_decode_i (
        .selector   (cycle_addr_q[3:0]),
        .sss        (vsss),
        .vbl_bar    (~status_video_vbl),
        .low_bits   ((usb_key_owned || last_usb_q) ? usb_code_q : 7'd0),
        .status_byte(status_byte)
    );
    /* RamWorks banks 2..255: CACHE-routed decodes with no shadow backing
     * exist only when the private translator's RamWorks banking is armed.
     * Served from PSRAM through the line cache below. */
    wire xl_is_ramworks = (xl_route == APPLE_ROUTE_CACHE) &&
                          !xl_shadow_valid && ramworks_en;

    // ------------------------------------------------------------------
    // SmartPort short-circuit classifier. The Appletini's SmartPort card
    // is slot 7. When it owns the slot (sp_active, i.e. post boot-handoff)
    // its Apple surface is served fabric-internally instead of over the
    // 1 MHz bus. Classification uses the core's own switch snapshot so it
    // is correct on a //e (INTCXROM/IOSEL) and a II+ (no MMU, both zero).
    // The bus route already sends these addresses to APPLE_ROUTE_BUS, so
    // sp_hit is intercepted there.
    // ------------------------------------------------------------------
    localparam logic [2:0] SP_SLOT = 3'd7;
    localparam logic [2:0] SP_TGT_SLOT_ROM = 3'd0;
    localparam logic [2:0] SP_TGT_C8_ROM   = 3'd1;
    localparam logic [2:0] SP_TGT_DATA     = 3'd2;
    localparam logic [2:0] SP_TGT_CTRL     = 3'd3;
    localparam logic [2:0] SP_TGT_DPOP     = 3'd4;

    /* IOSEL (C8 ownership) for slot 7, snapshot pre-update at X_CAPTURE
     * with the same access; the slot-ROM read that sets it uses the
     * address decode, not this bit. */
    logic cycle_sp_iosel7_q;
    logic [2:0] sp_req_target_q;

    wire sp_intcxrom = cycle_translate_state_q.sw_intcxrom;
    wire sp_is_cxxx  = (cycle_addr_q[15:12] == 4'hC);

    wire sp_slot_rom = sp_active && sp_is_cxxx && !sp_intcxrom &&
                       (cycle_addr_q[11] == 1'b0) &&
                       (cycle_addr_q[10:8] == SP_SLOT);
    wire sp_boot_suppress_hit = sp_boot_suppress && sp_is_cxxx &&
                                !sp_intcxrom &&
                                (cycle_addr_q[11] == 1'b0) &&
                                (cycle_addr_q[10:8] == SP_SLOT);
    wire sp_c8_win   = sp_active && sp_is_cxxx && !sp_intcxrom &&
                       cycle_sp_iosel7_q &&
                       (cycle_addr_q[11] == 1'b1) &&
                       (cycle_addr_q[10:0] != 11'h7FF);
    wire sp_data_reg = sp_c8_win && (cycle_addr_q[10:0] == 11'h7F0);
    wire sp_ctrl_reg = sp_c8_win && (cycle_addr_q[10:0] == 11'h7F1);
    wire sp_pop_reg  = sp_c8_win && (cycle_addr_q[10:0] == 11'h7F2);
    wire sp_hit      = sp_slot_rom || sp_c8_win;

    wire [2:0] sp_req_target_d =
        sp_slot_rom ? SP_TGT_SLOT_ROM :
        sp_data_reg ? SP_TGT_DATA     :
        sp_ctrl_reg ? SP_TGT_CTRL     :
        sp_pop_reg  ? SP_TGT_DPOP     :
                      SP_TGT_C8_ROM;
    assign sp_req_target = sp_req_target_q;
    assign sp_req_addr   = cycle_addr_q[10:0];
    assign sp_req_rw     = cycle_rw_q;
    assign sp_req_wdata  = cycle_wdata_q;

    // ------------------------------------------------------------------
    // Disk II read shortcut. The direct path is deliberately narrow:
    // only reads of even $C0E0-$C0EE switches may bypass the Apple bus.
    // Odd reads need the motherboard floating-bus value, CPU writes keep
    // their native data phase, and Q7 write mode keeps all timing at 1 MHz.
    // ------------------------------------------------------------------
    wire d2_io_hit = d2_active &&
                     (cycle_addr_q[15:8] == 8'hC0) &&
                     (cycle_addr_q[7:4] == 4'hE);
    wire d2_fast_hit = d2_io_hit && cycle_rw_q &&
                       !cycle_addr_q[0] && !d2_write_timing_active;
    assign d2_req_addr = cycle_addr_q[3:0];

    // ------------------------------------------------------------------
    // Bus engine + request mux (core when running, ARM during boot copy)
    // ------------------------------------------------------------------
    logic        eng_req_valid;
    logic        eng_req_ready;
    logic [15:0] eng_req_addr;
    logic        eng_req_rw;
    logic [7:0]  eng_req_wdata;
    logic        eng_resp_valid;
    logic [7:0]  eng_resp_rdata;
    logic        eng_post_we;
    logic        eng_post_full;
    logic        eng_post_idle, eng_post_cycle;
    wire         video_barrier;
    wire         video_full_flush;
    logic        video_active_pending_q;
    wire         video_sync_req_valid, video_sync_req_ready;
    wire [15:0]  video_sync_req_addr;
    wire         video_sync_req_rw;
    wire [7:0]   video_sync_req_wdata;
    wire         core_post_blocked;
    wire         engine_enable = enable || video_mirror_pending;
    logic [15:0] eng_post_addr;
    logic [7:0]  eng_post_wdata;
    logic        eng_bad_c000_pulse;
    logic [15:0] dbg_pc_trace_q [0:15];
    logic        dbg_trace_frozen_q;
    logic [1:0]  dbg_trace_reason_q;
    logic        dbg_trace_event_pending_q;
    logic [15:0] dbg_trace_pc_pending_q;
    logic        dbg_trace_freeze_pending_q;
    logic [1:0]  dbg_trace_reason_pending_q;
    wire dbg_trace_selftest_event =
        core_en && core_sync && core_bank_zero && (core_addr == 16'hC600) &&
        vsss.sw_intcxrom;

    logic        fsm_req_valid;
    logic        arm_owns_bus;
    logic        arm_pending_q;
    logic [15:0] arm_addr_q;
    logic        arm_rw_q;
    logic [7:0]  arm_wdata_q;
    logic [7:0]  arm_rdata_q;
    logic        arm_resp_valid_q;

    /* Both requesters hold their valid until the response arrives, but the
     * engine's ready reasserts on the response clock itself -- without this
     * tracker the still-high valid would re-latch and double-execute the
     * I/O access. Gate valid off from handshake until response. */
    logic        req_inflight_q;
    // The mux can change owners while the physical cycle is in flight.
    typedef enum logic [1:0] {BUS_NONE, BUS_CPU, BUS_ARM, BUS_VIDEO} bus_owner_t;
    bus_owner_t req_owner_q;
    wire cpu_reply = eng_resp_valid && req_owner_q == BUS_CPU;
    wire         eng_req_valid_raw;

    assign arm_owns_bus      = !core_run;
    assign eng_req_valid_raw = arm_owns_bus ? arm_pending_q : fsm_req_valid;
    wire         arm_req_post_wait;
    assign eng_req_valid = !req_inflight_q && !arm_req_post_wait &&
        (video_sync_active ? video_sync_req_valid :
         (eng_req_valid_raw && !video_active_pending_q &&
          (!video_full_flush || (!arm_owns_bus && fsm_req_valid))));
    assign video_sync_req_ready = video_sync_active && !req_inflight_q && eng_req_ready;
    assign eng_req_addr = video_sync_active ? video_sync_req_addr :
                          arm_owns_bus ? arm_addr_q : core_bus_addr;
    assign eng_req_rw = video_sync_active ? video_sync_req_rw :
                        arm_owns_bus ? arm_rw_q : cycle_rw_q;
    assign eng_req_wdata = video_sync_active ? video_sync_req_wdata :
                           arm_owns_bus ? arm_wdata_q : cycle_wdata_q;

    globals::AppleBus_write eng_ab_write;
    always_comb begin
        ab_write            = eng_ab_write;
        ab_write.assert_res = assert_apple_res;
    end

    vtw_bus_engine engine_i (
        .clk(clk),
        .rstn(rstn),
        .enable(engine_enable),
        .host_is_iiplus(host_is_iiplus),
        .ab_read(ab_read),
        .ab_write(eng_ab_write),
        .data_drive_in(data_drive_in),
        .data_drive_value_in(data_drive_value_in),
        .dbg_clear(dbg_clear),
        .dbg_trace_freeze(dbg_trace_selftest_event),
        .sync_req_valid(eng_req_valid),
        .sync_req_ready(eng_req_ready),
        .sync_req_addr(eng_req_addr),
        .sync_req_rw(eng_req_rw),
        .sync_req_wdata(eng_req_wdata),
        .sync_resp_valid(eng_resp_valid),
        .sync_resp_rdata(eng_resp_rdata),
        .post_we(eng_post_we),
        .post_addr(eng_post_addr),
        .post_wdata(eng_post_wdata),
        .post_full(eng_post_full),
        .post_fill(post_fill),
        .post_idle(eng_post_idle), .post_cycle(eng_post_cycle),
        .bus_owned(bus_owned),
        .cnt_sync_cycles(cnt_bus_cycles),
        .cnt_posted_writes(cnt_posted_writes),
        .post_high_water(post_high_water),
        .cnt_post_drops(cnt_post_drops),
        .dbg_last_sync_addr(dbg_last_sync_addr),
        .dbg_last_sync_data(dbg_last_sync_data),
        .dbg_last_sync_rw(dbg_last_sync_rw),
        .dbg_cxxx_ring(dbg_cxxx_ring),
        .dbg_c0_ring(dbg_c0_ring),
        .dbg_sync_write_check(dbg_sync_write_check),
        .dbg_sync_write_addr(dbg_sync_write_addr),
        .dbg_c000_context(dbg_c000_context),
        .dbg_c000_counts(dbg_c000_counts),
        .dbg_io_trace(dbg_io_trace),
        .dbg_bad_c000_pulse(eng_bad_c000_pulse),
        .dbg_bus_faults(dbg_bus_faults)
    );

    generate
        for (genvar pi = 0; pi < 16; pi++) begin : dbg_pc_trace_pack
            assign dbg_pc_trace[pi*16 +: 16] = dbg_pc_trace_q[pi];
        end
    endgenerate
    assign dbg_trace_status = {29'b0, dbg_trace_reason_q,
                               dbg_trace_frozen_q};

    /* Instruction history is passive and event-frozen. Queue the PC and
     * freeze reason together so Disk II readiness does not drive all 256
     * history clock enables. The queue accepts one fetch per clock and adds
     * only one debug clock; it does not pace the core. It deliberately drains
     * across Apple RESET so a later $C600 trigger preserves the reset-handler
     * path. A phantom keyboard strobe wins over the later consequence of
     * entering self-test. */
    always_ff @(posedge clk) begin
        if (!rstn) begin
            for (int i = 0; i < 16; i++) begin
                dbg_pc_trace_q[i] <= '0;
            end
            dbg_trace_frozen_q <= 1'b0;
            dbg_trace_reason_q <= 2'd0;
            dbg_trace_event_pending_q <= 1'b0;
            dbg_trace_pc_pending_q <= 16'd0;
            dbg_trace_freeze_pending_q <= 1'b0;
            dbg_trace_reason_pending_q <= 2'd0;
        end
        else if (dbg_clear) begin
            for (int i = 0; i < 16; i++) begin
                dbg_pc_trace_q[i] <= '0;
            end
            dbg_trace_frozen_q <= 1'b0;
            dbg_trace_reason_q <= 2'd0;
            dbg_trace_event_pending_q <= 1'b0;
            dbg_trace_pc_pending_q <= 16'd0;
            dbg_trace_freeze_pending_q <= 1'b0;
            dbg_trace_reason_pending_q <= 2'd0;
        end
        else begin
            if (!dbg_trace_frozen_q) begin
                if (dbg_trace_event_pending_q) begin
                    for (int i = 15; i > 0; i--) begin
                        dbg_pc_trace_q[i] <= dbg_pc_trace_q[i-1];
                    end
                    dbg_pc_trace_q[0] <= dbg_trace_pc_pending_q;
                end

                if (dbg_trace_freeze_pending_q) begin
                    dbg_trace_frozen_q <= 1'b1;
                    dbg_trace_reason_q <= dbg_trace_reason_pending_q;
                end
            end

            /* A pending freeze commits on this edge. Do not accept the next
             * fetch behind it: the old direct path was already frozen then. */
            if (dbg_trace_frozen_q || dbg_trace_freeze_pending_q) begin
                dbg_trace_event_pending_q <= 1'b0;
                dbg_trace_pc_pending_q <= 16'd0;
                dbg_trace_freeze_pending_q <= 1'b0;
                dbg_trace_reason_pending_q <= 2'd0;
            end
            else begin
                dbg_trace_event_pending_q <= core_en && core_sync;
                dbg_trace_pc_pending_q <= core_addr;
                dbg_trace_freeze_pending_q <=
                    eng_bad_c000_pulse || dbg_trace_selftest_event;
                if (eng_bad_c000_pulse) begin
                    dbg_trace_reason_pending_q <= 2'd2;
                end
                else if (dbg_trace_selftest_event) begin
                    dbg_trace_reason_pending_q <= 2'd3;
                end
                else begin
                    dbg_trace_reason_pending_q <= 2'd0;
                end
            end
        end
    end

    always_ff @(posedge clk) begin
        if (!rstn || !ab_read.res || eng_resp_valid) begin
            req_inflight_q <= 1'b0;
            req_owner_q <= BUS_NONE;
        end else if (eng_req_valid && eng_req_ready) begin
            req_inflight_q <= 1'b1;
            req_owner_q <= video_sync_active ? BUS_VIDEO : arm_owns_bus ? BUS_ARM : BUS_CPU;
        end else if ((!core_res_n && req_owner_q == BUS_CPU) ||
                     (!enable && req_owner_q == BUS_ARM)) begin
            // Drain an abandoned request without replying to a new session.
            req_owner_q <= BUS_NONE;
        end
    end

    // ARM request latch (single outstanding, resp mirrors engine's).
    always_ff @(posedge clk) begin
        if (!rstn || !enable || !ab_read.res) begin
            arm_pending_q    <= 1'b0;
            arm_addr_q       <= '0;
            arm_rw_q         <= 1'b1;
            arm_wdata_q      <= '0;
            arm_rdata_q      <= '0;
            arm_resp_valid_q <= 1'b0;
        end
        else begin
            arm_resp_valid_q <= 1'b0;
            if (arm_req_valid && arm_owns_bus && !arm_pending_q) begin
                arm_pending_q <= 1'b1;
                arm_addr_q    <= arm_req_addr;
                arm_rw_q      <= arm_req_rw;
                arm_wdata_q   <= arm_req_wdata;
            end
            if (arm_pending_q && eng_resp_valid && req_owner_q == BUS_ARM) begin
                arm_pending_q    <= 1'b0;
                arm_rdata_q      <= eng_resp_rdata;
                arm_resp_valid_q <= 1'b1;
            end
        end
    end
    assign arm_req_busy   = arm_pending_q;
    assign arm_resp_valid = arm_resp_valid_q;
    assign arm_resp_rdata = arm_rdata_q;

    // ------------------------------------------------------------------
    // Shadow
    // ------------------------------------------------------------------
    logic       shadow_a_en;
    logic       shadow_a_we;
    logic       shadow_write_intent;
    wire [3:0]  shadow_main_we, shadow_aux_we;
    logic [17:0] shadow_a_addr;
    logic [7:0] shadow_a_rdata;
    logic [31:0] shadow_a_rdata32;

    // Port A belongs to the store while the 65816 presents one in capture.
    // Only the write enable waits for the hit and the retirement guards.
    wire [7:0] shadow_wdata = acc_store_port ? acc_wdata_q : cycle_wdata_q;

    vtw_shadow shadow_i (
        .clk(clk),
        .a_en(shadow_a_en),
        .a_addr(shadow_a_addr),
        .a_main_we(shadow_main_we),
        .a_aux_we(shadow_aux_we),
        .a_wdata(shadow_wdata),
        .a_rdata(shadow_a_rdata),
        .a_rdata32(shadow_a_rdata32),
        .b_en(sh_en),
        .b_addr(sh_addr),
        .b_we(sh_we),
        .b_wdata(sh_wdata),
        .b_rdata(sh_rdata),
        .b_rdata32(sh_rdata32),
        .b_word_we(sh_word_we),
        .b_wdata32(sh_wdata32)
    );

    // ------------------------------------------------------------------
    // Core cycle FSM. X_CAPTURE translates and saves the core outputs with
    // their banking state. X_ROUTE maps the saved tuple and issues the BRAM
    // access. X_MEM_CAPTURE adds a register between the BRAM and the core
    // ALU. These two explicit cuts keep both sides of the inferred BRAM
    // inside the 133.333 MHz fabric-clock budget.
    // ------------------------------------------------------------------
    typedef enum logic [4:0] {
        X_CAPTURE,
        X_ROUTE,      // map registered route tuple + issue shadow access
        X_MEM_CAPTURE,// capture synchronous BRAM output
        X_MEM_DONE,   // registered read data ready / waiting for pace
        X_POST_STALL, // direct-video admission or posted queue retry
        X_BUS,        // sync bus cycle in flight
        X_BUS_DONE,   // response latched, completing edge pending
        X_RW_LOOKUP,  // RamWorks: line-cache hit test / patch
        X_RW_FLUSH,   // RamWorks: dirty line write-back in flight
        X_RW_FILL,    // RamWorks: line read in flight
        X_RW_DONE,    // RamWorks: access complete, waiting for pace
        X_SP_ISSUE,   // SmartPort short-circuit: request the card
        X_SP_WAIT,    // SmartPort: response in flight
        X_SP_DONE,    // SmartPort: response latched, waiting for pace
        X_STATUS_DONE,// synthesized $C01x status read: serve the status byte
        X_DEAD,       // unmapped route (must not happen): serve $FF
        X_TURBO_DONE, // registered cache response / write tuple ready
        X_VIDEO_WAIT  // captured I/O: flush hidden video before side effects
    } xstate_t;
    // Decode cache completion and response selection with one state bit.
    (* fsm_encoding = "one_hot" *) xstate_t xstate_q;
    // In X_CAPTURE the only possible completion is a prefetched byte.
    wire [1:0] pf_ahead_hit = {pf_ahead_word1_q[1] ? pf_tag1_hit : pf_tag0_hit,
                               pf_ahead_word1_q[0] ? pf_tag1_hit : pf_tag0_hit};
    assign core_ahead_valid = fuse_disable ? 2'b00 :
                              (xstate_q == X_TURBO_DONE) ? turbo_ahead_valid_q :
                              (xstate_q == X_CAPTURE) ? (pf_ahead_valid_q & pf_ahead_hit & pf_ahead_in_q)
                                                      : 2'b00;
    assign core_ahead_data = (xstate_q == X_TURBO_DONE) ? turbo_ahead_q : pf_ahead_q;
    assign core_data_in = (xstate_q == X_TURBO_DONE) ? turbo_rdata_q :
                          (xstate_q == X_CAPTURE)    ? pf_rdata_q : core_data_in_q;

    // TURBO separates lookup and execute. Its dedicated response register
    // keeps the cache lookup out of the shared normal-response input mux.
    // The CPU selects between two registered bytes; LUT RAM never feeds
    // the ALU in the same clock as lookup.

    // Private-card response selection. SmartPort needs a single-outstanding
    // guard because its card port can remain busy; Disk II accepts at most
    // one request because the common state leaves ISSUE on the handshake.
    logic       private_d2_q;
    logic       sp_inflight_q;
    assign sp_req_valid = (xstate_q == X_SP_ISSUE) && !private_d2_q &&
                          !sp_inflight_q && core_run && ab_read.res;
    assign d2_req_valid = (xstate_q == X_SP_ISSUE) && private_d2_q &&
                          core_run && ab_read.res;

    /* RamWorks single-line cache (8 bytes), write-allocate: every access
     * lands in a cached line, so a flush is always a full-line write and
     * sequential traffic costs one PSRAM op per 8 bytes. No other agent
     * touches banks 2..128 during a session (posted writes are banks 0/1
     * only and parked cycles are reads). SmartPort freezes the core, then
     * flushes and invalidates this line before its PS-DMA block writes and
     * keeps it frozen until the DMA completes, so the cache cannot go stale.
     * A dirty line
     * is flushed by the sequencer below whenever the core drops into
     * reset -- session end, ARM re-hold, or Apple RES# -- so RamWorks
     * contents survive warm resets and handback; the cache invalidates
     * once clean when the session ends (the motherboard CPU may write
     * aux banks through the serve path between sessions). */
    logic        rwc_valid_q;
    logic        rwc_dirty_q;
    logic [20:0] rwc_line_q;              // decoded[23:3]
    logic [63:0] rwc_data_q;
    logic        rw_inflight_q;           // psram op accepted, resp pending
    logic        rw_req_valid_q;
    logic        rw_req_rw_q;
    logic [23:0] rw_req_addr_q;
    logic        rw_flush_pending_q;
    logic        rw_flush_active_q;
    logic        rw_release_pending_q;
    logic        rw_hold_q;

    // PSRAM bank 1 belongs to base auxiliary memory. RamWorks occupies
    // banks 2..128 or 2..255 when enabled. Native RAM starts at physical
    // bank 0, then uses free banks from the opposite end of the chips.
    wire [7:0] native_psram_bank = 8'd1 - acc_addr[23:16];
    wire native_bank_present = acc_addr[23:16] == 8'd1 || !ramworks_en ||
        (!ramworks_16mb && native_psram_bank > 8'd128);
    logic [23:0] native_addr_q;
    logic cycle_native_q;
    wire [20:0] xl_line = cycle_native_q ? native_addr_q[23:3] : xl_decoded[23:3];
    wire [2:0]  xl_lane = cycle_native_q ? native_addr_q[2:0] : xl_decoded[2:0];
    wire        rwc_hit = rwc_valid_q && (rwc_line_q == xl_line);

    assign rw_req_valid = rw_req_valid_q && !rw_inflight_q;
    assign rw_req_rw    = rw_req_rw_q;
    assign rw_req_addr  = rw_req_addr_q;
    assign rw_req_wline = rwc_data_q;

    localparam logic [1:0] SPEED_FULL    = 2'd0;
    localparam logic [1:0] SPEED_DIVIDED = 2'd1;
    localparam logic [1:0] SPEED_1MHZ    = 2'd2;
    localparam logic [1:0] SPEED_TURBO   = 2'd3;

    // A reply to the 65816 takes about twelve clocks to cross to its clock
    // and back, so the controller cannot pace it faster than that. At MAX
    // and at the fast divided settings the 65816 runs as in TURBO, from
    // its own cache, and paces itself to the speed asked for.
    // The divider compare is registered to keep it off the paths that the
    // speed mode gates; the mode itself still acts in the clock it changes.
    logic       acc_fast_divider_q;
    logic [3:0] acc_pace_clocks_q;
    always_ff @(posedge clk) begin
        acc_fast_divider_q <= !legacy_cpu_q && pace_divider < 16'd16;
        acc_pace_clocks_q <= (speed_mode == SPEED_FULL) ? 4'd4 : pace_divider[3:0];
    end
    wire acc_self_paced = !legacy_cpu_q &&
        (speed_mode == SPEED_FULL ||
         (speed_mode == SPEED_DIVIDED && acc_fast_divider_q));
    wire [1:0] run_mode = acc_self_paced ? SPEED_TURBO : speed_mode;
    assign acc_pace_clocks = acc_self_paced ? acc_pace_clocks_q : 4'd0;

    logic [1:0]  c074_q;
    logic [15:0] pace_cnt_q;
    // The count is zero in the first clock of a cycle, so a cycle of
    // pace_divider clocks may end once it reads pace_divider - 1.
    logic [15:0] pace_last_q;
    always_ff @(posedge clk)
        pace_last_q <= (pace_divider == 16'd0) ? 16'd0 : pace_divider - 16'd1;
    logic        pace_tick_pending_q;
    /* Exact-1 MHz $C019 reads span one physical Apple cycle. Resample at
     * data_en and hold the registered operand for the core's completing
     * edge. status_video_vbl retains the physical //e's one-cycle lag. */
    logic        status_vbl_data_phase_q;
    logic        status_vbl_sampled_q;
    logic [31:0] cnt_core_q;
    logic [31:0] cnt_invalid_q;

    /* Per-region slowdown one-shot: nonzero => this and the following
     * cycles pace at 1 MHz. Region classification is combinational off the
     * per-cycle address; the counter is (re)loaded and decremented in the
     * main always_ff beside the $C074 latch. */
    logic [15:0] slow_cnt_q;
    /* Apply slowdown bookkeeping one fabric clock after the accepted CPU
     * cycle. The core cannot complete another cycle in that interval, so
     * this preserves Apple-cycle timing while keeping Disk II readiness out
     * of the wide slow-counter enable cone. */
    (* KEEP = "TRUE" *) logic slow_update_valid_q;
    logic                       slow_update_hit_q;
    logic [15:0]                slow_update_duration_q;
    wire         slow_active = (slow_cnt_q != 16'd0);

    wire         sd_is_c0xx  = (cycle_addr_q[15:8] == 8'hC0);
    // Paddle timing set: PADDL0-3 reads $C064-$C067, and PTRIG $C070. The
    // //e soft switches at $C071-$C07F (RamWorks bank, vTW $C074, ...) are
    // deliberately excluded.
    wire         sd_paddle   = sd_is_c0xx &&
                              (((cycle_addr_q[7:2] == 6'b011001)) ||   // $C064-$C067
                               (cycle_addr_q[7:0] == 8'h70));          // $C070
    // Floating-bus/video timing region. $C030-$C03F toggles the speaker,
    // $C040-$C04F is undriven motherboard I/O, and $C050-$C05F controls
    // video/annunciators; reads from all three blocks return the scanner
    // byte. Keep RDVBLBAR $C019 in the same timing group because raster code
    // often polls it and then cycle-counts against the beam.
    wire         sd_floating_io = sd_is_c0xx &&
                                  (((cycle_addr_q[7:4] >= 4'h3) &&
                                    (cycle_addr_q[7:4] <= 4'h5)) ||
                                   (cycle_addr_q[7:0] == 8'h19));
    // Per-slot device I/O $C0n0-$C0nF for slots 1..7 ($C090-$C0FF).
    wire         sd_slot_io  = sd_is_c0xx && cycle_addr_q[7] &&
                              (cycle_addr_q[6:4] != 3'd0);
    wire [2:0]   sd_slot_num = cycle_addr_q[6:4];   // 1..7

    // Per-slot I/O-SELECT space $Cn00-$CnFF for slots 1..7 ($C100-$C7FF).
    // The Mockingboard/Phasor 6522 VIAs live here (VIA0 $Cs00-$Cs0F, VIA1
    // $Cs80-$Cs8F), NOT in the $C0n0 device-select page. A2Desktop's
    // detect_mockingboard/detect_phasor cycle-count two 6522 timer reads at
    // $Cs04/$Cs14 eight cycles apart; those reads must themselves re-lock the
    // core to 1 MHz, or the VIA (a real 1 MHz counter) yields the wrong delta
    // and detection fails at any core speed above 1 MHz.
    wire         sd_iosel      = (cycle_addr_q[15:12] == 4'hC) &&
                                !cycle_addr_q[11] &&
                                (cycle_addr_q[10:8] != 3'd0);   // $C100-$C7FF
    wire [2:0]   sd_iosel_slot = cycle_addr_q[10:8];            // 1..7

    /* Disk II accesses that do not use the private read port remain an
     * unconditional 1 MHz region. The card also holds the whole core at
     * native speed while Q7 write mode is active. This stays independent
     * of the user slowdown mask/window. */
    wire sd_disk2 = (sd_slot_io && (sd_slot_num == 3'd6)) ||
                    (sd_iosel  && (sd_iosel_slot == 3'd6));
    wire sd_disk2_native = sd_disk2 && !d2_fast_hit;
    // Hold the native/private decision made in X_ROUTE through completion.
    // This also keeps live ownership decode off the Disk II tick/CPU path.
    logic cycle_d2_native_q;

    wire sd_hit = (sd_floating_io && slow_region_en[7]) ||
                  (sd_paddle      && slow_region_en[8]) ||
                  (sd_slot_io && slow_region_en[sd_slot_num  - 3'd1]) ||
                  (sd_iosel   && slow_region_en[sd_iosel_slot - 3'd1]);

    /* $C074 = 1 or 3 forces stock speed; the divided/full presets apply
     * only in state 0. ignore_c074 keeps that state at zero. Per-region
     * slowdown, physical Disk II accesses, and Disk II Q7 write mode also
     * force 1 MHz. USB pacing uses only registered flags to keep live
     * ownership gates off the CPU/shadow write-enable path. Ownership loss
     * still masks USB accesses at once; pacing clears on the next fabric
     * edge, so stock speed may linger for at most one fabric clock. */
    wire [1:0] eff_mode =
        (c074_q != 2'd0 || slow_active || cycle_d2_native_q ||
         (usb_paddle_poll_q || cycle_usb_native_q) ||
         d2_write_timing_active) ?
                          SPEED_1MHZ : run_mode;

    wire speed_ready =
        (eff_mode == SPEED_FULL || eff_mode == SPEED_TURBO) ? 1'b1 :
        (eff_mode == SPEED_DIVIDED) ? (pace_cnt_q >= pace_last_q) :
                                      pace_tick_pending_q;
    wire retire_phase = legacy_cpu_q || acc_phase;
    wire pace_ok = speed_ready && retire_phase;

    /* Suppress bus side effects while the core is held or in reset: a
     * held core's cycles are served $FF instead of reaching the bus. */
    wire core_active = enable && core_run && ab_read.res;

    // Do not accept a fast cycle ahead of a just-completed I/O access's
    // registered slowdown update. The old path always left that extra edge.
    assign turbo_execute = (eff_mode == SPEED_TURBO) &&
                           !(slow_update_valid_q && slow_update_hit_q);

    // Bound the valid-bit mux and LUT-RAM read depth at the fabric clock.
    localparam int TURBO_BYTE_INDEX_BITS = 8;
    wire turbo_read_valid, turbo_write_valid, turbo_write_fast;
    wire [15-TURBO_BYTE_INDEX_BITS:0] turbo_read_tag;
    wire [7:0] turbo_write_tag;
    (* DONT_TOUCH = "TRUE" *) logic [15-TURBO_BYTE_INDEX_BITS:0] turbo_read_tag_q;
    (* DONT_TOUCH = "TRUE" *) logic [7:0] turbo_write_tag_q;
    logic turbo_read_valid_q, turbo_write_valid_q, turbo_write_fast_q;
    wire [17:0] turbo_write_phys;
    logic [1:0] turbo_mode_q;
    logic turbo_ramworks_q, turbo_post_wide_q, turbo_overlay_q;
    TranslateState turbo_mapping_q;
    // Typed, not a fixed width: a 19-bit wire cut off 80STORE when the
    // RamWorks bank became 8 bits, and 80STORE changes then left stale
    // bytes in the cache (F1.3.11dev1 to dev3).
    TranslateState turbo_mapping;
    // INTCXROM, SLOTC3ROM and the INTC8ROM latch act only on $C100-$CFFF,
    // and no Cxxx byte is ever in the caches. A change of these three is
    // not a change of any cached mapping. Firmware calls (80 columns,
    // mouse, SmartPort) change them all the time; a flush for each change
    // cost Doom one flush in 188 CPU steps.
    always_comb begin
        turbo_mapping = translate_state_from_sss(vsss);
        turbo_mapping.sw_intcxrom     = 1'b0;
        turbo_mapping.sw_slotc3rom    = 1'b0;
        turbo_mapping.c8_internal_rom = 1'b0;
    end
    always_ff @(posedge clk) begin
        if (!rstn) begin
            turbo_mode_q <= SPEED_FULL;
            turbo_ramworks_q <= 1'b0;
            turbo_post_wide_q <= 1'b0;
            turbo_overlay_q <= 1'b0;
            turbo_mapping_q <= '0;
        end
        else begin
            turbo_mode_q <= run_mode;
            turbo_ramworks_q <= ramworks_en;
            turbo_post_wide_q <= post_main_wide_eff;
            turbo_overlay_q <= overlay_capture_armed;
            turbo_mapping_q <= turbo_mapping;
        end
    end
    // Cxxx accesses always take the original route. Only a change in the
    // actual translation state discards RAM data; polling I/O remains live.
    // External shadow writes and changes to write-through policy invalidate
    // both caches. No physical I/O, PSRAM, or card response is ever cached.
    // Three bit pairs fit in one LUT6. Keep these partial comparisons
    // so the synthesis tool does not put a carry chain on cache invalidation.
    localparam int MAP_GROUPS = ($bits(TranslateState) + 2) / 3;
    wire [3*MAP_GROUPS-1:0] current_map = (3*MAP_GROUPS)'(turbo_mapping);
    wire [3*MAP_GROUPS-1:0] previous_map = (3*MAP_GROUPS)'(turbo_mapping_q);
    (* KEEP = "TRUE" *) wire [MAP_GROUPS-1:0] mapping_changed;
    for (genvar i = 0; i < MAP_GROUPS; i++) begin : g_map_compare
        assign mapping_changed[i] = current_map[3*i +: 3] != previous_map[3*i +: 3];
    end
    wire turbo_remap = !core_res_n ||
        (run_mode != turbo_mode_q) || (ramworks_en != turbo_ramworks_q) ||
        (post_main_wide_eff != turbo_post_wide_q) ||
        (overlay_capture_armed != turbo_overlay_q) ||
        (|mapping_changed);
    /* A write from outside the CPU (ARM port, copy engine). Below $C000 of
     * the two RAM banks the physical offset is the Apple address, and no
     * other address reaches that byte. The caches then drop only the word
     * that was written. Doom moves its frames this way: with a full flush
     * for each write it had more flushes than I/O cycles. Other targets
     * (language card, ROM area) keep the full flush. */
    wire turbo_ext_write = sh_en && sh_we;
    // A simultaneous port A read can return the old byte. It is a
    // valid response for this cycle but cannot supply either cache.
    logic turbo_ext_write_q;
    always_ff @(posedge clk) turbo_ext_write_q <= turbo_ext_write;
    wire turbo_ext_plain = turbo_ext_write && !sh_addr[17] &&
                           sh_addr[15:14] != 2'b11;
    wire turbo_flush_all = turbo_remap || (turbo_ext_write && !turbo_ext_plain);
    // For the control logic a dropped word is the same as a flush: no step
    // completes from cache data in this clock.
    // An ARM hold request no longer empties the caches (Doom makes about 50
    // requests in a frame). All that ARM can change in cached memory goes
    // through the shadow host port or the copy engine, and each such write
    // drops its own word above. The request still blocks completion here.
    wire turbo_invalidate = turbo_remap || turbo_ext_write || arm_rw_flush_req;
    wire turbo_map_fill = (xstate_q == X_ROUTE) && !cycle_rw_q && xl_shadow_valid &&
                         core_res_n && cycle_addr_q[15:12] != 4'hC;
    wire turbo_byte_fill = !turbo_ext_write_q && (xstate_q == X_MEM_CAPTURE) && cycle_rw_q &&
                          xl_shadow_valid && cycle_addr_q[15:12] != 4'hC;
    // Video and overlay writes keep the existing posted FIFO path. The
    // aux $9D page includes the private SHR paging control at $9DF8.
    wire turbo_map_fast_write = !xl_is_posted &&
                               !(xl_is_aux && cycle_addr_q[15:8] == 8'h9D);
    /* A code byte moves PC one byte on; a data cycle leaves PC as it is.
     * A prefetched completion is always a code byte. A wrong guess (branch,
     * jump, interrupt) fails the PC-move check in pf_complete. */
    // A 65816 cycle that reads no program byte leaves PC in place.
    wire        pf_is_code = (xstate_q == X_CAPTURE) ?
                             (legacy_cpu_q || (acc_active_q && acc_vpa_q && acc_rw_q)) :
                             cycle_is_pc_q;
    wire [15:0] pf_lookup_addr = dbg_core_pc + {15'd0, pf_is_code};
    wire        pf_read_valid;
    wire [15-TURBO_BYTE_INDEX_BITS:0] pf_read_tag;
    wire [7:0]  pf_rdata;
    wire [31:0] pf_rword;
    /* The lookup reads two cache words: the word of PC and the word after
     * it, a window of eight bytes. The word addresses come from the PC
     * register with no adder in front of the first one. The step that
     * completes now can be a fused fetch, which moves PC by one byte and
     * its operand bytes. That count comes late and only selects among
     * five bytes that the early offset already chose. */
    wire [31:0] pf_rword1;
    wire        pf_read1_valid;
    wire [15-TURBO_BYTE_INDEX_BITS:0] pf_read1_tag;
    wire [15:0] pf_base_addr = {dbg_core_pc[15:2], 2'b00};
    wire [15:0] pf_next_addr = {dbg_core_pc[15:2] + 14'd1, 2'b00};
    // Offset in the window of the byte that a plain step reads next.
    wire [2:0]  pf_first = {1'b0, dbg_core_pc[1:0]} + {2'b00, pf_is_code};
    wire [63:0] pf_window = {pf_rword1, pf_rword};
    logic [7:0] pf_candidate [0:4];
    always_comb begin
        for (int i = 0; i < 5; i++) begin
            logic [3:0] position;
            position = {1'b0, pf_first} + 4'(i);
            pf_candidate[i] = position[3] ? 8'h00 : pf_window[8*position[2:0] +: 8];
        end
    end
    // Position of the next opcode in the window: 0 to 6.
    wire [2:0]  pf_start = pf_first + {1'b0, pf_operand_count};
    wire [15:0] pf_addr_plus1 = pf_lookup_addr + 16'd1;
    wire [15:0] pf_addr_plus2 = pf_lookup_addr + 16'd2;
    wire [15:0] pf_opcode_addr = (pf_operand_count == 2'd2) ? pf_addr_plus2 :
                                 (pf_operand_count == 2'd1) ? pf_addr_plus1 :
                                                              pf_lookup_addr;
    /* Read-ahead. A read miss has the shadow word in X_MEM_CAPTURE. In
     * that clock port A is free, so it reads the next word of the same
     * page, and the first X_MEM_DONE clock fills it. The CPU cannot write
     * between the two clocks, and a flush or an outside write in one of
     * them stops the fill. The page is the same, so the translation is
     * the same. Pages 0 and 1 have their own store and are not included. */
    logic [5:0] ra_off_q;
    wire [17:0] shadow_write_addr;
    wire [17:0] legacy_write_addr;
    logic       ra_ok_q, ra_fill_q;
    wire ra_issue = (xstate_q == X_MEM_CAPTURE) && cycle_rw_q &&
                    xl_shadow_valid && ra_ok_q && !turbo_invalidate;
    wire [15:0] ra_addr = {cycle_addr_q[15:8], ra_off_q, 2'b00};
    always_ff @(posedge clk) begin
        ra_off_q <= cycle_addr_q[7:2] + 6'd1;
        ra_ok_q  <= (turbo_mode_q == SPEED_TURBO) &&
                    cycle_addr_q[15:12] != 4'hC &&
                    cycle_addr_q[15:9] != 7'd0 &&
                    cycle_addr_q[7:2] != 6'h3F;
        ra_fill_q <= rstn && ra_issue;
    end

    // Track one word read ahead for an opcode or instruction operand.
    // On its first opcode fetch, read the following word of the same page.
    // Keep the translated page from the seed until this stream ends.
    logic        ira_armed_q, ira_pending_q, ira_return_q;
    logic [13:0] ira_word_q;
    logic [5:0]  ira_next_off_q;
    logic [9:0]  ira_phys_page_q;
    logic [TURBO_BYTE_INDEX_BITS-3:0] ira_set_q;
    wire [15:0] ira_addr = {ira_word_q[13:6], ira_next_off_q, 2'b00};
    wire [17:0] ira_phys = {ira_phys_page_q, ira_next_off_q, 2'b00};

    // X_CAPTURE has no demand access to port A. Launch from the registered
    // prediction and qualify its response on the opcode acceptance edge.
    // A normal cache hit queues the same read for the next X_CAPTURE.
    wire ira_guess = legacy_cpu_q && ira_armed_q && pf_valid_q &&
                     pf_addr_q[15:2] == ira_word_q;
    // The 65816 fetches each operand separately. Keep the continuation
    // queued through operand fetches and serve it on the next free cycle.
    wire ira_pending_ready = ira_pending_q && (legacy_cpu_q || !acc_vpa || acc_vda);
    // An isolated cached store retires on a CPU edge. Its preceding fabric
    // edge can read a continuation, with the CPU store winning on return.
    wire ira_store_wait = !legacy_cpu_q && (xstate_q == X_TURBO_DONE) &&
                          !cycle_rw_q && !retire_phase && turbo_hit;
    wire ira_capture = request_ready && xstate_q == X_CAPTURE &&
                       (legacy_cpu_q || core_rwb);
    wire ira_issue = (ira_capture || ira_store_wait) && (ira_pending_ready || ira_guess) &&
                     !turbo_invalidate && !rw_hold_q && !pause;
    wire ira_accept = ira_issue && (ira_pending_q || (pf_accept && core_sync));
    wire ira_normal_hit = core_sync &&
        (((xstate_q == X_TURBO_DONE) && core_en && cycle_rw_q &&
          cycle_addr_q[15:2] == ira_word_q) ||
         (!legacy_cpu_q && pf_accept && pf_addr_q[15:2] == ira_word_q) ||
         // An opcode taken straight from the cache continues the stream too.
         (acc_fast_complete && core_en && acc_addr_q[15:2] == ira_word_q));

    // An X_CAPTURE issue returns before any demand or dev35 fill can arrive.
    // A CPU store can use the cache write port on that edge. It takes priority.
    wire ira_fill = ira_return_q && !turbo_invalidate && !rw_hold_q &&
                    !(shadow_a_en && shadow_a_we);
    wire ira_seed = ra_fill_q && cycle_is_pc_q && !turbo_invalidate && !rw_hold_q;
    wire [15:0] cache_fill_addr = ira_return_q ? ira_addr :
                                  ra_fill_q ? ra_addr : cycle_addr_q;
    wire [TURBO_BYTE_INDEX_BITS-3:0] cache_fill_set;
    // Within one page each word has its own set. A fill of the same set
    // from another page evicts the tracked word. Pages 0 and 1 use their
    // own store and cannot evict it.
    wire ira_evicted = (turbo_byte_fill || ra_fill_q) && cache_fill_addr[15:9] != 0 &&
                       cache_fill_set == ira_set_q && cache_fill_addr[15:8] != ira_word_q[13:6];
    always_ff @(posedge clk) begin
        ira_return_q <= rstn && ira_accept;
        if (ira_seed)
            ira_phys_page_q <= xl_shadow_phys[17:8];
        if (ira_seed || ira_fill) begin
            ira_word_q     <= cache_fill_addr[15:2];
            ira_next_off_q <= cache_fill_addr[7:2] + 6'd1;
            ira_set_q      <= cache_fill_set;
        end
        if (!rstn || turbo_invalidate || rw_hold_q) begin
            ira_armed_q   <= 1'b0;
            ira_pending_q <= 1'b0;
        end else if (ira_seed || ira_fill) begin
            ira_armed_q   <= cache_fill_addr[7:2] != 6'h3F;
            ira_pending_q <= 1'b0;
        end else if (ira_evicted || ira_accept) begin
            ira_armed_q   <= 1'b0;
            ira_pending_q <= 1'b0;
        end else if (ira_armed_q && ira_normal_hit) begin
            ira_armed_q   <= 1'b0;
            ira_pending_q <= 1'b1;
        end
    end
    // The CPUs never run together. Select the live FIFO head for a
    // 65816 lookup, before capturing the request. It holds until pop.
    wire [15:0] lookup_addr = legacy_cpu_q ? legacy_addr : acc_pin_addr[15:0];
    wire [7:0] lane_word_byte, lane_low_byte;
    wire [31:0] lane_word_data, lane_low_data;
    wire lane_word_valid, lane_low_valid, lane_map_valid;
    wire [25-TURBO_BYTE_INDEX_BITS:0] lane_word_tag;
    wire lane_low_aux;
    wire [18:0] lane_map_entry;
    logic [25-TURBO_BYTE_INDEX_BITS:0] acc_fast_tag_q;
    wire cache_byte_fill = turbo_byte_fill || ra_fill_q || (ira_return_q && !rw_hold_q);
    wire cache_drop = turbo_ext_plain && !turbo_remap;
    always_ff @(posedge clk) begin
        if (!acc_phase) begin
            acc_fast_wbyte_q <= lane_word_byte;
            acc_fast_lword_q <= lane_low_data;
            acc_fast_lbyte_q <= lane_low_byte;
            acc_fast_tag_q <= lane_word_tag;
            acc_fast_laux_q <= lane_low_aux;
            acc_fast_map_q <= lane_map_entry;
            acc_fast_low_q <= acc_pin_addr[15:9] == 7'd0;
            acc_fast_region_q <= acc_pin_addr[23:16] == 8'h00;
            // A host write on this edge cancels the sample. One on the
            // accepting edge blocks it there.
            acc_fast_valid_q <= lane_word_valid && !turbo_invalidate;
            acc_fast_lvalid_q <= lane_low_valid && !turbo_invalidate;
            acc_fast_wvalid_q <= lane_map_valid && !turbo_invalidate;
            // A store works out its snoop hit from this sample. A cache
            // write on the sampling edge makes the sample old.
            acc_fast_stable_q <= !(cache_byte_fill || turbo_map_fill || cache_drop ||
                                   turbo_flush_all || (shadow_a_en && shadow_a_we));
        end
    end
    // Return the full word even on a fabric-cache miss. Capture it
    // before read-ahead changes BRAM output. A remap, host write or hold
    // cancels this offer, including while a response waits for pacing.
    always_ff @(posedge clk) begin
        if (!core_res_n || turbo_invalidate || core_en)
            acc_shadow_fill_q <= 1'b0;
        else if (xstate_q == X_MEM_CAPTURE)
            acc_shadow_fill_q <= !legacy_cpu_q && turbo_byte_fill && acc_permit;
        if (xstate_q == X_MEM_CAPTURE)
            acc_fast_word_q <= shadow_a_rdata32;
        else if (!acc_phase && !acc_shadow_fill_q)
            acc_fast_word_q <= lane_word_data;
    end
    wire acc_snoop_hit = !acc_fast_low_q && acc_fast_valid_q &&
        acc_fast_tag_q == {acc_addr_q[15:TURBO_BYTE_INDEX_BITS], acc_fast_map_q[9:0]};
    wire acc_snoop_low_hit = acc_fast_low_q && acc_fast_lvalid_q &&
        acc_fast_laux_q == acc_fast_map_q[8];
    wire turbo_write_address = (xstate_q == X_TURBO_DONE) && !cycle_rw_q;
    // The full translation still authorizes the store. Start the low
    // bank comparison without waiting for the bank 0/1 validity check.
    wire legacy_write_aux = turbo_write_address ? turbo_write_phys_q[16] :
                                                 cycle_xl_decoded_q[16];
    vtw_turbo_cache #(.BYTE_INDEX_BITS(TURBO_BYTE_INDEX_BITS)) turbo_cache_i (
        .clk(clk), .rstn(rstn), .invalidate(turbo_flush_all),
        .drop(cache_drop), .drop_addr(sh_addr[15:0]),
        .hold(turbo_invalidate),
        .addr(lookup_addr),
        .read_valid(turbo_read_valid), .read_tag(turbo_read_tag),
        .write_valid(turbo_write_valid), .write_tag(turbo_write_tag),
        .write_fast(turbo_write_fast),
        .rdata(turbo_rdata), .write_phys(turbo_write_phys),
        .rahead(turbo_rahead), .rahead_valid(turbo_rahead_valid),
        .addr2(pf_base_addr), .read2_valid(pf_read_valid),
        .read2_tag(pf_read_tag), .rdata2(pf_rdata), .rword2(pf_rword),
        .addr3(pf_next_addr), .read3_valid(pf_read1_valid),
        .read3_tag(pf_read1_tag), .rword3(pf_rword1),
        .map_fill(turbo_map_fill), .map_addr(cycle_addr_q),
        .map_phys(xl_shadow_phys),
        .map_fast_write(turbo_map_fast_write),
        // The cache itself stops a fill on a flush, a hold or a CPU
        // store, so the late terms of ira_fill stay out of its write enable.
        .byte_fill(cache_byte_fill),
        .byte_addr(cache_fill_addr), .word_fill_set(cache_fill_set),
        .word_data(shadow_a_rdata32), .byte_phys(ira_return_q ? ira_phys : xl_shadow_phys),
        .snoop_select(cache_store_select), .snoop_write(shadow_a_en && shadow_a_we),
        .snoop_addr(acc_store_port ? acc_addr_q[15:0] : cycle_addr_q),
        .snoop_phys(shadow_write_addr),
        .snoop_data(shadow_wdata),
        .snoop_hit_addr(cycle_addr_q), .snoop_hit_page(legacy_write_addr[17:8]),
        .snoop_hit_aux(legacy_write_aux),
        .snoop_pre(acc_store_port), .snoop_pre_hit(acc_snoop_hit),
        .snoop_pre_low_hit(acc_snoop_low_hit),
        .lane_word_byte(lane_word_byte), .lane_word_data(lane_word_data),
        .lane_low_data(lane_low_data), .lane_word_valid(lane_word_valid),
        .lane_word_tag(lane_word_tag), .lane_low_byte(lane_low_byte),
        .lane_low_valid(lane_low_valid), .lane_low_aux(lane_low_aux),
        .lane_map_entry(lane_map_entry), .lane_map_valid(lane_map_valid)
    );
    /* The hold handshake needs the core parked in a completed memory
     * state, not in X_TURBO_DONE. The full flush gave that: the access in
     * flight missed and took the shadow read. Now only that access takes
     * the miss path while the request is pending. */
    assign turbo_hit = cycle_addr_q[15:12] != 4'hC && !rw_flush_pending_q &&
        (cycle_rw_q ? (turbo_read_valid_q &&
                      turbo_read_tag_q == cycle_addr_q[15:TURBO_BYTE_INDEX_BITS]) :
                     (turbo_write_valid_q && turbo_write_fast_q &&
                      turbo_write_tag_q == cycle_addr_q[15:8] &&
                      !overlay_capture_armed));
    wire turbo_pending = (xstate_q == X_TURBO_DONE) && turbo_hit && pace_ok &&
                         core_active && !arm_rw_flush_req;
    assign turbo_complete = turbo_pending && !turbo_invalidate;
    // In X_TURBO_DONE, every other core completion term is false.
    // Keep the same retirement guards in a local shadow-write cone.
    wire turbo_store_pending = turbo_pending && core_res_n && !core_hold &&
                               d2_cache_time_ready && !cycle_rw_q;
    assign turbo_shadow_write = turbo_store_pending && !turbo_invalidate;
    // A cached access is never a native Disk II bus cycle. Those use X_BUS.
`ifndef SYNTHESIS
    always @(posedge clk) begin
        if (core_active && (xstate_q == X_CAPTURE || xstate_q == X_TURBO_DONE))
            assert (d2_cache_time_ready === d2_time_ready)
                else $fatal(1, "Cached CPU and Disk II retirement disagree");
    end
`endif
    // Translation was captured with the request. An ordinary RAM/ROM miss
    // can issue its wide read here without repeating the route stage.
    wire turbo_shadow_read = (xstate_q == X_TURBO_DONE) &&
        !turbo_hit && cycle_rw_q && xl_shadow_valid &&
        core_res_n && !turbo_invalidate && !arm_rw_flush_req;

    assign ssm_pulse       = core_active && request_ready && core_legacy_access && (xstate_q == X_CAPTURE);
    assign ssm_apply_pulse = core_active && (xstate_q == X_ROUTE);
    /* Reads from the fully floating motherboard-I/O region $C030-$C05F
     * execute their physical bus cycle for any speaker/video/annunciator
     * side effect, but the return byte is the main-memory byte fetched by
     * the scanner during that cycle's PHI1. The native line/cycle equation
     * is registered at serve_en, then port A is issued at data_en while the
     * core is stalled in X_BUS. This keeps the address arithmetic off the
     * BRAM setup path and leaves a full fabric clock for the synchronous
     * result before eng_resp_valid is consumed.
     *
     * The mode snapshot is pre-access: the scanner fetch precedes the
     * $C05x soft-switch transition in the same Apple cycle. */
    wire full_floating_read =
        cycle_rw_q &&
        (cycle_addr_q[15:8] == 8'hC0) &&
        (cycle_addr_q[7:4] >= 4'h3) &&
        (cycle_addr_q[7:4] <= 4'h5);
    // A physical host needs the scanner override only for the known fully
    // floating range. ONE//e has no physical motherboard fallback, so fetch
    // the scanner byte for every X_BUS read and use it whenever no merged
    // client claimed the cycle.
    wire scanner_bus_read = cycle_rw_q &&
                            (full_floating_read || virtual_motherboard);
    wire virtual_motherboard_floating_status_read =
        virtual_motherboard &&
        (cycle_addr_q[15:8] == 8'hC0) &&
        ((cycle_addr_q[7:4] == 4'h6) ||
         (cycle_addr_q[7:1] == 7'h3F));
    /* The byte a CPU sees during PHI0-high is the scanner fetch from two
     * native slots earlier. Rewind the complete position so cycle 0/1 also
     * select the correct previous scanline and NTSC/PAL frame. */
    wire [15:0] floating_scan_pos =
        vtw_video_position_rewind(video_mode_50hz, video_line,
                                  video_cycle, 2'd2);
    wire [15:0] floating_scan_addr =
        vtw_scanner_address(video_mode_50hz,
                            floating_scan_pos[15:7],
                            floating_scan_pos[6:0],
                            cycle_video_text_q, cycle_video_mixed_q,
                            cycle_video_page2_q, cycle_video_hires_q,
                            cycle_video_80store_q);
    logic [15:0] floating_scan_addr_q;
    wire floating_scan_addr_latch =
        core_active && (xstate_q == X_BUS) && scanner_bus_read &&
        ab_read.serve_en && ab_read.rw &&
        (ab_read.addr == cycle_addr_q);
    logic floating_scan_pending_q;
    /* SERVE already proves this is the matching floating read. Carry that
     * fact to DATA in one bit instead of repeating the address/scanner decode
     * in the BRAM enable path. SERVE and DATA are distinct on both buses. */
    wire floating_scan_issue =
        floating_scan_pending_q && ab_read.data_en;
    logic onee_bus_data_claimed_q;
    wire core_shadow_issue =
        (xstate_q == X_ROUTE) && xl_shadow_valid && core_res_n;

    // Select the snoop port before the mapping comparison finishes. A
    // hold blocks every tag, data and valid-bit fill in vtw_turbo_cache.
    // The actual port A write enables the snoop, including during hold.
    assign cache_store_select = (core_shadow_issue && xl_is_write) ||
                                turbo_store_pending || acc_store_pending;
`ifndef SYNTHESIS
    always @(posedge clk) if (rstn && !turbo_invalidate)
        assert (cache_store_select === (shadow_a_en && shadow_a_we))
            else $fatal(1, "Cache snoop differs from shadow RAM write");
`endif

    /* No shadow traffic while the core is held: port B (ARM) owns the
     * memory, and a held core's outputs must not scribble on it. */
    assign shadow_a_en   = core_shadow_issue || floating_scan_issue ||
                          turbo_shadow_write || turbo_shadow_read || acc_fast_store ||
                          ra_issue || ira_issue;
    // Address selection depends only on the captured request. Completion
    // permission gates the write enable, not the RAM address or snoop tag.
    // A CPU store is never a scanner read or a read-ahead. The cache snoop
    // takes this address, without the three read sources in front of it.
    assign legacy_write_addr = turbo_write_address ? turbo_write_phys_q : xl_shadow_phys;
    assign shadow_write_addr = acc_store_port ? {acc_fast_wpage_q, acc_addr_q[7:0]} :
                               legacy_write_addr;
    // The two read-ahead sources are alone on port A in their states, so
    // the state selects the address and the late issue terms only the enable.
    assign shadow_a_addr = floating_scan_issue
                         ? {2'b00, floating_scan_addr_q}
                         : ((xstate_q == X_CAPTURE && !acc_store_port) || ira_store_wait) ? ira_phys
                         : (xstate_q == X_MEM_CAPTURE) ? {xl_shadow_phys[17:8], ra_off_q, 2'b00}
                         : shadow_write_addr;
    assign shadow_a_we   = (core_shadow_issue && xl_is_write) || turbo_shadow_write || acc_fast_store;
    // BRAM EN already carries the complete retirement and remap checks.
    // Decode the lane write strobes from the earlier request instead of
    // putting the same late invalidation on EN and every RAMB36 WE pin.
    // A read-ahead can borrow the waiting store's port before retirement.
    // On that phase a store cannot commit, regardless of the tag hit.
    assign shadow_write_intent = !floating_scan_issue &&
        (acc_store_port || (turbo_write_address && retire_phase) ||
         (xstate_q == X_ROUTE && xl_is_write));
    // Decode the store without the scan/read-ahead address mux. The
    // translation of a shadow RAM store preserves its low byte.
    wire [1:0] store_lane = acc_store_port ? acc_addr_q[1:0] : cycle_addr_q[1:0];
    wire [3:0] store_mask = 4'b0001 << store_lane;
    wire store_aux = acc_store_port ? acc_fast_map_q[8] : legacy_write_aux;
    wire store_ram = shadow_write_intent && !shadow_write_addr[17];
    assign shadow_main_we = store_ram && !store_aux ? store_mask : 4'b0;
    assign shadow_aux_we  = store_ram &&  store_aux ? store_mask : 4'b0;
`ifndef SYNTHESIS
    always @(posedge clk) if (rstn && shadow_a_en) begin
        assert (shadow_write_intent === shadow_a_we)
            else $fatal(1, "Shadow write intent disagrees with retired request");
        assert ({shadow_aux_we, shadow_main_we} ===
                ((shadow_a_we && !shadow_a_addr[17]) ?
                 (8'b1 << {shadow_a_addr[16], shadow_a_addr[1:0]}) : 8'b0))
            else $fatal(1, "Shadow write mask disagrees with retired address");
    end
`endif

    always_ff @(posedge clk) begin
        if (!rstn) begin
            floating_scan_addr_q <= '0;
            floating_scan_pending_q <= 1'b0;
            onee_bus_data_claimed_q <= 1'b0;
        end
        else begin
            if (floating_scan_addr_latch) begin
                floating_scan_addr_q <= floating_scan_addr;
                floating_scan_pending_q <= 1'b1;
            end
            if (!core_active || (xstate_q != X_BUS) || ab_read.data_en)
                floating_scan_pending_q <= 1'b0;
        end
        if (!rstn || !virtual_motherboard) begin
            onee_bus_data_claimed_q <= 1'b0;
        end
        else if (core_active && (xstate_q == X_BUS) &&
                 ab_read.data_en && ab_read.rw &&
                 (ab_read.addr == cycle_addr_q)) begin
            onee_bus_data_claimed_q <= data_drive_in;
        end
    end

    assign fsm_req_valid = (xstate_q == X_BUS) && core_run && ab_read.res;
    wire core_post_req = core_active &&
        (((xstate_q == X_ROUTE) && xl_is_posted) || (xstate_q == X_POST_STALL));
    logic        post_stage_valid_q;
    logic [15:0] post_stage_addr_q;
    logic [7:0]  post_stage_wdata_q;
    wire video_selected = (video_record_enable === 1'b1) &&
                          run_mode == SPEED_TURBO;
    logic video_mirror_mode_q;
    /* Memory-switch writes that the CPU does not wait for: RAMRD, RAMWRT,
     * ALTZP ($C002-$C005, $C008, $C009) and the RamWorks bank ($C073). The
     * private tracker applies the write in X_ROUTE, as for a bus cycle.
     * The physical copy goes into the posted queue, in order with the
     * video writes that these switches steer. No reply comes from the bus
     * for a write, and no slot or I/O cycle depends on these switches.
     * Only TURBO speed uses this path. Direct-video mode and a full queue
     * keep the bus cycle. */
    wire xl_sw_post = xl_is_bus && xl_is_write &&
        (eff_mode == SPEED_TURBO) &&
        (((cycle_addr_q[15:4] == 12'hC00) &&
          ((cycle_addr_q[3:1] == 3'd1) || (cycle_addr_q[3:1] == 3'd2) ||
           (cycle_addr_q[3:1] == 3'd4))) ||
         // With USB paddles, this bank write also reloads their timers
         // at physical SERVE. The next paddle read must wait for it.
         (cycle_addr_q == 16'hC073 && !usb_joystick_enabled && !private_ramworks));
    wire sw_post_req = core_active && (xstate_q == X_ROUTE) && xl_sw_post;
    wire sw_post_accept = sw_post_req && !eng_post_full &&
                          !video_mirror_mode_q;
    wire video_coalesce_ready, video_coalesce_drained;
    wire video_active_drained;
    wire [1:0] video_bank_drained;
    wire video_mirror_valid, video_mirror_ready;
    wire [16:0] video_mirror_addr;
    wire [7:0] video_mirror_data;
    wire video_post_idle = eng_post_idle && !post_stage_valid_q;
    // ARM bus cycles must see the switch state of all queued writes.
    assign arm_req_post_wait = arm_owns_bus && !video_post_idle;
    wire video_all_drained = video_coalesce_drained && video_post_idle && !video_sync_active;
    // A stalled write may see TURBO selected again during a bank flush.
    // Keep admission closed until the saved physical switches are restored.
    wire video_start_ready = !video_sync_active &&
        (video_mirror_mode_q || (eng_post_idle && !post_stage_valid_q));
    // X_ROUTE classifies and commits the shadow write. Admit its saved
    // tuple on the next edge so overlay bounds do not feed either video
    // consumer's write enable. Both consumers still accept together.
    wire video_fast_req = core_active && video_selected &&
                          (xstate_q == X_POST_STALL);
    wire video_fast_accept = video_fast_req && video_coalesce_ready &&
                             video_start_ready && video_record_ready;
    wire video_mirror_accept = video_fast_accept && !video_no_mirror;
    wire core_post_accept = core_post_req && !video_selected &&
                            !eng_post_full && !video_mirror_mode_q;
    assign core_post_blocked = video_selected ?
        !(video_coalesce_ready && video_start_ready && video_record_ready) :
        (eng_post_full || video_mirror_mode_q);
    assign video_record_valid = video_fast_req && video_coalesce_ready && video_start_ready;
    assign video_record_addr = xl_decoded[16:0];
    assign video_record_data = cycle_wdata_q;
    // Suppress only the mirrored posted cycle. Native/device DMA writes
    // still enter capture, even during an accelerated display session.
    assign video_direct_active = video_mirror_mode_q && eng_post_cycle;
    // Keep bus ownership on registered flags, not wide dirty reductions.
    // Inactive pages may survive ordinary I/O and RAMWRT changes. A mode
    // exposure or handback flushes both tagged banks before proceeding.
    assign video_mirror_pending = video_mirror_mode_q;

    function automatic logic video_exposure_access(input logic [15:0] addr,
                                                    input logic rw);
        // Card ROM/DEVSEL entry can start SmartPort or device DMA without
        // a separate ARM hold. Retire deferred bytes before that handoff.
        return ((addr[15:12] == 4'hC) && (addr[11:7] != 5'd0)) ||
               (addr[15:4] == 12'hC05) ||
               (!rw && ((addr[15:1] == (16'hC000 >> 1)) ||
                        (addr[15:2] == (16'hC00C >> 2)) ||
                        addr == 16'hC022 || addr == 16'hC029 ||
                        addr == 16'hC034 || addr == 16'hC035 ||
                        addr == 16'hC071 || addr == 16'hC073));
    endfunction

    logic video_policy_flush_q;
    wire video_external_policy_change =
        (post_main_wide_eff != turbo_post_wide_q) ||
        (overlay_capture_armed != turbo_overlay_q) ||
        (ramworks_en != turbo_ramworks_q);
    assign video_full_flush = video_mirror_pending &&
        (!video_selected || !enable || !core_run || arm_rw_flush_req ||
         rw_flush_pending_q ||
         video_policy_flush_q || video_external_policy_change ||
         ((xstate_q == X_VIDEO_WAIT) &&
          video_exposure_access(cycle_addr_q, cycle_rw_q)));
    assign video_barrier = video_sync_active || video_full_flush ||
        (video_active_pending_q && core_legacy_access && (core_addr[15:12] == 4'hC));

    wire video_flush_valid, video_flush_bank;
    // ARM can freeze an in-flight access at a completed state. Admit that
    // parked state too, after its actual bus request and posted writes end.
    // Otherwise a flush could wait for a CPU edge that ARM itself holds off.
    wire video_sync_core_idle = (xstate_q == X_CAPTURE) ||
        (xstate_q == X_VIDEO_WAIT) ||
        (xstate_q == X_MEM_DONE) || (xstate_q == X_BUS_DONE) ||
        (xstate_q == X_RW_DONE) || (xstate_q == X_SP_DONE) ||
        (xstate_q == X_STATUS_DONE) || (xstate_q == X_DEAD) ||
        // After leaving the direct path, this saved write cannot enter
        // the classic queue until the old mirror and bank restore finish.
        ((xstate_q == X_POST_STALL) && !video_selected);
    wire video_sync_bus_idle = video_post_idle && !req_inflight_q &&
        !video_active_pending_q && video_sync_core_idle;
    vtw_video_bank_sync video_bank_sync_i (
        .clk(clk), .rstn(rstn), .clear(!ab_read.res),
        .start(video_full_flush && !video_coalesce_drained),
        .bank_pending(~video_bank_drained), .bus_idle(video_sync_bus_idle),
        .sw_ramwrt(video_physical_sss.sw_ramwrt),
        .sw_page2(video_physical_sss.sw_page2),
        .sw_80store(video_physical_sss.sw_80store), .busy(video_sync_active),
        .restore_ramwrt(video_sync_ramwrt), .restore_page2(video_sync_page2),
        .flush_valid(video_flush_valid), .flush_bank(video_flush_bank),
        .flush_drained(video_bank_drained[video_flush_bank] && video_post_idle),
        .sync_req_valid(video_sync_req_valid), .sync_req_addr(video_sync_req_addr),
        .sync_req_rw(video_sync_req_rw), .sync_req_wdata(video_sync_req_wdata),
        .sync_req_ready(video_sync_req_ready),
        .sync_resp_valid(eng_resp_valid && req_owner_q == BUS_VIDEO)
    );
    assign video_mirror_ready = !eng_post_full && engine_enable;
    vtw_video_coalescer video_coalescer_i (
        .clk(clk), .rstn(rstn), .clear(!ab_read.res),
        .write_valid(video_mirror_accept), .write_addr(xl_decoded[16:0]),
        .write_data(cycle_wdata_q), .write_ready(video_coalesce_ready),
        .write_active(cycle_video_mirror_active_q),
        .flush_valid(video_flush_valid), .flush_bank(video_flush_bank),
        .mirror_valid(video_mirror_valid), .mirror_addr(video_mirror_addr),
        .mirror_data(video_mirror_data), .mirror_ready(video_mirror_ready),
        .drained(video_coalesce_drained), .active_drained(video_active_drained),
        .bank_drained(video_bank_drained)
    );
    always_ff @(posedge clk) begin
        if (!rstn || !ab_read.res) begin
            video_mirror_mode_q <= 1'b0;
            video_active_pending_q <= 1'b0;
            video_policy_flush_q <= 1'b0;
        end else begin
            if (video_mirror_accept)
                video_mirror_mode_q <= 1'b1;
            else if (video_all_drained)
                video_mirror_mode_q <= 1'b0;
            if (video_mirror_accept && cycle_video_mirror_active_q)
                video_active_pending_q <= 1'b1;
            else if (video_active_drained && video_post_idle)
                video_active_pending_q <= 1'b0;
            if (video_mirror_pending && video_external_policy_change)
                video_policy_flush_q <= 1'b1;
            else if (video_all_drained)
                video_policy_flush_q <= 1'b0;
        end
    end
    /* SmartPort holds the core outside X_ROUTE until READY, so contention is
     * not expected. Keeping it in the handshake still makes a stray CPU0
     * request fail closed instead of replacing a core write. */
    assign arm_post_ready = core_active && !eng_post_full && !core_post_req &&
                            !sw_post_req && !video_mirror_mode_q;
    wire arm_post_accept = arm_post_we && arm_post_ready;

    /* Register the final accepted tuple before the queue. This cuts address
     * translation and core/ARM arbitration away from the inferred BRAM write
     * and fill-count enables. The queue's early-full margin reserves room for
     * this one in-flight entry, so an accepted tuple drains on the next edge
     * even if the early-full flag rises meanwhile. */
    assign eng_post_we    = post_stage_valid_q && rstn && engine_enable && ab_read.res;
    assign eng_post_addr  = post_stage_addr_q;
    assign eng_post_wdata = post_stage_wdata_q;

    always_ff @(posedge clk) begin
        if (!rstn || !engine_enable || !ab_read.res) begin
            post_stage_valid_q <= 1'b0;
            post_stage_addr_q  <= '0;
            post_stage_wdata_q <= '0;
        end
        else begin
            post_stage_valid_q <= core_post_accept || arm_post_accept ||
                                  sw_post_accept ||
                                  (video_mirror_valid && video_mirror_ready);
            /* Capture the core tuple without the posted classifier as a
             * register enable. ARM wins this data mux only when its handshake
             * is accepted; core_post_req already makes the cases exclusive. */
            post_stage_addr_q  <= video_mirror_valid ? video_mirror_addr[15:0] :
                                 arm_post_accept ? arm_post_addr : cycle_addr_q;
            post_stage_wdata_q <= video_mirror_valid ? video_mirror_data :
                                 arm_post_accept ? arm_post_wdata : cycle_wdata_q;
        end
    end

    /* Completing edge: enable seen high by the core at the clock edge. */
    wire complete_mem    = (xstate_q == X_MEM_DONE)    && pace_ok;
    wire complete_bus    = (xstate_q == X_BUS_DONE)    && pace_ok;
    wire complete_rw     = (xstate_q == X_RW_DONE)     && pace_ok;
    wire complete_sp     = (xstate_q == X_SP_DONE)     && pace_ok;
    wire complete_status = (xstate_q == X_STATUS_DONE) && pace_ok &&
                           (!status_vbl_data_phase_q ||
                            status_vbl_sampled_q);
    wire complete_dead   = (xstate_q == X_DEAD) && pace_ok;

    /* The prefetched byte is good when its cache entry was valid, its tag
     * matches, and the core now reads the byte at that same address. A
     * $Cxxx address never uses it.
     *
     * The address was pc + 1 after a code byte, or pc after a data cycle.
     * It is the new PC exactly when the core's last step moved PC by that
     * same amount, which the core reports in two registered bits. This
     * keeps a 16-bit compare out of the core enable. The speed mode and the
     * video barrier are taken at the lookup (see pf_valid_q), one clock
     * before the use, as the cached path takes them at its capture. */
    wire pf_tag_hit = pf_op_word1_q ? pf_tag1_hit : pf_tag0_hit;
    // 1 = PC moved by one byte, 3 = by one byte and fused operand bytes;
    // the lookup took the same operand count.
    wire pf_pc_ok = pf_is_code_q ? (core_pc_move == (pf_expects_fusion_q ? 2'd3 : 2'd1))
                                 : (core_pc_move == 2'd0);
    // The cache lane serves every cached 65816 read, so the predicted
    // program byte is for the 65C02 only.
    wire acc_pf_match = 1'b0;
    wire pf_slot_ready = (xstate_q == X_CAPTURE) && pf_valid_q && pf_tag_hit &&
                         speed_ready && core_active && !turbo_invalidate && !arm_rw_flush_req;
    wire acc_pf_ready = pf_slot_ready && acc_pf_match;
    wire pf_ready = legacy_cpu_q ? (pf_slot_ready && legacy_code && pf_pc_ok) : acc_pf_ready;
    wire pf_wait_phase = !legacy_cpu_q && (xstate_q == X_CAPTURE) && pf_valid_q &&
                         (!acc_request_valid || !acc_phase) &&
                         !turbo_invalidate && !arm_rw_flush_req;
    assign pf_complete = pf_ready && retire_phase;
    assign pf_accept = pf_complete && core_res_n && !pause && !rw_hold_q &&
                       d2_time_ready;

    // The memory controller commits a normal response once, then the
    // 65816 consumes the registered byte on its next clock. A program
    // byte predicted on the preceding CPU edge can retire immediately
    // when the fabric validates its address, bank and cache tags.
    assign core_hold = (pause || rw_hold_q) && !acc_drain;
    wire acc_can_resume = acc_res_n && !core_hold;
    // VDA=VPA=0 is an internal microcycle. It has no address and cannot
    // touch Apple I/O, so TURBO advances it in capture without a memory
    // transaction. WAI and STP clear acc_active and take the ordinary path.
    wire acc_internal_ready = !legacy_cpu_q && xstate_q == X_CAPTURE &&
        acc_request_valid && acc_active_q && !acc_vpa_q && !acc_vda_q &&
        turbo_execute && core_active && !turbo_invalidate &&
        !video_sync_active && !video_full_flush && !arm_rw_flush_req &&
        !rw_flush_pending_q;
    wire acc_internal_complete = acc_internal_ready && retire_phase;
    // A bank-zero read whose cache entry was sampled on the middle edge
    // retires on the next CPU edge. The registered tag is checked against
    // the registered address, as the prefetch path checks its own. Apple
    // I/O, a pending flush or video sync, and a host write take the
    // ordinary route. A predicted program byte keeps its own path.
    wire acc_fast_read = !legacy_cpu_q && xstate_q == X_CAPTURE &&
        acc_request_valid && acc_active_q && acc_rw_q && (acc_vpa_q || acc_vda_q) &&
        acc_fast_region_q && acc_addr_q[15:12] != 4'hC &&
        (acc_fast_low_q ? acc_fast_lvalid_q
                        : (acc_fast_valid_q &&
                           acc_fast_tag_q[25-TURBO_BYTE_INDEX_BITS:10] ==
                               acc_addr_q[15:TURBO_BYTE_INDEX_BITS])) &&
        turbo_execute && core_active && !turbo_invalidate &&
        !rw_flush_pending_q && !arm_rw_flush_req &&
        !video_sync_active && !video_full_flush;
    // A store whose page has a writable shadow mapping commits on the same
    // edge: shadow RAM, the cache snoop and the CPU all take it together.
    // Video, overlay and I/O pages have no fast mapping and keep their route.
    assign acc_store_port = !legacy_cpu_q && xstate_q == X_CAPTURE && !acc_rw_q;
    wire acc_store_candidate = acc_store_port &&
        acc_request_valid && acc_active_q && acc_vda_q && !acc_vpa_q &&
        acc_fast_region_q && acc_addr_q[15:12] != 4'hC && acc_fast_stable_q &&
        acc_fast_wvalid_q && acc_fast_map_q[10] &&
        acc_fast_map_q[18:11] == acc_addr_q[15:8] &&
        turbo_execute && core_active &&
        !rw_flush_pending_q && !arm_rw_flush_req && !overlay_capture_armed &&
        !video_sync_active && !video_full_flush && !floating_scan_pending_q;
    wire acc_fast_store_ready = acc_store_candidate && !turbo_invalidate;
    assign acc_store_pending = acc_store_candidate && retire_phase &&
                               acc_can_resume && d2_cache_time_ready;
    assign acc_fast_store = acc_store_pending && !turbo_invalidate;
    wire acc_fast_ready = acc_fast_read;
    assign acc_fast_complete = acc_fast_ready && retire_phase;
    // The CPU may run from its own cache in TURBO. Dropping the permit
    // stops it at its next cycle; acc_locked confirms that.
    assign acc_permit = turbo_execute && core_active && !pause && !rw_hold_q &&
                        !rw_flush_pending_q && !arm_rw_flush_req;
    assign acc_invalidate = acc_res_n && turbo_invalidate;
    // The CPU may update its copy of a word on a store only if that store
    // would hit the same word here: writable page, same physical page.
    assign acc_reply_writable = !acc_shadow_fill_q && acc_fast_stable_q && acc_fast_wvalid_q && acc_fast_map_q[10] &&
        acc_fast_map_q[18:11] == acc_addr_q[15:8] && !overlay_capture_armed &&
        (acc_fast_low_q ? acc_snoop_low_hit : acc_snoop_hit);

    assign core_en = core_res_n && !core_hold &&
                     d2_time_ready &&
                     (complete_mem || complete_bus ||
                      complete_rw || complete_sp ||
                      complete_status || complete_dead || turbo_complete ||
                      pf_complete || acc_internal_complete || acc_fast_complete ||
                      (acc_fast_store_ready && retire_phase));
    assign arm_rw_hold_state = rw_hold_q;

    // C070 completes privately at native cadence. Its aliases keep their
    // physical side effects (RamWorks, C074, etc.) and trigger at SERVE,
    // after any bus wait rather than when the request first reaches ROUTE.
    // In X_DEAD only the dead completion can occur. A local term keeps the
    // other completion logic out of the paddle counters.
    wire core_en_dead = core_res_n && !pause && !rw_hold_q &&
                        d2_time_ready && complete_dead;
    // A physical key already read by the CPU keeps priority until $C010.
    // Freeze its case across repeated polls even if USB Shift changes.
    wire physical_lower = physical_key_q ? physical_lower_q : usb_live_q[3];
    wire lower_letter = host_is_iiplus && physical_lower &&
        eng_resp_rdata[6:0] >= 7'h41 && eng_resp_rdata[6:0] <= 7'h5A;
    wire [6:0] physical_code = eng_resp_rdata[6:0] | {1'b0, lower_letter, 5'b0};
    always_ff @(posedge clk) begin
        if (!rstn || !enable || !core_run || !ab_read.res || virtual_motherboard) begin
            usb_code_q <= '0;
            usb_live_q <= '0;
            usb_keyboard_pending <= 1'b0;
            physical_key_q <= 1'b0;
            physical_lower_q <= 1'b0;
            last_usb_q <= 1'b0;
            cycle_usb_button_q <= 1'b0;
            cycle_usb_button_value_q <= 1'b0;
        end else begin
            if (!usb_joystick_enabled && !(|usb_live_q[1:0]))
                cycle_usb_button_q <= 1'b0;
            if (xstate_q == X_ROUTE) begin
                cycle_usb_button_q <= xl_usb_button_rd && !iiplus_buttons_zero;
                cycle_usb_button_value_q <= usb_status_bit;
                if (keyboard_clear) begin
                    physical_key_q <= 1'b0;
                    if (usb_key_owned) begin
                        usb_keyboard_pending <= 1'b0;
                        last_usb_q <= 1'b1;
                    end
                end
            end
            if (xstate_q == X_BUS && cpu_reply &&
                keyboard_read && eng_resp_rdata[7]) begin
                physical_key_q <= 1'b1;
                physical_lower_q <= physical_lower;
                last_usb_q <= 1'b0;
            end
            if (usb_keyboard_write) begin
                usb_live_q <= usb_keyboard_word[11:8];
                if (usb_keyboard_word[15]) begin
                    usb_keyboard_pending <= 1'b0;
                    last_usb_q <= 1'b0;
                end else if (usb_keyboard_word[7]) begin
                    usb_code_q <= usb_keyboard_word[6:0];
                    usb_keyboard_pending <= 1'b1;
                end
            end
        end
    end

    wire usb_paddle_trigger = usb_joystick_enabled &&
        (((xstate_q == X_DEAD) && cycle_usb_trigger_q && core_en_dead) ||
         ((xstate_q == X_BUS) && cycle_addr_q[15:4] == 12'hC07 &&
          cycle_addr_q[3:0] != 4'h0 && ab_read.serve_en &&
          ab_read.cycle_valid && ab_read.addr == core_bus_addr));
    always_ff @(posedge clk) begin
        if (!rstn || !usb_joystick_enabled) begin
            for (int i = 0; i < 4; i++) usb_paddle_count_q[i] <= 12'd0;
            usb_paddle_active_q <= 4'b0000;
            usb_paddle_poll_q <= 1'b0;
            cycle_usb_native_q <= 1'b0;
            cycle_usb_trigger_q <= 1'b0;
        end else begin
            if (xstate_q == X_CAPTURE) begin
                cycle_usb_native_q <= 1'b0;
                cycle_usb_trigger_q <= 1'b0;
            end else if (xstate_q == X_ROUTE) begin
                cycle_usb_native_q <= xl_usb_paddle_rd || xl_usb_trigger;
                cycle_usb_trigger_q <= xl_usb_trigger;
            end
            if (!(|usb_paddle_active_q)) usb_paddle_poll_q <= 1'b0;
            if (((xstate_q == X_ROUTE) && xl_usb_paddle_rd &&
                 (|usb_paddle_active_q)) ||
                ((xstate_q == X_DEAD) && cycle_usb_trigger_q && core_en_dead))
                usb_paddle_poll_q <= 1'b1;
            // Native idle bus cycles count too, including while paused.
            if (ab_read.data_en && ab_read.cycle_valid) begin
                for (int i = 0; i < 4; i++) begin
                    if (usb_paddle_active_q[i]) begin
                        usb_paddle_count_q[i] <= usb_paddle_count_q[i] - 12'd1;
                        if (usb_paddle_count_q[i] == 12'd1)
                            usb_paddle_active_q[i] <= 1'b0;
                    end
                end
            end
            // A trigger wins over a simultaneous native timer tick.
            if (usb_paddle_trigger) begin
                for (int i = 0; i < 4; i++)
                    usb_paddle_count_q[i] <=
                        usb_paddle_reload(usb_joystick_paddles[8*i +: 8]);
                usb_paddle_active_q <= 4'b1111;
            end
        end
    end

    /* One Disk II time tick per virtual 65C02 cycle. Stage the accepted
     * normal-cycle predicate for one fabric clock so the card's readiness
     * feedback does not feed its own rotation enables on the same edge.
     * disk2_card adds the direct-access tick when its registered private
     * request executes. Physical Disk II cycles use ab_read.phi0_tick inside
     * disk2_card and are suppressed here. */
    wire d2_req_fire = d2_req_valid && d2_req_ready;
    wire d2_cycle_tick_accept =
        core_en && d2_active && !private_d2_q && !cycle_d2_native_q;
    logic d2_cycle_tick_q;
    assign d2_cycle_tick = d2_cycle_tick_q;
    assign d2_native_cycle_active =
        core_active && (xstate_q == X_BUS) && cycle_d2_native_q;

    /* The xstate FSM runs one access ahead of a frozen core: these are
     * the only states from which it can still reach the RamWorks cache.
     * Direct-video admission must also drain before the hold can complete,
     * including the first write before video_mirror_pending becomes set.
     * From every other state the in-flight access drains to a *_DONE
     * state with no RamWorks traffic and parks there against the gated
     * core_en, so the CPU0 flush below may safely take the cache. */
    wire rw_flush_unsafe =
        (core_res_n || video_mirror_pending) &&
        // The 65816 must have stopped at a request that waits for its
        // reply, with every request sent before that one retired.
        ((xstate_q == X_CAPTURE) || (xstate_q == X_ROUTE) ||
         (!legacy_cpu_q && !(acc_locked && acc_request_valid && acc_respond_q)) ||
         (xstate_q == X_VIDEO_WAIT) ||
         ((xstate_q == X_POST_STALL) && video_selected) ||
         (xstate_q == X_TURBO_DONE) ||
         (xstate_q == X_RW_LOOKUP) || (xstate_q == X_RW_FLUSH) ||
          (xstate_q == X_RW_FILL) || video_mirror_pending);

    assign c074_state      = c074_q;
    assign cnt_core_cycles = cnt_core_q;
    assign cnt_invalid_routes = cnt_invalid_q;

    // Read-only performance counters. Register the predicates before the
    // adders so diagnostics do not lengthen the CPU completion paths.
    // The tick count comes from d2_cycle_ticks, which is the same value
    // in the same clock. A second register of core_cycle_ticks was a
    // second set of endpoints on the path from the opcode decode.
    // Counters 9 to 12 show the cost of the real bus: clocks in a bus
    // step, bus steps, clocks in a slowdown window, bus steps in $C0xx.
    logic [12:0] perf_events_q;
    logic perf_invalidate_q;
    logic [31:0] perf_count [0:12];
    always_ff @(posedge clk) begin
        if (!rstn || dbg_clear) begin
            perf_events_q <= '0;
            perf_invalidate_q <= 1'b0;
            for (int n = 0; n < 13; n++) perf_count[n] <= '0;
        end else begin
            perf_events_q <= {
                core_en && (xstate_q == X_BUS_DONE) &&
                    (cycle_addr_q[15:8] == 8'hC0),
                core_active && slow_active,
                core_en && (xstate_q == X_BUS_DONE),
                core_active && ((xstate_q == X_BUS) ||
                                (xstate_q == X_BUS_DONE)),
                pf_accept,
                core_active && ((xstate_q == X_POST_STALL) ||
                    (xstate_q == X_VIDEO_WAIT) ||
                    (xstate_q == X_CAPTURE && video_barrier)),
                core_active && !d2_time_ready,
                core_active && turbo_invalidate && !perf_invalidate_q,
                core_active && xstate_q == X_TURBO_DONE && !turbo_hit && !turbo_invalidate,
                core_en && ((xstate_q == X_TURBO_DONE && cycle_rw_q) ||
                            xstate_q == X_CAPTURE),
                core_en,
                core_en,
                core_active
            };
            perf_invalidate_q <= turbo_invalidate;
            for (int n = 0; n < 13; n++) begin
                if (perf_events_q[n])
                    perf_count[n] <= perf_count[n] +
                        ((n == 2) ? {28'b0, d2_cycle_ticks} : 32'd1);
            end
        end
    end
    for (genvar n = 0; n < 13; n++) begin : perf_readback
        assign turbo_perf[32*n +: 32] = perf_count[n];
    end

    // The diagnostic counters of the flicker work are removed. The port
    // stays so that the register map does not change.
    assign video_diag = '0;

    always_ff @(posedge clk) begin
        if (!rstn) begin
            video_phase_1mhz    <= 1'b0;
            xstate_q            <= X_CAPTURE;
            c074_q              <= 2'd0;
            pace_cnt_q          <= '0;
            pace_tick_pending_q <= 1'b0;
            status_vbl_data_phase_q <= 1'b0;
            status_vbl_sampled_q    <= 1'b0;
            core_data_in_q      <= 8'hFF;
            turbo_rdata_q       <= 8'hFF;
            turbo_read_tag_q    <= '0;
            turbo_write_tag_q   <= 8'h00;
            turbo_read_valid_q  <= 1'b0;
            turbo_write_valid_q <= 1'b0;
            turbo_write_fast_q  <= 1'b0;
            turbo_write_phys_q  <= '0;
            cycle_native_q      <= 1'b0;
            native_addr_q       <= '0;
            cycle_is_pc_q       <= 1'b0;
            pf_valid_q          <= 1'b0;
            pf_is_code_q        <= 1'b0;
            pf_expects_fusion_q <= 1'b0;
            pf_addr_q           <= '0;
            pf_rdata_q          <= 8'hFF;
            pf_ahead_q          <= '0;
            pf_ahead_valid_q    <= 2'b00;
            pf_tag0_hit         <= 1'b0;
            pf_tag1_hit         <= 1'b0;
            pf_op_word1_q       <= 1'b0;
            pf_ahead_word1_q    <= 2'b00;
            pf_ahead_in_q       <= 2'b00;
            turbo_ahead_q       <= '0;
            turbo_ahead_valid_q <= 2'b00;
            cycle_addr_q        <= '0;
            cycle_wdata_q       <= '0;
            cycle_rw_q          <= 1'b1;
            cycle_translate_state_q <= '0;
            cycle_xl_decoded_q      <= '0;
            cycle_xl_route_q        <= APPLE_ROUTE_INVALID;
            cycle_video_text_q   <= 1'b0;
            cycle_video_mixed_q  <= 1'b0;
            cycle_video_page2_q  <= 1'b0;
            cycle_video_hires_q  <= 1'b0;
            cycle_video_80store_q <= 1'b0;
            cycle_video_80col_q <= 1'b0;
            cycle_video_post_main_wide_q <= 1'b0;
            cycle_video_force_active_q <= 1'b0;
            cycle_video_mirror_active_q <= 1'b0;
            shr_post_main_wide_q <= 1'b0;
            cnt_core_q          <= '0;
            cnt_invalid_q       <= '0;
            rwc_valid_q         <= 1'b0;
            rwc_dirty_q         <= 1'b0;
            rwc_line_q          <= '0;
            rwc_data_q          <= '0;
            rw_inflight_q       <= 1'b0;
            rw_req_valid_q      <= 1'b0;
            rw_req_rw_q         <= 1'b1;
            rw_req_addr_q       <= '0;
            rw_flush_pending_q  <= 1'b0;
            rw_flush_active_q   <= 1'b0;
            rw_release_pending_q <= 1'b0;
            rw_hold_q           <= 1'b0;
            arm_rw_flush_done   <= 1'b0;
            cycle_sp_iosel7_q   <= 1'b0;
            sp_req_target_q     <= SP_TGT_C8_ROM;
            private_d2_q        <= 1'b0;
            cycle_d2_native_q   <= 1'b0;
            d2_cycle_tick_q     <= 1'b0;
            d2_cycle_ticks      <= 4'd0;
            sp_inflight_q       <= 1'b0;
            slow_cnt_q          <= 16'd0;
            slow_update_valid_q <= 1'b0;
            slow_update_hit_q   <= 1'b0;
            slow_update_duration_q <= 16'd0;
        end
        else begin
            arm_rw_flush_done <= 1'b0;
            d2_cycle_ticks <= core_cycle_ticks;
            if (!core_active)
                d2_cycle_tick_q <= 1'b0;
            else
                d2_cycle_tick_q <= d2_cycle_tick_accept;

            if (arm_rw_flush_req) begin
                rw_flush_pending_q <= 1'b1;
                rw_release_pending_q <= 1'b0;
                rw_hold_q          <= 1'b1;
            end
            if (arm_rw_hold_release) begin
                if (rw_flush_active_q) begin
                    /* The line write has reached the PSRAM channel and
                     * cannot be cancelled. Keep the core frozen until its
                     * response arrives, then release below. */
                    rw_release_pending_q <= 1'b1;
                end else begin
                    rw_hold_q            <= 1'b0;
                    rw_release_pending_q <= 1'b0;
                    /* A release while the flush is still pending is CPU0's
                     * timeout path. Cancel it and acknowledge completion so
                     * apple_top cannot leave STATUS.busy stuck forever. */
                    if (rw_flush_pending_q || arm_rw_flush_req) begin
                        rw_flush_pending_q <= 1'b0;
                        arm_rw_flush_done  <= 1'b1;
                    end
                end
            end

            /* Status-only output sampled by CPU1. Registering it keeps the
             * effective-speed decode out of the AXI read-data path; its
             * one-fabric-clock reporting latency is immaterial to the
             * renderer's frame-level mode gate. */
            video_phase_1mhz <=
                core_active && bus_owned && (eff_mode == SPEED_1MHZ);

            // ---- PSRAM line-port handshake ----
            if (rw_req_valid && rw_req_ready) begin
                rw_req_valid_q <= 1'b0;
                rw_inflight_q  <= 1'b1;
            end
            if (rw_resp_valid) begin
                rw_inflight_q <= 1'b0;
            end

            // ---- SmartPort short-circuit handshake ----
            if (sp_req_valid && sp_req_ready) begin
                sp_inflight_q <= 1'b1;
            end
            if (sp_resp_valid) begin
                sp_inflight_q <= 1'b0;
            end
            if (!ab_read.res) begin
                sp_inflight_q <= 1'b0;
            end

            /* Dirty-line write-back whenever the core is held (session
             * end, ARM re-hold, Apple RES#): RamWorks contents must
             * survive resets and handback. The FSM idles in X_CAPTURE
             * while the core is held, so this never competes with an
             * in-flight access; a response to a write op during the held
             * window (whether launched here or an interrupted X_RW_FLUSH)
             * clears the dirty bit. The cache invalidates once clean when
             * the session is disabled -- between sessions the motherboard
             * CPU can write aux banks through the serve path. */
            if (!core_res_n && rwc_dirty_q &&
                !rw_flush_pending_q && !rw_flush_active_q &&
                !rw_inflight_q && !rw_req_valid_q) begin
                rw_req_valid_q <= 1'b1;
                rw_req_rw_q    <= 1'b0;
                rw_req_addr_q  <= {rwc_line_q, 3'b000};
            end
            if (!core_res_n && rw_resp_valid && !rw_req_rw_q) begin
                rwc_dirty_q <= 1'b0;
            end
            if (!enable && !rwc_dirty_q) begin
                rwc_valid_q <= 1'b0;
            end

            /* SmartPort direct copies into RamWorks use the PS DMA client,
             * which sits outside this cache. The flush request has already
             * frozen the core (rw_hold_q gates core_en); wait for the
             * lookahead access to drain clear of the cache states, then
             * write back a dirty line and invalidate. done implies both
             * "cache clean" and "core frozen" -- CPU0 runs the DMA, then
             * releases the hold. */
            if (rw_flush_pending_q && !arm_rw_hold_release &&
                !rw_flush_unsafe &&
                !rw_inflight_q && !rw_req_valid_q) begin
                rw_flush_pending_q <= 1'b0;
                if (rwc_dirty_q) begin
                    rw_req_valid_q    <= 1'b1;
                    rw_req_rw_q       <= 1'b0;
                    rw_req_addr_q     <= {rwc_line_q, 3'b000};
                    rw_flush_active_q <= 1'b1;
                end else begin
                    rwc_valid_q       <= 1'b0;
                    rw_flush_active_q <= 1'b0;
                    arm_rw_flush_done <= 1'b1;
                end
            end
            if (rw_flush_active_q && rw_resp_valid && !rw_req_rw_q) begin
                rwc_dirty_q         <= 1'b0;
                rwc_valid_q         <= 1'b0;
                rw_flush_active_q   <= 1'b0;
                arm_rw_flush_done   <= 1'b1;
                if (rw_release_pending_q || arm_rw_hold_release) begin
                    rw_hold_q            <= 1'b0;
                    rw_release_pending_q <= 1'b0;
                end
            end
            /* Auto-release: session teardown or Apple RES# must never
             * leave the core frozen by a wedged CPU0. A cancelled flush
             * still pulses done -- with the held status low -- so the PS
             * side sees closure and falls back. Placed last so it
             * overrides a same-cycle request or completion. */
            if (!enable || !ab_read.res) begin
                rw_hold_q <= 1'b0;
                if (rw_flush_pending_q || rw_flush_active_q ||
                    arm_rw_flush_req) begin
                    arm_rw_flush_done <= 1'b1;
                end
                rw_flush_pending_q <= 1'b0;
                rw_flush_active_q  <= 1'b0;
                rw_release_pending_q <= 1'b0;
            end
            // Pace bookkeeping: the divider counts fabric clocks, the
            // 1 MHz lock counts Apple data snaps. Both clear on the
            // completing edge, so every mode meters cycle STARTS.
            if (pace_cnt_q != 16'hFFFF) begin
                pace_cnt_q <= pace_cnt_q + 16'd1;
            end
            if (ab_read.data_en) begin
                pace_tick_pending_q <= 1'b1;
            end
            if (core_en) begin
                // The 65816 retires on every other clock. When that made
                // a divided cycle one clock long, the next is one short.
                pace_cnt_q          <= (!legacy_cpu_q && eff_mode == SPEED_DIVIDED &&
                                        pace_cnt_q >= pace_divider) ? 16'd1 : 16'd0;
                pace_tick_pending_q <= 1'b0;
                cnt_core_q          <= cnt_core_q + 32'd1;
            end

            // $C074: decoded from the core's own write cycles. A write of
            // 3 latches until the next Apple reset, like the real card's
            // off-until-reset. The override discards all values and clears
            // any state that software latched before it was enabled.
            if (!ab_read.res || ignore_c074) begin
                c074_q <= 2'd0;
            end
            else if (ssm_pulse && !core_rwb && core_addr == 16'hC074 &&
                     c074_q != 2'd3) begin
                c074_q <= core_data_out[1:0];
            end

            /* The write is already translated here, so xl_is_aux names the
             * actual target bank after RAMWRT/80STORE/PAGE2 routing. Values
             * 1 and 2 both use a second field in main $2000-$9FFF. */
            if (!core_res_n) begin
                shr_post_main_wide_q <= 1'b0;
            end
            else if (xstate_q == X_ROUTE && xl_shadow_valid &&
                     xl_is_write && xl_is_aux &&
                     cycle_addr_q == 16'h9DF8) begin
                shr_post_main_wide_q <=
                    (cycle_wdata_q == 8'd1 || cycle_wdata_q == 8'd2);
            end

            // Per-region slowdown one-shot: capture each completed cycle,
            // then apply its update on the next fabric edge. X_CAPTURE and
            // X_ROUTE separate CPU completions by more than one edge, so the
            // counter is current before the next cycle can complete.
            slow_update_valid_q <= core_en;
            if (core_en) begin
                slow_update_hit_q      <= core_legacy_access && !turbo_complete && !pf_complete && sd_hit;
                slow_update_duration_q <= slow_duration;
            end
            if (slow_update_valid_q && slow_update_hit_q) begin
                slow_cnt_q <= slow_update_duration_q;
            end
            else if (slow_update_valid_q && slow_cnt_q != 16'd0) begin
                slow_cnt_q <= slow_cnt_q - 16'd1;
            end
            if (!ab_read.res) begin
                slow_cnt_q          <= 16'd0;
                slow_update_valid_q <= 1'b0;
            end

            // Prefetch: look up every clock; the entry is valid only in
            // the clock after a completed cached read.
            if (!pf_wait_phase) begin
                pf_addr_q       <= pf_opcode_addr;
                // Compare each tag at lookup. The next opcode and its operands
                // use the two saved hit bits directly on the CPU enable path.
                pf_tag0_hit <= pf_read_valid && pf_base_addr[15:12] != 4'hC &&
                               pf_read_tag == pf_base_addr[15:TURBO_BYTE_INDEX_BITS];
                pf_tag1_hit <= pf_read1_valid && pf_next_addr[15:12] != 4'hC &&
                               pf_read1_tag == pf_next_addr[15:TURBO_BYTE_INDEX_BITS];
                unique case (pf_operand_count)
                    2'd1: begin
                        pf_rdata_q <= pf_candidate[1];
                        pf_ahead_q <= {pf_candidate[3], pf_candidate[2]};
                    end
                    2'd2: begin
                        pf_rdata_q <= pf_candidate[2];
                        pf_ahead_q <= {pf_candidate[4], pf_candidate[3]};
                    end
                    default: begin
                        pf_rdata_q <= pf_candidate[0];
                        pf_ahead_q <= {pf_candidate[2], pf_candidate[1]};
                    end
                endcase
                pf_op_word1_q    <= pf_start >= 3'd4;
                pf_ahead_word1_q <= {pf_start >= 3'd2, pf_start >= 3'd3};
                pf_ahead_in_q    <= {pf_start <= 3'd5, 1'b1};
                // A cached write commits on this edge, after the lookup read:
                // no bytes ahead when the write is in one of the two words.
                pf_ahead_valid_q <=
                    {2{acc_store_port ? (acc_addr_q[15:2] != pf_base_addr[15:2] &&
                                         acc_addr_q[15:2] != pf_next_addr[15:2]) :
                       (cycle_rw_q || xstate_q != X_TURBO_DONE ||
                        (cycle_addr_q[15:2] != pf_base_addr[15:2] &&
                         cycle_addr_q[15:2] != pf_next_addr[15:2]))}};
                // A cached write commits on this same edge, after the lookup
                // read. The entry is then good unless the write is to the
                // byte that was looked up.
                pf_is_code_q    <= pf_is_code;
                pf_expects_fusion_q <= |pf_operand_count;
                // After a read miss the shadow read has just filled the whole
                // 4-byte word, so the lookup in the completing clock sees it.
                pf_valid_q      <= core_en && !turbo_invalidate && turbo_execute &&
                                   !video_sync_active && !video_full_flush &&
                                   ((xstate_q == X_TURBO_DONE &&
                                     (cycle_rw_q || cycle_addr_q != pf_lookup_addr)) ||
                                    (xstate_q == X_MEM_DONE && cycle_rw_q &&
                                     cycle_addr_q[15:12] != 4'hC) ||
                                    (xstate_q == X_CAPTURE &&
                                     (!acc_store_port || acc_addr_q[15:0] != pf_lookup_addr)));
            end

            unique case (xstate_q)
                X_CAPTURE: begin
                    cycle_d2_native_q <= 1'b0;
                    cycle_native_q <= 1'b0;
                    if (pf_accept || ((acc_internal_complete || acc_fast_complete || acc_fast_store) && core_en)) begin
                        // The core took the prefetched code byte or ran an
                        // internal cycle. Neither needs a memory transaction.
                        // Stay here; the next byte is already being looked up.
                        cycle_addr_q  <= pf_addr_q;
                        cycle_rw_q    <= 1'b1;
                        cycle_is_pc_q <= pf_accept || (acc_fast_complete && acc_vpa_q);
                        xstate_q      <= X_CAPTURE;
                    end
                    else if (!core_res_n || !d2_time_ready || video_barrier || !request_ready || pf_wait_phase) begin
                        // Core held/reset: idle here (cheap wait state).
                        xstate_q <= X_CAPTURE;
                    end
                    else if (!core_legacy_access) begin
                        // Internal CPU cycles, WAI/STP, and unmapped banks
                        // still get paced enables. None may touch Apple I/O.
                        core_data_in_q <= 8'hFF;
                        cycle_rw_q <= core_rwb;
                        cycle_wdata_q <= core_data_out;
                        if (core_valid && native_bank_present) begin
                            native_addr_q <= {native_psram_bank, core_addr};
                            cycle_native_q <= 1'b1;
                            xstate_q <= X_RW_LOOKUP;
                        end else begin
                            xstate_q <= X_DEAD;
                        end
                    end
                    else begin
                        cycle_is_pc_q           <= core_addr_is_pc;
                        cycle_addr_q            <= core_addr;
                        cycle_wdata_q           <= core_data_out;
                        cycle_rw_q              <= core_rwb;
                        // Accelerated sessions are always an Enhanced //e,
                        // even on a II/II+ host: the fixed //e ROM drives the
                        // //e switches and the private tracker follows them,
                        // so the full MMU model always applies.
                        cycle_translate_state_q <= translate_state_from_sss(vsss);
                        cycle_xl_decoded_q      <= capture_xl_decoded_d;
                        cycle_xl_route_q        <= capture_xl_route_d;
                        cycle_video_text_q       <= vsss.sw_text;
                        cycle_video_mixed_q      <= vsss.sw_mixed;
                        cycle_video_page2_q      <= vsss.sw_page2;
                        cycle_video_hires_q      <= vsss.sw_hires;
                        cycle_video_80store_q    <= vsss.sw_80store;
                        cycle_video_80col_q      <= vsss.sw_80col;
                        cycle_video_post_main_wide_q <= post_main_wide_eff;
                        // A physical II/II+ has no //e bank-steering switches.
                        // Keep its existing immediate write-through policy.
                        cycle_video_force_active_q <=
                            overlay_capture_armed || host_is_iiplus;
                        // Snapshot slot-7 IOSEL pre-update, for the
                        // SmartPort C8-window classifier.
                        cycle_sp_iosel7_q       <= vsss.io_select[SP_SLOT];
                        // Capture raw cache entries before comparing tags.
                        // Hits still retire on the next edge; a miss takes
                        // one extra edge before the original route.
                        turbo_rdata_q           <= turbo_rdata;
                        turbo_ahead_q           <= turbo_rahead;
                        turbo_ahead_valid_q     <= turbo_rahead_valid;
                        turbo_write_phys_q      <= turbo_write_phys;
                        turbo_read_tag_q        <= turbo_read_tag;
                        turbo_write_tag_q       <= turbo_write_tag;
                        turbo_read_valid_q      <= turbo_read_valid;
                        turbo_write_valid_q     <= turbo_write_valid;
                        turbo_write_fast_q      <= turbo_write_fast;
                        // Keep low I/O-address decoding off this wide
                        // capture enable. RAM/cache accesses retain their
                        // direct route; pending video only adds an I/O wait.
                        if (video_mirror_pending && core_addr[15:12] == 4'hC)
                            xstate_q <= X_VIDEO_WAIT;
                        else
                            xstate_q <= (turbo_execute && !turbo_invalidate &&
                                         core_addr[15:12] != 4'hC) ? X_TURBO_DONE : X_ROUTE;
                    end
                end

                X_VIDEO_WAIT: begin
                    // The tuple is stable and X_ROUTE has not applied
                    // soft-switch, card or shadow side effects yet.
                    if (!video_barrier)
                        xstate_q <= X_ROUTE;
                end

                X_TURBO_DONE: begin
                    // A mode change or an external write can invalidate a
                    // parked response. Reissue from the unchanged CPU state
                    // before consuming it; no cached write has committed yet.
                    if (turbo_invalidate || core_en)
                        xstate_q <= X_CAPTURE;
                    else if (!turbo_hit)
                        xstate_q <= turbo_shadow_read ? X_MEM_CAPTURE : X_ROUTE;
                end

                X_ROUTE: begin
                    cycle_d2_native_q <= sd_disk2_native;
                    cycle_video_mirror_active_q <= route_video_mirror_active;
                    if (xl_is_bus) begin
                        // core_res_n implies the session is active, so the
                        // bus engine is running and will take the request.
                        // Private Disk II reads and SmartPort accesses are
                        // short-circuited to their cards. The //e status
                        // reads ($C011-$C01F) use tracked switch state.
                        if (sp_boot_suppress_hit) begin
                            // The accelerated ROM is performing a second
                            // cold slot scan after takeover. Disk II was the
                            // selected boot target, so make slot 7
                            // deterministically absent for this probe rather
                            // than leaking whatever is on the physical bus.
                            core_data_in_q <= 8'hFF;
                            xstate_q       <= X_DEAD;
                        end
                        else if (d2_fast_hit) begin
                            private_d2_q <= 1'b1;
                            xstate_q     <= X_SP_ISSUE;
                        end
                        else if (sp_hit) begin
                            sp_req_target_q <= sp_req_target_d;
                            private_d2_q    <= 1'b0;
                            xstate_q        <= X_SP_ISSUE;
                        end
                        else if (usb_key_access) begin
                            core_data_in_q <= {keyboard_read || usb_live_q[2], usb_code_q};
                            xstate_q <= X_DEAD;
                        end
                        else if (xl_c01x_rd) begin
                            core_data_in_q <= status_byte;
                            status_vbl_data_phase_q <=
                                (cycle_addr_q[3:0] == 4'h9) &&
                                (eff_mode == SPEED_1MHZ);
                            status_vbl_sampled_q <= 1'b0;
                            xstate_q       <= X_STATUS_DONE;
                        end
                        else if (xl_usb_private_rd || xl_usb_trigger) begin
                            // USB overrides the II+ floating-button guard.
                            // As with that private shortcut, only bit 7 is
                            // defined; ONE//e retains its scanner low bits.
                            core_data_in_q <= xl_usb_private_rd ?
                                              {usb_status_bit, 7'd0} : 8'h00;
                            xstate_q <= X_DEAD;
                        end
                        else if (xl_btn_rd) begin
                            // II/II+ host: Apple keys read "not pressed"
                            // instead of the floating game-connector level.
                            core_data_in_q <= 8'h00;
                            xstate_q       <= X_DEAD;
                        end
                        else if (sw_post_accept) begin
                            // The queue has the write. No bus wait.
                            xstate_q <= X_DEAD;
                        end
                        else begin
                            xstate_q <= X_BUS;
                        end
                    end
                    else if (xl_is_ramworks) begin
                        xstate_q <= X_RW_LOOKUP;
                    end
                    else if (!xl_shadow_valid) begin
                        /* Non-bus route with no shadow backing and RamWorks
                         * disarmed: unreachable. Serve $FF and count it. */
                        cnt_invalid_q  <= cnt_invalid_q + 32'd1;
                        core_data_in_q <= 8'hFF;
                        xstate_q       <= X_DEAD;
                    end
                    else if (xl_is_posted && (video_selected || core_post_blocked)) begin
                        xstate_q <= X_POST_STALL;
                    end
                    else begin
                        xstate_q <= X_MEM_CAPTURE;
                    end
                end

                X_RW_LOOKUP: begin
                    if (rwc_hit) begin
                        if (xl_is_write) begin
                            rwc_data_q[8*xl_lane +: 8] <= cycle_wdata_q;
                            rwc_dirty_q                <= 1'b1;
                        end
                        core_data_in_q <= rwc_data_q[8*xl_lane +: 8];
                        xstate_q <= X_RW_DONE;
                    end
                    else if (!rw_inflight_q && !rw_req_valid_q) begin
                        /* Miss: write back a dirty line first (its slot is
                         * about to be reused), then fill. */
                        if (rwc_dirty_q) begin
                            rw_req_valid_q <= 1'b1;
                            rw_req_rw_q    <= 1'b0;
                            rw_req_addr_q  <= {rwc_line_q, 3'b000};
                            xstate_q       <= X_RW_FLUSH;
                        end
                        else begin
                            rw_req_valid_q <= 1'b1;
                            rw_req_rw_q    <= 1'b1;
                            rw_req_addr_q  <= {xl_line, 3'b000};
                            xstate_q       <= X_RW_FILL;
                        end
                    end
                end

                X_RW_FLUSH: begin
                    if (rw_resp_valid) begin
                        rwc_dirty_q    <= 1'b0;
                        rw_req_valid_q <= 1'b1;
                        rw_req_rw_q    <= 1'b1;
                        rw_req_addr_q  <= {xl_line, 3'b000};
                        xstate_q       <= X_RW_FILL;
                    end
                end

                X_RW_FILL: begin
                    if (rw_resp_valid) begin
                        rwc_valid_q <= 1'b1;
                        rwc_line_q  <= xl_line;
                        if (xl_is_write) begin
                            rwc_data_q <= rw_resp_rline;
                            rwc_data_q[8*xl_lane +: 8] <= cycle_wdata_q;
                            rwc_dirty_q <= 1'b1;
                        end
                        else begin
                            rwc_data_q <= rw_resp_rline;
                        end
                        core_data_in_q <= rw_resp_rline[8*xl_lane +: 8];
                        xstate_q <= X_RW_DONE;
                    end
                end

                X_RW_DONE: begin
                    if (core_en) begin
                        xstate_q <= X_CAPTURE;
                    end
                end

                X_POST_STALL: begin
                    /* Shadow write already committed at the X_ROUTE edge;
                     * the queue push retries until accepted (mirrors the
                     * real TW's stall-on-buffer-full). */
                    if (!core_post_blocked) begin
                        xstate_q <= X_MEM_CAPTURE;
                    end
                end

                X_MEM_CAPTURE: begin
                    core_data_in_q <= shadow_a_rdata;
                    xstate_q       <= X_MEM_DONE;
                end

                X_MEM_DONE: begin
                    if (core_en) begin
                        xstate_q <= X_CAPTURE;
                    end
                end

                X_BUS: begin
                    if (cpu_reply) begin
                        /* Fully floating $C030-$C05F reads return the
                         * same-cycle scanner byte fetched from main shadow.
                         * The physical bus cycle still performed any side
                         * effect. The BRAM read was issued at data_en one
                         * fabric clock before this response is observed. */
                        if (!virtual_motherboard && keyboard_read) begin
                            core_data_in_q <= !eng_resp_rdata[7] && last_usb_q ?
                                {1'b0, usb_code_q} : {eng_resp_rdata[7], physical_code};
                        end else if (!virtual_motherboard && keyboard_clear &&
                                     (last_usb_q || usb_live_q[2])) begin
                            core_data_in_q <= {usb_live_q[2] | (!host_is_iiplus && eng_resp_rdata[7]),
                                               last_usb_q ? usb_code_q : eng_resp_rdata[6:0]};
                        end else if (cycle_usb_button_q) begin
                            // Preserve physical joystick/Apple-key input
                            // and floating low bits on hosts without the
                            // II+ forced-zero policy. USB adds pressed bits.
                            core_data_in_q <= {
                                eng_resp_rdata[7] | cycle_usb_button_value_q,
                                eng_resp_rdata[6:0]
                            };
                        end else if (virtual_motherboard &&
                            !onee_bus_data_claimed_q) begin
                            core_data_in_q <= shadow_a_rdata;
                        end else if (virtual_motherboard_floating_status_read) begin
                            core_data_in_q <= {
                                eng_resp_rdata[7], shadow_a_rdata[6:0]
                            };
                        end else if (full_floating_read) begin
                            core_data_in_q <= shadow_a_rdata;
                        end else begin
                            core_data_in_q <= eng_resp_rdata;
                        end
                        xstate_q       <= X_BUS_DONE;
                    end
                end

                X_BUS_DONE: begin
                    if (core_en) begin
                        xstate_q <= X_CAPTURE;
                    end
                end

                X_SP_ISSUE: begin
                    // The selected private-card request asserts
                    // combinationally and advances on its handshake.
                    if ((private_d2_q && d2_req_fire) ||
                        (!private_d2_q && sp_req_valid && sp_req_ready)) begin
                        xstate_q <= X_SP_WAIT;
                    end
                end

                X_SP_WAIT: begin
                    if (private_d2_q && d2_resp_valid) begin
                        core_data_in_q <= d2_resp_rdata;
                        xstate_q       <= X_SP_DONE;
                    end
                    else if (!private_d2_q && sp_resp_valid) begin
                        core_data_in_q <= sp_resp_rdata;
                        xstate_q       <= X_SP_DONE;
                    end
                end

                X_SP_DONE: begin
                    if (core_en) begin
                        private_d2_q <= 1'b0;
                        xstate_q <= X_CAPTURE;
                    end
                end

                X_STATUS_DONE: begin
                    if (core_en) begin
                        status_vbl_data_phase_q <= 1'b0;
                        status_vbl_sampled_q    <= 1'b0;
                        xstate_q <= X_CAPTURE;
                    end
                end

                X_DEAD: begin
                    if (core_en) begin
                        xstate_q <= X_CAPTURE;
                    end
                end

                default: xstate_q <= X_CAPTURE;
            endcase

            /* The scanner coordinates have advanced at phi0_tick and remain
             * stable here at the native read-data phase. pace_ok cannot
             * complete this exact-1 MHz status cycle until the following
             * fabric edge, so core_data_in_q has a full registered setup
             * interval before the W65C02 consumes it. */
            if ((xstate_q == X_STATUS_DONE) &&
                status_vbl_data_phase_q && ab_read.data_en) begin
                core_data_in_q       <= status_byte;
                status_vbl_sampled_q <= 1'b1;
            end

            /* Core dropped into reset mid-cycle (session end, ARM re-hold,
             * or Apple RES#): abandon the in-flight state. A latched bus
             * request completes in the engine and clears req_inflight_q on
             * its own; the stale response is simply ignored. */
            if (!core_res_n) begin
                xstate_q                   <= X_CAPTURE;
                private_d2_q              <= 1'b0;
                cycle_d2_native_q         <= 1'b0;
                status_vbl_data_phase_q   <= 1'b0;
                status_vbl_sampled_q      <= 1'b0;
            end
        end
    end

endmodule
