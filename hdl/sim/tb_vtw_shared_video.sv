`timescale 1ns / 1ps
module tb_vtw_shared_video;
    logic clk = 0, rstn = 0, clear = 0, start = 0, busy = 0, run = 0, private_video = 1;
    always #3.75 clk = !clk;
    logic [16:0] write_addr;
    logic [7:0] write_data;
    logic write_valid = 0, mirror_ready = 0;
    wire write_ready, mirror_valid, drained;
    wire [16:0] mirror_addr;
    wire [7:0] mirror_data;
    logic capture = 0, lookup = 0, rw = 1, video_ready = 1;
    logic [23:0] address = 0;
    logic [7:0] wdata = 0;
    wire video_local, video_valid, clearing, mirror, ready;
    wire [7:0] rdata;
    tb_vtw_shared_video_pair dut (.line_rdata('0), .*);
    int gs_writes = 0, transfers = 0;
    always @(posedge clk) begin
        if (video_local && (write_ready || drained || mirror_valid))
            $fatal(1, "//e scanner active while GS owns graphics");
        if (video_local && dut.gs_gfx_we) gs_writes++;
        if (mirror_valid && mirror_ready) transfers++;
    end

    task automatic send_iie(input logic [16:0] a, input logic [7:0] value);
        while (!write_ready) @(negedge clk);
        write_addr = a;
        write_data = value;
        write_valid = 1;
        @(negedge clk);
        write_valid = 0;
        while (!mirror_valid) @(negedge clk);
        repeat (4) begin
            if (!mirror_valid || {mirror_addr,mirror_data} !== {a,value})
                $fatal(1, "bad //e mirror at %h got %h:%h", a, mirror_addr, mirror_data);
            @(negedge clk);
        end
        mirror_ready = 1;
        @(negedge clk);
        while (!drained) @(negedge clk);
        mirror_ready = 0;
    endtask

    task automatic takeover;
        int before_clear;
        before_clear = gs_writes;
        busy = 1;
        start = 1;
        @(negedge clk);
        start = 0;
        if (!clearing || !video_local) $fatal(1, "GS took no ownership");
        // A reset of the dormant scanner must not disturb the GS clear.
        clear = 1;
        repeat (6) @(negedge clk);
        clear = 0;
        while (clearing) @(negedge clk);
        run = 1;
        @(negedge clk);
        if (gs_writes - before_clear != 65536) $fatal(1, "incomplete GS clear");
    endtask

    task automatic access_gs(input logic [23:0] a, input bit read,
                             input logic [7:0] value, input bit miss = 0);
        int prior;
        prior = gs_writes;
        address = a;
        rw = read;
        wdata = value;
        capture = 1;
        @(negedge clk);
        capture = 0;
        lookup = 1;
        video_ready = read;
        if (!read) begin
            @(negedge clk);
            repeat (4) begin
                if (!video_valid || ready) $fatal(1, "lost GS video backpressure");
                @(negedge clk);
            end
            video_ready = 1;
        end
        do @(negedge clk); while (!ready);
        if (mirror !== miss || (read && !miss && rdata !== value))
            $fatal(1, "GS mismatch %h got %h mirror=%b", a, rdata, mirror);
        if (gs_writes != prior + (!read && a[15:13] != 0))
            $fatal(1, "lost or repeated graphics write at %h", a);
        lookup = 0;
        @(negedge clk);
    endtask

    task automatic release_gs;
        busy = 0;
        run = 0;
        @(negedge clk);
        if (video_local || write_ready) $fatal(1, "scanner skipped clear on handback");
        while (!write_ready) @(negedge clk);
        if (!drained || mirror_valid) $fatal(1, "scanner did not start empty");
    endtask

    initial begin
        repeat (4) @(negedge clk);
        rstn = 1;
        send_iie(17'h12000, 8'hAC);
        takeover();
        access_gs(24'hE02000, 1, 0, 1);
        // Exercise the endpoints and the folded A15 boundary in both banks.
        access_gs(24'hE02000, 0, 8'h01);
        access_gs(24'hE07FFF, 0, 8'h02);
        access_gs(24'hE08000, 0, 8'h03);
        access_gs(24'hE09FFF, 0, 8'h04);
        access_gs(24'hE12000, 0, 8'h81);
        access_gs(24'hE17FFF, 0, 8'h82);
        access_gs(24'hE18000, 0, 8'h83);
        access_gs(24'hE19FFF, 0, 8'h84);
        access_gs(24'hE10400, 0, 8'h92);
        access_gs(24'hE10400, 1, 8'h92);
        access_gs(24'hE02000, 1, 8'h01);
        access_gs(24'hE07FFF, 1, 8'h02);
        access_gs(24'hE08000, 1, 8'h03);
        access_gs(24'hE09FFF, 1, 8'h04);
        access_gs(24'hE12000, 1, 8'h81);
        access_gs(24'hE17FFF, 1, 8'h82);
        access_gs(24'hE18000, 1, 8'h83);
        access_gs(24'hE19FFF, 1, 8'h84);
        release_gs();
        // First and last locations used by the GS must not drain with
        // a neighboring //e byte, even when the page flags become dirty.
        send_iie(17'h10001, 8'hB4);
        send_iie(17'h1FFFE, 8'hB5);
        if (transfers != 3) $fatal(1, "stale GS bytes escaped to //e");
        takeover();
        access_gs(24'hE08000, 1, 0, 1);
        access_gs(24'hE17FFF, 1, 0, 1);
        release_gs();
        $display("VTW SHARED VIDEO PASS writes=%0d transfers=%0d", gs_writes, transfers);
        $finish;
    end
    initial begin
        repeat (700000) @(posedge clk);
        $fatal(1, "shared video timed out");
    end
endmodule
