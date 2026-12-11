# After logic optimization, raise the fabric margin for placement and the
# first physical optimization.
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
appletini_timing_margin::move opt place
