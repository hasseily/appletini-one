#!/usr/bin/env python3
"""Check timing-hook rejection and exact restoration with a small Tcl model."""

import os
from pathlib import Path
import tempfile
import tkinter


ROOT = Path(__file__).resolve().parents[1]
APPLY = ROOT / "scripts/apply_fabric_timing_margin.tcl"
CLEAR = ROOT / "scripts/clear_fabric_timing_margin.tcl"
FINISH = ROOT / "scripts/finish_video_timing.tcl"
CONFIG = ROOT / "scripts/fabric_timing_margin.tcl"
PLACE = ROOT / "scripts/set_placement_timing_margin.tcl"
ROUTE = ROOT / "scripts/set_routing_timing_margin.tcl"
REFINE = ROOT / "scripts/refine_fabric_timing.tcl"
RESET = ROOT / "scripts/refine_board_reset.tcl"
MODEL = r"""
set model_margin 0.2
set uncertainty 0.0
set shadow_uncertainty 0.0
set pixel_uncertainty 0.0
set accelerator_uncertainty 0.0
set dir_limit 10.0
set phi_limit 8.0
set missing_port ""
set missing_path 0
set missing_clock ""
set duplicate_clock ""
set missing_clock_path ""
set duplicate_clock_path ""
set ignore_clock_apply ""
set ignore_clock_restore ""
set ignore_apply 0
set ignore_restore 0
set writes {}
set clock_writes {}
set repairs {}
set fail_repair 0
# Margin a repair must see; empty means the configured margin.
set repair_margin ""
set preroute_repairs {}
set nominal_repairs {}
set reroutes {}
set slack 0.1
set slack_after {}
# The saved design: its slack, how often the hook wrote and reopened it.
set saved_slack ""
set saves 0
set restores 0
set design_open 1
set shared_cpu 0
proc get_cells {args} {return [expr {$::shared_cpu ? "cpu_state" : ""}]}
proc get_pins {args} {return cpu_clock_pin}
proc get_clocks {args} {
    if {$::shared_cpu && [lindex $args end] eq "clk_out3_zynq_ps_bd_clk_wiz_1_0"} {return {}}
    if {[lindex $args end] eq "cpu_clock_pin"} {return fabric_clock}
    switch [lindex $args end] {
        clk_out1_zynq_ps_bd_clk_wiz_1_0 {set result fabric_clock}
        clk_out1_zynq_ps_bd_clk_wiz_0_0 {set result pixel_clock}
        clk_out3_zynq_ps_bd_clk_wiz_1_0 {set result accelerator_clock}
        shadow_legacy {set result shadow_clock}
        dvi_clk_out {set result dvi_clock}
        default {error "Unexpected clock selector: $args"}
    }
    if {$result eq $::missing_clock} {return {}}
    if {$result eq $::duplicate_clock} {return [list $result $result]}
    return $result
}
proc get_ports {args} {
    set result {}
    foreach port [lindex $args end] {
        if {$port ne $::missing_port} {lappend result $port}
    }
    return $result
}
proc get_timing_paths {args} {
    if {[lsearch -exact $args -from] < 0} {return worst_path}
    set from [lindex $args [expr {[lsearch -exact $args -from] + 1}]]
    set to [lindex $args [expr {[lsearch -exact $args -to] + 1}]]
    if {$from eq "fabric_clock" && $to eq "shadow_clock"} {return shadow_path}
    if {$from eq $to} {
        if {$from eq $::missing_clock_path} {return {}}
        if {$from eq $::duplicate_clock_path} {return [list $from $from]}
        return $from
    }
    if {$::missing_path} {return {}}
    if {$from eq "a2fpga_clk"} {return phi_path}
    return dir_path
}
proc get_property {name path} {
    if {$name eq "USER_UNCERTAINTY"} {
        if {$path eq "shadow_path"} {return $::shadow_uncertainty}
        if {$path eq "pixel_clock"} {return $::pixel_uncertainty}
        if {$path eq "fabric_clock"} {return $::uncertainty}
        if {$path eq "accelerator_clock"} {return $::accelerator_uncertainty}
        error "Unexpected clock path: $path"
    }
    if {$name eq "SLACK"} {
        if {[info exists ::setup($path)]} {return $::setup($path)}
        if {$path ne "worst_path"} {error "Unexpected slack path: $path"}
        return $::slack
    }
    if {$name ne "REQUIREMENT"} {error "Unexpected property $name"}
    if {$path eq "phi_path"} {return $::phi_limit}
    return $::dir_limit
}
proc set_clock_uncertainty {args} {
    if {[lrange $args 0 4] eq "-setup -from fabric_clock -to shadow_clock"} {
        if {$::ignore_clock_restore ne "shadow_clock" || [lindex $args end] != 0.0} {
            set ::shadow_uncertainty [lindex $args end]
        }
        return
    }
    lappend ::clock_writes $args
    set value [lindex $args 1]
    foreach clock [lindex $args end] {
        if {($value == $::model_margin && $clock eq $::ignore_clock_apply) ||
            ($value == 0.0 && $clock eq $::ignore_clock_restore)} {continue}
        switch $clock {
            fabric_clock {set ::uncertainty $value}
            pixel_clock {set ::pixel_uncertainty $value}
            accelerator_clock {set ::accelerator_uncertainty $value}
            default {error "Unexpected uncertainty target: $clock"}
        }
    }
}
proc set_max_delay {args} {
    lappend ::writes $args
    # Each Apple output limit counts the data path only: the pad limits
    # from the fabric clock, the PHI0 release limit from the PHI0 port.
    if {[llength $args] != 6 || [lindex $args 0] ne "-datapath_only" ||
        [lindex $args 2] ne "-from" || [lindex $args 4] ne "-to"} {
        error "Apple output limit form changed: $args"
    }
    set limit [lindex $args 1]
    if {($::ignore_apply && ($limit == 10.0 - $::model_margin || $limit == 8.0 - $::model_margin)) ||
        ($::ignore_restore && $limit in {10.000 8.000})} {return}
    if {[lindex $args 3] eq "a2fpga_clk"} {
        if {[lindex $args end] ne "a2fpga_dir_d"} {
            error "PHI0 constraint selector changed"
        }
        set ::phi_limit $limit
    } else {
        if {[lindex $args 3] ne "fabric_clock" ||
            [lindex $args end] ne "a2fpga_dir_a a2fpga_dir_d a2fpga_oe_n a2fpga_oe_n_aux a2ctrl_irq_n a2ctrl_dma_n a2ctrl_inh_n a2fpga_rdy_n a2ctrl_rdy_n"} {
            error "Apple control pad selector changed"
        }
        set ::dir_limit $limit
    }
}
proc write_checkpoint {args} {
    if {[llength $args] != 2 || [lindex $args 0] ne "-force" ||
        [file tail [lindex $args 1]] ne "finish_video_timing_best.dcp"} {
        error "Unexpected checkpoint options: $args"
    }
    if {$::uncertainty != 0.0 || $::pixel_uncertainty != 0.0 || $::accelerator_uncertainty != 0.0 ||
        $::dir_limit != 10.0 || $::phi_limit != 8.0} {
        error "Saved a design with a temporary margin"
    }
    set ::saved_slack $::slack
    incr ::saves
    close [open [lindex $args 1] w]
}
proc close_design {args} {
    if {!$::design_open} {error "No design to close"}
    set ::design_open 0
}
proc open_checkpoint {args} {
    if {$::design_open} {error "Reopened the saved design before closing the current one"}
    if {$::saved_slack eq "" || ![file exists [lindex $args 0]]} {error "No saved design: $args"}
    set ::slack $::saved_slack
    set ::design_open 1
    incr ::restores
}
proc route_design {args} {
    if {$::uncertainty != 0.0 || $::pixel_uncertainty != 0.0 || $::accelerator_uncertainty != 0.0} {
        error "Reroute ran with a temporary margin"
    }
    lappend ::reroutes $args
    if {[llength $::slack_after]} {set ::slack_after [lassign $::slack_after ::slack]}
}
proc phys_opt_design {args} {
    set margin [expr {$::repair_margin eq "" ? $::model_margin : $::repair_margin}]
    if {$::uncertainty == 0.0 && $::pixel_uncertainty == 0.0 && $::accelerator_uncertainty == 0.0 &&
        $::dir_limit == 10.0 && $::phi_limit == 8.0} {
        if {$args ni {{-directive AggressiveExplore} {-directive AlternateFlowWithRetiming}}} {
            error "Unexpected nominal repair options: $args"
        }
        lappend ::nominal_repairs $args
        if {[llength $::slack_after]} {set ::slack_after [lassign $::slack_after ::slack]} else {set ::slack 0.1}
        return
    }
    if {$args ne {-directive AggressiveExplore}} {
        error "Unexpected routed repair options: $args"
    }
    if {$::uncertainty == $margin + 0.18 && $::pixel_uncertainty == 0.0 && $::accelerator_uncertainty == 0.0} {
        # Second pre-route pass: placement margin only on the fabric.
        lappend ::preroute_repairs $args
        return
    }
    if {$::uncertainty != $margin || $::pixel_uncertainty != $margin ||
        (!$::shared_cpu && $::accelerator_uncertainty != $margin) ||
        $::dir_limit != 10.0 - $margin || $::phi_limit != 8.0 - $margin} {
        error "Routed repair ran without all three margins and tightened board limits"
    }
    lappend ::repairs $args
    if {$::fail_repair} {error "Modeled repair failure"}
}
"""


def model(margin: str | None = None) -> tkinter.Tcl:
    interp = tkinter.Tcl()
    interp.eval(MODEL)
    interp.eval("unset -nocomplain ::env(APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS)")
    interp.eval("unset -nocomplain ::env(APPLETINI_FIRST_ROUTE_ONLY)")
    if margin is not None:
        interp.setvar("env(APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS)", margin)
        interp.setvar("model_margin", float(margin))
    return interp


def source(interp: tkinter.Tcl, script: Path) -> None:
    interp.call("source", str(script))


def expect_failure(interp: tkinter.Tcl, script: Path, expected: str) -> None:
    try:
        source(interp, script)
    except tkinter.TclError as exc:
        if expected not in str(exc):
            raise AssertionError(f"Unexpected rejection: {exc}") from exc
    else:
        raise AssertionError(f"{script.name} accepted {expected}")


def require_nominal(interp: tkinter.Tcl) -> None:
    assert float(interp.eval("set shadow_uncertainty")) == 0.0
    assert float(interp.eval("set uncertainty")) == 0.0
    assert float(interp.eval("set pixel_uncertainty")) == 0.0
    assert float(interp.eval("set accelerator_uncertainty")) == 0.0
    assert float(interp.eval("set dir_limit")) == 10.0
    assert float(interp.eval("set phi_limit")) == 8.0


def check_refinement() -> None:
    # Stop before editing the checkpoint. Neither script may inherit
    # uncertainty from a clock outside its optimization target.
    for script in (REFINE, RESET):
        for change, expected in [
            ("set accelerator_uncertainty 0.120", "uncertainty" if script == REFINE else "Nonzero"),
            ("set missing_clock_path accelerator_clock", "No setup path" if script == REFINE else "Missing setup path"),
        ]:
            interp = model()
            interp.eval("proc open_checkpoint path {}; proc set_param args {}")
            interp.eval(change)
            with tempfile.TemporaryDirectory() as dest:
                args = (str(script), str(Path(dest) / "output"))
                if script == RESET:
                    args += ("5",)
                interp.setvar("argv", args)
                interp.setvar("argc", len(args))
                expect_failure(interp, script, expected)
            assert int(interp.eval("llength $clock_writes")) == 0

    # Run the actual script up to its first report. Vivado tests cover export.
    for target, change, expected in [
        ("", "", "Reached reports"),
        ("", "set after_accelerator 0.120", "Expected nominal user uncertainty"),
        ("accelerator", "", "Reached reports"),
        ("accelerator", "set fail_repair 1", "Modeled repair failure"),
        ("accelerator", "set ignore_clock_apply accelerator_clock", "did not apply"),
        ("accelerator", "set gain 0.051", "needs a gain"),
        ("accelerator", "set fabric_slack 0.140", "needs a gain"),
        ("accelerator", "set new_slack 0.050", "needs a gain"),
    ]:
        interp = model()
        interp.eval(r"""
            proc puts args {}
            proc open_checkpoint path {}
            proc report_timing_summary args {error "Reached reports"}
            set model_margin 0.150
            set slack 0.051
            set new_slack 0.069
            set gain 0.154
            set fabric_slack 0.145
            set after_accelerator 0.000
            array set setup {accelerator_clock 0.051 fabric_clock 0.145 pixel_clock 0.210 dir_path 0.180}
            proc phys_opt_design args {
                if {[lindex $args end-1] ne "-path_groups"} {error "Missing path group"}
                set ::optimized [lindex $args end]
                if {$::fail_repair} {error "Modeled repair failure"}
                set ::setup(accelerator_clock) $::gain
                set ::setup(fabric_clock) $::fabric_slack
                if {$::optimized eq "clk_out1_zynq_ps_bd_clk_wiz_1_0"} {
                    set ::accelerator_uncertainty $::after_accelerator
                }
                set ::slack $::new_slack
            }
        """)
        interp.eval(change)
        with tempfile.TemporaryDirectory() as dest:
            args = (str(REFINE), dest, "0.150", "0.050") + ((target,) if target else ())
            interp.setvar("argv", args)
            interp.setvar("argc", len(args))
            expect_failure(interp, REFINE, expected)
        if expected == "Expected nominal user uncertainty":
            assert float(interp.eval("set accelerator_uncertainty")) == 0.120
            assert float(interp.eval("set uncertainty")) == 0.0
        else:
            require_nominal(interp)
        clock = (target or "fabric") + "_clock"
        assert interp.eval("lindex $clock_writes 0 end") == clock
        assert interp.eval("lindex $clock_writes 1 end") == clock
        assert int(interp.eval("llength $clock_writes")) == 2
        if expected == "did not apply":
            assert not int(interp.eval("info exists optimized"))
        else:
            assert interp.eval("get_clocks $optimized") == clock


def main() -> int:
    check_refinement()
    for margin in (None, "0.200", "0.400", "1.000"):
        interp = model(margin)
        source(interp, CONFIG)
        assert float(interp.call("appletini_timing_margin::value")) == (0.2 if margin is None else float(margin))
    for value in ("", "NaN", "Inf", "-Inf", "0.199", "1.001", "0.4001", "0.4 ns", "0.4; exit"):
        interp = model()
        interp.setvar("env(APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS)", value)
        expect_failure(interp, APPLY, "APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS")
        assert int(interp.eval("llength $writes")) == 0
        assert int(interp.eval("llength $clock_writes")) == 0

    # Plain apply/clear remains valid for fabric-only experiments and the
    # checkpoint round trip. The normal finish hook performs exactly one repair.
    for final_hook in (CLEAR, FINISH):
        interp = model()
        source(interp, APPLY)
        assert float(interp.eval("set uncertainty")) == 0.2
        assert float(interp.eval("set pixel_uncertainty")) == 0.0
        assert float(interp.eval("set dir_limit")) == 9.8
        assert float(interp.eval("set phi_limit")) == 7.8
        assert interp.eval("lindex $clock_writes 0") == "-setup 0.200 fabric_clock"
        source(interp, final_hook)
        require_nominal(interp)
        assert int(interp.eval("llength $writes")) == 4
        expected_repairs = int(final_hook == FINISH)
        assert int(interp.eval("llength $repairs")) == expected_repairs
        expect_failure(interp, FINISH, "Expected 0.200 ns fabric_clock")
        assert int(interp.eval("llength $repairs")) == expected_repairs

    for variable, value, message in [
        ("missing_port", "a2fpga_dir_a", "Expected all Apple control pads"),
        ("missing_port", "a2ctrl_dma_n", "Expected all Apple control pads"),
        ("missing_port", "a2fpga_rdy_n", "Expected all Apple control pads"),
        ("missing_port", "a2ctrl_rdy_n", "Expected all Apple control pads"),
        ("missing_path", "1", "No timing path"),
        ("dir_limit", "11.0", "Expected 10.000 ns"),
        ("phi_limit", "9.0", "Expected 8.000 ns"),
        ("uncertainty", "0.1", "Refusing to replace fabric_clock user uncertainty"),
        ("pixel_uncertainty", "0.1", "Refusing to replace pixel_clock user uncertainty"),
        ("accelerator_uncertainty", "0.200", "Refusing to replace accelerator_clock user uncertainty"),
        ("missing_clock", "accelerator_clock", "Expected exactly one accelerator clock"),
        ("missing_clock_path", "accelerator_clock", "No setup path for accelerator_clock"),
        ("missing_clock", "fabric_clock", "Expected exactly one fabric clock"),
        ("missing_clock", "pixel_clock", "Expected exactly one fabric clock"),
        ("duplicate_clock", "fabric_clock", "Expected exactly one fabric clock"),
        ("duplicate_clock", "pixel_clock", "Expected exactly one fabric clock"),
        ("missing_clock_path", "fabric_clock", "No setup path for fabric_clock"),
        ("missing_clock_path", "pixel_clock", "No setup path for pixel_clock"),
        ("duplicate_clock_path", "fabric_clock", "No setup path for fabric_clock"),
        ("duplicate_clock_path", "pixel_clock", "No setup path for pixel_clock"),
    ]:
        interp = model()
        interp.setvar(variable, value)
        expect_failure(interp, APPLY, message)
        assert int(interp.eval("llength $writes")) == 0
        assert int(interp.eval("llength $clock_writes")) == 0

    for clock, hook in (("fabric_clock", APPLY), ("pixel_clock", FINISH),
                        ("accelerator_clock", FINISH)):
        interp = model()
        if hook == FINISH:
            source(interp, APPLY)
        interp.setvar("ignore_clock_apply", clock)
        expect_failure(interp, hook, f"{clock} implementation margin did not apply")
        assert int(interp.eval("llength $repairs")) == 0

        interp = model()
        source(interp, APPLY)
        interp.setvar("ignore_clock_restore", clock)
        expect_failure(interp, FINISH, f"{clock} implementation margin did not clear")
        assert int(interp.eval("llength $repairs")) == 1

        missing = ("Expected exactly one accelerator clock" if clock == "accelerator_clock"
                   else "Expected exactly one fabric clock")
        for final_hook in (CLEAR, FINISH):
            for variable, message in (("missing_clock_path", f"No setup path for {clock}"),
                                      ("duplicate_clock_path", f"No setup path for {clock}"),
                                      ("missing_clock", missing),
                                      ("duplicate_clock", missing)):
                interp = model()
                source(interp, APPLY)
                interp.setvar(variable, clock)
                expect_failure(interp, final_hook, message)
                assert int(interp.eval("llength $writes")) == 2
                assert int(interp.eval("llength $repairs")) == 0

        interp = model()
        source(interp, APPLY)
        field = "uncertainty" if clock == "fabric_clock" else clock.replace("clock", "uncertainty")
        interp.setvar(field, "0.1")
        expected = ("Expected 0.200 ns fabric_clock implementation margin" if clock == "fabric_clock"
                    else f"{clock} implementation margin did not clear")
        expect_failure(interp, CLEAR, expected)
        assert int(interp.eval("llength $writes")) == 2

    # No hook may take ownership of an inherited margin, even when it
    # equals the current stage margin.
    for domain in ("pixel", "accelerator"):
        for hook in (PLACE, CLEAR, FINISH):
            for value in ("0.1", "0.2"):
                interp = model()
                source(interp, APPLY)
                interp.setvar(f"{domain}_uncertainty", value)
                expect_failure(interp, hook, f"{domain}_clock")
                assert interp.eval(f"set {domain}_uncertainty") == value
                assert int(interp.eval("llength $clock_writes")) == 1
                assert int(interp.eval("llength $repairs")) == 0
    interp = model()
    source(interp, APPLY)
    interp.setvar("fail_repair", "1")
    expect_failure(interp, FINISH, "Modeled repair failure")
    assert float(interp.eval("set uncertainty")) == 0.2
    assert float(interp.eval("set pixel_uncertainty")) == 0.2
    assert int(interp.eval("llength $writes")) == 2

    interp = model()
    interp.setvar("ignore_apply", "1")
    expect_failure(interp, APPLY, "Expected 9.800 ns")

    interp = model()
    source(interp, APPLY)
    interp.setvar("ignore_restore", "1")
    expect_failure(interp, CLEAR, "Expected 10.000 ns")

    expect_failure(model(), CLEAR, "Expected 9.800 ns")
    for margin in ("0.200", "0.400"):
        for final_hook in (CLEAR, FINISH):
            interp = model(margin)
            source(interp, APPLY)
            assert float(interp.eval("set uncertainty")) == float(margin)
            assert float(interp.eval("set pixel_uncertainty")) == 0.0
            assert float(interp.eval("set dir_limit")) == 10.0 - float(margin)
            assert float(interp.eval("set phi_limit")) == 8.0 - float(margin)
            source(interp, final_hook)
            require_nominal(interp)
            assert int(interp.eval("llength $repairs")) == int(final_hook == FINISH)
        for clock in ("fabric_clock", "pixel_clock"):
            interp = model(margin)
            if clock == "pixel_clock":
                source(interp, APPLY)
            interp.setvar("ignore_clock_apply", clock)
            expect_failure(interp, APPLY if clock == "fabric_clock" else FINISH,
                           f"{clock} implementation margin did not apply")
            assert int(interp.eval("llength $repairs")) == 0
            interp = model(margin)
            source(interp, APPLY)
            interp.setvar("ignore_clock_restore", clock)
            expect_failure(interp, FINISH, f"{clock} implementation margin did not clear")
        interp = model(margin)
        source(interp, APPLY)
        interp.setvar("env(APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS)", "0.400" if margin == "0.200" else "0.200")
        expect_failure(interp, FINISH, "before routed timing repair")
        assert int(interp.eval("llength $repairs")) == 0
    # The normal flow: logic optimization, placement and routing margins in
    # turn, a second pre-route pass, the routed repair, then nominal limits.
    for margin in (None, "0.400"):
        base = 0.2 if margin is None else float(margin)
        interp = model(margin)
        expect_failure(interp, PLACE, "before the place margin")
        expect_failure(interp, ROUTE, "Expected the placement margin")
        source(interp, APPLY)
        expect_failure(interp, ROUTE, "Expected the placement margin")
        source(interp, PLACE)
        assert abs(float(interp.eval("set shadow_uncertainty")) - (base + 1.6)) < 1e-9
        assert abs(float(interp.eval("set uncertainty")) - (base + 0.1)) < 1e-9
        assert abs(float(interp.eval("set dir_limit")) - (9.9 - base)) < 1e-9
        assert abs(float(interp.eval("set phi_limit")) - (7.9 - base)) < 1e-9
        assert float(interp.eval("set pixel_uncertainty")) == 0.0
        expect_failure(interp, PLACE, "before the place margin")
        interp.setvar("repair_margin", f"{base - 0.08:.3f}")
        source(interp, ROUTE)
        assert int(interp.eval("llength $preroute_repairs")) == 1
        assert abs(float(interp.eval("set shadow_uncertainty")) - (base - 0.08)) < 1e-9
        assert abs(float(interp.eval("set uncertainty")) - (base - 0.08)) < 1e-9
        assert abs(float(interp.eval("set dir_limit")) - (10.08 - base)) < 1e-9
        assert abs(float(interp.eval("set phi_limit")) - (8.08 - base)) < 1e-9
        expect_failure(interp, ROUTE, "Expected the placement margin")
        source(interp, FINISH)
        require_nominal(interp)
        assert int(interp.eval("llength $repairs")) == 1
        assert int(interp.eval("llength $nominal_repairs")) == 0
        assert int(interp.eval("llength $reroutes")) == 0

    interp = model()
    source(interp, APPLY)
    interp.setvar("shadow_uncertainty", "0.050")
    expect_failure(interp, PLACE, "Expected shadow opt margin")
    interp.setvar("shadow_uncertainty", "0.000")
    source(interp, PLACE)
    interp.setvar("ignore_clock_restore", "shadow_clock")
    expect_failure(interp, CLEAR, "Expected shadow nominal margin")

    # A shared CPU has exactly one setup margin, with no clock mux.
    interp = model()
    interp.setvar("shared_cpu", 1)
    source(interp, APPLY)
    source(interp, PLACE)
    interp.setvar("repair_margin", "0.120")
    source(interp, ROUTE)
    assert float(interp.eval("set shadow_uncertainty")) == 0.0
    assert float(interp.eval("set uncertainty")) == 0.120
    source(interp, FINISH)
    require_nominal(interp)
    assert int(interp.eval("llength $repairs")) == 1

    # First-route trials must preserve a miss for analysis.
    interp = model()
    interp.setvar("env(APPLETINI_FIRST_ROUTE_ONLY)", "1")
    source(interp, APPLY)
    interp.setvar("slack", "-0.100")
    source(interp, FINISH)
    require_nominal(interp)
    assert float(interp.eval("set slack")) == -0.100
    assert int(interp.eval("llength $repairs")) == 1
    assert int(interp.eval("llength $nominal_repairs")) == 0
    assert int(interp.eval("llength $reroutes")) == 0

    # Low nominal slack: up to three physical optimizations with a reroute
    # between them. The hook ends with the best slack it saw and removes
    # its saved design. Columns: start, slack after each step (optimize,
    # cleanup, reroute, optimize, cleanup, reroute, optimize), passes,
    # reroute commands, saves, restores, final slack.
    directives = ["-directive AggressiveExplore", "-directive AlternateFlowWithRetiming",
                  "-directive AggressiveExplore"]
    home = os.getcwd()
    with tempfile.TemporaryDirectory() as work:
        try:
            for start, after, repairs, reroutes, saves, restores, final in (
                    ("-0.100", "-0.050 -0.050 -0.060 0.020", 2, 2, 3, 0, 0.020),
                    ("-0.100", "-0.050 -0.050 -0.200 -0.040 -0.040 -0.300 -0.030", 3, 4, 4, 0, -0.030),
                    ("-0.100", "0.006", 1, 0, 2, 0, 0.006),
                    ("0.005", "", 1, 0, 2, 0, 0.1),
                    # The dev72 log of December 26, 2026: each reroute loses
                    # slack and the best design comes from the second pass.
                    ("-0.277", "-0.277 -0.277 -0.441 -0.231 -0.231 -0.387 -0.233", 3, 4, 2, 1, -0.231),
                    # A small pass at nominal limits is never traded for a miss.
                    ("0.003", "0.003 0.003 -0.150 -0.020 -0.020 -0.200 -0.050", 3, 4, 1, 1, 0.003),
                    # A reroute that passes ends the repair.
                    ("-0.010", "-0.010 -0.010 0.008", 1, 2, 2, 0, 0.008)):
                interp = model()
                interp.call("cd", work)
                source(interp, APPLY)
                interp.setvar("slack", start)
                interp.setvar("slack_after", after)
                source(interp, FINISH)
                require_nominal(interp)
                assert list(interp.splitlist(interp.eval("set nominal_repairs"))) == directives[:repairs]
                assert list(interp.splitlist(interp.eval("set reroutes"))) == ["-tns_cleanup", ""] * (reroutes // 2)
                assert int(interp.eval("set saves")) == saves, (start, after)
                assert int(interp.eval("set restores")) == restores, (start, after)
                assert int(interp.eval("set design_open")) == 1
                assert float(interp.eval("set slack")) == final, (start, after)
                assert not list(Path(work).iterdir()), "The hook left its saved design behind"
        finally:
            # Tcl cd moved the process; leave the folder before its removal.
            os.chdir(home)

    print("PASS: default/selected margins, finite configuration, fabric-first timing, one routed repair, exact nominal restoration, best-result fallback and failure gates")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
