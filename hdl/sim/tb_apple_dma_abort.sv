`timescale 1ns / 1ps

// Focused abort tests for apple_dma_engine. A timeout may stop a SmartPort
// DDR-to-PSRAM copy, but the core may resume only after every accepted AXI
// beat and PSRAM operation has drained.
module tb_apple_dma_abort;

    timeunit 1ns;
    timeprecision 1ps;

    logic clk = 1'b0;
    always #3.75 clk = ~clk;

    logic rstn = 1'b0;
    logic [23:0] req_mc_addr = 24'h020000;
    logic [31:0] req_ddr_addr = 32'h30000000;
    logic [9:0] req_length = 10'd0;
    logic req_rw = 1'b1;
    logic req_valid = 1'b0;
    logic req_abort = 1'b0;
    logic req_ready;
    logic req_done;
    logic req_abort_done;

    logic [20:0] dma_line_addr;
    logic dma_rw;
    logic [63:0] dma_wdata;
    logic dma_valid;
    logic dma_ready = 1'b0;
    logic [63:0] dma_rdata = 64'd0;
    logic dma_rvalid = 1'b0;

    Axi3_read_if #(.ADDR_WIDTH(32), .DATA_WIDTH(64)) axi_read();
    Axi3_write_if #(.ADDR_WIDTH(32), .DATA_WIDTH(64)) axi_write();

    int fails = 0;
    int psram_write_accepts = 0;

    apple_dma_engine #(.LENGTH_W(10)) dut (
        .clk(clk),
        .rstn(rstn),
        .req_mc_addr(req_mc_addr),
        .req_ddr_addr(req_ddr_addr),
        .req_length(req_length),
        .req_rw(req_rw),
        .req_valid(req_valid),
        .req_abort(req_abort),
        .req_ready(req_ready),
        .req_done(req_done),
        .req_abort_done(req_abort_done),
        .dma_line_addr(dma_line_addr),
        .dma_rw(dma_rw),
        .dma_wdata(dma_wdata),
        .dma_valid(dma_valid),
        .dma_ready(dma_ready),
        .dma_rdata(dma_rdata),
        .dma_rvalid(dma_rvalid),
        .axi_hp1_read(axi_read),
        .axi_hp1_write(axi_write)
    );

    task automatic check(input bit condition, input string message);
        if (!condition) begin
            $display("FAIL: %s", message);
            fails++;
        end
    endtask

    task automatic start_write(input logic [9:0] length);
        wait (req_ready);
        @(negedge clk);
        req_length = length;
        req_valid = 1'b1;
        @(negedge clk);
        req_valid = 1'b0;
    endtask

    task automatic send_read_beat(input logic [63:0] data);
        wait (axi_read.rready);
        @(negedge clk);
        axi_read.rdata = data;
        axi_read.rvalid = 1'b1;
        @(negedge clk);
        axi_read.rvalid = 1'b0;
    endtask

    // Cross a page after one DDR beat, with and without a trailing
    // partial PSRAM line that reuses the last DDR beat.
    task automatic boundary_copy(input int offset);
        logic [63:0] line [0:128];
        logic [63:0] data;
        int beat, count, lines;
        lines = (offset + 1023 + 7) / 8;
        req_mc_addr = offset;
        req_ddr_addr = 32'h30000ff8;
        dma_ready = 0;
        for (int reverse = 0; reverse < 2; reverse++) begin
            req_rw = !reverse;
            start_write(1023);
            beat = 0;
            count = 0;
            while (!req_done) begin
                @(negedge clk);
                if (axi_read.arvalid || axi_write.awvalid) begin
                    check(count == 0, "overlapping bursts");
                    count = 1 + (reverse ? axi_write.awlen : axi_read.arlen);
                    check((reverse ? axi_write.awaddr : axi_read.araddr) ==
                          req_ddr_addr + beat * 8, "burst address");
                    if (!beat) check(count == 1, "split at 4 KiB");
                end
                if (axi_read.rready) begin
                    for (int b = 0; b < 8; b++) data[b*8 +: 8] = 8'(beat*8+b);
                    axi_read.rdata = data;
                    axi_read.rvalid = 1;
                    beat++;
                    count--;
                end else axi_read.rvalid = 0;
                dma_rvalid = dma_ready;
                dma_ready = dma_valid && !dma_ready;
                if (dma_ready) begin
                    check(dma_line_addr < lines, "PSRAM end guard");
                    if (dma_rw)
                        dma_rdata = reverse ? line[dma_line_addr] : '1;
                    else
                        line[dma_line_addr] = dma_wdata;
                end
                axi_write.bvalid = axi_write.bready;
                if (axi_write.wvalid) begin
                    check(axi_write.wlast == (count == 1), "burst end");
                    check(axi_write.wstrb == (beat == 127 ? 8'h7f : 8'hff),
                          "DDR end guard");
                    for (int b = 0; b < 8; b++)
                        if (axi_write.wstrb[b])
                            check(axi_write.wdata[b*8 +: 8] == 8'(beat*8+b),
                                  "round trip byte");
                    beat++;
                    count--;
                end
            end
            check(beat == 128 && count == 0, "1023-byte copy");
            for (int i = 0; i < lines * 8; i++)
                check(line[i/8][(i%8)*8 +: 8] ==
                      ((i < offset || i >= offset + 1023) ? 8'hff : 8'(i-offset)),
                      "PSRAM byte or partial-line guard");
        end
    endtask

    always @(posedge clk) begin
        if (dma_valid && dma_ready && !dma_rw)
            psram_write_accepts <= psram_write_accepts + 1;
    end

    initial begin
        axi_read.arready = 1'b1;
        axi_read.rdata = 64'd0;
        axi_read.rresp = 2'b00;
        axi_read.rlast = 1'b0;
        axi_read.rvalid = 1'b0;
        axi_write.awready = 1'b1;
        axi_write.wready = 1'b1;
        axi_write.bresp = 2'b00;
        axi_write.bvalid = 1'b0;

        repeat (8) @(posedge clk);
        rstn = 1'b1;
        repeat (4) @(posedge clk);

        // A stalled AR remains an obligation even if the caller cancels.
        axi_read.arready = 0;
        start_write(10'd64);
        wait (axi_read.arvalid);
        @(negedge clk);
        req_abort = 1;
        repeat (3) begin
            @(negedge clk);
            check(axi_read.arvalid && axi_read.araddr == req_ddr_addr &&
                  axi_read.arlen == 7 && !req_abort_done, "stalled AR held");
        end
        axi_read.arready = 1;
        for (int beat = 0; beat < 8; beat++) begin
            send_read_beat(64'h1000 + 64'(beat));
            if (beat != 7)
                check(!req_abort_done,
                      $sformatf("abort waits after AXI beat %0d", beat + 1));
        end
        wait (req_abort_done);
        check(psram_write_accepts == 0,
              "AXI-drain abort launches no PSRAM write");
        @(negedge clk);
        req_abort = 1'b0;
        wait (req_ready);

        // Simulate the registered admission pulse from psram_simple.
        start_write(64);
        send_read_beat(64'h8877665544332211);
        wait (dma_valid && !dma_rw);
        @(posedge clk);
        @(negedge clk);
        dma_ready = 1;
        req_abort = 1;
        @(negedge clk);
        dma_ready = 0;
        check(!dma_valid && !req_abort_done, "await admitted write");
        dma_rvalid = 1;
        @(negedge clk);
        dma_rvalid = 0;
        for (int beat = 1; beat < 8; beat++) begin
            check(!req_abort_done && !dma_valid, "unread DDR data");
            send_read_beat(beat);
        end
        wait (req_abort_done);
        @(negedge clk);
        req_abort = 0;

        dma_ready = 1;
        start_write(8);
        send_read_beat(64'h0123456789abcdef);
        wait (dma_valid && !dma_rw);
        check(dma_wdata == 64'h0123456789abcdef, "fresh data after drain");
        @(posedge clk);
        @(negedge clk);
        dma_rvalid = 1;
        @(negedge clk);
        dma_rvalid = 0;
        wait (req_done);

        // Abort after admission while waiting for the memory response.
        psram_write_accepts = 0;
        start_write(8);
        send_read_beat(64'h8877665544332211);
        wait (dma_valid && !dma_rw && dma_ready);
        @(posedge clk);
        @(negedge clk);
        req_abort = 1'b1;
        repeat (10) begin
            @(posedge clk);
            check(!req_abort_done,
                  "abort waits for accepted PSRAM write response");
        end
        check(psram_write_accepts == 1,
              "only the accepted PSRAM write reached the memory port");
        @(negedge clk);
        dma_rvalid = 1'b1;
        @(negedge clk);
        dma_rvalid = 1'b0;
        wait (req_abort_done);
        check(psram_write_accepts == 1,
              "PSRAM drain abort launches no later write");
        @(negedge clk);
        req_abort = 1'b0;
        wait (req_ready);

        req_rw = 0;
        start_write(64);
        wait (axi_write.awvalid);
        @(posedge clk);
        @(negedge clk);
        req_abort = 1;
        for (int beat = 0; beat < 8; beat++) begin
            wait (dma_valid && dma_rw);
            @(posedge clk);
            @(negedge clk);
            dma_rvalid = 1;
            @(negedge clk);
            dma_rvalid = 0;
            wait (axi_write.wvalid);
            check(!req_abort_done && axi_write.wlast == (beat == 7),
                  "finish promised W beats");
        end
        wait (axi_write.bready);
        @(negedge clk);
        check(!req_abort_done && !req_done, "wait for B");
        axi_write.bvalid = 1;
        @(negedge clk);
        axi_write.bvalid = 0;
        check(req_abort_done && !req_done, "abort wins over success");
        req_abort = 0;
        boundary_copy(1);
        boundary_copy(7);
        if (fails == 0) $display("APPLE DMA ABORT PASS");
        else            $display("APPLE DMA ABORT FAILED: %0d checks", fails);
        $finish;
    end

    initial begin
        #2ms;
        $display("APPLE DMA ABORT FAIL: global timeout");
        $finish;
    end

endmodule
