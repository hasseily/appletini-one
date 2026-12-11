# After the Explore physical optimization, run AggressiveExplore once with
# the placement margin still active. Then lower the margin for routing.
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
if {[appletini_timing_margin::active_value \
        [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_1_0]] ne
    [appletini_timing_margin::stage_value place]} {
    error "Expected the placement margin before the second physical optimization."
}
phys_opt_design -directive AggressiveExplore
appletini_timing_margin::move place route
