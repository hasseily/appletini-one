# Run AggressiveExplore once after routing, then restore nominal constraints
# before Vivado saves the routed checkpoint and writes the bitstream. If the
# nominal design still has under 0.005 ns of setup slack, repair and reroute
# up to three times.
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
set fabric_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_1_0]
set pixel_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_0_0]
set accelerator_clock [get_clocks -quiet [appletini_timing_margin::cpu_group]]
if {[llength $fabric_clock] != 1 || [llength $pixel_clock] != 1} {
    error "Expected exactly one fabric clock and one pixel clock."
}
if {[llength $accelerator_clock] != 1} {error "Expected exactly one accelerator clock."}
# The normal flow arrives with the routing margin. A fabric-only flow may
# arrive with the logic optimization margin.
set implementation_setup_margin [appletini_timing_margin::active_value $fabric_clock]
set finish_clocks $pixel_clock
if {$accelerator_clock ne $fabric_clock} {lappend finish_clocks $accelerator_clock}
foreach finish_clock [concat $fabric_clock $finish_clocks] {
    set expected [format %.3f [expr {$finish_clock eq $fabric_clock ? $implementation_setup_margin : 0.0}]]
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

# The shared CPU already has the fabric margin.
set_clock_uncertainty -setup $implementation_setup_margin $finish_clocks
foreach finish_clock $finish_clocks {
    set finish_path [get_timing_paths -quiet -delay_type max \
        -from $finish_clock -to $finish_clock -max_paths 1]
    if {[llength $finish_path] != 1} {
        error "No setup path for $finish_clock after applying timing margin."
    }
    set user_uncertainty [get_property USER_UNCERTAINTY $finish_path]
    if {![string is double -strict $user_uncertainty] ||
        abs(double($user_uncertainty) - $implementation_setup_margin) > 0.0005} {
        error "$finish_clock implementation margin did not apply: $user_uncertainty ns."
    }
}

phys_opt_design -directive AggressiveExplore
# Only this hook applied the extra two margins. A fabric-only round trip
# must never clear a user constraint that happens to equal the margin.
set_clock_uncertainty -setup 0.0 $finish_clocks
source [file join [file dirname [info script]] clear_fabric_timing_margin.tcl]

set first_route 1
foreach repair_directive {AggressiveExplore AlternateFlowWithRetiming AggressiveExplore} {
    set worst_path [get_timing_paths -quiet -delay_type max -max_paths 1]
    if {[llength $worst_path] != 1} {
        error "No setup path after routed timing repair."
    }
    set worst_slack [get_property SLACK $worst_path]
    if {![string is double -strict $worst_slack]} {
        error "Setup slack after routed timing repair is not a number: $worst_slack"
    }
    if {$first_route} {
        puts "First route setup slack at nominal limits: $worst_slack ns"
        set first_route 0
        if {[info exists ::env(APPLETINI_FIRST_ROUTE_ONLY)] && $::env(APPLETINI_FIRST_ROUTE_ONLY) eq "1"} {
            puts "First route only. Skipping fallback repairs."
            break
        }
    }
    if {$worst_slack > 0.005} {break}
    puts "Setup slack $worst_slack ns at nominal limits: phys_opt_design $repair_directive and reroute"
    phys_opt_design -directive $repair_directive
    route_design -tns_cleanup
    route_design
}
