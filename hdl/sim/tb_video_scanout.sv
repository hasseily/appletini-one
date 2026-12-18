`timescale 1ns / 1ps

// Use the actual asymmetric XPM FIFO. A stub that only counts reads
// cannot detect a duplicated first pixel and a missing last pixel.
module tb_video_scanout;
    logic clk = 0, pixel_clk = 0, resetn = 0, pixel_resetn = 0;
    always #3.333 clk = ~clk;
    always #3.367 pixel_clk = ~pixel_clk;

    globals::AxiSimple_common cfg;
    AxiSimple_if bus();
    Axi3_read_if #(.DATA_WIDTH(64)) axi();
    wire [4:0] red, blue;
    wire [5:0] green;
    wire [2:0] red_low, blue_low;
    wire [1:0] green_low;
    wire de;
    video_top dut (
        .clk(clk), .resetn(resetn), .pixel_clk(pixel_clk),
        .pixel_resetn(pixel_resetn), .pixel_locked(1'b1),
        .apple_video_mode_50hz(1'b0), .apple_vblank_start_pulse(1'b0),
        .as_common(cfg), .as_client(bus), .axi_read_if(axi),
        .clock_awready(1'b0), .clock_wready(1'b0),
        .clock_bresp(2'b00), .clock_bvalid(1'b0),
        .dvi_red(red), .dvi_grn(green), .dvi_blu(blue),
        .dvi_red_low(red_low), .dvi_grn_low(green_low),
        .dvi_blu_low(blue_low), .dvi_de(de)
    );

    // Every pixel in the first three rows has a distinct nonzero value.
    // Return one 16-beat burst at a time, lowest pixel in the low word.
    localparam logic [31:0] BASE = 32'h3e000000;
    logic [15:0] first;
    logic [4:0] remaining = 0;
    assign axi.arready = remaining == 0;
    assign axi.rvalid = remaining != 0;
    assign axi.rlast = remaining == 1;
    assign axi.rresp = 0;
    assign axi.rdata = {first + 16'd3, first + 16'd2, first + 16'd1, first};
    always @(posedge clk) begin
        if (axi.arvalid && axi.arready) begin
            first <= ((axi.araddr - BASE) >> 1) + 1;
            remaining <= {1'b0, axi.arlen} + 5'd1;
        end else if (axi.rvalid && axi.rready) begin
            first <= first + 16'd4;
            remaining <= remaining - 1;
        end
    end

    initial begin
        cfg = '0;
        bus.awvalid = 0;
        repeat (40) @(negedge clk);
        resetn = 1;
        @(negedge clk);
        cfg.wdata = BASE;
        cfg.wstrb = 4'hf;
        bus.awvalid = 1;
        @(negedge clk);
        bus.awvalid = 0;
        repeat (20) @(negedge pixel_clk);
        pixel_resetn = 1;
        repeat (150000) @(negedge pixel_clk);
        $fatal(1, "Timed out waiting for DVI scanout");
    end

    int x = 0, y = 0;
    logic [15:0] expected;
    always @(negedge pixel_clk) begin
        if (de) begin
            expected = y * 1920 + x + 1;
            if ({red, green, blue} !== expected ||
                {red_low, green_low, blue_low} !== {expected[15:13], expected[10:9], expected[4:2]})
                $fatal(1, "DVI (%0d,%0d) expected %h got %h", x, y, expected, {red, green, blue});
            x++;
        end else if (x != 0) begin
            if (x != 1920) $fatal(1, "DVI row %0d has %0d pixels", y, x);
            x = 0;
            y++;
            if (y == 3) begin
                $display("VIDEO SCANOUT PASS: 5760 pixels across three rows");
                $finish;
            end
        end
    end
endmodule
