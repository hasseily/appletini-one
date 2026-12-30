`timescale 1ns / 1ps
// The 65816 island against a plain 65816 on the same random memory image.
// Both must issue the same stores in the same order. The controller model
// answers requests after random delays, offers cache fills at random,
// sends needless notices, and moves the CPU between free and locked mode.
// Each run sets a speed; the CPU must never run ahead of it by more than
// the cycles the pacer may make up.
module tb_vtw_acc_island;
    logic clk = 0;
    always #3.75 clk = !clk;

    logic res_n = 0, permit = 0;
    logic [7:0] pace_clocks = 0;
    wire locked, ready, req_valid, req_respond, req_rw, req_vpa, req_vda, req_active;
    wire [23:0] req_addr;
    wire [15:0] req_pc;
    wire [7:0] req_wdata;
    wire [3:0] req_ticks;
    logic req_pop = 0, reply_valid = 0, reply_fill = 0, reply_writable = 0, reply_free = 0;
    logic [7:0] reply_data = 0;
    logic [31:0] reply_word = 0;
    logic invalidate = 0;
    bit gs_test = 1, random_test = 0;
    bit gs_fold_hold = 0;
    globals::gs_ram_map_t gs_map;
    wire req_line, sh_en, sh_we, cpu_advance, cpu_fold;
    wire [63:0] req_wline;
    wire [16:0] sh_addr;
    wire [7:0] sh_wdata;
    logic [31:0] sh_word;

    vtw_acc_island #(.FOLD_OPERANDS(1'b1)) dut (
        .clk(clk), .res_n(res_n), .nmi_n(1'b1), .irq_n(1'b1),
        .permit(permit), .locked(locked), .ready(ready), .pace_clocks(pace_clocks),
        .req_valid(req_valid), .req_respond(req_respond), .req_addr(req_addr), .req_pc(req_pc),
        .req_wdata(req_wdata), .req_rw(req_rw), .req_vpa(req_vpa), .req_vda(req_vda),
        .req_active(req_active), .req_ticks(req_ticks), .req_pop(req_pop),
        .reply_valid(reply_valid), .reply_data(reply_valid ? reply_data : 8'hA5), .reply_fill(reply_fill),
        .reply_word(reply_valid ? reply_word : 32'hDEAD_BEEF),
        .reply_writable(reply_writable), .reply_free(reply_free), .reply_gs(gs_test),
        .reply_map(reply_valid ? gs_map : '0),
        .reply_line(reply_valid ? 64'hCCCCCCCCCCCCCCCC : 64'hDEADDEADDEADDEAD),
        .req_line, .req_wline, .cpu_advance, .cpu_fold, .gs_fold_hold,
        .sh_en, .sh_we, .sh_addr, .sh_wdata, .sh_word,
        .invalidate(invalidate)
    );

    // The first writeback returns while the guest executes BRA * from
    // L0, with no CPU request waiting for a reply. Revoke permission
    // then and check the two remaining lines before the next bus cycle.
    int gs_hits;
    bit gs_zp_hit, gs_line_tick, gs_line_flush;
    logic [31:0] shadow [0:1023];
    always @(posedge clk) if (gs_test && ready) begin
        if (sh_en) begin
            if (sh_we) shadow[sh_addr[11:2]][8*sh_addr[1:0] +: 8] <= sh_wdata;
            sh_word <= shadow[sh_addr[11:2]];
        end
        if (dut.free_hit && dut.a == 24'h000074) begin
            if (dut.l0_byte !== 8'h22) $fatal(1,"stale zero page after posted write");
            gs_zp_hit <= 1;
        end
        if (dut.free_hit && dut.a == 24'h00101E) gs_hits++;
        if (dut.send_line && dut.tick_report && (dut.free_hit || dut.free_idle))
            gs_line_tick <= 1;
        if (dut.line_reply) begin
            if (dut.bus_reply || !dut.msg_pop || dut.notice_now)
                $fatal(1,"GS line treated as a CPU reply or notice");
            if (dut.bus_old && dut.flush) gs_line_flush <= 1;
        end
    end
    task automatic gs_posts(input bit rom_test);
        int lines;
        int block_index;
        gs_map='0;
        gs_map.enabled=1;
        gs_map.rdrom=1;
        lines=0;
        shadow[0]=32'h748511A9; // LDA #11, STA 74
        shadow[1]=32'h22A974A5; // LDA 74, LDA #22
        shadow[2]=32'h74A57485; // STA 74, LDA 74
        shadow[3]=32'h0200108F; // STA 02/0010
        shadow[4]=32'h188F33A9; // LDA #33, STA 02/0018
        shadow[5]=32'h44A90200; // LDA #44
        shadow[6]=32'h208FEAEA; // NOP, NOP, STA 02/0020
        shadow[7]=rom_test ? 32'h00AF0200 : 32'hFE800200; // LDA FE/0000 or BRA *
        shadow[8]=32'hFE80FE00;
        repeat(5) @(negedge clk);
        permit=1; reply_free=1; res_n=1;
        repeat(3500) begin
            @(negedge clk);
            req_pop=0; reply_valid=0; invalidate=0;
            if (req_valid) begin
                if (!req_respond) $fatal(1,"GS put an unacknowledged write in the bus FIFO");
                if (req_line) begin
                    // Evict 0010, then drain way zero (0020) and way one (0018).
                    block_index = lines < 2 ? 0 : lines < 4 ? 2 : 1;
                    if (req_addr !== 24'h020010+block_index*8 || req_rw !== !(lines%2))
                        $fatal(1,"unexpected GS line %h direction %b",req_addr,req_rw);
                    if (!req_rw && req_wline !== 64'hCCCCCCCCCCCCCC22+block_index*17)
                        $fatal(1,"incorrect posted line %h",req_wline);
                    repeat (25) begin
                        @(negedge clk);
                        if (!req_valid || !req_line ||
                            (!req_rw && req_wline !== 64'hCCCCCCCCCCCCCC22+block_index*17))
                            $fatal(1,"GS line changed while stalled");
                    end
                    // The GS clears the //e tick counter. Inject stale
                    // ticks to ensure a hit cannot hide a line request.
                    if (!rom_test && lines==0) force dut.tick_q=4'd8;
                    if (!rom_test && lines==1) begin
                        release dut.tick_q;
                        if (dut.sent_q || gs_hits<3) $fatal(1,"CPU stalled on a posted writeback");
                        permit=0;
                    end
                    // A notice ahead of a reply, then one with it.
                    if (lines==2) begin
                        invalidate=1;
                        @(negedge clk);
                    end
                    lines++;
                end else if (rom_test && permit && req_addr==24'hFE0000) begin
                    if (lines!=2 || !req_rw) $fatal(1,"ROM drained dirty RAM");
                    permit=0;
                    repeat(25) begin
                        @(negedge clk);
                        if (dut.send_line || dut.waiting_line || locked)
                            $fatal(1,"GS drain overtook a pending ROM reply");
                    end
                    reply_data=8'h55;
                end else if (!permit) begin
                    if (!gs_zp_hit || lines!=6 || dut.ram_busy)
                        $fatal(1,"GS permit loss bypassed pending stores");
                    if ((!rom_test && !gs_line_tick) || !gs_line_flush)
                        $fatal(1,"missed GS overlap tick=%b flush=%b",gs_line_tick,gs_line_flush);
                    $display("PASS GS background line replies, drained before lock (ROM pending=%b)",rom_test);
                    res_n=0; reply_free=0;
                    return;
                end else begin
                    if (!req_rw && req_active) $fatal(1,"GS posted store escaped to bus");
                    reply_data = req_addr[15:0]==16'hFFFD ? 8'h10 : 8'h00;
                end
                req_pop=1; reply_valid=1;
            end
        end
        $fatal(1,"GS posted write timeout at %h lines=%d",dut.a,lines);
    endtask

    // Preload one opcode in each legal lane as data, then jump to the
    // loop. RAM supplies whole words. ROM supplies only those opcodes,
    // so the first pass must fetch each operand. Then both bytes hit.
    task automatic gs_fold_loop(input logic [23:0] target, input logic [7:0] pace,
                                 input bit slow, input bit test_hold = 0);
        logic [7:0] code [0:16];
        bit rom, remap, cfff, preloaded, expected_fold;
        int pass, offset, steps, folds, reads, markers, releases, cycles;
        rom = target != 24'h001800;
        remap = target == 24'h00D100;
        cfff = target == 24'h00CFF4;
        // Four loads, three NOPs, one store, and BRA in emulation mode.
        cycles = 26 + (target[7:0] + 9'd17 >= 256);
        gs_map = '0;
        gs_map.enabled = 1;
        gs_map.rdrom = 1;
        gs_map.intcxrom = cfff;
        shadow[0] = {target, 8'hAF}; // LDA long
        shadow[1] = {target + 24'd5, 8'hAF};
        shadow[2] = {target + 24'd10, 8'hAF};
        shadow[3] = {target, 8'h5C}; // JML
        shadow[34] = 32'h44332211;
        shadow[35] = 32'h88776655;
        code = '{8'hAD,8'h88,8'h00, // LDA $0088
                 8'hA5,8'h89,       // LDA $89 across a word boundary
                 8'hA5,8'h8A,       // LDA $8A
                 8'hEA,8'hEA,8'hEA,
                 8'hA5,8'h8B,       // LDA $8B, operand at CFFF in the slot test
                 8'h8D,8'h30,8'hC0, // STA $C030 reports the last load
                 8'h80,8'hEF};      // BRA to start
        foreach (code[i]) shadow[512+i/4][8*(i%4) +: 8] = code[i];
        pass = 0;
        markers = 0;
        releases = 0;
        pace_clocks = pace;
        req_pop = 0;
        reply_valid = 0;
        reply_fill = 0;
        reply_writable = slow;
        repeat (5) @(negedge clk);
        permit = 1;
        reply_free = 1;
        res_n = 1;
        repeat (30000) begin
            @(negedge clk);
            req_pop = 0;
            reply_valid = 0;
            reply_fill = 0;
            if (ready && cpu_fold !== (cpu_advance && dut.free_hit && dut.fold))
                $fatal(1,"GS fold pulse without a matching CPU advance at %h",dut.a);
            if (ready && cpu_advance) begin
                offset = dut.a - target;
                if (dut.vpa && dut.vda && offset == 0) begin
                    if (pass > 0 && (steps + folds != cycles || reads != 4 || markers != pass))
                        $fatal(1,"GS %h pass %d: %d advances %d folds %d loads %d markers",
                               target,pass,steps,folds,reads,markers);
                    if (pass == 4) begin
                        if (cfff && releases != 4) $fatal(1,"cached CFFF skipped the slot release");
                        $display("PASS GS folding at %h pace=%0d slow=%b hold_test=%b",
                                 target,pace,slow,test_hold);
                        res_n = 0;
                        reply_free = 0;
                        reply_writable = 0;
                        return;
                    end
                    pass++;
                    steps = 0;
                    folds = 0;
                    reads = 0;
                end
                if (pass > 0) begin
                    steps++;
                    if (cpu_fold) folds++;
                    if (dut.vpa && dut.vda) begin
                        preloaded = offset == 0 || offset == 5 || offset == 10;
                        if (pass == 1 && preloaded && !dut.free_hit)
                            $fatal(1,"GS opcode preload missed at %h",dut.a);
                        expected_fold = !pace && !slow && !(test_hold && pass == 2) &&
                            (preloaded || offset == 12) &&
                            ((pass == 1) ? (!rom && preloaded) : !(remap && pass == 3)) &&
                            !(cfff && offset == 10);
                        // The preceding load may leave no early lookahead
                        // for lane three. Check the address either way.
                        if (offset == 3) begin
                            if (cpu_fold && (pace || slow || (test_hold && pass == 2) ||
                                (rom && (pass == 1 || (remap && pass == 3)))))
                                $fatal(1,"unsafe GS cross-word fold at %h",dut.a);
                        end else if (cpu_fold !== expected_fold)
                            $fatal(1,"GS fold=%b expected=%b at %h pass %d pace=%d slow=%b",
                                   cpu_fold,expected_fold,dut.a,pass,pace,slow);
                    end else if (cpu_fold) $fatal(1,"GS folded outside opcode fetch");
                    if (!dut.vpa && dut.vda && dut.rw) begin
                        if (dut.a !== 24'h88 + reads + (gs_map.rombank ? 4 : 0))
                            $fatal(1,"GS wrong operand at %h on pass %d",dut.a,pass);
                        reads++;
                    end
                end
            end
            if (req_valid) begin
                if (!req_respond || req_line) $fatal(1,"unexpected GS request at %h",req_addr);
                reply_data = req_addr == 24'h00FFFD ? 8'h10 : 8'h00;
                if (req_rw && rom && req_addr >= target && req_addr <= target + 16) begin
                    offset = req_addr - target;
                    reply_data = code[offset];
                    if (gs_map.rombank && (offset == 1 || offset == 4 || offset == 6 || offset == 11))
                        reply_data += 4;
                    reply_fill = 1;
                    if (req_addr == 24'h00CFFF) begin
                        releases++;
                        gs_map.intc8rom = 0;
                    end
                end else if (!req_rw && req_active) begin
                    if (req_addr != 24'h00C030 || req_wdata !== (gs_map.rombank ? 8'h88 : 8'h44))
                        $fatal(1,"GS wrong store at %h=%h",req_addr,req_wdata);
                    markers++;
                    // Keep local hits live and assert the disk/stop hold
                    // for one warm pass. Folding must resume on pass 3.
                    gs_fold_hold = test_hold && markers == 1;
                    // Change the ROM translation on an ordered reply.
                    // Re-arm the slot latch before the next CFFF fetch.
                    if (remap && markers == 2) gs_map.rombank = 1;
                    if (cfff) gs_map.intc8rom = 1;
                end
                req_pop = 1;
                reply_valid = 1;
            end
        end
        $fatal(1,"GS fold loop timed out at %h pass %d",dut.a,pass);
    endtask

    // AD is the last byte in one word. Its operand starts the next.
    // Prime AD first. On GS ROM also prime the high operand byte but
    // leave the low byte invalid, despite the matching next-word tag.
    task automatic cross_word_loop(input bit gs, input logic [23:0] target,
                                   input bit patch = 0, input bit lock = 0, input bit notice = 0);
        logic [7:0] code [0:11];
        logic [7:0] operand;
        bit rom, remap, eligible, change_operand;
        int pass, steps, folds, markers, ticks, cycles, offset, hits;
        gs_test = gs;
        gs_fold_hold = !gs;
        rom = gs && (target[23:16] == 8'hFE || target[15:12] == 13);
        remap = rom && target[23:16] == 0;
        change_operand = !patch && (!gs || target < 24'h00C000 || remap);
        eligible = target >= 24'h000200 && target[7:0] != 8'hFC &&
                   target[15:12] != 12;
        cycles = (patch ? 15 : 17) + (target[7:0] + 9'd11 >= 256);
        gs_map = '0;
        gs_map.enabled = gs;
        gs_map.rdrom = 1;
        gs_map.intcxrom = target == 24'h00CFFC;
        shadow[0] = {target + 24'd3, 8'hAF};
        shadow[1] = {rom ? target + 24'd5 : 24'h000089, 8'hAF};
        shadow[2] = {target, 8'h5C};
        shadow[34] = 32'h00008889;
        code = '{8'hEA,8'hEA,8'hEA, // NOPs or STA into the following operand
                 8'hAD,8'h88,8'h00, // LDA $0088
                 8'h8D,8'h30,8'hC0, // STA $C030 reports the load
                 8'h80,8'hF5,8'hEA};
        if (patch) {code[2],code[1],code[0]} = {target[15:0] + 16'd4, 8'h8D};
        // The BFFF test continues into I/O, outside the shadow.
        foreach (code[i]) if (target[11:0] + i < 4096)
            shadow[target[11:2]+i/4][8*(i%4) +: 8] = code[i];
        pass = 0;
        markers = 0;
        hits = 0;
        ticks = 0;
        pace_clocks = 0;
        req_pop = 0;
        reply_valid = 0;
        reply_fill = 0;
        reply_writable = 0;
        repeat (5) @(negedge clk);
        permit = 1;
        reply_free = 1;
        res_n = 1;
        repeat (6000) begin
            @(negedge clk);
            req_pop = 0;
            reply_valid = 0;
            invalidate = 0;
            if (ready && cpu_advance) begin
                if (dut.vpa && dut.vda && dut.a == target) begin
                    if (pass > 0 && (steps + folds != cycles || markers != pass))
                        $fatal(1,"cross-word %h pass %d: %d advances %d folds %d stores",
                               target,pass,steps,folds,markers);
                    if (pass == 4) begin
                        if (eligible && !patch && !hits)
                            $fatal(1,"no warm cross-word fold at %h GS=%b",target,gs);
                        $display("PASS cross-word %h GS=%b patch=%b lock=%b notice=%b folds=%0d",
                                 target,gs,patch,lock,notice,hits);
                        res_n = 0;
                        reply_free = 0;
                        return;
                    end
                    pass++;
                    steps = 0;
                    folds = 0;
                    operand = (patch ? !(pass%2) : change_operand && pass > 2) ? 8'h89 : 8'h88;
                end
                if (pass > 0) begin
                    steps++;
                    if (cpu_fold) folds++;
                    // Queue a notice on the final NOP's idle cycle.
                    // AD may still hit, but its new operand must be read.
                    if (notice && pass == 3 && dut.free_idle && dut.pc == target[15:0]+3) begin
                        code[4] = 8'h89;
                        shadow[target[11:2]+1][7:0] = 8'h89;
                        invalidate = 1;
                    end
                    if (dut.vpa && dut.vda && dut.a == target + 3) begin
                        if (pass == 1 && eligible && !dut.free_hit)
                            $fatal(1,"cross-word opcode preload missed at %h",dut.a);
                        if (notice && pass == 3 && !(dut.free_hit && dut.notice_now))
                            $fatal(1,"missed simultaneous notice at %h",dut.a);
                        if (cpu_fold) begin
                            hits++;
                            if (!eligible || !permit || pass == 1 || (change_operand && pass == 3) ||
                                dut.l0_next !== operand || !dut.free_hit)
                                $fatal(1,"bad cross-word fold %h operand=%h pass=%d",
                                       dut.a,dut.l0_next,pass);
                        end
                    end
                    if (dut.vda && !dut.vpa && dut.rw && dut.a !== {16'd0,operand})
                        $fatal(1,"cross-word load used stale operand at %h pass %d",dut.a,pass);
                end
            end
            if (req_valid) begin
                req_pop = 1;
                ticks += req_ticks;
                if (pass && !req_rw && req_active && req_vda) begin
                    if (req_addr == 24'h00C030) begin
                        if (req_wdata !== (operand ^ 8'd1))
                            $fatal(1,"cross-word result %h pass %d",req_wdata,pass);
                        if (!gs && markers && ticks != cycles)
                            $fatal(1,"//e reported %d ticks, expected %d",ticks,cycles);
                        ticks = 0;
                        markers++;
                        permit = !(lock && markers == 1);
                        // On the third pass force a fresh operand after
                        // either a ROMBANK change or an invalidation.
                        if (change_operand && !notice && markers == 2) begin
                            gs_map.rombank = remap;
                            invalidate = !remap;
                            code[4] = 8'h89;
                            if (target[11:0] != 12'hFFC) shadow[target[11:2]+1][7:0] = 8'h89;
                        end
                    end else if (!gs && patch && req_addr == target + 4)
                        code[4] = req_wdata;
                    else $fatal(1,"unexpected cross-word store %h",req_addr);
                end
                if (req_respond) begin
                    reply_valid = 1;
                    reply_free = permit;
                    reply_writable = !gs && req_addr[15:12] < 12;
                    reply_fill = req_rw && (req_addr[15:12] != 12 ||
                                           (gs && globals::gs_rom_alias(gs_map,req_addr,1'b1)));
                    reply_word = shadow[req_addr[11:2]];
                    if (req_addr >= target && req_addr < target + 12) begin
                        offset = (req_addr - target) & ~3;
                        reply_word = {code[offset+3],code[offset+2],code[offset+1],code[offset]};
                    end
                    if (req_addr[23:2] == 22'h003FFF) reply_word = 32'h00001000;
                    reply_data = reply_word[8*req_addr[1:0] +: 8];
                end
            end
        end
        $fatal(1,"cross-word timeout at %h GS=%b pass=%d",dut.a,gs,pass);
    endtask

    // A notice can coincide with a local cache cycle. It must never
    // supply a byte to a waiting CPU or a word to the cache.
    int notices = 0, notices_waiting = 0;
    always @(posedge clk) begin
        if (dut.crst_n && dut.notice_now) begin
            notices++;
            if (dut.sent_q)
                notices_waiting++;
            if ({dut.flush, dut.msg_pop, dut.reply_now, dut.fill_write,
                 dut.sent_q && dut.ce} !== 5'b11000)
                $fatal(1, "Invalidation notice changed CPU or cache data");
        end
    end

    // Memory image: a hash of the address until written. $Cxxx and
    // $D000-$FFFF of bank zero ignore writes. WAI and STP read as NOP.
    int unsigned salt = 1;
    function automatic logic [7:0] image(input logic [23:0] address);
        int unsigned h;
        h = (address ^ salt) * 32'h9E3779B1;
        h = (h ^ (h >> 15)) * 32'h85EBCA77;
        h = h ^ (h >> 13);
        image = h[7:0];
        if (image == 8'hCB || image == 8'hDB)
            image = 8'hEA;
    endfunction
    function automatic bit fixed(input logic [23:0] address);
        return address[23:16] == 8'h00 && address[15:12] >= 4'hC;
    endfunction

    // A posted store changes the CPU view before the external queue
    // drains. Check every bypassed byte against that view, including the
    // first byte of the following word and the target of a taken branch.
    logic [7:0] cpu_mem [int unsigned];
    wire [23:0] operand_addr = dut.a + 24'd1;
    int stream_reads, next_words, cross_reads;
    always @(posedge clk) if (ready && cpu_fold && dut.a[1:0] == 3) begin
        if (!dut.cross_ok || !dut.free_hit || dut.cross_source_q !== dut.a[23:2] ||
            dut.a[7:0] == 8'hFF || !dut.pace_off || dut.notice_now)
            $fatal(1,"unsafe cross-word operand at %h",dut.a);
        if (random_test) begin
            cross_reads++;
            if (dut.l0_next !== (cpu_mem.exists(operand_addr) ? cpu_mem[operand_addr] : image(operand_addr)))
                $fatal(1,"wrong cross-word operand at %h",operand_addr);
        end
    end
    always @(posedge clk) if (random_test && dut.crst_n && dut.ce) begin
        if (dut.is_store && !fixed(dut.a))
            cpu_mem[dut.a] = dut.wdata;
        if (dut.free_hit && dut.stream) begin
            stream_reads++;
            if (dut.a !== {dut.pbr, dut.pc} ||
                dut.l0_byte !== (cpu_mem.exists(dut.a) ? cpu_mem[dut.a] : image(dut.a)))
                $fatal(1, "Wrong stream byte at %h", dut.a);
            if (dut.take_ahead && dut.ahead_hit) next_words++;
        end
        if ((dut.store_write || dut.drop_write || dut.fill_write) &&
            {dut.low_q, dut.rom_read_q, dut.write_lane_q} !==
            {dut.low, dut.rom_read, dut.a[1:0]})
            $fatal(1, "Write target changed at %h", dut.a);
    end

    logic [7:0] dut_mem [int unsigned];
    logic [7:0] ref_mem [int unsigned];
    function automatic logic [7:0] dut_read(input logic [23:0] address);
        return dut_mem.exists(address) ? dut_mem[address] : image(address);
    endfunction
    function automatic logic [7:0] ref_read(input logic [23:0] address);
        return ref_mem.exists(address) ? ref_mem[address] : image(address);
    endfunction

    // Reference CPU, one cycle per clock.
    logic ref_rst_n = 0;
    wire [23:0] ref_a;
    wire [7:0] ref_d;
    wire ref_rw, ref_vda, ref_vpa;
    wire [7:0] ref_in = ref_read(ref_a);
    P65C816 #(.SPLIT_READ(1)) reference_cpu (
        .CLK(clk), .RST_N(ref_rst_n), .CE(1'b1), .RDY_IN(1'b1),
        .NMI_N(1'b1), .IRQ_N(1'b1), .ABORT_N(1'b1),
        .D_IN(ref_in), .DIN_L0(ref_in), .DIN_OTHER(ref_in), .DIN_USE_L0(1'b1),
        .OPND_L0(8'd0), .OPND_OTHER(8'd0), .OPND_VALID_L0(1'b0), .OPND_VALID_OTHER(1'b0),
        .FOLD_ADDRESS(), .ADDRESS_READY(), .D_OUT(ref_d), .A_OUT(ref_a), .WE(ref_rw),
        .VPA(ref_vpa), .VDA(ref_vda), .MLB(), .VPB(), .RDY_OUT(), .I_FLAG(),
        .DEBUG_PC(), .BUS_ACTIVE()
    );
    logic [31:0] ref_stores [$];
    always @(posedge clk) begin
        if (ref_rst_n && !ref_rw && ref_vda) begin
            ref_stores.push_back({ref_a, ref_d});
            if (!fixed(ref_a))
                ref_mem[ref_a] = ref_d;
        end
    end

    // Controller model.
    integer stores = 0, replies = 0, fills = 0, posted = 0, ticks = 0, failures = 0;
    logic [31:0] expected;
    bit free_mode = 0;
    task automatic serve;
        logic [23:0] address;
        logic [23:0] base;
        bit cacheable;
        repeat ($urandom_range(0, 3)) @(posedge clk);
        address = req_addr;
        ticks += req_ticks;
        if (req_ticks == 0) begin
            $display("FAIL: request with no ticks");
            failures++;
        end
        if (req_active && !req_rw && req_vda) begin
            stores++;
            if (!req_respond)
                posted++;
            if (ref_stores.size() == 0) begin
                // The reference may not have reached this store yet.
                while (ref_stores.size() == 0) @(posedge clk);
                @(posedge clk);
            end
            expected = ref_stores.pop_front();
            if (expected !== {address, req_wdata}) begin
                if (failures < 10)
                    $display("FAIL: store %0d was %06h=%02h, reference %06h=%02h",
                             stores, address, req_wdata, expected[31:8], expected[7:0]);
                failures++;
            end
            if (!fixed(address))
                dut_mem[address] = req_wdata;
        end
        cacheable = address[23:16] == 0 && address[15:12] != 4'hC;
        base = {address[23:2], 2'b00};
        #0.1;
        req_pop = 1;
        if (req_respond) begin
            replies++;
            reply_valid = 1;
            reply_data = dut_read(address);
            reply_fill = cacheable && req_rw && ($urandom_range(0, 3) != 0);
            reply_word = {dut_read(base + 3), dut_read(base + 2), dut_read(base + 1), dut_read(base)};
            reply_writable = !fixed(address) && ($urandom_range(0, 3) != 0);
            reply_free = free_mode;
            if (reply_fill)
                fills++;
        end
        @(posedge clk);
        #0.1;
        req_pop = 0;
        reply_valid = 0;
    endtask

    always @(posedge clk) if (random_test) begin
        invalidate <= ($urandom_range(0, 399) == 0);
        if ($urandom_range(0, 999) == 0) begin
            free_mode = !free_mode;
        end
        permit <= free_mode && ($urandom_range(0, 1999) != 0);
    end

    // Guest cycles against the time the speed setting allows for them.
    // Account for sixteen clocks of saved credit after startup.
    longint pace_elapsed, pace_spent, pace_peak;
    int pace_settle, paced_runs, pace_failures;
    always @(posedge clk) begin
        if (!res_n) begin
            pace_settle <= 0;
            pace_elapsed <= 0;
            pace_spent <= 0;
            pace_peak <= 0;
        end else if (pace_settle < 64) begin
            pace_settle <= pace_settle + 1;
        end else if (pace_clocks != 0) begin
            pace_elapsed <= pace_elapsed + 1;
            if (dut.ce)
                pace_spent <= pace_spent + longint'(pace_clocks);
            // The most time ever in hand, against the time in hand now.
            if (pace_elapsed - pace_spent > pace_peak)
                pace_peak <= pace_elapsed - pace_spent;
            if (pace_peak - (pace_elapsed - pace_spent) > longint'(16 + int'(pace_clocks) + 1)) begin
                if (pace_failures < 5)
                    $display("FAIL: CPU ahead of its speed at %0t (pace %0d)", $time, pace_clocks);
                pace_failures <= pace_failures + 1;
            end
        end
    end

    initial begin
        gs_posts(0);
        gs_posts(1);
        gs_fold_loop(24'h001800,0,0);
        gs_fold_loop(24'hFE9200,0,0);
        gs_fold_loop(24'h00D100,0,0);
        gs_fold_loop(24'h00CFF4,0,0);
        gs_fold_loop(24'hFECFF4,0,0);
        gs_fold_loop(24'h001800,5,0);
        gs_fold_loop(24'hFE9200,0,1);
        gs_fold_loop(24'h001800,0,0,1);
        gs_fold_loop(24'hFE9200,0,0,1);
        cross_word_loop(1,24'hFE9200);
        cross_word_loop(1,24'h00D100);
        cross_word_loop(1,24'hFE92FC);
        cross_word_loop(1,24'h00C07C);
        cross_word_loop(1,24'h00CFFC);
        for (int mode = 1; mode >= 0; mode--) begin
            cross_word_loop(mode,24'h001800);
            cross_word_loop(mode,24'h001800,1);
            cross_word_loop(mode,24'h001800,0,1);
            cross_word_loop(mode,24'h001800,0,0,1);
            cross_word_loop(mode,24'h000140);
            cross_word_loop(mode,24'h00BFFC);
        end
        cross_word_loop(0,24'h00D100);
        gs_test=0;
        random_test=1;
        for (int run = 0; run < 60; run++) begin
            salt = $urandom;
            res_n = 0;
            case (run % 8)
                0: pace_clocks = 0;
                1: pace_clocks = 4;
                2: pace_clocks = 5;
                3: pace_clocks = 9;
                4: pace_clocks = 15;
                5: pace_clocks = 19;
                6: pace_clocks = 47;
                default: pace_clocks = 130;
            endcase
            if (pace_clocks != 0)
                paced_runs++;
            ref_rst_n = 0;
            dut_mem.delete();
            cpu_mem.delete();
            ref_mem.delete();
            ref_stores.delete();
            repeat (8) @(posedge clk);
            #0.1;
            res_n = 1;
            @(posedge clk);
            #0.1;
            ref_rst_n = 1;
            fork : run_window
                forever begin
                    @(posedge clk);
                    if (req_valid)
                        serve();
                end
                #400us;
            join_any
            disable run_window;
            #0.1;
            req_pop = 0;
            reply_valid = 0;
        end
        $display("island: %0d stores (%0d posted), %0d replies, %0d fills, %0d ticks, %0d failures",
                 stores, posted, replies, fills, ticks, failures);
        $display("island: %0d notices, %0d while awaiting reply", notices, notices_waiting);
        $display("island: %0d stream reads, %0d next words", stream_reads, next_words);
        $display("island: %0d random cross-word operands",cross_reads);
        if (stream_reads > 0 && next_words > 0 && failures == 0 && pace_failures == 0 && paced_runs > 40 && notices_waiting > 0 &&
            stores > 10000 && posted > 1000 && fills > 1000)
            $display("VTW ACC ISLAND PASS");
        else
            $display("VTW ACC ISLAND FAIL");
        $finish;
    end
endmodule
