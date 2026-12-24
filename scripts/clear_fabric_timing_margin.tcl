# Restore nominal constraints after the fabric-only flow or routed timing repair.
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
set fabric_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_1_0]
set pixel_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_0_0]
set accelerator_clock [get_clocks -quiet [appletini_timing_margin::cpu_group]]
if {[llength $fabric_clock] != 1 || [llength $pixel_clock] != 1} {
    error "Expected exactly one fabric clock and one pixel clock."
}
if {[llength $accelerator_clock] != 1} {error "Expected exactly one accelerator clock."}
# Clear whichever stage margin is active: opt, place or route.
set implementation_setup_margin [appletini_timing_margin::active_value $fabric_clock]
set temporary_direction_limit [format %.3f [expr {10.000 - $implementation_setup_margin}]]
set temporary_phi0_limit [format %.3f [expr {8.000 - $implementation_setup_margin}]]
appletini_timing_margin::check_bus_output_limits $fabric_clock $temporary_direction_limit $temporary_phi0_limit

set margin_clocks [list $fabric_clock $pixel_clock]
if {$accelerator_clock ne $fabric_clock} {lappend margin_clocks $accelerator_clock}
foreach margin_clock $margin_clocks {
    set margin_path [get_timing_paths -quiet -delay_type max \
        -from $margin_clock -to $margin_clock -max_paths 1]
    if {[llength $margin_path] != 1} {
        error "No setup path for $margin_clock before clearing timing margin."
    }
    set user_uncertainty [get_property USER_UNCERTAINTY $margin_path]
    if {$margin_clock ne $fabric_clock && $user_uncertainty eq ""} {
        set user_uncertainty 0.000
    }
    if {$margin_clock eq $fabric_clock} {
        if {![string is double -strict $user_uncertainty] ||
            abs(double($user_uncertainty) - $implementation_setup_margin) > 0.0005} {
            error "Expected $implementation_setup_margin ns $margin_clock implementation margin, got $user_uncertainty ns."
        }
    } elseif {![string is double -strict $user_uncertainty] ||
              abs(double($user_uncertainty)) > 0.0005} {
        error "$margin_clock implementation margin did not clear: $user_uncertainty ns."
    }
}

foreach stage {place route} {
    if {$implementation_setup_margin eq [appletini_timing_margin::stage_value $stage]} {
        appletini_timing_margin::move_shadow $fabric_clock $stage nominal
    }
}
set_clock_uncertainty -setup 0.0 $fabric_clock
set_max_delay -datapath_only 10.000 \
    -from $fabric_clock -to [get_ports $appletini_timing_margin::pad_names]
set_max_delay -datapath_only 8.000 \
    -from [get_ports a2fpga_clk] -to [get_ports a2fpga_dir_d]
appletini_timing_margin::check_bus_output_limits $fabric_clock 10.000 8.000

foreach margin_clock $margin_clocks {
    set margin_path [get_timing_paths -quiet -delay_type max \
        -from $margin_clock -to $margin_clock -max_paths 1]
    if {[llength $margin_path] != 1} {
        error "No setup path for $margin_clock after clearing timing margin."
    }
    set user_uncertainty [get_property USER_UNCERTAINTY $margin_path]
    if {$user_uncertainty eq ""} {set user_uncertainty 0.000}
    if {![string is double -strict $user_uncertainty] ||
        abs(double($user_uncertainty)) > 0.0005} {
        error "$margin_clock implementation margin did not clear: $user_uncertainty ns."
    }
    puts "Cleared temporary setup margin from $margin_clock: $user_uncertainty ns"
}
puts "Restored nominal Apple output limits: direction 10.000 ns, PHI0 release 8.000 ns"
