`timescale 1ns/1ps
module tb_gs_guest_dma;
    bit clk, rstn, start, granted, sample;
    bit allowed=1, guest_poll, to_ram, private_video;
    bit [23:0] base=24'h000800;
    globals::gs_ram_map_t guest_map='0;
    always #3.75 clk = !clk;
    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out;
    wire request, copy, step, finished, success, local_valid;
    wire [7:0] value;
    apple_gs_smartport_dma dut(
        .clk, .rstn, .bus_in, .bus_out, .data_tick(sample), .allowed,
        .guest(1'b1), .guest_byte(8'hA7), .guest_grant(granted), .guest_bank_valid(1'b1),
        .guest_bank(base[23:16]), .guest_map, .guest_poll, .guest_private_video(private_video), .local_valid,
        .guest_request(request), .guest_copy(copy), .start, .poll(1'b1),
        .to_ram, .base, .payload(8'd0), .step, .ram_byte(value),
        .success, .finished);

    task automatic acquire;
        start = 1;
        bus_in.phi0 = 1;
        bus_in.m2sel = 0;
        bus_in.addr = 16'hCFF5;
        @(negedge clk);
        start = 0;
        @(negedge clk);
        if (!request || copy || bus_out.assert_dma) $fatal(1, "guest wait");
        granted = 1;
        bus_in.phi0 = 0;
        @(negedge clk);
        if (!copy) $fatal(1, "guest grant");
        bus_in.m2sel = 1;
        bus_in.addr = 16'h800;
        bus_in.phi0 = 1;
    endtask

    // A private card poll starts the same engine while the pins stay parked.
    // Stop before the first byte, then check that the next command can run.
    localparam int REJECT=0, PHYSICAL=1, LOCAL_RAM=2;
    task automatic check_route(input logic [23:0] addr, input int route);
        base = addr;
        start = 1;
        @(negedge clk);
        start = 0;
        if (finished !== (route==REJECT) || request || copy || step || success || local_valid)
            $fatal(1,"bad DMA admission %h route %d",addr,route);
        if (!finished) begin
            @(negedge clk);
            if (request || copy || step || local_valid || finished)
                $fatal(1,"DMA before private poll at %h",addr);
            guest_poll = 1;
            @(negedge clk);
            guest_poll = 0;
            if (local_valid !== (route==LOCAL_RAM) || request !== (route==PHYSICAL) ||
                copy || step || bus_out.assert_dma || bus_out.wr_addr_rw_en)
                $fatal(1,"wrong DMA route at %h expected %d",addr,route);
            allowed = 0;
            @(negedge clk);
            if (!finished || success || step || local_valid || request || copy)
                $fatal(1,"revoked DMA did not cancel %h",addr);
            allowed = 1;
        end
        @(negedge clk);
    endtask

    initial begin
        bus_in = '0;
        bus_in.res = 1;
        bus_in.rw = 1;
        repeat (4) @(negedge clk);
        rstn = 1;
        acquire();
        bus_in.data = 8'h12;
        sample = 1;
        @(negedge clk);
        sample = 0;
        granted = 0;
        bus_in.phi0 = 0;
        @(negedge clk);
        if (step || success || !finished || copy) $fatal(1, "grant loss committed old byte");
        @(negedge clk);
        acquire();
        bus_in.data = 8'h57; // The guest must read local RAM, even when the bus disagrees.
        sample = 1;
        @(negedge clk);
        sample = 0;
        bus_in.phi0 = 0;
        @(negedge clk);
        if (!step || value !== 8'hA7) $fatal(1, "stale guest reply");
        // A one-clock low pulse before the next sample must never duplicate a byte.
        bus_in.phi0 = 1;
        @(negedge clk);
        bus_in.phi0 = 0;
        @(negedge clk);
        bus_in.phi0 = 1;
        if (step || success) $fatal(1, "duplicate step");
        rstn = 0;
        @(negedge clk);
        rstn = 1;
        granted = 0;
        bus_in.m2sel = 1;
        bus_in.addr = 16'hBFD2;
        guest_map.enabled = 1;
        guest_map.text2_shadow = 1;
        check_route(24'h0001FF,REJECT);
        check_route(24'h000200,LOCAL_RAM);
        check_route(24'h00BE00,LOCAL_RAM);
        check_route(24'h00BE01,REJECT);
        check_route(24'h01BDE0,LOCAL_RAM);
        check_route(24'h01BDE1,REJECT);
        check_route(24'h019D00,LOCAL_RAM); // RAM to disk never mirrors
        guest_map.ramrd = 1;
        check_route(24'h001000,REJECT);
        guest_map.ramrd = 0;
        guest_map.ramwrt = 1;
        check_route(24'h011000,REJECT);
        guest_map.ramwrt = 0;
        guest_map.store80 = 1;
        guest_map.page2 = 1;
        check_route(24'h000400,REJECT);
        guest_map.page2 = 0;
        to_ram = 1;
        check_route(24'h001E00,LOCAL_RAM);
        check_route(24'h001E01,PHYSICAL);
        check_route(24'h010BFF,PHYSICAL);
        check_route(24'h010C00,LOCAL_RAM);
        guest_map.inhibit[1] = 1;
        check_route(24'h002000,LOCAL_RAM);
        check_route(24'h012000,PHYSICAL); // SHR still enabled
        private_video = 1;
        check_route(24'h012000,LOCAL_RAM);
        check_route(24'h019B00,LOCAL_RAM);
        check_route(24'h019B01,PHYSICAL);
        check_route(24'h019DC7,PHYSICAL);
        check_route(24'h019DC8,LOCAL_RAM);
        guest_map.inhibit[3] = 1;
        check_route(24'h019CF9,LOCAL_RAM);
        $display("PASS GS guest DMA, grant loss, private polls, mapping, video and range bounds");
        $finish;
    end
endmodule
