"""Read the ROM 01 E1WATCH log over CPU0 UART while the guest is stopped."""
import argparse
from functools import reduce
from operator import xor
import re

from smartport_timing_board import serial_command


def read_block(uart, start, size):
    reply = serial_command(uart, f"dma gs read 0x{start:04X} {size}", timeout=0.4)
    samples = re.findall(r"([0-9A-F]{4}): ([0-9A-F]{2})  m2sel_n=0 m2b0=0", reply)
    if [int(addr, 16) for addr, _ in samples] != list(range(start, start + size)):
        raise RuntimeError(f"Incomplete or unexpected bank E0 read at {start:04X}\n{reply}")
    return bytes(int(data, 16) for _, data in samples)


def read_log(uart):
    status = serial_command(uart, "dma gs boot status", timeout=0.4)
    if "GS boot state=0 run=0 " not in status:
        raise RuntimeError("Check the port and stop the guest before reading the native log.")
    header = read_block(uart, 0xBE00, 9)
    width = {b"E1WATCH1": 1, b"E1WATCH2": 2}.get(header[:8])
    if not width or header[8] * width > 64 or (width == 2 and not header[8]):
        raise RuntimeError(f"Invalid E1WATCH header {header.hex()}")
    count = header[8] * width
    if not count:
        return []
    columns = [b"".join(read_block(uart, base + i, min(32, count - i))
                        for i in range(0, count, 32))
               for base in range(0xBC00, 0xBE00, 64)]
    if read_block(uart, 0xBE00, 9) != header:
        raise RuntimeError("The log changed during readout. Read it again.")
    rows = [tuple(int.from_bytes(col[j:j+width], "little") for col in columns)
            for j in range(0, count, width)]
    for i, row in enumerate(rows):
        bad_bank = width == 1 and (row[0] == 0xE0 or (i == 0 and row[0] != 0xFE))
        if reduce(xor, row) != i * width or bad_bank or (width == 2 and not i and row[6]):
            raise RuntimeError(f"Invalid sample {i}. Read the log again before resetting.")
    return [b"".join(value.to_bytes(width, "little") for value in row) for row in rows]


def main():
    import serial
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="CPU0 UART at 921600 baud")
    args = parser.parse_args()
    with serial.Serial(args.port, 921600, timeout=0.02) as uart:
        rows = read_log(uart)
    if not rows:
        print("E1WATCH ready. No FE handback recorded.")
        return
    if len(rows[0]) == 16:
        print("E1WATCH 2")
        print("sample  E1/0000  E1/0010      E1/006C      E1/0136")
        for row in rows:
            seq = int.from_bytes(row[12:14], "little")
            print(f"{seq:6}  {row[:2].hex(' ')}    {row[2:6].hex(' ')}  "
                  f"{row[6:10].hex(' ')}  {row[10:12].hex(' ')}")
        return
    print(" #  C037  E1/0000  E1/0010")
    for i, row in enumerate(rows):
        print(f"{i:2}   {row[0]:02X}   {bytes(row[1:3]).hex(' ')}    {bytes(row[3:7]).hex(' ')}")


if __name__ == "__main__":
    main()
