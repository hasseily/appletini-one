`timescale 1ns/1ps
module tb_gs_guest_dma;
    bit clk, rstn, start, granted, sample;
    always #3.75 clk = !clk;
    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out;
    wire request, copy, step, finished, success;
    wire [7:0] value;
    apple_gs_smartport_dma dut(
        .clk, .rstn, .bus_in, .bus_out, .data_tick(sample), .allowed(1'b1),
        .guest(1'b1), .guest_byte(8'hA7), .guest_grant(granted), .guest_bank_valid(1'b1), .guest_bank(8'd0),
        .guest_request(request), .guest_copy(copy), .start, .poll(1'b1),
        .to_ram(1'b0), .base(24'h800), .payload(8'd0), .step, .ram_byte(value),
        .success, .finished);

    task automatic acquire;
        start = 1;
        bus_in.phi0 = 1;
        bus_in.m2sel = 0;
        bus_in.addr = 16'hCFF5;
        @(negedge clk);
        start = 0;
        @(negedge clk);
        if (!request || copy || bus_out.assert_dma) $fatal(1, "guest wait");
        granted = 1;
        bus_in.phi0 = 0;
        @(negedge clk);
        if (!copy) $fatal(1, "guest grant");
        bus_in.m2sel = 1;
        bus_in.addr = 16'h800;
        bus_in.phi0 = 1;
    endtask

    initial begin
        bus_in = '0;
        bus_in.res = 1;
        bus_in.rw = 1;
        repeat (4) @(negedge clk);
        rstn = 1;
        acquire();
        bus_in.data = 8'h12;
        sample = 1;
        @(negedge clk);
        sample = 0;
        granted = 0;
        bus_in.phi0 = 0;
        @(negedge clk);
        if (step || success || !finished || copy) $fatal(1, "grant loss committed old byte");
        @(negedge clk);
        acquire();
        bus_in.data = 8'h57; // The guest must read local RAM, even when the bus disagrees.
        sample = 1;
        @(negedge clk);
        sample = 0;
        bus_in.phi0 = 0;
        @(negedge clk);
        if (!step || value !== 8'hA7) $fatal(1, "stale guest reply");
        // A one-clock low pulse before the next sample must never duplicate a byte.
        bus_in.phi0 = 1;
        @(negedge clk);
        bus_in.phi0 = 0;
        @(negedge clk);
        bus_in.phi0 = 1;
        if (step || success) $fatal(1, "duplicate step");
        $display("PASS GS guest DMA, second byte after early PHI0 fall active=%b", copy);
        $finish;
    end
endmodule
