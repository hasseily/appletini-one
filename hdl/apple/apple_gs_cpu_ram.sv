`timescale 1ns / 1ps
// Private GS RAM on the 65816 clock. A store retires into the shadow
// write register or expansion queue. Hits see the CPU's updated L0.
// All other requests wait for the older stores to reach RAM or the two
// write-back lines. A bus access that can expose RAM drains those too.
module apple_gs_cpu_ram (
    input logic clk, rstn,
    input globals::gs_ram_map_t map,
    input logic start, rw, vector_n, pc_read, cancel_probe,
    output logic gs_probe,
    output logic [23:3] gs_probe_addr,
    input logic gs_probe_hit, gs_probe_blocked,
    input logic [63:0] gs_probe_data,
    output logic [31:0] upper_word,
    output logic upper_valid,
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
    input logic retire, drain,
    output logic busy, waiting_line
);
    typedef enum logic [3:0] {IDLE, BRAM, LOOKUP, ACCESS_LINE, REFILL,
                              WRITEBACK, WAIT_LINE, FENCE, BUS, COMPLETE, CHECK_DIRTY} state_t;
    state_t state;
    logic [23:0] a, line_target;
    logic read_q, vector_q, pending, direct, expansion, shadow_write, line_store, display_store;
    logic [7:0] data_q, line_byte;
    logic [16:0] phys;
    logic [20:0] tag [0:1];
    logic [63:0] data [0:1];
    logic [7:0] mask [0:1];
    logic [1:0] dirty;
    logic lru, way, draining, reading, fence_to_bus;
    logic [31:0] result;
    logic can_fill;
    wire [16:0] low_address = globals::gs_low_address(map, addr[16:0], rw);
    wire base = addr[23:17] == 0;
    // Store the physical bank in the queue and tag. A split RAMRD/RAMWRT
    // map can give the same logical byte two different destinations.
    wire local_slow = globals::gs_slow_ram(map, addr);
    wire slow_aux = (addr[16] && map.bank_latch) || globals::gs_use_aux(map, addr[15:0], rw);
    wire display = base && !rw && globals::gs_display_write(map, addr[15:0], low_address[16]);
    // These reads sample the keyboard, switches (including VBL), scan
    // counters or pushbuttons. Still perform the bus cycle every time.
    // C010 clears the strobe. Keep it and all device accesses ordered.
    wire status_read = read_q && vector_q && globals::gs_iolc(map, a[23:16]) &&
                       a[15:8] == 8'hC0 &&
                       (a[7:0] == 8'h00 || (a[7:4] == 1 && |a[3:0]) ||
                        a[7:1] == 7'h17 || (a[7:2] == 6'h18 && |a[1:0]));
    wire rom_read = read_q && (globals::gs_fixed_rom(map, a) ||
                               globals::gs_rom_alias(map, a, vector_q));
    wire hit0 = |mask[0] && tag[0] == line_target[23:3];
    wire hit1 = |mask[1] && tag[1] == line_target[23:3];
    wire victim = !mask[0] ? 1'b0 : !mask[1] ? 1'b1 : lru;
    wire [7:0] valid_bytes = mask[way];
    wire [63:0] bytes = data[way];
    wire [2:0] lane = line_target[2:0];

    // A queued expansion byte is already a physical address. Take its
    // data and tag together, even if a dirty victim needs two requests.
    wire queued, full;
    wire [31:0] head;
    wire post = pending && !read_q && expansion;
    wire pop = state == IDLE && queued;
    vtw_cycle_queue #(.WIDTH(32), .ADDR_BITS(2)) stores_i (
        .clk, .rstn, .push(post && retire), .data({a, data_q}), .pop,
        .valid(queued), .head, .full, .room_for_two()
    );
    wire issue = state == IDLE && !queued && pending && !post;
    // Issue the mapped demand read in parallel with the two local tags.
    // A local match always wins, even if only one dirty byte is present.
    wire stop_probe = !rstn || drain || cancel_probe || gs_probe_blocked;
    // Cancel at the result register. A discarded read has no side effects,
    // and the BRAM enable need not wait for a change in bus permission.
    wire demand = issue && expansion && read_q && vector_q;
    logic demand_q, early_hit;
    logic [63:0] early_line;
    always_ff @(posedge clk) begin
        demand_q <= demand && !stop_probe;
        early_hit <= demand_q && state == LOOKUP && !line_store && !hit0 && !hit1 &&
                     gs_probe_hit && !stop_probe;
        early_line <= gs_probe_data;
    end

    // Look one line ahead in installed linear RAM only. The registered
    // address keeps the PC increment off the shared BRAM address path.
    // Never read past the program bank or fetch a miss from PSRAM.
    logic [23:3] next_line, tried_line, fetch_tag;
    logic arm, tried, fetch_q, fetch_valid;
    logic [63:0] fetch_data;
    wire linear = map.enabled && !map.all_banks && !base &&
                  (!addr[23] || (map.extended && addr[23:16] < 8'hE0));
    wire idle_pipe = !pending && !queued && !shadow_write && state == IDLE;
    wire cancel_fetch = stop_probe || (start && !rw);
    wire fetch = arm && idle_pipe && !(tried && next_line == tried_line);
    assign gs_probe = demand || fetch;
    assign gs_probe_addr = pending ? a[23:3] : next_line;
    // New stores discard the prediction. Reject a hit on an older dirty
    // line too. No queued or active store can overlap a fetch launch.
    wire dirty_match = (dirty[0] && tag[0] == next_line) ||
                       (dirty[1] && tag[1] == next_line);
    always_ff @(posedge clk) begin
        next_line <= {addr[23:16], addr[15:3] + 13'd1};
        arm <= !cancel_fetch && pc_read && rw && vector_n && linear && !(&addr[15:3]);
        fetch_q <= fetch && !cancel_fetch && !dirty_match;
        if (cancel_fetch) begin
            tried <= 0;
            fetch_valid <= 0;
        end else begin
            if (fetch) begin
                tried <= 1;
                tried_line <= next_line;
            end
            if (fetch_q && gs_probe_hit) begin
                fetch_valid <= 1;
                fetch_tag <= tried_line;
                fetch_data <= gs_probe_data;
            end
        end
    end
    wire fetch_use = start && pc_read && rw && vector_n && linear && idle_pipe &&
                     fetch_valid && !stop_probe && fetch_tag == addr[23:3];
    wire low_store = issue && direct && !read_q;
    wire must_drain = drain && (|mask[0] || |mask[1]);
    assign busy = pending || queued || state != IDLE || shadow_write || must_drain;
    assign waiting_line = state == WAIT_LINE;
    // The shadow write commits on the clock after retirement. A new
    // start may replace the address and data only on that same edge.
    assign sh_en = rstn && (shadow_write || (issue && direct && read_q));
    assign sh_we = shadow_write;
    assign sh_addr = phys;
    assign sh_wdata = data_q;
    assign forward_cycle = state == BUS;
    assign line_valid = state == REFILL || state == WRITEBACK;
    assign line_rw = state == REFILL;
    assign line_addr = {tag[way], 3'b0};
    assign line_wdata = bytes;
    assign done = state == COMPLETE || low_store || (post && !full);
    assign word = result;
    // Bank one can alias the bank-zero L0 through RAMRD. Drop its
    // logical word on stores, and never allocate bank-one reads in L0.
    assign fill = (pending && expansion) || can_fill;

    always_ff @(posedge clk) begin
        if (start) begin
            upper_valid <= 0;
            a <= {addr[23:17], local_slow ? slow_aux : addr[16], addr[15:0]};
            read_q <= rw;
            vector_q <= vector_n;
            data_q <= wdata;
            phys <= low_address;
            display_store <= display;
            direct <= base && !display && globals::gs_low_ram(map, addr[15:0], rw, vector_n);
            expansion <= local_slow || (!base && !map.all_banks &&
                         (!addr[23] || (map.extended && addr[23:16] < 8'hE0)));
            can_fill <= addr[23:16] == 0 && addr[15:12] < 12 &&
                        (rw || map.ramrd == map.ramwrt || addr[15:9] == 0);
        end
        shadow_write <= rstn && low_store && retire;
        if (!rstn) pending <= 0;
        else if (start) pending <= !fetch_use;
        else if ((post && retire) || (issue && (!low_store || retire))) pending <= 0;
        if (!rstn) begin
            state <= IDLE;
            mask[0] <= 0;
            mask[1] <= 0;
            dirty <= 0;
            lru <= 0;
        end else case (state)
            IDLE: begin
                fence_to_bus <= issue;
                if (fetch_use) begin
                    result <= addr[2] ? fetch_data[63:32] : fetch_data[31:0];
                    rbyte <= fetch_data[8*addr[2:0] +: 8];
                    upper_word <= fetch_data[63:32];
                    upper_valid <= 1;
                    can_fill <= 1;
                    state <= COMPLETE;
                end else if (pop) begin
                    {line_target, line_byte} <= head;
                    line_store <= 1;
                    state <= LOOKUP;
                end else if (issue) begin
                    if (direct) begin
                        if (read_q) state <= BRAM;
                    end else if (expansion) begin
                        line_target <= a;
                        line_store <= 0;
                        state <= LOOKUP;
                    // A shadow write targets only low RAM and video.
                    // Let the boot master complete it (including any
                    // mirror or SCB transfer) without evicting expansion.
                    end else if (!drain && (rom_read || status_read || display_store)) state <= BUS;
                    else state <= FENCE;
                end else if (!pending && must_drain) state <= FENCE;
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
                    state <= fence_to_bus ? BUS : IDLE;
                end
            end
            LOOKUP: begin
                draining <= 0;
                if (hit0 || hit1) begin
                    way <= hit1;
                    state <= ACCESS_LINE;
                end else begin
                    way <= victim;
                    if (dirty[victim]) begin
                        if (demand_q) state <= CHECK_DIRTY;
                        else state <= &mask[victim] ? WRITEBACK : REFILL;
                    end else begin
                        tag[victim] <= line_target[23:3];
                        mask[victim] <= 0;
                        state <= ACCESS_LINE;
                    end
                end
            end
            ACCESS_LINE, CHECK_DIRTY: begin
                if (state == ACCESS_LINE) lru <= !way;
                if (early_hit && !stop_probe) begin
                    // An unrelated dirty victim stays intact, including
                    // its partial mask. The demand can still fill L0.
                    result <= line_target[2] ? early_line[63:32] : early_line[31:0];
                    rbyte <= early_line[8*lane +: 8];
                    upper_word <= early_line[63:32];
                    upper_valid <= 1;
                    can_fill <= 1;
                    if (state == ACCESS_LINE) begin
                        data[way] <= early_line;
                        mask[way] <= '1;
                    end
                    state <= COMPLETE;
                end else if (state == CHECK_DIRTY) begin
                    state <= &valid_bytes ? WRITEBACK : REFILL;
                end else if (line_store) begin
                    data[way][8*lane +: 8] <= line_byte;
                    mask[way][lane] <= 1;
                    dirty[way] <= 1;
                    state <= IDLE;
                end else if (valid_bytes[lane]) begin
                    // A just-written byte is readable without fetching
                    // its neighbors. L0 needs all four bytes of its word.
                    rbyte <= bytes[8*lane +: 8];
                    upper_word <= bytes[63:32];
                    upper_valid <= &valid_bytes;
                    result <= line_target[2] ? bytes[63:32] : bytes[31:0];
                    can_fill <= line_target[2] ? &valid_bytes[7:4] : &valid_bytes[3:0];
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
                    state <= draining || tag[way] != line_target[23:3] ? WRITEBACK : ACCESS_LINE;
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
