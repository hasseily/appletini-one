`timescale 1ns / 1ps
/* IIgs read probe on a B1, checked at the pads against a model of the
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
    always #490 phi0 = !phi0;

    logic rstn = 0, b1_valid = 1, gs_allowed = 0, inh_allowed = 0;
    logic grant = 1;
    logic go = 0;
    logic [15:0] start_addr = 16'hBFFE;
    logic [5:0] count = 6'd4;
    logic [4:0] read_index = '0;
    wire busy, done;
    wire [2:0] error;
    wire [5:0] done_count;
    wire [9:0] read_sample;

    tri1 [15:0] addr;
    tri1 [7:0] data;
    tri1 rw;
    wire dma_low, dmao_en, a3_dma_low, inh_low, addr_dir, data_dir, data_tick;
    wire pin_inh, pin_res, pin_irq, pin_rdy, pin_dma, pin_nmi;
    pullup (pin_res);

    // /DMA: open collector with a pull-up. Fast fall, slow rise.
    logic dma_n = 1;
    always @(dma_low) if (dma_low) dma_n <= #5 1'b0; else dma_n <= #40 1'b1;
    // Motherboard buffers: off 30 ns after /DMA low, on again as it rises.
    logic mb_drive = 1;
    always @(dma_n) if (!dma_n) mb_drive <= #30 1'b0; else mb_drive <= #1 1'b1;
    logic [15:0] cpu_addr = 16'h1234;
    logic cpu_rw = 1, inject_float = 0;
    wire [31:0] ghost;
    assign addr = mb_drive ? cpu_addr : (inject_float ? 16'h0123 : 16'hzzzz);
    assign rw = mb_drive ? cpu_rw : (inject_float ? 1'b0 : 1'bz);
    logic data_drive = 0;
    always @(posedge phi0) data_drive <= #365 1'b1;
    always @(negedge phi0) data_drive <= #30 1'b0;
    wire [7:0] mem_byte = addr[7:0] ^ addr[15:8] ^ 8'h5A;
    assign data = data_drive ? mem_byte : 8'hzz;
    wire m2sel_n = !(addr[15:12] == 4'hC);

    globals::AppleBus_read ab_read;
    globals::AppleBus_write probe_write, legacy_write, merged_write, test_write;
    // Model a faulty master that holds /DMA but fails to park the bus.
    always_comb begin
        test_write = probe_write;
        if (inject_float) test_write.assert_dma = 1;
    end
    apple_gs_dma_probe probe (
        .clk(clk), .rstn(rstn), .allowed(gs_allowed), .ab_read(ab_read),
        .data_tick(data_tick), .ab_write(probe_write), .go(go),
        .start_addr(start_addr), .count(count), .busy(busy), .done(done),
        .error(error), .done_count(done_count), .read_index(read_index),
        .read_sample(read_sample)
    );
    apple_bus_write_arbiter #(.NUM_CLIENTS(2), .GS_MASTER_CLIENT(1)) arbiter (
        .inh_allowed(inh_allowed), .gs_master_allowed(gs_allowed),
        .client_writes({test_write, legacy_write}), .ab_write(merged_write)
    );
    apple_bus_wrapper #(.EXTERNAL_BOARD_PADS(1'b1)) wrapper (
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
        .apple_phi0_pin(phi0), .apple_m2sel_pin(m2sel_n), .apple_m2b0_pin(1'b1),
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
    always @(rw or addr_dir) if (addr_dir === 1'b1 && rw !== 1'b1)
        $fatal(1, "the probe drove a write");
    always @(data_dir or a3_dma_low or inh_low)
        if (data_dir === 1'b1 || a3_dma_low === 1'b1 || inh_low === 1'b1)
            $fatal(1, "data, A3 /DMA or INH driver enabled");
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
            if (dma_low || addr_dir || !dmao_en || dma_n !== 1'b1)
                $fatal(1, "%s: bus not released", what);
        end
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
        start(16'hBFFE, 6'd4);
        finish();
        if (error != 3'd0 || done_count != 6'd4) $fatal(1, "read failed, error %0d", error);
        if (seen_count != 6 || seen[0] != 16'hFFFF || seen[1] != 16'hBFFE ||
            seen[2] != 16'hBFFF || seen[3] != 16'hC000 || seen[4] != 16'hC001 ||
            seen[5] != 16'hFFFF)
            $fatal(1, "wrong address sequence, %0d cycles", seen_count);
        for (int i = 0; i < 4; i++) begin
            logic [15:0] a;
            a = 16'hBFFE + 16'(i);
            read_index = 5'(i);
            #1;
            if (read_sample[7:0] !== (a[7:0] ^ a[15:8] ^ 8'h5A))
                $fatal(1, "byte %0d read %02x", i, read_sample[7:0]);
            // /M2SEL is high for RAM and low for the I/O page.
            if (read_sample[8] !== (i < 2))
                $fatal(1, "/M2SEL sample %0d wrong", i);
        end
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
        cpu_rw = 0;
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
        cpu_rw = 1;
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

        // 8. Keep the positive check: two owned cycles with undriven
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
        $display("PASS IIgs DMA probe");
        $finish;
    end
endmodule
