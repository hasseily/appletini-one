# Use from project creation and both build drivers, including saved projects.
# Keep validation in normal Tcl; XDC does not support if/error commands.
foreach impl_xdc {video_cdc_impl.xdc shadow_clock_impl.xdc} {
    set impl_path [file normalize [file join [file dirname [info script]] \
        .. hdl constraints $impl_xdc]]
    if {![file isfile $impl_path]} {
        error "Missing implementation constraints: $impl_path"
    }
    set impl_file [get_files -quiet -of_objects [get_filesets constrs_1] \
        $impl_path]
    if {[llength $impl_file] == 0} {
        add_files -fileset constrs_1 -norecurse $impl_path
        set impl_file [get_files -quiet -of_objects [get_filesets constrs_1] \
            $impl_path]
    }
    if {[llength $impl_file] != 1} {
        error "Expected exactly one implementation constraint file"
    }
    set_property -dict [list USED_IN_SYNTHESIS false \
        USED_IN_IMPLEMENTATION true PROCESSING_ORDER LATE] $impl_file
    if {[get_property USED_IN_SYNTHESIS $impl_file] ||
        ![get_property USED_IN_IMPLEMENTATION $impl_file] ||
        [get_property PROCESSING_ORDER $impl_file] ne "LATE"} {
        error "Implementation constraint properties did not apply to $impl_path"
    }
}
