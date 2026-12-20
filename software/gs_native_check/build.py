"""Build an 800 KiB ProDOS-order IIgs test disk with ca65 and ld65."""
from pathlib import Path
import subprocess
from zipfile import ZIP_DEFLATED, ZipFile

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "build/gs_native_check"


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "boot.cfg").write_text(
        "MEMORY { RAM: start=$0800, size=$200, file=%O, fill=yes; }\n"
        "SEGMENTS { CODE: load=RAM, type=ro; }\n")
    subprocess.run(["ca65", HERE / "boot.a65", "-o", "boot.o", "-l", "boot.lst"],
                   cwd=OUT, check=True)
    subprocess.run(["ld65", "-C", "boot.cfg", "boot.o", "-o", "boot.bin"],
                   cwd=OUT, check=True)
    boot = (OUT / "boot.bin").read_bytes()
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
    disk[1028:1036] = b"\xf7GSCHECK"
    disk[1058:1067] = bytes.fromhex("C3 27 0D 00 00 06 00 40 06")
    disk[3072:3272] = b"\x01" + b"\xff" * 199
    (OUT / "GSCHECK.po").write_bytes(disk)
    with ZipFile(OUT / "GSCHECK-1.zip", "w", ZIP_DEFLATED) as archive:
        archive.writestr("GSCHECK.po", disk)
        archive.write(HERE / "README.txt", "README.txt")


if __name__ == "__main__":
    main()
