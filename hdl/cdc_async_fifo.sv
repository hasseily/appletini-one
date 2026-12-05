`timescale 1ns / 1ps
// Small first-word-fall-through FIFO between two unrelated clocks.
// Gray-coded pointers cross through two-stage synchronizers. The payload
// sits in LUT RAM and is read with the reader's own pointer, so an entry
// is stable for at least two reader clocks before the reader can see it.
//
// Each side has its own synchronous reset. Reset both sides together and
// release the writer's reset first or at the same time.
//
// Constrain every path between the two clocks with
// set_max_delay -datapath_only of at most the shorter clock period.
module cdc_async_fifo #(
    parameter int WIDTH = 8,
    parameter int ADDR_BITS = 4,
    // wr_room is high while at least this many entries are free.
    parameter int ROOM = 2
) (
    input  logic             wr_clk,
    input  logic             wr_rstn,
    input  logic             wr_en,
    input  logic [WIDTH-1:0] wr_data,
    output logic             wr_full,
    output logic             wr_room,

    input  logic             rd_clk,
    input  logic             rd_rstn,
    output logic             rd_valid,
    output logic [WIDTH-1:0] rd_data,
    input  logic             rd_pop
);
    localparam int DEPTH = 1 << ADDR_BITS;

    function automatic logic [ADDR_BITS:0] to_gray(input logic [ADDR_BITS:0] value);
        return value ^ (value >> 1);
    endfunction
    function automatic logic [ADDR_BITS:0] from_gray(input logic [ADDR_BITS:0] value);
        logic [ADDR_BITS:0] result;
        result = value;
        for (int shift = 1; shift <= ADDR_BITS; shift++)
            result = result ^ (value >> shift);
        return result;
    endfunction

    (* ram_style = "distributed" *) logic [WIDTH-1:0] mem [0:DEPTH-1];

    logic [ADDR_BITS:0] wr_ptr_q = '0, wr_gray_q = '0;
    logic [ADDR_BITS:0] rd_ptr_q = '0, rd_gray_q = '0;
    (* ASYNC_REG = "TRUE" *) logic [ADDR_BITS:0] rd_gray_meta = '0, rd_gray_sync = '0;
    (* ASYNC_REG = "TRUE" *) logic [ADDR_BITS:0] wr_gray_meta = '0, wr_gray_sync = '0;

    // Writer.
    wire [ADDR_BITS:0] wr_used = wr_ptr_q - from_gray(rd_gray_sync);
    assign wr_full = wr_used[ADDR_BITS];
    assign wr_room = wr_used <= (ADDR_BITS+1)'(DEPTH - ROOM);
    wire wr_accept = wr_en && !wr_full;
    wire [ADDR_BITS:0] wr_ptr_next = wr_ptr_q + (ADDR_BITS+1)'(1);
    always_ff @(posedge wr_clk) begin
        if (wr_accept)
            mem[wr_ptr_q[ADDR_BITS-1:0]] <= wr_data;
    end
    always_ff @(posedge wr_clk) begin
        if (!wr_rstn) begin
            wr_ptr_q <= '0;
            wr_gray_q <= '0;
            rd_gray_meta <= '0;
            rd_gray_sync <= '0;
        end else begin
            rd_gray_meta <= rd_gray_q;
            rd_gray_sync <= rd_gray_meta;
            if (wr_accept) begin
                wr_ptr_q <= wr_ptr_next;
                wr_gray_q <= to_gray(wr_ptr_next);
            end
        end
    end

    // Reader.
    assign rd_valid = rd_gray_q != wr_gray_sync;
    assign rd_data = mem[rd_ptr_q[ADDR_BITS-1:0]];
    wire rd_accept = rd_pop && rd_valid;
    wire [ADDR_BITS:0] rd_ptr_next = rd_ptr_q + (ADDR_BITS+1)'(1);
    always_ff @(posedge rd_clk) begin
        if (!rd_rstn) begin
            rd_ptr_q <= '0;
            rd_gray_q <= '0;
            wr_gray_meta <= '0;
            wr_gray_sync <= '0;
        end else begin
            wr_gray_meta <= wr_gray_q;
            wr_gray_sync <= wr_gray_meta;
            if (rd_accept) begin
                rd_ptr_q <= rd_ptr_next;
                rd_gray_q <= to_gray(rd_ptr_next);
            end
        end
    end
endmodule
