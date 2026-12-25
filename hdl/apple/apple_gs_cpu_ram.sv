`timescale 1ns / 1ps
// Private GS RAM, entirely on the 65816 clock. One guest cycle can be
// outstanding. The address and data stay fixed until completion. A bus
// cycle that can expose memory drains both lines before it reaches the FIFO.
module apple_gs_cpu_ram (
    input logic clk, rstn,
    input globals::gs_ram_map_t map,
    input logic start, rw, vector_n,
    input logic [23:0] addr,
    input logic [7:0] wdata,
    output logic sh_en, sh_we,
    output logic [16:0] sh_addr,
    output logic [7:0] sh_wdata,
    input logic [31:0] sh_word,
    output logic forward_cycle, line_valid, line_rw,
    output logic [23:0] line_addr,
    output logic [63:0] line_wdata,
    input logic accept, response,
    input logic [63:0] rline,
    output logic done, fill,
    output logic [31:0] word,
    output logic [7:0] rbyte,
    input logic retire
);
    typedef enum logic [3:0] {IDLE, ROUTE, BRAM, LOOKUP, ACCESS_LINE, REFILL,
                              WRITEBACK, WAIT_LINE, FENCE, BUS, COMPLETE} state_t;
    state_t state;
    logic [23:0] a;
    logic read_q, vector_q;
    logic [7:0] data_q;
    logic [20:0] tag [0:1];
    logic [63:0] data [0:1];
    logic [7:0] mask [0:1];
    logic [1:0] dirty;
    logic lru, way, draining, reading;
    logic [31:0] result;
    logic can_fill;
    wire [16:0] phys = globals::gs_low_address(map, a[16:0], read_q);
    wire base = a[23:17] == 0;
    wire direct = base && globals::gs_low_ram(map, a[15:0], read_q, vector_q) &&
                  (read_q || !globals::gs_display_write(map, a[15:0], phys[16]));
    wire expansion = !base && !map.all_banks && (!a[23] || (map.extended && a[23:16] < 8'hE0));
    wire hit0 = |mask[0] && tag[0] == a[23:3];
    wire hit1 = |mask[1] && tag[1] == a[23:3];
    wire victim = !mask[0] ? 1'b0 : !mask[1] ? 1'b1 : lru;
    wire [7:0] valid_bytes = mask[way];
    wire [63:0] bytes = data[way];
    wire [2:0] lane = a[2:0];

    assign sh_en = state == ROUTE && direct;
    assign sh_we = !read_q;
    assign sh_addr = phys;
    assign sh_wdata = data_q;
    assign forward_cycle = state == BUS;
    assign line_valid = state == REFILL || state == WRITEBACK;
    assign line_rw = state == REFILL;
    assign line_addr = {tag[way], 3'b0};
    assign line_wdata = bytes;
    assign done = state == COMPLETE;
    assign word = result;
    // Bank one can alias the bank-zero L0 through RAMRD. Drop its
    // logical word on stores, and never allocate bank-one reads in L0.
    assign fill = can_fill;

    always_ff @(posedge clk) begin
        if (start) begin
            a <= addr;
            read_q <= rw;
            vector_q <= vector_n;
            data_q <= wdata;
        end
        if (!rstn) begin
            state <= IDLE;
            mask[0] <= 0;
            mask[1] <= 0;
            dirty <= 0;
            lru <= 0;
        end else case (state)
            IDLE: if (start) state <= ROUTE;
            ROUTE: begin
                if (direct) begin
                    can_fill <= a[23:16] == 0 && a[15:12] < 12 &&
                                (read_q || map.ramrd == map.ramwrt || a[15:9] == 0);
                    state <= read_q ? BRAM : COMPLETE;
                end else if (expansion) state <= LOOKUP;
                // Local ROM refills cannot observe or change private RAM.
                // Keep dirty expansion lines until an actual bus access.
                else if (read_q && (globals::gs_fixed_rom(map, a) ||
                                    globals::gs_rom_alias(map, a, vector_q))) state <= BUS;
                else state <= FENCE;
            end
            // Register the synchronous BRAM output before the CPU ALU.
            BRAM: begin
                // Select the opcode lane before the microcode ROM.
                result <= sh_word;
                rbyte <= sh_word[8*a[1:0] +: 8];
                state <= COMPLETE;
            end
            COMPLETE: if (retire) state <= IDLE;
            BUS: if (accept) state <= IDLE;
            FENCE: begin
                // Includes the SmartPort command, before the first DMA
                // byte, and entry to any PHI0-paced or remapped access.
                if (|dirty) begin
                    way <= !dirty[0];
                    draining <= 1;
                    state <= &mask[!dirty[0]] ? WRITEBACK : REFILL;
                end else begin
                    mask[0] <= 0;
                    mask[1] <= 0;
                    state <= BUS;
                end
            end
            LOOKUP: begin
                draining <= 0;
                if (hit0 || hit1) begin
                    way <= hit1;
                    state <= ACCESS_LINE;
                end else begin
                    way <= victim;
                    if (dirty[victim]) state <= &mask[victim] ? WRITEBACK : REFILL;
                    else begin
                        tag[victim] <= a[23:3];
                        mask[victim] <= 0;
                        state <= ACCESS_LINE;
                    end
                end
            end
            ACCESS_LINE: begin
                lru <= !way;
                if (!read_q) begin
                    data[way][8*lane +: 8] <= data_q;
                    mask[way][lane] <= 1;
                    dirty[way] <= 1;
                    can_fill <= 1;
                    state <= COMPLETE;
                end else if (valid_bytes[lane]) begin
                    // A just-written byte is readable without fetching
                    // its neighbors. L0 needs all four bytes of its word.
                    rbyte <= bytes[8*lane +: 8];
                    result <= a[2] ? bytes[63:32] : bytes[31:0];
                    can_fill <= a[2] ? &valid_bytes[7:4] : &valid_bytes[3:0];
                    state <= COMPLETE;
                end else state <= REFILL;
            end
            REFILL, WRITEBACK: if (accept) begin
                reading <= line_rw;
                state <= WAIT_LINE;
            end
            WAIT_LINE: if (response) begin
                if (reading) begin
                    for (int i = 0; i < 8; i++)
                        if (!valid_bytes[i]) data[way][8*i +: 8] <= rline[8*i +: 8];
                    mask[way] <= '1;
                    state <= draining || tag[way] != a[23:3] ? WRITEBACK : ACCESS_LINE;
                end else begin
                    dirty[way] <= 0;
                    mask[way] <= 0;
                    state <= draining ? FENCE : LOOKUP;
                end
            end
            default: state <= IDLE;
        endcase
    end
endmodule
