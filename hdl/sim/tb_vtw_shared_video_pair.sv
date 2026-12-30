`timescale 1ns / 1ps
// Exercise both users of the same block RAM without the host CPUs.
// Keep the expansion input live for the out-of-context resource check.
module tb_vtw_shared_video_pair (
    input logic clk, rstn, clear, start, busy, run, private_video,
    input logic [16:0] write_addr,
    input logic [7:0] write_data,
    input logic write_valid, mirror_ready,
    output logic write_ready, mirror_valid, drained,
    output logic [16:0] mirror_addr,
    output logic [7:0] mirror_data,
    input logic capture, lookup, rw,
    input logic [23:0] address,
    input logic [7:0] wdata,
    input logic video_ready,
    input logic [63:0] line_rdata,
    output logic video_local, video_valid, clearing, mirror, ready,
    output logic [7:0] rdata
);
    globals::AppleBus_read bus_in;
    always_comb begin
        bus_in = '0;
        bus_in.res = rstn;
    end
    wire gs_gfx_we;
    wire [15:0] gs_gfx_waddr, gs_gfx_raddr;
    wire [8:0] gs_gfx_wdata, gs_gfx_rdata;
    apple_gs_fast_ram #(.SHARED_GRAPHICS(1'b1)) fast_ram_i (
        .clk, .rstn, .start, .busy, .run, .bus_in, .mode(2'd2), .clearing,
        .private_video, .video_local, .video_valid, .video_ready, .bank_latch(1'b1),
        .gs_gfx_we, .gs_gfx_waddr, .gs_gfx_wdata, .gs_gfx_raddr, .gs_gfx_rdata,
        .capture, .lookup, .retire(1'b0), .io_cycle(1'b0), .initial_slots('0),
        .initial_intcxrom(1'b0), .initial_intc8rom(1'b0), .installed_rom3(1'b1),
        .address, .wdata, .rw, .vector_n(1'b1), .ramrd(1'b0), .ramwrt(1'b0),
        .flat_low(1'b0), .ready, .rdata, .mirror,
        .sp_copy(1'b0), .sp_write(1'b0), .data_tick(1'b0), .sp_wdata('0),
        .sp_addr('0), .sp_local(1'b0), .sp_local_valid(1'b0), .sp_local_last(1'b0),
        .sp_to_ram(1'b0), .sp_payload('0), .sh_rdata('0), .cpu_line(1'b0),
        .cpu_wline('0), .line_accept(1'b1), .line_done(1'b1), .line_rdata
    );
    vtw_video_coalescer video_coalescer_i (
        .clk, .rstn, .clear, .gs_gfx_owner(video_local),
        .gs_gfx_we, .gs_gfx_waddr, .gs_gfx_wdata, .gs_gfx_raddr, .gs_gfx_rdata,
        .write_valid, .write_addr, .write_data, .write_active(1'b1), .write_ready,
        .flush_valid(1'b0), .flush_bank(1'b0), .mirror_ready, .mirror_valid,
        .mirror_addr, .mirror_data, .drained
    );
endmodule
