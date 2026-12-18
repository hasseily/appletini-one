// Each fixed shade is a function of at most six input bits. Build its
// truth table at elaboration so the last pixel stage needs no multiplier.
module video_mask_channel #(parameter integer WIDTH = 5) (
    input wire [WIDTH-1:0] code,
    input wire dim,
    input wire [2:0] dot_shade,
    output logic [WIDTH-1:0] result
);
    localparam integer LEVELS = 1 << WIDTH;
    wire [WIDTH-1:0] top [0:LEVELS-1], side [0:LEVELS-1];
    wire [WIDTH-1:0] quarter [0:LEVELS-1], corner [0:LEVELS-1];
    for (genvar i = 0; i < LEVELS; i++) begin : shades
        // Repeat high bits to RGB888, truncate the loss, then return RGB565.
        localparam integer V = (i << (8-WIDTH)) | (i >> (2*WIDTH-8));
        assign top[i]     = (V - ((V * 2) >> 4)) >> (8-WIDTH);
        assign side[i]    = (V - ((V * 3) >> 4)) >> (8-WIDTH);
        assign quarter[i] = (V - ((V * 4) >> 4)) >> (8-WIDTH);
        assign corner[i]  = (V - ((V * 7) >> 4)) >> (8-WIDTH);
    end
    always_comb begin
        case (dot_shade)
            3'd2: result = top[code];
            3'd3: result = side[code];
            3'd4: result = quarter[code];
            3'd7: result = corner[code];
            default: result = dim ? quarter[code] : code;
        endcase
    end
endmodule

// Tone, coverage and UI holes always follow the output pixels.
module video_pixel_mask (
    input logic pixel_clk, resetn,
    input logic cfg_clk, tone_write,
    input logic [23:0] tone_data,
    input logic [607:0] config_data,
    input logic [15:0] pixel_in,
    input logic [11:0] x, y,
    input logic de_in, hsync_in, vsync_in,
    output logic [15:0] pixel_out,
    output logic de_out, hsync_out, vsync_out
);
    wire [2:0] mode = config_data[2:0];
    wire [3:0] count = config_data[7:4];
    // A nonzero phase means Flood or clipping moved this axis to zero.
    // Count output dots here so odd offsets survive the 2x conversion.
    wire [2:0] phase_x = config_data[14:12];
    wire [3:0] phase_y = config_data[19:16];
    wire [11:0] x0 = config_data[32 +: 12], x1 = config_data[48 +: 12];
    wire [11:0] y0 = config_data[64 +: 12], y1 = config_data[80 +: 12];
    logic [7:0] excluded;
    integer n;
    always_comb begin
        for (n=0; n<8; n=n+1)
            excluded[n] = n < count &&
                x >= config_data[96+n*64 +: 12] &&
                x <  config_data[112+n*64 +: 12] &&
                y >= config_data[128+n*64 +: 12] &&
                y <  config_data[144+n*64 +: 12];
    end

    logic [11:0] local_x0, local_y0;
    logic [7:0] excluded0;
    logic viewport0, scale_2x0;
    wire [11:0] mask_x = scale_2x0 ? local_x0 >> 1 : local_x0;
    wire [11:0] mask_y = scale_2x0 ? local_y0 >> 1 : local_y0;
    logic [15:0] pixels [0:2];
    logic [2:0] modes [0:2];
    logic [2:0] timing [0:2];
    logic enable1, enable2, y_odd1, y_odd2;
    logic [4:0] x_sum1, y_sum1;
    logic [1:0] x_phase2, y_phase2;

    // One table per free framebuffer, written before its tag and FB_BASE.
    // The existing frame mailbox selects a complete table in vertical blank.
    // Separate RAM ports keep the write clock out of the pixel logic.
    (* ram_style = "block" *) logic [4:0] tone_r [0:127], tone_b [0:127];
    (* ram_style = "block" *) logic [5:0] tone_g [0:255];
    wire [6:0] rb_addr = {tone_data[23:22],tone_data[20:16]};
    always_ff @(posedge cfg_clk) begin
        if (tone_write) begin
            tone_g[tone_data[23:16]] <= tone_data[10:5];
            if (!tone_data[21]) begin
                tone_r[rb_addr] <= tone_data[15:11];
                tone_b[rb_addr] <= tone_data[4:0];
            end
        end
    end

    // Read during the existing phase sum, select during its remainder.
    // Neither the four-cycle latency nor the one-pixel cadence changes.
    logic [1:0] bank0;
    logic tone0, tone1;
    logic [4:0] r1, b1;
    logic [5:0] g1;
    always_ff @(posedge pixel_clk) begin
        if (tone0) begin
            r1 <= tone_r[{bank0,pixels[0][15:11]}];
            g1 <= tone_g[{bank0,pixels[0][10:5]}];
            b1 <= tone_b[{bank0,pixels[0][4:0]}];
        end
    end

    // Since 4 == 1 (mod 3), six base-4 digits suffice. Pipeline the sum
    // separately from its bounded 0..18 remainder decoder at 148.5 MHz.
    function automatic [4:0] digit_sum(input [11:0] value);
        digit_sum = {3'b0,value[1:0]} + {3'b0,value[3:2]} +
                    {3'b0,value[5:4]} + {3'b0,value[7:6]} +
                    {3'b0,value[9:8]} + {3'b0,value[11:10]};
    endfunction
    function automatic [1:0] mod3(input [4:0] value);
        case (value)
            0,3,6,9,12,15,18: mod3 = 0;
            1,4,7,10,13,16: mod3 = 1;
            default: mod3 = 2;
        endcase
    endfunction
    // At 2x the outer columns and rows are 0 and 3, the center is 1..2.
    // Use the unscaled position so the 4x4 corners get their own shade.
    wire outer_x = scale_2x0 ? ~^local_x0[1:0] : local_x0[0];
    wire outer_y = scale_2x0 ? ~^local_y0[1:0] : local_y0[0];
    logic [2:0] dot_shade1, dot_shade2;
    wire [1:0] selected = modes[2] == 2 && y_odd2 ?
        (x_phase2 == 2 ? 2'd0 : x_phase2 + 2'd1) : x_phase2;
    wire grid_dim = modes[2] == 3 && (x_phase2 == 2 || y_phase2 == 2);
    wire stripe = modes[2] == 1 || modes[2] == 2;
    wire dim_r = enable2 && (grid_dim || (stripe && selected != 0));
    wire dim_g = enable2 && (grid_dim || (stripe && selected != 1));
    wire dim_b = enable2 && (grid_dim || (stripe && selected != 2));
    wire [15:0] shaded;
    video_mask_channel #(.WIDTH(5)) red   (pixels[2][15:11], dim_r, dot_shade2, shaded[15:11]);
    video_mask_channel #(.WIDTH(6)) green (pixels[2][10:5],  dim_g, dot_shade2, shaded[10:5]);
    video_mask_channel #(.WIDTH(5)) blue  (pixels[2][4:0],   dim_b, dot_shade2, shaded[4:0]);

    integer s;
    always_ff @(posedge pixel_clk) begin
        if (!resetn) begin
            for (s=0; s<3; s=s+1) begin
                pixels[s] <= 0; modes[s] <= 0; timing[s] <= 0;
            end
            local_x0 <= 0; local_y0 <= 0; excluded0 <= 0; viewport0 <= 0;
            scale_2x0 <= 0;
            dot_shade1 <= 0; dot_shade2 <= 0;
            tone0 <= 0; tone1 <= 0; bank0 <= 0;
            enable1 <= 0; enable2 <= 0; y_odd1 <= 0; y_odd2 <= 0;
            x_sum1 <= 0; y_sum1 <= 0; x_phase2 <= 0; y_phase2 <= 0;
            pixel_out <= 0; de_out <= 0; hsync_out <= 0; vsync_out <= 0;
        end else begin
            local_x0 <= |phase_x ? x + {9'd0,phase_x} : x - x0;
            local_y0 <= |phase_y ? y + {8'd0,phase_y} : y - y0;
            scale_2x0 <= config_data[11];
            excluded0 <= excluded;
            viewport0 <= x >= x0 && x < x1 && y >= y0 && y < y1;
            pixels[0] <= pixel_in; modes[0] <= mode;
            timing[0] <= {de_in,hsync_in,vsync_in};
            for (s=1; s<3; s=s+1) begin
                modes[s] <= modes[s-1];
                timing[s] <= timing[s-1];
            end
            bank0 <= config_data[10:9];
            tone0 <= config_data[8];
            tone1 <= tone0;
            pixels[1] <= pixels[0];
            pixels[2] <= tone1 && enable1 ? {r1,g1,b1} : pixels[1];
            enable1 <= viewport0 && !(|excluded0);
            enable2 <= enable1;
            case ({outer_y,outer_x})
                2'b01: dot_shade1 <= 3'd3;
                2'b10: dot_shade1 <= 3'd2;
                2'b11: dot_shade1 <= scale_2x0 ? 3'd7 : 3'd4;
                default: dot_shade1 <= 0;
            endcase
            dot_shade2 <= enable1 && modes[1] == 4 ? dot_shade1 : 3'd0;
            y_odd1 <= mask_y[0]; y_odd2 <= y_odd1;
            x_sum1 <= digit_sum(mask_x); y_sum1 <= digit_sum(mask_y);
            x_phase2 <= mod3(x_sum1); y_phase2 <= mod3(y_sum1);
            pixel_out <= shaded;
            {de_out,hsync_out,vsync_out} <= timing[2];
        end
    end
endmodule
