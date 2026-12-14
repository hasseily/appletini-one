`timescale 1ns / 1ps
// B1 GS accelerator. The motherboard decodes every cache miss and store.
// The native CPU resets $C037 through bank E0 when we need a new bank.
module apple_gs_boot_master (
    input logic clk, rstn, start, stop, allowed,
    input globals::AppleBus_read bus_in,
    input logic data_tick, slot_reply,
    input logic [7:0] slot_data,
    input logic disk_tick, external_disk,
    input logic [7:0] disk_data,
    output logic disk_timing,
    output globals::AppleBus_write bus_out,
    output logic write_cycle,
    output logic [7:0] write_data,
    input logic sp_request, sp_copy, sp_finished, sp_write,
    input logic [15:0] sp_addr,
    input logic [7:0] sp_wdata,
    output logic sp_zero, sp_grant,
    input logic valid, active, rw, vpa, vda, vector_n,
    input logic [23:0] address,
    input logic [7:0] wdata,
    output logic run, ack, busy, finished,
    output logic [7:0] rdata,
    output logic [31:0] status, last_fetch, transfers
);
    typedef enum logic [3:0] {IDLE, FIND_HOST, GET_GRANT, PARK_IN, DISPATCH,
        SELECT_BANK, ACCESS_READ, ACCESS_WRITE, YIELD_BUS, STOP_BUS,
        SOUND_PAYLOAD, SOUND_ARM, SOUND_COMMAND, CACHE_LOOKUP, ISSUE, COMPLETE_READ} state_t;
    state_t state;
    localparam logic [15:0] PARK = 16'hBFD2;
    // Immediate operands in the GSBOOT helper in fast auxiliary RAM.
    localparam logic [15:0] SOUND_CMD = 16'hBFEC, SOUND_DATA = 16'hBFF3;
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
    logic sound_pending, sound_seen;
    logic disk_motor, disk_write, select_35;
    logic disk_pending, disk_hold;
    logic [7:0] guest_aux [0:31];
    logic [31:0] replaced;
    wire fall = phi_q && !bus_in.phi0;
    wire rise = !phi_q && bus_in.phi0;
    wire low_bank = address[23:17] == 0;
    wire io_bank = (low_bank && !flat_low) || address[23:17] == 7'h70;
    wire mapped_io = io_bank && address[15:8] == 8'hC0;
    wire bus_cycle = active && (vpa || vda);
    // The internal IWM and an external slot 6 controller use the same
    // switches. DISKREG.6 selects 3.5-inch drives on the IWM only.
    wire disk_switch = mapped_io && address[7:4] == 4'hE &&
                       (external_disk || !select_35);
    wire disk_begin = disk_switch && (address[3:0] == 4'h9 || address[3:0] == 4'hF);
    assign disk_timing = disk_motor || disk_write;
    wire sound_write = mapped_io && address[7:2] == 6'h0F && !rw;
    wire sound_operand = address[15:0] == SOUND_CMD || address[15:0] == SOUND_DATA;
    // The four mapped banks decode the same motherboard registers.
    // Keep the current DMA bank for a real $C000-$C06F cycle when both
    // addresses select I/O. Never alias flat RAM, slot space, the native
    // Sound GLU helper, or vector pulls. $C037 stays private in ISSUE.
    wire bank_has_io = bank[7:1] == 7'h70 || (bank[7:1] == 0 && !flat_low);
    wire same_io = mapped_io && address[7:4] < 7 && bank_has_io && vector_n;
    // The slot cannot drive the 65816 VP pin. Read the actual ROM bank
    // on vector pulls when the GS overlays the language-card window.
    wire [7:0] target_bank = sound_write ? 8'h01 : same_io ? bank :
                             (!vector_n && !flat_low && address[23:16] == 0) ?
                             8'hFF : address[23:16];
    wire host_code = low_bank && address[15:5] == 11'h5FF &&
                     (address[16] || (rw ? ramrd : ramwrt));
    // Both ROM 01 and ROM 3 have physical ROM at FE/FF and onboard fast
    // RAM at 00/01. In the expansion RAM range, cache program fetches only.
    // Data reads, including ROM memory sizing on an empty socket, go to the GS.
    wire fixed_rom = address[23:17] == 7'h7F;
    wire base_ram = low_bank && address[15:9] != 0 && address[15:8] < 8'hC0 &&
                    address[15:5] != 11'h5FF;
    wire expansion_code = !address[23] && !low_bank && vpa;
    wire cache_read = rw && vector_n && (fixed_rom || base_ram || expansion_code);
    wire map_access = io_bank && address[15:12] == 4'hC;
    // The top seven bits of a fixed ROM address are all ones. Store the
    // remaining six tag bits and a valid bit with each of 2048 bytes.
    // Only reset and a fresh takeover clear ROM. RAM generation wrap and
    // RAM fills at the same offset must leave the fixed ROM alone.
    (* ram_style = "block" *) logic [14:0] rom_lines [0:2047];
    logic [14:0] rom_q;
    logic rom_wiping, rom_ready;
    logic [10:0] rom_index;
    wire rom_hit = !rom_wiping && rom_ready && rom_q[14] &&
                   rom_q[13:8] == address[16:11];
    // Stores, map accesses and handback invalidate RAM aliases.
    // Generation zero marks an empty RAM line.
    (* ram_style = "block" *) logic [29:0] lines [0:1023];
    logic [29:0] line_q;
    logic [7:0] generation;
    logic wiping, line_ready;
    logic [9:0] wipe_index;
    wire ram_hit = !wiping && line_ready && line_q[29:16] == address[23:10] &&
                   line_q[15:8] == generation;
    wire cache_hit = fixed_rom ? rom_hit : ram_hit;
    wire live_ok = bus_in.addr == bus_addr && bus_in.rw;
    wire [7:0] read_byte = sampled_slot_reply ? sampled_slot_data : sampled_bus_data;
    wire read_due = state == COMPLETE_READ || (state == ACCESS_READ && fall && !data_tick);
    wire can_retire = !stop && !stopping && rstn && allowed && bus_in.res && !bus_in.b1_dma_abort;
    wire accept_read = read_due && sampled_ok && valid && can_retire;
    wire cache_fill = accept_read && cache_read;
    wire [10:0] rom_waddr = rom_wiping ? rom_index : address[10:0];
    wire [14:0] rom_wdata = rom_wiping ? 15'd0 : {1'b1, address[16:11], read_byte};
    wire [9:0] cache_waddr = wiping ? wipe_index : address[9:0];
    wire [29:0] cache_wdata = wiping ? 30'd0 :
                              {address[23:10], generation, read_byte};
    assign busy = state != IDLE;
    // Only a fresh guest bank write qualifies the ROM's block request.
    // Physical $C037 writes from the native helper are bank switches only.
    always_ff @(posedge clk) begin
        if (!rstn || !run || sp_finished) sp_zero <= 0;
        else if (state == ISSUE && fall && valid && mapped_io &&
                 address[15:0] == 16'hC037 && !rw) sp_zero <= wdata == 0;
    end
    // Reserve room for the whole 64-byte burst before our 128-cycle
    // handback. Leave the B1 grant and all pad enables under this master.
    assign sp_grant = state == DISPATCH && !disk_hold && sp_request &&
                      (sp_copy ? !(stopping && fall) :
                       !stopping && !stop && !ramrd && !ramwrt && bank == 0 && grant_cycles[7:6] == 0);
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
        rom_q <= rom_lines[address[10:0]];
        rom_ready <= !rom_wiping;
        if (rom_wiping || (cache_fill && fixed_rom))
            rom_lines[rom_waddr] <= rom_wdata;
        line_q <= lines[address[9:0]];
        line_ready <= !wiping;
        if (wiping || (cache_fill && !fixed_rom))
            lines[cache_waddr] <= cache_wdata;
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
    always_ff @(posedge clk) begin
        if (!rstn || (state == IDLE && start)) begin
            wiping <= 1;
            wipe_index <= 0;
            generation <= 1;
        end else if (wiping) begin
            wipe_index <= wipe_index + 1'b1;
            if (&wipe_index) wiping <= 0;
        end else if (fall && ((sp_grant && !sp_copy) || state == YIELD_BUS ||
                     (state == ISSUE && valid && bus_cycle && (!rw || map_access)))) begin
            if (&generation) begin
                wiping <= 1;
                wipe_index <= 0;
                generation <= 1;
            end else generation <= generation + 1'b1;
        end
    end
    assign status = {8'h19, bank, driver_bank, error, state, run};
    // The first motor-on or Q7-high cycle itself uses the early reply.
    // This puts the following opcode on the very next PHI0, even if it
    // would normally execute entirely inside the CPU island.
    wire disk_issue = state == ISSUE && fall && valid && bus_cycle &&
                      target_bank == bank && disk_switch;
    wire io_store = mapped_io && (state == ACCESS_WRITE && fall ||
                    (disk_pending && disk_tick && cpu_write));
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
            case (address[3:0])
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
            run <= 0;
            drive <= 0;
            request <= 0;
            cpu_write <= 0;
            stopping <= 0;
            error <= 0;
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
                        state <= STOP_BUS;
                    end else if (can_retire) begin
                        rdata <= slot_reply && !bus_in.m2sel ? slot_data : disk_data;
                        ack <= 1;
                        if (bus_cycle) transfers <= transfers + 1'b1;
                        if (vda && vpa) last_fetch <= {8'd0, address};
                    end
                end
            end else case (state)
                IDLE: if (start && allowed && bus_in.res) begin
                    run <= 0;
                    bus_addr <= PARK;
                    first_poll <= 0;
                    flat_low <= 0;
                    ramrd <= 0;
                    ramwrt <= 0;
                    replaced <= 0;
                    sound_pending <= 0;
                    sound_seen <= 0;
                    driver_bank <= 0;
                    error <= 0;
                    last_fetch <= 0;
                    transfers <= 0;
                    stopping <= 0;
                    wait_count <= 0;
                    state <= FIND_HOST;
                end
                FIND_HOST: begin
                    if (bus_in.serve_en && !bus_in.m2sel) begin
                        first_poll <= bus_in.rw && bus_in.addr == 16'hBFD4;
                        if (first_poll && bus_in.rw && bus_in.addr == 16'hBFD5 &&
                            (!sound_pending || sound_seen)) begin
                            bank <= 8'hE0;
                            request <= 1;
                            state <= GET_GRANT;
                        end
                    end
                    // The guest FIFO holds this store until handback. Observe
                    // the native data phase before accepting the next poll.
                    if (sound_pending && bus_in.data_en && !bus_in.m2sel &&
                        !bus_in.rw && bus_in.addr[15:2] == 14'h300F) begin
                        if (sound_seen || bus_in.addr[1:0] != address[1:0] ||
                            bus_in.data != wdata) begin
                            error <= 5;
                            state <= STOP_BUS;
                        end else sound_seen <= 1;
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
                        if (sound_pending) begin
                            ack <= 1;
                            transfers <= transfers + 1'b1;
                            sound_pending <= 0;
                            sound_seen <= 0;
                        end
                        state <= DISPATCH;
                    end
                end
                DISPATCH: if (sp_request && !disk_hold) begin
                    // Freeze the guest FIFO while the shared block engine
                    // uses the parked bus. Select bank 00 after each yield.
                    if (!sp_copy) begin
                        if (grant_cycles[7:6] != 0 || (bank != 0 && bank != 8'hE0))
                            state <= YIELD_BUS;
                        else if (bank == 8'hE0 && fall) begin
                            bus_addr <= 16'hC037;
                            cpu_wdata <= 0;
                            cpu_write <= 1;
                            state <= SELECT_BANK;
                        end
                    end
                end else if (grant_cycles[7] && !disk_write) begin
                    state <= YIELD_BUS;
                end else if (valid && !ack && !sp_request) begin
                    if (disk_timing) state <= ISSUE;
                    else if (!bus_cycle) begin
                        ack <= 1;
                        rdata <= 0;
                    end else state <= cache_read ? CACHE_LOOKUP : ISSUE;
                end
                CACHE_LOOKUP: begin
                    if (valid && cache_hit) begin
                        rdata <= fixed_rom ? rom_q[7:0] : line_q[7:0];
                        ack <= 1;
                        if (vda && vpa) last_fetch <= {8'd0, address};
                        state <= DISPATCH;
                    end else state <= ISSUE;
                end
                ISSUE: if (fall && valid) begin
                    if (!bus_cycle) begin
                        // Internal cycles consume one real tick but must
                        // never replay an address with I/O side effects.
                        bus_addr <= PARK;
                        cpu_write <= 0;
                        disk_hold <= 1;
                        disk_pending <= 1;
                        state <= DISPATCH;
                    end else if (mapped_io && address[15:0] == 16'hC037) begin
                        if (!rw) driver_bank <= wdata;
                        rdata <= driver_bank;
                        ack <= 1;
                        state <= DISPATCH;
                    end else if (host_code && (!rw || replaced[address[4:0]] || sound_operand)) begin
                        if (!rw) begin
                            guest_aux[address[4:0]] <= wdata;
                            replaced[address[4:0]] <= 1;
                        end
                        rdata <= replaced[address[4:0]] ? guest_aux[address[4:0]] : 8'd0;
                        ack <= 1;
                        state <= DISPATCH;
                    end else if (target_bank != bank) begin
                        if (bank == 8'hE0) begin
                            bus_addr <= 16'hC037;
                            cpu_wdata <= target_bank;
                            cpu_write <= 1;
                            state <= SELECT_BANK;
                        end else state <= YIELD_BUS;
                    end else if (sound_write) begin
                        bus_addr <= SOUND_DATA;
                        cpu_wdata <= wdata;
                        cpu_write <= 1;
                        state <= SOUND_PAYLOAD;
                    end else if (disk_timing || disk_begin) begin
                        bus_addr <= address[15:0];
                        cpu_write <= !rw;
                        cpu_wdata <= wdata;
                        disk_hold <= 1;
                        disk_pending <= 1;
                        state <= DISPATCH;
                    end else begin
                        bus_addr <= address[15:0];
                        sampled_ok <= 0;
                        if (rw) state <= ACCESS_READ;
                        else begin
                            cpu_wdata <= wdata;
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
                SOUND_PAYLOAD: if (fall) begin
                    bus_addr <= PARK;
                    cpu_write <= 0;
                    state <= SOUND_ARM;
                end
                SOUND_ARM: if (fall) begin
                    bus_addr <= SOUND_CMD;
                    cpu_wdata <= 8'd1 + {6'd0, address[1:0]};
                    cpu_write <= 1;
                    state <= SOUND_COMMAND;
                end
                SOUND_COMMAND: if (fall) begin
                    bus_addr <= PARK;
                    cpu_write <= 0;
                    sound_pending <= 1;
                    state <= YIELD_BUS;
                end
                ACCESS_READ, COMPLETE_READ: begin
                    if (state == ACCESS_READ && data_tick) begin
                        sampled_slot_data <= slot_data;
                        sampled_bus_data <= bus_in.data;
                        sampled_slot_reply <= slot_reply && !bus_in.m2sel;
                        sampled_ok <= live_ok && valid;
                    end
                    if (state == ACCESS_READ && fall) begin
                        bus_addr <= PARK;
                        // A tick on PHI0 fall captures the final byte on this
                        // edge. Retire it one fabric clock after parking.
                        if (data_tick) state <= COMPLETE_READ;
                    end
                    if (read_due) begin
                        if (accept_read) begin
                            rdata <= read_byte;
                            ack <= 1;
                            transfers <= transfers + 1'b1;
                            if (vda && vpa) last_fetch <= {8'd0, address};
                            state <= DISPATCH;
                        end else begin
                            if (!sampled_ok || !valid) error <= 3;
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
                run <= 0;
                drive <= 0;
                request <= 0;
                cpu_write <= 0;
                ack <= 0;
            end
        end
    end
endmodule
