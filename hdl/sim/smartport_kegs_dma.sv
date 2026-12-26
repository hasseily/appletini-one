// KEGS supplies the motherboard memory and CPU bus
// cycles. The host C fixture uses the card's register and FIFO interface.
module smartport_kegs_dma (
    input bit clk, rstn, guest, extended, enable, fault,
    input bit phi, addr_en, serve_en, data_en, rw, tick,
    input bit [15:0] addr,
    input bit [7:0] data, bank, mem_data,
    output wire [7:0] response,
    input bit ps_write,
    input bit [7:0] ps_reg, ps_data,
    output wire [31:0] ps_value,
    output wire start, busy, finished, success, step, to_ram, next_bank,
    output wire [23:0] base,
    output wire bus_copy, local_active, local_valid, waiting,
    output wire [15:0] bus_addr,
    output wire [7:0] bus_data,
    output wire sh_en, sh_we, clearing,
    output wire [16:0] sh_addr,
    output wire [7:0] sh_wdata,
    input bit [7:0] sh_rdata,
    output wire line_valid, line_rw,
    output wire [23:0] line_addr,
    output wire [63:0] line_wdata,
    input bit line_accept, line_done,
    input bit [63:0] line_rdata
);
    globals::AppleBus_read ab;
    globals::AppleBus_write reply, dma;
    globals::SoftSwitchState switches;
    globals::gs_ram_map_t guest_map;
    globals::AxiSimple_common ps;
    AxiSimple_if axi();
    wire poll, guest_request, guest_copy, local_last, local_ready, write_cycle;
    wire [7:0] payload, ram_byte, local_byte;
    wire [23:0] local_addr;
    logic fresh;
    assign axi.awvalid = ps_write;
    assign ps_value = axi.rdata;
    assign response = reply.wr_data;
    assign bus_copy = core.state_q == core.COPY;
    assign waiting = core.state_q == core.REQUEST;
    assign bus_addr = dma.wr_addr;
    always_comb begin
        ab = '0;
        ab.res = rstn;
        ab.phi0 = phi;
        ab.addr = bus_copy ? bus_addr : addr;
        ab.data = bus_copy ? mem_data : data;
        ab.rw = bus_copy ? !write_cycle : rw;
        ab.m2sel = bus_copy && !fault;
        ab.b1_dma_abort = local_active && fault;
        ab.addr_en = addr_en;
        ab.serve_en = serve_en;
        ab.data_en = data_en;
        switches = '0;
        switches.slot_access = 1;
        switches.io_select[7] = 1;
        ps = '0;
        ps.awaddr = ps_reg;
        ps.araddr = ps_reg;
        ps.wdata = {24'd0, ps_data};
        ps.wstrb = 4'hF;
    end
    always_ff @(posedge clk)
        if (!rstn || finished) fresh <= 0;
        else if (data_en && addr == 16'hC037 && !rw) fresh <= 1;

    smartport_card card (
        .clk, .rstn, .ab_read(ab), .ab_write(reply), .sss(switches), .slot_assign(3'd7),
        .apple_bus_visible(1'b1), .apple_write_visible(1'b1), .overlay_bus_visible(1'b0),
        .board_model(8'h11), .native_enable(1'b0), .overlay_capture_drop(1'b0),
        .overlay_canvas_shr_active(1'b0), .overlay_replies_drained(1'b0),
        .as_common(ps), .as_client(axi), .vtw_valid(1'b0), .vtw_target('0), .vtw_addr('0),
        .vtw_rw(1'b1), .vtw_wdata('0), .vtw_sss_snapshot('0), .vtw_gs(1'b0),
        .dma_available(enable), .dma_start(start), .dma_poll(poll), .dma_to_ram(to_ram),
        .dma_base(base), .dma_payload(payload), .dma_busy(busy), .dma_finished(finished),
        .dma_next_bank(next_bank), .dma_success(success), .dma_step(step), .dma_ram_byte(ram_byte)
    );
    apple_gs_smartport_dma core (
        .clk, .rstn, .allowed(enable), .bus_in(ab), .data_tick(tick),
        .guest, .guest_grant(guest_request), .guest_bank(bank), .guest_bank_valid(fresh),
        .guest_map, .guest_poll(1'b0),
        .guest_byte(sh_rdata), .guest_extended(extended),
        .guest_private_video(1'b0), .guest_forward_scb(1'b0), .guest_request, .guest_copy,
        .start, .poll, .to_ram, .base, .payload, .busy, .finished, .success, .step,
        .next_bank, .ram_byte, .bus_out(dma), .write_cycle, .write_data(bus_data),
        .local_active, .local_valid, .local_addr, .local_last, .local_ready, .local_byte
    );
    logic active_q;
    always_ff @(posedge clk) active_q <= rstn && guest;
    apple_gs_fast_ram fast_ram (
        .clk, .rstn, .start(guest && !active_q), .run(guest), .busy(guest),
        .mode(extended ? 2'd2 : 2'd1), .bus_in(ab), .private_video(1'b0),
        .bank_latch(1'b1), .video_ready(1'b1), .capture(1'b0), .lookup(1'b0), .retire(1'b0),
        .io_cycle(1'b0), .address('0), .wdata('0), .rw(1'b1), .vector_n(1'b1),
        .ramrd(1'b0), .ramwrt(1'b0), .flat_low(1'b0), .sp_copy(guest_copy), .sp_write(write_cycle),
        .data_tick(tick), .sp_addr(local_addr), .sp_wdata(bus_data),
        .sh_en, .sh_we, .sh_addr, .sh_rdata, .sh_wdata, .clearing,
        .sp_local(local_active), .sp_local_valid(local_valid),
        .sp_local_last(local_last), .sp_payload(payload), .sp_to_ram(to_ram),
        .sp_local_ready(local_ready), .sp_local_byte(local_byte),
        .cpu_line(1'b0), .cpu_wline(64'd0), .cpu_ack(), .ram_map(guest_map),
        .line_valid, .line_rw, .line_addr, .line_wdata, .line_accept, .line_done, .line_rdata
    );
endmodule
