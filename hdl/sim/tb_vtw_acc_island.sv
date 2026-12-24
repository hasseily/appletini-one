`timescale 1ns / 1ps
// The 65816 island against a plain 65816 on the same random memory image.
// Both must issue the same stores in the same order. The controller model
// answers requests after random delays, offers cache fills at random,
// sends needless notices, and moves the CPU between free and locked mode.
// Each run sets a speed; the CPU must never run ahead of it by more than
// the cycles the pacer may make up.
module tb_vtw_acc_island;
    logic clk = 0;
    always #3.75 clk = !clk;

    logic res_n = 0, permit = 0;
    logic [7:0] pace_clocks = 0;
    wire locked, ready, req_valid, req_respond, req_rw, req_vpa, req_vda, req_active;
    wire [23:0] req_addr;
    wire [15:0] req_pc;
    wire [7:0] req_wdata;
    wire [3:0] req_ticks;
    logic req_pop = 0, reply_valid = 0, reply_fill = 0, reply_writable = 0, reply_free = 0;
    logic [7:0] reply_data = 0;
    logic [31:0] reply_word = 0;
    logic invalidate = 0;

    vtw_acc_island #(.FOLD_OPERANDS(1'b1)) dut (
        .clk(clk), .res_n(res_n), .nmi_n(1'b1), .irq_n(1'b1),
        .permit(permit), .locked(locked), .ready(ready), .pace_clocks(pace_clocks),
        .req_valid(req_valid), .req_respond(req_respond), .req_addr(req_addr), .req_pc(req_pc),
        .req_wdata(req_wdata), .req_rw(req_rw), .req_vpa(req_vpa), .req_vda(req_vda),
        .req_active(req_active), .req_ticks(req_ticks), .req_pop(req_pop),
        .reply_valid(reply_valid), .reply_data(reply_valid ? reply_data : 8'hA5), .reply_fill(reply_fill),
        .reply_word(reply_valid ? reply_word : 32'hDEAD_BEEF),
        .reply_writable(reply_writable), .reply_free(reply_free), .reply_gs(1'b0),
        .invalidate(invalidate)
    );

    // A notice can coincide with a local cache cycle. It must never
    // supply a byte to a waiting CPU or a word to the cache.
    int notices = 0, notices_waiting = 0;
    always @(posedge clk) begin
        if (dut.crst_n && dut.notice_now) begin
            notices++;
            if (dut.sent_q)
                notices_waiting++;
            if ({dut.flush, dut.msg_pop, dut.reply_now, dut.fill_write,
                 dut.sent_q && dut.ce} !== 5'b11000)
                $fatal(1, "Invalidation notice changed CPU or cache data");
        end
    end

    // Memory image: a hash of the address until written. $Cxxx and
    // $D000-$FFFF of bank zero ignore writes. WAI and STP read as NOP.
    int unsigned salt = 1;
    function automatic logic [7:0] image(input logic [23:0] address);
        int unsigned h;
        h = (address ^ salt) * 32'h9E3779B1;
        h = (h ^ (h >> 15)) * 32'h85EBCA77;
        h = h ^ (h >> 13);
        image = h[7:0];
        if (image == 8'hCB || image == 8'hDB)
            image = 8'hEA;
    endfunction
    function automatic bit fixed(input logic [23:0] address);
        return address[23:16] == 8'h00 && address[15:12] >= 4'hC;
    endfunction

    // A posted store changes the CPU view before the external queue
    // drains. Check every bypassed byte against that view, including the
    // first byte of the following word and the target of a taken branch.
    logic [7:0] cpu_mem [int unsigned];
    int stream_reads, next_words;
    always @(posedge clk) if (dut.crst_n && dut.ce) begin
        if (dut.is_store && !fixed(dut.a))
            cpu_mem[dut.a] = dut.wdata;
        if (dut.free_hit && dut.stream) begin
            stream_reads++;
            if (dut.a !== {dut.pbr, dut.pc} ||
                dut.l0_byte !== (cpu_mem.exists(dut.a) ? cpu_mem[dut.a] : image(dut.a)))
                $fatal(1, "Wrong stream byte at %h", dut.a);
            if (dut.take_ahead && dut.ahead_hit) next_words++;
        end
        if ((dut.store_write || dut.drop_write || dut.fill_write) &&
            {dut.low_q, dut.fixed_rom_q, dut.write_lane_q} !==
            {dut.low, dut.fixed_rom, dut.a[1:0]})
            $fatal(1, "Write target changed at %h", dut.a);
    end

    logic [7:0] dut_mem [int unsigned];
    logic [7:0] ref_mem [int unsigned];
    function automatic logic [7:0] dut_read(input logic [23:0] address);
        return dut_mem.exists(address) ? dut_mem[address] : image(address);
    endfunction
    function automatic logic [7:0] ref_read(input logic [23:0] address);
        return ref_mem.exists(address) ? ref_mem[address] : image(address);
    endfunction

    // Reference CPU, one cycle per clock.
    logic ref_rst_n = 0;
    wire [23:0] ref_a;
    wire [7:0] ref_d;
    wire ref_rw, ref_vda, ref_vpa;
    wire [7:0] ref_in = ref_read(ref_a);
    P65C816 #(.SPLIT_READ(1)) reference_cpu (
        .CLK(clk), .RST_N(ref_rst_n), .CE(1'b1), .RDY_IN(1'b1),
        .NMI_N(1'b1), .IRQ_N(1'b1), .ABORT_N(1'b1),
        .D_IN(ref_in), .DIN_L0(ref_in), .DIN_OTHER(ref_in), .DIN_USE_L0(1'b1),
        .OPND_L0(8'd0), .OPND_OTHER(8'd0), .OPND_VALID_L0(1'b0), .OPND_VALID_OTHER(1'b0),
        .FOLD_ADDRESS(), .ADDRESS_READY(), .D_OUT(ref_d), .A_OUT(ref_a), .WE(ref_rw),
        .VPA(ref_vpa), .VDA(ref_vda), .MLB(), .VPB(), .RDY_OUT(), .I_FLAG(),
        .DEBUG_PC(), .BUS_ACTIVE()
    );
    logic [31:0] ref_stores [$];
    always @(posedge clk) begin
        if (ref_rst_n && !ref_rw && ref_vda) begin
            ref_stores.push_back({ref_a, ref_d});
            if (!fixed(ref_a))
                ref_mem[ref_a] = ref_d;
        end
    end

    // Controller model.
    integer stores = 0, replies = 0, fills = 0, posted = 0, ticks = 0, failures = 0;
    logic [31:0] expected;
    bit free_mode = 0;
    task automatic serve;
        logic [23:0] address;
        logic [23:0] base;
        bit cacheable;
        repeat ($urandom_range(0, 3)) @(posedge clk);
        address = req_addr;
        ticks += req_ticks;
        if (req_ticks == 0) begin
            $display("FAIL: request with no ticks");
            failures++;
        end
        if (req_active && !req_rw && req_vda) begin
            stores++;
            if (!req_respond)
                posted++;
            if (ref_stores.size() == 0) begin
                // The reference may not have reached this store yet.
                while (ref_stores.size() == 0) @(posedge clk);
                @(posedge clk);
            end
            expected = ref_stores.pop_front();
            if (expected !== {address, req_wdata}) begin
                if (failures < 10)
                    $display("FAIL: store %0d was %06h=%02h, reference %06h=%02h",
                             stores, address, req_wdata, expected[31:8], expected[7:0]);
                failures++;
            end
            if (!fixed(address))
                dut_mem[address] = req_wdata;
        end
        cacheable = address[23:16] == 0 && address[15:12] != 4'hC;
        base = {address[23:2], 2'b00};
        #0.1;
        req_pop = 1;
        if (req_respond) begin
            replies++;
            reply_valid = 1;
            reply_data = dut_read(address);
            reply_fill = cacheable && req_rw && ($urandom_range(0, 3) != 0);
            reply_word = {dut_read(base + 3), dut_read(base + 2), dut_read(base + 1), dut_read(base)};
            reply_writable = !fixed(address) && ($urandom_range(0, 3) != 0);
            reply_free = free_mode;
            if (reply_fill)
                fills++;
        end
        @(posedge clk);
        #0.1;
        req_pop = 0;
        reply_valid = 0;
    endtask

    always @(posedge clk) begin
        invalidate <= ($urandom_range(0, 399) == 0);
        if ($urandom_range(0, 999) == 0) begin
            free_mode = !free_mode;
        end
        permit <= free_mode && ($urandom_range(0, 1999) != 0);
    end

    // Guest cycles against the time the speed setting allows for them.
    // Account for sixteen clocks of saved credit after startup.
    longint pace_elapsed, pace_spent, pace_peak;
    int pace_settle, paced_runs, pace_failures;
    always @(posedge clk) begin
        if (!res_n) begin
            pace_settle <= 0;
            pace_elapsed <= 0;
            pace_spent <= 0;
            pace_peak <= 0;
        end else if (pace_settle < 64) begin
            pace_settle <= pace_settle + 1;
        end else if (pace_clocks != 0) begin
            pace_elapsed <= pace_elapsed + 1;
            if (dut.ce)
                pace_spent <= pace_spent + longint'(pace_clocks);
            // The most time ever in hand, against the time in hand now.
            if (pace_elapsed - pace_spent > pace_peak)
                pace_peak <= pace_elapsed - pace_spent;
            if (pace_peak - (pace_elapsed - pace_spent) > longint'(16 + int'(pace_clocks) + 1)) begin
                if (pace_failures < 5)
                    $display("FAIL: CPU ahead of its speed at %0t (pace %0d)", $time, pace_clocks);
                pace_failures <= pace_failures + 1;
            end
        end
    end

    initial begin
        for (int run = 0; run < 60; run++) begin
            salt = $urandom;
            res_n = 0;
            case (run % 8)
                0: pace_clocks = 0;
                1: pace_clocks = 4;
                2: pace_clocks = 5;
                3: pace_clocks = 9;
                4: pace_clocks = 15;
                5: pace_clocks = 19;
                6: pace_clocks = 47;
                default: pace_clocks = 130;
            endcase
            if (pace_clocks != 0)
                paced_runs++;
            ref_rst_n = 0;
            dut_mem.delete();
            cpu_mem.delete();
            ref_mem.delete();
            ref_stores.delete();
            repeat (8) @(posedge clk);
            #0.1;
            res_n = 1;
            @(posedge clk);
            #0.1;
            ref_rst_n = 1;
            fork : run_window
                forever begin
                    @(posedge clk);
                    if (req_valid)
                        serve();
                end
                #400us;
            join_any
            disable run_window;
            #0.1;
            req_pop = 0;
            reply_valid = 0;
        end
        $display("island: %0d stores (%0d posted), %0d replies, %0d fills, %0d ticks, %0d failures",
                 stores, posted, replies, fills, ticks, failures);
        $display("island: %0d notices, %0d while awaiting reply", notices, notices_waiting);
        $display("island: %0d stream reads, %0d next words", stream_reads, next_words);
        if (stream_reads > 0 && next_words > 0 && failures == 0 && pace_failures == 0 && paced_runs > 40 && notices_waiting > 0 &&
            stores > 10000 && posted > 1000 && fills > 1000)
            $display("VTW ACC ISLAND PASS");
        else
            $display("VTW ACC ISLAND FAIL");
        $finish;
    end
endmodule
