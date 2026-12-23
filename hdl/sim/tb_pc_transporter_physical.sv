`timescale 1ns / 1ps

module tb_pc_transporter_physical;
    logic clk = 0, phi0 = 0, rstn = 0, b1 = 0, iiplus = 0;
    int base_misses = 0;
    // Bench counts of the card's late-reply, served-read and ready-at-serve
    // events.
    int read_misses = 0, ram_reads = 0, ready_reads = 0;
    always @(posedge clk) begin
        if (!rstn) begin
            read_misses = 0;
            ram_reads = 0;
            ready_reads = 0;
        end else begin
            if (card.read_miss) read_misses++;
            if (card.census_read) ram_reads++;
            if (card.native_ready) ready_reads++;
        end
    end
    always #3.75 clk = !clk;
    logic [15:0] address = 16'h0800;
    logic rw = 1;
    wire [15:0] address_pins = address;
    wire rw_pin = rw;
    wire [7:0] data_pins;
    assign data_pins = !rw && phi0 ? 8'h00 : 8'hzz;
    wire high = 1'b1;
    wire dir_d;
    logic wait_allowed = 0, board_write = 0, other_wait = 0, inhibit_iostrb = 0;
    tri1 ready_pin;
    wire ready_command_n, sensed_ready, sensed_ready_fall;
    logic [15:0] sampled_address;
    wire late_sample, iosel_n, iostrb_n, selected;
    wire [7:1] claim;
    globals::AppleBus_read bus, card_bus;
    globals::AppleBus_write card_reply, bus_reply;
    globals::AppleBus_write [13:0] clients;
    globals::SoftSwitchState switches, card_switches;
    AxiSimple_if axi();
    logic rdy_low_q;
    always_ff @(posedge clk) rdy_low_q <= card_reply.assert_rdy;
    apple_bus_board pads (
        .clk, .rstn, .board_command_write(board_write),
        .board_command(b1 ? 32'hB01D0004 : 32'hB01D0007), .board_parked(1'b0),
        .rdy_drive_low(wait_allowed && bus.res && bus.dma && rdy_low_q),
        .sense_v22(ready_pin), .b1_rdy_drv_n(ready_command_n)
    );
    assign ready_pin = (b1 && !ready_command_n) || other_wait ? 1'b0 : 1'bz;

    // The card is in connector slot 7 and serves virtual slot 5.
    wire c8_strobe = address[15:11] == 5'h19 &&
                     !switches.sw_intcxrom && !switches.c8_internal_rom;
    apple_bus_wrapper #(.EXTERNAL_BOARD_PADS(1'b1)) wrapper (
        .clk, .rstn, .physical_bus_isolate(1'b0), .dbg_clear(1'b0),
        .inh_allowed(1'b1), .physical_slave_select_ok(selected), .physical_irq_allowed(1'b1),
        .gs_m2_qualify(1'b0), .m2sel_active_high(1'b0), .host_is_iiplus(iiplus),
        .iiplus_dma_refresh_active(1'b0), .board_b1_valid(b1), .board_is_b1(b1),
        .apple_iosel_n_pin(!(address[15:8] == 8'hC7 && !switches.sw_intcxrom)),
        .apple_iostrb_n_pin(!c8_strobe || inhibit_iostrb), .apple_dma_in_pin(1'b1),
        .apple_irq_sense_n(1'b1), .apple_dma_sense_n(1'b1), .apple_inh_sense_n(1'b1),
        .apple_data_pin(data_pins), .apple_addr_pin(address_pins), .apple_rw_pin(rw_pin),
        .apple_phi0_pin(phi0), .apple_m2sel_pin(1'b1), .apple_m2b0_pin(1'b1),
        .apple_devsel_n_pin(1'b1), .apple_res_pin(high), .apple_rdy_pin(ready_pin),
        .sampled_rdy_n(sensed_ready), .sampled_rdy_fall_n(sensed_ready_fall),
        .apple_nmi_pin(high), .tini_5v_pin(1'b1), .tini_data_dir_pin(dir_d),
        .sampled_iosel_n(iosel_n), .sampled_iostrb_n(iostrb_n),
        .sample_addr(sampled_address), .sample_late_en(late_sample),
        .ab_read(bus), .ab_write(bus_reply)
    );
    soft_switch_manager ssm (
        .clk, .rstn, .ramworks_en(1'b0), .ramworks_16mb(1'b0), .iigs_profile(1'b0),
        .iigs_bootstrap_slot7(1'b0), .iigs_boot_mask(8'h00), .iigs_boot_mask_valid(1'b0),
        .iigs_native_video(1'b0), .iigs_bank_latch(1'b0), .ab_read(bus), .sss(switches)
    );
    apple_b1_slot_decode slots (
        .clk, .board_b1(b1), .enabled(b1), .apple_reset_n(bus.res),
        .sample_en(late_sample && bus.cycle_valid), .address(sampled_address),
        .iosel_n, .iostrb_n, .devsel_n(1'b1),
        .internal_cn(switches.sw_intcxrom || (sampled_address[10:8] == 3 && !switches.sw_slotc3rom)),
        .internal_c8(switches.sw_intcxrom || switches.c8_internal_rom), .virtual_slots(7'h10),
        .expansion_claim(switches.io_select[7:1]), .slot_expansion_claim(claim), .selected
    );
    always_comb begin
        card_switches = switches;
        card_switches.io_select = {claim, 1'b0};
        card_bus = bus;
        card_bus.serve_en = bus.serve_en && selected;
        card_bus.data_en = bus.data_en && selected;
        clients = '0;
        clients[7] = card_reply;
    end
    apple_bus_write_arbiter #(.NUM_CLIENTS(14), .FAST_DATA_CLIENT(2), .FAST_ADDR_CLIENT(11)) arb (
        .inh_allowed(1'b1), .client_writes(clients), .ab_write(bus_reply)
    );

    logic request, reply = 0, pending = 0;
    int delay_clocks = 0, remaining = 0, read_requests = 0;
    // -1: the RAM replies delay_clocks after the serve. Otherwise it
    // replies this many clocks after the request, which can be before it.
    int request_delay = -1;
    pc_transporter_card card (
        .clk, .rstn, .ab_read(card_bus), .sss(card_switches), .card_enabled(1'b1),
        .virtual_bus(1'b0), .slot_assign(3'd5), .as_common('0),
        .native_wait_allowed(wait_allowed), .native_rdy_n(sensed_ready), .native_serve_tick(bus.serve_en),
        .native_phi0(bus.phi0), .native_rdy_fall_n(sensed_ready_fall),
        .as_client(axi), .mem_req_valid(request), .mem_req_ready(1'b1),
        .mem_rsp_valid(reply), .mem_rsp_rdata({8{8'hD4}}), .mem_rsp_error(1'b0),
        .ab_write(card_reply)
    );
    always @(posedge clk) begin
        reply <= 0;
        if (request) begin
            pending <= 1;
            read_requests <= read_requests + 1;
        end
        if (request && request_delay >= 0) begin
            remaining <= request_delay;
        end else if (request_delay < 0 && card.apple_serve &&
                     (card_bus.addr == 16'hCF04 || card_bus.addr == 16'hCF03) &&
                     card_switches.io_select[5]) begin
            if (!pending) $fatal(1, "Revision B1=%b failed to prefetch CF04", b1);
            remaining <= delay_clocks;
        end else if (remaining > 0) begin
            remaining <= remaining - 1;
            if (remaining == 1) begin
                reply <= 1;
                pending <= 0;
            end
        end
    end

    // Apple needs the reply valid at the slot 117 ns before PHI0 falls on a
    // II+ and 62 ns on a //e. Hold every host to the II+ figure, plus an
    // allowance for the FPGA output and the level translator.
    localparam real DATA_SETUP_NS = 117.0, PAD_ALLOW_NS = 20.0;
    localparam real DATA_CHECK_NS = 490.0 - DATA_SETUP_NS - PAD_ALLOW_NS;

    task automatic cycle(input logic [15:0] addr, input bit read_cycle,
                         input bit expect_drive, input logic [7:0] expected = 0);
        address = addr;
        rw = read_cycle;
        #490 phi0 = 1;
        #(DATA_CHECK_NS);
        if (dir_d !== expect_drive || (expect_drive && data_pins !== expected))
            $fatal(1, "B1=%b II+=%b addr=%04x dir=%b data=%02x expected dir=%b data=%02x at the II+ deadline",
                   b1, iiplus, addr, dir_d, data_pins, expect_drive, expected);
        #(485.0 - DATA_CHECK_NS);
        if (dir_d !== expect_drive || (expect_drive && data_pins !== expected))
            $fatal(1, "B1=%b changed reply before PHI0 fell at %04x", b1, addr);
        #5 phi0 = 0;
        #0.001;
        if (!iiplus && dir_d !== 1'b0) $fatal(1, "Read drive survived the raw PHI0 fall");
    endtask

    // RDY rules for the model CPU, measured from the slot PHI0 fall.
    // Apple IIe Technical Note #4, Table 1: on the II+ (6502) and the
    // original //e (6502A) RDY must not change in the last 200 ns of PHI2,
    // on release as well as on assert. PHI2 trails PHI0 by up to 70 ns, so
    // the line must also hold that long after the PHI0 fall. A 5 V W65C02S
    // wants 10 ns each side of the fall. A test may move RDY only outside
    // the window of the CPU it models, and so may the card.
    real cpu_setup_ns = 200.0, cpu_hold_ns = 70.0;
    // Time allowed for the board driver and the pull-up to bring RDY high
    // after the FPGA pin lets go. Not measured.
    localparam real RDY_RISE_ALLOW_NS = 100.0;

    // The motherboard repeats the address while RDY is low. Another card
    // holds RDY for external_cycles cycles and lets go release_ns after the
    // fall that ends the last of them (negative: before that fall). The
    // card must take the read in the cycle the CPU takes it, and only then.
    // want_cycles 0 accepts any held read of two cycles or more.
    task automatic native_read(input int latency, input int external_cycles,
                               input bit expect_byte, input real release_ns = 100.0,
                               input real high_ns = 490.0, input int want_cycles = 0,
                               output int took_cycles);
        int requests_before, cycles;
        logic [23:0] pointer_before;
        bit completed, data_ok;
        logic rdy_early, rdy_setup;
        realtime rise;
        if (release_ns > -cpu_setup_ns && release_ns < cpu_hold_ns)
            $fatal(1, "Test moves RDY inside the CPU's sample window");
        requests_before = read_requests;
        pointer_before = card.pointer_q;
        delay_clocks = latency;
        address = 16'hCF03;
        rw = 1;
        cycles = 0;
        completed = 0;
        other_wait = external_cycles > 0;
        while (!completed && cycles < 12) begin
            if (cycles == 0) #435;
            else #(470.0 - cpu_hold_ns);
            if (cycles == 0 && ready_pin !== 1'b0) $fatal(1, "RDY not asserted in PHI1");
            #20 phi0 = 1;
            rise = $realtime;
            if (other_wait && cycles == external_cycles - 1)
                fork
                    #(high_ns + release_ns) other_wait = 0;
                join_none
            // The line as the CPU needs it: high early enough to rise, then
            // steady through the CPU's window. The byte must meet the II+
            // deadline in the cycle the CPU takes it.
            #(high_ns - 200.0 - RDY_RISE_ALLOW_NS);
            rdy_early = ready_pin;
            if (cpu_setup_ns > DATA_SETUP_NS + PAD_ALLOW_NS) begin
                #(rise + high_ns - cpu_setup_ns - $realtime);
                rdy_setup = ready_pin;
                #(rise + high_ns - DATA_SETUP_NS - PAD_ALLOW_NS - $realtime);
                data_ok = dir_d === 1'b1 && data_pins === 8'hD4;
            end else begin
                #(rise + high_ns - DATA_SETUP_NS - PAD_ALLOW_NS - $realtime);
                data_ok = dir_d === 1'b1 && data_pins === 8'hD4;
                #(rise + high_ns - cpu_setup_ns - $realtime);
                rdy_setup = ready_pin;
            end
            #(rise + high_ns - 0.001 - $realtime);
            if (ready_pin !== rdy_setup)
                $fatal(1, "RDY moved inside the CPU's setup window (cycle %0d, II+=%b, B1=%b)",
                       cycles, iiplus, b1);
            if (ready_pin === 1'b1) begin
                completed = 1;
                if (dir_d !== expect_byte || (expect_byte && data_pins !== 8'hD4))
                    $fatal(1, "Native completion drove incorrect data, board B1=%b", b1);
                if (expect_byte && !data_ok)
                    $fatal(1, "Held read byte missed the II+ data deadline");
                // A release by this card needs time to rise. Another card's
                // release is that card's affair.
                if (external_cycles == 0 && rdy_early !== 1'b1)
                    $fatal(1, "RDY released too late in the cycle to rise in time");
            end
            #0.001 phi0 = 0;
            #0.001;
            // The II+ wrapper holds the byte a few clocks for the 6502.
            if (!iiplus && dir_d !== 1'b0) $fatal(1, "Data drive persisted across falling PHI0");
            #(cpu_hold_ns - 1.0);
            if (ready_pin !== (completed ? 1'b1 : 1'b0) && !(other_wait === 1'b0 && external_cycles > 0))
                $fatal(1, "RDY moved inside the CPU's hold window (cycle %0d)", cycles);
            if (dir_d !== 1'b0) $fatal(1, "Data drive lasted into PHI1");
            // The commit of an accepted read lands by here. A cycle the
            // CPU repeated must leave the pointer alone.
            #(80.0 - cpu_hold_ns + 1.0 > 0.0 ? 80.0 - cpu_hold_ns + 1.0 : 0.001);
            if (!completed && card.pointer_q !== pointer_before)
                $fatal(1, "CF03 incremented on a cycle the CPU repeated (cycle %0d, release %0.1f, high %0.0f)",
                       cycles, release_ns, high_ns);
            cycles++;
        end
        took_cycles = cycles;
        if (!completed) $fatal(1, "CPU never completed the held read");
        if (want_cycles == 0 ? cycles < 2 : (want_cycles > 0 && cycles != want_cycles))
            $fatal(1, "Held read took %0d cycles, wanted %0d (II+=%b, B1=%b)",
                   cycles, want_cycles, iiplus, b1);
        // The commit follows the fall by the synchronizer and three clocks
        // of steady PHI0 low. This is still the next address's PHI1.
        if (card.pointer_q !== pointer_before + 1'b1)
            $fatal(1, "CF03 moved by %0d on an accepted read (release %0.1f, high %0.0f, B1=%b)",
                   card.pointer_q - pointer_before, release_ns, high_ns, b1);
        if (read_requests != requests_before + 1)
            $fatal(1, "Lost or repeated DDR transaction on native wait");
        if (other_wait) $fatal(1, "Test left the other card on RDY");
    endtask

    int took;

    initial begin
        axi.awvalid = 0;
        // Both boards as a //e, then both as a II+. The card treats them
        // alike; the wrapper's II+ read hold is the one difference here.
        for (int revision = 0; revision < 4; revision++) begin
            b1 = revision[0];
            iiplus = revision[1];
            rstn = 0;
            repeat (8) @(negedge clk);
            rstn = 1;
            wait_allowed = 0;
            board_write = 1;
            repeat (2) @(negedge clk);
            board_write = 0;
            repeat (4) cycle(16'h0800, 1, 0);
            cycle(16'hC700, 1, 0);
            cycle(16'hCFFF, 1, 0);
            cycle(16'hC5F5, 1, 1, 8'hAE);
            cycle(16'hC007, 0, 0);
            cycle(16'hC100, 1, 0);
            cycle(16'hC213, 1, 0);
            cycle(16'hCE00, 1, 0);
            cycle(16'hC006, 0, 0);
            // No RDY hold yet: the fixed window applies, the same on both
            // hosts. Its last reply must meet the II+ deadline at the pins,
            // on every FPGA clock phase.
            for (int phase = 0; phase < 6; phase++) begin
                #(1.25 * phase);
                delay_clocks = 23;
                cycle(16'hCF04, 1, 1, 8'hD4);
                if (read_misses !== phase || card.read_miss_seen_q !== (phase != 0))
                    $fatal(1, "Timely read counted late");
                delay_clocks = 24;
                cycle(16'hCF04, 1, 0);
                if (read_misses !== phase + 1 || !card.read_miss_seen_q)
                    $fatal(1, "Late physical reply went uncounted");
            end
            base_misses = read_misses;
            wait_allowed = 1;
            native_read(2, 0, 1, 100.0, 490.0, 0, took);
            // Consecutive CF03 reads have the same address but must issue
            // separate RAM requests and consume consecutive pointer bytes.
            native_read(190, 0, 1, 100.0, 490.0, 0, took);
            // Every held read has one serve.
            begin
                int reads0;
                reads0 = ram_reads;
                native_read(28, 0, 1, 100.0, 490.0, 0, took);
                native_read(8, 0, 1, 100.0, 490.0, 0, took);
                native_read(40, 0, 1, 100.0, 490.0, 0, took);
                if (ram_reads !== reads0 + 3) $fatal(1, "A held read was lost or served twice");
                if (ready_reads !== 0) $fatal(1, "A late reply showed as ready at serve");
            end
            native_read(42, 4, 1, 100.0, 490.0, 0, took);
            // One increment for each read the CPU accepts: every FPGA clock
            // phase, the normal and the long PHI0, and another card that
            // releases RDY just before and just after the CPU's window.
            // A II+ has a 6502 and an original //e a 6502A: Apple's 200 ns
            // rule. A //e may also hold a W65C02S, with its 10 ns window.
            for (int model = 0; model < (iiplus ? 1 : 2); model++) begin
                cpu_setup_ns = model ? 10.0 : 200.0;
                cpu_hold_ns = model ? 10.0 : 70.0;
                for (int phase = 0; phase < 6; phase++) begin
                    for (int wide = 0; wide < 2; wide++) begin
                        #(1.25 * phase);
                        native_read(42, 3, 1, -(cpu_setup_ns + 2.0), wide ? 630.0 : 490.0, 0, took);
                        native_read(42, 3, 1, cpu_hold_ns + 2.0, wide ? 630.0 : 490.0, 0, took);
                        native_read(42, 1, 1, cpu_hold_ns + 2.0, wide ? 630.0 : 490.0, 0, took);
                        native_read(2, 0, 1, 100.0, wide ? 630.0 : 490.0, 0, took);
                    end
                end
            end
            cpu_setup_ns = 200.0;
            cpu_hold_ns = 70.0;
            // Same-cycle release. Sweep the RAM reply across the card's
            // cutoff, the late address sample. A reply before it finishes
            // in one cycle; one clock later repeats the cycle. Each takes
            // one byte. Then the same early reply with another card on RDY.
            for (int phase = 0; phase < 6; phase++) begin
                int last_fast, first_slow;
                last_fast = -1;
                first_slow = -1;
                #(1.25 * phase);
                for (int n = 20; n <= 80; n++) begin
                    request_delay = n;
                    native_read(0, 0, 1, 100.0, 490.0, -1, took);
                    if (took == 1) begin
                        if (first_slow >= 0) $fatal(1, "Reply %0d finished in one cycle after %0d did not", n, first_slow);
                        last_fast = n;
                    end else if (took == 2) begin
                        if (first_slow < 0) first_slow = n;
                    end else $fatal(1, "Reply %0d took %0d cycles", n, took);
                end
                if (last_fast < 0 || first_slow != last_fast + 1)
                    $fatal(1, "No one-clock cutoff: last fast %0d, first slow %0d", last_fast, first_slow);
                request_delay = 20;
                native_read(0, 2, 1, cpu_hold_ns + 2.0, 490.0, 3, took);
                native_read(0, 1, 1, -(cpu_setup_ns + 2.0), 490.0, 1, took);
                request_delay = -1;
            end
            if (read_misses !== base_misses) $fatal(1, "Held reads counted as failures");
            native_read(600, 0, 0, 100.0, 490.0, 0, took);
            if (read_misses !== base_misses + 1) $fatal(1, "Unresponsive backend escaped deadline");
            cycle(16'h0800, 1, 0);
            if (b1) begin
                // This cycle starts with a valid C8 owner. With no IOSTRB
                // on the final sample, the speculative hold must be gone
                // before the CPU samples data and RDY.
                logic [23:0] saved_pointer;
                saved_pointer = card.pointer_q;
                inhibit_iostrb = 1;
                address = 16'hCF03;
                #470;
                if (ready_pin !== 1'b0) $fatal(1, "Missing early RDY on denied read");
                #20 phi0 = 1;
                #400;
                if (ready_pin !== 1'b1 || dir_d !== 1'b0 || card.pointer_q != saved_pointer)
                    $fatal(1, "Denied IOSTRB held RDY, drove data or changed CF03");
                #90 phi0 = 0;
                inhibit_iostrb = 0;
            end
            cycle(16'hCFFF, 1, 0);
            cycle(16'hCF04, 1, 0);
            if (ready_pin !== 1'b1) $fatal(1, "Unselected C8 held the motherboard");
        end
        $display("PC TRANSPORTER PHYSICAL A3 AND B1 PASS, //e and II+");
        $finish;
    end
endmodule
