#!/usr/bin/env python3
"""Boot a private copy of a GS/OS ProDOS-order disk in KEGS 1.38 (Linux/WSL)."""

import argparse
from collections import Counter
import hashlib
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
from zipfile import ZipFile

from test_smartport_service import REPO_ROOT, SMARTPORT_C, command_source


def dma_sources(root):
    files = ["globals.sv", "apple/linear_text_overlay_card.sv", "apple/smartport_card.sv",
             "apple/apple_gs_smartport_dma.sv", "apple/apple_gs_fast_ram.sv",
             "sim/smartport_kegs_dma.sv"]
    paths = []
    for name in files:
        source = REPO_ROOT / "hdl" / name
        # Verilator 5.020 rejects default values on inputs. The wrapper
        # connects each input explicitly, so these defaults are unused.
        text = re.sub(r"(?m)^(\s*input +logic\b[^\n=]*?)\s*=\s*\d+'[bdh]\w+,", r"\1,",
                      source.read_text())
        (root / source.name).write_text(text)
        paths.append(source.name)
    for page in ("c700", "c800"):
        source = REPO_ROOT / "hdl/apple" / f"smartport_a2retronet_style_{page}.mem"
        shutil.copyfile(source, root / source.name)
    return paths


def build(root, archive, dma):
    # Compile a temporary copy. Replace slot 7 with bus accesses and make
    # accidental use of any KEGS high-level disk entry fail the test.
    with ZipFile(archive) as z:
        for name in z.namelist():
            path = Path(name)
            if (path.parent.as_posix() == "kegs.1.38/src" and
                    (path.suffix in (".c", ".h") or path.name == "ldvars")):
                (root / path.name).write_bytes(z.read(name))

    def patch(file, old, new):
        path = root / file
        text = path.read_text(encoding="latin1")
        if text.count(old) != 1:
            raise ValueError(f"Expected KEGS 1.38 in {file} at {old!r}")
        path.write_text(text.replace(old, new), encoding="latin1")

    patch("moremem.c", "if(j == 0xc4)", "if(j == 0xc4 || j == 0xc7)")
    patch("moremem.c", "/* IO space */", """
    extern int slot_read(unsigned);
    if (!(g_c068_statereg & 1) && (g_c02d_int_crom & 0x80) &&
        (loc < 0x800 || !(g_c068_statereg & 0x400))) {
        int data = slot_read(0xc000 | loc);
        if (data >= 0) return data;
    }
    """)
    patch("moremem.c", "val = val & 0xff;\n\tswitch((loc >> 8) & 0xf)",
          """val = val & 0xff;
    extern void slot_write(unsigned, unsigned);
    slot_write(loc & 0xffff, val);
    switch((loc >> 8) & 0xf)""")
    for entry in ("c700", "c70a", "c70d"):
        patch("sim65816.c", f"do_{entry}(arg);", "abort();")

    fixtures = REPO_ROOT / "scripts/fixtures"
    for filename in ("smartport_kegs.c", "smartport_host.h"):
        shutil.copyfile(fixtures / filename, root / filename)
    (root / "commands.h").write_text(command_source())
    (root / "Makefile").write_text(
        "include ldvars\n"
        "CFLAGS=-O2 -I. -ffunction-sections -fdata-sections\n"
        "objects: $(OBJECTS) compile_time.o smartport_kegs.o\n"
        "head: $(OBJECTS) compile_time.o smartport_kegs.o\n"
        "\tgcc -Wl,--gc-sections $^ -lm -o head\n")
    flags = f'-I"{SMARTPORT_C.parent}"' + (" -DSP_DMA_RTL" if dma else "")
    subprocess.run(["make", "-s", "-j8", f"CPPFLAGS={flags}", "objects" if dma else "head"],
                   cwd=root, check=True)
    if dma:
        adapter = fixtures / "smartport_kegs_dma.cpp"
        shutil.copyfile(adapter, root / adapter.name)
        objects = " ".join(str(p) for p in root.glob("*.o"))
        subprocess.run(["verilator", "--cc", "--exe", "--build", "-j", "6", "--assert",
                        "-Wno-PINMISSING", "-Wno-WIDTH", "-Wno-CMPCONST", "--top-module", "smartport_kegs_dma",
                        *dma_sources(root), adapter.name, "-LDFLAGS", objects + " -lm",
                        "-o", "../head"], cwd=root, check=True)


def prepare(root, args):
    shutil.copyfile(args.rom, root / "ROM")
    disk = args.disk.read_bytes()
    if disk[:4] == b"2IMG":
        if int.from_bytes(disk[12:16], "little") != 1:
            raise ValueError("Expected ProDOS block order")
        start = int.from_bytes(disk[24:28], "little")
        disk = disk[start:start + 512 * int.from_bytes(disk[20:24], "little")]
    if not disk or len(disk) % 512:
        raise ValueError("Expected a ProDOS-order hard disk")
    (root / "seed.po").write_bytes(disk)
    firmware = bytearray()
    for addr, size in (("c700", 256), ("c800", 2048)):
        path = REPO_ROOT / f"hdl/apple/smartport_a2retronet_style_{addr}.mem"
        page = bytes.fromhex(path.read_text())
        if len(page) != size:
            raise ValueError(f"Wrong ROM length for {addr}")
        firmware.extend(page)
    (root / "slot.bin").write_bytes(firmware)
    print("C700 + C800 SHA256", hashlib.sha256(firmware).hexdigest(), flush=True)


def run(root, args, mode):
    env = dict(os.environ, SP_MODE=mode)
    out = args.out / mode if args.dma else args.out
    (root / "config.kegs").write_text("g_mem_size_exp = 0x7e0000\n")
    shutil.copyfile(root / "seed.po", root / "disk.po")
    out.mkdir(parents=True, exist_ok=True)
    with (out / "probe.log").open("wb") as log:
        subprocess.run(["./head", "probe"], cwd=root, env=env, timeout=20, stdout=log, check=True)
    print("PASS extended ROM boundary and error tests", flush=True)
    with (out / "boot.log").open("wb") as log:
        try:
            subprocess.run(["./head", "-audio", "0"], cwd=root, env=env, timeout=180,
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        finally:
            for file in ("trace.txt", "screen.bin", "dma.txt"):
                if (root / file).exists():
                    shutil.copyfile(root / file, out / file)

    verify_boot(out, mode, args.expect_screen, args.expect_dma_reads)


def verify_boot(out, mode, expect_screen, expect_dma_reads=None):
    counts = Counter()
    requested = Counter()
    banked = 0
    for line in (out / "trace.txt").read_text().splitlines():
        _, family, request, status, length = line.split()
        frame = bytes.fromhex(request)
        cmd = frame[0]
        # Include standard and ProDOS transfers in the comparison so a
        # repeated low address cannot conceal a missing extended read.
        if status == "00" and cmd in (1, 2, 0x41, 0x42):
            offset = 2 if family == "01" else 3
            size = 3 if cmd >= 0x40 else 2
            address = int.from_bytes(frame[offset:offset+size], "little")
            requested["R" if cmd & 1 else "W", address] += 1
        if family != "02" or status != "00":
            continue
        counts[cmd] += 1
        if cmd == 0x41:
            if int(length) != 513:
                raise RuntimeError(f"Short extended read response {line}")
            banked += frame[5] != 0
    print(mode, "successful SmartPort calls", {f"{k:02X}": v for k, v in sorted(counts.items())})
    print("Extended reads above bank zero", banked)
    if not banked or not counts[0x40] or not counts[0x42]:
        raise RuntimeError("Expected extended status, banked reads and writes. Check the boot log and screen.")
    if mode != "cpu":
        copies = Counter()
        crossings = retries = aux_reads = 0
        for line in (out / "dma.txt").read_text().splitlines():
            direction, address, success, steps, lines = line.split()
            address = int(address, 16)
            if success != "1":
                retries += 1
                continue
            private_ram = mode == "private" and address >= 0x020000
            if steps != "512" or (int(lines) > 0) != private_ram:
                raise RuntimeError(f"Unexpected {mode} transfer {line}")
            copies[direction, address] += 1
            aux_reads += direction == "R" and address >> 16 == 1
            crossings += (address & 0xffff) > 0xfe00
        print(mode, "bank $01 DMA reads", aux_reads,
              "crossings", crossings, "CPU retries", retries, flush=True)
        if expect_dma_reads is not None:
            if counts[0x41] != expect_dma_reads or retries or copies != requested:
                raise RuntimeError(f"Expected {expect_dma_reads} extended reads and full DMA coverage. "
                                   f"Missing {requested - copies}, extra {copies - requested}")
            print(mode, "completed extended DMA reads", counts[0x41])
        else:
            # Allow CPU-only buffers while requiring the safe banked requests
            # to complete through DMA in this 8 MiB configuration.
            aux_limit = 0x01be00 if mode == "native" else 0x01bde0
            expected = Counter({(op, addr): n for (op, addr), n in requested.items()
                                if 0x010200 <= addr <= aux_limit or 0x020000 <= addr <= 0x7ffe00})
            banked_copies = Counter({k: n for k, n in copies.items() if k[1] >= 0x010000})
            if not any(op == "R" and addr >= 0x020000 for op, addr in copies) or banked_copies != expected:
                raise RuntimeError("DMA directions and addresses differ from the banked requests")
    screen = hashlib.sha256((out / "screen.bin").read_bytes()).hexdigest()
    print("Final SHR screen SHA256", screen)
    if expect_screen and screen != expect_screen.lower():
        raise RuntimeError("The final screen differs from the expected Finder desktop")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("kegs", "rom", "disk", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--expect-screen", help="SHA256 of the expected final 32 KiB SHR screen")
    parser.add_argument("--dma", action="store_true", help="also build the card and DMA RTL with Verilator")
    parser.add_argument("--expect-dma-reads", type=int,
                        help="require this many extended reads and DMA for every block transfer")
    options = parser.parse_args()
    if options.expect_dma_reads is not None and not options.dma:
        parser.error("--expect-dma-reads requires --dma")
    with tempfile.TemporaryDirectory(prefix="smartport_gsos_") as work:
        build(Path(work), options.kegs, options.dma)
        prepare(Path(work), options)
        for variant in (("native", "vtw", "private") if options.dma else ("cpu",)):
            run(Path(work), options, variant)
