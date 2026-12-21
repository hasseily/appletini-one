`timescale 1ns / 1ps

module tb_apple_bus_addr_enable;
    localparam int NUM_CLIENTS = 12;
    localparam int FAST_CLIENT = 11;

    logic inh_allowed;
    globals::AppleBus_write [NUM_CLIENTS-1:0] client_writes;
    globals::AppleBus_write ab_write;
    globals::AppleBus_write ab_write_fallback;
    int failures;

    // Compare the dedicated pad requests to the full 14-client path,
    // including conflicting identities, disabled slots and handoff.
    logic legacy, vtw_drive, slot5_drive, slot5_enabled, slot5_visible, force_off;
    logic iigs, identity_fault, b1, onee, armed, boot_busy, boot_drive, probe_drive;
    wire legacy_request, gs_request;
    wire [15:0] slot5_addr = 16'h1234, vtw_addr = 16'h5678;
    wire [15:0] boot_addr = 16'h9ABC, probe_addr = 16'hDEF0;
    wire [15:0] pad_addr;
    apple_bus_pad_requests pads (.*);
    wire gs_allowed = iigs && !identity_fault && b1 && !onee && armed;
    globals::AppleBus_write [13:0] requests;
    globals::AppleBus_write physical;
    always_comb begin
        requests = '0;
        requests[7].wr_addr_rw_en = slot5_enabled && slot5_visible && !force_off && slot5_drive;
        requests[11].wr_addr_rw_en = (legacy || onee) && vtw_drive;
        requests[13].wr_addr_rw_en = gs_allowed && (boot_busy ? boot_drive : probe_drive);
        requests[7].wr_addr = slot5_addr;
        requests[11].wr_addr = vtw_addr;
        requests[13].wr_addr = boot_busy ? boot_addr : probe_addr;
    end
    apple_bus_write_arbiter #(
        .NUM_CLIENTS(14), .FAST_ADDR_CLIENT(11), .GS_MASTER_CLIENT(13)
    ) physical_arbiter (
        .inh_allowed(legacy), .gs_master_allowed(gs_allowed),
        .client_writes(requests), .ab_write(physical)
    );

    apple_bus_write_arbiter #(
        .NUM_CLIENTS(NUM_CLIENTS),
        .FAST_ADDR_CLIENT(FAST_CLIENT)
    ) dut (
        .inh_allowed(inh_allowed),
        .client_writes(client_writes),
        .ab_write(ab_write)
    );

    apple_bus_write_arbiter #(
        .NUM_CLIENTS(NUM_CLIENTS)
    ) fallback_dut (
        .inh_allowed(inh_allowed),
        .client_writes(client_writes),
        .ab_write(ab_write_fallback)
    );

    task automatic clear_clients;
        client_writes = '{default: '0};
        #1;
    endtask

    task automatic check(input logic condition, input string message);
        if (!condition) begin
            $error("FAIL: %s", message);
            failures++;
        end
    endtask

    initial begin
        failures = 0;
        for (int mask = 0; mask < (1 << 14); mask++) begin
            {legacy, vtw_drive, slot5_drive, slot5_enabled, slot5_visible, force_off,
             iigs, identity_fault, b1, onee, armed, boot_busy, boot_drive, probe_drive} = mask[13:0];
            #1;
            check((legacy_request || gs_request) === physical.wr_addr_rw_en,
                  $sformatf("physical pad request mask %04h", mask));
            if (physical.wr_addr_rw_en)
                check(pad_addr === physical.wr_addr, $sformatf("pad address mask %04h", mask));
        end
        inh_allowed = 1'b1;
        clear_clients();
        check(!ab_write.wr_addr_rw_en, "idle address direction");

        // Prove the factored production form matches the generic reduction
        // for every possible client-enable mask.
        for (int mask = 0; mask < (1 << NUM_CLIENTS); mask++) begin
            clear_clients();
            for (int i = 0; i < NUM_CLIENTS; i++) begin
                client_writes[i].wr_addr_rw_en = mask[i];
            end
            #1;
            check(ab_write.wr_addr_rw_en === (mask != 0),
                  $sformatf("factored OR mask %03h", mask));
            check(ab_write.wr_addr_rw_en === ab_write_fallback.wr_addr_rw_en,
                  $sformatf("factored/fallback match mask %03h", mask));
        end

        // Each client must reach the final OR, including the placed vTW input.
        for (int i = 0; i < NUM_CLIENTS; i++) begin
            clear_clients();
            client_writes[i].wr_addr_rw_en = 1'b1;
            #1;
            check(ab_write.wr_addr_rw_en,
                  $sformatf("client %0d asserts address direction", i));
            client_writes[i].wr_addr_rw_en = 1'b0;
            #1;
            check(!ab_write.wr_addr_rw_en,
                  $sformatf("client %0d releases address direction", i));
        end

        // The INH safety gate must still drop a dependent address drive.
        for (int i = 0; i < NUM_CLIENTS; i++) begin
            clear_clients();
            client_writes[i].assert_inh = 1'b1;
            client_writes[i].wr_addr_rw_en = 1'b1;
            client_writes[i].wr_data_en = 1'b1;
            client_writes[i].wr_dma_data_en = 1'b1;
            client_writes[i].assert_dma = 1'b1;
            inh_allowed = 1'b0;
            #1;
            check(!ab_write.assert_inh && !ab_write.assert_dma &&
                  !ab_write.wr_addr_rw_en && !ab_write.wr_data_en &&
                  !ab_write.wr_dma_data_en,
                  $sformatf("client %0d unsafe tuple blocked atomically", i));
            inh_allowed = 1'b1;
            #1;
            check(ab_write.assert_inh && ab_write.assert_dma &&
                  ab_write.wr_addr_rw_en && ab_write.wr_data_en &&
                  ab_write.wr_dma_data_en,
                  $sformatf("client %0d safe tuple restored", i));

            // Each ownership field must close the whole request even if a
            // faulty client omits DMA# or presents its tuple out of order.
            clear_clients();
            inh_allowed = 1'b0;
            client_writes[i].wr_data_en = 1'b1;
            client_writes[i].wr_addr_rw_en = 1'b1;
            #1;
            check(!ab_write.wr_addr_rw_en && !ab_write.wr_data_en,
                  $sformatf("client %0d address-only master blocked", i));
            clear_clients();
            client_writes[i].wr_data_en = 1'b1;
            client_writes[i].wr_dma_data_en = 1'b1;
            #1;
            check(!ab_write.wr_dma_data_en && !ab_write.wr_data_en,
                  $sformatf("client %0d DMA-data-only master blocked", i));
            clear_clients();
            client_writes[i].wr_data_en = 1'b1;
            #1;
            check(ab_write.wr_data_en && !ab_write.wr_addr_rw_en &&
                  !ab_write.wr_dma_data_en && !ab_write.assert_dma &&
                  !ab_write.assert_inh,
                  $sformatf("client %0d selected slave read remains enabled", i));
        end

        inh_allowed = 1'b1;

        // A handoff between vTW and another bus master must never create a
        // low pulse while either same-edge request remains asserted.
        clear_clients();
        client_writes[FAST_CLIENT].wr_addr_rw_en = 1'b1;
        #1;
        check(ab_write.wr_addr_rw_en, "vTW owns address direction");
        client_writes[7].wr_addr_rw_en = 1'b1;
        #1;
        check(ab_write.wr_addr_rw_en, "vTW and Applicard overlap");
        client_writes[FAST_CLIENT].wr_addr_rw_en = 1'b0;
        #1;
        check(ab_write.wr_addr_rw_en, "Applicard holds after vTW release");
        client_writes[7].wr_addr_rw_en = 1'b0;
        #1;
        check(!ab_write.wr_addr_rw_en, "last address owner releases");

        if (failures != 0) begin
            $fatal(1, "APPLE BUS ADDR ENABLE FAIL: %0d checks", failures);
        end
        $display("APPLE BUS ADDR ENABLE PASS");
        $finish;
    end
endmodule
