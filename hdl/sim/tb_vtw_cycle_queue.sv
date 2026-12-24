`timescale 1ns / 1ps
module check_cycle_queue #(parameter int ADDR_BITS = 4) (
    input logic clk, output bit done
);
    localparam int DEPTH = 1 << ADDR_BITS;
    logic rstn = 0, push = 0, pop = 0;
    logic [15:0] data;
    wire [15:0] head;
    wire valid, full, room_for_two;
    vtw_cycle_queue #(.WIDTH(16), .ADDR_BITS(ADDR_BITS)) dut (.*);

    // Keep a separate ordered list, including the registered head.
    logic [15:0] expected [$];
    initial begin
        for (int i = 0; i < 8192; i++) begin
            @(negedge clk);
            if (valid !== (expected.size() != 0) ||
                full !== (expected.size() == DEPTH) ||
                room_for_two !== (expected.size() <= DEPTH - 2))
                $fatal(1, "Depth %d flags at step %d", DEPTH, i);
            if (valid && head !== expected[0])
                $fatal(1, "Depth %d head at step %d", DEPTH, i);
            rstn = i % 1021 != 1020;
            data = i;
            // First replace a single head, fill, then drain the queue.
            push = !full && (i <= DEPTH || (i > 2*DEPTH && $urandom_range(0, 1)));
            pop = i == 1 || (i > DEPTH && (i <= 2*DEPTH || $urandom_range(0, 1)));
            if (!rstn)
                expected.delete();
            else begin
                if (valid && pop) void'(expected.pop_front());
                if (push) expected.push_back(data);
            end
        end
        done = 1;
    end
endmodule

module tb_vtw_cycle_queue;
    logic clk = 0;
    always #3.75 clk = !clk;
    wire request_done, reply_done;
    check_cycle_queue #(.ADDR_BITS(4)) requests (.clk, .done(request_done));
    check_cycle_queue #(.ADDR_BITS(2)) replies (.clk, .done(reply_done));
    initial begin
        wait (request_done && reply_done);
        $display("VTW CYCLE QUEUE PASS");
        $finish;
    end
endmodule
