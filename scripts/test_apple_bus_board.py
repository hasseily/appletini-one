#!/usr/bin/env python3
"""Check the shared A3/B1 pad wiring and run the pad simulation."""

import re
import subprocess
from pathlib import Path

from test_axisimple_wrapper import vivado_tool

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build" / "apple_bus_board_sim"


def check_dvi() -> None:
    top = (ROOT / "hdl/appletini_yarz_top.sv").read_text(encoding="utf-8")
    video = (ROOT / "hdl/video2/video_top.sv").read_text(encoding="utf-8")
    xdc = (ROOT / "hdl/constraints/appletini_yarz.xdc").read_text(encoding="utf-8")
    pins = {
        "red": "M16 M15 H15 L18 K18 K20 K19 L19",
        "grn": "N18 L16 P16 N17 R16 R18 T17 T18",
        "blu": "J18 R15 M20 P18 T16 P17 P15 N15",
    }
    slices = []
    for channel, balls in pins.items():
        for bit, ball in enumerate(balls.split()):
            assert f"PACKAGE_PIN {ball} [get_ports {{dvi_{channel}[{bit}]}}]" in xdc
        channel_slices = []
        for suffix in ("", "_low"):
            expr = re.search(rf"dvi_{channel}{suffix}_r <= masked_pixel\[(\d+):(\d+)\];", video)
            assert expr is not None, f"Missing registered {channel}{suffix} output"
            hi, lo = map(int, expr.groups())
            channel_slices.append((hi, lo))
        hi, lo = channel_slices[0]
        assert f".dvi_{channel}(dvi_{channel}[7:{7 - hi + lo}])" in top
        hi, lo = channel_slices[1]
        assert f".dvi_{channel}_low(dvi_{channel}[{hi - lo}:0])" in top
        slices.append(channel_slices)
    assert "usb_sys_fault_n" not in top + xdc

    def expand(pixel: int, ranges: list[tuple[int, int]]) -> int:
        color = 0
        for hi, lo in ranges:
            width = hi - lo + 1
            color = (color << width) | ((pixel >> lo) & ((1 << width) - 1))
        return color

    for pixel, expected in (
        (0x0000, (0, 0, 0)),
        (0xFFFF, (255, 255, 255)),
        (0xF800, (255, 0, 0)),
        (0x07E0, (0, 255, 0)),
        (0x001F, (0, 0, 255)),
        (0x8410, (132, 130, 132)),
    ):
        assert tuple(expand(pixel, ranges) for ranges in slices) == expected


def main() -> None:
    check_dvi()
    OUT.mkdir(parents=True, exist_ok=True)
    for command in (
        [vivado_tool("xvlog"), "-sv", str(ROOT / "hdl/apple/apple_bus_board.sv"),
         str(ROOT / "hdl/sim/tb_apple_bus_board.sv")],
        [vivado_tool("xelab"), "tb_apple_bus_board", "-s", "apple_bus_board_sim"],
        [vivado_tool("xsim"), "apple_bus_board_sim", "--runall"],
    ):
        result = subprocess.run(command, cwd=OUT, check=True, text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT)
        print(result.stdout, end="")
    assert "A3/B1 pad simulation passed" in result.stdout


if __name__ == "__main__":
    main()
