`timescale 1ns / 1ps

module tb_apple_b1_bus;
    logic clk = 1'b0;
    always #3.75 clk = !clk;

    logic b1 = 0, request = 0, permitted = 1;
    logic phi0_edge = 0, drive_point = 0, grant = 1, dma_n = 1;
    wire drive_low, pass_grant, owned, abort_request, quiet_return;
    apple_b1_dma_owner #(.PHI0_TIMEOUT_CLKS(32)) dma (
        .clk(clk), .board_b1_valid(b1), .request(request),
        .permitted(permitted), .phi0_edge(phi0_edge), .drive_point(drive_point),
        .grant_raw(grant), .grant_sample(grant), .dma_n_sample(dma_n),
        .dma_drive_low(drive_low), .dmao_enable(pass_grant), .owned(owned),
        .abort_request(abort_request), .quiet_return(quiet_return)
    );

    logic host_unknown = 1;
    logic apple_reset_n = 1, serve_en = 0;
    logic [15:0] address = 16'h0000;
    logic iosel_n = 1, iostrb_n = 1, devsel_n = 1, internal_cn = 0, internal_c8 = 0;
    logic [7:1] virtual_slots = '0, expansion_claim = '0;

    wire [7:1] selected_claim;
    wire selected;
    apple_b1_slot_decode slots (
        .clk(clk), .board_b1(b1), .enabled(b1), .apple_reset_n(apple_reset_n),
        .sample_en(serve_en), .address(address), .iosel_n(iosel_n),
        .iostrb_n(iostrb_n), .devsel_n(devsel_n), .internal_cn(internal_cn),
        .host_unknown, .internal_c8(internal_c8),
        .virtual_slots(virtual_slots), .expansion_claim(expansion_claim),
        .slot_expansion_claim(selected_claim), .selected(selected)
    );

    task automatic step(input int count = 1);
        repeat (count) @(negedge clk);
    endtask

    task automatic acquire;
        phi0_edge = 1;
        step();
        phi0_edge = 0;
        drive_point = 1;
        step();
        drive_point = 0;
        if (pass_grant || drive_low) $fatal(1, "must block DMA OUT first");
        step(3);
        if (pass_grant || drive_low) $fatal(1, "DMA OUT block interval shortened");
        step();
        if (!drive_low || owned) $fatal(1, "driver assertion is not physical ownership");
        dma_n = 0;
        step();
        if (!owned || pass_grant) $fatal(1, "sensed /DMA low should allow driving");
    endtask

    task automatic handback;
        step(12);
        if (drive_low || owned || pass_grant) $fatal(1, "must wait for sensed high");
        dma_n = 1;
        step();
        if (!pass_grant) $fatal(1, "should pass grant after /DMA reads high");
    endtask

    task automatic access(input logic [15:0] addr, input logic expected);
        address = addr;
        serve_en = 1;
        step();
        if (selected !== expected) $fatal(1, "selection at %04x was %b", addr, selected);
        serve_en = 0;
    endtask

    initial begin
        step();
        request = 1;
        phi0_edge = 1;
        drive_point = 1;
        step(3);
        if (drive_low || !pass_grant) $fatal(1, "invalid board/clock");
        b1 = 1;
        grant = 0;
        step(3);
        if (drive_low || !pass_grant) $fatal(1, "no DMA grant");
        drive_point = 0;
        grant = 1;
        step(2);
        acquire();
        if (quiet_return !== 0) $fatal(1,"first grant inherited cache history");
        request = 0;
        handback();
        request = 1;
        acquire();
        if (quiet_return !== 1) $fatal(1,"lost quiet return");
        request = 0;
        handback();

        // A downstream master leaves DMA IN alone but asserts /DMA.
        dma_n = 0;
        step(2);
        dma_n = 1;
        step(2);
        request = 1;
        acquire();
        if (quiet_return !== 0) $fatal(1,"missed downstream DMA");
        request = 0;
        handback();

        // Even a grant loss wholly between clock edges spoils the gap.
        #1 grant = 0;
        #1 grant = 1;
        step(5);
        request = 1;
        acquire();
        if (quiet_return !== 0) $fatal(1,"missed upstream grant loss");
        request = 0;
        step(3);
        phi0_edge = 1;
        step();
        phi0_edge = 0;
        handback();
        request = 1;
        acquire();
        if (quiet_return !== 0) $fatal(1,"trusted a late /DMA release");
        request = 0;
        handback();

        request = 1;
        acquire();
        if (quiet_return !== 1) $fatal(1,"quiet return did not recover");
        #1 grant = 0;
        #1;
        if (drive_low || owned || pass_grant)
            $fatal(1, "asynchronous grant loss");
        #1 grant = 1;
        #1;
        if (drive_low || owned) $fatal(1, "short grant loss must stay latched");
        step(3);
        if (!abort_request) $fatal(1, "short grant loss must reach the client");
        handback();
        request = 0;
        step(2);

        request = 1;
        acquire();
        step(32);
        if (!abort_request) $fatal(1, "PHI0 stopped without abort");
        handback();
        request = 0;
        step(2);

        request = 1;
        acquire();
        permitted = 0;
        handback();
        request = 0;
        step(2);

        // A GS cannot master the physical bus, even with a pending request.
        permitted = 0;
        request = 1;
        for (int level = 0; level < 2; level++) begin
            grant = level[0];
            dma_n = level[0];
            step(6);
            if (!pass_grant || drive_low || owned) $fatal(1, "GS priority chain");
        end
        request = 0;
        for (int slot = 1; slot <= 7; slot++) begin
            b1 = 0; step(); b1 = 1;
            virtual_slots = 7'h40;
            iosel_n = slot != 7;
            access(16'hC705, 1);
            iosel_n = 0;
            access(16'hC000 + slot * 256, 1);
            iosel_n = 1; devsel_n = 1;
            virtual_slots = '1;
            access(16'hC000 + slot * 256, 0);
            access(16'hC080 + slot * 16, 0);
            devsel_n = 0;
            access(16'hC080 + slot * 16, 1);
        end
        b1 = 0; step(); b1 = 1;
        virtual_slots = '0;
        devsel_n = 1;
        access(16'hC600, 0); // Other card before Apple host identification.
        access(16'hCFFF, 0);
        iosel_n = 0;
        access(16'hC700, 1); // Learn physical slot with /IOSEL.
        expansion_claim[7] = 1;
        iosel_n = 1;
        access(16'hC800, 0); // Ownership alone cannot grant a reply.
        iostrb_n = 0;
        access(16'hC800, 1);
        access(16'hC713, 0); // No IOSEL during two fast stack pushes.
        access(16'hC713, 0);
        access(16'hC800, 1); // No intervening slot fetch.
        host_unknown = 0;
        access(16'hC700, 0); // Learned physical slot still needs /IOSEL.
        access(16'hC800, 0);
        access(16'hCFFF, 0);
        iosel_n = 0;
        access(16'hC701, 1);
        iosel_n = 1;
        access(16'hC600, 0); // Foreign slot may own C8.
        iosel_n = 0;
        access(16'hC701, 1); // Reselecting ourselves cannot evict that card.
        iosel_n = 1;
        access(16'hC800, 0);
        access(16'hCFFF, 0);
        virtual_slots[6] = 1;
        access(16'hC600, 1); // Configured virtual slot, after host ID.
        expansion_claim[6] = 1;
        // Enhanced //e HOME switches in motherboard firmware with C007,
        // fetches code in C1xx/C2xx, then switches it out with C006.
        // There is no slot select or CFFF access in this sequence.
        internal_cn = 1;
        internal_c8 = 1;
        access(16'hC100, 0);
        access(16'hC200, 0);
        access(16'hC800, 0);
        internal_cn = 0;
        internal_c8 = 0;
        access(16'hC800, 1);
        if (selected_claim[7] || !selected_claim[6])
            $fatal(1, "only the current expansion owner may serve C8");
        devsel_n = 1;
        access(16'hC0F0, 0);
        devsel_n = 0;
        access(16'hC0F0, 1);
        apple_reset_n = 0;
        step();
        apple_reset_n = 1;
        access(16'hC800, 0);
        b1 = 0;
        step();
        b1 = 1;

        virtual_slots = '0;
        access(16'hC700, 0);
        access(16'hCFFF, 0);
        virtual_slots[7] = 1; // Existing /M2SEL and live C02D gate opened.
        access(16'hC700, 1);
        access(16'hC800, 1);
        $display("PASS B1 DMA grant, PHI0 watchdog, park and slot decoding");
        $finish;
    end
endmodule
