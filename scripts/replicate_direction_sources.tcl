# Give the Apple direction and transceiver control pads local source registers.
#
# a2fpga_dir_a and a2fpga_dir_d have a 10 ns register-to-pad limit. About 25
# registers all over the fabric feed them through two to four LUT levels:
# machine identity, policy, ONE//e isolation and IIgs ownership. Most of these
# registers also have many other loads, so the placer cannot keep them near
# the two pads, and one of them misses the limit in most runs.
#
# This hook runs before place_design. For each flip-flop that starts a path to
# a direction pad and also has loads outside that logic, it adds a twin
# flip-flop of the same type with the same D, CE, reset and clock nets and the
# same INIT. The twin has the same value as the original in every clock cycle.
# Only move a load if all of its paths end at Apple pads. A LUT in the
# direction path may also drive thousands of internal register inputs.
#
# Split shared LUTs from the pad end first. This lets the same rule reach
# registers behind the slot select, board reset and data override gates.
# Copies use the original function and inputs. No bus phase changes.
source [file join [file dirname [info script]] fabric_timing_margin.tcl]
namespace eval appletini_dir_twins {
    variable ports $::appletini_timing_margin::pad_names
    variable ff_types {FDRE FDSE FDCE FDPE}
    variable suffix _dirtwin

    proc parent_of {name} {
        set cut [string last / $name]
        if {$cut < 0} {return ""}
        return [string range $name 0 [expr {$cut - 1}]]
    }

    # 1 if the cell or one of its parents refuses netlist edits.
    proc is_protected {cell} {
        set name [get_property NAME $cell]
        while {$name ne ""} {
            set scope [get_cells -quiet $name]
            if {[llength $scope] == 1 &&
                [get_property -quiet DONT_TOUCH $scope] eq "1"} {
                return 1
            }
            set name [parent_of $name]
        }
        return 0
    }

    proc only_apple_pads {pin} {
        set ends [all_fanout -quiet -flat -endpoints_only -from $pin]
        if {[llength $ends] == 0} {return 0}
        foreach end $ends {
            if {[get_property CLASS $end] ne "port" ||
                ![regexp {^a2(fpga|ctrl)_} [get_property NAME $end]]} {
                return 0
            }
        }
        return 1
    }

    proc split_sources {pads output_pin tag {offset 0}} {
        variable ff_types
        # Membership alone does not exclude shared downstream LUTs.
        array set in_cone {}
        set cone [all_fanin -flat $pads]
        foreach pin $cone {
            set in_cone($pin) 1
        }

        set made {}
        set skipped {}
        if {$output_pin eq "O"} {
            set candidates [get_cells -quiet -of_objects $cone -filter {REF_NAME =~ LUT?}]
        } else {
            set candidates [get_cells -quiet -of_objects [all_fanin -flat -startpoints_only $pads]]
        }
        foreach cell $candidates {
            if {[llength $cell] != 1} {continue}
            set ref [get_property REF_NAME $cell]
            if {$output_pin eq "O"} {
                if {![regexp {^LUT[1-6]$} $ref] ||
                    [string match "*$tag" $cell] ||
                    [get_property -quiet IS_LOC_FIXED $cell] eq "1" ||
                    [llength [get_cells -quiet "${cell}$tag"]]} {continue}
                # Adding an input to a protected driver also edits its net.
                set pins [get_pins -of_objects $cell]
                if {[llength [get_nets -quiet -segments -of_objects $pins \
                                  -filter {DONT_TOUCH == 1}]]} {continue}
            } elseif {[lsearch -exact $ff_types $ref] < 0} {
                lappend skipped "$cell ($ref)"
                continue
            }
            if {[is_protected $cell] || [get_property -quiet ASYNC_REG $cell] eq "1"} {
                lappend skipped "$cell (protected or synchronizer)"
                continue
            }
            set q_net [get_nets -quiet -of_objects [get_pins $cell/$output_pin]]
            if {[llength $q_net] != 1} {continue}
            if {[get_property -quiet DONT_TOUCH $q_net] eq "1"} {continue}
            set cone_loads {}
            set other_loads {}
            foreach load [get_pins -quiet -leaf -of_objects $q_net \
                    -filter {DIRECTION == IN}] {
                if {[info exists in_cone($load)] && [only_apple_pads $load]} {
                    lappend cone_loads $load
                } else {
                    lappend other_loads $load
                }
            }
            if {[llength $cone_loads] == 0 || [llength $other_loads] == 0} {
                # Already private to the direction logic, or not a real source.
                continue
            }

            set twin_name "[get_property NAME $cell]$tag"
            create_cell -reference $ref $twin_name
            set twin [get_cells $twin_name]
            foreach property {INIT IS_C_INVERTED IS_D_INVERTED IS_R_INVERTED
                              IS_S_INVERTED IS_CLR_INVERTED IS_PRE_INVERTED} {
                set value [get_property -quiet $property $cell]
                if {$value ne ""} {
                    set_property $property $value $twin
                }
            }
            foreach pin [get_pins -of_objects $cell -filter {DIRECTION == IN}] {
                set net [get_nets -quiet -of_objects $pin]
                if {[llength $net] != 1} {
                    error "Unconnected input on direction source: $pin"
                }
                connect_net -hier -net $net -objects \
                    [get_pins $twin_name/[get_property REF_PIN_NAME $pin]]
            }
            # connect_net -hier copies the leaf name into other scopes.
            # The GS probe and SmartPort both have a drive_q_reg and can
            # feed different inputs of one LUT in the SmartPort scope.
            set twin_net "${twin_name}_q_[expr {$offset + [llength $made]}]"
            if {[llength [get_nets -quiet $twin_net]] != 0} {
                error "Direction-source net already exists: $twin_net"
            }
            create_net $twin_net
            connect_net -net [get_nets $twin_net] -objects [get_pins $twin_name/$output_pin]
            foreach load $cone_loads {
                disconnect_net -net [get_nets -of_objects $load] -objects $load
            }
            connect_net -hier -net [get_nets $twin_net] -objects $cone_loads
            # Verify before the next layer can give an input its own copy.
            lappend made $twin
            foreach property {REF_NAME INIT IS_C_INVERTED IS_D_INVERTED
                              IS_R_INVERTED IS_S_INVERTED IS_CLR_INVERTED
                              IS_PRE_INVERTED} {
                if {[get_property -quiet $property $cell] ne
                    [get_property -quiet $property $twin]} {
                    error "Twin differs in $property: $twin"
                }
            }
            foreach pin [get_pins -of_objects $cell -filter {DIRECTION == IN}] {
                set twin_pin [get_pins \
                    [get_property NAME $twin]/[get_property REF_PIN_NAME $pin]]
                # Compare drivers: one net has a different name at each level.
                set driver [get_pins -quiet -leaf -of_objects \
                    [get_nets -of_objects $pin] -filter {DIRECTION == OUT}]
                set twin_driver [get_pins -quiet -leaf -of_objects \
                    [get_nets -of_objects $twin_pin] -filter {DIRECTION == OUT}]
                if {$driver ne $twin_driver ||
                    [get_property -quiet TYPE [get_nets -of_objects $pin]] ne
                    [get_property -quiet TYPE [get_nets -of_objects $twin_pin]]} {
                    error "Twin input differs from its original: $twin_pin"
                }
            }
            set output [get_pins [get_property NAME $twin]/$output_pin]
            set net [get_nets -of_objects $output]
            set drivers [get_pins -leaf -of_objects $net -filter {DIRECTION == OUT}]
            if {[llength $drivers] != 1 || [lindex $drivers 0] ne $output} {
                error "Expected only $output to drive $net, found $drivers"
            }
            set twin_loads [get_pins -quiet -leaf -of_objects $net -filter {DIRECTION == IN}]
            if {[lsort $twin_loads] ne [lsort $cone_loads]} {
                error "Twin loads differ from the moved loads: $twin"
            }
            if {![only_apple_pads [get_pins $twin/$output_pin]]} {
                error "Direction-source twin reaches internal logic: $twin"
            }
            foreach load $twin_loads {
                if {![info exists in_cone($load)]} {
                    error "Twin drives a pin outside the direction logic: $load"
                }
            }
            set left [get_pins -quiet -leaf -of_objects \
                [get_nets -of_objects [get_pins [get_property NAME $cell]/$output_pin]] \
                -filter {DIRECTION == IN}]
            if {[lsort $left] ne [lsort $other_loads]} {
                error "Original lost a load outside the direction logic: $cell"
            }
            puts "Direction-source twin: $twin ([llength $cone_loads] loads moved, [llength $other_loads] kept)"
        }
        if {$output_pin eq "O"} {return $made}
        foreach item $skipped {
            puts "Direction source without twin: $item"
        }
        return $made
    }

    # A LUT copy keeps the input nets of its original. If the driver of
    # such a net already had a copy when the LUT got its own, the LUT copy
    # still loads the original driver, and that one stays with its other
    # loads, far from the pads. Move each such input to the copy of its
    # driver. That copy has the same function and the same inputs, so no
    # value changes.
    proc join_copies {gates} {
        set moved 0
        foreach gate $gates {
            foreach pin [get_pins -of_objects $gate -filter {DIRECTION == IN}] {
                set net [get_nets -quiet -of_objects $pin]
                if {[llength $net] != 1} {continue}
                set driver [get_pins -quiet -leaf -of_objects $net \
                    -filter {DIRECTION == OUT}]
                if {[llength $driver] != 1} {continue}
                set source [get_cells -of_objects $driver]
                set copy [get_cells -quiet "[get_property NAME $source]_dirlut"]
                if {[llength $copy] != 1} {continue}
                set copy_net [get_nets -of_objects \
                    [get_pins [get_property NAME $copy]/O]]
                disconnect_net -net $net -objects $pin
                connect_net -hier -net $copy_net -objects $pin
                puts "Direction LUT copy input moved: $pin now from $copy"
                incr moved
            }
        }
        foreach gate $gates {
            if {![only_apple_pads [get_pins [get_property NAME $gate]/O]]} {
                error "Direction LUT copy reaches internal logic: $gate"
            }
        }
        puts "Direction LUT copy inputs moved to copies: $moved"
    }

    proc run {} {
        variable ports
        variable suffix
        set pads [get_ports -quiet $ports]
        if {[llength $pads] != [llength $ports]} {
            error "Expected all Apple control pads."
        }
        if {[llength [get_cells -quiet -hierarchical -filter \
                "NAME =~ *$suffix"]] != 0} {
            error "Direction-source twins already exist."
        }

        # Work back one or more levels per round. Never move a shared
        # load. If a branch stays shared, leave that branch in place.
        set gates {}
        for {set level 0} {$level < 5} {incr level} {
            set copies [split_sources $pads O _dirlut [llength $gates]]
            if {![llength $copies]} {break}
            lappend gates {*}$copies
        }
        puts "Direction LUT copies made: [llength $gates]"
        join_copies $gates
        set made [split_sources $pads Q $suffix]
        if {[llength $made] == 0} {
            error "No direction-source twin was made."
        }
        puts "Direction-source twins made: [llength $made]"

        # An upstream copy can now feed an earlier LUT copy. Trace each
        # input back to its original driver after all edits have finished.
        set twins [concat $made $gates]
        foreach twin $twins {
            set original [get_cells [regsub {_(dirlut|dirtwin)$} $twin {}]]
            foreach pin [get_pins -of_objects $original -filter {DIRECTION == IN}] {
                set copy_pin [get_pins $twin/[get_property REF_PIN_NAME $pin]]
                set drivers {}
                foreach input [list $pin $copy_pin] {
                    set net [get_nets -of_objects $input]
                    set driver [get_pins -quiet -leaf -of_objects $net -filter {DIRECTION == OUT}]
                    lappend drivers [list [get_property TYPE $net] [regsub {_(dirlut|dirtwin)/} $driver /]]
                }
                if {[lindex $drivers 0] ne [lindex $drivers 1]} {
                    error "Direction source mismatch at $copy_pin: $drivers"
                }
            }
        }

        # Keep the twins in the area of the direction gates. A twin has no
        # load outside the direction logic, but its D net pulls it to its
        # original. In runs that failed, the twins were at rows 39 to 43,
        # 10 to 20 rows from the gates; in runs that passed, at row 34 or
        # below. The area is not exclusive, so other logic can use it.
        set area [create_pblock pblock_dir_twins]
        resize_pblock $area -add {SLICE_X98Y20:SLICE_X113Y36}
        # With a soft boundary the machine-ID copy went to X69Y41 and
        # its path to DIR_D missed setup. Bind only these pad copies.
        set_property IS_SOFT false $area
        add_cells_to_pblock $area $twins
        puts "Direction-source twins in pblock_dir_twins: [llength $twins]"

        # A soft region once let slot 5 follow its AXI inputs to X83Y41.
        # The hard boundary now keeps the copy local. Let the placer
        # choose its slice along with the other address direction sources.
        set slot5 [get_cells -quiet {apple_top_i/card_slot_enable_mask_q_reg[5]_dirtwin}]
        if {[llength $slot5] != 1 || [lsearch -exact $twins $slot5] < 0} {
            error "Expected one slot 5 enable twin for DIR_A."
        }
        puts "Slot 5 direction twin: $slot5 in $area"
    }
}
appletini_dir_twins::run
