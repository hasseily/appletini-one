`timescale 1ns / 1ps

// Fabric port for GS DMA, video, paced accesses and CPU line transfers.
// The boot master holds the FIFO entry through lookup and any video copy.
module apple_gs_fast_ram #(
    parameter bit SHARED_GRAPHICS = 1'b0
) (
    input  logic clk, rstn, start, busy, run,
    input  globals::AppleBus_read bus_in,
    input  logic [1:0] mode,
    output logic extended, clearing,
    input  logic private_video, bank_latch, video_ready,
    input  logic slow_local = 1'b0,
    output logic video_local, video_valid,
    output logic [16:0] video_addr,
    output logic [7:0] video_data,
    output logic gs_gfx_we,
    output logic [15:0] gs_gfx_waddr, gs_gfx_raddr,
    output logic [8:0] gs_gfx_wdata,
    input logic [8:0] gs_gfx_rdata = '0,
    input  logic capture, lookup, retire, io_cycle,
    input  logic [7:1] initial_slots,
    input  logic initial_intcxrom, initial_intc8rom, installed_rom3,
    output logic rom_read, rom_a14,
    input  logic [23:0] address,
    input  logic [7:0] wdata,
    input  logic rw, vector_n, ramrd, ramwrt, flat_low,
    output logic local_cycle, mirror, all_banks, ready,
    output logic [7:0] rdata,
    input  logic sp_copy, sp_write, data_tick,
    output logic sp_forward_scb,
    input  logic [23:0] sp_addr,
    input  logic [7:0] sp_wdata,
    input  logic sp_local, sp_local_valid, sp_local_last, sp_to_ram,
    input  logic [7:0] sp_payload,
    output logic sp_local_ready, sp_draining,
    output logic [7:0] sp_local_byte,
    output logic sh_en, sh_we, sh_word_we,
    output logic [16:0] sh_addr,
    output logic [7:0] sh_wdata,
    input  logic [7:0] sh_rdata,
    output globals::gs_ram_map_t ram_map,
    input  logic gs_probe = 1'b0,
    input  logic [23:3] gs_probe_addr = '0,
    output logic gs_probe_hit, gs_probe_blocked,
    output logic [63:0] gs_probe_data,
    // The //e line port already carries physical PSRAM addresses.
    input logic iie_enable = 1'b0, iie_valid = 1'b0, iie_rw = 1'b1,
    input logic [23:0] iie_addr = '0,
    input logic [63:0] iie_wline = '0,
    output logic iie_issue, iie_accept, iie_done,
    output logic [63:0] iie_rline,
    input logic cpu_line,
    input logic [63:0] cpu_wline,
    output logic cpu_ack,
    output logic line_valid, line_rw,
    output logic [23:0] line_addr,
    output logic [63:0] line_wdata,
    input  logic line_accept, line_done,
    input  logic [63:0] line_rdata
);
    // Clear the two low banks before the native loop gives us the bus.
    // In particular a stale $03F2 vector must never turn this into a warm boot.
    logic [15:0] clear_index;
    always_ff @(posedge clk) begin
        if (!rstn || (!busy && !start)) begin
            extended <= 0;
            clearing <= 0;
            video_local <= 0;
        end else if (start) begin
            // Legacy mode zero and reserved encodings use the 8 MB map.
            extended <= mode == 2'd2;
            clearing <= 1'b1;
            video_local <= private_video;
            clear_index <= 0;
        end else if (clearing) begin
            clear_index <= clear_index + 1'b1;
            if (&clear_index || (!video_local && &clear_index[14:0])) clearing <= 0;
        end
    end

    // GSBOOT starts with $C082, main ZP, 80STORE off and mapped I/O.
    // Track only completed guest cycles. A native helper bank change must
    // never change the guest's switches. Sample the native helper's SHADOW
    // write and ROM version marker before its first BFD4/BFD5 pair.
    globals::gs_ram_map_t map_q, current_map;
    logic prewrite, next_prewrite;
    logic [5:0] initial_inhibit;
    wire [5:0] inhibit = map_q.inhibit;
    assign all_banks = map_q.all_banks;
    logic rom3;
    always_ff @(posedge clk) begin
        if (!rstn || !bus_in.res) begin
            initial_inhibit <= 0;
            rom3 <= 0;
        // Our slow RAM sweep reads both marker addresses. Only the
        // native helper can identify ROM 03 before the sweep starts.
        end else if (!run && !slow_local && bus_in.data_en && !bus_in.m2sel) begin
            if (!bus_in.rw && bus_in.addr == 16'hC035) initial_inhibit <= bus_in.data[5:0];
            if (bus_in.rw && (bus_in.addr == 16'hBFD7 || bus_in.addr == 16'hBFD9))
                rom3 <= bus_in.addr == 16'hBFD9;
        end
    end
    // The return FIFO samples the next map on the same edge as the
    // switch update. RAMRD, RAMWRT and flat_low changed at the bus write.
    always_comb begin
        current_map = map_q;
        current_map.enabled = busy;
        current_map.slow_local = slow_local;
        current_map.bank_latch = bank_latch;
        current_map.extended = extended;
        current_map.rom3 = installed_rom3;
        current_map.text2_shadow = rom3 || !video_local;
        current_map.ramrd = ramrd;
        current_map.ramwrt = ramwrt;
        current_map.flat_low = flat_low;
        ram_map = current_map;
        next_prewrite = prewrite;
        if (!run) begin
            ram_map = '0;
            // GSBOOT selects RDROM but does not reset ROMBANK. Keep
            // the observed bit across native execution and re-entry.
            if (rstn && bus_in.res) begin
                ram_map.rombank = map_q.rombank;
                if (bus_in.data_en && !bus_in.m2sel) begin
                    if (bus_in.addr == 16'hC068) ram_map.rombank = bus_in.data[1];
                    if (bus_in.addr == 16'hC028) ram_map.rombank = !map_q.rombank;
                end
            end
            ram_map.slow_local = slow_local;
            ram_map.bank_latch = bank_latch;
            ram_map.rdrom = 1;
            ram_map.intcxrom = initial_intcxrom;
            ram_map.intc8rom = initial_intc8rom;
            ram_map.external_rom = initial_slots;
            ram_map.lcram2 = 1;
            ram_map.inhibit = initial_inhibit;
            next_prewrite = 0;
        end else if (retire && io_cycle) begin
            casez (address[7:0])
                8'h00, 8'h01: if (!rw) ram_map.store80 = address[0];
                8'h06, 8'h07: if (!rw) ram_map.intcxrom = address[0];
                8'h08, 8'h09: if (!rw) ram_map.altzp = address[0];
                8'h0A, 8'h0B: if (!rw) ram_map.external_rom[3] = address[0];
                8'h28: ram_map.rombank = !map_q.rombank;
                8'h29: if (!rw) ram_map.bank_latch = wdata[0];
                8'h2D: if (!rw)
                    {ram_map.external_rom[7:4], ram_map.external_rom[2:1]} = {wdata[7:4], wdata[2:1]};
                8'h35: if (!rw) ram_map.inhibit = wdata[5:0];
                8'h36: if (!rw) ram_map.all_banks = wdata[4];
                8'h54, 8'h55: ram_map.page2 = address[0];
                8'h56, 8'h57: ram_map.hires = address[0];
                8'h68: if (!rw) begin
                    {ram_map.altzp, ram_map.page2} = wdata[7:6];
                    {ram_map.rdrom, ram_map.lcram2, ram_map.rombank, ram_map.intcxrom} = wdata[3:0];
                end
                8'h8?: begin
                    ram_map.lcram2 = !address[3];
                    ram_map.rdrom = address[1] ^ address[0];
                    next_prewrite = rw && address[0];
                    if (!address[0]) ram_map.lc_write = 0;
                    else if (rw && prewrite) ram_map.lc_write = 1;
                end
                default: ;
            endcase
        end else if (retire && globals::gs_iolc(current_map, address[23:16])) begin
            // A local C3 read is invisible at the connector. Carry its
            // claim in the reply before the CPU can probe the next byte.
            if (address[15:8] == 8'hC3 && !map_q.external_rom[3]) ram_map.intc8rom = 1;
            if (address[15:0] == 16'hCFFF) ram_map.intc8rom = 0;
        end
    end
    always_ff @(posedge clk) begin
        map_q <= ram_map;
        prewrite <= next_prewrite;
    end

    // Decode the request with the current switches. The returned map
    // includes the effect of this access and can differ at retirement.
    assign rom_read = rw && (globals::gs_fixed_rom(current_map, address) ||
                             globals::gs_rom_alias(current_map, address, vector_n));
    assign rom_a14 = address[14] && !globals::gs_alt_rom(current_map, address);

    wire [7:0] bank = address[23:16];
    wire base = bank[7:1] == 0;
    wire installed = !bank[7] || (extended && bank < 8'hE0);
    wire mapped = base || (all_banks && installed);
    wire iolc = mapped && !flat_low;
    wire cxxx = address[15:12] == 4'hC;
    wire dxxx = address[15:12] == 4'hD;
    wire text1 = address[15:10] == 1;
    wire text2 = address[15:10] == 2;
    wire shr = address[15:13] >= 1 && address[15:13] <= 4;
    wire use_aux = globals::gs_use_aux(current_map, address[15:0], rw);
    wire slow = bank[7:1] == 7'h70;
    wire odd = (bank[0] && (!slow || bank_latch)) ||
               ((mapped || slow) && use_aux && !(base && flat_low && cxxx));
    wire [16:0] low_addr = globals::gs_low_address(current_map, address[16:0], rw);
    wire fold = iolc && dxxx && !map_q.lcram2;

    // The motherboard VGC reads the interrupt bit from each of the 200
    // auxiliary scan control bytes. It must also see stores that clear it.
    function automatic logic scan_control(input logic [16:0] addr);
        return addr[16:8] == 9'h19D && addr[7:0] < 8'hC8;
    endfunction

    // At grant the DMA cursor points at the first byte. Each subsequent
    // falling edge sets up the bus for the next byte in this bank.
    wire [15:0] sp_next = sp_addr[15:0] + {15'd0, sp_copy};
    assign sp_forward_scb = video_local && !inhibit[3] && sp_addr[23:17] == 0 &&
                            scan_control({sp_addr[16], sp_next});

    logic [23:0] phys;
    logic low_q, read_q, slow_q, video_store_q, shadow_q;
    wire slow_video = video_local && slow && (text1 || text2 || shr);
    wire shadow_write = busy && mapped && !rw && globals::gs_display_write(current_map, address[15:0], odd);
    wire private_store = video_local && (shadow_write || (slow_video && !rw));
    logic [7:0] data_q;
    typedef enum logic [3:0] {IDLE, BRAM, L2_CHECK, SEND, WAIT_LINE,
                              MERGE, DONE, DMA_LOOKUP, CPU_DONE} state_t;
    state_t state;
    logic dma_line, flush_line;
    wire dma_load = sp_local_valid && state == IDLE && busy && !clearing && !video_valid;
    always_ff @(posedge clk) begin
        if (!busy && iie_valid) begin
            phys <= iie_addr;
        end else if (cpu_line && state == IDLE) begin
            phys <= address;
        end else if (dma_load) begin
            // The command already selected the physical guest bank.
            // The low banks use this port even during a native handback.
            phys <= sp_addr;
            low_q <= sp_addr[23:17] == 0;
            slow_q <= 0;
            video_store_q <= sp_to_ram && globals::gs_display_write(current_map, sp_addr[15:0], sp_addr[16]);
            read_q <= !sp_to_ram;
            data_q <= sp_payload;
            flush_line <= &sp_addr[2:0] || sp_local_last;
        end else if (capture) begin
            local_cycle <= slow_video || globals::gs_slow_ram(current_map, address) ||
                (busy && installed &&
                (!mapped || globals::gs_low_ram(current_map, address[15:0], rw, vector_n)));
            shadow_q <= (shadow_write && !video_local) ||
                        (private_store && scan_control({odd, address[15:0]}));
            slow_q <= slow_video;
            video_store_q <= private_store;
            phys <= base ? {7'b0, low_addr} : {bank[7:1], odd, address[15:13], address[12] ^ fold, address[11:0]};
            low_q <= base;
            read_q <= rw;
            data_q <= wdata;
        end
    end

    // Physical copies follow the PHI0 data tick. Local copies issue
    // once per byte and use the same synchronous BRAM as the CPU.
    wire low_access = lookup && local_cycle && low_q && state == IDLE;
    wire dma_low = state == DMA_LOOKUP && low_q && sp_local;
    assign sh_en = busy && ((clearing && !clear_index[15]) || sp_copy || low_access || dma_low);
    assign sh_word_we = clearing;
    assign sh_we = clearing || (sp_copy ? sp_write && data_tick : !read_q);
    assign sh_addr = clearing ? {clear_index[14:0], 2'b00} :
                     sp_copy ? sp_addr[16:0] : phys[16:0];
    assign sh_wdata = sp_copy ? sp_wdata : data_q;

    // Slow video RAM has its own copy. A write to an inhibited fast page
    // must never leak through an E0/E1 read. Bit 8 means the guest has
    // written the byte since takeover. Untouched bytes still read the GS.
    // On the card the idle //e mirror supplies 64K x 9. Text keeps
    // its own port so both arrays can clear during the low-bank wipe.
    (* ram_style = "block" *) logic [8:0] text_pages [0:4095];
    logic [8:0] graphics_q, text_q;
    wire [16:0] screen = sp_copy ? sp_addr[16:0] : phys[16:0];
    // $2000-$9FFF spans exactly 32 KiB. Dropping A15 gives a unique
    // index even across $7FFF/$8000. The same holds for $0400-$0BFF.
    wire [15:0] gfx_index = clearing ? clear_index : {screen[16],screen[14:0]};
    wire [11:0] txt_index = clearing ? clear_index[11:0] : {screen[16],screen[10:0]};
    wire [8:0] screen_byte = clearing ? 9'd0 : {1'b1, sh_wdata};
    wire dma_video = sp_copy && sp_write && data_tick &&
                     globals::gs_display_write(current_map, sp_addr[15:0], sp_addr[16]);
    wire cpu_video = lookup && local_cycle && state == IDLE && video_store_q && !video_valid;
    wire video_write = video_local && (cpu_video || dma_video || (dma_low && video_store_q));
    wire [8:0] slow_byte = phys[15:13] == 0 ? text_q : graphics_q;
    logic slow_miss;
    assign mirror = shadow_q || (slow_q && read_q && slow_miss);
    // Read from the physical CPU address in LOOKUP. The write port
    // takes a registered copy of each accepted store, including DMA.
    // video_valid holds off the next lookup until that write commits.
    assign gs_gfx_raddr = {phys[16], phys[14:0]};
    always_ff @(posedge clk) begin
        gs_gfx_we <= rstn && ((clearing && video_local) ||
                              (video_write && screen[15:13] != 0));
        gs_gfx_waddr <= gfx_index;
        gs_gfx_wdata <= screen_byte;
    end
    if (SHARED_GRAPHICS) begin : g_shared_graphics
        assign graphics_q = gs_gfx_rdata;
    end else begin : g_local_graphics
        // Standalone DMA models have no //e controller.
        (* ram_style = "block" *) logic [8:0] graphics [0:65535];
        always_ff @(posedge clk) begin
            graphics_q <= graphics[gs_gfx_raddr];
            if (gs_gfx_we) graphics[gs_gfx_waddr] <= gs_gfx_wdata;
        end
    end
    always_ff @(posedge clk) begin
        text_q <= text_pages[txt_index];
        if ((clearing && video_local) || (video_write && screen[15:13] == 0))
            text_pages[txt_index] <= screen_byte;
        if (!run) video_valid <= 0;
        else if (video_write) begin
            video_addr <= screen;
            video_data <= sh_wdata;
            video_valid <= 1;
        end else if (video_ready) video_valid <= 0;
    end

    // Clean 4 KiB L2 for expansion RAM and the local E0/E1 pages.
    // Fold the physical line number at 7 and 14 bits. Given A23:12,
    // the index recovers A11:5 first, then A4:3, so 12 tag bits suffice.
    // Clear valid bits during the low-bank wipe, before the loader can
    // replace PSRAM behind us. ROM and video use separate ports.
    (* ram_style = "block" *) logic [63:0] l2_data [0:511];
    (* ram_style = "block" *) logic [12:0] l2_tags [0:511];
    logic [63:0] l2_data_q;
    logic [12:0] l2_tag_q;
    function automatic logic [8:0] l2_slot(input logic [23:3] a);
        return a[11:3] ^ a[18:10] ^ {2'b0, a[23:17]};
    endfunction
    // Start the synchronous read as the CPU line arrives. Paced and
    // SmartPort byte requests already have a registered physical address.
    wire [8:0] l2_index = l2_slot(phys[23:3]);
    // A probe borrows the synchronous L2 read port for one clock. A denial
    // looks like a miss. It never changes the demand state or starts PSRAM.
    // sp_write is the direction, which can remain high between commands
    // in private video mode. Only an active transfer owns the port.
    assign gs_probe_blocked = !run || clearing || start || sp_local || sp_copy ||
                              dma_load || sp_draining;
    wire grant = gs_probe && state == IDLE && !gs_probe_blocked &&
                 !cpu_line && !lookup && !capture;
    logic grant_q;
    logic [11:0] probe_tag;
    always_ff @(posedge clk) begin
        grant_q <= rstn && grant;
        probe_tag <= gs_probe_addr[23:12];
    end
    assign gs_probe_hit = grant_q && !gs_probe_blocked && l2_tag_q == {1'b1, probe_tag};
    assign gs_probe_data = l2_data_q;
    // Select the address from the port owner alone. The grant only
    // enables a read, keeping late cancellation off the BRAM address pins.
    wire l2_hit = l2_tag_q == {1'b1, phys[23:12]};
    // The //e keeps its dirty line until a full writeback completes.
    // Every write still reaches PSRAM. Reads check the clean L2 before
    // using the same port. Retain the physical address through completion.
    // Never serve an old tag on re-entry or after an ARM DMA hold. Let
    // reads pass through to PSRAM while clearing the 512 tags.
    typedef enum logic [2:0] {IIE_IDLE, IIE_READ, IIE_CHECK, IIE_SEND,
                              IIE_ACK, IIE_REPLY} iie_state_t;
    iie_state_t iie_state;
    logic [9:0] iie_clear;
    logic iie_pending;
    wire iie_owned = !busy && !start && !clearing && iie_enable;
    wire iie_scrub = iie_owned && !iie_clear[9];
    wire iie_live = iie_owned && iie_clear[9];
    assign iie_issue = iie_valid && (!iie_rw || iie_state == IIE_SEND);
    assign iie_accept = !busy && (line_accept || iie_state == IIE_ACK);
    assign iie_done = !busy && (line_done || iie_state == IIE_REPLY);
    assign iie_rline = iie_state == IIE_REPLY ? l2_data_q : line_rdata;
    always_ff @(posedge clk) begin
        if (!rstn || !iie_owned) iie_clear <= 0;
        else if (iie_scrub) iie_clear <= iie_clear + 1'b1;
        if (!rstn || !iie_live || line_done) iie_pending <= 0;
        else if (line_accept) iie_pending <= 1;

        if (!rstn || busy) iie_state <= IIE_IDLE;
        else case (iie_state)
            IIE_IDLE: if (iie_valid && iie_rw)
                iie_state <= iie_live ? IIE_READ : IIE_SEND;
            IIE_READ: iie_state <= IIE_CHECK;
            IIE_CHECK: iie_state <= iie_live && l2_hit ? IIE_ACK : IIE_SEND;
            IIE_SEND: if (line_accept) iie_state <= IIE_IDLE;
            IIE_ACK: iie_state <= IIE_REPLY;
            default: iie_state <= IIE_IDLE;
        endcase
    end
    wire [8:0] read_index = cpu_line && state == IDLE ? l2_slot(address[23:3]) :
                            run && state == IDLE && !lookup ? l2_slot(gs_probe_addr) : l2_index;
    wire [8:0] tag_index = clearing ? clear_index[8:0] :
                           iie_scrub ? iie_clear[8:0] : l2_index;
    wire l2_fill = line_done && ((state == WAIT_LINE && run) || (iie_pending && iie_live));
    logic [63:0] line;
    always_ff @(posedge clk) begin
        if (clearing || iie_scrub || l2_fill) l2_tags[tag_index] <= {l2_fill, phys[23:12]};
        if (l2_fill) l2_data[l2_index] <= line_rw ? line_rdata : line;
        if (grant || iie_state == IIE_READ || state == DMA_LOOKUP ||
            (state == IDLE && (cpu_line || lookup))) begin
            l2_tag_q <= l2_tags[read_index];
            l2_data_q <= l2_data[read_index];
        end
    end

    // A CPU line command holds the FIFO head through CPU_DONE. All
    // writes reach PSRAM. Only the completed line enters L2. SmartPort
    // advances one byte at a time and parks the guest through the block,
    // so only that stream can reuse an in-progress line between bytes.
    logic whole_line, dma_continue;
    assign cpu_ack = state == CPU_DONE && cpu_line;
    assign line_valid = state == SEND && run;
    assign line_addr = {phys[23:3], 3'b000};
    assign line_wdata = line;
    assign ready = state == DONE && !dma_line && !video_valid;
    assign sp_local_ready = state == DONE && dma_line && !video_valid;
    assign sp_draining = dma_line;
    assign sp_local_byte = rdata;
    always_ff @(posedge clk) begin
        if (!rstn || !run) begin
            state <= IDLE;
            dma_continue <= 0;
            dma_line <= 0;
            whole_line <= 0;
            if (!busy && iie_valid) begin
                line_rw <= iie_rw;
                line <= iie_wline;
            end
        end else case (state)
            IDLE: if (cpu_line) begin
                whole_line <= 1;
                line <= cpu_wline;
                line_rw <= rw;
                state <= rw ? L2_CHECK : SEND;
            end else if (dma_load) begin
                dma_line <= 1;
                state <= DMA_LOOKUP;
            end else if (lookup && local_cycle && !video_valid) begin
                dma_line <= 0;
                if (low_q || slow_q) state <= BRAM;
                else state <= L2_CHECK;
            end
            DMA_LOOKUP: if (!sp_local) state <= IDLE;
            else if (low_q) state <= read_q ? BRAM : DONE;
            else state <= dma_continue ? MERGE : L2_CHECK;
            L2_CHECK: begin
                line_rw <= 1;
                line <= l2_data_q;
                if (l2_hit) state <= whole_line ? CPU_DONE : MERGE;
                else state <= SEND;
            end
            BRAM: begin
                rdata <= slow_q ? slow_byte[7:0] : sh_rdata;
                slow_miss <= !slow_byte[8];
                state <= DONE;
            end
            SEND: if (line_accept) state <= WAIT_LINE;
            CPU_DONE: begin
                whole_line <= 0;
                state <= IDLE;
            end
            WAIT_LINE: if (line_done) begin
                if (line_rw) line <= line_rdata;
                if (whole_line) state <= CPU_DONE;
                else state <= line_rw ? MERGE : DONE;
            end
            MERGE: if (dma_line && !sp_local) state <= IDLE;
            else begin
                dma_continue <= dma_line && !flush_line;
                if (read_q) begin
                    rdata <= line[8*phys[2:0] +: 8];
                    state <= DONE;
                end else begin
                    line[8*phys[2:0] +: 8] <= data_q;
                    line_rw <= 0;
                    state <= dma_line && !flush_line ? DONE : SEND;
                end
            end
            // Hold the acknowledgement until the renderer has accepted
            // this byte. Never repeat its BRAM write under backpressure.
            DONE: if (dma_line ? (!video_valid || !sp_local) : !lookup) state <= IDLE;
            default: state <= IDLE;
        endcase
        // An aborted partial line must not leak into a subsequent CPU
        // load. Drain any accepted PSRAM transaction before reuse.
        if (dma_line && !sp_local) begin
            dma_continue <= 0;
            if (state == IDLE) dma_line <= 0;
        end
    end
endmodule
