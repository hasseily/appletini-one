"""Verify the shared CPU's 65C02 mode with the pinned WDC bus vectors and pin tests."""
import argparse
from pathlib import Path
import subprocess

from p65c816_sources import SOURCES
from test_w65c02_core import pack_suite, parse_opcodes

ROOT = Path(__file__).resolve().parents[1]
PIN = "2f6980a2d95757486c7bee24355c360e40e2a224"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vectors", type=Path, default=ROOT / "build/moonshot-w65-vectors",
                        help="SingleStepTests/65x02 Git checkout")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/p65c816-w65")
    parser.add_argument("--opcodes", type=parse_opcodes, default=parse_opcodes("all"))
    parser.add_argument("--limit", type=int, default=0, help="cases per opcode, zero for all")
    args = parser.parse_args()
    if args.limit < 0:
        parser.error("--limit must be zero or positive")
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    model = build / "model"
    subprocess.run(["verilator", "--cc", "--exe", "--build", "--assert", "-j", "4", "-Wno-fatal",
                    "--public-flat-rw", "--top-module", "P65C816", "-GPIPELINED=1",
                    "--Mdir", str(model), "-CFLAGS", "-std=c++20", *(str(ROOT / s) for s in SOURCES),
                    str(ROOT / "hdl/sim/p65c816_w65_step.cpp")], check=True)
    git = ["git", "-C", str(args.vectors.resolve())]
    packed = build / "vectors.bin"
    # Read each tracked blob at the pinned revision, including the empty
    # WAI/STP files. The simulator tests those two instructions with pins.
    inputs = build / "input"
    inputs.mkdir(exist_ok=True)
    for op in args.opcodes:
        name = f"{op:02x}.json"
        with (inputs / name).open("wb") as stream:
            subprocess.run([*git, "cat-file", "blob", f"{PIN}:wdc65c02/v1/{name}"],
                           stdout=stream, check=True)
    count, _, skipped = pack_suite(inputs, args.opcodes, args.limit, True, packed)
    if set(skipped) != set(args.opcodes) & {0xcb, 0xdb}:
        raise ValueError(f"Unexpected empty opcode files: {skipped}")
    print(f"{count:,} vectors from {PIN}", flush=True)
    for flags in ([], ["--fold-address"]):
        subprocess.run([str(model / "VP65C816"), str(packed), *flags], check=True)


if __name__ == "__main__":
    main()
