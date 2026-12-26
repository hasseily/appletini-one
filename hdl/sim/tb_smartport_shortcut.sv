`timescale 1ns / 1ps
// Focused bench: the vTW SmartPort short-circuit port. The accelerator
// reaches the card's ROM and DATA/CTRL/DPOP logic fabric-internally
// instead of over the 1 MHz bus. This proves the fast port drives the
// SAME FIFO/exec/IRQ state the bus path does, that ROM/OUT-head reads are
// side-effect-free, and that the bus path still works alongside it.

module tb_smartport_shortcut;

    timeunit 1ns;
    timeprecision 1ps;

    logic clk = 0;
    always #3.75 clk = ~clk;   // 133.333 MHz

    logic rstn = 0;
    logic [7:0] board_model = 0;
    logic apple_bus_visible = 1;
    logic overlay_bus_visible = 1;

    globals::AppleBus_read   ab_read;
    globals::SoftSwitchState sss;
    globals::AppleBus_write  ab_write;
    globals::AxiSimple_common as_common;
    AxiSimple_if as_if();
    logic smartport_irq;

    // vTW short-circuit port.
    logic       vtw_valid = 0, vtw_gs = 0;
    logic [2:0] vtw_target = 0;
    logic [10:0] vtw_addr = 0;
    logic       vtw_rw = 1;
    logic [7:0] vtw_wdata = 0;
    logic [22:0] vtw_sss_snapshot = 23'h2AAAAA;
    logic       vtw_ready;
    logic       vtw_resp_valid;
    logic [7:0] vtw_resp_rdata;
    logic dma_available = 0, dma_busy = 0, dma_next_bank = 0;
    logic dma_finished = 0, dma_success = 0, dma_step = 0;
    logic [7:0] dma_ram_byte;
    wire dma_start, dma_to_ram, dma_poll, gs_private_poll;
    wire [23:0] dma_base;
    wire [7:0] dma_payload;

    smartport_card dut (
        .clk(clk),
        .rstn(rstn),
        .ab_read(ab_read),
        .apple_bus_visible(apple_bus_visible),
        .apple_write_visible(apple_bus_visible),
        .overlay_bus_visible(overlay_bus_visible),
        .sss(sss),
        .slot_assign(3'h7), .board_model(board_model),
        .as_common(as_common),
        .as_client(as_if),
        .ab_write(ab_write),
        .smartport_irq(smartport_irq),
        .overlay_capture_drop(1'b0),
        .overlay_canvas_shr_active(1'b0),
        .overlay_devsel_enabled(),
        .overlay_capture_armed(),
        .overlay_capture_bank_aux(),
        .overlay_capture_base(),
        .overlay_capture_limit(),
        .dma_available, .dma_start, .dma_poll, .dma_to_ram, .dma_base,
        .dma_busy, .dma_next_bank, .dma_finished, .dma_success, .dma_step,
        .dma_payload, .dma_ram_byte, .gs_private_poll, .vtw_gs,
        .vtw_valid(vtw_valid),
        .vtw_target(vtw_target),
        .vtw_addr(vtw_addr),
        .vtw_rw(vtw_rw),
        .vtw_wdata(vtw_wdata),
        .vtw_sss_snapshot(vtw_sss_snapshot),
        .vtw_ready(vtw_ready),
        .vtw_resp_valid(vtw_resp_valid),
        .vtw_resp_rdata(vtw_resp_rdata)
    );

    // Fast-port targets (mirror vtw_core_top's SP_TGT_*).
    localparam logic [2:0] T_SLOT_ROM = 3'd0;
    localparam logic [2:0] T_C8_ROM   = 3'd1;
    localparam logic [2:0] T_DATA     = 3'd2;
    localparam logic [2:0] T_CTRL     = 3'd3;
    localparam logic [2:0] T_DPOP     = 3'd4;

    // AXI register indices / control bits (mirror smartport_service.c).
    localparam logic [7:0] R_STATUS   = 8'd0;
    localparam logic [7:0] R_IN_HEAD  = 8'd1;
    localparam logic [7:0] R_OUT_PUSH = 8'd2;
    localparam logic [7:0] R_CONTROL  = 8'd3;
    localparam logic [7:0] R_SSS      = 8'd4;
    localparam logic [7:0] R_OUT_PUSH4 = 8'd5;
    localparam logic [7:0] R_IN_HEAD4 = 8'd6;
    localparam int CTL_POP_IN    = 1;
    localparam int CTL_CLR_IN    = 2;
    localparam int CTL_CLR_OUT   = 4;
    localparam int CTL_SET_READY = 8;
    localparam int CTL_ACK_EXEC  = 16;
    localparam int CTL_SET_DIRECT = 32;
    localparam int CTL_POP_IN4    = 64;

    int fails = 0;
    task automatic check(input bit cond, input string msg);
        if (!cond) begin
            fails++;
            $display("SP SHORTCUT FAIL: %s (t=%0t)", msg, $time);
        end
    endtask

    int irq_count = 0;
    always @(posedge clk) if (rstn && smartport_irq) irq_count++;
    int starts = 0, polls = 0;
    always @(posedge clk) if (rstn) begin
        if (dma_start) starts++;
        if (gs_private_poll) begin
            check(!vtw_ready && !vtw_resp_valid, "poll after acceptance and before reply");
            polls++;
        end
        if (vtw_gs && dma_poll) $fatal(1, "private poll reached the physical port");
    end

    // ------------------------------------------------------------------
    // vTW fast-port access: assert valid, fire on the first ready edge,
    // capture the response pulse. Single outstanding.
    // ------------------------------------------------------------------
    task automatic vtw_access(input logic [2:0] target,
                              input logic       rw,
                              input logic [10:0] addr,
                              input logic [7:0]  wdata,
                              output logic [7:0] rdata);
        @(posedge clk);
        vtw_valid  <= 1'b1;
        vtw_target <= target;
        vtw_rw     <= rw;
        vtw_addr   <= addr;
        vtw_wdata  <= wdata;
        // The card accepts on the first edge with vtw_ready high.
        @(posedge clk iff vtw_ready);
        vtw_valid <= 1'b0;
        @(posedge clk iff vtw_resp_valid);
        rdata = vtw_resp_rdata;
        repeat (2) @(posedge clk);
    endtask

    // Bus-path access (proves coexistence): one serve/data pulse pair.
    task automatic apple_write(input logic [15:0] addr, input logic [7:0] d);
        @(posedge clk);
        ab_read.addr <= addr;
        ab_read.rw   <= 1'b0;
        ab_read.data <= d;
        @(posedge clk);
        ab_read.serve_en <= 1'b1;
        @(posedge clk);
        ab_read.serve_en <= 1'b0;
        ab_read.data_en  <= 1'b1;
        @(posedge clk);
        ab_read.data_en <= 1'b0;
        ab_read.rw      <= 1'b1;
        repeat (4) @(posedge clk);
    endtask

    task automatic apple_read(input logic [15:0] addr,
                              output logic [7:0] d);
        @(posedge clk);
        ab_read.addr <= addr;
        ab_read.rw   <= 1'b1;
        @(posedge clk);
        ab_read.serve_en <= 1'b1;
        @(posedge clk);
        ab_read.serve_en <= 1'b0;
        @(posedge clk);
        #1;
        check(ab_write.wr_data_en,
              $sformatf("bus read %h produced no response", addr));
        d = ab_write.wr_data;
        ab_read.data_en <= 1'b1;
        @(posedge clk);
        ab_read.data_en <= 1'b0;
        repeat (2) @(posedge clk);
    endtask

    /* A DEVSEL reply must stay live from its address decode through the
     * wrapper's later data-drive window. A one-clock pulse can pass a unit
     * test but never reach the Apple bus. */
    task automatic apple_overlay_read(input logic [15:0] addr,
                                      input logic [7:0] expected);
        @(posedge clk);
        ab_read.addr <= addr;
        ab_read.rw   <= 1'b1;
        @(posedge clk);
        ab_read.serve_en <= 1'b1;
        @(posedge clk);
        ab_read.serve_en <= 1'b0;
        repeat (20) @(posedge clk);
        check(ab_write.wr_data_en,
              $sformatf("overlay holds read reply for %h", addr));
        check(ab_write.wr_data == expected,
              $sformatf("overlay read %h returns %h (got %h)",
                        addr, expected, ab_write.wr_data));
        ab_read.data_en <= 1'b1;
        @(posedge clk);
        ab_read.data_en <= 1'b0;
        repeat (2) @(posedge clk);
        check(!ab_write.wr_data_en,
              $sformatf("overlay releases read reply for %h", addr));
    endtask

    // ------------------------------------------------------------------
    // PS (AXI) emulation
    // ------------------------------------------------------------------
    task automatic axi_write(input logic [7:0] a, input logic [31:0] d);
        @(posedge clk);
        as_common.awaddr <= a;
        as_common.wdata  <= d;
        as_common.wstrb  <= 4'hF;
        as_if.awvalid    <= 1'b1;
        @(posedge clk);
        as_if.awvalid <= 1'b0;
        repeat (2) @(posedge clk);
    endtask

    task automatic axi_read(input logic [7:0] a, output logic [31:0] d);
        @(posedge clk);
        as_common.araddr <= a;
        repeat (2) @(posedge clk);
        d = as_if.rdata;
    endtask

    /* Drive a FIFO pop and its next head read with no idle transfer between
     * them. The read address is already selected when the write is accepted;
     * the sample waits only the one clock required by the registered BRAM
     * read. This catches a stale head without relying on the relaxed delays in
     * axi_write() and axi_read(). */
    task automatic axi_pop_read_tight(input logic [31:0] pop_control,
                                      input logic [7:0]  head_reg,
                                      output logic [31:0] d);
        @(posedge clk);
        as_common.awaddr <= R_CONTROL;
        as_common.wdata  <= pop_control;
        as_common.wstrb  <= 4'hF;
        as_common.araddr <= head_reg;
        as_if.awvalid    <= 1'b1;
        @(posedge clk);
        as_if.awvalid <= 1'b0;
        @(posedge clk);
        #1;
        d = as_if.rdata;
    endtask

    function automatic bit st_ready(input logic [31:0] st); return st[29]; endfunction
    function automatic bit st_exec(input logic [31:0] st);  return st[28]; endfunction
    function automatic bit st_exec_vtw(input logic [31:0] st); return st[31]; endfunction
    function automatic int st_in(input logic [31:0] st);  return int'(st[10:0]); endfunction
    function automatic int st_out(input logic [31:0] st); return int'(st[26:16]); endfunction

    logic [7:0]  rd, rd2;
    logic [31:0] st;
    logic [7:0]  rom0, rom0b, rom1, c8a;

    task automatic gs_header(input logic [7:0] command, input logic [23:0] buffer);
        logic [7:0] bytes [0:10];
        bytes = '{command, 8'd3, 8'd1, buffer[7:0], buffer[15:8], buffer[23:16],
                  8'd0, 8'd1, 8'd0, 8'd0, 8'd0};
        foreach (bytes[i]) vtw_access(T_DATA, 0, 11'h7F0, bytes[i], rd);
    endtask

    task automatic gs_block(input logic [15:0] base, input logic [7:0] command);
        vtw_access(T_C8_ROM, 0, 11'h7F3, base[7:0], rd);
        vtw_access(T_C8_ROM, 0, 11'h7F4, base[15:8], rd);
        vtw_access(T_C8_ROM, 0, 11'h7F5, command, rd);
    endtask

    task automatic end_dma(input bit success);
        @(negedge clk);
        dma_busy = 0;
        dma_finished = 1;
        dma_success = success;
        @(negedge clk);
        dma_finished = 0;
        dma_success = 0;
    endtask

    task automatic gs_private_port;
        int prior_irqs;
        prior_irqs = irq_count;
        axi_write(R_CONTROL, CTL_CLR_IN | CTL_CLR_OUT);
        sss.sw_ramwrt = 0;
        sss.io_select = 0; // No physical C7 access during this private command.
        dma_available = 1;
        vtw_gs = 1;
        gs_header(8'h41, 24'h012345);
        vtw_access(T_CTRL, 0, 11'h7F1, 2, rd);
        axi_read(R_STATUS, st);
        check(irq_count == prior_irqs + 1 && st_exec(st) && !st_exec_vtw(st) && st_in(st) == 11,
              "GS executes once with a native extended header");
        axi_read(R_SSS, st);
        check(!st[22] && st[21:14] == 8'h12 && !st[2], "GS uses the motherboard snapshot");
        axi_write(R_CONTROL, CTL_CLR_IN | CTL_ACK_EXEC | CTL_SET_DIRECT);
        for (int i = 0; i < 128; i++)
            axi_write(R_OUT_PUSH4, 32'h03020100 + 32'h04040404 * (i % 64));
        axi_write(R_OUT_PUSH, 0);
        axi_write(R_CONTROL, CTL_SET_READY);
        vtw_access(T_CTRL, 1, 11'h7F1, 0, rd);
        check(rd == 8'h80, "no GS direct flag or DMA offer before status pop");
        vtw_access(T_DPOP, 1, 11'h7F2, 0, rd);
        vtw_access(T_DATA, 1, 11'h7F0, 0, rd);
        check(rd == 0, "DPOP reads preserve the GS status byte");
        vtw_access(T_DPOP, 0, 11'h7F2, 0, rd);
        vtw_access(T_CTRL, 1, 11'h7F1, 0, rd);
        check(rd == 8'h90, "GS offers DMA after exactly one pop");
        sss.sw_ramrd = 1;
        gs_block(16'h2345, 8'hD1);
        vtw_access(T_CTRL, 1, 11'h7F1, 0, rd);
        check(starts == 0 && rd == 8'h80, "RAMRD inhibits private block DMA");
        sss.sw_ramrd = 0;
        gs_block(16'h2346, 8'hD1);
        check(starts == 0, "mismatched GS extended address rejected");
        gs_block(16'h2345, 8'hD1);
        check(starts == 1 && dma_to_ram && dma_base == 24'h012345, "GS extended read starts once");
        dma_busy = 1;
        vtw_access(T_C8_ROM, 1, 11'h7F5, 0, rd);
        check(polls == 1 && rd == 8'h80, "private busy poll once");
        dma_next_bank = 1;
        vtw_access(T_C8_ROM, 1, 11'h7F5, 0, rd);
        check(polls == 2 && rd == 2, "private bank change poll");
        dma_next_bank = 0;
        end_dma(0);
        vtw_access(T_C8_ROM, 1, 11'h7F5, 0, rd);
        vtw_access(T_DATA, 1, 11'h7F0, 0, rd2);
        check(rd == 0 && rd2 == 1 && polls == 3, "retry kept the first payload byte");
        gs_block(16'h2345, 8'hD1);
        dma_busy = 1;
        for (int i = 0; i < 512; i++) begin
            @(negedge clk);
            check(dma_payload == 8'(i+1), "retry reads all 512 bytes in order");
            dma_step = 1;
            @(negedge clk);
            dma_step = 0;
        end
        end_dma(1);
        vtw_access(T_C8_ROM, 1, 11'h7F5, 0, rd);
        axi_read(R_STATUS, st);
        check(starts == 2 && polls == 4 && rd == 1 && st_out(st) == 0, "GS read commit and poll");

        gs_header(8'h42, 24'h921234);
        vtw_access(T_CTRL, 1, 11'h7F1, 0, rd);
        check(rd[5:4] == 1, "write offer uses the GS protocol");
        gs_block(16'h1234, 8'hD2);
        check(starts == 3 && !dma_to_ram && dma_base == 24'h921234, "GS extended write address");
        dma_busy = 1;
        for (int i = 0; i < 512; i++) begin
            @(negedge clk);
            dma_ram_byte = 8'(i);
            dma_step = 1;
        end
        @(negedge clk);
        dma_step = 0;
        end_dma(1);
        vtw_access(T_CTRL, 0, 11'h7F1, 2, rd);
        axi_read(R_STATUS, st);
        check(irq_count == prior_irqs + 2 && st_in(st) == 523 && !st_exec_vtw(st),
              "GS write appends the block once before EXECUTE");
        for (int i = 0; i < 523; i++) begin
            axi_read(R_IN_HEAD, st);
            if (i >= 11) check(st[8:0] == {1'b1, 8'(i-11)}, "GS block write data");
            axi_write(R_CONTROL, CTL_POP_IN);
        end
    endtask

    initial begin
        ab_read = '0;
        ab_read.res = 1'b1;
        ab_read.rw  = 1'b1;
        ab_read.cycle_valid = 1'b1;
        as_if.awvalid = 1'b0;
        as_common = '0;
        // Slot 7 owns the C8 window; INTCXROM off (matches the vTW
        // classifier's precondition).
        sss = '0;
        sss.io_select = 8'h80;
        sss.slot_access = 1'b1;
        repeat (10) @(posedge clk);
        rstn = 1;
        repeat (10) @(posedge clk);

        // The v1.0 MAGIC byte lives at slot-7 DEVSEL +$E.
        apple_overlay_read(16'hC0FE, 8'h4C);

        // apple_top changes visibility only at an address boundary. The card
        // must discard a held reply on that clock, before any data emit.
        @(posedge clk);
        ab_read.addr <= 16'hC0FE;
        ab_read.rw <= 1'b1;
        @(posedge clk);
        ab_read.serve_en <= 1'b1;
        @(posedge clk);
        ab_read.serve_en <= 1'b0;
        repeat (4) @(posedge clk);
        check(ab_write.wr_data_en, "overlay reply is held before visibility loss");
        apple_bus_visible <= 1'b0;
        overlay_bus_visible <= 1'b0;
        @(posedge clk);
        #1;
        check(!ab_write.wr_data_en, "cycle-boundary visibility loss clears held reply");
        @(posedge clk);
        apple_bus_visible <= 1'b1;
        overlay_bus_visible <= 1'b1;
        #1;
        check(!ab_write.wr_data_en, "hidden reply stays cleared after re-enable");

        // The top shares overlay cycles with this block. With only the
        // overlay visible, C8 traffic must not enter the SmartPort FIFOs or
        // command state.
        apple_bus_visible <= 1'b0;
        apple_write(16'hCFF0, 8'hD5);
        apple_write(16'hCFF1, 8'h02);
        axi_read(R_STATUS, st);
        check(st_in(st) == 0 && !st_exec(st),
              "overlay-only writes cannot change SmartPort state");
        apple_bus_visible <= 1'b1;

        // A reset between private accept and response abandons this read.
        @(negedge clk);
        board_model = 8'h10;
        vtw_target = T_SLOT_ROM;
        vtw_addr = 11'h0B8;
        vtw_rw = 1;
        vtw_valid = 1;
        @(negedge clk);
        check(!vtw_ready, "accepted private read stalls a second request");
        vtw_valid = 0;
        rstn = 0;
        @(negedge clk);
        check(!vtw_resp_valid, "discard accepted read on reset");
        rstn = 1;
        board_model = 8'h11;
        vtw_access(T_SLOT_ROM, 1'b1, 11'h0B8, 8'h00, rd);
        check(rd == 8'h11, "new private owner sees only its own byte");

        // ---- 1. ROM reads are stable and side-effect-free ----
        for (int model = 0; model < 3; model++) begin
            board_model = model == 0 ? 8'h00 : model == 1 ? 8'h10 : 8'h11;
            apple_read(16'hC7B8, rd);
            check(rd == board_model, "native board revision");
            vtw_access(T_SLOT_ROM, 1'b1, 11'h0B8, 8'h00, rd);
            check(rd == board_model, "vTW board revision");
            apple_read(16'hC7B7, rd);
            check(rd == 8'h10, "LINTXT version unchanged");
        end
        vtw_access(T_SLOT_ROM, 1'b1, 11'h000, 8'h00, rom0);
        vtw_access(T_SLOT_ROM, 1'b1, 11'h000, 8'h00, rom0b);
        vtw_access(T_SLOT_ROM, 1'b1, 11'h001, 8'h00, rom1);
        vtw_access(T_C8_ROM,   1'b1, 11'h000, 8'h00, c8a);
        check(rom0 == rom0b, "slot ROM read is repeatable");
        axi_read(R_STATUS, st);
        check(st_in(st) == 0 && st_out(st) == 0,
              "ROM reads leave the FIFOs untouched");

        // ---- 2. Full command round trip entirely through the fast port ----
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'hA1, rd);   // frame byte 0
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h11, rd);   // frame byte 1
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h22, rd);   // frame byte 2
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h33, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h44, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h55, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h66, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h77, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h88, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h99, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'hAA, rd);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'hBB, rd);
        axi_read(R_STATUS, st);
        check(st_in(st) == 12, "fast-port DATA writes reached the IN FIFO");

        irq_count = 0;
        vtw_access(T_CTRL, 1'b0, 11'h7F1, 8'h02, rd);   // EXECUTE
        axi_read(R_STATUS, st);
        check(st_exec(st), "fast-port CTRL write raised exec_pending");
        check(st_exec_vtw(st), "fast-port command is tagged as vTW");
        check(irq_count == 1, "fast-port EXECUTE pulsed the PS IRQ once");
        axi_read(R_SSS, st);
        check(st[22:0] == vtw_sss_snapshot,
              "fast-port command latched the vTW private switch state");

        // PS drains aligned words and posts one aligned response word. The
        // Apple still sees four bytes in least-significant-first order.
        axi_read(R_IN_HEAD4, st);
        check(st == 32'h332211A1, "packed IN head returns first four bytes");
        axi_pop_read_tight(CTL_POP_IN4, R_IN_HEAD4, st);
        check(st == 32'h77665544,
              "packed IN pop exposes the next word at the minimum gap");

        // The byte view must follow the same registered word. Walk every lane
        // of word two, then cross into word three with the same minimum gap.
        axi_read(R_IN_HEAD, st);
        check(st[8:0] == {1'b1, 8'h44},
              "scalar IN head starts at packed word lane zero");
        axi_pop_read_tight(CTL_POP_IN, R_IN_HEAD, st);
        check(st[8:0] == {1'b1, 8'h55},
              "scalar IN pop advances to lane one");
        axi_pop_read_tight(CTL_POP_IN, R_IN_HEAD, st);
        check(st[8:0] == {1'b1, 8'h66},
              "scalar IN pop advances to lane two");
        axi_pop_read_tight(CTL_POP_IN, R_IN_HEAD, st);
        check(st[8:0] == {1'b1, 8'h77},
              "scalar IN pop advances to lane three");
        axi_pop_read_tight(CTL_POP_IN, R_IN_HEAD, st);
        check(st[8:0] == {1'b1, 8'h88},
              "scalar IN pop crosses the registered word boundary");
        axi_read(R_IN_HEAD4, st);
        check(st == 32'hBBAA9988,
              "packed IN head matches the scalar word-boundary result");
        axi_write(R_CONTROL, CTL_POP_IN4);
        axi_write(R_OUT_PUSH4, 32'h8D7C6B5A);
        axi_read(R_STATUS, st);
        check(!st[30] && st_out(st) == 4,
              "word response stored four bytes before READY");
        axi_write(R_CONTROL, CTL_SET_READY | CTL_ACK_EXEC | CTL_CLR_IN);

        // Poll ready through the fast port.
        vtw_access(T_CTRL, 1'b1, 11'h7F1, 8'h00, rd);
        check(rd[7] && rd[5],
              "fast-port CTRL read returns ready and private fast marker");

        // ---- 3. DATA read is side-effect-free; DPOP advances ----
        vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd);
        vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd2);
        check(rd == 8'h5A && rd2 == 8'h5A,
              "repeated fast DATA read returns the same head (no pop)");
        vtw_access(T_DPOP, 1'b0, 11'h7F2, 8'h00, rd);   // pop
        vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd);
        check(rd == 8'h6B, "fast DPOP advanced the OUT FIFO");
        // A DPOP *read* must not pop.
        vtw_access(T_DPOP, 1'b1, 11'h7F2, 8'h00, rd);
        vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd);
        check(rd == 8'h6B, "fast DPOP read did not pop");
        vtw_access(T_DPOP, 1'b0, 11'h7F2, 8'h00, rd);
        vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd);
        check(rd == 8'h7C, "packed response byte 2 is ordered");
        vtw_access(T_DPOP, 1'b0, 11'h7F2, 8'h00, rd);
        vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd);
        check(rd == 8'h8D, "packed response byte 3 is ordered");
        vtw_access(T_DPOP, 1'b0, 11'h7F2, 8'h00, rd);   // pop last
        axi_read(R_STATUS, st);
        check(st_out(st) == 0 && !st_exec(st),
              "transport drained via the fast port");

        // ---- 3b. Word-boundary prefetch and scalar tail ----
        axi_write(R_OUT_PUSH4, 32'h04030201);
        axi_write(R_OUT_PUSH, 8'h05);
        for (int i = 1; i <= 5; i++) begin
            vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd);
            check(rd == 8'(i),
                  $sformatf("response byte %0d crosses word boundary", i));
            vtw_access(T_DPOP, 1'b0, 11'h7F2, 8'h00, rd);
        end
        axi_read(R_STATUS, st);
        check(st_out(st) == 0, "word plus scalar tail drains exactly");

        // ---- 4. Direct block response contains only the result byte ----
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'h01, rd);
        vtw_access(T_CTRL, 1'b0, 11'h7F1, 8'h01, rd);
        axi_write(R_CONTROL, CTL_POP_IN);
        axi_write(R_OUT_PUSH, 8'h00);
        axi_write(R_CONTROL, CTL_SET_READY | CTL_SET_DIRECT |
                             CTL_ACK_EXEC | CTL_CLR_IN);
        vtw_access(T_CTRL, 1'b1, 11'h7F1, 8'h00, rd);
        check(rd[7:6] == 2'b11,
              "vTW CTRL reports ready plus completed direct copy");
        vtw_access(T_DATA, 1'b1, 11'h7F0, 8'h00, rd);
        check(rd == 8'h00, "direct response retains its result byte");
        vtw_access(T_DPOP, 1'b0, 11'h7F2, 8'h00, rd);
        axi_read(R_STATUS, st);
        check(st_out(st) == 0,
              "direct response has no hidden 512-byte FIFO payload");

        // Native DATA/DPOP also crosses a packed-word boundary. Each Apple
        // cycle leaves ample time for the registered BRAM word to catch up.
        axi_write(R_CONTROL, CTL_CLR_OUT);
        axi_write(R_OUT_PUSH4, 32'h14131211);
        axi_write(R_OUT_PUSH, 8'h15);
        for (int i = 1; i <= 5; i++) begin
            apple_read(16'hCFF0, rd);
            check(rd == 8'(8'h10 + i),
                  $sformatf("native response byte %0d crosses word boundary (got %02h)",
                            i, rd));
            apple_write(16'hCFF2, 8'h00);
        end
        axi_read(R_STATUS, st);
        check(st_out(st) == 0, "native word plus scalar tail drains exactly");

        // ---- 5. Bus path still works after fast-port traffic ----
        sss.sw_ramworks_bank = 8'h12;
        sss.sw_ramwrt = 1'b1;
        apple_write(16'hCFF0, 8'h99);
        axi_read(R_STATUS, st);
        check(st_in(st) == 1, "bus-path DATA write still reaches the IN FIFO");
        apple_write(16'hCFF1, 8'h01);
        axi_read(R_STATUS, st);
        check(st_exec(st) && !st_exec_vtw(st),
              "native command is not tagged for packed acceleration");
        axi_read(R_SSS, st);
        check(!st[22] && st[21:14] == 8'h12 && st[2],
              "native command keeps the motherboard switch snapshot");
        axi_write(R_CONTROL, CTL_POP_IN);
        axi_write(R_OUT_PUSH, 8'h00);
        axi_write(R_CONTROL, CTL_SET_READY | CTL_SET_DIRECT |
                             CTL_ACK_EXEC | CTL_CLR_IN);
        vtw_access(T_CTRL, 1'b1, 11'h7F1, 8'h00, rd);
        check(rd[7] && !rd[6],
              "native command cannot acquire the direct-copy flag");

        // Fill the 1K ring through both transports. Four-byte runs give each
        // transport every byte lane and cross the BRAM word boundary.
        axi_write(R_CONTROL, CTL_CLR_IN);
        for (int i = 0; i < 1024; i++) begin
            if ((i / 4) & 1)
                apple_write(16'hCFF0, 8'(i * 37 + 8'h53));
            else
                vtw_access(T_DATA, 1'b0, 11'h7F0,
                           8'(i * 37 + 8'h53), rd);
        end
        axi_read(R_STATUS, st);
        check(st_in(st) == 1024, "mixed transports fill all 1024 IN bytes");
        apple_write(16'hCFF0, 8'hCA);
        vtw_access(T_DATA, 1'b0, 11'h7F0, 8'hEF, rd);
        axi_read(R_STATUS, st);
        check(st_in(st) == 1024, "full ring drops native and private writes");

        // Wrap the producer while the last three bytes from the first lap
        // remain unread, then check every byte across both sides of the ring.
        for (int i = 0; i < 1021; i++) begin
            axi_read(R_IN_HEAD, st);
            check(st[8:0] == {1'b1, 8'(i * 37 + 8'h53)},
                  $sformatf("full-ring byte %0d preserves its lane", i));
            axi_write(R_CONTROL, CTL_POP_IN);
        end
        for (int i = 1024; i < 1041; i++) begin
            if ((i / 4) & 1)
                apple_write(16'hCFF0, 8'(i * 37 + 8'h53));
            else
                vtw_access(T_DATA, 1'b0, 11'h7F0,
                           8'(i * 37 + 8'h53), rd);
        end
        axi_read(R_STATUS, st);
        check(st_in(st) == 20, "ring wrap retains three old and 17 new bytes");
        for (int i = 1021; i < 1041; i++) begin
            axi_read(R_IN_HEAD, st);
            check(st[8:0] == {1'b1, 8'(i * 37 + 8'h53)},
                  $sformatf("wrapped ring byte %0d stays ordered", i));
            axi_write(R_CONTROL, CTL_POP_IN);
        end
        axi_read(R_STATUS, st);
        check(st_in(st) == 0, "wrapped IN ring drains exactly");

        gs_private_port();
        if (fails == 0) $display("SP SHORTCUT PASS");
        else            $display("SP SHORTCUT FAILED: %0d checks", fails);
        $finish;
    end

    initial begin
        #2ms;
        $display("SP SHORTCUT FAIL: timeout");
        $finish;
    end

endmodule
