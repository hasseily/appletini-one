`timescale 1ns / 1ps

module tb_no_slot_clock;
    localparam logic [63:0] KEY = 64'h5CA3_3AC5_5CA3_3AC5;
    localparam logic [63:0] TIME_A = 64'h2612_1603_0859_1283;
    localparam logic [63:0] TIME_B = 64'h2411_2502_1345_0678;
    logic clk = 0, rstn = 0, enabled = 1;
    logic [7:0] slot_mask = 8'h80;
    logic [63:0] time_bcd = TIME_A, write_time_bcd;
    logic write_time_strobe;
    globals::AppleBus_read ab_read;
    globals::AppleBus_write ab_write;
    globals::SoftSwitchState sss;
    logic [15:0] base;
    integer cycles = 0;

    no_slot_clock dut (.*);
    always #4 clk = !clk;

    task automatic tick;
        @(posedge clk);
        #1;
        cycles = cycles + 1;
    endtask

    task automatic access_rom(input logic [15:0] address, input logic rw,
                              input logic drive, input logic data, input logic commit);
        ab_read.addr = address;
        ab_read.addr_en = 1;
        ab_read.rw = rw;
        tick();
        if (ab_write !== '0 || write_time_strobe !== 0)
            $fatal(1, "Uncleared reply at cycle %0d", cycles);
        ab_read.addr_en = 0;
        ab_read.serve_en = 1;
        tick();
        if (ab_write.wr_data_en !== drive || ab_write.wr_data !== {7'b0, data} ||
            write_time_strobe !== commit)
            $fatal(1, "Reply mismatch at cycle %0d address %h", cycles, address);
        ab_read.serve_en = 0;
        ab_read.data_en = 1;
        tick();
        if (ab_write !== '0 || write_time_strobe !== 0)
            $fatal(1, "Late reply at cycle %0d", cycles);
        ab_read.data_en = 0;
    endtask

    task automatic unlock(input integer bad_bit);
        access_rom(base | 4, 1, 0, 0, 0);
        for (int i = 0; i < 64; ++i)
            access_rom(base | (KEY[i] ^ (i == bad_bit)), 1, 0, 0, 0);
    endtask

    task automatic transfer(input logic [63:0] value, input logic [63:0] reads);
        int read_index;
        read_index = 0;
        time_bcd = TIME_A;
        unlock(-1);
        time_bcd = TIME_B;
        for (int i = 0; i < 64; ++i) begin
            if (reads[i]) begin
                access_rom(base | 4, 1, 1, TIME_A[read_index], 0);
                read_index = read_index + 1;
            end else begin
                access_rom(base | value[i], i[0], 0, 0, i == 63);
            end
        end
        if (!reads[63] && write_time_bcd !== (value & ~reads))
            $fatal(1, "Write mismatch %h, expected %h", write_time_bcd, value & ~reads);
        access_rom(base | 4, 1, 0, 0, 0);
    endtask

    initial begin
        ab_read = '0;
        ab_read.res = 1;
        sss = '0;
        sss.slot_access = 1;
        sss.c8_select = 7;
        base = 16'hC700;
        tick();
        rstn = 1;
        for (int i = 0; i < 64; ++i) begin
            unlock(i);
            access_rom(base | 4, 1, 0, 0, 0);
        end
        for (int window = 0; window < 2; ++window) begin
            base = window ? 16'hC800 : 16'hC700;
            transfer(0, '1);
            transfer('1, 0);
            transfer(TIME_B, 0);
            transfer(0, 0);
            for (int i = 0; i < 64; ++i) begin
                transfer(64'b1 << i, 0);
                transfer({$urandom, $urandom}, {$urandom, $urandom} >> 1);
            end
            time_bcd = TIME_A;
            unlock(-1);
            access_rom(16'hCFFF, 1, 0, 0, 0);
            access_rom(16'hC600, 1, 0, 0, 0);
            access_rom(base | 4, 1, 1, TIME_A[0], 0);
            ab_read.res = 0;
            tick();
            ab_read.res = 1;
            access_rom(base | 4, 1, 0, 0, 0);
            unlock(-1);
            enabled = 0;
            tick();
            enabled = 1;
            access_rom(base | 4, 1, 0, 0, 0);
            slot_mask = 0;
            unlock(-1);
            slot_mask = 8'h80;
            access_rom(base | 4, 1, 0, 0, 0);
        end
        $display("NO SLOT CLOCK PASS %0d clocks", cycles);
        $finish;
    end
endmodule
