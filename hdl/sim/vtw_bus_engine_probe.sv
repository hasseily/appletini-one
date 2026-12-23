`timescale 1ns / 1ps

// Bench-side monitor of the vTW bus engine.
//
// The engine had these counters and checks as debug logic. They are now in
// simulation only. This file binds one monitor, with the instance name
// "probe", into each vtw_bus_engine. A bench reads a value by path, for
// example dut.probe.cnt_posted_writes when dut is a vtw_bus_engine, or
// dut.engine_i.probe.cnt_posted_writes when dut is a vtw_core_top.

module vtw_bus_engine_probe (
    input logic        clk,
    input logic        rstn,
    input logic        in_run,          // the session state is S_RUN
    input logic        cyc_sync,        // a synchronous cycle is on the bus
    input logic        cyc_post,        // a posted write is on the bus
    input logic        cyc_post_stage,  // a posted write is in fetch or load
    input logic        enable,
    input logic        res,             // ab_read.res
    input logic        data_en,
    input logic        drive_en,
    input logic        dma,             // ab_read.dma: high = /DMA released
    input logic [15:0] bus_addr,        // ab_read.addr
    input logic [7:0]  bus_data,        // ab_read.data
    input logic [15:0] sync_addr,
    input logic        sync_rw,
    input logic [7:0]  sync_wdata,
    input logic        post_drop        // a push that the queue did not take
);
    // A bench sets this by path to clear the write check and the faults.
    logic clear = 1'b0;

    logic [31:0] cnt_sync_cycles = '0;
    logic [31:0] cnt_posted_writes = '0;
    logic [31:0] cnt_post_drops = '0;
    logic [15:0] last_sync_addr = '0;
    logic        last_sync_rw = 1'b1;
    // Synchronous write loopback: the number of writes where the byte on
    // the bus at the data strobe was not the write byte, and the last case.
    logic [15:0] wr_mismatches = '0;
    logic [7:0]  wr_expected = '0;
    logic [7:0]  wr_observed = '0;
    logic [15:0] wr_mismatch_addr = '0;
    // Synchronous cycles that ended with a different address on the bus,
    // or with /DMA released.
    logic [15:0] addr_mismatches = '0;
    logic [15:0] dma_released = '0;

    // A synchronous cycle completes on this clock.
    wire sync_complete = data_en && cyc_sync && res && enable;
    wire [31:0] sync_write_check = {wr_mismatches, wr_expected, wr_observed};
    wire bus_faults = (addr_mismatches != '0) || (dma_released != '0);

    // These conditions follow the engine's state machine: completion at the
    // data strobe, and the safety net at the drive point.
    always_ff @(posedge clk) begin
        if (!rstn) begin
            cnt_sync_cycles   <= '0;
            cnt_posted_writes <= '0;
            cnt_post_drops    <= '0;
            last_sync_addr    <= '0;
            last_sync_rw      <= 1'b1;
            wr_mismatches     <= '0;
            wr_expected       <= '0;
            wr_observed       <= '0;
            wr_mismatch_addr  <= '0;
            addr_mismatches   <= '0;
            dma_released      <= '0;
        end
        else begin
            if (in_run && data_en) begin
                if (cyc_sync && res && enable) begin
                    cnt_sync_cycles <= cnt_sync_cycles + 32'd1;
                    last_sync_addr  <= sync_addr;
                    last_sync_rw    <= sync_rw;
                    if (!sync_rw && bus_data != sync_wdata) begin
                        if (wr_mismatches != 16'hFFFF)
                            wr_mismatches <= wr_mismatches + 16'd1;
                        wr_expected      <= sync_wdata;
                        wr_observed      <= bus_data;
                        wr_mismatch_addr <= sync_addr;
                    end
                end
                else if (cyc_post) begin
                    cnt_posted_writes <= cnt_posted_writes + 32'd1;
                end
            end
            if (in_run && drive_en) begin
                if (!enable || !res) begin
                    if (cyc_post)
                        cnt_posted_writes <= cnt_posted_writes + 32'd1;
                end
                else if (cyc_sync) begin
                    cnt_sync_cycles <= cnt_sync_cycles + 32'd1;
                end
                else if (cyc_post || cyc_post_stage) begin
                    cnt_posted_writes <= cnt_posted_writes + 32'd1;
                end
            end
            if (post_drop) cnt_post_drops <= cnt_post_drops + 32'd1;

            if (sync_complete && bus_addr != sync_addr &&
                addr_mismatches != 16'hFFFF)
                addr_mismatches <= addr_mismatches + 16'd1;
            if (sync_complete && dma && dma_released != 16'hFFFF)
                dma_released <= dma_released + 16'd1;

            if (clear) begin
                wr_mismatches    <= '0;
                wr_expected      <= '0;
                wr_observed      <= '0;
                wr_mismatch_addr <= '0;
                addr_mismatches  <= '0;
                dma_released     <= '0;
            end
        end
    end
endmodule

bind vtw_bus_engine vtw_bus_engine_probe probe (
    .clk(clk), .rstn(rstn),
    .in_run(session_q == S_RUN),
    .cyc_sync(cyc_q == CYC_SYNC),
    .cyc_post(cyc_q == CYC_POST),
    .cyc_post_stage(cyc_q == CYC_POST_LOAD || cyc_q == CYC_POST_FETCH),
    .enable(enable), .res(ab_read.res),
    .data_en(ab_read.data_en), .drive_en(ab_read.drive_en),
    .dma(ab_read.dma), .bus_addr(ab_read.addr), .bus_data(ab_read.data),
    .sync_addr(sync_addr_q), .sync_rw(sync_rw_q), .sync_wdata(sync_wdata_q),
    .post_drop(post_we && (post_hard_full || post_clear))
);
