`timescale 1ns/1ps

// Drive the connector of the production apple_top, including the board
// handshake, real PHI0 sampling taps, card arbitration and direction pins.
module tb_slot7_pads;
    logic clk = 0, reset_n = 0, phi0 = 0, rw = 1, pin39 = 0, pin35 = 0;
    always #3.75 clk = !clk;
    logic [15:0] address = 0;
    logic [7:0] write_data = 0;
    logic [2:0] connector;
    logic board_write = 0, board_b1, valid, park, parked;
    logic [31:0] command, status;
    wire dir_a, dir_d, main_oe, aux_oe, aux_enable, grant_out;
    wire irq_drive, dma_drive, inh_drive, b1_irq_drive, b1_dma_drive;
    tri1 u22, v19, inh, rdy, nmi, res_n;
    wire reset_release, b1_irq_n, b1_dma_n, b1_inh_n;
    tri [7:0] data;
    tri [15:0] addr;
    tri bus_rw;
    assign addr = address;
    assign bus_rw = rw;
    assign data = rw ? 8'hzz : write_data;
    assign res_n = reset_release ? 1'bz : 1'b0;
    assign v19 = b1_dma_n ? 1'bz : 1'b0;
    assign u22 = b1_irq_n ? 1'bz : 1'b0;
    assign inh = b1_inh_n ? 1'bz : 1'b0;
    logic local_selects = 1, strobe = 1;
    wire iosel_n = !(local_selects && address[15:8] == {5'b11000,connector});
    wire devsel_n = !(local_selects && address[15:4] == {9'h181,connector});
    wire iostrb_n = !(strobe && address[15:11] == 5'h19);
    globals::AxiSimple_common common;
    AxiSimple_if ctrl(), sp(), menu(), dma(), mouse(), disk(), appli(), pct();
    Axi3_read_if hp1r(), audior(), hp3r();
    Axi3_write_if hp1w(), sddw(), hp0w(), hp3w();
    apple_bus_board pads (
        .clk, .rstn(reset_n), .board_command_write(board_write), .board_command(command),
        .board_id_valid(valid), .board_is_b1(board_b1), .board_park_request(park),
        .board_parked(parked), .board_status(status), .main_enable_pad(main_oe),
        .aux_enable_pad(aux_oe), .a3_aux_enable(aux_enable), .b1_dmao_enable(grant_out),
        .irq_drive_low(irq_drive), .dma_drive_low(dma_drive), .inh_drive_low(inh_drive),
        .b1_irq_drive_low(b1_irq_drive), .b1_dma_drive_low(b1_dma_drive),
        .sense_u22(u22), .sense_v19(v19), .sense_w21(inh),
        .b1_irq_drv_n(b1_irq_n), .b1_dma_drv_n(b1_dma_n), .b1_inh_drv_n(b1_inh_n)
    );
    apple_top card (
        .clk, .rstn({4{reset_n}}), .as_common(common), .as_client(ctrl),
        .as_vtw_phasor_wdata(0), .as_vtw_phasor_wstrb(0),
        .smartport_as_client(sp), .boot_menu_as_client(menu), .ps_dma_as_client(dma),
        .mouse_as_client(mouse), .disk2_as_client(disk), .applicard_as_client(appli),
        .pc_transporter_as_client(pct), .axi_hp1_read(hp1r), .axi_hp1_write(hp1w),
        .axi_audio_read(audior), .axi_sdd_write(sddw), .axi_hp0_write(hp0w),
        .axi_hp3_read(hp3r), .axi_hp3_write(hp3w), .frame_en(1'b1),
        .audio_sample_tick(1'b0), .psram_a_i(0), .psram_b_i(0), .eth_d_i(0), .eth_int_n(1'b1),
        .apple_data_pin(data), .apple_addr_pin(addr), .apple_rw_pin(bus_rw),
        .apple_res_pin(res_n), .apple_reset_n_out(reset_release), .apple_phi0_pin(phi0),
        .apple_7m_pin(1'b0), .apple_q3_pin(1'b0), .apple_m2sel_pin(pin39),
        .apple_m2b0_pin(pin35), .apple_iosel_n_pin(iosel_n), .apple_iostrb_n_pin(iostrb_n),
        .apple_devsel_n_pin(devsel_n), .apple_dma_in_pin(1'b1), .apple_inh_pin(inh),
        .apple_irq_pin(board_b1 ? u22 : v19), .apple_dma_pin(board_b1 ? v19 : u22),
        .apple_rdy_pin(rdy), .apple_nmi_pin(nmi), .board_id_valid(valid), .board_is_b1(board_b1),
        .board_park_request(park), .board_status(status), .board_parked(parked),
        .tini_aux_oe_pin(aux_enable), .b1_dmao_enable(grant_out),
        .apple_irq_drive_low(irq_drive), .apple_dma_drive_low(dma_drive),
        .apple_inh_drive_low(inh_drive), .b1_irq_drive_low(b1_irq_drive),
        .b1_dma_drive_low(b1_dma_drive), .tini_addr_dir_pin(dir_a), .tini_data_dir_pin(dir_d)
    );
    task automatic cycle(input logic [15:0] a, input bit read_cycle,
                         input logic [7:0] value, input bit expect_drive);
        bit saw_drive;
        phi0 = 0; address = a; rw = read_cycle; write_data = value;
        repeat (65) @(negedge clk);
        phi0 = 1; saw_drive = 0;
        repeat (65) begin
            @(negedge clk);
            if (dir_a !== 0 || !b1_dma_n || !b1_inh_n) $fatal(1, "unexpected master");
            if (dir_d) begin
                saw_drive = 1;
                if (!expect_drive || data !== value || main_oe !== board_b1)
                    $fatal(1, "unexpected drive at %h data=%h expected=%h", a,data,value);
            end
        end
        if (saw_drive != expect_drive)
            $fatal(1, "no reply at %h B1=%b connector=%d ID=%d", a,board_b1,connector,card.boot_menu_machine_id);
    endtask
    task automatic read_byte(input logic [15:0] a, input logic [7:0] value);
        cycle(a, 1, value, 1);
    endtask
    task automatic write_byte(input logic [15:0] a, input logic [7:0] value);
        cycle(a, 0, value, 0);
    endtask
    task automatic config_write(input logic [31:0] word_value);
        command = word_value; board_write = 1; @(negedge clk);
        board_write = 0; repeat (4) @(negedge clk);
    endtask
    task automatic check_boot(input bit b1, input logic [2:0] slot, input bit gs);
        reset_n = 0; connector = slot; address = 0; phi0 = 0; pin39 = 0;
        repeat (8) @(negedge clk);
        if (main_oe !== 1'bz || aux_oe !== 1'bz) $fatal(1, "identity-invalid pads");
        reset_n = 1;
        config_write(b1 ? 32'hB01D0004 : 32'hB01D0007);
        common.awaddr = 3; common.wdata = 3; common.wstrb = '1;
        ctrl.awvalid = 1; @(negedge clk); ctrl.awvalid = 0;
        repeat (8) cycle(0, 1, 0, 0);
        write_byte('hC02D, 0);
        write_byte('hC007, 0);
        cycle('hC705, 1, 0, 0);
        write_byte('hC006, 0);
        pin39 = !gs;
        read_byte('hC705, 'h03); read_byte('hC703, 'h00);
        read_byte('hC701, 'h20); read_byte('hC707, 'h3C);
        read_byte('hC700, 'hA9); cycle('hCFFF, 1, 0, 0);
        read_byte('hC701, 'h20);
        write_byte('hCA00, 'h70); read_byte('hCA00, 'h70);
        write_byte('hC0F0, 1);
        if (gs) begin
            write_byte('hC0F0, 'h24);
            pin39 = 1; cycle('hC705, 1, 0, 0);
            pin39 = 0; write_byte('hC0F0, 'h27); write_byte('hC0F0, 'h80);
            read_byte('hC705, 'h03);
            if (!card.iigs_live_mask_valid || card.iigs_live_mask != 'h80)
                $fatal(1, "missed map id=%h fault=%b reported=%b mask=%h seen=%b owner=%d session=%b escape=%b",
                    card.boot_menu_machine_id,card.boot_menu_iigs_policy_fault,
                    card.boot_menu_iigs_external_slot_mask_valid,card.iigs_live_mask,
                    card.ssm.iigs_report_seen,card.sss.c8_select,
                    card.boot_menu_card_i.report_session_q,card.boot_menu_card_i.iigs_slot_mask_escape_q);
        end else write_byte('hC0F0, 'h22);
        write_byte('hC0F0, 2);
        read_byte('hC700, 'hC9);
        read_byte('hC701, 'h20); read_byte('hC703, 'h00);
        read_byte('hC705, 'h03); read_byte('hC707, 'h00);
        read_byte('hC70A, 'h4C); read_byte('hC70B, 'h23); read_byte('hC70C, 'hC7);
        read_byte('hC70D, 'h4C); read_byte('hC70E, 'h26); read_byte('hC70F, 'hC7);
        read_byte('hC7FF, 'h0A);
        if (b1 && slot == 7) begin
            local_selects = 0; cycle('hC705, 1, 0, 0); local_selects = 1;
        end
        if (gs) begin
            write_byte('hC02D, 0); cycle('hC705, 1, 0, 0);
        end
        config_write(32'hB01D0008); cycle('hC705, 1, 0, 0);
    endtask
    initial begin
        common = '0;
        ctrl.awvalid=0; sp.awvalid=0; menu.awvalid=0; dma.awvalid=0;
        mouse.awvalid=0; disk.awvalid=0; appli.awvalid=0; pct.awvalid=0;
        for (int rev = 0; rev < 2; rev++)
            for (int slot = 1; slot <= 7; slot++)
                for (int gs = 0; gs < 2; gs++) begin
                    pin35 = slot[0];
                    check_boot(rev[0],slot[2:0],gs[0]);
                end
        $display("PASS physical slot-7 signatures, missed map, handoff and remap in 28 configurations");
        $finish;
    end
endmodule
