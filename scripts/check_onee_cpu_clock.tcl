# Run on the routed candidate DCP, after the release flow restores nominal
# timing constraints. Keep evidence for the CPU clock and both crossings.
if {$argc != 2} {
    error "Usage: check_onee_cpu_clock.tcl <candidate.dcp> <report directory>"
}
open_checkpoint [lindex $argv 0]
set reports [file normalize [lindex $argv 1]]
file mkdir $reports
set fast [get_clocks clk_out1_zynq_ps_bd_clk_wiz_1_0]
set cpu [get_clocks clk_out3_zynq_ps_bd_clk_wiz_1_0]
if {[llength $fast] != 1 || [llength $cpu] != 1} {
    error "Expected one fabric and one CPU clock: $fast / $cpu"
}
set island [get_cells -hierarchical -filter {NAME =~ */acc_island_i}]
if {[llength $island] != 1} {
    error "Expected one 65816 island"
}
set cpu_clock_of_core [get_clocks -of_objects [get_pins -of_objects \
    [get_cells -hierarchical -filter {NAME =~ */acc_island_i/accelerator_cpu/STATE_reg[0]}] \
    -filter {REF_PIN_NAME == C}]]
set period [get_property PERIOD $cpu]
# Vivado reports the fabric clock at 7.499 ns.
if {$cpu_clock_of_core ne $cpu || abs($period - 10.0) > 0.005 ||
    abs([get_property PERIOD $fast] - 7.5) > 0.005} {
    error "Unexpected clocks: fabric [get_property PERIOD $fast] ns, CPU $period ns, core on $cpu_clock_of_core"
}
puts "ONE//e clock periods: fabric [get_property PERIOD $fast] ns, CPU $period ns"
foreach {name start end delays} [list cpu $cpu $cpu {max min} \
        fabric_to_cpu $fast $cpu max cpu_to_fabric $cpu $fast max] {
    foreach delay $delays {
        set paths [get_timing_paths -delay_type $delay -from $start -to $end -max_paths 5]
        if {![llength $paths]} {error "No timed $delay paths in $name"}
        set worst [get_property SLACK [lindex $paths 0]]
        puts "ONE//e $name $delay slack: $worst ns"
        report_timing -of_objects $paths -file [file join $reports "${name}_${delay}.rpt"]
        if {$worst < 0} {error "Failed $delay timing in $name"}
    }
}
