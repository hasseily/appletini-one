`timescale 1ns / 1ps
// B1 GS accelerator. Copy the installed ROM before releasing the CPU.
// The native CPU resets $C037 through bank E0 when we cannot select directly.
module apple_gs_boot_master #(
    // Fabric clocks from the PHI0 rise to the A14 rise of a device store.
    // Benches with a short PHI0 give a smaller value.
    parameter logic [5:0] A14_DELAY = 6'd9,
    parameter bit SHARED_GRAPHICS = 1'b0
) (
    input logic clk, rstn, start, stop, allowed,
    input logic [1:0] ram_mode = 2'd1,
    input logic private_video = 1'b0, bank_latch = 1'b1,
    input logic [7:1] initial_slots = 7'h40,
    input logic initial_intcxrom = 1'b1, initial_intc8rom = 1'b0,
    output logic video_local, video_valid,
    output logic [16:0] video_addr,
    output logic [7:0] video_data,
    output logic gs_gfx_we,
    output logic [15:0] gs_gfx_waddr, gs_gfx_raddr,
    output logic [8:0] gs_gfx_wdata,
    input logic [8:0] gs_gfx_rdata = '0,
    input logic video_ready = 1'b1, sp_to_ram = 1'b0,
    output logic fast_extended,
    output logic sh_en, sh_we, sh_word_we,
    output logic [16:0] sh_addr,
    output logic [7:0] sh_wdata,
    input logic [7:0] sh_rdata = 8'd0,
    output globals::gs_ram_map_t ram_map,
    input  logic gs_probe = 1'b0,
    input  logic [23:3] gs_probe_addr = '0,
    output logic gs_probe_hit, gs_probe_blocked,
    output logic [63:0] gs_probe_data,
    input logic iie_enable = 1'b0, iie_valid = 1'b0, iie_rw = 1'b1,
    input logic [23:0] iie_addr = '0,
    input logic [63:0] iie_wline = '0,
    output logic iie_issue, iie_accept, iie_done,
    output logic [63:0] iie_rline,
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
    // Shared with the //e accelerator, only after the physical slot claim.
    input logic sp_selected = 1'b0, sp_changing = 1'b0,
    input logic sp_ready = 1'b0, sp_reply = 1'b0,
    input logic [7:0] sp_rdata = 8'd0,
    output logic sp_valid, sp_rw,
    output logic [2:0] sp_target,
    output logic [10:0] sp_offset,
    output logic [7:0] sp_data,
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
        A14_WRITE, ROM_READ, ROM_WAIT, CACHE_LOOKUP = 4'd13, ISSUE, COMPLETE_READ} state_t;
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
    wire fast_range = !address[23] || (fast_extended && address[23:21] != 3'b111);
    logic slow_copy;
    wire slow_lookup = address[23:17] == 7'h70 &&
                       (video_local || (slow_copy && address[15:14] != 3));
    wire sp_draining;
    wire ram_valid, ram_rw;
    wire [23:0] ram_addr;
    wire [63:0] ram_wline;
    logic rom_loaded, rom3, rom_valid, rom_pending;
    logic [17:0] copy_addr;
    logic [14:0] rom_line;
    logic [63:0] rom_buffer;
    logic buffered;
    wire rom_io = rom_valid || rom_pending;

    // The top four PSRAM banks are outside both guest sizes. The same
    // line port serves RAM once the copy finishes. A ROM refill must not
    // replace the CPU's RAM reply or the fabric's partial SmartPort line.
    assign line_valid = (rom_valid && busy && !stopping) || ram_valid;
    assign line_rw = rom_io ? run : ram_rw;
    wire [5:0] line_prefix = slow_copy && !run ? 6'h38 : 6'h3F;
    assign line_addr = rom_io ? {line_prefix, rom_line, 3'b0} : ram_addr;
    assign line_wdata = run ? ram_wline : rom_buffer;

    // Only fast low RAM and fixed ROM can pass an older display store.
    // Freeze the map, physical bank and slot ownership until its PHI0
    // write completes. The CPU's PSRAM line port runs independently.
    wire cache_read, mapped_a14;
    wire mirror_pending, mirror_full;
    logic mirror_active, post_video, mirror_completed;
    wire mirror_busy = mirror_pending || mirror_active;
    wire mirror_allows_request = !mirror_busy ||
        (address[23:17] == 0 && address[15:12] < 12) ||
        (rw && address[23:18] == 6'h3F && (address[17] || rom3));
    wire capture = state == DISPATCH && valid && !ack && !disk_pending &&
                   !sp_request && !sp_local && !sp_draining && mirror_allows_request;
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
    apple_gs_fast_ram #(.SHARED_GRAPHICS(SHARED_GRAPHICS)) fast_ram_i (
        .clk, .rstn, .start(state == IDLE && start && allowed && bus_in.res),
        .bus_in, .private_video, .bank_latch, .slow_local(slow_copy),
        .video_local, .video_valid,
        .video_addr, .video_data, .video_ready,
        .gs_gfx_we, .gs_gfx_waddr, .gs_gfx_wdata, .gs_gfx_raddr, .gs_gfx_rdata,
        .busy, .run, .mode(ram_mode), .extended(fast_extended), .clearing,
        .capture, .lookup(state == CACHE_LOOKUP), .retire(ack && valid && bus_cycle),
        .io_cycle(issue_io), .address, .wdata, .rw, .vector_n, .ramrd, .ramwrt, .flat_low,
        .local_cycle(fast_cycle), .mirror, .all_banks, .ready(fast_ready), .rdata(fast_data),
        .sp_copy, .sp_write(sp_write || (video_local && sp_to_ram)), .data_tick,
        .sp_addr(sp_local_addr), .sp_wdata, .sp_forward_scb,
        .sp_local, .sp_local_valid(sp_local_valid && state == DISPATCH && !disk_hold && !mirror_busy),
        .sp_local_last, .sp_payload, .sp_to_ram,
        .sp_local_ready, .sp_local_byte, .sp_draining,
        .sh_en, .sh_we, .sh_word_we, .sh_addr, .sh_wdata, .sh_rdata,
        .ram_map, .initial_slots, .initial_intcxrom, .initial_intc8rom,
        .installed_rom3(rom3), .rom_read(cache_read), .rom_a14(mapped_a14),
        .gs_probe, .gs_probe_addr, .gs_probe_hit, .gs_probe_blocked, .gs_probe_data,
        .iie_enable, .iie_valid, .iie_rw, .iie_addr, .iie_wline,
        .iie_issue, .iie_accept, .iie_done, .iie_rline,
        .cpu_line, .cpu_wline, .cpu_ack,
        .line_valid(ram_valid), .line_rw(ram_rw), .line_addr(ram_addr), .line_wdata(ram_wline),
        .line_accept, .line_done, .line_rdata
    );
    always_ff @(posedge clk) begin
        if (capture) begin
            // The guest owns the shadow BRAM throughout native handbacks.
            // A split read/write map can only invalidate a bank-zero word.
            // Expansion addresses name physical PSRAM until SPEED.4
            // enables low-bank aliases, LC and I/O in every bank.
            ram_fill <= cache_read || (address[23:16] == 0 && address[15:12] < 12 &&
                         (rw || ramrd == ramwrt || address[15:9] == 0)) ||
                        (fast_range && address[23:17] != 0 && !all_banks);
            // A SmartPort transfer starts at a blocking CFF5 poll. Drop
            // the old view before the guest can use its next RAM byte.
            ram_flush <= bus_cycle &&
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
            issue_ram_marker <= address[23:17] == 7'h70 &&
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
    // The current physical DMA bank decodes the selector, regardless of
    // the destination. In flat low RAM or expansion RAM $C037 is data.
    wire bank_has_io = bank[7:1] == 7'h70 || (bank[7:1] == 0 && !flat_low);
    // Only alias motherboard I/O. Slot and vector accesses need their
    // target bank. Guest $C037 stays private in ISSUE.
    wire same_io = mapped_io && issue_addr[7:4] < 7 && bank_has_io && issue_vector_n;
    wire [7:0] target_bank = a14_write ? a14_bank : same_io ? bank :
                             ((mirror && issue_addr[23:17] != 7'h70) ||
                              (issue_mapped && !issue_low)) ?
                             {7'd0, issue_addr[16]} : issue_addr[23:16];

    // The cache and PSRAM use the same physical ROM address. Only the
    // aliases can change A14, and all fixed banks keep their own tags.
    logic issue_rom;
    logic [1:0] rom_bank;
    logic rom_a14;
    wire [17:0] rom_addr = {rom_bank, issue_addr[15], rom_a14, issue_addr[13:0]};
    // The byte cache sits in front of the last PSRAM line. Keep all
    // seven tag bits so FC/FD cannot alias FE/FF on ROM 03.
    (* ram_style = "block" *) logic [15:0] rom_lines [0:2047];
    logic [15:0] rom_q;
    logic rom_wiping, rom_ready;
    logic [10:0] rom_index;
    wire rom_hit = !rom_wiping && rom_ready && rom_q[15] &&
                   rom_q[14:8] == rom_addr[17:11];
    wire line_hit = buffered && rom_line == rom_addr[17:3];
    wire [7:0] rom_byte = rom_buffer[8*issue_addr[2:0] +: 8];
    wire live_ok = bus_in.addr == bus_addr && bus_in.rw;
    wire [7:0] read_byte = sampled_slot_reply ? sampled_slot_data : sampled_bus_data;
    wire read_due = state == COMPLETE_READ || (state == ACCESS_READ && fall && !data_tick);
    wire can_retire = !stop && !stopping && rstn && allowed && bus_in.res && !bus_in.b1_dma_abort;
    wire accept_read = read_due && sampled_ok && valid && can_retire;

    // Eight queued bytes plus the active cycle fit before the 128-cycle
    // handback. Reserve twelve cycles for lookup and a full-queue stall.
    // RAMWRT and 80STORE still select the real bank at the connector.
    // Keep the 200 VGC scan control bytes and paced writes synchronous.
    wire [23:0] mirror_head;
    wire enqueue_video = state == CACHE_LOOKUP && fast_cycle && fast_ready &&
                         mirror && post_video && !mirror_full && valid && can_retire;
    wire launch_video = mirror_pending && fall && drive && run &&
                        allowed && bus_in.res && !bus_in.b1_dma_abort;
    vtw_cycle_queue #(.WIDTH(24), .ADDR_BITS(3)) video_queue_i (
        .clk, .rstn(rstn && run), .push(enqueue_video), .pop(launch_video),
        .data({issue_addr[15:0], issue_data}), .head(mirror_head),
        .valid(mirror_pending), .full(mirror_full), .room_for_two()
    );
    always_ff @(posedge clk) begin
        if (capture)
            post_video <= !rw && !video_local && !disk_timing && !guest_slow &&
                          !disk_hold && grant_cycles < 116 && address[23:17] == 0 &&
                          bank == address[23:16] &&
                          !(address[15:8] == 8'h9D && address[7:0] < 8'hC8);
        if (!rstn || !run) mirror_active <= 0;
        else if (fall) mirror_active <= launch_video;
        mirror_completed <= mirror_active && fall;
    end

    // The first external C7 access establishes the real B1 expansion claim.
    // Keep CFFF, reads of the write-only DPOP port and unclaimed accesses
    // physical. Internal slots and flat RAM retain their normal decode.
    wire sp_window = address[15:8] == 8'hC7 || address[15:11] == 5'h19;
    wire sp_register = address[15:4] == 12'hCFF && address[3:0] <= 4'd5;
    wire sp_candidate = sp_selected && !disk_timing && sp_window && bus_cycle &&
                        ((map_bank && !flat_low) || address[23:17] == 7'h70) &&
                        ram_map.external_rom[7] && !ram_map.intcxrom &&
                        (!address[11] || !ram_map.intc8rom) &&
                        (rw ? address[15:0] != 16'hCFFF && address[15:0] != 16'hCFF2 :
                              sp_register);
    logic issue_sp, sp_sent;
    assign sp_offset = issue_addr[10:0];
    assign sp_rw = issue_rw;
    assign sp_data = issue_data;
    assign sp_valid = state == CACHE_LOOKUP && issue_sp && !sp_sent &&
                      valid && sp_selected && !sp_changing && can_retire;
    always_ff @(posedge clk) begin
        if (!rstn || !run || capture) sp_sent <= 0;
        else if (sp_valid && sp_ready) sp_sent <= 1;
        if (capture) begin
            issue_sp <= sp_candidate;
            case (address[15:0])
                16'hCFF0: sp_target <= 3'd2; // DATA
                16'hCFF1: sp_target <= 3'd3; // CTRL
                16'hCFF2: sp_target <= 3'd4; // DPOP
                default: sp_target <= address[11] ? 3'd1 : 3'd0;
            endcase
        end
    end
    always_ff @(posedge clk) begin
        if (capture) begin
            issue_rom <= cache_read;
            rom_bank <= address[23:18] == 6'h3F ? address[17:16] : 2'b11;
            rom_a14 <= mapped_a14;
        end
    end
    wire cache_fill = state == CACHE_LOOKUP && issue_rom && !rom_hit && line_hit &&
                      valid && can_retire && (!disk_timing || disk_tick);
    wire [10:0] rom_waddr = rom_wiping ? rom_index : issue_addr[10:0];
    wire [15:0] rom_wdata = rom_wiping ? 16'd0 : {1'b1, rom_addr[17:11], rom_byte};

    // Read FE and FF first. FF/FB59 is the same revision byte GSBOOT
    // uses. Only ROM 03 has the additional FC and FD banks. The cursor
    // wraps from FF to FC. Pack one little-endian PSRAM line at a time.
    // A failed bank select must not let a sweep enter slow RAM or I/O.
    // After the ROM, copy the two banks of ordinary slow RAM. Only
    // these reads select the Mega II. Never sweep video or a switch.
    wire [7:0] copy_bank = {slow_copy ? 6'h38 : 6'h3F, copy_addr[17:16]};
    wire copy_live = live_ok && (bus_in.m2sel != slow_copy);
    wire copy_ok = data_tick ? copy_live : sampled_ok;
    wire [7:0] copy_byte = data_tick ? bus_in.data : sampled_bus_data;
    wire copy_sample = state == ROM_READ && fall && copy_ok && can_retire;
    wire copy_last = rom_line[14:13] == (rom3 ? 2'b01 : 2'b11) && &rom_line[12:0];
    wire refill = state == CACHE_LOOKUP && issue_rom && !rom_hit && !line_hit &&
                  valid && can_retire;
    always_ff @(posedge clk) begin
        if (!rstn || !busy) begin
            copy_addr <= 18'h20000;
            slow_copy <= 0;
            rom_loaded <= 0;
            rom3 <= 0;
            rom_valid <= 0;
            rom_pending <= 0;
            buffered <= 0;
        end else begin
            if (copy_sample) begin
                rom_buffer <= {copy_byte, rom_buffer[63:8]};
                copy_addr <= copy_addr + 1'b1;
                if (slow_copy) begin
                    case (copy_addr[15:0])
                        16'h03FF: copy_addr <= {copy_addr[17:16], 16'h0C00};
                        16'h1FFF: copy_addr <= {copy_addr[17:16], 16'hA000};
                        16'hBFFF: copy_addr <= 18'h10000;
                        default: ;
                    endcase
                end else if (copy_addr == 18'h3FB59) rom3 <= copy_byte == 3;
                if (&copy_addr[2:0]) begin
                    rom_line <= copy_addr[17:3];
                    rom_valid <= 1;
                end
            end
            if (refill) begin
                rom_line <= rom_addr[17:3];
                rom_valid <= 1;
                buffered <= 0;
            end
            if (rom_valid && line_accept) begin
                rom_valid <= 0;
                rom_pending <= 1;
            end
            if (rom_pending && line_done) begin
                rom_pending <= 0;
                if (run) begin
                    rom_buffer <= line_rdata;
                    buffered <= 1;
                end else if (slow_copy) begin
                    if (rom_line == {2'b01, 13'h17FF}) rom_loaded <= 1;
                end else if (copy_last) begin
                    // Without the latch E1 would duplicate E0. Leave both
                    // banks physical for this takeover if we cannot seed both.
                    if (bank_latch) begin
                        slow_copy <= 1;
                        copy_addr <= 0;
                    end else rom_loaded <= 1;
                end
            end
        end
    end
`ifndef SYNTHESIS
    always @(negedge clk) begin
        if (rstn && busy !== (state != IDLE))
            $fatal(1, "Boot bus ownership changed relative to the state");
        if (rstn && run && mirror_busy &&
            (!(state == DISPATCH || state == CACHE_LOOKUP || state == ROM_WAIT) ||
             !drive || disk_hold || sp_copy || sp_grant))
            $fatal(1, "GS display writes overlapped an ordered transfer");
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
    assign sp_grant = state == DISPATCH && !disk_hold && !mirror_busy && sp_request &&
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
    always_ff @(posedge clk) begin
        // The empty FIFO head can change on the CPU clock. A 7-series
        // BRAM needs a stable address even for reads (UG473 Table 1-20).
        // Read only when accepting a settled request. Use its registered
        // address for a later fill. Neither change adds a lookup cycle.
        if (capture) begin
            rom_q <= rom_lines[address[10:0]];
        end
        rom_ready <= !rom_wiping;
        if (rom_wiping || cache_fill)
            rom_lines[rom_waddr] <= rom_wdata;
    end
    always_ff @(posedge clk) begin
        if (!rstn || (state == IDLE && start)) begin
            rom_wiping <= 1;
            rom_index <= 0;
        end else if (rom_wiping) begin
            rom_index <= rom_index + 1'b1;
            if (&rom_index) rom_wiping <= 0;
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

        // A background video write can finish on a local CPU ACK.
        // Count the write but keep its pins out of the CPU trace flag.
        trace_row_q <= {6'd0, bus_in.nmi, bus_in.irq, trace_c037_q,
                        trace_pins_q, (transfers[0] ^ trace_transfer_q) && !mirror_completed,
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
            // Reuse the registered pad drivers for back-to-back stores.
            // The last byte stays on the bus until the next PHI0 fall.
            if (fall && mirror_active) begin
                transfers <= transfers + 1'b1;
                cpu_write <= 0;
                bus_addr <= PARK;
            end
            if (launch_video) begin
                {bus_addr, cpu_wdata} <= mirror_head;
                cpu_write <= 1;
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
                        if (!clearing && !rom_io && first_poll && bus_in.rw && bus_in.addr == 16'hBFD5) begin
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
                        if (rom_loaded) begin
                            run <= 1;
                            state <= DISPATCH;
                        end else begin
                            // The native helper left E0 selected. This is
                            // the only connector store before guest start.
                            bus_addr <= 16'hC037;
                            cpu_wdata <= copy_bank;
                            cpu_write <= 1;
                            state <= SELECT_BANK;
                        end
                    end
                end
                DISPATCH: if (sp_request && !disk_hold && !mirror_busy) begin
                    // Freeze the guest FIFO while the shared block engine
                    // uses the parked bus. Reselect the guest bank after each yield.
                    if (!sp_copy) begin
                        if (grant_cycles[7:6] != 0 || (bank != driver_bank && !bank_has_io))
                            state <= YIELD_BUS;
                        else if (bank != driver_bank && fall) begin
                            bus_addr <= 16'hC037;
                            cpu_wdata <= driver_bank;
                            cpu_write <= 1;
                            state <= SELECT_BANK;
                        end
                    end
                end else if (grant_cycles[7] && !disk_write) begin
                    if (!mirror_busy) state <= YIELD_BUS;
                end else if (capture && !stopping && !stop) begin
                    if ((fast_range || slow_lookup || cache_read ||
                         (sp_window && address[23:17] == 7'h70 && !disk_timing)) && bus_cycle) state <= CACHE_LOOKUP;
                    else if (disk_timing) state <= ISSUE;
                    else if (!bus_cycle) begin
                        ack <= 1;
                        raw_data <= 0;
                    end else state <= ISSUE;
                end
                CACHE_LOOKUP: begin
                    if (issue_sp) begin
                        // A request can lose ownership before acceptance.
                        // After acceptance wait for the byte, never replay a store.
                        if (!sp_sent && !sp_selected) state <= ISSUE;
                        else if (sp_sent && sp_reply && can_retire && valid) begin
                            raw_data <= sp_rdata;
                            ack <= 1;
                            if (vda && vpa) last_fetch <= {8'd0, address};
                            state <= DISPATCH;
                        end
                    end else if (fast_cycle) begin
                        if (fast_ready && mirror) begin
                            if (enqueue_video) begin
                                ack <= 1;
                                state <= DISPATCH;
                            end else if (!post_video && !mirror_busy) state <= ISSUE;
                        end else if (fast_ready && valid && (!disk_timing || disk_tick)) begin
                            raw_data <= fast_data;
                            ack <= 1;
                            if (vda && vpa) last_fetch <= {8'd0, address};
                            state <= DISPATCH;
                        end
                    end else if (issue_rom) begin
                        if (refill) state <= ROM_WAIT;
                        else if (valid && can_retire && (!disk_timing || disk_tick)) begin
                            raw_data <= rom_hit ? rom_q[7:0] : rom_byte;
                            ack <= 1;
                            if (vda && vpa) last_fetch <= {8'd0, address};
                            state <= DISPATCH;
                        end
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
                    end else if (target_bank != bank) begin
                        if (bank_has_io) begin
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
                    bus_addr <= run ? PARK : copy_addr[15:0];
                    cpu_write <= 0;
                    sampled_ok <= 0;
                    state <= run ? DISPATCH : ROM_READ;
                end
                ROM_READ: begin
                    // A fast ROM read can have /M2SEL high. Sample the
                    // physical byte, including a tick on the falling edge.
                    if (data_tick) begin
                        sampled_ok <= copy_live;
                        sampled_bus_data <= bus_in.data;
                    end
                    if (fall) begin
                        sampled_ok <= 0;
                        if (!copy_ok) begin
                            bus_addr <= PARK;
                            error <= 3;
                            trace_fault <= {8'hA0, copy_bank, copy_addr[15:0]};
                            state <= STOP_BUS;
                        end else if (&copy_addr[2:0]) begin
                            bus_addr <= PARK;
                            state <= ROM_WAIT;
                        end else bus_addr <= copy_addr[15:0] + 1'b1;
                    end
                end
                ROM_WAIT: begin
                    if (run) begin
                        if (!rom_io) state <= CACHE_LOOKUP;
                    end else if (fall) begin
                        // Leave room for a complete line and handback.
                        // Never hold the bus waiting for stalled PSRAM.
                        if (grant_cycles >= 8'd118 || copy_addr[15:0] == 0)
                            state <= YIELD_BUS;
                        else if (!rom_io) begin
                            bus_addr <= copy_addr[15:0];
                            state <= ROM_READ;
                        end
                    end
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
            if (stopping && busy && state != STOP_BUS && !mirror_pending && (!drive || fall)) begin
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
