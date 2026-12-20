"""Read the dev48 IIgs boot trace or decode an XSim boot.trace file."""
import argparse
from pathlib import Path
import re
import sys


def capture(uart):
    from smartport_timing_board import serial_command

    rows = []
    total = None
    while total is None or len(rows) < total:
        first = len(rows)
        page = serial_command(uart, f"dma gs boot trace {first}", timeout=0.4)
        header = re.search(r"GS trace count=(\d+)", page)
        if not header:
            raise RuntimeError(f"No trace header at row {first}. Check the port and firmware.")
        count = int(header[1])
        if not 0 < count <= 512 or (total is not None and count != total):
            raise RuntimeError(f"Empty or changing trace ({count} rows). Read after boot stops or fills it.")
        total = count
        for index, value in re.findall(r"GT (\d+) ([0-9A-Fa-f]{16})\b", page):
            if int(index) != len(rows):
                raise RuntimeError(f"Expected row {len(rows)}, got {index}")
            rows.append(int(value, 16))
        if len(rows) != min(first + 32, total):
            raise RuntimeError(f"Incomplete trace page at {first}")
    return rows


def read_trace(path):
    lines = path.read_text().splitlines()
    if not 0 < len(lines) <= 512 or any(not re.fullmatch(r"[0-9a-fA-F]{16}", s) for s in lines):
        raise ValueError(f"Expected 1-512 trace words in {path}")
    return [int(s, 16) for s in lines]


def describe(row):
    flags = (row >> 40) & 255
    kind = "VECTOR" if not flags & 8 else ("IDLE", "DATA", "ARG", "OPCODE")[(flags >> 1) & 3]
    pins = f"{flags >> 5:03b}" if flags & 16 else "---"
    return (f"{(row >> 8) & 0xffffff:06X} {'R' if flags & 1 else 'W'} {row & 255:02X} "
            f"{kind:6} {(row >> 32) & 255:02X} {(row >> 48) & 255:02X} {pins} {(row >> 56) & 3:02b}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--port", help="CPU0 UART at 921600 baud")
    source.add_argument("--input", type=Path, help="raw trace from XSim or a previous capture")
    parser.add_argument("--save", type=Path, help="save raw words in XSim format")
    parser.add_argument("--reference", type=Path, help="compare requests with a matching boot.trace")
    args = parser.parse_args()
    if args.port:
        import serial
        with serial.Serial(args.port, 921600, timeout=0.02) as uart:
            rows = capture(uart)
    else:
        rows = read_trace(args.input)
    if args.save:
        args.save.write_text("".join(f"{word:016x}\n" for word in rows))
    print("row guest  R/W   cycle  DMA C037 pins N/I")
    for i, row in enumerate(rows):
        print(f"{i:03d} {describe(row)}")
    if args.reference:
        reference = read_trace(args.reference)
        # Compare address, byte, bank, qualifiers and transfer type. M2 pins,
        # IRQ/NMI and the raw $C037 sample can differ on a real motherboard.
        for i, (board, model) in enumerate(zip(rows, reference)):
            if (board ^ model) & ((1 << 45) - 1):
                print(f"First bus difference at {i}\n  input {describe(board)}\n  model {describe(model)}",
                      file=sys.stderr)
                return 1
        print(f"{min(len(rows), len(reference))} bus records match "
              f"(input {len(rows)}, model {len(reference)})", file=sys.stderr)
        return int(len(rows) != len(reference))
    return 0


if __name__ == "__main__":
    sys.exit(main())
