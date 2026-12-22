"""Read GSIRQ samples or locate guest interrupt reads in a raw B1 SDD capture."""

import argparse
from pathlib import Path
import struct


# The slot exposes only the low 16 bits. Require both marker reads and
# the full sequence so a guest interrupt or an SDD gap cannot match.
NATIVE = (0xBFD0, 0x10, 0x11, 0x12, 0x13, 0x28, 0x29, 0x2A, 0x2B, 0xBFD1)
# The frozen Finder guest fetched only three bytes (JSR instead of JML).
# Match the observed parking reads between bytes, never assume the bank.
GUEST = (0x10, 0xBFD2, 0x11, 0xBFD2, 0x12)


def samples(raw, pattern):
    data = bytearray()
    for index, (record,) in enumerate(struct.iter_unpack("<Q", raw)):
        address = record & 0xFFFF
        if record >> 61 != 3 or not record & (1 << 16):
            data.clear()
            continue
        if address != pattern[len(data)]:
            data.clear()
            if address != pattern[0]:
                continue
        data.append((record >> 20) & 0xFF)
        if len(data) == len(pattern):
            yield index + 1 - len(pattern), bytes(data)
            data.clear()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--guest", action="store_true",
                        help="look for the guest's first three bytes with BFD2 between reads")
    parser.add_argument("--next-byte", type=lambda s: int(s, 0), default=0,
                        help="producer offset in bytes for a full, wrapped ring")
    args = parser.parse_args()
    raw = args.capture.read_bytes()
    pos = args.next_byte
    if len(raw) % 8 or pos % 8 or not 0 <= pos < len(raw):
        parser.error("expected complete 8-byte records and an aligned offset in the capture")
    previous = None
    count = 0
    pattern = GUEST if args.guest else NATIVE
    label = "guest candidates" if args.guest else "GSIRQ samples"
    for index, burst in samples(raw[pos:] + raw[:pos], pattern):
        data = burst[::2] if args.guest else burst[1:-1]
        count += 1
        if data != previous:
            if args.guest:
                print(f"record {index:6d}   ??/0010 {data.hex(' ').upper()}")
            else:
                print(f"record {index:6d}   E1/0010 {data[:4].hex(' ').upper()}   "
                      f"E1/0028 {data[4:].hex(' ').upper()}")
            previous = data
    if not count:
        raise SystemExit(f"No complete {label}")
    print(f"{count} complete {label}")


if __name__ == "__main__":
    main()
