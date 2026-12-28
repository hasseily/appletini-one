"""Run the unit-zero settings protocol against a host backend."""
import os
from pathlib import Path
import subprocess
import tempfile

from test_joystick_config_menu import function
from test_onee_input_service import find_native_c_compiler

ROOT = Path(__file__).resolve().parents[1]
FRONT = ROOT / "ps_sources/frontend"


def menu_source():
    menu = (FRONT / "config_menu.c").read_text()
    boot = (FRONT / "boot_menu_service.c").read_text()
    layout = (FRONT / "config_menu_internal.h").read_text()
    pieces = [line for line in (boot + "\n" + layout + "\n" + menu).splitlines()
              if line.startswith(("#define BOOT_MENU_GS_", "#define CONFIG_VIDEO_ITEM_",
                                  "#define APPLETINI_CFG_VERSION ", "#define APPLETINI_CFG_MAX ",
                                  "#define MOUSE_SENSITIVITY_MIN ", "#define MOUSE_SENSITIVITY_MAX ",
                                  "#define CONFIG_DEFAULT_VIDEO_DOT_BLEED ",
                                  "#define CONFIG_DEFAULT_VIDEO_COLOR_MODE "))]
    pieces.extend(function(boot, name) for name in (
        "machine_mode_from_id", "boot_menu_service_host_bus_master_allowed",
        "machine_slot_allowed", "boot_menu_service_slot_rom_allowed",
        "boot_menu_service_gs_vtw_available", "boot_menu_service_gs_ram_available",
        "boot_menu_service_gs_live_speed", "gs_update_option",
        "boot_menu_service_gs_set_speed", "boot_menu_service_gs_set_mirror"))
    pieces.extend(function(menu, name) for name in (
        "config_menu_ascii_lower", "config_menu_str_ieq", "config_menu_stage_settings",
        "config_menu_physical_iigs", "config_menu_vtw_cpu", "config_menu_vtw_speed",
        "config_menu_apply_vtw_speed", "config_menu_video_output_text_value",
        "config_menu_video_mono_color_config", "config_menu_video_mono_color_value",
        "config_menu_video_color_mode_config", "config_menu_video_color_mode_value",
        "config_menu_pal_accurate_modes_allowed", "config_menu_video_color_mode_allowed",
        "config_menu_video_dot_bleed_config", "config_menu_video_dot_bleed_text",
        "config_menu_bool_text", "config_menu_border_fills_background", "config_menu_glow_locked",
        "config_menu_parse_video_color_setting",
        "config_menu_video_blur_config", "config_menu_video_blur_text",
        "config_menu_video_glow_config", "config_menu_video_glow_text",
        "config_menu_mouse_sensitivity_clamp"))
    frontend = (FRONT / "main.c").read_text()
    pieces.extend(function(frontend, name) for name in (
        "video_glow_effective", "video_blur_set", "video_glow_set", "video_glow_get"))
    # Include each host's parser and its fallbacks for invalid values.
    parser = function(menu, "config_menu_parse_key_value")
    start = parser.index('if (strcmp(key, "vtw.iigs.local_ram")')
    end = parser.index(' else if (strcmp(key, "vtw.cpu")', start)
    output = parser.index('if (strcmp(key, "video.output")')
    output_end = parser.index(' else if (strcmp(key, "video.ghosting")', output)
    effects = parser.index('if (strcmp(key, "video.blur")')
    effects_end = parser.index(' else if (strcmp(key, "video.format.badge")', effects)
    mouse = parser.index('if (strcmp(key, "mouse.sensitivity")')
    mouse_end = parser.index(' else if (strcmp(key, "smartport.supersprite.enabled")', mouse)
    video = parser.index('if (strcmp(key, "video.border.enabled")')
    video_end = parser.index(' else if (strcmp(key, "video.bezel.path")', video)
    pieces.append("static void config_menu_parse_key_value(config_menu_t *menu, "
                  "const char *key, const char *value) {\n" + parser[start:end] +
                  " else " + parser[output:output_end] + " else " + parser[effects:effects_end] +
                  " else " + parser[mouse:mouse_end] +
                  " else " + parser[video:video_end] + "\n}")
    start = menu.index("typedef enum {\n    REMOTE_LOCKED")
    end = menu.index("static uint8_t config_menu_adjust_focused_value", start)
    pieces.append(menu[start:end])
    pieces.append(function((FRONT / "main.c").read_text(), "ui_remote_settings"))
    harness = (ROOT / "scripts/fixtures/settings_menu_host.c").read_text()
    return harness.replace("/* PRODUCTION */", "\n".join(pieces))


def main():
    cc = find_native_c_compiler()
    if not cc:
        raise RuntimeError("No native compiler")
    os.environ["PATH"] = str(cc.parent) + os.pathsep + os.environ["PATH"]
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "xiicps.h").write_text("#pragma once\ntypedef struct { int unused; } XIicPs;\n")
        (Path(tmp) / "ff.h").write_text("#pragma once\ntypedef int FRESULT;\n")
        exe = Path(tmp) / "settings.exe"
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", FRONT,
                        FRONT / "settings_api.c", ROOT / "scripts/fixtures/settings_api_host.c",
                        "-o", exe], check=True)
        subprocess.run([exe], check=True)
        src = Path(tmp) / "menu.c"
        src.write_text(menu_source())
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", FRONT,
                        "-I", tmp, "-I", ROOT / "ps_sources/CherryUSB/common", src,
                        FRONT / "settings_api.c", "-o", exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    main()
