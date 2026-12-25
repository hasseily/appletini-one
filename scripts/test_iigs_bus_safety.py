#!/usr/bin/env python3
"""Build and run the focused Apple IIgs PL safety regressions.

Requires the Xilinx simulation tools (xvlog/xelab/xsim) on PATH.
"""

from __future__ import annotations

import shutil
import re
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
OUT_DIR = ROOT / "build" / "iigs_bus_safety"

SOURCES = [
    "hdl/globals.sv",
    "hdl/cdc_bus_sampled.sv",
    "hdl/apple/apple_bus_write_arbiter.sv",
    "hdl/apple/apple_bus_wrapper.sv",
    "hdl/apple/apple_bus_client_policy_gate.sv",
    "hdl/apple/apple_machine_safety_policy.sv",
    "hdl/apple/apple_slot7_devsel_guard.sv",
    "hdl/apple/soft_switch_manager.sv",
    "hdl/apple/apple_timing_gen.sv",
    "hdl/apple/boot_menu_card.sv",
    "hdl/sim/tb_apple_bus_addr_enable.sv",
    "hdl/sim/tb_apple_bus_isolation.sv",
    "hdl/sim/tb_apple_bus_client_policy_gate.sv",
    "hdl/sim/tb_apple_machine_safety_policy.sv",
    "hdl/sim/tb_apple_machine_policy_latch.sv",
    "hdl/sim/tb_apple_slot7_devsel_guard.sv",
    "hdl/sim/tb_iigs_bootstrap_path.sv",
    "hdl/sim/tb_iigs_live_slots.sv",
    "hdl/sim/tb_iigs_video_timing.sv",
    "hdl/sim/tb_iie_bootstrap_path.sv",
    "hdl/sim/tb_boot_menu_iigs_policy.sv",
]

MEM_FILES = [
    "hdl/apple/boot_menu_slot7.mem",
    "hdl/apple/boot_menu_slot7_reloc.mem",
    "hdl/apple/boot_menu_slot7_c8.mem",
]

BENCHES = [
    ("tb_apple_bus_addr_enable", "APPLE BUS ADDR ENABLE PASS"),
    ("tb_apple_bus_isolation", "APPLE BUS ISOLATION PASS"),
    ("tb_apple_bus_client_policy_gate", "APPLE BUS CLIENT POLICY GATE PASS"),
    ("tb_apple_machine_safety_policy", "APPLE MACHINE SAFETY POLICY PASS"),
    ("tb_apple_machine_policy_latch", "APPLE MACHINE POLICY LATCH PASS"),
    ("tb_apple_slot7_devsel_guard", "APPLE SLOT7 DEVSEL GUARD PASS"),
    ("tb_iigs_bootstrap_path", "IIGS BOOTSTRAP PATH PASS"),
    ("tb_iigs_live_slots", "IIGS LIVE SLOTS PASS"),
    ("tb_iigs_video_timing", "IIGS VIDEO TIMING PASS"),
    ("tb_iie_bootstrap_path", "IIE BOOTSTRAP PATH PASS"),
    ("tb_boot_menu_iigs_policy", "BOOT MENU IIGS POLICY PASS"),
]


def vivado_tool(name: str) -> str:
    tool = shutil.which(f"{name}.bat") or shutil.which(name)
    if tool is None:
        raise FileNotFoundError(f"unable to locate Vivado tool {name}")
    return tool


def run(cmd: list[str], log: Path) -> str:
    completed = subprocess.run(
        cmd,
        cwd=OUT_DIR,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    log.write_text(completed.stdout, encoding="utf-8")
    if completed.returncode != 0:
        print(completed.stdout)
        raise RuntimeError(
            f"{Path(cmd[0]).name} failed with exit code {completed.returncode}"
        )
    return completed.stdout


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def static_checks() -> None:
    def source(path: str) -> str:
        return (ROOT / path).read_text(encoding="utf-8")

    top = source("hdl/apple/apple_top.sv")
    wrapper = source("hdl/apple/apple_bus_wrapper.sv")
    arbiter = source("hdl/apple/apple_bus_write_arbiter.sv")
    policy = source("hdl/apple/apple_machine_safety_policy.sv")
    guard = source("hdl/apple/apple_slot7_devsel_guard.sv")
    rom = source("software/boot_menu_slot7.a65")

    require(
        "apple_bootstrap_guard" not in top
        and "bootstrap_identity" not in policy
        and "legacy_boot_ready" not in top,
        "physical identity must come from the boot ROM, without a banner classifier",
    )
    require(
        "client_writes[i].assert_dma ||" in arbiter
        and "client_writes[i].wr_addr_rw_en ||" in arbiter
        and "client_writes[i].wr_dma_data_en" in arbiter
        and "gated_writes[i].wr_data_en = 1'b0;" in arbiter,
        "denied ownership must discard the whole response tuple",
    )
    require(
        "physical_ownership_dependent_q <= ab_write.assert_inh ||" in wrapper
        and "(!physical_ownership_dependent_q || inh_allowed)" in wrapper
        and "physical_select_allowed_q" in wrapper
        and "assign apple_rdy_pin = 1'bz;" in wrapper
        and "assign apple_nmi_pin = 1'bz;" in wrapper,
        "physical pad gate must cover INH replacement bytes and bus-master data",
    )
    require(
        "wire iigs_virtual_cards_enabled = machine_identity_iigs &&" in top
        and ".inh_allowed(machine_inh_allowed_wrapper_q && machine_inh_allowed)" in top
        and ".physical_bus_isolate(physical_bus_output_isolate)" in top
        and "boot_menu_machine_id_fault || boot_menu_iigs_policy_fault;" in top
        and "machine_identity_fault_q <= rstn[2] && machine_identity_fault;" in top
        and "assign iigs_ownership_active = machine_identity_iigs" in top
        and "machine_inh_allowed = machine_identity_legacy;" in policy,
        "physical controls must use the direct ROM policy and immediate fault isolation",
    )
    require(
        "native_pct_wait_allowed = !physical_bus_output_isolate && !onee_enable_effective &&" in top
        and "machine_identity_legacy &&\n"
            "                                   card_slot5_bus_enable && pct_mode && !vtw_bus_owned;" in top
        and "pct_rdy_low_q <= native_pct_wait_allowed && physical_ab_read.res &&" in top
        and "physical_ab_read.dma && pct_ab_write.assert_rdy;" in top
        and "apple_rdy_drive_low = pct_rdy_low_q && !rdy_isolate;" in top
        and "rdy_isolate  = onee_rdy_q  || pad_inhibit;" in top,
        "only a II-family motherboard read may hold the physical RDY line",
    )
    require(
        "own_allowed = inh_allowed ||" in arbiter
        and "(i == GS_MASTER_CLIENT && gs_master_allowed)" in arbiter
        and "gated_writes[i].assert_inh = inh_allowed && client_writes[i].assert_inh;" in arbiter
        and "gated_writes[i].wr_dma_data_en = inh_allowed && client_writes[i].wr_dma_data_en;" in arbiter
        and "(inh_allowed || (gs_master_allowed && board_b1))" in wrapper
        and "ab_write.assert_dma && inh_allowed;" in wrapper
        and "wire gs_probe_host_ok = machine_identity_iigs && !machine_identity_fault &&" in top
        and "board_b1_valid && !onee_enable_effective &&" in top
        and ".GS_MASTER_CLIENT(GS_PROBE_CLIENT)" in top
        and "gated_writes[i].wr_rw = !gs_scratch_cycle || client_writes[i].wr_rw;" in arbiter
        and "gs_test_run(gs_boot_run && gs_probe_allowed && !vtw_enable_eff)" in top
        and ".gs_boot_write(gs_boot_busy && (gs_boot_run || gs_rom_select) && gs_boot_write)" in top
        and "gs_rom_select = gs_boot_bus.wr_addr == 16'hC037 && gs_boot_wdata[7:2] == 6'h3F" in top
        and "(gs_mode == 7 && gs_boot_write)" in wrapper
        and "gs_scratch_cycle && gs_master_allowed &&" in wrapper
        and "board_b1 && !inh_allowed && ab_write.assert_dma" in wrapper
        and "ab_write.wr_addr_rw_en && !ab_write.wr_rw && gs_target_ok" in wrapper
        and "gs_mode == 1" not in wrapper and "gs_mode == 6" not in wrapper
        and "gs_scratch_cycle ? gs_scratch_data" in wrapper
        and "(ab_write.wr_dma_data_en || gs_scratch_request)" in wrapper
        and "apple_gs_dma_probe" not in top,
        "only the qualified B1 IIgs master may request a guarded write cycle, "
        "without A3 /DMA, INH or general data permission",
    )
    require(
        top.count("apple_bus_write_arbiter #(") == 3
        and "apple_virtual_bus_write_arbiter_i" in top
        and ".ab_write(virtual_ab_write_arb)" in top
        and ".client_writes(policy_gated_client_writes)" in top,
        "physical safety restrictions must not feed into the ONEe private bus",
    )
    require(
        "gs_reply_client_writes = policy_gated_client_writes;" in top
        and ".client_writes(gs_reply_client_writes)" in top
        and ".ab_write(gs_reply_arb)" in top
        and ".slot_reply(physical_slave_select_ok && gs_reply_arb.wr_data_en)" in top
        and ".slot_data(gs_reply_arb.wr_data)" in top
        and top.count("gs_reply_arb.") == 2,
        "the IIgs controller reply path takes only policy-gated card replies "
        "and feeds only the controller's read byte",
    )
    require(
        "apple_iigs_slot_access iigs_slot_access_i" in top
        and "ab_read.res && ab_read.cycle_valid && !ab_read.m2sel" in guard
        and "permissions.late_slot & slots" in top
        and "permissions.data_slot & slots" in top
        and "reply.wr_data_en && (|(permissions.reply_slot & slots))" in top
        and "reply.assert_irq && irq_enabled" in top,
        "GS replies use live slot ownership while IRQ uses device permission",
    )
    require(
        "gate_iigs_reply(slot5_ab_write, 8'h20, pct_mode && iigs_rom_mask[5],"
        in top and "(card_slot5_enable && card_host_enable_mask[5])" in top,
        "only a configured, ROM-mapped PC Transporter may assert GS slot 5 IRQ",
    )
    require(
        "slot7_overlay_devsel_visible" in top
        and "physical_slot7_io_read" in top
        and "!physical_ab_read.m2sel" in top,
        "pre-ID overlay access must retain its separate selected-I/O restriction",
    )
    require(
        rom.index("jsr machine_id_report") < rom.index("jsr show_prompt")
        and "jsr IDGS" not in rom and "$FBB3" not in rom
        and rom.index("lda #CMD_MID_IIGS") < rom.index("sta $C068") <
            rom.index("lda #CMD_IIGS_SLOT_MASK") < rom.index("lda IIGS_SLOT_REG"),
        "boot ROM must identify before prompting and report GS before its raw slot mask",
    )


def extract_top_routing(out_dir: Path = OUT_DIR) -> Path:
    """Compile the production top-level phase and reply gates with the trace."""
    top = (ROOT / "hdl/apple/apple_top.sv").read_text(encoding="utf-8")
    definition_end = top.index("} iigs_bus_permissions_t;")
    definition_start = top.rindex("    typedef struct packed {", 0, definition_end)
    functions = [top[definition_start:definition_end + len("} iigs_bus_permissions_t;")]]
    for name in ("gate_ab", "gate_slot_ab", "gate_iigs_reply"):
        gate = re.search(
            rf"    function automatic globals::AppleBus_(?:read|write) {name}\("
            r".*?    endfunction", top, re.S,
        )
        require(gate is not None, f"unable to extract apple_top {name}")
        functions.append(gate[0])
    path = out_dir / "iigs_top_routing.sv"
    path.write_text(
        """module iigs_top_routing (
    input logic iigs_ownership_active, machine_identity_fault,
    input logic onee_enable_effective, enabled, irq_enabled,
    input logic [7:0] iigs_early_slot, iigs_late_slot, iigs_data_slot, iigs_reply_slot, slots,
    input globals::AppleBus_read host_bus,
    input globals::AppleBus_write device_reply,
    output globals::AppleBus_read device_bus,
    output globals::AppleBus_write host_reply
);
"""
        + "\n".join(functions)
        + """
    iigs_bus_permissions_t permissions;
    assign permissions = {machine_identity_fault && !onee_enable_effective,
                          iigs_ownership_active, iigs_early_slot,
                          iigs_late_slot, iigs_data_slot, iigs_reply_slot};
    assign device_bus = gate_slot_ab(host_bus, enabled, slots, permissions);
    assign host_reply = gate_iigs_reply(device_reply, slots, irq_enabled, permissions);
endmodule
""",
        encoding="utf-8",
    )
    return path


def main() -> int:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for mem in MEM_FILES:
        shutil.copyfile(ROOT / mem, OUT_DIR / Path(mem).name)
    try:
        static_checks()
        print("PASS static IIgs integration checks")
        routing = extract_top_routing()
        run(
            [vivado_tool("xvlog"), "--sv"]
            + [str(ROOT / source) for source in SOURCES]
            + [str(routing)],
            OUT_DIR / "xvlog.log",
        )
        for bench, _ in BENCHES:
            run(
                [
                    vivado_tool("xelab"),
                    bench,
                    "-s",
                    f"{bench}_snap",
                    "--timescale",
                    "1ns/1ps",
                    "-L",
                    "unisims_ver",
                ],
                OUT_DIR / f"xelab_{bench}.log",
            )
        for bench, pass_line in BENCHES:
            output = run(
                [vivado_tool("xsim"), f"{bench}_snap", "--runall"],
                OUT_DIR / f"xsim_{bench}.log",
            )
            require(pass_line in output, f"{bench} did not report {pass_line!r}")
            print(f"PASS {bench}")
        print(f"{len(BENCHES)} IIgs PL benches passed")
        return 0
    except (OSError, RuntimeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
