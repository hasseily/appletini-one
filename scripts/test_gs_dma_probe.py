#!/usr/bin/env python3
"""Check IIgs reads and guarded scratch writes at the modeled B1 pads."""
from pathlib import Path
import argparse
import shutil
import subprocess
from test_vtw import SOURCES as VTW_SOURCES
from p65c816_sources import xsim_glbl
from build_gs_vtw_slot_rom import build as build_slot_rom

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "gs_dma_probe"
SOURCES = (
    *VTW_SOURCES[:VTW_SOURCES.index("hdl/apple/vtw_core_top.sv") + 1],
    "hdl/apple/apple_gs_dma_probe.sv", "hdl/apple/apple_gs_smartport_dma.sv",
    "hdl/apple/apple_gs_boot_master.sv", "hdl/sim/tb_gs_boot_read_reply.sv",
    "hdl/sim/tb_apple_gs_boot_master.sv",
    "hdl/sim/tb_apple_gs_dma_probe.sv", "hdl/apple/applicard_card.sv",
    "hdl/sim/tb_applicard_bus_master.sv",
)
# The GS and legacy RAM writers share a start counter, with different
# release times. Check both boards whenever that counter changes.
BENCHES = (
    ("tb_apple_gs_dma_probe", "PASS IIgs DMA probe"),
    ("tb_gs_boot_read_reply", "PASS GS read reply"),
    ("tb_apple_gs_boot_master", "PASS GS boot"),
    ("tb_applicard_bus_master", "APPLICARD BUS MASTER PASS"),
    ("tb_applicard_bus_master_b1", "APPLICARD BUS MASTER PASS"),
)


def run(tool, *args):
    executable = shutil.which(f"{tool}.bat") or shutil.which(tool)
    if not executable:
        raise RuntimeError(f"Missing Vivado simulator tool {tool}")
    result = subprocess.run([executable, *args], cwd=BUILD, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(result.stdout)
    return result.stdout


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom01", type=Path, help="private 131072-byte 342-0077-B chip dump (FF, FE)")
    parser.add_argument("--boot-only", action="store_true")
    parser.add_argument("--rom-opcodes", type=int, default=100, help="opcode fetches to observe on ROM 01")
    parser.add_argument("--phi975", action="store_true", help="use 975 ns PHI0 for the boot, SmartPort and ROM 01 tests")
    parser.add_argument("--trace", action="store_true", help="save ROM 01 memory cycles in build/gs_dma_probe/guest.trace")
    args = parser.parse_args()
    BUILD.mkdir(parents=True, exist_ok=True)
    (BUILD / "gs_vtw_slot.mem").write_text("".join(f"{b:02x}\n" for b in build_slot_rom()))
    if args.rom01:
        image = args.rom01.read_bytes()
        if len(image) != 131072 or image[0xFFFC:0xFFFE] != bytes.fromhex("62 FA"):
            parser.error("--rom01 expects a ROM 01 chip dump with the reset vector at offset FFFC")
        for i, bank in enumerate(("ff", "fe")):
            data = image[i*65536:(i+1)*65536]
            (BUILD / f"private_rom_{bank}.mem").write_text("\n".join(f"{b:02x}" for b in data)+"\n")
    for source, name, addr in (("software/gs_dma_probe/gsboot.a65", "GSBOOT", 0x2000),
                               ("hdl/sim/gs_floppy_fixture.a65", "gs_floppy_fixture", 0x0800),
                               ("hdl/sim/gs_boot_fixture.a65", "gs_boot_fixture", 0xF800)):
        obj = BUILD / (name + ".o")
        binary = BUILD / (name + ("#062000" if name == "GSBOOT" else ".bin"))
        subprocess.run(["ca65", ROOT / source, "-o", obj], check=True)
        config = BUILD / (name + ".cfg")
        config.write_text(f"MEMORY {{ RAM: start=${addr:04X}, size=$0800; }}\n"
                          "SEGMENTS { CODE: load=RAM, type=ro; }\n")
        subprocess.run(["ld65", "-C", config, "-o", binary, obj], check=True)
        (BUILD / (name + ".mem")).write_text("\n".join(f"{b:02x}" for b in binary.read_bytes()) + "\n")
    disk = (ROOT / "software/ProDOS_2_4_3.po").read_bytes()
    (BUILD / "prodos_block0.mem").write_text("\n".join(f"{b:02x}" for b in disk[:512]) + "\n")
    for name in ("smartport_a2retronet_style_c700.mem", "smartport_a2retronet_style_c800.mem"):
        shutil.copyfile(ROOT / "hdl/apple" / name, BUILD / name)
    run("xvlog", "--sv", xsim_glbl("xvlog.bat" if shutil.which("xvlog.bat") else "xvlog"),
        *(str(ROOT / path) for path in SOURCES))
    for bench, expected in BENCHES:
        if args.boot_only and bench not in ("tb_gs_boot_read_reply", "tb_apple_gs_boot_master"):
            continue
        run("xelab", bench, "work.glbl", "-s", bench + "_snap", "-L", "unisims_ver")
        phi = ["--testplusarg", "PHI975"] if args.phi975 and bench == "tb_apple_gs_boot_master" else []
        output = run("xsim", bench + "_snap", *phi, "--runall")
        if expected not in output or "Fatal:" in output:
            raise RuntimeError(output)
        for line in output.splitlines():
            if line.startswith(("TIMING", expected)):
                print(bench, line)
        if bench == "tb_apple_gs_boot_master":
            for case in ("NATIVE", "ACCELERATED"):
                output = run("xsim", bench + "_snap", "--testplusarg", "PHI975",
                             "--testplusarg", "FLOPPY", "--testplusarg", case, "--runall")
                if "PASS GS floppy" not in output or "Fatal:" in output:
                    raise RuntimeError(output)
                print(case, next(line for line in output.splitlines() if line.startswith("PASS GS floppy")))
            for case in ("PIO", "SP_FAULT"):
                output = run("xsim", bench + "_snap", *phi, "--testplusarg", case, "--runall")
                if expected not in output or "Fatal:" in output:
                    raise RuntimeError(output)
                for line in output.splitlines():
                    if line.startswith("TIMING SmartPort"):
                        print(bench, case, line)
        if args.rom01 and bench == "tb_apple_gs_boot_master":
            output = run("xsim", bench + "_snap", "--testplusarg", "ROM01",
                         "--testplusarg", f"OPCODES{args.rom_opcodes}",
                         *phi,
                         *(["--testplusarg", "GUEST_TRACE"] if args.trace else []), "--runall")
            if expected not in output or "Fatal:" in output:
                raise RuntimeError(output)
            for line in output.splitlines():
                if line.startswith(("TIMING", "ROM01", "PC ", expected)):
                    print(bench, line)
