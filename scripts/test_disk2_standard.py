#!/usr/bin/env python3
"""Regression tests for Appletini Disk II DSK/PO/NIB handling.

These are host-side tests for the standard Disk II image contract implemented
by ps_sources/frontend/disk2_service.c. AppleWin's DiskImageHelper is the
behavioral reference for the DOS/ProDOS sector orders, 6-and-2 encoding,
generated track layout, and raw .nib passthrough sizing.

Run with:

    python scripts/test_disk2_standard.py
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
DISK2_SERVICE_C = REPO_ROOT / "ps_sources" / "frontend" / "disk2_service.c"
DISK2_SERVICE_H = REPO_ROOT / "ps_sources" / "frontend" / "disk2_service.h"
DISK2_CARD_SV = REPO_ROOT / "hdl" / "apple" / "disk2_card.sv"
DISK2_SOUND_PLAYER_SV = REPO_ROOT / "hdl" / "apple" / "disk2_sound_player.sv"
BUILD_DISK2_SOUND_ASSETS_PY = REPO_ROOT / "scripts" / "build_disk2_sound_assets.py"
DISK2_SOUND_PKG_SV = REPO_ROOT / "hdl" / "apple" / "disk2_sound_pkg.sv"
APPLE_TOP_SV = REPO_ROOT / "hdl" / "apple" / "apple_top.sv"
CARD_CONTROL_REGS_H = REPO_ROOT / "ps_sources" / "frontend" / "card_control_regs.h"
CONFIG_MENU_H = REPO_ROOT / "ps_sources" / "frontend" / "config_menu.h"
CONFIG_MENU_C = REPO_ROOT / "ps_sources" / "frontend" / "config_menu.c"
CONFIG_MENU_HELP_C = REPO_ROOT / "ps_sources" / "frontend" / "config_menu_help.c"
CONFIG_MENU_DEVICE_TABS_C = REPO_ROOT / "ps_sources" / "frontend" / "config_menu_device_tabs.c"
FRONTEND_MAIN_C = REPO_ROOT / "ps_sources" / "frontend" / "main.c"
UART_CONTROL_C = REPO_ROOT / "ps_sources" / "frontend" / "uart_control.c"

SECTOR_BYTES = 256
SECTORS_PER_TRACK = 16
TRACK_DENIBBLIZED_SIZE = SECTOR_BYTES * SECTORS_PER_TRACK
NIB_TRACK_BYTES = 0x1A00
GENERATED_TRACK_BYTES = 6384
TRACK_STREAM_BYTES = 8192
TRACK_COUNT = 35
DEFAULT_VOLUME = 0xFE

DOS_ORDER = [0x00, 0x07, 0x0E, 0x06, 0x0D, 0x05, 0x0C, 0x04,
             0x0B, 0x03, 0x0A, 0x02, 0x09, 0x01, 0x08, 0x0F]
PRODOS_ORDER = [0x00, 0x08, 0x01, 0x09, 0x02, 0x0A, 0x03, 0x0B,
                0x04, 0x0C, 0x05, 0x0D, 0x06, 0x0E, 0x07, 0x0F]

GCR_6AND2 = [
    0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6,
    0xA7, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB2, 0xB3,
    0xB4, 0xB5, 0xB6, 0xB7, 0xB9, 0xBA, 0xBB, 0xBC,
    0xBD, 0xBE, 0xBF, 0xCB, 0xCD, 0xCE, 0xCF, 0xD3,
    0xD6, 0xD7, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE,
    0xDF, 0xE5, 0xE6, 0xE7, 0xE9, 0xEA, 0xEB, 0xEC,
    0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6,
    0xF7, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF,
]
GCR_DECODE = {value: index << 2 for index, value in enumerate(GCR_6AND2)}


class TestFailure(Exception):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise TestFailure(message)


def u8(value: int) -> int:
    return value & 0xFF


def disk_order(is_prodos: bool) -> list[int]:
    return PRODOS_ORDER if is_prodos else DOS_ORDER


def physical_to_file_sector(physical_sector: int, is_prodos: bool) -> int:
    if physical_sector == 15:
        return 15
    return (physical_sector * (8 if is_prodos else 7)) % 15


def code44(value: int) -> bytes:
    return bytes((((value >> 1) & 0x55) | 0xAA, (value & 0x55) | 0xAA))


def decode44_pair(data: bytes | bytearray, pos: int) -> int:
    return u8(((data[pos] & 0x55) << 1) | (data[pos + 1] & 0x55))


def encode_6and2(sector: bytes | bytearray) -> bytes:
    require(len(sector) == SECTOR_BYTES, "sector must be 256 bytes")
    raw: list[int] = []
    offset = 0xAC
    while offset != 0x02:
        value = 0
        value = (value << 2) | ((sector[offset] & 0x01) << 1) | ((sector[offset] & 0x02) >> 1)
        offset = u8(offset - 0x56)
        value = (value << 2) | ((sector[offset] & 0x01) << 1) | ((sector[offset] & 0x02) >> 1)
        offset = u8(offset - 0x56)
        value = (value << 2) | ((sector[offset] & 0x01) << 1) | ((sector[offset] & 0x02) >> 1)
        offset = u8(offset - 0x53)
        raw.append(u8(value << 2))

    raw[-2] &= 0x3F
    raw[-1] &= 0x3F
    raw.extend(sector)
    require(len(raw) == 342, "6-and-2 raw block length changed")

    saved = 0
    encoded = bytearray()
    for value in raw:
        encoded.append(GCR_6AND2[(saved ^ value) >> 2])
        saved = value
    encoded.append(GCR_6AND2[saved >> 2])
    return bytes(encoded)


def decode_6and2(encoded: bytes | bytearray) -> bytes:
    require(len(encoded) >= 343, "encoded sector is too short")
    raw = []
    for i in range(343):
        require(encoded[i] in GCR_DECODE,
                f"encoded sector contains invalid GCR byte ${encoded[i]:02X}")
        raw.append(GCR_DECODE[encoded[i]])
    saved = 0
    for i in range(342):
        value = saved ^ raw[i]
        raw[i] = value
        saved = value
    require(raw[342] == saved, "encoded sector data checksum is invalid")

    sector = bytearray(SECTOR_BYTES)
    offset = 0xAC
    low_index = 0
    while offset != 0x02:
        low_bits = raw[low_index]
        low_index += 1
        if offset >= 0xAC:
            sector[offset] = (raw[0x56 + offset] & 0xFC) | ((low_bits & 0x80) >> 7) | ((low_bits & 0x40) >> 5)
        offset = u8(offset - 0x56)
        sector[offset] = (raw[0x56 + offset] & 0xFC) | ((low_bits & 0x20) >> 5) | ((low_bits & 0x10) >> 3)
        offset = u8(offset - 0x56)
        sector[offset] = (raw[0x56 + offset] & 0xFC) | ((low_bits & 0x08) >> 3) | ((low_bits & 0x04) >> 1)
        offset = u8(offset - 0x53)
    return bytes(sector)


def make_sector_track(track: int) -> bytes:
    out = bytearray(TRACK_DENIBBLIZED_SIZE)
    for sector in range(SECTORS_PER_TRACK):
        base = sector * SECTOR_BYTES
        for i in range(SECTOR_BYTES):
            out[base + i] = u8((track * 29) ^ (sector * 17) ^ (i * 7) ^ (i >> 3))
    return bytes(out)


def nibblize_track(sector_track: bytes | bytearray, track: int, is_prodos: bool) -> bytes:
    require(len(sector_track) == TRACK_DENIBBLIZED_SIZE, "sector track must be 4096 bytes")
    out = bytearray([0xFF] * NIB_TRACK_BYTES)
    pos = 0

    def put(value: int) -> None:
        nonlocal pos
        require(pos < NIB_TRACK_BYTES, "generated track overflowed NIB buffer")
        out[pos] = value
        pos += 1

    for _ in range(48):
        put(0xFF)
    for physical_sector in range(SECTORS_PER_TRACK):
        file_sector = physical_to_file_sector(physical_sector, is_prodos)
        checksum = DEFAULT_VOLUME ^ track ^ physical_sector

        out[pos:pos + 3] = b"\xD5\xAA\x96"
        pos += 3
        out[pos:pos + 2] = code44(DEFAULT_VOLUME)
        pos += 2
        out[pos:pos + 2] = code44(track)
        pos += 2
        out[pos:pos + 2] = code44(physical_sector)
        pos += 2
        out[pos:pos + 2] = code44(checksum)
        pos += 2
        out[pos:pos + 3] = b"\xDE\xAA\xEB"
        pos += 3

        for _ in range(6):
            put(0xFF)
        out[pos:pos + 3] = b"\xD5\xAA\xAD"
        pos += 3
        encoded = encode_6and2(sector_track[file_sector * SECTOR_BYTES:(file_sector + 1) * SECTOR_BYTES])
        out[pos:pos + len(encoded)] = encoded
        pos += len(encoded)
        out[pos:pos + 3] = b"\xDE\xAA\xEB"
        pos += 3
        for _ in range(27):
            put(0xFF)

    require(pos == GENERATED_TRACK_BYTES, f"generated track length changed: {pos}")
    return bytes(out[:pos])


def denibblize_track(nibbles: bytes | bytearray,
                     is_prodos: bool,
                     expected_track: int,
                     base_track: bytes | bytearray | None = None) -> bytes:
    require(len(nibbles) >= 512, "nibble stream is too short")
    # Writeback starts from the stored track. Valid address/data pairs
    # replace their sectors; absent or invalid sectors keep the stored bytes.
    # With no stored track, they stay zero.
    if base_track is None:
        sector_track = bytearray(TRACK_DENIBBLIZED_SIZE)
    else:
        require(len(base_track) == TRACK_DENIBBLIZED_SIZE,
                "stored track has the wrong size")
        sector_track = bytearray(base_track)
    offset = 0
    sector = -1
    sectors_seen = 0
    length = len(nibbles)

    # Scan byte positions, not a fixed number of $D5 candidates. Disk II
    # write splices may leave harmless $D5 bytes in gaps between fields.
    # A second pass permits an address/data pair to cross the circular seam.
    for scanned in range(length * 2):
        if sectors_seen == 0xFFFF:
            break
        offset = scanned % length
        byteval = (
            nibbles[offset],
            nibbles[(offset + 1) % length],
            nibbles[(offset + 2) % length],
        )

        if (byteval[0] == 0xD5
                and byteval[1] == 0xAA
                and byteval[2] in (0x96, 0xAD)):
            encoded = bytearray()
            temp_offset = (offset + 3) % length
            for _ in range(384):
                encoded.append(nibbles[temp_offset])
                temp_offset = 0 if temp_offset + 1 >= length else temp_offset + 1

            if byteval[2] == 0x96:
                volume = decode44_pair(encoded, 0)
                track = decode44_pair(encoded, 2)
                address_sector = decode44_pair(encoded, 4)
                checksum = decode44_pair(encoded, 6)
                address_valid = all((value & 0xAA) == 0xAA
                                    for value in encoded[:8])
                address_valid = (
                    address_valid
                    and track == expected_track
                    and address_sector < SECTORS_PER_TRACK
                    and (volume ^ track ^ address_sector) == checksum
                    and encoded[8:10] == b"\xDE\xAA"
                )
                if address_valid:
                    sector = address_sector
            elif byteval[2] == 0xAD:
                if (0 <= sector < SECTORS_PER_TRACK
                        and encoded[343:346] == b"\xDE\xAA\xEB"):
                    file_sector = physical_to_file_sector(sector, is_prodos)
                    try:
                        decoded = decode_6and2(encoded[:343])
                    except TestFailure:
                        decoded = None
                    if decoded is not None:
                        sector_track[file_sector * SECTOR_BYTES:(file_sector + 1) * SECTOR_BYTES] = decoded
                        sectors_seen |= 1 << sector
                        sector = -1

    return bytes(sector_track)


def find_prologues(track: bytes | bytearray, prologue: bytes) -> list[int]:
    return [i for i in range(len(track) - 2) if bytes(track[i:i + 3]) == prologue]


@dataclass
class StandardImage:
    format_name: str
    data: bytearray

    @classmethod
    def with_tracks(cls, format_name: str, tracks: list[bytes]) -> "StandardImage":
        if format_name == "nib":
            return cls(format_name, bytearray().join(bytearray(t) for t in tracks))
        return cls(format_name, bytearray().join(bytearray(t) for t in tracks))

    @property
    def is_prodos(self) -> bool:
        return self.format_name == "po"

    @property
    def track_count(self) -> int:
        divisor = NIB_TRACK_BYTES if self.format_name == "nib" else TRACK_DENIBBLIZED_SIZE
        return len(self.data) // divisor

    def qtrack_to_track(self, qtrack: int) -> int:
        track = qtrack // 4
        return track if track < self.track_count else -1

    def read_qtrack(self, qtrack: int) -> bytes:
        track = self.qtrack_to_track(qtrack)
        if track < 0:
            return b""
        if self.format_name == "nib":
            start = track * NIB_TRACK_BYTES
            return bytes(self.data[start:start + NIB_TRACK_BYTES])
        start = track * TRACK_DENIBBLIZED_SIZE
        return nibblize_track(self.data[start:start + TRACK_DENIBBLIZED_SIZE], track, self.is_prodos)

    def write_qtrack(self, qtrack: int, stream: bytes) -> None:
        track = self.qtrack_to_track(qtrack)
        if track < 0:
            return
        if self.format_name == "nib":
            require(len(stream) >= NIB_TRACK_BYTES, "NIB write must contain a full raw track")
            start = track * NIB_TRACK_BYTES
            self.data[start:start + NIB_TRACK_BYTES] = stream[:NIB_TRACK_BYTES]
            return
        start = track * TRACK_DENIBBLIZED_SIZE
        old_track = bytes(self.data[start:start + TRACK_DENIBBLIZED_SIZE])
        new_track = denibblize_track(stream, self.is_prodos, track, old_track)
        self.data[start:start + TRACK_DENIBBLIZED_SIZE] = new_track


def test_c_constants_and_source_contract() -> None:
    source = DISK2_SERVICE_C.read_text(encoding="utf-8")
    expected = {
        "DISK2_NIB_TRACK_BYTES": NIB_TRACK_BYTES,
        "DISK2_TRACK_STREAM_BYTES": TRACK_STREAM_BYTES,
        "DISK2_SECTOR_BYTES": SECTOR_BYTES,
        "DISK2_DSK_SECTORS_PER_TRACK": SECTORS_PER_TRACK,
    }
    for name, value in expected.items():
        match = re.search(rf"#define\s+{name}\s+(0x[0-9A-Fa-f]+|\d+)U", source)
        require(match is not None, f"{name} not found in disk2_service.c")
        require(int(match.group(1), 0) == value, f"{name} changed without updating tests")

    gcr_match = re.search(r"static const uint8_t gcr_6and2\[64\]\s*=\s*\{(?P<body>.*?)\};", source, re.S)
    require(gcr_match is not None, "gcr_6and2 table not found")
    c_gcr = [int(value, 16) for value in re.findall(r"0x([0-9A-Fa-f]{2})", gcr_match.group("body"))]
    require(c_gcr == GCR_6AND2, "gcr_6and2 must match the AppleWin table")

    require('str_ieq(ext, ".nib")' in source, "NIB image detection is missing")
    require('str_ieq(ext, ".dsk")' in source, "DSK image detection is missing")
    require('str_ieq(ext, ".do")' in source, "DO image detection is missing")
    require('str_ieq(ext, ".po")' in source, "PO image detection is missing")
    require('str_ieq(ext, ".2mg")' in source and
            'str_ieq(ext, ".2img")' in source,
            "2MG/2IMG image detection is missing")
    require("(format == DISK2_IMAGE_PO) ? 1U : 0U" in source, "only PO should use ProDOS order")
    require("physical_sector * (is_prodos ? 8U : 7U)" in source, "sector skew formula changed")
    require(re.search(r"qtrack\)\s*/\s*4U", source) is not None,
            "standard-image qtrack mapping must remain quarter-track based")
    require("offset = (uint32_t)track * DISK2_NIB_TRACK_BYTES" in source, "NIB read/write must be raw track offset")
    require("offset = (uint32_t)track * DISK2_DSK_SECTORS_PER_TRACK * DISK2_SECTOR_BYTES" in source,
            "DSK/PO read/write must use denibblized 4096-byte track offset")
    require("static int gcr_decode_6and2(uint8_t value, uint8_t *decoded_out)" in source and
            "memset(table, 0xFF, sizeof(table));" in source,
            "DSK/PO writeback must reject invalid 6-and-2 GCR bytes")
    require("static int decode_6and2_sector" in source and
            "if (raw[342] != saved)" in source,
            "DSK/PO writeback must validate each sector data checksum")
    require("uint8_t expected_track,\n"
            "                                   uint16_t *sectors_seen_out)" in source and
            "track != expected_track" in source and
            "(uint8_t)(volume ^ track ^ address_sector) != checksum" in source,
            "DSK/PO writeback must validate address track and checksum fields")
    require("encoded[343] == 0xDEU" in source and
            "encoded[8] != 0xDEU" in source,
            "DSK/PO writeback must validate address and data epilogues")
    require("memset(sector_track, 0," not in source and
            "rc = read_sector_physical_track(drive, track, g_sector_track_buf);\n"
            "        if (rc != 0) {\n"
            "            return rc;\n"
            "        }\n"
            "        rc = denibblize_sector_track(g_track_buf, length, g_sector_track_buf," in source and
            "*sectors_seen_out = sectors_seen;" in source,
            "DSK/PO writeback must start from the stored track, so that a "
            "missing sector keeps its stored bytes instead of zeros")
    require("rc = write_sector_physical_track(drive, track, g_sector_track_buf);\n"
            "        if (rc == 0 && sectors_seen != 0xFFFFU) {\n"
            "            disable_sector_write_after_missing(drive, track, sectors_seen);" in source,
            "a DSK/PO writeback that misses a sector must stop later writes "
            "after it saves the valid sectors")
    disable = re.search(r"static void disable_sector_write_after_missing\(.*?\n\}\n",
                        source, re.S)
    require(disable is not None and
            "info->read_only = 1U;" in disable.group(0) and
            "info->sector_fault_missing = (uint16_t)~sectors_seen;" in disable.group(0) and
            "publish_drive(drive);" in disable.group(0),
            "a missed sector must write-protect the drive in the PL and record "
            "the missing sectors")
    uart = UART_CONTROL_C.read_text(encoding="utf-8")
    require("sectorfault=%s" in uart and "info.sector_fault_missing" in uart,
            "disk2 status must show the last missed-sector fault")
    require("scanned < (len * 2U)" in source and
            "nib[offset] == 0xD5U" in source and
            "parts_left" not in source,
            "DSK/PO writeback must scan the complete circular track instead "
            "of counting a fixed number of $D5 candidates")
    require("DISK2_STANDARD_STRUCTURE_REJECT" not in source and
            "discard_standard_write_after_reject" not in source,
            "partial standard-image writes must not be rejected")
    require("DISK2_TRACK_INFO_NO_TRACK_BIT" in source and
            "return DISK2_NO_PHYSICAL_TRACK;" in source,
            "out-of-range qtracks must not alias the image's final track")
    require("cached_nib_address_valid" in source and
            "cached_nib_is_13_sector" in source and
            "data[p2] == 0xB5U" in source and
            "cached_nib_address_valid(data, pos, 13U)" in source and
            "DISK2_WOZ_BOOT_SECTOR_13" in source,
            "valid 13-sector NIB address fields and marked WOZ images must be rejected")
    require("encoded[10] != 0xEBU" not in source,
            "address checks must accept the DE AA ending; a write splice may "
            "cover the third epilogue byte with sync")


def test_standard_images_are_memory_cached_like_applewin() -> None:
    """AppleWin reads standard disk image files into ImageInfo::pImageBuffer
    and later services DSK/DO/PO/NIB track reads from that memory buffer.
    The firmware must do the same so standard-image stepping is not gated by
    SD/FatFs latency on every track load.
    """
    source = DISK2_SERVICE_C.read_text(encoding="utf-8")

    require("DISK2_STANDARD_MAX_IMAGE_BYTES" in source,
            "standard-image cache must have an explicit bounded image size")
    require("g_standard_image_buf[DISK2_DRIVE_COUNT]" in source,
            "standard images must have a per-drive memory image buffer")
    require("static int load_standard_image_cache" in source,
            "standard images must be read into memory at mount time")
    require("load_standard_image_cache(drive," in source and
            "info.image_data_offset" in source and
            "info.image_data_size" in source,
            "probe_file must populate the standard-image cache before publishing media")
    require("static int read_standard_image_bytes" in source and
            "memcpy(buf, &g_standard_image_buf[drive][offset], len)" in source,
            "standard track reads must memcpy from the mounted image buffer")
    require("static int write_standard_image_bytes" in source and
            "g_disk2_info[drive].image_data_offset + offset" in source and
            "if (rc == 0)" in source and
            "memcpy(&g_standard_image_buf[drive][offset], buf, len)" in source,
            "standard writes must use the container data offset and update cache only after writeback")

    sector_read = re.search(
        r"static int read_sector_physical_track\(.*?\n}\n", source, re.S)
    nib_read = re.search(
        r"static int read_nib_physical_track\(.*?\n}\n", source, re.S)
    require(sector_read is not None and nib_read is not None,
            "standard physical track read helpers not found")
    require("read_drive_bytes" not in sector_read.group(0) and
            "read_drive_bytes" not in nib_read.group(0),
            "standard physical track reads must not reopen/read the image file")


def test_applewin_size_validation_and_2mg_contract() -> None:
    source = DISK2_SERVICE_C.read_text(encoding="utf-8")
    header = DISK2_SERVICE_H.read_text(encoding="utf-8")
    menu_source = CONFIG_MENU_C.read_text(encoding="utf-8")

    def sector_size_valid(size: int) -> bool:
        if size > 40 * TRACK_DENIBBLIZED_SIZE:
            return False
        if size >= 36 * TRACK_DENIBBLIZED_SIZE:
            return ((size - 35 * TRACK_DENIBBLIZED_SIZE) %
                    TRACK_DENIBBLIZED_SIZE) == 0
        return (143105 <= size <= 143364 or
                size in (143403, 143488))

    for size in (143105, 143195, 143360, 143364, 143403, 143488,
                 147456, 151552, 163840):
        require(sector_size_valid(size),
                f"AppleWin-compatible size {size} should be accepted")
    for size in (0, 143104, 143365, 143402, 143404, 143487, 143489,
                 143616, 147455, 147457, 163841):
        require(not sector_size_valid(size),
                f"non-AppleWin sector-image size {size} should be rejected")

    size_match = re.search(
        r"static uint8_t sector_image_size_valid\(.*?\n}\n",
        source,
        re.S)
    require(size_match is not None, "sector_image_size_valid helper not found")
    size_body = size_match.group(0)
    require("size > DISK2_STANDARD_MAX_TRACKS *" in size_body and
            "size >= (DISK2_STANDARD_TRACKS + 1U) *" in size_body and
            "size >= 143105U" in size_body and "size <= 143364U" in size_body and
            "size == 143403U" in size_body and "size == 143488U" in size_body,
            "sector-image validation must match AppleWin's exact raw-size exceptions")
    require("size < DISK2_STANDARD_TRACKS * DISK2_NIB_TRACK_BYTES" in source and
            "size > DISK2_STANDARD_MAX_TRACKS * DISK2_NIB_TRACK_BYTES" in source and
            "(size % DISK2_NIB_TRACK_BYTES) != 0U" in source,
            "NIB validation must accept only exact 35- through 40-track images")
    require("size >= 143105U && size <= 143364U" in menu_source and
            "size == 143403U || size == 143488U" in menu_source and
            "CONFIG_DISK2_MAX_TRACKS *" in menu_source,
            "Disk II browser must use the same AppleWin raw-size filter")

    probe_match = re.search(r"static int probe_2mg\(.*?\n}\n", source, re.S)
    require(probe_match is not None, "2MG parser not found")
    probe = probe_match.group(0)
    require("le32_load(&hdr[0]) != DISK2_2MG_MAGIC" in probe and
            "le16_load(&hdr[8]) != DISK2_2MG_HEADER_SIZE" in probe and
            "le16_load(&hdr[10]) > 1U" in probe,
            "2MG parser must validate magic, 64-byte header, and version")
    require("data_offset = le32_load(&hdr[24]);" in probe and
            "data_size = le32_load(&hdr[28]);" in probe and
            "data_size > info->file_size - data_offset" in probe,
            "2MG parser must bound the declared payload within the file")
    require("case DISK2_2MG_FORMAT_DOS33:" in probe and
            "case DISK2_2MG_FORMAT_PRODOS:" in probe and
            "case DISK2_2MG_FORMAT_NIB:" in probe and
            "data_size != DISK2_STANDARD_TRACKS * DISK2_NIB_TRACK_BYTES" in probe,
            "2MG must support DOS, ProDOS, and exactly 35-track NIB payloads")
    require("format == DISK2_2MG_FORMAT_DOS33" in probe and
            "DISK2_2MG_FLAG_VOLUME_VALID" in probe and
            "DISK2_2MG_FLAG_LOCKED" in probe,
            "2MG DOS volume and locked flags must follow AppleWin semantics")
    require("uint8_t container_2mg;" in header and
            "uint32_t image_data_offset;" in header and
            "uint32_t image_data_size;" in header,
            "mounted 2MG metadata must retain its container and payload extent")


def test_media_change_flush_duplicate_and_rotation_contract() -> None:
    source = DISK2_SERVICE_C.read_text(encoding="utf-8")
    hdl = DISK2_CARD_SV.read_text(encoding="utf-8")
    menu_source = CONFIG_MENU_C.read_text(encoding="utf-8")

    setter = re.search(
        r"int disk2_service_set_image_path\(.*?\n}\n",
        source,
        re.S)
    require(setter is not None, "disk2_service_set_image_path not found")
    setter_body = setter.group(0)
    require(setter_body.find("flush_drive_before_media_change(drive)") <
            setter_body.find("copy_path(g_disk2_paths[drive]") <
            setter_body.find("return probe_file(drive);"),
            "media replacement must flush the old resident track before changing its path")
    reset_media = re.search(
        r"int disk2_service_reset_media\(.*?\n}\n",
        source,
        re.S)
    require(reset_media is not None and
            "flush_drive_before_media_change(drive)" in reset_media.group(0),
            "media refresh must flush pending writes before reprobe")

    clear_state = re.search(
        r"static void clear_drive_state\(.*?\n}\n",
        source,
        re.S)
    require(clear_state is not None, "clear_drive_state not found")
    require("ack_dirty_track" not in clear_state.group(0) and
            "if (g_loaded_drive == drive)" in clear_state.group(0),
            "state clearing must not discard dirty media or unload the other drive")
    require("path_ieq(new_path, g_disk2_paths[other])" in setter_body and
            "return -3;" in setter_body,
            "service must reject mounting one image through both drive caches")
    require("config_menu_disk2_path_in_use" in menu_source and
            "DISK II D%u DUPLICATE IMAGE" in menu_source and
            "config_menu_browser_entry_is_duplicate_image" in menu_source,
            "the menu must reject and visibly dim duplicate Disk II images")
    require("menu->disk2_disk_paths[1][0] = '\\0';" in menu_source and
            "menu->disk2_slots[1][0] = 0U;" in menu_source,
            "startup must keep only the first duplicate Disk II mount and "
            "make the menu model match the backend")

    require("logic [12:0] drive_stream_pos_q [0:1];" in hdl and
            "logic [16:0] drive_bit_offset_q [0:1];" in hdl and
            "logic [3:0] drive_woz_head_window_q [0:1];" in hdl,
            "each drive must retain independent byte, bit, and head-window rotation")
    warm_reset = hdl.split("if (!enabled || !ab_read.res) begin", 1)[1]
    warm_reset = warm_reset.split("if (!enabled) begin", 1)[0]
    for assignment in ("drive_stream_pos_q[", "drive_bit_offset_q[",
                       "drive_woz_head_window_q[", "spin_countdown_q[",
                       "write_fifo_head_q <=", "write_fifo_tail_q <=",
                       "write_fifo_count_q <=", "disk_latch_q <="):
        require(assignment not in warm_reset,
                f"warm RESET must preserve Disk II mechanical/write state: {assignment}")
    require("if (!enabled) begin" in hdl and
            "drive_stream_pos_q[0] <= 13'd0;" in hdl and
            "drive_bit_offset_q[0] <= 17'd0;" in hdl,
            "explicit card disable must remain the full virtual-drive reset")
    require("g_drive_rotation_raw_bits[drive] == 0U &&\n"
            "               g_drive_rotation_qtrack[drive] == qtrack &&\n"
            "               stream.length != 0U" in source,
            "standard rotation must be restored per drive when returning to "
            "the same track, while a newly loaded track starts at byte zero like AppleWin")
    require("DISK2_TRACK_INFO_NO_TRACK_BIT" in source and
            "track_unavailable_q" in hdl and
            "active_track_unavailable" in hdl,
            "outer standard tracks must produce no-track media behavior, not clamp")


def test_empty_or_disabled_disk2_track_requests_stay_quiet() -> None:
    """Empty drives and a disabled Slot 6 are expected states, not repeated
    track-load failures. Genuine mounted-image failures must remain visible.
    """
    source = DISK2_SERVICE_C.read_text(encoding="utf-8")
    header = DISK2_SERVICE_H.read_text(encoding="utf-8")
    frontend_main = FRONTEND_MAIN_C.read_text(encoding="utf-8")

    poll_match = re.search(
        r"void disk2_service_poll\(void\)(.*?)\n}\n\nint disk2_service_set_image_path",
        source,
        re.S)
    require(poll_match is not None, "disk2_service_poll body not found")
    poll_body = poll_match.group(1)

    dirty_pos = poll_body.find("DISK2_WRITE_INFO_DIRTY_BIT")
    disabled_pos = poll_body.find("if (g_disk2_enabled == 0U)")
    empty_pos = poll_body.find("if (g_disk2_info[drive].present == 0U)")
    load_pos = poll_body.find("rc = load_track(drive, qtrack);")
    failure_pos = poll_body.find("disk2: track load FAILED")
    require(0 <= dirty_pos < disabled_pos < empty_pos < load_pos < failure_pos,
            "Disk II poll must flush dirty media first, then quietly skip "
            "disabled/empty loads while preserving genuine load-failure logging")
    require(poll_body.count("g_load_fail_count = 0U;") >= 3,
            "expected no-load states must clear stale failure/recovery diagnostics")

    require("void disk2_service_set_enabled(uint8_t enabled);" in header and
            "void disk2_service_set_enabled(uint8_t enabled)" in source,
            "Disk II service must expose its Slot 6 enable state")
    require("out->enabled = g_disk2_enabled;" in source and
            "out->enabled = (uint8_t)((status >> 2U) & 0x01U);" not in source,
            "Disk II activity must report the effective service state, not a stale PL bit")
    slot_control = re.search(r"static void control_set_slot_enabled\([^)]*\)\s*\{.*?\n}",
                             frontend_main, re.S)
    disk2_policy = re.search(r"static void control_apply_disk2_policy\(void\)\s*\{.*?\n}",
                             frontend_main, re.S)
    require(slot_control is not None and
            re.search(r"if \(slot == 6U\)\s*\{\s*control_apply_disk2_policy\(\);",
                      slot_control.group(0)) and
            disk2_policy is not None and
            "1UL << CARD_CTRL_SLOT_DISK2" in disk2_policy.group(0) and
            "vtw_service_set_disk2_config_enabled(" in disk2_policy.group(0) and
            "g_card_slot_effective_mask & disk2_bit" in disk2_policy.group(0) and
            "control_iigs_virtual_slots_active()" in disk2_policy.group(0) and
            "g_card_slot_enable_mask & disk2_bit" in disk2_policy.group(0),
            "Slot 6 config changes must flow through the effective Disk II owner")


def test_pl_empty_drive_returns_changing_latch_noise() -> None:
    """An empty image slot is still a connected physical drive. Its motor and
    stepper run, while $C0EC returns the LSS settling value followed by noise
    instead of a byte retained from the other drive.
    """
    source = DISK2_CARD_SV.read_text(encoding="utf-8")

    require("wire drive_has_media = drive_info_q[drive_select_q][0];" in source,
            "Disk II media presence must be distinct from physical drive connection")
    require("wire drive_spinning = motor_on_q || "
            "spin_countdown_active_q[drive_select_q];" in source,
            "an empty connected drive must still run its motor and stepper")
    require("drive_has_media &&\n        active_drive_loaded &&\n"
            "        !active_track_unavailable &&\n        !track_woz_q" in source and
            "drive_has_media &&\n        track_woz_q" in source,
            "mounted-media streams must remain gated by actual media presence")
    require("EMPTY_DRIVE_LSS_STABLE_CYCLES = 10'h2EC" in source and
            "disk_latch_q <= 8'h80;" in source,
            "empty-drive reads must model the proven LSS settling window")
    require("wire empty_drive_latch_access" in source and
            "(!drive_has_media || active_track_unavailable)" in source and
            "(io_idx == IO_Q6_LOW);" in source,
            "empty-drive and out-of-range-track noise must be generated on $C0EC accesses")
    require("empty_drive_lfsr_next" in source and
            "disk_latch_q <= empty_drive_lfsr_q[7:0];" in source and
            "empty_drive_lfsr_q <= empty_drive_lfsr_next(empty_drive_lfsr_q);" in source,
            "an empty drive must not retain a stale high-bit nibble forever")
    require("else if (drive_connected)" not in source and
            "if (drive_connected)" not in source,
            "media absence must not disable the emulated drive mechanism")

    state = 0x1D0F
    values = []
    for _ in range(512):
        values.append(state & 0xFF)
        state = ((state >> 1) ^ 0xB400) if (state & 1) else (state >> 1)
    require(len(set(values)) > 128,
            "empty-drive LFSR does not provide enough changing latch values")
    require(any(value & 0x80 for value in values) and
            any((value & 0x80) == 0 for value in values),
            "empty-drive latch noise must exercise both data-ready states")


def test_disk2_sound_recal_and_volume_contract() -> None:
    disk2_card = DISK2_CARD_SV.read_text(encoding="utf-8")
    sound_player = DISK2_SOUND_PLAYER_SV.read_text(encoding="utf-8")
    sound_assets = BUILD_DISK2_SOUND_ASSETS_PY.read_text(encoding="utf-8")
    sound_pkg = DISK2_SOUND_PKG_SV.read_text(encoding="utf-8")
    apple_top = APPLE_TOP_SV.read_text(encoding="utf-8")
    regs = CARD_CONTROL_REGS_H.read_text(encoding="utf-8")
    config_h = CONFIG_MENU_H.read_text(encoding="utf-8")
    config_c = CONFIG_MENU_C.read_text(encoding="utf-8")
    help_c = CONFIG_MENU_HELP_C.read_text(encoding="utf-8")
    tabs = CONFIG_MENU_DEVICE_TABS_C.read_text(encoding="utf-8")
    frontend_main = FRONTEND_MAIN_C.read_text(encoding="utf-8")

    require("RECAL_REARM_QTRACK     = 8'd4" in disk2_card,
            "track-zero recal sound must not re-arm on tiny qtrack bounces")
    require(disk2_card.count("step_next[15:8] >= RECAL_REARM_QTRACK") == 2,
            "both immediate and delayed step paths must use the recal re-arm threshold")
    require("stepper_hits_track0_stop" in disk2_card and
            "if (track0_stop_hit && recal_armed)" in disk2_card,
            "track-zero recal sound must play only when the head hits the track-0 stop")
    require("sound_seek_distance_for_step" in disk2_card and
            "sound_step_valid_q" in disk2_card and
            "sound_step_track0_stop_q" in disk2_card and
            "sound_step_recal_armed_q" in disk2_card and
            "sound_event_q <= sound_event_for_step(\n"
            "                    sound_step_start_qtrack_q,\n"
            "                    sound_step_end_qtrack_q,\n"
            "                    sound_step_track0_stop_q,\n"
            "                    sound_step_recal_armed_q);" in disk2_card and
            disk2_card.count("sound_step_start_qtrack_q <= drive_qtrack_q[drive_select_q]") == 2 and
            disk2_card.count("sound_step_end_qtrack_q <= step_next[15:8]") == 2 and
            ".sound_seek_start_qtrack(disk2_sound_seek_start_qtrack)" in apple_top and
            ".sound_seek_distance(disk2_sound_seek_distance)" in apple_top,
            "Disk II seek sound events must stage starting/ending qtracks into the sound player")

    require('"DOOR_OPEN", "01_door_open.wav"' in sound_assets and
            '"DOOR_CLOSE", "02_door_close.wav"' in sound_assets and
            '"TRACK0_RECAL", "03_track0_recal.wav"' in sound_assets and
            '"IDLE_SPIN", "04_idle_spin.wav"' in sound_assets and
            '"SEEK_34_0", "05_seek_34_0.wav"' in sound_assets and
            '"SEEK_0_34", "06_seek_0_34.wav"' in sound_assets and
            "SAMPLE_RATE_HZ = 48000" in sound_assets and
            "DISK2_SOUND_SAMPLE_RATE_HZ = 48000" in sound_pkg,
            "Disk II sound assets must use the renamed 48 kHz sound set")
    require("DISK2_SOUND_DOOR_OPEN" in sound_pkg and
            "DISK2_SOUND_DOOR_CLOSE" in sound_pkg and
            "DISK2_SOUND_SEEK_34_0" in sound_pkg and
            "DISK2_SOUND_SEEK_0_34" in sound_pkg,
            "generated Disk II sound package must expose only the active sound IDs")
    require("EVENT_SEEK_OUTWARD: select_event_sound = DISK2_SOUND_SEEK_0_34" in sound_player and
            "EVENT_SEEK_INWARD: select_event_sound = DISK2_SOUND_SEEK_34_0" in sound_player and
            "event_setup_valid_q" in sound_player and
            "event_calc_start_offset_q" in sound_player and
            "disk2_sound_seek_position_offset(\n"
            "                            event_pos_sound_id_q,\n"
            "                            event_pos_sample_start_pos_q)" in sound_player and
            "DISK2_SOUND_SEEK_FULL_QTRACK_DISTANCE" in sound_player and
            "seek_distance" in sound_player and
            "scaled_seek_length" not in sound_player and
            "function automatic logic [17:0] disk2_sound_seek_position_offset" in sound_pkg and
            "8'd140" in sound_pkg,
            "Disk II seeks must start 05/06 playback at the head-position offset")
    require("sample_phase_q" not in sound_player and
            "sample_advance" not in sound_player and
            "if (audio_tick) begin" in sound_player,
            "48 kHz Disk II assets must advance directly on every 48 kHz audio tick")

    require("#define CARD_CTRL_DISK2_SOUND_VOLUME_SHIFT     8U" in regs and
            "#define CARD_CTRL_DISK2_SOUND_EVENT_SHIFT      16U" in regs and
            "#define CARD_CTRL_DISK2_SOUND_EVENT_DOOR_OPEN  4U" in regs and
            "#define CARD_CTRL_DISK2_SOUND_EVENT_DOOR_CLOSE 5U" in regs and
            "#define CARD_CTRL_DISK2_SOUND_DEFAULT_VOLUME   5U" in regs and
            "#define CARD_CTRL_DISK2_SOUND_MAX_VOLUME       10U" in regs,
            "Disk II sound control register must document volume and menu events")
    require(".volume(disk2_sound_control_q[11:8])" in apple_top,
            "Disk II sound player must receive the software volume field")
    require("input  logic [3:0]         volume" in sound_player and
            "wire active = enable && (volume != 4'd0)" in sound_player and
            "4'd5: disk2_volume_scale_coeff = 10'd256" in sound_player and
            "default: disk2_volume_scale_coeff = 10'd512" in sound_player,
            "Disk II sound player must scale volume with 5=current and 10=double")
    require("logic signed [15:0] mix_q;" in sound_player and
            "logic signed [26:0] volume_product_q;" in sound_player and
            "function automatic logic signed [26:0] volume_product" in sound_player and
            "function automatic logic signed [15:0] sat_volume_product" in sound_player and
            "volume_product_q <= volume_product(mix_q, volume_q);" in sound_player and
            "audio_l <= sat_volume_product(volume_product_q);" in sound_player and
            "idle_sample_q >>> 2" in sound_player and
            "event_sample_q >>> 1" in sound_player and
            "mix_q <= idle_mix + event_mix;" in sound_player,
            "Disk II sound volume scaling must be pipelined for timing")
    require("card_control_pack_disk2_sound_control" in frontend_main and
            "CARD_CTRL_DISK2_SOUND_DEFAULT_VOLUME" in frontend_main and
            "card_control_pulse_disk2_sound_event" in frontend_main and
            "set_disk2_sound_volume = control_set_disk2_sound_volume" in frontend_main,
            "PS control path must publish and update Disk II sound volume/events")
    release_pos = frontend_main.find("card_control_mark_cpu0_ready();")
    publish_pos = frontend_main.find("card_control_publish_disk2_sound_samples();",
                                     release_pos)
    require("card_control_prepare_disk2_sound_samples();" in frontend_main and
            "g_disk2_sound_samples_ready" in frontend_main and
            release_pos >= 0 and publish_pos > release_pos,
            "Disk II sample flush must be muted and deferred until after Apple release")

    require("void (*set_disk2_sound_volume)(void *ctx, uint8_t volume);" in config_h and
            "void (*play_disk2_sound_event)(void *ctx, uint8_t event);" in config_h and
            "uint8_t disk2_activity_visible;" in config_h and
            "uint8_t disk2_sound_volume;" in config_h,
            "config menu state/platform must carry Disk II visibility, sound volume/events")
    version_match = re.search(r"#define APPLETINI_CFG_VERSION\s+(\d+)U", config_c)
    require(version_match is not None and int(version_match.group(1)) >= 100 and
            "#define CONFIG_DEFAULT_DISK2_SOUND_VOLUME 5U" in config_c and
            "CONFIG_DISK2_SOUND_EVENT_DOOR_OPEN" in config_c and
            "CONFIG_DISK2_SOUND_EVENT_DOOR_CLOSE" in config_c and
            "play_disk2_sound_event" in config_c and
            'strcmp(key, "disk2.activity.visible") == 0' in config_c and
            'strcmp(key, "disk2.sound.volume") == 0' in config_c and
            '"disk2.activity.visible=%s\\n"' in config_c and
            '"disk2.sound.volume=%u\\n"' in config_c,
            "Disk II overlay visibility and sound volume must persist and menu disk changes must play door sounds")
    disk2_count = re.search(r"case CONFIG_TAB_DISK2:.*?case CONFIG_TAB_MOUSE:", config_c, re.S)
    require(disk2_count is not None and
            "return 5U;" in disk2_count.group(0) and
            "config_menu_apply_disk2_sound(menu)" in config_c and
            "menu->tab == CONFIG_TAB_DISK2 && menu->item_focus == 4U" in config_c,
            "Disk II tab must expose activity visibility and immediately apply the volume slider")
    require("hgr_draw_disk2_sound_volume_item" in tabs and
            '"Show drive activity overlay"' in tabs and
            '"Show activity overlay"' not in tabs and
            "menu->disk2_sound_volume" in tabs and
            "Supported: WOZ, NIB, DSK, DO, PO, 2MG, and 2IMG (16-sector only)." in help_c and
            "cmui_slider(fb," in tabs,
            "Disk II tab must draw the activity toggle and volume control, with supported format help in the shared help panel")


def test_disk2_sound_zero_length_retime_contract() -> None:
    """Prove that the seek zero test may move to the position stage.

    The direct predicate is kept here as an independent check of the old
    arithmetic.  The RTL uses the safer registered-position equality so it
    keeps the same event pipeline latency.
    """
    sound_player = DISK2_SOUND_PLAYER_SV.read_text(encoding="utf-8")

    event_seek_outward = 1
    event_seek_inward = 2
    full_qtrack_distance = 140

    def old_zero_length(event: int, raw_qtrack: int, distance: int) -> bool:
        seek_event = event in (event_seek_outward, event_seek_inward)
        start_pos = min(raw_qtrack, full_qtrack_distance)
        sample_start_pos = start_pos
        sample_end_pos = start_pos
        if event == event_seek_outward:
            sample_end_pos = min(start_pos + distance,
                                 full_qtrack_distance)
        elif event == event_seek_inward:
            end_pos = 0 if distance >= start_pos else start_pos - distance
            sample_start_pos = full_qtrack_distance - start_pos
            sample_end_pos = full_qtrack_distance - end_pos
        return seek_event and sample_end_pos == sample_start_pos

    def direct_zero_length(event: int, raw_qtrack: int, distance: int) -> bool:
        if event == event_seek_outward:
            return distance == 0 or raw_qtrack >= full_qtrack_distance
        if event == event_seek_inward:
            return distance == 0 or raw_qtrack == 0
        return False

    zero_counts = {event_seek_outward: 0, event_seek_inward: 0}
    for event in range(16):
        for raw_qtrack in range(256):
            for distance in range(256):
                old_zero = old_zero_length(event, raw_qtrack, distance)
                direct_zero = direct_zero_length(event, raw_qtrack, distance)
                require(
                    old_zero == direct_zero,
                    f"seek zero predicate changed for event={event}, "
                    f"start={raw_qtrack}, distance={distance}",
                )
                if event in zero_counts and old_zero:
                    zero_counts[event] += 1

    require(zero_counts[event_seek_outward] == 29_836,
            "outward exhaustive sweep did not cover both zero-distance and outer-stop cases")
    require(zero_counts[event_seek_inward] == 511,
            "inward exhaustive sweep did not cover both zero-distance and track-zero cases")

    require("logic               event_pos_zero_length_q;" not in sound_player and
            "event_pos_zero_length_q <=" not in sound_player,
            "seek zero length must not retain a separate position-stage register")
    pos_stage = re.search(
        r"if \(event_pos_valid_q\) begin(?P<body>.*?)"
        r"\n\s*end\n\n\s*if \(event_setup_valid_q\) begin",
        sound_player,
        re.S,
    )
    require(pos_stage is not None,
            "Disk II sound position-to-offset pipeline stage not found")
    pos_body = pos_stage.group("body")
    require(re.search(
                r"event_calc_zero_length_q\s*<=\s*"
                r"event_pos_seek_q\s*&&\s*"
                r"\(event_pos_sample_end_pos_q\s*==\s*"
                r"event_pos_sample_start_pos_q\)\s*;",
                pos_body,
                re.S) is not None,
            "seek zero equality must move with its registered positions into the calculation stage")
    require(sound_player.count("event_calc_zero_length_q <=") == 2 and
            "event_calc_zero_length_q || !drive_spinning" in sound_player,
            "the staged zero flag must reject clamped or zero-distance seek events")

    setup_stage = re.search(
        r"if \(event_setup_valid_q\) begin(?P<body>.*?)"
        r"\n\s*end\n\n\s*if \(sound_event != EVENT_NONE",
        sound_player,
        re.S,
    )
    require(setup_stage is not None and
            "zero_length" not in setup_stage.group("body"),
            "the start/end arithmetic stage must not rebuild a zero-length compare")


def test_disk2_write_protect_visual_contract() -> None:
    config_h = CONFIG_MENU_H.read_text(encoding="utf-8")
    config_c = CONFIG_MENU_C.read_text(encoding="utf-8")
    tabs = CONFIG_MENU_DEVICE_TABS_C.read_text(encoding="utf-8")
    frontend_main = FRONTEND_MAIN_C.read_text(encoding="utf-8")

    require("uint8_t (*get_disk2_image_read_only)(void *ctx, uint8_t drive);" in config_h,
            "config menu platform must expose the effective Disk II read-only state")
    require("uint8_t read_only;" in config_c and
            "AM_RDO" in config_c and
            "entry.read_only" in config_c and
            "hgr_draw_item_with_lock_ex" in config_c and
            "config_menu_browser_is_disk2_target(menu->browser_target)" in config_c,
            "Disk II file picker entries must track and draw read-only locks")
    require("void hgr_draw_lock_icon" in config_c and
            "void hgr_draw_item_with_lock" in config_c and
            "if (locked == 0U) {\n        return;\n    }" in config_c,
            "boot-menu lock icon helpers must draw only the locked state")
    require("config_menu_disk2_read_only" in tabs and
            "hgr_draw_disk2_image_item" in tabs and
            "cmui_lock" in tabs and
            "menu->disk2_disk_paths[0][0] != '\\0'" in tabs and
            "menu->disk2_disk_paths[1][0] != '\\0'" in tabs,
            "Disk II selected-image rows must show lock state for non-empty images")
    require("menu_platform_get_disk2_image_read_only" in frontend_main and
            "disk2_service_get_image_info(drive, &info)" in frontend_main and
            "ui_draw_disk_lock_icon" in frontend_main and
            "ui_draw_disk_lock_icon(fb, x + 198, y + 3, present, write_protected)" in frontend_main and
            "if (present == 0U || locked == 0U) {\n        return;\n    }" in frontend_main,
            "bezel Disk II activity must leave lock space empty unless write-protected")


def test_sector_order_tables_match_applewin() -> None:
    require([physical_to_file_sector(i, False) for i in range(16)] == DOS_ORDER,
            "DOS sector order does not match AppleWin")
    require([physical_to_file_sector(i, True) for i in range(16)] == PRODOS_ORDER,
            "ProDOS sector order does not match AppleWin")


def test_6and2_round_trip_for_varied_sector_data() -> None:
    for seed in range(16):
        sector = bytes(u8((seed * 31) ^ (i * 13) ^ (i >> 1)) for i in range(SECTOR_BYTES))
        encoded = encode_6and2(sector)
        require(len(encoded) == 343, "encoded sector length changed")
        require(all(value in GCR_DECODE for value in encoded), "encoded sector contains non-GCR bytes")
        require(decode_6and2(encoded) == sector, f"6-and-2 round trip failed for seed {seed}")


def test_dsk_and_po_tracks_have_applewin_layout_and_decode_correctly() -> None:
    for is_prodos, name in ((False, "DSK"), (True, "PO")):
        sector_track = make_sector_track(track=7)
        stream = nibblize_track(sector_track, track=7, is_prodos=is_prodos)
        require(len(stream) == GENERATED_TRACK_BYTES, f"{name} generated track length changed")
        require(stream[:48] == bytes([0xFF]) * 48, f"{name} gap one changed")

        address_offsets = find_prologues(stream, b"\xD5\xAA\x96")
        data_offsets = find_prologues(stream, b"\xD5\xAA\xAD")
        require(len(address_offsets) == 16, f"{name} should have 16 address fields")
        require(len(data_offsets) == 16, f"{name} should have 16 data fields")

        for physical_sector, address in enumerate(address_offsets):
            fields = stream[address + 3:address + 11]
            volume = decode44_pair(fields, 0)
            track = decode44_pair(fields, 2)
            sector = decode44_pair(fields, 4)
            checksum = decode44_pair(fields, 6)
            require(volume == DEFAULT_VOLUME, f"{name} volume changed")
            require(track == 7, f"{name} address track changed")
            require(sector == physical_sector, f"{name} physical sector order changed")
            require(checksum == (DEFAULT_VOLUME ^ 7 ^ physical_sector), f"{name} address checksum changed")

            data = data_offsets[physical_sector] + 3
            decoded = decode_6and2(stream[data:data + 343])
            file_sector = disk_order(is_prodos)[physical_sector]
            expected = sector_track[file_sector * SECTOR_BYTES:(file_sector + 1) * SECTOR_BYTES]
            require(decoded == expected, f"{name} physical sector {physical_sector} decoded wrong file sector")


def test_dsk_and_po_writeback_round_trip_full_tracks() -> None:
    for format_name in ("dsk", "po"):
        tracks = [make_sector_track(track) for track in range(TRACK_COUNT)]
        image = StandardImage.with_tracks(format_name, tracks)

        qtrack = 10
        track = image.qtrack_to_track(qtrack)
        stream = image.read_qtrack(qtrack)
        require(denibblize_track(stream, image.is_prodos, track) == tracks[track],
                f"{format_name} read stream does not denibblize to original track")

        replacement = bytearray(tracks[track])
        replacement[3 * SECTOR_BYTES:4 * SECTOR_BYTES] = bytes([0xA5]) * SECTOR_BYTES
        write_stream = bytearray(stream)
        data_offsets = find_prologues(write_stream, b"\xD5\xAA\xAD")
        physical_sector = disk_order(image.is_prodos).index(3)
        data_pos = data_offsets[physical_sector] + 3
        write_stream[data_pos:data_pos + 343] = encode_6and2(
            replacement[3 * SECTOR_BYTES:4 * SECTOR_BYTES])
        image.write_qtrack(qtrack, write_stream)

        start = track * TRACK_DENIBBLIZED_SIZE
        require(bytes(image.data[start:start + TRACK_DENIBBLIZED_SIZE]) == bytes(replacement),
                f"{format_name} writeback did not update the expected denibblized track")
        require(bytes(image.data[:start]) == b"".join(tracks[:track]),
                f"{format_name} writeback modified earlier tracks")
        require(bytes(image.data[start + TRACK_DENIBBLIZED_SIZE:]) == b"".join(tracks[track + 1:]),
                f"{format_name} writeback modified later tracks")


def test_dsk_and_po_writeback_accepts_gap_splice_noise() -> None:
    for is_prodos, name in ((False, "DSK"), (True, "PO")):
        track_number = 11
        original = make_sector_track(track_number)
        stream = bytearray(nibblize_track(
            original, track_number, is_prodos))

        # These bytes are in the initial sync/gap area, not in an address or
        # data field. The old 33-$D5-candidate loop stopped before sector 15
        # when two such splice bytes were present, despite every field and
        # checksum remaining valid.
        stream[1] = 0xD5
        stream[4] = 0xD5
        decoded = denibblize_track(stream, is_prodos, track_number)
        require(decoded == original,
                f"{name} rejected harmless $D5 bytes in a write-splice gap")


def test_dsk_and_po_writeback_keeps_stored_bytes_for_bad_sectors() -> None:
    for is_prodos, name in ((False, "DSK"), (True, "PO")):
        track_number = 7
        original = make_sector_track(track_number)
        stored = bytes([0xC3]) * TRACK_DENIBBLIZED_SIZE
        valid = bytearray(nibblize_track(original, track_number, is_prodos))
        address_offsets = find_prologues(valid, b"\xD5\xAA\x96")
        data_offsets = find_prologues(valid, b"\xD5\xAA\xAD")

        cases: list[tuple[bytearray, int, str]] = []

        bad_gcr = bytearray(valid)
        bad_gcr[data_offsets[0] + 3] = 0x80
        cases.append((bad_gcr, 0, "an invalid GCR byte"))

        bad_data_checksum = bytearray(valid)
        checksum_pos = data_offsets[1] + 3 + 342
        checksum_index = GCR_6AND2.index(bad_data_checksum[checksum_pos])
        bad_data_checksum[checksum_pos] = GCR_6AND2[(checksum_index + 1) % 64]
        cases.append((bad_data_checksum, 1, "a bad data checksum"))

        bad_address_checksum = bytearray(valid)
        address_pos = address_offsets[2]
        fields = bad_address_checksum[address_pos + 3:address_pos + 11]
        checksum = decode44_pair(fields, 6)
        bad_address_checksum[address_pos + 9:address_pos + 11] = code44(checksum ^ 1)
        cases.append((bad_address_checksum, 2, "a bad address checksum"))

        wrong_track = bytearray(valid)
        address_pos = address_offsets[3]
        address_fields = wrong_track[address_pos + 3:address_pos + 11]
        volume = decode44_pair(address_fields, 0)
        sector = decode44_pair(address_fields, 4)
        wrong_track_number = track_number + 1
        wrong_track[address_pos + 5:address_pos + 7] = code44(wrong_track_number)
        wrong_track[address_pos + 9:address_pos + 11] = code44(
            volume ^ wrong_track_number ^ sector)
        cases.append((wrong_track, 3, "the wrong track number"))

        bad_address_epilogue = bytearray(valid)
        bad_address_epilogue[address_offsets[4] + 11] = 0xFF
        cases.append((bad_address_epilogue, 4, "a bad address epilogue"))

        bad_data_epilogue = bytearray(valid)
        bad_data_epilogue[data_offsets[5] + 3 + 343] = 0xFF
        cases.append((bad_data_epilogue, 5, "a bad data epilogue"))

        missing_sector = bytearray(valid)
        missing_sector[data_offsets[6]] = 0xFF
        cases.append((missing_sector, 6, "a missing data field"))

        for stream, bad_physical_sector, description in cases:
            decoded = denibblize_track(stream, is_prodos, track_number, stored)
            bad_file_sector = physical_to_file_sector(
                bad_physical_sector, is_prodos)
            expected = bytearray(original)
            start = bad_file_sector * SECTOR_BYTES
            expected[start:start + SECTOR_BYTES] = stored[start:start + SECTOR_BYTES]
            require(decoded == bytes(expected),
                    f"{name} did not update every valid sector and keep the "
                    f"stored bytes of only the sector with {description}")


def test_nib_passthrough_read_and_write() -> None:
    tracks = []
    for track in range(TRACK_COUNT):
        tracks.append(bytes(u8(0x80 | ((track * 11 + i * 5) & 0x7F)) for i in range(NIB_TRACK_BYTES)))
    image = StandardImage.with_tracks("nib", tracks)

    qtrack = 13
    track = image.qtrack_to_track(qtrack)
    require(image.read_qtrack(qtrack) == tracks[track], "NIB read must be raw passthrough")

    replacement = bytes(u8(0x96 + ((i + track) % 0x40)) for i in range(NIB_TRACK_BYTES))
    image.write_qtrack(qtrack, replacement)
    start = track * NIB_TRACK_BYTES
    require(bytes(image.data[start:start + NIB_TRACK_BYTES]) == replacement, "NIB write must be raw passthrough")
    require(bytes(image.data[:start]) == b"".join(tracks[:track]), "NIB write modified earlier tracks")
    require(bytes(image.data[start + NIB_TRACK_BYTES:]) == b"".join(tracks[track + 1:]),
            "NIB write modified later tracks")


def test_pl_standard_stream_advance_matches_applewin_readwrite() -> None:
    """AppleWin's non-WOZ ReadWrite() advances the track byte by elapsed
    Apple cycles while spinning before the access, then advances once for the
    byte access. If the PL only advances one byte per $C0EC access, DSK/NIB
    media rotate far too slowly.
    """
    source = DISK2_CARD_SV.read_text(encoding="utf-8")

    require("STANDARD_SPIN_FIRST_IDLE = 6'd40" in source and
            "STANDARD_SPIN_SECOND_IDLE = 6'd23" in source and
            "STANDARD_SPIN_REPEAT_IDLE = 6'd32" in source,
            "standard media must encode AppleWin's delta > 40, delta >> 5 "
            "spin thresholds without a wide modulo path")
    require("wire standard_spin_tick =\n"
            "        standard_stream_active &&\n"
            "        disk_cycle_tick &&\n"
            "        !disk_stream_access &&\n"
            "        (standard_spin_countdown_q == 6'd1);" in source,
            "standard media must advance on the selected native or virtual "
            "cycle clock while spinning between $C0EC accesses")
    require("drive_stream_pos_q[drive_select_q] <=\n"
            "                            stream_pos_next(selected_stream_pos, track_length_q);" in source,
            "standard media idle spin must advance the staged nibble position")
    require("standard_spin_repeat_q ?\n"
            "                            STANDARD_SPIN_REPEAT_IDLE :\n"
            "                            STANDARD_SPIN_SECOND_IDLE" in source,
            "standard media must use AppleWin's first extra-byte threshold then "
            "the 32-cycle repeat cadence")
    require("stream_pos_next(active_stream_pos, track_length_q)" in source,
            "standard media must advance once after the current read/write byte")
    require("standard_spin_countdown_q <= STANDARD_SPIN_FIRST_IDLE;\n"
            "                standard_spin_repeat_q <= 1'b0;" in source,
            "standard media access must restart the AppleWin spin delta window")


def test_pl_standard_partial_read_matches_applewin_threshold() -> None:
    """AppleWin returns a shifted partial nibble and does not advance the byte
    pointer when consecutive non-WOZ reads are within 6 cycles.
    """
    source = DISK2_CARD_SV.read_text(encoding="utf-8")

    require("logic [2:0]  standard_read_gap_q;" in source,
            "PL must track the elapsed Apple-cycle gap since the last full "
            "standard-media read latch")
    require("standard_read_gap_q <= 3'd6" in source,
            "standard media partial-read threshold must match AppleWin's 6 cycles")
    require("!q7_after_access &&\n"
            "        stream_line_hit_q &&\n"
            "        (standard_read_gap_q <= 3'd6);" in source,
            "a missing DDR line must not be treated as a valid partial nibble")
    require("standard_read_byte =\n"
            "        standard_partial_read ? (disk_next_byte >> standard_invalid_bits) : disk_next_byte;" in source,
            "standard media partial reads must return the shifted current nibble")
    require("(standard_partial_read || standard_read_miss) ?\n"
            "                    active_stream_pos :\n"
            "                    stream_pos_next(active_stream_pos, track_length_q)" in source,
            "standard media partial reads and DDR misses must not consume the current nibble")
    require("if (!standard_partial_read)\n"
            "                        standard_read_gap_q <= 3'd0;" in source,
            "standard media partial reads must not update the last full-read cycle")


def test_pl_pending_track_and_standard_miss_are_retryable() -> None:
    """PS track staging and a transient DDR cache miss must look like a Disk II
    data-not-ready interval. Neither condition may expose a valid-looking $FF,
    reuse a stale latch, or consume the byte that the Apple is retrying.
    """
    source = DISK2_CARD_SV.read_text(encoding="utf-8")

    require("wire track_data_pending =\n"
            "        drive_has_media &&\n"
            "        !active_drive_loaded &&\n"
            "        !active_track_unavailable;" in source,
            "a mounted mismatched track must have an explicit pending state")

    stream_access = re.search(
        r"wire disk_stream_access =(?P<body>.*?);\n",
        source,
        re.S)
    require(stream_access is not None and
            "active_drive_loaded" in stream_access.group("body"),
            "pending tracks must not enter the standard stream access path")

    require("wire standard_read_miss =\n"
            "        disk_stream_access &&\n"
            "        !q7_after_access &&\n"
            "        !stream_line_hit_q;" in source,
            "standard DDR read misses need an explicit retry condition")
    require("wire disk_read_not_ready =" in source and
            "(track_data_pending || standard_read_miss);" in source and
            "disk_read_not_ready ? 8'h00" in source,
            "pending and missed reads must return a bit-7-clear not-ready value")

    access_start = source.find("            if (disk_stream_access) begin")
    access_end = source.find("\n            if (disk_data_load)", access_start)
    require(access_start >= 0 and access_end > access_start,
            "standard stream access block not found")
    access = source[access_start:access_end]
    require("(standard_partial_read || standard_read_miss) ?" in access,
            "a standard read miss must preserve the current byte position")
    require("else if (!q7_after_access && stream_line_hit_q) begin\n"
            "                    disk_latch_q <= standard_read_byte;" in access,
            "only a cache hit may replace the standard disk data latch")
    miss_branch = access.split("else if (standard_read_miss) begin", 1)
    require(len(miss_branch) == 2,
            "standard cache-miss retry branch not found")
    miss_branch = miss_branch[1].split("end", 1)[0]
    require("underrun_event_q <= 1'b1;" in miss_branch and
            "disk_latch_q" not in miss_branch and
            "stream_pos_next" not in miss_branch,
            "a cache miss must be counted without changing the latch or byte position")
    require("if (underrun_event_q)\n"
            "                underrun_count_q <= underrun_count_q + 32'd1;" in source,
            "the registered underrun event must update the diagnostic counter")


def test_qtrack_mapping_leaves_outer_tracks_unavailable() -> None:
    image = StandardImage.with_tracks("dsk", [make_sector_track(track) for track in range(TRACK_COUNT)])
    expected = {
        0: 0,
        1: 0,
        2: 0,
        3: 0,
        4: 1,
        10: 2,
        139: 34,
        159: -1,
    }
    for qtrack, track in expected.items():
        require(image.qtrack_to_track(qtrack) == track, f"qtrack {qtrack} mapped to wrong track")
    require(image.read_qtrack(159) == b"",
            "an out-of-range qtrack must not read the final physical track")
    before = bytes(image.data)
    image.write_qtrack(159, bytes([0xFF]) * GENERATED_TRACK_BYTES)
    require(bytes(image.data) == before,
            "an out-of-range qtrack must not write the final physical track")


def run() -> int:
    tests = [
        test_c_constants_and_source_contract,
        test_standard_images_are_memory_cached_like_applewin,
        test_applewin_size_validation_and_2mg_contract,
        test_media_change_flush_duplicate_and_rotation_contract,
        test_empty_or_disabled_disk2_track_requests_stay_quiet,
        test_pl_empty_drive_returns_changing_latch_noise,
        test_disk2_sound_recal_and_volume_contract,
        test_disk2_sound_zero_length_retime_contract,
        test_disk2_write_protect_visual_contract,
        test_sector_order_tables_match_applewin,
        test_6and2_round_trip_for_varied_sector_data,
        test_dsk_and_po_tracks_have_applewin_layout_and_decode_correctly,
        test_dsk_and_po_writeback_round_trip_full_tracks,
        test_dsk_and_po_writeback_accepts_gap_splice_noise,
        test_dsk_and_po_writeback_keeps_stored_bytes_for_bad_sectors,
        test_nib_passthrough_read_and_write,
        test_pl_standard_stream_advance_matches_applewin_readwrite,
        test_pl_standard_partial_read_matches_applewin_threshold,
        test_pl_pending_track_and_standard_miss_are_retryable,
        test_qtrack_mapping_leaves_outer_tracks_unavailable,
    ]
    failures = []
    for test in tests:
        try:
            test()
        except TestFailure as exc:
            failures.append((test.__name__, str(exc)))
            print(f"FAIL {test.__name__}: {exc}")
        else:
            print(f"PASS {test.__name__}")
    if failures:
        print(f"disk2 standard tests: {len(tests) - len(failures)} of "
              f"{len(tests)} passed; {len(failures)} failed")
        return 1
    print(f"disk2 standard tests: {len(tests)} passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(run())
