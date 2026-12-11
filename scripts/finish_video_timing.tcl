# Run AggressiveExplore once after routing, then restore nominal constraints
# before Vivado saves the routed checkpoint and writes the bitstream. If the
# nominal design still has under 0.005 ns of setup slack, repair and reroute
# up to three times.
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
set fabric_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_1_0]
set pixel_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_0_0]
if {[llength $fabric_clock] != 1 || [llength $pixel_clock] != 1} {
    error "Expected exactly one fabric clock and one pixel clock."
}
# The normal flow arrives with the routing margin. A fabric-only flow may
# arrive with the logic optimization margin.
set implementation_setup_margin [appletini_timing_margin::active_value $fabric_clock]
foreach finish_clock [concat $fabric_clock $pixel_clock] expected [list $implementation_setup_margin 0.000] {
    set finish_path [get_timing_paths -quiet -delay_type max \
        -from $finish_clock -to $finish_clock -max_paths 1]
    if {[llength $finish_path] != 1} {
        error "No setup path for $finish_clock before routed timing repair."
    }
    set user_uncertainty [get_property USER_UNCERTAINTY $finish_path]
    if {$user_uncertainty eq ""} {set user_uncertainty 0.000}
    if {![string is double -strict $user_uncertainty] ||
        abs(double($user_uncertainty) - $expected) > 0.0005} {
        error "Expected $expected ns $finish_clock before routed timing repair, got $user_uncertainty ns."
    }
}

set_clock_uncertainty -setup $implementation_setup_margin $pixel_clock
set finish_path [get_timing_paths -quiet -delay_type max \
    -from $pixel_clock -to $pixel_clock -max_paths 1]
if {[llength $finish_path] != 1} {
    error "No setup path for $pixel_clock after applying video timing margin."
}
set user_uncertainty [get_property USER_UNCERTAINTY $finish_path]
if {![string is double -strict $user_uncertainty] ||
    abs(double($user_uncertainty) - $implementation_setup_margin) > 0.0005} {
    error "$pixel_clock implementation margin did not apply: $user_uncertainty ns."
}

phys_opt_design -directive AggressiveExplore
source [file join [file dirname [info script]] clear_fabric_timing_margin.tcl]

foreach repair_directive {AggressiveExplore AlternateFlowWithRetiming AggressiveExplore} {
    set worst_path [get_timing_paths -quiet -delay_type max -max_paths 1]
    if {[llength $worst_path] != 1} {
        error "No setup path after routed timing repair."
    }
    set worst_slack [get_property SLACK $worst_path]
    if {![string is double -strict $worst_slack]} {
        error "Setup slack after routed timing repair is not a number: $worst_slack"
    }
    if {$worst_slack > 0.005} {break}
    puts "Setup slack $worst_slack ns at nominal limits: phys_opt_design $repair_directive and reroute"
    phys_opt_design -directive $repair_directive
    route_design -tns_cleanup
    route_design
}
