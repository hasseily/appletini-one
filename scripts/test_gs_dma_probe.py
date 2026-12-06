#!/usr/bin/env python3
"""Run the IIgs read probe against a model of the IIgs bus (B1 pads)."""
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "gs_dma_probe"
SOURCES = (
    "hdl/globals.sv", "hdl/cdc_bus_sampled.sv", "hdl/cdc_bit_sync.sv",
    "hdl/apple/apple_b1_dma_owner.sv", "hdl/apple/apple_bus_write_arbiter.sv",
    "hdl/apple/apple_bus_wrapper.sv", "hdl/apple/apple_gs_dma_probe.sv",
    "hdl/sim/tb_apple_gs_dma_probe.sv",
)
EXPECTED = "PASS IIgs DMA probe"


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
    BUILD.mkdir(parents=True, exist_ok=True)
    run("xvlog", "--sv", *(str(ROOT / path) for path in SOURCES))
    run("xelab", "tb_apple_gs_dma_probe", "-s", "gs_dma_probe_snap",
        "-L", "unisims_ver")
    output = run("xsim", "gs_dma_probe_snap", "--runall")
    if EXPECTED not in output or "Fatal:" in output:
        raise RuntimeError(output)
    for line in output.splitlines():
        if line.startswith(("TIMING", "PASS")):
            print(line)
