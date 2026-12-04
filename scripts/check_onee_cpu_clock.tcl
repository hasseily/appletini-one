# Check the routed clocks on the ONE//e processor and time its interface.
if {$argc != 2} {error "Usage: check_onee_cpu_clock.tcl <candidate.dcp> <report directory>"}
open_checkpoint [lindex $argv 0]
set reports [file normalize [lindex $argv 1]]
file mkdir $reports
set fast [get_clocks clk_out1_zynq_ps_bd_clk_wiz_1_0]
if {[llength $fast] != 1 || abs([get_property PERIOD $fast] - 7.5) > 0.005} {
    error "Expected one 133.33 MHz fabric clock"
}
set cpu [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ */accelerator_cpu/*}]
if {![llength $cpu]} {error "Missing 65816 registers"}
set clocks [get_clocks -of_objects [get_pins -of_objects $cpu -filter {IS_CLOCK}]]
if {[llength $clocks] != 1 || $clocks ne $fast} {error "Unexpected 65816 clocks: $clocks"}
set fabric [filter [all_registers -clock $fast] {NAME !~ */accelerator_cpu/*}]
if {![llength $fabric]} {error "Missing fabric registers"}
puts "ONE//e 65816: [llength $cpu] sequential cells on $fast, [get_property PERIOD $fast] ns"
foreach {name start end} [list cpu $cpu $cpu fabric_to_cpu $fabric $cpu cpu_to_fabric $cpu $fabric] {
    foreach delay {max min} {
        set paths [get_timing_paths -delay_type $delay -from $start -to $end -max_paths 5]
        if {![llength $paths]} {error "No timed $delay paths in $name"}
        set path [lindex $paths 0]
        if {$delay eq "max"} {
            set uncertainty [get_property USER_UNCERTAINTY $path]
            if {$uncertainty ne "" && abs($uncertainty) > 0.0005} {
                error "Residual user uncertainty in $name: $uncertainty ns"
            }
        }
        set worst [get_property SLACK $path]
        puts "ONE//e $name $delay slack: $worst ns"
        report_timing -of_objects $paths -file [file join $reports "${name}_${delay}.rpt"]
        if {$worst < 0} {error "Failed $delay timing in $name"}
    }
}
