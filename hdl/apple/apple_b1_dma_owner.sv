`timescale 1ns / 1ps

module apple_b1_dma_owner #(
    // At 133.333 MHz, 512 clocks without an accepted PHI0 edge is 3.84 us.
    parameter int PHI0_TIMEOUT_CLKS = 512
) (
    input  logic clk,
    input  logic board_b1_valid,
    input  logic request,
    input  logic permitted,
    input  logic phi0_edge,
    input  logic drive_point,
    /* IIgs timing. A IIgs wants /DMA low within 100 ns of PHI0 falling
     * (Technical Note 68; the Hardware Reference allows 120 ns). The
     * legacy drive point is later than that. With gs_early the outgoing
     * grant is blocked as soon as the request is seen, and /DMA asserts
     * at assert_point, the first clock that sees PHI0 low. */
    input  logic gs_early = 1'b0,
    input  logic assert_point = 1'b0,
    input  logic grant_raw,
    input  logic grant_sample,
    input  logic dma_n_sample,
    output logic dma_drive_low,
    output logic dmao_enable,
    output logic owned,
    output logic client_owned,
    output logic abort_request,
    output logic quiet_return
);
    typedef enum logic [2:0] {IDLE, BLOCK, ASSERT_DMA, OWNED, HANDBACK} state_t;
    state_t state = IDLE;
    localparam int AGE_WIDTH = $clog2(PHI0_TIMEOUT_CLKS + 1);
    logic [AGE_WIDTH-1:0] edge_age = '1;
    logic [2:0] settle = '0;
    logic require_new_request = 1'b0;
    // Both the raw pad interlock and its synchronizer must see the same
    // sticky loss event, including a pulse entirely between fabric edges.
    (* DONT_TOUCH = "TRUE" *) logic grant_guard = 1'b0;

    // Latch even a grant loss shorter than a fabric period. A returning
    // grant cannot re-enable a driver until this transaction has ended.
    always_ff @(posedge clk or negedge grant_raw) begin
        if (!grant_raw)
            grant_guard <= 1'b0;
        else if (state == IDLE)
            grant_guard <= grant_sample;
    end

    // Only the pad path uses the raw grant and asynchronous inhibit. The
    // requesters and ownership FSM use synchronized grant-loss information.
    logic grant_guard_sync;
    cdc_bit_sync grant_guard_cdc (
        .clk(clk), .resetn(1'b1), .din(grant_guard), .dout(grant_guard_sync)
    );
    wire clock_live = edge_age < AGE_WIDTH'(PHI0_TIMEOUT_CLKS);
    wire can_drive = board_b1_valid && permitted &&
                     clock_live && grant_guard_sync && grant_sample;
    wire pad_grant = clock_live && grant_raw && grant_guard;
    assign dma_drive_low = board_b1_valid && permitted && pad_grant &&
                           (state == ASSERT_DMA || state == OWNED);
    assign dmao_enable = state == IDLE;
    assign owned = pad_grant && state == OWNED;
    assign client_owned = can_drive && state == OWNED;
    assign abort_request = request && (require_new_request ||
                           ((state == ASSERT_DMA || state == OWNED) && !can_drive));

    // Report the gap before this grant. An upstream card can take DMA IN
    // even before our /DMA has risen. A downstream card gets DMA OUT only
    // after HANDBACK sees the line high. Watch the shared line until we
    // assert it again. A delayed release or lost grant spoils the whole gap.
    // This history never controls a pad or delays arbitration.
    logic quiet_gap = 1'b0;
    always_ff @(posedge clk) begin
        if (!can_drive || require_new_request)
            quiet_gap <= 1'b0;
        else case (state)
            OWNED: if (!request) quiet_gap <= !dma_n_sample;
            HANDBACK: if (phi0_edge && !dma_n_sample) quiet_gap <= 1'b0;
            IDLE, BLOCK: if (!dma_n_sample) quiet_gap <= 1'b0;
            default: ;
        endcase
    end
    assign quiet_return = quiet_gap && client_owned;

    // Keep the handback state across bus reset or isolation. Those conditions
    // revoke permission immediately, but the outgoing grant still waits for
    // the actual motherboard /DMA voltage to reach the sense buffer threshold.
    always_ff @(posedge clk) begin
        if (!board_b1_valid)
            edge_age <= '1;
        else if (phi0_edge)
            edge_age <= '0;
        else if (clock_live)
            edge_age <= edge_age + 1'b1;

        if (!request)
            require_new_request <= 1'b0;

        case (state)
            IDLE: begin
                if ((drive_point || gs_early) && request && can_drive &&
                    dma_n_sample && !require_new_request) begin
                    state <= BLOCK;
                    settle <= '0;
                end
            end
            BLOCK: begin
                // Allow 30 ns between commanding U334/U434 to block the
                // outgoing grant and asserting the separate /DMA driver.
                if (!request || !can_drive || !dma_n_sample) begin
                    state <= IDLE;
                end else if (settle == 3'd3) begin
                    // The block has lasted 30 ns. A IIgs then waits here,
                    // grant still blocked, for the start of a cycle.
                    if (!gs_early || assert_point)
                        state <= ASSERT_DMA;
                end else begin
                    settle <= settle + 1'b1;
                end
            end
            ASSERT_DMA, OWNED: begin
                // If /DMA never went low, stop at the next drive point.
                if (!request || !can_drive || (state == ASSERT_DMA && drive_point)) begin
                    state <= HANDBACK;
                    settle <= '0;
                    require_new_request <= request;
                end else if (!dma_n_sample) begin
                    state <= OWNED;
                end
            end
            HANDBACK: begin
                // Flush the pad buffer and synchronizer before trusting a
                // high sample. This is a minimum, independent of bus RC rise.
                if (settle != 3'd7)
                    settle <= settle + 1'b1;
                else if (dma_n_sample)
                    state <= IDLE;
            end
            default: state <= IDLE;
        endcase
    end
endmodule
