#!/usr/bin/env python3
"""Check the clock key, ROM ownership, serial transfers and reply timing."""

from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build/no_slot_clock_sim"


def run(tool, *args):
    executable = shutil.which(tool + ".bat") or shutil.which(tool)
    if not executable:
        raise RuntimeError(f"Cannot find {tool}")
    result = subprocess.run([executable, *args], cwd=BUILD, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (BUILD / f"{tool}.log").write_text(result.stdout, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(result.stdout)
    return result.stdout


def main():
    BUILD.mkdir(parents=True, exist_ok=True)
    run("xvlog", "--sv", str(ROOT / "hdl/globals.sv"),
        str(ROOT / "hdl/apple/no_slot_clock.sv"),
        str(ROOT / "hdl/sim/tb_no_slot_clock.sv"))
    run("xelab", "tb_no_slot_clock", "-s", "nsc_sim", "--timescale", "1ns/1ps")
    output = run("xsim", "nsc_sim", "--runall")
    if "NO SLOT CLOCK PASS" not in output or "Fatal:" in output or "Error:" in output:
        raise RuntimeError(output)
    print(next(line for line in output.splitlines() if "NO SLOT CLOCK PASS" in line))


if __name__ == "__main__":
    main()
