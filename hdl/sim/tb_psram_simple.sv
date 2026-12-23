`timescale 1ns / 1ps
// Handshake-level testbench for psram_simple + psram_driver
// The PS DMA engine is the background client.
// No PSRAM chip model: data is garbage, but ready/rvalid protocol
// completeness (the thing that can wedge the system) is fully
// exercised. Drives a fake Apple bus cadence (addr_en/sss_en every
// 125 clocks) and pushes DMA + disk2 ops through the module.
module tb_psram_simple;

    logic clk = 0;
    logic resetn = 0;
    always #5 clk = ~clk;   // 100 MHz equivalent; ratio irrelevant

    globals::AppleBus_read  ab_read;
    globals::SoftSwitchState sss;
    globals::AppleBus_write ab_write;

    logic [20:0] dma_line_addr = '0;
    logic        dma_rw = 1'b0;
    logic [63:0] dma_wdata = '0;
    logic        dma_valid = 1'b0;
    logic        dma_ready, dma_rvalid;
    logic [63:0] dma_rdata;

    logic        vtw_valid = 1'b0;
    logic        vtw_rw = 1'b1;
    logic [23:0] vtw_addr = '0;
    logic [63:0] vtw_wline = '0;
    logic        vtw_ready, vtw_rvalid;
    logic [63:0] vtw_rline;
    logic        vtw_owned = 1'b0;
    integer      vtw_ops_done = 0;

    logic        psram_valid, psram_ready, psram_rvalid;
    logic [7:0]  psram_cmd;
    logic [23:0] psram_addr;
    logic [63:0] psram_wdata, psram_rdata;
    logic        psram_done;

    // Bench counts of serves, deadline misses and lost queue writes.
    integer dbg_r = 0, dbg_w = 0, dbg_m = 0, dbg_drop = 0;
    always @(posedge clk) begin
        if (resetn) begin
            if (dut.serve_read_start) begin
                dbg_r = dbg_r + 1;
                if (!dut.fwd_hit && dut.state != dut.S_IDLE &&
                    dut.state != dut.S_RMW_WRITE_ISSUE) dbg_m = dbg_m + 1;
            end
            if (dut.write_pending_q && dut.ab_read.data_en) begin
                dbg_w = dbg_w + 1;
                if (dut.wq_full) dbg_drop = dbg_drop + 1;
            end
        end
    end

    // PSRAM pins: loop b to a, float-ish.
    logic [3:0] psram_oe, psram_a_o, psram_b_o;
    logic       psram_ce_n, psram_clk_w;

    psram_simple dut (
        .clk(clk), .resetn(resetn),
        .ab_read(ab_read), .sss(sss),
        .aux_provide_en(1'b1),
        .vtw_bus_owned(vtw_owned),
        .ab_write(ab_write),
        .dma_line_addr(dma_line_addr), .dma_rw(dma_rw),
        .dma_wdata(dma_wdata), .dma_valid(dma_valid),
        .dma_ready(dma_ready), .dma_rdata(dma_rdata),
        .dma_rvalid(dma_rvalid),
        .vtw_valid(vtw_valid), .vtw_rw(vtw_rw),
        .vtw_addr(vtw_addr), .vtw_wline(vtw_wline),
        .vtw_ready(vtw_ready), .vtw_rvalid(vtw_rvalid),
        .vtw_rline(vtw_rline),
        .psram_valid(psram_valid), .psram_ready(psram_ready),
        .psram_cmd(psram_cmd), .psram_addr(psram_addr),
        .psram_wdata(psram_wdata), .psram_rvalid(psram_rvalid),
        .psram_rdata(psram_rdata)
    );

    psram_driver drv (
        .clk(clk), .resetn(resetn),
        .valid(psram_valid), .ready(psram_ready),
        .cmd(psram_cmd), .addr(psram_addr), .wdata(psram_wdata),
        .rvalid(psram_rvalid), .rdata(psram_rdata), .done(psram_done),
        .dcount_wr_en(1'b0), .dcount_wr(5'd0), .dcount_edge(1'b0),
        .psram_oe(psram_oe),
        .psram_a_i(4'h0), .psram_a_o(psram_a_o),
        .psram_b_i(4'h0), .psram_b_o(psram_b_o),
        .psram_ce_n(psram_ce_n), .psram_clk(psram_clk_w)
    );

    // Fake Apple bus: real cadence -- 130 clocks per cycle, data_en late.
    // No CACHE-routed cycles (route BUS) so no aux serves interfere.
    integer buscnt = 0;
    always @(posedge clk) begin
        ab_read.addr_en <= 1'b0;
        ab_read.sss_en  <= 1'b0;
        ab_read.data_en <= 1'b0;
        if (resetn) begin
            buscnt <= buscnt + 1;
            if (buscnt % 130 == 0)   ab_read.addr_en <= 1'b1;
            if (buscnt % 130 == 1)   ab_read.sss_en  <= 1'b1;
            if (buscnt % 130 == 124) ab_read.data_en <= 1'b1;
        end
    end

    // Present one Apple bus cycle of the given flavor and wait it out.
    // The free-running cadence fires addr_en/sss_en/data_en; we hold
    // the decode/rw/data fields across the whole cycle.
    task aux_cycle(input logic is_write, input [23:0] adr,
                   input [7:0] dat);
        begin
            @(posedge clk iff (buscnt % 130 == 129));
            sss.route_kind     = globals::APPLE_ROUTE_CACHE;
            sss.addr_decode_en = 1'b1;
            sss.addr_decode    = adr;
            ab_read.rw   = !is_write;
            ab_read.rw_early = !is_write;
            ab_read.data = dat;
            @(posedge clk iff (buscnt % 130 == 129));
            sss.route_kind     = globals::APPLE_ROUTE_BUS;
            sss.addr_decode_en = 1'b0;
            ab_read.rw = 1'b1;
            ab_read.rw_early = 1'b1;
        end
    endtask

    task idle_cycle;
        begin
            @(posedge clk iff (buscnt % 130 == 129));
            sss.route_kind     = globals::APPLE_ROUTE_BUS;
            sss.addr_decode_en = 1'b0;
            ab_read.rw = 1'b1;
            @(posedge clk iff (buscnt % 130 == 129));
        end
    endtask

    integer miss_prev = 0;
    integer valid_count;
    // Trace every deadline miss with FSM context.
    always @(posedge clk) begin
        if (resetn && dbg_m != miss_prev) begin
            miss_prev <= dbg_m;
            $display("[%0t] MISS state=%0d addr=%h valid=%b ready=%b buesph=%0d",
                     $time, dut.state, dut.sss.addr_decode[15:0],
                     psram_valid, psram_ready, buscnt % 130);
        end
        if (resetn) begin
            valid_count = $countones(dut.wq_valid_q);
            if (dut.wq_count !== valid_count[3:0]) begin
                $display("FAIL: WQ valid/count mismatch valid=%0d count=%0d",
                         valid_count, dut.wq_count);
                $finish;
            end
        end
    end


    initial begin
        ab_read = '0;
        sss = '0;
        sss.route_kind = globals::APPLE_ROUTE_BUS;
        repeat (10) @(posedge clk);
        resetn = 1;

        // Wait out init (ENTER_QPI + TOGGLE_WRAP).
        fork
            begin : init_watch
                wait (dut.state == dut.S_IDLE);
                $display("[%0t] INIT COMPLETE", $time);
            end
            begin
                repeat (20000) @(posedge clk);
                if (dut.state != dut.S_IDLE) begin
                    $display("FAIL: stuck in init, state=%0d", dut.state);
                    $finish;
                end
            end
        join_any
        disable fork;

        // A held aux-memory reply must release at data_en. The private ONE//e
        // gate admits a newly enabled client on this same fabric edge.
        aux_cycle(1'b0, 24'h0140DD, 8'h00);
        #1;
        if (ab_write.assert_inh !== 1'b0 ||
            ab_write.wr_data_en !== 1'b0) begin
            $display("FAIL: PSRAM reply survived the data_en boundary");
            $finish;
        end
        $display("[%0t] PSRAM DATA_EN RELEASE PASS", $time);

        // --- DMA line WRITE (staging): MC-port rw=0 = write ---
        dma_rw = 1'b0; dma_wdata = 64'hDEAD_BEEF_CAFE_F00D;
        dma_line_addr = 21'h1C0000;  // disk2 staging region
        dma_valid = 1'b1;
        fork
            begin
                wait (dma_ready);
                @(posedge clk);
                dma_valid = 1'b0;
                wait (dma_rvalid);
                $display("[%0t] DMA WRITE COMPLETE", $time);
            end
            begin
                repeat (5000) @(posedge clk);
                $display("FAIL: DMA write wedged. dut.state=%0d psram_valid=%b ready=%b",
                         dut.state, psram_valid, psram_ready);
                $finish;
            end
        join_any
        disable fork;

        // --- DMA line READ: MC-port rw=1 = read ---
        @(posedge clk);
        dma_rw = 1'b1; dma_valid = 1'b1;
        fork
            begin
                wait (dma_ready);
                @(posedge clk);
                dma_valid = 1'b0;
                wait (dma_rvalid);
                $display("[%0t] DMA READ COMPLETE", $time);
            end
            begin
                repeat (5000) @(posedge clk);
                $display("FAIL: DMA read wedged. dut.state=%0d", dut.state);
                $finish;
            end
        join_any
        disable fork;


        // --- burst: 16 back-to-back DMA writes (staging pattern) ---
        begin : burst
            integer i;
            for (i = 0; i < 16; i = i + 1) begin
                @(posedge clk);
                dma_rw = 1'b0; dma_line_addr = 21'h1C0000 + i; dma_valid = 1'b1;
                fork
                    begin
                        wait (dma_ready);
                        @(posedge clk);
                        dma_valid = 1'b0;
                        wait (dma_rvalid);
                    end
                    begin
                        repeat (5000) @(posedge clk);
                        $display("FAIL: burst write %0d wedged. dut.state=%0d",
                                 i, dut.state);
                        $finish;
                    end
                join_any
                disable fork;
            end
            $display("[%0t] BURST 16 WRITES COMPLETE", $time);
        end

        // --- MGTK worst-case pattern: two back-to-back pushes (JSR),
        // then 36 iterations of 14 serve-reads + 1 aux write. The chained
        // drain must retire every entry with zero drops.
        fork
            begin : dma_bg
                // Background PS-DMA line writes every ~40 bus cycles add
                // realistic command-driver contention.
                integer d;
                d = 0;
                forever begin
                    d = d + 1;
                    repeat (40*130) @(posedge clk);
                    dma_rw = 1'b0;
                    dma_wdata = {8{d[7:0]}};
                    dma_line_addr = 21'h1C0100 + d[20:0];
                    dma_valid = 1'b1;
                    wait (dma_ready);
                    @(posedge clk);
                    dma_valid = 1'b0;
                    wait (dma_rvalid);
                end
            end
        begin : vtw_bg
            /* vTW RamWorks line traffic riding the same background
             * admission window as the RMW drain and PS DMA: alternating
             * line writes and reads every ~17 bus cycles. Must complete
             * under full MGTK + DMA contention with zero deadline misses
             * and zero write drops (checked by the mgtk branch's final
             * asserts, which run while this traffic is still live). */
            integer v;
            v = 0;
            forever begin
                v = v + 1;
                repeat (17*130) @(posedge clk);
                vtw_rw    = (v[0] == 1'b0);      // alternate write/read
                vtw_addr  = 24'h038000 + {v[20:0], 3'b000};
                vtw_wline = {8{v[7:0]}};
                vtw_valid = 1'b1;
                wait (vtw_ready);
                @(posedge clk);
                vtw_valid = 1'b0;
                wait (vtw_rvalid);
                vtw_ops_done = vtw_ops_done + 1;
            end
        end
        begin : mgtk
            integer rnd, it, s;
            for (rnd = 0; rnd < 20; rnd = rnd + 1) begin
                // interrupt/JSR burst: 3 consecutive pushes
                aux_cycle(1'b1, 24'h0101FB, 8'h12);
                aux_cycle(1'b1, 24'h0101FA, 8'h34);
                aux_cycle(1'b1, 24'h0101F9, 8'h40);
                aux_cycle(1'b1, 24'h0101F8, 8'h30);
                for (it = 0; it < 36; it = it + 1) begin
                    for (s = 0; s < 14; s = s + 1) begin
                        aux_cycle(1'b0, 24'h0140DD + s[23:0], 8'h00);
                    end
                    aux_cycle(1'b1, 24'h0100D0 + it[23:0], 8'hA5);
                end
            end
            repeat (6) idle_cycle;
            if (dut.wq_count != 0) begin
                $display("FAIL: MGTK pattern left wq_count=%0d", dut.wq_count);
                $finish;
            end
            if (dbg_drop != 0) begin
                $display("FAIL: MGTK pattern dropped %0d writes", dbg_drop);
                $finish;
            end
            if (dut.state != dut.S_IDLE) begin
                $display("FAIL: MGTK pattern wedged, state=%0d", dut.state);
                $finish;
            end
            $display("[%0t] MGTK PATTERN: drained clean, 0 drops (reads=%0d writes=%0d misses=%0d)",
                     $time, dbg_r, dbg_w, dbg_m);
            if (dbg_m != 0) begin
                $display("FAIL: %0d deadline misses under disk2 load", dbg_m);
                $finish;
            end
            if (vtw_ops_done < 10) begin
                $display("FAIL: vtw client starved: %0d ops", vtw_ops_done);
                $finish;
            end
            $display("[%0t] VTW CLIENT: %0d line ops under contention",
                     $time, vtw_ops_done);
        end
        join_any
        disable fork;

        /* --- vTW-owned starvation regression: with the accelerator
         * owning the bus and aux switches active, EVERY parked replay
         * decodes as an aux read. Read serves must be suppressed
         * (vtw_bus_owned) so the background window stays open -- without
         * the gate the vtw line client starves and the accelerated CPU
         * hangs on its first RamWorks fill. --- */
        vtw_owned = 1'b1;
        sss.route_kind     = globals::APPLE_ROUTE_CACHE;
        sss.addr_decode_en = 1'b1;
        sss.addr_decode    = 24'h03FFFF;   // aux-routed parked replay
        ab_read.rw       = 1'b1;
        ab_read.rw_early = 1'b1;
        begin : owned_storm
            integer k;
            integer done_before;
            done_before = vtw_ops_done;
            for (k = 0; k < 20; k = k + 1) begin
                @(posedge clk);
                vtw_rw    = (k[0] == 1'b0);
                vtw_addr  = 24'h050000 + {k[20:0], 3'b000};
                vtw_wline = {8{k[7:0]}};
                vtw_valid = 1'b1;
                fork
                    begin
                        wait (vtw_ready);
                        @(posedge clk);
                        vtw_valid = 1'b0;
                        wait (vtw_rvalid);
                    end
                    begin
                        repeat (5000) @(posedge clk);
                        $display("FAIL: vtw op %0d starved under owned aux storm", k);
                        $finish;
                    end
                join_any
                disable fork;
            end
            $display("[%0t] VTW OWNED STORM: 20 line ops served, no starvation",
                     $time);
        end
        if (ab_write.assert_inh !== 1'b0) begin
            $display("FAIL: INH asserted for a parked replay under vtw_bus_owned");
            $finish;
        end
        vtw_owned = 1'b0;
        sss.route_kind     = globals::APPLE_ROUTE_BUS;
        sss.addr_decode_en = 1'b0;
        ab_read.rw_early   = 1'b0;

        /* Fixed-slot match-tree regression. The valid queue wraps from slot
         * 6 through slot 2; the later slot-2 byte must win. Slot 4 holds a
         * stale matching address but is invalid and must never hit. */
        force dut.wq_valid_q = 8'hC7;
        force dut.wq_count   = 4'd5;
        force dut.wq_rd_ptr  = 3'd6;
        dut.wq_addr[6] = 24'h012345;
        dut.wq_data[6] = 8'h11;
        dut.wq_addr[7] = 24'h020000;
        dut.wq_addr[0] = 24'h020001;
        dut.wq_addr[1] = 24'h020002;
        dut.wq_addr[2] = 24'h012345;
        dut.wq_data[2] = 8'hA5;
        dut.wq_addr[4] = 24'h065432;
        dut.wq_data[4] = 8'hEE;
        sss.addr_decode = 24'h012345;
        #1;
        if (!dut.fwd_hit || dut.fwd_data != 8'hA5) begin
            $display("FAIL: wrapped newest forwarding hit=%b data=%02h",
                     dut.fwd_hit, dut.fwd_data);
            $finish;
        end
        sss.addr_decode = 24'h065432;
        #1;
        if (dut.fwd_hit) begin
            $display("FAIL: invalid stale queue slot produced a forwarding hit");
            $finish;
        end
        $display("FIXED MATCH TREE PASS");

        $display("ALL HANDSHAKES PASS");
        $finish;
    end

endmodule
