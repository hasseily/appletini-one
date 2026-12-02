`timescale 1ns / 1ps

module tb_apple_b1_sense;
    logic clk = 0;
    always #3.75 clk = !clk;
    logic rstn = 0, phi0 = 0, b1 = 0;
    wire [15:0] address = 16'h0800;
    wire [7:0] data = 8'hAA;
    wire rw = 1, high = 1;
    logic u22 = 0, v19 = 1;
    globals::AppleBus_read bus_read;

    apple_bus_wrapper #(.EXTERNAL_BOARD_PADS(1'b1)) wrapper (
        .clk(clk), .rstn(rstn),
        .physical_bus_isolate(1'b0), .dbg_clear(1'b0), .inh_allowed(1'b0),
        .physical_slave_select_ok(1'b1), .physical_irq_allowed(1'b0),
        .gs_m2_qualify(1'b0), .m2sel_active_high(1'b0), .host_is_iiplus(1'b0),
        .iiplus_dma_refresh_active(1'b0), .board_b1_valid(b1),
        .apple_iosel_n_pin(1'b1), .apple_iostrb_n_pin(1'b1), .apple_dma_in_pin(1'b1),
        .apple_irq_sense_n(v19), .apple_dma_sense_n(u22), .apple_inh_sense_n(1'b1),
        .apple_data_pin(data), .apple_addr_pin(address), .apple_rw_pin(rw),
        .apple_phi0_pin(phi0), .apple_m2sel_pin(1'b1), .apple_m2b0_pin(1'b1),
        .apple_devsel_n_pin(1'b1), .apple_res_pin(high), .apple_rdy_pin(high),
        .apple_nmi_pin(high), .tini_5v_pin(1'b0),
        .ab_read(bus_read), .ab_write('0)
    );

    task automatic cycles;
        repeat (4) begin
            #500 phi0 = 1;
            #500 phi0 = 0;
        end
    endtask

    initial begin
        #100 rstn = 1;
        cycles();
        if (bus_read.dma !== 1'b0 || bus_read.irq !== 1'b1)
            $fatal(1, "A3 must read DMA from U22 and IRQ from V19");
        b1 = 1;
        cycles();
        if (bus_read.dma !== 1'b1 || bus_read.irq !== 1'b0)
            $fatal(1, "B1 must read IRQ from U22 and DMA from V19");
        $display("PASS A3 and B1 DMA and IRQ sense");
        $finish;
    end
endmodule
