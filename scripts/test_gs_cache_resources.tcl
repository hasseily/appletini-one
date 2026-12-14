# Run from the repository root with Vivado batch mode.
read_verilog -sv [list hdl/globals.sv hdl/apple/apple_gs_fast_ram.sv hdl/apple/apple_gs_boot_master.sv]
synth_design -top apple_gs_boot_master -part xc7z020clg484-2 -mode out_of_context
set cache_ram [get_cells -hier -filter {REF_NAME == RAMB36E1}]
set video_ram [get_cells -hier -filter {REF_NAME == RAMB36E1 && NAME =~ *fast_ram_i/*}]
if {[llength $cache_ram] - [llength $video_ram] != 2 || [llength $video_ram] != 19} {
    error "GS controller needs two cache and 19 video RAMB36E1 blocks, found: $cache_ram"
}
puts "PASS GS controller uses two cache and 19 video RAMB36E1 blocks: $cache_ram"
