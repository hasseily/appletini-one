`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Module Name: apple_bus_write_arbiter
//
// Data/address bus: priority mux (client 0 = highest priority). On simultaneous
//   writers, the highest-priority client's payload wins intact.
// Assert lines (inh/res/irq/rdy/nmi/dma): open-drain OR — any client may pull
//   them active, mirroring real 6502 bus behavior.
//////////////////////////////////////////////////////////////////////////////////

module apple_bus_write_arbiter #(
    parameter NUM_CLIENTS = 1,
    parameter integer FAST_DATA_CLIENT = -1,
    parameter integer FAST_ADDR_CLIENT = -1,
    /* One client may hold the separate IIgs master permission. It never
     * gains INH, and no other client gains anything from it. */
    parameter integer GS_MASTER_CLIENT = -1
) (
    /* Physical-bus ownership interlock. When low, drop the whole request
     * if it needs INH or bus-master ownership. Suppressing only INH or DMA
     * while leaving address, R/W, or data enabled can make the card fight
     * the host. Selected card-read responses set none of the ownership
     * fields and still pass through. */
    input  logic                                      inh_allowed,
    input  logic                                      gs_master_allowed = 1'b0,
    input  logic                                      gs_scratch_cycle = 1'b0,
    input  globals::AppleBus_write [NUM_CLIENTS-1:0] client_writes,
    output globals::AppleBus_write                    ab_write
);

    /* Per-client effective requests after the interlock. */
    globals::AppleBus_write [NUM_CLIENTS-1:0] gated_writes;

    always_comb begin
        for (int i = 0; i < NUM_CLIENTS; i++) begin
            // The IIgs master may own address, R/W and /DMA. It may not
            // drive data as a master or assert INH.
            logic own_allowed;
            own_allowed = inh_allowed ||
                          (i == GS_MASTER_CLIENT && gs_master_allowed);
            gated_writes[i] = client_writes[i];
            // Each ownership bit implies an ownership-dependent tuple.
            // Qualify it directly so another request bit cannot enter its pad path.
            gated_writes[i].wr_addr_rw_en = own_allowed && client_writes[i].wr_addr_rw_en;
            gated_writes[i].wr_dma_data_en = inh_allowed && client_writes[i].wr_dma_data_en;
            gated_writes[i].assert_dma = own_allowed && client_writes[i].assert_dma;
            gated_writes[i].assert_inh = inh_allowed && client_writes[i].assert_inh;
            // The wrapper handles the bounded diagnostic bytes separately.
            // This client never opens either general data path on a IIgs.
            if (i == GS_MASTER_CLIENT && !inh_allowed) begin
                gated_writes[i].wr_data_en = 1'b0;
                gated_writes[i].wr_rw = !gs_scratch_cycle || client_writes[i].wr_rw;
            end
            if (!own_allowed &&
                (client_writes[i].assert_inh ||
                 client_writes[i].assert_dma ||
                 client_writes[i].wr_addr_rw_en ||
                 client_writes[i].wr_dma_data_en))
                gated_writes[i].wr_data_en = 1'b0;
        end
    end

    // ---- Priority mux for data + address bus ----
    // Keep the enable reductions separate from the payload muxes. The enable
    // bits only mean "at least one client is driving"; putting them in the
    // priority loops needlessly ties the board-direction outputs to the full
    // payload selection trees.
    always_comb begin
        ab_write.wr_data       = '0;
        ab_write.wr_addr       = '0;
        ab_write.wr_rw         = 1'b0;
        for (int i = NUM_CLIENTS-1; i >= 0; i--) begin
            if (gated_writes[i].wr_data_en ||
                gated_writes[i].wr_dma_data_en) begin
                ab_write.wr_data = gated_writes[i].wr_data;
            end
            if (gated_writes[i].wr_addr_rw_en) begin
                ab_write.wr_addr = gated_writes[i].wr_addr;
                ab_write.wr_rw   = gated_writes[i].wr_rw;
            end
        end
    end

    /* Keep the fixed fast client as one input to the final reduction. The
     * per-client gate above has already removed every unsafe tuple. */
    generate
        if ((FAST_DATA_CLIENT >= 0) &&
            (FAST_DATA_CLIENT < NUM_CLIENTS)) begin : gen_fast_data_enable
            (* keep = "true" *) logic other_wr_data_en;
            always_comb begin
                other_wr_data_en = 1'b0;
                for (int i = 0; i < NUM_CLIENTS; i++) begin
                    if (i != FAST_DATA_CLIENT) begin
                        other_wr_data_en |= gated_writes[i].wr_data_en;
                    end
                end
                ab_write.wr_data_en =
                    gated_writes[FAST_DATA_CLIENT].wr_data_en |
                    other_wr_data_en;
            end
        end else begin : gen_normal_data_enable
            always_comb begin
                ab_write.wr_data_en = 1'b0;
                for (int i = 0; i < NUM_CLIENTS; i++) begin
                    ab_write.wr_data_en |= gated_writes[i].wr_data_en;
                end
            end
        end
    endgenerate

    always_comb begin
        ab_write.wr_dma_data_en = 1'b0;
        for (int i = 0; i < NUM_CLIENTS; i++) begin
            ab_write.wr_dma_data_en |= gated_writes[i].wr_dma_data_en;
        end
    end

    // Internal ownership metadata travels with the priority payload.
    // Let the placer keep this reduction near its internal consumers.
    generate
        if ((FAST_ADDR_CLIENT >= 0) &&
            (FAST_ADDR_CLIENT < NUM_CLIENTS)) begin : gen_fast_addr_enable
            (* keep = "true" *) logic other_addr_rw_en;
            always_comb begin
                other_addr_rw_en = 1'b0;
                for (int i = 0; i < NUM_CLIENTS; i++) begin
                    if (i != FAST_ADDR_CLIENT) begin
                        other_addr_rw_en |= gated_writes[i].wr_addr_rw_en;
                    end
                end
            end

            assign ab_write.wr_addr_rw_en =
                gated_writes[FAST_ADDR_CLIENT].wr_addr_rw_en || other_addr_rw_en;
        end else begin : gen_normal_addr_enable
            always_comb begin
                ab_write.wr_addr_rw_en = 1'b0;
                for (int i = 0; i < NUM_CLIENTS; i++) begin
                    ab_write.wr_addr_rw_en |= gated_writes[i].wr_addr_rw_en;
                end
            end
        end
    endgenerate

    // ---- Open-drain OR for assert lines ----
    always_comb begin
        ab_write.assert_inh = 1'b0;
        ab_write.assert_res = 1'b0;
        ab_write.assert_irq = 1'b0;
        ab_write.assert_rdy = 1'b0;
        ab_write.assert_nmi = 1'b0;
        ab_write.assert_dma = 1'b0;
        for (int i = 0; i < NUM_CLIENTS; i++) begin
            ab_write.assert_inh |= gated_writes[i].assert_inh;
            ab_write.assert_res |= client_writes[i].assert_res;
            ab_write.assert_irq |= client_writes[i].assert_irq;
            ab_write.assert_rdy |= client_writes[i].assert_rdy;
            ab_write.assert_nmi |= client_writes[i].assert_nmi;
            ab_write.assert_dma |= gated_writes[i].assert_dma;
        end
    end

endmodule

// Only these three physical clients can drive address and R/W. Keep
// their pad requests separate from payload selection and DMA timing.
// The wrapper applies the live isolation, permission and grant checks.
(* KEEP_HIERARCHY = "yes" *)
module apple_bus_pad_requests (
    input  logic legacy, vtw_drive, slot5_drive, slot5_enabled, slot5_visible, force_off,
    input  logic iigs, identity_fault, b1, onee, armed,
    input  logic boot_busy, boot_drive, probe_drive,
    input  logic [15:0] slot5_addr, vtw_addr, boot_addr, probe_addr,
    output logic [15:0] pad_addr,
    output logic legacy_request, gs_request
);
    wire slot5_request = slot5_drive && slot5_enabled && slot5_visible && !force_off;
    assign legacy_request = legacy && (vtw_drive || slot5_request);
    assign gs_request = iigs && !identity_fault && b1 && !onee && armed &&
                        (boot_busy ? boot_drive : probe_drive);

    // Same priority as physical clients 7, 11 and 13. The address has
    // no effect with the drivers off. Check the GS address in parallel
    // with permission and isolation instead of masking it at each gate.
    assign pad_addr = legacy && slot5_request ? slot5_addr :
                      legacy && vtw_drive     ? vtw_addr :
                      boot_busy               ? boot_addr : probe_addr;
endmodule
