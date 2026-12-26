`timescale 1ns/1ps
// Drive the B1 arbiter and track the physical bank independently of the guest.
// A local RAM access must leave the physical selector and grant untouched.
module tb_gs_dma_banks;
    logic clk=0, rstn=0, start=0, valid=0, rw=1, vpa=1;
    always #3.75 clk = !clk;
    int phase, handbacks, selectors, stores;
    logic [1:0] host_step;
    logic [7:0] dma_bank=8'hE0;
    bit flat, sp_request, stop, revoke;
    bit video_full;
    int video_count;
    logic vector_n=1;
    wire sp_grant, sp_bank_valid;
    wire [7:0] sp_bank;
    wire io_visible = dma_bank==8'hE0 || dma_bank==8'hE1 ||
                      (!flat && (dma_bank==0 || dma_bank==1));
    logic [23:0] address;
    logic [7:0] wdata, board_byte;
    wire [7:0] rdata, write_data;
    wire [31:0] transfers;
    wire run, ack, drive_low, owned, abort_request;
    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out;

    // A 975 ns PHI0 with the native helper's $C037 write hidden from the slot.
    wire dma_n = !drive_low;
    apple_b1_dma_owner owner (
        .clk, .board_b1_valid(1'b1), .request(bus_out.assert_dma), .permitted(rstn),
        .phi0_edge(phase==0 || phase==65), .drive_point(phase==35),
        .gs_early(1'b1), .assert_point(phase==0),
        .grant_raw(1'b1), .grant_sample(1'b1), .dma_n_sample(dma_n),
        .dma_drive_low(drive_low), .client_owned(owned), .abort_request
    );
    always @(posedge clk) begin
        phase <= phase==129 ? 0 : phase+1;
        if (run && dut.mirror_full) video_full=1;
        // Keep the final poll on the pins through the data phase even
        // though the controller requests DMA at the address strobe.
        if (!rstn) host_step<=0;
        else if (phase==0) host_step<=bus_out.assert_dma ? 0 : host_step+1'b1;
        if (phase==0 && dut.state==dut.YIELD_BUS) handbacks++;
        // Track the motherboard latch from the pins and the native
        // The native helper restores $E0 before the next poll.
        if (!bus_out.assert_dma) dma_bank<=8'hE0;
        if (phase==0 && bus_out.wr_addr_rw_en && !bus_out.wr_rw) begin
            if (bus_out.wr_addr==16'hC037 && io_visible) begin
                if (dut.state!=dut.SELECT_BANK || write_data===dma_bank)
                    $fatal(1,"unexpected bank select %h -> %h",dma_bank,write_data);
                dma_bank<=write_data;
                selectors++;
            end else if (dut.mirror_active) begin
                if (dma_bank!==1 || bus_out.wr_addr!==16'h2200+video_count ||
                    write_data!==(8'hA5 ^ video_count[7:0]))
                    $fatal(1,"posted video byte %0d at %h/%h = %h",
                           video_count,dma_bank,bus_out.wr_addr,write_data);
                video_count++;
            end else begin
                if (dut.state==dut.SELECT_BANK)
                    $fatal(1,"selector would overwrite %h/%h",dma_bank,bus_out.wr_addr);
                if (bus_out.wr_addr==16'hC037 && dma_bank!==address[23:16])
                    $fatal(1,"guest RAM store reached bank %h",dma_bank);
                if (io_visible && bus_out.wr_addr==16'hC035) flat<=write_data[6];
                // The native CPU stays slow regardless of guest SPEED.7.
                if (write_data!==(io_visible && bus_out.wr_addr==16'hC036 ? wdata & 8'h7F : wdata) ||
                    bus_out.wr_addr!==address[15:0])
                    $fatal(1,"wrong physical write at %h",address);
                stores++;
            end
        end
    end
    always_comb begin
        bus_in='0;
        bus_in.res=rstn;
        bus_in.nmi=1;
        bus_in.phi0=phase>=65;
        bus_in.b1_dma_wait=!owned;
        bus_in.b1_dma_abort=abort_request || revoke;
        bus_in.addr=bus_out.wr_addr;
        bus_in.rw=bus_out.wr_rw;
        bus_in.data=board_byte;
        bus_in.m2sel=1;
        if (!bus_out.wr_addr_rw_en) begin
            bus_in.serve_en=phase==90;
            bus_in.m2sel=host_step<2;
            bus_in.rw=host_step!=1;
            case (host_step)
                0: bus_in.addr=16'hBFEB;
                1: bus_in.addr=16'hC037;
                2: bus_in.addr=16'hBFD4;
                3: bus_in.addr=16'hBFD5;
            endcase
        end
        if (bus_in.m2sel) bus_in.serve_en=0;
    end

    // Each PSRAM request completes one clock after acceptance.
    wire line_valid;
    logic line_done;
    int lines_read, accepts;
    bit sp_selected, sp_changing, sp_ready, sp_reply;
    wire sp_valid, sp_rw;
    wire [2:0] sp_target;
    wire [10:0] sp_offset;
    wire [7:0] sp_data;
    always @(posedge clk) if (sp_valid && sp_ready) accepts++;
    always @(posedge clk) begin
        line_done <= line_valid;
        if (line_valid) begin
            if (!dut.line_rw || !(dut.line_addr inside {24'h02C030,24'hFF8120,24'hFFC700,24'hFFC800,
                                                         24'hFFC300,24'hFFCFF0,24'hFFCFF8}))
                $fatal(1,"wrong PSRAM line %h",dut.line_addr);
            if (dut.line_addr==24'h02C030) lines_read++;
        end
    end
    apple_gs_boot_master dut (
        .clk, .rstn, .start, .stop, .allowed(1'b1), .bus_in, .bus_out,
        // Exercise physical bank changes with the external slot 7 ROM selected.
        .initial_intcxrom(1'b0), .initial_slots(7'h40),
        .ram_mode(2'd0), .sh_rdata(8'h3A), .line_valid,
        .line_accept(line_valid), .line_done, .line_rdata({8{8'hB7}}),
        .data_tick(phase==128), .slot_reply(1'b0), .slot_data(8'd0),
        .disk_tick(phase==117), .disk_data(8'd0), .external_disk(1'b0),
        .sp_selected, .sp_changing, .sp_ready, .sp_reply, .sp_rdata(8'h9C),
        .sp_valid, .sp_rw, .sp_target, .sp_offset, .sp_data,
        .sp_request, .sp_grant, .sp_bank, .sp_bank_valid, .sp_copy(1'b0), .sp_finished(1'b0), .sp_write(1'b0),
        .sp_addr(16'd0), .sp_wdata(8'd0), .valid, .active(1'b1), .rw,
        .vpa, .vda(1'b1), .vector_n, .address, .wdata, .rdata,
        .write_data, .run, .ack, .transfers
    );

    task automatic access(input logic [23:0] addr, input logic [7:0] data,
                          input bit hit=0, store=0, code=1);
        int previous, writes;
        @(negedge clk);
        previous=transfers;
        writes=stores;
        valid=1; address=addr; rw=!store; vpa=code && !store;
        wdata=data; board_byte=hit ? ~data : data;
        while (!ack) begin
            @(negedge clk);
            if (sp_valid) $fatal(1,"unexpected private port at %h",addr);
        end
        if (transfers!=previous+!hit || stores!=writes+store || (!store && rdata!==data))
            $fatal(1,"access %h hit=%b store=%b got %h expected %h transfers %d writes %d",
                   addr,hit,store,rdata,data,transfers-previous,stores-writes);
        @(negedge clk);
        valid=0;
    endtask

    // Exercise both backpressure and a delayed reply. Neither side can
    // repeat an accepted store while the other is busy.
    task automatic private_slot(input logic [23:0] addr, input logic [2:0] target,
                                input bit store=0, withdraw=0);
        int x, n;
        @(negedge clk);
        x=transfers; n=accepts;
        valid=1; address=addr; rw=!store; vpa=0; wdata=8'h42; board_byte=8'h7A;
        wait(sp_valid || ack);
        repeat (4) begin
            @(negedge clk);
            if (!sp_valid || ack || sp_rw!==rw || sp_offset!==addr[10:0] ||
                sp_target!==target || sp_data!==wdata)
                $fatal(1,"private slot request %h",addr);
        end
        // The previous owner can still be high on the edge that
        // latches a new one. Even a ready card must not accept yet.
        sp_ready=1; sp_changing=1;
        @(negedge clk);
        if (sp_valid || ack || accepts!=n) $fatal(1,"accepted stale slot owner at %h",addr);
        sp_changing=0;
        if (withdraw) begin
            sp_selected=0;
            wait(ack);
            if ((!store && rdata!==board_byte) || accepts!=n || transfers!=x+1)
                $fatal(1,"owner loss did not use the bus");
            sp_ready=0;
        end else begin
            repeat (5) begin
                @(negedge clk);
                if (sp_valid || ack) $fatal(1,"repeated or early request at %h",addr);
            end
            sp_reply=1;
            @(negedge clk);
            if (sp_valid || !ack || rdata!==8'h9C || accepts!=n+1 || transfers!=x)
                $fatal(1,"private slot completion %h",addr);
            sp_ready=0; sp_reply=0;
        end
        @(negedge clk);
        valid=0;
    endtask

    task automatic switch_to(input logic [7:0] dest, input bit yield_first=0);
        int returns_before, selects_before;
        returns_before=handbacks;
        selects_before=selectors;
        // Slot reads select the exact bank even with local RAM.
        access({dest,16'hC700},dest);
        if (dma_bank!==dest || handbacks!=returns_before+yield_first ||
            selectors!=selects_before+1)
            $fatal(1,"bank %h wanted %h, handbacks=%0d selects=%0d",
                   dma_bank,dest,handbacks-returns_before,selectors-selects_before);
    endtask

    task automatic request_burst(input logic [7:0] dest, input bit yield_first);
        int returns_before, selects_before;
        returns_before=handbacks;
        selects_before=selectors;
        @(negedge clk);
        valid=1; address=24'hE0C037; rw=0; vpa=0; wdata=dest;
        wait(ack);
        @(negedge clk);
        valid=0;
        if (!sp_bank_valid || sp_bank!==dest || selectors!=selects_before)
            $fatal(1,"guest bank write leaked onto the bus");
        sp_request=1;
        wait(sp_grant);
        @(negedge clk);
        if (dma_bank!==dest || handbacks!=returns_before+yield_first ||
            selectors!=selects_before+1 || sp_bank!==dest)
            $fatal(1,"wrong SmartPort grant for %h",dest);
        sp_request=0;
    endtask

    task automatic post_video(input int count);
        int n;
        n=transfers;
        video_count=0;
        video_full=0;
        for (int i=0; i<count; i++) begin
            @(negedge clk);
            valid=1; address=24'h012200+i; wdata=8'hA5 ^ i[7:0]; rw=0; vpa=0;
            do @(negedge clk); while (!ack);
            if (video_count >= i+1 || !dut.mirror_busy)
                $fatal(1,"video %d waited for pins",i);
            @(negedge clk);
            valid=0;
        end
        if (transfers!=n+video_count || (count>8 && !video_full))
            $fatal(1,"video queue missed backpressure or transfer count");
    endtask

    int old_returns, old_selects;
    initial begin
        repeat (8) @(negedge clk);
        force dut.rom_loaded=1; // preloaded PSRAM, see tb_gs_rom_copy
        rstn=1; start=1;
        @(negedge clk); start=0;
        wait(run);
        // Old mode 0 must use local main, auxiliary and expansion RAM.
        // Include the native helper's address and the bank selector offset.
        access('h001234,'h3A,1);
        access('h01BFE0,'h3A,1);
        access('h02C037,'hB7,1);
        if (lines_read!=1 || selectors || handbacks || dma_bank!==8'hE0)
            $fatal(1,"local RAM used the physical bank selector");
        switch_to('h00);
        switch_to('hE1);
        switch_to('h01);
        old_returns=handbacks; old_selects=selectors;
        access('hFF8123,'hB7,1);
        if (dma_bank!==8'h01 || handbacks!=old_returns || selectors!=old_selects)
            $fatal(1,"ROM miss changed physical bank");
        // The same address in an uninstalled bank still needs a handback.
        access('hFB8123,'hA2);
        if (dma_bank!==8'hFB || handbacks!=old_returns || selectors!=old_selects+1)
            $fatal(1,"expected direct external bank select");
        switch_to('hE1,1);
        request_burst('h00,0);
        request_burst('h01,0);
        wait(dut.grant_cycles==64);
        request_burst('h00,1);
        access('h00C035,'h40,0,1);
        old_returns=handbacks; old_selects=selectors;
        access('h00C037,'h3A,1);
        if (selectors!=old_selects || handbacks!=old_returns || sp_bank!=0)
            $fatal(1,"flat $C037 changed the DMA bank");
        switch_to('hE1,1);
        access('hE0C035,0,0,1);
        access('hFF8123,'hB7,1);
        // A real slot claim is a prerequisite. Recheck the guest map
        // even if the card still sees slot 7 selected at the connector.
        access('h00C700,'hC9);
        sp_selected=1;
        private_slot('h00C700,0);
        private_slot('h01C810,1);
        private_slot('hE0CFF0,2);
        private_slot('hE1CFF1,3,1);
        private_slot('h00CFF2,4,1);
        private_slot('h00CFF5,1);
        private_slot('h00CFF5,1,1);
        access('h00CFF2,'h29); // write-only, no private read response
        access('h00CFFF,'h32);
        access('h00C007,0,0,1);
        access('h00C700,'hB7,1);
        access('h00CFF0,'hB7,1);
        access('h00C006,0,0,1);
        access('h00C02D,0,0,1);
        access('h00C700,'hB7,1);
        access('h00C02D,'h80,0,1);
        access('h00C300,'hB7,1);
        access('h00C800,'hB7,1);
        access('h00CFFF,'h24);
        access('h00C035,'h40,0,1);
        access('h00C700,'h3A,1);
        access('h00CFF0,'h3A,1);
        private_slot('hE0CFF0,2);
        access('hE0C035,0,0,1);
        private_slot('h00CFF0,2,1,1);
        sp_selected=1;
        private_slot('h00CFF0,2,0,1);
        access('h00C800,'h9D);
        $display("PASS GS private SmartPort routing, remaps, stalls and owner loss");
        // Use a fresh grant and a known shadow map. Bank changes and
        // DMA must wait through the final active write as well as the FIFO.
        wait(dut.state==dut.PARK_IN);
        wait(dut.state==dut.DISPATCH);
        switch_to(1);
        access('h019D00,'h80,0,1);
        access('h019DC7,'h00,0,1);
        access('h00C036,0,0,1);
        access('h012200,'hB2,0,1);
        access('h00C036,'h80,0,1);
        old_selects=selectors;
        post_video(24);
        sp_request=1;
        while (video_count<24) begin
            @(negedge clk);
            if (selectors!=old_selects || sp_grant) $fatal(1,"DMA passed queued video");
        end
        sp_request=0;
        if (dut.mirror_busy) $fatal(1,"video did not drain");
        post_video(7);
        stop=1;
        wait(!run);
        @(negedge clk);
        if (video_count!=7 || bus_out.assert_dma || bus_out.wr_addr_rw_en)
            $fatal(1,"stop lost queued video");
        stop=0; start=1;
        @(negedge clk); start=0;
        wait(run);
        switch_to(1);
        post_video(6);
        wait(dut.mirror_active);
        @(negedge clk); revoke=1;
        @(negedge clk); revoke=0;
        if (run || bus_out.assert_dma || bus_out.wr_addr_rw_en || dut.error!=4)
            $fatal(1,"lost grant did not revoke posted video");
        start=1;
        @(negedge clk); start=0;
        wait(run);
        repeat(400) @(negedge clk);
        if (video_count || dut.mirror_busy || transfers)
            $fatal(1,"posted byte escaped into the next session");
        $display("PASS GS posted video queue, pacing, SCBs, DMA, stop and grant loss");
        $display("PASS GS DMA banks: local RAM, direct I/O and SmartPort selects, local ROM and flat handbacks");
        $finish;
    end
    initial begin
        repeat(400000) @(posedge clk);
        $fatal(1,"timeout at %h state=%d host=%d",address,dut.state,host_step);
    end
endmodule
