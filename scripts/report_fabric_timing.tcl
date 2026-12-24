# Compare routed designs at the board limits, including runs that missed timing.
# vivado -mode batch -source scripts/report_fabric_timing.tcl -tclargs INPUT.dcp OUTPUT_DIR
if {[llength $argv] != 2} {
    error "Pass a routed checkpoint and an output directory."
}
lassign $argv checkpoint dest
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
open_checkpoint $checkpoint
set fabric [get_clocks clk_out1_zynq_ps_bd_clk_wiz_1_0]
if {[llength $fabric] != 1} {error "Expected one fabric clock."}
appletini_timing_margin::check_bus_output_limits $fabric 10.000 8.000
foreach {domain clock_name} [list fabric clk_out1_zynq_ps_bd_clk_wiz_1_0 \
                                  accelerator [appletini_timing_margin::cpu_group] \
                                  pixel clk_out1_zynq_ps_bd_clk_wiz_0_0] {
    set clock [get_clocks -quiet $clock_name]
    if {[llength $clock] != 1} {error "Expected one $domain clock."}
    set worst [get_timing_paths -from $clock -to $clock -delay_type max -max_paths 1]
    if {[llength $worst] != 1} {error "Missing $domain setup path."}
    set margin [get_property USER_UNCERTAINTY $worst]
    if {$margin ne "" && abs(double($margin)) > 0.0005} {
        error "The $domain clock still has $margin ns of temporary setup margin."
    }
    puts "$domain worst setup: [get_property SLACK $worst] ns"
}

proc save_paths {fd label paths} {
    foreach path $paths {
        set row [list $label]
        foreach key {SLACK STARTPOINT_PIN ENDPOINT_PIN LOGIC_LEVELS
                     DATAPATH_LOGIC_DELAY DATAPATH_NET_DELAY USER_UNCERTAINTY} {
            lappend row [get_property -quiet $key $path]
        }
        puts $fd [join $row "\t"]
    }
}

file mkdir $dest
report_utilization -hierarchical -hierarchical_depth 4 -file [file join $dest hierarchy.rpt]
report_high_fanout_nets -timing -load_types -max_nets 100 -file [file join $dest fanout.rpt]
set fd [open [file join $dest near.tsv] w]
puts $fd "group\tslack\tfrom\tto\tlevels\tlogic\troute\tuncertainty"
# Ask Vivado to filter before it rounds the reported slack to picoseconds.
foreach limit {0.050 0.100 0.250} {
    set paths [get_timing_paths -quiet -from $fabric -to $fabric -delay_type max \
        -max_paths 5000 -nworst 1 -slack_lesser_than $limit]
    set count [llength $paths]
    if {$count == 5000} {set count "at least 5000"}
    puts "Fabric endpoints below $limit ns: $count"
}
save_paths $fd fabric $paths
# Count the registers Vivado actually kept. A net can have a different
# name on each side of a hierarchy boundary, so count leaf loads at Q.
set run_cells [get_cells -quiet -hierarchical -filter {
    IS_SEQUENTIAL == 1 && NAME =~ */onee_mode_safety_guard_i/onee_run_q_reg*}]
if {[llength $run_cells]} {
    set run_fd [open [file join $dest onee_run.tsv] w]
    puts $run_fd "register\tlocation\tloads\tsetup_ns\tendpoint"
    foreach cell $run_cells {
        set net [get_nets -of_objects [get_pins $cell/Q]]
        set loads [get_pins -quiet -leaf -of_objects $net -filter {DIRECTION == IN}]
        set path [get_timing_paths -quiet -from $cell -to $fabric -delay_type max -max_paths 1]
        set row [list $cell [get_property LOC $cell] [llength $loads]]
        if {[llength $path]} {
            lappend row [get_property SLACK $path] [get_property ENDPOINT_PIN $path]
        } else {
            # Pad-only copies have no fabric endpoint.
            lappend row "" ""
        }
        puts $run_fd [join $row "\t"]
    }
    close $run_fd
    puts "ONE//e run registers: [llength $run_cells]"
}
set sources_fd [open [file join $dest pad_sources.tsv] w]
puts $sources_fd "group\tslack\tfrom\tto\tlevels\tlogic\troute\tuncertainty"
# Moving the slot 5 copy can improve the output at the expense of
# the register inputs. Older checkpoints may predate this copy.
set slot5 [get_cells -quiet {apple_top_i/card_slot_enable_mask_q_reg[5]_dirtwin}]
if {[llength $slot5] == 1} {
    puts "Slot 5 copy at [get_property LOC $slot5] fixed [get_property IS_LOC_FIXED $slot5]"
    foreach pin [get_pins -of_objects $slot5 -filter {DIRECTION == IN && REF_PIN_NAME != C}] {
        foreach delay {max min} {
            set path [get_timing_paths -quiet -to $pin -delay_type $delay -max_paths 1]
            if {[llength $path]} {
                set input [get_property REF_PIN_NAME $pin]
                puts "Slot 5 $input $delay slack: [get_property SLACK $path] ns"
                save_paths $fd slot5_${input}_$delay $path
            }
        }
    }
}
foreach pin $appletini_timing_margin::pad_names {
    set pad [get_ports $pin]
    set paths [get_timing_paths -from $fabric -to $pad -delay_type max \
        -max_paths 30 -nworst 30]
    save_paths $fd $pin $paths
    puts "$pin worst setup: [get_property SLACK [lindex $paths 0]] ns"
    # One origin can occupy all 30 rows. Also measure each register's
    # worst path to this pad, including any copies made during placement.
    set starts [all_fanin -flat -startpoints_only $pad]
    set cells [get_cells -quiet -of_objects $starts -filter {IS_SEQUENTIAL == 1}]
    foreach cell $cells {
        set path [get_timing_paths -quiet -from $cell -to $pad -delay_type max -max_paths 1]
        save_paths $sources_fd $pin $path
    }
}
close $sources_fd
close $fd
close_design
