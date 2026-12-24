# Run from the repository root with Vivado batch mode.
read_verilog -sv [list hdl/globals.sv hdl/apple/apple_gs_fast_ram.sv hdl/apple/apple_gs_boot_master.sv]
synth_design -top apple_gs_boot_master -part xc7z020clg484-2 -mode out_of_context
set blocks [get_cells -hier -filter {REF_NAME == RAMB36E1}]
set video_ram [filter $blocks {NAME =~ fast_ram_i/*}]
set other_ram [filter $blocks {NAME !~ fast_ram_i/*}]
if {[lsort [get_property NAME $other_ram]] ne {boot_trace_reg lines_reg rom_lines_reg} ||
    [llength $video_ram] != 19} {
    error "Expected one trace, two cache and 19 video RAMB36E1 blocks, found: $blocks"
}
puts "PASS GS controller uses one trace, two cache and 19 video RAMB36E1 blocks"
