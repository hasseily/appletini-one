`timescale 1ns / 1ps
/* IIgs DMA probe on a B1, checked at the pads against a model of the
 * IIgs side: a 980 ns PHI0, a pulled-up /DMA line, motherboard address
 * buffers that float 30 ns after /DMA falls, and read data that turns up
 * 125 ns before PHI0 falls.
 *
 * Limits come from IIgs Technical Note 68 and the Hardware Reference,
 * Table 8-11: /DMA low and high within 100 ns of PHI0 falling, the
 * address stable 300 ns before PHI0 rises and held 10 ns after it falls. */
module tb_apple_gs_dma_probe;
    logic clk = 0;
    always #3.75 clk = !clk;
    logic phi0 = 0;
    tri1 rw;
    logic stretch_write = 0;
    logic dip = 0;
    int dip_ns = 0;
    bit short_scc_low = 0;
    wire gs_phi0;
    logic rstn = 0, b1_valid = 1, gs_allowed = 0, inh_allowed = 0;
    logic grant = 1;
    logic go = 0;
    logic scratch = 0, drop_write = 0, slow_bank = 0, skip_sample = 0;
    logic boot_mode = 0, boot_run = 0;
    wire scc_timing = boot_mode && boot_run;
    logic virtual_disk_spinning = 0;
    wire scratch_cycle, write_attempted;
    logic [2:0] diag = 0;
    wire [2:0] active_mode;
    wire [7:0] scratch_data, cpu_reads;
    logic [7:0] region [0:23];
    logic [7:0] aux_region [0:23];
    logic bank = 0, ignore_bank = 0, stop_cpu = 0, corrupt_fetch = 0;
    logic cclk = 0;
    always #5 cclk = !cclk;
    wire cpu_run, cpu_valid, cpu_ack, cpu_rw, cpu_vpa, cpu_vda, cpu_active;
    wire [23:0] cpu_bus_addr;
    wire [7:0] cpu_wdata, cpu_rdata;
    logic [31:0] command;
    wire command_valid;
    wire [2:0] command_mode;
    gs_probe_command decoder (.word(command), .valid(command_valid), .mode(command_mode));
    logic [7:0] marker [0:8];
    int writes = 0, windows = 0;
    realtime earliest_drive = 1000, shortest_hold = 1000, longest_hold = 0;
    realtime latest_write = 0;
    logic [15:0] start_addr = 16'hBFFE;
    logic [5:0] count = 6'd4;
    logic [4:0] read_index = '0;
    wire busy, done;
    wire [2:0] error;
    wire [5:0] done_count;
    wire [9:0] read_sample;
    wire [1:0] fail_reason;
    int sweep_read = -1;
    int read_high_ns = 490;
    bit sampled_before_fall, sampled_on_fall;

    always begin
        #(short_scc_low ? 480 : 490) phi0 = 1;
        if (stretch_write && !rw) #140;
        if (sweep_read >= 0 && probe.state_q == probe.CPU_READ && int'(cpu_reads) == sweep_read)
            #(read_high_ns) phi0 = 0;
        else #490 phi0 = 0;
    end

    tri1 [15:0] addr;
    tri1 [7:0] data;
    wire dma_low, dmao_en, a3_dma_low, inh_low, addr_dir, data_dir, data_tick;
    wire pin_inh, pin_res, pin_irq, pin_rdy, pin_dma, pin_nmi;
    pullup (pin_res);

    // Only the B1 sees the disturbance. The memory model and all pad
    // setup/hold checks still use the real motherboard clock.
    always @(posedge phi0) if (dip_ns != 0 && addr_dir) begin
        #(dip_ns) dip = 1;
        #7.5 dip = 0;
    end
    // A stray rise 17 ns before an SCC write must not enable the pins.
    always @(negedge phi0) if (scc_timing) begin
        #(short_scc_low ? 463 : 473);
        if (addr_dir && !rw) begin
            dip = 1;
            #5 dip = 0;
        end
    end

    // /DMA: open collector with a pull-up. Fast fall, slow rise.
    logic dma_n = 1;
    always @(dma_low) if (dma_low) dma_n <= #5 1'b0; else dma_n <= #40 1'b1;
    // Motherboard buffers: off 30 ns after /DMA low, on again as it rises.
    logic mb_drive = 1;
    always @(dma_n) if (!dma_n) mb_drive <= #30 1'b0; else mb_drive <= #1 1'b1;
    logic [15:0] cpu_addr = 16'h1234;
    logic host_rw = 1, inject_float = 0;
    wire [31:0] ghost;
    assign addr = mb_drive ? cpu_addr : (inject_float ? 16'h0123 : 16'hzzzz);
    assign rw = mb_drive ? host_rw : (inject_float ? 1'b0 : 1'bz);
    logic data_drive = 0;
    always @(posedge phi0) if (rw) data_drive <= #365 1'b1;
    always @(negedge phi0) data_drive <= #30 1'b0;
    // End the SCC reply between the new and ordinary read samples.
    always @(posedge phi0) if (scc_timing && rw) data_drive <= #470 1'b0;
    wire in_marker = addr >= 16'h0340 && addr <= 16'h0348;
    wire in_region = addr >= 16'h22F8 && addr <= 16'h230F;
    wire [7:0] mem_byte = in_marker ? (bank ? (8'hE0 | addr[3:0]) : marker[addr[3:0]]) :
        in_region ? ((bank ? aux_region[addr - 16'h22F8] : region[addr - 16'h22F8]) ^
                     (corrupt_fetch && cpu_run ? 1 : 0)) :
        addr[7:0] ^ addr[15:8] ^ 8'h5A;
    assign data = data_drive ? mem_byte : 8'hzz;
    wire m2sel_n = !slow_bank && !(addr[15:12] == 4'hC);

    globals::AppleBus_read ab_read, dma_read;
    always_comb begin
        dma_read = ab_read;
        dma_read.phi0 = gs_phi0;
    end
    globals::AppleBus_write normal_write;
    vtw_core_top accelerator (
        .clk(clk), .rstn(rstn), .cpu_clock_source(cclk),
        .enable(1'b0), .core_run(1'b0), .cpu_65c02(1'b0), .virtual_motherboard(1'b0),
        .pause(1'b0), .assert_apple_res(1'b0), .host_is_iiplus(1'b0),
        .ab_read(ab_read), .ab_write(normal_write),
        .gs_test_run(cpu_run && gs_allowed && !stop_cpu),
        .gs_test_valid(cpu_valid), .gs_test_addr(cpu_bus_addr), .gs_test_wdata(cpu_wdata),
        .gs_test_rw(cpu_rw), .gs_test_vda(cpu_vda), .gs_test_vpa(cpu_vpa),
        .gs_test_active(cpu_active), .gs_test_ack(cpu_ack), .gs_test_rdata(cpu_rdata)
    );
    always @(posedge clk) if (cpu_run) begin
        if (probe.state_q == probe.CPU_READ && int'(cpu_reads) == sweep_read) begin
            if (probe.phi0_fell) sampled_on_fall = data_tick;
            else if (data_tick) sampled_before_fall = 1;
        end
        if (normal_write.assert_dma || normal_write.wr_addr_rw_en || normal_write.wr_dma_data_en)
            $fatal(1, "regular vTW engine active during probe");
        if (probe.phi0_fell && cpu_valid)
            $display("CPU rw=%b vpa=%b vda=%b addr=%h data=%h", cpu_rw, cpu_vpa, cpu_vda, cpu_bus_addr, cpu_wdata);
    end
    globals::AppleBus_write probe_write, legacy_write, merged_write, test_write;
    // Model a faulty master that holds /DMA but fails to park the bus.
    always_comb begin
        test_write = probe_write;
        if (inject_float) test_write.assert_dma = 1;
    end
    apple_gs_dma_probe probe (
        .clk(clk), .rstn(rstn), .allowed(gs_allowed), .ab_read(dma_read),
        .virtual_disk_spinning,
        .data_tick(data_tick && !(skip_sample && addr == 16'h0347)),
        .ab_write(probe_write), .go(go), .mode(scratch ? 3'd1 : diag),
        .active_mode(active_mode), .scratch_data(scratch_data),
        .cpu_run(cpu_run), .cpu_valid(cpu_valid), .cpu_rw(cpu_rw), .cpu_reads(cpu_reads),
        .cpu_addr(cpu_bus_addr), .cpu_wdata(cpu_wdata), .cpu_vpa(cpu_vpa),
        .cpu_vda(cpu_vda), .cpu_active(cpu_active), .cpu_ack(cpu_ack), .cpu_rdata(cpu_rdata),
        .scratch_cycle(scratch_cycle), .write_attempted(write_attempted),
        .start_addr(start_addr), .count(count), .busy(busy), .done(done),
        .error(error), .done_count(done_count), .read_index(read_index),
        .read_sample(read_sample), .fail_reason(fail_reason)
    );
    apple_bus_write_arbiter #(.NUM_CLIENTS(2), .GS_MASTER_CLIENT(1)) arbiter (
        .gs_scratch_cycle(scratch_cycle),
        .inh_allowed(inh_allowed), .gs_master_allowed(gs_allowed),
        .client_writes({test_write, legacy_write}), .ab_write(merged_write)
    );
    apple_bus_wrapper #(
        .EXTERNAL_BOARD_PADS(1'b1), .SEPARATE_ADDR_REQUESTS(1'b1)
    ) wrapper (
        .pad_legacy_request(legacy_write.wr_addr_rw_en && inh_allowed),
        .pad_gs_request(test_write.wr_addr_rw_en && (inh_allowed || gs_allowed)),
        .gs_scratch_data(scratch_data), .gs_mode(boot_mode ? 3'd7 : active_mode),
        .gs_boot_write(boot_mode && boot_run && scratch_cycle),
        .gs_scc_cycle(scc_timing),
        .gs_scratch_cycle(scratch_cycle),
        .clk(clk), .rstn(rstn), .physical_bus_isolate(1'b0), .dbg_clear(1'b0),
        .data_tick_out(data_tick), .dbg_ghost_write(ghost),
        .inh_allowed(inh_allowed), .gs_master_allowed(gs_allowed),
        .physical_slave_select_ok(1'b1), .physical_irq_allowed(1'b0),
        .gs_m2_qualify(1'b1), .m2sel_active_high(1'b0), .host_is_iiplus(1'b0),
        .iiplus_dma_refresh_active(1'b0), .board_b1_valid(b1_valid), .board_is_b1(1'b1),
        .apple_iosel_n_pin(1'b1), .apple_iostrb_n_pin(1'b1), .apple_dma_in_pin(grant),
        // On B1 the /DMA sense is V19 and the IRQ sense is U22.
        .apple_irq_sense_n(dma_n), .apple_dma_sense_n(1'b1), .apple_inh_sense_n(1'b1),
        .apple_dma_drive_low(a3_dma_low), .apple_inh_drive_low(inh_low),
        .b1_dma_pin_drive_low(dma_low), .b1_dmao_enable(dmao_en),
        .apple_data_pin(data), .apple_addr_pin(addr), .apple_rw_pin(rw),
        .apple_phi0_pin(phi0 ^ dip), .gs_phi0(gs_phi0), .apple_m2sel_pin(m2sel_n), .apple_m2b0_pin(1'b1),
        .apple_devsel_n_pin(1'b1), .apple_inh_pin(pin_inh), .apple_res_pin(pin_res),
        .apple_irq_pin(pin_irq), .apple_rdy_pin(pin_rdy), .apple_dma_pin(pin_dma),
        .apple_nmi_pin(pin_nmi), .tini_5v_pin(1'b0),
        .tini_addr_dir_pin(addr_dir), .tini_data_dir_pin(data_dir),
        .ab_read(ab_read), .ab_write(merged_write)
    );

    // ---- Checks that hold at every moment ----
    realtime t_fall = 0, t_rise = 0, t_dma_low = 0, t_dmao_off = 0, t_addr_chg = 0;
    realtime worst_dma_low = 0, worst_dma_high = 0, worst_addr_on = 0, least_setup = 1000;
    logic expect_abort = 0;
    logic [15:0] addr_at_rise;
    logic [15:0] seen [0:15];
    int seen_count = 0;
    always @(negedge phi0) t_fall = $realtime;
    always @(posedge phi0) t_rise = $realtime;
    always @(addr) t_addr_chg = $realtime;
    always @(negedge dmao_en) t_dmao_off = $realtime;
    always @(posedge dmao_en)
        if (rstn && (dma_n !== 1'b1 || dma_low))
            $fatal(1, "grant passed on before /DMA read high");
    always @(posedge dma_low) begin
        t_dma_low = $realtime;
        if (dmao_en || t_dma_low - t_dmao_off < 30.0)
            $fatal(1, "/DMA asserted %0.1f ns after the grant block", t_dma_low - t_dmao_off);
        if (!grant) $fatal(1, "/DMA asserted without the grant");
        if (t_dma_low - t_fall > 100.0)
            $fatal(1, "/DMA low %0.1f ns after PHI0 fell", t_dma_low - t_fall);
        if (t_dma_low - t_fall > worst_dma_low) worst_dma_low = t_dma_low - t_fall;
    end
    always @(negedge dma_low) if (rstn && !expect_abort) begin
        if ($realtime - t_fall > 100.0 || phi0)
            $fatal(1, "/DMA released %0.1f ns after PHI0 fell", $realtime - t_fall);
        if ($realtime - t_fall > worst_dma_high) worst_dma_high = $realtime - t_fall;
    end
    always @(addr_dir or mb_drive)
        if (addr_dir === 1'b1 && mb_drive)
            $fatal(1, "card and motherboard both drive the address bus");
    always @(posedge addr_dir) begin
        if (dma_n !== 1'b0) $fatal(1, "address driven without /DMA low");
        if ($realtime - t_fall > 120.0) $fatal(1, "first address later than 120 ns");
        if ($realtime - t_fall > worst_addr_on) worst_addr_on = $realtime - t_fall;
    end
    always @(negedge addr_dir) if (rstn && !expect_abort) begin
        if (phi0 || $realtime - t_fall < 10.0)
            $fatal(1, "address released before its hold time");
    end
    function automatic bit legal_write;
        return (scratch && addr == 16'h0344) ||
               (diag == 2 && addr >= 16'h22FC && addr <= 16'h230B) ||
               (diag == 3 && addr == 16'hC037) ||
               (diag == 5 && addr == 16'h230B) ||
               (diag == 6 && (addr == 16'hC037 || (bank && addr == 16'h230B) ||
                              (!bank && addr == 16'h230C)));
    endfunction
    always @(rw or addr_dir) if (addr_dir === 1'b1 && rw !== 1'b1 && !expect_abort)
        if (!legal_write() || !scratch_cycle || phi0)
            $fatal(1, "unexpected write at %h", addr);
    always @(a3_dma_low or inh_low)
        if (a3_dma_low === 1'b1 || inh_low === 1'b1)
            $fatal(1, "A3 /DMA or INH driver enabled");
    // Budget 7 ns for PHI0 in and 17 ns for the B1 data path out.
    // Sample at an early /CAS deadline, independent of PHI0 stretching.
    localparam realtime B1_DELAY = 24.0;
    wire #(B1_DELAY) slot_drive = data_dir;
    wire [7:0] #(B1_DELAY) slot_data = data;
    logic [7:0] cas_byte;
    always @(posedge phi0) if (addr_dir && !rw) begin
        // Allow 12 ns through UF2 and 10 ns setup to a modeled /WR
        // at 50 ns (55 ns with the shortest legal PHI0 low).
        #(scc_timing ? (short_scc_low ? 33 : 28) : 100);
        if (!expect_abort) begin
            if (slot_drive !== 1'b1 || $isunknown(slot_data) || slot_data !== scratch_data)
                $fatal(1, "missed write setup at %h: expected %h got %h", addr, scratch_data, slot_data);
            cas_byte = slot_data;
        end
    end
    always @(posedge data_dir) begin
        if (!legal_write() || !scratch_cycle || !phi0 || !addr_dir || !dma_low ||
            rw !== 0 || data_drive ||
            (!scc_timing && $realtime - t_rise < 30))
            $fatal(1, "unsafe data drive at %h", addr);
        if ($realtime - t_rise < earliest_drive) earliest_drive = $realtime - t_rise;
        if ($realtime - t_rise + B1_DELAY > latest_write) latest_write = $realtime - t_rise + B1_DELAY;
        windows++;
    end
    // Allow seven fabric clocks from the slot edge through the input
    // synchronizer and majority filter. Keep the 10 ns hold check.
    always @(negedge data_dir) if (rstn && !expect_abort) begin
        if (phi0 || $realtime - t_fall < 10 || $realtime - t_fall > 52.5)
            $fatal(1, "write hold %0.1f ns", $realtime - t_fall);
        if ($realtime - t_fall < shortest_hold) shortest_hold = $realtime - t_fall;
        if ($realtime - t_fall > longest_hold) longest_hold = $realtime - t_fall;
    end
    always @(negedge phi0) if (addr_dir && !rw) begin
        logic [7:0] held;
        held = cas_byte;
        if (!legal_write() || !data_dir || $isunknown(data) || data !== held)
            $fatal(1, "bad write %h=%h", addr, data);
        writes++;
        if (diag == 3 || (diag == 6 && addr == 16'hC037)) begin
            if (data > 1) $fatal(1, "invalid bank");
            if (!ignore_bank) bank = data[0];
        end else if (diag == 6) begin
            if (bank) aux_region[19] = data;
            else region[20] = data;
        end else if (diag == 2 || diag == 5) begin
            if (data !== ~region[addr-16'h22F8]) $fatal(1, "incorrect payload at %h", addr);
            if (!drop_write) region[addr-16'h22F8] = data;
        end else begin
            if (data !== 8'hA5) $fatal(1, "wrong scratch byte");
            if (!drop_write) marker[4] = data;
        end
        #10;
        if (data !== held || !data_dir || rw) $fatal(1, "short data/RW hold");
    end
    always @(posedge phi0) if (addr_dir) begin
        addr_at_rise = addr;
        // 370 ns of setup is the note's 120 ns after PHI0 falling.
        if ($realtime - t_addr_chg < 370.0)
            $fatal(1, "address valid only %0.1f ns before PHI0 rose", $realtime - t_addr_chg);
        if ($realtime - t_addr_chg < least_setup) least_setup = $realtime - t_addr_chg;
    end
    always @(addr) if (addr_dir === 1'b1 && phi0 && !expect_abort)
        $fatal(1, "address changed while PHI0 was high");
    always @(negedge phi0) if (addr_dir) begin
        #10;
        if (!expect_abort && (addr !== addr_at_rise || !addr_dir))
            $fatal(1, "address not held 10 ns past PHI0 falling");
        seen[seen_count[3:0]] = addr_at_rise;
        seen_count++;
    end

    task automatic start(input logic [15:0] a, input logic [5:0] n);
        @(negedge clk);
        start_addr = a; count = n; go = 1;
        @(negedge clk);
        go = 0;
    endtask
    task automatic finish;
        int guard = 0;
        @(negedge clk);
        while (!done) begin
            @(negedge clk);
            if (++guard > 400000) $fatal(1, "probe never finished");
        end
    endtask
    task automatic quiet(input string what);
        repeat (6) begin
            @(posedge phi0);
            if (dma_low || addr_dir || data_dir || !dmao_en || dma_n !== 1'b1)
                $fatal(1, "%s: bus not released", what);
        end
    endtask

    task automatic denied(input logic [15:0] a, input logic [5:0] n,
                          input logic [2:0] reason);
        int before_count;
        before_count = seen_count;
        start(a,n);
        finish();
        if (error !== reason || done_count != 0 || seen_count != before_count ||
            dma_low || addr_dir || probe_write.assert_dma)
            $fatal(1,"unsafe request %h length %d, error %d",a,n,error);
    endtask

    task automatic scratch_test(input logic [2:0] expected_error, input int expected_writes);
        int before_writes, before_windows;
        before_writes = writes;
        before_windows = windows;
        start(16'h0340, 6'd9);
        finish();
        if (error !== expected_error || done_count !== 9 ||
            write_attempted !== (expected_writes != 0) ||
            writes != before_writes + expected_writes || windows != before_windows + expected_writes)
            $fatal(1, "scratch error=%d count=%d writes=%d windows=%d expected %d/%d",
                   error, done_count, writes, windows, expected_error, expected_writes);
        quiet("after scratch");
    endtask

    task automatic extended(input logic [31:0] word, input logic [2:0] want_mode,
                            input int want_error, input int want_writes);
        int previous;
        previous = writes;
        command = word;
        #1;
        if (!command_valid || command_mode !== want_mode) $fatal(1, "decode %h", word);
        diag = command_mode;
        start(word[15:0], word[21:16]);
        finish();
        if (error !== 3'(want_error) || writes - previous != want_writes ||
            cpu_run || active_mode != want_mode || bank)
            $fatal(1, "mode %d error %d writes %d cpu_reads %d bank %d",
                   diag, error, writes-previous, cpu_reads, bank);
        quiet("after extended");
        diag = 0;
    endtask

    // Vary just the high half of the selected read. All other cycles,
    // including the final store, retain the normal bus timing.
    task automatic timed_cpu_read(input int n, input int high_ns);
        bit expect_store;
        int previous_writes;
        previous_writes = writes;
        region[19] = 8'h5A;
        sweep_read = n;
        read_high_ns = high_ns;
        sampled_before_fall = 0;
        sampled_on_fall = 0;
        command = 32'hD418_22F8;
        #1;
        diag = command_mode;
        start(command[15:0], command[21:16]);
        finish();
        expect_store = (sampled_before_fall || sampled_on_fall) && !corrupt_fetch;
        if (!corrupt_fetch && (high_ns == 480 || high_ns == 490) && !expect_store)
            $fatal(1, "no sample for CPU read %0d at %0d ns", n, high_ns);
        if (expect_store) begin
            if (error !== 0 || !write_attempted || cpu_reads !== 13 || done_count !== 24 ||
                writes != previous_writes + 1 || region[19] !== 8'hA5)
                $fatal(1, "CPU read %0d at %0d ns failed to complete the store", n, high_ns);
        end else if (error !== 7 || fail_reason !== 3 || write_attempted || int'(cpu_reads) != n ||
                     writes != previous_writes || region[19] !== 8'h5A)
            $fatal(1, "missing or corrupt CPU sample accepted for read %0d at %0d ns", n, high_ns);
        $display("TIMING CPU n=%0d high_ns=%0d earlier=%b coincident=%b corrupt=%b reads=%0d stores=%0d",
                 n, high_ns, sampled_before_fall, sampled_on_fall, corrupt_fetch, cpu_reads, writes-previous_writes);
        quiet("after timed CPU read");
        diag = 0;
        sweep_read = -1;
    endtask

    initial begin
        legacy_write = '0;
        #100 rstn = 1;
        repeat (4) @(posedge phi0);

        // 1. No permission: nothing reaches a pad, for either client.
        legacy_write.assert_dma = 1; legacy_write.wr_addr_rw_en = 1;
        legacy_write.assert_inh = 1; legacy_write.wr_dma_data_en = 1;
        legacy_write.wr_data_en = 1;
        start(16'h0800, 6'd2);
        finish();
        if (error != 3'd1) $fatal(1, "an unarmed probe must report denied");
        quiet("unarmed");

        // 2. Armed: the probe works, the other master still gets nothing.
        gs_allowed = 1;
        repeat (3) @(posedge phi0);
        if (dma_low || addr_dir) $fatal(1, "the IIgs permission let another master drive");
        seen_count = 0;
        denied(16'hBFFE,4,4);
        denied(16'hC0D8,32,4);
        denied(16'hC0E9,1,4);
        denied(16'hCFFF,1,4);
        denied(16'hFFFF,2,4);
        virtual_disk_spinning = 1;
        denied(16'h0800,32,1);
        virtual_disk_spinning = 0;
        cpu_addr = 16'hC0E9;
        repeat (2) @(negedge phi0);
        cpu_addr = 16'h0800;
        denied(16'h0800,32,1);
        cpu_addr = 16'hC0E8;
        repeat (2) @(negedge phi0);
        cpu_addr = 16'h0800;
        // A request already waiting for the grant must also give up.
        grant = 0;
        start(16'h0800,32);
        repeat (2) @(negedge phi0);
        cpu_addr = 16'hC0EF;
        finish();
        if (error != 1 || dma_low || addr_dir || seen_count != 0)
            $fatal(1,"missed disk access while waiting for grant");
        grant = 1;
        cpu_addr = 16'hC0EE;
        repeat (2) @(negedge phi0);
        cpu_addr = 16'h1234;
        $display("PASS probe range, motor, Q7 and pending grant guards");
        start(16'hBFFC, 6'd4);
        finish();
        if (error != 3'd0 || done_count != 6'd4) $fatal(1, "read failed, error %0d", error);
        if (seen_count != 6 || seen[0] != 16'hFFFF || seen[1] != 16'hBFFC ||
            seen[2] != 16'hBFFD || seen[3] != 16'hBFFE || seen[4] != 16'hBFFF ||
            seen[5] != 16'hFFFF)
            $fatal(1, "wrong address sequence, %0d cycles", seen_count);
        for (int i = 0; i < 4; i++) begin
            logic [15:0] a;
            a = 16'hBFFC + 16'(i);
            read_index = 5'(i);
            #1;
            if (read_sample[7:0] !== (a[7:0] ^ a[15:8] ^ 8'h5A))
                $fatal(1, "byte %0d read %02x", i, read_sample[7:0]);
            if (read_sample[8] !== 1'b1)
                $fatal(1, "/M2SEL sample %0d wrong", i);
        end
        slow_bank = 1;
        start(16'h0800,1);
        finish();
        read_index = 0;
        #1;
        if (read_sample[8] !== 1'b0) $fatal(1,"slow RAM /M2SEL high");
        slow_bank = 0;
        quiet("after read");

        // 3. A full 32-byte read, then a second one straight after.
        start(16'h2000, 6'd32);
        finish();
        if (error != 3'd0 || done_count != 6'd32) $fatal(1, "32-byte read failed");
        start(16'h00FF, 6'd1);
        finish();
        if (error != 3'd0 || done_count != 6'd1) $fatal(1, "back-to-back read failed");
        start(16'h0000, 6'd33);
        finish();
        if (error != 3'd4) $fatal(1, "a count of 33 must be refused");
        quiet("after counts");

        // 4. A CPU stack write while the probe waits for a grant belongs
        // to the CPU, even if the request later succeeds.
        cpu_addr = 16'h010E;
        host_rw = 0;
        grant = 0;
        start(16'h0300, 6'd2);
        repeat (3) @(negedge phi0);
        if (!probe_write.assert_dma || dma_low || addr_dir || !mb_drive)
            $fatal(1, "expected the CPU to own the bus while the probe waited");
        grant = 1;
        finish();
        if (error != 0 || done_count != 2 || ghost !== 0)
            $fatal(1, "delayed grant: error=%0d count=%0d ghost=%h", error, done_count, ghost);
        quiet("delayed grant");

        // No grant: the probe gives up without driving anything.
        grant = 0;
        start(16'h0800, 6'd2);
        finish();
        if (error != 3'd2) $fatal(1, "missing grant must time out, error %0d", error);
        if (ghost !== 0) $fatal(1, "CPU write counted without grant: %h", ghost);
        host_rw = 1;
        grant = 1;
        quiet("no grant");

        // 5. Grant lost during the transfer: every driver off at once.
        start(16'h0800, 6'd8);
        wait (addr_dir === 1'b1);
        repeat (2) @(posedge phi0);
        expect_abort = 1;
        #100 grant = 0;
        #1;
        if (dma_low || addr_dir) $fatal(1, "grant loss did not release the pads");
        #20 grant = 1;
        finish();
        if (error != 3'd3) $fatal(1, "grant loss must report abort, error %0d", error);
        repeat (2) @(posedge phi0);
        expect_abort = 0;
        quiet("grant loss");

        // 6. Permission withdrawn during the transfer.
        start(16'h0800, 6'd8);
        wait (addr_dir === 1'b1);
        repeat (2) @(posedge phi0);
        expect_abort = 1;
        @(negedge clk) gs_allowed = 0;
        #1;
        if (dma_low || addr_dir) $fatal(1, "lost permission did not release the pads");
        finish();
        if (error != 3'd1) $fatal(1, "lost permission must report denied");
        repeat (2) @(posedge phi0);
        expect_abort = 0;
        quiet("permission loss");

        // 7. Not a validated B1 (an A3, or an unknown board): the same
        // permission opens no driver on either /DMA pad.
        b1_valid = 0;
        gs_allowed = 1;
        start(16'h0800, 6'd2);
        repeat (20) @(posedge phi0) begin
            if (dma_low || a3_dma_low || addr_dir)
                $fatal(1, "a board that is not a valid B1 drove the IIgs bus");
        end
        gs_allowed = 0;
        finish();
        b1_valid = 1;

        // 8. Read permission alone cannot change a valid marker. Each
        // byte must match and must come from a fast-side read.
        gs_allowed = 1;
        marker = '{8'hD3,8'h6C,8'h96,8'h39,8'h5A,8'hC6,8'h69,8'h93,8'h2C};
        scratch_test(0, 0);
        scratch = 1;
        start(16'h0341, 6'd9);
        finish();
        if (error != 4 || write_attempted) $fatal(1, "arbitrary scratch address accepted");
        start(16'h0340, 6'd8);
        finish();
        if (error != 4 || write_attempted) $fatal(1, "short guard accepted");
        for (int i = 0; i < 9; i++) begin
            marker[i] ^= 8'h01;
            scratch_test(5, 0);
            marker[i] ^= 8'h01;
        end
        slow_bank = 1;
        scratch_test(5, 0);
        slow_bank = 0;
        skip_sample = 1;
        scratch_test(5, 0);
        skip_sample = 0;
        drop_write = 1;
        scratch_test(6, 1);
        drop_write = 0;
        // Exercise the SCC pad timing with the same guarded test byte.
        // Selecting mode 7 alone must leave the data driver disabled.
        boot_mode = 1;
        #1;
        if (wrapper.gs_target_ok !== 1'b0) $fatal(1, "boot write enabled before boot run");
        boot_run = 1;
        dip_ns = 12;
        scratch_test(0, 1);
        marker[4] = 8'h5A;
        short_scc_low = 1;
        scratch_test(0, 1);
        short_scc_low = 0;
        dip_ns = 0;
        boot_mode = 0;
        boot_run = 0;
        for (int i = 0; i < 9; i++) begin
            read_index = 5'(i);
            #1;
            if (read_sample[7:0] !== marker[i]) $fatal(1, "bad verify byte %d", i);
        end
        scratch_test(5, 0); // stale marker cannot be replayed
        // Walk through the fabric/PHI0 alignments with both normal
        // and stretched PHI0 high periods.
        for (int i = 0; i < 12; i++) begin
            marker[4] = 8'h5A;
            stretch_write = i[0];
            repeat (i % 3) @(posedge phi0);
            scratch_test(0, 1);
        end
        // A pulse before drive or during the hold must not complete
        // a read early, restart a write or release the data pins.
        for (int i = 0; i < 2; i++) begin
            stretch_write = i[0];
            dip_ns = i ? 450 : 45;
            marker[4] = 8'h5A;
            scratch_test(0, 1);
        end
        dip_ns = 0;
        stretch_write = 0;
        marker[4] = 8'h5A;
        // Lose the grant or permission during the active write window.
        for (int i = 0; i < 2; i++) begin
            start(16'h0340, 6'd9);
            wait (data_dir === 1'b1);
            #30 expect_abort = 1;
            if (i == 0) grant = 0; else gs_allowed = 0;
            #1;
            if (dma_low || addr_dir || data_dir) $fatal(1, "scratch abort left a driver on");
            finish();
            if (error !== (i == 0 ? 3 : 1)) $fatal(1, "scratch abort error %d", error);
            grant = 1;
            gs_allowed = 1;
            quiet("scratch abort");
            expect_abort = 0;
        end
        scratch = 0;

        // The extra commands require a fresh slow CPU read at $C000.
        command = 32'hD418_22F9;
        #1;
        if (command_valid) $fatal(1, "bad CPU command accepted");
        region = '{8'hD3,8'h6C,8'h96,8'h48,8'h18,8'hFB,8'hAF,8'h0B,
                   8'h23,8'h00,8'h49,8'hFF,8'h8F,8'h0B,8'h23,8'h00,
                   8'hEA,8'h80,8'hFE,8'h5A,8'hC6,8'h69,8'h93,8'h2C};
        extended(32'hD318_22F8, 4, 2, 0);
        cpu_addr = 16'hC000;
        repeat (3) @(posedge phi0);
        grant = 0;
        extended(32'hD318_22F8, 4, 2, 0);
        grant = 1;
        seen_count = 0;
        extended(32'hD318_22F8, 4, 0, 0);
        if (seen_count != 42) $fatal(1, "bad handoff length %0d", seen_count);
        extended(32'hD118_22F8, 2, 5, 0);
        marker[4] = 8'hB1;
        ignore_bank = 1;
        extended(32'hD209_0340, 3, 6, 2);
        ignore_bank = 0;
        extended(32'hD209_0340, 3, 0, 2);
        if (done_count != 18) $fatal(1, "missing bank data");
        for (int i = 0; i < 9; i++) begin
            read_index = 5'(9 + i);
            #1;
            if (read_sample[7:0] !== 8'hE0 + 8'(i)) $fatal(1, "stale bank sample");
        end
        region[3] = 8'h16;
        stop_cpu = 1;
        extended(32'hD418_22F8, 5, 7, 0);
        stop_cpu = 0;
        if (fail_reason != 1)
            $fatal(1, "stalled CPU reported reason %0d", fail_reason);
        corrupt_fetch = 1;
        extended(32'hD418_22F8, 5, 7, 0);
        corrupt_fetch = 0;
        if (fail_reason != 3 || cpu_reads != 0)
            $fatal(1, "corrupt first fetch accepted");
        extended(32'hD418_22F8, 5, 0, 1);
        if (fail_reason != 0) $fatal(1, "good CPU run reported reason %0d", fail_reason);
        if (cpu_reads < 13 || region[19] != 8'hA5) $fatal(1, "CPU skipped the test program");
        $display("PASS physical 65816 test model: %d uncached reads and one store", cpu_reads);
        for (int n=0; n<=5; n+=5) begin
            bit saw_coincident;
            saw_coincident = 0;
            for (int h=452; h<=494; h+=2) begin
                timed_cpu_read(n, h);
                saw_coincident |= sampled_on_fall;
            end
            if (!saw_coincident) $fatal(1, "missed coincident sample for read %0d", n);
        end
        corrupt_fetch = 1;
        begin
            bit saw_bad_coincident;
            saw_bad_coincident = 0;
            for (int h=452; h<=466; h+=2) begin
                timed_cpu_read(0, h);
                saw_bad_coincident |= sampled_on_fall;
            end
            if (!saw_bad_coincident) $fatal(1, "missed corrupt coincident sample");
        end
        corrupt_fetch = 0;
        region[19] = 8'h5A;
        region[3] = 8'hB0;
        drop_write = 1;
        extended(32'hD118_22F8, 2, 6, 16);
        drop_write = 0;
        extended(32'hD118_22F8, 2, 0, 16);
        extended(32'hD118_22F8, 2, 5, 0);

        // Same offsets, different bytes. Main loads and writes aux data,
        // then JML fetches the second routine from aux to complete in main.
        region = '{8'hD3,8'h6C,8'h96,8'hB6,8'h18,8'hFB,8'hAF,8'h0B,
                   8'h23,8'h01,8'h49,8'hFF,8'h8F,8'h0B,8'h23,8'h01,
                   8'h5C,8'hFC,8'h22,8'h01,8'h5A,8'h69,8'h93,8'h2C};
        aux_region = '{8'hD3,8'h6C,8'h96,8'hB7,8'hAF,8'h0B,8'h23,8'h01,
                       8'h49,8'h66,8'h8F,8'h0C,8'h23,8'h00,8'hEA,8'hEA,
                       8'hEA,8'hEA,8'hEA,8'h3C,8'h77,8'h69,8'h93,8'h2C};
        ignore_bank = 1;
        extended(32'hD518_22F8, 6, 6, 2);
        ignore_bank = 0;
        if (write_attempted || region[20] != 8'h5A || aux_region[19] != 8'h3C)
            $fatal(1, "ignored bank change allowed data write");
        extended(32'hD518_22F8, 6, 0, 8);
        if (cpu_reads != 28 || !write_attempted || done_count != 24 ||
            region[19] != 1 || region[20] != 8'hA5 || aux_region[19] != 8'hC3 ||
            aux_region[20] != 8'h77)
            $fatal(1, "banked CPU result main=%h aux=%h reads=%d",region[20],aux_region[19],cpu_reads);
        $display("TIMING banked CPU: %0d uncached reads, six bank switches, two stores",cpu_reads);

        // Change just the RAM program. 3C xor AA = 96, then 96 xor 33 = A5.
        region[11] = 8'hAA;
        aux_region[9] = 8'h33;
        region[20] = 8'h5A;
        aux_region[19] = 8'h3C;
        extended(32'hD518_22F8, 6, 0, 8);
        if (cpu_reads != 28 || aux_region[19] != 8'h96 || region[20] != 8'hA5)
            $fatal(1, "banked CPU did not execute replacement program");

        // Refuse the aux routine's store to $00/230D,
        // and restore bank 00 before yielding. The aux store already happened.
        region[20] = 8'h5A;
        aux_region[19] = 8'h3C;
        aux_region[11] = 8'h0D;
        extended(32'hD518_22F8, 6, 7, 7);
        if (fail_reason != 2 || region[20] != 8'h5A || aux_region[19] != 8'h96)
            $fatal(1, "bad store not caught: reason=%d", fail_reason);
        aux_region[11] = 8'h0C;

        // Lose the grant after the first selector write. The motherboard
        // owns $C037 again. The card must never reacquire to restore it.
        begin
            int previous;
            previous = writes;
            aux_region[19] = 8'h3C;
            diag = 6;
            start(16'h22F8, 24);
            wait (bank && probe.state_q == probe.BANK_TAG);
            expect_abort = 1;
            @(negedge clk) grant = 0;
            #1;
            if (dma_low || addr_dir || data_dir) $fatal(1, "banked grant loss left pads on");
            finish();
            grant = 1;
            quiet("banked grant loss");
            if (error != 3 || writes != previous + 1 || !bank || cpu_run ||
                write_attempted || region[20] != 8'h5A || aux_region[19] != 8'h3C)
                $fatal(1, "banked grant loss changed RAM or regained the bus");
            expect_abort = 0;
            bank = 0; // The native helper restores the selector after handback.
            diag = 0;
        end
        $display("PASS banked CPU RAM reload, disallowed store, and loss of grant");
        cpu_addr = 16'h1234;

        // 9. Keep the positive check: two owned cycles with undriven
        // address/RW and residual R/W low must still trip the meter.
        gs_allowed = 1;
        repeat (4) @(posedge phi0);
        if (ghost !== 0) $fatal(1, "unexpected ghost count before injection");
        inject_float = 1;
        repeat (2) @(posedge phi0);
        @(negedge phi0);
        #30 inject_float = 0;
        quiet("after unparked cycles");
        if (ghost !== 32'h0002_0123)
            $fatal(1, "missed owned cycles with R/W low: %h", ghost);

        $display("TIMING dma_low=%0.1f dma_high=%0.1f addr_on=%0.1f addr_setup=%0.1f",
                 worst_dma_low, worst_dma_high, worst_addr_on, least_setup);
        $display("TIMING write_on_min=%0.1f slot_on_max=%0.1f write_hold_min=%0.1f write_hold_max=%0.1f",
                 earliest_drive, latest_write, shortest_hold, longest_hold);
        if (latest_write > 90) $fatal(1, "B1 write missed 90 ns connector target");
        $display("PASS IIgs DMA probe");
        $finish;
    end
endmodule
