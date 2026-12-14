`timescale 1ns / 1ps
// Only these complete words can select a diagnostic. In particular a
// malformed diagnostic must never turn into a read of an I/O address.
module gs_probe_command (
    input  logic [31:0] word,
    output logic        valid,
    output logic [2:0]  mode
);
    always_comb begin
        valid = 1'b1;
        case (word)
            32'hED09_0340: mode = 3'd1; // dev16 scratch
            32'hD118_22F8: mode = 3'd2; // page-crossing block
            32'hD209_0340: mode = 3'd3; // DMA bank round trip
            32'hD318_22F8: mode = 3'd4; // park and return
            32'hD418_22F8: mode = 3'd5; // uncached vTW 65816
            32'hD518_22F8: mode = 3'd6; // banked RAM program
            default: begin
                mode = 3'd0;
                valid = word[31:22] == 10'b1000000000;
            end
        endcase
    end
endmodule

// B1 IIgs bench master. Check guards while the motherboard CPU is stopped.
// UART selects a diagnostic. In BANKCPU the core supplies bounded RAM requests.
// The slot presents 16 address bits. The IIgs supplies the bank from $C037.
module apple_gs_dma_probe #(
    parameter logic [15:0] PARK_ADDR = 16'hFFFF,
    parameter int GRANT_TIMEOUT_CYCLES = 8
) (
    input  logic clk, rstn, allowed,
    input  globals::AppleBus_read ab_read,
    input  logic data_tick,
    input  logic virtual_disk_spinning = 1'b0,
    output globals::AppleBus_write ab_write,
    input  logic        go,
    input  logic [2:0]  mode,
    input  logic [15:0] start_addr,
    input  logic [5:0]  count,
    output logic        scratch_cycle,
    output logic [7:0]  scratch_data,
    output logic        write_attempted,
    output logic [2:0]  active_mode,
    output logic [7:0]  cpu_reads,
    output logic        busy, done,
    output logic [2:0]  error,
    output logic [5:0]  done_count,
    input  logic [4:0]  read_index,
    output logic [9:0]  read_sample,

    // The existing accelerator island's FIFO head, in the fabric domain.
    output logic        cpu_run,
    input  logic        cpu_valid, cpu_rw, cpu_vpa, cpu_vda, cpu_active,
    input  logic [23:0] cpu_addr,
    input  logic [7:0]  cpu_wdata,
    output logic        cpu_ack,
    output logic [7:0]  cpu_rdata,

    // Error 7 detail: 1 timeout, 2 disallowed request, 3 failed read.
    output logic [1:0]  fail_reason
);
    localparam logic [2:0] PEEK=0, SCRATCH=1, BLOCK=2, BANK=3, HANDOFF=4, CPU=5, BANKCPU=6;
    localparam logic [2:0] ERR_NONE=0, ERR_DENIED=1, ERR_NO_GRANT=2,
        ERR_ABORT=3, ERR_COUNT=4, ERR_GUARD=5, ERR_VERIFY=6, ERR_CPU=7;

    // The payload crosses $22FF and doubles as an executable 65816 test.
    // CLC / XCE / LDA.l $00230B / EOR #$FF / STA.l $00230B / NOP / BRA *.
    function automatic logic [7:0] payload(input logic [3:0] index);
        case (index)
            0: return 8'h18;
            1: return 8'hFB;
            2: return 8'hAF;
            3, 9: return 8'h0B;
            4,10: return 8'h23;
            5,11: return 8'h00;
            6: return 8'h49;
            7: return 8'hFF;
            8: return 8'h8F;
            12: return 8'hEA;
            13: return 8'h80;
            14: return 8'hFE;
            default: return 8'h5A;
        endcase
    endfunction

    function automatic logic [7:0] expected_byte(input logic [2:0] op,
            input logic [4:0] i, input logic after_write);
        logic short_marker;
        logic [7:0] b;
        short_marker = op == SCRATCH || op == BANK;
        if (i == 0) return 8'hD3;
        if (i == 1) return 8'h6C;
        if (i == 2) return 8'h96;
        if (i == 3) begin
            case (op)
                BLOCK:   return 8'hB0;
                HANDOFF: return 8'h48;
                CPU:     return 8'h16;
                default: return 8'h39;
            endcase
        end
        if (short_marker && i == 4)
            return op == BANK ? 8'hB1 : (after_write ? 8'hA5 : 8'h5A);
        if (!short_marker && i < 20) begin
            b = payload(i[3:0] - 4'd4);
            return after_write && (op == BLOCK || (op == CPU && i == 19)) ? ~b : b;
        end
        case (i)
            5,20: return 8'hC6;
            6,21: return 8'h69;
            7,22: return 8'h93;
            default: return 8'h2C;
        endcase
    endfunction

    typedef enum logic [3:0] {
        IDLE, REQUEST, PARK_IN, READ, PARK_OUT, WRITE_BYTE, RELEASE,
        PARK_HOLD, CPU_WAIT, CPU_READ, BANK_WRITE, BANK_PARK, BANK_TAG, CPU_STORE
    } state_t;
    state_t state_q;
    logic dma_q, drive_q, parked_q, phi0_q, sampled_q;
    logic [15:0] addr_q, base_q;
    logic [5:0] left_q, size_q;
    logic [7:0] wait_q;
    logic [23:0] matched_q;
    logic [3:0] block_index_q;
    logic aux_q, aux_diff_q, aux_bad_q;
    logic [1:0] vector_q;
    logic cpu_load_q, cpu_opcode_q;
    // The host helper selects bank zero before publishing. Check the
    // destination bank's RAM tag under grant after every $C037 write.
    logic selected_bank_q, aux_store_q, aux_fetch_q;
    (* ram_style = "distributed" *) logic [9:0] samples [0:31];
    wire phi0_fell = phi0_q && !ab_read.phi0;
    wire phi0_rose = !phi0_q && ab_read.phi0;
    // A read can change controller state. Check the whole range before
    // requesting the bus, including a crossing into I/O or past $FFFF.
    wire [16:0] end_addr = {1'b0,start_addr} + {11'd0,count};
    wire unsafe_read = (start_addr < 16'hD000 && end_addr > 17'h0C000) ||
                       end_addr > 17'h10000;
    // Observe the motherboard IWM even when Appletini does not own slot 6.
    // A switch during acquisition cancels the request before /DMA falls.
    logic disk_motor, disk_write;
    wire disk_access = ab_read.serve_en && !ab_read.m2sel && ab_read.addr[15:4] == 12'hC0E;
    wire disk_busy = disk_access || disk_motor || disk_write || virtual_disk_spinning;
    always_ff @(posedge clk) begin
        if (!rstn || !ab_read.res) begin
            disk_motor <= 0;
            disk_write <= 0;
        end else if (disk_access) begin
            case (ab_read.addr[3:0])
                4'h9: disk_motor <= 1;
                4'h8: begin disk_motor <= 0; disk_write <= 0; end
                4'hF: disk_write <= 1;
                4'hE: disk_write <= 0;
                default: ;
            endcase
        end
    end
    wire slow_poll = ab_read.serve_en && !ab_read.m2sel && ab_read.rw &&
                     ab_read.addr == 16'hC000;
    wire sample_ok = ab_read.m2sel && ab_read.rw && ab_read.addr == addr_q;
    wire bank_cpu = active_mode == BANKCPU;
    wire cpu_sample_ok = sample_ok && (bank_cpu || ab_read.data == payload(addr_q[3:0] - 4'hC));
    wire bank_tag_ok = sample_ok && ab_read.data == {7'h5B, selected_bank_q};
    wire bank_cpu_region = cpu_addr[23:17] == 0 &&
                           cpu_addr[15:0] >= 16'h22FC && cpu_addr[15:0] <= 16'h230F;
    wire bank_cpu_store = cpu_vda && !cpu_vpa &&
        (cpu_addr == 24'h01230B || (cpu_addr == 24'h00230C && cpu_wdata == 8'hA5 &&
                                   aux_store_q && aux_fetch_q));
    logic marker_match;
    always_comb begin
        marker_match = ab_read.data == expected_byte(active_mode, done_count[4:0], write_attempted);
        if (bank_cpu) begin
            // Bytes 4..19 hold a reloadable program. The host checks its
            // complete image; hardware bounds every fetch and store.
            if (done_count == 3) marker_match = ab_read.data == 8'hB6;
            if (done_count >= 4 && done_count < 20) marker_match = 1'b1;
            if (done_count == 20) marker_match = ab_read.data == (write_attempted ? 8'hA5 : 8'h5A);
        end
    end
    wire marker_ok = size_q == 9 ? &matched_q[8:0] : &matched_q;
    wire [4:0] sample_index = aux_q ? 5'd9 + done_count[4:0] : done_count[4:0];
    assign read_sample = samples[read_index];
    assign busy = state_q != IDLE;
    always_comb begin
        ab_write = '0;
        ab_write.wr_rw = !scratch_cycle;
        ab_write.wr_addr = addr_q;
        ab_write.wr_addr_rw_en = drive_q;
        ab_write.assert_dma = dma_q;
    end

    // A write or CPU access always returns through a park read. The
    // phase counter in the wrapper releases data before the address moves.
    always_ff @(posedge clk) begin
        phi0_q <= ab_read.phi0;
        cpu_ack <= 1'b0;
        if (!rstn) begin
            state_q <= IDLE;
            dma_q <= 0;
            drive_q <= 0;
            scratch_cycle <= 0;
            scratch_data <= 0;
            write_attempted <= 0;
            active_mode <= PEEK;
            cpu_run <= 0;
            cpu_reads <= 0;
            done <= 0;
            error <= ERR_NONE;
            done_count <= 0;
            fail_reason <= 0;
        end else begin
            case (state_q)
                IDLE: if (go) begin
                    active_mode <= mode;
                    write_attempted <= 0;
                    matched_q <= 0;
                    done_count <= 0;
                    cpu_reads <= 0;
                    fail_reason <= 0;
                    aux_q <= 0;
                    aux_bad_q <= 0;
                    aux_diff_q <= 0;
                    selected_bank_q <= 0;
                    aux_store_q <= 0;
                    aux_fetch_q <= 0;
                    done <= 1;
                    if (!allowed || disk_busy) begin
                        error <= ERR_DENIED;
                    end else if (count == 0 || count > 32 || mode > BANKCPU ||
                        (mode == PEEK && unsafe_read) ||
                        ((mode == SCRATCH || mode == BANK) &&
                         (start_addr != 16'h0340 || count != 9)) ||
                        ((mode == BLOCK || mode == HANDOFF || mode == CPU || mode == BANKCPU) &&
                         (start_addr != 16'h22F8 || count != 24))) begin
                        error <= ERR_COUNT;
                    end else begin
                        done <= 0;
                        error <= ERR_NONE;
                        addr_q <= PARK_ADDR;
                        base_q <= start_addr;
                        size_q <= count;
                        left_q <= count;
                        wait_q <= (mode <= SCRATCH) ? 8'(GRANT_TIMEOUT_CYCLES) : 8'hFF;
                        state_q <= REQUEST;
                    end
                end
                REQUEST: begin
                    // Preserve dev15/16 timing. New modes only take over
                    // during the IIgs helper's slow keyboard read. A missed
                    // grant must not let us start on an unrelated cycle.
                    if (active_mode <= SCRATCH ? data_tick : slow_poll)
                        dma_q <= 1;
                    if (dma_q && !ab_read.b1_dma_wait) begin
                        drive_q <= 1;
                        parked_q <= 0;
                        state_q <= PARK_IN;
                    end else if (active_mode > SCRATCH && dma_q && phi0_rose) begin
                        dma_q <= 0;
                        error <= ERR_NO_GRANT;
                        state_q <= RELEASE;
                    end else if (data_tick && (dma_q || active_mode > SCRATCH)) begin
                        if (wait_q == 0) begin
                            dma_q <= 0;
                            error <= ERR_NO_GRANT;
                            state_q <= RELEASE;
                        end else wait_q <= wait_q - 1'b1;
                    end
                end
                PARK_IN: begin
                    if (data_tick) parked_q <= 1;
                    if (phi0_fell && parked_q) begin
                        addr_q <= base_q;
                        state_q <= READ;
                    end
                end
                READ: begin
                    if (data_tick) begin
                        samples[sample_index] <= {ab_read.m2b0, ab_read.m2sel, ab_read.data};
                        if (active_mode != PEEK)
                            matched_q[done_count[4:0]] <= sample_ok && (aux_q || marker_match);
                        if (aux_q && !marker_match) aux_diff_q <= 1;
                    end
                    if (phi0_fell) begin
                        done_count <= done_count + 1'b1;
                        if (left_q == 1) begin
                            addr_q <= PARK_ADDR;
                            parked_q <= 0;
                            state_q <= PARK_OUT;
                        end else begin
                            left_q <= left_q - 1'b1;
                            addr_q <= addr_q + 1'b1;
                        end
                    end
                end
                PARK_OUT: begin
                    if (data_tick) parked_q <= 1;
                    if (phi0_fell && parked_q) begin
                        if (aux_q) begin
                            // Always try to restore bank 00, even on bad
                            // samples. Never try to regain a lost grant.
                            aux_bad_q <= !marker_ok || !aux_diff_q;
                            addr_q <= 16'hC037;
                            scratch_data <= 0;
                            scratch_cycle <= 1;
                            state_q <= WRITE_BYTE;
                        end else if (active_mode == PEEK || !marker_ok || write_attempted) begin
                            if (active_mode != PEEK && (!marker_ok || aux_bad_q))
                                error <= write_attempted ? ERR_VERIFY : ERR_GUARD;
                            if (active_mode == BANK && write_attempted)
                                done_count <= 18;
                            drive_q <= 0;
                            dma_q <= 0;
                            state_q <= RELEASE;
                        end else if (active_mode == HANDOFF) begin
                            wait_q <= 15;
                            state_q <= PARK_HOLD;
                        end else if (active_mode == CPU || bank_cpu) begin
                            cpu_run <= 1;
                            vector_q <= 0;
                            cpu_load_q <= 0;
                            cpu_opcode_q <= 0;
                            wait_q <= 96;
                            state_q <= CPU_WAIT;
                        end else begin
                            scratch_cycle <= 1;
                            write_attempted <= 1;
                            block_index_q <= 0;
                            case (active_mode)
                                BANK: begin addr_q <= 16'hC037; scratch_data <= 1; end
                                BLOCK: begin addr_q <= 16'h22FC; scratch_data <= ~payload(0); end
                                default: begin addr_q <= 16'h0344; scratch_data <= 8'hA5; end
                            endcase
                            state_q <= WRITE_BYTE;
                        end
                    end
                end
                PARK_HOLD: if (phi0_fell) begin
                    if (bank_cpu && selected_bank_q) begin
                        // CPU stopped on an error while bank 01 was selected.
                        // Restore and check bank 00 while we still own DMA.
                        selected_bank_q <= 0;
                        addr_q <= 16'hC037;
                        scratch_data <= 0;
                        scratch_cycle <= 1;
                        state_q <= BANK_WRITE;
                    end else if (wait_q == 0) begin
                        drive_q <= 0;
                        dma_q <= 0;
                        state_q <= RELEASE;
                    end else wait_q <= wait_q - 1'b1;
                end
                CPU_WAIT: if (phi0_fell) begin
                    // Park while the CPU starts and between FIFO requests.
                    // Reset cycles use a local vector, never a slot access.
                    wait_q <= wait_q - 1'b1;
                    if (wait_q == 0) begin
                        error <= ERR_CPU;
                        fail_reason <= 2'd1;
                        cpu_run <= 0;
                        state_q <= PARK_HOLD;
                        wait_q <= 0;
                    end else if (cpu_valid) begin
                        if (!cpu_active || !(cpu_vpa || cpu_vda) || vector_q != 2) begin
                            cpu_ack <= 1;
                            cpu_rdata <= 0;
                            if (cpu_active && cpu_rw && (cpu_vda || cpu_vpa)) begin
                                if (vector_q == 0 && cpu_addr == 24'h00FFFC) begin
                                    vector_q <= 1;
                                    cpu_rdata <= 8'hFC;
                                end else if (vector_q == 1 && cpu_addr == 24'h00FFFD) begin
                                    vector_q <= 2;
                                    cpu_rdata <= 8'h22;
                                end
                            end
                        end else if (bank_cpu && bank_cpu_region && (cpu_rw || bank_cpu_store)) begin
                            if (selected_bank_q != cpu_addr[16]) begin
                                selected_bank_q <= cpu_addr[16];
                                addr_q <= 16'hC037;
                                scratch_data <= {7'd0,cpu_addr[16]};
                                scratch_cycle <= 1;
                                state_q <= BANK_WRITE;
                            end else begin
                                addr_q <= cpu_addr[15:0];
                                sampled_q <= 0;
                                if (cpu_rw) state_q <= CPU_READ;
                                else begin
                                    scratch_data <= cpu_wdata;
                                    scratch_cycle <= 1;
                                    write_attempted <= 1;
                                    state_q <= CPU_STORE;
                                end
                            end
                        end else if (!bank_cpu && cpu_rw && cpu_addr >= 24'h0022FC && cpu_addr <= 24'h00230B) begin
                            addr_q <= cpu_addr[15:0];
                            sampled_q <= 0;
                            state_q <= CPU_READ;
                        end else if (!bank_cpu && !cpu_rw && cpu_vda && !cpu_vpa && cpu_load_q && cpu_opcode_q &&
                                     cpu_addr == 24'h00230B && cpu_wdata == 8'hA5) begin
                            // Stop after the one permitted store. The island
                            // resets while the probe reads the guards back.
                            cpu_run <= 0;
                            addr_q <= 16'h230B;
                            scratch_data <= cpu_wdata;
                            scratch_cycle <= 1;
                            write_attempted <= 1;
                            state_q <= WRITE_BYTE;
                        end else begin
                            cpu_run <= 0;
                            error <= ERR_CPU;
                            fail_reason <= 2'd2;
                            wait_q <= 0;
                            state_q <= PARK_HOLD;
                        end
                    end
                end
                CPU_READ: begin
                    if (data_tick) begin
                        sampled_q <= cpu_sample_ok;
                        cpu_rdata <= ab_read.data;
                    end
                    if (phi0_fell) begin
                        addr_q <= PARK_ADDR;
                        // The data strobe can land on this same fabric edge.
                        if (!cpu_valid || !(data_tick ? cpu_sample_ok : sampled_q)) begin
                            error <= ERR_CPU;
                            fail_reason <= 2'd3;
                            cpu_run <= 0;
                            wait_q <= 0;
                            state_q <= PARK_HOLD;
                        end else begin
                            cpu_ack <= 1;
                            cpu_reads <= cpu_reads + 1'b1;
                            if (bank_cpu && selected_bank_q && cpu_vpa && cpu_vda) aux_fetch_q <= 1;
                            if (addr_q == 16'h230B && cpu_vda && !cpu_vpa) cpu_load_q <= 1;
                            if (addr_q == 16'h2304 && cpu_vpa && cpu_vda) cpu_opcode_q <= 1;
                            state_q <= CPU_WAIT;
                        end
                    end
                end
                BANK_WRITE: if (phi0_fell) begin
                    scratch_cycle <= 0;
                    addr_q <= PARK_ADDR;
                    state_q <= BANK_PARK;
                end
                BANK_PARK: if (phi0_fell) begin
                    addr_q <= 16'h22FB;
                    sampled_q <= 0;
                    state_q <= BANK_TAG;
                end
                BANK_TAG: begin
                    if (data_tick) sampled_q <= bank_tag_ok;
                    if (phi0_fell) begin
                        addr_q <= PARK_ADDR;
                        if (!(data_tick ? bank_tag_ok : sampled_q)) begin
                            error <= ERR_VERIFY;
                            cpu_run <= 0;
                            wait_q <= 0;
                            state_q <= PARK_HOLD;
                        end else if (cpu_run) state_q <= CPU_WAIT;
                        else state_q <= PARK_HOLD;
                    end
                end
                CPU_STORE: if (phi0_fell) begin
                    addr_q <= PARK_ADDR;
                    scratch_cycle <= 0;
                    if (selected_bank_q) begin
                        aux_store_q <= 1;
                        cpu_ack <= 1;
                        state_q <= CPU_WAIT;
                    end else begin
                        // Completion store in main RAM. Stop the core and
                        // check the main guard and all result samples.
                        cpu_run <= 0;
                        parked_q <= 0;
                        matched_q <= 0;
                        done_count <= 0;
                        left_q <= size_q;
                        state_q <= PARK_IN;
                    end
                end
                WRITE_BYTE: if (phi0_fell) begin
                    if (active_mode == BLOCK && block_index_q != 15) begin
                        addr_q <= addr_q + 1'b1;
                        block_index_q <= block_index_q + 1'b1;
                        scratch_data <= ~payload(block_index_q + 1'b1);
                    end else begin
                        scratch_cycle <= 0;
                        addr_q <= PARK_ADDR;
                        parked_q <= 0;
                        matched_q <= 0;
                        done_count <= 0;
                        left_q <= size_q;
                        aux_q <= active_mode == BANK && !aux_q;
                        state_q <= PARK_IN;
                    end
                end
                RELEASE: begin
                    drive_q <= 0;
                    dma_q <= 0;
                    done <= 1;
                    state_q <= IDLE;
                end
                default: begin
                    scratch_cycle <= 0;
                    cpu_run <= 0;
                    drive_q <= 0;
                    dma_q <= 0;
                    error <= ERR_ABORT;
                    state_q <= RELEASE;
                end
            endcase
            if (state_q != IDLE && state_q != RELEASE &&
                (!allowed || (state_q == REQUEST && disk_busy) ||
                 (dma_q && ab_read.b1_dma_abort))) begin
                drive_q <= 0;
                dma_q <= 0;
                scratch_cycle <= 0;
                cpu_run <= 0;
                cpu_ack <= 0;
                error <= allowed && !disk_busy ? ERR_ABORT : ERR_DENIED;
                state_q <= RELEASE;
            end
        end
    end
endmodule
