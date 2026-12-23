`timescale 1ns / 1ps

// Bench-side monitor of the vTW core.
//
// The core had these counters as debug logic. They are now in simulation
// only. This file binds one monitor, with the instance name "probe", into
// each vtw_core_top. A bench reads a value by path, for example
// dut.probe.cnt_core_cycles. The bus engine has its own monitor in
// vtw_bus_engine_probe.sv.

module vtw_core_probe (
    input logic clk,
    input logic rstn,
    input logic core_en,        // the CPU core takes one cycle
    input logic invalid_route   // a route with no memory behind it
);
    logic [31:0] cnt_core_cycles = '0;
    logic [31:0] cnt_invalid_routes = '0;

    always_ff @(posedge clk) begin
        if (!rstn) begin
            cnt_core_cycles    <= '0;
            cnt_invalid_routes <= '0;
        end
        else begin
            if (core_en) cnt_core_cycles <= cnt_core_cycles + 32'd1;
            if (invalid_route) cnt_invalid_routes <= cnt_invalid_routes + 32'd1;
        end
    end
endmodule

bind vtw_core_top vtw_core_probe probe (
    .clk(clk), .rstn(rstn),
    .core_en(core_en),
    .invalid_route(xstate_q == X_ROUTE && !xl_is_bus && !xl_is_ramworks &&
                   !xl_shadow_valid)
);
