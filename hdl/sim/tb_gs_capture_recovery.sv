`timescale 1ns/1ps

// Stop the DDR reader until a GS state update hits a full FIFO. The GS
// retries on its own. Restoring the reader must suffice to drain the FIFO.
module tb_gs_capture_recovery;
    import apple_cycle_capture_pkg::*;
    logic clk = 0, resetn = 0, active = 0, tick = 0, drain = 0;
    logic [3:0] border = 0;
    always #3.75 clk = !clk;
    AppleCycleRecord record;
    logic empty, pop, dropped, ack;
    logic [31:0] consumer;
    // Bench counts of ring records and gap markers.
    integer records = 0, gaps = 0;
    always @(posedge clk) begin
        if (resetn) begin
            if (writer.state_q == writer.S_W && writer.axi_hp0_write.wready &&
                writer.aw_kind_q == writer.K_RING) records = records + 1;
            if (writer.stage_pull && writer.cycle_capture_data == '0) gaps = gaps + 1;
            if (writer.state_q == writer.S_B && writer.axi_hp0_write.bvalid &&
                writer.aw_kind_q == writer.K_GAP) gaps = gaps + 1;
        end
    end
    logic [31:0] dest;
    logic [3:0] last_border;
    Axi3_write_if #(.ADDR_WIDTH(32), .DATA_WIDTH(64)) axi();

    apple_cycle_capture capture (
        .clk, .resetn, .soft_reset(1'b0), .ab_read('0), .sss('0),
        .line_in_frame(9'd0), .cycle_in_line(7'd0), .frame_en(1'b0),
        .fake_shr_allowed(1'b0), .native_gs_active(active), .native_gs_observe(active),
        .native_gs_tick(tick), .native_gs_phase_locked(1'b0), .native_gs_c022(8'd0),
        .native_gs_c029(8'd0), .native_gs_c02b(8'd0), .native_gs_border(border),
        .overlay_show_accept(1'b0), .overlay_show_number(19'd0), .overlay_capture_armed(1'b0),
        .overlay_capture_bank_aux(1'b0), .overlay_capture_base(16'd0),
        .overlay_capture_limit(16'd0), .direct_valid(1'b0),
        .direct_addr(17'd0), .direct_data(8'd0), .suppress_bus_writes(1'b0),
        .cycle_capture_data(record), .cycle_capture_rd_en(pop), .cycle_capture_empty(empty),
        .capture_drop_sticky(dropped)
    );
    apple_cycle_egress writer (
        .clk, .resetn, .cycle_capture_data(record), .cycle_capture_rd_en(pop),
        .cycle_capture_empty(empty), .capture_drop_sticky(1'b0), .capture_drop_ack(ack),
        .reset_request(1'b0), .cfg_enable(1'b1), .cfg_lossless(1'b0), .cfg_ring_base_addr(32'h3F20_0000),
        .cfg_ring_size_log2(5'd12), .cfg_producer_ptr_addr(32'h3F00_0000),
        .cfg_consumer_ptr(consumer), .axi_hp0_write(axi)
    );

    // Accept each burst, including the producer notification. The reader
    // can start late but can only release data the writer has published.
    logic [31:0] published;
    assign axi.awready = 1;
    assign axi.wready = 1;
    assign axi.bresp = 0;
    always_ff @(posedge clk) begin
        if (!resetn) begin
            axi.bvalid <= 0;
            published <= 0;
            consumer <= 0;
            last_border <= 0;
        end else begin
            if (drain) consumer <= published;
            if (axi.awvalid) dest <= axi.awaddr;
            if (axi.wvalid) begin
                if (dest == 32'h3F00_0000)
                    published <= axi.wdata[31:0];
                else if (axi.wdata[63:61] == RECORD_KIND_GS_STATE)
                    last_border <= axi.wdata[4:1];
                if (axi.wlast) axi.bvalid <= 1;
            end
            if (axi.bready && axi.bvalid) axi.bvalid <= 0;
        end
    end

    initial begin
        repeat (30) @(negedge clk);
        resetn = 1;
        repeat (20) @(negedge clk);
        active = 1;
        for (int n = 0; n < 10000 && !capture.native_state_retry_q; n++) begin
            tick = 1;
            @(negedge clk);
            tick = 0;
            repeat (5) @(negedge clk);
        end
        if (!dropped || !capture.fifo_full || !capture.native_state_retry_q)
            $fatal(1, "Did not lose a GS state update on FIFO overflow");
        border = 4'hD;
        drain = 1;
        repeat (25000) @(negedge clk);
        if (!empty || dropped || capture.native_state_retry_q || writer.stage_count_q != 0 ||
            gaps == 0 || gaps > 4 || records < 4097 || last_border !== 4'hD)
            $fatal(1, "GS retry stalled records=%d gaps=%d border=%h", records, gaps, last_border);
        border = 4'h6;
        tick = 1;
        @(negedge clk);
        tick = 0;
        repeat (256) @(negedge clk);
        if (last_border !== 4'h6) $fatal(1, "Next GS state never arrived");
        $display("GS CAPTURE RECOVERY PASS records=%d gaps=%d", records, gaps);
        $finish;
    end
endmodule
