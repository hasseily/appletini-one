"""Read the IIgs boot trace or decode an XSim boot.trace file."""
import argparse
from pathlib import Path
import re
import sys


def describe_fault(word):
    flags = word >> 24
    path = "disk" if flags & 64 else "normal"
    direction = "R" if flags & 32 else "W"
    reasons = ("wrong R/W", "wrong address", "invalid at sample", "missing tick", "invalid at completion")
    cause = ", ".join(reason for i, reason in enumerate(reasons) if flags & (1 << i))
    return f"Error 3 at {word & 0xffffff:06X} {direction} ({path}) {cause}"


def capture(uart, save=None):
    from smartport_timing_board import serial_command

    rows = []
    total = base = state = None
    while total is None or len(rows) < total:
        first = len(rows)
        page = serial_command(uart, f"dma gs boot trace {first}", timeout=0.4)
        if "GS trace still rolling" in page:
            raise RuntimeError("Trace still rolling. Wait for a trigger or guest stop.")
        # Dev49 and older pages have no boot number or C068 record.
        label = re.search(r"GS boot=\d+ 00/C068 R=(?:[0-9A-F]{2}|--) W=(?:[0-9A-F]{2}|--)", page)
        current = label[0] if label else None
        if "GS boot changed" in page or (first and current != state):
            raise RuntimeError("GS boot changed during readout")
        state = current
        header = re.search(r"GS trace count=(\d+)", page)
        if not header:
            raise RuntimeError(f"No trace header at row {first}. Check the port and firmware.")
        count = int(header[1])
        info = re.search(r"skip=(\d+) fault=([0-9A-Fa-f]{8})", page)
        if first and (info[1] if info else None) != base:
            raise RuntimeError("The trace start changed during readout")
        if not first and info:
            base = info[1]
            print(f"Trace starts at completion {base}", file=sys.stderr)
            fault = int(info[2], 16)
            if fault & 0x80000000:
                print(describe_fault(fault), file=sys.stderr)
        if not 0 < count <= 512 or (total is not None and count != total):
            raise RuntimeError(f"Empty or changing trace ({count} rows). Read after boot stops or fills it.")
        total = count
        for index, value in re.findall(r"GT (\d+) ([0-9A-Fa-f]{16})\b", page):
            if int(index) != len(rows):
                raise RuntimeError(f"Expected row {len(rows)}, got {index}")
            rows.append(int(value, 16))
        if len(rows) != min(first + 32, total):
            raise RuntimeError(f"Incomplete trace page at {first}")
    if state:
        print(state, file=sys.stderr)
    if save:
        prefix = f"# {state}\n" if state else ""
        save.write_text(prefix + "".join(f"{word:016x}\n" for word in rows))
    return rows


def read_trace(path):
    lines = path.read_text().splitlines()
    if lines and lines[0].startswith("# GS boot="):
        print(lines.pop(0)[2:], file=sys.stderr)
    if not 0 < len(lines) <= 512 or any(not re.fullmatch(r"[0-9a-fA-F]{16}", s) for s in lines):
        raise ValueError(f"Expected 1-512 trace words in {path}")
    return [int(s, 16) for s in lines]


def describe(row):
    flags = (row >> 40) & 255
    kind = "VECTOR" if not flags & 8 else ("IDLE", "DATA", "ARG", "OPCODE")[(flags >> 1) & 3]
    pins = f"{flags >> 5:03b}" if flags & 16 else "---"
    marker = " TRIGGER" if row & (1 << 58) else ""
    return (f"{(row >> 8) & 0xffffff:06X} {'R' if flags & 1 else 'W'} {row & 255:02X} "
            f"{kind:6} {(row >> 32) & 255:02X} {(row >> 48) & 255:02X} {pins} {(row >> 56) & 3:02b}{marker}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--port", help="CPU0 UART at 921600 baud")
    source.add_argument("--input", type=Path, help="raw trace from XSim or a previous capture")
    parser.add_argument("--save", type=Path, help="save UART trace words and the boot header if available")
    parser.add_argument("--reference", type=Path, help="compare requests with a matching boot.trace")
    args = parser.parse_args()
    if args.port:
        import serial
        with serial.Serial(args.port, 921600, timeout=0.02) as uart:
            rows = capture(uart, args.save)
    else:
        rows = read_trace(args.input)
        if args.save:
            args.save.write_text(args.input.read_text())
    print("row guest  R/W   cycle  DMA C037 pins N/I")
    for i, row in enumerate(rows):
        print(f"{i:03d} {describe(row)}")
    if args.reference:
        reference = read_trace(args.reference)
        # A yield can change the parked bank and whether the controller
        # went to the bus. Compare the guest request and result first.
        guest_mask = (15 << 40) | 0xffffffff
        for i, (board, model) in enumerate(zip(rows, reference)):
            diff = (board ^ model) & guest_mask
            if diff:
                print(f"First guest difference at {i}\n  input {describe(board)}\n  model {describe(model)}",
                      file=sys.stderr)
                address = (board >> 8) & 0xffffff
                if (diff == 8 and board & (1 << 40) and address >> 16 in (0, 1, 0xe0, 0xe1)
                        and address & 0xffff in (0xc022, 0xc033)):
                    print("D3 only on a VGC read. Check the native latch masks.", file=sys.stderr)
                return 1
        print(f"{min(len(rows), len(reference))} guest records match "
              f"(input {len(rows)}, model {len(reference)})", file=sys.stderr)
        return int(len(rows) != len(reference))
    return 0


if __name__ == "__main__":
    sys.exit(main())
