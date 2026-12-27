#!/usr/bin/env python3
"""Run the production gamepad bridge and HID slot lifecycle in a native harness."""

from __future__ import annotations

import re
import subprocess
from pathlib import Path

from test_onee_input_service import find_native_c_compiler


ROOT = Path(__file__).resolve().parents[1]
FRONTEND = ROOT / "ps_sources" / "frontend"
BUILD = ROOT / "build" / "usb_gamepad_input_test"
FUNCTIONS = (
    "usb_hid_menu_source_from_keyboard_usage",
    "usb_hid_menu_source_is_keyboard",
    "usb_hid_menu_source_from_gamepad_button", "usb_hid_menu_source_is_gamepad",
    "screenshot_source_valid", "screenshot_push_source", "vtw_push_source",
    "usb_hid_service_set_screenshot_sources", "usb_hid_service_set_vtw_sources",
    "mouse_menu_push_event", "mouse_menu_push_action",
    "mouse_menu_push_bindable_action", "mouse_menu_action_from_source",
    "keyboard_menu_push_source", "hid_source_list_add",
    "keyboard_menu_push_text",
    "keyboard_menu_start_ok_hold", "hid_process_keyboard_usages", "hid_keyboard_shortcut", "hid_forward_keyboard_usages",
    "hid_update_keyboard_menu", "hid_keyboard_control_pulse", "hid_decode_keyboard_chunk",
    "mouse_menu_source_button_mask", "menu_hold_source_valid",
    "hid_slot_reset_menu_state", "hid_slot_reset", "hid_slots_reset_all",
    "hid_slots_reset_menu_state", "hid_slot_from_hid", "hid_slot_find_free",
    "usb_gamepad_input_connect", "usb_gamepad_input_disconnect",
    "hid_source_in_list", "menu_source_is_down", "menu_start_open_close_hold",
    "menu_finish_open_close_hold", "menu_poll_open_close_hold",
    "hid_slots_poll_holds", "mouse_menu_start_ok_hold",
    "mouse_menu_finish_ok_hold", "mouse_menu_push_button_edge",
    "mouse_menu_process_buttons", "hid_legacy_menu_buttons", "gamepad_menu_process_buttons", "hid_axis_active_from_rest",
    "gamepad_menu_fixed_button_action", "gamepad_menu_push_fixed",
    "hid_menu_push_hat", "hid_menu_push_axis", "hid_process_gamepad_report",
    "hid_report_id_matches", "hid_extract_bits", "hid_sign_extend",
    "hid_item_signed_value", "hid_desktop_usage_for_field", "hid_onee_axis_from_usage",
    "hid_process_keyboard_chunks", "hid_packet_complete",
    "hid_process_boot_mouse_report",
    "usb_hid_service_mouse_devices", "usb_hid_service_set_mouse_source",
    "mouse_refresh_sources", "mouse_slot_contributes", "mouse_card_aggregate_buttons",
    "mouse_card_publish_buttons", "mouse_mark_connected", "mouse_release_slot",
    "mouse_apply_motion", "mouse_scale_delta", "usb_hid_service_set_sensitivity",
    "hid_collect_button_item", "hid_collect_desktop_item",
    "hid_report_info_has_absolute_joystick", "hid_report_info_has_relative_mouse",
    "hid_pop_relative_detent", "hid_prepare_relative_report", "hid_poll_relative_inputs", "hid_clear_relative_inputs",
    "hid_process_report_protocol_report",
    "hid_parse_report_descriptor",
    "controller_string_descriptor", "controller_optional_strings", "identify_controller", "usb_gamepad_input_identify",
    "usb_gamepad_input_report", "hid_process_report", "hid_report_len", "hid_report_packet", "hid_report_complete",
    "hid_led_cancel", "hid_led_set_bit", "hid_poll_keyboard_leds",
    "hid_slots_retry_reports", "usbh_hid_run", "usbh_hid_stop",
    "usb_hid_service_set_menu_capture", "usb_hid_service_set_joystick_preview",
    "usb_hid_service_set_text_capture",
    "usb_hid_service_set_onee_fixed_mode",
    "usb_hid_service_set_onee_standby_mode",
    "usb_hid_service_set_binding_capture", "usb_hid_service_set_gamepad_binding_mask",
    "usb_hid_service_set_onee_input_blocked",
    "usb_hid_service_all_input_released", "usb_hid_service_set_menu_ok_source",
    "usb_hid_service_set_menu_open_close_source",
    "usb_hid_service_pop_menu_event",
)


def extract_function(source: str, name: str) -> tuple[str, str]:
    match = re.search(
        rf"^(?:static\s+)?[A-Za-z_][A-Za-z0-9_ *\t]*\b{re.escape(name)}"
        r"\s*\([^;{}]*\)\s*\{", source, re.MULTILINE,
    )
    if match is None:
        raise AssertionError(f"missing production function {name}")
    brace = match.end() - 1
    depth = 1
    end = brace + 1
    while depth:
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    return source[match.start():brace].strip() + ";", source[match.start():end]


def render_production_harness(source: str, boot_keyboard: bool = False) -> str:
    """Insert production functions; reusable by the profile text-path harness."""
    descriptor = extract_function(source, "hid_parse_report_descriptor")[1]
    assert "appletini_usb_parse_input_descriptor" in descriptor
    assert "&slot->descriptor_meta" in descriptor
    assert "slot2_gamepad_service_poll();" in extract_function(source, "usb_hid_service_poll")[1]
    slot = re.search(r"typedef struct \{.*?\} usb_hid_slot_t;", source, re.DOTALL)
    if slot is None:
        raise AssertionError("missing production USB slot type")
    names = (*FUNCTIONS, "hid_process_boot_keyboard_report") if boot_keyboard else FUNCTIONS
    functions = [extract_function(source, name) for name in names]
    pct = (FRONTEND / "pc_transporter_service.c").read_text(encoding="utf-8")
    functions.extend(extract_function(pct, name) for name in (
        "collect_keys", "pc_transporter_service_keyboard_report", "sync_keyboard_focus",
        "pc_transporter_service_cga_state"))
    harness = (ROOT / "scripts" / "fixtures" /
               "usb_gamepad_input_harness.c").read_text(encoding="utf-8")
    if boot_keyboard:
        harness = harness.replace(extract_function(harness, "hid_process_boot_keyboard_report")[1], "")
    harness = harness.replace("/* PRODUCTION_SLOT */", slot.group())
    harness = harness.replace("/* PRODUCTION_PCT_KEYBOARD */",
                              pct[pct.index("static uint8_t key_state["):
                                  pct.index("static void collect_keys")])
    hid_header = (ROOT / "third_party/CherryUSB/class/hid/usbh_hid.h").read_text()
    report_types = hid_header[hid_header.index("struct usbh_hid_report_item_attribute"):
                              hid_header.index("struct usbh_hid {")]
    parser = (FRONTEND / "usb_gamepad_descriptor.h").read_text().replace('#include "usbh_hid.h"', "")
    harness = harness.replace("/* PRODUCTION_REPORT_TYPES */", report_types + "\n" + parser)
    harness = harness.replace("/* PRODUCTION_PROTOTYPES */",
                              "\n".join(item[0] for item in functions))
    harness = harness.replace("/* PRODUCTION_FUNCTIONS */",
                              "\n\n".join(item[1] for item in functions))
    return harness


def main() -> int:
    compiler = find_native_c_compiler()
    if compiler is None:
        print("SKIP native USB gamepad input: no host C compiler")
        return 0
    source = (FRONTEND / "usb_hid_service.c").read_text(encoding="utf-8")
    harness = render_production_harness(source)
    BUILD.mkdir(parents=True, exist_ok=True)
    c_file = BUILD / "usb_gamepad_input.c"
    executable = BUILD / "usb_gamepad_input.exe"
    c_file.write_text(harness, encoding="utf-8")
    command = [str(compiler), "-std=c11", "-Wall", "-Wextra", "-Werror",
               str(c_file), str(FRONTEND / "usb_controller_identity.c"),
               "-I", str(FRONTEND), "-I", str(ROOT / "scripts" / "fixtures"), "-I",
               str(ROOT / "third_party" / "CherryUSB" / "class" / "hid"),
               "-I", str(ROOT / "third_party" / "CherryUSB" / "common"),
               "-o", str(executable)]
    if "mingw" in str(compiler).lower():
        command.insert(1, "-static")
    compiled = subprocess.run(command, capture_output=True, text=True)
    if compiled.returncode:
        raise AssertionError("gamepad bridge compile failed:\n" +
                             compiled.stdout + compiled.stderr)
    ran = subprocess.run([str(executable)], capture_output=True, text=True)
    if ran.returncode:
        raise AssertionError("gamepad bridge behavior failed:\n" +
                             ran.stdout + ran.stderr)
    print(ran.stdout.strip())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
