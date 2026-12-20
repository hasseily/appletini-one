`timescale 1ns/1ps

// Execute the GS boot through the production FPGA pins. This motherboard
// fixture advances PHI0 per CPU step and models the GS register values.
module tb_slot7_cpu_pads;
    tb_slot7_pads #(.RUN_MATRIX(0)) host();
    logic cpu_reset = 0, step = 0;
    logic [7:0] memory [65536];
    wire [23:0] address;
    wire [7:0] cpu_out;
    logic [7:0] cpu_in, motherboard_data;
    wire read_cycle, vda, vpa;
    logic [7:0] switch_bits;
    localparam logic [7:0] SWITCH_BASE [0:7] =
        '{8'h5E,8'h56,8'h52,8'h50,8'h0E,8'h0C,8'h0A,8'h00};
    wire [7:0] captured_switches = {
        host.card.sss.sw_80store, host.card.sss.sw_slotc3rom, host.card.sss.sw_80col,
        host.card.sss.sw_altcharset, host.card.sss.sw_text, host.card.sss.sw_mixed,
        host.card.sss.sw_hires, !host.card.sss.sw_dhires
    };
    int cycles, prompt_writes;
    bit motherboard_drives, fingerprint_seen, state_read_seen, state_write_seen, map_read_seen;
    assign host.data = motherboard_drives ? motherboard_data : 8'hzz;

    P65C816 cpu (
        .CLK(host.clk), .RST_N(cpu_reset), .CE(step), .RDY_IN(1'b1),
        .NMI_N(1'b1), .IRQ_N(1'b1), .ABORT_N(1'b1),
        .D_IN(cpu_in), .D_OUT(cpu_out), .A_OUT(address), .WE(read_cycle),
        .VDA(vda), .VPA(vpa), .RDY_OUT(), .MLB(), .VPB(), .I_FLAG()
    );

    function automatic logic [7:0] host_byte(input logic [15:0] addr);
        case (addr)
            16'hC02E: return 8'h80 + cycles / 130;
            16'hC02F: return {1'((cycles / 65) % 2),
                              7'(cycles % 65 == 0 ? 0 : 63 + cycles % 65)};
            16'hC068: return 8'h10;
            16'hC022: return 8'hEB;
            16'hC029: return 8'h01;
            16'hC02B: return 8'h10;
            16'hC034: return 8'hA6;
            16'hC02D: return 8'h80;
            16'hC018: return {switch_bits[7],7'b0};
            16'hC017: return {switch_bits[6],7'b0};
            16'hC01F: return {switch_bits[5],7'b0};
            16'hC01E: return {switch_bits[4],7'b0};
            16'hC01A: return {switch_bits[3],7'b0};
            16'hC01B: return {switch_bits[2],7'b0};
            16'hC01D: return {switch_bits[1],7'b0};
            16'hC046: return {2'b0,switch_bits[0],5'b0};
            16'hC000,16'hC010: return 0;
            default: return memory[addr];
        endcase
    endfunction

    bit inject_fast, after_release, injected;
    task automatic cpu_cycle;
        logic [15:0] addr;
        bit external_window, fast_register_read, saw_reply;
        addr = address[15:0];
        external_window = (addr >= 'hC700 && addr < 'hD000) ||
                          (addr >= 'hC0F0 && addr < 'hC100);
        // The FPI serves these bank-0 reads on the fast side. Leave a stale
        // C7 address at the connector and deassert /M2SEL throughout.
        fast_register_read = read_cycle && (addr == 'hC068 || addr == 'hC02D);
        host.phi0 = 0; host.address = fast_register_read ? 16'hC705 : addr;
        host.rw = read_cycle; host.write_data = cpu_out; host.pin39 = fast_register_read;
        motherboard_data = host_byte(addr);
        motherboard_drives = read_cycle && !external_window && !fast_register_read;
        if (addr == 'hCFFF) after_release = 1;
        // Fast stack writes before host ID leave the last slot address on
        // the connector without asserting either M2SEL or IOSEL.
        host.local_selects = 1;
        if (inject_fast && after_release && !host.card.machine_identity_reported &&
            !read_cycle && addr[15:8] == 1) begin
            host.address = 16'hC713;
            host.pin39 = 1;
            host.local_selects = 0;
            injected = 1;
        end
        repeat (65) @(negedge host.clk);
        host.phi0 = 1; saw_reply = 0; cpu_in = motherboard_data;
        repeat (65) begin
            @(negedge host.clk);
            if (host.dir_a || !host.b1_dma_n || !host.b1_inh_n)
                $fatal(1, "GS physical master at %h", addr);
            if (host.dir_d) begin
                if (!read_cycle || !external_window || host.main_oe !== host.board_b1)
                    $fatal(1, "unexpected GS reply at %h", addr);
                cpu_in = host.data;
                saw_reply = 1;
            end
        end
        if (external_window && read_cycle && (vda || vpa) &&
            addr != 'hCFFF && !saw_reply)
            $fatal(1, "missing CPU read B1=%b addr=%h id=%h cycle=%0d",
                   host.board_b1,addr,host.card.boot_menu_machine_id,cycles);
        if (addr == 'hC705 && saw_reply && cpu_in == 'h03) fingerprint_seen = 1;
        if (vda && fast_register_read && addr == 'hC068) state_read_seen = 1;
        if (vda && fast_register_read && addr == 'hC02D) map_read_seen = 1;
        if (vda && !read_cycle && addr == 'hC068) begin
            if (!state_read_seen || cpu_out !== host_byte(addr))
                $fatal(1, "GS State replay differs from the fast-side read");
            state_write_seen = 1;
        end
        if (!read_cycle && vda && !external_window && addr < 'hC000) begin
            memory[addr] = cpu_out;
            if (addr >= 'h07E7 && addr <= 'h07F1) prompt_writes++;
        end
        if (!read_cycle && vda && addr == 'hC0F0 && cpu_out == 'h28 &&
            captured_switches !== switch_bits)
            $fatal(1, "GS soft switches after seed %h expected %h",captured_switches,switch_bits);
        step = 1; @(negedge host.clk); step = 0;
        cycles++;
    endtask

    task automatic boot(input bit b1, input logic [2:0] slot);
        motherboard_drives = 0; cpu_reset = 0; host.reset_n = 0;
        host.connector = slot; host.phi0 = 0;
        // Exercise the real ROM under a foreign master as well as native cycles.
        host.foreign_dma = (slot == 3) && !inject_fast;
        after_release = 0; injected = 0;
        host.incoming_grant = !host.foreign_dma;
        host.common = '0; host.ctrl.awvalid = 0; host.sp.awvalid = 0;
        host.menu.awvalid = 0; host.dma.awvalid = 0; host.mouse.awvalid = 0;
        host.disk.awvalid = 0; host.appli.awvalid = 0; host.pct.awvalid = 0;
        repeat (8) @(negedge host.clk);
        host.reset_n = 1;
        host.config_write(b1 ? 32'hB01D0004 : 32'hB01D0007);
        host.control_write(3,3);
        repeat (8) host.cycle(0,1,0,0);
        // Before host ID, a stale fast-bus address can corrupt the FPGA copy.
        // Leave the GS's registers alone and put each observed switch in the
        // opposite state. The running ROM must repair all eight observations.
        switch_bits = b1 ? 'hAA : 'h55;
        host.pin39 = 1;
        foreach (SWITCH_BASE[i])
            host.write_byte(16'hC000 + SWITCH_BASE[i] + !switch_bits[i], 0);
        if (captured_switches !== ~switch_bits) $fatal(1, "pre-report mismatch setup");
        // Start with a slot-ROM probe and jump to C700 as the scanner does.
        memory['hFFFC] = 0; memory['hFFFD] = 'h10;
        memory['h1000] = 'hAD; memory['h1001] = 'h05; memory['h1002] = 'hC7;
        memory['h1003] = 'h4C; memory['h1004] = 0; memory['h1005] = 'hC7;
        cycles = 0; prompt_writes = 0; fingerprint_seen = 0;
        state_read_seen = 0; state_write_seen = 0; map_read_seen = 0;
        step = 1; repeat (8) @(negedge host.clk); step = 0;
        cpu_reset = 1;
        while (cycles < 3000 && prompt_writes < 11) cpu_cycle();
        if (inject_fast && !injected) $fatal(1, "Missing fast stack cycle");
        if (prompt_writes != 11 || !fingerprint_seen || !state_write_seen || !map_read_seen ||
            host.card.boot_menu_machine_id !== 4 || host.card.boot_menu_iigs_policy_fault ||
            !host.card.iigs_live_mask_valid || host.card.iigs_live_mask !== 'h80 ||
            !host.card.sss.sw_ramwrt || !host.card.native_gs_active ||
            !host.card.native_gs_phase_locked ||
            {host.card.native_gs_c022,host.card.native_gs_c029,
             host.card.native_gs_c02b,host.card.native_gs_border} !== 28'hEB01106)
            $fatal(1, "GS boot B1=%b slot=%d addr=%h id=%d map=%h prompt=%d",
                   b1,slot,address,host.card.boot_menu_machine_id,
                   host.card.iigs_live_mask,prompt_writes);
    endtask
    initial begin
        boot(0,3); boot(1,3); boot(0,7); boot(1,7);
        inject_fast = 1;
        boot(1,3); boot(1,7);
        $display("PASS P65C816 booted through physical A3 and B1 pads in slots 3 and 7");
        $finish;
    end
endmodule
