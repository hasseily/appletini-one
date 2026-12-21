#!/usr/bin/env python3
"""Check and simulate the HDL-only ONE//e integration checkpoint."""

from __future__ import annotations

import re
import shutil
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
OUT_DIR = ROOT / "build" / "onee_integration_sim"
APPLE_TOP = ROOT / "hdl" / "apple" / "apple_top.sv"
WRAPPER = ROOT / "hdl" / "apple" / "apple_bus_wrapper.sv"
TOP = ROOT / "hdl" / "appletini_yarz_top.sv"
BOARD_PADS = ROOT / "hdl" / "apple" / "apple_bus_board.sv"
XDC = ROOT / "hdl" / "constraints" / "appletini_yarz.xdc"
BENCH = ROOT / "hdl" / "sim" / "tb_apple_bus_isolation.sv"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def vivado_tool(name: str) -> str:
    tool = shutil.which(f"{name}.bat") or shutil.which(name)
    if tool:
        return tool
    raise FileNotFoundError(f"unable to locate Vivado tool {name}")


def run(command: list[str], log_name: str) -> str:
    completed = subprocess.run(
        command,
        cwd=OUT_DIR,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    (OUT_DIR / log_name).write_text(completed.stdout, encoding="utf-8")
    if completed.returncode != 0:
        print(completed.stdout)
        raise RuntimeError(
            f"{Path(command[0]).name} failed with {completed.returncode}"
        )
    return completed.stdout


def static_checks() -> None:
    apple_top = APPLE_TOP.read_text(encoding="utf-8")
    wrapper = WRAPPER.read_text(encoding="utf-8")
    board_pads = BOARD_PADS.read_text(encoding="utf-8")
    top = TOP.read_text(encoding="utf-8")
    xdc = XDC.read_text(encoding="utf-8")

    require(
        re.search(r"CARD_CTRL_REG_ONEE\s*=\s*8'h5B", apple_top) is not None,
        "CARD_CTRL 0x5B must be the ONE//e request/status register",
    )
    require(
        "onee_request_next = rstn[3] && !onee_activity_lockout &&" in apple_top and
        "onee_request_q <= onee_request_next;" in apple_top,
        "reset and activity lockout must override even a simultaneous request write",
    )
    require(
        "onee_request_write = as_client.awvalid &&" in apple_top and
        "as_common.awaddr == CARD_CTRL_REG_ONEE && as_common.wstrb[0]" in apple_top and
        "(onee_request_write ? as_common.wdata[0] : onee_request_q)" in apple_top,
        "CARD_CTRL 0x5B write bit 0 must set the manual request",
    )
    require(
        "onee_pad_next = onee_request_next || onee_isolation_state_next;" in apple_top and
        ".isolation_state_next   (onee_isolation_state_next)" in apple_top and
        "policy_inhibit = boot_menu_machine_id_fault || boot_menu_iigs_policy_fault ||\n"
        "        !rstn[1] || !rstn[2];" in apple_top and
        "pad_inhibit = policy_inhibit || board_pad_isolate;" in apple_top and
        ".pad_addr_board_isolate(board_pad_isolate)" in apple_top and
        ".I5(LOCAL_PAD_ISOLATION && pad_addr_board_isolate)" in wrapper and
        ".LOCAL_PAD_ISOLATION(1'b1)" in apple_top,
        "pad copies must take next state on the same edge and keep immediate inhibits",
    )
    copies = re.search(
        r"always_ff @\(posedge clk\) begin\s+onee_request_q <= onee_request_next;(.*?)\bend\b",
        apple_top, re.S,
    )
    for dest in ("addr", "data", "dma", "rdy", "bus", "vtw"):
        require(
            f'(* DONT_TOUCH = "TRUE" *) logic onee_{dest}_q = 1\'b0;' in apple_top and
            copies and f"onee_{dest}_q <= onee_pad_next;" in copies.group(1),
            f"missing same-edge isolation register for {dest}",
        )
    for pad in ("addr", "data", "dma", "rdy"):
        inhibit = "policy_inhibit" if pad == "addr" else "pad_inhibit"
        require(
            re.search(rf"{pad}_isolate\s*= onee_{pad}_q\s*\|\| {inhibit};", apple_top) and
            (pad == "rdy" or (f".pad_{pad}_isolate({pad}_isolate)" in apple_top and
                               f"LOCAL_PAD_ISOLATION ? pad_{pad}_isolate" in wrapper)),
            f"missing same-edge isolation copy for {pad}",
        )
    require(
        "CARD_CTRL_REG_ONEE: as_client_rdata_q <= {" in apple_top and
        "8'hE1, 8'h00, 1'b1, 1'b0, ONEE_POWER_SENSE_PRESENT" in apple_top and
        "localparam logic ONEE_POWER_SENSE_PRESENT = 1'b0;" in apple_top,
        "0x5B status must expose build presence and absent power sensing",
    )

    require(
        "onee_mode_safety_guard onee_mode_safety_guard_i" in apple_top,
        "apple_top must instantiate the safety guard",
    )
    for port, signal in (
        ("apple_phi0_raw", "apple_phi0_pin"),
        ("apple_7m_raw", "apple_7m_pin"),
        ("apple_q3_raw", "apple_q3_pin"),
        ("apple_m2sel_raw", "apple_m2sel_pin"),
        ("apple_m2b0_raw", "apple_m2b0_pin"),
        ("apple_devsel_n_raw", "apple_devsel_n_pin"),
        ("apple_reset_n_raw", "apple_res_pin"),
        ("apple_inh_n_raw", "apple_inh_pin"),
        ("apple_irq_n_raw", "board_is_b1 ? apple_dma_pin : apple_irq_pin"),
        ("apple_nmi_n_raw", "apple_nmi_pin"),
        ("apple_rdy_n_raw", "apple_rdy_pin"),
        ("apple_dma_n_raw", "board_is_b1 ? apple_irq_pin : apple_dma_pin"),
    ):
        require(
            re.search(rf"\.{port}\s*\({re.escape(signal)}\)", apple_top) is not None,
            f"guard input {port} must use raw {signal}",
        )
    require(
        ".apple_power_present_raw(1'b0)" in apple_top,
        "this board must explicitly tie absent slot-power sensing low",
    )
    require(
        "assign tini_aux_oe_pin = !physical_bus_isolate;" in apple_top and
        ".tini_aux_oe_pin(a3_aux_enable)" in top and
        ".aux_enable_pad(a2fpga_oe_n_aux)" in top and
        "board_is_b1 ? b1_dmao_enable : (a3_aux_enable && !park_q)" in board_pads,
        "ONE//e must disable the bidirectional auxiliary translator",
    )
    for port, signal in (
        ("apple_7m_pin", "a2fpga_7m"),
        ("apple_q3_pin", "a2fpga_q3"),
        ("apple_devsel_n_pin", "a2fpga_devsel_n"),
    ):
        require(
            f".{port}({signal})" in top,
            f"top must route {signal} into apple_top",
        )
    for signal, pull in (
        ("a2fpga_clk", "PULLDOWN"),
        ("a2fpga_7m", "PULLDOWN"),
        ("a2fpga_q3", "PULLDOWN"),
        ("a2fpga_m2b0", "PULLDOWN"),
        # /M2SEL is active-low on a IIgs, so the disconnected FPGA-side
        # default must be deasserted. The pull cannot cross U533.
        ("a2fpga_m2sel", "PULLUP"),
        ("a2fpga_devsel_n", "PULLUP"),
    ):
        require(
            re.search(
                rf"PULLTYPE\s+{pull}}}.*\n\s*\[get_ports\s+{signal}\]",
                xdc,
            ) is not None,
            f"open U533 output {signal} must have a safe {pull}",
        )

    require(
        ") apple_virtual_bus_i (" in apple_top and
        ".req_valid        (1'b0)" in apple_top and
        ".ab_write         (virtual_ab_write_arb)" in apple_top and
        "apple_virtual_bus_write_arbiter_i" in apple_top and
        "apple_bus_private_client_gate" not in apple_top,
        "virtual bus must use the short private card-write path with its "
        "CPU request tied off",
    )
    require(
        "assign ab_read  = onee_enable_effective ? virtual_ab_read" in apple_top and
        ": physical_ab_read;" in apple_top,
        "effective ONE//e mode must select the virtual bus record",
    )
    require(
        "assign ab_write = physical_bus_isolate ? '0 : ab_write_arb;" in apple_top,
        "physical wrapper requests must be zero while isolated",
    )
    require(
        ".ab_read(physical_ab_read)" in apple_top and
        ".physical_bus_isolate(physical_bus_output_isolate)" in apple_top and
        "physical_bus_output_isolate = onee_bus_q || pad_inhibit;" in apple_top and
        "physical_bus_fault_isolate = physical_bus_isolate ||" in apple_top,
        "physical wrapper must remain separate and receive the direct kill",
    )
    require(
        "assign apple_reset_n_out = board_id_valid && !board_park_request &&" in apple_top and
        "(physical_bus_fault_isolate ||" in apple_top,
        "physical RESET must release under ONE//e isolation after board identification",
    )
    require(
        "onee_enable_effective ||" in apple_top and
        "(!vtw_machine_ok_q && !onee_vtw_q)" in apple_top and
        "(!onee_vtw_q && vtw_machine_ok_q)" in apple_top and
        ".host_is_iiplus(vtw_host_is_iiplus_eff)" in apple_top,
        "vTW must run as a virtual //e without bypassing the host safety gate",
    )

    for contract in (
        "ab_write.wr_addr_rw_en &&\n"
        "                             (inh_allowed || (gs_master_allowed && board_b1)) &&\n"
        "                             !physical_bus_isolate;",
        "b1_drive_without_grant = b1_addr_rw_en_q && !(res_clean && b1_dma_owned);",
        ".permitted(rstn && !dma_isolate && res_clean &&",
        ".I3(addr_isolate), .I4(addr_grant)",
        "drive_live = bus_emit_state && physical_data_en_safe;",
        ".I0(drive_live)",
        ".I1(b1_drive_without_grant)",
        ".I5(data_isolate)",
        ".O(apple_data_enable)",
        "assign apple_irq_drive_low = rstn && !physical_bus_isolate",
        "assign apple_inh_drive_low = !physical_bus_isolate",
        "wire apple_dma_requested = !physical_bus_isolate",
    ):
        require(contract in wrapper, f"missing physical isolation gate: {contract}")


def main() -> int:
    static_checks()

    if OUT_DIR.exists():
        shutil.rmtree(OUT_DIR)
    OUT_DIR.mkdir(parents=True)
    run(
        [
            vivado_tool("xvlog"),
            "--sv",
            str(ROOT / "hdl" / "globals.sv"),
            str(ROOT / "hdl" / "cdc_bus_sampled.sv"),
            str(ROOT / "hdl" / "apple" / "apple_b1_dma_owner.sv"),
            str(WRAPPER),
            str(BENCH),
        ],
        "xvlog.log",
    )
    run(
        [
            vivado_tool("xelab"),
            "tb_apple_bus_isolation",
            "-s",
            "tb_apple_bus_isolation_snap",
            "--timescale",
            "1ns/1ps",
            "-L",
            "unisims_ver",
        ],
        "xelab.log",
    )
    output = run(
        [
            vivado_tool("xsim"),
            "tb_apple_bus_isolation_snap",
            "--runall",
        ],
        "xsim.log",
    )
    require(
        "APPLE BUS ISOLATION PASS" in output,
        "physical isolation simulation did not report PASS",
    )
    print("ONE//e HDL integration checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
