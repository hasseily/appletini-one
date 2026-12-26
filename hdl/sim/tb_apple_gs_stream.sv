`timescale 1ns/1ps
// Real 65816 with a synchronous L2 model. Start at 00/0200 (JML 03/1000).
// The program changes the very next operand and branches across cache words.
module tb_apple_gs_stream;
    logic clk = 0, rstn = 0;
    always #3.75 clk = !clk;
    globals::gs_ram_map_t map;
    wire req_valid, req_respond, req_line, req_rw, advance;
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
        .pace_clocks(8'd0), .cpu_advance(advance),
        .req_valid, .req_respond, .req_line, .req_addr, .req_rw, .req_wline,
        .req_pop(req_valid), .reply_valid(req_valid && req_respond),
        .reply_data(req_addr[15:0] == 16'hFFFD ? 8'h02 : 8'h00),
        .reply_fill(1'b0), .reply_word('0), .reply_writable(1'b0),
        .reply_free(1'b1), .reply_map(map), .reply_line(mem[req_addr[15:3]]),
        .reply_gs(1'b1), .invalidate(1'b0), .sh_word(32'h0310005C),
        .gs_probe, .gs_probe_addr, .gs_probe_hit, .gs_probe_data, .gs_probe_blocked(1'b0)
    );

    int clocks, stores, fills, prefetched, loads, writes;
    bit checked_first;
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
        if (advance && dut.pbr == 3 && dut.pc_cycle && dut.is_read && dut.free_hit && !dut.probed_q) begin
            if (dut.pc == 16'h1006) loads++;
            if (dut.pc == 16'h100D) writes++;
        end
        if (advance && dut.is_store && dut.pbr == 3) begin
            if (dut.a == 24'h022420) begin
                if (dut.wdata !== 8'h55 || stores != 768 || !checked_first || !fills ||
                    !prefetched || loads < 250 || writes < 250)
                    $fatal(1,"stream counts %d/%d/%d/%d/%d",stores,fills,prefetched,loads,writes);
                $display("PASS GS stream: six-clock demand, fills=%d prefetched=%d loads=%d stores=%d",
                         fills,prefetched,loads,writes);
                $finish;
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
        repeat(10) @(negedge clk);
        rstn = 1;
        repeat(50000) @(negedge clk);
        $fatal(1,"stream timeout after %0d stores",stores);
    end
endmodule
