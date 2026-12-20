#!/usr/bin/env python3
"""Exercise the production SmartPort cache and image I/O code on a host C compiler."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SERVICE = ROOT / "ps_sources" / "frontend" / "smartport_service.c"
HARNESS = ROOT / "scripts" / "fixtures" / "smartport_cache_harness.c"


def cache_source() -> str:
    """Keep the DDR mapping and FatFs at the harness boundary."""
    source = SERVICE.read_text(encoding="utf-8")
    header = SERVICE.with_suffix(".h").read_text(encoding="utf-8")

    def function(name):
        definitions = list(re.finditer(r"^(?:static )?\w+ " + name + r"\(", source, re.M))
        start = definitions[-1].start()
        return source[start:source.index("\n}", start) + 2]

    constants = re.findall(
        r"^#define (?:SP_(?:BLOCK_SIZE|RAMDISK_\w+|CACHE_DDR_BASE|CACHE_BLOCK_COUNT|"
        r"MAX_DEVICES|IMAGE_PATH_MAX|2MG_\w+)|SMARTPORT_SERVICE_ALL_DEVICES|SMARTPORT_SERVICE_ERR_\w+)\s+[^\n]+",
        source + "\n" + header, re.M)
    return "\n".join([
        *constants,
        source[source.index("#define SP_ST_IN_COUNT"):source.index("#define SP_CTL_POP_IN")],
        "#define CARD_MACHINE_MODE_IIE 2U",
        "static uint32_t machine_mode = CARD_MACHINE_MODE_IIE;",
        "static uint32_t status_word = SP_ST_READY | (512U << 16);",
        "#define REG_READ(reg) machine_mode",
        "static uint32_t sp_hw_status(void) { return status_word; }",
        source[source.index("#define SP_READAHEAD_BLOCKS"):source.index("#define SP_STATUS_DDR_BASE")],
        source[source.index("typedef struct {\n    FIL"):source.index("static uint32_t g_uart_base")],
        *re.findall(r"^static (?:sp_device_t|sp_cache_entry_t|uint32_t) "
                    r"g_(?:devices\[|cache|fill_|prefetch_|write_(?:sync|data_sync|error)_count).*?;",
                    source, re.M),
        function("le32_load"),
        function("image_parse_layout"),
        function("device_index_from_ptr"),
        function("cache_addr_for_index"),
        function("sp_cache_invalidate_device"),
        function("sp_seek_image_blocks"),
        "#ifdef TEST_RAM32",
        source[source.index("#define SP_CRCLOG_SIZE"):source.index("static uint32_t sp_block_crc")],
        function("sp_block_crc"),
        function("sp_crclog_add2"),
        function("sp_crclog_add"),
        function("smartport_service_verify_crclog"),
        "#endif",
        function("sp_prefetch_read"),
        function("sp_cache_get_block"),
        function("sp_prefetch_next"),
        function("sp_read_command_block"),
        function("sp_sync_overwrite"),
        function("sp_write_block_to_image"),
        "#ifdef TEST_RAM32",
        function("sp_prepare_dma_source"),
        source[source.index("static uint8_t ascii_lower"):source.index("static uint32_t le32_load")],
        *[function(name) for name in (
            "service_device_to_index", "sp_image_path_duplicate", "close_device",
            "load_device", "load_all_devices", "sp_ramdisk_bitmap_mark_used",
            "sp_ramdisk_format", "sp_ramdisk_refresh", "smartport_service_set_image_path",
            "smartport_service_reset_media")],
        "#endif",
    ])


def run_cache_tests(bsp=None):
    compiler = shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
    if not compiler and Path("C:/msys64/ucrt64/bin/gcc.exe").is_file():
        compiler = "C:/msys64/ucrt64/bin/gcc.exe"
    if not compiler:
        raise RuntimeError("Install a C compiler to run the SmartPort cache harness")
    env = os.environ.copy()
    env["PATH"] = str(Path(compiler).parent) + os.pathsep + env["PATH"]
    with tempfile.TemporaryDirectory(prefix="smartport_cache_") as tmp:
        (Path(tmp) / "smartport_cache_under_test.h").write_text(cache_source(), encoding="utf-8")
        exe = Path(tmp) / ("test_cache.exe" if os.name == "nt" else "test_cache")
        for size in (512, 4096):
            subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-O2", f"-DFF_MAX_SS={size}", "-I", tmp, str(HARNESS),
                            "-o", str(exe)], check=True, env=env)
            subprocess.run([str(exe)], check=True, env=env)
        if bsp:
            # Compile the board's unmodified FatFs with a RAM-backed diskio.
            # Only the CPU support headers get replaced on the host.
            src = bsp / "libsrc" / "xilffs" / "src"
            for name in ("xilffs_config.h", "xparameters.h"):
                shutil.copyfile(bsp / "include" / name, Path(tmp) / name)
            for name in ("xil_util", "xil_io", "xil_printf", "xstatus"):
                (Path(tmp) / (name + ".h")).touch()
            (Path(tmp) / "xil_types.h").write_text(
                # Initialize MinGW first, then let ff.h select C99 integer types.
                "#include <stdint.h>\n#undef _WIN32\ntypedef uint32_t u32;\n#define INLINE inline\n"
                "#define XIL_BUILD_VERSION(a,b) (((a)<<16)|(b))\n", encoding="ascii")
            (Path(tmp) / "xil_cache.h").write_text(
                "#define Xil_DCacheFlushRange(addr,size) ((void)0)\n", encoding="ascii")
            subprocess.run([compiler, "-std=c11", "-O2", "-fno-strict-aliasing",
                            "-DSDT", "-I", tmp, "-I", str(src / "include"),
                            str(src / "ff.c"), str(src / "ffunicode.c"),
                            str(HARNESS.with_name("smartport_fatfs_harness.c")),
                            "-o", str(exe)], check=True, env=env)
            subprocess.run([str(exe)], check=True, env=env)
            disk2 = SERVICE.with_name("disk2_service.c").read_text()
            (Path(tmp) / "disk2_under_test.h").write_text(disk2[disk2.index("#define DISK2_BASE"):])
            subprocess.run([compiler, "-std=c11", "-O2", "-fno-strict-aliasing", "-DSDT",
                            "-I", tmp, "-I", str(src / "include"), str(src / "ff.c"),
                            str(src / "ffunicode.c"), str(ROOT / "ps_sources/lib/crc32.c"),
                            str(HARNESS.with_name("disk2_fatfs_harness.c")), "-o", str(exe)],
                           check=True, env=env)
            subprocess.run([str(exe)], check=True, env=env)
            (Path(tmp) / "xiltimer.h").write_text(
                "typedef uint64_t XTime;\n#define COUNTS_PER_SECOND 1000U\n"
                "#define XTime_GetTime(p) (*(p) = 10U)\n")
            subprocess.run([compiler, "-std=c11", "-O2", "-fno-strict-aliasing", "-DSDT",
                            "-I", tmp, "-I", str(src / "include"), str(src / "ff.c"),
                            str(src / "ffunicode.c"), str(HARNESS.with_name("ftp_fatfs_harness.c")),
                            "-o", str(exe)], check=True, env=env)
            subprocess.run([str(exe)], check=True, env=env)


def test_smartport_cache():
    run_cache_tests()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bsp", type=Path, help="also test against a generated xilffs BSP")
    run_cache_tests(parser.parse_args().bsp)
