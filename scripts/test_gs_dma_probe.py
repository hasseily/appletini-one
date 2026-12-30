#!/usr/bin/env python3
"""Check IIgs reads and guarded scratch writes at the modeled B1 pads."""
from pathlib import Path
import argparse
import hashlib
import shutil
import subprocess
from test_vtw import SOURCES as VTW_SOURCES
from p65c816_sources import xsim_glbl
from build_gs_vtw_slot_rom import build as build_slot_rom

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "gs_dma_probe"
SOURCES = (
    *VTW_SOURCES[:VTW_SOURCES.index("hdl/apple/vtw_core_top.sv") + 1],
    "hdl/apple/apple_gs_smartport_dma.sv",
    "hdl/sim/tb_apple_gs_cpu_ram.sv", "hdl/sim/tb_apple_gs_stream.sv",
    "hdl/apple/apple_gs_fast_ram.sv", "hdl/sim/tb_apple_gs_l2.sv",
    "hdl/apple/apple_gs_boot_master.sv", "hdl/sim/tb_gs_boot_read_reply.sv",
    "hdl/sim/tb_apple_gs_boot_master.sv", "hdl/sim/tb_gs_guest_dma.sv",
    "hdl/sim/tb_gs_dma_banks.sv", "hdl/sim/tb_gs_rom_copy.sv",
    "hdl/apple/applicard_card.sv",
    "hdl/apple/apple_b1_slot_decode.sv", "hdl/sim/tb_applicard_bus_master.sv",
)
# The GS and legacy RAM writers share a start counter, with different
# release times. Check both boards whenever that counter changes.
BENCHES = (
    ("tb_apple_gs_cpu_ram", "PASS GS CPU RAM"),
    ("tb_apple_gs_l2", "PASS GS L2"),
    ("tb_apple_gs_stream", "PASS GS stream"),
    ("tb_gs_guest_dma", "PASS GS guest DMA"),
    ("tb_gs_rom_copy", "PASS GS ROM copy"),
    ("tb_gs_dma_banks", "PASS GS DMA banks"),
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


def compare_rom_map(snapshot, phi, version, opts):
    """Compare guest accesses and retired cycles with no, same-word and cross-word folding."""
    marker = f"PASS GS ROM map revision={version} "
    baseline = None
    for extra in (["NO_FOLD"], ["NO_CROSS"], []):
        output = run("xsim", snapshot, *phi, "--testplusarg", "ROM_MAP", "--testplusarg", "GUEST_TRACE",
                     *(arg for opt in opts + extra for arg in ("--testplusarg", opt)), "--runall")
        if marker not in output or "PASS GS dispatcher calls=128 " not in output or "Fatal:" in output:
            raise RuntimeError(output)
        summary = next(line for line in output.splitlines() if line.startswith("PASS GS folds"))
        timing = next(line for line in output.splitlines() if line.startswith("TIMING GS dispatcher"))
        print(*extra, summary)
        print(*extra, timing)
        trace = (BUILD / "map.trace").read_bytes()
        cycles = int(summary.split("cycles=")[1])
        if not trace or (baseline is not None and (trace, cycles) != baseline):
            raise RuntimeError(f"ROM {version:02d} folded guest trace or cycle count mismatch")
        baseline = trace, cycles
    print(f"PASS ROM {version:02d} folded guest trace", len(trace.splitlines()), hashlib.sha256(trace).hexdigest())
    print(next(line for line in output.splitlines() if line.startswith(marker)))
    print(next(line for line in output.splitlines() if line.startswith("PASS GS dispatcher")))


def compare_reset(snapshot, phi, image):
    """Compare the first 15,000 opcodes, before the intentional size difference."""
    for i, bank in enumerate(("fe", "ff")):
        data = image[i*65536:(i+1)*65536]
        (BUILD / f"private_rom_{bank}.mem").write_text(data.hex("\n") + "\n")
    baseline = None
    for mode, flags in (("8 MB", ("FAST8",)), ("mirrored", ("FAST14",)),
                        ("private", ("FAST14", "PRIVATE_VIDEO"))):
        options = [arg for flag in flags for arg in ("--testplusarg", flag)]
        output = run("xsim", snapshot, *phi, "--testplusarg", "ROM01",
                     "--testplusarg", "OPCODES15000", "--testplusarg", "GUEST_TRACE",
                     *options, "--runall")
        if "PASS GS boot:" not in output or "Fatal:" in output:
            raise RuntimeError(output)
        trace = (BUILD / "guest.trace").read_bytes()
        if len(trace.splitlines()) != 36827 or (baseline is not None and trace != baseline):
            raise RuntimeError(f"ROM 01 reset trace mismatch in {mode} mode")
        baseline = trace
        for line in output.splitlines():
            if line.startswith("TIMING"):
                print(mode, line)
    print("PASS ROM 01 reset traces match", hashlib.sha256(baseline).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, help="use a separate simulator directory")
    parser.add_argument("--rom01", type=Path, help="private 131072-byte 342-0077-B chip dump (FF, FE)")
    parser.add_argument("--boot-only", action="store_true")
    parser.add_argument("--fast-only", action="store_true", help="run only the local GS RAM boots")
    parser.add_argument("--sizing-rom01", type=Path, help="run the sizing routine from a private FE/FF dump")
    parser.add_argument("--sizing-rom03", type=Path, help="run the sizing routine from a private FC-FF dump")
    parser.add_argument("--compare-rom01", action="store_true",
                        help="compare 15,000 reset opcodes across modes using --sizing-rom01")
    parser.add_argument("--rom-opcodes", type=int, default=100, help="opcode fetches to observe on ROM 01")
    parser.add_argument("--phi975", action="store_true", help="use 975 ns PHI0 for the boot, SmartPort and ROM 01 tests")
    parser.add_argument("--trace", action="store_true", help="save ROM 01 memory cycles in build/gs_dma_probe/guest.trace")
    parser.add_argument("--trace-skip", type=int, default=0, help="skip controller completions before boot.trace")
    args = parser.parse_args()
    if args.trace_skip and (not args.rom01 or not args.trace or not 0 <= args.trace_skip < 1 << 24):
        parser.error("--trace-skip needs --rom01 --trace and a 24-bit count")
    if args.compare_rom01 and (not args.sizing_rom01 or args.rom01):
        parser.error("--compare-rom01 uses --sizing-rom01 in FE/FF order, without --rom01")
    if args.fast_only:
        BUILD = ROOT / "build" / "gs_fast_ram"
    if args.build_dir:
        BUILD = args.build_dir.resolve()
    BUILD.mkdir(parents=True, exist_ok=True)
    sizing_cases = []
    for path, version, bank, entry in ((args.sizing_rom01, 1, 0xFF, 0x02FC),
                                        (args.sizing_rom03, 3, 0xFC, 0x0305)):
        if not path:
            continue
        data = path.read_bytes()
        if len(data) != (131072 if version == 1 else 262144) or data[-0x4A7] != version:
            parser.error(f"expected ROM {version:02d} in ascending bank order")
        offset = entry + (65536 if version == 1 else 0)
        routine = data[offset:offset+54]
        if routine[-4:] != bytes.fromhex("8D 24 16 60"):
            parser.error("unexpected end of IIgs sizing routine")
        # Jump to the target bank, enter native mode with 16-bit registers,
        # call the unmodified subroutine and record X and a completion flag.
        reset = bytes((0x5C, 0x10, 0xF8, bank))
        stub = bytes((0x18, 0xFB, 0xC2, 0x30, 0x20, entry & 255, entry >> 8))
        stub += bytes.fromhex("8E 26 16 A9 5A A5 8D 28 16 DB")
        case = f"size{version:02d}"
        (BUILD / (case + ".mem")).write_text(
            f"@{entry:04X}\n{routine.hex(' ')}\n@F800\n{reset.hex(' ')}\n@F810\n{stub.hex(' ')}\n")
        if version == 3:
            (BUILD / "size03_reset.mem").write_text(reset.hex(" ") + "\n")
        sizing_cases.append(case.upper())
    (BUILD / "gs_vtw_slot.mem").write_text("".join(f"{b:02x}\n" for b in build_slot_rom()))
    if args.rom01:
        image = args.rom01.read_bytes()
        if len(image) != 131072 or image[0xFFFC:0xFFFE] != bytes.fromhex("62 FA"):
            parser.error("--rom01 expects a ROM 01 chip dump with the reset vector at offset FFFC")
        for i, bank in enumerate(("ff", "fe")):
            data = image[i*65536:(i+1)*65536]
            (BUILD / f"private_rom_{bank}.mem").write_text("\n".join(f"{b:02x}" for b in data)+"\n")
    for source, name, addr in (("software/gs_dma_probe/gsboot.a65", "GSBOOT", 0x2000),
                               ("hdl/sim/gs_rom_map_fixture.a65", "gs_rom_map_fixture", 0xF400),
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
        if args.fast_only and bench not in ("tb_apple_gs_cpu_ram", "tb_apple_gs_l2",
                                            "tb_apple_gs_stream", "tb_apple_gs_boot_master"):
            continue
        if args.boot_only and bench not in ("tb_gs_rom_copy", "tb_gs_boot_read_reply", "tb_gs_dma_banks",
                                             "tb_apple_gs_boot_master"):
            continue
        run("xelab", bench, "work.glbl", "-s", bench + "_snap", "-L", "unisims_ver")
        phi = ["--testplusarg", "PHI975"] if args.phi975 and bench == "tb_apple_gs_boot_master" else []
        if bench == "tb_apple_gs_boot_master":
            for version, opts in ((1, ["FAST8", "VIDEO_ROM01"]), (3, ["FAST14", "PRIVATE_VIDEO"])):
                compare_rom_map(bench + "_snap", phi, version, opts)
                if version == 1:
                    control = run("xsim", bench + "_snap", *phi, "--testplusarg", "ROM_MAP",
                                  "--testplusarg", "PHYSICAL_DISPATCH",
                                  *(arg for opt in opts for arg in ("--testplusarg", opt)), "--runall")
                    if "PASS GS dispatcher calls=128 " not in control or "Fatal:" in control:
                        raise RuntimeError(control)
                    print(next(line for line in control.splitlines() if line.startswith("PASS GS dispatcher")))
                    print(next(line for line in control.splitlines() if line.startswith("TIMING GS dispatcher")))
            if not args.fast_only:
                for halt in ("TEST_WAI", "TEST_STP"):
                    output = run("xsim", bench + "_snap", "--testplusarg", "PHI975",
                                 "--testplusarg", halt, "--runall")
                    if "PASS GS retired counter" not in output or "Fatal:" in output:
                        raise RuntimeError(output)
                    print(next(line for line in output.splitlines() if line.startswith("PASS GS retired counter")))
            if args.compare_rom01:
                compare_reset(bench + "_snap", phi, args.sizing_rom01.read_bytes())
            for case in sizing_cases:
                for mode in ("FAST8", "FAST14"):
                    output = run("xsim", bench + "_snap", *phi, "--testplusarg", mode,
                                 "--testplusarg", case, "--runall")
                    if "PASS GS sizing" not in output or "Fatal:" in output:
                        raise RuntimeError(output)
                    print(mode, next(line for line in output.splitlines() if line.startswith("PASS GS sizing")))
            for mode, other in (("FAST8", []), ("FAST14", []), ("FAST14", ["--testplusarg", "SP_FAULT"]),
                                ("FAST8", ["--testplusarg", "PRIVATE_VIDEO"]),
                                ("FAST8", ["--testplusarg", "PRIVATE_VIDEO", "--testplusarg", "VIDEO_ROM01"]),
                                ("FAST14", ["--testplusarg", "PRIVATE_VIDEO"]),
                                ("FAST14", ["--testplusarg", "PRIVATE_VIDEO", "--testplusarg", "SP_FAULT"])):
                copy = ["--testplusarg", "FULL_COPY"] if "VIDEO_ROM01" in other else []
                output = run("xsim", bench + "_snap", *phi, "--testplusarg", mode, *other, *copy, "--runall")
                if copy and "PASS GS installed ROM to PSRAM to guest, 16384 lines" not in output:
                    raise RuntimeError(output)
                if "PASS GS fast RAM" not in output or "PASS GS boot:" not in output or "Fatal:" in output:
                    raise RuntimeError(output)
                flags = [mode, *(other[1::2])]
                for line in output.splitlines():
                    if line.startswith(("TIMING HGR", "TIMING SmartPort", "PASS GS fast RAM", "PASS GS installed ROM")):
                        print(*flags, line)
            # All accelerated modes run the same boot checks, including stop and restart.
            if args.fast_only:
                continue
        else:
            output = run("xsim", bench + "_snap", *phi, "--runall")
        if bench == "tb_apple_gs_cpu_ram":
            if "PASS GS CPU slow RAM" not in output:
                raise RuntimeError(output)
            print(next(line for line in output.splitlines() if line.startswith("PASS GS CPU slow RAM")))
        if bench == "tb_apple_gs_stream" and "PASS GS stream cross-word" not in output:
            raise RuntimeError(output)
        if bench == "tb_gs_rom_copy" and not all(
                f"PASS GS ROM copy version={v} bytes={n} slow=28672 " in output
                for v, n in ((1, 131072), (3, 262144))):
            raise RuntimeError(output)
        if expected not in output or "Fatal:" in output:
            raise RuntimeError(output)
        for line in output.splitlines():
            if line.startswith(("TIMING", expected)):
                print(bench, line)
        if bench == "tb_apple_gs_boot_master":
            for case in ("NATIVE", "FAST8", "FAST14"):
                output = run("xsim", bench + "_snap", "--testplusarg", "PHI975",
                             "--testplusarg", "FLOPPY", "--testplusarg", case, "--runall")
                if "PASS GS floppy" not in output or "Fatal:" in output:
                    raise RuntimeError(output)
                print(case, next(line for line in output.splitlines() if line.startswith("PASS GS floppy")))
            output = run("xsim", bench + "_snap", *phi, "--testplusarg", "FAST8",
                         "--testplusarg", "PIO", "--runall")
            if "PASS GS fast RAM" not in output or expected not in output or "Fatal:" in output:
                raise RuntimeError(output)
            for line in output.splitlines():
                if line.startswith("TIMING SmartPort"):
                    print(bench, "PIO", line)
        if args.rom01 and bench == "tb_apple_gs_boot_master":
            output = run("xsim", bench + "_snap", "--testplusarg", "ROM01",
                         "--testplusarg", f"OPCODES{args.rom_opcodes}",
                         *phi, "--testplusarg", f"SKIP{args.trace_skip}",
                         *(["--testplusarg", "GUEST_TRACE"] if args.trace else []), "--runall")
            if expected not in output or "Fatal:" in output:
                raise RuntimeError(output)
            for line in output.splitlines():
                if line.startswith(("TIMING", "ROM01", "PC ", expected)):
                    print(bench, line)
