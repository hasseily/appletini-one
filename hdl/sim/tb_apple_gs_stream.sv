`timescale 1ns/1ps
// Real 65816 with a synchronous L2 model. Start at 00/0200 (JML 03/1000).
// The program changes the very next operand and branches across cache words.
module tb_apple_gs_stream;
    logic clk = 0, rstn = 0;
    always #3.75 clk = !clk;
    globals::gs_ram_map_t map;
    wire req_valid, req_respond, req_line, req_rw, advance, fold;
    wire [23:0] req_addr;
    wire [63:0] req_wline;
    wire gs_probe;
    wire [23:3] gs_probe_addr;
    logic gs_probe_hit = 0;
    logic [63:0] gs_probe_data;
    logic [63:0] mem [0:8191];
    // The two banks use disjoint offsets in this fixture.
    always @(posedge clk) begin
        gs_probe_hit <= gs_probe;
        gs_probe_data <= gs_probe ? mem[gs_probe_addr[15:3]] : 'x;
        if (req_valid && req_line && !req_rw) mem[req_addr[15:3]] <= req_wline;
    end
    vtw_acc_island dut (
        .clk, .res_n(rstn), .nmi_n(1'b1), .irq_n(1'b1), .permit(1'b1),
        .pace_clocks(8'd0), .cpu_advance(advance), .cpu_fold(fold),
        .req_valid, .req_respond, .req_line, .req_addr, .req_rw, .req_wline,
        .req_pop(req_valid), .reply_valid(req_valid && req_respond),
        .reply_data(req_addr[15:0] == 16'hFFFD ? 8'h02 : 8'h00),
        .reply_fill(1'b0), .reply_word('0), .reply_writable(1'b0),
        .reply_free(1'b1), .reply_map(map), .reply_line(mem[req_addr[15:3]]),
        .reply_gs(1'b1), .invalidate(1'b0), .sh_word(32'h0310005C),
        .gs_probe, .gs_probe_addr, .gs_probe_hit, .gs_probe_data, .gs_probe_blocked(1'b0)
    );

    int clocks, stores, fills, prefetched, loads, writes;
    int load_folds, store_folds, code_folds;
    int word_folds, line_folds, page_reads, extra_stores;
    bit checked_first, first_done;
    wire [15:2] next_word = dut.pc[15:2] + 14'd1;
    wire [7:0] next_slot = {next_word[9:4] ^ next_word[15:10], next_word[3:2]};
    wire [19:0] next_meta = dut.main_meta[next_slot];
    wire [7:0] iteration = 8'(extra_stores / 3);
    logic [7:0] expected_operand;
    always @(posedge clk) if (rstn) begin
        if (!checked_first && dut.is_read && dut.pc_cycle && dut.a == 24'h031000) begin
            clocks++;
            if (advance) begin
                if (clocks != 6 || dut.msg_byte !== 8'hA2)
                    $fatal(1,"first L2 hit took %d clocks, data %h",clocks,dut.msg_byte);
                checked_first = 1;
            end
        end
        if (dut.spare_write) begin
            if (!dut.spare_index[0] || dut.store_write || dut.meta_write || dut.is_store)
                $fatal(1,"wrong direction or occupied L0 port");
            fills++;
        end
        if (dut.cpu_ram_i.fetch_use) prefetched++;
        if (fold && dut.pbr == 3) begin
            if (!advance || !dut.free_hit || !dut.vpa || !dut.vda || !dut.rw)
                $fatal(1,"fold outside a local opcode fetch at %h",dut.a);
            if (dut.pc[1:0] == 3) begin
                if (dut.pc[7:0] == 8'hFF ||
                    dut.cross_valid_q !== 1'b1 || dut.cross_ok !== 1'b1 || dut.msg_valid || dut.spare_q ||
                    dut.cross_source_q !== dut.a[23:2] || dut.cross_slot_q !== next_slot ||
                    dut.accelerator_cpu.OPND_L0 !== dut.cross_byte_q ||
                    {next_meta[19:11],next_meta[9:0]} !== {8'h03,1'b0,next_word[15:10],dut.epoch_q} ||
                    dut.accelerator_cpu.OPND_L0 !== dut.g_lane[0].main_mem[next_slot])
                    $fatal(1,"invalid next RAM word at %h tag=%h",dut.a,next_meta);
                word_folds++;
            end
            expected_operand = 0;
            case (dut.pc)
                16'h1002: load_folds++;
                16'h1009: store_folds++;
                16'h100D: begin code_folds++; expected_operand = 8'h12; end
                16'h1013: expected_operand = 8'h01;
                16'h101C: expected_operand = 8'h20;
                16'h10ED: expected_operand = 8'hF8;
                16'h10F7: begin line_folds++; expected_operand = iteration; end
                16'h10FB: expected_operand = 8'h22;
                16'h1103: expected_operand = 8'h23;
                16'h110C: expected_operand = 8'h24;
                default: $fatal(1,"unexpected GS stream fold at %h",dut.a);
            endcase
            if (dut.accelerator_cpu.OPND_L0 !== expected_operand)
                $fatal(1,"stale GS stream operand at %h",dut.a);
        end
        if (advance && dut.is_read && dut.a == 24'h031100) begin
            if (!dut.vpa || dut.vda || dut.accelerator_cpu.D_IN !== 8'hAB)
                $fatal(1,"incorrect page-boundary operand read");
            page_reads++;
        end
        if (advance && dut.pbr == 3 && dut.pc_cycle && dut.is_read && dut.free_hit && !dut.probed_q) begin
            if (dut.pc == 16'h1006) loads++;
            if (dut.pc == 16'h100D) writes++;
        end
        if (advance && dut.is_store && dut.pbr == 3) begin
            if (first_done) begin
                if (dut.a == 24'h022424) begin
                    if (dut.wdata !== 8'h5A || extra_stores != 768 || page_reads != 256 || line_folds < 240)
                        $fatal(1,"cross-word stores=%d page reads=%d line folds=%d",
                               extra_stores,page_reads,line_folds);
                    $display("PASS GS stream cross-word folds=%0d modified line operands=%0d page reads=%0d",
                             word_folds,line_folds,page_reads);
                    $finish;
                end else begin
                    case (extra_stores % 3)
                        0: if (dut.a !== 24'h0310F8 || dut.wdata !== iteration)
                               $fatal(1,"bad operand store at iteration %d",iteration);
                        1: if (dut.a !== 24'h022422 || dut.wdata !== (iteration ^ 8'hA5))
                               $fatal(1,"stale operand at iteration %d",iteration);
                        2: if (dut.a !== 24'h022423 || dut.wdata !== (8'hAB ^ 8'hA5))
                               $fatal(1,"bad page-boundary load");
                    endcase
                    extra_stores++;
                end
            end else if (dut.a == 24'h022420) begin
                if (dut.wdata !== 8'h55 || stores != 768 || !checked_first || !fills ||
                    !prefetched || loads < 250 || writes < 250)
                    $fatal(1,"stream counts %d/%d/%d/%d/%d",stores,fills,prefetched,loads,writes);
                if (load_folds < 250 || store_folds < 250 || code_folds < 250)
                    $fatal(1,"stream folds %d/%d/%d",load_folds,store_folds,code_folds);
                $display("PASS GS stream RAM folds load=%0d store=%0d code=%0d",
                         load_folds,store_folds,code_folds);
                $display("PASS GS stream: six-clock demand, fills=%d prefetched=%d loads=%d stores=%d",
                         fills,prefetched,loads,writes);
                first_done = 1;
            end else begin
                case (stores % 3)
                    0: if (dut.a !== 24'h022400) $fatal(1,"bad counter store");
                    1: if (dut.a !== 24'h031012) $fatal(1,"bad code store");
                    2: if (dut.a !== 24'h022401) $fatal(1,"bad result store");
                endcase
                if (dut.wdata !== 8'(stores/3 + 1)) $fatal(1,"stale code/data at store %d",stores);
                stores++;
            end
        end
    end
    initial begin
        map = '0;
        map.enabled = 1;
        map.extended = 1;
        // LDX #0. Loop over LDA long, CLC, ADC #1, STA long twice,
        // LDA #modified, STA long, DEX, BNE. Finish with a marker store.
        mem[512] = 64'h69180224_00AF00A2;
        mem[513] = 64'h10128F02_24008F01;
        mem[514] = 64'hCA022401_8FDDA903;
        mem[515] = 64'h0224208F_55A9E8D0;
        mem[1152] = 0;
        // JML 03/10EA. LDX #0. Each iteration stores X into the first
        // byte of the next line. Six NOPs precede LDA long at 10F7.
        // Store that result, then repeat at 10FF with a fixed operand
        // across a page boundary. INX/BNE runs all 256 offsets.
        mem[16'h1020 >> 3] = 64'hEAEAEAEA_0310EA5C;
        mem[16'h10E8 >> 3] = 64'h10F88F8A_00A2EAEA;
        mem[16'h10F0 >> 3] = 64'hAFEAEAEA_EAEAEA03;
        mem[16'h10F8 >> 3] = 64'hAF022422_8F0225DD;
        mem[16'h1100 >> 3] = 64'hE8022423_8F0225AB;
        mem[16'h1108 >> 3] = 64'h0224248F_5AA9E2D0;
        for (int i=0; i<256; i++)
            mem[(16'h2500 >> 3) + (i >> 3)][8*(i%8) +: 8] = 8'(i) ^ 8'hA5;
        repeat(10) @(negedge clk);
        rstn = 1;
        repeat(50000) @(negedge clk);
        if (!first_done) $fatal(1,"stream timeout after %0d stores",stores);
        repeat(50000) @(negedge clk);
        $fatal(1,"cross-word timeout after %0d stores",extra_stores);
    end
endmodule
