# Run from the repository root with Vivado batch mode.
read_verilog -sv [list hdl/globals.sv hdl/apple/apple_gs_boot_master.sv]
synth_design -top apple_gs_boot_master -part xc7z020clg484-2 -mode out_of_context
set cache_ram [get_cells -hier -filter {REF_NAME == RAMB36E1}]
if {[llength $cache_ram] != 2} {
    error "GS controller must use two RAMB36E1 blocks, found: $cache_ram"
}
puts "PASS GS ROM and RAM caches use two RAMB36E1 blocks: $cache_ram"
