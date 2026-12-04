# Run on the routed candidate DCP, after the release flow restores nominal
# timing constraints. Keep evidence for both directions of the CPU interface.
if {$argc != 2} {
    error "Usage: check_onee_cpu_clock.tcl <candidate.dcp> <report directory>"
}
open_checkpoint [lindex $argv 0]
set reports [file normalize [lindex $argv 1]]
file mkdir $reports
set buffer [get_cells -hierarchical -filter {NAME =~ */acc_clock_buffer}]
if {[llength $buffer] != 1 || [get_property REF_NAME $buffer] ne "BUFGCTRL"} {
    error "Expected one 7-series CPU clock buffer"
}
set source [get_clocks -of_objects [get_pins "$buffer/I0"]]
set fast [get_clocks clk_out1_zynq_ps_bd_clk_wiz_1_0]
set cpu [get_clocks -of_objects [get_pins "$buffer/O"]]
if {[llength $fast] != 1 || [llength $cpu] != 1 || [llength $source] != 1} {
    error "Expected one fabric, source and CPU clock: $fast / $source / $cpu"
}
set fast_pin [get_property SOURCE_PINS $fast]
set raw_pin [get_property SOURCE_PINS $source]
set period [get_property PERIOD $fast]
# Vivado reports this clock wizard at 7.499 ns. Check its nominal
# frequency and the exact generated-clock relationship independently.
if {[file dirname $fast_pin] ne [file dirname $raw_pin] ||
    [file tail $fast_pin] ne "CLKOUT0" || [file tail $raw_pin] ne "CLKOUT2" ||
    [get_property MASTER_CLOCK $source] ne [get_property MASTER_CLOCK $fast] ||
    [get_property MASTER_CLOCK $cpu] ne [get_property NAME $source] ||
    [get_property NAME $cpu] ne "onee_cpu_clk" ||
    abs($period - 7.5) > 0.005 ||
    abs([get_property PERIOD $source] - $period) > 0.0005 ||
    abs([get_property PERIOD $cpu] - 2 * $period) > 0.0005 ||
    [get_property WAVEFORM $cpu] ne [get_property WAVEFORM $source]} {
    error "Unexpected clock tree: $fast_pin ($period ns), $raw_pin, $cpu"
}
puts "ONE//e clock periods: fabric $period ns, CPU [get_property PERIOD $cpu] ns"
foreach {name start end} [list cpu $cpu $cpu fabric_to_cpu $fast $cpu cpu_to_fabric $cpu $fast] {
    foreach delay {max min} {
        set paths [get_timing_paths -delay_type $delay -from $start -to $end -max_paths 5]
        if {![llength $paths]} {error "No timed $delay paths in $name"}
        set worst [get_property SLACK [lindex $paths 0]]
        puts "ONE//e $name $delay slack: $worst ns"
        report_timing -of_objects $paths -file [file join $reports "${name}_${delay}.rpt"]
        if {$worst < 0} {error "Failed $delay timing in $name"}
    }
}
