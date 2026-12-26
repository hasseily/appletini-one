# Inspect the accelerator on the exact routed design.
if {$argc != 2} {
    error "Usage: check_onee_cpu_clock.tcl <candidate.dcp> <report directory>"
}
source [file join [file dirname [info script]] check_shared_cpu_clock.tcl]
open_checkpoint [lindex $argv 0]
# A fractional divider can produce the same period with higher uncertainty.
set mmcm [get_cells zynq_ps_i/zynq_ps_bd_i/clk_wiz_1/inst/mmcm_adv_inst]
if {[llength $mmcm] != 1} {error "Expected one fabric MMCM"}
foreach {prop expected} {DIVCLK_DIVIDE 1 CLKFBOUT_MULT_F 9 CLKOUT0_DIVIDE_F 9 CLKOUT1_DIVIDE 6} {
    set actual [get_property $prop $mmcm]
    if {![string is double -strict $actual] || $actual != $expected} {
        error "Fabric MMCM $prop is $actual, expected $expected"
    }
    puts "FABRIC_MMCM $prop $actual"
}
set reports [file normalize [lindex $argv 1]]
file mkdir $reports
set fast [check_shared_cpu_clock]
set regs [get_cells -hier -filter {NAME =~ *acc_island_i/* && IS_PRIMITIVE &&
                                  (REF_NAME =~ FD* || REF_NAME =~ RAM*)}]
set failed {}
foreach delay {max min} {
    foreach {name start end} [list cpu $regs $regs to_cpu $fast $regs from_cpu $regs $fast] {
        set paths [get_timing_paths -delay_type $delay -from $start -to $end -max_paths 10]
        if {![llength $paths]} {error "No timed $delay paths in $name"}
        set worst [get_property SLACK [lindex $paths 0]]
        puts "65816 $name $delay slack: $worst ns"
        report_timing -delay_type $delay -from $start -to $end -max_paths 10 \
            -file [file join $reports "${name}_$delay.rpt"]
        if {$worst < 0 || ($delay eq "max" && $worst == 0)} {
            lappend failed "$name $delay"
        }
    }
}
close_design
if {[llength $failed]} {error "65816 timing failed for $failed"}
exit
