# One temporary optimization margin for the build process and its run hooks.
# Final signoff always restores zero user uncertainty and nominal board limits.
namespace eval appletini_timing_margin {
    variable pad_names {a2fpga_dir_a a2fpga_dir_d a2fpga_oe_n a2fpga_oe_n_aux a2ctrl_irq_n a2ctrl_dma_n a2ctrl_inh_n a2fpga_rdy_n a2ctrl_rdy_n}
}

proc appletini_timing_margin::value {} {
    set margin 0.200
    if {[info exists ::env(APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS)]} {
        set margin $::env(APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS)
    }
    if {![string is double -strict $margin] ||
        [catch {expr {double($margin) >= 0.200 && double($margin) <= 1.000}} valid] ||
        !$valid} {
        error "APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS must be finite and between 0.200 and 1.000 ns."
    }
    set canonical [format %.3f $margin]
    if {abs(double($margin) - double($canonical)) > 0.000000001} {
        error "APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS must use 0.001 ns steps."
    }
    return $canonical
}

# The margin moves in three stages. Placement gets 0.100 ns more than logic
# optimization, so it leaves room for route delay. Routing gets 0.080 ns
# less, so the router does not trade away paths it can meet.
proc appletini_timing_margin::stage_value {stage} {
    set base [value]
    switch -- $stage {
        opt {set margin $base}
        place {set margin [expr {$base + 0.100}]}
        route {set margin [expr {$base - 0.080}]}
        default {error "Unknown timing margin stage: $stage"}
    }
    return [format %.3f $margin]
}

# The stage margin now on the fabric clock. Any other value returns the
# logic optimization margin, which the caller's own check then rejects.
proc appletini_timing_margin::active_value {fabric_clock} {
    set path [get_timing_paths -quiet -delay_type max \
        -from $fabric_clock -to $fabric_clock -max_paths 1]
    if {[llength $path] == 1} {
        set user_uncertainty [get_property USER_UNCERTAINTY $path]
        if {[string is double -strict $user_uncertainty]} {
            foreach stage {opt place route} {
                set margin [stage_value $stage]
                if {abs(double($user_uncertainty) - $margin) <= 0.0005} {
                    return $margin
                }
            }
        }
    }
    return [value]
}

# Older checkpoints still have a separate accelerator clock. Accept its
# absence only when the CPU state registers actually use the fabric clock.
proc appletini_timing_margin::cpu_group {} {
    set old clk_out3_zynq_ps_bd_clk_wiz_1_0
    if {[llength [get_clocks -quiet $old]]} {return $old}
    set fabric clk_out1_zynq_ps_bd_clk_wiz_1_0
    set state [get_cells -quiet -hierarchical -filter {NAME =~ *acc_island_i/accelerator_cpu/STATE_reg* && REF_NAME =~ FD*}]
    if {![llength $state] ||
        [get_clocks -of_objects [get_pins -of_objects $state -filter {REF_PIN_NAME == C}]] ne [get_clocks $fabric]} {
        error "Expected exactly one accelerator clock."
    }
    return $fabric
}

# Before clock routing Vivado estimates about 1.7 ns of skew into the
# cascaded BUFGMUX, but the routed skew is about 0.2 ns. Reserve that
# difference at placement so the router gets short paths into port A.
# The fabric clock's own uncertainty does not cover this generated clock.
proc appletini_timing_margin::shadow_value {stage} {
    switch -- $stage {
        opt - nominal {return 0.000}
        place {return [format %.3f [expr {[stage_value place] + 1.500}]]}
        route {return [stage_value route]}
        default {error "Unknown shadow margin stage: $stage"}
    }
}

proc appletini_timing_margin::move_shadow {fabric from_stage to_stage} {
    if {[cpu_group] eq "clk_out1_zynq_ps_bd_clk_wiz_1_0"} {return}
    set port [get_clocks -quiet shadow_legacy]
    if {[llength $port] != 1} {error "Expected one legacy shadow clock."}
    foreach stage [list $from_stage $to_stage] {
        set expected [shadow_value $stage]
        if {$stage eq $to_stage} {
            set_clock_uncertainty -setup -from $fabric -to $port $expected
        }
        set path [get_timing_paths -quiet -from $fabric -to $port -delay_type max -max_paths 1]
        if {[llength $path] != 1} {error "Missing legacy shadow setup path."}
        set actual [get_property USER_UNCERTAINTY $path]
        if {$actual eq ""} {set actual 0.000}
        if {![string is double -strict $actual] ||
            abs(double($actual) - $expected) > 0.0005} {
            error "Expected shadow $stage margin $expected ns, got $actual ns."
        }
    }
    puts "Shadow port setup margin for $to_stage: $expected ns"
}

# Move the fabric margin and the Apple output limits from one stage to the
# next. The pixel clock and any separate CPU clock stay nominal until repair.
proc appletini_timing_margin::move {from_stage to_stage} {
    variable pad_names
    set from [stage_value $from_stage]
    set to [stage_value $to_stage]
    set fabric_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_1_0]
    set pixel_clock [get_clocks -quiet clk_out1_zynq_ps_bd_clk_wiz_0_0]
    set accelerator_clock [get_clocks -quiet [cpu_group]]
    if {[llength $fabric_clock] != 1 || [llength $pixel_clock] != 1} {
        error "Expected exactly one fabric clock and one pixel clock."
    }
    if {[llength $accelerator_clock] != 1} {error "Expected exactly one accelerator clock."}
    set clocks [lsort -unique [list $fabric_clock $pixel_clock $accelerator_clock]]
    foreach clock $clocks {
        set expected [expr {$clock eq $fabric_clock ? $from : 0.0}]
        set path [get_timing_paths -quiet -delay_type max \
            -from $clock -to $clock -max_paths 1]
        if {[llength $path] != 1} {
            error "No setup path for $clock before the $to_stage margin."
        }
        set user_uncertainty [get_property USER_UNCERTAINTY $path]
        if {$user_uncertainty eq ""} {set user_uncertainty 0.000}
        if {![string is double -strict $user_uncertainty] ||
            abs(double($user_uncertainty) - $expected) > 0.0005} {
            error "Expected $expected ns $clock before the $to_stage margin, got $user_uncertainty ns."
        }
    }
    check_bus_output_limits $fabric_clock \
        [format %.3f [expr {10.000 - $from}]] [format %.3f [expr {8.000 - $from}]]

    set direction_limit [format %.3f [expr {10.000 - $to}]]
    set phi0_limit [format %.3f [expr {8.000 - $to}]]
    move_shadow $fabric_clock $from_stage $to_stage
    set_clock_uncertainty -setup $to $fabric_clock
    set_max_delay -datapath_only $direction_limit \
        -from $fabric_clock -to [get_ports $pad_names]
    set_max_delay -datapath_only $phi0_limit \
        -from [get_ports a2fpga_clk] -to [get_ports a2fpga_dir_d]
    check_bus_output_limits $fabric_clock $direction_limit $phi0_limit

    set path [get_timing_paths -quiet -delay_type max \
        -from $fabric_clock -to $fabric_clock -max_paths 1]
    if {[llength $path] != 1} {
        error "No setup path for $fabric_clock after the $to_stage margin."
    }
    set user_uncertainty [get_property USER_UNCERTAINTY $path]
    if {![string is double -strict $user_uncertainty] ||
        abs(double($user_uncertainty) - $to) > 0.0005} {
        error "$fabric_clock $to_stage margin did not apply: $user_uncertainty ns."
    }
    puts "Fabric setup margin for $to_stage: $to ns (direction $direction_limit ns, PHI0 release $phi0_limit ns)"
}

proc appletini_timing_margin::check_bus_output_limits {fabric_clock dir_limit phi_limit} {
    variable pad_names
    set dir_ports [get_ports -quiet $pad_names]
    set phi0_port [get_ports -quiet a2fpga_clk]
    if {[llength $dir_ports] != [llength $pad_names] || [llength $phi0_port] != 1} {
        error "Expected all Apple control pads and the PHI0 input."
    }
    set path_specs {}
    foreach dir_port $dir_ports {
        lappend path_specs [list $fabric_clock $dir_port $dir_limit]
    }
    lappend path_specs [list $phi0_port [get_ports a2fpga_dir_d] $phi_limit]
    foreach spec $path_specs {
        lassign $spec from to expected
        set path [get_timing_paths -quiet -delay_type max \
            -from $from -to $to -max_paths 1]
        if {[llength $path] != 1} {
            error "No timing path from $from to $to."
        }
        set requirement [get_property REQUIREMENT $path]
        if {![string is double -strict $requirement] ||
            abs(double($requirement) - $expected) > 0.0005} {
            error "Expected $expected ns from $from to $to, got $requirement ns."
        }
    }
}
