`timescale 1ns / 1ps

module tb_uthernet2_card;
    logic clk = 1'b0;
    logic rstn = 1'b0;
    always #5 clk = ~clk;

    globals::AppleBus_read ab_read;
    globals::SoftSwitchState sss;
    globals::AppleBus_write ab_write;
    logic [7:0] eth_d_o;
    logic eth_d_oe;
    logic [1:0] eth_a;
    logic eth_rd_n;
    logic eth_wr_n;
    logic eth_cs_n;
    logic eth_rst_n;
    logic host_release = 1'b0;
    logic host_req = 1'b0;
    logic host_write = 1'b0;
    logic [15:0] host_addr = 16'h0080;
    logic [7:0] host_wdata = 8'h00;
    logic host_ready;
    logic host_done;
    logic host_error;
    logic [7:0] host_rdata;
    logic eth_cs_n_q = 1'b1;
    int bus_op_count = 0;

    always @(posedge clk) begin
        eth_cs_n_q <= eth_cs_n;
        if (eth_cs_n_q && !eth_cs_n) begin
            bus_op_count <= bus_op_count + 1;
        end
    end

    uthernet2_card #(
        .CLK_HZ(1_000_000),
        .RESET_HOLD_US(1),
        .RESET_READY_WAIT_US(1)
    ) dut (
        .clk(clk),
        .rstn(rstn),
        .ab_read(ab_read),
        .sss(sss),
        .slot_assign(3'h1),
        .ab_write(ab_write),
        .eth_d_i(8'hA5),
        .eth_d_o(eth_d_o),
        .eth_d_oe(eth_d_oe),
        .eth_a(eth_a),
        .eth_rd_n(eth_rd_n),
        .eth_wr_n(eth_wr_n),
        .eth_cs_n(eth_cs_n),
        .eth_rst_n(eth_rst_n),
        .eth_int_n(1'b1),
        .host_req(host_req),
        .host_release(host_release),
        .host_write(host_write),
        .host_addr(host_addr),
        .host_wdata(host_wdata),
        .host_ready(host_ready),
        .host_done(host_done),
        .host_error(host_error),
        .host_rdata(host_rdata)
    );

    task automatic wait_ready;
        for (int i = 0; i < 300; ++i) begin
            @(posedge clk);
            if (host_ready && !dut.restore_pending_q && !dut.restoring_q) return;
        end
        $fatal(1, "host_ready timeout");
    endtask

    task automatic wait_host_done(input logic expected_error);
        for (int i = 0; i < 500; ++i) begin
            @(posedge clk);
            if (host_done) begin
                if (host_error != expected_error) begin
                    $fatal(1, "host_error=%0b expected=%0b", host_error,
                           expected_error);
                end
                return;
            end
        end
        $fatal(1, "host_done timeout");
    endtask

    task automatic pulse_host_read;
        @(negedge clk);
        host_req = 1'b1;
        host_write = 1'b0;
        @(negedge clk);
        host_req = 1'b0;
    endtask

    task automatic pulse_host_write(input logic [7:0] data);
        @(negedge clk);
        host_req = 1'b1;
        host_write = 1'b1;
        host_wdata = data;
        @(negedge clk);
        host_req = 1'b0;
        host_write = 1'b0;
    endtask

    task automatic pulse_apple_read(input logic [1:0] reg_sel);
        @(negedge clk);
        ab_read.addr = 16'hC094 | reg_sel;
        ab_read.rw = 1'b1;
        ab_read.serve_en = 1'b1;
        @(negedge clk);
        ab_read.serve_en = 1'b0;
    endtask

    task automatic start_apple_write(input logic [1:0] reg_sel);
        @(negedge clk);
        ab_read.addr = 16'hC094 | reg_sel;
        ab_read.rw = 1'b0;
        ab_read.serve_en = 1'b1;
        @(negedge clk);
        ab_read.serve_en = 1'b0;
    endtask

    task automatic finish_apple_cycle(input logic [7:0] data);
        @(negedge clk);
        ab_read.data = data;
        ab_read.data_en = 1'b1;
        @(negedge clk);
        ab_read.data_en = 1'b0;
    endtask

    task automatic check_expired_read(input bit unselected_boundary);
        pulse_host_read();
        wait (!eth_cs_n);
        pulse_apple_read(2'b11);
        // The card takes the access one clock after serve_en.
        @(negedge clk);
        if (!dut.apple_read_pending_q)
            $fatal(1, "test did not defer the Apple read");

        // A denied GS access has an address boundary but no data strobe.
        // The qualified case ends at data_en while the read is still queued.
        if (unselected_boundary) begin
            ab_read.addr_en = 1'b1;
            ab_read.cycle_valid = 1'b0;
            ab_read.m2sel = 1'b1;
        end else begin
            ab_read.data_en = 1'b1;
        end
        @(negedge clk);
        ab_read.addr_en = 1'b0;
        ab_read.data_en = 1'b0;

        // No Uthernet strobe occurs while the following SSC address is on
        // the bus. An expired reply must stay off throughout recovery.
        ab_read.addr = 16'hC09A;
        repeat (70) begin
            if (ab_write.wr_data_en)
                $fatal(1, "deferred Uthernet read reopened after cycle end (unselected=%0d)",
                       unselected_boundary);
            @(negedge clk);
        end
        ab_read.cycle_valid = 1'b1;
        ab_read.m2sel = 1'b0;
        wait_ready();
    endtask

    task automatic check_late_physical_read;
        logic [15:0] next_phys_addr;

        pulse_apple_read(2'b11);
        // Wait for the W5100 data read to start, then close the Apple
        // cycle before the sampled data can become an Apple reply.
        for (int i = 0; i < 90 && (eth_rd_n || eth_a != 2'b11); ++i)
            @(negedge clk);
        if (eth_rd_n || eth_a != 2'b11)
            $fatal(1, "late-completion test did not start a W5100 data read");
        next_phys_addr = dut.access_addr_q + 16'd1;
        ab_read.data_en = 1'b1;
        @(negedge clk);
        ab_read.data_en = 1'b0;
        repeat (21) begin
            if (ab_write.wr_data_en)
                $fatal(1, "late W5100 completion reopened the Apple reply");
            @(negedge clk);
        end
        if (dut.data_addr_q != next_phys_addr - 1) $fatal(1, "late read skipped a byte");
        if (dut.phys_addr_q != next_phys_addr)
            $fatal(1, "late W5100 completion did not advance the physical pointer");
    endtask

    task automatic read_in_budget(input logic [15:0] expected);
        pulse_apple_read(2'b11);
        for (int i = 0; i < 50 && !(ab_write.wr_data_en && ab_write.wr_data == 8'ha5); ++i) @(negedge clk);
        if (!ab_write.wr_data_en || ab_write.wr_data !== 8'ha5 || dut.access_addr_q !== expected)
            $fatal(1, "missed Apple read window for %h", expected);
        finish_apple_cycle(0);
        repeat (65) @(negedge clk);
    endtask

    initial begin
        ab_read = '0;
        sss = '0;
        ab_read.res = 1'b1;
        ab_read.cycle_valid = 1'b1;

        repeat (3) @(posedge clk);
        rstn = 1'b1;
        wait_ready();

        // The first host byte sets indirect mode and reloads both address
        // bytes. Consecutive bytes reuse the W5100S auto-incremented pointer.
        host_addr = 16'h0080;
        pulse_host_read();
        wait_host_done(1'b0);
        wait_ready();
        if (bus_op_count != 4) $fatal(1, "initial host read used %0d bus ops", bus_op_count);

        host_addr = 16'h0081;
        pulse_host_read();
        wait_host_done(1'b0);
        wait_ready();
        if (bus_op_count != 5) $fatal(1, "sequential host read did not use one bus op");

        // Even a shadow-only Apple access invalidates the host stream. This
        // keeps the optimization safe when the Apple Uthernet slot is active.
        pulse_apple_read(2'b00);
        finish_apple_cycle(8'h00);
        wait_ready();
        host_addr = 16'h0082;
        pulse_host_read();
        wait_host_done(1'b0);
        wait_ready();
        if (bus_op_count != 9) $fatal(1, "Apple access did not force host reload");

        // Switching direction reloads once, then sequential writes also use
        // one physical data-port operation per byte.
        host_addr = 16'h0083;
        pulse_host_write(8'h5A);
        wait_host_done(1'b0);
        wait_ready();
        if (bus_op_count != 13) $fatal(1, "host direction change did not reload");

        host_addr = 16'h0084;
        pulse_host_write(8'hA5);
        wait_host_done(1'b0);
        wait_ready();
        if (bus_op_count != 14) $fatal(1, "sequential host write did not use one bus op");

        // A simultaneous Apple read wins; the one-cycle host request is queued.
        @(negedge clk);
        ab_read.addr = 16'hC094;
        ab_read.rw = 1'b1;
        ab_read.serve_en = 1'b1;
        host_req = 1'b1;
        @(negedge clk);
        ab_read.serve_en = 1'b0;
        host_req = 1'b0;
        finish_apple_cycle(8'h00);
        wait_host_done(1'b0);
        if (host_rdata != 8'hA5) $fatal(1, "queued host read data mismatch");
        wait_ready();

        // Point the Apple data port at a physical register.
        start_apple_write(2'b01);
        finish_apple_cycle(8'h00);
        wait_ready();
        start_apple_write(2'b10);
        finish_apple_cycle(8'h10);
        wait_ready();

        // A physical Apple read arriving during a host command aborts the host
        // and still completes its address reload inside one Apple-cycle budget.
        pulse_host_read();
        wait (!eth_cs_n);
        pulse_apple_read(2'b11);
        wait_host_done(1'b1);
        for (int i = 0;
             i < 110 && !(ab_write.wr_data_en && ab_write.wr_data == 8'hA5);
             ++i) @(posedge clk);
        if (!ab_write.wr_data_en) $fatal(1, "colliding Apple read was lost");
        if (ab_write.wr_data != 8'hA5) $fatal(1, "colliding Apple read data mismatch");
        finish_apple_cycle(8'h00);
        wait_ready();

        // A write address reserves the bus until data_en, so host work cannot
        // start in the middle of the Apple cycle.
        @(negedge clk);
        ab_read.addr = 16'hC094;
        ab_read.rw = 1'b0;
        ab_read.serve_en = 1'b1;
        host_req = 1'b1;
        @(negedge clk);
        ab_read.serve_en = 1'b0;
        host_req = 1'b0;
        repeat (8) begin
            @(posedge clk);
            if (!eth_cs_n || host_done) $fatal(1, "host started inside Apple write");
        end
        finish_apple_cycle(8'h02);
        wait_host_done(1'b0);
        wait_ready();

        // A write reservation also cancels an already-running host command.
        pulse_host_read();
        wait (!eth_cs_n);
        start_apple_write(2'b00);
        wait_host_done(1'b1);
        if (host_ready) $fatal(1, "host became ready before Apple write data");
        finish_apple_cycle(8'h00);
        wait_ready();

        check_expired_read(1'b0);
        check_expired_read(1'b1);
        // Auto-increment wraps from the last RX byte to $6000.
        start_apple_write(2'b00); finish_apple_cycle(8'h02);
        repeat (90) @(negedge clk);
        start_apple_write(2'b01); finish_apple_cycle(8'h7f); wait_ready();
        start_apple_write(2'b10); finish_apple_cycle(8'hff); wait_ready();
        read_in_budget(16'h7fff);
        read_in_budget(16'h6000);
        host_addr = 16'h0400; pulse_host_read(); wait_host_done(0);
        repeat (80) @(negedge clk);
        if (dut.phys_addr_q != 16'h0401) $fatal(1, "restore between host bytes");
        host_addr = 16'h0401; pulse_host_read(); wait_host_done(0);
        host_release = 1;
        @(negedge clk); @(negedge clk);
        host_release = 0;
        repeat (65) begin
            @(negedge clk);
            if (dut.restoring_q && !host_ready) $fatal(1, "restore blocked READY");
        end
        read_in_budget(16'h6001);
        check_late_physical_read();
        repeat (60) @(negedge clk);
        read_in_budget(16'h6002);

        $display("UTHERNET2 ARBITRATION PASS");
        $finish;
    end
endmodule
