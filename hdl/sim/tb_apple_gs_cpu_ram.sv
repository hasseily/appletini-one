`timescale 1ns / 1ps
module tb_apple_gs_cpu_ram;
    logic clk = 0, rstn = 0, start = 0, rw, vector_n = 1;
    always #5 clk = !clk;
    globals::gs_ram_map_t map;
    logic [23:0] addr;
    logic [7:0] wdata;
    wire sh_en, sh_we, done, fill, forward_cycle, line_valid, line_rw;
    wire [16:0] sh_addr;
    wire [7:0] sh_wdata;
    wire [23:0] line_addr;
    wire [63:0] line_wdata;
    wire [31:0] word;
    wire [7:0] rbyte;
    logic bus_accept = 0, line_accept = 0, response = 0, retire = 0;
    logic hold_line = 0, drain = 0;
    wire accept = bus_accept || line_accept;
    wire busy, waiting_line;
    logic [63:0] rline;
    logic [31:0] sh_word;
    wire gs_probe, upper_valid;
    wire [23:3] gs_probe_addr;
    wire [31:0] upper_word;
    logic pc_read = 0, cancel_probe = 0, gs_probe_hit = 0, gs_probe_blocked = 0;
    logic [63:0] gs_probe_data;
    logic [63:0] mem[0:63], expected[0:63];
    bit allow_probe;
    always @(posedge clk) begin
        gs_probe_hit <= gs_probe && allow_probe;
        gs_probe_data <= gs_probe && allow_probe ? mem[gs_probe_addr[8:3]] : 'x;
    end
    apple_gs_cpu_ram dut (.*);

    logic [7:0] bram[0:131071];
    logic [63:0] slow[0:16383];
    int reads, writes, ports;
    always @(posedge clk) if (sh_en) begin
        ports++;
        if (sh_we) bram[sh_addr] <= sh_wdata;
        for (int k=0; k<4; k++)
            sh_word[k*8 +: 8] <= bram[{sh_addr[16:2],2'b00}+k];
    end

    // PSRAM operates independently of the CPU. A posted writeback can
    // complete during a later store or with no CPU request at all.
    initial forever begin
        logic [88:0] command;
        int index;
        @(negedge clk);
        if (line_valid) begin
            command = {line_rw,line_addr,line_wdata};
            if ((line_addr[23:9] != 15'h100 && line_addr[23:17] != 7'h70) || line_addr[2:0] != 0)
                $fatal(1,"bad line %h",line_addr);
            while (hold_line) @(negedge clk);
            repeat ($urandom_range(0,3)) begin
                @(negedge clk);
                if (!line_valid || command !== {line_rw,line_addr,line_wdata})
                    $fatal(1,"unstable command");
            end
            index = line_addr[8:3];
            if (line_rw) begin
                reads++;
                rline = line_addr[23:17]==7'h70 ? slow[line_addr[16:3]] : mem[index];
            end else begin
                writes++;
                if (line_addr[23:17]==7'h70) slow[line_addr[16:3]] = line_wdata;
                else mem[index] = line_wdata;
            end
            line_accept = 1;
            @(negedge clk);
            line_accept = 0;
            repeat ($urandom_range(1,5)) begin
                if (line_valid || forward_cycle) $fatal(1,"overlapping line or bus request");
                @(negedge clk);
            end
            response = 1;
            @(negedge clk);
            response = 0;
        end
    end

    task automatic cycle(input logic [23:0] a, input logic rd,
                         input logic [7:0] value, input bit bus=0, keep_lines=0);
        @(negedge clk);
        start = 1;
        addr = a;
        rw = rd;
        wdata = value;
        @(negedge clk);
        start = 0;
        while (!done && !forward_cycle) @(negedge clk);
        if (forward_cycle !== bus) $fatal(1,"wrong route at %h",a);
        if (bus) begin
            if (dut.queued || waiting_line) $fatal(1,"forwarded %h before older stores",a);
            if (!keep_lines) for (int k=0; k<64; k++)
                if (mem[k] !== expected[k]) $fatal(1,"dirty at fence %d",k);
            bus_accept = 1;
        end else begin
            repeat ($urandom_range(0,2)) @(negedge clk);
            if (!done || (rd && (rbyte !== value || word[a[1:0]*8 +: 8] !== value)))
                $fatal(1,"read %h got %h expected %h",a,word,value);
            if (!rd && a[23:16] == 2)
                expected[a[8:3]][a[2:0]*8 +: 8] = value;
            retire = 1;
        end
        @(negedge clk);
        bus_accept = 0;
        retire = 0;
    endtask

    task automatic fence;
        cycle(24'h00CFF5,1,0,1);
    endtask

    task automatic check_fence(input logic [23:0] target, input bit rd);
        int before_writes;
        before_writes=writes;
        cycle(24'h02005A,0,~expected[11][23:16]);
        cycle(target,rd,0,1);
        if (writes!=before_writes+1) $fatal(1,"missing writeback before %h",target);
    endtask

    task automatic retained_lines;
        int before_reads, before_writes;
        fence();
        // One clean line and one partial dirty line. Every poll must
        // still reach the controller. Neither line should touch PSRAM.
        cycle(24'h020048,1,expected[9][7:0]);
        cycle(24'h020050,0,8'h5A);
        before_reads=reads;
        before_writes=writes;
        repeat(3) begin
            cycle(24'h00C000,1,0,1,1);
            cycle(24'h01C011,1,0,1,1);
            cycle(24'hE0C019,1,0,1,1);
            cycle(24'hE1C01F,1,0,1,1);
            cycle(24'h00C02E,1,0,1,1);
            cycle(24'hE0C02F,1,0,1,1);
            cycle(24'h00C061,1,0,1,1);
            cycle(24'hE1C063,1,0,1,1);
            cycle(24'h000400,0,8'h31,1,1);
            cycle(24'h012000,0,8'h32,1,1);
            cycle(24'h019D00,0,8'h33,1,1);
            cycle(24'h020048,1,expected[9][7:0]);
            cycle(24'h020050,1,8'h5A);
        end
        if (reads!=before_reads || writes!=before_writes)
            $fatal(1,"status or shadow evicted an expansion line");
        // SmartPort must see the modified byte. Its own write to the
        // clean line must become visible on the next CPU read.
        fence();
        if (writes!=before_writes+1 || reads!=before_reads+1)
            $fatal(1,"partial line did not drain at DMA fence");
        mem[9][7:0]=8'hA8;
        expected[9]=mem[9];
        cycle(24'h020048,1,8'hA8);
        check_fence(24'h00C000,0); // 80STORE
        check_fence(24'hE0C010,1); // keyboard strobe
        check_fence(24'h00C02E,0); // write to a status address
        check_fence(24'h00C036,0); // speed
        check_fence(24'hE0C054,1); // page switch
        check_fence(24'h00C081,1); // language card
        check_fence(24'h00C0EF,0); // IWM
        check_fence(24'h00C700,1); // external slot
        check_fence(24'hE1CFF5,1); // SmartPort in slow bank
        check_fence(24'hE12000,0); // direct slow-bank store
        $display("PASS GS retained clean and dirty expansion lines across polls and shadow stores");
    endtask

    task automatic posted_stores;
        int before_writes;
        // A paced store must not reach the shadow port until the CPU
        // actually retires it. Read it at the earliest possible start.
        @(negedge clk);
        addr=24'h0001FE; wdata=8'h42; rw=0; start=1;
        @(negedge clk);
        start=0;
        repeat(9) begin
            if (!done || !fill || sh_en) $fatal(1,"unretired stack store");
            @(negedge clk);
        end
        retire=1;
        @(negedge clk);
        retire=0;
        if (!sh_en || !sh_we || sh_wdata!=8'h42 || sh_addr!=17'h001FE)
            $fatal(1,"missing posted stack byte");
        rw=1; wdata=8'hFF; start=1;
        @(negedge clk);
        start=0;
        wait(done);
        @(negedge clk);
        if (rbyte!==8'h42) $fatal(1,"immediate stack readback");
        retire=1;
        @(negedge clk);
        retire=0;

        // A third line forces a partial victim to refill, then write
        // back. Fill the queue behind it and check for a proper stall.
        fence();
        hold_line=1;
        before_writes=writes;
        cycle(24'h020080,0,8'h07);
        cycle(24'h020088,0,8'hA8);
        cycle(24'h020090,0,8'hA0);
        wait (line_valid);
        cycle(24'h020091,0,8'hA1);
        cycle(24'h020092,0,8'hA2);
        cycle(24'h020092,0,8'hB2);
        cycle(24'h020093,0,8'hA3);
        if (!dut.full || !busy || writes!=before_writes || !line_valid)
            $fatal(1,"posted stores stalled on older eviction");
        fork
            begin
                repeat(8) begin
                    @(negedge clk);
                    if (done || forward_cycle) $fatal(1,"retired past a full queue");
                end
                hold_line=0;
            end
            cycle(24'h020094,0,8'hA4);
        join
        cycle(24'h020092,1,8'hB2);
        cycle(24'h020094,1,8'hA4);
        cycle(24'h020090,1,8'hA0);
        // Revoking free mode drains even with no subsequent CPU cycle.
        drain=1;
        @(negedge clk);
        while (busy) begin
            if (forward_cycle) $fatal(1,"unexpected request on permit loss");
            @(negedge clk);
        end
        for (int k=0;k<64;k++)
            if (mem[k]!==expected[k]) $fatal(1,"posted line not drained at %d",k);
        drain=0;
        // A reset must cancel a queued write and any pending reply.
        cycle(24'h0200A0,0,8'hDD);
        rstn=0;
        repeat(3) @(negedge clk);
        expected[20]=mem[20];
        if (busy || sh_en || line_valid || done || forward_cycle) $fatal(1,"queue survived reset");
        rstn=1;
        cycle(24'h0200A0,1,expected[20][7:0]);
        fence();
        $display("PASS GS posted stores: stack, backpressure, bypass, drain and reset");
    endtask

    task automatic probe_test;
        int nr, nw;
        fence();
        allow_probe = 1;
        nr = reads;
        nw = writes;
        cycle(24'h020003,1,expected[0][31:24]);
        if (!upper_valid || upper_word !== expected[0][63:32]) $fatal(1,"lost upper half");
        cycle(24'h020000,0,8'hBC);
        cycle(24'h020009,0,8'hDA);
        cycle(24'h02001D,1,expected[3][47:40]);
        if (reads != nr || writes != nw || dut.dirty !== 2'b11)
            $fatal(1,"L2 hit evicted dirty victim");
        // An L2 answer can be older than one valid local byte.
        cycle(24'h020009,1,8'hDA);
        if (upper_valid || fill) $fatal(1,"partial line promoted");
        cycle(24'h02000A,1,expected[1][23:16]);
        if (word[15:8] !== 8'hDA || reads != nr+1)
            $fatal(1,"merge lost newer local byte");
        fence();
        gs_probe_blocked = 1;
        nr = reads;
        cycle(24'h020038,1,expected[7][7:0]);
        if (reads != nr+1) $fatal(1,"failed to retry blocked probe");
        gs_probe_blocked = 0;
        allow_probe = 0;
        fence();
        $display("PASS GS demand probe, dirty bypass, partial merge and denial");
    endtask

    task automatic slow_dispatch;
        int before_reads;
        fence();
        cycle(24'hE10000,1,0,1); // No copy, no local access.
        map.slow_local=1;
        map.bank_latch=1;
        slow[0]=64'h55555555_12345678;
        slow[8192]=64'h12345678_FE00AF5C;
        slow[14'h3A0]=64'h01234567_89ABCDEF;
        slow[14'h23A0]=64'hFEDCBA98_76543210;
        before_reads=reads;
        repeat (8) begin
            cycle(24'hE10000,1,8'h5C);
            cycle(24'hE10001,1,8'hAF);
            cycle(24'hE10002,1,0);
            cycle(24'hE10003,1,8'hFE);
            cycle(24'hE01D00,1,8'hEF);
            cycle(24'hE01D01,1,8'hCD);
        end
        if (reads!=before_reads+2) $fatal(1,"dispatcher failed to reuse lines");
        cycle(24'hE10003,0,8'hAB);
        cycle(24'hE01D01,0,8'hCD);
        cycle(24'hE00003,1,8'h12);
        cycle(24'hE10003,1,8'hAB);
        fence();
        if (slow[8192]!==64'h12345678_AB00AF5C || slow[0]!==64'h55555555_12345678)
            $fatal(1,"bad slow RAM merge");
        map.altzp=1;
        cycle(24'hE00003,1,8'hAB);
        map.altzp=0;
        map.bank_latch=0;
        cycle(24'hE10003,1,8'h12);
        map.bank_latch=1;
        map.ramwrt=1;
        cycle(24'hE01D00,0,8'h37);
        cycle(24'hE01D00,1,8'hEF);
        map.ramwrt=0;
        map.ramrd=1;
        cycle(24'hE01D00,1,8'h37);
        map.ramrd=0;
        cycle(24'hE11D00,1,8'h37);
        fence();
        if (slow[14'h23A0]!==64'hFEDCBA98_76543237 || slow[14'h3A0]!==64'h01234567_89ABCDEF)
            $fatal(1,"split map corrupted slow RAM");
        cycle(24'hE115FF,0,8'hFF,1);
        cycle(24'hE015FF,1,0,1);
        cycle(24'hE00400,1,0,1);
        cycle(24'hE10BFF,0,8'h01,1);
        cycle(24'hE02000,0,0,1);
        cycle(24'hE19D00,0,8'h80,1);
        cycle(24'hE19FFF,1,0,1);
        cycle(24'hE0C000,1,0,1);
        cycle(24'hE1C037,0,0,1);
        cycle(24'hE0D000,1,0,1);
        map.slow_local=0;
        $display("PASS GS CPU slow RAM: 48 dispatcher reads, 2 line fills, zero bus requests, split banks and fences");
    endtask

    initial begin
        map = '0;
        map.enabled = 1;
        map.rdrom = 1;
        for (int k=0; k<64; k++) begin
            mem[k] = {$urandom,$urandom};
            expected[k] = mem[k];
        end
        repeat (5) @(negedge clk);
        rstn = 1;
        cycle(24'h001210,0,8'h19);
        cycle(24'h011210,0,8'h32);
        map.ramrd = 1;
        cycle(24'h001210,1,8'h32);
        map.ramrd = 0;
        cycle(24'h001210,1,8'h19);
        cycle(24'h019D01,0,0,1);
        cycle(24'h00FFFF,1,0,1);
        if (ports != 4 || reads || writes) $fatal(1,"low bank port selection");

        for (int n=0; n<128; n++) cycle(24'h020000+n,0,n);
        fence();
        if (reads || writes != 16) $fatal(1,"aligned stream %d/%d",reads,writes);
        reads=0; writes=0;
        cycle(24'h020009,0,8'hAF);
        cycle(24'h020009,1,8'hAF);
        cycle(24'h020010,0,8'h99);
        cycle(24'h020009,1,8'hAF);
        if (reads || writes) $fatal(1,"partial store did not forward");
        map.rom3 = 1;
        cycle(24'h00F800,1,0,1,1);
        cycle(24'hE1D100,1,0,1,1);
        cycle(24'hFC1234,1,0,1,1);
        cycle(24'hFD1234,1,0,1,1);
        cycle(24'h00C700,1,0,1,1);
        if (reads || writes) $fatal(1,"ROM refill drained private RAM");
        cycle(24'h02000F,1,15);
        cycle(24'h020008,1,8);
        if (reads != 1 || writes) $fatal(1,"both half words need one read");
        map.external_rom[7] = 1;
        cycle(24'h00C700,1,0,1);  // an external slot does require a fence
        if (reads != 2 || writes != 2) $fatal(1,"partial drain");
        mem[1][15:8] = 8'hBB;
        expected[1] = mem[1];
        cycle(24'h020009,1,8'hBB);
        map.all_banks = 1;
        cycle(24'h020009,1,0,1);
        map.all_banks = 0;
        posted_stores();
        retained_lines();
        probe_test();
        slow_dispatch();
        for (int n=0; n<4096; n++) begin
            int off;
            off = $urandom_range(0,n%3 ? 15 : 511);
            if (n%71 == 0) fence();
            if ($urandom_range(0,1)) cycle(24'h020000+off,1,expected[off>>3][8*(off%8) +: 8]);
            else cycle(24'h020000+off,0,$urandom);
        end
        fence();
        $display("PASS GS CPU RAM: direct banks, 128 stores / 16 writes, partial merges, DMA and 4096 random operations");
        $finish;
    end
    initial #5000000 $fatal(1,"RAM test timeout");
endmodule
