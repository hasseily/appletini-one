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
