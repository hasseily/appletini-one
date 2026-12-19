#!/usr/bin/env python3
"""Check the clock key, ROM ownership, serial transfers and reply timing."""

from pathlib import Path
import shutil
import subprocess
from test_joystick_config_menu import function
from test_onee_input_service import find_native_c_compiler

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build/no_slot_clock_sim"


def run(tool, *args):
    executable = shutil.which(tool + ".bat") or shutil.which(tool)
    if not executable:
        raise RuntimeError(f"Cannot find {tool}")
    result = subprocess.run([executable, *args], cwd=BUILD, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (BUILD / f"{tool}.log").write_text(result.stdout, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(result.stdout)
    return result.stdout


def check_dates():
    lib = ROOT / "ps_sources/lib"
    control = (ROOT / "ps_sources/frontend/no_slot_clock_control.c").read_text()
    (BUILD / "xiicps.h").write_text("typedef int XIicPs;\n")
    src = BUILD / "dates.c"
    src.write_text(r"""
#include <assert.h>
#include "rtc_pcf8563.h"
static unsigned calls, write_seq;
static uint64_t date;
#define REG_READ(a) ((a) == CARD_CTRL_NSC_WRITE_SEQ_REG ? write_seq : \
                     (uint32_t)(date >> ((a) == CARD_CTRL_NSC_TIME_HI_REG ? 32 : 0)))
#define REG_WRITE(a,v) ((void)(v))
int rtc_pcf8563_write_time(XIicPs *bus, const rtc_pcf8563_time_t *t)
{ ++calls; return 0; }
""" + function((lib / "rtc_pcf8563.c").read_text(), "rtc_pcf8563_weekday_from_ymd")
        + control[control.index("#ifndef APPLE_DEBUG_BASE"):] + r"""
int main(void) {
    XIicPs bus;
    rtc_pcf8563_time_t t;
    uint64_t bad[] = {0x2400290012000000ULL, 0x2302290012000000ULL,
                      0x2402290080000000ULL, 0x24022900120a0000ULL};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        date = bad[i]; ++write_seq;
        assert(no_slot_clock_control_poll_apple_write(&bus, &t) == -1 && !calls);
    }
    date = 0x24022900b2000000ULL; ++write_seq;
    assert(no_slot_clock_control_poll_apple_write(&bus, &t) == 1 && calls == 1);
    assert(t.hour == 12 && t.wday == 4 && t.day == 29);
}
""")
    exe = BUILD / "dates.exe"
    subprocess.run([str(find_native_c_compiler()), "-I", str(BUILD), "-I", str(lib),
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def main():
    BUILD.mkdir(parents=True, exist_ok=True)
    check_dates()
    run("xvlog", "--sv", str(ROOT / "hdl/globals.sv"),
        str(ROOT / "hdl/apple/no_slot_clock.sv"),
        str(ROOT / "hdl/sim/tb_no_slot_clock.sv"))
    run("xelab", "tb_no_slot_clock", "-s", "nsc_sim", "--timescale", "1ns/1ps")
    output = run("xsim", "nsc_sim", "--runall")
    if "NO SLOT CLOCK PASS" not in output or "Fatal:" in output or "Error:" in output:
        raise RuntimeError(output)
    print(next(line for line in output.splitlines() if "NO SLOT CLOCK PASS" in line))


if __name__ == "__main__":
    main()
