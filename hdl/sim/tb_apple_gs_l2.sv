`timescale 1ns/1ps
module tb_apple_gs_l2;
    logic clk = 0, rstn = 0, start = 0, run = 0;
    always #3.75 clk = !clk;
    globals::AppleBus_read bus_in;
    logic [23:0] address, sp_addr;
    logic rw, capture = 0, lookup = 0, ramrd = 0, ramwrt = 0;
    logic [7:0] wdata, sp_payload;
    logic cpu_line = 0, sp_local = 0, sp_local_valid = 0, sp_local_last, sp_to_ram;
    logic [63:0] cpu_wline, line_rdata;
    logic line_accept = 0, line_done = 0;
    wire [63:0] line_wdata;
    wire [23:0] line_addr;
    wire [7:0] rdata, sp_local_byte;
    wire line_valid, line_rw, cpu_ack, ready, sp_local_ready, sp_draining, clearing, mirror;
    logic gs_probe = 0, sp_write = 0;
    logic [23:3] gs_probe_addr;
    wire gs_probe_hit, gs_probe_blocked;
    wire [63:0] gs_probe_data;
    logic iie = 0, iie_enable = 0, iie_valid = 0;
    wire iie_issue, iie_accept, iie_done;
    wire [63:0] iie_rline;
    apple_gs_fast_ram dut (
        .gs_probe, .gs_probe_addr, .gs_probe_hit, .gs_probe_blocked, .gs_probe_data,
        .iie_enable, .iie_valid, .iie_rw(rw), .iie_addr(address), .iie_wline(cpu_wline),
        .iie_issue, .iie_accept, .iie_done, .iie_rline,
        .clk, .rstn, .start, .busy(rstn && !iie), .run, .bus_in, .mode(2'd2), .clearing,
        .private_video(1'b1), .video_ready(1'b1), .bank_latch(1'b1), .slow_local(1'b1),
        .capture, .lookup, .retire(1'b0), .io_cycle(1'b0), .initial_slots('0),
        .initial_intcxrom(1'b0), .initial_intc8rom(1'b0), .installed_rom3(1'b1),
        .address, .wdata, .rw, .vector_n(1'b1), .ramrd, .ramwrt, .flat_low(1'b0),
        .ready, .rdata, .mirror, .sp_copy(1'b0), .sp_write, .data_tick(1'b0), .sp_wdata('0),
        .sp_addr, .sp_local, .sp_local_valid, .sp_local_last, .sp_to_ram, .sp_payload,
        .sp_local_ready, .sp_draining, .sp_local_byte, .sh_rdata('0),
        .cpu_line, .cpu_wline, .cpu_ack, .line_valid, .line_rw, .line_addr, .line_wdata,
        .line_accept, .line_done, .line_rdata
    );

    // Stall both request and response. Poison the input on writes and
    // outside the completion clock to catch early or wrong-source fills.
    logic [63:0] mem [0:2097151];
    wire port_valid = iie ? iie_issue : line_valid;
    wire port_rw = iie ? rw : line_rw;
    wire [23:0] port_addr = iie ? address : line_addr;
    wire [63:0] port_data = iie ? cpu_wline : line_wdata;
    int reads, writes;
    initial forever begin
        logic [88:0] command;
        @(negedge clk);
        if (port_valid) begin
            command = {port_rw, port_addr, port_data};
            if (port_addr[2:0]) $fatal(1,"unaligned PSRAM access");
            repeat (2) begin
                @(negedge clk);
                if (!port_valid || command !== {port_rw, port_addr, port_data})
                    $fatal(1,"PSRAM command changed");
            end
            line_accept = 1;
            @(negedge clk);
            line_accept = 0;
            #1ps; // Let the requester drop valid after the handshake.
            repeat (3) begin
                if (port_valid || iie_done || ready || cpu_ack || sp_local_ready)
                    $fatal(1,"early response or overlapping PSRAM command");
                @(negedge clk);
            end
            if (port_rw) begin
                reads++;
                line_rdata = mem[port_addr[23:3]];
            end else begin
                writes++;
                mem[port_addr[23:3]] = port_data;
            end
            line_done = 1;
            @(negedge clk);
            line_done = 0;
            line_rdata = 'x;
        end
    end

    task automatic takeover;
        run = 0;
        start = 1;
        @(negedge clk);
        start = 0;
        while (clearing) @(negedge clk);
        run = 1;
        @(negedge clk);
        reads = 0;
        writes = 0;
    endtask

    task automatic cpu(input logic [23:0] a, input bit rd, input logic [63:0] value);
        address = a;
        rw = rd;
        cpu_wline = rd ? 'x : value;
        cpu_line = 1;
        do @(negedge clk); while (!cpu_ack);
        if ((rd ? line_wdata : mem[a[23:3]]) !== value)
            $fatal(1,"CPU line mismatch %h expected %h",a,value);
        @(negedge clk);
        cpu_line = 0;
    endtask

    task automatic paced(input logic [23:0] a, input bit rd, input logic [7:0] value,
                         input bit expect_mirror=0);
        address = a;
        rw = rd;
        wdata = value;
        capture = 1;
        @(negedge clk);
        capture = 0;
        lookup = 1;
        do @(negedge clk); while (!ready);
        if (mirror !== expect_mirror || (rd && !mirror && rdata !== value))
            $fatal(1,"paced mismatch %h got %h mirror=%b",a,rdata,mirror);
        lookup = 0;
        repeat (2) @(negedge clk);
    endtask

    task automatic dma(input logic [23:0] a, input bit wr, last, input logic [7:0] value);
        sp_addr = a;
        sp_to_ram = wr;
        sp_local_last = last;
        sp_payload = value;
        sp_local = 1;
        sp_local_valid = 1;
        do @(negedge clk); while (!sp_local_ready);
        if (!wr && sp_local_byte !== value) $fatal(1,"DMA mismatch %h",a);
        @(negedge clk);
        sp_local_valid = 0;
        repeat (2) @(negedge clk);
    endtask

    task automatic end_dma;
        sp_local = 0;
        do @(negedge clk); while (sp_draining);
    endtask

    task automatic probe(input logic [23:0] a, input bit hit, input logic [63:0] value);
        @(negedge clk);
        gs_probe = 1;
        gs_probe_addr = a[23:3];
        @(negedge clk);
        if (gs_probe_hit !== hit || (hit && gs_probe_data !== value) || line_valid)
            $fatal(1,"bad probe %h hit=%b data=%h",a,gs_probe_hit,gs_probe_data);
        gs_probe = 0;
        @(negedge clk);
        if (gs_probe_hit || line_valid) $fatal(1,"persistent probe or speculative PSRAM");
    endtask

    task automatic counts(input int r, w);
        if (reads != r || writes != w)
            $fatal(1,"expected %0d reads %0d writes, got %0d and %0d",r,w,reads,writes);
    endtask

    task automatic iie_line(input logic [23:0] a, input bit rd, input logic [63:0] value,
                            input bit hold = 0);
        rw = rd;
        address = a;
        cpu_wline = rd ? 'x : value;
        iie_valid = 1;
        do @(posedge clk); while (!iie_accept);
        if (iie_done) $fatal(1,"//e early response");
        @(negedge clk);
        iie_valid = 0;
        if (hold) iie_enable = 0;
        do @(posedge clk); while (!iie_done);
        if ((rd ? iie_rline : mem[a[23:3]]) !== value)
            $fatal(1,"//e line mismatch %h read=%b expected %h got %h",a,rd,value,iie_rline);
        @(negedge clk);
    endtask

    localparam logic [23:0] A = 24'h020000, CONFLICT = 24'h030200;
    localparam logic [63:0] DATA = 64'h7766554433221100;
    initial begin
        bus_in = '0;
        bus_in.res = 1;
        repeat (20) @(negedge clk);
        rstn = 1;
        takeover();
        for (int i=0; i<512; i++) begin
            mem[A[23:3]+i] = DATA ^ i;
            cpu(A+8*i,1,DATA ^ i);
        end
        for (int i=511; i>=0; i--) cpu(A+8*i,1,DATA ^ i);
        counts(512,0);
        sp_write = 1; // idle SmartPort with its last direction held
        probe(A,1,DATA);
        sp_write = 0;
        probe(CONFLICT,0,0);
        // An ordinary CPU line and a simultaneous probe need different slots.
        gs_probe = 1;
        gs_probe_addr = A[23:3];
        cpu(A+8,1,DATA ^ 1);
        if (gs_probe_hit) $fatal(1,"probe stole demand port");
        gs_probe = 0;
        counts(512,0);
        // A16 and A9 cancel in the index. The bank must still distinguish them.
        mem[CONFLICT[23:3]] = ~DATA;
        cpu(CONFLICT,1,~DATA);
        cpu(A,1,DATA);
        cpu(A+8,1,DATA ^ 1);
        counts(514,0);
        cpu(CONFLICT,0,DATA);
        dma(CONFLICT+1,0,1,8'h11);
        end_dma();
        counts(514,1);
        // Discard an unfinished SmartPort merge. A new, unaligned command
        // must preserve every byte outside its transfer.
        gs_probe = 1;
        dma(CONFLICT+1,1,0,8'hAA);
        if (!gs_probe_blocked || gs_probe_hit) $fatal(1,"probe during SmartPort merge");
        gs_probe = 0;
        end_dma();
        cpu(CONFLICT,1,DATA);
        dma(CONFLICT+2,1,0,8'hBB);
        dma(CONFLICT+3,1,1,8'hCC);
        end_dma();
        cpu(CONFLICT,1,64'h77665544_CCBB1100);
        probe(CONFLICT,1,64'h77665544_CCBB1100);
        paced(CONFLICT+3,1,8'hCC);
        paced(CONFLICT+7,0,8'hDD);
        cpu(CONFLICT,1,64'hDD665544_CCBB1100);
        counts(514,3);
        cpu(A,1,DATA);
        cpu(CONFLICT,1,64'hDD665544_CCBB1100);
        counts(516,3);

        // Sample each 4 KiB region in both banks across the A15 wrap
        // without allocating PSRAM cache lines.
        for (int bank=0; bank<2; bank++)
            for (int page=2; page<10; page++)
                paced(24'hE00000+(bank<<16)+(page<<12),0,bank*16+page);
        for (int bank=0; bank<2; bank++)
            for (int page=2; page<10; page++)
                paced(24'hE00000+(bank<<16)+(page<<12),1,bank*16+page);
        counts(516,3);

        // A paced write through RAMWRT changes E1, while RAMRD still
        // selects E0. Both physical lines must survive the switch.
        cpu(24'hE00310,0,DATA);
        cpu(24'hE10310,0,~DATA);
        ramwrt = 1;
        paced(24'hE00312,0,8'hAB);
        paced(24'hE00312,1,8'h22);
        ramrd = 1;
        paced(24'hE00312,1,8'hAB);
        cpu(24'hE10310,1,64'h8899AABB_CCABEEFF);
        counts(516,6);
        takeover();
        probe(24'hE10310,0,0);
        ramrd = 0;
        paced(24'hE02000,1,0,1);
        mem[24'hE10310 >> 3] = DATA;
        cpu(24'hE10310,1,DATA);
        cpu(24'hE10310,1,DATA);
        counts(1,0);
        // The //e uses this same physical bank for native or RamWorks
        // memory. Read through the scrub, then exercise every clean slot.
        run = 0;
        iie = 1;
        iie_enable = 1;
        mem[24'hE10310 >> 3] = ~DATA;
        iie_line(24'hE10310,1,~DATA);
        counts(2,0);
        repeat (512) @(negedge clk);
        for (int i=0; i<512; i++) begin
            mem[A[23:3]+i] = DATA ^ i;
            iie_line(A+8*i,1,DATA ^ i);
        end
        for (int i=511; i>=0; i--) iie_line(A+8*i,1,DATA ^ i);
        counts(514,0);
        iie_line(A,0,~DATA);
        iie_line(A,1,~DATA);
        counts(514,1);
        iie_line(CONFLICT,0,DATA);
        iie_line(CONFLICT,1,DATA);
        iie_line(A,1,~DATA);
        counts(515,2);
        // A DMA hold can start while a miss is pending. Complete the
        // request, drain the dirty line, then let DMA replace both.
        iie_line(CONFLICT,1,DATA,1);
        iie_line(A,0,DATA);
        counts(516,3);
        mem[CONFLICT[23:3]] = ~DATA;
        mem[A[23:3]] = 0;
        iie_enable = 1;
        repeat (512) @(negedge clk);
        iie_line(CONFLICT,1,~DATA);
        iie_line(A,1,0);
        counts(518,3);
        // Return to a GS takeover with different contents in the loader.
        iie_enable = 0;
        iie = 0;
        mem[A[23:3]] = DATA;
        takeover();
        cpu(A,1,DATA);
        counts(1,0);
        $display("PASS //e L2: 512 lines, conflicts, dirty writeback, DMA hold and host changes");
        $display("PASS GS L2: 512 lines, conflicts, write-through, SmartPort abort, split slow banks and takeover");
        $finish;
    end
    initial #2000000 $fatal(1,"L2 timeout");
endmodule
