# Run from the repository root with Vivado batch mode.
read_verilog -sv [list hdl/globals.sv hdl/apple/vtw_cycle_queue.sv \
    hdl/apple/apple_gs_fast_ram.sv hdl/apple/apple_gs_boot_master.sv]
synth_design -top apple_gs_boot_master -part xc7z020clg484-2 -mode out_of_context \
    -generic SHARED_GRAPHICS=1
set blocks [get_cells -hier -filter {REF_NAME == RAMB36E1}]
set halves [get_cells -quiet -hier -filter {REF_NAME == RAMB18E1}]
set expected {boot_trace_reg fast_ram_i/l2_data_reg fast_ram_i/text_pages_reg rom_lines_reg}
if {[llength $blocks] != 4 || [lsort [get_property NAME $blocks]] ne $expected ||
    [llength $halves] != 1 || [get_property NAME $halves] ne "fast_ram_i/l2_tags_reg"} {
    error "Unexpected controller RAMB36E1 ($blocks) or RAMB18E1 ($halves)"
}
report_utilization -hierarchical
puts "PASS GS controller uses 4 RAMB36E1 (one text, one trace, one ROM, one L2 data) and one L2 tag RAMB18E1"
