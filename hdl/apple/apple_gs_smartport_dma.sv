`timescale 1ns / 1ps

// The slot ROM selects the DMA bank and polls $CFF5 with interrupts masked.
// Release the bus every 64 bytes and before crossing a physical bank.
// In the accelerated guest, keep transfers to private RAM off the bus.
module apple_gs_smartport_dma (
    input  logic                   clk,
    input  logic                   rstn,
    input  logic                   allowed,
    input  globals::AppleBus_read  bus_in,
    input  logic                   data_tick,
    // vTW already owns B1. Borrow one parked interval,
    // without requesting a second grant or driving a second bus.
    input  logic                   guest,
    input  logic                   guest_bank_valid,
    input  logic [7:0]             guest_bank,
    input  logic                   guest_grant,
    input  globals::gs_ram_map_t   guest_map,
    input  logic                   guest_poll = 1'b0,
    input  logic                   guest_extended = 1'b0,
    output logic                   local_active,
    output logic                   local_valid,
    output logic [23:0]            local_addr,
    output logic                   local_last,
    input  logic                   local_ready = 1'b0,
    input  logic [7:0]             local_byte = 8'd0,
    input  logic                   guest_private_video = 1'b0,
    input  logic                   guest_forward_scb = 1'b0,
    input  logic [7:0]             guest_byte = 8'd0,
    output logic                   guest_request,
    output logic                   guest_copy,
    input  logic                   start,
    input  logic                   poll,
    input  logic                   to_ram,
    input  logic [23:0]            base,
    input  logic [7:0]             payload,
    output logic                   busy,
    output logic                   next_bank,
    output logic                   finished,
    output logic                   success,
    output logic                   step,
    output logic [7:0]             ram_byte,
    output globals::AppleBus_write bus_out,
    output logic                   write_cycle,
    output logic [7:0]             write_data
);
    typedef enum logic [3:0] {IDLE, REQUEST, PARK_IN, COPY, PARK_OUT,
        CHANGE_BANK, LOCAL_COPY, LOCAL_STEP, LOCAL_FETCH, DONE} state_t;
    state_t state_q;
    logic phi_q, request_q, drive_q, to_ram_q, sampled_q, last_q, complete_q;
    logic [23:0] cursor_q;
    logic [8:0] index_q;
    logic [7:0] sample_q;
    logic [11:0] timeout_q;
    logic bank_valid_q, guest_q, private_q;
    logic [7:0] native_bank_q, expected_bank_q;
    wire [7:0] selected_bank = guest ? guest_bank : native_bank_q;
    wire bank_valid = guest ? guest_bank_valid : bank_valid_q;
    wire bank_ok = bank_valid && selected_bank == expected_bank_q;
    wire expansion = base[23:16] >= 2;
    wire [7:0] limit_bank = guest && !guest_extended ? 8'h80 : 8'hE0;
    // The ROM sets up an unambiguous linear buffer. Reject a stale
    // command if a split read/write bank or 80STORE override intervened.
    wire low_mapped = guest && guest_map.enabled;
    wire split = guest_map.ramrd || guest_map.ramwrt ||
                 (guest_map.store80 && guest_map.page2);
    // Each independently inhibited display region spans at least 1 KiB.
    // A 512-byte block can touch at most two. The 200 scan controls
    // are narrower, so test their full interval against the buffer.
    wire [15:0] last_addr = base[15:0] + 16'd511;
    wire display = globals::gs_display_write(guest_map, base[15:0], base[16]) ||
                   globals::gs_display_write(guest_map, last_addr, base[16]);
    wire scan = base[16] && !guest_map.inhibit[3] &&
                base[15:0] <= 16'h9DC7 && last_addr >= 16'h9D00;
    wire needs_bus = to_ram && (guest_private_video ? scan : display);
    wire use_private = guest && (expansion || (guest_map.enabled && !needs_bus));
    // Only linear installed RAM may cross a bank. Exclude the slow banks,
    // mapped I/O and the guest helper in auxiliary RAM.
    // The 32-byte handoff loop at $01:BFE0 must survive every vTW burst.
    // $01:BDE0 is the last start that keeps all 512 bytes below it.
    wire [15:0] low_last_start = guest && base[16] ? 16'hBDE0 : 16'hBE00;
    wire safe_range = expansion ?
        (base[23:16] < limit_bank &&
         (base[23:16] != limit_bank - 1'b1 || base[15:0] <= 16'hFE00)) :
        (base[15:0] >= 16'h0200 && base[15:0] <= low_last_start && !(low_mapped && split));
    wire fall = phi_q && !bus_in.phi0;
    wire rise = !phi_q && bus_in.phi0;
    wire sample_ok = bus_in.m2sel && bus_in.addr == cursor_q[15:0] &&
                     bus_in.rw == !write_cycle;
    wire valid_byte = data_tick ? sample_ok : sampled_q;
    wire guest_store = to_ram_q && (!guest_private_video || guest_forward_scb);

    // Require a fresh bank selection for each command. A later bank
    // change during handback cancels the rest of the block.
    always_ff @(posedge clk) begin
        if (!rstn || guest || !allowed || !bus_in.res || finished)
            bank_valid_q <= 0;
        else if (bus_in.data_en && !bus_in.m2sel && !bus_in.rw &&
                 bus_in.addr == 16'hC037) begin
            bank_valid_q <= 1;
            native_bank_q <= bus_in.data;
        end
    end

    // Busy selects the physical bus owner. Take it from the start edge
    // through DONE so the pad paths need no multi-bit state decode.
    always_ff @(posedge clk) begin
        if (!rstn || !bus_in.res || finished)
            busy <= 1'b0;
        else if (start)
            busy <= 1'b1;
    end
`ifndef SYNTHESIS
    always @(negedge clk) begin
        if (rstn && bus_in.res && busy !== (state_q != IDLE))
            $fatal(1, "IIgs SmartPort ownership changed relative to the DMA state");
    end
`endif
    assign finished = state_q == DONE;
    assign next_bank = state_q == CHANGE_BANK;
    assign local_active = state_q == LOCAL_COPY || state_q == LOCAL_STEP || state_q == LOCAL_FETCH;
    assign local_valid = state_q == LOCAL_COPY;
    assign local_addr = cursor_q;
    assign local_last = &index_q;
    // Sample permission through the final park. Keep the live host and
    // slot decodes out of the FIFO commit path on the following clock.
    assign success = finished && complete_q;
    always_comb begin
        bus_out = '0;
        bus_out.assert_dma = request_q;
        bus_out.wr_addr_rw_en = drive_q;
        bus_out.wr_addr = state_q == COPY ? cursor_q[15:0] : 16'hFFFF;
        bus_out.wr_rw = !write_cycle;
    end

    always_ff @(posedge clk) begin
        phi_q <= bus_in.phi0;
        step <= 0;
        // The FIFO advances after the falling edge. Its BRAM has ample
        // time in PHI0 low to present the next byte before write enable.
        write_data <= payload;
        if (!rstn || !bus_in.res) begin
            state_q <= IDLE;
            guest_request <= 0;
            guest_copy <= 0;
            request_q <= 0;
            drive_q <= 0;
            write_cycle <= 0;
        end else begin
            case (state_q)
                IDLE: if (start) begin
                    guest_q <= guest;
                    private_q <= use_private;
                    expected_bank_q <= base[23:16];
                    cursor_q <= base;
                    index_q <= 0;
                    to_ram_q <= to_ram;
                    timeout_q <= '1;
                    complete_q <= 0;
                    if (allowed && bank_valid && selected_bank == base[23:16] && safe_range)
                        state_q <= REQUEST;
                    else
                        state_q <= DONE;
                end
                REQUEST: begin
                    // Guest opcode fetches and a native bank handback can
                    // span more than the native 4096 fabric clocks. Allow
                    // two 128-PHI0 grant intervals for the guest poll.
                    if (!guest_q || fall) timeout_q <= timeout_q - 1'b1;
                    if (guest_request && guest_grant && fall) begin
                        guest_copy <= 1;
                        // The local copy still takes place at data_tick.
                        // Only scan controls need a physical store in private mode.
                        write_cycle <= guest_store;
                        sampled_q <= 0;
                        state_q <= COPY;
                    end else if (request_q && !bus_in.b1_dma_wait) begin
                        drive_q <= 1;
                        sampled_q <= 0;
                        state_q <= PARK_IN;
                    end else if ((guest_q ? timeout_q[7:0] == 0 : timeout_q == 0) ||
                                 (request_q && rise)) begin
                        request_q <= 0;
                        guest_request <= 0;
                        state_q <= DONE;
                    end else if ((guest_q && guest_poll) ||
                                 (poll && !bus_in.m2sel && bus_in.rw &&
                                  bus_in.addr == 16'hCFF5)) begin
                        if (private_q) begin
                            state_q <= LOCAL_COPY;
                            timeout_q <= '1;
                        end else if (guest_q) guest_request <= 1;
                        else request_q <= 1;
                    end
                end
                // A local copy never asserts /DMA or advances the physical
                // bus. Allow time for the FIFO pointer and synchronous BRAM
                // to present the next byte after each acknowledged step.
                LOCAL_COPY: begin
                    if (local_ready) begin
                        step <= 1;
                        ram_byte <= local_byte;
                        cursor_q <= cursor_q + 1'b1;
                        index_q <= index_q + 1'b1;
                        complete_q <= &index_q;
                        state_q <= LOCAL_STEP;
                        timeout_q <= '1;
                    end else if (timeout_q == 0) state_q <= DONE;
                    else if (fall) timeout_q <= timeout_q - 1'b1;
                end
                LOCAL_STEP: state_q <= LOCAL_FETCH;
                LOCAL_FETCH: state_q <= complete_q ? DONE : LOCAL_COPY;
                PARK_IN: begin
                    if (data_tick) sampled_q <= 1;
                    if (fall) begin
                        if (sampled_q || data_tick) begin
                            write_cycle <= to_ram_q;
                            sampled_q <= 0;
                            state_q <= COPY;
                        end else begin
                            request_q <= 0;
                            drive_q <= 0;
                            state_q <= DONE;
                        end
                    end
                end
                COPY: begin
                    if (data_tick) begin
                        sampled_q <= sample_ok;
                        sample_q <= bus_in.data;
                    end
                    if (fall) begin
                        sampled_q <= 0;
                        step <= valid_byte;
                        ram_byte <= guest_q ? guest_byte :
                                    data_tick ? bus_in.data : sample_q;
                        cursor_q <= cursor_q + 1'b1;
                        index_q <= index_q + 1'b1;
                        if (!valid_byte || &index_q[5:0] || &cursor_q[15:0]) begin
                            write_cycle <= 0;
                            guest_copy <= 0;
                            guest_request <= 0;
                            last_q <= !valid_byte || &index_q;
                            complete_q <= valid_byte && &index_q;
                            state_q <= PARK_OUT;
                        end else if (guest_q) begin
                            write_cycle <= guest_store;
                        end
                    end
                end
                PARK_OUT: begin
                    if (data_tick) sampled_q <= 1;
                    if (fall) begin
                        request_q <= 0;
                        drive_q <= 0;
                        timeout_q <= '1;
                        complete_q <= complete_q && (sampled_q || data_tick);
                        if (last_q || !(sampled_q || data_tick)) state_q <= DONE;
                        else if (cursor_q[23:16] != expected_bank_q) state_q <= CHANGE_BANK;
                        else state_q <= REQUEST;
                    end
                end
                CHANGE_BANK: begin
                    // Parked, with no outstanding grant. Let the CPU change
                    // $C037, then require another poll in the new bank.
                    if (bank_valid && selected_bank == cursor_q[23:16]) begin
                        expected_bank_q <= selected_bank;
                        timeout_q <= '1;
                        state_q <= REQUEST;
                    end else if (!bank_ok || timeout_q[7:0] == 0) state_q <= DONE;
                    else if (fall) timeout_q <= timeout_q - 1'b1;
                end
                default: state_q <= IDLE;
            endcase
            if (busy && !finished && (!allowed || (!bank_ok && !next_bank) || guest_q != guest ||
                (guest_q && bus_in.b1_dma_abort) || (guest_copy && (!guest_grant || bus_in.b1_dma_wait)) ||
                (request_q && bus_in.b1_dma_abort) || (drive_q && bus_in.b1_dma_wait))) begin
                request_q <= 0;
                drive_q <= 0;
                write_cycle <= 0;
                guest_request <= 0;
                guest_copy <= 0;
                step <= 0;
                complete_q <= 0;
                state_q <= DONE;
            end
        end
    end
endmodule
