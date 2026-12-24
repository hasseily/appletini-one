# Tighten fabric and Apple direction paths before optimization. Keep pixel
# and accelerator clocks nominal until the routed repair.
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
set implementation_setup_margin [appletini_timing_margin::value]
set temporary_direction_limit [format %.3f [expr {10.000 - $implementation_setup_margin}]]
set temporary_phi0_limit [format %.3f [expr {8.000 - $implementation_setup_margin}]]

set fabric_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_1_0]
set pixel_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_0_0]
set accelerator_clock [get_clocks -quiet [appletini_timing_margin::cpu_group]]
if {[llength $fabric_clock] != 1 || [llength $pixel_clock] != 1} {
    error "Expected exactly one fabric clock and one pixel clock."
}
if {[llength $accelerator_clock] != 1} {error "Expected exactly one accelerator clock."}
appletini_timing_margin::check_bus_output_limits $fabric_clock 10.000 8.000

set margin_clocks [list $fabric_clock $pixel_clock]
if {$accelerator_clock ne $fabric_clock} {lappend margin_clocks $accelerator_clock}
foreach margin_clock $margin_clocks {
    set margin_path [get_timing_paths -quiet -delay_type max \
        -from $margin_clock -to $margin_clock -max_paths 1]
    if {[llength $margin_path] != 1} {
        error "No setup path for $margin_clock before applying timing margin."
    }
    set user_uncertainty [get_property USER_UNCERTAINTY $margin_path]
    if {$user_uncertainty ne "" &&
        (![string is double -strict $user_uncertainty] ||
        abs(double($user_uncertainty)) > 0.0005)} {
        error "Refusing to replace $margin_clock user uncertainty: $user_uncertainty ns."
    }
}

set_clock_uncertainty -setup $implementation_setup_margin $fabric_clock
# These match the selectors and exception types in appletini_yarz.xdc.
# The pad limits start at the fabric clock; the PHI0 limit starts at a port.
set_max_delay -datapath_only $temporary_direction_limit \
    -from $fabric_clock -to [get_ports $appletini_timing_margin::pad_names]
set_max_delay -datapath_only $temporary_phi0_limit \
    -from [get_ports a2fpga_clk] -to [get_ports a2fpga_dir_d]
appletini_timing_margin::check_bus_output_limits $fabric_clock $temporary_direction_limit $temporary_phi0_limit

foreach margin_clock $margin_clocks {
    set margin_path [get_timing_paths -quiet -delay_type max \
        -from $margin_clock -to $margin_clock -max_paths 1]
    if {[llength $margin_path] != 1} {
        error "No setup path for $margin_clock after applying timing margin."
    }
    set user_uncertainty [get_property USER_UNCERTAINTY $margin_path]
    if {$user_uncertainty eq ""} {set user_uncertainty 0.000}
    set expected [expr {$margin_clock eq $fabric_clock ? $implementation_setup_margin : 0.000}]
    if {![string is double -strict $user_uncertainty] ||
        abs(double($user_uncertainty) - $expected) > 0.0005} {
        error "$margin_clock implementation margin did not apply: $user_uncertainty ns."
    }
    puts "Implementation setup margin for $margin_clock: $user_uncertainty ns"
}
puts "Applied temporary Apple output limits: direction $temporary_direction_limit ns, PHI0 release $temporary_phi0_limit ns"
