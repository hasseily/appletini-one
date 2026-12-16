`timescale 1ns / 1ps
// Exercise the card through its public bus and PS ports. Export each bank
// as seen on the bus for execution in the py65 ROM regression.
module tb_smartport_native_pio;
    logic clk = 0, rstn = 0, native = 1;
    always #3.75 clk = ~clk;
    globals::AppleBus_read ab;
    globals::AppleBus_write result;
    globals::SoftSwitchState sss;
    globals::AxiSimple_common ps;
    AxiSimple_if axi();
    logic wr = 0;
    assign axi.awvalid = wr;
    smartport_card dut (
        .clk(clk), .rstn(rstn), .ab_read(ab), .native_enable(native),
        .apple_bus_visible(1'b1), .overlay_bus_visible(1'b0),
        .apple_write_visible(1'b1),
        .sss(sss), .slot_assign(3'd7), .board_model(8'h10),
        .as_common(ps), .as_client(axi), .ab_write(result),
        .overlay_capture_drop(1'b0), .overlay_canvas_shr_active(1'b0),
        .vtw_valid(1'b0), .vtw_target(3'd0), .vtw_addr(11'd0),
        .vtw_rw(1'b1), .vtw_wdata(8'd0), .vtw_sss_snapshot(23'd0)
    );
    int fd, kind;
    logic [15:0] base;
    logic [511:0] used;
    logic [7:0] value;
    function automatic logic [7:0] pattern(input int idx);
        case (kind)
            0: return (idx * 73 + idx / 256) & 255;
            1: return 8'h8D;
            default: return idx < 340 ? 8'h00 : (idx - 339);
        endcase
    endfunction
    always @(posedge clk) if (rstn && (result.assert_dma || result.assert_rdy ||
             result.wr_addr_rw_en || result.wr_dma_data_en || dut.dma_start))
        $fatal(1, "Native transfer claimed the bus");

    task automatic host(input int regno, input int v);
        ps.awaddr = regno;
        ps.wdata = v;
        wr = 1;
        @(negedge clk);
        wr = 0;
        @(negedge clk);
    endtask
    task automatic cycle(input logic [15:0] a, input bit rd, input logic [7:0] d);
        ab.addr = a;
        ab.rw = rd;
        ab.addr_en = 1;
        @(negedge clk);
        ab.addr_en = 0;
        ab.serve_en = 1;
        @(negedge clk);
        ab.serve_en = 0;
        @(negedge clk);
        if (rd && a >= 16'hC700 && a < 16'hCFFF) begin
            if (result.wr_data_en !== 1) $fatal(1, "No reply at %h", a);
            value = result.wr_data;
        end else if (result.wr_data_en !== 0) $fatal(1, "Unexpected drive at %h", a);
        ab.data = d;
        ab.data_en = 1;
        @(negedge clk);
        ab.data_en = 0;
        ab.data = ~d;
        repeat (3) @(negedge clk);
    endtask
    task automatic check_reg(input int a, input int mask, input int want);
        cycle(a, 1, 0);
        if ((value & mask) !== want)
            $fatal(1, "At %h got %h wanted %h mask %h state %d in %d out %d",
                   a, value, want, mask, dut.pio.state, dut.in_count_q, dut.out_count_q);
    endtask
    task automatic header(input bit reading, input bit smart);
        cycle('hCFF0, 0, reading ? 1 : 2);
        cycle('hCFF0, 0, smart ? 3 : 'h70);
        if (smart) cycle('hCFF0, 0, 1);
        cycle('hCFF0, 0, base[7:0]);
        cycle('hCFF0, 0, base[15:8]);
        cycle('hCFF0, 0, 37);
        cycle('hCFF0, 0, 0);
        if (smart) repeat (3) cycle('hCFF0, 0, 0);
    endtask
    task automatic response(input bit smart, input int n, input int err);
        cycle('hCFF1, 0, smart ? 2 : 1);
        host(3, 4);
        while (dut.in_count_q != 0) host(3, 1);
        host(2, err);
        for (int i = 0; i < n; i++) host(2, pattern(i));
        host(3, 'h1A);
        check_reg('hCFF1, 'h80, 'h80);
        check_reg('hCFF0, 'hFF, err);
        cycle('hCFF2, 0, 0);
    endtask
    task automatic fetch(input int pc);
        if (pc >= 'hCF00) $fatal(1, "Bank overflow");
        cycle(pc, 1, 0);
        $fwrite(fd, "%02x", value);
    endtask
    task automatic transfer(input bit reading, input bit smart, input bit drop);
        int pc, addr, idx, num, loads;
        logic [7:0] acc;
        header(reading, smart);
        if (reading) response(smart, 512, 0);
        repeat (reading ? 3700 : 1800) @(negedge clk);
        check_reg('hCFF1, 'h0C, reading ? 8 : 4);
        used = 0;
        num = 0;
        loads = 0;
        for (int b = 0; b < (reading ? 3 : 2); b++) begin
            cycle('hCFF8, 0, 0);
            repeat (2) check_reg('hCFF8, 'hFF, 0);
            pc = 'hCB80;
            forever begin
                fetch(pc); pc++;
                if (value == 'h60) break;
                if (reading && value == 'hA9) begin
                    fetch(pc); pc++;
                    acc = value;
                    loads++;
                end else begin
                    if (value !== (reading ? 8'h8D : 8'hAD)) $fatal(1, "Opcode %h at %h", value, pc-1);
                    fetch(pc); pc++;
                    addr = value;
                    fetch(pc); pc++;
                    addr += value * 256;
                    idx = addr - base;
                    if (idx < 0 || idx >= 512 || used[idx]) $fatal(1, "Bad address %h", addr);
                    used[idx] = 1;
                    if (reading) begin
                        if (acc !== pattern(idx)) $fatal(1, "Data at %h", addr);
                        cycle(addr, 0, acc);
                    end else begin
                        if (num != idx) $fatal(1, "Out of order load");
                        ab.rdy = !(drop && num == 175);
                        cycle(addr, 1, pattern(idx));
                        ab.rdy = 1;
                    end
                    num++;
                end
            end
            $fwrite(fd, "\n");
        end
        if (!(&used) || num != 512 || (reading && loads != (kind == 0 ? 256 : kind == 1 ? 1 : 173)))
            $fatal(1, "Coverage %d loads %d", num, loads);
        if (dut.in_count_q != (reading ? 0 : smart ? 10 : 6) ||
            dut.out_count_q != (reading ? 512 : 0)) $fatal(1, "Early commit");
        cycle('hCFF8, 0, 0);
        check_reg('hCFF8, 'hFF, !drop);
        check_reg('hCB80, 'hFF, 'h60);
        if (reading) begin
            if (dut.out_count_q != 0) $fatal(1, "Read commit failed");
        end else begin
            if (drop) begin
                if (dut.in_count_q != (smart ? 10 : 6)) $fatal(1, "Partial commit");
                for (int i = 0; i < 512; i++) cycle('hCFF0, 0, pattern(i));
            end
            if (dut.in_count_q != (smart ? 522 : 518)) $fatal(1, "Write commit failed");
            cycle('hCFF1, 0, smart ? 2 : 1);
            repeat (smart ? 10 : 6) host(3, 1);
            for (int i = 0; i < 512; i++) begin
                if (dut.in_head !== pattern(i)) $fatal(1, "Write byte %d got %h", i, dut.in_head);
                host(3, 1);
            end
            host(3, 'h1A);
        end
    endtask

    // Run both public entry points against the real card at one CPU
    // cycle per 130 fabric clocks. The PS fixture replies between cycles,
    // so these counts exclude ARM and disk service time.
    logic cpu_load = 0, cpu_ce = 0, rw, sync;
    logic [15:0] address;
    logic [7:0] din, dout, status, acc_out, stack;
    logic [7:0] ram [0:65535];
    w65c02_core #(.DEBUG_STATE_LOAD(1)) cpu (
        .clk(clk), .reset_n(rstn), .enable(cpu_ce), .ready(1'b1), .turbo(1'b0),
        .irq_n(1'b1), .nmi_n(1'b1), .so_n(1'b1), .data_in(din),
        .addr(address), .data_out(dout), .rwb(rw), .sync(sync),
        .debug_load(cpu_load), .debug_pc_in(16'h0800), .debug_s_in(8'hEF),
        .debug_a_in(8'd0), .debug_x_in(8'd0), .debug_y_in(8'd0),
        .debug_p_in(8'h20), .debug_a(acc_out), .debug_p(status), .debug_s(stack)
    );

    task automatic cpu_block(input bit reading, input bit smart, input bit drop);
        int ticks, steps, sent, prefix_len, count;
        logic [15:0] args;
        logic [7:0] cmd;
        bit skipped;
        ab.res = 0;
        cpu_load = 1;
        repeat (4) @(negedge clk);
        ab.res = 1;
        cpu_load = 0;
        sss.slot_access = 1;
        sss.io_select = 0;
        base = 16'h42F1;
        kind = 0;
        cmd = reading ? 1 : 2;
        ram['h800] = 'h20;
        ram['h801] = smart ? 'h0D : 'h0A;
        ram['h802] = 'hC7;
        ram['h803] = cmd;
        ram['h804] = 'h20;
        ram['h805] = 'h08;
        ram['h820] = 3;
        ram['h821] = 1;
        ram['h42] = cmd;
        ram['h43] = 'h70;
        args = smart ? 'h822 : 'h44;
        ram[args] = base[7:0];
        ram[args+1] = base[15:8];
        ram[args+2] = 37;
        for (int i=3; i<7; i++) ram[args+i] = 0;
        for (int i=0; i<512; i++) ram[base+i] = reading ? 0 : pattern(i);
        ram[base-1] = 'h55;
        ram[base+512] = 'hAA;
        prefix_len = smart ? 10 : 6;
        ticks = 0;
        steps = 0;
        sent = 0;
        skipped = 0;
        while (!(sync && address == (smart ? 'h806 : 'h803))) begin
            if (ticks > 18000 || ^address === 1'bx) $fatal(1, "CPU stalled at %h", address);
            if (address[15:8] == 8'hC7) sss.io_select[7] = 1;
            if (address == 16'hCFFF) sss.io_select = 0;
            din = ram[address];
            if (drop && !skipped && dut.pio_active && address == base+175) begin
                ab.cycle_valid = 0;
                skipped = 1;
            end
            cycle(address, rw, rw ? din : dout);
            ab.cycle_valid = 1;
            if (rw && address >= 'hC700 && address < 'hCFFF) din = value;
            if (!rw && address < 'hC000) ram[address] = dout;
            if (!rw && address == 'hCFF8) steps++;
            if (!rw && address == 'hCFF0) sent++;
            repeat (122) @(negedge clk);
            if (!rw && address == 'hCFF1) begin
                count = prefix_len + (reading ? 0 : 512);
                if (dut.in_count_q != count || dout != (smart ? 2 : 1))
                    $fatal(1, "Bad CPU command frame");
                host(3, 4);
                for (int i=0; i<count; i++) begin
                    if (i == 0 && dut.in_head !== cmd) $fatal(1, "Wrong command");
                    if (i >= prefix_len && dut.in_head !== pattern(i-prefix_len))
                        $fatal(1, "CPU write mismatch %d", i-prefix_len);
                    host(3, 1);
                end
                host(2, 0);
                if (reading) for (int i=0; i<512; i++) host(2, pattern(i));
                host(3, 'h1A);
            end
            cpu_ce = 1;
            @(negedge clk);
            cpu_ce = 0;
            ticks++;
        end
        if (steps != (reading ? 4 : 3) || sent != prefix_len + (drop && !reading ? 512 : 0))
            $fatal(1, "Unexpected copy path, %d steps %d bytes", steps, sent);
        if (acc_out !== 0 || status[0] !== 0 || status[2] !== 0 || stack !== 8'hEF ||
            dut.in_count_q != 0 || dut.out_count_q != 0 || skipped != drop)
            $fatal(1, "CPU or FIFO state after return");
        for (int i=0; i<512; i++)
            if (ram[base+i] !== pattern(i)) $fatal(1, "CPU data mismatch %d", i);
        if (ram[base-1] !== 'h55 || ram[base+512] !== 'hAA) $fatal(1, "RAM guard");
        $display("65C02 smart=%d read=%d drop=%d cycles=%0d", smart, reading, drop, ticks);
    endtask

    initial begin
        fd = $fopen("banks.txt", "w");
        ab = '0;
        ab.dma = 1;
        ab.rdy = 1;
        ab.res = 1;
        ab.cycle_valid = 1;
        sss = '0;
        sss.io_select[7] = 1;
        ps = '0;
        ps.wstrb = 15;
        repeat (5) @(negedge clk);
        rstn = 1;
        repeat (5) @(negedge clk);
        for (kind = 0; kind < 3; kind++) begin
            base = kind == 0 ? 'h42F1 : kind == 1 ? 'hBE00 : 'h0200;
            transfer(1, kind == 1, 0);
            transfer(0, kind == 1, 0);
        end
        transfer(0, 1, 1);
        for (int i = 0; i < 5; i++) begin
            base = i == 0 ? 'h01FF : i == 1 ? 'hBE01 : 'h3000;
            native = i != 2;
            sss.sw_ramrd = i == 3;
            header(0, 0);
            repeat (1900) @(negedge clk);
            check_reg('hCFF1, 'h0C, i == 4 ? 4 : 0);
            cycle('hCFF8, 0, 0);
            check_reg('hCB80, 'hFF, i == 4 ? 'hAD : 'h60);
            ab.res = 0;
            repeat (3) @(negedge clk);
            ab.res = 1;
            repeat (3) @(negedge clk);
            check_reg('hCB80, 'hFF, 'h60);
        end
        for (int i = 0; i < 2; i++) begin
            header(1, 0);
            response(0, i == 0 ? 511 : 512, i);
            repeat (4000) @(negedge clk);
            check_reg('hCFF1, 'h0C, 0);
            host(3, 4);
        end
        $fclose(fd);
        for (int s = 0; s < 2; s++) begin
            cpu_block(1, s, 0);
            cpu_block(0, s, 0);
        end
        cpu_block(0, 0, 1);
        cpu_block(1, 1, 1);
        $display("NATIVE PIO PASS");
        $finish;
    end
    initial #60000000 $fatal(1, "Timeout");
endmodule
