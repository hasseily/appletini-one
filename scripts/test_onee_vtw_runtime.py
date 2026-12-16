#!/usr/bin/env python3
"""Focused source and native checks for the ONE//e vTW runtime path."""

import shutil
import subprocess
import sys
import textwrap
from pathlib import Path
from test_onee_input_service import find_native_c_compiler


REPO_ROOT = Path(__file__).resolve().parents[1]
FRONTEND = REPO_ROOT / "ps_sources" / "frontend"
VTW_C = FRONTEND / "vtw_service.c"
VTW_H = FRONTEND / "vtw_service.h"
ONEE_C = FRONTEND / "onee_service.c"
ONEE_H = FRONTEND / "onee_service.h"
MAIN_C = FRONTEND / "main.c"
BUILD = REPO_ROOT / "build" / "onee_vtw_runtime_test"


class TestFailure(AssertionError):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise TestFailure(message)


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def between(source: str, start_marker: str, end_marker: str) -> str:
    start = source.find(start_marker)
    end = source.find(end_marker, start + len(start_marker))
    require(start >= 0 and end > start,
            f"could not isolate {start_marker}")
    return source[start:end]


def test_real_runtime_hooks_are_bound_after_vtw_init() -> None:
    header = read(ONEE_H)
    main = read(MAIN_C)

    require("onee_service_runtime_suspend_fn" in header and
            "onee_service_runtime_running_fn" in header and
            "onee_runtime_start" in main and
            "return vtw_service_onee_start(" in main and
            "vtw_service_onee_suspend();" in main and
            "vtw_service_onee_stop();" in main and
            "return vtw_service_onee_running();" in main,
            "main must bind start, suspend, stop, and actual-running hooks")
    bind = main.find("onee_service_bind_runtime(onee_runtime_start,")
    require(bind > main.find("vtw_service_init(UART0_BASE);") and
            "onee_service_bind_runtime(NULL" not in main,
            "ONE//e hooks must be real and bound only after vTW init")


def test_cold_start_is_direct_and_isolation_first() -> None:
    source = read(VTW_C)
    start = between(source,
                    "uint8_t vtw_service_onee_start(",
                    "uint8_t vtw_service_onee_set_paused")

    isolate = start.find("vtw_onee_isolation_confirmed() == 0U")
    reset = start.find("vtw_onee_ctrl_value(0U, 1U)")
    cold = start.find("vtw_shadow_force_cold_start(1U)")
    rom = start.find("vtw_shadow_load_fixed_rom(0U, 1U)")
    video_patch = start.find("boot_menu_service_apply_video_rom_patch();")
    reset_release = start.find("vtw_onee_ctrl_value(0U, 0U)")
    core_release = start.find("vtw_onee_ctrl_value(1U, 0U)")
    require(0 <= isolate < reset < cold < rom < video_patch <
            reset_release < core_release,
            "ONE//e must confirm isolation, hold reset, cold-load and patch, then release the core")
    require("g_state != VTW_ST_IDLE" in start and
            "CARD_CTRL_VTW_STATUS_ENABLE_EFF" in start and
            "CARD_CTRL_VTW_STATUS_CORE_RUN" in start,
            "start must exclude a host session and prove the core was released")

    forbidden = (
        "boot_menu_service_machine_mode",
        "boot_menu_service_slot7_handed_off",
        "CARD_CTRL_VTW_STATUS_BUS_OWNED",
        "VTW_ST_TAKE_BUS",
        "VTW_RES_HOLD_MS",
        "XTime_GetTime",
    )
    require(all(token not in start for token in forbidden),
            "ONE//e start must not use host identity, /DMA, physical reset timing, or handoff")


def test_rom_and_cold_signature_helpers_are_shared() -> None:
    source = read(VTW_C)
    start = between(source,
                    "uint8_t vtw_service_onee_start(",
                    "uint8_t vtw_service_onee_set_paused")
    host_load = between(source, "case VTW_ST_LOAD_ROM: {", "case VTW_ST_RUN:")
    rom_helper = between(source,
                         "static uint8_t vtw_shadow_load_fixed_rom",
                         "static void vtw_apply_ctrl_options_live")
    cold_helper = between(source,
                          "static uint8_t vtw_shadow_force_cold_start",
                          "static uint8_t vtw_shadow_load_fixed_rom")

    require("vtw_shadow_force_cold_start(1U)" in start and
            "vtw_shadow_load_fixed_rom(0U, 1U)" in start and
            "vtw_shadow_force_cold_start(0U)" in host_load and
            "vtw_shadow_load_fixed_rom(iiplus_patch, 0U)" in host_load,
            "stand-alone and host paths must use the same fixed-ROM helpers")
    require("apple2e_cpu_rom[i]" in rom_helper and
            "VTW_SHADOW_ROM_PHYS" in rom_helper and
            "VTW_ONEE_ROM_CHECK" not in source and
            "vtw_onee_isolation_confirmed() == 0U" in rom_helper and
            "0x003F3U" in cold_helper and
            cold_helper.count("CARD_CTRL_VTW_SHADOW_DATA_REG") == 2,
            "helpers must cold-load the Enhanced //e ROM and check isolation per byte")


def test_standalone_applies_effective_disk2_without_changing_options() -> None:
    source = read(VTW_C)
    ctrl = between(source,
                   "static uint32_t vtw_onee_ctrl_value",
                   "static uint8_t vtw_onee_isolation_confirmed")
    start = between(source,
                    "uint8_t vtw_service_onee_start(",
                    "uint8_t vtw_service_onee_set_paused")

    require("CARD_CTRL_VTW_CTRL_DISABLE_D2_ACCEL_BIT" in ctrl and
            "vtw_eff_mode()" in ctrl and "vtw_eff_divider()" in ctrl,
            "ONE//e must force the Disk II shortcut off while retaining speed options")
    shutdown = between(source,
                       "static void vtw_onee_shutdown",
                       "uint8_t vtw_service_onee_start(")
    suspend = between(source,
                      "void vtw_service_onee_suspend(void)",
                      "void vtw_service_onee_stop(void)")
    stop = between(source,
                   "void vtw_service_onee_stop(void)",
                   "uint8_t vtw_service_onee_running(void)")
    disk2_config = between(source,
                           "void vtw_service_set_disk2_config_enabled",
                           "void vtw_service_set_enabled")
    main = read(MAIN_C)
    runtime_start = between(main,
                            "static uint8_t onee_runtime_start",
                            "static void onee_runtime_suspend")
    onee = read(ONEE_C)
    slot_policy = between(main,
                          "static void card_control_apply_slot_policy",
                          "static void card_control_write_slot_mask")
    machine_policy = between(main,
                             "static void control_refresh_machine_policy",
                             "static uint8_t menu_platform_get_scanlines")
    isolation = between(onee,
                        "uint8_t onee_service_isolation_confirmed",
                        "\n}\n")
    disk2_apply = start.find(
        "vtw_service_set_disk2_config_enabled(disk2_enabled);")
    require(0 <= disk2_apply < start.find("vtw_shadow_force_cold_start(1U)") and
            "disk2_service_set_enabled((enable != 0U) ? 1U : 0U);" in
            disk2_config and
            "g_onee_disk2_override_active" not in source and
            "g_disk2_config_enabled" not in source and
            "vtw_service_set_disk2_config_enabled(" in main and
            "g_card_slot_effective_mask" in main and
            "CARD_CTRL_SLOT_DISK2" in main,
            "ONE//e and live config must apply the effective Disk II state directly")
    refresh_slots = runtime_start.find("control_refresh_machine_policy();")
    start_service = runtime_start.find("return vtw_service_onee_start(")
    require(0 <= refresh_slots < start_service and
            "g_card_slot_effective_mask & (1UL << CARD_CTRL_SLOT_DISK2)" in
            runtime_start,
            "ONE//e start must refresh slot policy and pass effective Slot 6")
    require("control_onee_isolated()" in slot_policy and
            "uint32_t capable = g_card_slot_enable_mask;" in slot_policy and
            "if (onee_isolated != 0U) {\n        effective = capable;" in slot_policy and
            "((uint32_t)onee_isolated << 15)" in machine_policy,
            "ONE//e isolation changes must restore or remove its requested slots")
    require("CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT" in isolation and
            "CARD_CTRL_ONEE_STATUS_ISOLATED_BIT" in isolation and
            "CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT" in isolation and
            "CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT" in isolation and
            "CARD_CTRL_ONEE_STATUS_LOCKOUT_BIT" in isolation and
            "CARD_CTRL_ONEE_STATUS_APPLE_POWER_BIT" in isolation and
            "onee_inhibit_reason(g_status) == CARD_CTRL_ONEE_INHIBIT_NONE" in isolation,
            "the private-slot bypass must require confirmed PL isolation")
    require(start.count("vtw_service_onee_suspend();") == 3 and
            "vtw_onee_shutdown(0U);" in suspend and
            "vtw_onee_shutdown(1U);" in stop,
            "failed starts must suspend while terminal stop clears the session")
    require("disk2_service_set_enabled" not in shutdown,
            "ONE//e shutdown must not replace the current effective Disk II state")
    require("card_control_write_slot_mask" not in start and
            "control_set_slot_enabled" not in start and
            "config_menu_save_settings" not in start,
            "the Disk II service setting must not mutate or save the slot mask")
    mutations = (
        "g_intent_enabled =",
        "g_speed_mode =",
        "g_pace_divider =",
        "g_ignore_c074 =",
        "g_disable_disk2_accel =",
    )
    require(all(token not in start for token in mutations),
            "ONE//e must not overwrite the saved host-vTW intent or options")


def test_onee_reset_uses_private_runtime_paths() -> None:
    main = read(MAIN_C)
    reset = between(main,
                    "static void ui_handle_apple_reset",
                    "static void ui_start_onee_cold_reboot")
    cold_reboot = between(main,
                          "static void ui_start_onee_cold_reboot",
                          "static ui_input_t ui_make_input")
    main_loop = main[main.index("int main(void)"):]
    vtw = read(VTW_C)
    reboot_service = between(vtw,
                             "uint8_t vtw_service_onee_cold_reboot",
                             "void vtw_service_onee_suspend")
    vtw_poll = between(vtw,
                       "void vtw_service_poll(void)",
                       "void vtw_service_uart_status")
    uart = read(FRONTEND / "uart_control.c")

    require("config_menu_apply_boot_runtime(menu);" in reset and
            "if ((onee_service_status() &\n"
            "         CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT) == 0U &&\n"
            "        vtw_service_boot_start_pending() == 0U &&\n"
            "        boot_menu_service_host_bus_master_allowed() != 0U) {\n"
            "        (void)uart_control_dma_bus_write(0xC029U, 0x01U);\n"
            "    }" in reset,
            "ONE//e reset must reapply config without issuing host IIgs DMA")
    require("onee_input_service_take_cold_reboot_request()" in cold_reboot and
            cold_reboot.find("vtw_service_onee_cold_reboot()") <
            cold_reboot.find("onee_input_service_prepare_cold_reboot();") <
            cold_reboot.find("smartport_service_apple_reset();") and
            "config_menu_apply_boot_runtime(menu);" in cold_reboot and
            main_loop.find("usb_hid_service_poll();") <
            main_loop.find("ui_start_onee_cold_reboot(&ui, &config_menu);") <
            main_loop.find("smartport_service_poll();"),
            "Ctrl+Alt+Delete must hold reset before SmartPort cleanup and service")
    require("g_onee_cold_reboot_active = 1U;" in reboot_service and
            reboot_service.find("vtw_apply_ctrl_live()") <
            reboot_service.find("vtw_shadow_force_cold_start(1U)") and
            "XTime_GetTime(&g_onee_cold_reboot_start);" in reboot_service and
            "VTW_ONEE_COLD_REBOOT_HOLD_MS" in vtw_poll and
            "g_onee_cold_reboot_active = 0U;" in vtw_poll and
            "vtw_apply_ctrl_live()" in vtw_poll,
            "private cold reboot must assert RES#, invalidate warm start, then release")
    require("ONE//e remains running" in uart and
            "vtw_service_onee_running() != 0U" in uart,
            "UART host-intent commands must report a live ONE//e session truthfully")
    require('"vtw: %s, session=%s, host-intent=%s, machine=%s' in read(VTW_C),
            "vtw status must separate the live session from saved host intent")


def test_stop_order_and_runtime_drop_preserves_request() -> None:
    vtw = read(VTW_C)
    onee = read(ONEE_C)
    shutdown = between(vtw,
                       "static void vtw_onee_shutdown",
                       "uint8_t vtw_service_onee_start(")
    suspend = between(vtw,
                      "void vtw_service_onee_suspend(void)",
                      "void vtw_service_onee_stop(void)")
    stop = between(vtw,
                   "void vtw_service_onee_stop(void)",
                   "uint8_t vtw_service_onee_running(void)")
    vtw_poll = between(vtw,
                       "void vtw_service_poll(void)",
                       "void vtw_service_uart_status")
    disarm = between(onee,
                     "static void onee_service_disarm",
                     "void onee_service_init(void)")
    poll = between(onee,
                   "void onee_service_poll(void)",
                   "onee_service_state_t onee_service_state(void)")

    require("REG_WRITE(CARD_CTRL_VTW_CTRL_REG, 0U);" in shutdown and
            "clear_speed_override != 0U" in shutdown and
            "vtw_override_clear();" in shutdown and
            "vtw_onee_shutdown(0U);" in suspend and
            "vtw_onee_shutdown(1U);" in stop,
            "stand-alone stop must clear VTW CTRL with a literal zero")
    require("vtw_service_onee_suspend();" in vtw_poll,
            "a dropped private core must preserve its speed for service retry")
    require(disarm.find("onee_service_stop_runtime();") <
            disarm.find("onee_service_write_request(0U);"),
            "a safety disarm must stop vTW before clearing the ONE//e request")
    require("g_runtime_running(g_runtime_ctx) == 0U" in poll and
            "onee_service_suspend_runtime();" in poll and
            "g_runtime_retry_polls = 0U;" in poll and
            "ONEE_EFFECTIVE_WAIT_POLL_LIMIT" not in onee and
            "g_effective_wait_polls" not in onee,
            "a private runtime drop must retain the selected PL request and retry")
    require(onee.count("onee_service_write_request(1U);") == 2 and
            "g_restore_pending != 0U" in poll and
            "onee_service_check_start(g_status)" in poll and
            "(g_status & CARD_CTRL_ONEE_STATUS_REQUEST_BIT) == 0U" in poll and
            "onee_service_force_persisted(0U);" in poll and
            "onee_service_disarm(1U);" in poll,
            "a lost request must save OFF; only manual or guarded reboot restore may write high")


def test_running_state_requires_released_core_status() -> None:
    source = read(ONEE_C)
    state = between(source,
                    "onee_service_state_t onee_service_state(void)",
                    "uint32_t onee_service_status(void)")
    poll = between(source,
                   "void onee_service_poll(void)",
                   "onee_service_state_t onee_service_state(void)")

    require("g_runtime_running(g_runtime_ctx) != 0U" in state and
            "g_runtime_running(g_runtime_ctx) == 0U" in poll,
            "UI RUNNING must track the released soft core, not PL effective alone")


def test_menu_closes_once_only_after_true_running() -> None:
    source = read(MAIN_C)
    close = between(source,
                    "static void ui_close_menu_on_onee_running",
                    "static void ui_save_screenshot")
    loop_start = source.rfind("while (1) {")
    require(loop_start >= 0, "could not isolate the frontend main loop")
    loop = source[loop_start:]

    require("CONFIG_MENU_ONEE_MODE_RUNNING" in close and
            "g_onee_ui_running_seen == 0U" in close and
            "ui_set_boot_menu_visible(s, menu, 0U);" in close and
            "ui_sync_usb_menu_capture(menu);" in close and
            "g_onee_ui_running_seen = running;" in close,
            "the menu must close once on the true RUNNING transition")
    require("onee_service_request_start" not in close and
            "onee_service_request_stop" not in close and
            "START REQUESTED" not in close and "LOCKED" not in close,
            "request and refusal states must not close the menu")
    poll_pos = loop.find("config_menu_poll_onee_mode(&config_menu);")
    close_pos = loop.find("ui_close_menu_on_onee_running(&ui, &config_menu);")
    require(0 <= poll_pos < close_pos,
            "the close check must use the freshly polled core-running state")
    require("case USB_HID_MENU_ACTION_OPEN:" in source and
            "ui_set_boot_menu_visible(s, menu, 1U);" in source,
            "USB menu reopen must remain available so RUNNING can be stopped")


def test_normal_host_state_machine_remains_after_onee_gate() -> None:
    source = read(VTW_C)
    poll = between(source,
                   "void vtw_service_poll(void)",
                   "void vtw_service_uart_status")

    require(poll.find("vtw_onee_control_active()") < poll.find("switch (g_state)") and
            "g_intent_enabled == 0U" in poll and
            "boot_menu_service_host_bus_master_allowed()" in poll and
            "boot_menu_service_slot7_handed_off()" in poll and
            "CARD_CTRL_VTW_STATUS_BUS_OWNED" in poll,
            "the saved host intent must resume through the unchanged host takeover path")


def test_live_speed_controls_share_one_verified_writer() -> None:
    source = read(VTW_C)
    main = read(MAIN_C)
    writer = between(source,
                     "static vtw_ctrl_live_result_t vtw_apply_ctrl_live",
                     "static uint8_t vtw_onee_isolation_confirmed")
    toggle = between(source,
                     "void vtw_service_speed_toggle(void)",
                     "void vtw_service_speed_step(int8_t dir)")
    step = between(source,
                   "void vtw_service_speed_step(int8_t dir)",
                   "void vtw_service_slug_toggle(void)")
    slug = between(source,
                   "void vtw_service_slug_toggle(void)",
                   "void vtw_service_set_slowdown")
    configured = between(source,
                         "void vtw_service_configure_speed(",
                         "void vtw_service_set_ignore_c074")
    options = between(source,
                      "static void vtw_apply_ctrl_options_live",
                      "static uint8_t vtw_ms_elapsed")

    require("g_onee_running != 0U" in writer and
            "g_onee_cold_reboot_active" in writer and
            "g_state == VTW_ST_RUN" in writer and
            "vtw_ctrl_value(1U, 1U, 0U)" in writer and
            "REG_WRITE(CARD_CTRL_VTW_CTRL_REG, desired);" in writer and
            "REG_READ(CARD_CTRL_VTW_CTRL_REG) != desired" in writer,
            "host and ONE//e live changes must share a verified CTRL writer")
    require("vtw_apply_ctrl_live()" in configured and
            "vtw_apply_ctrl_live()" in options and
            "vtw_apply_ctrl_live()" in between(
                source, "static uint8_t vtw_override_apply", "/* Nearest"),
            "menu, compatibility options, and USB overrides must use that writer")
    gate = between(source,
                   "static uint8_t vtw_speed_request_allowed",
                   "void vtw_service_set_slug_enabled")
    require(all("vtw_speed_request_allowed() == 0U" in action
                for action in (toggle, step, slug)) and
            "g_state != VTW_ST_IDLE" in gate and
            "g_onee_running != 0U" in gate and
            "g_intent_enabled" not in gate and
            "vtw_onee_control_active" not in gate and
            "allow_onee_preselect" not in source and
            "TW NEXT:" not in source and
            "VTW_CTRL_LIVE_NONE" in between(
                source, "static uint8_t vtw_override_apply", "/* Nearest"),
            "runtime speed actions must require an active session and never queue while idle")
    usb_handler = between(main,
                          "static void ui_handle_usb_menu_event",
                          "static void ui_set_bezel")
    require("allow_onee_preselect" not in usb_handler and
            "vtw_service_speed_toggle();" in usb_handler and
            usb_handler.count(
                "vtw_service_speed_step(") == 2 and
            "vtw_service_speed_step(1);" in usb_handler and
            "vtw_service_speed_step(-1);" in usb_handler and
            "vtw_service_slug_toggle();" in usb_handler,
            "opening the menu must not bypass the runtime speed gate")
    require("TW: CONTROL WRITE FAILED" in source and
            all("vtw_override_apply(" in action
                for action in (toggle, step, slug)),
            "live USB labels must report success only after a verified write")


def test_onee_menu_pause_preserves_the_live_machine() -> None:
    source = read(VTW_C)
    header = read(VTW_H)
    regs = read(FRONTEND / "card_control_regs.h")
    core = read(REPO_ROOT / "hdl" / "apple" / "vtw_core_top.sv")
    top = read(REPO_ROOT / "hdl" / "apple" / "apple_top.sv")
    main = read(MAIN_C)
    onee = read(ONEE_C)
    setter = between(source,
                     "uint8_t vtw_service_onee_set_paused(uint8_t paused)",
                     "uint8_t vtw_service_onee_paused(void)")
    onee_ctrl = between(source,
                        "static uint32_t vtw_onee_ctrl_value",
                        "typedef enum")
    main_pause = between(main,
                         "static void ui_sync_onee_menu_pause",
                         "static void ui_set_boot_menu_visible")
    policy = between(onee,
                     "static void onee_service_update_ui_policy",
                     "static void onee_service_write_request")

    require("CARD_CTRL_VTW_CTRL_PAUSE_BIT       (1UL << 8)" in regs and
            "input  logic                    pause" in core and
            "assign core_hold = (pause || rw_hold_q) && !acc_drain;" in core and
            "assign core_en = core_res_n && !core_hold &&" in core and
            ".pause(vtw_ctrl_q[8])" in top,
            "VTW_CTRL bit 8 must pause the CPU while pending 65816 stores drain")
    require("CARD_CTRL_VTW_CTRL_PAUSE_BIT" in onee_ctrl and
            "g_onee_pause_requested" in onee_ctrl and
            "vtw_apply_ctrl_live()" in setter and
            "CARD_CTRL_VTW_STATUS_ENABLE_EFF" in setter and
            "CARD_CTRL_VTW_STATUS_CORE_RUN" in setter,
            "pause must preserve the live ONE//e control word and run status")
    start = between(source,
                    "uint8_t vtw_service_onee_start(",
                    "uint8_t vtw_service_onee_set_paused(uint8_t paused)")
    not_running = setter[setter.find("if (g_onee_running == 0U)"):
                         setter.find("if (vtw_onee_isolation_confirmed()")]
    require("g_onee_pause_requested = paused;" in not_running and
            "g_onee_pause_requested = 0U;" not in start,
            "a menu-open pause request must survive a delayed ONE//e start")
    require("vtw_service_onee_set_paused(uint8_t paused)" in header and
            "vtw_service_onee_paused(void)" in header and
            "onee_service_sync_menu_policy(config_menu_is_active(menu))" in
            main_pause and
            "g_ui_input_released(g_ui_ctx)" in policy and
            policy.find("g_ui_input_released(g_ui_ctx)") <
            policy.find("g_ui_pause(g_ui_ctx, 0U)",
                        policy.find("g_ui_input_released(g_ui_ctx)")) and
            "onee_service_bind_ui_policy(onee_ui_set_paused," in main,
            "menu close must wait for USB key release before resuming")


TESTS = [
    test_real_runtime_hooks_are_bound_after_vtw_init,
    test_cold_start_is_direct_and_isolation_first,
    test_rom_and_cold_signature_helpers_are_shared,
    test_standalone_applies_effective_disk2_without_changing_options,
    test_onee_reset_uses_private_runtime_paths,
    test_stop_order_and_runtime_drop_preserves_request,
    test_running_state_requires_released_core_status,
    test_menu_closes_once_only_after_true_running,
    test_normal_host_state_machine_remains_after_onee_gate,
    test_live_speed_controls_share_one_verified_writer,
    test_onee_menu_pause_preserves_the_live_machine,
]


def menu_speed_replay_harness() -> str:
    """Exercise production retry/callbacks with only SD and unrelated services stubbed."""
    callbacks = between(read(MAIN_C), "static void control_set_vtw_config(",
                        "static void control_set_vtw_turbo_enabled(")
    require("vtw_service_configure_speed(cpu, speed.mode, speed.divider, force);" in callbacks and
            "static void control_set_vtw_speed(" in callbacks and
            "menu_platform.set_vtw_speed = control_set_vtw_speed;" in read(MAIN_C),
            "generic reapply and explicit menu speed need separate bound callbacks")
    retry = between(read(FRONTEND / "config_menu.c"),
                    "void config_menu_retry_settings_if_needed(",
                    "static uint8_t config_menu_days_in_month(")
    return callbacks + textwrap.dedent(r'''
        typedef struct {
            uint8_t settings_loaded, vtw_enabled, vtw_speed_mode, vtw_pace_divider;
        } config_menu_t;
        static unsigned load_attempts, runtime_applies, restored_intents;
        static unsigned ethernet_applies, bezel_applies, rom_applies;
        static uint8_t load_succeeds, loaded_mode, loaded_divider;
        static int http_download_active(void) { return 0; }
        static void config_menu_load_settings(config_menu_t *menu)
        {
            ++load_attempts;
            if (load_succeeds) {
                menu->settings_loaded = 1U;
                menu->vtw_speed_mode = loaded_mode;
                menu->vtw_pace_divider = loaded_divider;
            }
        }
        static void config_menu_restore_onee_intent(config_menu_t *menu)
        { (void)menu; ++restored_intents; }
        static void config_menu_apply_runtime(config_menu_t *menu)
        {
            ++runtime_applies;
            control_set_vtw_config(NULL, menu->vtw_enabled, 1U, 1U);
            control_set_vtw_speed(NULL, g_active_cpu,
                (vtw_speed_t){menu->vtw_speed_mode, menu->vtw_pace_divider}, 0U);
        }
        static int config_menu_apply_ethernet_config(config_menu_t *menu, uint8_t save)
        { (void)menu; (void)save; ++ethernet_applies; return 0; }
        static void config_menu_apply_bezel(config_menu_t *menu)
        { (void)menu; ++bezel_applies; }
        static void config_menu_apply_video_rom(config_menu_t *menu)
        { (void)menu; ++rom_applies; }
    ''') + retry + textwrap.dedent(r'''
        static void speed_override(unsigned action)
        {
            switch (action) {
            case 0U: vtw_service_speed_step(1); break;
            case 1U: vtw_service_speed_step(-1); break;
            case 2U: vtw_service_speed_toggle(); break;
            default:
                vtw_service_set_slug_enabled(1U);
                vtw_service_slug_toggle();
                break;
            }
        }

        static int test_menu_speed_replay(void)
        {
            for (unsigned onee = 0U; onee < 2U; ++onee) {
                for (unsigned action = 0U; action < 4U; ++action) {
                    config_menu_t menu = {0U, (uint8_t)!onee,
                        CARD_CTRL_VTW_SPEED_DIVIDED, 37U};
                    uint32_t expected, first;
                    reset_fixture();
                    load_attempts = runtime_applies = restored_intents = 0U;
                    ethernet_applies = bezel_applies = rom_applies = 0U;
                    load_succeeds = 0U;
                    if (onee) {
                        set_onee_isolated();
                        g_onee_running = 1U;
                    } else {
                        g_intent_enabled = 1U;
                        g_state = VTW_ST_RUN;
                    }
                    control_set_vtw_config(NULL, menu.vtw_enabled, 1U, 1U);
                    control_set_vtw_speed(NULL, g_active_cpu,
                        (vtw_speed_t){menu.vtw_speed_mode, 37U}, 0U);
                    speed_override(action);
                    if (onee && !check(vtw_service_onee_set_paused(1U),
                                      "ONE//e menu pause failed")) return 0;
                    expected = ctrl_value();
                    first = write_count;
                    /* Two failed menu-open/SD-arrival retries must neither
                     * save the live rung nor transiently write the baseline. */
                    config_menu_retry_settings_if_needed(&menu);
                    config_menu_retry_settings_if_needed(&menu);
                    if (!check(ctrl_value() == expected && g_ovr_active &&
                               vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                               vtw_service_pace_divider() == 37U && menu.vtw_pace_divider == 37U,
                               "settings retry changed live speed")) return 0;
                    for (uint32_t i = first; i < write_count; ++i) {
                        if (writes[i].address == CARD_CTRL_VTW_CTRL_REG &&
                            !check(writes[i].value == expected,
                                   "settings replay transiently wrote a different CTRL")) return 0;
                    }
                    if (!check(load_attempts == 2U && runtime_applies == 2U &&
                               restored_intents == 2U && ethernet_applies == 0U &&
                               bezel_applies == 2U && rom_applies == 2U,
                               "failed retry lost unrelated startup work")) return 0;
                    menu.settings_loaded = 1U;
                    first = write_count;
                    config_menu_retry_settings_if_needed(&menu);
                    if (!check(write_count == first && load_attempts == 2U,
                               "loaded settings retried on menu entry")) return 0;
                    /* A later successful load may change the saved speed. */
                    menu.settings_loaded = 0U;
                    load_succeeds = 1U;
                    loaded_mode = CARD_CTRL_VTW_SPEED_DIVIDED;
                    loaded_divider = 10U;
                    config_menu_retry_settings_if_needed(&menu);
                    if (!check(!g_ovr_active && ctrl_divider() == 10U &&
                               vtw_service_pace_divider() == 10U && ethernet_applies == 1U &&
                               (ctrl_value() & CARD_CTRL_VTW_CTRL_PAUSE_BIT) ==
                                   (expected & CARD_CTRL_VTW_CTRL_PAUSE_BIT),
                               "changed saved speed did not replace override safely")) return 0;
                    speed_override(action);
                    /* Same-value explicit menu/UART selection must still win. */
                    control_set_vtw_speed(NULL, g_active_cpu, (vtw_speed_t){CARD_CTRL_VTW_SPEED_DIVIDED, 10U}, 1U);
                    if (!check(!g_ovr_active && ctrl_divider() == 10U,
                               "same-baseline explicit speed did not clear override")) return 0;
                    speed_override(action);
                    vtw_service_configure_speed(g_active_cpu, CARD_CTRL_VTW_SPEED_FULL, 10U, 0U);
                    if (!check(!g_ovr_active && ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                               "changed configured mode did not clear override")) return 0;
                }
            }
            /* Compare normalized baseline values, not raw caller bytes. */
            reset_fixture();
            g_state = VTW_ST_RUN;
            g_intent_enabled = 1U;
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 2U);
            vtw_service_speed_toggle();
            uint32_t expected = ctrl_value();
            vtw_service_configure_speed(g_active_cpu, CARD_CTRL_VTW_SPEED_DIVIDED | 0xFCU, 0U, 0U);
            if (!check(g_ovr_active && ctrl_value() == expected && vtw_service_pace_divider() == 2U,
                       "equivalent normalized config cleared override")) return 0;
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_FULL, 37U);
            vtw_service_speed_toggle();
            expected = ctrl_value();
            vtw_service_configure_speed(g_active_cpu, CARD_CTRL_VTW_SPEED_TURBO, 37U, 0U);
            if (!check(g_ovr_active && ctrl_value() == expected &&
                       vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_FULL,
                       "disabled TURBO normalization cleared ordinary override")) return 0;
            vtw_service_set_turbo_enabled(1U);
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            vtw_service_speed_toggle();
            expected = ctrl_value();
            vtw_service_configure_speed(g_active_cpu, CARD_CTRL_VTW_SPEED_TURBO, 37U, 0U);
            if (!check(g_ovr_active && ctrl_value() == expected,
                       "same TURBO baseline replay cleared 1MHz override")) return 0;
            vtw_service_set_turbo_enabled(0U);
            vtw_service_configure_speed(g_active_cpu, CARD_CTRL_VTW_SPEED_FULL, 37U, 0U);
            vtw_service_set_turbo_enabled(1U);
            vtw_service_speed_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                       "replay restored hidden TURBO after opt-out")) return 0;
            puts("MENU SPEED REPLAY NATIVE PASS (8 session/override cases + normalization)");
            return 1;
        }
    ''')


def run_native_speed_control_test(prove_regression: bool = False) -> bool:
    compiler = find_native_c_compiler()
    if compiler is None:
        print("SKIP native_speed_control_test: no host C compiler")
        return True

    if BUILD.exists():
        shutil.rmtree(BUILD)
    BUILD.mkdir(parents=True)
    harness = BUILD / "onee_vtw_runtime_harness.c"
    executable = BUILD / "onee_vtw_runtime_harness.exe"
    (BUILD / "xiltimer.h").write_text(textwrap.dedent(r'''
        #ifndef XILTIMER_H
        #define XILTIMER_H
        #include <stdint.h>
        typedef uint64_t XTime;
        #define COUNTS_PER_SECOND 100000000ULL
        void XTime_GetTime(XTime *value);
        #endif
    '''), encoding="utf-8")
    harness.write_text(textwrap.dedent(r'''
        #include <stdint.h>
        #include <stdio.h>
        #include <string.h>

        static uint32_t test_reg_read(uint32_t address);
        static void test_reg_write(uint32_t address, uint32_t value);
        uint8_t boot_menu_service_machine_mode(void);
        uint8_t boot_menu_service_machine_id(void);
        uint8_t boot_menu_service_host_bus_master_allowed(void);
        const char *boot_menu_service_machine_name(void);
        uint8_t boot_menu_service_slot7_handed_off(void);
        void boot_menu_service_apply_video_rom_patch(void);
        void boot_menu_service_set_gs_vtw(uint8_t enabled) { (void)enabled; }
        uint8_t boot_menu_service_gs_vtw_available(void) { return 0; }
        uint8_t boot_menu_service_can_reboot(void) { return 0; }
        uint8_t boot_menu_service_rearm(void) { return 0; }
        void boot_menu_service_install_vtw_boot_gate(uint8_t armed);
        void boot_menu_service_release_vtw_boot_gate(void);
        uint8_t boot_menu_service_vtw_boot_gate_waiting(void);
        uint8_t boot_menu_service_vtw_boot_gate_armed(void);
        void boot_menu_service_begin_vtw_boot_scan(void);
        void boot_menu_service_end_vtw_boot_scan(void);
        void disk2_service_set_enabled(uint8_t enabled);
        void uart_puts(uint32_t base, const char *s);

        #define BOOT_MENU_SERVICE_H
        #define DISK2_SERVICE_H
        #define COMMON_H
        #define UART_H
        #define REG_READ(address) test_reg_read((uint32_t)(address))
        #define REG_WRITE(address, value) \
            test_reg_write((uint32_t)(address), (uint32_t)(value))
        #include "../../ps_sources/frontend/vtw_service.c"

        const uint8_t apple2e_cpu_rom[16384] = { 0U };

        typedef struct {
            uint32_t address;
            uint32_t value;
        } write_event_t;

        static uint32_t registers[256];
        static write_event_t writes[32768];
        static uint32_t write_count;
        static uint32_t ctrl_read_count;
        static uint8_t ctrl_write_sticks;
        static uint32_t first_core_run_ctrl;
        static uint8_t machine_mode;
        static uint8_t disk2_enabled;
        static uint32_t boot_patch_count;
        static uint32_t boot_patch_reset_held_count;
        static uint8_t stub_boot_gate_armed;
        static XTime fake_time;

        static uint32_t reg_index(uint32_t address)
        {
            return (address - APPLE_DEBUG_BASE) / 4U;
        }

        static uint32_t test_reg_read(uint32_t address)
        {
            if (address == CARD_CTRL_VTW_CTRL_REG) {
                ++ctrl_read_count;
            }
            return registers[reg_index(address)];
        }

        static void test_reg_write(uint32_t address, uint32_t value)
        {
            if (write_count < (sizeof(writes) / sizeof(writes[0]))) {
                writes[write_count].address = address;
                writes[write_count].value = value;
            }
            ++write_count;
            if (address != CARD_CTRL_VTW_CTRL_REG || ctrl_write_sticks != 0U) {
                registers[reg_index(address)] = value;
            }
            if (address == CARD_CTRL_VTW_CTRL_REG && ctrl_write_sticks != 0U) {
                uint32_t status = registers[reg_index(CARD_CTRL_VTW_STATUS_REG)] &
                    ~(CARD_CTRL_VTW_STATUS_ENABLE_EFF |
                      CARD_CTRL_VTW_STATUS_CORE_RUN);

                if ((value & CARD_CTRL_VTW_CTRL_ENABLE_BIT) != 0U) {
                    status |= CARD_CTRL_VTW_STATUS_ENABLE_EFF;
                }
                if ((value & CARD_CTRL_VTW_CTRL_CORE_RUN_BIT) != 0U) {
                    status |= CARD_CTRL_VTW_STATUS_CORE_RUN;
                    if (first_core_run_ctrl == 0U) {
                        first_core_run_ctrl = value;
                    }
                }
                registers[reg_index(CARD_CTRL_VTW_STATUS_REG)] = status;
            }
        }

        uint8_t boot_menu_service_machine_mode(void)
        {
            return machine_mode;
        }

        uint8_t boot_menu_service_machine_id(void)
        {
            return machine_mode == CARD_MACHINE_MODE_IIE ? 3U :
                   machine_mode == CARD_MACHINE_MODE_IIPLUS ? 1U :
                   machine_mode == CARD_MACHINE_MODE_IIGS ? 4U : 0U;
        }

        void boot_menu_service_install_vtw_boot_gate(uint8_t armed)
        { stub_boot_gate_armed = armed; }
        void boot_menu_service_release_vtw_boot_gate(void) { stub_boot_gate_armed = 0U; }
        uint8_t boot_menu_service_vtw_boot_gate_waiting(void) { return 0U; }
        uint8_t boot_menu_service_vtw_boot_gate_armed(void) { return stub_boot_gate_armed; }
        void boot_menu_service_begin_vtw_boot_scan(void) { }
        void boot_menu_service_end_vtw_boot_scan(void) { }

        uint8_t boot_menu_service_host_bus_master_allowed(void)
        {
            return (machine_mode == CARD_MACHINE_MODE_IIPLUS ||
                    machine_mode == CARD_MACHINE_MODE_IIE) ? 1U : 0U;
        }

        const char *boot_menu_service_machine_name(void)
        {
            return "test";
        }

        uint8_t boot_menu_service_slot7_handed_off(void)
        {
            return 1U;
        }

        void boot_menu_service_apply_video_rom_patch(void)
        {
            ++boot_patch_count;
            if ((registers[reg_index(CARD_CTRL_VTW_CTRL_REG)] &
                 CARD_CTRL_VTW_CTRL_APPLE_RES_BIT) != 0U) {
                ++boot_patch_reset_held_count;
            }
        }

        uint8_t smartport_service_has_pending(void) { return 0U; }
        void smartport_service_poll(void) {}
        void apple_fb_load_get(apple_fb_load_t *load) { *load = (apple_fb_load_t){0}; }
        int apple_fb_abort_get(apple_fb_abort_t *fault) { (void)fault; return 0; }

        void disk2_service_set_enabled(uint8_t enabled)
        {
            disk2_enabled = enabled;
        }

        void uart_puts(uint32_t base, const char *s)
        {
            (void)base;
            (void)s;
        }

        void XTime_GetTime(XTime *value)
        {
            *value = fake_time;
        }

        static uint32_t writes_to(uint32_t address)
        {
            uint32_t count = 0U;

            for (uint32_t i = 0U; i < write_count; ++i) {
                if (writes[i].address == address) {
                    ++count;
                }
            }
            return count;
        }

        static uint32_t ctrl_value(void)
        {
            return registers[reg_index(CARD_CTRL_VTW_CTRL_REG)];
        }

        static uint32_t ctrl_speed(void)
        {
            return (ctrl_value() >> CARD_CTRL_VTW_CTRL_SPEED_SHIFT) &
                   CARD_CTRL_VTW_CTRL_SPEED_MASK;
        }

        static uint32_t ctrl_divider(void)
        {
            return (ctrl_value() >> CARD_CTRL_VTW_CTRL_DIVIDER_SHIFT) &
                   CARD_CTRL_VTW_CTRL_DIVIDER_MASK;
        }

        static int check(uint8_t condition, const char *message)
        {
            if (condition == 0U) {
                fprintf(stderr, "FAIL: %s\n", message);
                return 0;
            }
            return 1;
        }

        static int check_start_ctrl_words(uint32_t first_write,
                                          uint32_t mode,
                                          uint32_t divider,
                                          const char *message)
        {
            uint32_t ctrl_count = 0U;

            for (uint32_t i = first_write; i < write_count; ++i) {
                uint32_t value;

                if (writes[i].address != CARD_CTRL_VTW_CTRL_REG) {
                    continue;
                }
                value = writes[i].value;
                if (((value >> CARD_CTRL_VTW_CTRL_SPEED_SHIFT) &
                     CARD_CTRL_VTW_CTRL_SPEED_MASK) != mode ||
                    ((value >> CARD_CTRL_VTW_CTRL_DIVIDER_SHIFT) &
                     CARD_CTRL_VTW_CTRL_DIVIDER_MASK) != divider) {
                    return check(0U, message);
                }
                ++ctrl_count;
            }
            return check(ctrl_count == 3U, message);
        }

        static void reset_fixture(void)
        {
            memset(registers, 0, sizeof(registers));
            memset(writes, 0, sizeof(writes));
            write_count = 0U;
            ctrl_read_count = 0U;
            ctrl_write_sticks = 1U;
            first_core_run_ctrl = 0U;
            machine_mode = CARD_MACHINE_MODE_IIE;
            disk2_enabled = 0U;
            boot_patch_count = 0U;
            boot_patch_reset_held_count = 0U;
            stub_boot_gate_armed = 0U;
            fake_time = 0U;
            g_uart_base = 0U;
            g_intent_enabled = 0U;
            g_requested_cpu = VTW_CPU_65C02;
            g_active_cpu = VTW_CPU_65C02;
            g_65c02_speed = (vtw_speed_t){CARD_CTRL_VTW_SPEED_FULL, 37U};
            g_65816_speed = (vtw_speed_t)VTW_65816_DEFAULT_SPEED;
            g_turbo_enabled = 0U;
            g_ovr_active = 0U;
            g_ovr_mode = 0U;
            g_ovr_div = 0U;
            g_slug_enabled = 0U;
            g_ignore_c074 = 0U;
            g_iiplus_buttons_real = 0U;
            g_disable_disk2_accel = 0U;
            memset(g_last_action_text, 0, sizeof(g_last_action_text));
            g_slowdown_mask = 0U;
            g_slowdown_cycles = 0U;
            g_state = VTW_ST_IDLE;
            g_take_polls = 0U;
            g_sessions_started = 0U;
            g_announced_wait = 0U;
            g_announced_handoff_wait = 0U;
            g_onee_running = 0U;
            g_onee_pause_requested = 0U;
            g_onee_cold_reboot_active = 0U;
            g_boot_start_active = 0U;
            g_boot_menu_speed_hold = 0U;
            g_boot_take_start = 0U;
            g_res_phase_start = 0U;
            g_onee_cold_reboot_start = 0U;
            vtw_service_init(0U);
            write_count = 0U;
            ctrl_read_count = 0U;
        }

        static void set_onee_isolated(void)
        {
            registers[reg_index(CARD_CTRL_ONEE_MODE_REG)] =
                CARD_CTRL_ONEE_STATUS_REQUEST_BIT |
                CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT |
                CARD_CTRL_ONEE_STATUS_ISOLATED_BIT |
                CARD_CTRL_ONEE_STATUS_SELECTED_BIT |
                CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT |
                (CARD_CTRL_ONEE_STATUS_SIGNATURE <<
                 CARD_CTRL_ONEE_STATUS_SIGNATURE_SHIFT);
        }

        static int test_host_live_controls(void)
        {
            uint32_t before;

            reset_fixture();
            machine_mode = CARD_MACHINE_MODE_IIPLUS;
            g_intent_enabled = 1U;
            g_state = VTW_ST_RUN;

            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 37U);
            if (!check(writes_to(CARD_CTRL_VTW_CTRL_REG) == 1U &&
                       ctrl_read_count == 1U &&
                       (ctrl_value() & (CARD_CTRL_VTW_CTRL_ENABLE_BIT |
                                        CARD_CTRL_VTW_CTRL_CORE_RUN_BIT |
                                        CARD_CTRL_VTW_CTRL_IIPLUS_BTNS_BIT)) ==
                                       (CARD_CTRL_VTW_CTRL_ENABLE_BIT |
                                        CARD_CTRL_VTW_CTRL_CORE_RUN_BIT |
                                        CARD_CTRL_VTW_CTRL_IIPLUS_BTNS_BIT) &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 37U,
                       "host menu speed did not use verified live CTRL")) {
                return 0;
            }

            before = write_count;
            vtw_service_speed_toggle();
            if (!check(write_count == before + 1U &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_1MHZ &&
                       strcmp(vtw_service_last_action_text(),
                              "TW: 1 MHz default") == 0,
                       "host USB toggle did not change the running core")) {
                return 0;
            }

            before = write_count;
            vtw_service_set_ignore_c074(1U);
            if (!check(write_count == before + 1U &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_IGNORE_C074_BIT) != 0U,
                       "host option did not use the live writer")) {
                return 0;
            }

            /* The II+ buttons setting clears the forced-zero bit live and
             * the default puts it back. */
            before = write_count;
            vtw_service_set_iiplus_buttons(1U);
            if (!check(write_count == before + 1U &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_IIPLUS_BTNS_BIT) == 0U,
                       "II+ buttons setting left the forced-zero bit set")) {
                return 0;
            }
            vtw_service_set_iiplus_buttons(0U);
            if (!check((ctrl_value() & CARD_CTRL_VTW_CTRL_IIPLUS_BTNS_BIT) != 0U,
                       "II+ buttons default did not restore the forced-zero bit")) {
                return 0;
            }
            return 1;
        }

        static int test_turbo_speed_controls(void)
        {
            reset_fixture();
            vtw_service_set_turbo_enabled(1U);
            g_intent_enabled = 1U;
            g_state = VTW_ST_RUN;
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_FULL, 37U);
            vtw_service_speed_step(1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO &&
                       strcmp(vtw_service_last_action_text(), "TW: TURBO") == 0,
                       "MAX speed up must select TURBO")) {
                return 0;
            }
            vtw_service_speed_step(1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO,
                       "speed up must stay at TURBO")) {
                return 0;
            }
            vtw_service_speed_step(-1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL &&
                       strcmp(vtw_service_last_action_text(), "TW: 33 MHz") == 0,
                       "TURBO speed down must select MAX")) {
                return 0;
            }

            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            vtw_service_set_ignore_c074(1U);
            vtw_service_set_disk2_accel_disabled(1U);
            vtw_service_set_slowdown(0x1FFU, 512U);
            vtw_service_speed_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_1MHZ &&
                       vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_TURBO,
                       "1 MHz toggle must preserve configured TURBO")) {
                return 0;
            }
            vtw_service_speed_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO &&
                       g_ovr_active == 0U &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_IGNORE_C074_BIT) != 0U &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_DISABLE_D2_ACCEL_BIT) != 0U &&
                       g_slowdown_mask == 0x1FFU && g_slowdown_cycles == 512U,
                       "1 MHz toggle must restore TURBO and keep I/O options")) {
                return 0;
            }
            vtw_service_set_slug_enabled(1U);
            vtw_service_slug_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == VTW_SLUG_DIVIDER,
                       "slug must override configured TURBO")) {
                return 0;
            }
            vtw_service_slug_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO &&
                       g_ovr_active == 0U,
                       "slug toggle must restore configured TURBO")) {
                return 0;
            }
            vtw_service_slug_toggle();
            vtw_service_set_slug_enabled(0U);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO,
                       "disarming slug must restore configured TURBO")) {
                return 0;
            }

            /* The same encoding and return path apply to an isolated ONE//e. */
            reset_fixture();
            vtw_service_set_turbo_enabled(1U);
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            g_onee_running = 1U;
            vtw_service_speed_toggle();
            vtw_service_speed_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_DISABLE_D2_ACCEL_BIT) != 0U &&
                       vtw_service_is_enabled() == 0U,
                       "ONE//e must restore TURBO without changing host intent")) {
                return 0;
            }
            return 1;
        }

        static int test_turbo_opt_in(void)
        {
            reset_fixture();
            g_intent_enabled = 1U;
            g_state = VTW_ST_RUN;
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                       "disabled direct TURBO request must select MAX")) {
                return 0;
            }
            vtw_service_speed_step(1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL &&
                       strcmp(vtw_service_last_action_text(), "TW: 33 MHz") == 0,
                       "disabled USB ladder must stop at MAX")) {
                return 0;
            }
            vtw_service_speed_toggle();
            vtw_service_speed_toggle();
            if (!check(vtw_service_turbo_enabled() == 0U &&
                       vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_FULL &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                       "default-off gate must block direct, USB, and toggle TURBO")) {
                return 0;
            }
            vtw_service_set_turbo_enabled(1U);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                       "enabling TURBO must not select it")) {
                return 0;
            }
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            vtw_service_set_turbo_enabled(0U);
            vtw_service_set_turbo_enabled(1U);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL &&
                       vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_FULL,
                       "disabling configured TURBO must persist MAX on re-enable")) {
                return 0;
            }

            /* A runtime TURBO override must leave the menu baseline intact. */
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 37U);
            vtw_service_speed_step(127);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO,
                       "enabled USB ladder must reach TURBO")) {
                return 0;
            }
            vtw_service_set_turbo_enabled(0U);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL &&
                       vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       vtw_service_pace_divider() == 37U,
                       "disabled TURBO override must fall to MAX and retain baseline")) {
                return 0;
            }
            vtw_service_speed_toggle();
            vtw_service_speed_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 37U,
                       "toggle must still restore the original menu baseline")) {
                return 0;
            }

            /* Disabling while a slow override is active clears hidden TURBO. */
            vtw_service_set_turbo_enabled(1U);
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            vtw_service_speed_toggle();
            vtw_service_set_turbo_enabled(0U);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_1MHZ,
                       "disabling TURBO must preserve an active 1 MHz override")) {
                return 0;
            }
            vtw_service_speed_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                       "1 MHz toggle must not restore hidden TURBO after disable")) {
                return 0;
            }
            vtw_service_set_turbo_enabled(1U);
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            vtw_service_set_slug_enabled(1U);
            vtw_service_slug_toggle();
            vtw_service_set_turbo_enabled(0U);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == VTW_SLUG_DIVIDER,
                       "disabling TURBO must preserve an active slug override")) {
                return 0;
            }
            vtw_service_slug_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                       "slug toggle must not restore hidden TURBO after disable")) {
                return 0;
            }

            /* A failed live write must not put TURBO back into saved state. */
            vtw_service_set_turbo_enabled(1U);
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            ctrl_write_sticks = 0U;
            vtw_service_set_turbo_enabled(0U);
            if (!check(vtw_service_turbo_enabled() == 0U &&
                       vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_FULL &&
                       ((writes[write_count - 1U].value >>
                         CARD_CTRL_VTW_CTRL_SPEED_SHIFT) &
                        CARD_CTRL_VTW_CTRL_SPEED_MASK) == CARD_CTRL_VTW_SPEED_FULL,
                       "failed live disable must keep the gate and saved TURBO off")) {
                return 0;
            }
            ctrl_write_sticks = 1U;
            vtw_service_speed_toggle();
            vtw_service_speed_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL,
                       "next successful live write must use sanitized speed")) {
                return 0;
            }

            /* TURBO opt-in never makes an idle runtime speed key active. */
            reset_fixture();
            vtw_service_speed_step(1);
            if (!check(vtw_eff_mode() == CARD_CTRL_VTW_SPEED_FULL &&
                       write_count == 0U && g_ovr_active == 0U &&
                       strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                       "idle speed key must stay off with TURBO disabled")) {
                return 0;
            }
            vtw_service_set_turbo_enabled(1U);
            vtw_service_speed_step(1);
            if (!check(vtw_eff_mode() == CARD_CTRL_VTW_SPEED_FULL &&
                       write_count == 0U && g_ovr_active == 0U &&
                       strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                       "TURBO opt-in must not enable idle speed actions")) {
                return 0;
            }
            vtw_service_set_turbo_enabled(0U);
            set_onee_isolated();
            if (!check(vtw_service_onee_start(0U) != 0U &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL &&
                       vtw_service_is_enabled() == 0U,
                       "ignored idle speed keys must leave ONE//e at configured MAX")) {
                return 0;
            }
            return 1;
        }

        static int test_turbo_config_before_service_init(void)
        {
            reset_fixture();
            vtw_service_set_turbo_enabled(1U);
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_TURBO, 37U);
            vtw_service_init(0U);
            return check(vtw_service_turbo_enabled() != 0U &&
                         vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_TURBO,
                         "service init must retain the saved opt-in loaded by menu bind");
        }

        static int test_onee_live_controls_without_host_intent(void)
        {
            uint32_t before;
            uint32_t before_reads;
            const uint32_t onee_run =
                CARD_CTRL_VTW_CTRL_65C02_BIT |
                CARD_CTRL_VTW_CTRL_ENABLE_BIT |
                CARD_CTRL_VTW_CTRL_CORE_RUN_BIT |
                CARD_CTRL_VTW_CTRL_DISABLE_D2_ACCEL_BIT;

            reset_fixture();
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_FULL, 37U);
            g_onee_running = 1U;
            g_intent_enabled = 0U;

            vtw_service_speed_toggle();
            if (!check(write_count == 1U && ctrl_read_count == 1U &&
                       ctrl_value() ==
                           (onee_run |
                            (CARD_CTRL_VTW_SPEED_1MHZ <<
                             CARD_CTRL_VTW_CTRL_SPEED_SHIFT)) &&
                       strcmp(vtw_service_last_action_text(),
                              "TW: 1 MHz default") == 0,
                       "ONE//e toggle did not write and read back its exact CTRL word")) {
                return 0;
            }

            before_reads = ctrl_read_count;
            vtw_service_speed_step(1);
            if (!check(ctrl_read_count == before_reads + 1U &&
                       ctrl_value() ==
                           (onee_run |
                            (CARD_CTRL_VTW_SPEED_DIVIDED <<
                             CARD_CTRL_VTW_CTRL_SPEED_SHIFT) |
                            (51UL << CARD_CTRL_VTW_CTRL_DIVIDER_SHIFT)),
                       "ONE//e speed step lost its exact live or Disk II state")) {
                return 0;
            }

            vtw_service_set_slug_enabled(1U);
            vtw_service_slug_toggle();
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == VTW_SLUG_DIVIDER,
                       "ONE//e slug key did not reach CTRL")) {
                return 0;
            }
            before = write_count;
            before_reads = ctrl_read_count;
            vtw_service_set_slug_enabled(0U);
            if (!check(write_count == before + 1U &&
                       ctrl_read_count == before_reads + 1U &&
                       ctrl_value() ==
                           (onee_run |
                            (37UL << CARD_CTRL_VTW_CTRL_DIVIDER_SHIFT)),
                       "ONE//e slug disable did not restore through the live writer")) {
                return 0;
            }

            vtw_service_set_disk2_accel_disabled(0U);
            if (!check((ctrl_value() &
                        CARD_CTRL_VTW_CTRL_DISABLE_D2_ACCEL_BIT) != 0U,
                       "ONE//e live options cleared its forced Disk II bit")) {
                return 0;
            }
            return 1;
        }

        static int test_failed_live_writes_and_idle_apply(void)
        {
            uint32_t before;

            reset_fixture();
            g_onee_running = 1U;
            (void)vtw_apply_ctrl_live();
            before = ctrl_value();
            ctrl_write_sticks = 0U;
            vtw_service_speed_toggle();
            if (!check(ctrl_value() == before &&
                       g_ovr_active == 0U && g_ovr_mode == 0U &&
                       g_ovr_div == 0U && ctrl_read_count == 2U &&
                       strcmp(vtw_service_last_action_text(),
                              "TW: CONTROL WRITE FAILED") == 0,
                       "failed CTRL readback claimed a speed change")) {
                return 0;
            }

            ctrl_write_sticks = 1U;
            g_onee_running = 0U;
            g_intent_enabled = 0U;
            g_state = VTW_ST_IDLE;
            before = write_count;
            vtw_service_speed_toggle();
            if (!check(write_count == before && g_ovr_active == 0U &&
                       strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                       "truly inactive speed choice did not stay off")) {
                return 0;
            }

            g_intent_enabled = 1U;
            vtw_service_speed_toggle();
            if (!check(write_count == before &&
                       g_ovr_active == 0U &&
                       strcmp(vtw_service_last_action_text(),
                              "TW: OFF") == 0,
                       "saved host intent must not queue an idle speed choice")) {
                return 0;
            }
            if (!check(vtw_override_apply("idle regression") == 0U &&
                       write_count == before &&
                       strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                       "idle apply must report off and reject the override")) {
                return 0;
            }
            return 1;
        }

        static int test_idle_speed_actions_stay_off(void)
        {
            uint32_t scenario;
            uint32_t action;
            uint32_t start_write;

            /* No menu context, saved host request, or pending ONE//e state
             * may make an idle key change the next session's speed. */
            for (scenario = 0U; scenario < 5U; ++scenario) {
                reset_fixture();
                vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 37U);
                if (scenario == 1U || scenario == 4U) {
                    g_intent_enabled = 1U;
                }
                if (scenario == 2U) {
                    registers[reg_index(CARD_CTRL_ONEE_MODE_REG)] =
                        CARD_CTRL_ONEE_STATUS_REQUEST_BIT;
                } else if (scenario >= 3U) {
                    set_onee_isolated();
                }
                for (action = 0U; action < 5U; ++action) {
                    const uint32_t before = write_count;
                    const uint8_t intent = g_intent_enabled;

                    switch (action) {
                    case 0U: vtw_service_speed_toggle(); break;
                    case 1U: vtw_service_speed_step(1); break;
                    case 2U: vtw_service_speed_step(-1); break;
                    case 3U: vtw_service_slug_toggle(); break;
                    default:
                        vtw_service_set_slug_enabled(1U);
                        vtw_service_slug_toggle();
                        break;
                    }
                    if (!check(write_count == before &&
                               g_intent_enabled == intent &&
                               g_ovr_active == 0U && g_ovr_mode == 0U &&
                               g_ovr_div == 0U &&
                               vtw_service_speed_mode() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                               vtw_service_pace_divider() == 37U &&
                               strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                               "idle speed action changed state or failed to report off")) {
                        return 0;
                    }
                }
            }

            /* Ignored keys must not change any of the startup CTRL words. */
            set_onee_isolated();
            start_write = write_count;
            if (!check(vtw_service_onee_start(0U) != 0U &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 37U,
                       "idle keys changed the configured ONE//e startup speed") ||
                !check_start_ctrl_words(
                    start_write,
                    CARD_CTRL_VTW_SPEED_DIVIDED,
                    37U,
                    "ignored keys changed speed during ONE//e start")) {
                return 0;
            }
            vtw_service_onee_stop();
            return 1;
        }

        static int test_host_startup_speed_actions_preserve_phase(void)
        {
            vtw_state_t phase;

            for (phase = VTW_ST_TAKE_BUS; phase <= VTW_ST_LOAD_ROM; ++phase) {
                uint32_t expected;

                reset_fixture();
                vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 37U);
                g_intent_enabled = 1U;
                g_state = phase;
                vtw_service_speed_step(1);
                expected = vtw_ctrl_value(1U, 0U,
                                         (uint8_t)(phase == VTW_ST_RES_HOLD));
                if (!check(write_count == 1U && ctrl_value() == expected &&
                           g_state == phase && ctrl_divider() == 19U &&
                           strcmp(vtw_service_last_action_text(), "TW: 7 MHz") == 0,
                           "startup speed action changed phase or did not apply live")) {
                    return 0;
                }
            }
            return 1;
        }

        static int test_onee_configured_and_live_speed_boundaries(void)
        {
            uint32_t run_ctrl;
            uint32_t before;
            uint32_t start_write;

            /* A configured divided speed must be in the first control word
             * that releases the ONE//e core. */
            reset_fixture();
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 37U);
            set_onee_isolated();
            start_write = write_count;
            if (!check(vtw_service_onee_start(0U) != 0U &&
                       first_core_run_ctrl != 0U &&
                       boot_patch_count == 1U &&
                       boot_patch_reset_held_count == 1U &&
                       ((first_core_run_ctrl >> CARD_CTRL_VTW_CTRL_SPEED_SHIFT) &
                        CARD_CTRL_VTW_CTRL_SPEED_MASK) ==
                           CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ((first_core_run_ctrl >> CARD_CTRL_VTW_CTRL_DIVIDER_SHIFT) &
                        CARD_CTRL_VTW_CTRL_DIVIDER_MASK) == 37U &&
                       ctrl_value() == first_core_run_ctrl,
                       "configured speed was absent from first ONE//e release")) {
                return 0;
            }
            if (!check_start_ctrl_words(start_write,
                                        CARD_CTRL_VTW_SPEED_DIVIDED,
                                        37U,
                                        "configured speed changed during ONE//e start")) {
                return 0;
            }
            vtw_service_onee_stop();

            /* An isolated but not yet running ONE//e core is still off. */
            reset_fixture();
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 37U);
            set_onee_isolated();
            vtw_service_speed_step(1);
            if (!check(g_ovr_active == 0U && write_count == 0U &&
                       strcmp(vtw_service_last_action_text(),
                              "TW: OFF") == 0,
                       "ONE//e boot-window speed action must stay off")) {
                return 0;
            }
            start_write = write_count;
            first_core_run_ctrl = 0U;
            if (!check(vtw_service_onee_start(0U) != 0U,
                       "ONE//e configured-speed start failed") ||
                !check_start_ctrl_words(start_write,
                                        CARD_CTRL_VTW_SPEED_DIVIDED,
                                        37U,
                                        "idle key changed speed during ONE//e start")) {
                return 0;
            }
            vtw_service_speed_step(1);
            if (!check(g_ovr_active != 0U &&
                       g_ovr_mode == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       g_ovr_div == 19U && ctrl_divider() == 19U &&
                       vtw_service_is_enabled() == 0U &&
                       strcmp(vtw_service_last_action_text(), "TW: 7 MHz") == 0,
                       "live ONE//e speed action must work with saved host intent off")) {
                return 0;
            }

            /* A runtime rung is session state. The PS service must not
             * replace it during its normal polls; the RTL regression drives
             * the private RESET line and proves the same word survives it. */
            run_ctrl = ctrl_value();
            before = write_count;
            vtw_service_poll();
            vtw_service_poll();
            if (!check(write_count == before && ctrl_value() == run_ctrl &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 19U && g_ovr_active != 0U,
                       "ONE//e idle polls changed the runtime rung")) {
                return 0;
            }

            /* A recoverable runtime stop must leave the exact live
             * rung intact and use it in every word of the retry start. */
            before = write_count;
            vtw_service_onee_suspend();
            if (!check(write_count == before + 1U && ctrl_value() == 0U &&
                       g_onee_running == 0U && g_ovr_active != 0U &&
                       g_ovr_mode == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       g_ovr_div == 19U,
                       "recoverable ONE//e suspend lost the exact override")) {
                return 0;
            }
            before = write_count;
            vtw_service_speed_toggle();
            if (!check(write_count == before && g_ovr_active != 0U &&
                       g_ovr_mode == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       g_ovr_div == 19U &&
                       strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                       "suspended speed toggle changed the retained override")) {
                return 0;
            }
            vtw_service_speed_step(1);
            if (!check(write_count == before && g_ovr_active != 0U &&
                       g_ovr_mode == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       g_ovr_div == 19U &&
                       strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                       "suspended speed step changed the retained override")) {
                return 0;
            }
            vtw_service_set_slug_enabled(1U);
            vtw_service_slug_toggle();
            if (!check(write_count == before && g_ovr_active != 0U &&
                       g_ovr_mode == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       g_ovr_div == 19U &&
                       strcmp(vtw_service_last_action_text(), "TW: OFF") == 0,
                       "suspended slug toggle changed the retained override")) {
                return 0;
            }
            memset(writes, 0, sizeof(writes));
            write_count = 0U;
            ctrl_read_count = 0U;
            set_onee_isolated();
            start_write = write_count;
            first_core_run_ctrl = 0U;
            if (!check(vtw_service_onee_start(0U) != 0U &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 19U && g_ovr_active != 0U,
                       "ONE//e retry did not keep its exact override") ||
                !check_start_ctrl_words(start_write,
                                        CARD_CTRL_VTW_SPEED_DIVIDED,
                                        19U,
                                        "ONE//e retry changed its speed words")) {
                return 0;
            }

            /* A terminal session stop clears the non-persistent override. A
             * new manual session returns to the configured 3.6 MHz baseline. */
            vtw_service_onee_stop();
            memset(writes, 0, sizeof(writes));
            write_count = 0U;
            ctrl_read_count = 0U;
            first_core_run_ctrl = 0U;
            set_onee_isolated();
            start_write = write_count;
            if (!check(g_ovr_active == 0U &&
                       vtw_service_onee_start(0U) != 0U &&
                       first_core_run_ctrl != 0U &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 37U,
                       "new ONE//e session did not return to configured speed")) {
                return 0;
            }
            if (!check_start_ctrl_words(start_write,
                                        CARD_CTRL_VTW_SPEED_DIVIDED,
                                        37U,
                                        "new session start lost configured speed")) {
                return 0;
            }
            return 1;
        }

        static int test_disk2_effective_state_applies_directly(void)
        {
            reset_fixture();
            vtw_service_set_disk2_config_enabled(0U);
            if (!check(disk2_enabled == 0U,
                       "effective Disk II off did not reach the service")) {
                return 0;
            }
            vtw_service_set_disk2_config_enabled(1U);
            if (!check(disk2_enabled == 1U,
                       "effective Disk II on did not reach the service")) {
                return 0;
            }

            /* A rejected start must not change the last effective state. */
            if (!check(vtw_service_onee_start(0U) == 0U &&
                       disk2_enabled == 1U,
                       "rejected ONE//e start changed Disk II state")) {
                return 0;
            }

            /* A valid start applies the passed effective bit, and live policy
             * changes remain authoritative while the private machine runs. */
            set_onee_isolated();
            if (!check(vtw_service_onee_start(0U) != 0U &&
                       disk2_enabled == 0U,
                       "ONE//e start did not apply effective Disk II off")) {
                return 0;
            }
            vtw_service_set_disk2_config_enabled(1U);
            if (!check(disk2_enabled == 1U,
                       "live effective Disk II on was ignored during ONE//e")) {
                return 0;
            }
            vtw_service_onee_stop();
            if (!check(disk2_enabled == 1U,
                       "ONE//e stop changed effective Disk II on")) {
                return 0;
            }

            reset_fixture();
            set_onee_isolated();
            if (!check(vtw_service_onee_start(1U) != 0U &&
                       disk2_enabled == 1U,
                       "ONE//e start did not apply effective Disk II on")) {
                return 0;
            }
            vtw_service_set_disk2_config_enabled(0U);
            if (!check(disk2_enabled == 0U,
                       "live effective Disk II off was ignored during ONE//e")) {
                return 0;
            }
            vtw_service_onee_stop();
            if (!check(disk2_enabled == 0U,
                       "ONE//e stop changed effective Disk II off")) {
                return 0;
            }
            return 1;
        }

        static int test_onee_ordered_cold_reboot(void)
        {
            uint32_t before;
            const XTime hold_ticks =
                (XTime)VTW_ONEE_COLD_REBOOT_HOLD_MS *
                (COUNTS_PER_SECOND / 1000U);

            reset_fixture();
            set_onee_isolated();
            g_onee_running = 1U;
            g_onee_pause_requested = 1U;
            g_ovr_active = 1U;
            g_ovr_mode = CARD_CTRL_VTW_SPEED_DIVIDED;
            g_ovr_div = 19U;
            registers[reg_index(CARD_CTRL_VTW_STATUS_REG)] =
                CARD_CTRL_VTW_STATUS_ENABLE_EFF |
                CARD_CTRL_VTW_STATUS_CORE_RUN;
            before = write_count;

            if (!check(vtw_service_onee_cold_reboot() != 0U &&
                       g_onee_cold_reboot_active != 0U &&
                       boot_patch_count == 1U &&
                       boot_patch_reset_held_count == 1U &&
                       write_count == before + 4U &&
                       writes[before].address == CARD_CTRL_VTW_CTRL_REG &&
                       (writes[before].value &
                        (CARD_CTRL_VTW_CTRL_ENABLE_BIT |
                         CARD_CTRL_VTW_CTRL_CORE_RUN_BIT |
                         CARD_CTRL_VTW_CTRL_APPLE_RES_BIT |
                         CARD_CTRL_VTW_CTRL_PAUSE_BIT |
                         CARD_CTRL_VTW_CTRL_DISABLE_D2_ACCEL_BIT)) ==
                        (CARD_CTRL_VTW_CTRL_ENABLE_BIT |
                         CARD_CTRL_VTW_CTRL_CORE_RUN_BIT |
                         CARD_CTRL_VTW_CTRL_APPLE_RES_BIT |
                         CARD_CTRL_VTW_CTRL_PAUSE_BIT |
                         CARD_CTRL_VTW_CTRL_DISABLE_D2_ACCEL_BIT) &&
                       writes[before + 1U].address ==
                           CARD_CTRL_VTW_SHADOW_ADDR_REG &&
                       writes[before + 1U].value == 0x003F3U &&
                       writes[before + 2U].address ==
                           CARD_CTRL_VTW_SHADOW_DATA_REG &&
                       writes[before + 2U].value == 0U &&
                       writes[before + 3U].address ==
                           CARD_CTRL_VTW_SHADOW_DATA_REG &&
                       writes[before + 3U].value == 0U,
                       "ONE//e reboot did not assert reset before cold signature clear")) {
                return 0;
            }
            if (!check(vtw_service_onee_running() != 0U &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 19U && g_ovr_active != 0U,
                       "ONE//e supervisor or live speed changed during reboot hold")) {
                return 0;
            }

            before = write_count;
            fake_time = hold_ticks - 1U;
            vtw_service_poll();
            if (!check(write_count == before &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_APPLE_RES_BIT) != 0U,
                       "ONE//e cold reboot released RES# before its hold time")) {
                return 0;
            }

            fake_time = hold_ticks;
            vtw_service_poll();
            if (!check(write_count == before + 1U &&
                       g_onee_cold_reboot_active == 0U &&
                       g_onee_running != 0U &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_APPLE_RES_BIT) == 0U &&
                       (ctrl_value() & (CARD_CTRL_VTW_CTRL_ENABLE_BIT |
                                        CARD_CTRL_VTW_CTRL_CORE_RUN_BIT |
                                        CARD_CTRL_VTW_CTRL_PAUSE_BIT)) ==
                                       (CARD_CTRL_VTW_CTRL_ENABLE_BIT |
                                        CARD_CTRL_VTW_CTRL_CORE_RUN_BIT |
                                        CARD_CTRL_VTW_CTRL_PAUSE_BIT) &&
                       ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED &&
                       ctrl_divider() == 19U && g_ovr_active != 0U,
                       "ONE//e cold reboot release lost session, pause, or speed state")) {
                return 0;
            }
            return 1;
        }

        static int test_onee_cpu_on_restart(void)
        {
            reset_fixture();
            set_onee_isolated();
            vtw_service_set_cpu(VTW_CPU_65C02);
            if (!check(vtw_service_onee_start(0U) &&
                       (first_core_run_ctrl & CARD_CTRL_VTW_CTRL_65C02_BIT),
                       "first released cycle must use the saved CPU")) return 0;
            uint32_t before = write_count;
            vtw_service_set_cpu(VTW_CPU_65816);
            if (!check(write_count == before &&
                       vtw_service_onee_set_paused(1U) &&
                       (ctrl_value() & CARD_CTRL_VTW_CTRL_65C02_BIT),
                       "menu pause applied the pending CPU")) return 0;
            ctrl_write_sticks = 0U;
            if (!check(!vtw_service_onee_cold_reboot() &&
                       g_active_cpu == VTW_CPU_65C02 &&
                       g_requested_cpu == VTW_CPU_65816,
                       "failed reset changed the active or pending CPU")) return 0;
            ctrl_write_sticks = 1U;
            before = write_count;
            if (!check(vtw_service_onee_cold_reboot() &&
                       writes[before].address == CARD_CTRL_VTW_CTRL_REG &&
                       (writes[before].value & (CARD_CTRL_VTW_CTRL_APPLE_RES_BIT |
                                                CARD_CTRL_VTW_CTRL_65C02_BIT)) ==
                                                CARD_CTRL_VTW_CTRL_APPLE_RES_BIT,
                       "CPU must switch under virtual reset")) return 0;
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED && ctrl_divider() == VTW_IIGS_DIVIDER,
                       "65816 first reset must select the IIgs default")) return 0;
            vtw_service_speed_step(1);
            if (!check(ctrl_divider() == 19U && strcmp(vtw_service_last_action_text(), "TW: 7 MHz (TransWarp GS)") == 0,
                       "65816 hotkey must use its own TransWarp GS preset")) return 0;
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_FULL, VTW_IIGS_DIVIDER);
            vtw_service_speed_step(1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED && ctrl_divider() == 3U &&
                       strcmp(vtw_service_last_action_text(), "TW: 44.4 MHz") == 0,
                       "65816 speed up from 33 MHz must select divider 3")) return 0;
            vtw_service_speed_step(1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED && ctrl_divider() == 3U,
                       "44.4 MHz must be the 65816 limit with TURBO off")) return 0;
            vtw_service_set_turbo_enabled(1U);
            vtw_service_speed_step(1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_TURBO, "step from 44.4 MHz to TURBO")) return 0;
            vtw_service_speed_step(-1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED && ctrl_divider() == 3U,
                       "step from TURBO to 44.4 MHz")) return 0;
            vtw_service_speed_step(-1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_FULL, "step from 44.4 MHz to 33 MHz")) return 0;
            vtw_service_set_speed(CARD_CTRL_VTW_SPEED_DIVIDED, 4U);
            vtw_service_speed_step(1);
            if (!check(ctrl_speed() == CARD_CTRL_VTW_SPEED_DIVIDED && ctrl_divider() == 3U,
                       "a saved divider of 4 must step up to 44.4 MHz")) return 0;
            uint32_t live_ctrl = ctrl_value();
            vtw_service_configure_speed(VTW_CPU_65C02, CARD_CTRL_VTW_SPEED_1MHZ, 37U, 1U);
            if (!check(ctrl_value() == live_ctrl && g_ovr_active && g_65c02_speed.mode == CARD_CTRL_VTW_SPEED_1MHZ,
                       "editing the other CPU changed the active hotkey override")) return 0;
            /* A second edit during the hold belongs to the following restart. */
            vtw_service_set_cpu(VTW_CPU_65C02);
            fake_time += (XTime)VTW_ONEE_COLD_REBOOT_HOLD_MS * (COUNTS_PER_SECOND / 1000U);
            vtw_service_poll();
            return check(g_onee_running && !g_onee_cold_reboot_active &&
                         (ctrl_value() & (CARD_CTRL_VTW_CTRL_65C02_BIT |
                                          CARD_CTRL_VTW_CTRL_APPLE_RES_BIT)) == 0U,
                         "reset release changed the selected CPU");
        }

        int main(void)
        {
            if (!test_host_live_controls() ||
                !test_turbo_speed_controls() ||
                !test_turbo_opt_in() ||
                !test_turbo_config_before_service_init() ||
                !test_onee_live_controls_without_host_intent() ||
                !test_failed_live_writes_and_idle_apply() ||
                !test_idle_speed_actions_stay_off() ||
                !test_host_startup_speed_actions_preserve_phase() ||
                !test_onee_configured_and_live_speed_boundaries() ||
                !test_disk2_effective_state_applies_directly() ||
                !test_onee_ordered_cold_reboot() || !test_onee_cpu_on_restart()) {
                return 1;
            }
            puts("ONEE VTW LIVE CONTROL NATIVE PASS");
            return 0;
        }
    '''), encoding="utf-8")

    original = harness.read_text(encoding="utf-8")
    harness.write_text(original.replace(
        "int main(void)", menu_speed_replay_harness() + "\nint main(void)").replace(
        "if (!test_host_live_controls() ||",
        "if (!test_menu_speed_replay() || !test_host_live_controls() ||"),
        encoding="utf-8")
    compile_cmd = [
        str(compiler), "-std=c11", "-Wall", "-Wextra", "-Werror",
        str(harness), "-o", str(executable), f"-I{BUILD}",
        f"-I{FRONTEND}", f"-I{REPO_ROOT / 'ps_sources' / 'lib'}",
    ]
    if "mingw" in compiler.as_posix().lower():
        compile_cmd.insert(5, "-static")
    compiled = subprocess.run(
        compile_cmd, cwd=REPO_ROOT, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if compiled.returncode != 0:
        print(compiled.stdout)
        print("FAIL native_speed_control_test: host compilation failed")
        return False
    ran = subprocess.run(
        [str(executable)], cwd=REPO_ROOT, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if (ran.returncode != 0 or
            "ONEE VTW LIVE CONTROL NATIVE PASS" not in ran.stdout):
        print(ran.stdout)
        print("FAIL native_speed_control_test: harness failed")
        return False
    print("PASS native_speed_control_test")
    if prove_regression:
        mutant = BUILD / "onee_vtw_runtime_old_reapply.c"
        mutant_exe = BUILD / "onee_vtw_runtime_old_reapply.exe"
        text = harness.read_text(encoding="utf-8")
        old = "vtw_service_configure_speed(cpu, speed.mode, speed.divider, force);"
        require(text.count(old) == 1, "expected one production generic speed callback")
        mutant.write_text(text.replace(old, "(void)force; vtw_service_configure_speed(cpu, speed.mode, speed.divider, 1U);"),
                          encoding="utf-8")
        mutant_cmd = [str(mutant) if part == str(harness) else
                      str(mutant_exe) if part == str(executable) else part
                      for part in compile_cmd]
        subprocess.run(mutant_cmd, cwd=REPO_ROOT, check=True)
        failed = subprocess.run([str(mutant_exe)], cwd=REPO_ROOT, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        require(failed.returncode != 0 and "settings retry changed live speed" in failed.stdout,
                "old force-select reapply must fail the behavioral regression")
        print("PASS old force-select reapply mutant rejected: " + failed.stdout.strip())
    return True


def main() -> int:
    failures = []
    for test in TESTS:
        try:
            test()
        except TestFailure as exc:
            failures.append((test.__name__, str(exc)))
            print(f"FAIL {test.__name__}: {exc}")
        else:
            print(f"PASS {test.__name__}")
    native_ok = run_native_speed_control_test("--prove-speed-replay-regression" in sys.argv[1:])
    if failures or not native_ok:
        print(f"{len(TESTS) - len(failures)} of {len(TESTS)} tests passed; "
              f"{len(failures)} failed")
        return 1
    print(f"{len(TESTS)} ONE//e vTW source checks and native test passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
