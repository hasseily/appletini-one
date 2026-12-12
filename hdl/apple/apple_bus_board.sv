`timescale 1ns / 1ps

module apple_bus_board (
    input  logic        clk,
    input  logic        rstn,
    input  logic        board_command_write,
    input  logic [31:0] board_command,
    input  logic        board_parked,
    output logic        board_id_valid,
    output logic        board_is_b1,
    output logic        board_b1_valid,
    output logic        board_park_request,
    output logic        board_pad_isolate,
    output logic [31:0] board_status,

    input  logic        a3_aux_enable,
    input  logic        b1_dmao_enable,
    input  logic        irq_drive_low,
    input  logic        dma_drive_low,
    input  logic        b1_irq_drive_low,
    input  logic        b1_dma_drive_low,
    input  logic        inh_drive_low,
    input  logic        rdy_drive_low = 1'b0,

    output wire         main_enable_pad, // V18: A3 OE#, B1 OE_EN
    output wire         aux_enable_pad,  // Y20: A3 OE_AUX, B1 DMAO_EN
    inout  wire         sense_u22,       // A3 DMA#, B1 IRQ#
    inout  wire         sense_v19,       // A3 IRQ#, B1 DMA#
    inout  wire         sense_w21,       // INH# on both boards
    inout  wire         sense_v22,       // RDY on both boards
    output logic        b1_rdy_drv_n,    // U21 to U334
    output logic        b1_irq_drv_n,    // U19 to U334
    output logic        b1_dma_drv_n,    // T22 to U334
    output logic        b1_inh_drv_n     // W22 to U334
);
    localparam logic [15:0] BOARD_KEY = 16'hB01D;
    logic [1:0] board_id_q = 2'b10;
    logic board_is_b1_q = 1'b0;
    logic valid_pending_q = 1'b0;
    logic valid_q = 1'b0;
    logic b1_valid_q = 1'b0;
    logic park_q = 1'b0;

    wire keyed_write = board_command_write && board_command[31:16] == BOARD_KEY;
    wire capture_id = rstn && keyed_write && board_command[2] &&
                      !valid_q && !valid_pending_q && !park_q;

    // Let the polarity settle before enabling either pad. Keep the revision
    // stable when reset revokes pad drive, including a reset while parked.
    always_ff @(posedge clk) begin
        if (capture_id) begin
            board_id_q <= board_command[1:0];
            board_is_b1_q <= board_command[1:0] == 2'b00;
        end
        if (!rstn)
            park_q <= 1'b0;
        else if (keyed_write && board_command[3])
            park_q <= 1'b1;
    end

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) begin
            valid_pending_q <= 1'b0;
            valid_q <= 1'b0;
            b1_valid_q <= 1'b0;
        end else begin
            valid_pending_q <= capture_id && (board_command[1] == board_command[0]);
            if (valid_pending_q) begin
                valid_q <= 1'b1;
                // Register the accepted B1 decode on the same handshake edge.
                b1_valid_q <= board_is_b1_q;
            end
        end
    end

    assign board_id_valid = rstn && valid_q;
    assign board_is_b1 = board_is_b1_q;
    assign board_b1_valid = rstn && b1_valid_q;
    assign board_park_request = rstn && park_q;
    // !board_id_valid || board_park_request reduces to a single gate.
    // Reset must revoke drive immediately, even between fabric edges.
    // Keep the reset-qualified park signal for the control handshake.
    assign board_pad_isolate = !rstn || !valid_q || park_q;
    assign board_status = {BOARD_KEY, 12'b0, park_q && board_parked,
                           board_id_valid, board_id_q};

    // V18 has opposite polarity across revisions. The board pulls both
    // enables to their safe levels while the FPGA has no valid identity.
    // B1's DMA grant continues to pass after handback even while parked.
    assign main_enable_pad = !board_id_valid ? 1'bz :
                             (board_is_b1 ? !park_q : park_q);
    assign aux_enable_pad = !board_id_valid ? 1'bz :
                            (board_is_b1 ? b1_dmao_enable : (a3_aux_enable && !park_q));

    wire a3_drive_enabled = board_id_valid && !board_is_b1 && !park_q;
    wire b1_drive_enabled = board_b1_valid && !park_q;

    // A3 asserts on the bidirectional sense lanes. B1 uses the separate
    // LVC07A drivers so reading DMA# observes the bus after release.
    assign sense_u22 = a3_drive_enabled && dma_drive_low ? 1'b0 : 1'bz;
    assign sense_v19 = a3_drive_enabled && irq_drive_low ? 1'b0 : 1'bz;
    assign sense_w21 = a3_drive_enabled && inh_drive_low ? 1'b0 : 1'bz;
    assign sense_v22 = a3_drive_enabled && rdy_drive_low ? 1'b0 : 1'bz;
    assign b1_rdy_drv_n = !(b1_drive_enabled && rdy_drive_low);
    assign b1_irq_drv_n = !(b1_drive_enabled && b1_irq_drive_low);
    assign b1_dma_drv_n = !(b1_drive_enabled && b1_dma_drive_low);
    assign b1_inh_drv_n = !(b1_drive_enabled && inh_drive_low);

endmodule
