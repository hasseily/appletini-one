#!/usr/bin/env python3
"""Build and run the joined ONE//e synthetic-motherboard bus regression."""

from __future__ import annotations

import re
import shutil
import subprocess
from pathlib import Path

from p65c816_sources import SOURCES as P65C816_SOURCES, xsim_glbl


ROOT = Path(__file__).resolve().parents[1]
OUT_DIR = ROOT / "build" / "onee_joined_bus_sim"
TOP = ROOT / "hdl" / "apple" / "apple_top.sv"
CORE = ROOT / "hdl" / "apple" / "vtw_core_top.sv"
BOOT_CARD = ROOT / "hdl" / "apple" / "boot_menu_card.sv"
COLD_SCAN = ROOT / "hdl" / "apple" / "onee_cold_slot_scan.sv"
SOURCES_LIST = ROOT / "hdl" / "hdl_sources.txt"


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
    top = TOP.read_text(encoding="utf-8")
    normalized_top = " ".join(top.split())
    core = CORE.read_text(encoding="utf-8")
    boot_card = BOOT_CARD.read_text(encoding="utf-8")
    cold_scan = COLD_SCAN.read_text(encoding="utf-8")
    sources = SOURCES_LIST.read_text(encoding="utf-8")

    for source in (
        "apple/apple_c01x_status_decode.sv",
        "apple/onee_motherboard_io.sv",
        "apple/onee_cold_slot_scan.sv",
    ):
        require(
            sources.count(source) == 1,
            f"{source} must appear once in hdl_sources.txt",
        )

    require(
        "onee_motherboard_io onee_motherboard_io_i" in top and
        ".enabled                 (onee_enable_effective)" in top and
        ".softswitch_ab_read      (onee_softswitch_ab_read)" in top and
        "softswitch_data_phase_ab_read = onee_softswitch_ab_read;" in top and
        "softswitch_data_phase_ab_read.data = data_phase_ab_read.data;" in top and
        ".ab_read(softswitch_data_phase_ab_read)" in top,
        "ONE//e motherboard I/O must be effective-only and feed the manager",
    )
    require(
        ".video_vblank            (onee_video_vblank)" in top and
        "assign onee_video_vblank = (cycle_in_line == 7'd0) ?\n"
        "        ((line_in_frame >= 9'd193) || (line_in_frame == 9'd0)) :\n"
        "        (line_in_frame >= 9'd192);" in top and
        "wire       onee_speaker;" in top,
        "motherboard I/O must expose its speaker and use native VBL "
        "one cycle after the raw scanner, as the //e does",
    )
    require(
        "onee_input_bridge onee_input_bridge_i" in top and
        ".keyboard_event_valid   (onee_usb_keyboard_event_valid)" in top and
        ".keyboard_event_code    (onee_usb_keyboard_event_code)" in top and
        ".keyboard_any_down      (onee_usb_keyboard_any_down)" in top and
        ".keyboard_modifiers     (onee_usb_keyboard_modifiers)" in top and
        ".pushbuttons             (onee_usb_pushbuttons)" in top and
        ".paddle_values          (onee_usb_paddle_values)" in top,
        "motherboard inputs must come from the effective-only USB bridge",
    )

    require(
        "localparam int APPLE_BUS_CLIENT_COUNT = 13;" in top and
        top.count(".NUM_CLIENTS(APPLE_BUS_CLIENT_COUNT)") == 1 and
        # Policy gate, physical arbiter, and the IIgs controller reply path.
        top.count(".NUM_CLIENTS(PHYSICAL_BUS_CLIENT_COUNT)") == 3 and
        "gs_reply_arbiter_i" in top and
        ".FAST_DATA_CLIENT(2)" in top and
        ".FAST_ADDR_CLIENT(11)" in top and
        "apple_bus_client_policy_gate" in top and
        "apple_virtual_bus_write_arbiter_i" in top and
        ".ab_write         (virtual_ab_write_arb)" in top and
        ".inh_allowed(1'b1)" in top and
        ".client_writes({\n            onee_motherboard_ab_write,\n"
        "            vtw_ab_write," in top,
        "split virtual and physical arbiters must keep the motherboard at index 12",
    )
    physical_arbiter = re.search(r"\bapple_bus_write_arbiter_i\s*\((.*?)\);", top, re.S)
    virtual_arbiter = re.search(r"\bapple_virtual_bus_write_arbiter_i\s*\((.*?)\);", top, re.S)
    require(physical_arbiter is not None and virtual_arbiter is not None,
            "physical and virtual arbiters must remain separate instances")
    physical_ports = " ".join(physical_arbiter.group(1).split()) if physical_arbiter else ""
    virtual_ports = " ".join(virtual_arbiter.group(1).split()) if virtual_arbiter else ""
    require(
        ".inh_allowed(machine_inh_allowed)" in physical_ports and
        ".client_writes(policy_gated_client_writes)" in physical_ports and
        ".inh_allowed(1'b1)" in virtual_ports and
        ".ab_write(virtual_ab_write_arb)" in virtual_ports and
        "assign ab_write = physical_bus_isolate ? '0 : ab_write_arb;" in top,
        "virtual ownership must not grant physical ownership or bypass isolation",
    )
    require(
        "card_slot2_bus_enable, (card_slot5_enable && card_host_enable_mask[5]), "
        "card_slot1_bus_enable," in normalized_top,
        "physical Appli-Card client 7 must use slot-5 host permission without a ONE//e grant",
    )
    require(
        ".vtw_enabled(vtw_enable_eff || onee_enable_effective ||" in top,
        "ONE//e must explicitly block the AppliCard/AD8088 bus master",
    )

    require(
        "onee_cold_slot_scan onee_cold_slot_scan_i" in top and
        ".manual_enable_request(onee_request_q)" in top and
        ".boot_target_disk2(\n"
        "            configured_boot_target_disk2 && card_slot6_enable)" in top and
        ".session_boot_target_disk2(onee_boot_target_disk2)" in top and
        "if (manual_enable_request && !request_q)\n"
        "                session_boot_target_disk2 <= boot_target_disk2;" in cold_scan and
        ".configured_boot_target_disk2(configured_boot_target_disk2)" in top and
        "assign handoff_disk2 =\n"
        "        disk2_enabled && (handoff_mode_q == SLOT7_HANDOFF_DISK2);" in boot_card and
        "assign boot_target_disk2 = handoff_disk2;" in boot_card and
        "assign configured_boot_target_disk2 =\n"
        "        handoff_mode_q == SLOT7_HANDOFF_DISK2;" in boot_card and
        "else if (!ab_read.res && !warm_reset_active) begin" in cold_scan and
        "session_boot_target_disk2 <= boot_target_disk2;" in cold_scan and
        "slot7_hidden <= boot_target_disk2;" in cold_scan and
        ".ab_read(boot_menu_ab_read)" in top and
        "boot_menu_ab_read = gate_slot_ab(slot7_cycle_read, "
        "!onee_enable_effective, 8'hC0, iigs_bus_permissions);" in normalized_top and
        "apple_bootstrap_guard" not in top,
        "ONE//e must sample the same slot-enabled boot target as the host",
    )
    require(
        "wire onee_smartport_boot_owner =\n"
        "        onee_enable_effective && !onee_boot_target_disk2;" in top and
        "wire supersprite_bus_visible = supersprite_visible_q;" in top and
        "card_supersprite_enable && !onee_smartport_boot_owner &&\n"
        "        (onee_enable_effective || smartport_active) &&\n"
        "        onee_slot7_cards_visible && card_slot7_bus_enable;" in top and
        "(!card_supersprite_enable || onee_smartport_boot_owner) &&\n"
        "        (onee_enable_effective || smartport_active)" in top and
        "else if (ab_read.addr_en) begin\n"
        "            vtw_smartport_visible_q <= vtw_smartport_visible_desired;" in top and
        ".ab_read(gate_slot_ab(slot7_cycle_read," in top and
        "supersprite_bus_visible, 8'h80, iigs_bus_permissions))" in top,
        "SmartPort-selected ONE//e must own slot 7 over saved SuperSprite",
    )
    require(
        "wire disk2_bus_visible =\n"
        "        onee_enable_effective ||\n"
        "        (card_slot6_bus_enable && disk2_active_timing_q);" in top and
        "wire disk2_card_enabled =\n"
        "        card_slot6_bus_enable &&\n"
        "        (onee_enable_effective || disk2_active_timing_q);" in top and
        ".ab_read(gate_slot_ab(slot_data_phase_ab_read, disk2_card_enabled, 8'h40, iigs_bus_permissions))" in top and
        "assign vtw_disk2_active = vtw_core_run_eff && vtw_bus_owned &&" in top and
        "                              (onee_enable_effective ||\n"
        "                               disk2_active_timing_q) &&" in top,
        "ONE//e must gate Disk II input while keeping physical output policy stable",
    )
    require(
        "(onee_enable_effective || smartport_active)" in top and
        "onee_slot7_cards_visible" in top and
        "wire         vtw_sp_active = vtw_smartport_visible;" in top and
        "!onee_enable_effective && vtw_disk2_boot_scan_q" in top and
        ".sp_boot_suppress(vtw_sp_boot_suppress)" in top,
        "ONE//e SmartPort must use the selected slot visibility on both ports",
    )

    require(
        "input  logic                    virtual_motherboard" in core and
        "wire xl_c01x_rd = !virtual_motherboard" in core and
        "wire xl_btn_rd = !virtual_motherboard" in core,
        "standalone status/buttons must bypass vTW private read shortcuts",
    )
    require(
        "wire scanner_bus_read = cycle_rw_q" in core and
        "full_floating_read || virtual_motherboard" in core and
        "onee_bus_data_claimed_q <= data_drive_in;" in core and
        "!onee_bus_data_claimed_q" in core and
        "eng_resp_rdata[7], shadow_a_rdata[6:0]" in core and
        "virtual_motherboard_floating_status_read" in core and
        "((cycle_addr_q[7:4] == 4'h1)" not in core,
        "standalone reads must select claimed data or scanner fallback/low bits",
    )
    require(
        ".virtual_motherboard(onee_enable_effective)" in top,
        "apple_top must identify its virtual motherboard to vTW",
    )
    require(
        "onee_warm_reset_ctrl #(" in top and
        ") onee_warm_reset_ctrl_i (" in top and
        ".virtual_res_n          (onee_virtual_res_n)" in top and
        ".active                 (onee_warm_reset_active)" in top and
        ".warm_reset_active(onee_warm_reset_active)" in top and
        ".res_n_in         (onee_virtual_res_n)" in top,
        "the bridge reset primitive must reach only the virtual motherboard "
        "RESET path",
    )
    require(
        ".speed_mode(vtw_ctrl_q[3:2])" in top and
        ".pace_divider(vtw_ctrl_q[31:16])" in top and
        top.count("vtw_ctrl_q                      <= 32'h0000_0000;") == 1 and
        top.count("vtw_ctrl_q <= globals::apply_wstrb(") == 1 and
        top.count("vtw_ctrl_q <=") == 1,
        "VTW_CTRL speed must remain an AXI/global-reset register, outside "
        "the virtual Apple reset path",
    )
    require(
        "onee_menu_audio_mute <=\n"
        "                onee_enable_effective && vtw_ctrl_q[8];" in top,
        "ONE//e pause must register an effective-mode-only emulation audio mute",
    )


def main() -> int:
    static_checks()

    if OUT_DIR.exists():
        shutil.rmtree(OUT_DIR)
    OUT_DIR.mkdir(parents=True)
    shutil.copy2(ROOT / "hdl" / "apple" / "disk2_slot6.mem", OUT_DIR)
    for name in ("smartport_a2retronet_style_c700.mem",
                 "smartport_a2retronet_style_c800.mem"):
        shutil.copy2(ROOT / "hdl" / "apple" / name, OUT_DIR)

    sources = [
        "hdl/globals.sv",
        "hdl/reset_sync.sv",
        "hdl/cdc_bit_sync.sv",
        "hdl/cdc_async_fifo.sv",
        "hdl/apple/soft_switch_manager.sv",
        "hdl/apple/apple_virtual_bus.sv",
        "hdl/apple/apple_c01x_status_decode.sv",
        "hdl/apple/onee_input_bridge.sv",
        "hdl/apple/onee_warm_reset_ctrl.sv",
        "hdl/apple/onee_motherboard_io.sv",
        "hdl/apple/onee_cold_slot_scan.sv",
        "hdl/apple/apple_bus_write_arbiter.sv",
        "hdl/apple/vtw_shadow.sv",
        "hdl/apple/vtw_bus_engine.sv",
        "hdl/sim/vtw_bus_engine_probe.sv",
        *P65C816_SOURCES,
        "hdl/apple/w65c02_core.sv",
        "hdl/apple/vtw_turbo_cache.sv",
        "hdl/apple/apple_gs_cpu_ram.sv",
        "hdl/apple/vtw_cycle_queue.sv",
        "hdl/apple/vtw_acc_island.sv",
        "hdl/apple/vtw_video_coalescer.sv",
        "hdl/apple/vtw_video_policy.sv",
        "hdl/apple/vtw_video_bank_sync.sv",
        "hdl/apple/vtw_core_top.sv",
        "hdl/sim/vtw_core_probe.sv",
        "hdl/apple/disk2_card.sv",
        "hdl/apple/linear_text_overlay_card.sv",
        "hdl/apple/smartport_card.sv",
        "hdl/sim/tb_onee_joined_bus.sv",
    ]
    run(
        [vivado_tool("xvlog"), "--sv", xsim_glbl(vivado_tool("xvlog")), *[str(ROOT / path) for path in sources]],
        "xvlog.log",
    )
    run(
        [
            vivado_tool("xelab"),
            "work.glbl",
            "tb_onee_joined_bus",
            "-s",
            "tb_onee_joined_bus_snap",
            "--timescale",
            "1ns/1ps",
            "-L",
            "unisims_ver",
        ],
        "xelab.log",
    )
    output = run(
        [vivado_tool("xsim"), "tb_onee_joined_bus_snap", "--runall"],
        "xsim.log",
    )
    require(
        "ONEE JOINED BUS PASS" in output,
        "joined simulation did not report PASS",
    )
    print("ONE//e joined bus integration passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
