#!/usr/bin/env python3
"""Source and native C checks for ONE//e and vTW USB input firmware."""

import shutil
import re
import subprocess
import textwrap
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
FRONTEND = ROOT / "ps_sources" / "frontend"
SERVICE_C = FRONTEND / "onee_input_service.c"
SERVICE_H = FRONTEND / "onee_input_service.h"
USB_C = FRONTEND / "usb_hid_service.c"
VITIS_SCRIPT = ROOT / "scripts" / "create_vitis_workspace.py"
BUILD = ROOT / "build" / "onee_input_service_test"


class TestFailure(AssertionError):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise TestFailure(message)


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def between(source: str, start: str, end: str) -> str:
    first = source.find(start)
    last = source.find(end, first + len(start))
    require(first >= 0 and last > first, f"could not isolate {start}")
    return source[first:last]


def test_bridge_registers_and_hard_runtime_gate() -> None:
    source = read(SERVICE_C)
    active = between(source,
                     "static uint8_t onee_input_bridge_active",
                     "static void onee_key_queue_clear")
    poll = between(source,
                   "void onee_input_service_poll",
                   "uint8_t onee_input_service_keyboard_report")

    for offset in ("0x5CU", "0x5DU", "0x5EU", "0x5FU"):
        require(offset in source, f"missing input bridge offset {offset}")
    require("onee_service_state() != ONEE_SERVICE_STATE_RUNNING" in active and
            "CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT" in active and
            "ONEE_INPUT_STATUS_ENABLED_BIT" in active and
            "ONEE_INPUT_STATUS_SIGNATURE" in active,
            "writes must require RUNNING, EFFECTIVE, and the live bridge signature")
    require(poll.find("onee_input_bridge_active() == 0U") <
            poll.find("REG_WRITE("),
            "the poll gate must precede every bridge write")


def test_queue_is_edge_only_and_backpressured() -> None:
    source = read(SERVICE_C)
    keyboard = between(source,
                       "uint8_t onee_input_service_keyboard_report",
                       "void onee_input_service_joystick_report")
    poll = between(source,
                   "void onee_input_service_poll",
                   "uint8_t onee_input_service_keyboard_report")

    require("ONEE_INPUT_QUEUE_DEPTH 32U" in source and
            "g_key_queue_count >= ONEE_INPUT_QUEUE_DEPTH" in source and
            "g_key_queue_drop_count" in source,
            "a bounded software queue must absorb hardware FIFO backpressure")
    require("onee_key_in_report(usage," in keyboard and
            "slot->keys," in keyboard and
            "slot->key_count)" in keyboard and
            "onee_key_queue_push(code);" in keyboard,
            "only a new HID usage may enqueue an Apple key")
    require("ONEE_INPUT_FIFO_STATUS_EMPTY_BIT      (1UL << 13)" in source,
            "key repeat must see whether the PL FIFO still holds a key")
    require("ONEE_INPUT_FIFO_STATUS_FULL_BIT       (1UL << 12)" in source and
            "ONEE_INPUT_FIFO_STATUS_FULL_BIT" in poll and
            "REG_WRITE(ONEE_INPUT_KEY_FIFO_REG" in poll and
            "--g_key_queue_count;" in poll,
            "the software queue must retain keys while the PL FIFO is full")


def test_ascii_control_and_navigation_mapping() -> None:
    source = read(SERVICE_C)
    translate = between(source,
                        "static uint8_t onee_ascii_from_usage",
                        "static uint8_t onee_normalize_axis")

    require("shift ^ caps_lock" in translate and
            "return (uint8_t)(letter + 1U);" in translate,
            "letters must honor Shift/Caps Lock and Ctrl-A through Ctrl-Z")
    expected = (
        "HID_KBD_USAGE_ENTER", "HID_KBD_USAGE_ESCAPE",
        "HID_KBD_USAGE_DELETE", "HID_KBD_USAGE_TAB",
        "HID_KBD_USAGE_SPACE", "HID_KBD_USAGE_DELFWD",
        "HID_KBD_USAGE_RIGHT", "HID_KBD_USAGE_LEFT",
        "HID_KBD_USAGE_DOWN", "HID_KBD_USAGE_UP",
        "HID_KBD_USAGE_KPD1", "HID_KBD_USAGE_KPD0",
    )
    require(all(token in translate for token in expected) and
            "unshifted_number" in translate and
            "shifted_punctuation" in translate,
            "ASCII, control, arrow, punctuation, and keypad maps are incomplete")


def test_apple_keys_caps_and_reset_chords() -> None:
    service = read(SERVICE_C)
    usb = read(USB_C)
    keyboard = between(service,
                       "uint8_t onee_input_service_keyboard_report",
                       "void onee_input_service_joystick_report")

    require("slot->modifier & HID_MOD_LALT" in service and
            "ONEE_INPUT_LIVE_OPEN_APPLE_BIT" in service and
            "slot->modifier & HID_MOD_RALT" in service and
            "ONEE_INPUT_LIVE_CLOSED_APPLE_BIT" in service and
            "HID_MOD_LALT | HID_MOD_LGUI" not in service and
            "HID_MOD_RALT | HID_MOD_RGUI" not in service,
            "only Left and Right Alt may map to Open and Closed Apple")
    require("usage == HID_KBD_USAGE_CAPSLOCK" in keyboard and
            "g_caps_lock ^= 1U;" in keyboard,
            "Caps Lock must toggle on a new HID usage edge")
    require("HID_KBD_USAGE_DELFWD" in keyboard and
            "(modifier & HID_MOD_CTRL)" in keyboard and
            "(modifier & HID_MOD_ALT)" in keyboard and
            "g_cold_reboot_pending = 1U;" in keyboard and
            "reset_delete_consumed" in keyboard and
            "reset_modifier_consumed" in keyboard and
            "onee_input_service_take_cold_reboot_request" in service and
            "void onee_input_service_prepare_cold_reboot" in service and
            "ONEE_INPUT_CONTROL_FIFO_FLUSH_BIT |" in service and
            "ONEE_INPUT_CONTROL_RELEASE_LIVE_BIT" in service,
            "Ctrl+Alt+forward Delete must queue an ordered cold reboot and flush stale input")
    require("ONEE_INPUT_CONTROL_RESET_BIT" in service,
            "Ctrl+forward Delete must use the existing virtual warm-reset request")
    require("onee_reset_chord" in usb and
            "HID_KBD_USAGE_DELFWD" in usb,
            "the consumed reset Delete key must not reach normal USB bindings")


def test_held_key_repeat_contract() -> None:
    source = read(SERVICE_C)
    repeat_select = between(source,
                            "static void onee_repeat_reselect",
                            "static void onee_repeat_poll")
    repeat_poll = between(source,
                          "static void onee_repeat_poll",
                          "static uint8_t onee_normalize_axis")
    keyboard = between(source,
                       "uint8_t onee_input_service_keyboard_report",
                       "void onee_input_service_joystick_report")

    require("ONEE_INPUT_REPEAT_DELAY_MS 500U" in source and
            "ONEE_INPUT_REPEAT_RATE_MS  100U" in source and
            "cherryusb_baremetal_ms()" in source and
            "onee_time_reached" in source and
            "g_repeat_deadline_ms = now + ONEE_INPUT_REPEAT_RATE_MS" in source,
            "repeat delay and rate must use wrap-safe wall time without catch-up")
    require("key_press_order" in source and
            "order > best_order" in repeat_select and
            "g_repeat_slot = best_slot" in repeat_select and
            "g_repeat_usage = best_usage" in repeat_select,
            "the newest held repeatable key across all HID slots must win")
    require("usage == HID_KBD_USAGE_CAPSLOCK" in source and
            "usage == HID_KBD_USAGE_PAUSE" in source and
            "onee_ascii_from_usage(usage, modifier, g_caps_lock) != 0U" in source,
            "Caps Lock, Pause, and unmapped usages must never become repeat keys")
    require("g_slots[g_repeat_slot].modifier" in repeat_poll and
            "current modifier byte and the current Caps Lock" in repeat_poll and
            "onee_key_queue_push(code);" in repeat_poll,
            "each repeat must use current modifiers and Caps Lock")
    require("next_press_order" in keyboard and
            "onee_repeat_reselect();" in keyboard and
            "onee_repeat_clear_press_orders();" in source and
            "onee_repeat_reselect();" in between(
                source,
                "void onee_input_service_disconnect",
                "void onee_input_service_release_all"),
            "press, release, disconnect, and session transitions must reselect or cancel")


def test_four_paddles_are_normalized_with_stable_fallbacks() -> None:
    source = read(SERVICE_C)
    normalize = between(source,
                        "static uint8_t onee_normalize_axis",
                        "static uint32_t onee_live_word")
    paddles = between(source,
                      "static uint8_t onee_mapped_paddle",
                      "static void onee_input_session_stop")

    require("value < logical_min" in normalize and
            "value > logical_max" in normalize and
            "position * 255" in normalize and
            "return 0x80U" in normalize,
            "axes must clamp and normalize their HID logical range to 0..255")
    require("ONEE_INPUT_AXIS_X" in paddles and
            "ONEE_INPUT_AXIS_Y" in paddles and
            "ONEE_INPUT_AXIS_RX" in paddles and
            "ONEE_INPUT_AXIS_Z" in paddles and
            "ONEE_INPUT_AXIS_RY" in paddles and
            "ONEE_INPUT_AXIS_RZ" in paddles,
            "PDL0-3 must use X/Y/Rx/Ry with Z/Rz fallbacks")


def test_lowest_slot_owns_buttons_and_disconnect_recenters() -> None:
    source = read(SERVICE_C)
    live = between(source,
                   "static uint32_t onee_live_word",
                   "static uint8_t onee_axis_or_neutral")
    disconnect = between(source,
                         "void onee_input_service_disconnect",
                         "void onee_input_service_release_all")

    require("joystick_owner == ONEE_INPUT_DEVICE_SLOT_COUNT" in live and
            "joystick_owner = i;" in live,
            "the lowest active joystick slot must still own buttons")
    require("memset(&g_slots[slot_index], 0" in disconnect and
            "g_live_dirty = 1U" in disconnect and
            "g_paddles_dirty = 1U" in disconnect and
            "ONEE_INPUT_NEUTRAL_PADDLES" in source,
            "disconnect must release buttons and select the next owner or neutral")


def test_vtw_gate_and_menu_joystick_lifetime() -> None:
    source = read(SERVICE_C)
    usb = read(USB_C)
    poll = between(source, "void onee_input_service_poll",
                   "uint8_t onee_input_service_take_cold_reboot_request")
    vtw = between(source, "static void vtw_joystick_poll",
                  "static void onee_input_session_stop")
    joystick = between(usb, "static void hid_process_gamepad_report(\n",
                       "void usb_gamepad_input_report(")
    blocked = between(usb, "void usb_hid_service_set_onee_input_blocked",
                      "uint8_t usb_hid_service_all_input_released")
    require(poll.index("vtw_joystick_poll();") <
            poll.index("onee_input_bridge_active() == 0U"),
            "physical-host vTW polling must precede the ONE//e-only gate")
    require("CARD_CTRL_VTW_JOYSTICK_SIGNATURE" in vtw and
            "CARD_CTRL_VTW_JOYSTICK_ENABLED_BIT" in vtw and
            "g_vtw_joystick_active = 0U" in vtw and
            vtw.index("REG_WRITE(CARD_CTRL_VTW_JOYSTICK_PADDLES_REG") <
            vtw.index("REG_WRITE(CARD_CTRL_VTW_JOYSTICK_CONTROL_REG"),
            "vTW writes require its signature/enable gate and ordered commit")
    require("g_onee_input_blocked" not in joystick and
            "onee_input_service_set_blocked(" in blocked and
            "g_menu_capture != 0U || g_onee_input_blocked != 0U" in blocked and
            "onee_input_service_release_keyboard();" in usb,
            "menu/routing changes must retain joystick preview state")


def test_hid_parser_feeds_boot_keyboard_and_absolute_joystick() -> None:
    source = read(USB_C)
    keyboard = between(source,
                       "static uint8_t hid_forward_keyboard_usages",
                       "static void hid_process_boot_keyboard_report")
    report = between(source,
                     "static void hid_process_report_protocol_report",
                     "static void hid_process_report(")

    require("onee_input_service_keyboard_report(slot->index" in keyboard,
            "boot and report-protocol keyboards must share the ONE//e hook")
    require("hid_report_info_has_absolute_joystick" in source and
            "HID_MAINITEM_RELATIVE" in source and
            "slot->interface_protocol == HID_PROTOCOL_MOUSE" in source,
            "joystick detection must require non-mouse absolute HID axes")
    require("hid_process_gamepad_report(slot, &joystick" in report and
            "onee_input_service_joystick_report(slot->index, report)" in source and
            "joystick.buttons_valid = button_seen" in report,
            "parsed absolute axes and PB0-PB2 must reach the ONE//e service")


def test_usb_lifecycle_drives_input_lifecycle() -> None:
    source = read(USB_C)
    init = between(source,
                   "int usb_hid_service_init",
                   "int usb_hid_service_start")
    stop = between(source,
                   "void usb_hid_service_stop",
                   "void usb_hid_service_set_sensitivity")
    poll = source[source.find("void usb_hid_service_poll"):]

    require("onee_input_service_init();" in init and
            "onee_input_service_release_all();" in stop and
            "onee_input_service_disconnect(slot->index);" in source,
            "USB init, stop, and disconnect must release saved ONE//e input")
    first_input = poll.find("onee_input_service_poll();")
    usb_host = poll.find("cherryusb_host_poll")
    second_input = poll.find("onee_input_service_poll();", first_input + 1)
    require(0 <= first_input < usb_host < second_input,
            "USB poll must arm before reports and flush newly parsed input after")


def test_frontend_build_includes_input_service() -> None:
    build = read(VITIS_SCRIPT)

    require('"../../../ps_sources/frontend/onee_input_service.c"' in build,
            "the Vitis frontend component must compile the ONE//e input service")


TESTS = (
    test_bridge_registers_and_hard_runtime_gate,
    test_queue_is_edge_only_and_backpressured,
    test_ascii_control_and_navigation_mapping,
    test_apple_keys_caps_and_reset_chords,
    test_held_key_repeat_contract,
    test_four_paddles_are_normalized_with_stable_fallbacks,
    test_lowest_slot_owns_buttons_and_disconnect_recenters,
    test_vtw_gate_and_menu_joystick_lifetime,
    test_hid_parser_feeds_boot_keyboard_and_absolute_joystick,
    test_usb_lifecycle_drives_input_lifecycle,
    test_frontend_build_includes_input_service,
)


def find_native_c_compiler() -> Path | None:
    for name in ("gcc", "cc", "clang"):
        found = shutil.which(name)
        if found:
            return Path(found)
    # Recent AMD installs can live outside the old C:/Xilinx tree. Keep the
    # USB runtime tests from silently skipping their bundled native compiler.
    for xilinx in (Path("C:/Xilinx"), Path("C:/AMDDesignTools"),
                   Path("E:/AMDDesignTools")):
        matches = sorted(
            xilinx.glob(
                "*/tps/mingw/*/win64.o/nt/bin/x86_64-w64-mingw32-gcc.exe"
            ),
            key=lambda path: tuple(int(part) for part in
                                   re.findall(r"\d+", path.as_posix())),
            reverse=True,
        )
        if matches:
            return matches[0]
    return None


def run_native_behavior_test() -> bool:
    compiler = find_native_c_compiler()
    if compiler is None:
        print("SKIP native_behavior_test: no host C compiler")
        return True

    if BUILD.exists():
        shutil.rmtree(BUILD)
    BUILD.mkdir(parents=True)
    harness = BUILD / "onee_input_service_harness.c"
    executable = BUILD / "onee_input_service_harness.exe"
    harness.write_text(textwrap.dedent(r'''
        #include <stdint.h>
        #include <stdio.h>
        #include <string.h>

        static uint32_t test_reg_read(uint32_t address);
        static void test_reg_write(uint32_t address, uint32_t value);
        static uint32_t test_time_ms;

        uint32_t cherryusb_baremetal_ms(void)
        {
            return test_time_ms;
        }

        #define COMMON_H
        #define REG_READ(address) test_reg_read((uint32_t)(address))
        #define REG_WRITE(address, value) \
            test_reg_write((uint32_t)(address), (uint32_t)(value))
        #include "../../ps_sources/frontend/onee_input_service.c"

        typedef struct {
            uint32_t address;
            uint32_t value;
        } write_event_t;

        static uint32_t registers[256];
        static write_event_t writes[256];
        static uint32_t write_count;
        static onee_service_state_t service_state;

        static uint32_t reg_index(uint32_t address)
        {
            return (address - APPLE_DEBUG_BASE) / 4U;
        }

        static uint32_t test_reg_read(uint32_t address)
        {
            /* The PL FIFO reports EMPTY (bit 13) when it holds no key. A
             * fixture value of zero stands for that drained FIFO. */
            if (reg_index(address) == 0x5CU && registers[0x5CU] == 0U) {
                return 1UL << 13;
            }
            return registers[reg_index(address)];
        }

        static void test_reg_write(uint32_t address, uint32_t value)
        {
            writes[write_count].address = address;
            writes[write_count].value = value;
            ++write_count;
            if (address == CARD_CTRL_VTW_JOYSTICK_CONTROL_REG) {
                registers[reg_index(address)] =
                    (registers[reg_index(address)] & ~0x0FUL) | (value & 0x0FU);
            }
        }

        onee_service_state_t onee_service_state(void)
        {
            return service_state;
        }

        static void fail(const char *message)
        {
            fprintf(stderr, "FAIL: %s\n", message);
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

        static uint32_t last_write(uint32_t address)
        {
            for (uint32_t i = write_count; i != 0U; --i) {
                if (writes[i - 1U].address == address) {
                    return writes[i - 1U].value;
                }
            }
            return 0xFFFFFFFFU;
        }

        static void release_keys(uint8_t slot)
        {
            (void)onee_input_service_keyboard_report(slot, 0U, NULL, 0U);
        }

        static uint32_t warm_reset_writes(void)
        {
            uint32_t count = 0U;
            for (uint32_t i = 0U; i < write_count; ++i) {
                if (writes[i].address == ONEE_INPUT_CONTROL_REG &&
                    (writes[i].value & 1U) != 0U) {
                    ++count;
                }
            }
            return count;
        }

        static void reset_chord_fixture(void)
        {
            memset(registers, 0, sizeof(registers));
            memset(writes, 0, sizeof(writes));
            write_count = 0U;
            test_time_ms = 0U;
            service_state = ONEE_SERVICE_STATE_RUNNING;
            registers[0x5BU] = CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT;
            registers[0x5FU] = (0xE1UL << 24) | (1UL << 9);
            onee_input_service_init();
            onee_input_service_poll();
            write_count = 0U;
        }

        static int test_nkro_capacity(void)
        {
            uint8_t keys[64];
            uint32_t before;
            reset_chord_fixture();
            for (uint8_t index = 0U; index < 63U; ++index)
                keys[index] = 0x80U + index;
            keys[63] = HID_KBD_USAGE_A;
            (void)onee_input_service_keyboard_report(0U, 0U, keys, 64U);
            onee_input_service_poll();
            if (g_slots[0].key_count != 64U ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 'a') {
                fail("64th NKRO key did not reach saved state and Apple FIFO");
                return 1;
            }
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            (void)onee_input_service_keyboard_report(0U, 0U, &keys[63], 1U);
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("releasing other NKRO keys repeated the held last key");
                return 1;
            }
            release_keys(0U);
            keys[63] = HID_KBD_USAGE_DELFWD;
            if (!onee_input_service_keyboard_report(0U, HID_MOD_LCTRL, keys, 64U)) {
                fail("Ctrl+Delete beyond the eighth NKRO key was not consumed");
                return 1;
            }
            onee_input_service_poll();
            if (warm_reset_writes() != 1U) {
                fail("NKRO Ctrl+Delete did not request exactly one warm reset");
                return 1;
            }
            return 0;
        }

        static int test_reset_chords(void)
        {
            const uint8_t delete_key = HID_KBD_USAGE_DELFWD;
            const uint8_t backspace_key = HID_KBD_USAGE_DELETE;
            const uint8_t letter_key = HID_KBD_USAGE_A;
            const uint8_t controls[] = { HID_MOD_LCTRL, HID_MOD_RCTRL };
            const uint8_t alts[] = { HID_MOD_LALT, HID_MOD_RALT };
            uint32_t before;

            for (uint32_t side = 0U; side < 2U; ++side) {
                for (uint32_t release_control_first = 0U;
                     release_control_first < 2U; ++release_control_first) {
                    reset_chord_fixture();
                    if (onee_input_service_keyboard_report(
                            0U, controls[side], &delete_key, 1U) == 0U) {
                        fail("Ctrl+forward Delete was not consumed");
                        return 1;
                    }
                    onee_input_service_poll();
                    if (warm_reset_writes() != 1U ||
                        onee_input_service_take_cold_reboot_request() != 0U ||
                        writes_to(ONEE_INPUT_KEY_FIFO_REG) != 0U) {
                        fail("either Ctrl+Delete must request warm reset without cold reboot or input");
                        return 1;
                    }
                    for (uint32_t held = 0U; held < 5U; ++held) {
                        (void)onee_input_service_keyboard_report(
                            0U, controls[side], &delete_key, 1U);
                        test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS;
                        onee_input_service_poll();
                    }
                    if (warm_reset_writes() != 1U ||
                        writes_to(ONEE_INPUT_KEY_FIFO_REG) != 0U ||
                        onee_input_service_take_cold_reboot_request() != 0U) {
                        fail("held Ctrl+Delete repeated reset or leaked a repeat key");
                        return 1;
                    }
                    if (release_control_first != 0U) {
                        if (onee_input_service_keyboard_report(
                                0U, 0U, &delete_key, 1U) == 0U) {
                            fail("held reset Delete reached generic routing after Ctrl release");
                            return 1;
                        }
                    } else {
                        (void)onee_input_service_keyboard_report(
                            0U, controls[side], NULL, 0U);
                    }
                    onee_input_service_poll();
                    test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS +
                                    ONEE_INPUT_REPEAT_RATE_MS;
                    onee_input_service_poll();
                    release_keys(0U);
                    onee_input_service_poll();
                    if (warm_reset_writes() != 1U ||
                        writes_to(ONEE_INPUT_KEY_FIFO_REG) != 0U ||
                        onee_input_service_take_cold_reboot_request() != 0U ||
                        (last_write(ONEE_INPUT_LIVE_REG) & 7U) != 0U) {
                        fail("warm reset chord release leaked Delete or modifier state");
                        return 1;
                    }
                    (void)onee_input_service_keyboard_report(
                        0U, controls[side], &delete_key, 1U);
                    onee_input_service_poll();
                    if (warm_reset_writes() != 2U) {
                        fail("warm reset did not rearm after all chord keys released");
                        return 1;
                    }
                }
            }

            /* A warm reset drops a queued key before that key can reach the
             * reset machine. It must flush PL input as well as software input. */
            reset_chord_fixture();
            registers[0x5CU] = 1UL << 12;
            (void)onee_input_service_keyboard_report(
                1U, 0U, &letter_key, 1U);
            onee_input_service_poll();
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_LCTRL, &delete_key, 1U);
            onee_input_service_poll();
            registers[0x5CU] = 0U;
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS +
                            ONEE_INPUT_REPEAT_RATE_MS;
            onee_input_service_poll();
            if (warm_reset_writes() != 1U ||
                (last_write(ONEE_INPUT_CONTROL_REG) &
                    (1U | ONEE_INPUT_CONTROL_FIFO_FLUSH_BIT |
                     ONEE_INPUT_CONTROL_RELEASE_LIVE_BIT)) !=
                    (1U | ONEE_INPUT_CONTROL_FIFO_FLUSH_BIT |
                     ONEE_INPUT_CONTROL_RELEASE_LIVE_BIT) ||
                writes_to(ONEE_INPUT_KEY_FIFO_REG) != 0U) {
                fail("warm reset did not flush stale software and PL input");
                return 1;
            }

            for (uint32_t ctrl_side = 0U; ctrl_side < 2U; ++ctrl_side) {
                for (uint32_t alt_side = 0U; alt_side < 2U; ++alt_side) {
                    reset_chord_fixture();
                    (void)onee_input_service_keyboard_report(
                        0U, (uint8_t)(controls[ctrl_side] | alts[alt_side]),
                        &delete_key, 1U);
                    onee_input_service_poll();
                    if (warm_reset_writes() != 0U ||
                        onee_input_service_take_cold_reboot_request() == 0U ||
                        onee_input_service_take_cold_reboot_request() != 0U) {
                        fail("Ctrl+Alt+Delete no longer requests exactly one cold reboot");
                        return 1;
                    }
                    (void)onee_input_service_keyboard_report(
                        0U, (uint8_t)(controls[ctrl_side] | alts[alt_side]),
                        &delete_key, 1U);
                    onee_input_service_poll();
                    /* Releasing Alt first leaves Ctrl+Delete physically
                     * held; it must not cause a second, warm reset. */
                    (void)onee_input_service_keyboard_report(
                        0U, controls[ctrl_side], &delete_key, 1U);
                    onee_input_service_poll();
                    if (onee_input_service_keyboard_report(
                            0U, 0U, &delete_key, 1U) == 0U) {
                        fail("cold reset Delete reached generic routing during release");
                        return 1;
                    }
                    test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS;
                    onee_input_service_poll();
                    release_keys(0U);
                    onee_input_service_poll();
                    if (warm_reset_writes() != 0U ||
                        onee_input_service_take_cold_reboot_request() != 0U ||
                        writes_to(ONEE_INPUT_KEY_FIFO_REG) != 0U ||
                        (last_write(ONEE_INPUT_LIVE_REG) & 7U) != 0U) {
                        fail("held or releasing cold reset chord caused warm reset or leaked input");
                        return 1;
                    }
                }
            }

            reset_chord_fixture();
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_LCTRL, &delete_key, 1U);
            onee_input_service_poll();
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_LCTRL | HID_MOD_LALT, &delete_key, 1U);
            onee_input_service_poll();
            if (warm_reset_writes() != 1U ||
                onee_input_service_take_cold_reboot_request() == 0U ||
                writes_to(ONEE_INPUT_KEY_FIFO_REG) != 0U) {
                fail("adding Alt to held Ctrl+Delete did not escalate to cold reboot");
                return 1;
            }
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_LCTRL, &delete_key, 1U);
            onee_input_service_poll();
            if (warm_reset_writes() != 1U ||
                onee_input_service_take_cold_reboot_request() != 0U) {
                fail("cold escalation reverted to warm reset on Alt release");
                return 1;
            }

            /* A cold chord which arrives before the pending warm request
             * executes takes priority over that request. */
            reset_chord_fixture();
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_LCTRL, &delete_key, 1U);
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_LCTRL | HID_MOD_LALT, &delete_key, 1U);
            onee_input_service_poll();
            if (warm_reset_writes() != 0U ||
                onee_input_service_take_cold_reboot_request() == 0U) {
                fail("cold chord did not cancel a pending warm request");
                return 1;
            }

            /* Cold takes priority across keyboards as well as within one
             * keyboard report, since both requests affect the same machine. */
            reset_chord_fixture();
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_RCTRL, &delete_key, 1U);
            (void)onee_input_service_keyboard_report(
                1U, HID_MOD_LCTRL | HID_MOD_RALT, &delete_key, 1U);
            onee_input_service_poll();
            if (warm_reset_writes() != 0U ||
                onee_input_service_take_cold_reboot_request() == 0U) {
                fail("cold chord on a second keyboard did not cancel pending warm reset");
                return 1;
            }

            /* Normal editing keys retain their Apple values. Ctrl with
             * Backspace is not the forward-Delete reset shortcut. */
            reset_chord_fixture();
            (void)onee_input_service_keyboard_report(
                0U, 0U, &delete_key, 1U);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_KEY_FIFO_REG) != 0x7FU) {
                fail("plain forward Delete mapping changed");
                return 1;
            }
            release_keys(0U);
            (void)onee_input_service_keyboard_report(
                0U, 0U, &backspace_key, 1U);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_KEY_FIFO_REG) != 0x08U) {
                fail("plain Backspace mapping changed");
                return 1;
            }
            release_keys(0U);
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            (void)onee_input_service_keyboard_report(
                0U, HID_MOD_LCTRL, &backspace_key, 1U);
            onee_input_service_poll();
            if (warm_reset_writes() != 0U ||
                onee_input_service_take_cold_reboot_request() != 0U ||
                writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 0x08U) {
                fail("Ctrl+Backspace unexpectedly became a reset shortcut");
                return 1;
            }

            /* Menu capture and all standalone runtime gates suppress both
             * resets. Inactive physical-host vTW receives neither shortcut. */
            for (uint32_t gate = 0U; gate < 5U; ++gate) {
                reset_chord_fixture();
                if (gate == 0U) {
                    onee_input_service_set_blocked(1U);
                } else if (gate == 1U) {
                    service_state = ONEE_SERVICE_STATE_OFF;
                } else if (gate == 2U) {
                    registers[0x5BU] = 0U;
                } else if (gate == 3U) {
                    registers[0x5FU] = (0xFFUL << 24) | (1UL << 9);
                } else {
                    registers[0x5FU] = 0xE1UL << 24;
                }
                onee_input_service_poll();
                before = warm_reset_writes();
                (void)onee_input_service_keyboard_report(
                    0U, HID_MOD_LCTRL, &delete_key, 1U);
                onee_input_service_poll();
                (void)onee_input_service_keyboard_report(
                    0U, HID_MOD_LCTRL | HID_MOD_LALT, &delete_key, 1U);
                onee_input_service_poll();
                if (warm_reset_writes() != before ||
                    onee_input_service_take_cold_reboot_request() != 0U) {
                    fail("menu or inactive standalone bridge accepted a reset shortcut");
                    return 1;
                }
            }

            for (uint32_t gate = 0U; gate < 2U; ++gate) {
                reset_chord_fixture();
                (void)onee_input_service_keyboard_report(
                    0U, HID_MOD_LCTRL, &delete_key, 1U);
                if (gate == 0U) {
                    onee_input_service_set_blocked(1U);
                } else {
                    service_state = ONEE_SERVICE_STATE_OFF;
                }
                onee_input_service_poll();
                if (warm_reset_writes() != 0U ||
                    onee_input_service_take_cold_reboot_request() != 0U) {
                    fail("pending warm reset survived menu capture or session stop");
                    return 1;
                }
            }
            return 0;
        }

        static int expect_vtw_update(uint32_t paddles, uint32_t control,
                                     const char *context)
        {
            const uint32_t before = write_count;
            onee_input_service_poll();
            if (write_count != before + 2U ||
                writes[before].address != CARD_CTRL_VTW_JOYSTICK_PADDLES_REG ||
                writes[before].value != paddles ||
                writes[before + 1U].address != CARD_CTRL_VTW_JOYSTICK_CONTROL_REG ||
                writes[before + 1U].value != control) {
                fail(context);
                return 1;
            }
            return 0;
        }

        static int test_vtw_joystick(void)
        {
            const uint32_t enabled = (0x4AUL << 24) | (1UL << 8);
            onee_input_joystick_report_t joystick;
            onee_input_joystick_snapshot_t snapshot;
            onee_input_joystick_config_t config;
            uint8_t delete_key = HID_KBD_USAGE_DELFWD;
            uint32_t before;

            memset(registers, 0, sizeof(registers));
            memset(writes, 0, sizeof(writes));
            write_count = 0U;
            service_state = ONEE_SERVICE_STATE_OFF;
            onee_input_service_init();
            memset(&joystick, 0, sizeof(joystick));
            joystick.buttons_valid = 1U;
            joystick.buttons = 5U;
            joystick.axis_valid_mask = (1U << ONEE_INPUT_AXIS_X) |
                (1U << ONEE_INPUT_AXIS_Y) | (1U << ONEE_INPUT_AXIS_Z) |
                (1U << ONEE_INPUT_AXIS_RZ);
            joystick.axis[ONEE_INPUT_AXIS_X] = -40000;
            joystick.axis[ONEE_INPUT_AXIS_Y] = 40000;
            joystick.logical_min[ONEE_INPUT_AXIS_X] = -32768;
            joystick.logical_min[ONEE_INPUT_AXIS_Y] = -32768;
            joystick.logical_max[ONEE_INPUT_AXIS_X] = 32767;
            joystick.logical_max[ONEE_INPUT_AXIS_Y] = 32767;
            joystick.axis[ONEE_INPUT_AXIS_Z] = 512;
            joystick.logical_max[ONEE_INPUT_AXIS_Z] = 1023;
            joystick.axis[ONEE_INPUT_AXIS_RZ] = 25;
            joystick.logical_max[ONEE_INPUT_AXIS_RZ] = 100;
            onee_input_service_joystick_report(3U, &joystick);
            onee_input_service_poll();
            registers[0xACU] = 0xFF000100UL; /* Old/unknown hardware. */
            onee_input_service_poll();
            registers[0xACU] = 0x4A000000UL; /* New hardware, mode off. */
            onee_input_service_poll();
            onee_input_service_get_joystick_snapshot(&snapshot);
            if (write_count != 0U || snapshot.connected != 1U ||
                snapshot.owner_slot != 3U || snapshot.active != 0U ||
                snapshot.axis[ONEE_INPUT_AXIS_X] != 0U ||
                snapshot.axis[ONEE_INPUT_AXIS_Y] != 255U ||
                snapshot.paddles[2] != 128U || snapshot.paddles[3] != 64U) {
                fail("inactive/old vTW hardware must save reports without writes");
                return 1;
            }
            registers[0xACU] = enabled;
            if (expect_vtw_update(0x4080FF00UL, 0x0BU,
                                 "attach before enable did not publish atomically")) {
                return 1;
            }
            before = write_count;
            onee_input_service_poll();
            if (onee_input_service_keyboard_report(
                    0U, HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_LGUI,
                    &delete_key, 1U) != 0U) {
                fail("physical-host vTW consumed a ONE//e reset chord");
                return 1;
            }
            onee_input_service_poll();
            release_keys(0U);
            if (onee_input_service_keyboard_report(
                    0U, HID_MOD_LCTRL, &delete_key, 1U) != 0U) {
                fail("physical-host vTW consumed a ONE//e warm reset chord");
                return 1;
            }
            onee_input_service_poll();
            onee_input_service_disconnect(0U);
            onee_input_service_poll();
            if (write_count != before ||
                onee_input_service_take_cold_reboot_request() != 0U) {
                fail("keyboard or unchanged joystick reached physical-host vTW");
                return 1;
            }
            /* PL can see a complete mode exit/re-entry between two polls. */
            registers[0xACU] = enabled;
            if (expect_vtw_update(0x4080FF00UL, 0x0BU,
                                 "unobserved mode cycle lost a held joystick")) {
                return 1;
            }

            /* Split axis/button reports retain each other's saved fields. */
            joystick.buttons_valid = 0U;
            joystick.axis_valid_mask = 1U << ONEE_INPUT_AXIS_X;
            joystick.axis[ONEE_INPUT_AXIS_X] = 0;
            onee_input_service_joystick_report(3U, &joystick);
            if (expect_vtw_update(0x4080FF80UL, 0x0BU,
                                 "axis-only report lost buttons or other axes")) {
                return 1;
            }
            joystick.axis_valid_mask = 0U;
            joystick.buttons_valid = 1U;
            joystick.buttons = 2U;
            onee_input_service_joystick_report(3U, &joystick);
            if (expect_vtw_update(0x4080FF80UL, 0x05U,
                                 "button-only report lost saved axes")) {
                return 1;
            }
            memset(&joystick, 0, sizeof(joystick));
            joystick.axis_valid_mask = 1U << ONEE_INPUT_AXIS_X;
            joystick.axis[ONEE_INPUT_AXIS_X] = 255;
            joystick.logical_max[ONEE_INPUT_AXIS_X] = 255;
            onee_input_service_joystick_report(1U, &joystick);
            if (expect_vtw_update(0x808080FFUL, 0x01U,
                                 "lower-slot owner inherited stale buttons/axes")) {
                return 1;
            }
            joystick.axis_valid_mask = 0U;
            joystick.buttons_valid = 1U;
            joystick.buttons = 7U;
            onee_input_service_joystick_report(3U, &joystick);
            if (expect_vtw_update(0x808080FFUL, 0x01U,
                                 "non-owner buttons replaced lowest-slot owner")) {
                return 1;
            }
            onee_input_service_disconnect(1U);
            if (expect_vtw_update(0x4080FF80UL, 0x0FU,
                                 "owner disconnect did not restore remaining slot")) {
                return 1;
            }

            /* Menu capture centers the virtual port without physical fallback. */
            onee_input_service_set_blocked(1U);
            if (expect_vtw_update(0x80808080UL, 1U,
                                 "menu block lost presence or retained guest input")) {
                return 1;
            }
            joystick.axis_valid_mask = 1U << ONEE_INPUT_AXIS_X;
            joystick.axis[ONEE_INPUT_AXIS_X] = 255;
            joystick.logical_max[ONEE_INPUT_AXIS_X] = 255;
            joystick.buttons = 1U;
            onee_input_service_joystick_report(3U, &joystick);
            if (expect_vtw_update(0x80808080UL, 1U,
                                 "blocked joystick report reached guest")) {
                return 1;
            }
            onee_input_service_release_keyboard();
            onee_input_service_get_joystick_snapshot(&snapshot);
            if (snapshot.connected != 1U || snapshot.owner_slot != 3U ||
                snapshot.active != 1U || snapshot.axis[0] != 255U ||
                snapshot.paddles[0] != 255U || snapshot.buttons != 1U) {
                fail("menu/routing transition lost live joystick preview");
                return 1;
            }
            registers[0xACU] = enabled;
            if (expect_vtw_update(0x80808080UL, 1U,
                                 "unobserved blocked mode cycle lost neutral presence")) {
                return 1;
            }
            registers[0xACU] = enabled & ~(1UL << 8);
            before = write_count;
            onee_input_service_poll();
            if (write_count != before) {
                fail("blocked mode exit wrote disabled joystick hardware");
                return 1;
            }
            registers[0xACU] = enabled;
            if (expect_vtw_update(0x80808080UL, 1U,
                                 "blocked mode re-entry did not restore neutral presence")) {
                return 1;
            }
            onee_input_service_set_blocked(0U);
            if (expect_vtw_update(0x4080FFFFUL, 0x03U,
                                 "menu exit required a fresh joystick report")) {
                return 1;
            }
            registers[0xACU] = enabled & ~(1UL << 8);
            before = write_count;
            onee_input_service_poll();
            joystick.axis[ONEE_INPUT_AXIS_X] = 64;
            onee_input_service_joystick_report(3U, &joystick);
            onee_input_service_poll();
            if (write_count != before) {
                fail("mode exit wrote to disabled joystick hardware");
                return 1;
            }
            registers[0xACU] = enabled;
            if (expect_vtw_update(0x4080FF40UL, 0x03U,
                                 "mode re-entry did not restore latest report")) {
                return 1;
            }
            registers[0xACU] = 0U;
            onee_input_service_poll();
            registers[0xACU] = enabled;
            if (expect_vtw_update(0x4080FF40UL, 0x03U,
                                 "restored signature did not republish clean state")) {
                return 1;
            }
            onee_input_service_disconnect(3U);
            if (expect_vtw_update(0x80808080UL, 0U,
                                 "last disconnect did not restore physical fallback")) {
                return 1;
            }
            onee_input_service_get_joystick_snapshot(&snapshot);
            if (snapshot.connected != 0U || snapshot.buttons != 0U ||
                snapshot.owner_slot != ONEE_INPUT_DEVICE_SLOT_COUNT) {
                fail("disconnect left stale preview presence/buttons");
                return 1;
            }
            memset(&joystick, 0, sizeof(joystick));
            joystick.axis_valid_mask = 3U;
            joystick.logical_max[0] = joystick.logical_max[1] = 255;
            joystick.axis[0] = joystick.axis[1] = 128;
            onee_input_service_joystick_report(2U, &joystick);
            if (expect_vtw_update(0x80808080UL, 1U,
                                 "idle centered joystick lost presence")) {
                return 1;
            }

            /* Mapping changes use saved reports without waiting for motion. */
            joystick.axis_valid_mask = 0x3FU;
            joystick.buttons_valid = 1U;
            joystick.buttons = 2U;
            for (uint8_t axis = 0U; axis < ONEE_INPUT_AXIS_COUNT; ++axis) {
                joystick.logical_max[axis] = 255;
            }
            joystick.axis[0] = 192;
            joystick.axis[1] = 64;
            joystick.axis[2] = 255;
            joystick.axis[3] = 0;
            joystick.axis[4] = 160;
            joystick.axis[5] = 96;
            onee_input_service_joystick_report(2U, &joystick);
            if (expect_vtw_update(0xA00040C0UL, 5U,
                                 "Auto mapping did not prefer Rx/Ry over Z/Rz")) {
                return 1;
            }
            onee_input_service_default_joystick_config(&config);
            config.paddle[0].source = ONEE_INPUT_JOYSTICK_SOURCE_Y;
            config.paddle[0].invert = 1U;
            config.paddle[1].source = ONEE_INPUT_JOYSTICK_SOURCE_X;
            config.paddle[1].sensitivity_percent = 50U;
            config.paddle[2].source = ONEE_INPUT_JOYSTICK_SOURCE_RZ;
            config.paddle[2].deadzone_percent = 25U;
            config.paddle[3].source = ONEE_INPUT_JOYSTICK_SOURCE_OFF;
            config.paddle[3].invert = 1U;
            onee_input_service_set_joystick_config(&config);
            if (expect_vtw_update(0x8080A0BFUL, 5U,
                                 "mapping/inversion/sensitivity/deadzone failed")) {
                return 1;
            }
            before = write_count;
            onee_input_service_get_joystick_snapshot(&snapshot);
            if (snapshot.axis[0] != 192U || snapshot.axis[1] != 64U ||
                snapshot.paddles[0] != 191U || snapshot.paddles[1] != 160U ||
                snapshot.paddles[2] != 128U || snapshot.paddles[3] != 128U ||
                write_count != before) {
                fail("preview altered raw axes or performed MMIO writes");
                return 1;
            }

            /* Both virtual CPU consumers use the configured paddle values. */
            registers[0xACU] = enabled & ~(1UL << 8);
            registers[0x5BU] = CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT;
            registers[0x5FU] = (0xE1UL << 24) | (1UL << 9);
            service_state = ONEE_SERVICE_STATE_RUNNING;
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_PADDLES_REG) != 0x8080A0BFUL ||
                last_write(ONEE_INPUT_LIVE_REG) != 0x10U) {
                fail("ONE//e did not share configured joystick mapping");
                return 1;
            }
            onee_input_service_set_blocked(1U);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_PADDLES_REG) != 0x80808080UL ||
                last_write(ONEE_INPUT_LIVE_REG) != 0U) {
                fail("menu block leaked joystick state into ONE//e");
                return 1;
            }
            onee_input_service_set_blocked(0U);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_PADDLES_REG) != 0x8080A0BFUL ||
                last_write(ONEE_INPUT_LIVE_REG) != 0x10U) {
                fail("ONE//e menu exit required a fresh joystick report");
                return 1;
            }
            service_state = ONEE_SERVICE_STATE_OFF;
            registers[0x5BU] = 0U;
            onee_input_service_poll();

            /* Every 8-bit value remains exact with defaults and inversion. */
            onee_input_service_default_joystick_config(&config);
            joystick.axis_valid_mask = 1U;
            for (uint16_t value = 0U; value <= 255U; ++value) {
                joystick.axis[0] = value;
                config.paddle[0].invert = 0U;
                onee_input_service_set_joystick_config(&config);
                onee_input_service_joystick_report(2U, &joystick);
                onee_input_service_get_joystick_snapshot(&snapshot);
                if (snapshot.paddles[0] != value) {
                    fail("default transform changed an 8-bit normalized axis");
                    return 1;
                }
                config.paddle[0].invert = 1U;
                onee_input_service_set_joystick_config(&config);
                onee_input_service_get_joystick_snapshot(&snapshot);
                if (snapshot.paddles[0] != 255U - value) {
                    fail("inversion did not preserve the full 8-bit range");
                    return 1;
                }
            }
            config.paddle[0].source = 255U;
            config.paddle[0].invert = 99U;
            config.paddle[0].sensitivity_percent = 0U;
            config.paddle[0].deadzone_percent = 255U;
            config.paddle[1].sensitivity_percent = 65535U;
            onee_input_service_set_joystick_config(&config);
            onee_input_service_get_joystick_config(&config);
            if (config.paddle[0].source != ONEE_INPUT_JOYSTICK_SOURCE_AUTO ||
                config.paddle[0].invert != 1U ||
                config.paddle[0].sensitivity_percent != 25U ||
                config.paddle[0].deadzone_percent != 50U ||
                config.paddle[1].sensitivity_percent != 200U) {
                fail("joystick configuration bounds were not enforced");
                return 1;
            }
            onee_input_service_set_joystick_config(NULL);
            onee_input_service_get_joystick_config(&config);
            if (config.paddle[0].source != ONEE_INPUT_JOYSTICK_SOURCE_AUTO ||
                config.paddle[0].invert != 0U ||
                config.paddle[0].sensitivity_percent != 100U ||
                config.paddle[0].deadzone_percent != 0U) {
                fail("restoring joystick defaults failed");
                return 1;
            }
            {
                static const struct {
                    uint8_t input, deadzone, sensitivity, expected;
                } boundaries[] = {
                    {   0, 50, 100,   0 }, {  63, 50, 100, 126 },
                    {  64, 50, 100, 128 }, { 128, 50, 100, 128 },
                    { 192, 50, 100, 128 }, { 193, 50, 100, 130 },
                    { 255, 50, 100, 255 }, {  64,  0, 200,   0 },
                    { 127,  0, 200, 126 }, { 129,  0, 200, 130 },
                    { 192,  0, 200, 255 }, {   0,  0,  25,  96 },
                    { 255,  0,  25, 160 }, {  96, 25, 100, 128 },
                    { 192, 25, 100, 171 }
                };
                for (uint32_t i = 0U;
                     i < sizeof(boundaries) / sizeof(boundaries[0]); ++i) {
                    config.paddle[0].deadzone_percent = boundaries[i].deadzone;
                    config.paddle[0].sensitivity_percent = boundaries[i].sensitivity;
                    onee_input_service_set_joystick_config(&config);
                    joystick.axis[0] = boundaries[i].input;
                    onee_input_service_joystick_report(2U, &joystick);
                    onee_input_service_get_joystick_snapshot(&snapshot);
                    if (snapshot.paddles[0] != boundaries[i].expected) {
                        fail("sensitivity/deadzone boundary changed center or travel");
                        return 1;
                    }
                }
            }
            memset(&joystick, 0, sizeof(joystick));
            joystick.axis_valid_mask = 1U << ONEE_INPUT_AXIS_Y;
            joystick.logical_max[ONEE_INPUT_AXIS_Y] = 255;
            onee_input_service_joystick_report(0U, &joystick);
            config.paddle[0].source = ONEE_INPUT_JOYSTICK_SOURCE_RX;
            config.paddle[0].invert = 1U;
            onee_input_service_set_joystick_config(&config);
            onee_input_service_get_joystick_snapshot(&snapshot);
            if (snapshot.paddles[0] != 128U) {
                fail("a missing selected axis did not stay centered");
                return 1;
            }
            registers[0xACU] = enabled;
            onee_input_service_release_all();
            if (expect_vtw_update(0x80808080UL, 0U,
                                 "USB teardown did not clear saved presence")) {
                return 1;
            }
            onee_input_service_get_joystick_snapshot(&snapshot);
            if (snapshot.connected != 0U || snapshot.axis_valid_mask != 0U) {
                fail("USB teardown retained raw joystick preview");
                return 1;
            }
            onee_input_service_set_blocked(1U);
            if (expect_vtw_update(0x80808080UL, 0U,
                                 "blocked empty port claimed joystick presence")) {
                return 1;
            }
            onee_input_service_joystick_report(0U, &joystick);
            if (expect_vtw_update(0x80808080UL, 1U,
                                 "blocked attach did not claim a neutral virtual port")) {
                return 1;
            }
            onee_input_service_disconnect(0U);
            if (expect_vtw_update(0x80808080UL, 0U,
                                 "blocked disconnect did not restore physical fallback")) {
                return 1;
            }
            return 0;
        }

        static int test_vtw_keyboard(void)
        {
            const uint32_t port = CARD_CTRL_VTW_KEYBOARD_REG;
            const uint8_t keys[] = {0x60, 0x5A, 0x5C, 0x5E, 0x63};
            const uint8_t arrows[] = {11, 10, 8, 21, 127};
            const uint8_t digits[] = {'8','2','4','6','.'};
            const uint8_t ops[] = {0x54, 0x55, 0x56, 0x57};
            const uint8_t num = 0x53, a = 4;
            uint8_t leds = 0xFF;
            memset(registers, 0, sizeof(registers));
            write_count = 0;
            onee_input_service_init();
            if (onee_input_service_keyboard_leds(&leds)) return 1;
            registers[0xD0] = 0x4B000100UL;
            onee_input_service_poll();
            if (!onee_input_service_keyboard_leds(&leds) || leds) {
                fail("physical //e defaults to both LEDs off"); return 1;
            }
            registers[0xD0] = 0;
            onee_input_service_poll();
            registers[0xD0] = 0x4B000300UL;
            onee_input_service_poll();
            if (last_write(port) != CARD_CTRL_VTW_KEYBOARD_FLUSH) return 1;
            for (unsigned n = 0; n < 2; ++n) {
                if (!onee_input_service_keyboard_leds(&leds) || leds != (2U | n)) {
                    fail("II+ Caps and Num LEDs disagree with the keypad"); return 1;
                }
                for (unsigned i = 0; i < sizeof(keys); ++i) {
                    onee_input_service_keyboard_report(0, 0, &keys[i], 1);
                    onee_input_service_poll();
                    if (last_write(port) != (0x480U | (n ? digits[i] : arrows[i]))) {
                        fail("Num Lock keypad translation"); return 1;
                    }
                    release_keys(0);
                    onee_input_service_poll();
                }
                onee_input_service_keyboard_report(0, 0, &num, 1);
                onee_input_service_keyboard_report(0, 0, &num, 1);
                release_keys(0);
            }
            onee_input_service_keyboard_report(0, 0x44, NULL, 0);
            onee_input_service_poll();
            if (last_write(port) != 0x300U) { fail("left/right Alt"); return 1; }
            onee_input_service_set_vtw_keys(ops);
            onee_input_service_poll();
            onee_input_service_keyboard_report(0, 0, ops, 3);
            onee_input_service_poll();
            if (last_write(port) != 0xB00U) { fail("bound OA/CA/Shift"); return 1; }
            onee_input_service_keyboard_report(1, 0, &a, 1);
            onee_input_service_poll();
            if (last_write(port) != (0xF80U | 'a')) { fail("cross-keyboard Shift"); return 1; }
            release_keys(1);
            onee_input_service_keyboard_report(0, 0, ops+3, 1);
            release_keys(0);
            onee_input_service_poll();
            if (!onee_input_service_keyboard_leds(&leds) || leds) {
                fail("remapped keypad Caps Lock must update the LEDs"); return 1;
            }
            if (last_write(port) != 0x800U) { fail("bound Caps Lock"); return 1; }
            onee_input_service_set_blocked(1);
            onee_input_service_keyboard_report(0, 0, ops, 3);
            onee_input_service_poll();
            if (last_write(port) != 0x8000U) { fail("menu leaked keypad"); return 1; }
            onee_input_service_set_blocked(0);
            onee_input_service_poll();
            if (last_write(port) != 0x8800U) return 1;
            registers[0xD0] = 0;
            onee_input_service_poll();
            if (onee_input_service_keyboard_leds(&leds)) return 1;
            reset_chord_fixture();
            if (!onee_input_service_keyboard_leds(&leds) || leds != 1U) {
                fail("ONE//e starts with Num Lock only"); return 1;
            }
            const uint8_t caps = 0x39;
            onee_input_service_keyboard_report(0, 0, &caps, 1);
            onee_input_service_keyboard_report(1, 0, &num, 1);
            onee_input_service_disconnect(0);
            onee_input_service_set_blocked(1);
            if (!onee_input_service_keyboard_leds(&leds) || leds != 2U) {
                fail("lock state must survive disconnect and menu capture"); return 1;
            }
            if (!onee_input_service_request_reset(0) || !warm_reset_writes() ||
                !onee_input_service_request_reset(1) ||
                !onee_input_service_take_cold_reboot_request()) {
                fail("ONE//e menu reset while paused"); return 1;
            }
            return 0;
        }

        int main(void)
        {
            uint8_t boot_keys[6] = { HID_KBD_USAGE_A, 0U, 0U, 0U, 0U, 0U };
            uint8_t pause_key[1] = { HID_KBD_USAGE_PAUSE };
            uint8_t delete_key[1] = { HID_KBD_USAGE_DELFWD };
            uint8_t repeat_keys[2] = {
                HID_KBD_USAGE_A, HID_KBD_USAGE_A + 1U
            };
            uint8_t other_key[1] = { HID_KBD_USAGE_A + 2U };
            uint32_t before;
            uint32_t before_control;
            onee_input_joystick_report_t joystick;

            memset(registers, 0, sizeof(registers));
            memset(writes, 0, sizeof(writes));
            service_state = ONEE_SERVICE_STATE_OFF;
            onee_input_service_init();

            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       boot_keys, 6U);
            onee_input_service_poll();
            if (write_count != 0U) {
                fail("input bridge write while ONE//e was off");
                return 1;
            }

            service_state = ONEE_SERVICE_STATE_RUNNING;
            registers[0x5BU] = CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT;
            registers[0x5FU] = (0xE1UL << 24) | (1UL << 9);
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_CONTROL_REG) != 1U ||
                last_write(ONEE_INPUT_PADDLES_REG) != 0x80808080UL ||
                writes_to(ONEE_INPUT_KEY_FIFO_REG) != 0U) {
                fail("session activation did not flush, release, and center");
                return 1;
            }

            release_keys(2U);
            (void)onee_input_service_keyboard_report(
                2U, HID_MOD_LSHIFT, boot_keys, 6U);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_KEY_FIFO_REG) != 'A') {
                fail("Shift+A did not emit upper-case Apple ASCII");
                return 1;
            }
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            (void)onee_input_service_keyboard_report(
                2U, HID_MOD_LSHIFT, boot_keys, 6U);
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("held HID key emitted more than one Apple event");
                return 1;
            }

            /* A held key must not build a backlog of repeats while the
             * Apple program has not yet read the key that waits in the PL
             * FIFO. A real //e has one latch and no queue. */
            registers[0x5CU] = (1UL << 8) | (1UL << 7) | 'A';
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            for (uint32_t n = 0U; n < 40U; ++n) {
                test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS;
                onee_input_service_poll();
            }
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("repeats queued while an earlier key still waited");
                return 1;
            }
            registers[0x5CU] = 0U;
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS;
            onee_input_service_poll();
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 'A') {
                fail("repeat did not resume with one key after the FIFO drained");
                return 1;
            }
            registers[0x5CU] = 0U;

            /* A new key replaces keys that still wait unread, as the single
             * //e latch does: the PL FIFO is flushed, then the new key goes
             * in. With nothing waiting there is no flush. */
            {
                uint32_t control_before;

                release_keys(2U);
                registers[0x5CU] = (1UL << 8) | (1UL << 7) | 'A';
                control_before = writes_to(ONEE_INPUT_CONTROL_REG);
                boot_keys[0] = HID_KBD_USAGE_ESCAPE;
                (void)onee_input_service_keyboard_report(
                    2U, 0U, boot_keys, 6U);
                onee_input_service_poll();
                if (writes_to(ONEE_INPUT_CONTROL_REG) != control_before + 1U ||
                    last_write(ONEE_INPUT_CONTROL_REG) !=
                        ONEE_INPUT_CONTROL_FIFO_FLUSH_BIT ||
                    last_write(ONEE_INPUT_KEY_FIFO_REG) != 0x1BU) {
                    fail("new key did not replace the unread queued key");
                    return 1;
                }
                release_keys(2U);
                registers[0x5CU] = 0U;
                control_before = writes_to(ONEE_INPUT_CONTROL_REG);
                boot_keys[0] = HID_KBD_USAGE_A;
                (void)onee_input_service_keyboard_report(
                    2U, 0U, boot_keys, 6U);
                onee_input_service_poll();
                if (writes_to(ONEE_INPUT_CONTROL_REG) != control_before ||
                    last_write(ONEE_INPUT_KEY_FIFO_REG) != 'a') {
                    fail("key with nothing waiting flushed the FIFO");
                    return 1;
                }
            }

            /* A short tap emits one edge even if the service polls many times
             * before the USB release report arrives. */
            release_keys(2U);
            boot_keys[0] = HID_KBD_USAGE_DOWN;
            (void)onee_input_service_keyboard_report(
                2U, 0U, boot_keys, 6U);
            onee_input_service_poll();
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            for (uint32_t i = 0U; i < 10000U; ++i) {
                onee_input_service_poll();
            }
            test_time_ms += 20U;
            release_keys(2U);
            onee_input_service_poll();
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS +
                            ONEE_INPUT_REPEAT_RATE_MS;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 0x0AU) {
                fail("brief Down tap generated extra Apple key events");
                return 1;
            }

            /* Start a fresh repeat interval. The initial edge remains single,
             * then the held key fires at the exact wall-time delay. */
            release_keys(2U);
            boot_keys[0] = HID_KBD_USAGE_A;
            (void)onee_input_service_keyboard_report(
                2U, HID_MOD_LSHIFT, boot_keys, 6U);
            onee_input_service_poll();
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS - 1U;
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("held key repeated before the initial wall-time delay");
                return 1;
            }
            onee_input_service_poll();
            test_time_ms += 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 'A') {
                fail("held key did not repeat at the initial wall-time delay");
                return 1;
            }

            /* Repeats intentionally use current modifiers, not the mapping
             * captured on the original edge. */
            (void)onee_input_service_keyboard_report(
                2U, 0U, boot_keys, 6U);
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += ONEE_INPUT_REPEAT_RATE_MS - 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("held key repeated before the steady wall-time rate");
                return 1;
            }
            test_time_ms += 1U;
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_KEY_FIFO_REG) != 'a') {
                fail("repeat did not apply the current Shift state");
                return 1;
            }

            /* A long frontend stall emits one late repeat, not one event for
             * every missed 100 ms interval. Repeated polls at the same wall
             * time must remain quiet. */
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += 1000U;
            onee_input_service_poll();
            for (uint32_t i = 0U; i < 10000U; ++i) {
                onee_input_service_poll();
            }
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U) {
                fail("late repeat tried to catch up from a frontend stall");
                return 1;
            }

            /* The 32-bit millisecond clock wraps after about 49 days. Keep
             * the same exact 500 ms delay across that wrap. */
            release_keys(2U);
            test_time_ms = UINT32_MAX - 200U;
            (void)onee_input_service_keyboard_report(
                2U, 0U, boot_keys, 6U);
            onee_input_service_poll();
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS - 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("held key repeated early across millisecond wrap");
                return 1;
            }
            test_time_ms += 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U) {
                fail("held key did not repeat on time across millisecond wrap");
                return 1;
            }

            /* A newer repeatable key wins. Releasing it reselects the most
             * recent repeatable key which remains held. */
            (void)onee_input_service_keyboard_report(
                2U, 0U, repeat_keys, 2U);
            onee_input_service_poll();
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS - 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("newest key repeated before its initial delay");
                return 1;
            }
            test_time_ms += 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 'b') {
                fail("newest held repeatable key did not win");
                return 1;
            }
            (void)onee_input_service_keyboard_report(
                2U, 0U, boot_keys, 1U);
            onee_input_service_poll();
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS - 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("reselected key repeated before a fresh delay");
                return 1;
            }
            test_time_ms += 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 'a') {
                fail("release did not reselect the newest remaining key");
                return 1;
            }

            (void)onee_input_service_keyboard_report(
                1U, 0U, other_key, 1U);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_KEY_FIFO_REG) != 'c') {
                fail("newer key on another HID slot did not take ownership");
                return 1;
            }
            onee_input_service_disconnect(1U);
            onee_input_service_poll();
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS - 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("disconnect reselect repeated before a fresh delay");
                return 1;
            }
            test_time_ms += 1U;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before + 1U ||
                last_write(ONEE_INPUT_KEY_FIFO_REG) != 'a') {
                fail("disconnect did not reselect the newest remaining key");
                return 1;
            }

            /* Caps Lock, Pause, an unmapped F1, and a modifier-only report
             * must leave no repeat source once all mapped keys are up. */
            release_keys(2U);
            boot_keys[0] = HID_KBD_USAGE_CAPSLOCK;
            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       boot_keys, 6U);
            onee_input_service_poll();
            boot_keys[0] = HID_KBD_USAGE_F1;
            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       boot_keys, 6U);
            onee_input_service_poll();
            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       pause_key, 1U);
            onee_input_service_poll();
            (void)onee_input_service_keyboard_report(2U, HID_MOD_LSHIFT,
                                                       NULL, 0U);
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS +
                            ONEE_INPUT_REPEAT_RATE_MS;
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("non-repeatable HID input generated a repeat");
                return 1;
            }

            /* Restore Caps Lock for the remaining lower-case checks. */
            boot_keys[0] = HID_KBD_USAGE_CAPSLOCK;
            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       boot_keys, 6U);
            onee_input_service_poll();

            release_keys(2U);
            boot_keys[0] = HID_KBD_USAGE_A + 1U;
            registers[0x5CU] = 1UL << 12;
            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       boot_keys, 6U);
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("software queue ignored PL FIFO full backpressure");
                return 1;
            }
            registers[0x5CU] = 0U;
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_KEY_FIFO_REG) != 'b') {
                fail("queued key did not drain after PL FIFO became ready");
                return 1;
            }

            release_keys(2U);
            before = writes_to(ONEE_INPUT_KEY_FIFO_REG);
            before_control = writes_to(ONEE_INPUT_CONTROL_REG);
            if (onee_input_service_keyboard_report(
                    2U, HID_MOD_LCTRL | HID_MOD_RALT,
                    delete_key, 1U) == 0U) {
                fail("Ctrl+Alt+Delete was not consumed as a cold reboot chord");
                return 1;
            }
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_CONTROL_REG) != before_control ||
                writes_to(ONEE_INPUT_KEY_FIFO_REG) != before ||
                (last_write(ONEE_INPUT_LIVE_REG) & 7U) != 0U) {
                fail("cold reboot chord bypassed the ordered main-loop path");
                return 1;
            }
            if (onee_input_service_take_cold_reboot_request() == 0U ||
                onee_input_service_take_cold_reboot_request() != 0U) {
                fail("cold reboot edge was not consumed exactly once");
                return 1;
            }
            onee_input_service_prepare_cold_reboot();
            if (writes_to(ONEE_INPUT_CONTROL_REG) != before_control + 1U ||
                last_write(ONEE_INPUT_CONTROL_REG) !=
                    (ONEE_INPUT_CONTROL_FIFO_FLUSH_BIT |
                     ONEE_INPUT_CONTROL_RELEASE_LIVE_BIT) ||
                writes_to(ONEE_INPUT_KEY_FIFO_REG) != before) {
                fail("cold reboot did not flush queued PL and live input");
                return 1;
            }

            /* Every chord member stays hidden through any release order. */
            (void)onee_input_service_keyboard_report(
                2U, HID_MOD_RALT, delete_key, 1U);
            onee_input_service_poll();
            (void)onee_input_service_keyboard_report(
                2U, 0U, delete_key, 1U);
            onee_input_service_poll();
            if (writes_to(ONEE_INPUT_KEY_FIFO_REG) != before ||
                (last_write(ONEE_INPUT_LIVE_REG) & 7U) != 0U) {
                fail("a released Ctrl+Alt+Delete member leaked to Apple input");
                return 1;
            }

            release_keys(2U);
            (void)onee_input_service_keyboard_report(
                2U, HID_MOD_LALT | HID_MOD_RALT, NULL, 0U);
            onee_input_service_poll();
            if ((last_write(ONEE_INPUT_LIVE_REG) & 7U) != 6U) {
                fail("Open and Closed Apple live bits are wrong");
                return 1;
            }
            (void)onee_input_service_keyboard_report(
                2U, HID_MOD_LGUI | HID_MOD_RGUI, NULL, 0U);
            onee_input_service_poll();
            if ((last_write(ONEE_INPUT_LIVE_REG) & 7U) != 0U) {
                fail("GUI modifiers leaked into the fixed Apple keys");
                return 1;
            }

            memset(&joystick, 0, sizeof(joystick));
            joystick.buttons_valid = 1U;
            joystick.buttons = 5U;
            joystick.axis_valid_mask =
                (1U << ONEE_INPUT_AXIS_X) |
                (1U << ONEE_INPUT_AXIS_Y) |
                (1U << ONEE_INPUT_AXIS_Z) |
                (1U << ONEE_INPUT_AXIS_RZ);
            joystick.axis[ONEE_INPUT_AXIS_X] = -32768;
            joystick.logical_min[ONEE_INPUT_AXIS_X] = -32768;
            joystick.logical_max[ONEE_INPUT_AXIS_X] = 32767;
            joystick.axis[ONEE_INPUT_AXIS_Y] = 32767;
            joystick.logical_min[ONEE_INPUT_AXIS_Y] = -32768;
            joystick.logical_max[ONEE_INPUT_AXIS_Y] = 32767;
            joystick.axis[ONEE_INPUT_AXIS_Z] = 512;
            joystick.logical_min[ONEE_INPUT_AXIS_Z] = 0;
            joystick.logical_max[ONEE_INPUT_AXIS_Z] = 1023;
            joystick.axis[ONEE_INPUT_AXIS_RZ] = 25;
            joystick.logical_min[ONEE_INPUT_AXIS_RZ] = 0;
            joystick.logical_max[ONEE_INPUT_AXIS_RZ] = 100;
            onee_input_service_joystick_report(3U, &joystick);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_PADDLES_REG) != 0x4080FF00UL ||
                (last_write(ONEE_INPUT_LIVE_REG) & 0x38U) != 0x28U) {
                fail("axis normalization or PB0-PB2 mapping is wrong");
                return 1;
            }

            joystick.buttons = 2U;
            joystick.axis_valid_mask = (1U << ONEE_INPUT_AXIS_X) |
                                       (1U << ONEE_INPUT_AXIS_Y);
            joystick.axis[ONEE_INPUT_AXIS_X] = 32767;
            joystick.axis[ONEE_INPUT_AXIS_Y] = -32768;
            onee_input_service_joystick_report(1U, &joystick);
            onee_input_service_poll();
            if ((last_write(ONEE_INPUT_PADDLES_REG) & 0xFFFFU) != 0x00FFU ||
                (last_write(ONEE_INPUT_LIVE_REG) & 0x38U) != 0x10U) {
                fail("lowest HID slot did not take deterministic ownership");
                return 1;
            }

            onee_input_service_disconnect(1U);
            onee_input_service_disconnect(3U);
            onee_input_service_poll();
            if (last_write(ONEE_INPUT_PADDLES_REG) != 0x80808080UL ||
                (last_write(ONEE_INPUT_LIVE_REG) & 0x38U) != 0U) {
                fail("joystick disconnect did not recenter and release buttons");
                return 1;
            }

            release_keys(2U);
            boot_keys[0] = HID_KBD_USAGE_A + 3U;
            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       boot_keys, 6U);
            onee_input_service_poll();
            before = write_count;
            registers[0x5BU] = 0U;
            onee_input_service_poll();
            release_keys(2U);
            boot_keys[0] = HID_KBD_USAGE_A + 2U;
            (void)onee_input_service_keyboard_report(2U, 0U,
                                                       boot_keys, 6U);
            test_time_ms += ONEE_INPUT_REPEAT_DELAY_MS +
                            ONEE_INPUT_REPEAT_RATE_MS;
            onee_input_service_poll();
            if (write_count != before) {
                fail("writes continued after EFFECTIVE dropped");
                return 1;
            }

            if (test_reset_chords() != 0 || test_vtw_joystick() != 0 ||
                test_nkro_capacity() != 0 || test_vtw_keyboard() != 0) {
                return 1;
            }
            puts("ONEE AND VTW INPUT SERVICE NATIVE PASS");
            return 0;
        }
    '''), encoding="utf-8")

    compile_cmd = [
        str(compiler), "-std=c11", "-Wall", "-Wextra", "-Werror",
        str(harness), str(FRONTEND / "usb_controller_identity.c"), "-o", str(executable),
        f"-I{FRONTEND}",
        f"-I{ROOT / 'ps_sources' / 'lib'}",
        f"-I{ROOT / 'third_party' / 'CherryUSB' / 'common'}",
        f"-I{ROOT / 'third_party' / 'CherryUSB' / 'class' / 'hid'}",
    ]
    if "mingw" in compiler.as_posix().lower():
        compile_cmd.insert(5, "-static")
    compiled = subprocess.run(
        compile_cmd, cwd=ROOT, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if compiled.returncode != 0:
        print(compiled.stdout)
        print("FAIL native_behavior_test: host compilation failed")
        return False
    ran = subprocess.run(
        [str(executable)], cwd=ROOT, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if ran.returncode != 0 or "ONEE AND VTW INPUT SERVICE NATIVE PASS" not in ran.stdout:
        print(ran.stdout)
        print("FAIL native_behavior_test: harness failed")
        return False
    print("PASS native_behavior_test")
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
    native_ok = run_native_behavior_test()
    if failures or not native_ok:
        print(f"{len(TESTS) - len(failures)} of {len(TESTS)} tests passed; "
              f"{len(failures)} failed")
        return 1
    print(f"{len(TESTS)} source checks and native behavior test passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
