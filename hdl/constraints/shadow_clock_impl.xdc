# Clock Wizard output clocks become available when Vivado links the IP.
# Shadow port A has two mutually exclusive owners. The GS takes the port
# while the legacy CPU is held in reset. Time both directions against the
# selected parent, including insertion delay through the global mux.
set shadow_clock_mux [get_cells -hierarchical -filter {NAME =~ *vtw_core_top_i/shadow_clock_i* && REF_NAME == BUFGCTRL}]
set shadow_clock_out [get_pins -of_objects $shadow_clock_mux -filter {REF_PIN_NAME == O}]
create_generated_clock -name shadow_legacy -divide_by 1 \
    -source [get_pins -of_objects $shadow_clock_mux -filter {REF_PIN_NAME == I0}] \
    $shadow_clock_out
create_generated_clock -add -name shadow_gs -divide_by 1 \
    -source [get_pins -of_objects $shadow_clock_mux -filter {REF_PIN_NAME == I1}] \
    -master_clock [get_clocks clk_out3_zynq_ps_bd_clk_wiz_1_0] $shadow_clock_out
set_clock_groups -logically_exclusive -group [get_clocks shadow_legacy] -group [get_clocks shadow_gs]
set_clock_groups -logically_exclusive -group [get_clocks shadow_legacy] \
    -group [get_clocks clk_out3_zynq_ps_bd_clk_wiz_1_0]
set_clock_groups -logically_exclusive -group [get_clocks shadow_gs] \
    -group [get_clocks clk_out1_zynq_ps_bd_clk_wiz_1_0]
