"""Exercise the TransWarp CPU row and the physical/standalone control words."""
from pathlib import Path
import re
import subprocess

from test_onee_input_service import find_native_c_compiler
from test_usb_gamepad_input import extract_function

ROOT = Path(__file__).resolve().parents[1]
FRONT = ROOT / "ps_sources/frontend"
OUT = ROOT / "build/transwarp_cpu_selector"


def main():
    compiler = find_native_c_compiler()
    if compiler is None:
        raise RuntimeError("A native C compiler is required")
    OUT.mkdir(parents=True, exist_ok=True)
    functions = []
    for file, names in [
        ("config_menu_device_tabs.c", ["config_menu_draw_transwarp"]),
        ("boot_menu_service.c", ["boot_menu_service_set_gs_vtw",
                                 "boot_menu_service_set_gs_options",
                                 "boot_menu_service_gs_vtw_available",
                                 "boot_menu_service_gs_ram_available",
                                 "boot_menu_service_gs_speed_key", "boot_menu_service_apple_reset"]),
        ("config_menu.c", ["config_menu_physical_iigs", "config_menu_glow_locked", "config_menu_tab_labels",
                           "config_menu_boot_usb_binding_position", "config_menu_boot_usb_binding_item_at",
                           "config_menu_boot_usb_binding_move_vertical", "config_menu_gs_item_count", "config_menu_tab_item_count", "config_menu_next_item",
                           "config_menu_prev_item",
                           "config_menu_ad8088_active", "config_menu_set_vtw_enabled",
                           "config_menu_vtw_cycle_cpu", "config_menu_adjust_gs_options"]),
        ("vtw_service.c", ["vtw_service_set_cpu", "vtw_ctrl_value", "vtw_onee_ctrl_value"]),
    ]:
        source = (FRONT / file).read_text(encoding="utf-8")
        for name in names:
            functions.append(extract_function(source, name)[1])
    source = (FRONT / "config_menu.c").read_text(encoding="utf-8")
    service = (FRONT / "boot_menu_service.c").read_text(encoding="utf-8")
    for constant in ("BOOT_MENU_MMIO_BASE", "BOOT_MENU_REG_GS_VTW", "BOOT_MENU_GS_FAST_RAM",
                     "BOOT_MENU_GS_PRIVATE_VIDEO", "BOOT_MENU_GS_VTW_SIGNATURE", "BOOT_MENU_GS_ENABLED",
                     "BOOT_MENU_GS_BUSY", "BOOT_MENU_GS_AVAILABLE", "BOOT_MENU_GS_OPTIONS"):
        functions.insert(0, re.search(r"^#define " + constant + r"\s+.+$", service, re.M).group())
    functions.insert(0, source[source.index("#define CONFIG_MENU_BOOT_USB_BIND_COLUMN_COUNT"):
                               source.index(";", source.index("static const uint8_t k_boot_usb_binding_column_count"))+1])
    direction = extract_function(source, "config_menu_adjust_focused_value")[1]
    assert "CONFIG_TRANSWARP_ITEM_GS_SPEED" in direction
    assert "config_menu_adjust_gs_options(menu, delta);" in direction
    for name in ("k_tab_labels", "k_compact_tab_labels"):
        functions.insert(0, re.search(r"static const char \* const " + name +
                                      r"\[CONFIG_TAB_COUNT\] = \{.*?\n};", source, re.S).group())
    for handler in ("config_menu_adjust_focused_value", "config_menu_activate_item"):
        body = extract_function(source, handler)[1]
        if not re.search(r"menu->item_focus == CONFIG_TRANSWARP_ITEM_CPU\)\s*\{\s*"
                         r"config_menu_vtw_cycle_cpu\(menu\);", body):
            raise RuntimeError(f"CPU row has no input handler in {handler}")
    (OUT / "cpu_under_test.inc").write_text("\n".join(functions), encoding="utf-8")
    (OUT / "ff.h").write_text(
        "#pragma once\ntypedef unsigned UINT; typedef unsigned char BYTE; "
        "typedef int FRESULT; typedef struct {int unused;} FIL, DIR, FILINFO;\n")
    (OUT / "xiicps.h").write_text("#pragma once\ntypedef struct {int unused;} XIicPs;\n")
    executable = OUT / "cpu_selector.exe"
    subprocess.run([compiler, "-std=c11", "-Werror=implicit-function-declaration",
                    "-I", FRONT, "-I", OUT, ROOT / "scripts/fixtures/transwarp_cpu_selector.c",
                    "-o", executable], check=True)
    subprocess.run([executable], check=True)


if __name__ == "__main__":
    main()
