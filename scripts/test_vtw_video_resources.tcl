# Check both video clients together. Only the mirror, the GS text page
# and the expansion cache should use block RAM in this pair.
read_verilog -sv [list hdl/globals.sv hdl/apple/apple_gs_fast_ram.sv \
    hdl/apple/vtw_video_coalescer.sv hdl/sim/tb_vtw_shared_video_pair.sv]
synth_design -top tb_vtw_shared_video_pair -part xc7z020clg484-2 -mode out_of_context
set blocks [get_cells -hier -filter {REF_NAME == RAMB36E1}]
set halves [get_cells -quiet -hier -filter {REF_NAME == RAMB18E1}]
set video [filter $blocks {NAME =~ video_coalescer_i/*}]
if {[llength $blocks] != 38 || [llength $video] != 36 || [llength $halves] != 1} {
    error "Unexpected video memory RAMB36E1 ($blocks) or RAMB18E1 ($halves)"
}
report_utilization -hierarchical
puts "PASS //e mirror and GS graphics share 36 RAMB36E1"
