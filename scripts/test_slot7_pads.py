"""Simulate the production Apple subsystem and board pads through boot."""

from pathlib import Path
import shutil

from test_w65c02_core import run, vivado_tool


ROOT = Path(__file__).resolve().parents[1]
HDL = ROOT / "hdl"
OUT = ROOT / "build/slot7_pads"


def pad_sources(out):
    paths = [HDL / line.split("|")[0].strip()
             for line in (HDL / "hdl_sources.txt").read_text().splitlines()
             if line.strip() and not line.startswith("#")]
    sources = [path for path in paths if path.suffix in (".sv", ".v")]
    # Packages must precede the modules that import them in stand-alone XSim.
    sources.sort(key=lambda path: path.name != "globals.sv" and
                 not path.name.endswith("_pkg.sv"))
    sources.append(HDL / "sim/tb_slot7_pads.sv")
    sources.append(Path(vivado_tool("xvlog")).resolve().parents[1] / "data/verilog/src/glbl.v")
    for path in paths:
        if path.suffix == ".mem":
            shutil.copyfile(path, out / path.name)
    return sources


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    sources = pad_sources(OUT)
    file_list = OUT / "sources.f"
    file_list.write_text("".join(f'"{p.as_posix()}"\n' for p in sources))
    run([vivado_tool("xvlog"), "--sv", "-f", str(file_list)], OUT, OUT / "compile.log")
    run([vivado_tool("xelab"), "tb_slot7_pads", "glbl", "-s", "pads", "--timescale",
         "1ns/1ps", "-L", "unisims_ver", "-L", "xpm"], OUT, OUT / "elab.log")
    log = run([vivado_tool("xsim"), "pads", "--runall"], OUT, OUT / "simulation.log")
    if "PASS physical slot-7" not in log:
        raise RuntimeError(log)
    print(next(line for line in log.splitlines() if line.startswith("PASS physical slot-7")))


if __name__ == "__main__":
    main()
