`timescale 1ns/1ps
module tb_supersprite_card;
    logic clk = 0, rstn = 0, visible = 0, frame = 0, sample = 0;
    logic [6:0] flags;
    globals::AppleBus_read bus;
    globals::AppleBus_write reply;
    wire [15:0] frames;
    wire [63:0] regs;
    always #5 clk = !clk;
    supersprite_card dut (
        .clk(clk), .rstn(rstn), .ab_read(bus), .ab_write(reply),
        .slot_assign(visible ? 3'd7 : 3'd0), .vblank_tick(frame && visible),
        .ps_status_write(sample), .ps_status_flags(flags),
        .ps_frame(frames), .ps_regs(regs)
    );

    task automatic step;
        @(negedge clk);
    endtask
    task automatic enable_irq;
        bus.rw = 0;
        bus.data_en = 1;
        bus.data = 8'h20;
        step();
        bus.data = 8'h81;
        step();
        bus.data_en = 0;
    endtask
    task automatic status(input logic [7:0] expected);
        bus.rw = 1;
        bus.serve_en = 1;
        step();
        if (reply.wr_data_en !== 1 || reply.wr_data !== expected)
            $fatal(1, "status %h expected %h", reply.wr_data, expected);
        bus.serve_en = 0;
    endtask
    initial begin
        bus = '0;
        bus.res = 1;
        bus.addr = 16'hc0f1;
        step();
        rstn = 1;
        frame = 1;
        enable_irq();
        if (regs[13] !== 0 || frames !== 0) $fatal(1, "hidden write or tick");
        visible = 1;
        frame = 0;
        enable_irq();
        frame = 1;
        step();
        frame = 0;
        step();
        if (reply.assert_irq !== 1 || frames !== 1) $fatal(1, "no IRQ");
        visible = 0;
        #1;
        if (reply.assert_irq !== 0) $fatal(1, "IRQ survived hide");
        step();
        visible = 1;
        step();
        if (reply.assert_irq !== 0) $fatal(1, "stale IRQ");
        sample = 1;
        flags = 7'h64; step();
        flags = 7'h47; step();
        flags = 7'h1f; step();
        flags = 7'h49;
        status(8'h64);
        sample = 0;
        status(8'h49);
        status(8'h1f);
        $display("SuperSprite PASS");
        $finish;
    end
endmodule
