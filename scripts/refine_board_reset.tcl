# Try one local route on a copy of a fully routed design. Leave the
# project and its original checkpoint alone. See README_FABRIC_TIMING.md.
if {$argc != 3 || ![regexp {^[0-7]$} [lindex $argv 2]]} {
    error "Usage: refine_board_reset.tcl INPUT.dcp NEW_OUTPUT_DIR RESET_COPY_INDEX"
}
lassign $argv input_dcp dest copy_index
if {![file isfile $input_dcp] || [file exists $dest]} {
    error "Expected a routed checkpoint and a fresh output directory."
}
set helper_dir [file dirname [file normalize [info script]]]
source [file join $helper_dir fabric_timing_margin.tcl]
source [file join $helper_dir timing_run_helpers.tcl]

proc reset_signature {ff} {
    if {[llength $ff] != 1 || [get_property REF_NAME $ff] ne "FDRE" ||
        [get_property -quiet ASYNC_REG $ff] eq "1" ||
        [get_property -quiet DONT_TOUCH $ff] eq "1"} {
        error "Expected a single unprotected synchronous reset register: $ff"
    }
    # Both flops must start in the same state and take the same value
    # on every edge. Compare the actual nets in the same reset block.
    set sig {}
    foreach key {INIT IS_C_INVERTED IS_D_INVERTED IS_R_INVERTED} {
        set value [get_property $key $ff]
        if {$value eq ""} {error "Missing $key on $ff"}
        lappend sig $value
    }
    foreach port {C CE D R} {
        set net [get_nets -of_objects [get_pins $ff/$port]]
        if {[llength $net] != 1} {error "Missing net at $ff/$port"}
        lappend sig [get_property NAME $net]
    }
    return $sig
}

proc reset_loads {ff} {
    set net [get_nets -of_objects [get_pins $ff/Q]]
    set driver [get_pins -leaf -of_objects $net -filter {DIRECTION == OUT}]
    if {[llength $driver] != 1 || $driver ne [get_pins $ff/Q]} {
        error "Expected one driver on $net"
    }
    return [lsort [get_pins -leaf -of_objects $net -filter {DIRECTION == IN}]]
}

proc check_board_limits {} {
    set fabric [get_clocks clk_out1_zynq_ps_bd_clk_wiz_1_0]
    set pixel [get_clocks clk_out1_zynq_ps_bd_clk_wiz_0_0]
    set accelerator [get_clocks [appletini_timing_margin::cpu_group]]
    foreach clk [list $fabric $pixel $accelerator] {
        if {[llength $clk] != 1} {error "Missing clock"}
        set path [get_timing_paths -from $clk -to $clk -delay_type max -max_paths 1]
        if {[llength $path] != 1} {error "Missing setup path for $clk"}
        set margin [get_property USER_UNCERTAINTY $path]
        if {$margin ne "" && $margin != 0.0} {error "Nonzero implementation margin on $clk"}
    }
    appletini_timing_margin::check_bus_output_limits $fabric 10.000 8.000
}

proc check_routes {report} {
    report_route_status -file $report
    set text [timing_run::read_text $report]
    if {[dict get [timing_run::parse_route_status $text] route_status] ne "PASS" ||
        ![regexp {# of routable nets[. ]*: +([0-9]+)} $text -> total] ||
        ![regexp {# of fully routed nets[. ]*: +([0-9]+)} $text -> routed] ||
        $total == 0 || $total != $routed} {
        error "Incomplete route. See $report"
    }
    return $total
}

set_param general.maxThreads 8
open_checkpoint $input_dcp
check_board_limits
set worst [get_timing_paths -delay_type max -max_paths 1]
set before [get_property SLACK $worst]
set pad [get_property ENDPOINT_PIN $worst]
set src [get_cells -of_objects [get_pins [get_property STARTPOINT_PIN $worst]]]
set block zynq_ps_i/zynq_ps_bd_i/proc_sys_reset_0/U0
if {$before >= 0.050 || $pad ni {a2fpga_dir_a a2fpga_dir_d a2fpga_rdy_n} ||
    [file dirname $src] ne $block ||
    ![regexp {^ACTIVE_LOW_PR_OUT_DFF\[[0-7]\]\.FDRE_PER_N(_replica(_[0-9]+)?)?$} [file tail $src]]} {
    error "No board reset repair needed for $src to $pad ($before ns)"
}
set copy [get_cells -quiet [format {%s/ACTIVE_LOW_PR_OUT_DFF[%d].FDRE_PER_N_dirtwin} $block $copy_index]]
set sig [reset_signature $src]
if {[reset_signature $copy] ne $sig} {error "Reset registers are not equivalent"}

# Move only the first LUT input of the limiting path. The gate can also
# feed internal logic, so check all loads, then time the entire design.
set sink [lindex [get_pins -of_objects $worst] 1]
set gate [get_cells -of_objects $sink]
set from_loads [reset_loads $src]
set to_loads [reset_loads $copy]
set pos [lsearch -exact $from_loads $sink]
if {$pos < 0 || [llength $from_loads] < 2 ||
    [file dirname $gate] ne "apple_bus_board_i" ||
    [get_property REF_NAME $gate] ne "LUT3" ||
    [get_property -quiet DONT_TOUCH $gate] eq "1"} {
    error "Expected a shared board isolation gate at $sink"
}
set init [get_property INIT $gate]
file mkdir $dest
set count [check_routes [file join $dest before_route.rpt]]
report_timing -through $sink -input_pins -max_paths 5 -file [file join $dest before.rpt]
puts "Moving $sink from $src to $copy with identical inputs: $sig"
route_design -unroute -pins $sink
disconnect_net -net [get_nets -of_objects $sink] -objects $sink
connect_net -hier -net [get_nets -of_objects [get_pins $copy/Q]] -objects $sink
# Router hint in ps only. This never changes the timing constraints.
route_design -pins $sink -max_delay 485
if {[get_property INIT $gate] ne $init ||
    [reset_signature $src] ne $sig || [reset_signature $copy] ne $sig ||
    [reset_loads $src] ne [lreplace $from_loads $pos $pos] ||
    [reset_loads $copy] ne [lsort [linsert $to_loads end $sink]]} {
    error "Unexpected logic or connectivity change"
}
check_board_limits
if {[check_routes [file join $dest route_status.rpt]] != $count} {
    error "Routable net count changed"
}
set after [get_property SLACK [get_timing_paths -to [get_ports $pad] -delay_type max -max_paths 1]]
report_timing -through $sink -input_pins -max_paths 5 -file [file join $dest after.rpt]
puts "Board reset refinement: $pad $before -> $after ns"
if {$after < 0.050} {error "Pad still below +50 ps"}

report_timing_summary -delay_type min_max -max_paths 20 -report_unconstrained \
    -check_timing_verbose -file [file join $dest timing_summary.rpt]
report_bus_skew -file [file join $dest bus_skew.rpt]
report_drc -file [file join $dest drc.rpt]
report_utilization -file [file join $dest utilization.rpt]
set timing [timing_run::parse_timing_summary [timing_run::read_text [file join $dest timing_summary.rpt]]]
set skew [timing_run::parse_bus_skew [timing_run::read_text [file join $dest bus_skew.rpt]]]
foreach {key floor} {wns_ns 0.050 whs_ns 0.0 wpws_ns 0.0} {
    set value [dict get $timing $key]
    if {![string is double -strict $value] || $value < $floor} {error "Failed $key: $value"}
}
foreach key {setup_failing_endpoints hold_failing_endpoints pulse_width_failing_endpoints
             unconstrained_internal_endpoints} {
    if {[dict get $timing $key] ne "0"} {error "Failed $key check"}
}
if {[dict get $skew bus_skew_status] ne "PASS" ||
    [llength [get_drc_violations -quiet -filter {SEVERITY == Error || SEVERITY == "Critical Warning"}]]} {
    error "Bus skew or design rule check failed"
}
source [file join $helper_dir check_video_bus_constraints.tcl]
set result [file join $dest refined.dcp]
write_checkpoint $result
timing_run::write_manifest [file join $dest refinement.txt] [dict merge $timing $skew [dict create \
    source_sha256 [timing_run::sha256_file $input_dcp] refined_sha256 [timing_run::sha256_file $result] \
    source_register $src equivalent_register $copy load $sink pad $pad \
    before_ns $before after_ns $after routed_nets $count]]
puts "PASS: $result $timing $skew"
close_design
