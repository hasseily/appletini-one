"""Run Appletini boot ROMs on the vendored CPU or a Multitini reference."""

import argparse
from pathlib import Path
import shutil

from build_vtw_boot_start_rom import build
from p65c816_sources import SOURCES
from test_w65c02_core import run, vivado_tool
from test_slot7_pads import pad_sources


ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("multitini", type=Path, nargs="?", help="reference CPU for the ROM-only test")
    repo = parser.parse_args().multitini
    sources = [ROOT / path for path in SOURCES]
    if repo:
        upstream = repo.resolve() / "third_party/apple-iigs/upstream/rtl/65C816"
        ports = repo.resolve() / "hdl/core/apple_iigs/ports"
        sources = [(ports if path.name in ("mcode.sv", "P65C816.sv") else upstream)
                   / path.name for path in sources]
    cpu_sources = sources + [ROOT / "hdl/sim/tb_slot7_p65c816.sv"]
    out = ROOT / "build/slot7_p65c816"
    out.mkdir(parents=True, exist_ok=True)
    for name in ("boot_menu_slot7.mem", "boot_menu_slot7_c8.mem"):
        shutil.copyfile(ROOT / "hdl/apple" / name, out / name)
    _, _, overlay, _ = build()
    (out / "vtw_c8.mem").write_text("".join(f"{b:02x}\n" for b in overlay))
    run([vivado_tool("xvlog"), "--sv", *map(str, cpu_sources)], out, out / "compile.log")
    run([vivado_tool("xelab"), "tb_slot7_p65c816", "-s", "probe", "--timescale", "1ns/1ps"], out, out / "elab.log")
    log = run([vivado_tool("xsim"), "probe", "--runall"], out, out / "simulation.log")
    if "PASS P65C816" not in log:
        raise RuntimeError(log)
    print(next(line for line in log.splitlines() if line.startswith("PASS P65C816")), flush=True)

    paths = pad_sources(out) + [ROOT / "hdl/sim/tb_slot7_cpu_pads.sv"]
    file_list = out / "pads.f"
    file_list.write_text("".join(f'"{p.as_posix()}"\n' for p in paths))
    run([vivado_tool("xvlog"), "--sv", "-f", str(file_list)], out, out / "pads_compile.log")
    run([vivado_tool("xelab"), "tb_slot7_cpu_pads", "glbl", "-s", "cpu_pads",
         "--timescale", "1ns/1ps", "-L", "unisims_ver", "-L", "xpm"], out, out / "pads_elab.log")
    log = run([vivado_tool("xsim"), "cpu_pads", "--runall"], out, out / "pads_simulation.log")
    if "PASS P65C816 booted through physical" not in log:
        raise RuntimeError(log)
    print(next(line for line in log.splitlines() if line.startswith("PASS P65C816")))


if __name__ == "__main__":
    main()
