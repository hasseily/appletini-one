`timescale 1ns / 1ps
// B1 GS accelerator. The motherboard owns I/O, slow RAM and the ROM.
// The native CPU resets $C037 through bank E0 when we cannot select directly.
module apple_gs_boot_master #(
    // Fabric clocks from the PHI0 rise to the A14 rise of a device store.
    // Benches with a short PHI0 give a smaller value.
    parameter logic [5:0] A14_DELAY = 6'd9
) (
    input logic clk, rstn, start, stop, allowed,
    input logic [1:0] ram_mode = 2'b00,
    input logic private_video = 1'b0, bank_latch = 1'b1,
    output logic video_local, video_valid,
    output logic [16:0] video_addr,
    output logic [7:0] video_data,
    input logic video_ready = 1'b1, sp_to_ram = 1'b0,
    output logic fast_enabled, fast_extended,
    output logic sh_en, sh_we, sh_word_we,
    output logic [16:0] sh_addr,
    output logic [7:0] sh_wdata,
    input logic [7:0] sh_rdata = 8'd0,
    output globals::gs_ram_map_t ram_map,
    input logic cpu_line = 1'b0,
    input logic [63:0] cpu_wline = 64'd0,
    output logic cpu_ack,
    output logic line_valid, line_rw,
    output logic [23:0] line_addr,
    output logic [63:0] line_wdata,
    input logic line_accept = 1'b0, line_done = 1'b0,
    input logic [63:0] line_rdata = 64'd0,
    input globals::AppleBus_read bus_in,
    input logic data_tick, slot_reply,
    input logic [7:0] slot_data,
    input logic disk_tick, external_disk,
    input logic [7:0] disk_data,
    output logic disk_timing, scc_cycle, a14_cycle,
    output logic guest_slow, ram_fill, ram_flush,
    output logic [31:0] disk_status,
    output logic sp_forward_scb,
    output globals::AppleBus_write bus_out,
    output logic write_cycle,
    output logic [7:0] write_data,
    input logic sp_request, sp_copy, sp_finished, sp_write,
    input logic [15:0] sp_addr,
    input logic [7:0] sp_wdata,
    output logic sp_bank_valid, sp_grant,
    output logic [7:0] sp_bank,
    input logic sp_local = 1'b0, sp_local_valid = 1'b0, sp_local_last = 1'b0,
    input logic [23:0] sp_local_addr = 24'd0,
    input logic [7:0] sp_payload = 8'd0,
    output logic sp_local_ready,
    output logic [7:0] sp_local_byte,
    input logic valid, active, rw, vpa, vda, vector_n,
    input logic [23:0] address,
    input logic [7:0] wdata,
    output logic run, ack, busy, finished,
    output logic [7:0] rdata,
    input logic [8:0] trace_index = 9'd0,
    input logic [23:0] trace_skip = 24'd0,
    input logic trace_auto = 1'b0,
    output logic trace_rolling, trace_frozen,
    output logic [23:0] trace_base,
    output logic [31:0] trace_fault, trace_c068,
    output logic [9:0] trace_count,
    output logic [63:0] trace_data,
    output logic [31:0] status, last_fetch, transfers
);
    // The status word reports the state number: keep the numbers stable.
    typedef enum logic [3:0] {IDLE, FIND_HOST, GET_GRANT, PARK_IN, DISPATCH,
        SELECT_BANK, ACCESS_READ, ACCESS_WRITE, YIELD_BUS, STOP_BUS,
        A14_WRITE, CACHE_LOOKUP = 4'd13, ISSUE, COMPLETE_READ} state_t;
    state_t state;
    localparam logic [15:0] PARK = 16'hBFD2;
    logic cpu_write;
    logic [7:0] cpu_wdata;
    logic phi_q, request, drive, first_poll, stopping, parked;
    logic [2:0] error;
    logic [7:0] bank, driver_bank;
    logic [15:0] bus_addr;
    logic [17:0] wait_count;
    logic [7:0] grant_cycles;
    logic [7:0] sampled_slot_data, sampled_bus_data;
    logic sampled_slot_reply, sampled_ok, flat_low, ramrd, ramwrt;
    logic disk_motor, disk_write, select_35;
    logic iwm_motor, iwm_q6, iwm_q7;
    logic disk_pending, disk_hold;
    logic [7:0] guest_aux [0:31];
    logic [31:0] replaced;
    wire fall = phi_q && !bus_in.phi0;
    wire rise = !phi_q && bus_in.phi0;
    // DISPATCH already takes one edge before LOOKUP or ISSUE. Capture the
    // same FIFO entry as the block RAM reads on that edge. Keep the live
    // valid, stop and grant checks on the bus operation itself.
    logic [23:0] issue_addr;
    logic [7:0] issue_data;
    logic issue_rw, issue_vector_n, issue_cycle;
    wire bus_cycle = active && (vpa || vda);
    wire fast_cycle, fast_ready, clearing, mirror, all_banks;
    wire [7:0] fast_data;
    wire fast_range = fast_enabled && (!address[23] ||
                      (fast_extended && address[23:21] != 3'b111));
    wire slow_video_bank = video_local && address[23:17] == 7'h70;
    wire sp_draining;
    wire capture = state == DISPATCH && valid && !ack && !disk_pending &&
                   !sp_request && !sp_local && !sp_draining;
    logic issue_mapped, issue_io, issue_ram_marker;
    logic [1:0] patch_operand;
    logic [7:0] raw_data;
    // Keep bank DF out of the ROM memory map. ROM 01 rejects a free
    // block ending at E0/0000 for GS/OS's first full-bank allocation.
    // Start at DE and count one reserved bank. Patch operands only,
    // after the raw ROM cache, so checksum reads see the original bytes.
    assign rdata = patch_operand == 1 && raw_data == 8'h7F ? 8'hDE :
                   patch_operand == 2 && raw_data == 8'h60 ? 8'h01 : raw_data;
    wire map_bank = address[23:17] == 0 || (fast_range && all_banks);
    apple_gs_fast_ram fast_ram_i (
        .clk, .rstn, .start(state == IDLE && start && allowed && bus_in.res),
        .bus_in, .private_video, .bank_latch, .video_local, .video_valid,
        .video_addr, .video_data, .video_ready,
        .busy, .run, .mode(ram_mode), .enabled(fast_enabled), .extended(fast_extended), .clearing,
        .capture, .lookup(state == CACHE_LOOKUP), .retire(ack && valid && bus_cycle),
        .io_cycle(issue_io), .address, .wdata, .rw, .vector_n, .ramrd, .ramwrt, .flat_low,
        .local_cycle(fast_cycle), .mirror, .all_banks, .ready(fast_ready), .rdata(fast_data),
        .sp_copy, .sp_write(sp_write || (video_local && sp_to_ram)), .data_tick,
        .sp_addr(sp_local_addr), .sp_wdata, .sp_forward_scb,
        .sp_local, .sp_local_valid(sp_local_valid && state == DISPATCH && !disk_hold),
        .sp_local_last, .sp_payload, .sp_to_ram,
        .sp_local_ready, .sp_local_byte, .sp_draining,
        .sh_en, .sh_we, .sh_word_we, .sh_addr, .sh_wdata, .sh_rdata,
        .ram_map, .cpu_line, .cpu_wline, .cpu_ack,
        .line_valid, .line_rw, .line_addr, .line_wdata, .line_accept, .line_done, .line_rdata
    );
    always_ff @(posedge clk) begin
        if (capture) begin
            // The guest owns the shadow BRAM throughout native handbacks.
            // A split read/write map can only invalidate a bank-zero word.
            // Expansion addresses name physical PSRAM until SPEED.4
            // enables low-bank aliases, LC and I/O in every bank.
            ram_fill <= (fast_enabled && address[23:16] == 0 && address[15:12] < 12 &&
                         (rw || ramrd == ramwrt || address[15:9] == 0)) ||
                        (fast_range && address[23:17] != 0 && !all_banks);
            // A SmartPort transfer starts at a blocking CFF5 poll. Drop
            // the old view before the guest can use its next RAM byte.
            ram_flush <= fast_enabled && bus_cycle &&
                (address[15:0] == 16'hCFF5 ||
                 (((map_bank && !flat_low) || address[23:17] == 7'h70) &&
                  address[15:8] == 8'hC0 &&
                  ((!rw && (address[7:4] == 0 || address[7:0] == 8'h68 ||
                            (address[7:0] == 8'h36 && wdata[4] != all_banks))) ||
                   address[7:2] == 6'h15)));
            issue_mapped <= map_bank && !flat_low;
            issue_io <= ((map_bank && !flat_low) || address[23:17] == 7'h70) &&
                        address[15:8] == 8'hC0;
            // Resolve the slow aux bank like apple_gs_fast_ram. $E0/15FF
            // also reaches aux when RAMRD or RAMWRT selects it.
            issue_ram_marker <= fast_enabled && address[23:17] == 7'h70 &&
                address[15:0] == 16'h15FF &&
                ((address[16] && bank_latch) || (rw ? ramrd : ramwrt));
            patch_operand <= 0;
            if (fast_extended && rw && vpa && !vda) case (address)
                24'hFF0302, 24'hFF0314, 24'hFC030B, 24'hFC031D: patch_operand <= 1;
                24'hFF031C, 24'hFC0325: patch_operand <= 2;
                default: ;
            endcase
            issue_addr <= address;
            issue_data <= wdata;
            issue_rw <= rw;
            issue_vector_n <= vector_n;
            issue_cycle <= bus_cycle;
        end
    end
    wire issue_low = issue_addr[23:17] == 0;
    wire io_bank = issue_mapped || issue_addr[23:17] == 7'h70;
    wire mapped_io = issue_io;
    // GSBOOT starts the motherboard at 1.024 MHz. Keep it there for DMA,
    // but let the guest read back its own Fast bit across bank handoffs.
    logic guest_fast, guest_ram_valid;
    logic [3:0] border_color;
    logic border_valid;
    wire speed_access = mapped_io && issue_addr[7:0] == 8'h36;
    wire scc_access = mapped_io && issue_addr[7:2] == 6'h0E;
    // ROM 01 at $FF/01EE trusts the memory map and its $E1/1688 jump
    // when $E1/15FF.7 is set. Private fast RAM disappears on handback.
    // Neither CPU can reuse the other CPU's map. Keep the low bits shared.
    wire [7:0] physical_wdata = {issue_data[7] && !speed_access && !issue_ram_marker, issue_data[6:0]};
    function automatic logic [7:0] guest_read(input logic [7:0] data);
        // ROM clock traffic reads, masks and writes $C034. Keep live
        // clock bits but never feed a noisy VGC color back to the guest.
        if (mapped_io && issue_addr[7:0] == 8'h34 && border_valid)
            return {data[7:4], border_color};
        return {speed_access ? guest_fast : issue_ram_marker ? guest_ram_valid : data[7], data[6:0]};
    endfunction
    // The internal IWM and an external slot 6 controller use the same
    // switches. DISKREG.6 selects 3.5-inch drives on the IWM only.
    wire disk_switch = mapped_io && issue_addr[7:4] == 4'hE &&
                       (external_disk || !select_35);
    wire disk_begin = disk_switch && (issue_addr[3:0] == 4'h9 || issue_addr[3:0] == 4'hF);
    assign disk_timing = disk_motor || disk_write;
    assign disk_status = {16'h4744, 11'd0, external_disk, disk_timing,
                          select_35, disk_write, disk_motor};
    // A plain DMA store to the SCC, the Sound GLU or the IWM gives the
    // device the stale motherboard data bus byte. Start these stores at the
    // device address minus $4000, a RAM address, in bank E0 or E1. The
    // Mega II is selected from the start of the cycle. Then raise A14 while
    // PHI0 is high: the cycle becomes an I/O write and the device takes
    // the DMA byte.
    // B1 with ROM 01, 1024 stores for each delay to the IWM and the SCC in
    // bank E1 and to the Sound GLU address pointer in bank E0: correct
    // stores and no changed RAM cell for A14 delays of 4 to 13 fabric
    // clocks after the filtered PHI0 rise. Below 4 a RAM page is lost.
    // Above 13 the RAM cell at the start address takes the byte. The
    // same cycle in bank 00 destroys a RAM page at every delay: never
    // use bank 00 for it.
    logic [5:0] a14_timer;
    // GS/OS sets Q6, reads $C0EF to raise Q7, then writes the mode
    // through $C0ED with both lines already high. A byte stream shifts
    // with Q6 low before each $C0ED and needs the early PHI0 reply.
    wire a14_iwm = mapped_io && !external_disk &&
                   ((issue_addr[7:0] == 8'hEF && !disk_timing) ||
                    (issue_addr[7:0] == 8'hED && iwm_q6 && iwm_q7 && !iwm_motor));
    wire a14_glu = mapped_io && issue_addr[7:2] == 6'h0F;
    wire a14_write = (scc_access || a14_iwm || a14_glu) && !issue_rw;
    // Tag only the actual device store, never the preceding bank change.
    assign a14_cycle = state == A14_WRITE;
    // Keep the slow bank in use. From another bank, use the bank of the address.
    wire [7:0] a14_bank = {7'h70, bank[7:1] == 7'h70 ? bank[0] : issue_addr[16]};
    // The four mapped banks decode the same motherboard registers.
    // Keep the current DMA bank for a real $C000-$C06F cycle when both
    // addresses select I/O. Never alias flat RAM, slot space or vector
    // pulls. $C037 stays private in ISSUE.
    wire bank_has_io = bank[7:1] == 7'h70 || (bank[7:1] == 0 && !flat_low);
    // Both low banks decode $C037 when I/O is visible. Do not write
    // through an expansion or flat bank, where $C037 is ordinary RAM.
    wire low_bank_switch = !fast_enabled && bank[7:1] == 0 && !flat_low &&
                           issue_low && issue_vector_n && !a14_write &&
                           !disk_timing && !disk_begin && !disk_hold;
    wire same_io = mapped_io && issue_addr[7:4] < 7 && bank_has_io && issue_vector_n;
    // The slot cannot drive the 65816 VP pin. Read the actual ROM bank
    // on vector pulls when the GS overlays the language-card window.
    wire [7:0] target_bank = a14_write ? a14_bank : same_io ? bank :
                             (!issue_vector_n && !flat_low && issue_addr[23:16] == 0) ?
                             8'hFF : ((mirror && issue_addr[23:17] != 7'h70) ||
                                      (issue_mapped && !issue_low)) ?
                             {7'd0, issue_addr[16]} : issue_addr[23:16];
    wire host_code = issue_low && issue_addr[15:5] == 11'h5FF &&
                     (issue_addr[16] || (issue_rw ? ramrd : ramwrt));
    // Both ROM 01 and ROM 3 have physical ROM at FE/FF and onboard fast
    // RAM at 00/01. In the expansion RAM range, cache program fetches only.
    // Data reads, including ROM memory sizing on an empty socket, go to the GS.
    wire low_bank = address[23:17] == 0;
    wire fixed_rom = address[23:17] == 7'h7F;
    wire base_ram = low_bank && address[15:8] < 8'hC0 &&
                    address[15:5] != 11'h5FF;
    wire expansion_code = !address[23] && !low_bank && vpa;
    wire cache_read = rw && vector_n && (fixed_rom || (!fast_enabled && (base_ram || expansion_code)));
    wire map_access = io_bank && issue_addr[15:12] == 4'hC;
    // The top seven bits of a fixed ROM address are all ones. Store the
    // remaining six tag bits and a valid bit with each of 2048 bytes.
    // Only reset and a fresh takeover clear ROM. RAM generation wrap and
    // RAM fills at the same offset must leave the fixed ROM alone.
    (* ram_style = "block" *) logic [14:0] rom_lines [0:2047];
    logic [14:0] rom_q;
    logic rom_wiping, rom_ready;
    logic [10:0] rom_index;
    wire rom_hit = !rom_wiping && rom_ready && rom_q[14] &&
                   rom_q[13:8] == issue_addr[16:11];
    // Main/aux aliases share the same index. Even with split RAMRD and
    // RAMWRT, dropping that index discards every cached view of a store.
    // ALTZP maps reads and writes together, so pages 0 and 1 can also
    // install the byte once the physical write has completed.
    // Expansion data reads still go to the board for memory sizing.
    // A store there can overwrite a cached instruction. Keep the full
    // flush if SPEED.4 extends the low-bank mapping into these banks.
    logic indexed_store;
    wire drop_byte = state == ISSUE && fall && valid && issue_cycle && indexed_store;
    // Keep global invalidation for mapping changes, SmartPort and
    // handbacks where another master could have written memory.
    // Generation zero marks an empty RAM line.
    (* ram_style = "block" *) logic [29:0] lines [0:1023];
    logic [29:0] line_q;
    logic [7:0] generation;
    logic wiping, line_ready;
    logic [9:0] wipe_index;
    wire ram_hit = !wiping && line_ready && line_q[29:16] == issue_addr[23:10] &&
                   line_q[15:8] == generation;
    wire issue_rom = issue_addr[23:17] == 7'h7F;
    wire cache_hit = issue_rom ? rom_hit : ram_hit;
    wire live_ok = bus_in.addr == bus_addr && bus_in.rw;
    wire [7:0] read_byte = sampled_slot_reply ? sampled_slot_data : sampled_bus_data;
    wire read_due = state == COMPLETE_READ || (state == ACCESS_READ && fall && !data_tick);
    wire can_retire = !stop && !stopping && rstn && allowed && bus_in.res && !bus_in.b1_dma_abort;
    wire write_through = state == ACCESS_WRITE && fall && valid && can_retire &&
                         !fast_enabled && issue_addr[23:9] == 0;
    wire accept_read = read_due && sampled_ok && valid && can_retire;
    logic issue_cache_read;
    always_ff @(posedge clk) begin
        if (capture) begin
            issue_cache_read <= cache_read;
            indexed_store <= !fast_enabled && !rw &&
                             (base_ram || (!address[23] && !low_bank && !all_banks));
        end
    end

    wire cache_fill = accept_read && issue_cache_read;
    wire [10:0] rom_waddr = rom_wiping ? rom_index : issue_addr[10:0];
    wire [14:0] rom_wdata = rom_wiping ? 15'd0 : {1'b1, issue_addr[16:11], read_byte};
    wire [9:0] cache_waddr = wiping ? wipe_index : issue_addr[9:0];
    wire [29:0] cache_wdata = wiping || drop_byte ? 30'd0 :
                              {issue_addr[23:10], generation, write_through ? issue_data : read_byte};
`ifndef SYNTHESIS
    always @(negedge clk) begin
        if (rstn && busy !== (state != IDLE))
            $fatal(1, "Boot bus ownership changed relative to the state");
        if (rstn && valid && (state == ISSUE || state == CACHE_LOOKUP || disk_pending) &&
            {issue_addr, issue_data, issue_rw, issue_vector_n, issue_cycle} !==
            {address, wdata, rw, vector_n, bus_cycle})
            $fatal(1, "GS request changed before retirement");
    end
`endif
    // Only a fresh guest bank write qualifies the ROM's block request.
    // Physical $C037 writes from the native helper are bank switches only.
    assign sp_bank = driver_bank;
    always_ff @(posedge clk) begin
        if (!rstn || !run || sp_finished) sp_bank_valid <= 0;
        else if (state == ISSUE && fall && valid && mapped_io &&
                 issue_addr[15:0] == 16'hC037 && !issue_rw) sp_bank_valid <= 1;
    end
    // Reserve room for the whole 64-byte burst before our 128-cycle
    // handback. Leave the B1 grant and all pad enables under this master.
    assign sp_grant = state == DISPATCH && !disk_hold && sp_request &&
                      (sp_copy ? !(stopping && fall) :
                       !stopping && !stop && !ramrd && !ramwrt && bank == driver_bank &&
                       (!video_local || video_ready) && grant_cycles[7:6] == 0);
    assign write_cycle = sp_copy ? sp_write : cpu_write;
    assign write_data = sp_copy ? sp_wdata : cpu_wdata;
    // A cached loop can run indefinitely in one bank. Offer the slot bus
    // back after 128 PHI0 cycles, between guest requests. A Disk II
    // switch renews that interval. Never split a Q7 write stream.
    always_ff @(posedge clk) begin
        if (!rstn || !drive || (disk_pending && bus_cycle && disk_switch)) grant_cycles <= 0;
        else if (fall && !grant_cycles[7]) grant_cycles <= grant_cycles + 1'b1;
    end
    // Keep resets and the generation comparator off the block RAM ports.
    always_ff @(posedge clk) begin
        // The empty FIFO head can change on the CPU clock. A 7-series
        // BRAM needs a stable address even for reads (UG473 Table 1-20).
        // Read only when accepting a settled request. Use its registered
        // address for a later fill. Neither change adds a lookup cycle.
        if (capture) begin
            rom_q <= rom_lines[address[10:0]];
            line_q <= lines[address[9:0]];
        end
        rom_ready <= !rom_wiping;
        if (rom_wiping || (cache_fill && issue_rom))
            rom_lines[rom_waddr] <= rom_wdata;
        line_ready <= !wiping;
        if (wiping || drop_byte || write_through || (cache_fill && !issue_rom))
            lines[cache_waddr] <= cache_wdata;
    end
    // The protected native loop restores the DMA bank, then reads
    // $BFD4 and $BFD5. The IIgs can keep its $C037 store off the slot.
    // Check the two selected data phases independently of the address
    // strobes that request the bus. A later pair cannot clear a bad gap.
    logic reset_seen, helper_first, helper_pair, other_access;
    always_ff @(posedge clk) begin
        if (!rstn || !run || (state == PARK_IN && parked && fall)) begin
            reset_seen <= 0;
            helper_first <= 0;
            helper_pair <= 0;
            other_access <= !bus_in.nmi;
        end else if (!bus_in.nmi) begin
            // NMI can divert the parked CPU on release. Its handler's
            // fast RAM writes need not reach the slot.
            other_access <= 1;
        end else if ((state == FIND_HOST || state == GET_GRANT) && data_tick && !bus_in.m2sel) begin
            if (state == FIND_HOST && !helper_first && !reset_seen &&
                !bus_in.rw && bus_in.addr == 16'hC037 && bus_in.data == 8'hE0)
                reset_seen <= 1;
            else if (state == FIND_HOST && !helper_first && bus_in.rw && bus_in.addr == 16'hBFD4)
                helper_first <= 1;
            else if (state == GET_GRANT && helper_first && !helper_pair &&
                     bus_in.rw && bus_in.addr == 16'hBFD5)
                helper_pair <= 1;
            else
                other_access <= 1;
        end
    end
    wire quiet_return = bus_in.b1_dma_quiet && helper_pair && !other_access && bus_in.nmi;
    wire flush_return = state == PARK_IN && parked && run && !quiet_return;
    always_ff @(posedge clk) begin
        if (!rstn || (state == IDLE && start)) begin
            rom_wiping <= 1;
            rom_index <= 0;
        end else if (rom_wiping) begin
            rom_index <= rom_index + 1'b1;
            if (&rom_index) rom_wiping <= 0;
        end
    end
    always_ff @(posedge clk) begin
        if (!rstn || (state == IDLE && start)) begin
            wiping <= 1;
            wipe_index <= 0;
            generation <= 1;
        end else if (wiping) begin
            wipe_index <= wipe_index + 1'b1;
            if (&wipe_index) wiping <= 0;
        end else if (fall && ((sp_grant && !sp_copy) || flush_return ||
                     (state == ISSUE && valid && issue_cycle &&
                      ((!issue_rw && !indexed_store) || map_access)))) begin
            if (&generation) begin
                wiping <= 1;
                wipe_index <= 0;
                generation <= 1;
            end else generation <= generation + 1'b1;
        end
    end
    assign status = {8'h19, bank, driver_bank, error, state, run};
    // Keep a window of 512 completions, even after STOP or Apple RESET.
    // The request FIFO still presents the retiring entry on the ACK edge.
    // Stage the tap before the RAM so it never gates a request or response.
    (* ram_style = "block" *) logic [63:0] boot_trace [0:511];
    logic [63:0] trace_row_q;
    logic trace_write_q, trace_transfer_q;
    logic [2:0] trace_pins_q;
    logic [23:0] trace_remaining_q;
    logic [3:0] read_fault_q;
    // In rolling mode keep the first trigger and 31 following requests.
    // Decode only the registered trace copy. A data read in expansion
    // RAM or an ordinary language-card read must not trigger a capture.
    logic [5:0] trace_tail_q;
    wire trace_vector = trace_row_q[43:40] == 4'h3 &&
                        (trace_row_q[31:8] == 24'h00FFE4 || trace_row_q[31:8] == 24'h00FFE6);
    wire trace_opcode = trace_row_q[43:40] == 4'hF &&
                        trace_row_q[31:24] >= 8'h02 && trace_row_q[31:24] < 8'hE0;
    wire trace_hit = trace_rolling && trace_tail_q == 0 && (trace_vector || trace_opcode);
    assign trace_frozen = trace_tail_q[5];
    wire trace_store = trace_write_q && !trace_frozen && trace_remaining_q == 0 &&
                       (trace_rolling || !trace_count[9]);
    // Once full, the oldest row doubles as the next write position.
    wire [8:0] trace_slot = trace_count[9] ? trace_base[8:0] : trace_count[8:0];
    logic [7:0] trace_c037_q;
    wire trace_start = state == IDLE && start && allowed && bus_in.res;

    // ROM 01 reads $E1/C068 first. Keep the first bank-zero data read
    // and write even after the ring wraps and the ROM restores the byte.
    // Only observe ACKed rows, including those before a fixed window.
    always_ff @(posedge clk) begin
        if (!rstn)
            trace_c068 <= 0;
        else if (trace_start)
            trace_c068 <= {trace_c068[31:24] + 8'd1, 24'd0};
        else if (trace_write_q && !trace_frozen && (trace_rolling || !trace_count[9]) &&
                 trace_row_q[43:41] == 3'b101 && trace_row_q[31:8] == 24'h00C068) begin
            if (trace_row_q[40] && !trace_c068[16]) begin
                trace_c068[16] <= 1;
                trace_c068[7:0] <= trace_row_q[7:0];
            end
            if (!trace_row_q[40] && !trace_c068[17]) begin
                trace_c068[17] <= 1;
                trace_c068[15:8] <= trace_row_q[7:0];
            end
        end
    end

    always_ff @(posedge clk) begin
        trace_transfer_q <= transfers[0];
        if (!rstn || trace_start)
            trace_c037_q <= 0;
        else if (data_tick && !bus_in.rw && bus_in.addr == 16'hC037)
            trace_c037_q <= bus_in.data;
        if (data_tick || (disk_pending && disk_tick))
            trace_pins_q <= {bus_in.rw, bus_in.m2b0, bus_in.m2sel};

        // The transfer counter changes with ACK only for a physical transfer.
        // Pin samples describe that transfer, not a controller cache hit.
        trace_row_q <= {6'd0, bus_in.nmi, bus_in.irq, trace_c037_q,
                        trace_pins_q, transfers[0] ^ trace_transfer_q,
                        vector_n, vpa, vda, rw, bank, address, rw ? rdata : wdata};
        trace_write_q <= rstn && ack && valid && bus_cycle;
        if (!rstn || trace_start) begin
            trace_rolling <= rstn && trace_auto;
            trace_base <= rstn && !trace_auto ? trace_skip : 0;
            trace_remaining_q <= rstn && !trace_auto ? trace_skip : 0;
            trace_count <= 0;
            trace_tail_q <= 0;
        end else if (trace_store) begin
            if (trace_count[9]) trace_base <= trace_base + 1'b1;
            else trace_count <= trace_count + 1'b1;
            if (trace_hit || trace_tail_q != 0) trace_tail_q <= trace_tail_q + 1'b1;
        end else if (trace_write_q && trace_remaining_q != 0)
            trace_remaining_q <= trace_remaining_q - 1'b1;
    end

    always_ff @(posedge clk) begin
        if (trace_store)
            boot_trace[trace_slot] <= {5'd0, trace_hit, trace_row_q[57:0]};
        trace_data <= boot_trace[trace_index];
    end

    // The first motor-on or Q7-high cycle itself uses the early reply.
    // This puts the following opcode on the very next PHI0, even if it
    // would normally execute entirely inside the CPU island.
    wire disk_access = state == ISSUE && fall && valid && issue_cycle &&
                       target_bank == bank && mapped_io && issue_addr[7:4] == 4'hE;
    wire disk_issue = disk_access && (external_disk || !select_35);
    wire guest_store = (state == ACCESS_WRITE && fall) || (disk_pending && disk_tick && cpu_write);
    wire io_store = mapped_io && guest_store;
    // Qualify the physical cycle, including any bank handoff. The same
    // low address in flat RAM must keep the normal RAM timing.
    always_ff @(posedge clk) begin
        if (!rstn || !run) scc_cycle <= 0;
        else if (fall) scc_cycle <= state == ISSUE && valid && issue_cycle &&
                                    target_bank == bank && scc_access && !a14_write;
    end
    always_ff @(posedge clk) begin
        // Use the selected speed until the guest explicitly requests
        // slow mode. GSBOOT keeps the physical Fast bit clear either way.
        if (!rstn || !run) begin
            guest_fast <= 0;
            guest_slow <= 0;
        end else if (io_store && speed_access) begin
            guest_fast <= issue_data[7];
            guest_slow <= !issue_data[7];
        end
        if (!rstn || !run || !bus_in.res) border_valid <= 0;
        else if (io_store && issue_addr[7:0] == 8'h34) begin
            border_color <= issue_data[3:0];
            border_valid <= 1;
        end else if (!drive && data_tick && !bus_in.m2sel && !bus_in.rw &&
                     bus_in.addr == 16'hC034) begin
            border_color <= bus_in.data[3:0];
            border_valid <= 1;
        end
        if (!rstn || !run) guest_ram_valid <= 0;
        else if (guest_store && issue_ram_marker) guest_ram_valid <= issue_data[7];
    end
    // Follow the internal switches independently of the 5.25-inch
    // timing latches. A bank-select cycle has not touched the IWM yet.
    always_ff @(posedge clk) begin
        if (!rstn || !run || !bus_in.res || external_disk) begin
            iwm_motor <= 0;
            iwm_q6 <= 0;
            iwm_q7 <= 0;
        end else if (disk_access) begin
            case (issue_addr[3:0])
                4'h8, 4'h9: iwm_motor <= issue_addr[0];
                4'hC, 4'hD: iwm_q6 <= issue_addr[0];
                4'hE, 4'hF: iwm_q7 <= issue_addr[0];
                default: ;
            endcase
        end
    end
    always_ff @(posedge clk) begin
        if (!rstn || !run || !bus_in.res) begin
            disk_motor <= 0;
            disk_write <= 0;
            select_35 <= 0;
        end else if (io_store && bus_addr == 16'hC031) begin
            select_35 <= cpu_wdata[6];
            if (!external_disk && cpu_wdata[6]) begin
                disk_motor <= 0;
                disk_write <= 0;
            end
        end else if (disk_issue) begin
            case (issue_addr[3:0])
                4'h9: disk_motor <= 1;
                4'h8: begin disk_motor <= 0; disk_write <= 0; end
                4'hF: disk_write <= 1;
                4'hE: disk_write <= 0;
                default: ;
            endcase
        end
    end
    always_comb begin
        bus_out = '0;
        bus_out.assert_dma = request;
        bus_out.wr_addr_rw_en = drive;
        bus_out.wr_addr = sp_copy ? sp_addr : bus_addr;
        bus_out.wr_rw = !write_cycle;
    end
    always_ff @(posedge clk) begin
        phi_q <= bus_in.phi0;
        ack <= 0;
        finished <= 0;
        if (!rstn) begin
            disk_pending <= 0;
            disk_hold <= 0;
            state <= IDLE;
            busy <= 0;
            run <= 0;
            drive <= 0;
            request <= 0;
            cpu_write <= 0;
            stopping <= 0;
            error <= 0;
            trace_fault <= 0;
            bank <= 0;
            driver_bank <= 0;
            last_fetch <= 0;
            transfers <= 0;
        end else begin
            if (stop && busy) stopping <= 1;
            // A disk reply advances the CPU while PHI0 is still high.
            // Keep the registered address, write byte and R/W through
            // the falling edge. Park if the next request needs a wait.
            if (disk_hold && fall) begin
                disk_hold <= 0;
                cpu_write <= 0;
                bus_addr <= PARK;
            end
            if (io_store) case (bus_addr)
                16'hC002,16'hC003: ramrd <= bus_addr[0];
                16'hC004,16'hC005: ramwrt <= bus_addr[0];
                16'hC035: flat_low <= cpu_wdata[6];
                16'hC068: {ramrd,ramwrt} <= cpu_wdata[5:4];
                default: ;
            endcase
            if (disk_pending) begin
                if (disk_tick || fall) begin
                    disk_pending <= 0;
                    if (!disk_tick || !valid || bus_in.addr != bus_addr ||
                        bus_in.rw != !cpu_write) begin
                        error <= 3;
                        // Keep the failed issue separately even when the trace is full.
                        trace_fault <= {1'b1, 1'b1, issue_rw, !valid, !disk_tick, 1'b0,
                                        disk_tick && bus_in.addr != bus_addr,
                                        disk_tick && bus_in.rw != !cpu_write, issue_addr};
                        state <= STOP_BUS;
                    end else if (can_retire) begin
                        raw_data <= guest_read(slot_reply && !bus_in.m2sel ? slot_data : disk_data);
                        ack <= 1;
                        if (bus_cycle) transfers <= transfers + 1'b1;
                        if (vda && vpa) last_fetch <= {8'd0, address};
                    end
                end
            end else case (state)
                IDLE: if (start && allowed && bus_in.res) begin
                    busy <= 1;
                    run <= 0;
                    bus_addr <= PARK;
                    first_poll <= 0;
                    flat_low <= 0;
                    ramrd <= 0;
                    ramwrt <= 0;
                    replaced <= 0;
                    driver_bank <= 0;
                    error <= 0;
                    trace_fault <= 0;
                    last_fetch <= 0;
                    transfers <= 0;
                    stopping <= 0;
                    wait_count <= 0;
                    state <= FIND_HOST;
                end
                FIND_HOST: begin
                    if (bus_in.serve_en && !bus_in.m2sel) begin
                        first_poll <= bus_in.rw && bus_in.addr == 16'hBFD4;
                        if (!clearing && first_poll && bus_in.rw && bus_in.addr == 16'hBFD5) begin
                            bank <= 8'hE0;
                            request <= 1;
                            state <= GET_GRANT;
                        end
                    end
                    wait_count <= wait_count + 1'b1;
                    if (&wait_count) begin
                        error <= 1;
                        state <= STOP_BUS;
                    end
                end
                GET_GRANT: begin
                    wait_count <= wait_count + 1'b1;
                    if (!bus_in.b1_dma_wait) begin
                        drive <= 1;
                        parked <= 0;
                        state <= PARK_IN;
                    end else if (rise || &wait_count) begin
                        error <= 2;
                        state <= STOP_BUS;
                    end
                end
                PARK_IN: begin
                    if (data_tick) parked <= 1;
                    if (fall && parked) begin
                        run <= 1;
                        state <= DISPATCH;
                    end
                end
                DISPATCH: if (sp_request && !disk_hold) begin
                    // Freeze the guest FIFO while the shared block engine
                    // uses the parked bus. Reselect the guest bank after each yield.
                    if (!sp_copy) begin
                        if (grant_cycles[7:6] != 0 || (bank != driver_bank && bank != 8'hE0))
                            state <= YIELD_BUS;
                        else if (bank == 8'hE0 && fall) begin
                            bus_addr <= 16'hC037;
                            cpu_wdata <= driver_bank;
                            cpu_write <= 1;
                            state <= SELECT_BANK;
                        end
                    end
                end else if (grant_cycles[7] && !disk_write) begin
                    state <= YIELD_BUS;
                end else if (valid && !ack && !sp_request && !sp_local && !sp_draining) begin
                    if ((fast_range || slow_video_bank) && bus_cycle) state <= CACHE_LOOKUP;
                    else if (disk_timing) state <= ISSUE;
                    else if (!bus_cycle) begin
                        ack <= 1;
                        raw_data <= 0;
                    end else state <= cache_read ? CACHE_LOOKUP : ISSUE;
                end
                CACHE_LOOKUP: begin
                    if (fast_cycle) begin
                        if (fast_ready && mirror) state <= ISSUE;
                        else if (fast_ready && valid && (!disk_timing || disk_tick)) begin
                            raw_data <= fast_data;
                            ack <= 1;
                            if (vda && vpa) last_fetch <= {8'd0, address};
                            state <= DISPATCH;
                        end
                    end else if (valid && cache_hit && (issue_rom || !fast_enabled)) begin
                        raw_data <= issue_rom ? rom_q[7:0] : line_q[7:0];
                        ack <= 1;
                        if (vda && vpa) last_fetch <= {8'd0, address};
                        state <= DISPATCH;
                    end else state <= ISSUE;
                end
                ISSUE: if (fall && valid) begin
                    if (!issue_cycle) begin
                        // Internal cycles consume one real tick but must
                        // never replay an address with I/O side effects.
                        bus_addr <= PARK;
                        cpu_write <= 0;
                        disk_hold <= 1;
                        disk_pending <= 1;
                        state <= DISPATCH;
                    end else if (mapped_io && issue_addr[15:0] == 16'hC037) begin
                        if (!issue_rw) driver_bank <= issue_data;
                        raw_data <= driver_bank;
                        ack <= 1;
                        state <= DISPATCH;
                    end else if (host_code && (!issue_rw || replaced[issue_addr[4:0]])) begin
                        if (!issue_rw) begin
                            guest_aux[issue_addr[4:0]] <= issue_data;
                            replaced[issue_addr[4:0]] <= 1;
                        end
                        raw_data <= replaced[issue_addr[4:0]] ? guest_aux[issue_addr[4:0]] : 8'd0;
                        ack <= 1;
                        state <= DISPATCH;
                    end else if (target_bank != bank) begin
                        if (bank == 8'hE0 || low_bank_switch) begin
                            bus_addr <= 16'hC037;
                            cpu_wdata <= target_bank;
                            cpu_write <= 1;
                            state <= SELECT_BANK;
                        end else state <= YIELD_BUS;
                    end else if (a14_write) begin
                        bus_addr <= issue_addr[15:0] & 16'hBFFF;
                        cpu_wdata <= physical_wdata;
                        cpu_write <= 1;
                        a14_timer <= 0;
                        state <= A14_WRITE;
                    end else if ((disk_timing && !(scc_access && issue_rw)) || disk_begin) begin
                        bus_addr <= issue_addr[15:0];
                        cpu_write <= !issue_rw;
                        cpu_wdata <= physical_wdata;
                        disk_hold <= 1;
                        disk_pending <= 1;
                        state <= DISPATCH;
                    end else begin
                        bus_addr <= issue_addr[15:0];
                        sampled_ok <= 0;
                        read_fault_q <= 4'b1000; // Missing data tick.
                        if (issue_rw) state <= ACCESS_READ;
                        else begin
                            cpu_wdata <= physical_wdata;
                            cpu_write <= 1;
                            state <= ACCESS_WRITE;
                        end
                    end
                end
                SELECT_BANK: if (fall) begin
                    bank <= cpu_wdata;
                    bus_addr <= PARK;
                    cpu_write <= 0;
                    state <= DISPATCH;
                end
                ACCESS_READ, COMPLETE_READ: begin
                    if (state == ACCESS_READ && data_tick) begin
                        sampled_slot_data <= slot_data;
                        sampled_bus_data <= bus_in.data;
                        sampled_slot_reply <= slot_reply && !bus_in.m2sel;
                        sampled_ok <= live_ok && valid;
                        read_fault_q <= {1'b0, !valid, bus_in.addr != bus_addr, !bus_in.rw};
                    end
                    if (state == ACCESS_READ && fall) begin
                        bus_addr <= PARK;
                        // A tick on PHI0 fall captures the final byte on this
                        // edge. Retire it one fabric clock after parking.
                        if (data_tick) state <= COMPLETE_READ;
                    end
                    if (read_due) begin
                        if (accept_read) begin
                            raw_data <= guest_read(read_byte);
                            ack <= 1;
                            transfers <= transfers + 1'b1;
                            if (vda && vpa) last_fetch <= {8'd0, address};
                            state <= DISPATCH;
                        end else begin
                            if (!sampled_ok || !valid) begin
                                error <= 3;
                                trace_fault <= {1'b1, 1'b0, issue_rw, !valid, read_fault_q, issue_addr};
                            end
                            state <= STOP_BUS;
                        end
                    end
                end
                ACCESS_WRITE: if (fall) begin
                    bus_addr <= PARK;
                    cpu_write <= 0;
                    ack <= 1;
                    transfers <= transfers + 1'b1;
                    state <= DISPATCH;
                end
                A14_WRITE: begin
                    if (fall) begin
                        bus_addr <= PARK;
                        cpu_write <= 0;
                        ack <= 1;
                        transfers <= transfers + 1'b1;
                        state <= DISPATCH;
                    end else if (bus_in.phi0) begin
                        if (!(&a14_timer)) a14_timer <= a14_timer + 1'b1;
                        if (a14_timer == A14_DELAY) bus_addr[14] <= 1;
                    end
                end
                YIELD_BUS: if (fall) begin
                    drive <= 0;
                    request <= 0;
                    first_poll <= 0;
                    wait_count <= 0;
                    state <= FIND_HOST;
                end
                STOP_BUS: if (!drive || fall) begin
                    finished <= 1;
                    state <= IDLE;
                    busy <= 0;
                    run <= 0;
                    drive <= 0;
                    request <= 0;
                    cpu_write <= 0;
                end
                default: state <= STOP_BUS;
            endcase
            // Finish an active write before honoring a UART stop. Physical
            // revocation is immediate; never retry a possibly completed store.
            if (stopping && busy && state != STOP_BUS && (!drive || fall)) begin
                disk_pending <= 0;
                disk_hold <= 0;
                cpu_write <= 0;
                bus_addr <= PARK;
                ack <= 0;
                state <= STOP_BUS;
            end
            if (busy && (!allowed || !bus_in.res || (request && bus_in.b1_dma_abort))) begin
                disk_pending <= 0;
                disk_hold <= 0;
                error <= 4;
                finished <= 1;
                state <= IDLE;
                busy <= 0;
                run <= 0;
                drive <= 0;
                request <= 0;
                cpu_write <= 0;
                ack <= 0;
            end
        end
    end
endmodule
