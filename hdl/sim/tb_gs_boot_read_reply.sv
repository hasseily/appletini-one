`timescale 1ns/1ps
module tb_gs_boot_read_reply;
    logic clk = 0, rstn = 0, start = 0, stop = 0, revoke = 0;
    always #3.75 clk = !clk;
    logic [3:0] phase = 0;
    logic second_poll = 0;
    logic external_disk = 0;
    wire [31:0] disk_status;
    always @(posedge clk) begin
        phase <= phase + 1'b1;
        if (phase == 10) second_poll <= !second_poll;
    end

    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out;
    logic valid = 0, on_fall, claim, m2sel_n;
    logic [23:0] address = 0;
    logic [7:0] slot_byte, board_byte, rdata;
    logic run, ack, finished;
    logic [31:0] transfers, status;
    typedef enum {GOOD, MISS_TICK, BAD_ADDRESS, BAD_RW, REVOKE, STOP} fault_t;
    fault_t fault = GOOD;
    wire reading = run && bus_out.wr_addr_rw_en && bus_out.wr_rw && bus_out.wr_addr == address[15:0];
    wire data_tick = reading ? (fault != MISS_TICK && phase == (on_fall ? 0 : 14)) : phase == 14;
    wire disk_tick = phase == 12 && fault != MISS_TICK;
    wire sampling = reading && (dut.disk_pending ? disk_tick : data_tick);

    // Both sources and their qualifiers change at the sample and again
    // immediately afterwards. Only values from the same tick may be used.
    always_comb begin
        bus_in = '0;
        bus_in.res = rstn;
        bus_in.phi0 = phase[3];
        bus_in.b1_dma_abort = revoke;
        bus_in.serve_en = phase == 10;
        bus_in.addr = bus_out.wr_addr_rw_en ? bus_out.wr_addr : (second_poll ? 16'hBFD5 : 16'hBFD4);
        if (sampling && fault == BAD_ADDRESS) bus_in.addr = bus_in.addr ^ 16'h0001;
        bus_in.rw = bus_out.wr_rw && !(sampling && fault == BAD_RW);
        bus_in.m2sel = reading && (sampling ? m2sel_n : !m2sel_n);
        bus_in.m2b0 = sampling;
        bus_in.data = sampling ? board_byte : ~board_byte;
    end
    logic [8:0] trace_index = 0;
    logic [1:0] ram_mode = 0;
    logic expect_scc = 0;
    always @(posedge clk) if (run && phase == 12 && bus_out.wr_addr_rw_en &&
                             bus_out.wr_addr == 16'hC039) begin
        if (dut.scc_cycle !== expect_scc || (expect_scc && bus_out.wr_rw && dut.disk_pending))
            $fatal(1, "wrong SCC timing selection at %h", address);
    end
    logic vector_n = 1, program_cycle = 1, rw = 1;
    logic [7:0] wdata;
    logic [7:0] local_byte;
    logic [7:0] low_ram[0:131071];
    int local_accesses;
    always @(posedge clk) if (dut.sh_en && dut.clearing) begin
        for (int lane=0; lane<4; lane++) low_ram[dut.sh_addr+lane] <= 0;
    end else if (dut.sh_en) begin
        local_accesses++;
        if (dut.sh_we) begin
            local_byte <= dut.sh_wdata;
            low_ram[dut.sh_addr] <= dut.sh_wdata;
        end else local_byte <= low_ram[dut.sh_addr];
    end
    apple_gs_boot_master dut (
        .sh_rdata(local_byte),
        .trace_auto(1'b1), .trace_index, .ram_mode,
        .clk, .rstn, .start, .stop, .allowed(1'b1), .bus_in, .data_tick,
        .disk_tick, .disk_data(sampling ? board_byte : ~board_byte), .external_disk, .disk_timing(), .disk_status,
        .slot_reply(sampling ? claim : !claim), .slot_data(sampling ? slot_byte : ~slot_byte),
        .sp_request(1'b0), .sp_copy(1'b0), .sp_finished(1'b0), .sp_write(1'b0),
        .sp_addr(16'd0), .sp_wdata(8'd0), .sp_bank_valid(), .sp_bank(), .sp_grant(),
        .bus_out, .write_cycle(), .write_data(), .valid, .active(1'b1), .rw,
        .vpa(program_cycle), .vda(1'b1), .vector_n, .address, .wdata,
        .run, .ack, .busy(), .finished, .rdata, .status, .last_fetch(), .transfers
    );

    int physical_reads = 0, fills = 0;
    always @(posedge clk) begin
        if (reading && phase == 0) physical_reads++;
        if (dut.cache_fill) fills++;
    end

    task automatic check_fault(input bit disk, input fault_t inject);
        logic [31:0] expected;
        expected = 0;
        if (inject == MISS_TICK || inject == BAD_ADDRESS || inject == BAD_RW)
            expected = {1'b1, disk, 1'b1, 1'b0, inject == MISS_TICK, 1'b0,
                        inject == BAD_ADDRESS, inject == BAD_RW, address};
        if (dut.trace_fault !== expected)
            $fatal(1, "failed request %h expected %h", dut.trace_fault, expected);
    endtask

    task automatic start_master;
        @(negedge clk);
        valid = 0;
        fault = GOOD;
        revoke = 0;
        stop = 0;
        start = 1;
        @(negedge clk);
        start = 0;
        wait (run && !dut.rom_wiping);
        @(negedge clk);
        if (!dut.ram_map.enabled || dut.fast_extended !== (ram_mode == 2))
            $fatal(1,"wrong accelerated RAM map for encoding %d",ram_mode);
    endtask

    task automatic expect_hit(input logic [23:0] addr, input logic [7:0] expected);
        int before_reads;
        @(negedge clk);
        before_reads = physical_reads;
        address = addr;
        board_byte = ~expected;
        valid = 1;
        wait (ack); #1;
        if (physical_reads != before_reads || rdata !== expected)
            $fatal(1,"lost cached byte at %h",addr);
        @(negedge clk); valid = 0;
        @(negedge clk);
    endtask

    task automatic check_read(input logic [23:0] addr, input bit late, claimed, m2_high, cacheable,
                              input fault_t inject = GOOD);
        int reads_before, fills_before;
        logic [31:0] count_before;
        logic [7:0] expected;
        @(negedge clk);
        address = addr;
        on_fall = late;
        claim = claimed;
        m2sel_n = m2_high;
        slot_byte = 8'hA6 ^ addr[7:0];
        board_byte = 8'h39 ^ addr[7:0];
        expected = claimed && !m2_high ? slot_byte : board_byte;
        fault = inject;
        count_before = transfers;
        reads_before = physical_reads;
        fills_before = fills;
        valid = 1;
        wait (reading);
        while (phase != 0) @(negedge clk);
        @(posedge clk); #1;
        if (bus_out.wr_addr !== dut.PARK || physical_reads != reads_before + 1)
            $fatal(1,"read did not park on PHI0 fall at %h",addr);
        if (late && inject != MISS_TICK) begin
            if (ack !== 0 || transfers !== count_before || fills != fills_before)
                $fatal(1,"retired before the coincident sample was registered at %h",addr);
            @(negedge clk);
            revoke = inject == REVOKE;
            stop = inject == STOP;
            @(posedge clk); #1;
        end
        if (inject != GOOD) begin
            valid = 0;
            wait (finished);
            check_fault(0, inject);
            #1;
            if (ack !== 0 || bus_out.assert_dma !== 0 || transfers !== count_before ||
                fills != fills_before || physical_reads != reads_before + 1 ||
                status[7:5] !== (inject == REVOKE ? 3'd4 : inject == STOP ? 3'd0 : 3'd3))
                $fatal(1,"failed/cancelled read retired or wrong status at %h: %h",addr,status);
            return;
        end
        if (ack !== 1 || rdata !== expected || transfers !== count_before + 1 ||
            fills != fills_before + int'(cacheable))
            $fatal(1,"bad read at %h: got %h expected %h (on fall %b)",addr,rdata,expected,late);
        // The request FIFO holds its head through the edge that sees ACK.
        @(posedge clk);
        @(negedge clk); valid = 0;
        @(negedge clk);
        if (ack !== 0) $fatal(1,"duplicate read acknowledgment");
        if (cacheable) begin
            slot_byte = ~slot_byte;
            board_byte = ~board_byte;
            valid = 1;
            wait (ack); #1;
            if (rdata !== expected || transfers !== count_before + 1 ||
                physical_reads != reads_before + 1 || fills != fills_before + 1)
                $fatal(1,"cache did not return the registered byte at %h",addr);
            @(negedge clk); valid = 0;
        end
    endtask

    task automatic check_disk(input bit claimed, input fault_t inject);
        logic [31:0] count_before;
        @(negedge clk);
        address = 24'hE0C0E9;
        on_fall = 0;
        claim = claimed;
        m2sel_n = 0;
        board_byte = 8'hD5;
        slot_byte = 8'hAA;
        fault = inject;
        count_before = transfers;
        valid = 1;
        wait (reading);
        do @(negedge clk); while (phase != 12);
        revoke = inject == REVOKE;
        stop = inject == STOP;
        @(posedge clk); #1;
        if (inject == GOOD) begin
            if (!ack || rdata !== (claimed ? slot_byte : board_byte) ||
                transfers != count_before + 1 || !dut.disk_timing)
                $fatal(1,"wrong early disk reply %h",rdata);
            @(posedge clk); #1;
            if (!dut.trace_write_q || dut.trace_row_q[47:44] !== 4'b1101)
                $fatal(1, "wrong disk pin sample %h",dut.trace_row_q);
            valid = 0;
            do @(negedge clk); while (phase != 0);
            if (!reading || ack) $fatal(1,"early disk release or duplicate ack");
        end else begin
            if (ack) $fatal(1,"bad disk reply accepted");
            wait (finished); #1;
            check_fault(1, inject);
            valid = 0;
            if (ack || bus_out.assert_dma || transfers != count_before ||
                status[7:5] !== (inject == REVOKE ? 3'd4 : inject == STOP ? 3'd0 : 3'd3))
                $fatal(1,"disk fault %d retired or wrong status %h",inject,status);
        end
    endtask

    task automatic write_state(input logic [7:0] data);
        @(negedge clk);
        address = 24'h00C068;
        wdata = data;
        rw = 0;
        valid = 1;
        wait (ack);
        @(posedge clk);
        @(negedge clk);
        valid = 0;
        rw = 1;
        @(negedge clk);
    endtask

    // For stores compare the byte driven on the slot. For reads supply
    // the motherboard byte and compare the guest's reply.
    task automatic check_access(input logic [23:0] addr, input bit is_read,
                                input logic [7:0] data, expected, input bit local_ram = 0);
        int before_local, before_transfers;
        @(negedge clk);
        before_local = local_accesses;
        before_transfers = transfers;
        address = addr;
        program_cycle = 0;
        rw = is_read;
        wdata = data;
        board_byte = data;
        on_fall = 1;
        claim = 0;
        m2sel_n = 1;
        valid = 1;
        wait (ack); #1;
        if (local_ram && (transfers != before_transfers || local_accesses != before_local + 1))
            $fatal(1,"flat RAM access at %h did not stay local",addr);
        if (is_read ? rdata !== expected : (local_ram ? local_byte : dut.write_data) !== expected)
            $fatal(1,"wrong byte at %h rw=%b: slot=%h guest=%h expected=%h",
                   addr,rw,dut.write_data,rdata,expected);
        @(posedge clk);
        @(negedge clk);
        valid = 0;
        rw = 1;
        program_cycle = 1;
        wait (!dut.disk_hold);
        @(negedge clk);
    endtask

    task automatic check_trace;
        // Neither an expansion data read nor a normal LC read is a trigger.
        program_cycle = 0;
        check_read(24'hAAAF40, 0, 0, 0, 0);
        check_read(24'h00FFE6, 0, 0, 0, 0);
        check_read(24'hE1C068, 0, 1, 0, 0);
        if (dut.trace_c068 !== 32'h01000000) $fatal(1,"captured the E1 alias");
        check_read(24'h00C068, 0, 0, 0, 0);
        write_state(8'h0C);
        check_read(24'h00C068, 0, 1, 0, 0);
        write_state(8'h0D);
        program_cycle = 1;
        for (int i=5; i<520; i++) check_read(24'hE10000+i, 0, 0, 0, 0);
        // Repeated hits must not extend the tail. Read back across wrap.
        for (int i=0; i<35; i++) check_read(24'hAAAF40+i, 0, 0, 0, 0);
        if (!dut.trace_frozen || dut.trace_count!=512 || dut.trace_base!=42)
            $fatal(1, "wrong rolling window: count=%d base=%d tail=%d", dut.trace_count, dut.trace_base, dut.trace_tail_q);
        for (int i=0; i<512; i++) begin
            trace_index = (42+i) % 512;
            @(negedge clk);
            if (dut.trace_data[58] !== (i==480) ||
                dut.trace_data[31:8] !== (i<480 ? 24'hE10028+i : 24'hAAAF40+i-480))
                $fatal(1, "wrong trace row %d: %h", i, dut.trace_data);
        end
        check_read(24'h00C068, 0, 0, 0, 0, MISS_TICK);
        if (!dut.trace_frozen || dut.trace_base!=42) $fatal(1,"lost trace on fault");
        if (dut.trace_c068 !== 32'h01030C51) $fatal(1,"lost first C068 pair: %h",dut.trace_c068);

        start_master();
        if (dut.trace_c068 !== 32'h02000000) $fatal(1,"stale C068 pair on restart");
        program_cycle = 0;
        vector_n = 0;
        check_read(24'h00FFFC, 0, 0, 0, 0);
        check_read(24'h00FFE6, 0, 0, 0, 0);
        check_read(24'h00FFE4, 0, 0, 0, 0);
        vector_n = 1;
        program_cycle = 1;
        for (int i=0; i<31; i++) check_read(24'hE00000+i, 0, 0, 0, 0);
        trace_index = 1;
        @(negedge clk);
        if (dut.trace_count!=33 || !dut.trace_frozen || !dut.trace_data[58] ||
            dut.trace_data[31:8]!==24'h00FFE6) $fatal(1,"wrong first vector");
        $display("PASS rolling GS trace: wrap, first opcode/vector, tail, fault and restart");
    endtask

    initial begin
        repeat (4) @(negedge clk);
        rstn = 1;
        start_master();
        check_trace();
        for (int late = 0; late <= 1; late++) begin
            check_read(24'hE0C700, late, 1, 0, 0); // slot
            check_read(24'hE0C701, late, 0, 0, 0); // no card claimed the read
            check_read(24'hFE2800 + late, late, 1, 1, 1); // /M2SEL rejects the reply
        end
        $display("TIMING registered reply: slot, motherboard and cache hit passed before and on PHI0 fall");
        check_read(24'hFF2800, 1, 0, 1, 1);
        check_read(24'hFF2C00, 0, 0, 1, 1);
        // Slow RAM and repeated map changes must leave both ROM tags alone.
        check_read(24'hE02800, 1, 0, 1, 0);
        repeat (256) check_read(24'h00C030, 0, 0, 0, 0);
        expect_hit(24'hFF2800, 8'h39);
        expect_hit(24'hFF2C00, 8'h39);
        check_read(24'hFE2800, 0, 0, 1, 1);
        check_read(24'hFF2800, 1, 0, 1, 1);
        $display("TIMING ROM tags survived slow RAM and mapping accesses");
        for (fault_t f = MISS_TICK; f != GOOD; f = f.next()) begin
            check_read(24'hFE2840, 1, 1, 1, 1, f);
            if (f != STOP) start_master();
        end
        start_master();
        check_access(24'hE115FF, 1, 8'hFF, 8'h7F); // Native reset must size RAM again.
        check_access(24'hE115FF, 0, 8'hFF, 8'h7F);
        check_access(24'h00C036, 0, 8'h8C, 8'h0C);
        if (dut.guest_slow) $fatal(1,"fast guest throttled");
        check_access(24'hE1C034, 1, 8'h4E, 8'h4E); // no guest color yet
        check_access(24'h00C034, 0, 8'h46, 8'h46);
        check_access(24'hE1C034, 1, 8'h4E, 8'h46); // observed D3 error
        check_access(24'hE0C034, 1, 8'hAE, 8'hA6);
        check_access(24'h01C034, 0, 8'hAE, 8'hAE); // intentional color E
        check_access(24'h00C034, 1, 8'h26, 8'h2E);
        check_access(24'hE1C036, 1, 8'h14, 8'h94);
        check_access(24'h00C035, 0, 8'h40, 8'h40);
        check_access(24'h00C036, 0, 8'h81, 8'h81, 1); // flat RAM
        check_access(24'h00C034, 0, 8'h01, 8'h01, 1);
        check_access(24'h00C034, 1, 8'h02, 8'h01, 1);
        check_access(24'hE1C034, 1, 8'h86, 8'h8E);
        check_access(24'h00C036, 1, 8'h01, 8'h81, 1);
        check_access(24'h00C039, 0, 8'h03, 8'h03, 1); // flat RAM
        check_access(24'hE0C035, 0, 8'h00, 8'h00);
        expect_scc = 1;
        check_access(24'hE1C039, 0, 8'h03, 8'h03);
        check_access(24'hE1C039, 1, 8'h06, 8'h06);
        check_disk(0, GOOD);
        check_access(24'h00C039, 1, 8'h04, 8'h04);
        expect_scc = 0;
        check_access(24'h01C036, 0, 8'h0C, 8'h0C);
        if (!dut.guest_slow) $fatal(1,"slow request lost");
        check_access(24'hE1C034, 0, 8'hA6, 8'hA6);
        check_access(24'hE0C034, 1, 8'h2E, 8'h26);
        check_access(24'hE0C036, 1, 8'h04, 8'h04);
        check_access(24'hE1C036, 0, 8'h94, 8'h14);
        if (dut.guest_slow) $fatal(1,"guest did not return to fast");
        check_access(24'h00C036, 1, 8'h14, 8'h94);
        check_access(24'hE0C031, 0, 8'h40, 8'h40);
        if (disk_status !== 32'h47440004) $fatal(1,"internal drive select did not clear motor");
        external_disk = 1;
        check_disk(1, GOOD);
        if (disk_status !== 32'h4744001D) $fatal(1,"external slot 6 ignored motor switch");
        external_disk = 0;
        check_access(24'hE0C031, 0, 8'h00, 8'h00);
        for (fault_t f = MISS_TICK; f != GOOD; f = f.next()) begin
            check_disk(0, f);
            if (f != STOP) start_master();
            if (f == MISS_TICK) check_access(24'h00C036, 1, 8'h0C, 8'h0C);
        end
        $display("TIMING early disk reply: motherboard, slot, hold and cancellation passed");
        for (int mode=0; mode<=3; mode++) begin
            ram_mode = mode;
            start_master();
            // The unconnected low RAM port reads zero. Even legacy zero
            // and reserved mode three must never read physical bank zero.
            expect_hit(24'h001234, 8'h00);
            // Each takeover starts invalid, even after the first guest
            // leaves a valid map. Native reset must see the bit clear.
            check_access(24'hE115FF, 1, 8'hFF, 8'h7F);
            check_access(24'hE015FF, 1, 8'hFF, 8'hFF);
            check_access(24'hE115FF, 0, 8'hA5, 8'h25);
            check_access(24'hE115FF, 1, 8'h25, 8'hA5);
            check_disk(0, GOOD);
            check_access(24'hE115FF, 0, 8'h00, 8'h00);
            check_access(24'hE115FF, 1, 8'h00, 8'h00);
            check_access(24'hE115FF, 0, 8'hFF, 8'h7F);
            stop = 1;
            wait (finished);
        end
        $display("PASS GS read reply: missing tick, wrong address/RW, revocation and stop suppress completion");
        $finish;
    end
    initial begin
        // Each fault restarts the master and clears both local banks.
        repeat (2000000) @(posedge clk);
        $fatal(1,"timeout status=%h address=%h bus=%h",status,address,bus_out.wr_addr);
    end
endmodule
