`timescale 1ns / 1ps
// The CPU, local cache and both bus queues use the fabric clock.
// Requests preserve the order of posted stores, ticks and blocking cycles.
// The return queue holds replies and invalidation notices.
//
// A program hit in the current word or an internal cycle can complete
// every clock. Other cache reads register the lookup first. The //e
// posts to the bus FIFO and the GS posts only to its private RAM.
// With permit low each cycle waits for the bus.
//
// pace_clocks sets the average clocks per guest cycle. A stall can
// save up to sixteen clocks of credit beyond the next guest period.
//
// The //e caches bank zero outside $Cxxx in 128 low words and 256
// tagged words. Only the tagged words can hold native PSRAM banks.
// The IIgs uses both for bank-zero fast RAM. Its tagged
// words also hold expansion RAM or fixed ROM bytes. Private GS RAM has
// a local controller. Only ordered cycles and PSRAM lines use the FIFOs.
module vtw_acc_island #(
    parameter bit STAGE_ADDRESS = 1'b1,
    // Take an address operand along with its opcode when both sit in one
    // cached word. Paced execution still takes both steps.
    parameter bit FOLD_OPERANDS = 1'b1
) (
    input  logic        clk,
    input  logic        res_n,          // low holds the CPU in reset
    input  logic        nmi_n,
    input  logic        irq_n,
    // Level: the CPU may run from its cache. Low also stops it at the next
    // cycle that needs a reply; locked reports that this has taken effect
    // and that every request sent before it has reached the controller.
    input  logic        permit,
    output logic        locked,
    // Fabric clocks per guest cycle in free mode. Zero runs flat out.
    input  logic [7:0]  pace_clocks,
    // High after the synchronized reset releases the CPU and queues.
    output logic        ready,
    // The core masks CE during WAI and STP. Includes internal cycles.
    output wire         cpu_advance,
    output wire         cpu_fold,       // accepted advance consumed two guest cycles
    // Report a consumed bank-zero opcode for the shadow read-ahead tracker.
    output logic        iie_opcode,
    output logic [15:2] iie_opcode_word,

    // Head of the request FIFO. req_pop retires it.
    output logic        req_valid,
    output logic        req_respond,
    output logic [23:0] req_addr,
    output logic [15:0] req_pc,
    output logic [7:0]  req_wdata,
    output logic        req_rw,
    output logic        req_vpa,
    output logic        req_vda,
    output logic        req_active,
    output logic        req_vector_n,
    output logic [3:0]  req_ticks,
    input  logic        req_pop,

    // Reply to the request retired with req_respond set. reply_fill offers
    // the whole word around the address; reply_writable says a CPU store
    // to that word lands in the same memory a read comes from.
    input  logic        reply_valid,
    input  logic [7:0]  reply_data,
    input  logic        reply_fill,
    input  logic [31:0] reply_word,
    input  logic        reply_writable,
    input  logic        reply_free,
    input  globals::gs_ram_map_t reply_map = '0,
    input  logic [63:0] reply_line = 64'd0,
    // A //e instruction fill can also send the following word in [63:32].
    input  logic        reply_ahead = 1'b0,
    output logic        req_line,
    input  logic gs_cache_run = 1'b1,
    input  logic gs_fold_hold = 1'b0,
    output logic gs_probe,
    output logic [23:3] gs_probe_addr,
    input  logic gs_probe_hit = 1'b0, gs_probe_blocked = 1'b0,
    input  logic [63:0] gs_probe_data = '0,
    output logic [63:0] req_wline,
    output logic        sh_en, sh_we,
    output logic [16:0] sh_addr,
    output logic [7:0]  sh_wdata,
    input  logic [31:0] sh_word = 32'd0,
    input  logic        reply_gs = 1'b0, // boot master only, never the diagnostic probe
    // Bytes the CPU may have cached changed, or the map did.
    input  logic        invalidate
);
    // ------------------------------------------------------------------
    // Release reset on a clock edge. Only the external interrupt lines
    // still need synchronizers.
    wire crst_n;
    reset_sync cpu_reset_sync_i (.clk(clk), .arst_n(res_n), .srst_n(crst_n));
    wire fab_rstn = crst_n;
    assign ready = crst_n;
    wire nmi_c, irq_c, locked_raw;
    wire permit_c = permit;
    assign locked = locked_raw;
    cdc_bit_sync nmi_sync_i (.clk(clk), .resetn(1'b1), .din(nmi_n), .dout(nmi_c));
    cdc_bit_sync irq_sync_i (.clk(clk), .resetn(1'b1), .din(irq_n), .dout(irq_c));
    logic [7:0] pace_clocks_q;
    logic pace_changed_q;
    always_ff @(posedge clk) begin
        pace_clocks_q <= crst_n ? pace_clocks : 8'd0;
        pace_changed_q <= crst_n && pace_clocks_q != pace_clocks;
    end

    localparam int REQ_WIDTH = 1 + 1 + 24 + 16 + 8 + 5 + 4;
    logic                 c2f_push;
    logic [REQ_WIDTH-1:0] c2f_data;
    wire                  c2f_full;
    wire [REQ_WIDTH-1:0]  req_head;
    vtw_cycle_queue #(.WIDTH(REQ_WIDTH), .ADDR_BITS(4)) request_fifo_i (
        .clk, .rstn(crst_n), .push(c2f_push), .data(c2f_data),
        .full(c2f_full), .room_for_two(), .valid(req_valid), .head(req_head), .pop(req_pop)
    );
    assign {req_line, req_respond, req_addr, req_pc, req_wdata,
            req_rw, req_vpa, req_vda, req_active, req_vector_n, req_ticks} = req_head;

    // {notice only, old bytes, free, fill, writable, GS, byte, word}
    localparam int MSG_WIDTH = 6 + 8 + 32;
    logic                 inv_pending_q;
    wire                  inv_now = inv_pending_q || invalidate;
    wire                  f2c_room;
    wire                  inv_push = !reply_valid && inv_now && f2c_room;
    // A notice flushes the cache without consuming a byte or filling a
    // word. Keep the late reply decision off the payload inputs.
    wire [4:0] msg_header = reply_valid ?
        {1'b0, inv_now, reply_free, reply_fill, reply_writable} : 5'b11000;
    wire [MSG_WIDTH-1:0] f2c_wdata = {msg_header, reply_gs, reply_data, reply_word};
    always_ff @(posedge clk) begin
        if (!fab_rstn)
            inv_pending_q <= 1'b0;
        else
            inv_pending_q <= inv_now && !reply_valid && !inv_push;
    end
    wire                  msg_valid;
    wire [MSG_WIDTH-1:0]  msg_head;
    logic                 msg_pop;
    // A notice needs two free slots, so a reply always has room.
    vtw_cycle_queue #(.WIDTH(MSG_WIDTH), .ADDR_BITS(2)) message_fifo_i (
        .clk, .rstn(crst_n), .push(reply_valid || inv_push), .data(f2c_wdata),
        .full(), .room_for_two(f2c_room), .valid(msg_valid), .head(msg_head), .pop(msg_pop)
    );
    globals::gs_ram_map_t msg_map, ram_map_q;
    logic [63:0] line_data;
    wire        msg_notice, bus_old, msg_free, bus_fill, msg_writable, msg_gs;
    wire [7:0]  bus_byte;
    wire [31:0] bus_word;
    assign {msg_notice, bus_old, msg_free, bus_fill, msg_writable, msg_gs, bus_byte, bus_word} = msg_head;

    logic local_q;
    wire local_done, local_fill, forward_cycle, line_valid, line_rw, waiting_line;
    wire [23:0] line_addr;
    wire [63:0] line_wdata;
    wire [31:0] local_word, upper_word;
    wire upper_valid, cancel_probe;
    wire [7:0] local_byte;
    wire [7:0] msg_byte = local_q ? local_byte : bus_byte;
    wire [31:0] msg_word = local_q ? local_word : bus_word;
    wire msg_fill = local_q ? local_fill : bus_fill;
    wire msg_old = !local_q && bus_old;

    // ------------------------------------------------------------------
    // CPU.
    // ------------------------------------------------------------------
    wire [23:0] a;
    wire [15:0] pc;
    wire [7:0] pbr;
    wire pc_cycle, pc_sequential;
    wire [7:0]  wdata;
    wire        rw, vpa, vda, active, address_ready, fold, vector_n;
    logic       ce;
    logic       sent_q;
    wire [7:0]  l0_byte, l0_next;
    wire        l0_next_valid;
    P65C816 #(.SPLIT_READ(1), .STAGE_ADDRESS(STAGE_ADDRESS)) accelerator_cpu (
        .CLK(clk), .RST_N(crst_n), .CE(ce), .RDY_IN(1'b1),
        .NMI_N(nmi_c), .IRQ_N(irq_c), .ABORT_N(1'b1),
        // A cycle finishes from the cache or from a reply, never both, and
        // sent_q says which before the cycle's address is known.
        .D_IN(sent_q ? msg_byte : l0_byte),
        .DIN_L0(l0_byte), .DIN_OTHER(msg_byte), .DIN_USE_L0(!sent_q),
        .OPND_L0(l0_next), .OPND_OTHER(8'd0),
        .OPND_VALID_L0(l0_next_valid), .OPND_VALID_OTHER(1'b0), .FOLD_ADDRESS(fold),
        .ADDRESS_READY(address_ready), .D_OUT(wdata), .A_OUT(a), .WE(rw),
        .VPA(vpa), .VDA(vda), .MLB(), .VPB(vector_n), .RDY_OUT(cpu_advance), .I_FLAG(),
        .DEBUG_PC(pc), .PROGRAM_BANK(pbr), .PROGRAM_ADDRESS(pc_cycle),
        .PROGRAM_SEQUENTIAL(pc_sequential), .BUS_ACTIVE(active)
    );

    // ------------------------------------------------------------------
    // Cache. Generation 0 marks an empty entry, so the live generation
    // runs 1 to 15. After 15 a walk empties every entry.
    // ------------------------------------------------------------------
    logic [3:0] epoch_q = 4'd1;
    logic       wiping_q = 1'b0;
    logic [7:0] wipe_index_q = 8'd0;

    // The first blocking reply sets the session type.
    // Do not run locally until the tags have been cleared for their new use.
    logic gs_q = 1'b0;
    wire        low = a[15:9] == 7'd0 && a[23:17] == 0 && (gs_q || !a[16]);
    wire        gs_base = gs_q && a[23:17] == 0 && a[15:12] < 12;
    // The installed range stays fixed. SPEED.4 changes flush RAM.
    wire        gs_ram = gs_q && vector_n &&
                         ((a[23:16] == 0 && a[15:12] < 12) ||
                          (a[23:17] != 0 && a[23:16] < 8'hE0));
    wire        cacheable = !gs_q && a[23:16] == 8'h00 && a[15:12] != 4'hC;
    // Only mapped native reads can install a tag. Keep all native stores
    // ordered through the controller, even when they hit a cached word.
    wire        native_bank = !gs_q && a[23:16] != 0;
    wire        fixed_rom = gs_q && globals::gs_fixed_rom(ram_map_q, a);
    wire        rom_read = rw && (fixed_rom || (gs_q && globals::gs_rom_alias(ram_map_q, a, vector_n)));
    wire        alt_rom = globals::gs_alt_rom(ram_map_q, a);
    // The first internal C3 access and the matching release must reach
    // the controller even if their data is already in L0.
    wire        c8_change = (a[15:8] == 8'hC3 && !ram_map_q.external_rom[3] && !ram_map_q.intc8rom) ||
                            (a[15:0] == 16'hCFFF && ram_map_q.intc8rom);
    // The main index folds in the tag, so that two buffers at the same
    // offset in different pages do not share an entry.
    function automatic logic [7:0] slot(input logic [15:2] offset);
        return {offset[9:4] ^ offset[15:10], offset[3:2]};
    endfunction
    wire [7:0]  main_slot = slot(a[15:2]);
    wire [6:0]  low_index = wiping_q ? wipe_index_q[6:0] : a[8:2];
    wire [7:0]  main_index = wiping_q ? wipe_index_q : main_slot;

    (* ram_style = "distributed" *) logic [4:0]  low_meta [0:127];    // {writable, epoch}
    (* ram_style = "distributed" *) logic [19:0] main_meta [0:255];   // {bank, ROM, writable, tag, epoch}
    initial begin
        for (int i = 0; i < 128; i++) low_meta[i] = '0;
        for (int i = 0; i < 256; i++) main_meta[i] = '0;
    end
    wire [4:0]  low_entry = low_meta[a[8:2]];
    wire [19:0] main_entry = main_meta[main_slot];
    wire        low_hit = low_entry[3:0] == epoch_q;
    wire        main_hit = !main_entry[11] && main_entry[3:0] == epoch_q &&
                           main_entry[9:4] == a[15:10] && main_entry[19:12] == a[23:16];
    // Index and tag by logical address. ROM uses the writable bit for
    // A14 translation and the epoch bits as individual byte enables.
    // Check the current map on every probe, including a warm ROM hit.
    wire        same_rom_word = main_entry[11] && main_entry[19:12] == a[23:16] &&
                                main_entry[10] == alt_rom && main_entry[9:4] == a[15:10];
    wire        rom_hit = same_rom_word && main_entry[a[1:0]] && (fixed_rom || !c8_change);
    wire        cache_match = !wiping_q && (rom_read ? rom_hit :
                          (cacheable || native_bank || gs_ram) && (low ? low_hit : main_hit));
    wire        writable = low ? low_entry[4] : main_entry[10];

    // ROM fills one byte at a time. Sample the neighboring valid bit
    // alongside the opcode tag and word. A hit already checks the map,
    // bank, alternate ROM and C3 claim. An aliased CFFF must reach the
    // controller to release C8, even if it was cached on an earlier map.
    wire [1:0] operand_lane = a[1:0] + 2'd1;
    logic rom_operand_block_q;
    always_ff @(posedge clk)
        rom_operand_block_q <= rom_read && a[1:0] != 2'd3 && (!main_entry[operand_lane] ||
                                (!fixed_rom && a[15:0] == 16'hCFFE));

    logic       fill_write, store_write, drop_write;
    // One spare write on the clock after a lower-word instruction fill.
    // A demand write, store probe or invalidation discards it without a stall.
    logic spare_q;
    logic [7:0] spare_index;
    logic [19:0] spare_tag;
    logic [31:0] spare_word;
    wire spare_write;
    // The write address and data can settle before the final enable.
    // Only a held demand or a wipe can own the port on this clock.
    wire spare_slot;
    wire [7:0] write_index = spare_slot ? spare_index : main_index;
    // Each fill and each store holds its address for at least one
    // clock. Decode the target before driving the RAM write enables.
    logic low_q, rom_read_q, cacheable_q, native_bank_q, gs_base_q, gs_ram_q;
    logic [1:0] write_lane_q;
    logic [7:0] write_data_q;
    always_ff @(posedge clk) begin
        low_q <= low;
        rom_read_q <= rom_read;
        cacheable_q <= cacheable;
        native_bank_q <= native_bank;
        gs_base_q <= gs_base;
        gs_ram_q <= gs_ram;
        write_lane_q <= a[1:0];
        write_data_q <= wdata;
    end
    // A second L0 read port looks up the following program word. It
    // cannot issue a bus request or touch an I/O switch. A taken branch
    // or a new bank must match the full registered address below.
    // During a data access PC already points to the next instruction.
    // Use this same read port to restore the fetch word on retirement.
    wire [15:2] ahead_pc = pc[15:2] + 14'(pc_cycle);
    wire [7:0] ahead_slot = slot(ahead_pc);
    wire [19:0] ahead_entry = main_meta[ahead_slot];
    wire [4:0] ahead_low_entry = low_meta[ahead_pc[8:2]];
    wire ahead_low = pbr == 0 && ahead_pc[15:9] == 0;
    wire ahead_hit = ahead_low ? ahead_low_entry[3:0] == epoch_q :
        !ahead_entry[11] && ahead_entry[3:0] == epoch_q &&
        ahead_entry[19:12] == pbr && ahead_entry[9:4] == ahead_pc[15:10];
    wire [31:0] low_word, main_word, ahead_word;
    for (genvar lane = 0; lane < 4; lane++) begin : g_lane
        (* ram_style = "distributed" *) logic [7:0] low_mem [0:127];
        (* ram_style = "distributed" *) logic [7:0] main_mem [0:255];
        wire lane_write = (fill_write && !rom_read_q) ||
                          ((store_write || fill_write) && write_lane_q == 2'(lane));
        wire [7:0] lane_wdata = rom_read_q ? msg_byte : fill_write ? msg_word[8*lane +: 8] : write_data_q;
        assign ahead_word[8*lane +: 8] = ahead_low ? low_mem[ahead_pc[8:2]] : main_mem[ahead_slot];
        assign low_word[8*lane +: 8] = low_mem[a[8:2]];
        assign main_word[8*lane +: 8] = main_mem[main_slot];
        always_ff @(posedge clk) begin
            if (lane_write && low_q)
                low_mem[a[8:2]] <= lane_wdata;
            if ((lane_write && !low_q) || spare_write)
                main_mem[write_index] <= spare_slot ? spare_word[8*lane +: 8] : lane_wdata;
        end
    end
    // Register both the tag decision and the word before decode. A
    // program fetch can keep reading the same word directly from the
    // fetch register. Compare PC and PBR before the data address mux.
    logic [31:0] word_q;
    logic [21:0] word_tag_q;
    logic [1:0] lane_q;
    logic probed_q, hit_q, stream_q;
    wire take_ahead = pc_cycle && pc_sequential && pc[1] && (pc[0] || fold);
    wire stream = stream_q && hit_q && pc_cycle && vector_n && word_tag_q == {pbr, pc[15:2]};
    wire present = (probed_q && hit_q) || stream;
    wire [1:0] lane_sel = pc_cycle ? pc[1:0] : lane_q;
    assign l0_byte = word_q[8*lane_sel +: 8];
    logic [7:0] cross_byte_q, cross_slot_q;
    logic [21:0] cross_source_q;
    logic cross_valid_q;
    assign l0_next = lane_sel[1] ? (lane_sel[0] ? cross_byte_q : word_q[31:24]) :
                                   (lane_sel[0] ? word_q[23:16] : word_q[15:8]);

    wire meta_write = wiping_q || fill_write || drop_write;
    wire [3:0] meta_epoch = (wiping_q || drop_write) ? 4'd0 : epoch_q;
    // A ROM fill always follows a blocking request. Read the
    // previous mask while the request is outstanding.
    logic [3:0] rom_mask;
    always_ff @(posedge clk)
        rom_mask <= (same_rom_word ? main_entry[3:0] : 4'd0) | (4'b0001 << a[1:0]);
    always_ff @(posedge clk) begin
        if (meta_write && (wiping_q || low_q))
            low_meta[low_index] <= {msg_writable, meta_epoch};
        if ((meta_write && (wiping_q || !low_q)) || spare_write)
            main_meta[write_index] <= spare_slot ? spare_tag :
                rom_read_q && !wiping_q ? {a[23:16], 1'b1, alt_rom, a[15:10], rom_mask} :
                                          {a[23:16], 1'b0, msg_writable, a[15:10], meta_epoch};
    end

    // ------------------------------------------------------------------
    // Cycle control.
    // ------------------------------------------------------------------
    logic       free_q;
    logic [3:0] tick_q;
    logic       boot_flush_q;

    wire is_read = active && rw && (vpa || vda);
    wire is_store = active && !rw && vda;
    wire is_idle = !is_read && !is_store;
    // Ticks owed are bounded: past 12 a free cycle needs a slot to report
    // them, and it waits for one.
    wire tick_report = tick_q >= 4'd8;
    wire tick_block = tick_q >= 4'd12 && c2f_full;

    // One fabric clock earns one tick. Keep up to sixteen ticks of
    // credit beyond the guest period, the same 120 ns as before.
    localparam int PACE_SPARE = 16;
    logic [8:0] pace_cost_q, pace_credit_q;
    logic       pace_ok_q;
    wire [8:0] pace_cap = pace_cost_q + 9'(PACE_SPARE);
    wire [8:0] pace_gain = pace_credit_q < pace_cap ? pace_credit_q + 1'b1 : pace_cap;
    wire [8:0] pace_spent = pace_gain - pace_cost_q;
    logic       slow_q;
    wire        pace_off = pace_clocks_q == 0 && !slow_q;
    wire        response = msg_valid && !msg_notice;
    // Only one request can need a bus reply. The RAM engine owns a
    // line reply even when the CPU runs from L0 or waits in WAI.
    wire        line_reply = response && waiting_line && !wiping_q;
    wire        reply_now = sent_q && (local_q ? local_done : response && !waiting_line) &&
                             !wiping_q && pace_ok_q;
    wire        bus_reply = reply_now && !local_q;
    wire        slow_next = bus_reply ? msg_gs && msg_writable : slow_q;
    always_ff @(posedge clk) begin
        slow_q <= crst_n && slow_next;
        pace_cost_q <= slow_next ? 9'd130 : {1'b0, pace_clocks_q};
        if (!crst_n || pace_off) begin
            pace_credit_q <= 9'(PACE_SPARE);
            pace_ok_q <= 1'b1;
        end else begin
            pace_credit_q <= ce ? pace_spent : pace_gain;
            pace_ok_q <= ce ? (pace_spent >= pace_cost_q) : (pace_gain >= pace_cost_q);
        end
        // Change the cost and discard old credit together. A menu edit
        // during a guest slowdown only changes the rate to resume.
        if (crst_n && (slow_next != slow_q || (pace_changed_q && !slow_q))) begin
            pace_credit_q <= 0;
            pace_ok_q <= !slow_next && pace_clocks_q == 0;
        end
    end

    wire can_free = free_q && !sent_q && address_ready && !wiping_q && !tick_block && pace_ok_q;
    wire free_hit = can_free && is_read && present;
    always_ff @(posedge clk) begin
        iie_opcode <= crst_n && !gs_q && free_hit && vpa && vda && pbr == 0;
        iie_opcode_word <= pc[15:2];
    end
    wire free_idle = can_free && is_idle;
    wire free_store = can_free && probed_q && is_store && cacheable_q && !c2f_full;
    wire wants_store = !gs_q && is_store && (!probed_q || cacheable_q);
    wire need_reply = address_ready && !wiping_q && !sent_q &&
                      !(free_q && ((is_read && (!probed_q || present)) || is_idle || wants_store));
    wire use_private = free_q && gs_q && ram_map_q.enabled;
    wire local_start = need_reply && use_private;
    wire ram_busy;
    // On loss of permission the engine can still be writing an older
    // store. Let it finish before sending any PHI0-paced request.
    wire send_blocking = ((need_reply && !use_private && !ram_busy) || forward_cycle) && !c2f_full;
    // A ROM refill can retain dirty lines. If permit falls while its
    // reply is pending, keep the new drain behind that reply.
    wire ram_accept = !c2f_full && (!sent_q || local_q);
    wire send_line = line_valid && ram_accept;
    // The GS issues one blocking request at a time. Hold its wide fields
    // once, outside the queues used by //e stores and notices. A notice
    // can delay a reply but must never replace its data or RAM map.
    logic ahead_reply_q;
    always_ff @(posedge clk) begin
        if (send_line) req_wline <= line_wdata;
        if (reply_valid) begin
            msg_map <= reply_map;
            line_data <= reply_line;
            ahead_reply_q <= reply_ahead;
        end
    end
`ifndef SYNTHESIS
    logic gs_reply_pending;
    always @(posedge clk) begin
        if (!crst_n) gs_reply_pending <= 0;
        else begin
            if (gs_reply_pending && reply_valid && !(line_reply || bus_reply))
                $fatal(1,"GS reply overwritten before consumption");
            if (reply_valid) gs_reply_pending <= reply_gs;
            else if (line_reply || bus_reply) gs_reply_pending <= 0;
        end
    end
`endif
    apple_gs_cpu_ram cpu_ram_i (
        .gs_probe, .gs_probe_addr, .gs_probe_hit, .gs_probe_blocked, .gs_probe_data,
        .pc_read(pc_cycle && is_read), .cancel_probe, .upper_word, .upper_valid,
        .clk(clk), .rstn(crst_n), .map(ram_map_q), .start(local_start),
        .rw, .vector_n, .addr(a), .wdata,
        .sh_en, .sh_we, .sh_addr, .sh_wdata, .sh_word,
        .forward_cycle, .line_valid, .line_rw, .line_addr, .line_wdata,
        .accept(ram_accept), .response(line_reply), .rline(line_data), .waiting_line,
        .drain(gs_q && !free_q), .busy(ram_busy),
        .done(local_done), .fill(local_fill), .word(local_word), .rbyte(local_byte), .retire(reply_now)
    );
    assign ce = free_hit || free_idle || free_store || reply_now;

    // Keep lane zero of the next word with the address of the source
    // word. A jump or a data access can change the fetch register.
    // A queued invalidation must not let us skip the operand fetch.
    wire cross_ok = cross_valid_q && cross_source_q == word_tag_q && !msg_valid && !spare_q;
    // Streamed words are always complete RAM hits. ROM can only hit
    // through a held probe. Only the L0 input can offer an operand.
    // Keep the //e speed logic and GS reply path out of opcode
    // decode. The registered grant still gates all local reads.
    wire gs_fold_ok = !gs_fold_hold && !(probed_q && rom_operand_block_q);
    assign l0_next_valid = FOLD_OPERANDS && free_q && pace_off && (!gs_q || gs_fold_ok) &&
                           (pbr != 0 || pc[15:9] != 0) && (pc[1:0] != 2'd3 || cross_ok);
    assign cpu_fold = cpu_advance && free_hit && fold;

    wire [3:0] cycle_ticks = (free_hit && fold) ? 4'd2 : 4'd1;
    wire [3:0] ticks_now = tick_q + cycle_ticks;
    wire tick_only = !gs_q && (free_hit || free_idle) && tick_report && !c2f_full;
    always_comb begin
        c2f_push = send_blocking || free_store || tick_only || send_line;
        // A tick report is an internal cycle with no reply.
        c2f_data = {line_valid, send_blocking || line_valid,
                    line_valid ? line_addr : a, pc, wdata, line_valid ? line_rw : rw,
                    vpa, vda, active, vector_n, ticks_now};
        if (tick_only)
            c2f_data = {1'b0, 1'b0, 24'd0, pc, 8'd0, 1'b1, 1'b0, 1'b0, 1'b1, 1'b1, ticks_now};
    end

    // A posted store needs a probe, and a blocking store always holds
    // its address for at least one clock before the reply. Register the
    // metadata in that clock so the tag RAM never drives its own WE.
    wire flush;
    logic store_match_q, writable_q;
    always_ff @(posedge clk) begin
        store_match_q <= cache_match && !flush;
        writable_q <= writable;
    end
    wire store_done = ce && is_store && (cacheable_q || native_bank_q) && store_match_q;
    // A bank-one or remapped store can alias the bank-zero view.
    wire gs_store = reply_now && is_store && (gs_base_q || (gs_ram_q && msg_fill));
    assign store_write = (store_done && writable_q) ||
                         (gs_store && msg_fill && store_match_q);
    assign drop_write = (store_done && !writable_q) || (gs_store && !msg_fill);
    assign fill_write = reply_now && msg_fill && !msg_old && is_read &&
                        ((local_q || msg_gs) ? (rom_read_q || gs_ram_q) : (cacheable_q || native_bank_q));

    // A notice at the head is taken at once, also while a reply is awaited.
    wire notice_now = msg_valid && msg_notice && !wiping_q;
    assign msg_pop = bus_reply || notice_now || line_reply;
    assign flush = notice_now || ((bus_reply || line_reply) && bus_old) || (boot_flush_q && crst_n);
    assign cancel_probe = !free_q || !gs_q || !gs_cache_run || flush ||
                          wiping_q || bus_reply || !ram_map_q.enabled || forward_cycle;
    wire stream_ok = crst_n && !cancel_probe;
    // The //e never launches a GS probe. It reuses the two L0 read ports
    // and the spare write slot on a valid, aligned controller reply.
    wire iie_stream = crst_n && !gs_q && free_q && !flush && !wiping_q;
    wire iie_spare = iie_stream && bus_reply && !msg_gs && msg_free &&
                     ahead_reply_q && !low_q;
    wire gs_spare = stream_ok && local_q && upper_valid && gs_ram_q &&
                    !rom_read_q && a[23:17] != 0;
    always_ff @(posedge clk) begin
        spare_q <= fill_write && pc_cycle && !a[2] && (gs_spare || iie_spare);
        spare_index <= {main_slot[7:1], 1'b1};
        spare_tag <= {a[23:16], 1'b0, gs_q && msg_writable, a[15:10], epoch_q};
        spare_word <= gs_q ? upper_word : line_data[63:32];
    end
    // A fill just retired, so no new demand can write until a probe or
    // request has latched. Check those flops instead of the late CPU CE.
    assign spare_slot = spare_q && !sent_q && !probed_q && !wiping_q;
    assign spare_write = spare_slot && (stream_ok || iie_stream) && !is_store;

    // On program cycles the second port reads PC's successor word.
    // Keep both bytes on the same page. The opcode probe checks the
    // GS ROM map and C3 claim. The C07x alias ends within its page.
    // A ROM neighbor needs its own logical tag, A14 and lane-zero bit.
    wire cross_rom_hit = ahead_entry[11] && ahead_entry[0] &&
                         ahead_entry[19:12] == pbr && ahead_entry[9:4] == ahead_pc[15:10] &&
                         ahead_entry[10] == alt_rom && (fixed_rom || pc[15:8] != 8'hC0);
    always_ff @(posedge clk) begin
        if (pc_cycle) begin
            cross_source_q <= {pbr, pc[15:2]};
            cross_slot_q <= ahead_slot;
            cross_byte_q <= ahead_word[7:0];
        end
        // During data cycles the port restores PC. Retain the neighbor
        // unless a fill, eviction or store could change its slot. A
        // simultaneous spare fill also leaves the old read unusable.
        if (!crst_n || flush || wiping_q || spare_q)
            cross_valid_q <= 1'b0;
        else if (pc_cycle)
            cross_valid_q <= pc[7:2] != 6'h3F && !ahead_low &&
                             (rom_read ? cross_rom_hit : ahead_hit);
        else if ((meta_write || store_write) && write_index == cross_slot_q)
            cross_valid_q <= 1'b0;
    end

    // Never sample old data from a slot that this transfer can change.
    // Bank 01 writes can invalidate a bank 00 alias. The registered PC
    // and program bank must still match on the next program read.
    wire clash = ahead_low ? a[8:2] == pc[8:2] : main_slot == ahead_slot;
    wire resume_gs = stream_ok && !pc_cycle &&
                     ((pbr == 0 && pc[15:12] < 12) || (pbr >= 2 && pbr < 8'hE0)) &&
                     (free_hit || (reply_now && local_q && !clash &&
                                   (is_store || (is_read && msg_fill && !rom_read_q))));
    // A data hit or a posted store can finish as we read PC. Never
    // capture a pre-store value from the slot the store can change.
    wire resume_iie = iie_stream && !pc_cycle && (pbr != 0 || pc[15:12] != 12) &&
                      (free_hit || (free_store && !clash));
    wire resume_pc = resume_gs || resume_iie;
    // Probe only held cycles. An ordered request, store, reset or
    // invalidation ends the stream. ROM fills only validate one byte.
    always_ff @(posedge clk) begin
        probed_q <= crst_n && address_ready && !sent_q && !ce && !flush && !wiping_q;
        if (!crst_n || flush || wiping_q || (ce && is_store) || sent_q) begin
            stream_q <= 0;
        end else if (free_hit && take_ahead) begin
            word_tag_q <= {pbr, ahead_pc};
            word_q <= ahead_word;
            hit_q <= ahead_hit;
            stream_q <= 1;
        end else if (address_ready && !ce) begin
            word_tag_q <= a[23:2];
            word_q <= low ? low_word : main_word;
            lane_q <= a[1:0];
            hit_q <= cache_match;
            stream_q <= is_read && !rom_read;
        end
        if (crst_n && fill_write && !rom_read_q && !flush && !wiping_q) begin
            word_tag_q <= a[23:2];
            word_q <= msg_word;
            hit_q <= 1;
            stream_q <= 1;
        end
        if (resume_pc) begin
            word_tag_q <= {pbr, pc[15:2]};
            word_q <= ahead_word;
            hit_q <= ahead_hit;
            stream_q <= 1;
        end
    end

    wire start_gs = bus_reply && msg_gs && !gs_q;
    // A reset during a scrub must finish clearing both interpretations.
    always_ff @(posedge clk) begin
        if (boot_flush_q && crst_n)
            gs_q <= 1'b0;
        if (bus_reply) begin
            gs_q <= msg_gs;
            ram_map_q <= msg_map;
        end
    end

    // The generation and the walk keep going through a CPU reset.
    always_ff @(posedge clk) begin
        if (wiping_q) begin
            wipe_index_q <= wipe_index_q + 8'd1;
            if (wipe_index_q == 8'hFF) begin
                wiping_q <= 1'b0;
                epoch_q <= 4'd1;
            end
        end else if (flush || start_gs) begin
            if (epoch_q == 4'd15 || start_gs || (gs_q && boot_flush_q)) begin
                wiping_q <= 1'b1;
                wipe_index_q <= 8'd0;
            end else begin
                epoch_q <= epoch_q + 4'd1;
            end
        end
    end

    logic [2:0] locked_count_q;
    assign locked_raw = locked_count_q == 3'd7;
    always_ff @(posedge clk) begin
        if (!crst_n) begin
            sent_q <= 1'b0;
            local_q <= 1'b0;
            free_q <= 1'b0;
            tick_q <= 4'd0;
            boot_flush_q <= 1'b1;
            locked_count_q <= 3'd0;
        end else begin
            if (!wiping_q)
                boot_flush_q <= 1'b0;
            if (local_start)
                local_q <= 1'b1;
            else if (send_blocking || reply_now)
                local_q <= 1'b0;
            if (send_blocking || local_start)
                sent_q <= 1'b1;
            else if (reply_now)
                sent_q <= 1'b0;

            if (bus_reply)
                free_q <= msg_free && permit_c;
            else if (!permit_c)
                free_q <= 1'b0;

            // Only the //e Disk II controller consumes elapsed ticks.
            // The GS master accepts blocking requests exclusively.
            if (c2f_push || gs_q || start_gs)
                tick_q <= 4'd0;
            else if (ce && !reply_now)
                tick_q <= ticks_now;

            // Requests sent while free need a few clocks to reach the
            // controller. Report locked only after that.
            if (free_q || ram_busy)
                locked_count_q <= 3'd0;
            else if (!locked_raw)
                locked_count_q <= locked_count_q + 3'd1;
        end
    end
endmodule
