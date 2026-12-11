# Run from the repository root with Vivado batch mode.
read_verilog -sv [list hdl/globals.sv hdl/apple/apple_gs_boot_master.sv]
synth_design -top apple_gs_boot_master -part xc7z020clg484-2 -mode out_of_context
set cache_ram [get_cells -hier -filter {REF_NAME == RAMB36E1}]
if {[llength $cache_ram] != 1} {
    error "GS controller must use one RAMB36E1 for the cache, found: $cache_ram"
}
puts "PASS GS cache uses one RAMB36E1: $cache_ram"
