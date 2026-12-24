# Run from the project root. This measures internal register paths only.
# Use check_onee_cpu_clock.tcl on the whole-board route for signoff.
if {$argc != 1} {
    error "Usage: check_65816_timing.tcl <report directory>"
}
set out [file normalize [lindex $argv 0]]
file mkdir $out
set_param general.maxThreads 8
create_project -in_memory -part xc7z020clg484-2
set manifest [open hdl/hdl_sources.txt]
foreach line [split [read $manifest] "\n"] {
    set src [string trim $line]
    if {[regexp {^(globals|cdc_bit_sync|reset_sync|apple/apple_gs_cpu_ram|apple/vtw_cycle_queue|apple/vtw_acc_island|\.\./third_party/p65c816/\w+)\.sv$} $src]} {
        read_verilog -sv [file normalize [file join hdl $src]]
    }
}
close $manifest
synth_design -top vtw_acc_island -part xc7z020clg484-2 -mode out_of_context -flatten_hierarchy rebuilt
create_clock -period 7.499 -name shared [get_ports clk]
set_clock_uncertainty -setup 0.200 [get_clocks shared]
opt_design -directive Explore
place_design -directive ExtraNetDelay_high
phys_opt_design -directive Explore
set_clock_uncertainty -setup 0.0 [get_clocks shared]
route_design -directive Explore
phys_opt_design -directive AggressiveExplore
report_timing_summary -max_paths 12 -file [file join $out summary.rpt]
report_utilization -file [file join $out util.rpt]
write_checkpoint -force [file join $out routed.dcp]
foreach delay {max min} {
    set path [get_timing_paths -delay_type $delay -max_paths 1]
    if {![llength $path]} {error "Missing $delay timing path"}
    set slack [get_property SLACK $path]
    puts "65816 internal $delay slack $slack ns"
    if {$slack <= 0} {error "Nonpositive $delay slack on the shared clock"}
}
exit
