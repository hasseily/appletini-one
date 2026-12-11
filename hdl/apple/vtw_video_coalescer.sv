`timescale 1ns / 1ps

// Latest-value motherboard mirror for TURBO video and overlay RAM writes.
// Active writes drain under the caller's current motherboard mapping.
// Inactive writes retain their translated MAIN/AUX bank until an explicit
// bank flush; the caller steers and restores the motherboard for that flush.
// Every accepted write also enters the renderer stream at the caller.
module vtw_video_coalescer (
    input  logic        clk,
    input  logic        rstn,
    input  logic        clear,
    input  logic        write_valid,
    input  logic [16:0] write_addr,
    input  logic [7:0]  write_data,
    input  logic        write_active,
    output logic        write_ready,
    input  logic        flush_valid,
    input  logic        flush_bank,
    output logic        mirror_valid,
    output logic [16:0] mirror_addr,
    output logic [7:0]  mirror_data,
    input  logic        mirror_ready,
    output logic        drained,
    output logic        active_drained,
    output logic [1:0]  bank_drained
);
    // Data needs no reset. The dirty bitmap is cleared through its scan
    // port after reset; this keeps both arrays in block RAM.
    (* ram_style = "block" *) logic [7:0] data_mem [0:131071];
    (* ram_style = "block" *) logic       dirty_mem [0:131071];
    // Each flag has two single-writer halves. The writer makes them
    // different (dirty) and the scanner makes them equal (clean). This
    // lets the two ports update different pages in the same clock.
    (* ram_style = "distributed" *) logic written [0:511], seen [0:511];
    (* ram_style = "distributed" *) logic active_written [0:511], active_seen [0:511];
    logic [8:0] dirty_count [0:1];  // 0..256 pages per bank
    logic [9:0] active_count;       // 0..512 pages in both banks
    logic [16:0] scan_addr_q;
    logic [8:0] next_page_q;
    logic [7:0] scan_data_q;
    logic scan_dirty_q;
    logic scan_collision_q;

    typedef enum logic [2:0] { CLEAR_BITMAP, SELECT_PAGE, FETCH_BYTE,
                               CHECK_BYTE, SEND_BYTE } state_t;
    state_t state_q;

    // The accept term comes late from the CPU step. Hold the accepted
    // write for one clock, so that term ends at this stage and not at the
    // write enables of both block RAMs and the page flags. The drained
    // outputs count the held write as pending.
    wire accept = write_valid && write_ready;
    logic        push;
    logic [16:0] push_addr;
    logic [7:0]  push_data;
    logic        push_active;
    always_ff @(posedge clk) begin
        push <= rstn && !clear && accept;
        push_addr <= write_addr;
        push_data <= write_data;
        push_active <= write_active;
    end
    wire fetch = (state_q == FETCH_BYTE);
    // Scrub both halves during the existing byte bitmap clear.
    wire clearing = (state_q == CLEAR_BITMAP);
    wire [8:0] wr_page = clearing ? scan_addr_q[8:0] : push_addr[16:8];
    wire [8:0] rd_page = clearing ? scan_addr_q[8:0] : next_page_q;
    wire rd_dirty = written[rd_page] ^ seen[rd_page];
    wire rd_active = active_written[rd_page] ^ active_seen[rd_page];
    wire select_page = (state_q == SELECT_PAGE) &&
        (flush_valid ? (next_page_q[8] == flush_bank && rd_dirty) : rd_active);
    wire same_page = push && push_addr[16:8] == next_page_q;
    // A concurrent push wins for the flags it sets. An inactive push
    // still lets the scanner clear the old active flag on that page.
    wire mark_dirty = push && (written[wr_page] == seen[wr_page]);
    wire mark_active = push && push_active &&
                       (active_written[wr_page] == active_seen[wr_page]);
    wire take_dirty = select_page && !same_page;
    wire take_active = select_page && rd_active && !(same_page && push_active);

    always_ff @(posedge clk) begin
        if (clearing || push)
            written[wr_page] <= clearing ? 1'b0 : !seen[wr_page];
        if (clearing || (push && push_active))
            active_written[wr_page] <= clearing ? 1'b0 : !active_seen[wr_page];
        if (clearing || take_dirty)
            seen[rd_page] <= clearing ? 1'b0 : written[rd_page];
        if (clearing || take_active)
            active_seen[rd_page] <= clearing ? 1'b0 : active_written[rd_page];
    end

    always_ff @(posedge clk) begin
        if (!rstn || clear)
            active_count <= '0;
        else if (mark_active != take_active)
            active_count <= mark_active ? active_count + 1'b1 : active_count - 1'b1;
    end

    assign write_ready = rstn && !clear && (state_q != CLEAR_BITMAP);
    assign mirror_valid = rstn && !clear && (state_q == SEND_BYTE);
    assign mirror_addr = scan_addr_q;
    assign mirror_data = scan_data_q;
    assign drained = rstn && !clear && (state_q == SELECT_PAGE) &&
                     (dirty_count[0] == 0) && (dirty_count[1] == 0) && !push && !accept;
    assign active_drained = rstn && !clear && (state_q == SELECT_PAGE) &&
        (active_count == 0) && !(push && push_active) &&
        !(accept && write_active);
    for (genvar bank = 0; bank < 2; bank++) begin : bank_empty
        wire add_page = mark_dirty && push_addr[16] == 1'(bank);
        wire remove_page = take_dirty && next_page_q[8] == 1'(bank);
        always_ff @(posedge clk) begin
            if (!rstn || clear)
                dirty_count[bank] <= '0;
            else if (add_page != remove_page)
                dirty_count[bank] <= add_page ? dirty_count[bank] + 1'b1 :
                                                dirty_count[bank] - 1'b1;
        end
        assign bank_drained[bank] = rstn && !clear &&
            (state_q != CLEAR_BITMAP) &&
            (dirty_count[bank] == 0) &&
            ((state_q == SELECT_PAGE) || (scan_addr_q[16] != 1'(bank))) &&
            !(push && push_addr[16] == 1'(bank)) &&
            !(accept && write_addr[16] == 1'(bank));
    end

    // Port A accepts new values. Port B takes a read-first snapshot and
    // clears its dirty bit on the SAME edge. A coincident writer keeps the
    // bit set, so a newer byte can never be lost while an old snapshot
    // waits for the physical bus. The page bit below schedules that retry.
    always_ff @(posedge clk) begin
        if (state_q == CLEAR_BITMAP && rstn && !clear) begin
            dirty_mem[scan_addr_q] <= 1'b0;
        end else if (fetch) begin
            scan_dirty_q <= dirty_mem[scan_addr_q];
            scan_data_q <= data_mem[scan_addr_q];
            // Cross-port read-during-write data is device-dependent. Keep
            // the dirty bit and retry instead of publishing that snapshot.
            scan_collision_q <= push && push_addr == scan_addr_q;
            if (!(push && push_addr == scan_addr_q)) begin
                dirty_mem[scan_addr_q] <= 1'b0;
            end
        end
    end
    // Separate clocked processes express the two physical BRAM ports.
    always_ff @(posedge clk) begin
        if (push) begin
            data_mem[push_addr] <= push_data;
            dirty_mem[push_addr] <= 1'b1;
        end
    end

    always_ff @(posedge clk) begin
        if (!rstn || clear) begin
            state_q <= CLEAR_BITMAP;
            scan_addr_q <= 17'd0;
            next_page_q <= 9'd0;
        end else begin
            unique case (state_q)
                CLEAR_BITMAP: begin
                    scan_addr_q <= scan_addr_q + 17'd1;
                    if (scan_addr_q == 17'h1FFFF) begin
                        state_q <= SELECT_PAGE;
                    end
                end
                SELECT_PAGE: begin
                    next_page_q <= next_page_q + 9'd1;
                    // The address matters only after a page is selected.
                    // Load it every scan step so the dirty-page lookup
                    // does not drive the address register's clock enable.
                    scan_addr_q <= {next_page_q, 8'd0};
                    if (select_page) begin
                        state_q <= FETCH_BYTE;
                    end
                end
                FETCH_BYTE: state_q <= CHECK_BYTE;
                CHECK_BYTE: begin
                    if (scan_dirty_q && !scan_collision_q) begin
                        state_q <= SEND_BYTE;
                    end else if (scan_addr_q[7:0] == 8'hFF) begin
                        state_q <= SELECT_PAGE;
                    end else begin
                        scan_addr_q[7:0] <= scan_addr_q[7:0] + 8'd1;
                        state_q <= FETCH_BYTE;
                    end
                end
                SEND_BYTE: begin
                    if (mirror_ready) begin
                        if (scan_addr_q[7:0] == 8'hFF) begin
                            state_q <= SELECT_PAGE;
                        end else begin
                            scan_addr_q[7:0] <= scan_addr_q[7:0] + 8'd1;
                            state_q <= FETCH_BYTE;
                        end
                    end
                end
                default: state_q <= CLEAR_BITMAP;
            endcase
        end
    end
endmodule
