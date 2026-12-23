"""Build an 800 KiB ProDOS-order IIgs test disk with ca65 and ld65."""
import argparse
from pathlib import Path
import subprocess
from zipfile import ZIP_DEFLATED, ZipFile

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "build/gs_native_check"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    targets = parser.add_mutually_exclusive_group()
    targets.add_argument("--e1watch", action="store_true",
                         help="build the B1 ROM 01 observer instead of the stock IIgs check")
    targets.add_argument("--gsirq", action="store_true",
                         help="build the SCC comparison and native interrupt monitor")
    targets.add_argument("--split", action="store_true",
                         help="build the two-CPU SCC selector test for a B1")
    targets.add_argument("--park", action="store_true",
                         help="vary the byte before the B1 SCC selector write")
    targets.add_argument("--iwm", action="store_true",
                         help="compare native and guest IWM status after a DMA mode write")
    args = parser.parse_args()
    if args.e1watch:
        name = "E1WATCH2"
        source = HERE.parent / "gs_dma_probe/e1watch.a65"
        out = OUT.with_name("gs_e1watch")
    elif args.gsirq:
        name = "GSIRQ"
        source = HERE.parent / "gs_dma_probe/gsirq.a65"
        out = OUT.with_name("gs_irq")
    elif args.iwm:
        name = "IWMSPLIT"
        source = HERE.parent / "gs_dma_probe/iwmsplit.a65"
        out = OUT.with_name("gs_iwm")
    elif args.split or args.park:
        name = "SCCPARK" if args.park else "SCCSPLIT"
        source = HERE.parent / "gs_dma_probe/sccsplit.a65"
        out = OUT.with_name("gs_park" if args.park else "gs_split")
    else:
        name, source, out = "GSCHECK", HERE / "boot.a65", OUT
    out.mkdir(parents=True, exist_ok=True)
    (out / "boot.cfg").write_text(
        "MEMORY { RAM: start=$0800, size=$200, file=%O, fill=yes; }\n"
        "SEGMENTS { CODE: load=RAM, type=ro; }\n")
    defines = ["-D", "PARK_TEST=1"] if args.park else []
    subprocess.run(["ca65", *defines, source, "-o", "boot.o", "-l", "boot.lst"],
                   cwd=out, check=True)
    subprocess.run(["ld65", "-C", "boot.cfg", "boot.o", "-o", "boot.bin"],
                   cwd=out, check=True)
    boot = (out / "boot.bin").read_bytes()
    if len(boot) != 512 or boot[:2] != b"\x01\x78":
        raise ValueError("Expected one boot block starting with SEI")
    disk = bytearray(1600 * 512)
    disk[:512] = boot
    # Empty four-block volume directory and bitmap. The boot block runs
    # without a ProDOS system file or a second read from the boot device.
    for block in range(2, 6):
        if block > 2:
            disk[block * 512] = block - 1
        if block < 5:
            disk[block * 512 + 2] = block + 1
    disk[1028:1029+len(name)] = bytes([0xF0 | len(name)]) + name.encode("ascii")
    disk[1058:1067] = bytes.fromhex("C3 27 0D 00 00 06 00 40 06")
    disk[3072:3272] = b"\x01" + b"\xff" * 199
    image = out / f"{name}.po"
    image.write_bytes(disk)
    print(image)
    if out != OUT:
        return
    with ZipFile(OUT / "GSCHECK-1.zip", "w", ZIP_DEFLATED) as archive:
        archive.writestr("GSCHECK.po", disk)
        archive.write(HERE / "README.txt", "README.txt")


if __name__ == "__main__":
    main()
