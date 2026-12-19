#!/usr/bin/env python3
"""Verify B1 image selection and installation with the production validators."""

import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

import image_manifest as manifest


ROOT = Path(__file__).resolve().parents[1]
CAPABILITY = b"APPLETINI-A3B1-COMPAT-V1"
GOLDEN = b"APPLETINI-MULTIBOOT-GOLDEN-V1"


def image(golden=False, *, product=manifest.PRODUCT_APPLETINI, linked=True, marked_pl=True,
          both_products=False):
    ps = manifest.RECOVERY_MARKER + (GOLDEN if golden else manifest.PRODUCT_MARKER[product])
    if linked:
        ps += CAPABILITY
        if both_products:
            ps += b"-MULTIBOOT"
    ps += b"\x00" * (-len(ps) % 4)
    partitions = [(b"\x00" * 64, 0x10, 0, 0)]
    if not golden:
        partitions.append((
            struct.pack("<5I", 0xffffffff, 0xaa995566, 0x20000000, 0x3001a001,
                        0x41334231 if marked_pl else 0), 0x20, 0, 0
        ))
    partitions.append((ps, 0x10, 0x100000, 0x100000))
    blob = bytearray(0x400)
    struct.pack_into("<10I", blob, 0x20, 0xaa995566, 0x584c4e58, 0, 0,
                     0x400, 64, 0, 0, 64, 0)
    struct.pack_into("<I", blob, 0x48, ~sum(struct.unpack_from("<10I", blob, 0x20)) & 0xffffffff)
    struct.pack_into("<2I", blob, 0x98, 0x100, 0x180)
    struct.pack_into("<4I", blob, 0x100, 1, len(partitions), 0x180 // 4, 0x140 // 4)
    for i, (data, attr, load, entry) in enumerate(partitions):
        words = len(data) // 4
        header = [words, words, words, load, entry, len(blob) // 4, attr, *([0] * 8)]
        struct.pack_into("<16I", blob, 0x180 + 64 * i, *header, ~sum(header) & 0xffffffff)
        blob.extend(data)
    struct.pack_into("<I", blob, 0x180 + 64 * len(partitions) + 60, 0xffffffff)
    role = manifest.ROLE_GOLDEN if golden else manifest.ROLE_FIRMWARE
    flags = manifest.FLAG_RECOVERY_CAPABLE
    if not golden:
        flags |= manifest.FLAG_MULTIBOOT | product
    return blob + manifest.encode_manifest(role, flags, len(blob), zlib.crc32(blob),
                                           version=1 if golden else 2)


HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "multiboot.h"

static unsigned writes;
static uint8_t *change_source_on_erase;
static uint8_t flash[MB_FLASH_SIZE];
static int read_bytes(void *context, uint32_t offset, void *dest, uint32_t size)
{
    memcpy(dest, (const uint8_t *)context + offset, size);
    return 0;
}
static int program(void *context, uint32_t offset, const void *src, uint32_t size)
{
    uint8_t *dest = (uint8_t *)context + offset;
    for (uint32_t i = 0; i < size; ++i)
        dest[i] &= ((const uint8_t *)src)[i];
    ++writes;
    return 0;
}
static int erase(void *context, uint32_t offset, uint32_t size)
{
    memset((uint8_t *)context + offset, 0xff, size);
    if (change_source_on_erase && offset == MB_APPLETINI_OFFSET)
        change_source_on_erase[0x450] ^= 1U;
    ++writes;
    return 0;
}
static uint32_t load(const char *path, uint8_t *dest, uint32_t capacity)
{
    FILE *fp = fopen(path, "rb");
    assert(fp);
    uint32_t size = (uint32_t)fread(dest, 1, capacity, fp);
    assert(fgetc(fp) == EOF && !ferror(fp) && fclose(fp) == 0);
    return size;
}
int main(int argc, char **argv)
{
    mb_flash_t nor = {flash, read_bytes, erase, program, sizeof flash};
    mb_selection_t selection;
    mb_image_t installed;
    uint32_t offset;
    static uint8_t update[MB_MULTITINI_CAPACITY];
    mb_reader_t reader = {update, read_bytes, 0};
    memset(flash, 0xff, sizeof flash);
    if (argc == 3 || argc == 4) {
        char version[32];
        load(argv[1], flash + MB_GOLDEN_OFFSET, MB_GOLDEN_SIZE);
        load(argv[2], flash + MB_APPLETINI_OFFSET, MB_APPLETINI_CAPACITY);
        assert(mb_golden_installed_version(&nor, version, sizeof version, &offset) == MB_OK);
        assert(offset == MB_GOLDEN_OFFSET);
        assert(mb_select(&nor, 0, &selection) == MB_OK &&
               selection.boot_offset == MB_APPLETINI_OFFSET);
        if (argc == 4 && strcmp(argv[3], "legacy") == 0) {
            assert(mb_golden_available_b1(&nor, &offset) == MB_E_UNAVAILABLE);
            assert(mb_select_b1(&nor, &selection) == MB_E_MARKER);
            printf("PASS: A3 accepts released Golden %s and firmware; B1 rejects both\n", version);
        } else {
            assert(mb_golden_available_b1(&nor, &offset) == MB_OK && offset == MB_GOLDEN_OFFSET);
            assert(mb_select_b1(&nor, &selection) == MB_OK &&
                   selection.boot_offset == MB_APPLETINI_OFFSET);
            printf("PASS: A3 and B1 accept candidate Golden %s and firmware\n", version);
            if (argc == 4) {
                reader.size = load(argv[3], update, sizeof update);
                assert(mb_install_b1(&nor, &reader, &installed) == MB_OK &&
                       installed.product == MB_PRODUCT_MULTITINI);
                assert(!memcmp(update, flash + MB_MULTITINI_OFFSET, reader.size));
                assert(mb_select_b1(&nor, &selection) == MB_OK &&
                       selection.product == MB_PRODUCT_APPLETINI);
                assert(mb_set_choice_b1(&nor, MB_PRODUCT_MULTITINI, 1, &offset) == MB_OK &&
                       offset == MB_GOLDEN_OFFSET);
                assert(mb_select_b1(&nor, &selection) == MB_OK &&
                       selection.boot_offset == MB_MULTITINI_OFFSET);
                assert(mb_clear_request(&nor) == MB_OK);
                assert(mb_select_b1(&nor, &selection) == MB_OK &&
                       selection.boot_offset == MB_APPLETINI_OFFSET);
                puts("PASS: actual B1 Multitini package installed, selected once, returned to Appletini");
            }
        }
        return 0;
    }
    assert(argc == 10);
    load(argv[1], flash + MB_GOLDEN_OFFSET, MB_GOLDEN_SIZE);
    load(argv[2], flash + MB_GOLDEN_TRIAL_OFFSET, MB_GOLDEN_SIZE);
    load(argv[3], flash + MB_APPLETINI_OFFSET, MB_APPLETINI_CAPACITY);
    load(argv[5], flash + MB_MULTITINI_OFFSET, MB_MULTITINI_CAPACITY);
    assert(mb_golden_available(&nor, &offset) == MB_OK && offset == MB_GOLDEN_OFFSET);
    assert(mb_golden_available_b1(&nor, &offset) == MB_OK && offset == MB_GOLDEN_TRIAL_OFFSET);
    assert(mb_select(&nor, 0, &selection) == MB_OK && selection.product == MB_PRODUCT_APPLETINI);
    assert(mb_select_b1(&nor, &selection) == MB_E_MARKER);
    assert(!writes);
    for (int i = 3; i <= 5; ++i) {
        reader.size = load(argv[i], update, sizeof update);
        assert(mb_install_b1(&nor, &reader, &installed) != MB_OK);
        assert(!writes);
    }
    reader.size = load(argv[6], update, sizeof update);
    assert(mb_install_b1(&nor, &reader, &installed) == MB_OK);
    /* Same pending SD file on two further boots after a rename failure. */
    unsigned programmed = writes;
    assert(mb_install_b1(&nor, &reader, &installed) == MB_OK && writes == programmed);
    assert(mb_install_b1(&nor, &reader, &installed) == MB_OK && writes == programmed);
    flash[MB_APPLETINI_OFFSET + 0x450] ^= 1U;
    assert(mb_install_b1(&nor, &reader, &installed) == MB_OK && writes > programmed);
    assert(mb_set_default(&nor, MB_PRODUCT_MULTITINI) == MB_OK);
    assert(mb_set_request(&nor, MB_PRODUCT_MULTITINI) == MB_OK);
    assert(mb_select(&nor, 0, &selection) == MB_OK && selection.product == MB_PRODUCT_MULTITINI);
    assert(mb_select_b1(&nor, &selection) == MB_OK && selection.boot_offset == MB_APPLETINI_OFFSET);
    unsigned before = writes;
    reader.size = load(argv[8], update, sizeof update);
    assert(mb_install_b1(&nor, &reader, &installed) == MB_E_MARKER && writes == before);
    reader.size = load(argv[7], update, sizeof update);
    assert(mb_install_b1(&nor, &reader, &installed) == MB_OK);
    before = writes;
    assert(mb_set_choice_b1(&nor, MB_PRODUCT_MULTITINI, 1, &offset) == MB_E_UNAVAILABLE);
    assert(offset == UINT32_MAX && writes == before);
    load(argv[9], flash + MB_GOLDEN_TRIAL_OFFSET, MB_GOLDEN_SIZE);
    assert(mb_set_choice_b1(&nor, MB_PRODUCT_MULTITINI, 1, &offset) == MB_OK &&
           offset == MB_GOLDEN_TRIAL_OFFSET);
    assert(mb_select_b1(&nor, &selection) == MB_OK && selection.boot_offset == MB_MULTITINI_OFFSET);
    reader.size = load(argv[2], update, sizeof update);
    assert(mb_select_b1_recovery(&nor, &reader, &selection) == MB_OK &&
           selection.boot_offset == MB_APPLETINI_OFFSET);
    /* Only the qualified MultiTini slot remains during this simulated repair. */
    flash[MB_APPLETINI_OFFSET + 0x450] ^= 1U;
    assert(mb_select_b1_recovery(&nor, &reader, &selection) != MB_OK);
    reader.size = load(argv[9], update, sizeof update);
    assert(mb_select_b1_recovery(&nor, &reader, &selection) == MB_OK &&
           selection.boot_offset == MB_MULTITINI_OFFSET);
    flash[MB_APPLETINI_OFFSET + 0x450] ^= 1U;
    assert(mb_set_choice_b1(&nor, MB_PRODUCT_MULTITINI, 0, NULL) == MB_OK);
    assert(mb_set_choice_b1(&nor, MB_PRODUCT_APPLETINI, 1, &offset) == MB_OK);
    assert(mb_select_b1(&nor, &selection) == MB_OK && selection.boot_offset == MB_APPLETINI_OFFSET);
    assert(mb_clear_request(&nor) == MB_OK);
    assert(mb_select_b1(&nor, &selection) == MB_OK && selection.boot_offset == MB_MULTITINI_OFFSET);
    flash[MB_MULTITINI_OFFSET + 0x450] ^= 1U;
    assert(mb_select_b1(&nor, &selection) == MB_OK && selection.boot_offset == MB_APPLETINI_OFFSET);
    before = writes;
    assert(mb_set_choice_b1(&nor, MB_PRODUCT_MULTITINI, 1, &offset) != MB_OK && writes == before);
    reader.size = load(argv[6], update, sizeof update);
    flash[MB_APPLETINI_OFFSET + 0x450] ^= 1U;
    change_source_on_erase = update;
    assert(mb_install_b1(&nor, &reader, &installed) == MB_E_VERIFY);
    assert(!memcmp(flash + MB_APPLETINI_OFFSET + 0x24, "\xff\xff\xff\xff", 4));
    assert(mb_select_b1(&nor, &selection) != MB_OK);
    puts("PASS: B1 requires compatible Golden, frontend and PL; A3 can still select legacy paths");
    return 0;
}
"""

STRAPS = r"""
#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#define COMMON_H
#define REG_READ(address) read_reg(address)
#define REG_WRITE(address, value) write_reg(address, value)
static uint32_t read_reg(uint32_t address);
static void write_reg(uint32_t address, uint32_t value);
#include "board_revision.c"

static uint32_t direction, output_enable, mio16, mio17, gpio[2], board_status;
static unsigned samples;
static int ack_park;
static int ack_publish = 1;
static uint32_t read_reg(uint32_t address)
{
    switch (address) {
    case GPIO_OEN_0: return output_enable;
    case GPIO_DIRM_0: return direction;
    case SLCR_MIO_PIN_16: return mio16;
    case SLCR_MIO_PIN_17: return mio17;
    case GPIO_DATA_RO_0: return gpio[samples++ % 2] << GPIO_BOARD_SHIFT;
    case BOARD_CTRL_REG: return board_status;
    default: assert(!"unexpected register read"); return 0;
    }
}
static void write_reg(uint32_t address, uint32_t value)
{
    switch (address) {
    case GPIO_OEN_0: output_enable = value; break;
    case GPIO_DIRM_0: direction = value; break;
    case SLCR_MIO_PIN_16: mio16 = value; break;
    case SLCR_MIO_PIN_17: mio17 = value; break;
    case SLCR_UNLOCK: assert(value == 0xDF0D); break;
    case SLCR_LOCK: assert(value == 0x767B); break;
    case BOARD_CTRL_REG:
        assert((value & BOARD_CTRL_KEY_MASK) == BOARD_CTRL_KEY);
        if (value & BOARD_CTRL_PARK) {
            if (ack_park) board_status |= BOARD_CTRL_PARK;
        } else {
            const uint32_t raw = value & 3U;
            assert(value & BOARD_CTRL_VALID);
            if (ack_publish)
                board_status = BOARD_CTRL_KEY | raw |
                    ((raw == 0 || raw == 3) ? BOARD_CTRL_VALID : 0U);
        }
        break;
    default: assert(!"unexpected register write");
    }
}
void usleep(unsigned useconds)
{
    assert(useconds == 100U || useconds == BOARD_CTRL_POLL_US);
}
int main(void)
{
    for (uint32_t raw = 0; raw < 4; ++raw) {
        int valid = raw == 0 || raw == 3;
        gpio[0] = gpio[1] = raw;
        samples = 0;
        direction = output_enable = UINT32_MAX;
        mio16 = mio17 = 0x6fe;
        board_status = BOARD_CTRL_KEY | 2U;
        assert(board_revision_read() == (board_revision_t)raw);
        assert(samples == 2);
        assert(direction == (UINT32_MAX & ~GPIO_BOARD_MASK));
        assert(output_enable == direction);
        assert(mio16 == 0x1601 && mio17 == 0x1601);
        assert(board_revision_publish() == (valid ? 0 : -1));
        assert((board_status & 3U) == raw);
        assert(!!(board_status & BOARD_CTRL_VALID) == valid);
    }
    gpio[0] = BOARD_REV_B1;
    gpio[1] = BOARD_REV_A3;
    assert(board_revision_read() == BOARD_REV_UNKNOWN_10);
    ack_park = 1;
    assert(board_revision_publish() == -1 && (board_status & BOARD_CTRL_PARK));
    ack_park = 0;
    board_status &= ~BOARD_CTRL_PARK;
    assert(board_revision_park_bus() == -1);
    gpio[0] = gpio[1] = BOARD_REV_B1;
    assert(board_revision_read() == BOARD_REV_B1);
    board_status = BOARD_CTRL_KEY | 2U;
    ack_park = 1;
    ack_publish = 0;
    assert(board_revision_publish() == -1 && (board_status & BOARD_CTRL_PARK));
    puts("PASS: PS strap GPIO, mixed/unstable ID rejection, stale handoff, publish/park timeout");
    return 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--images", nargs=2, type=Path, metavar=("BOOT.BIN", "FIRMWARE.BIN"),
                        help="also check actual packages with the production validators")
    parser.add_argument("--legacy-images", nargs=2, type=Path, metavar=("BOOT.BIN", "FIRMWARE.BIN"),
                        help="also verify A3 accepts and B1 rejects a published A3-only release")
    parser.add_argument("--multitini", type=Path, help="test installing and switching this package with --images")
    args = parser.parse_args()
    if args.multitini and not args.images:
        parser.error("--multitini requires --images")
    compiler = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        raise RuntimeError("Run with GCC or Clang on PATH")
    with tempfile.TemporaryDirectory(prefix="appletini-a3b1-") as tmp:
        work = Path(tmp)
        harness = work / "boot.c"
        binary = work / "boot.exe"
        harness.write_text(HARNESS)
        images = [image(golden=True, linked=False), image(golden=True),
                  image(marked_pl=False), image(linked=False),
                  image(product=manifest.PRODUCT_MULTITINI, linked=False), image(),
                  image(product=manifest.PRODUCT_MULTITINI),
                  image(product=manifest.PRODUCT_MULTITINI, marked_pl=False),
                  image(golden=True, both_products=True)]
        paths = []
        for i, contents in enumerate(images):
            path = work / f"{i}.bin"
            path.write_bytes(contents)
            paths.append(path)
        lib = ROOT / "ps_sources/lib"
        subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-I", str(lib), str(harness), str(lib / "multiboot.c"),
                        str(lib / "crc32.c"), "-o", str(binary)], check=True)
        subprocess.run([str(binary), *map(str, paths)], check=True)
        if args.images:
            subprocess.run([str(binary), *map(str, args.images),
                            *([str(args.multitini)] if args.multitini else [])], check=True)
        if args.legacy_images:
            subprocess.run([str(binary), *map(str, args.legacy_images), "legacy"], check=True)
        harness.write_text(STRAPS)
        (work / "sleep.h").write_text("void usleep(unsigned useconds);\n")
        subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-I", str(work), "-I", str(lib), str(harness),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
