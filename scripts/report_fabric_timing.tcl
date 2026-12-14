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
set worst [get_timing_paths -from $fabric -to $fabric -delay_type max -max_paths 1]
if {[llength $worst] != 1} {error "Missing fabric setup path."}
set margin [get_property USER_UNCERTAINTY $worst]
if {$margin ne "" && abs(double($margin)) > 0.0005} {
    error "The checkpoint still has $margin ns of temporary setup margin."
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
set sources_fd [open [file join $dest pad_sources.tsv] w]
puts $sources_fd "group\tslack\tfrom\tto\tlevels\tlogic\troute\tuncertainty"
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
