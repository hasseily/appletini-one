`timescale 1ns / 1ps
// Single-clock request or reply queue. The registered head can be replaced
// on the same edge that the consumer retires it. A push into an empty queue
// bypasses the array, so the consumer sees it on the next clock.
module vtw_cycle_queue #(
    parameter int WIDTH = 8,
    parameter int ADDR_BITS = 4
) (
    input  logic clk, rstn,
    input  logic push, pop,
    input  logic [WIDTH-1:0] data,
    output logic [WIDTH-1:0] head,
    output logic valid, full, room_for_two
);
    localparam int DEPTH = 1 << ADDR_BITS;
    logic [ADDR_BITS:0] count;
    logic [ADDR_BITS-1:0] wr, rd;
    (* ram_style = "distributed" *) logic [WIDTH-1:0] tail [0:DEPTH-1];
    wire take = valid && pop;
    wire put = push && !full;
    wire bypass = !valid || (take && count == 1);
    assign valid = count != 0;
    assign full = count[ADDR_BITS];
    assign room_for_two = count <= DEPTH - 2;

    always_ff @(posedge clk) begin
        if (!rstn) begin
            count <= 0;
            rd <= 0;
            wr <= 0;
        end else begin
            if (put != take)
                count <= put ? count + 1'b1 : count - 1'b1;
            if (put && !bypass) begin
                tail[wr] <= data;
                wr <= wr + 1'b1;
            end
            if (take && count > 1) begin
                head <= tail[rd];
                rd <= rd + 1'b1;
            end else if (put && bypass)
                head <= data;
        end
    end
`ifndef SYNTHESIS
    always @(posedge clk)
        if (rstn && push && full)
            $fatal(1, "Accelerator queue overflow");
`endif
endmodule
