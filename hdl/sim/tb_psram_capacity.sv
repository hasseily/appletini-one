`timescale 1ns / 1ps

// Check RamWorks translation and the QPI address and data on both chip lanes.
// The sparse chip model samples the write and read headers from the pins.
// Read data arrives in the driver's capture window with ideal setup time.
module tb_psram_capacity;
    import globals::*;

    logic clk = 1'b0;
    always #5 clk = ~clk;
    logic resetn = 1'b0;
    logic wide = 1'b0;
    AppleBus_read ab_read = '0;
    SoftSwitchState sss;
    logic valid = 1'b0;
    wire ready, rvalid;
    logic [7:0] cmd;
    logic [23:0] addr;
    logic [63:0] wdata;
    wire [63:0] rdata;
    wire [3:0] oe, a_o, b_o;
    logic [3:0] a_i = 4'h0, b_i = 4'h0;
    wire ce_n;

    soft_switch_manager switches (
        .clk(clk), .rstn(resetn),
        .ramworks_en(1'b1), .ramworks_16mb(wide),
        .iigs_profile(1'b0), .iigs_bootstrap_slot7(1'b0),
        .iigs_boot_mask(8'h00), .iigs_boot_mask_valid(1'b0),
        .iigs_native_video(1'b0), .iigs_bank_latch(1'b0),
        .ab_read(ab_read), .sss(sss), .iigs_live_mask(),
        .iigs_live_mask_valid(), .iigs_io_mask(), .iigs_rom_mask()
    );

    psram_driver driver (
        .clk(clk), .resetn(resetn), .valid(valid), .ready(ready),
        .cmd(cmd), .addr(addr), .wdata(wdata), .rvalid(rvalid), .rdata(rdata),
        .done(), .dcount_wr_en(1'b0), .dcount_wr(5'h00), .dcount_edge(1'b0),
        .psram_oe(oe), .psram_a_i(a_i), .psram_b_i(b_i),
        .psram_a_o(a_o), .psram_b_o(b_o), .psram_ce_n(ce_n), .psram_clk()
    );

    logic [63:0] pin_a, pin_b;
    int pin_nibbles;
    int serial_bits;
    logic [31:0] chip_a [int unsigned];
    logic [31:0] chip_b [int unsigned];
    logic [31:0] read_a, read_b;
    int read_nibbles = 0;

    always @(negedge ce_n) begin
        pin_a = '0;
        pin_b = '0;
        pin_nibbles = 0;
        serial_bits = 0;
        read_nibbles = 0;
    end

    // Sample the pins on the fabric edge that launches the QPI clock.
    always @(posedge clk) begin
        if (!ce_n && oe == 4'b0001) begin
            pin_a = {pin_a[62:0], a_o[0]};
            pin_b = {pin_b[62:0], b_o[0]};
            serial_bits++;
        end else if (!ce_n && oe == 4'hF) begin
            pin_a = {pin_a[59:0], a_o};
            pin_b = {pin_b[59:0], b_o};
            pin_nibbles++;
            if (pin_nibbles == 8 && pin_a[31:24] == 8'hEB) begin
                read_a = chip_a[int'(pin_a[22:0])];
                read_b = chip_b[int'(pin_b[22:0])];
            end
            if (pin_nibbles == 16 && pin_a[63:56] == 8'h02) begin
                chip_a[int'(pin_a[54:32])] = pin_a[31:0];
                chip_b[int'(pin_b[54:32])] = pin_b[31:0];
            end
        end
    end

    always @(negedge clk) begin
        // The input IDDR registers the pin data one clock before the
        // read shifter uses it. Model only the byte contents here.
        if (driver.sh_rd_en_tape[30] && read_nibbles < 8) begin
            a_i = read_a[31-4*read_nibbles -: 4];
            b_i = read_b[31-4*read_nibbles -: 4];
            read_nibbles++;
        end
    end

    task automatic switch_write(input logic [15:0] address, input logic [7:0] data);
        @(negedge clk);
        ab_read.addr = address;
        ab_read.data = data;
        ab_read.rw = 1'b0;
        ab_read.serve_en = 1'b1;
        ab_read.data_en = 1'b1;
        @(negedge clk);
        ab_read.serve_en = 1'b0;
        ab_read.data_en = 1'b0;
    endtask

    task automatic check_bank(input logic [7:0] selector, input logic [23:0] expected);
        switch_write(16'hC071, selector);
        @(negedge clk);
        ab_read.addr_early = expected[15:0];
        ab_read.rw_early = 1'b1;
        ab_read.addr_en = 1'b1;
        @(negedge clk);
        ab_read.addr_en = 1'b0;
        if (!sss.addr_decode_en || sss.addr_decode !== expected)
            $fatal(1, "selector %02h translated to %06h; expected %06h", selector,
                   sss.addr_decode, expected);
    endtask

    task automatic transfer(input logic write_line, input logic [23:0] logical_addr,
                            input logic [23:0] chip_addr, input logic [63:0] pattern);
        @(negedge clk);
        while (!ready) @(negedge clk);
        cmd = write_line ? 8'h02 : 8'hEB;
        addr = logical_addr;
        wdata = pattern;
        valid = 1'b1;
        @(negedge clk);
        valid = 1'b0;
        while (!rvalid) @(negedge clk);
        if (write_line) begin
            if (pin_nibbles != 16 ||
                pin_a !== {8'h02, chip_addr, pattern[31:0]} ||
                pin_b !== {8'h02, chip_addr, pattern[63:32]})
                $fatal(1, "wrong QPI write for %06h: %016h %016h",
                       logical_addr, pin_a, pin_b);
        end else begin
            if (pin_nibbles != 8 || pin_a[31:0] !== {8'hEB, chip_addr} ||
                pin_b[31:0] !== {8'hEB, chip_addr} || rdata !== pattern)
                $fatal(1, "wrong QPI read for %06h: %08h %08h data %016h expected %016h",
                       logical_addr, pin_a[31:0], pin_b[31:0], rdata, pattern);
        end
    endtask

    task automatic check_opcode(input logic [7:0] opcode, input bit serial);
        @(negedge clk);
        while (!ready) @(negedge clk);
        cmd = opcode;
        valid = 1'b1;
        @(negedge clk);
        valid = 1'b0;
        while (!rvalid) @(negedge clk);
        if (pin_a[7:0] !== opcode || pin_b[7:0] !== opcode ||
            serial_bits != (serial ? 8 : 0) || pin_nibbles != (serial ? 0 : 2))
            $fatal(1, "wrong command or lane enables for opcode %02h", opcode);
    endtask

    initial begin
        repeat (8) @(negedge clk);
        resetn = 1'b1;
        ab_read.res = 1'b1;
        ab_read.cycle_valid = 1'b1;
        switch_write(16'hC003, 8'h00); // RAMRD on
        check_bank(8'h7E, 24'h7F2000);
        check_bank(8'h7F, 24'h802000);
        check_bank(8'h80, 24'h802000); // 8 MB option ignores higher selectors
        wide = 1'b1;
        check_bank(8'h80, 24'h812000);
        switch_write(16'hC009, 8'h00); // ALTZP selects the auxiliary language card
        switch_write(16'hC080, 8'h00); // enable language card reads
        check_bank(8'hFE, 24'hFFFFF8);
        check_bank(8'hFF, 24'hFFFFF8); // selector FF must not wrap to main RAM

        check_opcode(8'h35, 1'b1);
        check_opcode(8'h66, 1'b0);
        check_opcode(8'h99, 1'b0);
        check_opcode(8'h35, 1'b1);
        check_opcode(8'hC0, 1'b0);

        // Direct physical lines at the 8 MB boundary, a low address that
        // used to alias 8 MB, and the final eight bytes of installed memory.
        transfer(1'b1, 24'h000000, 24'h000000, 64'h7624_905A_C3DE_F180);
        transfer(1'b1, 24'h7FFFF8, 24'h3FFFFC, 64'h0123_4567_89AB_CDEF);
        transfer(1'b1, 24'h800000, 24'h400000, 64'h1357_9BDF_2468_ACE0);
        transfer(1'b1, 24'hFFFFF8, 24'h7FFFFC, 64'hFE39_257C_06A4_81BD);
        transfer(1'b0, 24'h000000, 24'h000000, 64'h7624_905A_C3DE_F180);
        transfer(1'b0, 24'h7FFFF8, 24'h3FFFFC, 64'h0123_4567_89AB_CDEF);
        transfer(1'b0, 24'h800000, 24'h400000, 64'h1357_9BDF_2468_ACE0);
        transfer(1'b0, 24'hFFFFF8, 24'h7FFFFC, 64'hFE39_257C_06A4_81BD);
        $display("PSRAM CAPACITY PASS");
        $finish;
    end

    initial begin
        #20000;
        $fatal(1, "PSRAM capacity test timed out");
    end
endmodule
