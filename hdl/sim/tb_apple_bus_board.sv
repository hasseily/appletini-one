`timescale 1ns / 1ps

module tb_apple_bus_board;
    logic clk = 1'b0;
    always #4 clk = !clk;

    logic rstn = 1'b0;
    logic command_write = 1'b0;
    logic [31:0] command = 32'd0;
    logic park_ack = 1'b0;
    logic a3_aux_enable = 1'b1;
    logic b1_dmao_enable = 1'b1;
    logic irq_drive = 1'b0;
    logic dma_drive = 1'b0;
    logic b1_irq_drive = 1'b0;
    logic b1_dma_drive = 1'b0;
    logic inh_drive = 1'b0;
    logic u22_external_low = 1'b0;
    logic v19_external_low = 1'b0;
    tri1 u22;
    tri1 v19;
    tri1 w21;
    tri1 v22;
    wire b1_rdy_drv_n;
    wire main_enable;
    wire aux_enable;
    wire b1_irq_drv_n;
    wire b1_dma_drv_n;
    wire b1_inh_drv_n;
    wire board_valid;
    wire b1;
    wire park_request;
    wire pad_isolate;
    wire [31:0] status;

    assign u22 = u22_external_low ? 1'b0 : 1'bz;
    assign v19 = v19_external_low ? 1'b0 : 1'bz;

    wire accepted_b1;
    // Include reset changes between clocks, when the stored ID still holds.
    always @(rstn or board_valid or park_request or pad_isolate) begin
        #1ps;
        if (pad_isolate !== (!board_valid || park_request))
            $fatal(1, "Pad isolation changed relative to ID and park");
    end

    always @(negedge clk) begin
        #1;
        if (accepted_b1 !== (board_valid && b1)) $fatal(1, "B1 handshake out of phase");
    end

    apple_bus_board dut (
        .clk(clk), .rstn(rstn), .board_command_write(command_write),
        .board_command(command), .board_parked(park_ack),
        .board_id_valid(board_valid), .board_is_b1(b1), .board_b1_valid(accepted_b1),
        .board_park_request(park_request), .board_pad_isolate(pad_isolate),
        .board_status(status),
        .a3_aux_enable(a3_aux_enable), .b1_dmao_enable(b1_dmao_enable),
        .irq_drive_low(irq_drive), .dma_drive_low(dma_drive), .inh_drive_low(inh_drive),
        .b1_irq_drive_low(b1_irq_drive), .b1_dma_drive_low(b1_dma_drive),
        .main_enable_pad(main_enable), .aux_enable_pad(aux_enable),
        .sense_u22(u22), .sense_v19(v19), .sense_w21(w21),
        .rdy_drive_low(inh_drive), .sense_v22(v22), .b1_rdy_drv_n(b1_rdy_drv_n),
        .b1_irq_drv_n(b1_irq_drv_n), .b1_dma_drv_n(b1_dma_drv_n),
        .b1_inh_drv_n(b1_inh_drv_n)
    );

    task automatic write_command(input logic [31:0] value);
        @(negedge clk);
        command = value;
        command_write = 1'b1;
        @(negedge clk);
        command_write = 1'b0;
        #1;
    endtask

    task automatic check_invalid;
        if (board_valid !== 1'b0 || pad_isolate !== 1'b1 ||
            {v22, b1_rdy_drv_n} !== 2'b11 ||
            main_enable !== 1'bz || aux_enable !== 1'bz ||
            {b1_irq_drv_n, b1_dma_drv_n, b1_inh_drv_n} !== 3'b111 ||
            {u22, v19, w21} !== {!u22_external_low, !v19_external_low, 1'b1})
            $fatal(1, "Unidentified board drove a bus control pad");
    endtask

    initial begin
        irq_drive = 1'b1;
        dma_drive = 1'b1;
        b1_irq_drive = 1'b1;
        b1_dma_drive = 1'b1;
        inh_drive = 1'b1;
        #1;
        check_invalid();
        @(negedge clk);
        rstn = 1'b1;
        write_command(32'h0000_0007);
        check_invalid();
        write_command(32'hB01D_0001);
        check_invalid();
        write_command(32'hB01D_0005);
        check_invalid();
        if (status !== 32'hB01D_0001) $fatal(1, "Mixed ID 01 readback");
        write_command(32'hB01D_0006);
        check_invalid();
        if (status !== 32'hB01D_0002) $fatal(1, "Mixed ID 10 readback");

        write_command(32'hB01D_0007);
        check_invalid();
        @(negedge clk);
        if (status !== 32'hB01D_0007 || b1 !== 1'b0 ||
            {main_enable, aux_enable} !== 2'b01 ||
            {u22, v19, w21} !== 3'b000 || {v22, b1_rdy_drv_n} !== 2'b01 ||
            {b1_irq_drv_n, b1_dma_drv_n, b1_inh_drv_n} !== 3'b111)
            $fatal(1, "A3 assertion pads or enable polarity");
        irq_drive = 1'b0;
        dma_drive = 1'b0;
        inh_drive = 1'b0;
        a3_aux_enable = 1'b0;
        u22_external_low = 1'b1;
        #1;
        if ({u22, v19, w21} !== 3'b011 || {v22, b1_rdy_drv_n} !== 2'b11 ||
            {main_enable, aux_enable} !== 2'b00)
            $fatal(1, "A3 sense routing or ONE//e isolation");
        write_command(32'hB01D_0004);
        if (status !== 32'hB01D_0007 || main_enable !== 1'b0)
            $fatal(1, "A valid A3 identity must stay latched");
        write_command(32'hB01D_000F);
        if (!park_request || status !== 32'hB01D_0007 || {v22, b1_rdy_drv_n} !== 2'b11 ||
            {main_enable, aux_enable} !== 2'b10)
            $fatal(1, "A3 park must disable both translators");
        park_ack = 1'b1;
        #1;
        if (status !== 32'hB01D_000F) $fatal(1, "A3 park acknowledgement");
        rstn = 1'b0;
        #1;
        check_invalid();
        if (park_request) $fatal(1, "Park request must clear with reset");

        @(posedge clk); // Keep reset asserted across the fabric edge.
        @(negedge clk);
        rstn = 1'b1;
        park_ack = 1'b0;
        b1_irq_drive = 1'b0;
        b1_dma_drive = 1'b0;
        write_command(32'hB01D_0004);
        check_invalid();
        if (b1 !== 1'b1) $fatal(1, "B1 polarity must settle before enable");
        @(negedge clk);
        if (status !== 32'hB01D_0004 || b1 !== 1'b1 ||
            {main_enable, aux_enable} !== 2'b11 ||
            {u22, v19, w21} !== 3'b011)
            $fatal(1, "B1 idle enable polarity or IRQ sense");
        u22_external_low = 1'b0;
        v19_external_low = 1'b1;
        b1_dmao_enable = 1'b0;
        irq_drive = 1'b1;
        dma_drive = 1'b1;
        #1;
        if ({b1_irq_drv_n, b1_dma_drv_n} !== 2'b11)
            $fatal(1, "A3 assertion signals must not reach B1 drivers");
        b1_irq_drive = 1'b1;
        b1_dma_drive = 1'b1;
        inh_drive = 1'b1;
        #1;
        if ({u22, v19, w21} !== 3'b101 || {v22, b1_rdy_drv_n} !== 2'b10 ||
            {b1_irq_drv_n, b1_dma_drv_n, b1_inh_drv_n} !== 3'b000 ||
            aux_enable !== 1'b0)
            $fatal(1, "B1 sense pins must remain inputs while U334 asserts");
        write_command(32'hB01D_000C);
        if (!park_request || {main_enable, aux_enable} !== 2'b00 || {v22, b1_rdy_drv_n} !== 2'b11 ||
            {b1_irq_drv_n, b1_dma_drv_n, b1_inh_drv_n} !== 3'b111 ||
            v19 !== 1'b0 || status !== 32'hB01D_0004)
            $fatal(1, "B1 park must release drivers and keep DMA sense live");
        v19_external_low = 1'b0;
        b1_dmao_enable = 1'b1;
        park_ack = 1'b1;
        #1;
        if ({main_enable, aux_enable} !== 2'b01 || status !== 32'hB01D_000C)
            $fatal(1, "B1 parked state must pass the incoming grant");
        rstn = 1'b0;
        #1;
        check_invalid();
        // Reset a driving B1 between edges, without first parking it.
        @(posedge clk);
        @(negedge clk);
        rstn = 1'b1;
        park_ack = 1'b0;
        write_command(32'hB01D_0004);
        @(negedge clk);
        #1;
        if ({pad_isolate, b1_dma_drv_n} !== 2'b00)
            $fatal(1, "Expected active B1 drive before reset");
        rstn = 1'b0;
        #1;
        check_invalid();
        $display("A3/B1 pad simulation passed");
        $finish;
    end
endmodule
