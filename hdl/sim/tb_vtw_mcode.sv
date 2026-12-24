`timescale 1ns/1ps

// Compare the two opcode lanes against a single indexed microcode read.
// Vary the unused lane and stall after each read to catch an ungated mux.
module tb_vtw_mcode;
    import P65C816_pkg::*;
    logic clk = 0, reset_n = 0, en = 0;
    logic fetch, force_brk, use_l0, folded;
    logic [7:0] op, other, ir;
    logic [3:0] state_num;
    MCode_r actual, expected, advanced, skipped;
    for (genvar skip = 0; skip < 2; skip++) begin : g_step
        MCode_r result;
        mcode #(.FETCH_LANES(1), .PARALLEL_STEP(1)) next_step (
            .CLK(clk), .RST_N(reset_n), .EN(en), .FETCH(fetch),
            .FORCE_BRK(force_brk), .USE_L0(use_l0),
            .OP_L0(use_l0 ? op : other), .OP_OTHER(use_l0 ? other : op),
            .FOLD_L0(use_l0 && folded), .FOLD_OTHER(!use_l0 && folded),
            .IR(fetch ? other : ir), .STATE(state_num), .M(result),
            .CURRENT_INDEX(state_num[2:0] - 3'(skip + 1)), .STEP_TWO(skip != 0)
        );
        if (skip == 0) assign advanced = result;
        else assign skipped = result;
    end
    always #3.75 clk = !clk;

    mcode #(.FETCH_LANES(1)) lanes (
        .CLK(clk), .RST_N(reset_n), .EN(en), .FETCH(fetch),
        .FORCE_BRK(force_brk), .USE_L0(use_l0),
        .OP_L0(use_l0 ? op : other), .OP_OTHER(use_l0 ? other : op),
        .FOLD_L0(use_l0 && folded), .FOLD_OTHER(!use_l0 && folded),
        .IR(fetch ? other : ir), .STATE(state_num), .M(actual)
    );
    mcode direct (
        .CLK(clk), .RST_N(reset_n), .EN(en),
        .IR(ir), .STATE(state_num), .M(expected)
    );

    initial begin
        repeat (12) @(negedge clk);
        reset_n = 1;
        for (int i = 0; i < 256; i++) begin
            for (int test = 0; test < 14; test++) begin
                op = i;
                other = ~op;
                use_l0 = test[0];
                fetch = test < 5;
                force_brk = test == 4;
                folded = (test == 2 || test == 3) &&
                         (folds_address_byte(op) || folds_direct_page(op));
                ir = force_brk ? 0 : op;
                state_num = !fetch ? test - 5 :
                            !folded ? 1 : folds_direct_page(op) ? 3 : 2;
                en = 1;
                @(negedge clk);
                if (actual !== expected || advanced !== expected || skipped !== expected)
                    $fatal(1, "Microcode mismatch opcode %h test %d", op, test);
                en = 0;
                use_l0 = !use_l0;
                fetch = !fetch;
                op = 0;
                @(negedge clk);
                if (actual !== expected || advanced !== expected || skipped !== expected)
                    $fatal(1, "Microcode changed during stall opcode %h test %d", i, test);
            end
        end
        $display("VTW MICROCODE PASS");
        $finish;
    end
endmodule
