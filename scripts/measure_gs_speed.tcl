# xsdb scripts/measure_gs_speed.tcl [milliseconds]
# Read-only. Use F1.4.0dev66 or later on a running IIgs accelerator.
# An effective MHz here is one retired 65816 cycle per microsecond.
proc gs_sample {} {
    set config [mrd -force -value 0x40040020]
    set before [clock microseconds]
    set regs [mrd -force -value 0x40000330 12]
    set after [clock microseconds]
    if {[llength $regs] != 12 || ($config >> 24) != 0x47 ||
        ([lindex $regs 0] & 0xff0000e1) != 0x19000001} {
        error "Expected a running IIgs accelerator with no controller error"
    }
    # CC status, CE physical transfers, D5 boot number, D7 retired cycles.
    return [list [expr {($before+$after)/2}] [expr {[lindex $regs 9] >> 24}] \
        $config [lindex $regs 11] [lindex $regs 2] [expr {$after-$before}]]
}

proc gs_measure {first last} {
    lassign $first t0 boot0 cfg0 c0 x0 latency0
    lassign $last  t1 boot1 cfg1 c1 x1 latency1
    if {$boot0 != $boot1 || $cfg0 != $cfg1} {
        error "IIgs takeover or speed/RAM setting changed during sample"
    }
    set us [expr {$t1-$t0}]
    # At 133.33 MHz the shortest wrap time is over 32 seconds.
    if {$us <= 0 || $us > 30000000 || $latency0+$latency1 > $us/10} {
        error "Invalid interval or excessive JTAG latency"
    }
    set cycles [expr {($c1-$c0) & 0xffffffff}]
    set transfers [expr {($x1-$x0) & 0xffffffff}]
    if {!$cycles} {
        error "No cycles retired. Check for a halted CPU or firmware older than dev66"
    }
    return [list $us $cycles $transfers [expr {double($cycles)/$us}]]
}

if {$argc == 1 && [lindex $argv 0] eq "--self-test"} {
    # Both counters wrap once. A reset or a divider change must reject the pair.
    set a {1000000 7 0x47000027 4294967290 4294967294 1000}
    set b {3000000 7 0x47000027 9999994 1 1000}
    if {[gs_measure $a $b] ne {2000000 10000000 3 5.0}} {error "Wrong rate or wrap"}
    foreach {index value} {0 1000000 0 33000000 1 8 2 0x47000427 3 4294967290 5 300000} {
        if {![catch {gs_measure $a [lreplace $b $index $index $value]}]} {
            error "Accepted invalid sample field $index"
        }
    }
    puts "PASS GS JTAG speed arithmetic, wrap and invalid samples"
} else {
    set ms 2000
    if {$argc == 1} {set ms [lindex $argv 0]}
    if {$argc > 1 || ![string is integer -strict $ms] || $ms < 250 || $ms > 20000} {
        error "Usage: xsdb scripts/measure_gs_speed.tcl [250..20000 ms]"
    }
    connect
    try {
        after 1100
        targets -set -filter {name == "APU"}
        set a [gs_sample]
        after $ms
        set b [gs_sample]
        lassign [gs_measure $a $b] elapsed retired transfers mhz
        puts [format "IIgs boot %d config 0x%08X, %d us, %d retired cycles, %d physical transfers, %.4f effective MHz" \
            [lindex $b 1] [lindex $b 2] $elapsed $retired $transfers $mhz]
    } finally {
        disconnect
    }
}
