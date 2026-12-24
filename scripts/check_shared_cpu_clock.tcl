# Run after linking the design. The 65816 no longer has a second clock.
# Check the actual clock pins so a spare MMCM output cannot pass this test.
proc check_shared_cpu_clock {} {
    set fabric [get_clocks clk_out1_zynq_ps_bd_clk_wiz_1_0]
    if {[llength $fabric] != 1 || abs([get_property PERIOD $fabric] - 7.5) > 0.005} {
        error "Expected one 133 MHz fabric clock"
    }
    foreach name {shadow_gs shadow_legacy clk_out3_zynq_ps_bd_clk_wiz_1_0} {
        if {[llength [get_clocks -quiet $name]]} {error "Unexpected CPU clock $name"}
    }
    foreach name {accelerator_cpu cpu_ram_i request_fifo_i message_fifo_i} {
        set cells [get_cells -hier -filter "NAME =~ *acc_island_i/$name/* && REF_NAME =~ FD*"]
        set pins [get_pins -of_objects $cells -filter {REF_PIN_NAME == C}]
        if {![llength $pins] || [get_clocks -of_objects $pins] ne $fabric} {
            error "Missing or split 65816 clock in $name"
        }
        puts "SHARED_CLOCK $name [llength $pins] pins on $fabric"
    }
    # Include cache tags, data, and the distributed queues. Check the
    # write clocks on the actual RAM primitives after synthesis.
    set local_ram [get_cells -hier -filter {NAME =~ *acc_island_i/* && IS_PRIMITIVE && REF_NAME =~ RAM*}]
    set pins [get_pins -of_objects $local_ram -filter {REF_PIN_NAME == WCLK || REF_PIN_NAME == CLK}]
    if {![llength $local_ram] || [llength $pins] != [llength $local_ram] ||
        [get_clocks -of_objects $pins] ne $fabric} {
        error "Check the accelerator RAM write clocks"
    }
    puts "SHARED_CLOCK [llength $pins] local RAM write clocks on $fabric"
    set ram [get_cells -hier -filter {NAME =~ *vtw_core_top_i/shadow_i/* && REF_NAME =~ RAMB*}]
    set pins [get_pins -of_objects $ram -filter {REF_PIN_NAME == CLKARDCLK || REF_PIN_NAME == CLKBWRCLK}]
    if {![llength $ram] || [llength $pins] != 2*[llength $ram] || [get_clocks -of_objects $pins] ne $fabric} {
        error "Check both ports of all shadow RAMs"
    }
    set ps [get_pins -hier -filter {NAME =~ *psram_driver_i/psram_clk_oddr_i/C}]
    if {[llength $ps] != 1 || [get_clocks -of_objects $ps] ne $fabric} {
        error "Missing shared PSRAM clock"
    }
    puts "SHARED_CLOCK [llength $ram] dual-port RAMs and PSRAM on $fabric"
    return $fabric
}
