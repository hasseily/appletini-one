#!/usr/bin/env python3
"""Source checks for the fail-closed IIgs PS policy."""

import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

from test_joystick_config_menu import function
from test_onee_input_service import find_native_c_compiler


ROOT = Path(__file__).resolve().parents[1]
FRONTEND = ROOT / "ps_sources" / "frontend"


class TestFailure(AssertionError):
    pass


def read(name: str) -> str:
    return (FRONTEND / name).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise TestFailure(message)


def between(source: str, start: str, end: str) -> str:
    first = source.find(start)
    last = source.find(end, first + len(start))
    require(first >= 0 and last > first, f"could not isolate {start}")
    return source[first:last]


def test_machine_policy_is_fail_closed() -> None:
    source = read("boot_menu_service.c")
    header = read("boot_menu_service.h")

    require("CARD_CTRL_IIGS_SLOT_MAP_REG" in source and
            "CARD_CTRL_IIGS_SLOT_MAP_VALID_BIT" in source and
            "BOOT_MENU_MACHINE_ID_FAULT" in source and
            "BOOT_MENU_IIGS_SLOT_CONFIG_FAULT" in source,
            "PS must use the live map and reject boot-report faults")
    require("boot_menu_service_host_bus_master_allowed" in header,
            "one central API must decide whether host bus mastering is safe")
    allowed = function(source, "boot_menu_service_host_bus_master_allowed")
    require("CARD_MACHINE_MODE_IIPLUS" in allowed and
            "CARD_MACHINE_MODE_IIE" in allowed and
            "g_machine_identity_fault == 0U" in allowed and
            "CARD_MACHINE_MODE_IIGS" not in allowed,
            "only II/II+ and IIe with valid identity may use host bus masters")
    probe = function(source, "boot_menu_service_gs_probe_allowed")
    require("board_revision_current() == BOARD_REV_B1" in probe and
            "g_machine_identity_fault == 0U" in probe and
            "CARD_MACHINE_MODE_IIGS" in probe,
            "the IIgs probe needs a B1 board, a IIgs and valid identity")
    uart = read("uart_control.c")
    transfer = function(uart, "gs_probe_transfer")
    require("boot_menu_service_gs_probe_allowed() == 0U" in transfer and
            transfer.count("CARD_CTRL_GS_PROBE_ARM_KEY") >= 3 and
            "CARD_CTRL_GS_PROBE_SCRATCH_CAP" in transfer and
            "CARD_CTRL_GS_PROBE_ATTEMPTED_BIT" in transfer and
            "if (argc == 3) {" in uart and
            'if (str_ieq(argv[2], "scratch")) mode = GS_SCRATCH;' in uart and
            "CARD_CTRL_GS_PROBE_EXTENDED_CAP" in transfer,
            "the B1 probe must disarm per command and accept no scratch arguments")
    observe = function(source, "machine_observe_status")
    require("CARD_CTRL_IIGS_PROFILE_ID_FAULT_BIT" in observe and
            "BOOT_MENU_MACHINE_ID_FAULT" in observe,
            "PS must reject a hardware identity fault")
    require("g_iigs_seen" in source and
            "machine: IIgs identity latched" in source,
            "an IIgs report must latch the strict policy")


def test_aux_and_machine_override_are_safe() -> None:
    source = read("boot_menu_service.c")
    uart = read("uart_control.c")

    aux = between(source,
                  "static void machine_refresh_aux_policy",
                  "static void machine_apply_mode")
    require("const uint8_t want" in aux and
            "boot_menu_service_host_bus_master_allowed() != 0U" in aux,
            "physical base aux must require the safe host policy")
    require("onee_service_isolation_confirmed() != 0U" in aux and
            "vtw_service_session_active() != 0U" in aux and
            "g_aux_card_present == 0U" in aux,
            "RamWorks may bypass host identity only on the isolated ONE//e bus")
    force = between(source,
                    "void boot_menu_service_force_machine_mode",
                    "uint8_t boot_menu_service_machine_forced")
    require("mode != (int)CARD_MACHINE_MODE_IIGS" in force,
            "the bench override must only make policy stricter")
    require("machine force iie: REFUSED" in uart and
            "machine force iiplus: REFUSED" in uart,
            "UART must refuse unsafe machine overrides")


def test_requested_and_effective_card_state_are_separate() -> None:
    main = read("main.c")

    require("g_card_slot_enable_mask" in main and
            "g_card_slot_effective_mask" in main and
            "card_control_apply_slot_policy" in main,
            "saved slot requests must be kept apart from the live GS mask")
    apply_policy = between(main,
                           "static void card_control_apply_slot_policy",
                           "static void card_control_write_slot_mask")
    require("boot_menu_service_slot_io_allowed" in apply_policy and
            "boot_menu_service_slot_rom_allowed" in apply_policy and
            "iigs_virtual_slots != 0U ? capable : effective" in apply_policy,
            "GS requested slots reach hardware while PS keeps separate effective status")
    require("control_onee_isolated()" in apply_policy and
            "effective = capable;" in apply_policy,
            "ONE//e must keep the requested logical slots on its private bus")
    slot5 = function(main, "control_apply_slot5_service")
    require("g_card_slot_effective_mask" in slot5 and
            "boot_menu_service_host_bus_master_allowed" in slot5 and
            "control_onee_isolated()" in slot5 and
            "control_iigs_virtual_slots_active()" in slot5,
            "private slot-5 modes survive remaps, while AD8088 still requires DMA permission")
    refresh = function(main, "control_refresh_machine_policy")
    require("boot_menu_service_iigs_slot_map" in refresh and
            "((uint32_t)onee_isolated << 15)" in refresh and
            "logical I/O" in refresh and "logical ROM" in refresh,
            "machine, live I/O and ROM mapping, and ONE//e changes refresh PS policy")


def test_slot_features_follow_ownership() -> None:
    main = read("main.c")

    clock = between(main,
                    "static void control_apply_clock_policy",
                    "static void control_set_clock_enabled")
    supersprite = between(main,
                          "static void control_apply_supersprite_policy",
                          "static void control_set_supersprite_enabled")
    ssc = between(main,
                  "static void control_apply_ssc_policy",
                  "static void control_set_ssc_enabled")
    for body, name in ((clock, "no-slot clock"), (supersprite, "SuperSprite"),
                       (ssc, "SSC")):
        require("control_onee_isolated()" in body and
                "control_iigs_virtual_slots_active()" in body,
                f"{name} must keep its hardware intent across valid remaps and on ONE//e")


def test_host_memory_writers_are_blocked() -> None:
    uart = read("uart_control.c")
    sdd = read("usb_sdd_service.c")
    main = read("main.c")

    peek = between(uart, "static int dma_peek_raw_read",
                   "static int dma_probe_write")
    probe = between(uart, "static int dma_probe_write",
                    "int uart_control_dma_bus_write")
    shared = between(uart, "int uart_control_dma_bus_write",
                     "static int parse_rtc_datetime")
    for body, name in ((peek, "peek"), (probe, "probe"), (shared, "shared write")):
        require("boot_menu_service_host_bus_master_allowed()" in body,
                f"DMA {name} must fail closed before touching its registers")
    require("dma host access: BLOCKED by machine policy" in uart,
            "UART commands must report the safety block")
    require("boot_menu_service_host_bus_master_allowed() == 0U" in sdd and
            "SddRamBlocked" in sdd,
            "USB SDD host-memory writes must be rejected and counted")
    require("boot_menu_service_host_bus_master_allowed() != 0U" in main and
            "uart_control_dma_bus_write(0xC029U, 0x01U)" in main,
            "the reset-time C029 write must require an allowed host bus master")


def test_vtw_and_ad8088_recheck_policy_while_running() -> None:
    vtw = read("vtw_service.c")
    ad8088 = read("ad8088_service.c")

    live = between(vtw, "static vtw_ctrl_live_result_t vtw_apply_ctrl_live",
                   "static uint8_t vtw_onee_isolation_confirmed")
    poll = between(vtw, "void vtw_service_poll(void)",
                   "void vtw_service_uart_status")
    require("boot_menu_service_host_bus_master_allowed() == 0U" in live and
            "REG_WRITE(CARD_CTRL_VTW_CTRL_REG, 0U)" in live,
            "live vTW updates must clear CTRL after a restricted identity")
    require("boot_menu_service_host_bus_master_allowed() == 0U" in poll and
            "vtw_session_stop(\"machine safety policy\")" in poll,
            "every host vTW state must stop when the policy turns strict")
    set_enabled = between(ad8088, "void ad8088_service_set_enabled",
                          "uint8_t ad8088_service_is_enabled")
    ad_poll = between(ad8088, "void ad8088_service_poll(void)",
                      "void ad8088_service_uart_status")
    require("boot_menu_service_host_bus_master_allowed() == 0U" in set_enabled and
            "onee_service_isolation_confirmed() == 0U" in set_enabled and
            "AD8088_CONTROL_CANCEL_BUS" in set_enabled,
            "AD8088 enable must fail closed outside isolated ONE//e")
    require("boot_menu_service_host_bus_master_allowed() == 0U" in ad_poll and
            "onee_service_isolation_confirmed() == 0U" in ad_poll and
            "ad8088_service_set_enabled(0U)" in ad_poll,
            "AD8088 must stop if neither safe host nor ONE//e owns its bus")


def test_onee_bypass_requires_full_isolation() -> None:
    onee = read("onee_service.c")
    header = read("onee_service.h")

    confirmed = between(onee,
                        "uint8_t onee_service_isolation_confirmed",
                        "\n}\n")
    for bit in (
            "CARD_CTRL_ONEE_STATUS_REQUEST_BIT",
            "CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT",
            "CARD_CTRL_ONEE_STATUS_ISOLATED_BIT",
            "CARD_CTRL_ONEE_STATUS_SELECTED_BIT",
            "CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT"):
        require(bit in confirmed, f"ONE//e safe path must require {bit}")
    require("CARD_CTRL_ONEE_STATUS_OUTPUTS_OFF_BIT" in confirmed and
            "CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT" in confirmed and
            "CARD_CTRL_ONEE_STATUS_LOCKOUT_BIT" in confirmed and
            "CARD_CTRL_ONEE_STATUS_APPLE_POWER_BIT" in confirmed and
            "onee_status_pl_ready(g_status) != 0U" in confirmed and
            "onee_inhibit_reason(g_status) == CARD_CTRL_ONEE_INHIBIT_NONE" in confirmed,
            "ONE//e bypass must reject faults, hazards, and invalid PL status")
    require("onee_service_isolation_confirmed" in header,
            "ONE//e must publish one shared isolation decision")


def test_automatic_policy_before_reset_release() -> None:
    menu = read("config_menu.c")
    main = read("main.c")
    require("iigs_slot3_profile" not in menu and menu.count("host.iigs.slot3") == 1
            and 'strcmp(key, "host.iigs.slot3") != 0' in menu,
            "ignore the old saved key")
    require("REG_WRITE(CARD_CTRL_IIGS_PROFILE_REG" not in main
            and main.index("vtw_service_prepare_boot_start();") <
                main.index("card_control_mark_cpu0_ready();"),
            "prepare the ROM before releasing the CPU")


def test_native_scratch_probe() -> None:
    compiler = Path(os.environ["CC"]) if "CC" in os.environ else find_native_c_compiler()
    require(compiler is not None, "set CC to a native C compiler to run the probe test")
    uart = read("uart_control.c")
    code = r"""
#include <assert.h>
#include "card_control_regs.h"
static unsigned armed, index_q, attempts, commands, fault, test_mode;
static uint32_t status;
static unsigned boot_menu_service_gs_probe_allowed(void) { return fault != 1; }
static uint32_t REG_READ(uint32_t reg)
{
    if (reg == CARD_CTRL_GS_BOOT_REG) return fault == 15 ? 0x19000009U : 0x19000000U;
    static const uint8_t seed[] = {0xD3,0x6C,0x96,0x39,0x5A,0xC6,0x69,0x93,0x2C};
    static const uint8_t program[] = {
        0xD3,0x6C,0x96,0xB0,0x18,0xFB,0xAF,0x0B,0x23,0,0x49,0xFF,
        0x8F,0x0B,0x23,0,0xEA,0x80,0xFE,0x5A,0xC6,0x69,0x93,0x2C
    };
    if (reg == CARD_CTRL_GS_PROBE_CTRL_REG)
        return (fault == 2 ? 32 : fault == 13 ? 96 : 224) | (armed && fault != 3 ? 16 : 0);
    if (reg == CARD_CTRL_GS_PROBE_CMD_REG) return status;
    if (test_mode > 1) {
        assert(reg == CARD_CTRL_GS_PROBE_DATA_REG && !armed && index_q < 24);
        if (test_mode == GS_BANK) {
            if (index_q >= 9) return 0x1E0U + index_q + (attempts && fault == 11);
            return 0x100 | (index_q == 4 ? 0xB1 : seed[index_q]);
        }
        uint32_t b = program[index_q];
        if (test_mode == GS_BANKCPU) {
            if (index_q == 3) b = 0xB6;
            if (index_q == 20) b = attempts ? 0xA5 : 0x5A;
            if (index_q == 7) b = (attempts && fault == 14) ? 0 : 0xFA;
            return 0x100 | b;
        }
        if (index_q == 3) b = test_mode == GS_CPU ? 0x16 : test_mode == GS_HANDOFF ? 0x48 : 0xB0;
        if (attempts && ((test_mode == GS_CPU && index_q == 19) ||
            (test_mode == GS_BLOCK && index_q >= 4 && index_q < 20))) b ^= 0xFF;
        return 0x100 | b;
    }
    assert(reg == CARD_CTRL_GS_PROBE_DATA_REG && !armed && index_q < 9);
    if (fault == 4 && index_q == 8) return 0x100;
    if (fault == 5 && index_q == 1) return seed[index_q];
    if (fault == 6 && attempts && index_q == 0) return 0x100;
    return 0x100 | (attempts && index_q == 4 ? 0xA5 : seed[index_q]);
}
static void REG_WRITE(uint32_t reg, uint32_t value)
{
    if (reg == CARD_CTRL_GS_PROBE_CTRL_REG) {
        assert((value & ~1U) == 0x65D30000U);
        assert(armed != (value & 1U));
        armed = value & 1U;
    } else if (reg == CARD_CTRL_GS_PROBE_CMD_REG) {
        assert(armed && ++commands <= 2);
        if (test_mode > 1) {
            static const uint32_t words[] = {0,0,0xD11822F8U,0xD2090340U,0xD31822F8U,0xD41822F8U,0xD51822F8U};
            status = test_mode == GS_BANK ? 0x40120000U : 0x40180000U;
            if (commands == 1) {
                assert(value == (test_mode == GS_BANK ? 0x80120340U : 0x801822F8U));
            } else {
                assert(value == words[test_mode] && ++attempts == 1);
                status |= test_mode << 8;
                if (test_mode != GS_HANDOFF) status |= 0x20000000U;
                if (test_mode == GS_CPU) status |= fault == 12 ? 12U : 13U;
                if (test_mode == GS_BANKCPU) status |= 28U;
            }
        } else if (commands == 1) {
            assert(value == 0x80090340U);
            status = 0x40090000U;
        } else {
            assert(value == 0xED090340U && ++attempts == 1);
            status = 0x60090100U;
            if (fault == 7) status = 0x40090000U; /* stale read */
            if (fault == 8) status = 0x80000000U; /* timeout */
            if (fault == 9) status = 0x45090000U; /* changed marker */
            if (fault == 10) status = 0x63000000U; /* grant lost */
        }
    } else {
        assert(reg == CARD_CTRL_GS_PROBE_DATA_REG && !armed);
        index_q = value;
    }
}
"""
    code += function(uart, "gs_probe_transfer") + function(uart, "gs_probe_diagnostic")
    code += r"""
int main(void)
{
    static const int expected[] = {9,-1,-1,-1,-5,-5,-6,-8,-8,-5,-3};
    uint16_t samples[32];
    for (fault = 0; fault < sizeof(expected)/sizeof(*expected); fault++) {
        status = attempts = commands = 0;
        assert(gs_probe_diagnostic(GS_SCRATCH, samples) == expected[fault]);
        assert(!armed && attempts == (fault == 0 || fault >= 6));
    }
    status = 0;
    commands = 0;
    assert(gs_probe_transfer(0x0341, 9, samples, 1) == -1);
    assert(gs_probe_transfer(0x0340, 8, samples, 1) == -1);
    assert(gs_probe_transfer(0xBFFF, 2, samples, GS_PEEK) == -4);
    assert(gs_probe_transfer(0xC0D8, 32, samples, GS_PEEK) == -4);
    assert(gs_probe_transfer(0xCFFF, 1, samples, GS_PEEK) == -4);
    assert(gs_probe_transfer(0xFFFF, 2, samples, GS_PEEK) == -4);
    assert(!armed && !commands);
    for (test_mode = GS_BLOCK; test_mode <= GS_BANKCPU; test_mode++) {
        fault = commands = attempts = status = 0;
        assert(gs_probe_diagnostic(test_mode, samples) == (test_mode == GS_BANK ? 18 : 24));
        assert(!armed && commands == 2 && attempts == 1);
    }
    test_mode = GS_BANK;
    fault = 11;
    commands = attempts = 0;
    assert(gs_probe_diagnostic(test_mode, samples) == -6);
    test_mode = GS_CPU;
    fault = 12;
    commands = attempts = 0;
    assert(gs_probe_diagnostic(test_mode, samples) == -7);
    assert(!armed);
    test_mode = GS_BANKCPU;
    fault = 13;
    commands = attempts = status = 0;
    assert(gs_probe_diagnostic(test_mode, samples) == -1 && !armed && !commands);
    fault = 14;
    assert(gs_probe_diagnostic(test_mode, samples) == -6 && !armed);
    fault = 15;  /* Independent reads must not disarm a running cache-off boot. */
    attempts = commands = 0;
    armed = 1;
    assert(gs_probe_transfer(0x800, 1, samples, GS_PEEK) == -1 && armed && !commands);
    return 0;
}
"""
    run_native_test(compiler, code, "gs_probe")


def test_native_slot_policy() -> None:
    compiler = Path(os.environ["CC"]) if "CC" in os.environ else find_native_c_compiler()
    require(compiler is not None, "set CC to a native C compiler to run the policy test")
    boot = read("boot_menu_service.c")
    main = read("main.c")
    definitions = "\n".join(re.findall(
        r"^#define BOOT_MENU_(?:MMIO_BASE|REG_IIGS_SLOT_CONFIG|MACHINE_ID_FAULT|IIGS_SLOT_CONFIG_FAULT) +.*$",
        boot, re.M))
    code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "card_control_regs.h"
#define CONFIG_SLOT5_PROCESSOR_Z80 0U
#define CONFIG_SLOT5_PROCESSOR_AD8088 1U
#define CONFIG_SLOT5_PROCESSOR_TRANSPORTER 2U
#define UART0_BASE 0U
#define CARD_CTRL_AUX_PROBE_REG CARD_CTRL_REG_ADDR(0x6AU)
"""
    code += definitions + r"""

static uint8_t g_machine_mode_applied = CARD_MACHINE_MODE_UNKNOWN;
static uint8_t g_machine_identity_fault;
static uint8_t g_iigs_policy_fault_seen;
static uint8_t g_machine_id_raw, g_iigs_seen, g_machine_forced;
static uint8_t g_aux_provide_applied, g_aux_card_present, g_aux_probe_seen;
static uint32_t g_iigs_slot_map;
static uint8_t g_slot5_processor;
static uint32_t g_card_slot_enable_mask;
static uint32_t g_card_slot_effective_mask;
static uint32_t g_host_policy_snapshot = UINT32_MAX;
static uint8_t g_clock_requested, g_ssc_requested, g_supersprite_requested;
static uint8_t z80, ad8088, pct, clock_enabled, disk2_enabled, isolated;
static uint32_t host_map, host_fault, host_profile, slot_enable_reg, feature_reg;
static uint32_t reset_release;
static unsigned boot_preparations;
static unsigned rtc_updates;
static unsigned z80_changes, pct_changes;
static int g_rtc;

static uint32_t REG_READ(uint32_t reg)
{
    switch (reg) {
    case CARD_CTRL_IIGS_SLOT_MAP_REG: return host_map;
    case CARD_CTRL_IIGS_PROFILE_REG: return host_profile;
    case CARD_CTRL_AUX_PROBE_REG: return 0U;
    case BOOT_MENU_REG_IIGS_SLOT_CONFIG: return host_fault;
    case CARD_CTRL_FEATURE_ENABLE_REG: return feature_reg;
    default: assert(false); return 0;
    }
}

static void REG_WRITE(uint32_t reg, uint32_t value)
{
    switch (reg) {
    case CARD_CTRL_SLOT_ENABLE_REG: slot_enable_reg = value; return;
    case RESET_RELEASE_REG: reset_release = value; return;
    case CARD_CTRL_FEATURE_ENABLE_REG: feature_reg = value; return;
    default: assert(false); return;
    }
}

static void uart_puts(uint32_t uart, const char *text) { (void)uart; (void)text; }
static void uart_putdec(uint32_t uart, uint32_t value) { (void)uart; (void)value; }
static void uart_puthex(uint32_t uart, uint32_t value) { (void)uart; (void)value; }
static void machine_apply_mode(uint8_t mode) { g_machine_mode_applied = mode; }
static void machine_refresh_aux_policy(void) {}
static void machine_refresh_boot_rom_policy(void) {}
static void vtw_service_prepare_boot_start(void) { ++boot_preparations; }
static uint8_t vtw_service_session_active(void) { return 0U; }
static uint8_t control_onee_isolated(void) { return isolated; }
static uint32_t http_service_filter_slot_mask(uint32_t mask) { return mask; }
static void no_slot_clock_control_set_enabled(uint8_t enable) { clock_enabled = enable; }
static void no_slot_clock_control_publish_rtc(const int *rtc) { (void)rtc; ++rtc_updates; }
static uint8_t applicard_service_is_enabled(void) { return z80; }
static void applicard_service_set_enabled(uint8_t enable) { ++z80_changes; z80 = enable; }
static uint8_t ad8088_service_is_enabled(void) { return ad8088; }
static void ad8088_service_set_enabled(uint8_t enable) { ad8088 = enable; }
static void pc_transporter_service_set_enabled(bool enable)
{
    if (pct != enable) {
        ++pct_changes;
        pct = enable;
    }
}
static void vtw_service_set_disk2_config_enabled(uint8_t enable) { disk2_enabled = enable; }
"""
    for name in ("machine_mode_from_id", "machine_refresh_iigs_slot_policy",
                 "machine_observe_status", "boot_menu_service_machine_mode",
                 "boot_menu_service_host_bus_master_allowed", "machine_slot_allowed",
                 "boot_menu_service_slot_io_allowed", "boot_menu_service_slot_rom_allowed",
                 "boot_menu_service_iigs_slot_map"):
        code += function(boot, name)
    for name in ("card_control_mark_cpu0_ready",
                 "control_iigs_virtual_slots_active", "card_control_apply_slot_policy",
                 "control_apply_slot5_service", "control_apply_disk2_policy",
                 "control_apply_clock_policy", "control_apply_supersprite_policy",
                 "control_apply_ssc_policy", "control_refresh_machine_policy"):
        code += function(main, name)
    startup = function(main, "main")
    startup_gate = between(startup, "    vtw_service_prepare_boot_start();",
                           "    config_menu_start_boot_dhcp(&config_menu);")
    code += "\nstatic void startup_release(void) {\n" + startup_gate + "}\n"
    code += r"""
static void apply(void)
{
    machine_refresh_iigs_slot_policy();
    card_control_apply_slot_policy();
    control_apply_slot5_service((g_card_slot_enable_mask & (1U << 5)) != 0U);
    control_apply_disk2_policy();
    control_apply_clock_policy();
    control_apply_supersprite_policy();
    control_apply_ssc_policy();
}

int main(void)
{
    startup_release();
    assert(reset_release == RESET_RELEASE_CPU0_READY_BIT && boot_preparations == 1U);

    const uint32_t requested = 0xF6U;
    const uint32_t features = CARD_CTRL_FEATURE_SUPERSPRITE_ENABLE_BIT |
                              CARD_CTRL_FEATURE_SSC_ENABLE_BIT;
    g_card_slot_enable_mask = requested;
    g_clock_requested = g_ssc_requested = g_supersprite_requested = 1U;
    apply();
    assert(slot_enable_reg == 0x80U && g_card_slot_effective_mask == 0U);
    assert(!z80 && !pct && !clock_enabled && !disk2_enabled && !feature_reg);
    assert(!boot_menu_service_host_bus_master_allowed());

    g_machine_mode_applied = CARD_MACHINE_MODE_IIGS;
    host_map = 0x808001F6U;
    apply();
    assert(slot_enable_reg == 0x80U && g_card_slot_effective_mask == 0x80U);
    assert(!z80 && !pct && !disk2_enabled);
    assert(clock_enabled && feature_reg == CARD_CTRL_FEATURE_SUPERSPRITE_ENABLE_BIT);
    rtc_updates = 0U;

    host_profile = CARD_CTRL_IIGS_CONFIRMED_BIT;
    host_map = 0xF6F601F6U;
    apply();
    assert(slot_enable_reg == requested && g_card_slot_effective_mask == requested);
    assert(z80 && !ad8088 && !pct && z80_changes == 1U);
    assert(clock_enabled && disk2_enabled && feature_reg == features && rtc_updates == 1U);
    assert(!boot_menu_service_host_bus_master_allowed());

    control_refresh_machine_policy();
    const unsigned rtc_updates_before_remap = rtc_updates;

    /* I/O and ROM can disagree. Then let the GS map every slot internal. */
    host_map = 0x00800180U;
    machine_refresh_iigs_slot_policy();
    control_refresh_machine_policy();
    assert(g_card_slot_effective_mask == 0x80U);
    assert(boot_menu_service_slot_io_allowed(7U) && !boot_menu_service_slot_rom_allowed(7U));
    host_map = 0x00000180U;
    machine_refresh_iigs_slot_policy();
    control_refresh_machine_policy();
    assert(g_card_slot_effective_mask == 0U && slot_enable_reg == requested);
    assert(z80 && z80_changes == 1U && clock_enabled && disk2_enabled && feature_reg == features);
    assert(rtc_updates == rtc_updates_before_remap);

    g_slot5_processor = CONFIG_SLOT5_PROCESSOR_TRANSPORTER;
    apply();
    assert(!z80 && pct && pct_changes == 1U);
    host_map = 0xF6F601F6U;
    apply();
    assert(pct && pct_changes == 1U && !ad8088);
    g_slot5_processor = CONFIG_SLOT5_PROCESSOR_AD8088;
    apply();
    assert(!pct && !ad8088 && slot_enable_reg == (requested & ~(1U << 5)));

    g_slot5_processor = CONFIG_SLOT5_PROCESSOR_TRANSPORTER;
    apply();
    assert(pct);
    host_fault = BOOT_MENU_MACHINE_ID_FAULT;
    apply();
    assert(!pct && !clock_enabled && !disk2_enabled && !feature_reg);
    assert(!g_card_slot_effective_mask && g_card_slot_enable_mask == requested);

    host_fault = 0U;
    g_machine_mode_applied = CARD_MACHINE_MODE_UNKNOWN;
    host_fault = BOOT_MENU_MACHINE_ID_FAULT;
    machine_observe_status(3U << 12);
    assert(g_machine_identity_fault && g_machine_mode_applied == CARD_MACHINE_MODE_UNKNOWN);
    assert(!boot_menu_service_host_bus_master_allowed());

    g_machine_identity_fault = 0U;
    host_fault = 0U;
    g_machine_id_raw = 0U;
    machine_observe_status(4U << 12);
    assert(g_iigs_seen && g_machine_mode_applied == CARD_MACHINE_MODE_IIGS);
    assert(boot_menu_service_iigs_slot_map() == host_map);
    host_profile |= CARD_CTRL_IIGS_PROFILE_ID_FAULT_BIT;
    machine_observe_status(4U << 12);
    assert(g_machine_identity_fault && !boot_menu_service_iigs_slot_map());

    g_slot5_processor = CONFIG_SLOT5_PROCESSOR_AD8088;
    isolated = 1U;
    apply();
    assert(ad8088 && slot_enable_reg == requested);
    puts("GS ownership, remaps, slot 5, host faults, and isolated ONE//e");
    return 0;
}
"""
    run_native_test(compiler, code, "iigs_policy")


def run_native_test(compiler: Path, code: str, name: str) -> None:
    with TemporaryDirectory() as tmp:
        source = Path(tmp) / (name + ".c")
        executable = Path(tmp) / (name + ".exe")
        source.write_text(code, encoding="utf-8")
        env = dict(os.environ, PATH=str(compiler.parent) + os.pathsep + os.environ.get("PATH", ""))
        subprocess.run([str(compiler), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-I", str(FRONTEND), str(source), "-o", str(executable)], env=env, check=True)
        subprocess.run([str(executable)], env=env, check=True)


TESTS = [
    test_machine_policy_is_fail_closed,
    test_aux_and_machine_override_are_safe,
    test_requested_and_effective_card_state_are_separate,
    test_slot_features_follow_ownership,
    test_host_memory_writers_are_blocked,
    test_vtw_and_ad8088_recheck_policy_while_running,
    test_onee_bypass_requires_full_isolation,
    test_automatic_policy_before_reset_release,
    test_native_scratch_probe,
    test_native_slot_policy,
]


def main() -> int:
    failed = 0
    for test in TESTS:
        try:
            test()
            print(f"PASS {test.__name__}")
        except TestFailure as exc:
            failed += 1
            print(f"FAIL {test.__name__}: {exc}")
    print(f"\n{len(TESTS) - failed}/{len(TESTS)} tests passed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
