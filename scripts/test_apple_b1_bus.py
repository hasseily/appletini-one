#!/usr/bin/env python3
"""Exercise B1 DMA handback and slot decode in the Vivado simulator."""
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "apple_b1_bus"


def run(tool, *args):
    executable = shutil.which(f"{tool}.bat") or shutil.which(tool)
    if not executable:
        raise RuntimeError(f"Missing Vivado simulator tool {tool}")
    result = subprocess.run([executable, *args], cwd=BUILD,
                            text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(result.stdout)
    return result.stdout


if __name__ == "__main__":
    BUILD.mkdir(parents=True, exist_ok=True)
    sources = (
        "hdl/globals.sv", "hdl/cdc_bus_sampled.sv", "hdl/cdc_bit_sync.sv",
        "hdl/apple/apple_b1_dma_owner.sv", "hdl/apple/apple_b1_slot_decode.sv",
        "hdl/apple/apple_bus_wrapper.sv",
        "hdl/sim/tb_apple_b1_bus.sv", "hdl/sim/tb_apple_b1_sense.sv",
    )
    run("xvlog", "--sv", *(str(ROOT / path) for path in sources))
    for bench, expected in (
        ("tb_apple_b1_bus", "PASS B1 DMA grant, PHI0 watchdog, park and slot decoding"),
        ("tb_apple_b1_sense", "PASS A3 and B1 DMA and IRQ sense"),
    ):
        snapshot = f"{bench}_snap"
        run("xelab", bench, "-s", snapshot, "-L", "unisims_ver")
        output = run("xsim", snapshot, "--runall")
        if expected not in output or "Fatal:" in output:
            raise RuntimeError(output)
        print(expected)
