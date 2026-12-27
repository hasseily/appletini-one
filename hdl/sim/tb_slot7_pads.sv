`timescale 1ns/1ps

// Drive the connector of the production apple_top, including the board
// handshake, real PHI0 sampling taps, card arbitration and direction pins.
module tb_slot7_pads #(parameter bit RUN_MATRIX = 1);
    logic clk = 0, reset_n = 0, phi0 = 0, rw = 1, pin39 = 0, pin35 = 0;
    always #3.75 clk = !clk;
    logic [15:0] address = 0;
    logic [7:0] write_data = 0;
    logic [2:0] connector;
    logic board_write = 0, board_b1, valid, park, parked;
    logic accepted_b1, board_pad_isolate;
    logic inhibit_pulse = 0;
    logic [31:0] command, status;
    wire dir_a, dir_d, main_oe, aux_oe, aux_enable, grant_out;
    wire irq_drive, dma_drive, inh_drive, b1_irq_drive, b1_dma_drive;
    tri1 u22, v19, inh, rdy, nmi, res_n;
    wire reset_release, b1_irq_n, b1_dma_n, b1_inh_n;
    tri [7:0] data;
    tri [15:0] addr;
    tri bus_rw;
    logic sp_ram = 0, guest = 0;
    logic [7:0] guest_code[0:31];
    // Start the loader at its last line. Check the actual $C037 write
    // and motherboard data taps at the pins, then return what the loader
    // wrote to PSRAM. tb_gs_rom_copy checks both unabridged sweeps.
    logic vector_done = 0;
    logic [63:0] vector_line, reply_line;
    always @(posedge card.gs_boot_busy) if (guest) begin
        force card.gs_boot_master_i.copy_addr = 18'h3FFF8;
        wait (card.gs_boot_master_i.state == card.gs_boot_master_i.SELECT_BANK);
        @(negedge clk);
        release card.gs_boot_master_i.copy_addr;
        wait (card.gs_boot_master_i.slow_copy || card.gs_boot_run || !card.gs_boot_busy);
        if (card.gs_boot_master_i.slow_copy) begin
            // Let the zero offset request a bank handback before
            // skipping to the last slow line of the next grant.
            wait (card.gs_boot_master_i.state == card.gs_boot_master_i.PARK_IN);
            force card.gs_boot_master_i.copy_addr = 18'h1BFF8;
            wait (card.gs_boot_master_i.state == card.gs_boot_master_i.SELECT_BANK);
            @(negedge clk);
            release card.gs_boot_master_i.copy_addr;
        end
    end
    always @(posedge clk) begin
        vector_done <= card.gs_line_valid;
        if (guest && card.gs_line_valid) begin
            if (card.gs_line_rw!==card.gs_boot_run)
                $fatal(1,"wrong ROM direction %h",card.gs_line_addr);
            if (card.gs_line_rw && card.gs_line_addr[23:5]==19'h7FFC0) begin
                for (int j=0; j<8; j++)
                    reply_line[8*j+:8] <= guest_code[card.gs_line_addr[4:0]+j];
            end else if (card.gs_line_rw && card.gs_line_addr==24'hFFF820) begin
                // The floppy program ends at F81F. The CPU can fetch the
                // next byte before the stop request crosses the AXI port.
                for (int j=0; j<8; j++)
                    reply_line[8*j+:8] <= block_byte(16'hF820+j);
            end else if (!card.gs_line_rw && card.gs_line_addr==24'hE1BFF8) begin
                for (int j=0; j<8; j++)
                    if (card.gs_line_wdata[8*j+:8] !== block_byte(16'hBFF8+j))
                        $fatal(1,"wrong slow RAM byte %0d from pads",j);
            end else if (card.gs_line_addr!==24'hFFFFF8)
                $fatal(1,"unexpected ROM line %h",card.gs_line_addr);
            else if (card.gs_line_rw) reply_line <= vector_line;
            else begin
                vector_line <= card.gs_line_wdata;
                for (int j=0; j<8; j++)
                    if (card.gs_line_wdata[8*j+:8] !== (j==4 ? 8'h00 : j==5 ? 8'hF8 : block_byte(16'hFFF8+j)))
                        $fatal(1,"wrong ROM byte %d from pads %h",j,card.gs_line_wdata);
            end
        end
    end
    always @(negedge phi0) if (guest && dir_a && bus_rw && card.gs_boot_run && addr[15:5]==11'h7C0)
        $fatal(1,"mapped guest ROM read reached the pads at %h",addr);
    always @(negedge phi0) if (guest && dir_a && !bus_rw && !card.gs_boot_run)
        if (!dir_d || addr!==16'hC037 || data!==(card.gs_boot_master_i.slow_copy ? 8'hE1 : 8'hFF))
            $fatal(1,"unsafe or missing pre-guest ROM select %h=%h",addr,data);
    initial begin
        force card.vtw_rw_req_ready = card.gs_line_valid;
        force card.vtw_rw_resp_valid = vector_done;
        force card.vtw_rw_resp_rline = reply_line;
    end
    logic floppy_test = 0, ram_ready = 0;
    logic device_test = 0;
    always @(posedge phi0) if (floppy_test) ram_ready <= #365 1;
    always @(negedge phi0) ram_ready <= #30 0;
    // Mega II sees the whole E0/E1 store, including its initial RAM address.
    wire slow_store = device_test && !bus_rw && card.gs_boot_master_i.bank[7:1] == 7'h70;
    // The native CPU resumes with the fast opcode after the final
    // poll. Neither that fetch nor its bank reset selects the slot.
    wire helper_internal = guest && !dir_a && (rw ? address == 16'hBFEB : address == 16'hC037);
    wire guest_ram = guest && dir_a && addr[15:12] != 4'hC && !slow_store;
    wire guest_fast = guest_ram && (card.gs_boot_run || !card.gs_boot_master_i.slow_copy);
    function automatic logic [7:0] block_byte(input logic [15:0] a);
        return a[7:0] ^ {a[13:8], 2'b01};
    endfunction
    // The motherboard lets go of the address bus while a card owns it.
    assign addr = dir_a ? 16'hzzzz : address;
    assign bus_rw = dir_a ? 1'bz : rw;
    logic open_apple = 1;
    assign data = !rw ? write_data : (address == 16'hC061 ? {open_apple,7'd0} : 8'hzz);
    assign data = sp_ram && dir_a && bus_rw ? block_byte(addr) : 8'hzz;
    assign data = guest_ram && bus_rw && (!floppy_test || ram_ready) ?
        (addr == 16'hFFFC ? 8'h00 : addr == 16'hFFFD ? 8'hF8 :
         addr[15:5] == 11'h7C0 ? guest_code[addr[4:0]] : block_byte(addr)) : 8'hzz;
    assign res_n = reset_release ? 1'bz : 1'b0;
    assign v19 = b1_dma_n ? 1'bz : 1'b0;
    assign u22 = b1_irq_n ? 1'bz : 1'b0;
    assign inh = b1_inh_n ? 1'bz : 1'b0;
    logic local_selects = 1, strobe = 1;
    logic incoming_grant = 1, foreign_dma = 0, host_reset = 0, color_clock = 0;
    bit color_ref = 0;
    always #139.68 color_ref = !color_ref;
    wire slot_pin35 = color_clock ? color_ref : pin35;
    assign res_n = host_reset ? 1'b0 : 1'bz;
    assign u22 = foreign_dma && !board_b1 ? 1'b0 : 1'bz;
    assign v19 = foreign_dma && board_b1 ? 1'b0 : 1'bz;
    wire iosel_n = !(local_selects && address[15:8] == {5'b11000,connector});
    wire devsel_n = !(local_selects && address[15:4] == {9'h181,connector});
    wire iostrb_n = !(strobe && addr[15:11] == 5'h19);
    globals::AxiSimple_common common;
    AxiSimple_if ctrl(), sp(), menu(), dma(), mouse(), disk(), appli(), pct();
    Axi3_read_if hp1r(), audior(), hp3r();
    Axi3_write_if hp1w(), sddw(), hp0w(), hp3w();
    apple_bus_board pads (
        .clk, .rstn(reset_n), .board_command_write(board_write), .board_command(command),
        .board_id_valid(valid), .board_is_b1(board_b1), .board_b1_valid(accepted_b1), .board_park_request(park),
        .board_pad_isolate, .board_parked(parked), .board_status(status), .main_enable_pad(main_oe),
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
        .apple_7m_pin(1'b0), .apple_q3_pin(1'b0), .apple_m2sel_pin(pin39 || helper_internal || guest_fast || (sp_ram && dir_a)),
        .apple_m2b0_pin(slot_pin35), .apple_iosel_n_pin(iosel_n), .apple_iostrb_n_pin(iostrb_n),
        .apple_devsel_n_pin(devsel_n), .apple_dma_in_pin(incoming_grant), .apple_inh_pin(inh),
        .apple_irq_pin(v19), .apple_dma_pin(u22),
        .apple_rdy_pin(rdy), .apple_nmi_pin(nmi), .board_id_valid(valid), .board_is_b1(board_b1), .board_b1_valid(accepted_b1),
        .board_park_request(park), .board_pad_isolate(board_pad_isolate || inhibit_pulse),
        .board_status(status), .board_parked(parked),
        .tini_aux_oe_pin(aux_enable), .b1_dmao_enable(grant_out),
        .apple_irq_drive_low(irq_drive), .apple_dma_drive_low(dma_drive),
        .apple_inh_drive_low(inh_drive), .b1_irq_drive_low(b1_irq_drive),
        .b1_dma_drive_low(b1_dma_drive), .tini_addr_dir_pin(dir_a), .tini_data_dir_pin(dir_d)
    );
    // Include inhibits that assert and clear entirely between clock edges.
    // The address LUT takes policy and board isolation on separate pins.
    wire [3:0] local_isolate = {card.apple_bus_wrapper_i.addr_isolate ||
        card.apple_bus_wrapper_i.pad_addr_board_isolate,
        card.apple_bus_wrapper_i.data_isolate, card.apple_bus_wrapper_i.dma_isolate,
        card.rdy_isolate};
    always @(local_isolate or card.physical_bus_output_isolate) begin
        #1ps;
        if (local_isolate !== {4{card.physical_bus_output_isolate}})
            $fatal(1, "Pad isolation differs from original gate: %b vs %b",
                   local_isolate, card.physical_bus_output_isolate);
    end
    // Watch the card's own drivers even when another device holds the wire low.
    always @(negedge clk) begin
        if (card.pad_identity_iigs !== card.machine_identity_iigs)
            $fatal(1, "IIgs pad policy changed on a different edge");
        if (reset_n && card.pct_ab_write.wr_addr_rw_en !== 1'b0)
            $fatal(1, "PC Transporter cannot drive the slot 5 address bus");
        if ({card.onee_addr_q, card.onee_data_q, card.onee_dma_q, card.onee_rdy_q,
             card.onee_bus_q, card.onee_vtw_q} !== {6{card.physical_bus_isolate}})
            $fatal(1, "ONE//e isolation copies changed on a different edge");
        if (card.vtw_enable_eff !== (card.vtw_ctrl_q[0] && (card.onee_enable_effective ||
                                     (!card.physical_bus_isolate && card.vtw_machine_ok_q))))
            $fatal(1, "vTW enable differs from the guard decision");
        if (card.physical_bus_output_isolate !==
            (card.physical_bus_fault_isolate || !card.rstn[1] || !card.rstn[2] || !valid || park))
            $fatal(1, "Connector isolation changed relative to ID and park");
        if (card.physical_bus_output_isolate) begin
            if (dir_d !== 1'b0 || card.apple_bus_wrapper_i.apple_inh_drive_low !== 1'b0)
                $fatal(1, "isolated board enabled a pad during revision handoff");
        end else if (!valid || accepted_b1 !== board_b1) begin
            $fatal(1, "physical pads enabled before board revision settled");
        end else if (card.apple_bus_wrapper_i.b1_drive_without_grant !==
                     (accepted_b1 && card.apple_bus_wrapper_i.physical_addr_rw_en_q &&
                      !(card.apple_bus_wrapper_i.res_clean && card.apple_bus_wrapper_i.b1_dma_owned))) begin
            $fatal(1, "external pad grant guard disagrees with the accepted revision");
        end
        if (valid && !park && foreign_dma &&
            ({dir_a, dma_drive, inh_drive, b1_dma_n, b1_inh_n} !== 5'b00011 ||
             (board_b1 && aux_oe !== 1'b1)))
            $fatal(1, "Appletini took ownership during external DMA");
    end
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
            $fatal(1, "no reply at %h B1=%b connector=%d ID=%d owner=%d selected=%b visible=%b in=%d out=%d",
                   a,board_b1,connector,card.boot_menu_machine_id,card.sss.c8_select,
                   card.physical_slave_select_ok,card.vtw_smartport_visible,
                   card.smartport_card_i.in_count_q,card.smartport_card_i.out_count_q);
    endtask
    // The IIgs bus master through its real registers. A B1 must take the
    // bus after the host poll at $BFD4 and $BFD5 and park on reads; an A3
    // must refuse and leave every master pad alone.
    task automatic gs_master(input bit b1);
        bit saw_dma, saw_addr;
        int phase;
        phase = 0; phi0 = 0;
        saw_dma = 0; saw_addr = 0;
        control_write('hC8, 32'h65D3_0001);
        @(negedge clk);
        if (card.gs_probe_armed_q !== b1)
            $fatal(1, "IIgs master arm state wrong B1=%b", b1);
        if (b1) begin
            control_write('hCC, 32'h4753_1902);
            if (!reset_release) $fatal(1, "reset interrupted an armed IIgs master");
        end
        control_write('hCC, 32'h4753_1901);
        for (int n = 0; n < 280 && !saw_addr; n++) begin
            address = n[0] ? 16'hBFD5 : 16'hBFD4; rw = 1;
            repeat (130) begin
                @(negedge clk);
                phase++;
                phi0 = (phase % 130) >= 65;
                if (!b1_dma_n) saw_dma = 1;
                if (dir_a) begin
                    saw_addr = 1;
                    if (bus_rw !== 1'b1 || b1_dma_n)
                        $fatal(1, "IIgs master drove a write or drove without /DMA");
                end
                if (dir_d || dma_drive || inh_drive || !b1_inh_n)
                    $fatal(1, "IIgs master opened a data, A3 /DMA or INH driver B1=%b", b1);
            end
        end
        // Stop before the guest CPU asks for its first bank select write.
        control_write('hCC, 32'h4753_1900);
        repeat (2) begin
            repeat (130) begin
                @(negedge clk);
                phase++;
                phi0 = (phase % 130) >= 65;
                if (dir_d || dma_drive || inh_drive || !b1_inh_n)
                    $fatal(1, "IIgs master opened a data, A3 /DMA or INH driver at stop B1=%b", b1);
            end
        end
        control_write('hC8, 32'h65D3_0000);
        @(negedge clk);
        if (b1 && (foreign_dma || !incoming_grant)) begin
            // Another card holds /DMA or the grant: give up, drive nothing.
            if (saw_addr || card.gs_boot_status[7:5] != 3'd2)
                $fatal(1, "IIgs master did not yield to another master, error %0d",
                       card.gs_boot_status[7:5]);
        end else if (b1) begin
            if (!saw_dma || !saw_addr || card.gs_boot_status[7:5] != 3'd0)
                $fatal(1, "IIgs master did not take the bus on B1, error %0d",
                       card.gs_boot_status[7:5]);
        end else if (saw_dma || saw_addr || card.gs_boot_busy) begin
            $fatal(1, "an A3 took or tried to take the IIgs bus");
        end
        if (card.gs_probe_armed_q !== 1'b0 || card.gs_boot_busy || dir_a || !b1_dma_n)
            $fatal(1, "IIgs master left armed or driving");
    endtask
    task automatic read_byte(input logic [15:0] a, input logic [7:0] value);
        cycle(a, 1, value, 1);
    endtask
    task automatic write_byte(input logic [15:0] a, input logic [7:0] value);
        cycle(a, 0, value, 0);
    endtask
    task automatic control_write(input logic [7:0] regnum, input logic [31:0] value);
        common.awaddr = regnum; common.wdata = value; common.wstrb = '1;
        ctrl.awvalid = 1; @(negedge clk); ctrl.awvalid = 0;
    endtask
    task automatic select_disk;
        control_write(0, 'hC0);
        common.awaddr = 4; common.wdata = 2; common.wstrb = '1;
        menu.awvalid = 1; @(negedge clk); menu.awvalid = 0;
    endtask
    task automatic push_response(input logic [7:0] regnum, input logic [31:0] value);
        common.awaddr = regnum; common.wdata = value; common.wstrb = '1;
        sp.awvalid = 1; @(negedge clk); sp.awvalid = 0; @(negedge clk);
    endtask
    task automatic read_block;
        // The PS side supplies a known block through its normal response FIFO.
        // Perform the same DATA/DPOP bus pairs as the public ROM read loop.
        write_byte('hCFF0, 1); write_byte('hCFF1, 1);
        push_response(3, 6);
        for (int i = 0; i < 128; i++)
            push_response(5, {8'(i+3),8'(i+2),8'(i+1),8'(i)});
        push_response(3, 8);
        read_byte('hCFF1, 'h80);
        for (int i = 0; i < 512; i++) begin
            read_byte('hCFF0, 8'((i / 4) + (i % 4)));
            write_byte('hCFF2, 0);
        end
    endtask
    // Exercise all three header lengths, the real C8 decode, B1 grant,
    // pad drive windows and the AXI FIFO. Failures must leave the entire
    // original frame available for the ROM's normal copy loop.
    // Start the real guest 65816 at $F800. The CPU issues the same
    // $C037 and $CFF3-5 sequence as GSDMA against the prepared FIFO.
    // Stand in for the resident native helper during each handback.
    int guest_private_setup, guest_private_polls, guest_local_steps, guest_private_reads;
    always @(posedge clk) begin
        if (!card.gs_boot_run) begin
            if (!guest) begin
                guest_private_setup <= 0;
                guest_private_polls <= 0;
                guest_local_steps <= 0;
                guest_private_reads <= 0;
            end
        end else begin
            if (card.gs_sp_valid && (card.ab_read.addr_en || !card.gs_sp_available ||
                                     !card.b1_expansion_claim[7]))
                $fatal(1,"GS private port used a changing or unclaimed slot");
            if (card.gs_sp_valid && card.vtw_sp_req_ready && !card.gs_sp_rw)
                guest_private_setup <= guest_private_setup+1;
            if (card.vtw_sp_resp_valid && card.gs_sp_rw && card.gs_sp_offset != 11'h7F5) begin
                case ({card.gs_sp_target, card.gs_sp_offset})
                    {3'd0,11'h700}: if (card.vtw_sp_resp_rdata !== 8'hC9) $fatal(1,"bad GS C700");
                    {3'd1,11'h001}: if (card.vtw_sp_resp_rdata !== 8'h20) $fatal(1,"bad GS C801");
                    {3'd3,11'h7F1}: if (card.vtw_sp_resp_rdata !== 8'h90) $fatal(1,"bad GS CTRL");
                    default: $fatal(1,"unexpected GS SmartPort read %h",card.gs_sp_offset);
                endcase
                guest_private_reads <= guest_private_reads+1;
            end
            if (card.gs_sp_private_poll) guest_private_polls <= guest_private_polls+1;
            if (card.gs_sp_step && card.gs_sp_local) guest_local_steps <= guest_local_steps+1;
        end
    end

    task automatic guest_block(input bit to_ram, input logic [15:0] base,
                               input logic [7:0] bank, input bit plain);
        logic [15:0] probe;
        bit physical;
        int cycles, bytes, bursts, span, poll, returns;
        bit complete, initialized;
        // Only writes into the enabled video shadow need paced bursts.
        physical = to_ram && !plain;
        probe = plain ? 16'hCFF1 : to_ram ? 16'hC700 : 16'hC801;
        guest_code = '{
            8'h78, 8'hAD, probe[7:0], probe[15:8], // SEI, read private slot ROM, C8 ROM or CTRL
            8'hA9, bank, 8'h8D, 8'h37, 8'hC0,    // select buffer bank
            8'hA9, base[7:0], 8'h8D, 8'hF3, 8'hCF,
            8'hA9, base[15:8], 8'h8D, 8'hF4, 8'hCF,
            8'hA9, to_ram ? 8'hD1 : 8'hD2, 8'h8D, 8'hF5, 8'hCF,
            8'hAD, 8'hF5, 8'hCF, 8'h30, 8'hFB, 8'h80, 8'hFE, // poll, spin
            8'hEA
        };
        initialized = 0;
        guest = 1;
        rw = 1;
        cycles = 0; bytes = 0; bursts = 0; span = 0; complete = 0;
        control_write('hC8, 32'h65D3_0001);
        control_write('hCC, 32'h4753_1901);
        while (card.gs_boot_busy && cycles < 2000) begin
            phi0 = 0;
            // Replay the native helper at the pins, including its bank
            // reset. Seed a distinct local source after the cold RAM clear.
            rw = 1;
            address = 16'hBFEB;
            if (!b1_dma_n || dir_a || card.gs_boot_bus.assert_dma) poll = 0;
            else begin
                case (poll)
                    0: begin address = 16'hC037; rw = 0; write_data = 8'hE0; end
                    1: address = 16'hBFD4;
                    2: address = 16'hBFD5;
                endcase
                poll = poll == 2 ? 0 : poll+1;
            end
            repeat (65) @(negedge clk);
            phi0 = 1;
            repeat (65) @(negedge clk);
            cycles++;
            if (card.gs_boot_run && !initialized) begin
                initialized = 1;
                if (!to_ram) for (int i = base; i < base + 512; i++) begin
                    if (bank[0]) card.vtw_core_top_i.shadow_i.mem_aux[i >> 2][8*(i%4) +: 8] = ~block_byte(i);
                    else card.vtw_core_top_i.shadow_i.mem_main[i >> 2][8*(i%4) +: 8] = ~block_byte(i);
                end
            end
            if (card.gs_boot_run && card.gs_boot_master_i.state==card.gs_boot_master_i.PARK_IN)
                returns++;
            if (dir_a && (addr == probe || (addr >= 16'hCFF3 && addr <= 16'hCFF5)))
                $fatal(1,"private GS SmartPort register reached pins %h",addr);
            if (card.gs_sp_guest_copy) begin
                if (span == 0) bursts++;
                span++;
                if (!dir_a || b1_dma_n || !incoming_grant || card.gs_sp_bus.assert_dma ||
                    card.gs_sp_bus.wr_addr_rw_en || card.gs_boot_status[23:16] !== bank ||
                    addr !== base+bytes || bus_rw !== !to_ram || dir_d !== to_ram ||
                    data !== block_byte(addr) || span > 64)
                    $fatal(1, "guest block byte %d pad %h rw=%b dir=%b data=%h",bytes,addr,bus_rw,dir_d,data);
                bytes++;
            end else span = 0;
            if (!complete && card.gs_boot_fetch == 24'h00F81D) begin
                complete = 1;
                control_write('hCC, 32'h4753_1900);
            end
        end
        guest = 0;
        rw = 1;
        if (guest_private_reads != 1 || guest_private_setup != 3 || guest_private_polls < 2)
            $fatal(1,"GS private reads=%0d setup=%0d polls=%0d status=%h pc=%h",
                   guest_private_reads,guest_private_setup,guest_private_polls,
                   card.gs_boot_status,card.gs_boot_fetch);
        if (physical && returns < 7) $fatal(1,"missing physical DMA handbacks %0d",returns);
        if (!complete || card.gs_boot_busy || card.gs_sp_busy || dir_a || !b1_dma_n ||
            card.gs_boot_status[7:5] || bursts != (physical ? 8 : 0) ||
            bytes != (physical ? 512 : 0) || guest_local_steps != (physical ? 0 : 512))
            $fatal(1,"guest status=%h pc=%h bus=%d local=%d bursts=%d DMA status=%h",
                card.gs_boot_status,card.gs_boot_fetch,bytes,guest_local_steps,bursts,card.smartport_card_i.dma_status_q);
        if (to_ram) for (int i = base; i < base+512; i++) begin
            if ((bank[0] ? card.vtw_core_top_i.shadow_i.mem_aux[i >> 2][8*(i%4) +: 8] :
                           card.vtw_core_top_i.shadow_i.mem_main[i >> 2][8*(i%4) +: 8]) !== block_byte(i))
                $fatal(1,"GS SmartPort RAM mismatch %h:%h",bank,i[15:0]);
        end
        $display("GS vTW SmartPort to_ram=%b bank=%h base=%h bus=%0d local=%0d bursts=%0d cycles=%0d",
                 to_ram,bank,base,bytes,guest_local_steps,bursts,cycles);
        // Read the reset vector through the same registers as the UART dump.
        common.araddr = 'hCF;
        repeat (2) @(negedge clk);
        if (ctrl.rdata[31:16] !== 16'h4754 || ctrl.rdata[9:0] < 8)
            $fatal(1,"missing boot trace %h",ctrl.rdata);
        begin
            bit found;
            found = 0;
            for (int i=0; i<8; i++) begin
                control_write('hCF, i);
                common.araddr = 'hD1;
                repeat (2) @(negedge clk);
                if (ctrl.rdata === 32'h00FF_FDF8) begin
                    common.araddr = 'hD2;
                    repeat (2) @(negedge clk);
                    if (ctrl.rdata[7:0] !== 'hE0 || ctrl.rdata[11] !== 0 ||
                        ctrl.rdata[8] !== 1 || ctrl.rdata[12] !== 0)
                        $fatal(1,"wrong trace bank or flags %h",ctrl.rdata);
                    found = 1;
                end
            end
            if (!found) $fatal(1,"trace missed reset vector");
        end
    endtask
    // Same RAM loop as the branch case in gs_floppy_fixture.a65, here
    // through the physical B1 grant, data taps, pin drivers and slot map.
    int disk_stores;
    always @(posedge clk) if (floppy_test && card.disk2_card_i.ab_io_write) begin
        if (!card.disk2_card_i.q7_q || !card.disk2_card_i.motor_on_q ||
            card.disk2_card_i.ab_read.data !== 8'hD5)
            $fatal(1,"Disk II missed Q7, motor or byte");
        disk_stores++;
    end
    task automatic guest_floppy(input bit external_slot);
        int cycles, previous, stores, shifts;
        bit released;
        control_write(0, 'hC0);
        write_byte('hC02D, external_slot ? 'hC0 : 'h80);
        guest_code = '{
            8'h2C, 8'hE9, 8'hC0, 8'h2C, 8'hEF, 8'hC0,
            8'hA0, 8'h09, 8'hA9, 8'hD5,
            8'h8D, 8'hED, 8'hC0, 8'h2C, 8'hEC, 8'hC0,
            8'hA2, 8'h03, 8'hCA, 8'hD0, 8'hFD,
            8'h24, 8'h00, 8'h88, 8'hD0, 8'hF0,
            8'h2C, 8'hEE, 8'hC0, 8'h2C, 8'hE8, 8'hC0
        };
        disk_stores=0; stores=0; shifts=0; cycles=0; released=0;
        guest=1; floppy_test=1; rw=1;
        control_write('hC8, 32'h65D3_0001);
        control_write('hCC, 32'h4753_1901);
        while (card.gs_boot_busy && cycles<1100) begin
            phi0=0;
            address=cycles[0] ? 16'hBFD5 : 16'hBFD4;
            repeat (65) @(negedge clk);
            phi0=1;
            // 480, 487.5 and 495 ns high. Sweep the FIFO phase.
            repeat (64+cycles%3) @(negedge clk);
            cycles++;
            if (dir_a && addr==16'hC0ED) begin
                if (bus_rw || !dir_d || data!==8'hD5 || !card.gs_disk_timing ||
                    b1_dma_n || (stores && cycles-previous!=32))
                    $fatal(1,"GS floppy pad slot=%b byte=%d gap=%d data=%h",
                           external_slot,stores,cycles-previous,data);
                stores++;
                previous=cycles;
            end
            if (dir_a && addr==16'hC0EC && bus_rw) shifts++;
            if (dir_a && addr==16'hC0E8) begin
                if (card.gs_disk_timing) $fatal(1,"motor off left GS timing active");
                released=1;
                control_write('hCC, 32'h4753_1900);
            end
        end
        guest=0; floppy_test=0;
        if (!released || stores!=9 || shifts!=9 || disk_stores!=(external_slot ? 9 : 0) ||
            card.gs_boot_busy || card.gs_boot_status[7:5] || dir_a || !b1_dma_n)
            $fatal(1,"GS floppy slot=%b status=%h writes=%d shifts=%d Disk II=%d",
                   external_slot,card.gs_boot_status,stores,shifts,disk_stores);
        $display("PASS GS floppy pads external=%b 9 bytes, 32 cycles each",external_slot);
    endtask
    // Run the guest through the real pad samplers, slot decode and video FIFO.
    // RAMWRT makes a mistaken $80xx sample land in the SHR pixel buffer.
    int device_disk_writes, video_writes, device_stores, switched_stores;
    // Tap zero starts at the accepted rise. Check the pins and the single
    // sample strobe through both possible taps, including the real RAM store.
    always @(posedge clk) if (device_test && card.apple_bus_wrapper_i.phi0_rise &&
                              dir_a && !bus_rw && addr inside {16'h8039,16'h803D,16'h80EF,16'hC0EF,16'h80ED,16'hC0ED}) begin
        logic [15:0] initial_addr;
        logic switched;
        initial_addr = addr;
        switched = card.gs_a14_cycle;
        for (int tap = 0; tap <= 47; tap++) begin
            @(negedge clk);
            if (addr !== (initial_addr | (switched && tap >= 9 ? 16'h4000 : 16'h0000)))
                $fatal(1,"device address %h changed at wrong tap %0d", initial_addr, tap);
            if (card.physical_sample_late_en !== (tap == (switched ? 20 : 8)))
                $fatal(1,"bad address strobe for %h at tap %0d", initial_addr, tap);
        end
    end

    always @(posedge clk) if (device_test) begin
        if (card.disk2_card_i.ab_io_write) begin
            if (!({card.disk2_card_i.ab_read.addr,card.disk2_card_i.ab_read.data}
                   inside {24'hC0EFD5,24'hC0ED04,24'hC0ED00}))
                $fatal(1,"unexpected Disk II write during device test");
            device_disk_writes++;
        end
        if (card.physical_ab_read.data_en && !card.physical_ab_read.rw &&
            addr inside {16'hC039,16'hC03D,16'hC0EF,16'hC0ED}) begin
            if (card.physical_ab_read.addr !== addr || card.apple_cycle_capture_i.memory_valid)
                $fatal(1,"device %h captured as %h memory=%b",addr,
                       card.physical_ab_read.addr,card.apple_cycle_capture_i.memory_valid);
            device_stores++;
        end
        if (card.apple_cycle_capture_i.fifo_wr_en &&
            card.apple_cycle_capture_i.record_din.record_kind == apple_cycle_capture_pkg::RECORD_KIND_LEGACY &&
            card.apple_cycle_capture_i.record_din.addr_decode_en) begin
            if (card.apple_cycle_capture_i.record_din.addr_decode !== 24'h018039 ||
                card.apple_cycle_capture_i.record_din.data !== 8'h5A)
                $fatal(1,"false video write %h=%h",card.apple_cycle_capture_i.record_din.addr_decode,
                       card.apple_cycle_capture_i.record_din.data);
            video_writes++;
        end
    end
    task automatic guest_device_writes(input bit external_slot, input bit drive_35, input bit via_ed = 0);
        int cycles, ed_writes;
        bit released;
        logic [15:0] start_addr;
        control_write(0, 'hC0);
        write_byte('hC02D, external_slot ? 'hC0 : 'h80);
        control_write('h20, 1);
        if (!card.native_gs_active) $fatal(1,"missing IIgs video seed");
        guest_code = '{
            8'hA9, 8'hD5, 8'h8D, 8'h05, 8'hC0, // RAMWRT on
            8'h8D, 8'h39, 8'hC0, 8'h8D, 8'h3D, 8'hC0, // SCC, Sound GLU
            drive_35 ? 8'h8D : 8'h9C, 8'h31, 8'hC0, // STA $C031 ($D5 sets bit 6) or STZ
            8'h8D, 8'hEF, 8'hC0, 8'h2C, 8'hEE, 8'hC0, // motor off, Q7 high then low
            8'hA9, 8'h5A, 8'h8F, 8'h39, 8'h80, 8'hE0, // real RAM store at the SCC alias
            8'h8D, 8'h04, 8'hC0, 8'h2C, 8'hE8, 8'hC0 // RAMWRT off, stop
        };
        // GS/OS 6.0.1 raises Q6 before Q7, then writes the mode through
        // Q6. Check both immediate motor off and restoration to mode zero.
        if (via_ed) guest_code = '{
            8'hA9, drive_35 ? 8'h40 : 8'h00, 8'h8D, 8'h31, 8'hC0,
            8'h2C, 8'hED, 8'hC0, 8'h2C, 8'hEE, 8'hC0, 8'h2C, 8'hEF, 8'hC0,
            8'hA9, 8'h04, 8'h8D, 8'hED, 8'hC0,
            8'h2C, 8'hEE, 8'hC0, 8'h2C, 8'hEF, 8'hC0, 8'h9C, 8'hED, 8'hC0,
            8'h2C, 8'hE8, 8'hC0, 8'hEA
        };
        ed_writes=0;
        device_disk_writes=0; video_writes=0; device_stores=0; switched_stores=0;
        cycles=0; released=0; guest=1; device_test=1; rw=1;
        control_write('hC8, 32'h65D3_0001);
        control_write('hCC, 32'h4753_1901);
        while (card.gs_boot_busy && cycles<700) begin
            phi0=0;
            address=cycles[0] ? 16'hBFD5 : 16'hBFD4;
            repeat (65) @(negedge clk);
            start_addr=addr;
            phi0=1;
            repeat (64+cycles%3) @(negedge clk);
            cycles++;
            if (dir_a && !bus_rw && addr inside {16'hC039,16'hC03D,16'hC0EF,16'hC0ED}) begin
                if (!dir_d || data!==(via_ed ? (ed_writes ? 8'h00 : 8'h04) : 8'hD5))
                    $fatal(1,"bad device data at %h",addr);
                if (addr==16'hC0ED) ed_writes++;
                if (addr[7:4]==4'hE && card.gs_boot_master_i.select_35 !== drive_35)
                    $fatal(1,"DISKREG.6 did not select drive_35=%b",drive_35);
                if (addr[7:4]==4'hE && !external_slot && drive_35 && card.gs_disk_timing)
                    $fatal(1,"3.5-inch mode write started 5.25-inch disk timing");
                if (external_slot && addr[7:4]==4'hE) begin
                    if (start_addr!==addr) $fatal(1,"external Disk II used A14 switch");
                end else begin
                    if (start_addr!==(addr & 16'hBFFF) || !slow_store)
                        $fatal(1,"missing slow-bank A14 switch %h -> %h",start_addr,addr);
                    switched_stores++;
                end
            end
            if (dir_a && addr==16'hC0E8) begin
                released=1;
                control_write('hCC, 32'h4753_1900);
            end
        end
        guest=0; device_test=0;
        control_write('h20, 0);
        if (!released || card.gs_boot_busy || card.gs_boot_status[7:5] ||
            ed_writes!=(via_ed ? 2 : 0) || device_stores!=(via_ed ? 2 : 3) ||
            switched_stores!=(via_ed ? (external_slot ? 0 : 2) : (external_slot ? 2 : 3)) ||
            device_disk_writes!=(external_slot ? (via_ed ? 2 : 1) : 0) || video_writes!=!via_ed)
            $fatal(1,"device test external=%b status=%h stores=%d switched=%d disk=%d video=%d",
                   external_slot,card.gs_boot_status,device_stores,switched_stores,device_disk_writes,video_writes);
        $display("PASS GS device writes external=%b drive_35=%b via_ed=%b switched=%0d disk=%0d video=%0d",
                 external_slot,drive_35,via_ed,switched_stores,device_disk_writes,video_writes);
    endtask
    task automatic gs_sp_block(input bit to_ram, input int fault, input bit accelerated = 0,
                               input bit crossing = 0, input bit aux = 0, input bit plain = 0);
        logic [15:0] base;
        logic [7:0] frame[0:10], bank;
        logic [23:0] target;
        int header, bytes, bursts, cycles, burst_bytes;
        bit owned;
        base = plain ? 16'h1013 : aux ? 16'h0BEE : crossing ? 16'hFFF7 :
               fault == 1 ? 16'hBE01 : 16'h4823;
        bank = aux ? 8'h01 : crossing ? (fault == 7 ? 8'hDF : 8'h04) : 0;
        target = {bank, base};
        header = (crossing || aux) ? 11 : to_ram ? 6 : 10;
        for (int i = 0; i < header; i++) frame[i] = i;
        frame[0] = to_ram ? 1 : 2;
        if (crossing || aux) begin
            frame[0] |= 8'h40;
            frame[1] = 3;
            frame[3] = base[7:0];
            frame[4] = base[15:8];
            frame[5] = bank;
            frame[6] = 0;
        end
        push_response(3, 22);
        for (int i = 0; i < header; i++)
            write_byte('hCFF0, frame[i]);
        if (to_ram) begin
            write_byte('hCFF1, (crossing || aux) ? 2 : 1);
            cycle('h4000, 1, 0, 0);
            if (!card.smartport_card_i.dma_read_frame_q)
                $fatal(1, "GS SmartPort read frame missing, header=%d cmd=%h ctrl=%h",
                       card.smartport_card_i.in_count_q,card.smartport_card_i.in_head,
                       card.smartport_card_i.ctrl_val_q);
            push_response(3, 6);
            push_response(2, 0);
            for (int i = 0; i < 512; i++) begin
                if (i % 32 == 0) begin
                    phi0 = !phi0;
                    address = 'h4000;
                    rw = 1;
                end
                push_response(2, block_byte(base+i));
            end
            push_response(3, 26);
            read_byte('hCFF0, 0);
            write_byte('hCFF2, 0);
        end
        cycle('h4000, 1, 0, 0);
        if (!card.smartport_card_i.dma_offer_q)
            $fatal(1, "GS SmartPort disabled avail=%b cap=%b in=%d out=%d exec=%b",
                   card.gs_sp_available,card.smartport_card_i.dma_cap_q,card.smartport_card_i.in_count_q,
                   card.smartport_card_i.out_count_q,card.smartport_card_i.exec_pending_q);
        // READY stays set from the last PS reply until the next EXEC.
        read_byte('hCFF1, 'h90);
        if (accelerated) guest_block(to_ram, base, bank, plain);
        else begin
            write_byte('hC037, fault == 2 ? 1 : bank);
            write_byte('hCFF3, base[7:0]);
            write_byte('hCFF4, base[15:8]);
            write_byte('hCFF5, to_ram ? 'hD1 : 'hD2);
            cycle('h4000, 1, 0, 0);
            bytes = 0; bursts = 0; cycles = 0; owned = 0; burst_bytes = 0;
            sp_ram = 1;
            if (fault == 3) incoming_grant = 0;
            while (card.gs_sp_busy && cycles < 660) begin
                if (card.gs_sp_next_bank) begin
                    if (!crossing || bytes != 9 || dir_a || !b1_dma_n || bank != 4)
                        $fatal(1, "unsafe SmartPort bank change at byte %d", bytes);
                    read_byte('hCFF5, 2);
                    bank = fault == 6 ? 6 : 5;
                    write_byte('hC037, bank);
                end
                phi0 = 0; address = fault == 5 ? 'h4000 : 'hCFF5; rw = 1;
                repeat (65) @(negedge clk);
                phi0 = 1;
                repeat (65) @(negedge clk);
                cycles++;
                if (dir_a) begin
                    if (!owned) begin
                        bursts++;
                        burst_bytes = 0;
                    end
                    if (b1_dma_n || b1_inh_n !== 1 || dma_drive || inh_drive || !incoming_grant)
                        $fatal(1, "GS SmartPort drove without exclusive grant");
                    // A real data cycle at $FFFF lies between two parks.
                    if (addr == 16'hFFFF && !(crossing && bytes == 8)) begin
                        if (dir_d || !bus_rw) $fatal(1, "GS SmartPort wrote during park");
                    end else begin
                        if ({bank,addr} !== target + bytes ||
                            bus_rw !== !to_ram || dir_d !== to_ram ||
                            data !== block_byte(addr) || burst_bytes >= 64)
                            $fatal(1, "GS SmartPort byte %d pad %h rw=%b dir=%b data=%h expected=%h",
                                   bytes, addr, bus_rw, dir_d, data, block_byte(base+bytes));
                        bytes++;
                        burst_bytes++;
                        if (fault == 4 && bytes == 79) incoming_grant = 0;
                    end
                end
                owned = dir_a;
            end
            sp_ram = 0;
            incoming_grant = 1;
            if (card.gs_sp_busy || !b1_dma_n || dir_a ||
                (fault == 0 && (bursts != (crossing ? 9 : 8) || bytes != 512)) ||
                (fault != 0 && bytes != (fault == 4 ? 79 : fault == 6 ? 9 : 0)))
                $fatal(1, "GS SmartPort fault=%d bursts=%d bytes=%d busy=%b", fault, bursts, bytes, card.gs_sp_busy);
            $display("GS SmartPort to_ram=%b fault=%d bytes=%d bursts=%d cycles=%d", to_ram, fault, bytes, bursts, cycles);
        end
        read_byte('hCFF5, fault == 0 ? 1 : 0);
        if (to_ram) begin
            if (card.smartport_card_i.out_count_q !== (fault == 0 ? 0 : 512))
                $fatal(1, "GS SmartPort response count");
            if (fault != 0) read_byte('hCFF0, block_byte(base));
        end else begin
            if (card.smartport_card_i.in_count_q !== header + (fault == 0 ? 512 : 0))
                $fatal(1, "GS SmartPort request count");
            common.araddr = 1;
            repeat (2) @(negedge clk);
            for (int i = 0; i < header + (fault == 0 ? 512 : 0); i++) begin
                if (i % 32 == 0) begin
                    phi0 = !phi0;
                    address = 'h4000;
                    rw = 1;
                end
                if (sp.rdata[7:0] !== (i < header ? frame[i] :
                    (accelerated ? ~block_byte(base+i-header) : block_byte(base+i-header))))
                    $fatal(1, "GS SmartPort command byte %d = %h", i, sp.rdata);
                push_response(3, 1);
            end
        end
    endtask
    task automatic config_write(input logic [31:0] word_value);
        command = word_value; board_write = 1; @(negedge clk);
        board_write = 0; repeat (4) @(negedge clk);
    endtask
    task automatic check_local_isolation;
        connector = 5;
        repeat (8) @(negedge clk);
        reset_n = 1;
        config_write(32'hB01D0004);
        repeat (128) @(negedge clk);
        if (local_isolate !== 0 || !card.onee_reselect_armed)
            $fatal(1, "Quiet connector did not rearm");
        // A short board inhibit must stop all drivers without waiting for clk.
        #1 inhibit_pulse = 1;
        #1;
        if (local_isolate !== 4'hF) $fatal(1, "Late board inhibit");
        inhibit_pulse = 0;
        #1;
        if (local_isolate !== 0) $fatal(1, "Late board recovery");
        control_write('h5B, 1);
        if (local_isolate !== 4'hF || card.onee_selected !== 0)
            $fatal(1, "Request must isolate before selection");
        common.wdata = 0; common.wstrb = 4'b1110; ctrl.awvalid = 1;
        @(negedge clk); ctrl.awvalid = 0;
        if (!card.onee_request_q || !card.onee_selected)
            $fatal(1, "Masked write changed the request");
        control_write('h5B, 0);
        if (local_isolate !== 4'hF) $fatal(1, "Early release during deselect");
        @(negedge clk);
        if (local_isolate !== 0) $fatal(1, "Late release after deselect");
        control_write('h5B, 1);
        repeat (4) @(negedge clk);
        #1 phi0 = 1; @(negedge clk); phi0 = 0;
        repeat (8) @(negedge clk);
        control_write('h5B, 1);
        if (card.onee_request_q || !card.onee_physical_isolation_hold ||
            local_isolate !== 4'hF)
            $fatal(1, "Activity lockout must win over the write and hold isolation");
        repeat (128) @(negedge clk);
        if (local_isolate !== 0) $fatal(1, "Isolation hold did not clear");
        $display("PASS same-edge ONE//e pad isolation and live board inhibit");
    endtask
    task automatic check_boot(input bit b1, input logic [2:0] slot, input bit gs,
                              input bit dma_held);
        reset_n = 0; host_reset = 0; color_clock = 0; pin35 = 0;
        incoming_grant = !dma_held; foreign_dma = dma_held; connector = slot; address = 0; phi0 = 0; pin39 = 0;
        repeat (8) @(negedge clk);
        if (main_oe !== 1'bz || aux_oe !== 1'bz) $fatal(1, "identity-invalid pads");
        reset_n = 1;
        config_write(b1 ? 32'hB01D0004 : 32'hB01D0007);
        control_write(3, 3);
        repeat (8) cycle(0, 1, 0, 0);
        if (card.physical_ab_read.dma !== !dma_held)
            $fatal(1, "wrong /DMA sense at boot B1=%b", b1);
        write_byte('hC068, slot[0] ? 'h10 : 0);
        write_byte('hC02D, 0);
        write_byte('hC007, 0);
        cycle('hC705, 1, 0, 0);
        write_byte('hC006, 0);
        pin39 = !gs;
        read_byte('hC705, 'h03); read_byte('hC703, 'h00);
        read_byte('hC701, 'h20); read_byte('hC707, 'h3C);
        if (dma_held) begin
            // A signature probe alone cannot authorize a host report.
            write_byte('hC0F0, 1); write_byte('hC0F0, 'h22);
            if (card.machine_identity_reported || card.machine_inh_allowed)
                $fatal(1, "external DMA opened an unowned report session");
        end
        read_byte('hC700, 'hA9); cycle('hCFFF, 1, 0, 0);
        cycle('hC800, 1, 0, 0);
        read_byte('hC701, 'h20);
        write_byte('hCA00, 'h70); read_byte('hCA00, 'h70);
        write_byte('hC0F0, 1);
        read_byte('hC800, 'hAD);
        if (gs) begin
            write_byte('hC0F0, 'h24);
            pin39 = 1; cycle('hC705, 1, 0, 0);
            pin39 = 0;
            write_byte('hC068, slot[0] ? 'h10 : 0);
            write_byte('h4000, 'hA5);
            if (card.sss.addr_decode_late !== {7'b0,slot[0],16'h4000})
                $fatal(1, "first GS RAM write after State replay %h", card.sss.addr_decode_late);
            if (b1 && slot == 7 && !dma_held) begin
                write_byte('hC0F0, 'h28); // Seed C022, C029 (SHR), C02B and C034.
                write_byte('hC0F0, 'hF0); write_byte('hC0F0, 'hC1);
                write_byte('hC0F0, 0); write_byte('hC0F0, 0);
            end
            pin35 = slot[0]; color_clock = (slot == 3 || slot == 6);
            write_byte('hC0F0, 'h27); write_byte('hC0F0, 'h80);
            read_byte('hC705, 'h03);
            if (!card.iigs_live_mask_valid || card.iigs_live_mask != 'h80)
                $fatal(1, "missed map id=%h fault=%b reported=%b mask=%h seen=%b owner=%d session=%b escape=%b",
                    card.boot_menu_machine_id,card.boot_menu_iigs_policy_fault,
                    card.boot_menu_iigs_external_slot_mask_valid,card.iigs_live_mask,
                    card.ssm.iigs_report_seen,card.sss.c8_select,
                    card.boot_menu_card_i.report_session_q,card.boot_menu_card_i.iigs_slot_mask_escape_q);
        end else write_byte('hC0F0, 'h22);
        write_byte('hC0F0, 2);
        if (card.boot_menu_machine_id !== (gs ? 4'd4 : 4'd2) ||
            (gs && card.machine_inh_allowed !== 1'b0))
            $fatal(1, "incorrect host policy after slot-7 boot B1=%b GS=%b", b1, gs);
        common.araddr = 'hC8;
        repeat (2) @(negedge clk);
        if (ctrl.rdata[8] !== gs) $fatal(1, "wrong IIgs reset capability");
        if (gs) begin
            // A stale profile requests 65C02, RUN and takeover on a physical GS.
            control_write('h70, 'h403);
            repeat (4) @(negedge clk);
            if (!card.vtw_ctrl_q[10] || card.vtw_core_top_i.cpu_65c02 !== 1'b0 ||
                card.vtw_core_top_i.legacy_cpu_q !== 1'b0 ||
                card.vtw_enable_eff !== 1'b0 || card.vtw_core_run_eff !== 1'b0)
                $fatal(1, "physical GS accepted a CPU override or takeover B1=%b", b1);
            control_write('h70, 0);
            gs_master(b1);
        end
        read_byte('hC700, 'hC9);
        read_byte('hC701, 'h20); read_byte('hC703, 'h00);
        read_byte('hC705, 'h03); read_byte('hC707, 'h00);
        read_byte('hC70A, 'h4C); read_byte('hC70B, 'h23); read_byte('hC70C, 'hC7);
        read_byte('hC70D, 'h4C); read_byte('hC70E, 'h26); read_byte('hC70F, 'hC7);
        read_byte('hC7FF, 'h0A);
        // cycle() returns after 65 fabric clocks (487.5 ns).
        #2.5;
        if (!dir_d || data !== 8'h0A) $fatal(1, "reply lost by 490 ns GS=%b", gs);
        #139;
        if (!dir_d || data !== 8'h0A) $fatal(1, "reply lost before 630 ns GS=%b", gs);
        #1 phi0 = 0;
        #1 if (dir_d) $fatal(1, "reply held past PHI0 fall GS=%b", gs);
        foreign_dma = 0;
        incoming_grant = 1;
        if (b1 && slot == 7) begin
            local_selects = 0; cycle('hC705, 1, 0, 0); local_selects = 1;
        end
        control_write(1, 2); // saved SuperSprite choice
        cycle('hC705, 1, 0, 0);
        write_byte('hC0F3, 0); cycle(0, 1, 0, 0);
        if (card.ss_apple_video !== 0) $fatal(1, "SuperSprite video off failed");
        write_byte('hC0F4, 0); cycle(0, 1, 0, 0);
        if (card.ss_apple_video !== 1) $fatal(1, "SuperSprite video on failed");
        control_write(1, 0);
        read_byte('hC705, 'h03);
        if (gs) begin
            if (slot <= 3) read_block(); // pin 35 high, low or colour reference
            if (b1 && slot == 7 && !dma_held) begin
                pin35 = 0;
                write_byte('hC068, 0);
                // Release the earlier, deliberately unselected C705 access.
                cycle('hCFFF, 1, 0, 0);
                read_byte('hC70A, 'h4C);
                for (int fault = 1; fault <= 5; fault++) gs_sp_block(fault[0], fault);
                gs_sp_block(1, 0);
                gs_sp_block(0, 0);
                gs_sp_block(1, 0, 0, 1);
                gs_sp_block(0, 0, 0, 1);
                gs_sp_block(0, 6, 0, 1); // wrong bank after the first nine bytes
                gs_sp_block(1, 7, 0, 1); // crossing into bank $E0
                gs_sp_block(1, 0, 1);
                gs_sp_block(0, 0, 1);
                gs_sp_block(1, 0, 1, 0, 1);
                gs_sp_block(0, 0, 1, 0, 1);
                gs_sp_block(1, 0, 1, 0, 0, 1);
                gs_sp_block(1, 0, 1, 0, 1, 1);
                guest_floppy(0);
                guest_floppy(1);
                guest_device_writes(0,0);
                guest_device_writes(0,1);
                guest_device_writes(1,0);
                guest_device_writes(1,1);
                guest_device_writes(0,0,1);
                guest_device_writes(0,1,1);
                guest_device_writes(1,0,1);
                guest_device_writes(1,1,1);
            end
            if (b1) begin
                incoming_grant = 0; foreign_dma = 1;
                cycle('h2000, 1, 0, 0);
                if (aux_oe !== 1 || dir_a || !b1_dma_n)
                    $fatal(1, "GS blocked an idle grant or asserted DMA");
                incoming_grant = 1; cycle('h2000, 1, 0, 0);
                if (aux_oe !== 1 || v19 !== 0 || !b1_dma_n)
                    $fatal(1, "GS interfered with another card's DMA");
                foreign_dma = 0;
            end
            write_byte('hC02D, 0); cycle('hC705, 1, 0, 0);
        end
        // A warm reset keeps storage mapped. Select Disk II for the next boot.
        host_reset = 1; repeat (5) cycle(0, 1, 0, 0);
        select_disk();
        host_reset = 0; repeat (5) cycle(0, 1, 0, 0);
        if (gs) begin
            write_byte('hC02D, 'hC0);
            open_apple = 0;
            cycle('hC061, 1, 0, 0);
            open_apple = 1;
            cycle('hC061, 1, 0, 0); // A later game poll must not rearm.
        end
        read_byte('hC700, 'hC9); // ordinary warm reset preserves runtime SmartPort
        if (!gs) begin
            control_write('hCC, 32'h4753_1902);
            if (!reset_release) $fatal(1, "IIgs reset command accepted on IIe");
            cycle('hC061, 1, 0, 0); // enhanced IIe monitor sees Open-Apple
        end else if (slot == 3 || slot == 7) begin
            // The PS menu uses the reset pin only, even on a B1.
            control_write('hCC, 32'h4753_1902);
            repeat (5) cycle(0, 1, 0, 0);
            if (reset_release !== 0 || card.physical_ab_read.res !== 0)
                $fatal(1, "IIgs reset did not reach the connector");
            if (b1 && slot == 7 && !dma_held) begin
                // Skip to the last tick of the CPU0 watchdog.
                force card.gs_reset_timer_q = 23'h7F_FFFF;
                @(negedge clk);
                release card.gs_reset_timer_q;
                repeat (4) @(negedge clk);
                if (!reset_release) $fatal(1, "RESET watchdog failed");
            end else control_write('hCC, 32'h4753_1903);
            repeat (5) cycle(0, 1, 0, 0);
            if (reset_release !== 1 || card.physical_ab_read.res !== 1)
                $fatal(1, "IIgs reset stayed low");
            if (card.boot_menu_card_i.oa_window_timer_q < 32_000_000)
                $fatal(1, "Open Apple window too short for ROM 01 at slow speed");
            pin39 = 1; cycle('hC061, 1, 0, 0);
            if (!card.smartport_active) $fatal(1, "fast address rearmed menu");
            pin39 = 0; cycle('hC061, 1, 0, 0);
            write_byte('hC02D, 'hC0);
            if (card.boot_menu_oa_sample !== 2'b11)
                $fatal(1, "Open Apple sample %b on B1=%b slot=%d",card.boot_menu_oa_sample,b1,slot);
        end else begin
            // A card restart discards the old map and starts a fresh C7 session.
            config_write(32'hB01D0008); cycle('hC705, 1, 0, 0);
            reset_n = 0; repeat (8) @(negedge clk); reset_n = 1;
            config_write(b1 ? 32'hB01D0004 : 32'hB01D0007);
            control_write(3, 3);
            select_disk();
            repeat (8) cycle(0, 1, 0, 0);
        end
        read_byte('hC700, 'hA9);
        write_byte('hC0F0, 1);
        if (gs) begin
            write_byte('hC0F0, 'h24);
            write_byte('hC0F0, 'h27); write_byte('hC0F0, 'hC0);
        end
        write_byte('hC0F0, 2);
        read_byte('hC600, 'hA2); read_byte('hC601, 'h20);
        if (gs && b1 && slot == 7 && !dma_held) begin
            // Match Reboot card on a powered IIgs. The short reset must
            // reach the connector before the sticky board park takes over.
            common.araddr = 'hC8;
            repeat (4) @(negedge clk);
            if ((ctrl.rdata & 'h10F) !== 'h106) $fatal(1, "GS not ready for reboot %h",ctrl.rdata);
            common.araddr = 'hCC;
            repeat (4) @(negedge clk);
            if (ctrl.rdata[31:24] !== 'h19 || ctrl.rdata[4:0] !== 0)
                $fatal(1, "GS master not idle %h",ctrl.rdata);
            common.araddr = 'h09;
            repeat (4) @(negedge clk);
            if (ctrl.rdata[8] !== 1) $fatal(1, "RESET low before Reboot card");
            control_write('hCC, 32'h4753_1902);
            if (res_n !== 0 || card.gs_reset_hold_q !== 1)
                $fatal(1, "GS hold did not assert RESET at the pin");
            // ARM polls the return path through the 280-clock RESET filter.
            repeat (5) cycle(0, 1, 0, 0);
            if (ctrl.rdata[8] !== 0 || res_n !== 0 || card.gs_reset_hold_q !== 1)
                $fatal(1, "GS hold did not reach the RESET status register");
        end
        config_write(32'hB01D0008); cycle('hC705, 1, 0, 0);
        if (gs && b1 && slot == 7 && !dma_held) begin
            if (status[3] !== 1 || parked !== 1 || aux_oe !== 1 || main_oe !== 0 ||
                card.gs_reset_hold_q !== 0 || res_n !== 0 || ctrl.rdata[8] !== 0)
                $fatal(1, "Park did not take over GS RESET and return the DMA grant");
            $display("PASS IIgs Reboot card reset and board park at the connector");
        end
    endtask
    if (RUN_MATRIX) initial begin
        common = '0;
        ctrl.awvalid=0; sp.awvalid=0; menu.awvalid=0; dma.awvalid=0;
        mouse.awvalid=0; disk.awvalid=0; appli.awvalid=0; pct.awvalid=0;
        check_local_isolation();
        if ($test$plusargs("gs_smartport")) begin
            check_boot(1,7,1,0);
            $display("PASS physical slot-7 GS SmartPort");
            $finish;
        end
        for (int rev = 0; rev < 2; rev++)
            for (int slot = 1; slot <= 7; slot++)
                for (int gs = 0; gs < 2; gs++) begin
                    check_boot(rev[0],slot[2:0],gs[0],0);
                    if (slot == 3 || slot == 7)
                        check_boot(rev[0],slot[2:0],gs[0],1);
                end
        $display("PASS physical slot-7 boot in 28 configurations plus 8 with external /DMA held");
        $finish;
    end
endmodule
