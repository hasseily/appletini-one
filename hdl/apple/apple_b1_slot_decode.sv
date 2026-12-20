`timescale 1ns / 1ps

module apple_b1_slot_decode (
    input  logic clk,
    input  logic board_b1,
    input  logic enabled,
    input  logic apple_reset_n,
    input  logic sample_en,
    input  logic [15:0] address,
    input  logic iosel_n,
    input  logic iostrb_n,
    input  logic devsel_n,
    input  logic host_unknown = 1'b0,
    input  logic internal_cn,
    input  logic internal_c8,
    input  logic [7:1] virtual_slots,
    input  logic [7:1] expansion_claim,
    output logic [7:1] slot_expansion_claim,
    output logic selected
);
    logic [2:0] physical_slot = 3'd0;
    logic [7:1] expansion_owner = '0;
    logic foreign_claim = 1'b0;
    wire cn = (address[15:11] == 5'h18) && (address[10:8] != 3'd0);
    wire c8 = address[15:11] == 5'h19;
    wire device_io = (address[15:7] == 9'h181) && (address[6:4] != 3'd0);
    wire [2:0] cn_slot = address[10:8];
    wire [2:0] io_slot = address[6:4];
    wire physical_cn = !iosel_n &&
                       (physical_slot == 3'd0 || physical_slot == cn_slot);
    wire virtual_cn = physical_slot != cn_slot &&
                      virtual_slots[cn_slot];
    wire cn_selected = !internal_cn && (physical_cn || virtual_cn);
    wire [7:1] live_expansion_claim = (foreign_claim || internal_c8) ?
                                      '0 : expansion_owner & expansion_claim;
    wire [7:0] cn_slot_mask = 8'h01 << cn_slot;
    logic select_now;

    always_comb begin
        select_now = 1'b1;
        if (cn)
            select_now = cn_selected;
        else if (c8)
            select_now = address != 16'hCFFF && !iostrb_n && (|live_expansion_claim);
        else if (device_io)
            select_now = (!devsel_n && (physical_slot == 0 || physical_slot == io_slot)) ||
                         (io_slot != physical_slot && virtual_slots[io_slot]);
    end

    always_ff @(posedge clk) begin
        // The wrapper captures address and R/W on this same edge. Consumers
        // see a stable tag for both serve_en and data_en.
        if (!board_b1 || !enabled)
            selected <= 1'b1;
        else if (!apple_reset_n)
            selected <= 1'b0;
        else if (sample_en)
            selected <= select_now;
        slot_expansion_claim <= board_b1 ? live_expansion_claim : expansion_claim;

        if (!enabled)
            physical_slot <= 3'd0;
        else if (apple_reset_n && sample_en && cn && !internal_cn && physical_cn)
            physical_slot <= cn_slot;

        if (!enabled || !apple_reset_n || (sample_en && address == 16'hCFFF)) begin
            expansion_owner <= '0;
            foreign_claim <= 1'b0;
        end else if (sample_en && cn && !internal_cn) begin
            // C007 temporarily maps motherboard firmware into Cn. Its
            // instruction fetches never assert slot IOSEL and must leave
            // the peripheral latch intact when C006 restores slot ROM.
            // Before host ID we cannot qualify fast GS cycles with M2SEL.
            // Stack writes can leave our Cn address without IOSEL just
            // before the first C8 fetch. Never reply on that Cn cycle.
            if (cn_selected)
                expansion_owner <= cn_slot_mask[7:1];
            else if (!host_unknown || cn_slot != physical_slot)
                expansion_owner <= '0;
            if (!cn_selected && cn_slot != physical_slot)
                foreign_claim <= 1'b1;
        end
    end
endmodule
