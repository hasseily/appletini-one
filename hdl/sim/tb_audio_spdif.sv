`timescale 1ns / 1ps

module tb_audio_spdif;
    logic clk = 0, resetn = 0;
    logic [23:0] sample = 1;
    wire tx;
    always #3.75 clk = !clk;
    audio_spdif_pcm_tx dut (
        .clk, .resetn, .enable(1'b1), .mute(1'b0),
        .sample_l(sample), .sample_r(~sample), .spdif_out(tx)
    );

    task automatic half_bit(output logic level);
        do @(posedge clk); while (!dut.half_bit_tick);
        #1 level = tx;
    endtask

    initial begin
        logic [7:0] preamble, want;
        logic [31:4] bits;
        logic prev, a, b;
        if (dut.HALF_BIT_INC != 32'h0BCBE600 ||
            dut.HALF_BIT_INC != 128 * globals::AUDIO_SAMPLE_STEP)
            $fatal(1, "wrong S/PDIF rate");
        repeat (4) @(negedge clk);
        resetn = 1;
        for (int frame = 0; frame <= 192; ++frame) begin
            for (int ch = 0; ch < 2; ++ch) begin
                prev = tx;
                for (int k = 7; k >= 0; --k) half_bit(preamble[k]);
                want = ch ? 8'hE4 : ((frame % 192 == 0) ? 8'hE8 : 8'hE2);
                if (preamble !== (prev ? ~want : want))
                    $fatal(1, "bad preamble at %0d/%0d", frame, ch);
                if (!ch) sample++; // Right must use the saved pair.
                for (int k = 4; k <= 31; ++k) begin
                    prev = tx;
                    half_bit(a);
                    half_bit(b);
                    if (prev === a) $fatal(1, "missing bit transition");
                    bits[k] = a ^ b;
                end
                if ((^bits) !== 0 || bits[30] !== (frame == 25) ||
                    bits[27:4] !== (ch ? ~24'(frame+1) : 24'(frame+1)))
                    $fatal(1, "bad PCM, C or parity at %0d/%0d", frame, ch);
            end
        end
        $display("SPDIF PASS");
        $finish;
    end
endmodule
