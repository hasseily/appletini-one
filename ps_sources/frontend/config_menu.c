#include "config_menu.h"
#include "config_menu_internal.h"
#include "config_menu_help.h"
#include "config_menu_text_reader.h"

#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "diskio.h"
#include "sd_volume.h"

#include "apple_fb_handoff.h"
#include "glyph_api.h"
#include "video_rom_service.h"
#include "boot_menu_service.h"
#include "card_control_regs.h"
#include "compositor_layout.h"
#include "display_modes.h"
#include "printer_service.h"
#include "http_download.h"
#ifdef APPLETINI_HTTP_SERVICE
#include "cogs_service.h"
#include "online_update_service.h"
#endif
#include "profile_manager.h"
#include "onee_fixed_mode.h"
#include "../image_versions.h"
#include "xil_cache.h"
#include "usb_hid_service.h"
#include "video_blur.h"
#include "video_filter_config.h"
#include "video_ghosting.h"
#include "video_glow.h"
#include "video_mono.h"
#include "video_output.h"
#include "video_pixel_mask.h"

#define APPLETINI_CFG_PATH "0:/appletini_cfg.txt"
#define APPLETINI_CFG_MAX 8192U
#define APPLETINI_CFG_VERSION 126U
#define ONEE_PERSIST_RETRY_POLL_LIMIT 4096U
#define ETHERNET_CONTROL_SLOT 1U
#define DISK2_CONTROL_SLOT 6U
#define MOUSE_CONTROL_SLOT 2U
#define APPLICARD_CONTROL_SLOT 5U

#define CONFIG_DEFAULT_BOOT_TIMEOUT_MODE CONFIG_BOOT_TIMEOUT_3S
#define CONFIG_DEFAULT_BOOT_DEVICE CONFIG_BOOT_DEVICE_SMARTPORT
#define CONFIG_DEFAULT_ONEE_VIDEO_50HZ 0U
#define CONFIG_DEFAULT_SCANLINES_MODE APPLETINI_SCANLINES_OFF
#define CONFIG_DEFAULT_VIDEO_PIXEL_MASK APPLETINI_VIDEO_PIXEL_MASK_OFF
#define CONFIG_DEFAULT_VIDEO_OUTPUT_MONO 0U
#define CONFIG_DEFAULT_VIDEO_MONO_COLOR APPLE_VIDEO_MONO_WHITE
#define CONFIG_DEFAULT_VIDEO_COLOR_MODE APPLE_VIDEO_COLOR_COMPOSITE_MONITOR
#define CONFIG_DEFAULT_VIDEO7_AUTO_MONO_ENABLED 1U
#define CONFIG_DEFAULT_DHGR_COL140M_ENABLED 1U
#define CONFIG_DEFAULT_VIDEO_GHOSTING_STRENGTH APPLETINI_VIDEO_GHOSTING_OFF
#define CONFIG_DEFAULT_VIDEO_BLUR_STRENGTH APPLETINI_VIDEO_BLUR_OFF
#define CONFIG_DEFAULT_VIDEO_GLOW_STRENGTH APPLETINI_VIDEO_GLOW_OFF
#define CONFIG_DEFAULT_VIDEO_DOT_BLEED APPLETINI_VIDEO_DOT_BLEED_LIGHT
#define CONFIG_DEFAULT_FORMAT_BADGE_ENABLED 0U
#define CONFIG_DEFAULT_BORDER_ENABLED 0U
#define CONFIG_DEFAULT_BORDER_COLOR APPLE_VIDEO_IIGS_BORDER_DEFAULT
#define CONFIG_DEFAULT_BORDER_FLOOD 0U
#define CONFIG_DEFAULT_CLEAN_VIDEO_PHASE_CYCLES APPLE_VIDEO_DEFAULT_CLEAN_PHASE_CYCLES
#define CONFIG_DEFAULT_PAL_VIDEO_PHASE_CYCLES APPLE_VIDEO_DEFAULT_PAL_PHASE_CYCLES
#define CONFIG_DEFAULT_SHOW_DEBUGGING 0U
#define CONFIG_DEFAULT_SHOW_BEZEL 1U
#define CONFIG_DEFAULT_SMARTPORT_DISK1_ENABLED 1U
#define CONFIG_DEFAULT_DISK2_SLOT6_ENABLED 0U
#define CONFIG_DEFAULT_APPLICARD_SLOT5_ENABLED 0U
#define CONFIG_DEFAULT_SLOT5_PROCESSOR CONFIG_SLOT5_PROCESSOR_Z80
#define CONFIG_DEFAULT_VTW_ENABLED 0U
#define CONFIG_DEFAULT_VTW_SPEED_MODE CARD_CTRL_VTW_SPEED_1MHZ
#define CONFIG_DEFAULT_VTW_PACE_DIVIDER 37U  /* ~3.6 MHz-equivalent */
#define CONFIG_DEFAULT_VTW_IGNORE_C074 0U    /* honor software speed control */
#define CONFIG_DEFAULT_VTW_DISABLE_D2_ACCEL 0U
#define CONFIG_DEFAULT_VTW_TURBO_ENABLED 0U  /* TURBO requires opt-in */
#define CONFIG_DEFAULT_VTW_SLUG_KEY 0U       /* slug USB key disarmed */
#define CONFIG_DEFAULT_VTW_IIPLUS_BUTTONS 0U /* II/II+ buttons read not pressed */
#define CONFIG_DEFAULT_VTW_SLOWDOWN_MASK 0U     /* all regions full speed */
#define CONFIG_DEFAULT_VTW_SLOWDOWN_CYCLES 512U /* 1 MHz window per access */
/* Per-region slowdown mask bits (mirror card_control_regs.h). */
#define VTW_SLOW_FLOATBUS_BIT     (1U << 7)
#define VTW_SLOW_PADDLE_BIT      (1U << 8)
#define VTW_SLOW_LEGACY_VIDEO_BIT (1U << 9)
#define VTW_SLOW_VALID_MASK       0x1FFU
#define VTW_SLOW_SLOT_BIT(s)      (1U << ((s) - 1U))   /* s = 1..7 */
/* Duration presets the menu cycles through (Apple cycles). */
static const uint16_t k_vtw_slowdown_cycle_presets[] = {
    0U, 8U, 16U, 32U, 64U, 128U, 256U, 512U, 1024U, 2048U, 4096U,
    8192U, 16384U, 32768U, 65535U
};
#define CONFIG_DEFAULT_DISK2_ACTIVITY_VISIBLE 0U
#define CONFIG_DEFAULT_DISK2_SOUND_VOLUME 5U
#define CONFIG_MAX_DISK2_SOUND_VOLUME 10U
#define CONFIG_DISK2_SOUND_EVENT_DOOR_OPEN 4U
#define CONFIG_DISK2_SOUND_EVENT_DOOR_CLOSE 5U
#define CONFIG_DEFAULT_MOUSE_SENSITIVITY 100U
#define CONFIG_DEFAULT_MOCKINGBOARD_SLOT4_ENABLED 0U
#define CONFIG_DEFAULT_ETHERNET_SLOT1_ENABLED 0U
#define CONFIG_DEFAULT_ETHERNET_CONFIG_ENABLED 0U
#define CONFIG_DEFAULT_ETHERNET_ADDRESS_MODE CONFIG_MENU_ETHERNET_ADDRESS_STATIC
#define CONFIG_DEFAULT_CLOCK_ENABLED 1U
#define CONFIG_DEFAULT_RAM_ENABLED 1U
#define CONFIG_DEFAULT_SP_RAMDISK_ENABLED 0U
#define CONFIG_DEFAULT_SSC_SLOT1_ENABLED 0U

/* Config keys for the file-manager per-feature last-directory memory,
 * indexed by CONFIG_BROWSER_CAT_*. */
static const char *const k_browser_lastdir_keys[CONFIG_BROWSER_CAT_COUNT] = {
    "browser.lastdir.smartport",
    "browser.lastdir.disk2",
    "browser.lastdir.bezel",
    "browser.lastdir.rom",
    "browser.lastdir.profile",
    "browser.lastdir.printouts"
};
#define CONFIG_USB_KEY_USAGE_A 0x04U
#define CONFIG_USB_KEY_USAGE_1 0x1EU
#define CONFIG_USB_KEY_USAGE_0 0x27U
#define CONFIG_USB_KEY_USAGE_ENTER 0x28U
#define CONFIG_USB_KEY_USAGE_BACKSPACE 0x2AU
#define CONFIG_USB_KEY_USAGE_TAB 0x2BU
#define CONFIG_USB_KEY_USAGE_SPACE 0x2CU
#define CONFIG_USB_KEY_USAGE_F1 0x3AU
#define CONFIG_USB_KEY_USAGE_F12 0x45U
#define CONFIG_USB_KEY_USAGE_F13 0x68U
#define CONFIG_USB_KEY_USAGE_F24 0x73U
#define CONFIG_USB_KEY_USAGE_PRINTSCN 0x46U
#define CONFIG_USB_KEY_USAGE_ESCAPE 0x29U
#define CONFIG_USB_KEY_SOURCE(usage) \
    ((usb_hid_menu_source_t)(USB_HID_MENU_SOURCE_KEY_BASE | (usage)))

#define CONFIG_DISK2_STANDARD_TRACK_BYTES 4096U
#define CONFIG_DISK2_STANDARD_TRACKS 35U
#define CONFIG_DISK2_MAX_TRACKS 40U
#define CONFIG_DISK2_NIB_TRACK_BYTES 6656U
#define CONFIG_DISK2_2MG_HEADER_BYTES 64U

static uint8_t config_menu_str_ieq(const char *a, const char *b);
static uint8_t config_menu_parse_indexed_config_key(const char *key,
                                                    const char *prefix,
                                                    uint32_t min_index,
                                                    uint32_t max_index,
                                                    uint32_t *out_index,
                                                    const char **out_suffix);

#define BOOT_TIMEOUT_TICKS_3S 399000000U
#define BOOT_TIMEOUT_TICKS_5S 665000000U
#define BOOT_TIMEOUT_TICKS_UNLIMITED 0xFFFFFFFFU
/* Sentinel, not a tick count: the boot menu opens straight to the config
 * menu with no 'A' wait. boot_menu_card decodes it to the "open menu" status
 * bit the ROM reads. The window still never expires, so a ROM that missed
 * the bit waits rather than boots. */
#define BOOT_TIMEOUT_TICKS_OPEN_MENU 0xFFFFFFFEU
#define MOUSE_SENSITIVITY_MIN 3U
#define MOUSE_SENSITIVITY_MAX 150U
#define MOUSE_SENSITIVITY_DEFAULT_INDEX 11U
#define MOUSE_SENSITIVITY_STEP_COUNT 16U

static const uint8_t k_mouse_sensitivity_steps[MOUSE_SENSITIVITY_STEP_COUNT] = {
    3U, 5U, 8U, 12U,
    18U, 25U, 35U, 50U,
    65U, 80U, 90U, 100U,
    112U, 125U, 137U, 150U
};


typedef enum {
    CONFIG_BOOT_TIMEOUT_3S = 0,
    CONFIG_BOOT_TIMEOUT_5S,
    CONFIG_BOOT_TIMEOUT_UNLIMITED,   /* prompt waits for 'A' forever */
    CONFIG_BOOT_TIMEOUT_OPEN_MENU,   /* skip the prompt, open the menu */
    CONFIG_BOOT_TIMEOUT_COUNT
} config_boot_timeout_t;

typedef enum {
    CONFIG_BOOT_DEVICE_SMARTPORT = 0,
    CONFIG_BOOT_DEVICE_DISK2,
    CONFIG_BOOT_DEVICE_COUNT
} config_boot_device_t;

typedef enum {
    CONFIG_BOOT_HANDOFF_SMARTPORT = 1,
    CONFIG_BOOT_HANDOFF_DISK2 = 2
} config_boot_handoff_t;

typedef enum {
    CONFIG_BROWSER_TARGET_NONE = 0,
    CONFIG_BROWSER_TARGET_SMARTPORT_1,
    CONFIG_BROWSER_TARGET_SMARTPORT_2,
    CONFIG_BROWSER_TARGET_SMARTPORT_3,
    CONFIG_BROWSER_TARGET_SMARTPORT_4,
    CONFIG_BROWSER_TARGET_SMARTPORT_5,
    CONFIG_BROWSER_TARGET_SMARTPORT_6,
    CONFIG_BROWSER_TARGET_SMARTPORT_7,
    CONFIG_BROWSER_TARGET_SMARTPORT_8,
    CONFIG_BROWSER_TARGET_DISK2_D1,
    CONFIG_BROWSER_TARGET_DISK2_D2,
    CONFIG_BROWSER_TARGET_BEZEL,
    CONFIG_BROWSER_TARGET_VIDEO_ROM,
    CONFIG_BROWSER_TARGET_PROFILE_IMAGE,
    CONFIG_BROWSER_TARGET_PRINTOUT
} config_browser_target_t;

typedef enum {
    CONFIG_BROWSER_ENTRY_CLOSE = 0,
    CONFIG_BROWSER_ENTRY_EMPTY,
    CONFIG_BROWSER_ENTRY_PARENT,
    CONFIG_BROWSER_ENTRY_DIR,
    CONFIG_BROWSER_ENTRY_FILE,
    CONFIG_BROWSER_ENTRY_TEXT,
    CONFIG_BROWSER_ENTRY_FILTERED
} config_browser_entry_type_t;

typedef struct {
    config_browser_entry_type_t type;
    uint8_t read_only;
    char name[CONFIG_MENU_PATH_LEN];
    char path[CONFIG_MENU_PATH_LEN];
} config_browser_entry_t;

typedef struct {
    uint8_t loaded;
    uint8_t valid;
    char path[CONFIG_MENU_PATH_LEN];
    uint32_t *pixels;
    unsigned w;
    unsigned h;
} config_browser_preview_cache_t;

#define CONFIG_BROWSER_MAX_ENTRIES 98U /* 96 entries plus navigation and eject */
#define CONFIG_BROWSER_HEADER_H 108
#define CONFIG_BROWSER_BOTTOM_PAD 8
#define CONFIG_BROWSER_PROFILE_PREVIEW_W 118
#define CONFIG_BROWSER_PROFILE_PREVIEW_GAP 8
#define CONFIG_BROWSER_PROFILE_PREVIEW_PAD_X 4
#define CONFIG_BROWSER_PROFILE_PREVIEW_TITLE_H 10
#define CONFIG_BROWSER_PROFILE_PREVIEW_H \
    (CONFIG_BROWSER_PROFILE_PREVIEW_TITLE_H + \
     (((CONFIG_BROWSER_PROFILE_PREVIEW_W - (2 * CONFIG_BROWSER_PROFILE_PREVIEW_PAD_X)) * \
       PROFILE_MANAGER_THUMB_H + PROFILE_MANAGER_THUMB_W - 1U) / PROFILE_MANAGER_THUMB_W))

static config_browser_entry_t g_browser_entries[CONFIG_BROWSER_MAX_ENTRIES];
static config_browser_preview_cache_t g_browser_preview_cache;

static const char * const k_tab_labels[CONFIG_TAB_COUNT] = {
    "Profiles",
    "Boot Settings",
    "Video",
    "Slot 7 Smartport",
    "Slot 6 Disk II",
    "Slot 5 Processor",
    "Phasor",
    "Slot 2",
    "Slot 1 Ethernet",
    "TransWarp",
    "Clock",
    "RAM / Host",
    "USB",
    "Printing",
    "About"
};

/* Keep every tab visible in one row at the smallest supported output size. */
static const char * const k_compact_tab_labels[CONFIG_TAB_COUNT] = {
    "Prof", "Boot", "Video", "SP", "Disk", "CPU", "Sound", "Slot2",
    "Net", "TW", "Clock", "RAM", "USB", "Print", "About"
};

uint8_t config_menu_physical_iigs(const config_menu_t *menu)
{
    return menu != NULL && menu->onee_mode_state != CONFIG_MENU_ONEE_MODE_RUNNING &&
           boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS;
}

/* Compact navigation abbreviates the tab but keeps its full page title. */
static const char *config_menu_tab_labels(const char **labels, uint32_t selected,
                                          uint8_t compact, uint8_t iigs)
{
    memcpy(labels, compact ? k_compact_tab_labels : k_tab_labels, sizeof(k_tab_labels));
    if (iigs) {
        labels[CONFIG_TAB_TRANSWARP] = compact ? "Accel" : "Acceleration";
        if (selected == CONFIG_TAB_TRANSWARP) return "Acceleration";
    }
    return selected < CONFIG_TAB_COUNT ? k_tab_labels[selected] : "Settings";
}

#define CONFIG_MENU_HELP_H 210
#define CONFIG_MENU_HELP_GAP 24

/* Help-panel text lives in config_menu_help.c (centralized, per-tab with
 * optional per-item overrides). config_menu_draw_help() below fetches it
 * via config_menu_help_resolve(). */

static const char * const k_about_contributors[] = {
    "Hardware:   Karl \"KKR75\" Asseily",
    "Firmware:   Henri \"Rikkles\" Asseily"
};

static const char * const k_about_third_party[] = {
    "Project origin - John \"Elltwo\" Flanagan",
    "CherryUSB - embedded USB stack",
    "FatFs - FAT filesystem module by ChaN",
    "LodePNG - PNG codec by Lode Vandevenne",
    "WB2AXIP - AXI helper RTL by Gisselquist Technology",
    "Xilinx/AMD Vitis standalone BSP and drivers",
    "A2RetroNet project - Oliver Schmidt",
    "AppleWin reference - AppleWin emulator by Tom Charlesworth, Michael Pohoreski and others",
    "Accurate PAL video timing reference - Stephane Champailler",
    "SC-01 Speech chip emulation reference - Olivier Galibert",
    "Mockingboard/Phasor reference - Tom Charlesworth",
    "z80emu - Lin Ke-Fong",
    "AD8088 Reboot Camp '83 - Seth Kushniryk",
    "The MAME Project - MAME emulator by Nicola Salmoria and others",
    "The MiSTer Project - MiSTer FPGA by Sorgelig and others",
    "FPGA advisory - Phillip Allison of UltimateApple2",
    "And in no particular order:",
    "  Peter Ferrie, John Brooks, fenarinarsa, Jansky, the Paris a2cp, Baz,",
    "  fatdog, 4am, arekkusu, Infinitum, the Apple II discords and so many more..."
};

/* CPU0's most recently drawn wide credit viewport. Keeping this display
 * cache separate lets the public draw callback retain its const menu API. */
static uint32_t g_about_credits_top;
static uint32_t g_about_credits_rows;
static uint32_t g_about_credits_visible;

uint32_t config_menu_about_credits_offset(void)
{
    return g_about_credits_top;
}

static void config_menu_about_reset_scroll(void)
{
    g_about_credits_top = g_about_credits_rows = g_about_credits_visible = 0U;
    cmui_compact_scroll(-1000000);
}

static const uint8_t k_vtw_key_defaults[VTW_KEY_COUNT] = VTW_KEY_DEFAULTS;
static const char * const k_vtw_key_names[VTW_KEY_COUNT] = {
    "vtw.keyboard.open", "vtw.keyboard.closed", "vtw.keyboard.shift", "vtw.keyboard.caps"
};

static const char * const k_usb_binding_config_keys[CONFIG_MENU_USB_BIND_ACTION_COUNT] = {
    "usb.menu.bind.up",
    "usb.menu.bind.down",
    "usb.menu.bind.left",
    "usb.menu.bind.right",
    "usb.menu.bind.tab.up",
    "usb.menu.bind.tab.down",
    "usb.menu.bind.screenshot.a2",
    "usb.menu.bind.screenshot.1080p",
    "usb.menu.bind.ok",
    "usb.menu.bind.back",
    "usb.menu.bind.vtw.toggle",
    "usb.menu.bind.vtw.up",
    "usb.menu.bind.vtw.down",
    "usb.menu.bind.vtw.slug"
};

static const char * const k_usb_binding_action_text[CONFIG_MENU_USB_BIND_ACTION_COUNT] = {
    "Up",
    "Down",
    "Left",
    "Right",
    "Tab up",
    "Tab down",
    "PRTSCR A2",
    "OUTPUT SCREEN",
    "OK",
    "Back",
    "TW 1MHz",
    "TW speed +",
    "TW speed -",
    "TW slug .05"
};

static const uint8_t k_boot_usb_binding_action_order[CONFIG_MENU_USB_BIND_ACTION_COUNT] = {
    CONFIG_MENU_USB_BIND_ACTION_UP,
    CONFIG_MENU_USB_BIND_ACTION_DOWN,
    CONFIG_MENU_USB_BIND_ACTION_LEFT,
    CONFIG_MENU_USB_BIND_ACTION_RIGHT,
    CONFIG_MENU_USB_BIND_ACTION_TAB_UP,
    CONFIG_MENU_USB_BIND_ACTION_TAB_DOWN,
    CONFIG_MENU_USB_BIND_ACTION_OK,
    CONFIG_MENU_USB_BIND_ACTION_BACK,
    CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_A2,
    CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_1080P,
    CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_TOGGLE,
    CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_UP,
    CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_DOWN,
    CONFIG_MENU_USB_BIND_ACTION_VTW_SLUG_TOGGLE
};

#define CONFIG_MENU_BOOT_USB_BIND_COLUMN_COUNT 3U
static const uint8_t k_boot_usb_binding_column_first[] = { 0U, 4U, 8U };
static const uint8_t k_boot_usb_binding_column_row_first[] = { 0U, 0U, 1U };
static const uint8_t k_boot_usb_binding_column_count[] = { 4U, 4U, 6U };

static const ui_key_t k_usb_binding_keys[CONFIG_MENU_USB_BIND_ACTION_COUNT] = {
    UI_KEY_UP,
    UI_KEY_DOWN,
    UI_KEY_LEFT,
    UI_KEY_RIGHT,
    UI_KEY_SHIFT_TAB,
    UI_KEY_TAB,
    UI_KEY_NONE,
    UI_KEY_NONE,
    UI_KEY_ENTER,
    UI_KEY_BACK,
    UI_KEY_NONE,
    UI_KEY_NONE,
    UI_KEY_NONE,
    UI_KEY_NONE
};

static const usb_hid_menu_source_t k_usb_binding_defaults[CONFIG_MENU_USB_BIND_ACTION_COUNT] = {
    USB_HID_MENU_ACTION_ITEM_UP,
    USB_HID_MENU_ACTION_ITEM_DOWN,
    USB_HID_MENU_ACTION_LEFT,
    USB_HID_MENU_ACTION_RIGHT,
    USB_HID_MENU_ACTION_PREV_TAB,
    USB_HID_MENU_ACTION_NEXT_TAB,
    CONFIG_USB_KEY_SOURCE(CONFIG_USB_KEY_USAGE_F12),
    CONFIG_USB_KEY_SOURCE(CONFIG_USB_KEY_USAGE_PRINTSCN),
    USB_HID_MENU_ACTION_SELECT,
    CONFIG_USB_KEY_SOURCE(CONFIG_USB_KEY_USAGE_ESCAPE),
    USB_HID_MENU_SOURCE_NONE,
    USB_HID_MENU_SOURCE_NONE,
    USB_HID_MENU_SOURCE_NONE,
    USB_HID_MENU_SOURCE_NONE
};

static const usb_hid_menu_source_t k_usb_binding_source_order[] = {
    USB_HID_MENU_ACTION_NONE,
    USB_HID_MENU_ACTION_LEFT,
    USB_HID_MENU_ACTION_RIGHT,
    USB_HID_MENU_ACTION_SELECT,
    USB_HID_MENU_ACTION_ITEM_DOWN,
    USB_HID_MENU_ACTION_ITEM_UP,
    USB_HID_MENU_ACTION_PREV_TAB,
    USB_HID_MENU_ACTION_NEXT_TAB
};

static const usb_hid_menu_source_t k_usb_binding_button_source_order[] = {
    USB_HID_MENU_ACTION_LEFT,
    USB_HID_MENU_ACTION_RIGHT,
    USB_HID_MENU_ACTION_SELECT,
    USB_HID_MENU_ACTION_ITEM_DOWN,
    USB_HID_MENU_ACTION_ITEM_UP
};

void config_menu_set_status(config_menu_t *menu, uint8_t warning, const char *text)
{
    if (menu == NULL) {
        return;
    }

    menu->status_warning = (warning != 0U) ? 1U : 0U;
    if (text == NULL) {
        menu->status[0] = '\0';
    } else {
        (void)snprintf(menu->status, sizeof(menu->status), "%s", text);
    }
}

static void config_menu_set_sd_error(config_menu_t *menu, const char *prefix, FRESULT fr)
{
    char text[CONFIG_MENU_STATUS_LEN];

    if (prefix == NULL) {
        prefix = "CONFIG SD ERROR";
    }

    (void)snprintf(text,
                   sizeof(text),
                   "%s FR=%u: SETTINGS ACTIVE FOR THIS SESSION",
                   prefix,
                   (unsigned)fr);
    config_menu_set_status(menu, 1U, text);
}

uint8_t config_menu_appendf(char *buffer,
                            size_t buffer_len,
                            int *len,
                            const char *fmt,
                            ...)
{
    va_list args;
    int written;

    if (buffer == NULL || len == NULL || fmt == NULL ||
        *len < 0 || (size_t)*len >= buffer_len) {
        return 0U;
    }

    va_start(args, fmt);
    written = vsnprintf(buffer + *len, buffer_len - (size_t)*len, fmt, args);
    va_end(args);

    if (written < 0 ||
        (size_t)written >= (buffer_len - (size_t)*len)) {
        return 0U;
    }

    *len += written;
    return 1U;
}

static uint8_t config_menu_bool_text(const char *value)
{
    return (config_menu_str_ieq(value, "on") != 0U) ? 1U : 0U;
}

static const char *config_menu_enabled_text(uint8_t enabled)
{
    return (enabled != 0U) ? "Enabled" : "Disabled";
}

static const char *config_menu_on_off(uint8_t enabled)
{
    return (enabled != 0U) ? "ON" : "OFF";
}

const char *config_menu_ethernet_address_mode_text(uint8_t mode)
{
    return (mode == CONFIG_MENU_ETHERNET_ADDRESS_DHCP) ? "DHCP" : "STATIC";
}

static uint8_t config_menu_ethernet_address_mode_value(const char *value)
{
    return (config_menu_str_ieq(value, "dhcp") != 0U) ?
        CONFIG_MENU_ETHERNET_ADDRESS_DHCP :
        CONFIG_MENU_ETHERNET_ADDRESS_STATIC;
}

void config_menu_format_ipv4(const uint8_t ip[UTHERNET2_IPV4_LEN],
                             char *out,
                             size_t out_len)
{
    if (out == NULL || out_len == 0U) {
        return;
    }
    if (ip == NULL) {
        out[0] = '\0';
        return;
    }
    (void)snprintf(out,
                   out_len,
                   "%u.%u.%u.%u",
                   (unsigned)ip[0],
                   (unsigned)ip[1],
                   (unsigned)ip[2],
                   (unsigned)ip[3]);
}

void config_menu_format_mac(const uint8_t mac[UTHERNET2_MAC_LEN],
                            char *out,
                            size_t out_len)
{
    if (out == NULL || out_len == 0U) {
        return;
    }
    if (mac == NULL) {
        out[0] = '\0';
        return;
    }
    (void)snprintf(out,
                   out_len,
                   "%02X:%02X:%02X:%02X:%02X:%02X",
                   (unsigned)mac[0],
                   (unsigned)mac[1],
                   (unsigned)mac[2],
                   (unsigned)mac[3],
                   (unsigned)mac[4],
                   (unsigned)mac[5]);
}

uint8_t config_menu_ethernet_selected_index(const config_menu_t *menu,
                                            uint8_t width)
{
    if (menu == NULL || width == 0U) {
        return 0U;
    }
    return (uint8_t)(menu->ethernet_edit_index % width);
}

static uint8_t config_menu_parse_dec_byte(const char **cursor, uint8_t *out)
{
    uint32_t value = 0U;
    const char *p;

    if (cursor == NULL || *cursor == NULL || out == NULL) {
        return 0U;
    }
    p = *cursor;
    if (*p < '0' || *p > '9') {
        return 0U;
    }
    while (*p >= '0' && *p <= '9') {
        value = (value * 10U) + (uint32_t)(*p - '0');
        if (value > 255U) {
            return 0U;
        }
        p++;
    }
    *cursor = p;
    *out = (uint8_t)value;
    return 1U;
}

static uint8_t config_menu_parse_ipv4(const char *text,
                                      uint8_t ip[UTHERNET2_IPV4_LEN])
{
    const char *p = text;
    uint8_t parsed[UTHERNET2_IPV4_LEN];

    if (text == NULL || ip == NULL) {
        return 0U;
    }
    for (uint8_t i = 0U; i < UTHERNET2_IPV4_LEN; ++i) {
        if (config_menu_parse_dec_byte(&p, &parsed[i]) == 0U) {
            return 0U;
        }
        if (i < (UTHERNET2_IPV4_LEN - 1U)) {
            if (*p != '.') {
                return 0U;
            }
            p++;
        }
    }
    if (*p != '\0') {
        return 0U;
    }
    memcpy(ip, parsed, sizeof(parsed));
    return 1U;
}

static uint8_t config_menu_hex_value(char c, uint8_t *out)
{
    if (out == NULL) {
        return 0U;
    }
    if (c >= '0' && c <= '9') {
        *out = (uint8_t)(c - '0');
        return 1U;
    }
    if (c >= 'a' && c <= 'f') {
        *out = (uint8_t)(10U + (uint8_t)(c - 'a'));
        return 1U;
    }
    if (c >= 'A' && c <= 'F') {
        *out = (uint8_t)(10U + (uint8_t)(c - 'A'));
        return 1U;
    }
    return 0U;
}

static uint8_t config_menu_parse_hex_byte(const char **cursor, uint8_t *out)
{
    uint8_t hi = 0U;
    uint8_t lo = 0U;
    const char *p;

    if (cursor == NULL || *cursor == NULL || out == NULL) {
        return 0U;
    }
    p = *cursor;
    if (config_menu_hex_value(*p, &hi) == 0U) {
        return 0U;
    }
    p++;
    if (config_menu_hex_value(*p, &lo) != 0U) {
        hi = (uint8_t)((hi << 4) | lo);
        p++;
    }
    *cursor = p;
    *out = hi;
    return 1U;
}

static uint8_t config_menu_parse_mac(const char *text,
                                     uint8_t mac[UTHERNET2_MAC_LEN])
{
    const char *p = text;
    uint8_t parsed[UTHERNET2_MAC_LEN];

    if (text == NULL || mac == NULL) {
        return 0U;
    }
    for (uint8_t i = 0U; i < UTHERNET2_MAC_LEN; ++i) {
        if (config_menu_parse_hex_byte(&p, &parsed[i]) == 0U) {
            return 0U;
        }
        if (i < (UTHERNET2_MAC_LEN - 1U)) {
            if (*p != ':') {
                return 0U;
            }
            p++;
        }
    }
    if (*p != '\0' || uthernet2_mac_is_valid(parsed) == 0U) {
        return 0U;
    }
    memcpy(mac, parsed, sizeof(parsed));
    return 1U;
}

static void config_menu_coerce_ethernet(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    if (menu->ethernet_address_mode != CONFIG_MENU_ETHERNET_ADDRESS_DHCP) {
        menu->ethernet_address_mode = CONFIG_MENU_ETHERNET_ADDRESS_STATIC;
    }
}

static uint8_t config_menu_wrapped_u8_delta(uint8_t value, int8_t delta)
{
    int32_t next = (int32_t)value + (int32_t)delta;

    while (next < 0) {
        next += 256;
    }
    while (next > 255) {
        next -= 256;
    }
    return (uint8_t)next;
}

static const char *config_menu_scanlines_config(uint8_t mode)
{
    switch (appletini_scanlines_clamp(mode)) {
    case APPLETINI_SCANLINES_LIGHT:
        return "LIGHT";
    case APPLETINI_SCANLINES_MEDIUM:
        return "MEDIUM";
    case APPLETINI_SCANLINES_STRONG:
        return "STRONG";
    case APPLETINI_SCANLINES_OFF:
    default:
        return "OFF";
    }
}

static const char *config_menu_video_pixel_mask_config(uint8_t mode)
{
    switch (appletini_video_pixel_mask_clamp(mode)) {
    case APPLETINI_VIDEO_PIXEL_MASK_APERTURE:
        return "APERTURE";
    case APPLETINI_VIDEO_PIXEL_MASK_SHADOW:
        return "SHADOW";
    case APPLETINI_VIDEO_PIXEL_MASK_LCD:
        return "LCD";
    case APPLETINI_VIDEO_PIXEL_MASK_DOT:
        return "DOT";
    default:
        return "OFF";
    }
}

static uint8_t config_menu_video_pixel_mask_text(const char *value)
{
    if (value != NULL) {
        if (config_menu_str_ieq(value, "aperture") != 0U) {
            return APPLETINI_VIDEO_PIXEL_MASK_APERTURE;
        }
        if (config_menu_str_ieq(value, "shadow") != 0U) {
            return APPLETINI_VIDEO_PIXEL_MASK_SHADOW;
        }
        if (config_menu_str_ieq(value, "lcd") != 0U) {
            return APPLETINI_VIDEO_PIXEL_MASK_LCD;
        }
        if (config_menu_str_ieq(value, "dot") != 0U) {
            return APPLETINI_VIDEO_PIXEL_MASK_DOT;
        }
    }
    return APPLETINI_VIDEO_PIXEL_MASK_OFF;
}

static const char *config_menu_video_ghosting_config(uint8_t strength)
{
    switch (appletini_video_ghosting_clamp(strength)) {
    case APPLETINI_VIDEO_GHOSTING_LIGHT:
        return "LIGHT";
    case APPLETINI_VIDEO_GHOSTING_MEDIUM:
        return "MEDIUM";
    case APPLETINI_VIDEO_GHOSTING_STRONG:
        return "STRONG";
    case APPLETINI_VIDEO_GHOSTING_OFF:
    default:
        return "OFF";
    }
}

static uint8_t config_menu_scanlines_text(const char *value)
{
    if (value == NULL) {
        return APPLETINI_SCANLINES_OFF;
    }
    if (config_menu_str_ieq(value, "light") != 0U) {
        return APPLETINI_SCANLINES_LIGHT;
    }
    if (config_menu_str_ieq(value, "medium") != 0U) {
        return APPLETINI_SCANLINES_MEDIUM;
    }
    if (config_menu_str_ieq(value, "strong") != 0U) {
        return APPLETINI_SCANLINES_STRONG;
    }
    return APPLETINI_SCANLINES_OFF;
}

static uint8_t config_menu_video_ghosting_text(const char *value)
{
    if (value == NULL) {
        return APPLETINI_VIDEO_GHOSTING_OFF;
    }
    if (config_menu_str_ieq(value, "light") != 0U) {
        return APPLETINI_VIDEO_GHOSTING_LIGHT;
    }
    if (config_menu_str_ieq(value, "medium") != 0U) {
        return APPLETINI_VIDEO_GHOSTING_MEDIUM;
    }
    if (config_menu_str_ieq(value, "strong") != 0U) {
        return APPLETINI_VIDEO_GHOSTING_STRONG;
    }
    return APPLETINI_VIDEO_GHOSTING_OFF;
}

static const char *config_menu_video_blur_config(uint8_t strength)
{
    switch (appletini_video_blur_clamp(strength)) {
    case APPLETINI_VIDEO_BLUR_LIGHT:
        return "LIGHT";
    case APPLETINI_VIDEO_BLUR_MEDIUM:
        return "MEDIUM";
    case APPLETINI_VIDEO_BLUR_STRONG:
        return "STRONG";
    case APPLETINI_VIDEO_BLUR_OFF:
    default:
        return "OFF";
    }
}

static uint8_t config_menu_video_blur_text(const char *value)
{
    if (value == NULL) {
        return APPLETINI_VIDEO_BLUR_OFF;
    }
    if (config_menu_str_ieq(value, "light") != 0U) {
        return APPLETINI_VIDEO_BLUR_LIGHT;
    }
    if (config_menu_str_ieq(value, "medium") != 0U) {
        return APPLETINI_VIDEO_BLUR_MEDIUM;
    }
    if (config_menu_str_ieq(value, "strong") != 0U) {
        return APPLETINI_VIDEO_BLUR_STRONG;
    }
    return APPLETINI_VIDEO_BLUR_OFF;
}

static const char *config_menu_video_glow_config(uint8_t strength)
{
    switch (appletini_video_glow_clamp(strength)) {
    case APPLETINI_VIDEO_GLOW_LIGHT:
        return "LIGHT";
    case APPLETINI_VIDEO_GLOW_MEDIUM:
        return "MEDIUM";
    case APPLETINI_VIDEO_GLOW_STRONG:
        return "STRONG";
    case APPLETINI_VIDEO_GLOW_OFF:
    default:
        return "OFF";
    }
}

static uint8_t config_menu_video_glow_text(const char *value)
{
    if (value == NULL) {
        return APPLETINI_VIDEO_GLOW_OFF;
    }
    if (config_menu_str_ieq(value, "light") != 0U) {
        return APPLETINI_VIDEO_GLOW_LIGHT;
    }
    if (config_menu_str_ieq(value, "medium") != 0U) {
        return APPLETINI_VIDEO_GLOW_MEDIUM;
    }
    if (config_menu_str_ieq(value, "strong") != 0U) {
        return APPLETINI_VIDEO_GLOW_STRONG;
    }
    return APPLETINI_VIDEO_GLOW_OFF;
}

static const char *config_menu_video_dot_bleed_config(uint8_t level)
{
    switch (appletini_video_dot_bleed_clamp(level)) {
    case APPLETINI_VIDEO_DOT_BLEED_OFF:
        return "OFF";
    case APPLETINI_VIDEO_DOT_BLEED_MEDIUM:
        return "MEDIUM";
    case APPLETINI_VIDEO_DOT_BLEED_STRONG:
        return "STRONG";
    case APPLETINI_VIDEO_DOT_BLEED_LIGHT:
    default:
        return "LIGHT";
    }
}

static uint8_t config_menu_video_dot_bleed_text(const char *value)
{
    if (value == NULL) {
        return CONFIG_DEFAULT_VIDEO_DOT_BLEED;
    }
    if (config_menu_str_ieq(value, "off") != 0U) {
        return APPLETINI_VIDEO_DOT_BLEED_OFF;
    }
    if (config_menu_str_ieq(value, "medium") != 0U) {
        return APPLETINI_VIDEO_DOT_BLEED_MEDIUM;
    }
    if (config_menu_str_ieq(value, "strong") != 0U) {
        return APPLETINI_VIDEO_DOT_BLEED_STRONG;
    }
    return APPLETINI_VIDEO_DOT_BLEED_LIGHT;
}

static char config_menu_ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static char config_menu_ascii_upper(char c)
{
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static uint8_t config_menu_str_ieq(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return 0U;
    }
    while (*a != '\0' && *b != '\0') {
        if (config_menu_ascii_lower(*a) != config_menu_ascii_lower(*b)) {
            return 0U;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1U : 0U;
}

static uint8_t config_menu_str_starts_ieq(const char *text, const char *prefix)
{
    if (text == NULL || prefix == NULL) {
        return 0U;
    }
    while (*prefix != '\0') {
        if (*text == '\0' ||
            config_menu_ascii_lower(*text) != config_menu_ascii_lower(*prefix)) {
            return 0U;
        }
        text++;
        prefix++;
    }
    return 1U;
}

static void config_menu_ascii_lower_in_place(char *text)
{
    if (text == NULL) {
        return;
    }
    while (*text != '\0') {
        *text = config_menu_ascii_lower(*text);
        text++;
    }
}

static uint8_t config_menu_is_space(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n') ? 1U : 0U;
}

static char *config_menu_trim(char *text)
{
    char *end;

    if (text == NULL) {
        return NULL;
    }
    if ((uint8_t)text[0] == 0xEFU &&
        (uint8_t)text[1] == 0xBBU &&
        (uint8_t)text[2] == 0xBFU) {
        text += 3;
    }
    while (config_menu_is_space(*text) != 0U) {
        text++;
    }
    end = text + strlen(text);
    while (end > text && config_menu_is_space(end[-1]) != 0U) {
        end--;
    }
    *end = '\0';
    return text;
}

static char *config_menu_parse_config_line(char *line, char **out_value)
{
    char *hash;
    char *eq;
    char *key;
    char *value;

    if (out_value != NULL) {
        *out_value = NULL;
    }
    if (line == NULL || out_value == NULL) {
        return NULL;
    }

    /* Split key from value at the FIRST '='. A '#' is a comment only when
     * it appears before the '=' (a commented-out line) or on a line with
     * no '=' at all. A '#' inside the VALUE is handled per-value below:
     * quoted values are literal (so file paths may contain '#', spaces,
     * and every other allowed filename character), unquoted values keep
     * the legacy trailing-comment + trim behaviour. */
    eq = strchr(line, '=');
    hash = strchr(line, '#');
    if (eq == NULL || (hash != NULL && hash < eq)) {
        return NULL;
    }

    *eq = '\0';
    key = config_menu_trim(line);
    if (key == NULL || key[0] == '\0') {
        return NULL;
    }

    value = eq + 1;
    while (config_menu_is_space(*value) != 0U) {
        value++;
    }
    if (*value == '"') {
        /* Quoted value: literal up to the closing quote. FAT/exFAT
         * filenames cannot contain '"', so the delimiter is unambiguous
         * and needs no escaping. Anything after the closing quote (e.g. a
         * trailing comment) is ignored. */
        char *close;
        value++;
        close = strchr(value, '"');
        if (close != NULL) {
            *close = '\0';
        }
    } else {
        /* Legacy unquoted value: '#' starts a trailing comment; trim. */
        char *vhash = strchr(value, '#');
        if (vhash != NULL) {
            *vhash = '\0';
        }
        value = config_menu_trim(value);
    }
    if (value == NULL) {
        return NULL;
    }

    config_menu_ascii_lower_in_place(key);
    *out_value = value;
    return key;
}

/* Quote a stored path as a config value so '#', spaces, and every other
 * allowed filename character round-trip through save/load. FAT/exFAT paths
 * never contain '"', so no escaping is needed. An empty path becomes "".
 * Returns dst. (The FIRMWARE sentinel for bezel/video-ROM is handled at the
 * call site: empty there means "built in", not an empty path.) */
static const char *config_menu_quote_path(const char *path,
                                          char *dst, size_t dst_len)
{
    (void)snprintf(dst, dst_len, "\"%s\"", (path != NULL) ? path : "");
    return dst;
}

static char config_menu_path_eq_char(char c)
{
    if (c == '\\') {
        c = '/';
    }
    return config_menu_ascii_lower(c);
}

static uint8_t config_menu_path_ieq(const char *a, const char *b)
{
    if (a == NULL || b == NULL || a[0] == '\0' || b[0] == '\0') {
        return 0U;
    }
    while (*a != '\0' && *b != '\0') {
        if (config_menu_path_eq_char(*a) != config_menu_path_eq_char(*b)) {
            return 0U;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0') ? 1U : 0U;
}

static uint8_t config_menu_smartport_path_in_use(const config_menu_t *menu,
                                                 uint8_t device,
                                                 const char *path)
{
    uint8_t i;

    if (menu == NULL || path == NULL || path[0] == '\0') {
        return 0U;
    }
    for (i = 0U; i < SMARTPORT_DEVICE_COUNT; ++i) {
        if (i != (uint8_t)(device - 1U) &&
            menu->smartport_slots[i] != 0U &&
            config_menu_path_ieq(path, menu->smartport_disk_paths[i]) != 0U) {
            return 1U;
        }
    }
    return 0U;
}

static uint8_t config_menu_disk2_path_in_use(const config_menu_t *menu,
                                             uint8_t drive,
                                             const char *path)
{
    uint8_t other;

    if (menu == NULL || drive >= 2U || path == NULL || path[0] == '\0') {
        return 0U;
    }
    other = (uint8_t)(drive ^ 1U);
    return (menu->disk2_disk_paths[other][0] != '\0' &&
            config_menu_path_ieq(path, menu->disk2_disk_paths[other]) != 0U) ?
        1U : 0U;
}

const char *config_menu_basename(const char *path)
{
    const char *name = path;

    if (path == NULL) {
        return "";
    }
    while (*path != '\0') {
        if (*path == '/' || *path == '\\' || *path == ':') {
            name = path + 1;
        }
        path++;
    }
    return name;
}

static uint8_t config_menu_has_smartport_ext(const char *name)
{
    const char *dot = NULL;

    if (name == NULL) {
        return 0U;
    }
    while (*name != '\0') {
        if (*name == '.') {
            dot = name;
        }
        name++;
    }
    if (dot == NULL) {
        return 0U;
    }
    return (config_menu_str_ieq(dot, ".hdv") != 0U ||
            config_menu_str_ieq(dot, ".2mg") != 0U ||
            config_menu_str_ieq(dot, ".2img") != 0U ||
            config_menu_str_ieq(dot, ".po") != 0U) ? 1U : 0U;
}

static uint8_t config_menu_has_disk2_ext(const char *name, FSIZE_t size)
{
    const char *dot = NULL;
    uint8_t sector_size_valid;
    uint8_t nib_size_valid;

    if (name == NULL) {
        return 0U;
    }
    while (*name != '\0') {
        if (*name == '.') {
            dot = name;
        }
        name++;
    }
    if (dot == NULL) {
        return 0U;
    }
    sector_size_valid =
        ((size >= (FSIZE_t)((CONFIG_DISK2_STANDARD_TRACKS + 1U) *
                            CONFIG_DISK2_STANDARD_TRACK_BYTES) &&
          size <= (FSIZE_t)(CONFIG_DISK2_MAX_TRACKS *
                            CONFIG_DISK2_STANDARD_TRACK_BYTES) &&
          ((size - (FSIZE_t)(CONFIG_DISK2_STANDARD_TRACKS *
                             CONFIG_DISK2_STANDARD_TRACK_BYTES)) %
           CONFIG_DISK2_STANDARD_TRACK_BYTES) == 0U) ||
         (size >= 143105U && size <= 143364U) ||
         size == 143403U || size == 143488U) ? 1U : 0U;
    nib_size_valid =
        (size >= (FSIZE_t)(CONFIG_DISK2_STANDARD_TRACKS *
                           CONFIG_DISK2_NIB_TRACK_BYTES) &&
         size <= (FSIZE_t)(CONFIG_DISK2_MAX_TRACKS *
                           CONFIG_DISK2_NIB_TRACK_BYTES) &&
         (size % CONFIG_DISK2_NIB_TRACK_BYTES) == 0U) ? 1U : 0U;
    return ((config_menu_str_ieq(dot, ".woz") != 0U && size >= 12U) ||
            (config_menu_str_ieq(dot, ".nib") != 0U && nib_size_valid != 0U) ||
            ((config_menu_str_ieq(dot, ".dsk") != 0U ||
              config_menu_str_ieq(dot, ".do") != 0U ||
              config_menu_str_ieq(dot, ".po") != 0U) &&
             sector_size_valid != 0U) ||
            ((config_menu_str_ieq(dot, ".2mg") != 0U ||
              config_menu_str_ieq(dot, ".2img") != 0U) &&
             size >= CONFIG_DISK2_2MG_HEADER_BYTES)) ? 1U : 0U;
}

static uint8_t config_menu_has_png_ext(const char *name)
{
    const char *dot = NULL;

    if (name == NULL) {
        return 0U;
    }
    while (*name != '\0') {
        if (*name == '.') {
            dot = name;
        }
        name++;
    }
    return (dot != NULL && config_menu_str_ieq(dot, ".png") != 0U) ? 1U : 0U;
}

static uint8_t config_menu_has_txt_ext(const char *name)
{
    const char *dot = (name != NULL) ? strrchr(name, '.') : NULL;

    return (dot != NULL && config_menu_str_ieq(dot, ".txt") != 0U) ? 1U : 0U;
}

static uint8_t config_menu_is_video_rom_file(const char *name, FSIZE_t size)
{
    /* //e video character ROMs are exactly 4 KB (2732) or 8 KB (dual-charset).
     * Match by size so any dump shows regardless of extension (.rom, .bin, or
     * none) -- this is also exactly what config_menu_apply_video_rom accepts. */
    (void)name;
    return (size == 4096U || size == 8192U) ? 1U : 0U;
}

static void config_menu_copy_text(char *dst, size_t dst_len, const char *src)
{
    if (dst == NULL || dst_len == 0U) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_len, "%s", src);
}

static void config_menu_default_smartport_path(uint8_t device, char *dst, size_t dst_len)
{
    if (dst == NULL || dst_len == 0U) {
        return;
    }
    if (device == 0U || device > SMARTPORT_DEVICE_COUNT) {
        dst[0] = '\0';
        return;
    }
    (void)snprintf(dst, dst_len, "0:/DISK%u.hdv", (unsigned)device);
}

uint8_t config_menu_pan_clamp(uint32_t pan)
{
    return (pan > 15U) ? 15U : (uint8_t)pan;
}

static uint8_t config_menu_disk2_sound_volume_clamp(uint32_t volume)
{
    return (volume > CONFIG_MAX_DISK2_SOUND_VOLUME) ?
        CONFIG_MAX_DISK2_SOUND_VOLUME : (uint8_t)volume;
}

static uint8_t config_menu_mouse_sensitivity_clamp(uint32_t sensitivity)
{
    if (sensitivity < MOUSE_SENSITIVITY_MIN) {
        return MOUSE_SENSITIVITY_MIN;
    }
    if (sensitivity > MOUSE_SENSITIVITY_MAX) {
        return MOUSE_SENSITIVITY_MAX;
    }
    return (uint8_t)sensitivity;
}

static uint32_t config_menu_mouse_sensitivity_index(uint8_t sensitivity)
{
    uint32_t best_index = 0U;
    uint32_t best_distance = 0xFFFFFFFFU;

    for (uint32_t i = 0U; i < MOUSE_SENSITIVITY_STEP_COUNT; ++i) {
        const uint32_t step = k_mouse_sensitivity_steps[i];
        const uint32_t distance = (sensitivity > step) ?
            ((uint32_t)sensitivity - step) : (step - (uint32_t)sensitivity);

        if (distance < best_distance) {
            best_distance = distance;
            best_index = i;
        }
    }

    return best_index;
}

static uint8_t config_menu_path_is_root(const char *path)
{
    return (path == NULL ||
            path[0] == '\0' ||
            strcmp(path, "0:") == 0 ||
            strcmp(path, "0:/") == 0) ? 1U : 0U;
}

static uint8_t config_menu_join_path(const char *dir,
                                     const char *name,
                                     char *out,
                                     size_t out_len)
{
    int len;
    size_t dir_len;

    if (name == NULL || out == NULL || out_len == 0U) {
        return 0U;
    }
    if (dir == NULL || dir[0] == '\0') {
        dir = "0:/";
    }

    dir_len = strlen(dir);
    if (dir_len == 0U || dir[dir_len - 1U] == '/' || dir[dir_len - 1U] == '\\') {
        len = snprintf(out, out_len, "%s%s", dir, name);
    } else {
        len = snprintf(out, out_len, "%s/%s", dir, name);
    }
    return (len > 0 && len < (int)out_len) ? 1U : 0U;
}

static void config_menu_parent_path(const char *path, char *out, size_t out_len)
{
    char tmp[CONFIG_MENU_PATH_LEN];
    size_t len;

    if (out == NULL || out_len == 0U) {
        return;
    }
    if (config_menu_path_is_root(path) != 0U) {
        config_menu_copy_text(out, out_len, "0:/");
        return;
    }

    config_menu_copy_text(tmp, sizeof(tmp), path);
    len = strlen(tmp);
    while (len > 3U && (tmp[len - 1U] == '/' || tmp[len - 1U] == '\\')) {
        tmp[--len] = '\0';
    }
    while (len > 3U && tmp[len - 1U] != '/' && tmp[len - 1U] != '\\') {
        len--;
    }
    if (len <= 3U) {
        config_menu_copy_text(out, out_len, "0:/");
    } else {
        tmp[len - 1U] = '\0';
        config_menu_copy_text(out, out_len, tmp);
    }
}

FRESULT config_menu_mount_sd(void)
{
    return sd_volume_mount();
}

static FRESULT config_menu_open_path(FIL *file, const char *path, BYTE mode)
{
    FRESULT fr;

    if (file == NULL || path == NULL || path[0] == '\0') {
        return FR_INVALID_OBJECT;
    }

    if (!sd_volume_local()) return FR_LOCKED;
    fr = f_open(file, path, mode);
    if (fr != FR_NOT_ENABLED) {
        return fr;
    }

    fr = config_menu_mount_sd();
    if (fr != FR_OK) {
        return fr;
    }

    return f_open(file, path, mode);
}

/* Global and profile settings share the same leaf name. Changing the
 * extension keeps the temporary and backup paths within the same limit. */
static int config_menu_cfg_sibling(const char *path, char *out, const char *ext)
{
    size_t len = strlen(path);
    if (len < 4 || len >= CONFIG_MENU_PATH_LEN || strcmp(path + len - 4, ".txt"))
        return 0;
    memcpy(out, path, len - 3);
    memcpy(out + len - 3, ext, 4);
    return 1;
}

static FRESULT config_menu_recover_cfg(const char *path)
{
    FILINFO info;
    char backup[CONFIG_MENU_PATH_LEN];
    if (!sd_volume_local()) return FR_LOCKED;
    FRESULT fr = f_stat(path, &info);
    if (fr != FR_NO_FILE) return fr;
    if (!config_menu_cfg_sibling(path, backup, "bak")) return FR_INVALID_NAME;
    return f_rename(backup, path);
}

static FRESULT config_menu_replace_cfg(const char *path, const char *buffer, UINT len)
{
    char temp[CONFIG_MENU_PATH_LEN], backup[CONFIG_MENU_PATH_LEN];
    FIL file;
    FILINFO info;
    UINT written = 0;
    if (!config_menu_cfg_sibling(path, temp, "tmp") ||
        !config_menu_cfg_sibling(path, backup, "bak")) return FR_INVALID_NAME;
    FRESULT fr = config_menu_open_path(&file, temp, FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) return fr;
    fr = f_write(&file, buffer, len, &written);
    if (fr == FR_OK && written != len) fr = FR_DISK_ERR;
    if (fr == FR_OK) fr = f_sync(&file);
    FRESULT close_fr = f_close(&file);
    if (fr == FR_OK) fr = close_fr;
    if (fr != FR_OK) goto failed;

    fr = f_stat(path, &info);
    int moved = fr == FR_OK;
    if (moved) {
        fr = f_unlink(backup);
        if (fr != FR_OK && fr != FR_NO_FILE) goto failed;
        fr = f_rename(path, backup);
        if (fr != FR_OK) goto failed;
    } else if (fr != FR_NO_FILE) {
        goto failed;
    }
    fr = f_rename(temp, path);
    if (fr == FR_OK) return FR_OK;
    if (moved) (void)f_rename(backup, path);
failed:
    (void)f_unlink(temp);
    return fr;
}

static FRESULT config_menu_open_cfg(FIL *file, BYTE mode)
{
    FRESULT fr = config_menu_open_path(file, APPLETINI_CFG_PATH, mode);
    if (fr == FR_NO_FILE && (mode & FA_READ)) {
        fr = config_menu_recover_cfg(APPLETINI_CFG_PATH);
        if (fr == FR_OK) return config_menu_open_path(file, APPLETINI_CFG_PATH, mode);
    }
    return fr;
}

const char *config_menu_boot_timeout_text(uint8_t mode)
{
    switch (mode) {
    case CONFIG_BOOT_TIMEOUT_3S:
        return "3 seconds";
    case CONFIG_BOOT_TIMEOUT_5S:
        return "5 seconds";
    case CONFIG_BOOT_TIMEOUT_OPEN_MENU:
        return "Always show menu";
    case CONFIG_BOOT_TIMEOUT_UNLIMITED:
    default:
        return "Unlimited";
    }
}

const char *config_menu_boot_device_text(uint8_t device)
{
    switch (device) {
    case CONFIG_BOOT_DEVICE_DISK2:
        return "Disk II";
    case CONFIG_BOOT_DEVICE_SMARTPORT:
    default:
        return "SmartPort";
    }
}

const char *config_menu_onee_mode_text(const config_menu_t *menu)
{
    if (menu == NULL) {
        return "LOCKED";
    }

    switch (menu->onee_mode_state) {
    case CONFIG_MENU_ONEE_MODE_OFF:
        return "OFF";
    case CONFIG_MENU_ONEE_MODE_RUNNING:
        return "RUNNING";
    case CONFIG_MENU_ONEE_MODE_LOCKED:
    default:
        return "LOCKED";
    }
}

uint8_t config_menu_onee_fixed_bindings_active(const config_menu_t *menu)
{
    if (menu == NULL) {
        return 0U;
    }

    return onee_usb_fixed_mode_active(menu->onee_mode_status);
}

const char *config_menu_onee_video_standard_text(const config_menu_t *menu)
{
    uint8_t active_50hz;

    if (menu == NULL) {
        return "NTSC";
    }

    active_50hz = menu->onee_video_50hz;
    if (menu->platform.get_onee_video_active_50hz != NULL) {
        active_50hz =
            menu->platform.get_onee_video_active_50hz(menu->platform.ctx) != 0U;
    }

    if (active_50hz != menu->onee_video_50hz) {
        return (menu->onee_video_50hz != 0U) ?
            "PAL (pending reset)" : "NTSC (pending reset)";
    }
    return (menu->onee_video_50hz != 0U) ? "PAL" : "NTSC";
}

static void config_menu_set_onee_video_standard_status(config_menu_t *menu)
{
    const char *standard;

    if (menu == NULL) {
        return;
    }
    standard = (menu->onee_video_50hz != 0U) ? "PAL" : "NTSC";
    if (menu->platform.get_onee_video_active_50hz != NULL &&
        ((menu->platform.get_onee_video_active_50hz(menu->platform.ctx) != 0U) ?
             1U : 0U) != menu->onee_video_50hz) {
        char text[CONFIG_MENU_STATUS_LEN];
        (void)snprintf(text,
                       sizeof(text),
                       "ONE//e %s SAVED - NEXT VIRTUAL RESET OR RESTART",
                       standard);
        config_menu_set_status(menu, 0U, text);
    } else {
        char text[CONFIG_MENU_STATUS_LEN];
        (void)snprintf(text, sizeof(text), "ONE//e %s ACTIVE", standard);
        config_menu_set_status(menu, 0U, text);
    }
}

static void config_menu_toggle_onee_video_standard(config_menu_t *menu)
{
    if (menu == NULL ||
        config_menu_onee_fixed_bindings_active(menu) == 0U) {
        return;
    }

    menu->onee_video_50hz =
        (menu->onee_video_50hz != 0U) ? 0U : 1U;
    if (menu->platform.set_onee_video_50hz != NULL) {
        menu->platform.set_onee_video_50hz(menu->platform.ctx,
                                           menu->onee_video_50hz);
    }
    if (config_menu_save_settings_to_path(
            menu, APPLETINI_CFG_PATH, NULL) != 0U) {
        config_menu_set_onee_video_standard_status(menu);
    }
}

static uint8_t config_menu_usb_binding_source_valid(usb_hid_menu_source_t source)
{
    for (uint32_t i = 0U;
         i < (sizeof(k_usb_binding_source_order) /
              sizeof(k_usb_binding_source_order[0]));
         ++i) {
        if (k_usb_binding_source_order[i] == source) {
            return 1U;
        }
    }
    return (uint8_t)(usb_hid_menu_source_is_keyboard(source) ||
                     usb_hid_menu_source_is_gamepad(source));
}

static uint8_t config_menu_usb_binding_mouse_button_source_valid(
    usb_hid_menu_source_t source)
{
    for (uint32_t i = 0U;
         i < (sizeof(k_usb_binding_button_source_order) /
              sizeof(k_usb_binding_button_source_order[0]));
         ++i) {
        if (k_usb_binding_button_source_order[i] == source) {
            return 1U;
        }
    }
    return 0U;
}

static uint8_t config_menu_usb_binding_ok_source_valid(usb_hid_menu_source_t source)
{
    return (config_menu_usb_binding_mouse_button_source_valid(source) != 0U ||
            usb_hid_menu_source_is_keyboard(source) != 0U ||
            usb_hid_menu_source_is_gamepad(source) != 0U) ? 1U : 0U;
}

static uint8_t config_menu_usb_binding_action_is_button(uint32_t action)
{
    return (action == CONFIG_MENU_USB_BIND_ACTION_OK ||
            action == CONFIG_MENU_USB_BIND_ACTION_BACK) ? 1U : 0U;
}

static uint8_t config_menu_usb_binding_action_is_screenshot(uint32_t action)
{
    return (action == CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_A2 ||
            action == CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_1080P) ? 1U : 0U;
}

static uint8_t config_menu_usb_binding_action_is_vtw(uint32_t action)
{
    return (action >= CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_TOGGLE &&
            action <= CONFIG_MENU_USB_BIND_ACTION_VTW_SLUG_TOGGLE) ? 1U : 0U;
}

static uint8_t config_menu_usb_binding_source_valid_for_action(
    uint32_t action,
    usb_hid_menu_source_t source)
{
    /* Global actions accept a dedicated key or controller button. */
    if (config_menu_usb_binding_action_is_screenshot(action) != 0U ||
        config_menu_usb_binding_action_is_vtw(action) != 0U) {
        return (source == USB_HID_MENU_SOURCE_NONE ||
                usb_hid_menu_source_is_keyboard(source) != 0U ||
            usb_hid_menu_source_is_gamepad(source) != 0U) ? 1U : 0U;
    }

    return config_menu_usb_binding_source_valid(source);
}

static usb_hid_menu_source_t config_menu_usb_binding_source_clamp_for_action(
    uint32_t action,
    uint32_t source)
{
    return config_menu_usb_binding_source_valid_for_action(action, source) ?
        source : USB_HID_MENU_SOURCE_NONE;
}

static void config_menu_usb_bindings_set_defaults(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }

    for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
        menu->usb_menu_bindings[i] = k_usb_binding_defaults[i];
    }
    menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
}

static void config_menu_assign_usb_binding(config_menu_t *menu,
                                           uint32_t action,
                                           usb_hid_menu_source_t source)
{
    if (menu == NULL || action >= CONFIG_MENU_USB_BIND_ACTION_COUNT) {
        return;
    }

    source = config_menu_usb_binding_source_clamp_for_action(action, source);
    if (config_menu_usb_binding_action_is_button(action) != 0U &&
        config_menu_usb_binding_ok_source_valid(source) == 0U) {
        source = k_usb_binding_defaults[action];
    }

    if (source != USB_HID_MENU_SOURCE_NONE) {
        for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
            if (i != action && menu->usb_menu_bindings[i] == source) {
                menu->usb_menu_bindings[i] = USB_HID_MENU_SOURCE_NONE;
            }
        }
    }
    menu->usb_menu_bindings[action] = source;
}

static void config_menu_usb_bindings_coerce(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }

    for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
        menu->usb_menu_bindings[i] =
            config_menu_usb_binding_source_clamp_for_action(
                i,
                menu->usb_menu_bindings[i]);
    }
    for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
        if (config_menu_usb_binding_action_is_button(i) != 0U &&
            config_menu_usb_binding_ok_source_valid(menu->usb_menu_bindings[i]) == 0U) {
            menu->usb_menu_bindings[i] = k_usb_binding_defaults[i];
        }
    }
}

static const char *config_menu_usb_key_usage_config(uint8_t usage)
{
    static char text[16];

    if (usage >= CONFIG_USB_KEY_USAGE_A &&
        usage < (CONFIG_USB_KEY_USAGE_A + 26U)) {
        text[0] = (char)('A' + (usage - CONFIG_USB_KEY_USAGE_A));
        text[1] = '\0';
        return text;
    }
    if (usage >= CONFIG_USB_KEY_USAGE_1 &&
        usage <= CONFIG_USB_KEY_USAGE_0) {
        text[0] = (usage == CONFIG_USB_KEY_USAGE_0) ?
            '0' : (char)('1' + (usage - CONFIG_USB_KEY_USAGE_1));
        text[1] = '\0';
        return text;
    }
    if (usage >= CONFIG_USB_KEY_USAGE_F1 &&
        usage <= CONFIG_USB_KEY_USAGE_F12) {
        (void)snprintf(text,
                       sizeof(text),
                       "F%u",
                       (unsigned)(usage - CONFIG_USB_KEY_USAGE_F1 + 1U));
        return text;
    }
    if (usage >= CONFIG_USB_KEY_USAGE_F13 &&
        usage <= CONFIG_USB_KEY_USAGE_F24) {
        (void)snprintf(text,
                       sizeof(text),
                       "F%u",
                       (unsigned)(usage - CONFIG_USB_KEY_USAGE_F13 + 13U));
        return text;
    }

    switch (usage) {
    case CONFIG_USB_KEY_USAGE_ENTER:
        return "ENTER";
    case CONFIG_USB_KEY_USAGE_ESCAPE:
        return "ESC";
    case CONFIG_USB_KEY_USAGE_BACKSPACE:
        return "BACKSPACE";
    case CONFIG_USB_KEY_USAGE_TAB:
        return "TAB";
    case CONFIG_USB_KEY_USAGE_SPACE:
        return "SPACE";
    case CONFIG_USB_KEY_USAGE_PRINTSCN:
        return "PRINTSCREEN";
    default:
        (void)snprintf(text, sizeof(text), "0X%02X", (unsigned)usage);
        return text;
    }
}

static const char *config_menu_usb_binding_source_config(
    usb_hid_menu_source_t source)
{
    static char text[24];

    if (usb_hid_menu_source_is_control(source)) {
        (void)snprintf(text, sizeof(text), "HID.%08lX", (unsigned long)source);
        return text;
    }
    if (usb_hid_menu_source_is_gamepad(source) != 0U) {
        (void)snprintf(text, sizeof(text), "GAMEPAD.BUTTON%u",
                       (unsigned)(source - USB_HID_MENU_SOURCE_GAMEPAD_BASE + 1U));
        return text;
    }
    switch (source) {
    case USB_HID_MENU_SOURCE_NONE:
        return "NONE";
    case USB_HID_MENU_ACTION_LEFT:
        return "MOUSE.LEFT";
    case USB_HID_MENU_ACTION_RIGHT:
        return "MOUSE.RIGHT";
    case USB_HID_MENU_ACTION_SELECT:
        return "MOUSE.MIDDLE";
    case USB_HID_MENU_ACTION_ITEM_DOWN:
        return "MOUSE.BUTTON4";
    case USB_HID_MENU_ACTION_ITEM_UP:
        return "MOUSE.BUTTON5";
    case USB_HID_MENU_ACTION_PREV_TAB:
        return "WHEEL.UP";
    case USB_HID_MENU_ACTION_NEXT_TAB:
        return "WHEEL.DOWN";
    default:
        if (usb_hid_menu_source_is_keyboard(source) != 0U) {
            (void)snprintf(
                text,
                sizeof(text),
                "KEY.%s",
                config_menu_usb_key_usage_config(
                    (uint8_t)(source & USB_HID_MENU_SOURCE_KEY_MASK)));
            return text;
        }
        return "NONE";
    }
}

static uint8_t config_menu_usb_key_usage_value(const char *value,
                                               uint8_t *out_usage)
{
    const char *key;
    unsigned long numeric;

    if (value == NULL || out_usage == NULL) {
        return 0U;
    }
    key = value;
    if (config_menu_str_starts_ieq(key, "key.") == 0U) {
        return 0U;
    }
    key += 4;

    if (key[0] != '\0' && key[1] == '\0') {
        const char c = config_menu_ascii_upper(key[0]);
        if (c >= 'A' && c <= 'Z') {
            *out_usage = (uint8_t)(CONFIG_USB_KEY_USAGE_A + (uint8_t)(c - 'A'));
            return 1U;
        }
        if (c >= '1' && c <= '9') {
            *out_usage = (uint8_t)(CONFIG_USB_KEY_USAGE_1 + (uint8_t)(c - '1'));
            return 1U;
        }
        if (c == '0') {
            *out_usage = CONFIG_USB_KEY_USAGE_0;
            return 1U;
        }
    }

    if (config_menu_ascii_upper(key[0]) == 'F' &&
        key[1] >= '0' && key[1] <= '9') {
        numeric = strtoul(key + 1, NULL, 10);
        if (numeric >= 1UL && numeric <= 12UL) {
            *out_usage =
                (uint8_t)(CONFIG_USB_KEY_USAGE_F1 + (uint8_t)(numeric - 1UL));
            return 1U;
        }
        if (numeric >= 13UL && numeric <= 24UL) {
            *out_usage =
                (uint8_t)(CONFIG_USB_KEY_USAGE_F13 + (uint8_t)(numeric - 13UL));
            return 1U;
        }
    }

    if (config_menu_str_ieq(key, "enter") != 0U) {
        *out_usage = CONFIG_USB_KEY_USAGE_ENTER;
        return 1U;
    }
    if (config_menu_str_ieq(key, "esc") != 0U) {
        *out_usage = CONFIG_USB_KEY_USAGE_ESCAPE;
        return 1U;
    }
    if (config_menu_str_ieq(key, "backspace") != 0U) {
        *out_usage = CONFIG_USB_KEY_USAGE_BACKSPACE;
        return 1U;
    }
    if (config_menu_str_ieq(key, "tab") != 0U) {
        *out_usage = CONFIG_USB_KEY_USAGE_TAB;
        return 1U;
    }
    if (config_menu_str_ieq(key, "space") != 0U) {
        *out_usage = CONFIG_USB_KEY_USAGE_SPACE;
        return 1U;
    }
    if (config_menu_str_ieq(key, "printscreen") != 0U) {
        *out_usage = CONFIG_USB_KEY_USAGE_PRINTSCN;
        return 1U;
    }

    if (key[0] == '0' &&
        (key[1] == 'x' || key[1] == 'X')) {
        numeric = strtoul(key + 2, NULL, 16);
    } else {
        numeric = strtoul(key, NULL, 10);
    }
    if (numeric > 0UL && numeric <= 0xFFUL) {
        *out_usage = (uint8_t)numeric;
        return 1U;
    }

    return 0U;
}

static usb_hid_menu_source_t config_menu_usb_binding_source_value(const char *value)
{
    uint8_t usage = 0U;

    if (value == NULL) {
        return USB_HID_MENU_SOURCE_NONE;
    }
    if (config_menu_str_starts_ieq(value, "hid.")) {
        const char *hex = value + 4;
        if (strlen(hex) != 8U || strspn(hex, "0123456789abcdefABCDEF") != 8U)
            return USB_HID_MENU_SOURCE_NONE;
        usb_hid_menu_source_t source = (usb_hid_menu_source_t)strtoul(hex, NULL, 16);
        return usb_hid_menu_source_is_control(source) ? source : USB_HID_MENU_SOURCE_NONE;
    }
    if (config_menu_str_ieq(value, "none") != 0U) {
        return USB_HID_MENU_SOURCE_NONE;
    }
    if (config_menu_str_ieq(value, "mouse.left") != 0U) {
        return USB_HID_MENU_ACTION_LEFT;
    }
    if (config_menu_str_ieq(value, "mouse.right") != 0U) {
        return USB_HID_MENU_ACTION_RIGHT;
    }
    if (config_menu_str_ieq(value, "mouse.middle") != 0U) {
        return USB_HID_MENU_ACTION_SELECT;
    }
    if (config_menu_str_ieq(value, "mouse.button4") != 0U) {
        return USB_HID_MENU_ACTION_ITEM_DOWN;
    }
    if (config_menu_str_ieq(value, "mouse.button5") != 0U) {
        return USB_HID_MENU_ACTION_ITEM_UP;
    }
    if (config_menu_str_ieq(value, "wheel.up") != 0U) {
        return USB_HID_MENU_ACTION_PREV_TAB;
    }
    if (config_menu_str_ieq(value, "wheel.down") != 0U) {
        return USB_HID_MENU_ACTION_NEXT_TAB;
    }
    if (config_menu_str_starts_ieq(value, "gamepad.button") != 0U) {
        char *end;
        const unsigned long button = strtoul(value + 14, &end, 10);
        if (end != value + 14 && *end == '\0' && button >= 1UL &&
            button <= USB_HID_MENU_SOURCE_GAMEPAD_COUNT) {
            return usb_hid_menu_source_from_gamepad_button((uint8_t)(button - 1UL));
        }
        return USB_HID_MENU_SOURCE_NONE;
    }
    if (config_menu_usb_key_usage_value(value, &usage) != 0U) {
        return CONFIG_USB_KEY_SOURCE(usage);
    }
    return USB_HID_MENU_SOURCE_NONE;
}

static uint8_t config_menu_vtw_key_valid(usb_hid_menu_source_t source)
{
    /* Only keyboard-page usages have a reliable held/released state here.
     * Keep Num Lock available even on a keypad with no dedicated arrows. */
    return source >= CONFIG_USB_KEY_SOURCE(0x04U) &&
           source <= CONFIG_USB_KEY_SOURCE(0xE7U) &&
           source != CONFIG_USB_KEY_SOURCE(0x53U);
}

static uint8_t config_menu_parse_usb_binding(config_menu_t *menu,
                                             const char *key,
                                             const char *value)
{
    if (menu == NULL || key == NULL || value == NULL) {
        return 0U;
    }

    for (uint32_t i = 0U; i < VTW_KEY_COUNT; ++i) {
        if (strcmp(key, k_vtw_key_names[i]) == 0) {
            usb_hid_menu_source_t source = config_menu_usb_binding_source_value(value);
            if (config_menu_vtw_key_valid(source)) menu->vtw_keys[i] = (uint8_t)source;
            return 1U;
        }
    }

    for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
        if (strcmp(key, k_usb_binding_config_keys[i]) == 0) {
            menu->usb_menu_bindings[i] =
                config_menu_usb_binding_source_value(value);
            return 1U;
        }
    }
    return 0U;
}

const char *config_menu_joystick_source_text(uint8_t source)
{
    static const char *const names[] = {
        "Auto", "X", "Y", "Z", "RX", "RY", "RZ", "Off",
        "Slider", "Dial", "Wheel", "Pan"
    };
    return names[source < ONEE_INPUT_JOYSTICK_SOURCE_COUNT ? source : 0U];
}

static unsigned config_menu_joystick_percent(const char *value,
                                              unsigned minimum,
                                              unsigned maximum,
                                              unsigned fallback)
{
    char *end;
    long parsed = strtol(value, &end, 10);
    if (end == value || *end != '\0') {
        return fallback;
    }
    if (parsed < (long)minimum) {
        return minimum;
    }
    return parsed > (long)maximum ? maximum : (unsigned)parsed;
}

static uint8_t config_menu_parse_joystick(config_menu_t *menu,
                                         const char *key,
                                         const char *value)
{
    uint32_t paddle;
    const char *suffix;
    onee_input_joystick_paddle_config_t *config;
    if (!config_menu_parse_indexed_config_key(
            key, "usb.joystick.paddle.", 0U, 3U, &paddle, &suffix)) {
        return 0U;
    }
    config = &menu->joystick_config.paddle[paddle];
    if (strcmp(suffix, ".device") == 0) {
        char *end;
        long device = strtol(value, &end, 10);
        config->device = end != value && *end == '\0' &&
            device >= 1 && device <= (long)ONEE_INPUT_DEVICE_SLOT_COUNT ?
                (uint8_t)device : 0U;
    } else if (strcmp(suffix, ".identity") == 0) {
        (void)usb_controller_identity_parse(value, &config->identity);
    } else if (strcmp(suffix, ".source") == 0) {
        config->source = ONEE_INPUT_JOYSTICK_SOURCE_AUTO;
        for (uint8_t source = 0U; source < ONEE_INPUT_JOYSTICK_SOURCE_COUNT; ++source) {
            if (config_menu_str_ieq(value, config_menu_joystick_source_text(source))) {
                config->source = source;
                break;
            }
        }
    } else if (strcmp(suffix, ".invert") == 0) {
        config->invert = config_menu_bool_text(value);
    } else if (strcmp(suffix, ".sensitivity") == 0) {
        config->sensitivity_percent = (uint16_t)config_menu_joystick_percent(
            value, 25U, 200U, 100U);
    } else if (strcmp(suffix, ".deadzone") == 0) {
        config->deadzone_percent = (uint8_t)config_menu_joystick_percent(
            value, 0U, 50U, 0U);
    }
    return 1U;
}

static void config_menu_joystick_config_line(const config_menu_t *menu,
                                              uint32_t paddle,
                                              char *line, size_t size)
{
    const onee_input_joystick_paddle_config_t *config =
        &menu->joystick_config.paddle[paddle];
    char device[16];
    char identity[USB_CONTROLLER_IDENTITY_TEXT_BYTES];
    (void)usb_controller_identity_format(&config->identity, identity, sizeof(identity));
    if (config->device == 0U) {
        (void)snprintf(device, sizeof(device), "Auto");
    } else {
        (void)snprintf(device, sizeof(device), "%u", (unsigned)config->device);
    }
    (void)snprintf(line, size,
        "usb.joystick.paddle.%u.device=%s\n"
        "usb.joystick.paddle.%u.identity=%s\n"
        "usb.joystick.paddle.%u.source=%s\n"
        "usb.joystick.paddle.%u.invert=%s\n"
        "usb.joystick.paddle.%u.sensitivity=%u\n"
        "usb.joystick.paddle.%u.deadzone=%u\n",
        (unsigned)paddle, device,
        (unsigned)paddle, identity,
        (unsigned)paddle, config_menu_joystick_source_text(config->source),
        (unsigned)paddle, config_menu_on_off(config->invert),
        (unsigned)paddle, (unsigned)config->sensitivity_percent,
        (unsigned)paddle, (unsigned)config->deadzone_percent);
}

const char *config_menu_usb_binding_action_text(const config_menu_t *menu, uint32_t action)
{
    if (action >= CONFIG_MENU_USB_BIND_ACTION_COUNT) {
        return "";
    }
    if (config_menu_physical_iigs(menu)) {
        if (action == CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_TOGGLE) return "GS 2.8MHz";
        if (action == CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_UP) return "GS SPEED+";
        if (action == CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_DOWN) return "GS SPEED-";
    }
    return k_usb_binding_action_text[action];
}

const char *config_menu_usb_binding_source_text(usb_hid_menu_source_t source)
{
    switch (source) {
    case USB_HID_MENU_ACTION_LEFT:
        return "USB L";
    case USB_HID_MENU_ACTION_RIGHT:
        return "USB R";
    case USB_HID_MENU_ACTION_SELECT:
        return "USB Mid";
    case USB_HID_MENU_ACTION_ITEM_DOWN:
        return "USB B4";
    case USB_HID_MENU_ACTION_ITEM_UP:
        return "USB B5";
    case USB_HID_MENU_ACTION_PREV_TAB:
        return "Wheel Up";
    case USB_HID_MENU_ACTION_NEXT_TAB:
        return "Wheel Dn";
    default:
        return usb_hid_menu_source_text(source);
    }
}

uint8_t config_menu_usb_binding_capture_action(const config_menu_t *menu)
{
    if (menu != NULL && menu->keyboard_page_active &&
        menu->usb_binding_capture >= CONFIG_MENU_USB_BIND_ACTION_COUNT &&
        menu->usb_binding_capture < CONFIG_MENU_USB_BIND_ACTION_COUNT + VTW_KEY_COUNT)
        return menu->usb_binding_capture;
    if (menu == NULL ||
        menu->usb_binding_capture >= CONFIG_MENU_USB_BIND_ACTION_COUNT) {
        return CONFIG_MENU_USB_BIND_CAPTURE_NONE;
    }
    return menu->usb_binding_capture;
}

uint8_t config_menu_capture_usb_binding(config_menu_t *menu,
                                        usb_hid_menu_source_t source)
{
    const uint8_t action = config_menu_usb_binding_capture_action(menu);
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL || action == CONFIG_MENU_USB_BIND_CAPTURE_NONE) {
        return 0U;
    }
    if (action >= CONFIG_MENU_USB_BIND_ACTION_COUNT) {
        const uint8_t selected = action - CONFIG_MENU_USB_BIND_ACTION_COUNT;
        if (source == CONFIG_USB_KEY_SOURCE(CONFIG_USB_KEY_USAGE_ESCAPE)) {
            menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
            config_menu_set_status(menu, 0U, "KEY BINDING CANCELLED");
            return 1U;
        }
        if (!config_menu_vtw_key_valid(source)) {
            config_menu_set_status(menu, 1U, "USE A KEYBOARD OR KEYPAD KEY EXCEPT NUM LOCK");
            return 1U;
        }
        /* Swap occupied keys, so each function remains reachable. */
        for (uint8_t i = 0; i < VTW_KEY_COUNT; ++i) {
            if (menu->vtw_keys[i] == (uint8_t)source)
                menu->vtw_keys[i] = menu->vtw_keys[selected];
        }
        menu->vtw_keys[selected] = (uint8_t)source;
        menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
        config_menu_set_status(menu, 0U, "TRANSWARP KEY ASSIGNED");
        config_menu_save_settings(menu);
        return 1U;
    }
    if (menu->usb_bindings_editable == 0U) {
        menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
        config_menu_set_status(menu, 1U, "USB BINDINGS EDITABLE AT BOOT");
        return 1U;
    }
    if (source == USB_HID_MENU_SOURCE_NONE) {
        return 0U;
    }
    if (config_menu_usb_binding_action_is_screenshot(action) != 0U &&
        usb_hid_menu_source_is_keyboard(source) == 0U &&
        usb_hid_menu_source_is_gamepad(source) == 0U) {
        config_menu_set_status(menu, 1U, "USE A KEY OR GAMEPAD BUTTON");
        return 1U;
    }
    if (config_menu_usb_binding_source_valid_for_action(action, source) == 0U) {
        return 0U;
    }
    if (config_menu_usb_binding_action_is_button(action) != 0U &&
        config_menu_usb_binding_ok_source_valid(source) == 0U) {
        (void)snprintf(text,
                       sizeof(text),
                       "%s REQUIRES USB INPUT",
                       config_menu_usb_binding_action_text(menu, action));
        config_menu_set_status(menu, 1U, text);
        return 1U;
    }

    config_menu_assign_usb_binding(menu, action, source);
    menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return 1U;
    (void)snprintf(text,
                   sizeof(text),
                   "USB %s: %s",
                   config_menu_usb_binding_action_text(menu, action),
                   config_menu_usb_binding_source_text(source));
    config_menu_set_status(menu, 0U, text);
    return 1U;
}

ui_key_t config_menu_translate_usb_fixed_action(usb_hid_menu_action_t action)
{
    switch (action) {
    case USB_HID_MENU_ACTION_LEFT: return UI_KEY_LEFT;
    case USB_HID_MENU_ACTION_RIGHT: return UI_KEY_RIGHT;
    case USB_HID_MENU_ACTION_ITEM_UP: return UI_KEY_UP;
    case USB_HID_MENU_ACTION_ITEM_DOWN: return UI_KEY_DOWN;
    case USB_HID_MENU_ACTION_SELECT: return UI_KEY_ENTER;
    case USB_HID_MENU_ACTION_PREV_TAB: return UI_KEY_SHIFT_TAB;
    case USB_HID_MENU_ACTION_NEXT_TAB: return UI_KEY_TAB;
    case USB_HID_MENU_ACTION_BACK: return UI_KEY_BACK;
    case USB_HID_MENU_ACTION_KEYBOARD: return UI_KEY_KEYBOARD;
    default: return UI_KEY_NONE;
    }
}

ui_key_t config_menu_translate_usb_binding_explicit(const config_menu_t *menu,
                                                    usb_hid_menu_source_t source)
{
    if (menu == NULL || source == USB_HID_MENU_SOURCE_NONE ||
        config_menu_usb_binding_source_valid(source) == 0U) {
        return UI_KEY_NONE;
    }
    if (menu->usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_OK] == source) {
        return UI_KEY_ENTER;
    }
    if (menu->usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_BACK] == source) {
        return UI_KEY_BACK;
    }
    for (uint32_t action = 0U; action < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++action) {
        if (menu->usb_menu_bindings[action] == source) {
            return k_usb_binding_keys[action];
        }
    }
    return UI_KEY_NONE;
}

ui_key_t config_menu_translate_usb_binding(const config_menu_t *menu,
                                           usb_hid_menu_source_t source)
{
    if (menu == NULL ||
        source == USB_HID_MENU_SOURCE_NONE ||
        config_menu_usb_binding_source_valid(source) == 0U) {
        return UI_KEY_NONE;
    }

    if (menu->usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_OK] == source) {
        return UI_KEY_ENTER;
    }
    if (menu->usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_BACK] == source) {
        return UI_KEY_BACK;
    }
    for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
        if (menu->usb_menu_bindings[i] == source) {
            return k_usb_binding_keys[i];
        }
    }
    /* Preserve old controller aliases only when no explicit button binding
     * matched. Source IDs for existing mouse and keyboard settings stay stable. */
    if (usb_hid_menu_source_is_gamepad(source) != 0U) {
        const uint32_t button = source - USB_HID_MENU_SOURCE_GAMEPAD_BASE;
        if (button < sizeof(k_usb_binding_button_source_order) /
                         sizeof(k_usb_binding_button_source_order[0])) {
            return config_menu_translate_usb_binding(
                menu, k_usb_binding_button_source_order[button]);
        }
    }
    return UI_KEY_NONE;
}

usb_hid_menu_source_t config_menu_usb_ok_binding_source(const config_menu_t *menu)
{
    usb_hid_menu_source_t source;

    if (menu == NULL) {
        return USB_HID_MENU_ACTION_SELECT;
    }
    source = menu->usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_OK];
    return (config_menu_usb_binding_ok_source_valid(source) != 0U) ?
        source : USB_HID_MENU_ACTION_SELECT;
}

usb_hid_menu_source_t config_menu_usb_open_close_binding_source(const config_menu_t *menu)
{
    return config_menu_usb_ok_binding_source(menu);
}

usb_hid_menu_source_t config_menu_usb_screenshot_a2_binding_source(
    const config_menu_t *menu)
{
    if (menu == NULL) {
        return k_usb_binding_defaults[CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_A2];
    }
    return config_menu_usb_binding_source_clamp_for_action(
        CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_A2,
        menu->usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_A2]);
}

usb_hid_menu_source_t config_menu_usb_screenshot_1080p_binding_source(
    const config_menu_t *menu)
{
    if (menu == NULL) {
        return k_usb_binding_defaults[CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_1080P];
    }
    return config_menu_usb_binding_source_clamp_for_action(
        CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_1080P,
        menu->usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_1080P]);
}

usb_hid_menu_source_t config_menu_usb_vtw_binding_source(
    const config_menu_t *menu, uint32_t action)
{
    if (menu == NULL || config_menu_usb_binding_action_is_vtw(action) == 0U) {
        return USB_HID_MENU_SOURCE_NONE;
    }
    return config_menu_usb_binding_source_clamp_for_action(
        action, menu->usb_menu_bindings[action]);
}

const char *config_menu_video_output_text(uint8_t mono)
{
    return (mono != 0U) ? "Monochrome" : "Color";
}

const char *config_menu_video7_auto_mono_text(uint8_t enabled)
{
    return config_menu_enabled_text(enabled);
}

const char *config_menu_border_color_text(uint8_t color)
{
    static const char *const names[APPLE_VIDEO_IIGS_BORDER_COLOR_COUNT] = {
        "Black", "Deep red", "Dark blue", "Purple",
        "Dark green", "Dark gray", "Medium blue", "Light blue",
        "Brown", "Orange", "Light gray", "Pink",
        "Green", "Yellow", "Aqua", "White"
    };

    return names[apple_video_iigs_border_color_clamp(color)];
}

const char *config_menu_border_outside_text(uint8_t flood)
{
    return (flood != 0u) ? "Flood" : "Bezel";
}

static const char *config_menu_video_mono_color_text(uint8_t color)
{
    switch (apple_video_mono_color_clamp(color)) {
    case APPLE_VIDEO_MONO_GREEN:
        return "Green";
    case APPLE_VIDEO_MONO_AMBER:
        return "Amber";
    case APPLE_VIDEO_MONO_WHITE:
    default:
        return "White";
    }
}

static const char *config_menu_video_mono_color_config(uint8_t color)
{
    switch (apple_video_mono_color_clamp(color)) {
    case APPLE_VIDEO_MONO_GREEN:
        return "GREEN";
    case APPLE_VIDEO_MONO_AMBER:
        return "AMBER";
    case APPLE_VIDEO_MONO_WHITE:
    default:
        return "WHITE";
    }
}

static const char *config_menu_video_color_mode_text(uint8_t mode)
{
    switch (apple_video_color_mode_clamp(mode)) {
    case APPLE_VIDEO_COLOR_IDEALIZED:
        return "Idealized";
    case APPLE_VIDEO_COLOR_RGB:
        return "RGB";
    case APPLE_VIDEO_COLOR_TV:
        return "Color TV";
    case APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE:
        return "PAL Accurate Composite";
    case APPLE_VIDEO_COLOR_PAL_ACCURATE_TV:
        return "PAL Accurate TV";
    case APPLE_VIDEO_COLOR_COMPOSITE_MONITOR:
    default:
        return "Composite Monitor";
    }
}

static const char *config_menu_video_color_mode_config(uint8_t mode)
{
    switch (apple_video_color_mode_clamp(mode)) {
    case APPLE_VIDEO_COLOR_IDEALIZED:
        return "IDEALIZED";
    case APPLE_VIDEO_COLOR_RGB:
        return "RGB";
    case APPLE_VIDEO_COLOR_TV:
        return "COLOR_TV";
    case APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE:
        return "PAL_ACCURATE_COMPOSITE";
    case APPLE_VIDEO_COLOR_PAL_ACCURATE_TV:
        return "PAL_ACCURATE_TV";
    case APPLE_VIDEO_COLOR_COMPOSITE_MONITOR:
    default:
        return "COMPOSITE_MONITOR";
    }
}

static uint8_t config_menu_pal_accurate_modes_allowed(const config_menu_t *menu)
{
    if (menu != NULL && menu->platform.is_apple_video_50hz != NULL) {
        return (menu->platform.is_apple_video_50hz(menu->platform.ctx) != 0U) ?
            1U : 0U;
    }
    return 0U;
}

static uint8_t config_menu_video_color_mode_allowed(const config_menu_t *menu,
                                                    uint8_t mode)
{
    if (apple_video_color_mode_is_pal_accurate(mode) == 0U) {
        return 1U;
    }
    return config_menu_pal_accurate_modes_allowed(menu);
}

uint8_t config_menu_effective_video_color_mode(const config_menu_t *menu)
{
    /* Live cadence can be unknown while the saved ONE//e standard starts. */
    if (menu != NULL &&
        config_menu_video_color_mode_allowed(menu, menu->video_color_mode) != 0U) {
        return menu->video_color_mode;
    }
    return CONFIG_DEFAULT_VIDEO_COLOR_MODE;
}

const char *config_menu_video_variant_label(const config_menu_t *menu)
{
    return (menu != NULL && menu->video_output_mono != 0U) ?
        "Mono color" : "Color mode";
}

const char *config_menu_video_variant_text(const config_menu_t *menu)
{
    if (menu != NULL && menu->video_output_mono != 0U) {
        return config_menu_video_mono_color_text(menu->video_mono_color);
    }
    return config_menu_video_color_mode_text(
        config_menu_effective_video_color_mode(menu));
}

uint8_t config_menu_video_pal_accurate_help_visible(const config_menu_t *menu)
{
    return (menu != NULL &&
            menu->video_output_mono == 0U &&
            apple_video_color_mode_is_pal_accurate(menu->video_color_mode) != 0U &&
            config_menu_pal_accurate_modes_allowed(menu) != 0U) ? 1U : 0U;
}

static uint8_t config_menu_video_output_text_value(const char *value)
{
    if (config_menu_str_ieq(value, "monochrome") != 0U) {
        return 1U;
    }
    return 0U;
}

static uint8_t config_menu_video_mono_color_value(const char *value)
{
    if (config_menu_str_ieq(value, "green") != 0U) {
        return APPLE_VIDEO_MONO_GREEN;
    }
    if (config_menu_str_ieq(value, "amber") != 0U) {
        return APPLE_VIDEO_MONO_AMBER;
    }
    return APPLE_VIDEO_MONO_WHITE;
}

static uint8_t config_menu_video_color_mode_value(const char *value)
{
    if (config_menu_str_ieq(value, "idealized") != 0U) {
        return APPLE_VIDEO_COLOR_IDEALIZED;
    }
    if (config_menu_str_ieq(value, "idealized_mix") != 0U) {
        return APPLE_VIDEO_COLOR_IDEALIZED;
    }
    if (config_menu_str_ieq(value, "rgb") != 0U) {
        return APPLE_VIDEO_COLOR_RGB;
    }
    if (config_menu_str_ieq(value, "color_tv") != 0U) {
        return APPLE_VIDEO_COLOR_TV;
    }
    if (config_menu_str_ieq(value, "pal_accurate_composite") != 0U) {
        return APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE;
    }
    if (config_menu_str_ieq(value, "pal_accurate_tv") != 0U) {
        return APPLE_VIDEO_COLOR_PAL_ACCURATE_TV;
    }
    if (config_menu_str_ieq(value, "composite_monitor") != 0U) {
        return APPLE_VIDEO_COLOR_COMPOSITE_MONITOR;
    }
    return CONFIG_DEFAULT_VIDEO_COLOR_MODE;
}

/* The new key wins even when a legacy key follows it in the file. */
static void config_menu_parse_video_horizontal_setting(config_menu_t *menu,
                                                       const char *key,
                                                       const char *value)
{
    if (strcmp(key, "video.blending.horizontal") == 0) {
        menu->video_blending_horizontal_explicit = 1U;
    } else if (menu->video_blending_horizontal_explicit != 0U) {
        return;
    }
    menu->video_legacy_horizontal = config_menu_video_blur_text(value);
    menu->video_smoothing_explicit |= VIDEO_FILTER_AXIS_H;
}

static void config_menu_parse_video_vertical_setting(config_menu_t *menu,
                                                     const char *key,
                                                     const char *value)
{
    if (strcmp(key, "video.blending.vertical") == 0) {
        menu->video_blending_vertical_explicit = 1U;
    } else if (menu->video_blending_vertical_explicit != 0U) {
        return;
    }
    menu->video_legacy_vertical = config_menu_video_blur_text(value);
    menu->video_smoothing_explicit |= VIDEO_FILTER_AXIS_V;
}

static void config_menu_resolve_video_blending(config_menu_t *menu)
{
    if (menu->video_blending_vertical_explicit == 0U &&
        menu->video_legacy_crt_blending != 0U) {
        menu->video_legacy_vertical = APPLETINI_VIDEO_BLUR_STRONG;
        menu->video_smoothing_explicit |= VIDEO_FILTER_AXIS_V;
    }
    video_filter_migrate(&menu->video_blur_strength, &menu->video_dot_bleed,
        menu->video_filter_explicit, menu->video_smoothing_explicit,
        menu->video_legacy_horizontal, menu->video_legacy_vertical,
        menu->video_output_mono);
}

static void config_menu_parse_video_color_setting(config_menu_t *menu,
                                                  const char *key,
                                                  const char *value)
{
    if (strcmp(key, "video.crt_blending") == 0) {
        menu->video_legacy_crt_blending =
            strcmp(value, "1") == 0 || config_menu_bool_text(value) != 0U;
        menu->video_legacy_crt_explicit = 1U;
    } else {
        menu->video_color_mode = config_menu_video_color_mode_value(value);
        if (menu->video_legacy_crt_explicit == 0U) {
            menu->video_legacy_crt_blending = config_menu_str_ieq(value, "idealized_mix");
        }
    }
}

static uint8_t config_menu_next_mono_color(uint8_t color, int8_t delta)
{
    static const uint8_t colors[3] = {
        APPLE_VIDEO_MONO_WHITE,
        APPLE_VIDEO_MONO_GREEN,
        APPLE_VIDEO_MONO_AMBER
    };
    uint32_t index = 0U;

    color = apple_video_mono_color_clamp(color);
    for (uint32_t i = 0U; i < 3U; ++i) {
        if (colors[i] == color) {
            index = i;
            break;
        }
    }

    if (delta < 0) {
        index = (index == 0U) ? 2U : (index - 1U);
    } else {
        index = (index + 1U) % 3U;
    }
    return colors[index];
}

static uint8_t config_menu_next_color_mode(const config_menu_t *menu,
                                           uint8_t mode,
                                           int8_t delta)
{
    mode = apple_video_color_mode_clamp(mode);
    if (config_menu_video_color_mode_allowed(menu, mode) == 0U) {
        mode = CONFIG_DEFAULT_VIDEO_COLOR_MODE;
    }
    for (uint32_t i = 0U; i < APPLE_VIDEO_COLOR_COUNT; ++i) {
        if (delta < 0) {
            mode = (mode == 0U) ?
                (APPLE_VIDEO_COLOR_COUNT - 1U) : (uint8_t)(mode - 1U);
        } else {
            mode = (uint8_t)((mode + 1U) % APPLE_VIDEO_COLOR_COUNT);
        }
        if (config_menu_video_color_mode_allowed(menu, mode) != 0U) {
            return mode;
        }
    }
    return CONFIG_DEFAULT_VIDEO_COLOR_MODE;
}

const char *config_menu_bezel_text(const config_menu_t *menu)
{
    if (menu == NULL || menu->bezel_path[0] == '\0') {
        return "Auto 0:/bezel.png, 0:/bezels/bezel.png";
    }
    return menu->bezel_path;
}

const char *config_menu_video_rom_text(const config_menu_t *menu)
{
    if (menu == NULL || menu->video_rom_path[0] == '\0') {
        return "Built-in";
    }
    return config_menu_basename(menu->video_rom_path);
}

static uint32_t config_menu_boot_timeout_ticks(uint8_t mode)
{
    switch (mode) {
    case CONFIG_BOOT_TIMEOUT_3S:
        return BOOT_TIMEOUT_TICKS_3S;
    case CONFIG_BOOT_TIMEOUT_5S:
        return BOOT_TIMEOUT_TICKS_5S;
    case CONFIG_BOOT_TIMEOUT_OPEN_MENU:
        return BOOT_TIMEOUT_TICKS_OPEN_MENU;
    case CONFIG_BOOT_TIMEOUT_UNLIMITED:
    default:
        return BOOT_TIMEOUT_TICKS_UNLIMITED;
    }
}

static void config_menu_coerce_boot_device(config_menu_t *menu)
{
    if (menu != NULL &&
        menu->boot_device == CONFIG_BOOT_DEVICE_DISK2 &&
        menu->disk2_slot6_enabled == 0U) {
        menu->boot_device = CONFIG_BOOT_DEVICE_SMARTPORT;
    }
}

static void config_menu_coerce_video_output(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->video_output_mono = (menu->video_output_mono != 0U) ? 1U : 0U;
    menu->video_mono_color = apple_video_mono_color_clamp(menu->video_mono_color);
    if (menu->video_mono_color == APPLE_VIDEO_MONO_BLACK) {
        menu->video_mono_color = CONFIG_DEFAULT_VIDEO_MONO_COLOR;
    }
    menu->video_color_mode = apple_video_color_mode_clamp(menu->video_color_mode);
    menu->video7_auto_mono_enabled =
        (menu->video7_auto_mono_enabled != 0U) ? 1U : 0U;
    menu->dhgr_col140m_enabled =
        (menu->dhgr_col140m_enabled != 0U) ? 1U : 0U;
    menu->clean_video_phase_cycles = CONFIG_DEFAULT_CLEAN_VIDEO_PHASE_CYCLES;
    menu->pal_video_phase_cycles = CONFIG_DEFAULT_PAL_VIDEO_PHASE_CYCLES;
}

static void config_menu_coerce_video_ghosting(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->video_ghosting_strength =
        appletini_video_ghosting_clamp(menu->video_ghosting_strength);
}

static void config_menu_coerce_video_blur(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->video_blur_strength =
        appletini_video_blur_clamp(menu->video_blur_strength);
}

static void config_menu_coerce_video_glow(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->video_glow_strength =
        appletini_video_glow_clamp(menu->video_glow_strength);
}

static void config_menu_coerce_video_dot_bleed(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->video_dot_bleed =
        appletini_video_dot_bleed_clamp(menu->video_dot_bleed);
}

static void config_menu_coerce_format_badge(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->format_badge_enabled =
        (menu->format_badge_enabled != 0u) ? 1u : 0u;
}

static void config_menu_coerce_border(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->border_enabled = (menu->border_enabled != 0u) ? 1u : 0u;
    menu->border_color = apple_video_iigs_border_color_clamp(menu->border_color);
    menu->border_flood = (menu->border_flood != 0u) ? 1u : 0u;
}

static void config_menu_coerce_vtw_speed(config_menu_t *menu)
{
    if (menu->vtw_turbo_enabled == 0U) {
        if (menu->vtw_65c02_speed.mode == CARD_CTRL_VTW_SPEED_TURBO) {
            menu->vtw_65c02_speed.mode = CARD_CTRL_VTW_SPEED_FULL;
        }
        if (menu->vtw_65816_speed.mode == CARD_CTRL_VTW_SPEED_TURBO) {
            menu->vtw_65816_speed.mode = CARD_CTRL_VTW_SPEED_FULL;
        }
    }
}

/* Config 104 exposed separate Speaker (bit 7) and Video (bit 9) slowdown
 * controls. Config 105 combines them as Floating-bus I/O on bit 7. Preserve
 * either old choice, then permanently discard the retired bit. */
static void config_menu_migrate_vtw_slowdown_mask(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    if ((menu->vtw_slowdown_mask &
         (VTW_SLOW_FLOATBUS_BIT | VTW_SLOW_LEGACY_VIDEO_BIT)) != 0U) {
        menu->vtw_slowdown_mask |= VTW_SLOW_FLOATBUS_BIT;
    }
    menu->vtw_slowdown_mask &= VTW_SLOW_VALID_MASK;
}

/* The compositor fills the area outside the picture only while the border
 * is on. Keep the saved fill choice when the user hides the border. */
uint8_t config_menu_glow_locked(const config_menu_t *menu)
{
    return config_menu_physical_iigs(menu) &&
           menu->video_blur_strength == APPLETINI_VIDEO_BLUR_OFF;
}

uint8_t config_menu_border_fills_background(const config_menu_t *menu)
{
    return menu != NULL && menu->border_enabled && menu->border_flood;
}

static void config_menu_apply_border(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    config_menu_coerce_border(menu);
    if (menu->platform.set_border != NULL) {
        menu->platform.set_border(menu->platform.ctx,
                                  menu->border_enabled,
                                  menu->border_color,
                                  menu->border_flood);
    }
}

static int config_menu_tone_value(const char *value, int minimum, int maximum, int fallback)
{
    char *end;
    long parsed = strtol(value, &end, 10);
    if (end == value || *end || parsed < minimum || parsed > maximum) return fallback;
    return (int)parsed;
}

/* Black level uses finer steps. Return restores just the selected control. */
static void config_menu_adjust_tone(config_menu_t *menu, int delta)
{
    video_tone_t *tone = &menu->video_tone;
    const int direction = delta < 0 ? -1 : 1;
    const int step = direction * 5;
    int value;
    switch (menu->item_focus) {
    case CONFIG_VIDEO_ITEM_BRIGHTNESS:
        value = delta ? tone->brightness + step : 0;
        tone->brightness = (int8_t)(value < -100 ? -100 : value > 100 ? 100 : value);
        break;
    case CONFIG_VIDEO_ITEM_BLACK_LEVEL:
        value = delta ? tone->black_level + direction : 0;
        if (value < -VIDEO_BLACK_LEVEL_LIMIT) value = -VIDEO_BLACK_LEVEL_LIMIT;
        if (value > VIDEO_BLACK_LEVEL_LIMIT) value = VIDEO_BLACK_LEVEL_LIMIT;
        tone->black_level = (int8_t)value;
        break;
    case CONFIG_VIDEO_ITEM_CONTRAST:
        value = delta ? tone->contrast + step : 100;
        tone->contrast = (uint8_t)(value < 0 ? 0 : value > 200 ? 200 : value);
        break;
    case CONFIG_VIDEO_ITEM_GAMMA:
        value = delta ? tone->gamma + step : 100;
        tone->gamma = (uint8_t)(value < 50 ? 50 : value > 250 ? 250 : value);
        break;
    }
}

static void config_menu_cycle_video_pixel_mask(config_menu_t *menu, int8_t delta)
{
    if (menu == NULL) {
        return;
    }
    menu->video_pixel_mask = appletini_video_pixel_mask_clamp(menu->video_pixel_mask);
    if (delta < 0) {
        menu->video_pixel_mask = (menu->video_pixel_mask == APPLETINI_VIDEO_PIXEL_MASK_OFF) ?
            APPLETINI_VIDEO_PIXEL_MASK_MAX : (uint8_t)(menu->video_pixel_mask - 1U);
    } else {
        menu->video_pixel_mask =
            (uint8_t)((menu->video_pixel_mask + 1U) % (APPLETINI_VIDEO_PIXEL_MASK_MAX + 1U));
    }
}

static void config_menu_apply_video_pixel_mask(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->video_pixel_mask = appletini_video_pixel_mask_clamp(menu->video_pixel_mask);
    if (menu->platform.set_video_pixel_mask != NULL) {
        menu->platform.set_video_pixel_mask(menu->platform.ctx, menu->video_pixel_mask);
    }
}

static void config_menu_apply_video_ghosting(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    config_menu_coerce_video_ghosting(menu);
    if (menu->platform.set_video_ghosting != NULL) {
        menu->platform.set_video_ghosting(menu->platform.ctx,
                                          menu->video_ghosting_strength);
    }
}

static void config_menu_apply_video_blur(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    config_menu_coerce_video_blur(menu);
    if (menu->platform.set_video_blur != NULL) {
        menu->platform.set_video_blur(menu->platform.ctx,
                                      menu->video_blur_strength);
    }
}

static void config_menu_apply_video_glow(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    config_menu_coerce_video_glow(menu);
    if (menu->platform.set_video_glow != NULL) {
        menu->platform.set_video_glow(menu->platform.ctx,
                                      menu->video_glow_strength);
    }
}

static void config_menu_apply_video_dot_bleed(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    config_menu_coerce_video_dot_bleed(menu);
    if (menu->platform.set_video_dot_bleed != NULL) {
        menu->platform.set_video_dot_bleed(menu->platform.ctx,
                                           menu->video_dot_bleed);
    }
}

static void config_menu_apply_format_badge(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    config_menu_coerce_format_badge(menu);
    if (menu->platform.set_format_badge != NULL) {
        menu->platform.set_format_badge(menu->platform.ctx,
                                        menu->format_badge_enabled);
    }
}

static void config_menu_apply_video_output(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    config_menu_coerce_video_output(menu);
    if (menu->platform.set_video_output != NULL) {
        menu->platform.set_video_output(menu->platform.ctx,
                                        menu->video_output_mono,
                                        menu->video_mono_color,
                                        config_menu_effective_video_color_mode(menu),
                                        menu->video7_auto_mono_enabled,
                                        menu->dhgr_col140m_enabled,
                                        menu->clean_video_phase_cycles,
                                        menu->pal_video_phase_cycles);
    }
}

static void config_menu_apply_bezel(config_menu_t *menu)
{
    int rc;
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL || menu->platform.set_bezel_path == NULL) {
        return;
    }

    rc = menu->platform.set_bezel_path(menu->platform.ctx, menu->bezel_path);
    if (rc == 0) {
        if (menu->session_only) return;
        (void)snprintf(text,
                       sizeof(text),
                       "BEZEL: %.84s",
                       config_menu_bezel_text(menu));
        config_menu_set_status(menu, 0U, text);
    } else {
        (void)snprintf(text,
                       sizeof(text),
                       "BEZEL LOAD FAILED RC=%d",
                       rc);
        config_menu_set_status(menu, 1U, text);
    }
}

/* Validate the menu's SD ROM and cache its primary 4 KB bank separately from
 * software uploads. Empty paths and bad dumps select the built-in ROM; the
 * service queues whole images until CPU1 releases the shared buffer. */
static uint8_t s_video_rom_scratch[8192];

static void config_menu_apply_video_rom(config_menu_t *menu)
{
    FIL file;
    FRESULT fr;
    FSIZE_t fsize;
    UINT got = 0U;
    uint8_t valid = 0U;
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL) {
        return;
    }
    glyph_api_reset();
    if (menu->video_rom_path[0] == '\0') {
        video_rom_service_set_menu(NULL);
        return;
    }
    if (config_menu_open_path(&file, menu->video_rom_path, FA_READ) != FR_OK) {
        video_rom_service_set_menu(NULL);
        config_menu_set_status(menu, 1U, "VIDEO ROM OPEN FAILED - USING BUILT-IN");
        return;
    }

    fsize = f_size(&file);
    if (fsize == 4096U || fsize == 8192U) {
        fr = f_read(&file, s_video_rom_scratch, (UINT)fsize, &got);
        if (fr == FR_OK && got == (UINT)fsize) {
            uint8_t all00 = 1U, allff = 1U;
            for (uint32_t i = 0U; i < APPLE_VIDEO_ROM_OVERRIDE_BYTES; ++i) {
                if (s_video_rom_scratch[i] != 0x00U) { all00 = 0U; }
                if (s_video_rom_scratch[i] != 0xFFU) { allff = 0U; }
            }
            valid = (uint8_t)((all00 == 0U) && (allff == 0U));
        }
    }
    (void)f_close(&file);

    if (valid != 0U) {
        video_rom_service_set_menu(s_video_rom_scratch);
        (void)snprintf(text, sizeof(text), "VIDEO ROM: %.80s", config_menu_video_rom_text(menu));
        config_menu_set_status(menu, 0U, text);
    } else {
        video_rom_service_set_menu(NULL);
        config_menu_set_status(menu, 1U, "VIDEO ROM INVALID - USING BUILT-IN");
    }
}

static void config_menu_load_platform_defaults(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }

    if (menu->platform.get_scanlines != NULL) {
        menu->scanlines_mode =
            appletini_scanlines_clamp(menu->platform.get_scanlines(menu->platform.ctx));
    }
    if (menu->platform.get_video_pixel_mask != NULL) {
        menu->video_pixel_mask = appletini_video_pixel_mask_clamp(
            menu->platform.get_video_pixel_mask(menu->platform.ctx));
    }
    if (menu->platform.get_video_ghosting != NULL) {
        menu->video_ghosting_strength = appletini_video_ghosting_clamp(
            menu->platform.get_video_ghosting(menu->platform.ctx));
    }
    if (menu->platform.get_video_blur != NULL) {
        menu->video_blur_strength = appletini_video_blur_clamp(
            menu->platform.get_video_blur(menu->platform.ctx));
    }
    if (menu->platform.get_video_glow != NULL) {
        menu->video_glow_strength = appletini_video_glow_clamp(
            menu->platform.get_video_glow(menu->platform.ctx));
    }
    if (menu->platform.get_video_dot_bleed != NULL) {
        menu->video_dot_bleed = appletini_video_dot_bleed_clamp(
            menu->platform.get_video_dot_bleed(menu->platform.ctx));
    }
    if (menu->platform.get_format_badge != NULL) {
        menu->format_badge_enabled =
            (menu->platform.get_format_badge(menu->platform.ctx) != 0u)
                ? 1u : 0u;
    }
    if (menu->platform.get_border_enabled != NULL) {
        menu->border_enabled =
            (menu->platform.get_border_enabled(menu->platform.ctx) != 0u) ? 1u : 0u;
    }
    if (menu->platform.get_border_color != NULL) {
        menu->border_color = apple_video_iigs_border_color_clamp(
            menu->platform.get_border_color(menu->platform.ctx));
    }
    if (menu->platform.get_border_flood != NULL) {
        menu->border_flood =
            (menu->platform.get_border_flood(menu->platform.ctx) != 0u) ? 1u : 0u;
    }
    if (menu->platform.get_video_output_mono != NULL) {
        menu->video_output_mono =
            (menu->platform.get_video_output_mono(menu->platform.ctx) != 0U) ? 1U : 0U;
    }
    if (menu->platform.get_video_output_mono_color != NULL) {
        menu->video_mono_color = apple_video_mono_color_clamp(
            menu->platform.get_video_output_mono_color(menu->platform.ctx));
    }
    if (menu->platform.get_video_output_color_mode != NULL) {
        menu->video_color_mode = apple_video_color_mode_clamp(
            menu->platform.get_video_output_color_mode(menu->platform.ctx));
    }
    if (menu->platform.get_video7_auto_mono_enabled != NULL) {
        menu->video7_auto_mono_enabled =
            (menu->platform.get_video7_auto_mono_enabled(menu->platform.ctx) != 0U) ?
            1U : 0U;
    }
    if (menu->platform.get_dhgr_col140m_enabled != NULL) {
        menu->dhgr_col140m_enabled =
            (menu->platform.get_dhgr_col140m_enabled(menu->platform.ctx) != 0U) ?
            1U : 0U;
    }
    if (menu->platform.get_clean_video_phase_cycles != NULL) {
        menu->clean_video_phase_cycles = apple_video_timing_phase_clamp(
            menu->platform.get_clean_video_phase_cycles(menu->platform.ctx));
    }
    if (menu->platform.get_pal_video_phase_cycles != NULL) {
        menu->pal_video_phase_cycles = apple_video_timing_phase_clamp(
            menu->platform.get_pal_video_phase_cycles(menu->platform.ctx));
    }
    if (menu->platform.get_onee_video_50hz != NULL) {
        menu->onee_video_50hz =
            (menu->platform.get_onee_video_50hz(menu->platform.ctx) != 0U) ?
                1U : 0U;
    }
    /* Every optional slot keeps its configuration default (off) until the
     * saved settings load. The FPGA and PS reset masks use the same default,
     * so nothing is read back from the hardware here. */
}

static void config_menu_apply_boot_runtime_internal(config_menu_t *menu,
                                                    uint8_t apply_boot_timeout)
{
    if (menu == NULL) {
        return;
    }

    config_menu_coerce_boot_device(menu);
    onee_input_service_set_joystick_config(&menu->joystick_config);

    if (menu->platform.set_onee_video_50hz != NULL) {
        menu->platform.set_onee_video_50hz(menu->platform.ctx,
                                           menu->onee_video_50hz);
    }

    if (menu->platform.set_slot_enabled != NULL) {
        menu->platform.set_slot_enabled(menu->platform.ctx,
                                        DISK2_CONTROL_SLOT,
                                        menu->disk2_slot6_enabled);
    }
    if (menu->platform.set_boot_handoff != NULL) {
        uint8_t handoff = CONFIG_BOOT_HANDOFF_SMARTPORT;

        if (menu->boot_device == CONFIG_BOOT_DEVICE_DISK2 &&
            menu->disk2_slot6_enabled != 0U) {
            handoff = CONFIG_BOOT_HANDOFF_DISK2;
        }
        menu->platform.set_boot_handoff(menu->platform.ctx, handoff);
    }
    if (apply_boot_timeout != 0U &&
        menu->platform.set_boot_timeout_ticks != NULL) {
        menu->platform.set_boot_timeout_ticks(menu->platform.ctx,
                                             config_menu_boot_timeout_ticks(menu->boot_timeout_mode));
    }
}

static int config_menu_apply_disk2_paths(config_menu_t *menu)
{
    if (!menu->media_live || !menu->platform.set_disk2_images) return 0;
    return menu->platform.set_disk2_images(menu->disk2_disk_paths[0],
                                            menu->disk2_disk_paths[1]);
}

static int config_menu_set_sp_path(config_menu_t *menu, uint8_t device, const char *path)
{
    int rc = menu->platform.set_smartport_image_path(menu->platform.ctx, device, path);
    if (!rc && menu->media_live && menu->platform.reset_smartport_media)
        rc = menu->platform.reset_smartport_media(menu->platform.ctx, device);
    return rc;
}

static int config_menu_apply_media(config_menu_t *menu)
{
    /* Release changed SmartPort units first so images can trade slots.
     * Before service init only set the configured names. */
    if (!menu->platform.set_smartport_image_path || !menu->platform.get_smartport_image_path)
        return config_menu_apply_disk2_paths(menu);
    for (uint8_t device = 1U; device <= SMARTPORT_DEVICE_COUNT; ++device) {
        const uint8_t i = device - 1U;
        const char *old = menu->platform.get_smartport_image_path(device);
        if (old && old[0] && (!menu->smartport_slots[i] ||
            strcmp(old, menu->smartport_disk_paths[i]) != 0)) {
            if (config_menu_set_sp_path(menu, device, "")) return -1;
        }
    }
    int rc = config_menu_apply_disk2_paths(menu);
    if (rc) return rc;
    for (uint8_t device = 1U; device <= SMARTPORT_DEVICE_COUNT; ++device) {
        const uint8_t i = device - 1U;
        const char *path = menu->smartport_slots[i] ? menu->smartport_disk_paths[i] : "";
        const char *current = menu->platform.get_smartport_image_path(device);
        if (current && !strcmp(current, path)) continue;
        if (config_menu_set_sp_path(menu, device, path)) return -1;
    }
    return 0;
}

static int config_menu_check_images(config_menu_t *menu, const config_menu_t *next,
                                    unsigned replace, const char *path)
{
    const char *paths[SD_IMAGE_COUNT] = {next->disk2_disk_paths[0], next->disk2_disk_paths[1]};
    for (unsigned i = 0; i < SMARTPORT_DEVICE_COUNT; ++i)
        if (next->smartport_slots[i]) paths[i + SD_SP_FIRST] = next->smartport_disk_paths[i];
    if (replace < SD_IMAGE_COUNT) paths[replace] = path;
    unsigned first = 0, second = 0;
    int rc = sd_check_images(paths, &first, &second);
    if (!rc) return 1;
    static const char *const unit[] = {"D1","D2","SP1","SP2","SP3","SP4","SP5","SP6","SP7","SP8"};
    char text[CONFIG_MENU_STATUS_LEN];
    if (rc > 0)
        snprintf(text, sizeof(text), "IMAGE CONFLICT BETWEEN %s AND %s", unit[first], unit[second]);
    else
        snprintf(text, sizeof(text), "CANNOT CHECK %s IMAGE", unit[second]);
    config_menu_set_status(menu, 1U, text);
    return 0;
}

static config_menu_t *config_menu_stage_settings(const config_menu_t *menu)
{
    /* The menu includes browser and profile state. Keep it off the ARM stack. */
    static config_menu_t staged;
    staged = *menu;
    return &staged;
}

static int config_menu_accept_settings(config_menu_t *menu, config_menu_t *next)
{
    if (!config_menu_check_images(menu, next, SD_IMAGE_COUNT, NULL)) return 0;
    if (menu->media_live) {
        int rc = config_menu_apply_media(next);
        if (rc) {
            int failed = config_menu_apply_media(menu);
            config_menu_set_status(menu, 1U, failed || rc == -5 ?
                "MEDIA RESTORE FAILED. CHECK DRIVES" : "IMAGE CHANGE FAILED");
            return 0;
        }
    }
    if (menu->ethernet_dhcp_pending && !next->ethernet_dhcp_pending &&
        menu->platform.ethernet_dhcp_cancel)
        menu->platform.ethernet_dhcp_cancel(menu->platform.ctx);
    *menu = *next;
    return 1;
}

static void config_menu_apply_disk2_sound(config_menu_t *menu)
{
    if (menu == NULL || menu->platform.set_disk2_sound_volume == NULL) {
        return;
    }
    menu->platform.set_disk2_sound_volume(
        menu->platform.ctx,
        config_menu_disk2_sound_volume_clamp(menu->disk2_sound_volume));
}

static uint8_t config_menu_ethernet_card_access(config_menu_t *menu)
{
    if (menu == NULL) {
        return 0U;
    }
    if (menu->online_update.state == ONLINE_UPDATE_CHECKING ||
        menu->online_update.state == ONLINE_UPDATE_DOWNLOADING ||
        menu->online_update.state == ONLINE_UPDATE_VERIFYING ||
        menu->online_update_download_pending != 0U || menu->online_update_install_pending != 0U) {
        config_menu_set_status(menu, 1U, "FINISH OR CANCEL ONLINE UPDATE FIRST");
        return 0U;
    }
    if (menu->ethernet_slot1_enabled == 0U) {
        config_menu_set_status(menu, 1U, "ENABLE UTHERNET II FIRST");
        return 0U;
    }
    if (menu->usb_owned != 0U &&
        config_menu_onee_fixed_bindings_active(menu) == 0U) {
        config_menu_set_status(menu, 1U, "CARD ACCESS ONLY FROM BOOT MENU");
        return 0U;
    }
    return 1U;
}

static void config_menu_ethernet_set_status_ip(
    config_menu_t *menu,
    const char *prefix,
    uint8_t warning,
    const uthernet2_network_config_t *config);

uint8_t config_menu_start_ethernet_dhcp(config_menu_t *menu, uint8_t report)
{
    char detail[CONFIG_MENU_STATUS_LEN];

    if (config_menu_ethernet_card_access(menu) == 0U) {
        return 0U;
    }
    menu->ethernet_dhcp_acquired = 0U;
    if (menu->platform.ethernet_dhcp_start == NULL ||
        menu->platform.ethernet_dhcp_poll == NULL) {
        if (report != 0U) {
            config_menu_set_status(menu, 1U, "UTHERNET II DHCP UNAVAILABLE");
        }
        return 0U;
    }
    if (menu->ethernet_dhcp_pending != 0U) {
        if (menu->platform.ethernet_dhcp_cancel != NULL) {
            menu->platform.ethernet_dhcp_cancel(menu->platform.ctx);
        }
        menu->ethernet_dhcp_pending = 0U;
        menu->ethernet_dhcp_report = 0U;
    }
    detail[0] = '\0';
    if (report != 0U) {
        config_menu_set_status(menu, 1U, "DHCP REQUEST IN PROGRESS");
    }
    if (menu->platform.ethernet_dhcp_start(menu->platform.ctx,
                                           menu->ethernet_config_enabled ? &menu->ethernet_config : NULL,
                                           menu->ethernet_config.mac,
                                           detail,
                                           sizeof(detail)) != 0) {
        if (report != 0U) {
            config_menu_set_status(menu,
                                   1U,
                                   (detail[0] != '\0') ? detail : "DHCP FAILED");
        }
        return 0U;
    }
    menu->ethernet_dhcp_pending = 1U;
    menu->ethernet_dhcp_report = report;
    return 1U;
}

static uint8_t config_menu_apply_ethernet_config(config_menu_t *menu,
                                                 uint8_t report)
{
    if (menu == NULL ||
        menu->ethernet_slot1_enabled == 0U ||
        menu->ethernet_config_enabled == 0U) {
        return 1U;
    }
    if (menu->ethernet_address_mode == CONFIG_MENU_ETHERNET_ADDRESS_DHCP) {
        return config_menu_start_ethernet_dhcp(menu, report);
    }
    if (config_menu_ethernet_card_access(menu) == 0U) {
        return 0U;
    }
    if (menu->platform.ethernet_write_config == NULL) {
        if (report != 0U) {
            config_menu_set_status(menu, 1U, "UTHERNET II CONFIG WRITE UNAVAILABLE");
        }
        return 0U;
    }
    if (menu->platform.ethernet_write_config(menu->platform.ctx,
                                             &menu->ethernet_config) != 0) {
        if (report != 0U) {
            config_menu_set_status(menu, 1U, "UTHERNET II CONFIG WRITE FAILED");
        }
        return 0U;
    }
    if (report != 0U) {
        config_menu_set_status(menu, 0U, "APPLIED UTHERNET II NETWORK CONFIG");
    }
    return 1U;
}

void config_menu_start_boot_dhcp(config_menu_t *menu)
{
    if (menu != NULL &&
        menu->ethernet_address_mode == CONFIG_MENU_ETHERNET_ADDRESS_DHCP) {
        (void)config_menu_apply_ethernet_config(menu, 0U);
    }
}

void config_menu_poll_ethernet(config_menu_t *menu)
{
    uthernet2_network_config_t lease;
    char detail[CONFIG_MENU_STATUS_LEN];
    int result;

    if (menu == NULL || http_download_active()) {
        return;
    }
    /* Keep a completed DHCP result pending until its settings can be saved. */
    if (menu->ethernet_dhcp_pending == 0U) {
        return;
    }
    if (menu->ethernet_slot1_enabled == 0U ||
        (menu->ethernet_dhcp_report == 0U &&
         (menu->ethernet_config_enabled == 0U ||
          menu->ethernet_address_mode != CONFIG_MENU_ETHERNET_ADDRESS_DHCP))) {
        if (menu->platform.ethernet_dhcp_cancel != NULL) {
            menu->platform.ethernet_dhcp_cancel(menu->platform.ctx);
        }
        menu->ethernet_dhcp_pending = 0U;
        menu->ethernet_dhcp_report = 0U;
        return;
    }
    if (menu->platform.ethernet_dhcp_poll == NULL) {
        menu->ethernet_dhcp_pending = 0U;
        if (menu->ethernet_dhcp_report != 0U) {
            config_menu_set_status(menu, 1U, "UTHERNET II DHCP UNAVAILABLE");
        }
        menu->ethernet_dhcp_report = 0U;
        return;
    }

    detail[0] = '\0';
    result = menu->platform.ethernet_dhcp_poll(menu->platform.ctx,
                                               &lease,
                                               detail,
                                               sizeof(detail));
    if (result == 0) {
        return;
    }
    menu->ethernet_dhcp_pending = 0U;
    if (result < 0) {
        if (menu->ethernet_dhcp_report != 0U) {
            config_menu_set_status(menu,
                                   1U,
                                   detail[0] != '\0' ? detail : "DHCP FAILED");
        }
        menu->ethernet_dhcp_report = 0U;
        return;
    }

    menu->ethernet_config = lease;
    menu->ethernet_address_mode = CONFIG_MENU_ETHERNET_ADDRESS_DHCP;
    menu->ethernet_config_enabled = 1U;
    menu->ethernet_dhcp_acquired = 1U;
    config_menu_save_settings(menu);
    if (menu->ethernet_dhcp_report != 0U && menu->session_only == 0U) {
        config_menu_ethernet_set_status_ip(menu,
                                           "DHCP LEASE IP",
                                           0U,
                                           &menu->ethernet_config);
    }
    menu->ethernet_dhcp_report = 0U;
}

static void config_menu_apply_vtw_slowdown(config_menu_t *menu, uint8_t save);

const char *config_menu_slot2_card_text(uint8_t card)
{
    static const char *const names[SLOT2_CARD_COUNT] = {
        "Off", "Mouse", "4Play", "SNES MAX", "Phasor"
    };
    return names[card < SLOT2_CARD_COUNT ? card : SLOT2_CARD_OFF];
}

static const char *config_menu_slot2_card_config(uint8_t card)
{
    static const char *const names[SLOT2_CARD_COUNT] = {
        "OFF", "MOUSE", "FOUR_PLAY", "SNES_MAX", "PHASOR"
    };
    return names[card < SLOT2_CARD_COUNT ? card : SLOT2_CARD_OFF];
}

const char *config_menu_slot2_device_text(uint8_t device)
{
    static const char *const names[] = {
        "Auto", "USB 1", "USB 2", "USB 3", "USB 4",
        "USB 5", "USB 6", "USB 7", "USB 8", "Off"
    };
    return names[device <= 9U ? device : 0U];
}

static const char *config_menu_slot2_device_config(uint8_t device)
{
    static const char *const names[] = {
        "AUTO", "1", "2", "3", "4", "5", "6", "7", "8", "OFF"
    };
    return names[device <= 9U ? device : 0U];
}

uint8_t config_menu_slot2_player_count(uint8_t card)
{
    return card == SLOT2_CARD_FOUR_PLAY ? 4U :
        (card == SLOT2_CARD_SNES_MAX ? 2U : 0U);
}

static uint8_t config_menu_slot2_rows(uint8_t card)
{
    if (card == SLOT2_CARD_MOUSE) return 3U;
    if (card == SLOT2_CARD_PHASOR) return 2U;
    return 1U + config_menu_slot2_player_count(card);
}

static void config_menu_slot2_reset(config_menu_t *menu)
{
    menu->slot2_card = SLOT2_CARD_OFF;
    menu->slot2_displaced = SLOT2_CARD_OFF;
    menu->slot2_card_explicit = 0U;
    menu->mouse_slot2_enabled = 0U;
    memset(menu->slot2_player_devices, 0, sizeof(menu->slot2_player_devices));
    memset(&menu->mouse_source, 0, sizeof(menu->mouse_source));
}

static uint8_t config_menu_parse_slot2(config_menu_t *menu,
                                       const char *key, const char *value)
{
    uint32_t player;
    const char *suffix;

    if (!strcmp(key, "slot2.displaced")) {
        for (uint8_t card = 0; card < SLOT2_CARD_COUNT; ++card) {
            if (card != SLOT2_CARD_PHASOR &&
                config_menu_str_ieq(value, config_menu_slot2_card_config(card))) {
                menu->slot2_displaced = card;
                break;
            }
        }
        return 1U;
    }
    if (strcmp(key, "slot2.card") == 0) {
        /* An explicit unknown mode fails closed, including when an older
         * mouse key follows it. Never inherit the previous file's mode. */
        menu->slot2_card = SLOT2_CARD_OFF;
        menu->slot2_card_explicit = 1U;
        for (uint8_t card = 0U; card < SLOT2_CARD_COUNT; ++card) {
            if (config_menu_str_ieq(value, config_menu_slot2_card_config(card))) {
                menu->slot2_card = card;
                break;
            }
        }
        menu->mouse_slot2_enabled = menu->slot2_card == SLOT2_CARD_MOUSE;
        return 1U;
    }
    if (strcmp(key, "slot2.mouse.source") == 0) {
        (void)usb_controller_identity_parse(value, &menu->mouse_source);
        return 1U;
    }
    if (strcmp(key, "mouse.slot2.enabled") == 0) {
        if (menu->slot2_card_explicit == 0U) {
            menu->slot2_card = config_menu_bool_text(value) ?
                SLOT2_CARD_MOUSE : SLOT2_CARD_OFF;
            menu->mouse_slot2_enabled = menu->slot2_card == SLOT2_CARD_MOUSE;
        }
        return 1U;
    }
    if (config_menu_parse_indexed_config_key(key, "slot2.player", 1U, 4U,
                                              &player, &suffix) != 0U &&
        strcmp(suffix, ".device") == 0) {
        menu->slot2_player_devices[player - 1U] = 0U;
        for (uint8_t device = 0U; device <= 9U; ++device) {
            if (config_menu_str_ieq(value, config_menu_slot2_device_config(device))) {
                menu->slot2_player_devices[player - 1U] = device;
                break;
            }
        }
        return 1U;
    }
    return 0U;
}

static void config_menu_apply_slot2(config_menu_t *menu)
{
    if (menu->slot2_card >= SLOT2_CARD_COUNT) {
        menu->slot2_card = SLOT2_CARD_OFF;
    }
    menu->mouse_slot2_enabled = menu->slot2_card == SLOT2_CARD_MOUSE;
    if (menu->tab == CONFIG_TAB_MOUSE) {
        const uint32_t rows = config_menu_slot2_rows(menu->slot2_card);
        if (menu->item_focus >= rows) {
            menu->item_focus = rows - 1U;
        }
    }
    if (menu->platform.set_mouse_source != NULL)
        menu->platform.set_mouse_source(menu->platform.ctx, &menu->mouse_source);
    if (menu->platform.set_slot2_player_devices != NULL) {
        menu->platform.set_slot2_player_devices(menu->platform.ctx,
                                                  menu->slot2_player_devices);
    }
    if (menu->platform.set_slot2_card != NULL) {
        menu->platform.set_slot2_card(menu->platform.ctx, menu->slot2_card);
    } else if (menu->platform.set_slot_enabled != NULL) {
        menu->platform.set_slot_enabled(menu->platform.ctx, MOUSE_CONTROL_SLOT,
                                           menu->mouse_slot2_enabled);
    }
}

static void config_menu_coerce_phasor_slot(config_menu_t *menu)
{
    if (menu->slot2_displaced >= SLOT2_CARD_COUNT || menu->slot2_displaced == SLOT2_CARD_PHASOR)
        menu->slot2_displaced = SLOT2_CARD_OFF;
}

static void config_menu_apply_slot_cards(config_menu_t *menu)
{
    config_menu_coerce_phasor_slot(menu);
    if (menu->slot2_card == SLOT2_CARD_PHASOR && menu->platform.set_slot_enabled != NULL) {
        menu->platform.set_slot_enabled(menu->platform.ctx, MOCKINGBOARD_CONTROL_SLOT, 0U);
    }
    config_menu_apply_slot2(menu);
    if (menu->slot2_card != SLOT2_CARD_PHASOR && menu->platform.set_slot_enabled != NULL) {
        menu->platform.set_slot_enabled(menu->platform.ctx, MOCKINGBOARD_CONTROL_SLOT,
                                        menu->mockingboard_slot4_enabled);
    }
}

void config_menu_set_phasor_slot(config_menu_t *menu, uint8_t slot)
{
    if (slot == 2U) {
        if (menu->slot2_card != SLOT2_CARD_PHASOR)
            menu->slot2_displaced = menu->slot2_card;
        menu->slot2_card = SLOT2_CARD_PHASOR;
    } else {
        if (menu->slot2_card == SLOT2_CARD_PHASOR)
            menu->slot2_card = menu->slot2_displaced;
        menu->mockingboard_slot4_enabled = slot == 4U;
    }
    config_menu_apply_slot_cards(menu);
    config_menu_refresh_vtw_slowdown(menu);
    config_menu_save_settings(menu);
}

static void config_menu_cycle_mouse_source(config_menu_t *menu, int8_t delta)
{
    const uint8_t mice = usb_hid_service_mouse_devices();
    const uint8_t all = USB_CONTROLLER_SLOT_COUNT;
    const uint8_t saved = usb_controller_identity_valid(&menu->mouse_source);
    uint8_t slot = saved ? usb_controller_identity_resolve(&menu->mouse_source, 0U, mice) : all;
    /* A saved mouse that is absent can always be switched back to All mice. */
    if (!saved || slot != all) {
        for (;;) {
            if (delta < 0) slot = slot == 0U ? all : slot - 1U;
            else slot = slot == all ? 0U : slot + 1U;
            if (slot == all) break;
            usb_controller_identity_t candidate;
            if ((mice & (1U << slot)) && usb_controller_identity_bind(slot + 1U, &candidate) &&
                usb_controller_identity_resolve(&candidate, 0U, mice) == slot) {
                menu->mouse_source = candidate;
                break;
            }
        }
    }
    if (slot == all) {
        if (!saved) return;
        memset(&menu->mouse_source, 0, sizeof(menu->mouse_source));
    }
    if (menu->platform.set_mouse_source != NULL)
        menu->platform.set_mouse_source(menu->platform.ctx, &menu->mouse_source);
    config_menu_save_settings(menu);
}

static uint8_t config_menu_slot2_adjust(config_menu_t *menu, int8_t delta)
{
    uint8_t *value;
    uint8_t count;

    if (menu->item_focus == 0U) {
        value = &menu->slot2_card;
        count = SLOT2_CARD_COUNT;
    } else if (menu->slot2_card == SLOT2_CARD_MOUSE && menu->item_focus == 1U) {
        config_menu_cycle_mouse_source(menu, delta);
        return 1U;
    } else if (menu->item_focus <= config_menu_slot2_player_count(menu->slot2_card)) {
        value = &menu->slot2_player_devices[menu->item_focus - 1U];
        count = 10U;
    } else {
        return 0U;
    }
    if (*value >= count) {
        *value = 0U;
    }
    uint8_t prior = *value;
    *value = delta < 0 ? (*value == 0U ? count - 1U : *value - 1U) :
        (uint8_t)((*value + 1U) % count);
    if (menu->item_focus == 0U) {
        if (*value == SLOT2_CARD_PHASOR) menu->slot2_displaced = prior;
        config_menu_apply_slot_cards(menu);
        config_menu_refresh_vtw_slowdown(menu);
        config_menu_save_settings(menu);
    } else {
        config_menu_apply_slot2(menu);
        config_menu_save_settings(menu);
    }
    return 1U;
}

static uint8_t config_menu_ad8088_active(const config_menu_t *menu)
{
    return menu != NULL && menu->applicard_slot5_enabled != 0U &&
           menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088;
}

static void config_menu_apply_runtime_internal(config_menu_t *menu,
                                               uint8_t apply_boot_timeout)
{
    if (menu == NULL) {
        return;
    }

    config_menu_coerce_video_output(menu);

    if (menu->platform.set_scanlines != NULL) {
        menu->platform.set_scanlines(menu->platform.ctx, menu->scanlines_mode);
    }
    config_menu_apply_video_pixel_mask(menu);
    if (menu->platform.set_video_tone)
        menu->platform.set_video_tone(menu->platform.ctx, menu->video_tone);
    config_menu_apply_video_ghosting(menu);
    config_menu_apply_video_blur(menu);
    config_menu_apply_video_glow(menu);
    config_menu_apply_video_dot_bleed(menu);
    config_menu_apply_format_badge(menu);
    config_menu_apply_video_output(menu);
    config_menu_apply_border(menu);
    /* vTW and the AD8088 cannot own the Apple bus together. Old profiles may
     * contain both settings, so make startup deterministic before either
     * service is applied. The next normal save records the corrected state. */
    if (config_menu_ad8088_active(menu)) {
        menu->vtw_enabled = 0U;
    }
    /* Select the slot-5 personality before enabling the slot. This keeps the
     * PL mailbox and the matching PS CPU service in lockstep at boot. */
    if (menu->platform.set_slot5_processor != NULL) {
        menu->platform.set_slot5_processor(menu->platform.ctx,
                                           menu->slot5_processor);
    }
    config_menu_apply_slot_cards(menu);
    if (menu->platform.set_slot_enabled != NULL) {
        menu->platform.set_slot_enabled(menu->platform.ctx,
                                        ETHERNET_CONTROL_SLOT,
                                        menu->ethernet_slot1_enabled);
        if (menu->platform.set_ssc_enabled != NULL) {
            menu->platform.set_ssc_enabled(menu->platform.ctx,
                                           menu->ssc_slot1_enabled);
        }
        menu->platform.set_slot_enabled(menu->platform.ctx,
                                        APPLICARD_CONTROL_SLOT,
                                        menu->applicard_slot5_enabled);
    }
    if (menu->platform.set_applicard_resource_max != NULL) {
        menu->platform.set_applicard_resource_max(menu->platform.ctx,
                                                  menu->applicard_resource_max);
    }
    config_menu_coerce_vtw_speed(menu);
    boot_menu_service_set_gs_options(menu->vtw_iigs_ram, menu->vtw_iigs_video_mirror,
                                     vtw_gs_speeds[menu->vtw_iigs_speed].divider);
    if (menu->platform.set_vtw_cpu != NULL) {
        menu->platform.set_vtw_cpu(menu->platform.ctx, menu->vtw_cpu);
    }
    if (menu->platform.set_vtw_turbo_enabled != NULL) {
        menu->platform.set_vtw_turbo_enabled(menu->platform.ctx,
                                             menu->vtw_turbo_enabled);
    }
    if (menu->platform.set_vtw_speed != NULL) {
        menu->platform.set_vtw_speed(menu->platform.ctx, VTW_CPU_65C02, menu->vtw_65c02_speed, 0U);
        menu->platform.set_vtw_speed(menu->platform.ctx, VTW_CPU_65816, menu->vtw_65816_speed, 0U);
    }
    if (menu->platform.set_vtw_config != NULL) {
        menu->platform.set_vtw_config(menu->platform.ctx,
                                      menu->vtw_enabled,
                                      menu->vtw_ignore_c074,
                                      menu->vtw_disable_disk2_accel);
    }
    if (menu->platform.set_vtw_slug_key_enabled != NULL) {
        menu->platform.set_vtw_slug_key_enabled(menu->platform.ctx,
                                                menu->vtw_slug_key_enabled);
    }
    if (menu->platform.set_vtw_iiplus_buttons != NULL) {
        menu->platform.set_vtw_iiplus_buttons(menu->platform.ctx,
                                              menu->vtw_iiplus_buttons);
    }
    config_menu_apply_vtw_slowdown(menu, 0U);
    if (menu->platform.set_supersprite_enabled != NULL) {
        menu->platform.set_supersprite_enabled(menu->platform.ctx,
                                               menu->supersprite_enabled);
    }
    if (menu->platform.set_sdd_stream_enabled != NULL) {
        menu->platform.set_sdd_stream_enabled(menu->platform.ctx,
                                              menu->sdd_stream_enabled);
    }
    config_menu_apply_boot_runtime_internal(menu, apply_boot_timeout);
    if (menu->platform.set_clock_enabled != NULL) {
        menu->platform.set_clock_enabled(menu->platform.ctx, menu->clock_enabled);
    }
    if (menu->platform.set_mouse_sensitivity != NULL) {
        menu->platform.set_mouse_sensitivity(menu->platform.ctx, menu->mouse_sensitivity);
    }
    config_menu_phasor_apply(menu);
    config_menu_apply_disk2_sound(menu);
    if (config_menu_apply_media(menu)) config_menu_set_status(menu, 1U, "IMAGE LOAD FAILED");
}

void config_menu_apply_boot_runtime(config_menu_t *menu)
{
    config_menu_apply_boot_runtime_internal(menu, 1U);
}

void config_menu_apply_runtime(config_menu_t *menu)
{
    config_menu_apply_runtime_internal(menu, 1U);
}

static uint8_t config_menu_parse_indexed_config_key(const char *key,
                                                    const char *prefix,
                                                    uint32_t min_index,
                                                    uint32_t max_index,
                                                    uint32_t *out_index,
                                                    const char **out_suffix)
{
    const size_t prefix_len = strlen(prefix);
    const char *cursor;
    char *end = NULL;
    unsigned long index;

    if (key == NULL || prefix == NULL ||
        strncmp(key, prefix, prefix_len) != 0) {
        return 0U;
    }

    cursor = key + prefix_len;
    if (*cursor < '0' || *cursor > '9') {
        return 0U;
    }

    index = strtoul(cursor, &end, 10);
    if (end == NULL || end == cursor ||
        index < (unsigned long)min_index ||
        index > (unsigned long)max_index) {
        return 0U;
    }

    if (out_index != NULL) {
        *out_index = (uint32_t)index;
    }
    if (out_suffix != NULL) {
        *out_suffix = end;
    }
    return 1U;
}

static uint8_t config_menu_config_path_is_firmware_default(const char *value)
{
    return (uint8_t)(value == NULL ||
                     value[0] == '\0' ||
                     config_menu_str_ieq(value, "firmware") != 0U);
}

/* Returns 1 and stores the value if key is a browser.lastdir.* entry. */
static uint8_t config_menu_parse_browser_lastdir(config_menu_t *menu,
                                                 const char *key,
                                                 const char *value)
{
    uint8_t i;

    for (i = 0U; i < CONFIG_BROWSER_CAT_COUNT; ++i) {
        if (strcmp(key, k_browser_lastdir_keys[i]) == 0) {
            config_menu_copy_text(menu->browser_last_dir[i],
                                  sizeof(menu->browser_last_dir[i]), value);
            return 1U;
        }
    }
    return 0U;
}

static uint8_t config_menu_output_mode_text(const char *value)
{
    for (uint8_t mode = 0U; mode < DISPLAY_MODE_COUNT; ++mode) {
        if (config_menu_str_ieq(value, display_mode_get(mode)->name) != 0U) {
            return mode;
        }
    }
    return DISPLAY_MODE_DEFAULT;
}

static void config_menu_cycle_output_mode(config_menu_t *menu, int8_t delta)
{
    /* UI order is separate from the fixed PL preset IDs. */
    static const uint8_t order[DISPLAY_MODE_COUNT] = { 0U, 1U, 2U, 5U, 3U, 4U };
    const uint8_t mode = config_menu_output_mode(menu);
    if (menu == NULL) {
        return;
    }
    for (uint8_t i = 0U; i < DISPLAY_MODE_COUNT; ++i) {
        if (order[i] == mode) {
            const uint8_t next = (delta < 0) ?
                ((i == 0U) ? DISPLAY_MODE_COUNT - 1U : i - 1U) :
                (uint8_t)((i + 1U) % DISPLAY_MODE_COUNT);
            menu->output_mode = order[next];
            return;
        }
    }
}

static uint8_t config_menu_size_multiplier_text(const char *value)
{
    if (config_menu_str_ieq(value, "1") != 0U) {
        return 1U;
    }
    if (config_menu_str_ieq(value, "2") != 0U) {
        return 2U;
    }
    return 0U;
}

static const char *config_menu_size_multiplier_config(const config_menu_t *menu)
{
    const uint8_t multiplier = config_menu_size_multiplier(menu);
    return (multiplier == 1U) ? "1" : ((multiplier == 2U) ? "2" : "max");
}

static void config_menu_cycle_size_multiplier(config_menu_t *menu, int8_t delta)
{
    const uint8_t current = config_menu_size_multiplier(menu);
    const uint8_t maximum = display_mode_max_multiplier(config_menu_output_mode(menu));
    if (menu == NULL) {
        return;
    }
    if (delta < 0) {
        menu->size_multiplier = (current == 0U || current > maximum) ?
            maximum : current - 1U;
    } else {
        menu->size_multiplier = (current >= maximum) ? 0U : current + 1U;
    }
}

static void config_menu_parse_key_value(config_menu_t *menu, const char *key, const char *value)
{
    uint32_t i;
    const char *suffix;

    if (menu == NULL || key == NULL || value == NULL) {
        return;
    }

    if (strcmp(key, "appletini.config.version") == 0) {
        return;
    } else if (strcmp(key, "boot.menu.seconds") == 0) {
        if (config_menu_str_ieq(value, "menu") != 0U) {
            menu->boot_timeout_mode = CONFIG_BOOT_TIMEOUT_OPEN_MENU;
        } else if (config_menu_str_ieq(value, "unlimited") != 0U ||
                   config_menu_str_ieq(value, "always") != 0U) {
            /* "always" is the old name for the unlimited-wait mode. */
            menu->boot_timeout_mode = CONFIG_BOOT_TIMEOUT_UNLIMITED;
        } else if (strtoul(value, NULL, 10) == 5UL) {
            menu->boot_timeout_mode = CONFIG_BOOT_TIMEOUT_5S;
        } else {
            menu->boot_timeout_mode = CONFIG_BOOT_TIMEOUT_3S;
        }
    } else if (strcmp(key, "boot.device") == 0) {
        if (config_menu_str_ieq(value, "disk2") != 0U) {
            menu->boot_device = CONFIG_BOOT_DEVICE_DISK2;
        } else {
            menu->boot_device = CONFIG_BOOT_DEVICE_SMARTPORT;
        }
    } else if (strcmp(key, "onee.standalone.persisted") == 0) {
        menu->onee_persisted_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "onee.video.standard") == 0) {
        menu->onee_video_50hz =
            (config_menu_str_ieq(value, "PAL") != 0U) ? 1U : 0U;
    } else if (strcmp(key, "video.resolution") == 0) {
        menu->output_mode = config_menu_output_mode_text(value);
    } else if (strcmp(key, "video.size_multiplier") == 0) {
        menu->size_multiplier = config_menu_size_multiplier_text(value);
    } else if (strcmp(key, "video.scanlines") == 0) {
        menu->scanlines_mode = config_menu_scanlines_text(value);
    } else if (strcmp(key, "video.pixel_mask") == 0) {
        menu->video_pixel_mask = config_menu_video_pixel_mask_text(value);
    } else if (strcmp(key, "video.brightness") == 0) {
        menu->video_tone.brightness = (int8_t)config_menu_tone_value(value, -100, 100, 0);
    } else if (strcmp(key, "video.black_level") == 0) {
        menu->video_tone.black_level = (int8_t)config_menu_tone_value(
            value, -VIDEO_BLACK_LEVEL_LIMIT, VIDEO_BLACK_LEVEL_LIMIT, 0);
    } else if (strcmp(key, "video.contrast") == 0) {
        menu->video_tone.contrast = (uint8_t)config_menu_tone_value(value, 0, 200, 100);
    } else if (strcmp(key, "video.gamma") == 0) {
        menu->video_tone.gamma = (uint8_t)config_menu_tone_value(value, 50, 250, 100);
    } else if (strcmp(key, "video.output") == 0) {
        menu->video_output_mono = config_menu_video_output_text_value(value);
    } else if (strcmp(key, "video.mono.color") == 0) {
        menu->video_mono_color = config_menu_video_mono_color_value(value);
    } else if (strcmp(key, "video.color.mode") == 0 ||
               strcmp(key, "video.crt_blending") == 0) {
        config_menu_parse_video_color_setting(menu, key, value);
    } else if (strcmp(key, "video.dhgr.col140m") == 0) {
        menu->dhgr_col140m_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "video.video7.monochrome") == 0) {
        menu->video7_auto_mono_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "video.ghosting") == 0) {
        menu->video_ghosting_strength = config_menu_video_ghosting_text(value);
    } else if (strcmp(key, "video.blending.horizontal") == 0 ||
               strcmp(key, "video.smoothing.horizontal") == 0) {
        config_menu_parse_video_horizontal_setting(menu, key, value);
    } else if (strcmp(key, "video.blending.vertical") == 0 ||
               strcmp(key, "video.smoothing.vertical") == 0) {
        config_menu_parse_video_vertical_setting(menu, key, value);
    } else if (strcmp(key, "video.blur") == 0) {
        menu->video_blur_strength = config_menu_video_blur_text(value);
        menu->video_filter_explicit |= VIDEO_FILTER_EXPLICIT_BLUR;
    } else if (strcmp(key, "video.glow") == 0) {
        menu->video_glow_strength = config_menu_video_glow_text(value);
    } else if (strcmp(key, "video.dot.bleed") == 0) {
        menu->video_dot_bleed = config_menu_video_dot_bleed_text(value);
        menu->video_filter_explicit |= VIDEO_FILTER_EXPLICIT_DOT;
    } else if (strcmp(key, "video.format.badge") == 0) {
        menu->format_badge_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "video.border.enabled") == 0) {
        menu->border_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "video.border.color") == 0) {
        menu->border_color = apple_video_iigs_border_color_clamp(
            (uint8_t)strtoul(value, NULL, 0));
    } else if (strcmp(key, "video.border.outside") == 0) {
        menu->border_flood =
            (config_menu_str_ieq(value, "flood") != 0u) ? 1u : 0u;
    } else if (strcmp(key, "video.debug.overlay") == 0) {
        menu->show_debugging = config_menu_bool_text(value);
    } else if (strcmp(key, "video.bezel.visible") == 0) {
        menu->show_bezel = config_menu_bool_text(value);
    } else if (strcmp(key, "video.bezel.path") == 0) {
        if (config_menu_config_path_is_firmware_default(value) != 0U) {
            menu->bezel_path[0] = '\0';
        } else {
            config_menu_copy_text(menu->bezel_path,
                                  sizeof(menu->bezel_path),
                                  value);
        }
    } else if (strcmp(key, "video.rom") == 0) {
        if (config_menu_config_path_is_firmware_default(value) != 0U) {
            menu->video_rom_path[0] = '\0';
        } else {
            config_menu_copy_text(menu->video_rom_path,
                                  sizeof(menu->video_rom_path),
                                  value);
        }
    } else if (config_menu_parse_browser_lastdir(menu, key, value) != 0U) {
        /* stored into browser_last_dir[] */
    } else if (config_menu_parse_indexed_config_key(
                   key, "smartport.disk.", 1U, SMARTPORT_DEVICE_COUNT,
                   &i, &suffix) != 0U) {
        if (strcmp(suffix, ".path") == 0) {
            config_menu_copy_text(menu->smartport_disk_paths[i - 1U],
                                  sizeof(menu->smartport_disk_paths[i - 1U]),
                                  value);
        } else if (strcmp(suffix, ".enabled") == 0) {
            menu->smartport_slots[i - 1U] = config_menu_bool_text(value);
        }
    } else if (strcmp(key, "applicard.slot5.enabled") == 0) {
        menu->applicard_slot5_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "slot5.processor") == 0) {
        menu->slot5_processor =
            (config_menu_str_ieq(value, "TRANSPORTER") != 0U) ?
                CONFIG_SLOT5_PROCESSOR_TRANSPORTER :
            (config_menu_str_ieq(value, "AD8088") != 0U) ?
                CONFIG_SLOT5_PROCESSOR_AD8088 : CONFIG_SLOT5_PROCESSOR_Z80;
    } else if (strcmp(key, "applicard.resource.max") == 0) {
        menu->applicard_resource_max = config_menu_bool_text(value);
    } else if (strcmp(key, "vtw.enabled") == 0) {
        menu->vtw_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "vtw.iigs.local_ram") == 0) {
        // Older profiles used zero for motherboard RAM.
        menu->vtw_iigs_ram = strcmp(value, "14") == 0 ? GS_RAM_14MB : GS_RAM_8MB;
    } else if (strcmp(key, "vtw.iigs.video_mirror") == 0) {
        menu->vtw_iigs_video_mirror = !config_menu_str_ieq(value, "off");
    } else if (strcmp(key, "vtw.iigs.speed") == 0) {
        char *end;
        unsigned long speed = strtoul(value, &end, 10);
        menu->vtw_iigs_speed = end != value && *end == '\0' && speed < VTW_GS_SPEED_COUNT ?
                                (uint8_t)speed : VTW_GS_DEFAULT_INDEX;
    } else if (strcmp(key, "vtw.cpu") == 0) {
        menu->vtw_cpu = config_menu_str_ieq(value, "65C02") ? VTW_CPU_65C02 :
                        strcmp(value, "65816") == 0 ? VTW_CPU_65816 : VTW_CPU_DEFAULT;
    } else if (strcmp(key, "vtw.c074.ignore") == 0) {
        menu->vtw_ignore_c074 = config_menu_bool_text(value);
    } else if (strcmp(key, "vtw.disk2.acceleration.disabled") == 0) {
        menu->vtw_disable_disk2_accel = config_menu_bool_text(value);
    } else if (strcmp(key, "vtw.speed.mode") == 0 || strcmp(key, "vtw.65816.speed.mode") == 0) {
        vtw_speed_t *speed = strcmp(key, "vtw.speed.mode") == 0 ?
                                 &menu->vtw_65c02_speed : &menu->vtw_65816_speed;
        unsigned long mode = strtoul(value, NULL, 10);
        speed->mode = (mode <= CARD_CTRL_VTW_SPEED_TURBO) ?
                                  (uint8_t)mode : CARD_CTRL_VTW_SPEED_FULL;
    } else if (strcmp(key, "vtw.turbo.enabled") == 0) {
        menu->vtw_turbo_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "vtw.slug.key") == 0) {
        menu->vtw_slug_key_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "vtw.iiplus.buttons") == 0) {
        menu->vtw_iiplus_buttons = config_menu_bool_text(value);
    } else if (strcmp(key, "vtw.slowdown.mask") == 0) {
        menu->vtw_slowdown_mask =
            (uint16_t)(strtoul(value, NULL, 0) & 0x3FFUL);
    } else if (strcmp(key, "vtw.slowdown.cycles") == 0) {
        unsigned long c = strtoul(value, NULL, 10);
        menu->vtw_slowdown_cycles = (c > 0xFFFFUL) ? 0xFFFFU : (uint16_t)c;
    } else if (strcmp(key, "vtw.pace.divider") == 0 || strcmp(key, "vtw.65816.pace.divider") == 0) {
        vtw_speed_t *speed = strcmp(key, "vtw.pace.divider") == 0 ?
                                 &menu->vtw_65c02_speed : &menu->vtw_65816_speed;
        unsigned long div = strtoul(value, NULL, 10);
        if (div < 2UL) {
            div = 2UL;
        } else if (div > 255UL) {
            div = 255UL;
        }
        speed->divider = (uint8_t)div;
    } else if (strcmp(key, "disk2.slot6.enabled") == 0) {
        menu->disk2_slot6_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "disk2.activity.visible") == 0) {
        menu->disk2_activity_visible = config_menu_bool_text(value);
    } else if (strcmp(key, "disk2.sound.volume") == 0) {
        menu->disk2_sound_volume =
            config_menu_disk2_sound_volume_clamp(strtoul(value, NULL, 10));
    } else if (config_menu_parse_indexed_config_key(
                   key, "disk2.drive.", 1U, 2U, &i, &suffix) != 0U) {
        if (strcmp(suffix, ".path") == 0) {
            config_menu_copy_text(menu->disk2_disk_paths[i - 1U],
                                  sizeof(menu->disk2_disk_paths[i - 1U]),
                                  value);
        } else if (strncmp(suffix, ".slot.", 6U) == 0) {
            char *end = NULL;
            unsigned long slot = strtoul(suffix + 6U, &end, 10);
            if (end != NULL &&
                strcmp(end, ".enabled") == 0 &&
                slot >= 1UL && slot <= 4UL) {
                menu->disk2_slots[i - 1U][slot - 1UL] =
                    config_menu_bool_text(value);
            }
        }
    } else if (config_menu_parse_joystick(menu, key, value) != 0U) {
        /* Joystick settings use the same global and profile config files. */
    } else if (config_menu_parse_usb_binding(menu, key, value) != 0U) {
        /* Handled by USB menu binding settings. */
    } else if (config_menu_phasor_parse_setting(menu, key, value) != 0U) {
        /* Handled by the Phasor tab module. */
    } else if (config_menu_parse_slot2(menu, key, value) != 0U) {
        /* Slot 2 personality and sources, including the old mouse alias. */
    } else if (strcmp(key, "mouse.sensitivity") == 0) {
        menu->mouse_sensitivity =
            config_menu_mouse_sensitivity_clamp(strtoul(value, NULL, 10));
    } else if (strcmp(key, "smartport.supersprite.enabled") == 0) {
        menu->supersprite_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "usb.sdd.stream.enabled") == 0) {
        menu->sdd_stream_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "ethernet.slot1.enabled") == 0) {
        menu->ethernet_slot1_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "printing.ssc.enabled") == 0) {
        menu->ssc_slot1_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "ethernet.config.enabled") == 0) {
        menu->ethernet_config_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "ethernet.address.mode") == 0) {
        menu->ethernet_address_mode = config_menu_ethernet_address_mode_value(value);
    } else if (strcmp(key, "ethernet.mac") == 0) {
        (void)config_menu_parse_mac(value, menu->ethernet_config.mac);
    } else if (strcmp(key, "ethernet.ip") == 0) {
        (void)config_menu_parse_ipv4(value, menu->ethernet_config.ip);
    } else if (strcmp(key, "ethernet.subnet") == 0) {
        (void)config_menu_parse_ipv4(value, menu->ethernet_config.subnet);
    } else if (strcmp(key, "ethernet.gateway") == 0) {
        (void)config_menu_parse_ipv4(value, menu->ethernet_config.gateway);
    } else if (strcmp(key, "ethernet.dns") == 0) {
        (void)config_menu_parse_ipv4(value, menu->ethernet_config.dns);
    } else if (strcmp(key, "clock.enabled") == 0) {
        menu->clock_enabled = config_menu_bool_text(value);
    } else if (strcmp(key, "ram.enabled") == 0) {
        menu->ram_enabled = config_menu_bool_text(value);
        menu->ramworks_enabled = menu->ram_enabled;
    } else if (strcmp(key, "ram.ramworks16mb") == 0) {
        menu->ramworks_16mb = config_menu_bool_text(value);
    } else if (strcmp(key, "ram.vtw_private") == 0) {
        menu->vtw_private_ram = config_menu_bool_text(value);
    } else if (strcmp(key, "smartport.ram32.enabled") == 0) {
        menu->sp_ramdisk_enabled = config_menu_bool_text(value);
    }
}

static int config_menu_build_settings(config_menu_t *menu, int global_cfg, char *buffer)
{
    int len = 0;
    uint8_t ok = 1U;
    char ethernet_mac[18];
    char ethernet_ip[16];
    char ethernet_subnet[16];
    char ethernet_gateway[16];
    char ethernet_dns[16];
    /* Scratch for one quoted path value at a time (see config_menu_quote_path).
     * No single APPEND_CFG below passes two path args, so reuse is safe. */
    char path_val[CONFIG_MENU_PATH_LEN + 3U];
    config_menu_format_mac(menu->ethernet_config.mac,
                           ethernet_mac,
                           sizeof(ethernet_mac));
    config_menu_format_ipv4(menu->ethernet_config.ip,
                            ethernet_ip,
                            sizeof(ethernet_ip));
    config_menu_format_ipv4(menu->ethernet_config.subnet,
                            ethernet_subnet,
                            sizeof(ethernet_subnet));
    config_menu_format_ipv4(menu->ethernet_config.dns, ethernet_dns, sizeof(ethernet_dns));
    config_menu_format_ipv4(menu->ethernet_config.gateway,
                            ethernet_gateway,
                            sizeof(ethernet_gateway));

#define APPEND_CFG(...) do { \
        if (ok != 0U) { \
            ok = config_menu_appendf(buffer, APPLETINI_CFG_MAX, &len, __VA_ARGS__); \
        } \
    } while (0)

    APPEND_CFG("appletini.config.version=%u\n"
               "boot.menu.seconds=%s\n"
               "boot.device=%s\n"
               "video.resolution=%s\n"
               "video.size_multiplier=%s\n"
               "video.scanlines=%s\n"
               "video.pixel_mask=%s\n"
               "video.brightness=%d\n"
               "video.black_level=%d\n"
               "video.contrast=%u\n"
               "video.gamma=%u\n"
               "video.output=%s\n"
               "video.mono.color=%s\n"
               "video.color.mode=%s\n"
               "video.dhgr.col140m=%s\n"
               "video.video7.monochrome=%s\n"
               "video.ghosting=%s\n"
               "video.blur=%s\n"
               "video.glow=%s\n"
               "video.dot.bleed=%s\n"
               "video.format.badge=%s\n"
               "video.border.enabled=%s\n"
               "video.border.color=%u\n"
               "video.border.outside=%s\n"
               "video.debug.overlay=%s\n"
               "video.bezel.visible=%s\n"
               "video.bezel.path=%s\n",
               (unsigned)APPLETINI_CFG_VERSION,
               (menu->boot_timeout_mode == CONFIG_BOOT_TIMEOUT_OPEN_MENU) ? "MENU" :
               (menu->boot_timeout_mode == CONFIG_BOOT_TIMEOUT_UNLIMITED) ? "UNLIMITED" :
               ((menu->boot_timeout_mode == CONFIG_BOOT_TIMEOUT_5S) ? "5" : "3"),
               (menu->boot_device == CONFIG_BOOT_DEVICE_DISK2) ? "DISK2" : "SMARTPORT",
               display_mode_get(config_menu_output_mode(menu))->name,
               config_menu_size_multiplier_config(menu),
               config_menu_scanlines_config(menu->scanlines_mode),
               config_menu_video_pixel_mask_config(menu->video_pixel_mask),
               (int)menu->video_tone.brightness,
               (int)menu->video_tone.black_level,
               (unsigned)menu->video_tone.contrast,
               (unsigned)menu->video_tone.gamma,
               (menu->video_output_mono != 0U) ? "MONOCHROME" : "COLOR",
               config_menu_video_mono_color_config(menu->video_mono_color),
               config_menu_video_color_mode_config(menu->video_color_mode),
               config_menu_on_off(menu->dhgr_col140m_enabled),
               config_menu_on_off(menu->video7_auto_mono_enabled),
               config_menu_video_ghosting_config(menu->video_ghosting_strength),
               config_menu_video_blur_config(menu->video_blur_strength),
               config_menu_video_glow_config(menu->video_glow_strength),
               config_menu_video_dot_bleed_config(menu->video_dot_bleed),
               config_menu_on_off(menu->format_badge_enabled),
               config_menu_on_off(menu->border_enabled),
               (unsigned)apple_video_iigs_border_color_clamp(menu->border_color),
               (menu->border_flood != 0u) ? "FLOOD" : "BEZEL",
               config_menu_on_off(menu->show_debugging),
               config_menu_on_off(menu->show_bezel),
               (menu->bezel_path[0] != '\0')
                   ? config_menu_quote_path(menu->bezel_path,
                                            path_val, sizeof(path_val))
                   : "FIRMWARE");

    /* Physical installation and the standalone latch belong to the working config. */
    if (global_cfg) {

        APPEND_CFG("onee.standalone.persisted=%s\n",
                   config_menu_on_off(menu->onee_persisted_enabled));
    }
    APPEND_CFG("onee.video.standard=%s\n",
               (menu->onee_video_50hz != 0U) ? "PAL" : "NTSC");

    APPEND_CFG("video.rom=%s\n",
               (menu->video_rom_path[0] != '\0')
                   ? config_menu_quote_path(menu->video_rom_path,
                                            path_val, sizeof(path_val))
                   : "FIRMWARE");

    for (uint32_t cat = 0U; cat < CONFIG_BROWSER_CAT_COUNT; ++cat) {
        APPEND_CFG("%s=%s\n",
                   k_browser_lastdir_keys[cat],
                   config_menu_quote_path(menu->browser_last_dir[cat],
                                          path_val, sizeof(path_val)));
    }

    for (uint32_t device = 0U; device < SMARTPORT_DEVICE_COUNT; ++device) {
        APPEND_CFG("smartport.disk.%u.path=%s\n",
                   (unsigned)(device + 1U),
                   config_menu_quote_path(menu->smartport_disk_paths[device],
                                          path_val, sizeof(path_val)));
    }
    for (uint32_t device = 0U; device < SMARTPORT_DEVICE_COUNT; ++device) {
        APPEND_CFG("smartport.disk.%u.enabled=%s\n",
                   (unsigned)(device + 1U),
                   config_menu_on_off(menu->smartport_slots[device]));
    }

    APPEND_CFG("disk2.slot6.enabled=%s\n"
               "disk2.activity.visible=%s\n"
               "disk2.sound.volume=%u\n"
               "disk2.drive.1.path=%s\n",
               config_menu_on_off(menu->disk2_slot6_enabled),
               config_menu_on_off(menu->disk2_activity_visible),
               (unsigned)config_menu_disk2_sound_volume_clamp(menu->disk2_sound_volume),
               config_menu_quote_path(menu->disk2_disk_paths[0],
                                      path_val, sizeof(path_val)));
    APPEND_CFG("disk2.drive.2.path=%s\n",
               config_menu_quote_path(menu->disk2_disk_paths[1],
                                      path_val, sizeof(path_val)));

    for (uint32_t drive = 0U; drive < 2U; ++drive) {
        for (uint32_t slot = 0U; slot < 4U; ++slot) {
            APPEND_CFG("disk2.drive.%u.slot.%u.enabled=%s\n",
                       (unsigned)(drive + 1U),
                       (unsigned)(slot + 1U),
                       config_menu_on_off(menu->disk2_slots[drive][slot]));
        }
    }

    APPEND_CFG("slot2.card=%s\n", config_menu_slot2_card_config(menu->slot2_card));
    APPEND_CFG("slot2.displaced=%s\n", config_menu_slot2_card_config(menu->slot2_displaced));
    char mouse_source[USB_CONTROLLER_IDENTITY_TEXT_BYTES];
    (void)usb_controller_identity_format(&menu->mouse_source, mouse_source, sizeof(mouse_source));
    APPEND_CFG("slot2.mouse.source=%s\n", mouse_source);
    for (uint32_t player = 0U; player < 4U; ++player) {
        APPEND_CFG("slot2.player%u.device=%s\n", (unsigned)(player + 1U),
                   config_menu_slot2_device_config(menu->slot2_player_devices[player]));
    }

    /* Keep the old key safe when the SD card is used with older firmware. */
    APPEND_CFG("mouse.slot2.enabled=%s\n"
               "mouse.sensitivity=%u\n"
               "applicard.slot5.enabled=%s\n"
               "slot5.processor=%s\n"
               "applicard.resource.max=%s\n"
               "vtw.enabled=%s\n"
               "vtw.iigs.local_ram=%u\n"
               "vtw.iigs.video_mirror=%s\n"
               "vtw.iigs.speed=%u\n"
               "vtw.cpu=%s\n"
               "vtw.c074.ignore=%s\n"
               "vtw.disk2.acceleration.disabled=%s\n"
               "vtw.turbo.enabled=%s\n"
               "vtw.speed.mode=%u\n"
               "vtw.pace.divider=%u\n"
               "vtw.65816.speed.mode=%u\n"
               "vtw.65816.pace.divider=%u\n"
               "vtw.slug.key=%s\n"
               "vtw.iiplus.buttons=%s\n"
               "vtw.slowdown.mask=0x%X\n"
               "vtw.slowdown.cycles=%u\n",
               config_menu_on_off(menu->slot2_card == SLOT2_CARD_MOUSE),
               (unsigned)menu->mouse_sensitivity,
               config_menu_on_off(menu->applicard_slot5_enabled),
               menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_TRANSPORTER ?
                   "TRANSPORTER" :
               menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 ?
                   "AD8088" : "Z80",
               config_menu_on_off(menu->applicard_resource_max),
               config_menu_on_off(menu->vtw_enabled),
               menu->vtw_iigs_ram == GS_RAM_14MB ? 14U : 8U,
               config_menu_on_off(menu->vtw_iigs_video_mirror),
               (unsigned)menu->vtw_iigs_speed,
               vtw_cpu_name(menu->vtw_cpu),
               config_menu_on_off(menu->vtw_ignore_c074),
               config_menu_on_off(menu->vtw_disable_disk2_accel),
               config_menu_on_off(menu->vtw_turbo_enabled),
               (unsigned)menu->vtw_65c02_speed.mode,
               (unsigned)menu->vtw_65c02_speed.divider,
               (unsigned)menu->vtw_65816_speed.mode,
               (unsigned)menu->vtw_65816_speed.divider,
               config_menu_on_off(menu->vtw_slug_key_enabled),
               config_menu_on_off(menu->vtw_iiplus_buttons),
               (unsigned)menu->vtw_slowdown_mask,
               (unsigned)menu->vtw_slowdown_cycles);

    for (uint32_t paddle = 0U; paddle < 4U; ++paddle) {
        char joystick_line[384];
        config_menu_joystick_config_line(menu, paddle, joystick_line, sizeof(joystick_line));
        APPEND_CFG("%s", joystick_line);
    }

    for (uint32_t i = 0U; i < VTW_KEY_COUNT; ++i) {
        APPEND_CFG("%s=%s\n", k_vtw_key_names[i],
                   config_menu_usb_binding_source_config(CONFIG_USB_KEY_SOURCE(menu->vtw_keys[i])));
    }

    for (uint32_t binding = 0U;
         binding < CONFIG_MENU_USB_BIND_ACTION_COUNT;
         ++binding) {
        APPEND_CFG("%s=%s\n",
                   k_usb_binding_config_keys[binding],
                   config_menu_usb_binding_source_config(
                       config_menu_usb_binding_source_clamp_for_action(
                       binding,
                       menu->usb_menu_bindings[binding])));
    }

    if (ok != 0U) {
        ok = config_menu_phasor_append_settings(menu, buffer, APPLETINI_CFG_MAX, &len);
    }

    APPEND_CFG("smartport.ram32.enabled=%s\n"
               "smartport.supersprite.enabled=%s\n"
               "usb.sdd.stream.enabled=%s\n"
               "printing.ssc.enabled=%s\n"
               "ethernet.slot1.enabled=%s\n"
               "ethernet.config.enabled=%s\n"
               "ethernet.address.mode=%s\n"
               "ethernet.mac=%s\n"
               "ethernet.ip=%s\n"
               "ethernet.subnet=%s\n"
               "ethernet.gateway=%s\n"
               "ethernet.dns=%s\n"
               "clock.enabled=%s\n"
               "ram.enabled=%s\n"
               "ram.ramworks16mb=%s\n"
               "ram.vtw_private=%s\n",
               config_menu_on_off(menu->sp_ramdisk_enabled),
               config_menu_on_off(menu->supersprite_enabled),
               config_menu_on_off(menu->sdd_stream_enabled),
               config_menu_on_off(menu->ssc_slot1_enabled),
               config_menu_on_off(menu->ethernet_slot1_enabled),
               config_menu_on_off(menu->ethernet_config_enabled),
               config_menu_ethernet_address_mode_text(menu->ethernet_address_mode),
               ethernet_mac,
               ethernet_ip,
               ethernet_subnet,
               ethernet_gateway,
               ethernet_dns,
               config_menu_on_off(menu->clock_enabled),
               config_menu_on_off(menu->ram_enabled),
               config_menu_on_off(menu->ramworks_16mb),
               config_menu_on_off(menu->vtw_private_ram));

    if (!global_cfg) APPEND_CFG("appletini.config.end=%u\n", APPLETINI_CFG_VERSION);
#undef APPEND_CFG
    return ok ? len : 0;
}

uint8_t config_menu_save_settings_to_path(config_menu_t *menu,
                                           const char *path,
                                           const char *success_status)
{
    FRESULT fr;
    char buffer[APPLETINI_CFG_MAX];
    const uint8_t global_cfg =
        (path != NULL && strcmp(path, APPLETINI_CFG_PATH) == 0) ? 1U : 0U;

    if (menu == NULL || path == NULL || path[0] == '\0') {
        return 0U;
    }
    if (menu->usb0_sd_remote_active || menu->ethernet_ftp_sd_remote_active ||
        !sd_volume_local()) {
        if (global_cfg) {
            menu->sd_save_deferred = 1U;
            config_menu_set_status(menu, 1U, "SETTINGS IN RAM - WAITING FOR SD CARD");
            menu->session_only = 1U;
        }
        return 0U;
    }

    if (!uthernet2_mac_is_valid(menu->ethernet_config.mac)) {
        if (global_cfg) menu->session_only = 1U;
        config_menu_set_status(menu, 1U, "INVALID MAC ADDRESS - CONFIG NOT SAVED");
        return 0U;
    }
    int len = config_menu_build_settings(menu, global_cfg, buffer);
    if (len <= 0) {
        if (global_cfg) menu->session_only = 1U;
        config_menu_set_status(menu, 1U, "CONFIG BUFFER FULL: SETTINGS ACTIVE FOR THIS SESSION");
        return 0U;
    }

    fr = config_menu_replace_cfg(path, buffer, (UINT)len);
    if (fr != FR_OK) {
        if (global_cfg) menu->session_only = 1U;
        config_menu_set_sd_error(menu, "CONFIG WRITE FAILED", fr);
        return 0U;
    }
    if (global_cfg) {
        menu->sd_save_deferred = 0U;
        menu->settings_loaded = 1U;
        menu->session_only = 0U;
    }
    if (success_status != NULL) {
        config_menu_set_status(menu, 0U, success_status);
    }
    return 1U;
}

uint8_t config_menu_save_settings(config_menu_t *menu)
{
    if (config_menu_save_settings_to_path(menu, APPLETINI_CFG_PATH,
                                          "WROTE 0:/appletini_cfg.txt"))
        return CONFIG_SAVED;
    return menu && menu->sd_save_deferred ? CONFIG_SAVE_DEFERRED : CONFIG_SAVE_FAILED;
}

uint8_t config_menu_flush_settings(config_menu_t *menu)
{
    if (menu == NULL) {
        return 0U;
    }
    /* Edits save at once. A session-only change cannot be silently discarded. */
    if (menu->session_only == 0U && menu->onee_persist_write_failed == 0U) {
        return 1U;
    }
    return config_menu_save_settings_to_path(menu, APPLETINI_CFG_PATH, NULL);
}

void config_menu_refresh_multiboot(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->multiboot_ready = 0U;
    menu->multiboot_present_mask = 0U;
    menu->startup_firmware = MB_PRODUCT_APPLETINI;
    if (menu->platform.get_multiboot_status != NULL) {
        menu->multiboot_ready = menu->platform.get_multiboot_status(
            menu->platform.ctx, &menu->multiboot_present_mask,
            &menu->startup_firmware);
    }
}

void config_menu_refresh_golden_boot(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    (void)snprintf(menu->golden_boot_version,
                   sizeof(menu->golden_boot_version), "Unknown");
    if (menu->platform.get_golden_boot_version != NULL) {
        menu->platform.get_golden_boot_version(menu->platform.ctx,
            menu->golden_boot_version, sizeof(menu->golden_boot_version));
        menu->golden_boot_version[sizeof(menu->golden_boot_version) - 1U] = '\0';
        if (menu->golden_boot_version[0] == '\0') {
            (void)snprintf(menu->golden_boot_version,
                           sizeof(menu->golden_boot_version), "Unknown");
        }
    }
    menu->golden_boot_file_present =
        menu->platform.get_golden_boot_file_present != NULL ?
        (menu->platform.get_golden_boot_file_present(menu->platform.ctx) != 0U) : 0U;
    menu->golden_boot_update_allowed =
        menu->platform.get_golden_boot_update_allowed != NULL ?
        (menu->platform.get_golden_boot_update_allowed(menu->platform.ctx) != 0U) : 0U;
}

void config_menu_golden_boot_update_finished(config_menu_t *menu, const char *error)
{
    if (menu == NULL) {
        return;
    }
    menu->golden_boot_update_pending = 0U;
    menu->golden_boot_update_confirm = 0U;
    menu->golden_boot_confirm_update = 0U;
    config_menu_refresh_golden_boot(menu);
    config_menu_set_status(menu, 1U,
        error != NULL && error[0] != '\0' ? error : "GOLDEN BOOT UPDATE FAILED");
}

static uint8_t config_menu_online_update_busy(const config_menu_t *menu)
{
    return menu->online_update_download_pending != 0U ||
        menu->online_update_install_pending != 0U ||
        menu->online_update.state == ONLINE_UPDATE_DOWNLOADING ||
        menu->online_update.state == ONLINE_UPDATE_VERIFYING;
}

static void config_menu_update_wait_status(config_menu_t *menu)
{
    const uint8_t timeout = menu->online_update.check_timeout;
    uint8_t wait = timeout ? timeout : menu->online_update.check_wait;
    const char *text;

    if (wait == ONLINE_UPDATE_WAIT_QUEUED && menu->ethernet_dhcp_pending)
        wait = ONLINE_UPDATE_WAIT_DHCP;
    switch (wait) {
    case ONLINE_UPDATE_WAIT_LINK:
        text = timeout ? "UPDATE CHECK TIMED OUT - NO ETHERNET LINK" :
                         "UPDATE CHECK WAITING FOR ETHERNET LINK";
        break;
    case ONLINE_UPDATE_WAIT_IP:
        text = timeout ? "UPDATE CHECK TIMED OUT - NO IP ADDRESS" :
                         "UPDATE CHECK WAITING FOR IP ADDRESS";
        break;
    case ONLINE_UPDATE_WAIT_DHCP:
    case ONLINE_UPDATE_WAIT_DHCP_RETRY:
        text = timeout ? "UPDATE CHECK TIMED OUT - NO DHCP LEASE" :
               wait == ONLINE_UPDATE_WAIT_DHCP_RETRY ? "DHCP FAILED - RETRY UPDATE CHECK" :
                                                       "GETTING IP ADDRESS FOR UPDATE CHECK";
        break;
    case ONLINE_UPDATE_WAIT_QUEUED:
        text = timeout ? "UPDATE CHECK TIMED OUT - RETRY IN ABOUT" : "UPDATE CHECK QUEUED";
        break;
    default:
        return;
    }
    config_menu_set_status(menu, timeout || wait == ONLINE_UPDATE_WAIT_DHCP_RETRY, text);
}

uint8_t config_menu_poll_online_update(config_menu_t *menu)
{
    online_update_snapshot_t status;
    online_update_snapshot_t comparison;
    uint8_t changed;
    uint8_t redraw;
    uint8_t previous_state;
    if (menu == NULL || menu->platform.get_online_update_status == NULL) {
        return 0U;
    }
    memset(&status, 0, sizeof(status));
    menu->platform.get_online_update_status(menu->platform.ctx, &status);
    status.installed_f[sizeof(status.installed_f) - 1U] = '\0';
    status.installed_b[sizeof(status.installed_b) - 1U] = '\0';
    status.latest_f[sizeof(status.latest_f) - 1U] = '\0';
    status.latest_b[sizeof(status.latest_b) - 1U] = '\0';
    status.detail[sizeof(status.detail) - 1U] = '\0';
    status.stage[sizeof(status.stage) - 1U] = '\0';
    comparison = menu->online_update;
    /* Queue changes must redraw without replaying a previous result, e.g.
     * a verified download that the user can still install after a timeout. */
    const uint8_t queue_changed = comparison.check_wait != status.check_wait ||
                                  comparison.check_timeout != status.check_timeout;
    comparison.check_wait = status.check_wait;
    comparison.check_timeout = status.check_timeout;
    changed = (uint8_t)(memcmp(&comparison, &status, sizeof(status)) != 0);
    comparison.received = status.received;
    comparison.total = status.total;
    comparison.elapsed_ms = status.elapsed_ms;
    comparison.bytes_per_second = status.bytes_per_second;
    comparison.sd_writes = status.sd_writes;
    redraw = (uint8_t)(queue_changed || memcmp(&comparison, &status, sizeof(status)) != 0);
    previous_state = menu->online_update.state;
    menu->online_update = status;
    if (previous_state != status.state && (status.state == ONLINE_UPDATE_CHECKING ||
        status.state == ONLINE_UPDATE_DOWNLOADING)) {
        menu->online_update_ui_error[0] = '\0';
    }
    if (previous_state != status.state && status.state == ONLINE_UPDATE_CHECKING) {
        config_menu_set_status(menu, 0U, "CHECKING GITHUB FOR UPDATES");
    } else if (previous_state != status.state && status.state == ONLINE_UPDATE_VERIFYING) {
        config_menu_set_status(menu, 0U, "VERIFYING UPDATE");
    }
    if (changed != 0U && (status.state == ONLINE_UPDATE_FAILED ||
        status.state == ONLINE_UPDATE_CANCELLED || status.state == ONLINE_UPDATE_READY ||
        (previous_state != status.state && (status.state == ONLINE_UPDATE_CURRENT ||
                                           status.state == ONLINE_UPDATE_AVAILABLE)))) {
        menu->online_update_download_pending = 0U;
        if (status.state != ONLINE_UPDATE_READY) {
            menu->online_update_install_pending = 0U;
        }
        config_menu_set_status(menu, status.state == ONLINE_UPDATE_FAILED,
            status.detail[0] != '\0' ? status.detail :
            (status.state == ONLINE_UPDATE_READY ? "UPDATE DOWNLOADED AND VERIFIED" :
             status.state == ONLINE_UPDATE_CANCELLED ? "UPDATE CANCELLED" :
             status.state == ONLINE_UPDATE_CURRENT ? "NO NEWER STABLE UPDATE" :
             status.state == ONLINE_UPDATE_AVAILABLE ? "UPDATE AVAILABLE" : "UPDATE FAILED"));
    }
    /* A fresh request can arrive with the first snapshot of the last result.
     * Show the new wait in the footer and keep the result in About. */
    if (queue_changed && menu->ethernet_slot1_enabled && menu->active)
        config_menu_update_wait_status(menu);
    /* Main paints progress periodically using its monotonic clock. Counter
     * changes alone must not turn every socket read into a full UI redraw. */
    return redraw;
}

void config_menu_online_update_finished(config_menu_t *menu, const char *error)
{
    if (menu == NULL) {
        return;
    }
    menu->online_update_confirm = 0U;
    menu->online_update_confirm_update = 0U;
    menu->online_update_download_pending = 0U;
    menu->online_update_install_pending = 0U;
    config_menu_refresh_golden_boot(menu);
    (void)config_menu_poll_online_update(menu);
    config_menu_set_status(menu, 1U,
        error != NULL && error[0] != '\0' ? error : "UPDATE INSTALL FAILED");
    (void)snprintf(menu->online_update_ui_error,
        sizeof(menu->online_update_ui_error), "%s", menu->status);
}

static uint8_t config_menu_online_update_allowed(const config_menu_t *menu, uint8_t kind)
{
    if (menu->platform.get_online_update_allowed != NULL)
        return menu->platform.get_online_update_allowed(menu->platform.ctx, kind);
    return menu->golden_boot_update_allowed;
}

static void config_menu_start_online_update(config_menu_t *menu, uint8_t kind)
{
    const uint8_t staged = (uint8_t)(menu->online_update.state == ONLINE_UPDATE_READY &&
                                    menu->online_update.kind == kind);
    config_menu_refresh_golden_boot(menu);
    if (config_menu_online_update_busy(menu) != 0U || kind >= ONLINE_UPDATE_KIND_COUNT ||
        menu->online_update.state == ONLINE_UPDATE_CHECKING) {
        return;
    }
    if (!config_menu_online_update_allowed(menu, kind)) {
        config_menu_set_status(menu, 1U, "UPDATE FROM INITIAL BOOT MENU OR ISOLATED ONE//e");
        return;
    }
    if (staged == 0U && menu->ethernet_slot1_enabled == 0U) {
        config_menu_set_status(menu, 1U, "ENABLE ETHERNET FOR ONLINE UPDATES");
        return;
    }
    if ((staged == 0U && ((menu->online_update.available_mask & (1U << kind)) == 0U ||
         menu->platform.request_online_update_download == NULL)) ||
        (staged != 0U && menu->platform.request_online_update_install == NULL)) {
        config_menu_set_status(menu, 1U, "CHECK FOR UPDATES FIRST");
        return;
    }
    menu->online_update_confirm = 1U;
    menu->online_update_confirm_update = 0U;
    menu->online_update_confirm_kind = kind;
    menu->online_update_confirm_install = staged;
    config_menu_set_status(menu, 0U, staged != 0U ?
        "CONFIRM INSTALL AND RESTART" : "CONFIRM DOWNLOAD, INSTALL AND RESTART");
}

static uint8_t config_menu_online_update_check_allowed(const config_menu_t *menu)
{
    return menu->platform.get_online_update_check_allowed == NULL ||
           menu->platform.get_online_update_check_allowed(menu->platform.ctx);
}

static void config_menu_online_update_check(config_menu_t *menu)
{
    const uint8_t wait = menu->online_update.check_wait;
    if (menu->online_update.state != ONLINE_UPDATE_CHECKING &&
        !config_menu_online_update_check_allowed(menu)) {
        config_menu_set_status(menu, 1U, "CHECK FOR UPDATES FROM INITIAL BOOT MENU");
        return;
    }
    if (menu->online_update.state == ONLINE_UPDATE_CHECKING ||
        (menu->ethernet_slot1_enabled && wait != ONLINE_UPDATE_WAIT_NONE &&
         (wait != ONLINE_UPDATE_WAIT_DHCP_RETRY || menu->ethernet_dhcp_pending))) {
        if (menu->platform.cancel_online_update != NULL) {
            menu->platform.cancel_online_update(menu->platform.ctx);
            (void)config_menu_poll_online_update(menu);
            if (wait != ONLINE_UPDATE_WAIT_NONE)
                config_menu_set_status(menu, 0U, "UPDATE CHECK CANCELLED");
        }
        return;
    }
    if (config_menu_online_update_busy(menu) != 0U) {
        return;
    }
    if (menu->ethernet_slot1_enabled == 0U) {
        config_menu_set_status(menu, 1U, "ENABLE ETHERNET FOR ONLINE UPDATES");
        return;
    }
    if (menu->platform.request_online_update_check == NULL ||
        menu->platform.request_online_update_check(menu->platform.ctx) != 0) {
        config_menu_set_status(menu, 1U, "UPDATE CHECK UNAVAILABLE");
    } else {
        menu->online_update_ui_error[0] = '\0';
        (void)config_menu_poll_online_update(menu);
    }
}

static uint8_t config_menu_online_update_handle_input(config_menu_t *menu, ui_input_t input)
{
    if (config_menu_online_update_busy(menu) != 0U) {
        if (menu->online_update_install_pending == 0U &&
            (input.key == UI_KEY_ESC || input.key == UI_KEY_BACK ||
             input.key == UI_KEY_MENU || input.key == UI_KEY_ENTER) &&
            menu->platform.cancel_online_update != NULL) {
            menu->platform.cancel_online_update(menu->platform.ctx);
            config_menu_set_status(menu, 0U, "CANCELLING UPDATE DOWNLOAD");
        }
        return 1U;
    }
    if (menu->online_update_confirm == 0U) {
        return 0U;
    }
    switch (input.key) {
    case UI_KEY_ESC:
    case UI_KEY_BACK:
    case UI_KEY_MENU:
        menu->online_update_confirm = 0U;
        menu->online_update_confirm_update = 0U;
        config_menu_set_status(menu, 0U, "UPDATE CANCELLED");
        break;
    case UI_KEY_LEFT:
    case UI_KEY_UP:
    case UI_KEY_SHIFT_TAB:
        menu->online_update_confirm_update = 0U;
        break;
    case UI_KEY_RIGHT:
    case UI_KEY_DOWN:
    case UI_KEY_TAB:
        menu->online_update_confirm_update = 1U;
        break;
    case UI_KEY_ENTER:
        if (menu->online_update_confirm_update == 0U) {
            menu->online_update_confirm = 0U;
            config_menu_set_status(menu, 0U, "UPDATE CANCELLED");
        } else {
            const uint8_t kind = menu->online_update_confirm_kind;
            const uint8_t install = menu->online_update_confirm_install;
            int result = -1;
            config_menu_refresh_golden_boot(menu);
            if (!config_menu_online_update_allowed(menu, kind)) {
                config_menu_online_update_finished(menu, "UPDATE NO LONGER SAFE; RETURN TO INITIAL BOOT MENU");
                break;
            }
            if (install != 0U && menu->platform.request_online_update_install != NULL) {
                result = menu->platform.request_online_update_install(menu->platform.ctx, kind);
            } else if (install == 0U && menu->platform.request_online_update_download != NULL) {
                result = menu->platform.request_online_update_download(menu->platform.ctx, kind);
            }
            menu->online_update_confirm = 0U;
            if (result != 0) {
                config_menu_online_update_finished(menu, "UPDATE REQUEST FAILED");
            } else {
                menu->online_update_ui_error[0] = '\0';
                menu->online_update_install_pending = install;
                menu->online_update_download_pending = (uint8_t)(install == 0U);
                config_menu_set_status(menu, 0U, install != 0U ?
                    "SAVING MEDIA AND INSTALLING UPDATE" : "DOWNLOADING UPDATE; BACK CANCELS");
            }
        }
        break;
    default:
        break;
    }
    return 1U;
}

static void config_menu_start_golden_boot_update(config_menu_t *menu)
{
    config_menu_refresh_golden_boot(menu);
    if (menu->golden_boot_file_present == 0U) {
        config_menu_set_status(menu, 1U, "BOOT.BIN NOT AVAILABLE ON SD");
        return;
    }
    if (menu->golden_boot_update_allowed == 0U) {
        config_menu_set_status(menu, 1U, "Update Golden Boot from the initial boot menu");
        return;
    }
    if (menu->platform.request_golden_boot_update == NULL) {
        config_menu_set_status(menu, 1U, "GOLDEN BOOT UPDATE UNAVAILABLE");
        return;
    }
    menu->golden_boot_update_confirm = 1U;
    menu->golden_boot_confirm_update = 0U;
    config_menu_set_status(menu, 0U, "CONFIRM GOLDEN BOOT UPDATE");
}

static uint8_t config_menu_golden_boot_handle_input(config_menu_t *menu, ui_input_t input)
{
    if (menu->golden_boot_update_pending != 0U) {
        return 1U;
    }
    if (menu->golden_boot_update_confirm == 0U) {
        return 0U;
    }
    switch (input.key) {
    case UI_KEY_ESC:
    case UI_KEY_BACK:
    case UI_KEY_MENU:
        menu->golden_boot_update_confirm = 0U;
        menu->golden_boot_confirm_update = 0U;
        config_menu_set_status(menu, 0U, "GOLDEN BOOT UPDATE CANCELLED");
        break;
    case UI_KEY_LEFT:
    case UI_KEY_UP:
    case UI_KEY_SHIFT_TAB:
        menu->golden_boot_confirm_update = 0U;
        break;
    case UI_KEY_RIGHT:
    case UI_KEY_DOWN:
    case UI_KEY_TAB:
        menu->golden_boot_confirm_update = 1U;
        break;
    case UI_KEY_ENTER:
        /* The opening Enter/OK and its repeats only select Cancel. A separate
         * navigation action is required to choose Update and reboot. */
        if (menu->golden_boot_confirm_update == 0U) {
            menu->golden_boot_update_confirm = 0U;
            config_menu_set_status(menu, 0U, "GOLDEN BOOT UPDATE CANCELLED");
        } else {
            config_menu_refresh_golden_boot(menu);
            if (menu->golden_boot_file_present == 0U) {
                config_menu_golden_boot_update_finished(menu, "BOOT.BIN NO LONGER AVAILABLE");
            } else if (menu->golden_boot_update_allowed == 0U) {
                config_menu_golden_boot_update_finished(menu,
                    "Update Golden Boot from the initial boot menu");
            } else if (menu->platform.request_golden_boot_update == NULL ||
                menu->platform.request_golden_boot_update(menu->platform.ctx) != 0) {
                config_menu_golden_boot_update_finished(menu, "GOLDEN BOOT UPDATE UNAVAILABLE");
            } else {
                menu->golden_boot_update_confirm = 0U;
                menu->golden_boot_update_pending = 1U;
                config_menu_set_status(menu, 0U, "CHECKING BOOT.BIN AND SAVING MEDIA");
            }
        }
        break;
    default:
        break;
    }
    return 1U;
}

static void config_menu_reboot_golden_updater(config_menu_t *menu)
{
    if (menu->platform.request_firmware_switch == NULL ||
        menu->platform.request_firmware_switch(
            menu->platform.ctx, CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER) != 0) {
        config_menu_set_status(menu, 1U, "GOLDEN UPDATER REBOOT UNAVAILABLE");
        return;
    }
    config_menu_set_status(menu, 0U, "SAVING MEDIA FOR GOLDEN UPDATER");
}

static void config_menu_cycle_startup_firmware(config_menu_t *menu)
{
    uint32_t product;
    uint8_t bit;

    config_menu_refresh_multiboot(menu);
    product = menu->startup_firmware == MB_PRODUCT_MULTITINI ?
        MB_PRODUCT_APPLETINI : MB_PRODUCT_MULTITINI;
    bit = product == MB_PRODUCT_APPLETINI ? 1U : 2U;
    if (menu->multiboot_ready == 0U ||
        (menu->multiboot_present_mask & bit) == 0U ||
        menu->platform.set_startup_firmware == NULL) {
        config_menu_set_status(menu, 1U,
            menu->multiboot_ready == 0U ? "MULTIBOOT GOLDEN REQUIRED" :
            "OTHER FIRMWARE NOT INSTALLED");
        return;
    }
    if (menu->platform.set_startup_firmware(menu->platform.ctx, product) != 0) {
        config_menu_refresh_multiboot(menu);
        config_menu_set_status(menu, 1U, "STARTUP FIRMWARE WRITE FAILED");
        return;
    }
    config_menu_refresh_multiboot(menu);
    config_menu_set_status(menu, 0U, "STARTUP FIRMWARE SAVED IN FLASH");
}

static void config_menu_switch_firmware(config_menu_t *menu)
{
    config_menu_refresh_multiboot(menu);
    if (menu->multiboot_ready == 0U ||
        (menu->multiboot_present_mask & 2U) == 0U ||
        menu->platform.request_firmware_switch == NULL) {
        config_menu_set_status(menu, 1U,
            menu->multiboot_ready == 0U ? "MULTIBOOT GOLDEN REQUIRED" :
            "MULTITINI NOT INSTALLED");
        return;
    }
    if (menu->platform.request_firmware_switch(
            menu->platform.ctx, MB_PRODUCT_MULTITINI) != 0) {
        config_menu_set_status(menu, 1U, "FIRMWARE SWITCH UNAVAILABLE");
        return;
    }
    config_menu_set_status(menu, 0U, "CHECKING MULTITINI AND SAVING MEDIA");
}

static void config_menu_load_settings(config_menu_t *menu)
{
    FIL file;
    FRESULT fr;
    UINT bytes_read = 0U;
    char buffer[APPLETINI_CFG_MAX];
    char *line;
    uint32_t cfg_version = 0U;

    if (menu == NULL) {
        return;
    }

    fr = config_menu_open_cfg(&file, FA_READ);
    if (fr == FR_NO_FILE) {
        config_menu_save_settings(menu);
        if (menu->session_only == 0U) {
            menu->settings_loaded = 1U;
            config_menu_set_status(menu, 0U, "CREATED 0:/appletini_cfg.txt");
        }
        return;
    }
    if (fr != FR_OK) {
        menu->settings_loaded = 0U;
        menu->session_only = 1U;
        config_menu_set_sd_error(menu, "CONFIG READ OPEN FAILED", fr);
        return;
    }

    fr = f_read(&file, buffer, sizeof(buffer) - 1U, &bytes_read);
    if (fr == FR_OK && (bytes_read != f_size(&file) || memchr(buffer, '\0', bytes_read)))
        fr = FR_DISK_ERR;
    if (f_close(&file) != FR_OK && fr == FR_OK) fr = FR_DISK_ERR;
    if (fr != FR_OK) {
        menu->settings_loaded = 0U;
        menu->session_only = 1U;
        config_menu_set_sd_error(menu, "CONFIG READ FAILED", fr);
        return;
    }

    config_menu_t *live = menu;
    menu = config_menu_stage_settings(live);
    menu->vtw_iigs_speed = VTW_GS_DEFAULT_INDEX;
    menu->vtw_iigs_ram = GS_RAM_8MB;
    menu->vtw_iigs_video_mirror = 1U;
    menu->vtw_cpu = VTW_CPU_DEFAULT;
    menu->vtw_65816_speed = (vtw_speed_t)VTW_65816_DEFAULT_SPEED;
    /* Each file must opt in; a missing key never inherits TURBO permission. */
    menu->vtw_turbo_enabled = CONFIG_DEFAULT_VTW_TURBO_ENABLED;
    config_menu_slot2_reset(menu);
    /* Old files use Max even if an earlier SD read failed and the user changed it. */
    menu->size_multiplier = 0U;
    menu->video_legacy_horizontal = APPLETINI_VIDEO_BLUR_OFF;
    menu->video_filter_explicit = 0U;
    menu->video_blur_strength = CONFIG_DEFAULT_VIDEO_BLUR_STRENGTH;
    menu->video_dot_bleed = CONFIG_DEFAULT_VIDEO_DOT_BLEED;
    menu->video_legacy_vertical = APPLETINI_VIDEO_BLUR_OFF;
    menu->video_smoothing_explicit = 0U;
    menu->video_legacy_crt_blending = 0U;
    menu->video_legacy_crt_explicit = 0U;
    menu->video_blending_vertical_explicit = 0U;
    menu->video_blending_horizontal_explicit = 0U;
    menu->video_pixel_mask = CONFIG_DEFAULT_VIDEO_PIXEL_MASK;
    menu->video_tone = VIDEO_TONE_DEFAULT;
    buffer[bytes_read] = '\0';
    line = strtok(buffer, "\r\n");
    while (line != NULL) {
        char *value = NULL;
        char *key = config_menu_parse_config_line(line, &value);
        if (key != NULL) {
            if (strcmp(key, "appletini.config.version") == 0) {
                cfg_version = (uint32_t)strtoul(value, NULL, 10);
            }
            if (strcmp(key, "host.iigs.slot3") != 0) {
                config_menu_parse_key_value(menu, key, value);
            }
        }
        line = strtok(NULL, "\r\n");
    }

    config_menu_resolve_video_blending(menu);
    config_menu_coerce_phasor_slot(menu);
    config_menu_coerce_boot_device(menu);
    config_menu_coerce_video_output(menu);
    config_menu_coerce_video_ghosting(menu);
    config_menu_coerce_video_blur(menu);
    config_menu_coerce_video_glow(menu);
    config_menu_coerce_video_dot_bleed(menu);
    config_menu_coerce_format_badge(menu);
    config_menu_coerce_border(menu);
    config_menu_coerce_ethernet(menu);
    config_menu_coerce_vtw_speed(menu);
    config_menu_migrate_vtw_slowdown_mask(menu);
    config_menu_usb_bindings_coerce(menu);
    menu->settings_loaded = 1U;
    menu->session_only = 0U;
    if (!config_menu_accept_settings(live, menu)) return;
    menu = live;
    if (cfg_version < APPLETINI_CFG_VERSION) {
        config_menu_save_settings(menu);
        if (menu->session_only == 0U) {
            config_menu_set_status(menu, 0U, "UPDATED 0:/appletini_cfg.txt");
        }
    } else {
        config_menu_set_status(menu, 0U, "LOADED 0:/appletini_cfg.txt");
    }
}

static void config_menu_restore_onee_intent(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }

    // Publish the saved standard while ONE//e is still stopped. The PL then
    // starts a restored session with the right cadence from its first cycle.
    if (menu->platform.set_onee_video_50hz != NULL) {
        menu->platform.set_onee_video_50hz(menu->platform.ctx,
                                           menu->onee_video_50hz);
    }
    if (menu->platform.restore_onee_mode_intent != NULL) {
        menu->platform.restore_onee_mode_intent(
            menu->platform.ctx, menu->onee_persisted_enabled);
    }
}

/* Retry an unloaded configuration when the menu opens or an SD card is
 * inserted. Either event may make 0:/appletini_cfg.txt readable. */
void config_menu_retry_settings_if_needed(config_menu_t *menu)
{
    if (menu == NULL || menu->settings_loaded != 0U || http_download_active()) {
        return;
    }

    config_menu_load_settings(menu);
    config_menu_restore_onee_intent(menu);
    config_menu_apply_runtime(menu);
    if (menu->settings_loaded != 0U) {
        (void)config_menu_apply_ethernet_config(menu, 0U);
    }
    config_menu_apply_bezel(menu);
    config_menu_apply_video_rom(menu);
}

static uint8_t config_menu_days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t days[12] = {
        31U, 28U, 31U, 30U, 31U, 30U,
        31U, 31U, 30U, 31U, 30U, 31U
    };
    const uint8_t leap = (uint8_t)(((year % 4U) == 0U &&
                                    (((year % 100U) != 0U) || ((year % 400U) == 0U))) ? 1U : 0U);

    if (month < 1U || month > 12U) {
        return 31U;
    }
    if (month == 2U && leap != 0U) {
        return 29U;
    }
    return days[month - 1U];
}

static void config_menu_clock_default(config_menu_t *menu)
{
    if (menu == NULL || menu->clock_time.valid != 0U) {
        return;
    }

    menu->clock_time.year = 2026U;
    menu->clock_time.month = 1U;
    menu->clock_time.day = 1U;
    menu->clock_time.hour = 0U;
    menu->clock_time.min = 0U;
    menu->clock_time.sec = 0U;
    menu->clock_time.wday = rtc_pcf8563_weekday_from_ymd(menu->clock_time.year,
                                                         menu->clock_time.month,
                                                         menu->clock_time.day);
    menu->clock_time.valid = 1U;
    menu->clock_time.status = 0U;
}

static void config_menu_clock_clamp(config_menu_t *menu)
{
    uint8_t max_day;

    if (menu == NULL) {
        return;
    }

    config_menu_clock_default(menu);
    if (menu->clock_time.year < 2000U || menu->clock_time.year > 2099U) {
        menu->clock_time.year = 2026U;
    }
    if (menu->clock_time.month < 1U || menu->clock_time.month > 12U) {
        menu->clock_time.month = 1U;
    }
    max_day = config_menu_days_in_month(menu->clock_time.year, menu->clock_time.month);
    if (menu->clock_time.day < 1U || menu->clock_time.day > max_day) {
        menu->clock_time.day = max_day;
    }
    if (menu->clock_time.hour > 23U) {
        menu->clock_time.hour = 0U;
    }
    if (menu->clock_time.min > 59U) {
        menu->clock_time.min = 0U;
    }
    if (menu->clock_time.sec > 59U) {
        menu->clock_time.sec = 0U;
    }
    menu->clock_time.wday = rtc_pcf8563_weekday_from_ymd(menu->clock_time.year,
                                                         menu->clock_time.month,
                                                         menu->clock_time.day);
    menu->clock_time.valid = 1U;
    menu->clock_time.status = 0U;
}

static uint16_t config_menu_adjust_u16_wrap(uint16_t value,
                                            uint16_t min_value,
                                            uint16_t max_value,
                                            int8_t delta)
{
    if (delta < 0) {
        return (value <= min_value) ? max_value : (uint16_t)(value - 1U);
    }
    return (value >= max_value) ? min_value : (uint16_t)(value + 1U);
}

static uint8_t config_menu_adjust_u8_wrap(uint8_t value,
                                          uint8_t min_value,
                                          uint8_t max_value,
                                          int8_t delta)
{
    if (delta < 0) {
        return (value <= min_value) ? max_value : (uint8_t)(value - 1U);
    }
    return (value >= max_value) ? min_value : (uint8_t)(value + 1U);
}

static uint8_t config_menu_adjust_clock_field(config_menu_t *menu, int8_t delta)
{
    uint8_t max_day;

    if (menu == NULL || menu->tab != CONFIG_TAB_CLOCK ||
        menu->item_focus < 2U || menu->item_focus > 7U) {
        return 0U;
    }

    config_menu_clock_clamp(menu);
    switch (menu->item_focus) {
    case 2U:
        menu->clock_time.year =
            config_menu_adjust_u16_wrap(menu->clock_time.year,
                                        2000U,
                                        2099U,
                                        delta);
        break;
    case 3U:
        menu->clock_time.month =
            config_menu_adjust_u8_wrap(menu->clock_time.month, 1U, 12U, delta);
        break;
    case 4U:
        max_day = config_menu_days_in_month(menu->clock_time.year,
                                            menu->clock_time.month);
        menu->clock_time.day =
            config_menu_adjust_u8_wrap(menu->clock_time.day, 1U, max_day, delta);
        break;
    case 5U:
        menu->clock_time.hour =
            config_menu_adjust_u8_wrap(menu->clock_time.hour, 0U, 23U, delta);
        break;
    case 6U:
        menu->clock_time.min =
            config_menu_adjust_u8_wrap(menu->clock_time.min, 0U, 59U, delta);
        break;
    case 7U:
        menu->clock_time.sec =
            config_menu_adjust_u8_wrap(menu->clock_time.sec, 0U, 59U, delta);
        break;
    default:
        return 0U;
    }

    config_menu_clock_clamp(menu);
    return 1U;
}

static void config_menu_reset_settings_only(config_menu_t *menu)
{
    const uint8_t usb_bindings_editable =
        (menu != NULL) ? menu->usb_bindings_editable : 1U;

    if (menu == NULL) {
        return;
    }

    menu->boot_timeout_mode = CONFIG_DEFAULT_BOOT_TIMEOUT_MODE;
    menu->boot_device = CONFIG_DEFAULT_BOOT_DEVICE;
    menu->onee_video_50hz = CONFIG_DEFAULT_ONEE_VIDEO_50HZ;
    menu->output_mode = DISPLAY_MODE_DEFAULT;
    menu->size_multiplier = 0U;
    menu->scanlines_mode = CONFIG_DEFAULT_SCANLINES_MODE;
    menu->video_output_mono = CONFIG_DEFAULT_VIDEO_OUTPUT_MONO;
    menu->video_mono_color = CONFIG_DEFAULT_VIDEO_MONO_COLOR;
    menu->video_color_mode = CONFIG_DEFAULT_VIDEO_COLOR_MODE;
    menu->video_legacy_crt_blending = 0U;
    menu->video_legacy_crt_explicit = 0U;
    menu->video_blending_vertical_explicit = 0U;
    menu->video_blending_horizontal_explicit = 0U;
    menu->video_pixel_mask = CONFIG_DEFAULT_VIDEO_PIXEL_MASK;
    menu->video_tone = VIDEO_TONE_DEFAULT;
    menu->video7_auto_mono_enabled = CONFIG_DEFAULT_VIDEO7_AUTO_MONO_ENABLED;
    menu->dhgr_col140m_enabled = CONFIG_DEFAULT_DHGR_COL140M_ENABLED;
    menu->video_ghosting_strength = CONFIG_DEFAULT_VIDEO_GHOSTING_STRENGTH;
    menu->video_blur_strength = CONFIG_DEFAULT_VIDEO_BLUR_STRENGTH;
    menu->video_glow_strength = CONFIG_DEFAULT_VIDEO_GLOW_STRENGTH;
    menu->video_dot_bleed = CONFIG_DEFAULT_VIDEO_DOT_BLEED;
    menu->format_badge_enabled = CONFIG_DEFAULT_FORMAT_BADGE_ENABLED;
    menu->border_enabled = CONFIG_DEFAULT_BORDER_ENABLED;
    menu->border_color = CONFIG_DEFAULT_BORDER_COLOR;
    menu->border_flood = CONFIG_DEFAULT_BORDER_FLOOD;
    menu->clean_video_phase_cycles = CONFIG_DEFAULT_CLEAN_VIDEO_PHASE_CYCLES;
    menu->pal_video_phase_cycles = CONFIG_DEFAULT_PAL_VIDEO_PHASE_CYCLES;
    menu->video_rom_path[0] = '\0';
    menu->show_debugging = CONFIG_DEFAULT_SHOW_DEBUGGING;
    menu->show_bezel = CONFIG_DEFAULT_SHOW_BEZEL;
    menu->bezel_path[0] = '\0';

    memset(menu->smartport_slots, 0, sizeof(menu->smartport_slots));
    memset(menu->smartport_disk_paths, 0, sizeof(menu->smartport_disk_paths));
    for (uint8_t device = 1U; device <= SMARTPORT_DEVICE_COUNT; ++device) {
        config_menu_default_smartport_path(device,
                                           menu->smartport_disk_paths[device - 1U],
                                           sizeof(menu->smartport_disk_paths[device - 1U]));
    }
    menu->smartport_slots[0] = CONFIG_DEFAULT_SMARTPORT_DISK1_ENABLED;

    menu->disk2_slot6_enabled = CONFIG_DEFAULT_DISK2_SLOT6_ENABLED;
    menu->applicard_slot5_enabled = CONFIG_DEFAULT_APPLICARD_SLOT5_ENABLED;
    menu->slot5_processor = CONFIG_DEFAULT_SLOT5_PROCESSOR;
    menu->applicard_resource_max = 0U;
    menu->vtw_enabled = CONFIG_DEFAULT_VTW_ENABLED;
    menu->vtw_iigs_speed = VTW_GS_DEFAULT_INDEX;
    menu->vtw_iigs_ram = GS_RAM_8MB;
    menu->vtw_iigs_video_mirror = 1U;
    menu->vtw_cpu = VTW_CPU_DEFAULT;
    menu->vtw_65816_speed = (vtw_speed_t)VTW_65816_DEFAULT_SPEED;
    menu->vtw_65c02_speed.mode = CONFIG_DEFAULT_VTW_SPEED_MODE;
    menu->vtw_turbo_enabled = CONFIG_DEFAULT_VTW_TURBO_ENABLED;
    menu->vtw_65c02_speed.divider = CONFIG_DEFAULT_VTW_PACE_DIVIDER;
    menu->vtw_ignore_c074 = CONFIG_DEFAULT_VTW_IGNORE_C074;
    menu->vtw_disable_disk2_accel = CONFIG_DEFAULT_VTW_DISABLE_D2_ACCEL;
    menu->vtw_slug_key_enabled = CONFIG_DEFAULT_VTW_SLUG_KEY;
    menu->vtw_iiplus_buttons = CONFIG_DEFAULT_VTW_IIPLUS_BUTTONS;
    memcpy(menu->vtw_keys, k_vtw_key_defaults, sizeof(menu->vtw_keys));
    menu->vtw_slowdown_mask = CONFIG_DEFAULT_VTW_SLOWDOWN_MASK;
    menu->vtw_slowdown_cycles = CONFIG_DEFAULT_VTW_SLOWDOWN_CYCLES;
    menu->disk2_activity_visible = CONFIG_DEFAULT_DISK2_ACTIVITY_VISIBLE;
    menu->disk2_sound_volume = CONFIG_DEFAULT_DISK2_SOUND_VOLUME;
    memset(menu->disk2_slots, 0, sizeof(menu->disk2_slots));
    memset(menu->disk2_disk_paths, 0, sizeof(menu->disk2_disk_paths));
    memset(menu->browser_last_dir, 0, sizeof(menu->browser_last_dir));

    config_menu_slot2_reset(menu);
    menu->mouse_sensitivity = CONFIG_DEFAULT_MOUSE_SENSITIVITY;
    menu->supersprite_enabled = 0U;
    menu->sdd_stream_enabled = 0U;
    menu->usb0_sd_remote_active = 0U;
    menu->mockingboard_slot4_enabled = CONFIG_DEFAULT_MOCKINGBOARD_SLOT4_ENABLED;
    config_menu_phasor_set_defaults(menu);
    menu->ethernet_slot1_enabled = CONFIG_DEFAULT_ETHERNET_SLOT1_ENABLED;
    menu->ssc_slot1_enabled = CONFIG_DEFAULT_SSC_SLOT1_ENABLED;
    menu->ethernet_config_enabled = CONFIG_DEFAULT_ETHERNET_CONFIG_ENABLED;
    menu->ethernet_address_mode = CONFIG_DEFAULT_ETHERNET_ADDRESS_MODE;
    menu->ethernet_edit_index = 0U;
    menu->ethernet_dhcp_pending = 0U;
    menu->ethernet_dhcp_acquired = 0U;
    menu->ethernet_dhcp_report = 0U;
    menu->ethernet_ftp_sd_remote_active = 0U;
    uthernet2_default_config(&menu->ethernet_config);
    menu->clock_enabled = CONFIG_DEFAULT_CLOCK_ENABLED;
    menu->ram_enabled = CONFIG_DEFAULT_RAM_ENABLED;
    menu->ramworks_enabled = menu->ram_enabled;
    menu->ramworks_16mb = 0U;
    menu->vtw_private_ram = 0U;
    menu->sp_ramdisk_enabled = CONFIG_DEFAULT_SP_RAMDISK_ENABLED;
    config_menu_usb_bindings_set_defaults(menu);
    onee_input_service_default_joystick_config(&menu->joystick_config);
    menu->usb_bindings_editable = usb_bindings_editable;
    menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
}

/* Check the parsed choices against the writer's spelling and ranges.
 * Older profiles may omit keys. Keep unknown keys forward compatible. */
static int config_menu_valid_profile(config_menu_t *menu, char *raw, uint32_t version)
{
    static char expected[APPLETINI_CFG_MAX];
    char *keys[256], *values[256];
    unsigned count = 0, matched = 0;
    int ended = 0;
    if (version > APPLETINI_CFG_VERSION ||
        (menu->applicard_slot5_enabled && menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 &&
         menu->vtw_enabled) || !config_menu_build_settings(menu, 0, expected)) return 0;

    for (char *line = strtok(expected, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (count >= sizeof(keys) / sizeof(keys[0])) return 0;
        keys[count] = config_menu_parse_config_line(line, &values[count]);
        if (keys[count]) ++count;
    }
    for (char *line = strtok(raw, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        line = config_menu_trim(line);
        if (!line || !*line || *line == '#') continue;
        if (ended) return 0;
        char *value;
        char *key = config_menu_parse_config_line(line, &value);
        if (!key) return 0;
        for (unsigned i = 0; i < count; ++i) {
            if (strcmp(key, keys[i])) continue;
            if (!values[i]) return 0;
            if (!strcmp(key, "appletini.config.version")) {
                char *end;
                if (!version || *value < '0' || *value > '9' ||
                    strtoul(value, &end, 10) != version || *end) return 0;
            } else if (!config_menu_str_ieq(value, values[i])) {
                return 0;
            }
            if (!strcmp(key, "appletini.config.end")) ended = 1;
            values[i] = NULL;
            ++matched;
            break;
        }
    }
    return version == APPLETINI_CFG_VERSION ? ended && matched == count : !ended && matched;
}

/* Locate one key while the profile parser validates the whole file. */
typedef struct {
    const char *key;
    char text[APPLETINI_CFG_MAX];
    size_t start, end;
} profile_edit_t;

static uint8_t config_menu_read_settings_from_path(config_menu_t *menu,
                                                   const char *path,
                                                   uint8_t reset_first,
                                                   profile_edit_t *edit)
{
    FIL file;
    FRESULT fr;
    UINT bytes_read = 0U;
    char buffer[APPLETINI_CFG_MAX];
    static char original[APPLETINI_CFG_MAX];
    char *line;
    uint32_t cfg_version = 0U;

    if (menu == NULL || path == NULL || path[0] == '\0') {
        return 0U;
    }

    fr = config_menu_open_path(&file, path, FA_READ);
    if (fr != FR_OK) {
        menu->settings_loaded = 0U;
        menu->session_only = 1U;
        config_menu_set_sd_error(menu, "CONFIG READ OPEN FAILED", fr);
        return 0U;
    }

    fr = f_read(&file, buffer, sizeof(buffer) - 1U, &bytes_read);
    if (fr == FR_OK && (bytes_read != f_size(&file) || memchr(buffer, '\0', bytes_read)))
        fr = FR_DISK_ERR;
    if (f_close(&file) != FR_OK && fr == FR_OK) fr = FR_DISK_ERR;
    if (fr != FR_OK) {
        menu->settings_loaded = 0U;
        menu->session_only = 1U;
        config_menu_set_sd_error(menu, "CONFIG READ FAILED", fr);
        return 0U;
    }

    if (reset_first != 0U) {
        config_menu_reset_settings_only(menu);
    }

    menu->vtw_iigs_speed = VTW_GS_DEFAULT_INDEX;
    menu->vtw_iigs_ram = GS_RAM_8MB;
    menu->vtw_iigs_video_mirror = 1U;
    menu->vtw_cpu = VTW_CPU_DEFAULT;
    menu->vtw_65816_speed = (vtw_speed_t)VTW_65816_DEFAULT_SPEED;
    /* Each file must opt in; a missing key never inherits TURBO permission. */
    menu->vtw_turbo_enabled = CONFIG_DEFAULT_VTW_TURBO_ENABLED;
    config_menu_slot2_reset(menu);
    menu->video_legacy_horizontal = APPLETINI_VIDEO_BLUR_OFF;
    menu->video_filter_explicit = 0U;
    menu->video_blur_strength = CONFIG_DEFAULT_VIDEO_BLUR_STRENGTH;
    menu->video_dot_bleed = CONFIG_DEFAULT_VIDEO_DOT_BLEED;
    menu->video_legacy_vertical = APPLETINI_VIDEO_BLUR_OFF;
    menu->video_smoothing_explicit = 0U;
    menu->video_legacy_crt_blending = 0U;
    menu->video_legacy_crt_explicit = 0U;
    menu->video_blending_vertical_explicit = 0U;
    menu->video_blending_horizontal_explicit = 0U;
    menu->video_pixel_mask = CONFIG_DEFAULT_VIDEO_PIXEL_MASK;
    menu->video_tone = VIDEO_TONE_DEFAULT;
    buffer[bytes_read] = '\0';
    memcpy(original, buffer, bytes_read + 1U);
    if (edit) {
        memcpy(edit->text, buffer, bytes_read + 1U);
        edit->start = edit->end = bytes_read;
    }
    line = strtok(buffer, "\r\n");
    while (line != NULL) {
        char *value = NULL;
        char *key = config_menu_parse_config_line(line, &value);
        if (key != NULL) {
            if (strcmp(key, "appletini.config.version") == 0) {
                cfg_version = (uint32_t)strtoul(value, NULL, 10);
            }
            if (edit && !strcmp(edit->key, key)) {
                edit->start = (size_t)(line - buffer);
                edit->end = edit->start + strcspn(edit->text + edit->start, "\r\n");
            }
            /* Profiles restore video cadence without changing the
             * standalone enable latch. */
            if (strcmp(key, "onee.standalone.persisted") != 0) {
                config_menu_parse_key_value(menu, key, value);
            }
        }
        line = strtok(NULL, "\r\n");
    }

    config_menu_resolve_video_blending(menu);
    config_menu_coerce_phasor_slot(menu);
    config_menu_coerce_boot_device(menu);
    config_menu_coerce_video_output(menu);
    config_menu_coerce_video_ghosting(menu);
    config_menu_coerce_video_blur(menu);
    config_menu_coerce_video_glow(menu);
    config_menu_coerce_video_dot_bleed(menu);
    config_menu_coerce_format_badge(menu);
    config_menu_coerce_border(menu);
    config_menu_coerce_ethernet(menu);
    config_menu_coerce_vtw_speed(menu);
    config_menu_migrate_vtw_slowdown_mask(menu);
    config_menu_usb_bindings_coerce(menu);
    if (!config_menu_valid_profile(menu, original, cfg_version)) {
        config_menu_set_status(menu, 1U, "INVALID PROFILE SETTINGS");
        return 0U;
    }
    menu->settings_loaded = 1U;
    menu->session_only = 0U;
    return 1U;
}

uint8_t config_menu_save_profile_settings(config_menu_t *menu,
                                          const char *profile_dir)
{
    char cfg_path[CONFIG_MENU_PATH_LEN];

    if (menu == NULL || profile_dir == NULL || profile_dir[0] == '\0') {
        return 0U;
    }
    if (profile_manager_cfg_path(profile_dir, cfg_path, sizeof(cfg_path)) == 0U) {
        config_menu_set_status(menu, 1U, "PROFILE CONFIG PATH TOO LONG");
        return 0U;
    }

    return config_menu_save_settings_to_path(menu, cfg_path, NULL);
}

static void config_menu_save_active_profile_if_selected(config_menu_t *menu, uint8_t path_changed)
{
    char path[CONFIG_MENU_PATH_LEN], quoted[CONFIG_MENU_PATH_LEN + 3U];
    char line[CONFIG_MENU_PATH_LEN + 40U];
    profile_edit_t edit;
    if (!menu->profile_source_dir[0] || menu->session_only) return;
    edit.key = path_changed ? "video.bezel.path" : "video.bezel.visible";
    if (!profile_manager_cfg_path(menu->profile_source_dir, path, sizeof(path)) ||
        config_menu_recover_cfg(path) != FR_OK ||
        !config_menu_read_settings_from_path(config_menu_stage_settings(menu), path, 1U, &edit)) {
        config_menu_set_status(menu, 1U, "BEZEL CHANGED BUT PROFILE READ FAILED");
        return;
    }

    const char *value = config_menu_on_off(menu->show_bezel);
    if (path_changed)
        value = menu->bezel_path[0] ?
                config_menu_quote_path(menu->bezel_path, quoted, sizeof(quoted)) : "FIRMWARE";
    /* Only a legacy file can lack the key. Append it on a fresh line. */
    int append = edit.start == edit.end;
    int n = snprintf(line, sizeof(line), "%s%s=%s%s", append ? "\n" : "",
                     edit.key, value, append ? "\n" : "");
    size_t tail = strlen(edit.text + edit.end);
    if (n < 0 || (size_t)n >= sizeof(line) || edit.start + n + tail >= sizeof(edit.text)) {
        config_menu_set_status(menu, 1U, "PROFILE TOO LARGE FOR BEZEL CHANGE");
        return;
    }
    memmove(edit.text + edit.start + n, edit.text + edit.end, tail + 1U);
    memcpy(edit.text + edit.start, line, (size_t)n);
    if (config_menu_replace_cfg(path, edit.text, (UINT)(edit.start + n + tail)) != FR_OK)
        config_menu_set_status(menu, 1U, "BEZEL CHANGED BUT PROFILE WRITE FAILED");
}

uint8_t config_menu_load_profile_settings(config_menu_t *menu,
                                          const char *profile_dir)
{
    char cfg_path[CONFIG_MENU_PATH_LEN];
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL || profile_dir == NULL || profile_dir[0] == '\0') {
        return 0U;
    }
    if (profile_manager_cfg_path(profile_dir, cfg_path, sizeof(cfg_path)) == 0U) {
        config_menu_set_status(menu, 1U, "PROFILE CONFIG PATH TOO LONG");
        return 0U;
    }

    FRESULT fr = config_menu_recover_cfg(cfg_path);
    if (fr != FR_OK) {
        config_menu_set_sd_error(menu, "PROFILE OPEN FAILED", fr);
        return 0U;
    }
    config_menu_t *next = config_menu_stage_settings(menu);
    if (!config_menu_read_settings_from_path(next, cfg_path, 1U, NULL)) {
        config_menu_set_status(menu, 1U, next->status);
        return 0U;
    }
    if (!config_menu_accept_settings(menu, next)) return 0U;

    config_menu_copy_text(menu->profile_source_dir,
                          sizeof(menu->profile_source_dir),
                          profile_dir);
    config_menu_apply_runtime(menu);
    config_menu_apply_bezel(menu);
    config_menu_apply_video_rom(menu);
    if (config_menu_save_settings_to_path(menu, APPLETINI_CFG_PATH, NULL) == 0U) {
        return 0U;
    }

    (void)snprintf(text,
                   sizeof(text),
                   "LOADED PROFILE %.76s",
                   config_menu_basename(profile_dir));
    config_menu_set_status(menu, 0U, text);
    return 1U;
}

static void config_menu_try_read_rtc(config_menu_t *menu, uint8_t visible_status)
{
    rtc_pcf8563_time_t now;
    int rc;

    if (menu == NULL || menu->platform.read_rtc == NULL) {
        if (visible_status != 0U) {
            config_menu_set_status(menu, 1U, "RTC READ NOT AVAILABLE");
        }
        return;
    }

    memset(&now, 0, sizeof(now));
    rc = menu->platform.read_rtc(menu->platform.ctx, &now);
    if (rc == 0 && now.valid != 0U) {
        menu->clock_time = now;
        if (visible_status != 0U) {
            config_menu_set_status(menu, 0U, "READ PCF8563 CLOCK");
        }
    } else if (visible_status != 0U) {
        char text[CONFIG_MENU_STATUS_LEN];

        if (rc != 0) {
            snprintf(text, sizeof(text), "RTC I2C READ FAILED RC=%d", rc);
        } else if ((now.status & RTC_PCF8563_STATUS_VOLTAGE_LOW) != 0U) {
            /* Show the raw registers: a plausible date means the chip kept
             * counting through a supply dip; 2000-01-01 or garbage means a
             * full power-on reset (no backup supply reached the PCF8563). */
            snprintf(text, sizeof(text), "RTC VL SET (%04u-%02u-%02u %02u:%02u:%02u): WRITE TIME TO CLEAR",
                     (unsigned)now.year, (unsigned)now.month, (unsigned)now.day,
                     (unsigned)now.hour, (unsigned)now.min, (unsigned)now.sec);
        } else if ((now.status & RTC_PCF8563_STATUS_BAD_FIELD) != 0U) {
            snprintf(text, sizeof(text), "RTC BAD TIME %04u-%02u-%02u %02u:%02u:%02u",
                     (unsigned)now.year, (unsigned)now.month, (unsigned)now.day,
                     (unsigned)now.hour, (unsigned)now.min, (unsigned)now.sec);
        } else {
            snprintf(text, sizeof(text), "RTC TIME INVALID STATUS=0x%02X", (unsigned)now.status);
        }
        config_menu_set_status(menu, 1U, text);
    }
}

void config_menu_apply_startup_assets(config_menu_t *menu)
{
    config_menu_apply_bezel(menu);
    config_menu_apply_video_rom(menu);
    config_menu_try_read_rtc(menu, 0U);
}

static void config_menu_set_slot5_processor(config_menu_t *menu,
                                             uint8_t processor)
{
    if (menu == NULL) {
        return;
    }
    if (processor >= CONFIG_SLOT5_PROCESSOR_COUNT) {
        processor = CONFIG_SLOT5_PROCESSOR_Z80;
    }
    if (processor == CONFIG_SLOT5_PROCESSOR_AD8088 &&
        menu->applicard_slot5_enabled != 0U && menu->vtw_enabled != 0U) {
        config_menu_set_status(menu, 1U,
            config_menu_physical_iigs(menu) ? "TURN ACCELERATION OFF BEFORE ENABLING AD8088" :
            "TURN TRANSWARP OFF BEFORE ENABLING AD8088");
        return;
    }
    menu->slot5_processor = processor;
    if (menu->platform.set_slot5_processor != NULL) {
        menu->platform.set_slot5_processor(menu->platform.ctx,
                                           menu->slot5_processor);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    config_menu_set_status(menu, 0U,
        menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_TRANSPORTER ?
            "SLOT 5: PC TRANSPORTER" :
        menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 ?
            "SLOT 5: ALF AD8088 PLUS 640K" :
            "SLOT 5: Z80 APPLI-CARD");
}

static void config_menu_cycle_slot5_processor(config_menu_t *menu, int delta)
{
    unsigned next = menu->slot5_processor;
    const unsigned step = delta < 0 ? CONFIG_SLOT5_PROCESSOR_COUNT - 1U : 1U;
    for (unsigned i = 0; i < CONFIG_SLOT5_PROCESSOR_COUNT; ++i) {
        next = (next + step) % CONFIG_SLOT5_PROCESSOR_COUNT;
        if (next == CONFIG_SLOT5_PROCESSOR_AD8088 && menu->vtw_enabled) continue;
        config_menu_set_slot5_processor(menu, (uint8_t)next);
        return;
    }
}

/* Single authority for the selected slot-5 card's enable state. */
void config_menu_set_applicard_enabled(config_menu_t *menu, uint8_t enable)
{
    if (menu == NULL) {
        return;
    }
    enable = enable ? 1U : 0U;
    if (enable != 0U &&
        menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 &&
        menu->vtw_enabled != 0U) {
        config_menu_set_status(menu, 1U,
            config_menu_physical_iigs(menu) ? "TURN ACCELERATION OFF BEFORE ENABLING AD8088" :
            "TURN TRANSWARP OFF BEFORE ENABLING AD8088");
        return;
    }
    menu->applicard_slot5_enabled = enable;
    if (menu->platform.set_slot_enabled != NULL) {
        menu->platform.set_slot_enabled(menu->platform.ctx,
                                        APPLICARD_CONTROL_SLOT,
                                        menu->applicard_slot5_enabled);
    }
    /* Read the live state back so the persisted setting always matches
     * what the Apple actually sees. */
    if (menu->platform.get_slot_enabled != NULL) {
        menu->applicard_slot5_enabled =
            menu->platform.get_slot_enabled(menu->platform.ctx,
                                            APPLICARD_CONTROL_SLOT);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    if (menu->applicard_slot5_enabled != 0U) {
        config_menu_set_status(menu, 0U,
            menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_TRANSPORTER ?
                "PC TRANSPORTER ON - SLOT 5" :
            menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 ?
                "AD8088 PLUS 640K ON - SLOT 5" :
                "APPLI-CARD Z80 ON - SLOT 5");
    } else {
        config_menu_set_status(menu, 0U, "SLOT 5 PROCESSOR OFF");
    }
}

static vtw_cpu_t config_menu_vtw_cpu(const config_menu_t *menu)
{
    return vtw_cpu_effective(menu->vtw_cpu,
                             menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING,
                             boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS);
}

static vtw_speed_t config_menu_vtw_speed(const config_menu_t *menu, vtw_cpu_t cpu)
{
    return cpu == VTW_CPU_65816 ? menu->vtw_65816_speed : menu->vtw_65c02_speed;
}

static void config_menu_apply_vtw_speed(config_menu_t *menu, vtw_cpu_t cpu, vtw_speed_t speed)
{
    if (cpu == VTW_CPU_65816) menu->vtw_65816_speed = speed;
    else menu->vtw_65c02_speed = speed;
    if (menu->platform.set_vtw_speed != NULL) {
        menu->platform.set_vtw_speed(menu->platform.ctx, cpu, speed, 1U);
    }
}

const char *config_menu_vtw_speed_label(const config_menu_t *menu)
{
    if (menu == NULL) {
        return "?";
    }
    const vtw_cpu_t cpu = config_menu_vtw_cpu(menu);
    const vtw_speed_t speed = config_menu_vtw_speed(menu, cpu);
    const vtw_ladder_t ladder = vtw_speed_ladder(cpu);
    const int index = vtw_preset_index(ladder, speed.mode, speed.divider);
    return index >= 0 ? ladder.presets[index].name : "Custom divider";
}

static void config_menu_vtw_cycle_cpu(config_menu_t *menu)
{
    uint8_t onee = menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING;
    uint8_t iigs = boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS;
    if (iigs && !onee) {
        config_menu_set_status(menu, 0U, "IIgs CPU is fixed to 65816");
        return;
    }
    menu->vtw_cpu = vtw_cpu_effective(menu->vtw_cpu, onee, iigs) == VTW_CPU_65C02
                        ? VTW_CPU_65816 : VTW_CPU_65C02;
    if (menu->platform.set_vtw_cpu != NULL) {
        menu->platform.set_vtw_cpu(menu->platform.ctx, menu->vtw_cpu);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    config_menu_set_status(menu, 0U, menu->vtw_cpu == VTW_CPU_65C02
                               ? "65C02 selected for next restart"
                               : "65816 selected for next restart");
}

static void config_menu_vtw_cycle_speed(config_menu_t *menu, int8_t delta)
{
    const vtw_cpu_t cpu = config_menu_vtw_cpu(menu);
    const vtw_ladder_t ladder = vtw_speed_ladder(cpu);
    const vtw_speed_t speed = config_menu_vtw_speed(menu, cpu);
    const int count = ladder.count - (menu->vtw_turbo_enabled ? 0 : 1);
    int index = vtw_preset_index(ladder, speed.mode, speed.divider);

    if (index < 0) {
        /* Re-enter the presets at the CPU default after a custom UART divider. */
        index = cpu == VTW_CPU_65816 ? 1 : 0;
    } else {
        index = (index + count + (delta < 0 ? -1 : 1)) % count;
    }
    config_menu_set_vtw_speed(menu, ladder.presets[index].mode, ladder.presets[index].divider);
    config_menu_set_status(menu, 0U, "TRANSWARP SPEED SET");
}

static void config_menu_vtw_set_turbo_enabled(config_menu_t *menu, uint8_t enable)
{
    menu->vtw_turbo_enabled = enable ? 1U : 0U;
    config_menu_coerce_vtw_speed(menu);
    if (menu->platform.set_vtw_turbo_enabled != NULL) {
        menu->platform.set_vtw_turbo_enabled(menu->platform.ctx,
                                             menu->vtw_turbo_enabled);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    config_menu_set_status(menu, 0U, menu->vtw_turbo_enabled != 0U
        ? "TURBO SPEED ENABLED" : "TURBO SPEED DISABLED");
}

/* Single authority for the virtual TransWarp settings: applies the live
 * service configuration AND persists, so the config tab and the uart 'vtw'
 * command can never disagree with what the next boot does. */
void config_menu_set_vtw_enabled(config_menu_t *menu, uint8_t enable)
{
    if (menu == NULL) {
        return;
    }
    enable = enable ? 1U : 0U;
    const uint8_t iigs = config_menu_physical_iigs(menu);
    if (enable && iigs && !boot_menu_service_gs_vtw_available()) {
        config_menu_set_status(menu, 1U, "IIgs acceleration requires a confirmed B1");
        return;
    }
    if (enable != 0U && config_menu_ad8088_active(menu)) {
        config_menu_set_status(menu, 1U,
            iigs ? "DISABLE SLOT 5 AD8088 BEFORE ACCELERATION" :
            "DISABLE SLOT 5 AD8088 BEFORE TRANSWARP");
        return;
    }
    menu->vtw_enabled = enable;
    if (menu->platform.set_vtw_config != NULL) {
        menu->platform.set_vtw_config(menu->platform.ctx,
                                      menu->vtw_enabled,
                                      menu->vtw_ignore_c074,
                                      menu->vtw_disable_disk2_accel);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    if (iigs) {
        config_menu_set_status(menu, menu->vtw_enabled, menu->vtw_enabled ?
                               "ACCELERATION ENABLED FOR BOOT" :
                               "ACCELERATION OFF - CTRL-RESET TO RESUME");
    } else {
        config_menu_set_status(menu, menu->vtw_enabled, menu->vtw_enabled ?
                               "TRANSWARP ENABLED FOR BOOT" :
                               "TRANSWARP OFF - CTRL-RESET TO RESUME");
    }
}

void config_menu_set_vtw_speed(config_menu_t *menu,
                               uint8_t speed_mode,
                               uint8_t pace_divider)
{
    if (menu == NULL) {
        return;
    }
    if (speed_mode == CARD_CTRL_VTW_SPEED_TURBO &&
        menu->vtw_turbo_enabled == 0U) {
        config_menu_set_status(menu, 1U, "ENABLE TURBO SPEED FIRST");
        return;
    }
    const vtw_speed_t speed = {
        speed_mode <= CARD_CTRL_VTW_SPEED_TURBO ? speed_mode : CARD_CTRL_VTW_SPEED_FULL,
        pace_divider >= 2U ? pace_divider : 2U
    };
    config_menu_apply_vtw_speed(menu, config_menu_vtw_cpu(menu), speed);
    config_menu_save_settings(menu);
}

/* Phasor detection reads
 * the 6522 VIA timers with cycle-counted loops, which fail at high core
 * speed -- so its slot slowdown is ALWAYS forced on when the card is
 * present, regardless of the per-slot config. */
uint8_t config_menu_phasor_slot_enabled(const config_menu_t *menu, uint8_t slot)
{
    if (slot == 2U) {
        return menu->slot2_card == SLOT2_CARD_PHASOR &&
               menu->platform.slot2_phasor_available != NULL &&
               menu->platform.slot2_phasor_available(menu->platform.ctx);
    }
    return slot == 4U && menu->slot2_card != SLOT2_CARD_PHASOR &&
           menu->mockingboard_slot4_enabled;
}

/* Push the per-region slowdown config to the PL (and persist). The stored
 * mask is the user's choice; the mask actually sent to hardware also
 * force-includes the Mockingboard/Phasor slot when that card is enabled. */
static void config_menu_apply_vtw_slowdown(config_menu_t *menu, uint8_t save)
{
    uint16_t eff_mask;
    uint16_t eff_cycles;

    if (menu == NULL) {
        return;
    }
    eff_mask   = menu->vtw_slowdown_mask;
    eff_cycles = menu->vtw_slowdown_cycles;
    const uint16_t phasor_mask =
        (config_menu_phasor_slot_enabled(menu, 2U) ? VTW_SLOW_SLOT_BIT(2U) : 0U) |
        (config_menu_phasor_slot_enabled(menu, 4U) ? VTW_SLOW_SLOT_BIT(4U) : 0U);
    /* A window of 0 is the order of the user for no slowdown at all, so
     * it also applies to the slot of the Mockingboard or Phasor. */
    eff_mask |= phasor_mask;
    if (menu->platform.set_vtw_slowdown != NULL) {
        menu->platform.set_vtw_slowdown(menu->platform.ctx,
                                        eff_mask, eff_cycles);
    }
    if (save != 0U) {
        config_menu_save_settings(menu);
    }
}

static uint32_t config_menu_vtw_slowdown_cycle_index(const config_menu_t *menu)
{
    uint32_t count = (uint32_t)(sizeof(k_vtw_slowdown_cycle_presets) /
                                sizeof(k_vtw_slowdown_cycle_presets[0]));
    uint32_t default_index = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        if (k_vtw_slowdown_cycle_presets[i] == menu->vtw_slowdown_cycles) {
            return i;
        }
        if (k_vtw_slowdown_cycle_presets[i] == CONFIG_DEFAULT_VTW_SLOWDOWN_CYCLES) {
            default_index = i;
        }
    }
    return default_index;
}

static void config_menu_vtw_cycle_slowdown_window(config_menu_t *menu,
                                                  int8_t delta)
{
    uint32_t count = (uint32_t)(sizeof(k_vtw_slowdown_cycle_presets) /
                                sizeof(k_vtw_slowdown_cycle_presets[0]));
    uint32_t idx = config_menu_vtw_slowdown_cycle_index(menu);

    idx = (idx + count + (uint32_t)(delta < 0 ? -1 : 1)) % count;
    menu->vtw_slowdown_cycles = k_vtw_slowdown_cycle_presets[idx];
    config_menu_apply_vtw_slowdown(menu, 1U);
    config_menu_set_status(menu, 0U, "SLOWDOWN WINDOW SET");
}

static void config_menu_vtw_toggle_slowdown_region(config_menu_t *menu,
                                                   uint16_t bit,
                                                   const char *name)
{
    char text[CONFIG_MENU_STATUS_LEN];

    menu->vtw_slowdown_mask ^= bit;
    config_menu_apply_vtw_slowdown(menu, 1U);
    (void)snprintf(text, sizeof(text), "SLOW %s: %s", name,
                   (menu->vtw_slowdown_mask & bit) ? "ON" : "OFF");
    config_menu_set_status(menu, 0U, text);
}

static uint8_t config_menu_vtw_toggle_focused_slot(config_menu_t *menu)
{
    uint8_t slot;
    char name[12];

    if (menu == NULL ||
        menu->item_focus < CONFIG_TRANSWARP_ITEM_SLOT_FIRST ||
        menu->item_focus > CONFIG_TRANSWARP_ITEM_SLOT_LAST) {
        return 0U;
    }

    slot = (uint8_t)(menu->item_focus -
                     CONFIG_TRANSWARP_ITEM_SLOT_FIRST + 1U);
    if (config_menu_phasor_slot_enabled(menu, slot)) {
        config_menu_set_status(menu, 0U, "SLOT AUTO-SLOWED WHILE VIRTUAL PHASOR IS ACTIVE");
        return 1U;
    }
    (void)snprintf(name, sizeof(name), "SLOT %u", (unsigned)slot);
    config_menu_vtw_toggle_slowdown_region(menu,
                                           VTW_SLOW_SLOT_BIT(slot), name);
    return 1U;
}

/* Re-push the effective slowdown config to the PL (e.g. after the
 * Mockingboard/Phasor slot is toggled, which force-adds its slot). */
void config_menu_refresh_vtw_slowdown(config_menu_t *menu)
{
    config_menu_apply_vtw_slowdown(menu, 0U);
}

void config_menu_set_sdd_stream(config_menu_t *menu, uint8_t enable)
{
    if (menu == NULL) {
        return;
    }
    if (enable && (menu->usb0_sd_remote_active || menu->ethernet_ftp_sd_remote_active)) {
        config_menu_set_status(menu, 1U, "STOP SD SHARING FIRST");
        return;
    }
    menu->sdd_stream_enabled = enable ? 1U : 0U;
    if (menu->platform.set_sdd_stream_enabled != NULL) {
        menu->platform.set_sdd_stream_enabled(menu->platform.ctx,
                                              menu->sdd_stream_enabled);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    config_menu_set_status(menu, menu->sdd_stream_enabled,
                           menu->sdd_stream_enabled ?
                               "SDD STREAM ON - USB0 STREAMS TO SDD" :
                               "SDD STREAM OFF - USB0 DETACHED");
}

static int config_menu_finish_sd_save(config_menu_t *menu)
{
    if (!menu->sd_save_deferred) return 1;
    menu->sd_save_deferred = 0U;
    if (!menu->sd_share_verified) {
        config_menu_set_status(menu, 1U, "SD CARD NOT VERIFIED. SETTINGS IN RAM ONLY");
        return 0;
    }
    return config_menu_save_settings_to_path(menu, APPLETINI_CFG_PATH, NULL);
}

static void config_menu_close_usb0_sd_remote(config_menu_t *menu,
                                             const char *status)
{
    if (menu == NULL || menu->usb0_sd_remote_active == 0U) {
        return;
    }
    const int discard = menu->usb_save_failed && menu->discard_confirm &&
                        menu->discard_selected;
    menu->discard_confirm = 0;
    menu->discard_selected = 0;
    if (menu->platform.set_usb0_sd_remote_mount != NULL &&
        menu->platform.set_usb0_sd_remote_mount(menu->platform.ctx,
                                                discard ? CONFIG_USB_SD_DISCARD : 0U) < 0) {
        menu->usb_save_failed = 1;
        return;
    }
    menu->usb_save_failed = 0;
    menu->usb0_sd_remote_active = 0U;
    if (discard) {
        menu->sd_save_deferred = 0;
        config_menu_set_status(menu, 1U, "USB WRITES DISCARDED. CHECK SD CARD");
        return;
    }
    if (!config_menu_finish_sd_save(menu)) return;
    config_menu_set_status(menu,
                           0U,
                           (status != NULL) ?
                               status :
                               "SD CARD REMOTE MOUNTING STOPPED");
}

void config_menu_stop_usb0_sd_remote(config_menu_t *menu)
{
    config_menu_close_usb0_sd_remote(menu,
                                     "SD CARD REMOTE MOUNTING STOPPED");
}

static void config_menu_recovery_key(config_menu_t *menu, int key)
{
    if (key == UI_KEY_LEFT || key == UI_KEY_RIGHT) {
        menu->discard_selected = key == UI_KEY_RIGHT;
    } else if (key == UI_KEY_ENTER) {
        if (menu->discard_selected && !menu->discard_confirm) {
            menu->discard_confirm = 1;
            menu->discard_selected = 0;
        } else if (!menu->discard_selected && (menu->discard_confirm ||
                   (menu->disk_fault && menu->disk_fault != DISK2_FAULT_SD))) {
            if (!menu->discard_confirm) menu->disk_fault = 0;
            menu->discard_confirm = 0;
        } else if (menu->disk_fault) {
            uint8_t discard = menu->discard_confirm && menu->discard_selected;
            int rc = menu->platform.disk2_recover(menu->fault_drive, menu->disk_fault, discard);
            menu->disk_fault = menu->discard_selected = menu->discard_confirm = 0;
            config_menu_set_status(menu, rc || discard,
                                   rc ? "RECOVERY FAILED. CHECK DRIVE" :
                                   discard ? "UNSAVED TRACK DISCARDED" : "TRACK SAVED");
        } else {
            config_menu_stop_usb0_sd_remote(menu);
        }
    } else if (key == UI_KEY_BACK || key == UI_KEY_ESC ||
               key == UI_KEY_MENU) {
        if (!menu->discard_confirm) menu->disk_fault = 0;
        menu->discard_selected = menu->discard_confirm = 0;
    }
}

void config_menu_usb0_sd_remote_host_ejected(config_menu_t *menu)
{
    if (menu == NULL || menu->usb_save_failed) return;
    config_menu_close_usb0_sd_remote(menu,
                                     "HOST EJECTED SD REMOTE MOUNT");
}

static void config_menu_start_usb0_sd_remote(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    if (menu->ethernet_ftp_sd_remote_active != 0U) {
        config_menu_set_status(menu, 1U, "STOP FTP SHARING FIRST");
        return;
    }
    if (menu->sdd_stream_enabled != 0U) {
        config_menu_set_status(menu, 1U, "DISABLE SDD STREAM FIRST");
        return;
    }
    if (menu->platform.set_usb0_sd_remote_mount == NULL) {
        config_menu_set_status(menu, 1U, "USB0 SD REMOTE MOUNT UNAVAILABLE");
        return;
    }
    menu->sd_share_verified = 0U;
    menu->usb0_sd_remote_active = 1U;
    menu->platform.set_usb0_sd_remote_mount(menu->platform.ctx, 1U);
    config_menu_set_status(menu, 1U, "SD CARD REMOTE MOUNTING - ENTER/ESC EXITS");
}

uint8_t config_menu_usb0_sd_remote_active(const config_menu_t *menu)
{
    return (menu != NULL && menu->usb0_sd_remote_active != 0U) ? 1U : 0U;
}

static void config_menu_close_ethernet_ftp_sd_remote(config_menu_t *menu,
                                                      const char *status)
{
    char detail[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL || menu->ethernet_ftp_sd_remote_active == 0U) {
        return;
    }
    detail[0] = '\0';
    if (menu->platform.set_ethernet_ftp_sd_remote != NULL) {
        (void)menu->platform.set_ethernet_ftp_sd_remote(menu->platform.ctx,
                                                        0U,
                                                        detail,
                                                        sizeof(detail));
    }
    menu->ethernet_ftp_sd_remote_active = 0U;
    if (!config_menu_finish_sd_save(menu)) return;
    config_menu_set_status(menu,
                           0U,
                           status != NULL ? status : "SD CARD FTP SHARING STOPPED");
}

void config_menu_stop_ethernet_ftp_sd_remote(config_menu_t *menu)
{
    config_menu_close_ethernet_ftp_sd_remote(menu,
                                              "SD CARD FTP SHARING STOPPED");
}

void config_menu_start_ethernet_ftp_sd_remote(config_menu_t *menu)
{
    char detail[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL) {
        return;
    }
    if (config_menu_ethernet_card_access(menu) == 0U) {
        return;
    }
    if (menu->ethernet_dhcp_pending != 0U) {
        config_menu_set_status(menu, 1U, "WAIT FOR DHCP TO FINISH");
        return;
    }
    if (menu->platform.set_ethernet_ftp_sd_remote == NULL) {
        config_menu_set_status(menu, 1U, "SD CARD FTP SHARING UNAVAILABLE");
        return;
    }
    detail[0] = '\0';
    menu->sd_share_verified = 0U;
    if (menu->platform.set_ethernet_ftp_sd_remote(menu->platform.ctx,
                                                  1U,
                                                  detail,
                                                  sizeof(detail)) != 0) {
        config_menu_set_status(menu,
                               1U,
                               detail[0] != '\0' ? detail :
                                   "SD CARD FTP SHARING FAILED");
        return;
    }
    menu->ethernet_ftp_sd_remote_active = 1U;
    config_menu_set_status(menu,
                           0U,
                           detail[0] != '\0' ? detail :
                               "SD CARD FTP SHARING - ENTER/ESC EXITS");
}

uint8_t config_menu_ethernet_ftp_sd_remote_active(const config_menu_t *menu)
{
    return (menu != NULL && menu->ethernet_ftp_sd_remote_active != 0U) ? 1U : 0U;
}

uint8_t config_menu_cogs_active(const config_menu_t *menu)
{
    return (menu != NULL && menu->cogs_active != 0U) ? 1U : 0U;
}

#ifdef APPLETINI_HTTP_SERVICE
static void config_menu_open_cogs(config_menu_t *menu)
{
    if (cogs_service_browse_first() != 0) {
        config_menu_set_status(menu, 1U, "COGS GAMES COULD NOT START");
        return;
    }
    menu->cogs_active = 1U;
    menu->cogs_selected = 0U;
    config_menu_set_status(menu, 0U, "");
}

static void config_menu_close_cogs(config_menu_t *menu)
{
    if (menu->cogs_active != 0U) {
        menu->cogs_active = 0U;
        cogs_service_cancel();
    }
}

static void config_menu_cogs_handle_input(config_menu_t *menu, ui_key_t key)
{
    if (key == UI_KEY_BACK || key == UI_KEY_ESC || key == UI_KEY_MENU) {
        config_menu_close_cogs(menu);
        return;
    }

    const cogs_service_status_t *status = cogs_service_status();
    if (status->state == COGS_LOADING || status->state == COGS_DOWNLOADING) {
        return;
    }
    const cogs_catalog_page_t *page = cogs_service_page();
    if (menu->cogs_selected >= page->count) {
        menu->cogs_selected = 0U;
    }

    uint16_t next_page = 0U;
    switch (key) {
    case UI_KEY_UP:
        if (page->count != 0U) {
            menu->cogs_selected = (menu->cogs_selected == 0U) ?
                (uint8_t)(page->count - 1U) : (uint8_t)(menu->cogs_selected - 1U);
        }
        break;
    case UI_KEY_DOWN:
        if (page->count != 0U) {
            menu->cogs_selected = (uint8_t)((menu->cogs_selected + 1U) % page->count);
        }
        break;
    case UI_KEY_LEFT:
    case UI_KEY_PAGE_UP:
        if (status->page > 1U) {
            next_page = (uint16_t)(status->page - 1U);
        }
        break;
    case UI_KEY_RIGHT:
    case UI_KEY_PAGE_DOWN:
        if (status->page != 0U && status->page < page->pages) {
            next_page = (uint16_t)(status->page + 1U);
        }
        break;
    case UI_KEY_ENTER:
        if (page->count != 0U) {
            if (cogs_service_download(menu->cogs_selected) != 0) {
                config_menu_set_status(menu, 1U, "COGS DOWNLOAD COULD NOT START");
            } else {
                config_menu_set_status(menu, 0U, "");
            }
        } else if (status->state == COGS_FAILED) {
            config_menu_open_cogs(menu);
        }
        break;
    default:
        break;
    }

    if (next_page != 0U) {
        if (cogs_service_browse(next_page) == 0) {
            menu->cogs_selected = 0U;
            config_menu_set_status(menu, 0U, "");
        } else {
            config_menu_set_status(menu, 1U, "COGS PAGE COULD NOT START");
        }
    }
}
#endif

/* Keep the live speed row ahead of the boot-only settings. Drawing,
 * navigation and key handling must agree on the last accessible row. */
uint32_t config_menu_gs_item_count(const config_menu_t *menu)
{
    if (!menu->vtw_enabled || !boot_menu_service_gs_ram_available())
        return CONFIG_TRANSWARP_ITEM_ENABLE + 1U;
    if (menu->usb_owned)
        return CONFIG_TRANSWARP_ITEM_GS_SPEED + 1U;
    return CONFIG_TRANSWARP_ITEM_GS_MIRROR + 1U;
}

static uint32_t config_menu_tab_item_count(const config_menu_t *menu)
{
    if (menu == NULL) {
        return 0U;
    }

    switch (menu->tab) {
    case CONFIG_TAB_BOOT_SETTINGS:
        /* The slug key is the last binding in the right column. */
        if (config_menu_physical_iigs(menu)) return CONFIG_MENU_BOOT_ITEM_COUNT - 1U;
        return CONFIG_MENU_BOOT_ITEM_COUNT;
    case CONFIG_TAB_PROFILES:
        return CONFIG_MENU_PROFILE_ITEM_COUNT;
    case CONFIG_TAB_VIDEO:
        return CONFIG_VIDEO_ITEM_COUNT;
    case CONFIG_TAB_SMARTPORT:
        return SMARTPORT_DEVICE_COUNT + 3U; /* overlay + N slots + ram disk + SuperSprite */
    case CONFIG_TAB_USB:
        return 4U;              /* SD mount, SDD, USB1 refresh, joystick settings */
    case CONFIG_TAB_DISK2:
        return 5U;
    case CONFIG_TAB_MOUSE:
        return config_menu_slot2_rows(menu->slot2_card);
    case CONFIG_TAB_MOCKINGBOARD:
        return config_menu_phasor_item_count();
    case CONFIG_TAB_ETHERNET:
        return (menu->ethernet_slot1_enabled != 0U) ?
            CONFIG_ETHERNET_ITEM_COUNT : 1U;
    case CONFIG_TAB_APPLICARD:
        return 3U;
    case CONFIG_TAB_TRANSWARP:
        if (config_menu_physical_iigs(menu)) return config_menu_gs_item_count(menu);
        return CONFIG_TRANSWARP_ITEM_COUNT;
    case CONFIG_TAB_RAM:
        return 3U;
    case CONFIG_TAB_PRINTING:
        return CONFIG_PRINTING_ITEM_COUNT;
    case CONFIG_TAB_ABOUT:
        return menu->golden_boot_file_present != 0U ? 5U : 4U;
    case CONFIG_TAB_CLOCK:
        return 9U;
    default:
        return 1U;
    }
}

uint32_t config_menu_boot_usb_binding_action_for_item(uint32_t item_focus)
{
    const uint32_t index =
        (item_focus >= CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM) ?
        (item_focus - CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM) :
        CONFIG_MENU_USB_BIND_ACTION_COUNT;

    if (index >= CONFIG_MENU_USB_BIND_ACTION_COUNT) {
        return CONFIG_MENU_USB_BIND_ACTION_COUNT;
    }
    return k_boot_usb_binding_action_order[index];
}

uint32_t config_menu_boot_usb_binding_item_for_action(uint32_t action)
{
    for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
        if (k_boot_usb_binding_action_order[i] == action) {
            return CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + i;
        }
    }
    return CONFIG_MENU_BOOT_ITEM_COUNT;
}

static uint8_t config_menu_boot_usb_binding_position(uint32_t item_focus,
                                                     uint32_t *column,
                                                     uint32_t *row)
{
    uint32_t index;

    if (column == NULL || row == NULL ||
        item_focus < CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM ||
        item_focus >= CONFIG_MENU_BOOT_ITEM_COUNT) {
        return 0U;
    }

    index = item_focus - CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM;
    for (uint32_t i = 0U; i < CONFIG_MENU_BOOT_USB_BIND_COLUMN_COUNT; ++i) {
        const uint32_t first = k_boot_usb_binding_column_first[i];
        const uint32_t count = k_boot_usb_binding_column_count[i];

        if (index >= first && index < first + count) {
            *column = i;
            *row = (uint32_t)k_boot_usb_binding_column_row_first[i] +
                   index - first;
            return 1U;
        }
    }
    return 0U;
}

static uint32_t config_menu_boot_usb_binding_item_at(uint32_t column,
                                                     uint32_t row)
{
    uint32_t first_row;
    uint32_t last_row;

    if (column >= CONFIG_MENU_BOOT_USB_BIND_COLUMN_COUNT) {
        return CONFIG_MENU_BOOT_ITEM_COUNT;
    }

    first_row = k_boot_usb_binding_column_row_first[column];
    last_row = first_row + k_boot_usb_binding_column_count[column] - 1U;
    if (row < first_row) {
        row = first_row;
    } else if (row > last_row) {
        row = last_row;
    }

    return CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM +
           k_boot_usb_binding_column_first[column] + row - first_row;
}

static uint8_t config_menu_boot_usb_binding_move_horizontal(config_menu_t *menu,
                                                            int8_t delta)
{
    uint32_t column;
    uint32_t row;

    if (menu == NULL ||
        config_menu_boot_usb_binding_position(menu->item_focus,
                                              &column,
                                              &row) == 0U) {
        return 0U;
    }

    if (delta < 0) {
        column = (column == 0U) ?
            (CONFIG_MENU_BOOT_USB_BIND_COLUMN_COUNT - 1U) : column - 1U;
    } else {
        column = (column + 1U) % CONFIG_MENU_BOOT_USB_BIND_COLUMN_COUNT;
    }
    menu->item_focus = config_menu_boot_usb_binding_item_at(column, row);
    return 1U;
}

static uint8_t config_menu_boot_usb_binding_move_vertical(config_menu_t *menu,
                                                          int8_t delta)
{
    uint32_t column;
    uint32_t row;
    uint32_t first_row;
    uint32_t last_row;

    if (menu == NULL ||
        config_menu_boot_usb_binding_position(menu->item_focus,
                                              &column,
                                              &row) == 0U) {
        return 0U;
    }

    first_row = k_boot_usb_binding_column_row_first[column];
    last_row = first_row + k_boot_usb_binding_column_count[column] - 1U;
    if (column == CONFIG_MENU_BOOT_USB_BIND_COLUMN_COUNT - 1U && config_menu_physical_iigs(menu)) {
        --last_row;
    }
    if (delta < 0) {
        menu->item_focus = (row == first_row) ?
            CONFIG_MENU_BOOT_USB_BIND_RESET_ITEM :
            config_menu_boot_usb_binding_item_at(column, row - 1U);
    } else {
        menu->item_focus = (row == last_row) ? 0U :
            config_menu_boot_usb_binding_item_at(column, row + 1U);
    }
    return 1U;
}

static void config_menu_clamp_item(config_menu_t *menu)
{
    const uint32_t count = config_menu_tab_item_count(menu);

    if (menu == NULL || count == 0U) {
        return;
    }
    if (menu->item_focus >= count) {
        menu->item_focus = count - 1U;
    }
    if (menu->tab == CONFIG_TAB_VIDEO && menu->video_output_mono == 0U &&
        menu->item_focus == CONFIG_VIDEO_ITEM_DOT_BLEED) {
        menu->item_focus = CONFIG_VIDEO_ITEM_PIXEL_MASK;
    }
    if (menu->tab == CONFIG_TAB_VIDEO && menu->item_focus == CONFIG_VIDEO_ITEM_GLOW &&
        config_menu_glow_locked(menu)) {
        menu->item_focus = CONFIG_VIDEO_ITEM_BLUR;
    }
}

static void config_menu_on_tab_entered(config_menu_t *menu)
{
    menu->about_credits_active = 0U;
    config_menu_about_reset_scroll();
    if (menu->tab == CONFIG_TAB_ABOUT) {
        config_menu_refresh_golden_boot(menu);
    }
    if (menu->tab == CONFIG_TAB_CLOCK) {
        /* Refresh the fields from hardware so the tab opens on the live
         * time instead of the copy taken when the menu opened. */
        config_menu_try_read_rtc(menu, 0U);
    }
}

static void config_menu_next_tab(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->tab = (menu->tab + 1U) % CONFIG_TAB_COUNT;
    menu->item_focus = 0U;
    config_menu_clamp_item(menu);
    config_menu_on_tab_entered(menu);
}

static void config_menu_prev_tab(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->tab = (menu->tab == 0U) ? (CONFIG_TAB_COUNT - 1U) : (menu->tab - 1U);
    menu->item_focus = 0U;
    config_menu_clamp_item(menu);
    config_menu_on_tab_entered(menu);
}

static void config_menu_next_item(config_menu_t *menu)
{
    const uint32_t count = config_menu_tab_item_count(menu);

    if (menu == NULL || count == 0U) {
        return;
    }
    menu->item_focus = (menu->item_focus + 1U) % count;
    if (menu->tab == CONFIG_TAB_VIDEO && menu->video_output_mono == 0U &&
        menu->item_focus == CONFIG_VIDEO_ITEM_DOT_BLEED) {
        menu->item_focus = CONFIG_VIDEO_ITEM_BLUR;
    }
    if (menu->tab == CONFIG_TAB_VIDEO && menu->item_focus == CONFIG_VIDEO_ITEM_GLOW &&
        config_menu_glow_locked(menu)) {
        menu->item_focus = CONFIG_VIDEO_ITEM_GHOSTING;
    }
}

static void config_menu_prev_item(config_menu_t *menu)
{
    const uint32_t count = config_menu_tab_item_count(menu);

    if (menu == NULL || count == 0U) {
        return;
    }
    menu->item_focus = (menu->item_focus == 0U) ? (count - 1U) : (menu->item_focus - 1U);
    if (menu->tab == CONFIG_TAB_VIDEO && menu->video_output_mono == 0U &&
        menu->item_focus == CONFIG_VIDEO_ITEM_DOT_BLEED) {
        menu->item_focus = CONFIG_VIDEO_ITEM_PIXEL_MASK;
    }
    if (menu->tab == CONFIG_TAB_VIDEO && menu->item_focus == CONFIG_VIDEO_ITEM_GLOW &&
        config_menu_glow_locked(menu)) {
        menu->item_focus = CONFIG_VIDEO_ITEM_BLUR;
    }
}

static uint8_t *config_menu_ethernet_edit_target(config_menu_t *menu,
                                                 uint32_t item,
                                                 uint8_t *width)
{
    if (width != NULL) {
        *width = 0U;
    }
    if (menu == NULL) {
        return NULL;
    }
    switch (item) {
    case CONFIG_ETHERNET_ITEM_MAC:
        if (width != NULL) {
            *width = UTHERNET2_MAC_LEN;
        }
        return menu->ethernet_config.mac;
    case CONFIG_ETHERNET_ITEM_IP:
        if (width != NULL) {
            *width = UTHERNET2_IPV4_LEN;
        }
        return menu->ethernet_config.ip;
    case CONFIG_ETHERNET_ITEM_SUBNET:
        if (width != NULL) {
            *width = UTHERNET2_IPV4_LEN;
        }
        return menu->ethernet_config.subnet;
    case CONFIG_ETHERNET_ITEM_GATEWAY:
        if (width != NULL) {
            *width = UTHERNET2_IPV4_LEN;
        }
        return menu->ethernet_config.gateway;
    case CONFIG_ETHERNET_ITEM_DNS:
        if (width != NULL) *width = UTHERNET2_IPV4_LEN;
        return menu->ethernet_config.dns;
    default:
        return NULL;
    }
}

static const char *config_menu_ethernet_field_name(uint32_t item)
{
    switch (item) {
    case CONFIG_ETHERNET_ITEM_MAC:
        return "MAC BYTE";
    case CONFIG_ETHERNET_ITEM_IP:
        return "IP OCTET";
    case CONFIG_ETHERNET_ITEM_SUBNET:
        return "SUBNET OCTET";
    case CONFIG_ETHERNET_ITEM_GATEWAY:
        return "GATEWAY OCTET";
    case CONFIG_ETHERNET_ITEM_DNS:
        return "DNS OCTET";
    default:
        return "ETHERNET FIELD";
    }
}

static void config_menu_ethernet_toggle_slot(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->ethernet_slot1_enabled = menu->ethernet_slot1_enabled ? 0U : 1U;
    menu->ethernet_dhcp_acquired = 0U;
    if (menu->ethernet_slot1_enabled == 0U) {
        if (menu->ethernet_dhcp_pending != 0U &&
            menu->platform.ethernet_dhcp_cancel != NULL) {
            menu->platform.ethernet_dhcp_cancel(menu->platform.ctx);
        }
        menu->ethernet_dhcp_pending = 0U;
        menu->ethernet_dhcp_report = 0U;
        menu->item_focus = CONFIG_ETHERNET_ITEM_SLOT;
    }
    if (menu->platform.set_slot_enabled != NULL) {
        menu->platform.set_slot_enabled(menu->platform.ctx,
                                        ETHERNET_CONTROL_SLOT,
                                        menu->ethernet_slot1_enabled);
    }
    if (menu->ethernet_slot1_enabled != 0U) {
        (void)config_menu_apply_ethernet_config(menu, 0U);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    config_menu_set_status(menu,
                           menu->ethernet_slot1_enabled ? 0U : 1U,
                           menu->ethernet_slot1_enabled ?
                               "UTHERNET II ENABLED IN SLOT 1" :
                               "UTHERNET II DISABLED");
}

static void config_menu_ethernet_toggle_saved_config(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->ethernet_config_enabled =
        (menu->ethernet_config_enabled != 0U) ? 0U : 1U;
    config_menu_save_settings(menu);
    if (menu->session_only != 0U) {
        return;
    }
    config_menu_set_status(menu,
                           0U,
                           menu->ethernet_config_enabled != 0U ?
                               "UTHERNET II BOOT CONFIG ENABLED" :
                               "UTHERNET II SAVED CONFIG NOT AUTO-APPLIED");
}

static void config_menu_ethernet_toggle_mode(config_menu_t *menu)
{
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL) {
        return;
    }
    menu->ethernet_address_mode =
        (menu->ethernet_address_mode == CONFIG_MENU_ETHERNET_ADDRESS_DHCP) ?
        CONFIG_MENU_ETHERNET_ADDRESS_STATIC :
        CONFIG_MENU_ETHERNET_ADDRESS_DHCP;
    menu->ethernet_dhcp_acquired = 0U;
    config_menu_save_settings(menu);
    if (menu->session_only != 0U) {
        return;
    }
    (void)snprintf(text,
                   sizeof(text),
                   "ETHERNET ADDRESS MODE %s",
                   config_menu_ethernet_address_mode_text(menu->ethernet_address_mode));
    config_menu_set_status(menu, 0U, text);
}

static uint8_t config_menu_ethernet_adjust_value(config_menu_t *menu,
                                                 int8_t delta)
{
    uint8_t width = 0U;
    uint8_t *target = config_menu_ethernet_edit_target(menu,
                                                       menu != NULL ?
                                                           menu->item_focus : 0U,
                                                       &width);
    uint8_t index;
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL || target == NULL || width == 0U) {
        return 0U;
    }

    index = config_menu_ethernet_selected_index(menu, width);
    uint8_t previous = target[index];
    if (menu->item_focus == CONFIG_ETHERNET_ITEM_MAC) {
        target[index] = (uint8_t)(previous + (index == 0U ? 2 : 1) * delta);
        if (!uthernet2_mac_is_valid(target)) {
            target[index] = previous;
            config_menu_set_status(menu, 1U, "INVALID MAC ADDRESS");
            return 1U;
        }
    } else {
        target[index] = config_menu_wrapped_u8_delta(previous, delta);
    }
    config_menu_save_settings(menu);
    if (menu->session_only != 0U) {
        return 1U;
    }
    (void)snprintf(text,
                   sizeof(text),
                   "%s %u = %u",
                   config_menu_ethernet_field_name(menu->item_focus),
                   (unsigned)(index + 1U),
                   (unsigned)target[index]);
    config_menu_set_status(menu, 0U, text);
    return 1U;
}

static void config_menu_ethernet_cycle_edit_index(config_menu_t *menu)
{
    uint8_t width = 0U;
    const uint8_t *target = config_menu_ethernet_edit_target(menu,
                                                            menu != NULL ?
                                                                menu->item_focus : 0U,
                                                            &width);
    uint8_t index;
    char text[CONFIG_MENU_STATUS_LEN];

    (void)target;
    if (menu == NULL || width == 0U) {
        return;
    }

    index = (uint8_t)((config_menu_ethernet_selected_index(menu, width) + 1U) %
                      width);
    menu->ethernet_edit_index = index;
    (void)snprintf(text,
                   sizeof(text),
                   "EDITING %s %u",
                   config_menu_ethernet_field_name(menu->item_focus),
                   (unsigned)(index + 1U));
    config_menu_set_status(menu, 0U, text);
}

static void config_menu_ethernet_set_status_ip(config_menu_t *menu,
                                               const char *prefix,
                                               uint8_t warning,
                                               const uthernet2_network_config_t *config)
{
    char ip[16];
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL || prefix == NULL || config == NULL) {
        return;
    }
    config_menu_format_ipv4(config->ip, ip, sizeof(ip));
    (void)snprintf(text, sizeof(text), "%s %s", prefix, ip);
    config_menu_set_status(menu, warning, text);
}

static void config_menu_ethernet_read_from_card(config_menu_t *menu)
{
    uthernet2_network_config_t config;

    if (config_menu_ethernet_card_access(menu) == 0U) {
        return;
    }
    if (menu->platform.ethernet_read_config == NULL) {
        config_menu_set_status(menu, 1U, "UTHERNET II CONFIG READ UNAVAILABLE");
        return;
    }
    if (menu->platform.ethernet_read_config(menu->platform.ctx, &config) != 0) {
        config_menu_set_status(menu, 1U, "UTHERNET II CONFIG READ FAILED");
        return;
    }
    if ((config.ip[0] | config.ip[1] | config.ip[2] | config.ip[3]) == 0U) {
        config_menu_set_status(menu, 1U, "UTHERNET II CARD CONFIG IS EMPTY");
        return;
    }
    if (uthernet2_mac_is_valid(config.mac) == 0U) {
        config_menu_set_status(menu, 1U, "UTHERNET II CARD MAC IS INVALID");
        return;
    }
    menu->ethernet_config = config;
    config_menu_save_settings(menu);
    if (menu->session_only != 0U) {
        return;
    }
    config_menu_ethernet_set_status_ip(menu,
                                       "READ UTHERNET II IP",
                                       0U,
                                       &menu->ethernet_config);
}

static void config_menu_ethernet_write_to_card(config_menu_t *menu)
{
    if (config_menu_ethernet_card_access(menu) == 0U) {
        return;
    }
    if (menu->platform.ethernet_write_config == NULL) {
        config_menu_set_status(menu, 1U, "UTHERNET II CONFIG WRITE UNAVAILABLE");
        return;
    }
    if (menu->platform.ethernet_write_config(menu->platform.ctx,
                                             &menu->ethernet_config) != 0) {
        config_menu_set_status(menu, 1U, "UTHERNET II CONFIG WRITE FAILED");
        return;
    }
    menu->ethernet_address_mode = CONFIG_MENU_ETHERNET_ADDRESS_STATIC;
    menu->ethernet_config_enabled = 1U;
    config_menu_save_settings(menu);
    if (menu->session_only != 0U) {
        return;
    }
    config_menu_ethernet_set_status_ip(menu,
                                       "WROTE UTHERNET II IP",
                                       0U,
                                       &menu->ethernet_config);
}

static void config_menu_ethernet_dhcp(config_menu_t *menu)
{
    (void)config_menu_start_ethernet_dhcp(menu, 1U);
}

static void config_menu_ethernet_test(config_menu_t *menu)
{
    uthernet2_test_result_t result;
    char ip[16];
    char text[CONFIG_MENU_STATUS_LEN];

    if (config_menu_ethernet_card_access(menu) == 0U) {
        return;
    }
    if (menu->platform.ethernet_test == NULL) {
        config_menu_set_status(menu, 1U, "UTHERNET II TEST UNAVAILABLE");
        return;
    }
    if (menu->ethernet_address_mode == CONFIG_MENU_ETHERNET_ADDRESS_STATIC) {
        if (menu->platform.ethernet_write_config == NULL) {
            config_menu_set_status(menu, 1U, "UTHERNET II CONFIG WRITE UNAVAILABLE");
            return;
        }
        if (menu->platform.ethernet_write_config(menu->platform.ctx,
                                                 &menu->ethernet_config) != 0) {
            config_menu_set_status(menu, 1U, "UTHERNET II CONFIG WRITE FAILED");
            return;
        }
    }
    if (menu->platform.ethernet_test(menu->platform.ctx, &result) != 0) {
        config_menu_set_status(menu, 1U, "UTHERNET II TEST FAILED");
        return;
    }
    config_menu_format_ipv4(result.config.ip, ip, sizeof(ip));
    (void)snprintf(text,
                   sizeof(text),
                   "W5100S V=0x%02X LINK %s IP %s",
                   (unsigned)result.version,
                   (result.link_up != 0U) ? "UP" : "DOWN",
                   ip);
    config_menu_set_status(menu, (result.link_up != 0U) ? 0U : 1U, text);
}

static uint32_t config_menu_onee_inhibit_reason(const config_menu_t *menu)
{
    if (menu == NULL) {
        return CARD_CTRL_ONEE_INHIBIT_RESET;
    }
    return (menu->onee_mode_status >> CARD_CTRL_ONEE_STATUS_INHIBIT_SHIFT) &
           CARD_CTRL_ONEE_STATUS_INHIBIT_MASK;
}

static void config_menu_set_onee_refusal_status(config_menu_t *menu)
{
    const uint32_t status = (menu != NULL) ? menu->onee_mode_status : 0U;
    const uint32_t reason = config_menu_onee_inhibit_reason(menu);
    const uint32_t signature =
        (status >> CARD_CTRL_ONEE_STATUS_SIGNATURE_SHIFT) &
        CARD_CTRL_ONEE_STATUS_SIGNATURE_MASK;
    const char *text;

    if ((status & CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT) == 0U ||
        signature != CARD_CTRL_ONEE_STATUS_SIGNATURE) {
        text = "ONE//e LOCKED: PL MODE NOT READY";
    } else if ((status & CARD_CTRL_ONEE_STATUS_APPLE_POWER_BIT) != 0U ||
               reason == CARD_CTRL_ONEE_INHIBIT_APPLE_POWER) {
        text = "ONE//e LOCKED: APPLE POWER PRESENT";
    } else if ((status & CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT) != 0U ||
               reason == CARD_CTRL_ONEE_INHIBIT_APPLE_ACTIVITY) {
        text = "ONE//e LOCKED: APPLE BUS ACTIVE";
    } else if ((status & CARD_CTRL_ONEE_STATUS_LOCKOUT_BIT) != 0U ||
               reason == CARD_CTRL_ONEE_INHIBIT_ACTIVITY_LOCKOUT) {
        text = "ONE//e LOCKED: APPLE ACTIVITY LOCKOUT";
    } else if ((status & CARD_CTRL_ONEE_STATUS_QUIET_BIT) == 0U) {
        text = "ONE//e LOCKED: WAITING FOR APPLE BUS QUIET";
    } else if ((status & CARD_CTRL_ONEE_STATUS_RESELECT_ARMED_BIT) == 0U ||
               reason == CARD_CTRL_ONEE_INHIBIT_RESELECT_REQUIRED) {
        text = "ONE//e LOCKED: RESELECT NOT ARMED";
    } else if (reason == CARD_CTRL_ONEE_INHIBIT_RESET) {
        text = "ONE//e LOCKED: PL RESET";
    } else if ((status & (CARD_CTRL_ONEE_STATUS_REQUEST_BIT |
                          CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT |
                          CARD_CTRL_ONEE_STATUS_SELECTED_BIT |
                          CARD_CTRL_ONEE_STATUS_ISOLATED_BIT)) != 0U) {
        text = "ONE//e LOCKED: PL MODE BUSY";
    } else {
        text = "ONE//e REQUEST REFUSED";
    }
    config_menu_set_status(menu, 1U, text);
}

static uint8_t config_menu_onee_restore_pending(const config_menu_t *menu)
{
    if (menu->platform.get_onee_restore_pending == NULL) {
        /* Without the hook, keep the conservative cancel behaviour. */
        return 1U;
    }
    return menu->platform.get_onee_restore_pending(menu->platform.ctx);
}

static void config_menu_toggle_onee_mode(config_menu_t *menu)
{
    uint8_t accepted;

    if (menu == NULL) {
        return;
    }

    menu->onee_persist_write_failed = 0U;
    menu->onee_persist_retry_polls = 0U;
    config_menu_poll_onee_mode(menu);
    if (menu->platform.set_onee_mode == NULL) {
        menu->onee_mode_state = CONFIG_MENU_ONEE_MODE_LOCKED;
        config_menu_set_status(menu, 1U, "ONE//e SERVICE UNAVAILABLE");
        return;
    }

    /* A saved ON which the service still holds as a pending restore is a
     * cancel action. A saved ON left behind by a transient hazard stop is
     * not: the service has already dropped that session, so the same row
     * starts the machine again. */
    if (menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING ||
        (menu->onee_mode_status & CARD_CTRL_ONEE_STATUS_REQUEST_BIT) != 0U ||
        (menu->onee_persisted_enabled != 0U &&
         config_menu_onee_restore_pending(menu) != 0U)) {
        (void)menu->platform.set_onee_mode(menu->platform.ctx, 0U);
        config_menu_poll_onee_mode(menu);
        if (menu->onee_persist_write_failed != 0U) {
            return;
        }
        config_menu_set_status(menu, 0U, "ONE//e OFF");
        return;
    }

    if (menu->onee_persist_write_failed != 0U) {
        config_menu_set_status(menu, 1U,
                               "ONE//e ON REFUSED: OFF STATE NOT SAVED");
        return;
    }

    /* Save and sync the global ON intent before the service can raise the PL
     * REQUEST bit. If storage fails, keep both the persisted choice and the
     * live machine OFF. */
    menu->onee_persisted_enabled = 1U;
    if (config_menu_save_settings_to_path(
            menu, APPLETINI_CFG_PATH, NULL) == 0U) {
        menu->onee_persisted_enabled = 0U;
        config_menu_set_status(menu, 1U,
                               "ONE//e ON REFUSED: STATE NOT SAVED");
        return;
    }

    accepted = menu->platform.set_onee_mode(menu->platform.ctx, 1U);
    if (accepted != 0U &&
        menu->platform.ack_onee_mode_persist_update != NULL) {
        /* request_start() queues the same ON value. It is already durable. */
        menu->platform.ack_onee_mode_persist_update(menu->platform.ctx, 1U);
    }
    config_menu_poll_onee_mode(menu);
    if (menu->onee_persist_write_failed != 0U) {
        return;
    }
    if (accepted == 0U) {
        config_menu_set_onee_refusal_status(menu);
    } else if (menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING) {
        config_menu_set_status(menu, 0U, "ONE//e RUNNING");
    } else {
        config_menu_set_status(menu, 0U, "ONE//e START REQUESTED");
    }
}

static void config_menu_adjust_gs_options(config_menu_t *menu, int8_t delta)
{
    const uint32_t count = config_menu_gs_item_count(menu);
    if (menu->item_focus == CONFIG_TRANSWARP_ITEM_ENABLE || menu->item_focus >= count) {
        config_menu_set_status(menu, 1U, count == 1U ?
            "ENABLE IIgs ACCELERATION IN THE BOOT MENU" : "CHANGE RAM SETTINGS IN THE BOOT MENU");
        return;
    }
    if (menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_SPEED) {
        menu->vtw_iigs_speed = (uint8_t)((menu->vtw_iigs_speed +
            (delta < 0 ? VTW_GS_SPEED_COUNT - 1U : 1U)) % VTW_GS_SPEED_COUNT);
    } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_MIRROR) {
        menu->vtw_iigs_video_mirror ^= 1U;
    } else {
        menu->vtw_iigs_ram = menu->vtw_iigs_ram == GS_RAM_8MB ? GS_RAM_14MB : GS_RAM_8MB;
    }
    boot_menu_service_set_gs_options(menu->vtw_iigs_ram, menu->vtw_iigs_video_mirror,
                                     vtw_gs_speeds[menu->vtw_iigs_speed].divider);
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    config_menu_set_status(menu, 0U, menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_SPEED ?
                           "IIgs SPEED SET" : "SETTINGS APPLY AT NEXT IIgs BOOT");
}

/* A single video edit must not reapply the slot, CPU or media settings. */
static void config_menu_apply_video_control(config_menu_t *menu, unsigned item)
{
    switch (item) {
    case CONFIG_VIDEO_ITEM_SCANLINES:
        if (menu->platform.set_scanlines)
            menu->platform.set_scanlines(menu->platform.ctx, menu->scanlines_mode);
        break;
    case CONFIG_VIDEO_ITEM_OUTPUT:
    case CONFIG_VIDEO_ITEM_VARIANT:
    case CONFIG_VIDEO_ITEM_VIDEO7:
    case CONFIG_VIDEO_ITEM_COL140M:
        config_menu_apply_video_output(menu);
        break;
    case CONFIG_VIDEO_ITEM_BORDER:
    case CONFIG_VIDEO_ITEM_BORDER_COLOR:
    case CONFIG_VIDEO_ITEM_BORDER_FLOOD:
        config_menu_apply_border(menu);
        break;
    case CONFIG_VIDEO_ITEM_PIXEL_MASK: config_menu_apply_video_pixel_mask(menu); break;
    case CONFIG_VIDEO_ITEM_GHOSTING: config_menu_apply_video_ghosting(menu); break;
    case CONFIG_VIDEO_ITEM_BLUR: config_menu_apply_video_blur(menu); break;
    case CONFIG_VIDEO_ITEM_GLOW: config_menu_apply_video_glow(menu); break;
    case CONFIG_VIDEO_ITEM_DOT_BLEED: config_menu_apply_video_dot_bleed(menu); break;
    case CONFIG_VIDEO_ITEM_BADGE: config_menu_apply_format_badge(menu); break;
    default: break;
    }
}

static void config_menu_apply_video_item(config_menu_t *menu)
{
    config_menu_apply_video_control(menu, menu->item_focus);
}

/* The settings service exports only the documented keys. Do not use the
 * complete file as a reply: it contains paths, bindings and network data. */
typedef enum {
    REMOTE_LOCKED, REMOTE_MENU, REMOTE_MODE, REMOTE_VIDEO, REMOTE_TONE,
    REMOTE_AUDIO, REMOTE_PLAYERS, REMOTE_CLOCK, REMOTE_DISK_SOUND, REMOTE_MOUSE,
    REMOTE_SPEED, REMOTE_MIRROR, REMOTE_STREAM, REMOTE_TIMEOUT, REMOTE_BOOT,
    REMOTE_OVERLAY, REMOTE_VTW_SPEED
} remote_action_t;

typedef struct {
    const char *key;
    remote_action_t action;
    unsigned item;
} remote_setting_t;

static const remote_setting_t remote_settings[] = {
    { "video.resolution", REMOTE_MODE, 0 },
    { "video.size_multiplier", REMOTE_MENU, 0 },
    { "video.border.enabled", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_BORDER },
    { "video.border.color", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_BORDER_COLOR },
    { "video.border.outside", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_BORDER_FLOOD },
    { "video.bezel.visible", REMOTE_OVERLAY, CONFIG_VIDEO_ITEM_SHOW_BEZEL },
    { "video.format.badge", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_BADGE },
    { "video.debug.overlay", REMOTE_OVERLAY, CONFIG_VIDEO_ITEM_DEBUG },
    { "video.scanlines", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_SCANLINES },
    { "video.pixel_mask", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_PIXEL_MASK },
    { "video.blur", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_BLUR },
    { "video.glow", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_GLOW },
    { "video.ghosting", REMOTE_VIDEO, CONFIG_VIDEO_ITEM_GHOSTING },
    { "video.brightness", REMOTE_TONE, 0 },
    { "video.black_level", REMOTE_TONE, 0 },
    { "video.contrast", REMOTE_TONE, 0 },
    { "video.gamma", REMOTE_TONE, 0 },
    { "vtw.enabled", REMOTE_LOCKED, 0 },
    { "ethernet.slot1.enabled", REMOTE_LOCKED, 0 },
    { "printing.ssc.enabled", REMOTE_LOCKED, 0 },
    { "slot2.card", REMOTE_LOCKED, 0 },
    { "phasor.slot4.enabled", REMOTE_LOCKED, 0 },
    { "applicard.slot5.enabled", REMOTE_LOCKED, 0 },
    { "slot5.processor", REMOTE_LOCKED, 0 },
    { "disk2.slot6.enabled", REMOTE_LOCKED, 0 },
    { "clock.enabled", REMOTE_CLOCK, 0 },
    { "smartport.ram32.enabled", REMOTE_LOCKED, 0 },
    { "usb.sdd.stream.enabled", REMOTE_STREAM, 0 },
    { "disk2.activity.visible", REMOTE_MENU, 0 },
    { "disk2.sound.volume", REMOTE_DISK_SOUND, 0 },
    { "phasor.volume", REMOTE_AUDIO, 0 },
    { "phasor.eq.bass", REMOTE_AUDIO, 0 },
    { "phasor.eq.mid", REMOTE_AUDIO, 0 },
    { "phasor.eq.treble", REMOTE_AUDIO, 0 },
    { "phasor.psg.mode", REMOTE_AUDIO, 0 },
    { "phasor.mockingboard.only", REMOTE_AUDIO, 0 },
    { "phasor.ssi.volume_db", REMOTE_AUDIO, 0 },
    { "phasor.ssi.pan.0", REMOTE_AUDIO, 0 },
    { "phasor.ssi.pan.1", REMOTE_AUDIO, 0 },
    { "phasor.pan.1", REMOTE_AUDIO, 0 },
    { "phasor.pan.2", REMOTE_AUDIO, 0 },
    { "phasor.pan.3", REMOTE_AUDIO, 0 },
    { "phasor.pan.4", REMOTE_AUDIO, 0 },
    { "phasor.pan.5", REMOTE_AUDIO, 0 },
    { "phasor.pan.6", REMOTE_AUDIO, 0 },
    { "phasor.pan.7", REMOTE_AUDIO, 0 },
    { "phasor.pan.8", REMOTE_AUDIO, 0 },
    { "phasor.pan.9", REMOTE_AUDIO, 0 },
    { "phasor.pan.10", REMOTE_AUDIO, 0 },
    { "phasor.pan.11", REMOTE_AUDIO, 0 },
    { "phasor.pan.12", REMOTE_AUDIO, 0 },
    { "slot2.player1.device", REMOTE_PLAYERS, 0 },
    { "slot2.player2.device", REMOTE_PLAYERS, 1 },
    { "slot2.player3.device", REMOTE_PLAYERS, 2 },
    { "slot2.player4.device", REMOTE_PLAYERS, 3 },
    { "boot.menu.seconds", REMOTE_TIMEOUT, 0 },
    { "boot.device", REMOTE_BOOT, 0 },
    { "ethernet.config.enabled", REMOTE_LOCKED, 0 },
    { "ethernet.address.mode", REMOTE_LOCKED, 0 },
    { "mouse.sensitivity", REMOTE_MOUSE, 0 }
};

static const remote_setting_t remote_gs_settings[] = {
    { "vtw.iigs.local_ram", REMOTE_LOCKED, 0 },
    { "vtw.iigs.speed", REMOTE_SPEED, 0 },
    { "vtw.iigs.video_mirror", REMOTE_MIRROR, 0 }
};

static const remote_setting_t remote_legacy_settings[] = {
    { .key = "video.output", .action = REMOTE_VIDEO, .item = CONFIG_VIDEO_ITEM_OUTPUT },
    { .key = "video.mono.color", .action = REMOTE_VIDEO, .item = CONFIG_VIDEO_ITEM_VARIANT },
    { .key = "video.color.mode", .action = REMOTE_VIDEO, .item = CONFIG_VIDEO_ITEM_VARIANT },
    { .key = "video.video7.monochrome", .action = REMOTE_VIDEO, .item = CONFIG_VIDEO_ITEM_VIDEO7 },
    { .key = "video.dhgr.col140m", .action = REMOTE_VIDEO, .item = CONFIG_VIDEO_ITEM_COL140M },
    { .key = "video.dot.bleed", .action = REMOTE_VIDEO, .item = CONFIG_VIDEO_ITEM_DOT_BLEED },
    { .key = "vtw.cpu", .action = REMOTE_LOCKED },
    { .key = "vtw.turbo.enabled", .action = REMOTE_LOCKED },
    { .key = "vtw.speed", .action = REMOTE_VTW_SPEED }
};

static const remote_setting_t *remote_find(const char *key, uint8_t gs)
{
    for (unsigned i = 0; i < sizeof(remote_settings)/sizeof(remote_settings[0]); ++i) {
        if (!strcmp(key, remote_settings[i].key)) return &remote_settings[i];
    }
    const remote_setting_t *extra = gs ? remote_gs_settings : remote_legacy_settings;
    const size_t count = (gs ? sizeof(remote_gs_settings) : sizeof(remote_legacy_settings)) / sizeof(*extra);
    for (size_t i = 0; i < count; ++i) {
        if (!strcmp(key, extra[i].key)) return &extra[i];
    }
    return NULL;
}

/* The native ADB mouse bypasses the USB MouseCard and its scale factor. */
static uint8_t remote_mouse_available(const config_menu_t *menu)
{
    if (menu->slot2_card != SLOT2_CARD_MOUSE ||
        (menu->onee_mode_state != CONFIG_MENU_ONEE_MODE_RUNNING &&
         !boot_menu_service_slot_rom_allowed(2U)))
        return 0;
    usb_hid_service_status_t status;
    usb_hid_service_get_status(&status);
    return status.ready;
}

/* ONE//e always runs the accelerator and can choose a different default
 * CPU from the host. Expose mode and divider together as one preset. */
static int remote_export_vtw(const config_menu_t *menu, settings_reply_t *reply)
{
    const vtw_cpu_t cpu = config_menu_vtw_cpu(menu);
    const vtw_speed_t speed = config_menu_vtw_speed(menu, cpu);
    const int index = vtw_preset_index(vtw_speed_ladder(cpu), speed.mode, speed.divider);
    const size_t space = sizeof(reply->text) - reply->length;
    const char digit[] = { (char)('0' + index), 0 };
    const int n = snprintf(reply->text + reply->length, space,
                           "vtw.enabled=%s\nvtw.cpu=%s\nvtw.speed=%s\n",
                           (menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING ||
                            menu->vtw_enabled) ? "ON" : "OFF",
                           vtw_cpu_name(cpu), index < 0 ? "CUSTOM" : digit);
    if (n < 0 || (size_t)n >= space) return 0;
    reply->length += (uint16_t)n;
    return 1;
}

static int remote_export(config_menu_t *menu, settings_reply_t *reply,
                         const remote_setting_t *check, const char *expected)
{
    static char file[APPLETINI_CFG_MAX];
    const uint8_t gs = config_menu_physical_iigs(menu);
    int matched = !check;
    int n = config_menu_build_settings(menu, 1, file);
    reply->length = 0;
    if (n <= 0) return -1;
    for (char *line = file, *end; line < file + n; line = end + 1) {
        end = memchr(line, '\n', file + n - line);
        if (!end) return -1;
        char *equals = memchr(line, '=', end - line);
        if (!equals) continue;
        *equals = 0;
        const remote_setting_t *entry = remote_find(line, gs);
        *equals = '=';
        if (!entry) continue;
        if (entry->action == REMOTE_MOUSE && !remote_mouse_available(menu)) continue;
        if (!gs && !strcmp(entry->key, "vtw.enabled")) {
            if (!remote_export_vtw(menu, reply)) return -1;
            continue;
        }
        if (!strcmp(entry->key, "vtw.cpu")) continue;
        if (entry == check) {
            *end = 0;
            matched = config_menu_str_ieq(equals + 1, expected);
            *end = '\n';
        }
        const size_t bytes = (size_t)(end + 1 - line);
        if (reply->length + bytes > sizeof(reply->text)) return -1;
        memcpy(reply->text + reply->length, line, bytes);
        reply->length += (uint16_t)bytes;
    }
    return matched;
}

static uint8_t remote_save(config_menu_t *menu, const remote_setting_t *entry,
                           settings_reply_t *reply)
{
    if (config_menu_save_settings(menu) != CONFIG_SAVED) {
        snprintf(reply->message, sizeof(reply->message), "%.62s", menu->status);
        return SETTINGS_UNSAVED;
    }
    if (entry->action == REMOTE_OVERLAY && entry->item == CONFIG_VIDEO_ITEM_SHOW_BEZEL) {
        config_menu_save_active_profile_if_selected(menu, 0U);
        if (menu->status_warning) {
            snprintf(reply->message, sizeof(reply->message), "%.62s", menu->status);
            return SETTINGS_UNSAVED;
        }
    }
    return SETTINGS_OK;
}

static uint8_t remote_change(config_menu_t *menu, uint8_t op, const char *key,
                             const char *value, settings_reply_t *reply)
{
    const remote_setting_t *entry = remote_find(key, config_menu_physical_iigs(menu));
    if (!entry) return SETTINGS_UNKNOWN;
    if (entry->action == REMOTE_LOCKED) return SETTINGS_LOCKED;
    if (menu->active) return SETTINGS_MENU_OPEN;
    if ((entry->action == REMOTE_MIRROR || entry->action == REMOTE_SPEED) &&
        !boot_menu_service_gs_ram_available()) return SETTINGS_LOCKED;
    if (entry->action == REMOTE_VIDEO && entry->item == CONFIG_VIDEO_ITEM_GLOW &&
        config_menu_glow_locked(menu)) {
        strcpy(reply->message, "Turn on Blur to use Glow.");
        return SETTINGS_LOCKED;
    }
    if (entry->action == REMOTE_MOUSE && !remote_mouse_available(menu)) {
        strcpy(reply->message, "USB mouse speed requires an active slot 2 USB MouseCard.");
        return SETTINGS_LOCKED;
    }
    if (entry->action == REMOTE_OVERLAY && config_menu_border_fills_background(menu)) {
        strcpy(reply->message, "Choose Bezel around the border or hide the border first.");
        return SETTINGS_LOCKED;
    }
    if (entry->action == REMOTE_PLAYERS &&
        entry->item >= config_menu_slot2_player_count(menu->slot2_card)) {
        strcpy(reply->message, "This player is unavailable on the slot 2 card.");
        return SETTINGS_LOCKED;
    }

    if (entry->action == REMOTE_VTW_SPEED) {
        const vtw_cpu_t cpu = config_menu_vtw_cpu(menu);
        const vtw_ladder_t ladder = vtw_speed_ladder(cpu);
        const int index = value[0] - '0';
        if (index < 0 || index >= ladder.count || value[1]) return SETTINGS_INVALID;
        const vtw_preset_t *preset = &ladder.presets[index];
        if (preset->mode == CARD_CTRL_VTW_SPEED_TURBO && !menu->vtw_turbo_enabled) {
            strcpy(reply->message, "Enable Turbo in the Appletini menu first.");
            return SETTINGS_LOCKED;
        }
        config_menu_apply_vtw_speed(menu, cpu, (vtw_speed_t){preset->mode, preset->divider});
        return remote_save(menu, entry, reply);
    }

    /* The file parser silently substitutes defaults. Only commit a canonical
     * round trip on the staged copy. No hardware or file I/O before this. */
    config_menu_t *candidate = config_menu_stage_settings(menu);
    config_menu_parse_key_value(candidate, key, value);
    int valid = remote_export(candidate, reply, entry, value);
    if (valid < 0) return SETTINGS_FAILED;
    if (!valid) return SETTINGS_INVALID;
    if (!strcmp(key, "video.color.mode") &&
        !config_menu_video_color_mode_allowed(menu, candidate->video_color_mode)) {
        strcpy(reply->message, "PAL modes require 50 Hz video.");
        return SETTINGS_LOCKED;
    }
    if (entry->action == REMOTE_BOOT && candidate->boot_device == CONFIG_BOOT_DEVICE_DISK2 &&
        !menu->disk2_slot6_enabled) {
        strcpy(reply->message, "Enable Disk II in slot 6 first.");
        return SETTINGS_LOCKED;
    }
    if (entry->action == REMOTE_STREAM && candidate->sdd_stream_enabled &&
        (menu->usb0_sd_remote_active || menu->ethernet_ftp_sd_remote_active)) {
        strcpy(reply->message, "Stop SD sharing first.");
        return SETTINGS_LOCKED;
    }
    if (entry->action == REMOTE_MODE && op != SETTINGS_KEEP &&
        candidate->output_mode != menu->output_mode) {
        reply->preview_mode = candidate->output_mode;
        strcpy(reply->message, "Click Keep within 15 seconds to use this resolution.");
        return SETTINGS_PREVIEW;
    }
    if (entry->action == REMOTE_SPEED &&
        !boot_menu_service_gs_set_speed(candidate->vtw_iigs_speed)) return SETTINGS_FAILED;
    if (entry->action == REMOTE_MIRROR &&
        !boot_menu_service_gs_set_mirror(candidate->vtw_iigs_video_mirror)) return SETTINGS_FAILED;

    config_menu_parse_key_value(menu, key, value);
    void *ctx = menu->platform.ctx;
    switch (entry->action) {
    case REMOTE_VIDEO:
        config_menu_apply_video_control(menu, entry->item);
        break;
    case REMOTE_TONE:
        if (menu->platform.set_video_tone) menu->platform.set_video_tone(ctx, menu->video_tone);
        break;
    case REMOTE_AUDIO:
        config_menu_phasor_apply(menu);
        break;
    case REMOTE_PLAYERS:
        if (menu->platform.set_slot2_player_devices)
            menu->platform.set_slot2_player_devices(ctx, menu->slot2_player_devices);
        break;
    case REMOTE_CLOCK:
        if (menu->platform.set_clock_enabled) menu->platform.set_clock_enabled(ctx, menu->clock_enabled);
        break;
    case REMOTE_DISK_SOUND:
        config_menu_apply_disk2_sound(menu);
        break;
    case REMOTE_MOUSE:
        if (menu->platform.set_mouse_sensitivity)
            menu->platform.set_mouse_sensitivity(ctx, menu->mouse_sensitivity);
        break;
    case REMOTE_SPEED:
        strcpy(reply->message, boot_menu_service_gs_live_speed() == SETTINGS_NONE ?
               "Speed saved for the next accelerated boot." : "Running speed changed.");
        break;
    case REMOTE_MIRROR:
        strcpy(reply->message, "Video mirror applies at the next accelerated boot.");
        break;
    case REMOTE_STREAM:
        if (menu->platform.set_sdd_stream_enabled)
            menu->platform.set_sdd_stream_enabled(ctx, menu->sdd_stream_enabled);
        break;
    case REMOTE_BOOT:
        if (menu->platform.set_boot_handoff)
            menu->platform.set_boot_handoff(ctx, menu->boot_device == CONFIG_BOOT_DEVICE_DISK2 ?
                                             CONFIG_BOOT_HANDOFF_DISK2 : CONFIG_BOOT_HANDOFF_SMARTPORT);
        break;
    case REMOTE_TIMEOUT:
        if (menu->platform.set_boot_timeout_ticks)
            menu->platform.set_boot_timeout_ticks(ctx, config_menu_boot_timeout_ticks(menu->boot_timeout_mode));
        break;
    default:
        break; /* The frontend reads these fields each frame. */
    }
    return remote_save(menu, entry, reply);
}

uint8_t config_menu_remote(void *ctx, uint8_t op, const char *key, const char *value,
                           settings_reply_t *reply)
{
    config_menu_t *menu = ctx;
    reply->config_version = APPLETINI_CFG_VERSION;
    const uint8_t gs = config_menu_physical_iigs(menu);
    /* A physical II/II+ or //e needs a valid identity report. A running
     * ONE//e owns its virtual slots even without a host report. */
    if (!menu || (!gs && menu->onee_mode_state != CONFIG_MENU_ONEE_MODE_RUNNING &&
                  !boot_menu_service_host_bus_master_allowed())) {
        strcpy(reply->message, "Apple II host not identified.");
        return SETTINGS_LOCKED;
    }
    uint8_t rc = SETTINGS_OK;
    if (op == SETTINGS_SET || op == SETTINGS_KEEP)
        rc = remote_change(menu, op, key, value, reply);
    if (op == SETTINGS_REVERT) strcpy(reply->message, "Resolution reverted.");
    if (rc != SETTINGS_PREVIEW && remote_export(menu, reply, NULL, NULL) < 0) {
        reply->length = 0;
        return SETTINGS_FAILED;
    }
    reply->live_speed = gs ? boot_menu_service_gs_live_speed() : SETTINGS_NONE;
    uint32_t map = gs ? boot_menu_service_iigs_slot_map() : 0U;
    reply->slots_valid = (map & CARD_CTRL_IIGS_SLOT_MAP_VALID_BIT) != 0;
    reply->slots = (uint8_t)map;
    return rc;
}

static uint8_t config_menu_adjust_focused_value(config_menu_t *menu, int8_t delta)
{
    uint32_t index;

    if (menu == NULL) {
        return 0U;
    }

    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
        (menu->item_focus == CONFIG_MENU_BOOT_RESET_COMPUTER_ITEM ||
         menu->item_focus == CONFIG_MENU_BOOT_REBOOT_COMPUTER_ITEM)) {
        menu->item_focus = delta < 0 ? CONFIG_MENU_BOOT_RESET_COMPUTER_ITEM :
                                      CONFIG_MENU_BOOT_REBOOT_COMPUTER_ITEM;
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
        menu->item_focus == CONFIG_MENU_BOOT_STARTUP_FIRMWARE_ITEM) {
        (void)delta;
        config_menu_cycle_startup_firmware(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_APPLICARD && menu->item_focus == 1U) {
        config_menu_cycle_slot5_processor(menu, delta);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_TRANSWARP && config_menu_physical_iigs(menu)) {
        if (menu->item_focus != CONFIG_TRANSWARP_ITEM_GS_RAM &&
            menu->item_focus != CONFIG_TRANSWARP_ITEM_GS_SPEED) return 0U;
        config_menu_adjust_gs_options(menu, delta);
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_TRANSWARP &&
        menu->item_focus == CONFIG_TRANSWARP_ITEM_SPEED) {
        config_menu_vtw_cycle_speed(menu, delta);
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_TRANSWARP &&
        menu->item_focus == CONFIG_TRANSWARP_ITEM_CPU) {
        config_menu_vtw_cycle_cpu(menu);
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_TRANSWARP &&
        menu->item_focus == CONFIG_TRANSWARP_ITEM_WINDOW) {
        config_menu_vtw_cycle_slowdown_window(menu, delta);
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
        menu->item_focus == CONFIG_MENU_BOOT_ONEE_STANDARD_ITEM &&
        config_menu_onee_fixed_bindings_active(menu) != 0U) {
        (void)delta;
        config_menu_toggle_onee_video_standard(menu);
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_RESOLUTION) {
        config_menu_cycle_output_mode(menu, delta);
        config_menu_save_settings(menu);
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_SIZE_MULTIPLIER) {
        config_menu_cycle_size_multiplier(menu, delta);
        config_menu_save_settings(menu);
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_SCANLINES) {
        if (delta < 0) {
            menu->scanlines_mode = (menu->scanlines_mode == APPLETINI_SCANLINES_OFF) ?
                APPLETINI_SCANLINES_STRONG : (uint8_t)(menu->scanlines_mode - 1U);
        } else {
            menu->scanlines_mode =
                (uint8_t)((menu->scanlines_mode + 1U) % APPLETINI_SCANLINES_COUNT);
        }
        config_menu_apply_video_item(menu);
        config_menu_save_settings(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus >= CONFIG_VIDEO_ITEM_BRIGHTNESS &&
        menu->item_focus <= CONFIG_VIDEO_ITEM_GAMMA) {
        video_tone_t before = menu->video_tone;
        config_menu_adjust_tone(menu, delta);
        if (memcmp(&before, &menu->video_tone, sizeof(before)) != 0) {
            if (menu->platform.set_video_tone)
                menu->platform.set_video_tone(menu->platform.ctx, menu->video_tone);
            config_menu_save_settings(menu);
        }
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_PIXEL_MASK) {
        config_menu_cycle_video_pixel_mask(menu, delta);
        config_menu_apply_video_item(menu);
        config_menu_save_settings(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_OUTPUT) {
        menu->video_output_mono = menu->video_output_mono ? 0U : 1U;
        config_menu_apply_video_item(menu);
        config_menu_save_settings(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_VARIANT) {
        if (menu->video_output_mono != 0U) {
            menu->video_mono_color =
                config_menu_next_mono_color(menu->video_mono_color, delta);
        } else {
            menu->video_color_mode =
                config_menu_next_color_mode(menu, menu->video_color_mode, delta);
        }
        config_menu_apply_video_item(menu);
        config_menu_save_settings(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_GHOSTING) {
        int32_t strength =
            (int32_t)menu->video_ghosting_strength + (int32_t)delta;
        if (strength < 0) {
            strength = 0;
        }
        if (strength > (int32_t)APPLETINI_VIDEO_GHOSTING_MAX) {
            strength = (int32_t)APPLETINI_VIDEO_GHOSTING_MAX;
        }
        if (menu->video_ghosting_strength != (uint8_t)strength) {
            menu->video_ghosting_strength = (uint8_t)strength;
            config_menu_apply_video_item(menu);
            config_menu_save_settings(menu);
        }
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_BLUR) {
        int32_t strength =
            (int32_t)menu->video_blur_strength + (int32_t)delta;
        if (strength < 0) {
            strength = 0;
        }
        if (strength > (int32_t)APPLETINI_VIDEO_BLUR_MAX) {
            strength = (int32_t)APPLETINI_VIDEO_BLUR_MAX;
        }
        if (menu->video_blur_strength != (uint8_t)strength) {
            menu->video_blur_strength = (uint8_t)strength;
            config_menu_apply_video_item(menu);
            config_menu_save_settings(menu);
        }
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_GLOW) {
        if (config_menu_glow_locked(menu)) return 1U;
        int32_t strength =
            (int32_t)menu->video_glow_strength + (int32_t)delta;
        if (strength < 0) {
            strength = 0;
        }
        if (strength > (int32_t)APPLETINI_VIDEO_GLOW_MAX) {
            strength = (int32_t)APPLETINI_VIDEO_GLOW_MAX;
        }
        if (menu->video_glow_strength != (uint8_t)strength) {
            menu->video_glow_strength = (uint8_t)strength;
            config_menu_apply_video_item(menu);
            config_menu_save_settings(menu);
        }
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_DOT_BLEED) {
        /* Ignore edits while the control is hidden with Color output. */
        if (menu->video_output_mono != 0U) {
            int32_t level =
                (int32_t)menu->video_dot_bleed + (int32_t)delta;
            if (level < 0) {
                level = 0;
            }
            if (level > (int32_t)APPLETINI_VIDEO_DOT_BLEED_MAX) {
                level = (int32_t)APPLETINI_VIDEO_DOT_BLEED_MAX;
            }
            if (menu->video_dot_bleed != (uint8_t)level) {
                menu->video_dot_bleed = (uint8_t)level;
                config_menu_apply_video_item(menu);
                config_menu_save_settings(menu);
            }
        }
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_BORDER_COLOR) {
        if (delta < 0) {
            menu->border_color = (menu->border_color == 0u) ?
                15u : (uint8_t)(menu->border_color - 1u);
        } else {
            menu->border_color = (uint8_t)((menu->border_color + 1u) & 0x0Fu);
        }
        config_menu_apply_video_item(menu);
        config_menu_save_settings(menu);
        return 1u;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        menu->item_focus == CONFIG_VIDEO_ITEM_BORDER_FLOOD) {
        (void)delta;
        menu->border_flood = (menu->border_flood != 0u) ? 0u : 1u;
        config_menu_apply_video_item(menu);
        config_menu_save_settings(menu);
        return 1u;
    }

    if (menu->tab == CONFIG_TAB_VIDEO &&
        config_menu_border_fills_background(menu) &&
        menu->item_focus >= CONFIG_VIDEO_ITEM_SHOW_BEZEL &&
        menu->item_focus <= CONFIG_VIDEO_ITEM_DEBUG) {
        return 1u;
    }

    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS && menu->item_focus == 0U) {
        if (delta < 0) {
            menu->boot_timeout_mode =
                (menu->boot_timeout_mode == 0U) ?
                    (uint8_t)(CONFIG_BOOT_TIMEOUT_COUNT - 1U) :
                    (uint8_t)(menu->boot_timeout_mode - 1U);
        } else {
            menu->boot_timeout_mode =
                (uint8_t)((menu->boot_timeout_mode + 1U) %
                          CONFIG_BOOT_TIMEOUT_COUNT);
        }
        config_menu_apply_boot_runtime(menu);
        config_menu_save_settings(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS && menu->item_focus == 1U) {
        if (menu->boot_device == CONFIG_BOOT_DEVICE_SMARTPORT) {
            menu->boot_device = CONFIG_BOOT_DEVICE_DISK2;
        } else {
            menu->boot_device = CONFIG_BOOT_DEVICE_SMARTPORT;
        }
        config_menu_apply_boot_runtime(menu);
        config_menu_save_settings(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
        menu->item_focus == CONFIG_MENU_BOOT_ONEE_ITEM) {
        (void)delta;
        config_menu_toggle_onee_mode(menu);
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_DISK2 && menu->item_focus == 4U) {
        int32_t volume = (int32_t)menu->disk2_sound_volume + (int32_t)delta;
        if (volume < 0) {
            volume = 0;
        }
        if (volume > (int32_t)CONFIG_MAX_DISK2_SOUND_VOLUME) {
            volume = (int32_t)CONFIG_MAX_DISK2_SOUND_VOLUME;
        }
        if (menu->disk2_sound_volume != (uint8_t)volume) {
            menu->disk2_sound_volume = (uint8_t)volume;
            config_menu_apply_disk2_sound(menu);
            config_menu_save_settings(menu);
        }
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_MOCKINGBOARD) {
        return config_menu_phasor_adjust(menu, delta);
    }

    if (menu->tab == CONFIG_TAB_ETHERNET) {
        if (menu->ethernet_slot1_enabled == 0U) {
            menu->item_focus = CONFIG_ETHERNET_ITEM_SLOT;
            return 1U;
        }
        if (menu->item_focus == CONFIG_ETHERNET_ITEM_MODE) {
            (void)delta;
            config_menu_ethernet_toggle_mode(menu);
            return 1U;
        }
        if (config_menu_ethernet_adjust_value(menu, delta) != 0U) {
            return 1U;
        }
    }

    if (menu->tab == CONFIG_TAB_CLOCK &&
        config_menu_adjust_clock_field(menu, delta) != 0U) {
        return 1U;
    }

    if (menu->tab == CONFIG_TAB_MOUSE && config_menu_slot2_adjust(menu, delta)) {
        return 1U;
    }
    if (menu->tab == CONFIG_TAB_MOUSE && menu->slot2_card == SLOT2_CARD_MOUSE &&
        menu->item_focus == 2U) {
        index = config_menu_mouse_sensitivity_index(menu->mouse_sensitivity);
        if (delta < 0) {
            if (index > 0U) {
                --index;
            }
        } else if (index < (MOUSE_SENSITIVITY_STEP_COUNT - 1U)) {
            ++index;
        }
        if (menu->mouse_sensitivity != k_mouse_sensitivity_steps[index]) {
            menu->mouse_sensitivity = k_mouse_sensitivity_steps[index];
            if (menu->platform.set_mouse_sensitivity != NULL) {
                menu->platform.set_mouse_sensitivity(menu->platform.ctx,
                                                     menu->mouse_sensitivity);
            }
            config_menu_save_settings(menu);
        }
        return 1U;
    }

    return 0U;
}

static int config_menu_reload_smartport_device(config_menu_t *menu, uint8_t device)
{
    int rc = 0;
    char text[CONFIG_MENU_STATUS_LEN];
    const uint8_t index = (uint8_t)(device - 1U);

    if (menu == NULL || device == 0U || device > SMARTPORT_DEVICE_COUNT) {
        return -1;
    }

    if (menu->platform.set_smartport_image_path != NULL) {
        rc = menu->platform.set_smartport_image_path(menu->platform.ctx,
                                                    device,
                                                    menu->smartport_disk_paths[index]);
    }
    if (rc == 0 && menu->platform.reset_smartport_media != NULL) {
        rc = menu->platform.reset_smartport_media(menu->platform.ctx, device);
    }

    if (rc == 0) {
        (void)snprintf(text,
                       sizeof(text),
                       "SMARTPORT SP%u: %.76s",
                       (unsigned)device,
                       config_menu_basename(menu->smartport_disk_paths[index]));
        config_menu_set_status(menu, 0U, text);
    } else {
        (void)snprintf(text,
                       sizeof(text),
                       "SMARTPORT SP%u LOAD FAILED RC=%d",
                       (unsigned)device,
                       rc);
        config_menu_set_status(menu, 1U, text);
    }
    return rc;
}

static void config_menu_clear_smartport_device(config_menu_t *menu, uint8_t device)
{
    int rc = 0;
    char text[CONFIG_MENU_STATUS_LEN];
    const uint8_t index = (uint8_t)(device - 1U);

    if (menu == NULL || device == 0U || device > SMARTPORT_DEVICE_COUNT) {
        return;
    }

    if (menu->platform.set_smartport_image_path)
        rc = config_menu_set_sp_path(menu, device, "");
    if (rc) {
        (void)config_menu_set_sp_path(menu, device, menu->smartport_disk_paths[index]);
        config_menu_set_status(menu, 1U, "SMARTPORT EJECT FAILED");
        return;
    }
    menu->smartport_disk_paths[index][0] = '\0';
    menu->smartport_slots[index] = 0U;
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    (void)snprintf(text,
                   sizeof(text),
                   "SMARTPORT SP%u EMPTIED",
                   (unsigned)device);
    config_menu_set_status(menu, 0U, text);
}

static int config_menu_load_disk2_drive(config_menu_t *menu, uint8_t drive, const char *path)
{
    char text[CONFIG_MENU_STATUS_LEN];
    if (!menu->platform.set_disk2_image_path ||
        menu->platform.set_disk2_image_path(menu->platform.ctx, drive, path)) {
        config_menu_set_status(menu, 1U, "DISK II LOAD FAILED. CHECK DRIVE");
        return 0;
    }
    if (menu->platform.play_disk2_sound_event)
        menu->platform.play_disk2_sound_event(menu->platform.ctx, CONFIG_DISK2_SOUND_EVENT_DOOR_CLOSE);
    snprintf(text, sizeof(text), "DISK II D%u: %.76s", (unsigned)drive + 1U,
             config_menu_basename(path));
    config_menu_set_status(menu, 0U, text);
    return 1;
}

static void config_menu_clear_disk2_drive(config_menu_t *menu, uint8_t drive)
{
    char text[CONFIG_MENU_STATUS_LEN];

    if (menu == NULL || drive >= 2U) {
        return;
    }

    if (!menu->platform.set_disk2_image_path ||
        menu->platform.set_disk2_image_path(menu->platform.ctx, drive, "")) {
        config_menu_set_status(menu, 1U, "DISK II EJECT FAILED");
        return;
    }
    menu->disk2_disk_paths[drive][0] = '\0';
    menu->disk2_slots[drive][0] = 0U;
    if (menu->platform.play_disk2_sound_event != NULL) {
        menu->platform.play_disk2_sound_event(
            menu->platform.ctx,
            CONFIG_DISK2_SOUND_EVENT_DOOR_OPEN);
    }
    if (config_menu_save_settings(menu) != CONFIG_SAVED) return;
    (void)snprintf(text,
                   sizeof(text),
                   "DISK II D%u EMPTIED",
                   (unsigned)drive + 1U);
    config_menu_set_status(menu, 0U, text);
}

static uint8_t config_menu_browser_is_disk2_target(uint8_t target)
{
    return (target == CONFIG_BROWSER_TARGET_DISK2_D1 ||
            target == CONFIG_BROWSER_TARGET_DISK2_D2) ? 1U : 0U;
}

static uint8_t config_menu_browser_is_smartport_target(uint8_t target)
{
    return (target >= CONFIG_BROWSER_TARGET_SMARTPORT_1 &&
            target <= CONFIG_BROWSER_TARGET_SMARTPORT_8) ? 1U : 0U;
}

static uint8_t config_menu_browser_is_disk_target(uint8_t target)
{
    return (config_menu_browser_is_disk2_target(target) != 0U ||
            config_menu_browser_is_smartport_target(target) != 0U) ? 1U : 0U;
}

static uint8_t config_menu_browser_is_bezel_target(uint8_t target)
{
    return (target == CONFIG_BROWSER_TARGET_BEZEL) ? 1U : 0U;
}

/* Map a browser target to its remember-last-directory category. */
static uint8_t config_menu_browser_category(uint8_t target)
{
    if (config_menu_browser_is_smartport_target(target) != 0U) {
        return CONFIG_BROWSER_CAT_SMARTPORT;
    }
    if (config_menu_browser_is_disk2_target(target) != 0U) {
        return CONFIG_BROWSER_CAT_DISK2;
    }
    if (config_menu_browser_is_bezel_target(target) != 0U) {
        return CONFIG_BROWSER_CAT_BEZEL;
    }
    if (target == CONFIG_BROWSER_TARGET_VIDEO_ROM) {
        return CONFIG_BROWSER_CAT_ROM;
    }
    if (target == CONFIG_BROWSER_TARGET_PRINTOUT) {
        return CONFIG_BROWSER_CAT_PRINTOUT;
    }
    return CONFIG_BROWSER_CAT_PROFILE;   /* PROFILE_IMAGE */
}

/* Is this directory openable right now (card present, path exists)? */
static uint8_t config_menu_dir_accessible(const char *dir)
{
    DIR d;

    if (dir == NULL || dir[0] == '\0') {
        return 0U;
    }
    if (f_opendir(&d, dir) != FR_OK) {
        return 0U;
    }
    (void)f_closedir(&d);
    return 1U;
}

/* Record the current browse directory as the last-visited one for the
 * active feature category (persisted at the next config save). */
static void config_menu_browser_remember_dir(config_menu_t *menu)
{
    uint8_t cat;

    if (menu == NULL) {
        return;
    }
    cat = config_menu_browser_category(menu->browser_target);
    config_menu_copy_text(menu->browser_last_dir[cat],
                          sizeof(menu->browser_last_dir[cat]),
                          menu->browser_dir);
}

static uint8_t config_menu_browser_target_smartport_device(uint8_t target)
{
    if (config_menu_browser_is_smartport_target(target) == 0U) {
        return 1U;
    }
    return (uint8_t)(target - CONFIG_BROWSER_TARGET_SMARTPORT_1 + 1U);
}

static uint8_t config_menu_browser_entry_is_duplicate_image(
    const config_menu_t *menu,
    const config_browser_entry_t *entry)
{
    uint8_t device;
    uint8_t drive;

    if (menu == NULL || entry == NULL ||
        entry->type != CONFIG_BROWSER_ENTRY_FILE) {
        return 0U;
    }
    if (config_menu_browser_is_smartport_target(menu->browser_target) != 0U) {
        device = config_menu_browser_target_smartport_device(menu->browser_target);
        return config_menu_smartport_path_in_use(menu, device, entry->path);
    }
    if (config_menu_browser_is_disk2_target(menu->browser_target) != 0U) {
        drive = (menu->browser_target == CONFIG_BROWSER_TARGET_DISK2_D2) ?
            1U : 0U;
        return config_menu_disk2_path_in_use(menu, drive, entry->path);
    }
    return 0U;
}

static uint8_t config_menu_browser_entry_is_disabled(
    const config_menu_t *menu,
    const config_browser_entry_t *entry)
{
    if (menu == NULL || entry == NULL) {
        return 1U;
    }
    return (entry->type == CONFIG_BROWSER_ENTRY_FILTERED ||
            config_menu_browser_entry_is_duplicate_image(menu, entry) != 0U) ?
        1U : 0U;
}

static const char *config_menu_browser_title(uint8_t target)
{
    static char title[32];

    switch (target) {
    case CONFIG_BROWSER_TARGET_DISK2_D1:
        return "Disk II Slot 6 Drive 1";
    case CONFIG_BROWSER_TARGET_DISK2_D2:
        return "Disk II Slot 6 Drive 2";
    case CONFIG_BROWSER_TARGET_BEZEL:
        return "Bezel PNG";
    case CONFIG_BROWSER_TARGET_VIDEO_ROM:
        return "Video ROM";
    case CONFIG_BROWSER_TARGET_PROFILE_IMAGE:
        return "Profile Image PNG";
    case CONFIG_BROWSER_TARGET_PRINTOUT:
        return "Printouts  -  Select a file for actions";
    default:
        if (config_menu_browser_is_smartport_target(target) != 0U) {
            (void)snprintf(title,
                           sizeof(title),
                           "SmartPort SP%u",
                           (unsigned)config_menu_browser_target_smartport_device(target));
            return title;
        }
        return "File Browser";
    }
}

static const char *config_menu_browser_empty_text(uint8_t target)
{
    switch (target) {
    case CONFIG_BROWSER_TARGET_DISK2_D1:
        return "[EMPTY DISK 1]";
    case CONFIG_BROWSER_TARGET_DISK2_D2:
        return "[EMPTY DISK 2]";
    case CONFIG_BROWSER_TARGET_BEZEL:
        return "[AUTO BEZEL]";
    case CONFIG_BROWSER_TARGET_VIDEO_ROM:
        return "[FIRMWARE ROM (US Enhanced)]";
    case CONFIG_BROWSER_TARGET_PROFILE_IMAGE:
        return "[CANCEL IMAGE]";
    default:
        if (config_menu_browser_is_smartport_target(target) != 0U) {
            return "[EMPTY SMARTPORT DEVICE]";
        }
        return "[EMPTY]";
    }
}

static uint8_t config_menu_browser_accepts(const config_menu_t *menu,
                                           const FILINFO *info)
{
    if (menu == NULL || info == NULL || info->fname[0] == '\0') {
        return 0U;
    }
    if (info->fname[0] == '.') {
        return 0U;
    }
    if ((info->fattrib & AM_DIR) != 0U) {
        return 1U;
    }
    if (config_menu_browser_is_smartport_target(menu->browser_target) != 0U) {
        return config_menu_has_smartport_ext(info->fname);
    }
    if (config_menu_browser_is_disk2_target(menu->browser_target) != 0U) {
        return config_menu_has_disk2_ext(info->fname, info->fsize);
    }
    if (config_menu_browser_is_bezel_target(menu->browser_target) != 0U) {
        return config_menu_has_png_ext(info->fname);
    }
    if (menu->browser_target == CONFIG_BROWSER_TARGET_VIDEO_ROM) {
        return config_menu_is_video_rom_file(info->fname, info->fsize);
    }
    if (menu->browser_target == CONFIG_BROWSER_TARGET_PROFILE_IMAGE) {
        return config_menu_has_png_ext(info->fname);
    }
    if (menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT) {
        return config_menu_has_png_ext(info->fname);
    }
    return 0U;
}

static void config_menu_browser_add_entry(config_menu_t *menu,
                                          config_browser_entry_type_t type,
                                          const char *name,
                                          const char *path,
                                          uint8_t read_only)
{
    config_browser_entry_t *entry;

    if (menu == NULL) {
        return;
    }

    if (menu->browser_count < CONFIG_BROWSER_MAX_ENTRIES) {
        entry = &g_browser_entries[menu->browser_count++];
    } else {
        uint16_t index = CONFIG_BROWSER_MAX_ENTRIES;
        ++menu->browser_more;

        /* Keep images and directories ahead of text documents, and text
         * documents ahead of unsupported files when the list is full. */
        if (type == CONFIG_BROWSER_ENTRY_FILTERED) {
            return;
        }
        while (index > 0U &&
               g_browser_entries[index - 1U].type != CONFIG_BROWSER_ENTRY_FILTERED) {
            --index;
        }
        if (index == 0U && type != CONFIG_BROWSER_ENTRY_TEXT) {
            index = CONFIG_BROWSER_MAX_ENTRIES;
            while (index > 0U &&
                   g_browser_entries[index - 1U].type != CONFIG_BROWSER_ENTRY_TEXT) {
                --index;
            }
        }
        if (index == 0U) {
            return;
        }
        entry = &g_browser_entries[index - 1U];
    }
    memset(entry, 0, sizeof(*entry));
    entry->type = type;
    entry->read_only = read_only;
    config_menu_copy_text(entry->name, sizeof(entry->name), name);
    config_menu_copy_text(entry->path, sizeof(entry->path), path);
}

static int config_menu_browser_compare(const config_browser_entry_t *a,
                                       const config_browser_entry_t *b)
{
    const char *an;
    const char *bn;

    if (a == NULL || b == NULL) {
        return 0;
    }
    if (a->type == CONFIG_BROWSER_ENTRY_DIR && b->type != CONFIG_BROWSER_ENTRY_DIR) {
        return -1;
    }
    if (a->type != CONFIG_BROWSER_ENTRY_DIR && b->type == CONFIG_BROWSER_ENTRY_DIR) {
        return 1;
    }

    an = a->name;
    bn = b->name;
    while (*an != '\0' && *bn != '\0') {
        const uint8_t ac = config_menu_ascii_lower((uint8_t)*an);
        const uint8_t bc = config_menu_ascii_lower((uint8_t)*bn);
        if (ac != bc) {
            return (ac < bc) ? -1 : 1;
        }
        ++an;
        ++bn;
    }
    if (*an == '\0' && *bn == '\0') {
        return 0;
    }
    return (*an == '\0') ? -1 : 1;
}

static void config_menu_browser_sort(config_menu_t *menu)
{
    uint16_t start;
    uint16_t i;

    if (menu == NULL || menu->browser_count <= 2U) {
        return;
    }
    start = 0U;
    while (start < menu->browser_count &&
           (g_browser_entries[start].type == CONFIG_BROWSER_ENTRY_CLOSE ||
            g_browser_entries[start].type == CONFIG_BROWSER_ENTRY_EMPTY ||
            g_browser_entries[start].type == CONFIG_BROWSER_ENTRY_PARENT)) {
        ++start;
    }
    if ((uint16_t)(start + 1U) >= menu->browser_count) {
        return;
    }
    for (i = (uint16_t)(start + 1U); i < menu->browser_count; ++i) {
        config_browser_entry_t item = g_browser_entries[i];
        uint16_t j = i;

        while (j > start &&
               config_menu_browser_compare(&item, &g_browser_entries[j - 1U]) < 0) {
            g_browser_entries[j] = g_browser_entries[j - 1U];
            --j;
        }
        g_browser_entries[j] = item;
    }
}

/* Accept only canonical FatFs components. Trailing spaces and dots
 * otherwise give one directory several spellings. */
uint8_t config_menu_printout_path(const char *path, uint8_t file)
{
    if (!path || strlen(path) >= CONFIG_MENU_PATH_LEN || strchr(path, '\\')) return 0U;
    for (const char *root = PRINTER_SERVICE_DIR; *root; ++root, ++path) {
        if (config_menu_ascii_lower(*path) != config_menu_ascii_lower(*root)) return 0U;
    }
    if (!*path) return !file;
    while (*path) {
        if (*path++ != '/') return 0U;
        const char *part = path;
        while (*path && *path != '/') {
            if ((unsigned char)*path < 32 || *path == ':') return 0U;
            ++path;
        }
        if (path == part || path[-1] == ' ' || path[-1] == '.') return 0U;
    }
    return 1U;
}

static FRESULT config_menu_browser_refresh(config_menu_t *menu)
{
    DIR dir;
    FILINFO info;
    FRESULT fr;

    if (menu == NULL || menu->browser_active == 0U) {
        return FR_INVALID_OBJECT;
    }

    menu->browser_count = 0U;
    menu->browser_more = 0U;
    menu->browser_long_path = 0U;
    if (menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT &&
        !config_menu_printout_path(menu->browser_dir, 0U)) return FR_INVALID_OBJECT;
    /* The printout browser is jailed to its directory: its root shows
     * [CLOSE] instead of [..], and it has no [EMPTY] selection row. */
    if (config_menu_path_is_root(menu->browser_dir) != 0U ||
        (menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT &&
         config_menu_path_ieq(menu->browser_dir, PRINTER_SERVICE_DIR) != 0U)) {
        config_menu_browser_add_entry(menu, CONFIG_BROWSER_ENTRY_CLOSE, "[CLOSE]", "", 0U);
    } else {
        char parent[CONFIG_MENU_PATH_LEN];

        config_menu_parent_path(menu->browser_dir, parent, sizeof(parent));
        config_menu_browser_add_entry(menu, CONFIG_BROWSER_ENTRY_PARENT, "[..]", parent, 0U);
    }
    if (menu->browser_target != CONFIG_BROWSER_TARGET_PRINTOUT) {
        config_menu_browser_add_entry(menu,
                                      CONFIG_BROWSER_ENTRY_EMPTY,
                                      config_menu_browser_empty_text(menu->browser_target),
                                      "",
                                      0U);
    }

    fr = f_opendir(&dir, menu->browser_dir);
    if (fr != FR_OK) {
        fr = config_menu_mount_sd();
        if (fr != FR_OK) {
            return fr;
        }
        fr = f_opendir(&dir, menu->browser_dir);
        if (fr != FR_OK) {
            return fr;
        }
    }

    for (;;) {
        uint8_t accepted;

        fr = f_readdir(&dir, &info);
        if (fr != FR_OK || info.fname[0] == '\0') {
            break;
        }
        /* Hide dot files and directories before disk browsers add unsupported files. */
        if (info.fname[0] == '.') {
            continue;
        }
        accepted = config_menu_browser_accepts(menu, &info);
        if (accepted != 0U ||
            config_menu_browser_is_disk_target(menu->browser_target) != 0U) {
            char path[CONFIG_MENU_PATH_LEN];
            config_browser_entry_type_t type = ((info.fattrib & AM_DIR) != 0U) ?
                CONFIG_BROWSER_ENTRY_DIR :
                (accepted != 0U ? CONFIG_BROWSER_ENTRY_FILE : CONFIG_BROWSER_ENTRY_FILTERED);

            if (type == CONFIG_BROWSER_ENTRY_FILTERED &&
                config_menu_has_txt_ext(info.fname) != 0U) {
                type = CONFIG_BROWSER_ENTRY_TEXT;
            }
            if (config_menu_join_path(menu->browser_dir,
                                      info.fname,
                                      path,
                                      sizeof(path)) != 0U) {
                const uint8_t read_only =
                    ((type == CONFIG_BROWSER_ENTRY_FILE ||
                      type == CONFIG_BROWSER_ENTRY_FILTERED) &&
                     (info.fattrib & AM_RDO) != 0U) ? 1U : 0U;
                config_menu_browser_add_entry(menu, type, info.fname, path, read_only);
            } else {
                menu->browser_long_path = 1U;
            }
        }
    }
    (void)f_closedir(&dir);
    if (fr != FR_OK) {
        return fr;
    }

    config_menu_browser_sort(menu);
    if (menu->browser_count == 0U) {
        menu->browser_selected = 0U;
        menu->browser_top = 0U;
    } else if (menu->browser_selected >= menu->browser_count) {
        menu->browser_selected = (uint16_t)(menu->browser_count - 1U);
    }
    return FR_OK;
}

static FRESULT config_menu_browser_get_entry(const config_menu_t *menu,
                                             uint16_t index,
                                             config_browser_entry_t *out)
{
    if (menu == NULL || out == NULL || menu->browser_active == 0U) {
        return FR_INVALID_OBJECT;
    }
    if (index >= menu->browser_count || index >= CONFIG_BROWSER_MAX_ENTRIES) {
        return FR_NO_FILE;
    }
    *out = g_browser_entries[index];
    return FR_OK;
}

static void config_menu_browser_preview_clear(void)
{
    if (g_browser_preview_cache.pixels != NULL) {
        profile_manager_free_bgra32(g_browser_preview_cache.pixels);
    }
    memset(&g_browser_preview_cache, 0, sizeof(g_browser_preview_cache));
}

static void config_menu_browser_preview_prepare(config_menu_t *menu);

/* Re-list the open browser after a printout delete/rename so the entries
 * and the preview match the directory again. */
void config_menu_browser_reload_after_fileop(config_menu_t *menu)
{
    if (menu == NULL || menu->browser_active == 0U) {
        return;
    }
    config_menu_browser_preview_clear();
    if (config_menu_browser_refresh(menu) == FR_OK) {
        config_menu_browser_preview_prepare(menu);
    }
}

/* Name and path of the currently selected FILE row, for the printout
 * rename/delete actions. Returns 0 when the selection is not a file. */
uint8_t config_menu_browser_selected_file(const config_menu_t *menu,
                                          char *name,
                                          size_t name_len,
                                          char *path,
                                          size_t path_len)
{
    config_browser_entry_t entry;

    if (menu == NULL || menu->browser_active == 0U ||
        config_menu_browser_get_entry(menu, menu->browser_selected,
                                      &entry) != FR_OK ||
        entry.type != CONFIG_BROWSER_ENTRY_FILE ||
        config_menu_browser_entry_is_disabled(menu, &entry) != 0U) {
        return 0U;
    }
    if (name != NULL) {
        config_menu_copy_text(name, name_len, entry.name);
    }
    if (path != NULL) {
        config_menu_copy_text(path, path_len, entry.path);
    }
    return 1U;
}

static void config_menu_browser_preview_prepare(config_menu_t *menu)
{
    config_browser_entry_t entry;
    char err[80];

    if (menu == NULL ||
        menu->browser_active == 0U ||
        (menu->browser_target != CONFIG_BROWSER_TARGET_PROFILE_IMAGE &&
         menu->browser_target != CONFIG_BROWSER_TARGET_PRINTOUT) ||
        config_menu_browser_get_entry(menu, menu->browser_selected, &entry) != FR_OK ||
        entry.type != CONFIG_BROWSER_ENTRY_FILE) {
        config_menu_browser_preview_clear();
        return;
    }

    if (g_browser_preview_cache.loaded != 0U &&
        strcmp(g_browser_preview_cache.path, entry.path) == 0) {
        return;
    }

    config_menu_browser_preview_clear();
    g_browser_preview_cache.loaded = 1U;
    config_menu_copy_text(g_browser_preview_cache.path,
                          sizeof(g_browser_preview_cache.path),
                          entry.path);
    err[0] = '\0';
    if (profile_manager_load_thumb_bgra32(entry.path,
                                          &g_browser_preview_cache.pixels,
                                          &g_browser_preview_cache.w,
                                          &g_browser_preview_cache.h,
                                          err,
                                          sizeof(err)) == 0) {
        g_browser_preview_cache.valid = 1U;
    }
}

static void config_menu_browser_close(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }

    config_menu_text_reader_close();
    menu->browser_active = 0U;
    menu->browser_target = CONFIG_BROWSER_TARGET_NONE;
    config_menu_browser_preview_clear();
}

static uint16_t config_menu_browser_visible_rows(const config_menu_t *menu)
{
    cmui_rect_t body;
    int rows;

    (void)menu;
    if (FB16_WIDTH < 1680 || FB16_HEIGHT < 1000) {
        const uint32_t capacity = cmui_compact_row_capacity();

        /* The title, directory and item count occupy three compact rows. */
        return (capacity > 3U) ? (uint16_t)(capacity - 3U) : 1U;
    }

    cmui_screen_rects(NULL, &body, NULL);
    {
        const int row_y = body.y - 4 + CONFIG_BROWSER_HEADER_H;
        const int list_bottom = CMUI_SCREEN_H - CMUI_MARGIN_Y - CMUI_FOOTER_H -
                                6 - CONFIG_BROWSER_BOTTOM_PAD;

        rows = (list_bottom - row_y + CMUI_ROW_GAP) /
               (CMUI_ROW_H + CMUI_ROW_GAP);
    }
    return (rows > 0) ? (uint16_t)rows : 1U;
}

static uint16_t config_menu_browser_first_row(const config_menu_t *menu)
{
    uint16_t top;
    uint16_t selected;
    uint16_t visible_rows;
    uint16_t max_top;

    if (menu == NULL || menu->browser_count == 0U) {
        return 0U;
    }
    visible_rows = config_menu_browser_visible_rows(menu);
    max_top = (menu->browser_count > visible_rows) ?
        (uint16_t)(menu->browser_count - visible_rows) : 0U;
    selected = (menu->browser_selected < menu->browser_count) ?
        menu->browser_selected : (uint16_t)(menu->browser_count - 1U);
    top = menu->browser_top;
    if (selected < top) {
        top = selected;
    } else if (selected >= (uint16_t)(top + visible_rows)) {
        top = (uint16_t)(selected - visible_rows + 1U);
    }
    /* Backfill the last page, including after a larger viewport is applied. */
    return (top < max_top) ? top : max_top;
}

static void config_menu_browser_keep_selection_visible(config_menu_t *menu)
{
    menu->browser_top = config_menu_browser_first_row(menu);
}

static void config_menu_browser_select_first_image(config_menu_t *menu)
{
    if (menu == NULL ||
        config_menu_browser_is_disk_target(menu->browser_target) == 0U) {
        return;
    }
    for (uint16_t index = 0U; index < menu->browser_count; ++index) {
        const config_browser_entry_t *entry = &g_browser_entries[index];

        if (entry->type == CONFIG_BROWSER_ENTRY_FILE &&
            config_menu_browser_entry_is_disabled(menu, entry) == 0U) {
            menu->browser_selected = index;
            config_menu_browser_keep_selection_visible(menu);
            return;
        }
    }
}

static void config_menu_browser_set_dir(config_menu_t *menu, const char *dir)
{
    if (menu == NULL) {
        return;
    }
    if (menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT &&
        !config_menu_printout_path(dir, 0U)) return;
    config_menu_text_reader_close();
    config_menu_copy_text(menu->browser_dir, sizeof(menu->browser_dir),
                          (dir != NULL && dir[0] != '\0') ? dir : "0:/");
    config_menu_browser_remember_dir(menu);
    menu->browser_selected = 0U;
    menu->browser_top = 0U;
    if (config_menu_browser_refresh(menu) != FR_OK) {
        menu->browser_count = 0U;
    } else {
        config_menu_browser_select_first_image(menu);
    }
    config_menu_browser_preview_prepare(menu);
}

/* First-time default directory for a feature (used when nothing has been
 * remembered yet, or the remembered directory is unreachable). */
static void config_menu_browser_default_dir(const config_menu_t *menu,
                                            uint8_t target,
                                            char *dst, size_t dst_len)
{
    if (config_menu_browser_is_bezel_target(target) != 0U &&
        menu->bezel_path[0] != '\0') {
        config_menu_parent_path(menu->bezel_path, dst, dst_len);
    } else if (target == CONFIG_BROWSER_TARGET_VIDEO_ROM) {
        if (menu->video_rom_path[0] != '\0') {
            config_menu_parent_path(menu->video_rom_path, dst, dst_len);
        } else if (config_menu_dir_accessible("0:/ROMs") != 0U) {
            config_menu_copy_text(dst, dst_len, "0:/ROMs");
        } else {
            config_menu_copy_text(dst, dst_len, "0:/");
        }
    } else if (target == CONFIG_BROWSER_TARGET_PRINTOUT) {
        config_menu_copy_text(dst, dst_len, PRINTER_SERVICE_DIR);
    } else {
        config_menu_copy_text(dst, dst_len, "0:/");
    }
}

static void config_menu_open_browser(config_menu_t *menu, uint8_t target)
{
    FRESULT fr;
    uint8_t cat;

    if (menu == NULL) {
        return;
    }

    config_menu_text_reader_close();
    config_menu_browser_preview_clear();
    menu->browser_active = 1U;
    menu->browser_target = target;
    menu->browser_selected = 0U;
    menu->browser_top = 0U;
    cat = config_menu_browser_category(target);

    /* Reopen where this feature was last used, if that directory is still
     * reachable; otherwise fall back to the feature default, then to the
     * card root (an unreachable remembered path reverts to top level). */
    if ((target != CONFIG_BROWSER_TARGET_PRINTOUT ||
         config_menu_printout_path(menu->browser_last_dir[cat], 0U)) &&
        config_menu_dir_accessible(menu->browser_last_dir[cat]) != 0U) {
        config_menu_copy_text(menu->browser_dir, sizeof(menu->browser_dir),
                              menu->browser_last_dir[cat]);
    } else {
        config_menu_browser_default_dir(menu, target,
                                        menu->browser_dir,
                                        sizeof(menu->browser_dir));
        if (config_menu_dir_accessible(menu->browser_dir) == 0U) {
            if (target == CONFIG_BROWSER_TARGET_PRINTOUT) {
                config_menu_browser_close(menu);
                config_menu_set_status(menu, 1U, "PRINTOUT DIRECTORY NOT AVAILABLE");
                return;
            }
            config_menu_copy_text(menu->browser_dir,
                                  sizeof(menu->browser_dir), "0:/");
        }
    }

    fr = config_menu_browser_refresh(menu);
    if (fr != FR_OK) {
        config_menu_browser_close(menu);
        config_menu_set_sd_error(menu, "FILE BROWSER OPEN FAILED", fr);
    } else {
        config_menu_browser_select_first_image(menu);
        config_menu_browser_preview_prepare(menu);
    }
}

static uint8_t config_menu_browser_target_drive(uint8_t target)
{
    return (target == CONFIG_BROWSER_TARGET_DISK2_D2) ? 1U : 0U;
}

static uint8_t config_menu_browser_apply_file(config_menu_t *menu, const char *path)
{
    uint8_t drive;
    uint8_t device;

    if (menu == NULL || path == NULL) {
        return 0U;
    }

    /* The chosen file lives in the current browse dir: remember it so the
     * next open of this feature returns here (persisted by the save below). */
    config_menu_browser_remember_dir(menu);

    if (config_menu_browser_is_smartport_target(menu->browser_target) != 0U) {
        char old_path[CONFIG_MENU_PATH_LEN];
        uint8_t old_enabled;
        char text[CONFIG_MENU_STATUS_LEN];
        int rc;

        device = config_menu_browser_target_smartport_device(menu->browser_target);
        if (!config_menu_check_images(menu, menu, SD_SP_FIRST + device - 1U, path)) return 0U;
        if (config_menu_smartport_path_in_use(menu, device, path) != 0U) {
            (void)snprintf(text,
                           sizeof(text),
                           "SMARTPORT SP%u DUPLICATE IMAGE",
                           (unsigned)device);
            config_menu_set_status(menu, 1U, text);
            return 0U;
        }
        old_enabled = menu->smartport_slots[device - 1U];
        config_menu_copy_text(old_path,
                              sizeof(old_path),
                              menu->smartport_disk_paths[device - 1U]);
        config_menu_copy_text(menu->smartport_disk_paths[device - 1U],
                              sizeof(menu->smartport_disk_paths[device - 1U]),
                              path);
        menu->smartport_slots[device - 1U] = 1U;
        rc = config_menu_reload_smartport_device(menu, device);
        if (rc != 0) {
            /* Keep both the saved model and the live backend on the old
             * selection when the candidate cannot be opened. */
            config_menu_copy_text(menu->smartport_disk_paths[device - 1U],
                                  sizeof(menu->smartport_disk_paths[device - 1U]),
                                  old_path);
            menu->smartport_slots[device - 1U] = old_enabled;
            if (menu->platform.set_smartport_image_path != NULL) {
                const char *restore_path = (old_enabled != 0U) ? old_path : "";
                int restore_rc = menu->platform.set_smartport_image_path(
                    menu->platform.ctx, device, restore_path);
                if (restore_rc == 0 &&
                    menu->platform.reset_smartport_media != NULL) {
                    (void)menu->platform.reset_smartport_media(menu->platform.ctx,
                                                               device);
                }
            }
            return 0U;
        }
        config_menu_save_settings(menu);
        return 1U;
    } else if (config_menu_browser_is_disk2_target(menu->browser_target) != 0U) {
        char text[CONFIG_MENU_STATUS_LEN];

        drive = config_menu_browser_target_drive(menu->browser_target);
        if (!config_menu_check_images(menu, menu, drive, path)) return 0U;
        if (config_menu_disk2_path_in_use(menu, drive, path) != 0U) {
            (void)snprintf(text,
                           sizeof(text),
                           "DISK II D%u DUPLICATE IMAGE",
                           (unsigned)drive + 1U);
            config_menu_set_status(menu, 1U, text);
            return 0U;
        }
        if (!config_menu_load_disk2_drive(menu, drive, path)) return 0U;
        config_menu_copy_text(menu->disk2_disk_paths[drive],
                              sizeof(menu->disk2_disk_paths[drive]),
                              path);
        menu->disk2_slots[drive][0] = 1U;
        config_menu_save_settings(menu);
    } else if (config_menu_browser_is_bezel_target(menu->browser_target) != 0U) {
        config_menu_copy_text(menu->bezel_path,
                              sizeof(menu->bezel_path),
                              path);
        config_menu_save_settings(menu);
        config_menu_apply_bezel(menu);
        config_menu_save_active_profile_if_selected(menu, 1U);
    } else if (menu->browser_target == CONFIG_BROWSER_TARGET_VIDEO_ROM) {
        config_menu_copy_text(menu->video_rom_path,
                              sizeof(menu->video_rom_path),
                              path);
        config_menu_save_settings(menu);
        config_menu_apply_video_rom(menu);
    } else if (menu->browser_target == CONFIG_BROWSER_TARGET_PROFILE_IMAGE) {
        config_menu_profiles_set_image_from_png(menu, path);
    } else if (menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT) {
        /* Selecting a printout opens its Rename/Delete action panel. */
        config_menu_printing_start_actions(menu,
                                           config_menu_basename(path),
                                           path);
        return 0U;
    }
    return 1U;
}

static void config_menu_browser_apply_empty(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }

    if (config_menu_browser_is_smartport_target(menu->browser_target) != 0U) {
        config_menu_clear_smartport_device(
            menu,
            config_menu_browser_target_smartport_device(menu->browser_target));
    } else if (config_menu_browser_is_disk2_target(menu->browser_target) != 0U) {
        config_menu_clear_disk2_drive(menu,
                                      config_menu_browser_target_drive(menu->browser_target));
    } else if (config_menu_browser_is_bezel_target(menu->browser_target) != 0U) {
        menu->bezel_path[0] = '\0';
        config_menu_save_settings(menu);
        config_menu_apply_bezel(menu);
        config_menu_save_active_profile_if_selected(menu, 1U);
    } else if (menu->browser_target == CONFIG_BROWSER_TARGET_VIDEO_ROM) {
        menu->video_rom_path[0] = '\0';
        config_menu_save_settings(menu);
        config_menu_apply_video_rom(menu);   /* -> baked Enhanced US */
    } else if (menu->browser_target == CONFIG_BROWSER_TARGET_PROFILE_IMAGE) {
        config_menu_set_status(menu, 0U, "PROFILE IMAGE CANCELLED");
    }
}

static void config_menu_browser_select(config_menu_t *menu)
{
    config_browser_entry_t entry;
    FRESULT fr;

    if (menu == NULL || menu->browser_active == 0U) {
        return;
    }

    fr = config_menu_browser_get_entry(menu, menu->browser_selected, &entry);
    if (fr != FR_OK) {
        config_menu_set_sd_error(menu, "FILE BROWSER READ FAILED", fr);
        return;
    }
    if (config_menu_browser_entry_is_disabled(menu, &entry) != 0U) {
        return;
    }

    if (entry.type == CONFIG_BROWSER_ENTRY_CLOSE) {
        config_menu_browser_close(menu);
    } else if (entry.type == CONFIG_BROWSER_ENTRY_EMPTY) {
        config_menu_browser_apply_empty(menu);
        config_menu_browser_close(menu);
    } else if (entry.type == CONFIG_BROWSER_ENTRY_PARENT ||
               entry.type == CONFIG_BROWSER_ENTRY_DIR) {
        config_menu_browser_set_dir(menu, entry.path);
    } else if (entry.type == CONFIG_BROWSER_ENTRY_TEXT) {
        config_menu_text_reader_open(menu, entry.name, entry.path);
    } else if (entry.type == CONFIG_BROWSER_ENTRY_FILE) {
        if (config_menu_browser_apply_file(menu, entry.path) != 0U) {
            config_menu_browser_close(menu);
        }
    }
}

static void config_menu_browser_parent(config_menu_t *menu)
{
    char parent[CONFIG_MENU_PATH_LEN];

    if (menu == NULL || menu->browser_active == 0U) {
        return;
    }
    /* The printout browser never leaves its directory tree. */
    if (menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT &&
        config_menu_path_ieq(menu->browser_dir, PRINTER_SERVICE_DIR) != 0U) {
        return;
    }
    config_menu_parent_path(menu->browser_dir, parent, sizeof(parent));
    config_menu_browser_set_dir(menu, parent);
}

static void config_menu_browser_move(config_menu_t *menu, int8_t delta)
{
    if (menu == NULL || menu->browser_active == 0U) {
        return;
    }
    if (menu->browser_count == 0U) {
        return;
    }

    for (uint16_t checked = 0U; checked < menu->browser_count; ++checked) {
        if (delta < 0) {
            menu->browser_selected = (menu->browser_selected == 0U) ?
                (uint16_t)(menu->browser_count - 1U) :
                (uint16_t)(menu->browser_selected - 1U);
        } else {
            menu->browser_selected = (uint16_t)((menu->browser_selected + 1U) %
                                                menu->browser_count);
        }
        if (config_menu_browser_entry_is_disabled(
                menu, &g_browser_entries[menu->browser_selected]) == 0U) {
            break;
        }
    }

    config_menu_browser_keep_selection_visible(menu);
    config_menu_browser_preview_prepare(menu);
}

static void config_menu_activate_item(config_menu_t *menu)
{
    uint32_t slot;

    if (menu == NULL) {
        return;
    }

    switch (menu->tab) {
    case CONFIG_TAB_BOOT_SETTINGS:
        if (menu->item_focus == 0U) {
            menu->boot_timeout_mode = (uint8_t)((menu->boot_timeout_mode + 1U) % CONFIG_BOOT_TIMEOUT_COUNT);
        } else if (menu->item_focus == 1U) {
            menu->boot_device = (uint8_t)((menu->boot_device + 1U) % CONFIG_BOOT_DEVICE_COUNT);
        } else if (menu->item_focus == CONFIG_MENU_BOOT_ONEE_ITEM) {
            config_menu_toggle_onee_mode(menu);
            break;
        } else if (menu->item_focus == CONFIG_MENU_BOOT_RESET_COMPUTER_ITEM ||
                   menu->item_focus == CONFIG_MENU_BOOT_REBOOT_COMPUTER_ITEM) {
            menu->computer_confirm = menu->item_focus == CONFIG_MENU_BOOT_RESET_COMPUTER_ITEM ?
                CONFIG_COMPUTER_RESET : CONFIG_COMPUTER_REBOOT;
            menu->computer_accept = 0U;
            if (menu->computer_confirm == CONFIG_COMPUTER_REBOOT &&
                menu->onee_mode_state != CONFIG_MENU_ONEE_MODE_RUNNING &&
                boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS)
                config_menu_set_status(menu, 1U,
                    "PRESS RIGHT, HOLD OPEN APPLE ON THE IIGS AND PRESS RETURN. UNSAVED WORK MAY BE LOST");
            else
                config_menu_set_status(menu, 1U, "UNSAVED WORK MAY BE LOST. RIGHT THEN RETURN TO CONFIRM");
            break;
        } else if (menu->item_focus == CONFIG_MENU_BOOT_GOLDEN_UPDATER_ITEM) {
            config_menu_reboot_golden_updater(menu);
            break;
        } else if (menu->item_focus == CONFIG_MENU_BOOT_STARTUP_FIRMWARE_ITEM) {
            config_menu_cycle_startup_firmware(menu);
            break;
        } else if (menu->item_focus == CONFIG_MENU_BOOT_SWITCH_FIRMWARE_ITEM) {
            config_menu_switch_firmware(menu);
            break;
        } else if (menu->item_focus == CONFIG_MENU_BOOT_USB_BIND_RESET_ITEM) {
            if (config_menu_onee_fixed_bindings_active(menu) != 0U) {
                config_menu_toggle_onee_video_standard(menu);
                break;
            }
            if (menu->usb_bindings_editable == 0U) {
                config_menu_set_status(menu, 1U, "USB BINDINGS EDITABLE AT BOOT");
                break;
            }
            config_menu_usb_bindings_set_defaults(menu);
            if (config_menu_save_settings(menu) != CONFIG_SAVED) break;
            config_menu_set_status(menu, 0U, "USB MENU BINDINGS RESET");
            break;
        } else if (menu->item_focus >= CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM &&
                   menu->item_focus < CONFIG_MENU_BOOT_ITEM_COUNT) {
            const uint32_t action =
                config_menu_boot_usb_binding_action_for_item(menu->item_focus);
            char text[CONFIG_MENU_STATUS_LEN];

            if (menu->usb_bindings_editable == 0U) {
                config_menu_set_status(menu, 1U, "USB BINDINGS EDITABLE AT BOOT");
                break;
            }
            if (action >= CONFIG_MENU_USB_BIND_ACTION_COUNT) {
                break;
            }
            menu->usb_binding_capture = (uint8_t)action;
            (void)snprintf(text,
                           sizeof(text),
                           "PRESS USB INPUT FOR %s",
                           config_menu_usb_binding_action_text(menu, action));
            config_menu_set_status(menu, 0U, text);
            break;
        }
        config_menu_apply_boot_runtime(menu);
        config_menu_save_settings(menu);
        break;

    case CONFIG_TAB_PROFILES:
        if (menu->item_focus == 0U) {
            config_menu_profiles_open_carousel(menu);
        } else if (menu->item_focus == 1U) {
            config_menu_profiles_save_to_profile(menu);
        } else if (menu->item_focus == 2U) {
            config_menu_profiles_save_as(menu);
        } else if (menu->item_focus == 3U) {
            config_menu_profiles_rename(menu);
        } else if (menu->profile_source_dir[0] == '\0') {
            config_menu_set_status(menu, 1U, "SELECT A PROFILE FIRST");
        } else {
            config_menu_open_browser(menu, CONFIG_BROWSER_TARGET_PROFILE_IMAGE);
        }
        break;

    case CONFIG_TAB_VIDEO:
        if (config_menu_border_fills_background(menu) &&
            menu->item_focus >= CONFIG_VIDEO_ITEM_SHOW_BEZEL &&
            menu->item_focus <= CONFIG_VIDEO_ITEM_DEBUG) {
            break;
        }
        if (menu->item_focus == CONFIG_VIDEO_ITEM_ROM) {
            /* Video ROM override: open the file picker (defaults to /ROMs). */
            config_menu_open_browser(menu, CONFIG_BROWSER_TARGET_VIDEO_ROM);
            break;
        }
        if (menu->item_focus == CONFIG_VIDEO_ITEM_BEZEL) {
            config_menu_open_browser(menu, CONFIG_BROWSER_TARGET_BEZEL);
            break;
        }
        if (menu->item_focus == CONFIG_VIDEO_ITEM_RESOLUTION) {
            config_menu_cycle_output_mode(menu, 1);
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_SIZE_MULTIPLIER) {
            config_menu_cycle_size_multiplier(menu, 1);
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_OUTPUT) {
            menu->video_output_mono = menu->video_output_mono ? 0U : 1U;
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_VARIANT) {
            if (menu->video_output_mono != 0U) {
                menu->video_mono_color =
                    config_menu_next_mono_color(menu->video_mono_color, 1);
            } else {
                menu->video_color_mode =
                    config_menu_next_color_mode(menu, menu->video_color_mode, 1);
            }
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_VIDEO7) {
            menu->video7_auto_mono_enabled =
                (menu->video7_auto_mono_enabled != 0U) ? 0U : 1U;
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_COL140M) {
            menu->dhgr_col140m_enabled =
                (menu->dhgr_col140m_enabled != 0U) ? 0U : 1U;
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_SCANLINES) {
            menu->scanlines_mode =
                (uint8_t)((menu->scanlines_mode + 1U) % APPLETINI_SCANLINES_COUNT);
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_PIXEL_MASK) {
            config_menu_cycle_video_pixel_mask(menu, 1);
        } else if (menu->item_focus >= CONFIG_VIDEO_ITEM_BRIGHTNESS &&
                   menu->item_focus <= CONFIG_VIDEO_ITEM_GAMMA) {
            config_menu_adjust_tone(menu, 0);
            if (menu->platform.set_video_tone)
                menu->platform.set_video_tone(menu->platform.ctx, menu->video_tone);
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_GHOSTING) {
            menu->video_ghosting_strength =
                (uint8_t)((menu->video_ghosting_strength + 1U) %
                          (APPLETINI_VIDEO_GHOSTING_MAX + 1U));
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_BLUR) {
            menu->video_blur_strength =
                (uint8_t)((menu->video_blur_strength + 1U) %
                          (APPLETINI_VIDEO_BLUR_MAX + 1U));
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_GLOW) {
            if (config_menu_glow_locked(menu)) break;
            menu->video_glow_strength =
                (uint8_t)((menu->video_glow_strength + 1U) %
                          (APPLETINI_VIDEO_GLOW_MAX + 1U));
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_DOT_BLEED) {
            if (menu->video_output_mono == 0U) break;
            menu->video_dot_bleed =
                (uint8_t)((menu->video_dot_bleed + 1U) %
                          (APPLETINI_VIDEO_DOT_BLEED_MAX + 1U));
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_BADGE) {
            menu->format_badge_enabled =
                (menu->format_badge_enabled != 0u) ? 0u : 1u;
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_BORDER) {
            menu->border_enabled = (menu->border_enabled != 0u) ? 0u : 1u;
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_BORDER_COLOR) {
            menu->border_color = (uint8_t)((menu->border_color + 1u) & 0x0Fu);
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_BORDER_FLOOD) {
            menu->border_flood = (menu->border_flood != 0u) ? 0u : 1u;
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_SHOW_BEZEL) {
            menu->show_bezel = (menu->show_bezel != 0U) ? 0U : 1U;
            config_menu_apply_video_item(menu);
            config_menu_save_settings(menu);
            config_menu_save_active_profile_if_selected(menu, 0U);
            break;
        } else if (menu->item_focus == CONFIG_VIDEO_ITEM_DEBUG) {
            menu->show_debugging = (menu->show_debugging != 0U) ? 0U : 1U;
        }
        config_menu_apply_video_item(menu);
        config_menu_save_settings(menu);
        break;

    case CONFIG_TAB_SMARTPORT:
        if (menu->item_focus == 0U) {
            if (menu->supersprite_enabled != 0U) {
                config_menu_set_status(menu, 1U, "SUPERSPRITE DISABLES SMARTPORT");
                break;
            }
            menu->disk2_activity_visible =
                (menu->disk2_activity_visible != 0U) ? 0U : 1U;
            config_menu_save_settings(menu);
            break;
        }
        if (menu->item_focus == SMARTPORT_DEVICE_COUNT + 2U) {
            menu->supersprite_enabled = menu->supersprite_enabled ? 0U : 1U;
            if (menu->platform.set_supersprite_enabled != NULL) {
                menu->platform.set_supersprite_enabled(menu->platform.ctx,
                                                       menu->supersprite_enabled);
            }
            if (config_menu_save_settings(menu) != CONFIG_SAVED) break;
            config_menu_set_status(menu, menu->supersprite_enabled,
                                   menu->supersprite_enabled ?
                                       "SUPERSPRITE ON - SMARTPORT DISABLED" :
                                       "SUPERSPRITE OFF - SMARTPORT RESTORED");
            break;
        }
        if (menu->supersprite_enabled != 0U) {
            config_menu_set_status(menu, 1U, "SUPERSPRITE DISABLES SMARTPORT");
            break;
        }
        if (menu->item_focus == SMARTPORT_DEVICE_COUNT + 1U) {
            menu->sp_ramdisk_enabled =
                menu->sp_ramdisk_enabled ? 0U : 1U;
            config_menu_set_status(menu, 0U, menu->sp_ramdisk_enabled
                ? "RAM32 32MB RAM DISK ON (VOLATILE)"
                : "RAM DISK OFF - CONTENTS KEPT UNTIL REBOOT");
            config_menu_save_settings(menu);
            break;
        }
        slot = menu->item_focus - 1U;
        if (slot < SMARTPORT_DEVICE_COUNT) {
            config_menu_open_browser(menu,
                                     (uint8_t)(CONFIG_BROWSER_TARGET_SMARTPORT_1 + slot));
        }
        break;

    case CONFIG_TAB_DISK2:
        if (menu->item_focus == 0U) {
            menu->disk2_slot6_enabled = menu->disk2_slot6_enabled ? 0U : 1U;
            config_menu_coerce_boot_device(menu);
            config_menu_apply_boot_runtime(menu);
            config_menu_save_settings(menu);
        } else if (menu->item_focus == 1U) {
            menu->disk2_activity_visible =
                (menu->disk2_activity_visible != 0U) ? 0U : 1U;
            config_menu_save_settings(menu);
        } else if (menu->item_focus == 2U || menu->item_focus == 3U) {
            uint8_t drive = menu->item_focus - 2U;
            if (menu->platform.disk2_fault && menu->platform.disk2_recover) {
                menu->disk_fault = menu->platform.disk2_fault(drive);
                if (menu->disk_fault) {
                    menu->fault_drive = drive;
                    menu->discard_selected = menu->discard_confirm = 0;
                    break;
                }
            }
            if (drive == 0U) config_menu_open_browser(menu, CONFIG_BROWSER_TARGET_DISK2_D1);
            else config_menu_open_browser(menu, CONFIG_BROWSER_TARGET_DISK2_D2);
        } else {
            menu->disk2_sound_volume = CONFIG_DEFAULT_DISK2_SOUND_VOLUME;
            config_menu_apply_disk2_sound(menu);
            config_menu_save_settings(menu);
        }
        break;

    case CONFIG_TAB_MOUSE:
        if (menu->slot2_card == SLOT2_CARD_PHASOR && menu->item_focus == 1U) {
            menu->tab = CONFIG_TAB_MOCKINGBOARD;
            menu->item_focus = 0U;
            break;
        }
        if (config_menu_slot2_adjust(menu, 1) != 0U) {
            break;
        }
        if (menu->slot2_card == SLOT2_CARD_MOUSE && menu->item_focus == 2U) {
            menu->mouse_sensitivity = CONFIG_DEFAULT_MOUSE_SENSITIVITY;
            if (menu->platform.set_mouse_sensitivity != NULL) {
                menu->platform.set_mouse_sensitivity(menu->platform.ctx,
                                                     menu->mouse_sensitivity);
            }
        }
        config_menu_save_settings(menu);
        break;

    case CONFIG_TAB_MOCKINGBOARD:
        config_menu_phasor_activate(menu);
        break;

    case CONFIG_TAB_ETHERNET:
        if (menu->ethernet_slot1_enabled == 0U &&
            menu->item_focus != CONFIG_ETHERNET_ITEM_SLOT) {
            menu->item_focus = CONFIG_ETHERNET_ITEM_SLOT;
            break;
        }
        switch (menu->item_focus) {
        case CONFIG_ETHERNET_ITEM_SLOT:
            config_menu_ethernet_toggle_slot(menu);
            break;
        case CONFIG_ETHERNET_ITEM_CONFIG_ENABLED:
            config_menu_ethernet_toggle_saved_config(menu);
            break;
        case CONFIG_ETHERNET_ITEM_MODE:
            config_menu_ethernet_toggle_mode(menu);
            break;
        case CONFIG_ETHERNET_ITEM_MAC:
        case CONFIG_ETHERNET_ITEM_IP:
        case CONFIG_ETHERNET_ITEM_SUBNET:
        case CONFIG_ETHERNET_ITEM_GATEWAY:
        case CONFIG_ETHERNET_ITEM_DNS:
            config_menu_ethernet_cycle_edit_index(menu);
            break;
#ifdef APPLETINI_HTTP_SERVICE
        case CONFIG_ETHERNET_ITEM_COGS:
            config_menu_open_cogs(menu);
            break;
#endif
        case CONFIG_ETHERNET_ITEM_READ:
        case CONFIG_ETHERNET_ITEM_WRITE:
        case CONFIG_ETHERNET_ITEM_DHCP:
        case CONFIG_ETHERNET_ITEM_TEST:
        case CONFIG_ETHERNET_ITEM_FTP_SD:
            if (menu->item_focus == CONFIG_ETHERNET_ITEM_READ) {
                config_menu_ethernet_read_from_card(menu);
            } else if (menu->item_focus == CONFIG_ETHERNET_ITEM_WRITE) {
                config_menu_ethernet_write_to_card(menu);
            } else if (menu->item_focus == CONFIG_ETHERNET_ITEM_DHCP) {
                config_menu_ethernet_dhcp(menu);
            } else if (menu->item_focus == CONFIG_ETHERNET_ITEM_TEST) {
                config_menu_ethernet_test(menu);
            } else {
                config_menu_start_ethernet_ftp_sd_remote(menu);
            }
            break;
        default:
            break;
        }
        break;

    case CONFIG_TAB_CLOCK:
        config_menu_clock_clamp(menu);
        if (menu->item_focus == 0U) {
            menu->clock_enabled = menu->clock_enabled ? 0U : 1U;
            if (menu->platform.set_clock_enabled != NULL) {
                menu->platform.set_clock_enabled(menu->platform.ctx, menu->clock_enabled);
            }
            config_menu_save_settings(menu);
        } else if (menu->item_focus == 1U) {
            config_menu_try_read_rtc(menu, 1U);
        } else if (menu->item_focus == 2U) {
            (void)config_menu_adjust_clock_field(menu, 1);
        } else if (menu->item_focus == 3U) {
            (void)config_menu_adjust_clock_field(menu, 1);
        } else if (menu->item_focus == 4U) {
            (void)config_menu_adjust_clock_field(menu, 1);
        } else if (menu->item_focus == 5U) {
            (void)config_menu_adjust_clock_field(menu, 1);
        } else if (menu->item_focus == 6U) {
            (void)config_menu_adjust_clock_field(menu, 1);
        } else if (menu->item_focus == 7U) {
            (void)config_menu_adjust_clock_field(menu, 1);
        } else if (menu->platform.write_rtc != NULL &&
                   menu->platform.write_rtc(menu->platform.ctx, &menu->clock_time) == 0) {
            config_menu_set_status(menu, 0U, "WROTE PCF8563 CLOCK");
        } else {
            config_menu_set_status(menu, 1U, "RTC WRITE FAILED");
        }
        config_menu_clock_clamp(menu);
        break;

    case CONFIG_TAB_RAM:
        if (boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS &&
            menu->onee_mode_state != CONFIG_MENU_ONEE_MODE_RUNNING) {
            config_menu_set_status(menu, 1U, "IIgs HOST RAM ACCESS IS OFF");
            break;
        }
        /* ONE//e has no boot menu: its engine is stopped while this menu
         * is open, so the size can change here. A program that already
         * found its memory size keeps that size until the Apple restarts. */
        if (menu->item_focus == 1U &&
            menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING) {
            menu->ramworks_16mb = menu->ramworks_16mb ? 0U : 1U;
            config_menu_set_status(menu, 0U, menu->ramworks_16mb
                ? "RAMWORKS SIZE IS 16MB - RESTART THE APPLE TO USE IT"
                : "RAMWORKS SIZE IS 8MB - RESTART THE APPLE");
            config_menu_save_settings(menu);
            break;
        }
        if (menu->usb_owned != 0U) {
            config_menu_set_status(menu, 1U,
                "RAM CAN ONLY CHANGE FROM BOOT MENU");
            break;
        }
        if (menu->item_focus == 1U) {
            /* The size is safe to change only before software runs: a
             * program may already hold a bank number above 127. */
            menu->ramworks_16mb = menu->ramworks_16mb ? 0U : 1U;
            config_menu_set_status(menu, 0U, menu->ramworks_16mb
                ? "RAMWORKS SIZE IS 16MB (255 BANKS)"
                : "RAMWORKS SIZE IS 8MB (128 BANKS)");
            config_menu_save_settings(menu);
            break;
        }
        if (menu->item_focus == 2U) {
            if (boot_menu_service_machine_mode() != CARD_MACHINE_MODE_IIE ||
                menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING) {
                config_menu_set_status(menu, 1U, "PRIVATE RAM REQUIRES A PHYSICAL //e");
                break;
            }
            menu->vtw_private_ram ^= 1U;
            config_menu_save_settings(menu);
            break;
        }
        if (boot_menu_service_aux_card_present() != 0U) {
            config_menu_set_status(menu, 1U,
                "PHYSICAL AUX CARD DETECTED - APPLETINI RAM STAYS OFF");
            break;
        }
        /* One switch, both features: 64K aux + the 8MB RamWorks
         * expansion move together. */
        menu->ram_enabled = menu->ram_enabled ? 0U : 1U;
        menu->ramworks_enabled = menu->ram_enabled;
        config_menu_set_status(menu, 0U, menu->ram_enabled
            ? "APPLETINI PROVIDES 64K AUX + 8MB RAMWORKS"
            : "APPLETINI RAM OFF");
        config_menu_save_settings(menu);
        break;

    case CONFIG_TAB_TRANSWARP:
        if (menu->item_focus == CONFIG_TRANSWARP_ITEM_ENABLE) {
            /* Session start/stop only from the boot menu: enabling
             * mid-run would reset a machine with software live on it,
             * and disabling releases /DMA under a motherboard CPU that
             * has been asleep since takeover (handback needs the full
             * boot path). Speed stays live-adjustable. ONE//e always
             * enables vTW, so the saved setting must not change. */
            if (menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING) {
                config_menu_set_status(menu, 1U,
                    "ONE//e ALWAYS ENABLES TRANSWARP");
                break;
            }
            if (menu->usb_owned != 0U) {
                config_menu_set_status(menu, 1U,
                    "TURN ACCELERATION ON OR OFF IN THE BOOT MENU");
                break;
            }
            config_menu_set_vtw_enabled(menu,
                menu->vtw_enabled ? 0U : 1U);
        } else if (config_menu_physical_iigs(menu)) {
            config_menu_adjust_gs_options(menu, 1);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_SPEED) {
            config_menu_vtw_cycle_speed(menu, 1);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_CPU) {
            config_menu_vtw_cycle_cpu(menu);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_TURBO) {
            config_menu_vtw_set_turbo_enabled(menu,
                menu->vtw_turbo_enabled ? 0U : 1U);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_IGNORE_C074) {
            menu->vtw_ignore_c074 = menu->vtw_ignore_c074 ? 0U : 1U;
            if (menu->platform.set_vtw_config != NULL) {
                menu->platform.set_vtw_config(menu->platform.ctx,
                                              menu->vtw_enabled,
                                              menu->vtw_ignore_c074,
                                              menu->vtw_disable_disk2_accel);
            }
            config_menu_set_status(menu, menu->vtw_ignore_c074,
                menu->vtw_ignore_c074
                    ? "$C074 SPEED SWITCH IGNORED"
                    : "$C074 SPEED SWITCH HONORED");
            config_menu_save_settings(menu);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_DISABLE_D2) {
            menu->vtw_disable_disk2_accel =
                menu->vtw_disable_disk2_accel ? 0U : 1U;
            if (menu->platform.set_vtw_config != NULL) {
                menu->platform.set_vtw_config(menu->platform.ctx,
                                              menu->vtw_enabled,
                                              menu->vtw_ignore_c074,
                                              menu->vtw_disable_disk2_accel);
            }
            config_menu_set_status(menu, menu->vtw_disable_disk2_accel,
                menu->vtw_disable_disk2_accel
                    ? "DISK II ACCELERATION DISABLED"
                    : "DISK II ACCELERATION ENABLED");
            config_menu_save_settings(menu);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_SLUG) {
            menu->vtw_slug_key_enabled = menu->vtw_slug_key_enabled ? 0U : 1U;
            if (menu->platform.set_vtw_slug_key_enabled != NULL) {
                menu->platform.set_vtw_slug_key_enabled(
                    menu->platform.ctx, menu->vtw_slug_key_enabled);
            }
            config_menu_set_status(menu, 0U, menu->vtw_slug_key_enabled
                ? "SLUG DEBUG KEY ARMED"
                : "SLUG DEBUG KEY DISABLED");
            config_menu_save_settings(menu);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_KEYBOARD) {
            menu->keyboard_page_active = 1U;
            menu->keyboard_focus = 0U;
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_IIPLUS_BUTTONS) {
            /* Only a II/II+ has game-port buttons where the //e has its
             * Apple keys. ONE//e and every other host ignore the setting. */
            if (menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING ||
                boot_menu_service_machine_mode() != CARD_MACHINE_MODE_IIPLUS) {
                config_menu_set_status(menu, 1U,
                    "ONLY A II OR II+ HOST USES THIS SETTING");
                break;
            }
            menu->vtw_iiplus_buttons = menu->vtw_iiplus_buttons ? 0U : 1U;
            if (menu->platform.set_vtw_iiplus_buttons != NULL) {
                menu->platform.set_vtw_iiplus_buttons(
                    menu->platform.ctx, menu->vtw_iiplus_buttons);
            }
            config_menu_set_status(menu, 0U, menu->vtw_iiplus_buttons
                ? "GAME PORT BUTTONS READ FROM THE II+"
                : "GAME PORT BUTTONS READ NOT PRESSED");
            config_menu_save_settings(menu);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_FLOATBUS) {
            config_menu_vtw_toggle_slowdown_region(menu, VTW_SLOW_FLOATBUS_BIT,
                                                   "FLOATING BUS");
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_PADDLE) {
            config_menu_vtw_toggle_slowdown_region(menu, VTW_SLOW_PADDLE_BIT,
                                                   "PADDLE");
        } else if (menu->item_focus >= CONFIG_TRANSWARP_ITEM_SLOT_FIRST &&
                   menu->item_focus <= CONFIG_TRANSWARP_ITEM_SLOT_LAST) {
            (void)config_menu_vtw_toggle_focused_slot(menu);
        } else if (menu->item_focus == CONFIG_TRANSWARP_ITEM_WINDOW) {
            config_menu_vtw_cycle_slowdown_window(menu, 1);
        }
        break;

    case CONFIG_TAB_APPLICARD:
        if (menu->item_focus == 0U) {
            config_menu_set_applicard_enabled(menu,
                menu->applicard_slot5_enabled ? 0U : 1U);
        } else if (menu->item_focus == 1U) {
            config_menu_cycle_slot5_processor(menu, 1);
        } else if (menu->item_focus == 2U) {
            menu->applicard_resource_max =
                menu->applicard_resource_max ? 0U : 1U;
            if (menu->platform.set_applicard_resource_max != NULL) {
                menu->platform.set_applicard_resource_max(
                    menu->platform.ctx, menu->applicard_resource_max);
            }
            if (config_menu_save_settings(menu) != CONFIG_SAVED) break;
            config_menu_set_status(menu, 0U,
                menu->applicard_resource_max != 0U ?
                    "SLOT 5 RESOURCE USAGE: MAXIMUM" :
                    "SLOT 5 RESOURCE USAGE: STANDARD");
        }
        break;

    case CONFIG_TAB_USB:
        if (menu->item_focus == 0U) {
            config_menu_start_usb0_sd_remote(menu);
        } else if (menu->item_focus == 1U) {
            config_menu_set_sdd_stream(menu, menu->sdd_stream_enabled ? 0U : 1U);
        } else if (menu->item_focus == CONFIG_USB_ITEM_JOYSTICK) {
            menu->joystick_page_active = 1U;
            menu->joystick_focus = 0U;
            menu->joystick_paddle = 0U;
        } else if (menu->item_focus == 2U) {
            if (menu->platform.refresh_usb1 != NULL) {
                menu->platform.refresh_usb1(menu->platform.ctx);
                config_menu_set_status(menu, 0U, "USB1 RE-SCAN STARTED");
            }
        }
        break;

    case CONFIG_TAB_PRINTING:
        if (menu->item_focus == CONFIG_PRINTING_ITEM_ENABLE) {
            config_menu_printing_toggle_ssc(menu);
        } else if (menu->item_focus == CONFIG_PRINTING_ITEM_BROWSE) {
            config_menu_open_browser(menu, CONFIG_BROWSER_TARGET_PRINTOUT);
        }
        break;

    case CONFIG_TAB_ABOUT:
        if (menu->item_focus == 0U) {
            config_menu_online_update_check(menu);
        } else if (menu->item_focus <= 3U) {
            config_menu_start_online_update(menu, menu->item_focus == 1U ? ONLINE_UPDATE_FIRMWARE :
                menu->item_focus == 2U ? ONLINE_UPDATE_MULTITINI : ONLINE_UPDATE_BOOT);
        } else if (menu->item_focus == 4U) {
            config_menu_start_golden_boot_update(menu);
        }
        break;

    default:
        break;
    }
}

void config_menu_init(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }

    memset(menu, 0, sizeof(*menu));
    (void)snprintf(menu->golden_boot_version,
                   sizeof(menu->golden_boot_version), "Unknown");
    menu->boot_timeout_mode = CONFIG_DEFAULT_BOOT_TIMEOUT_MODE;
    menu->boot_device = CONFIG_DEFAULT_BOOT_DEVICE;
    menu->onee_mode_state = CONFIG_MENU_ONEE_MODE_OFF;
    menu->onee_mode_status = 0U;
    menu->onee_persisted_enabled = 0U;
    menu->onee_video_50hz = CONFIG_DEFAULT_ONEE_VIDEO_50HZ;
    menu->onee_persist_write_failed = 0U;
    menu->onee_persist_retry_polls = 0U;
    menu->output_mode = DISPLAY_MODE_DEFAULT;
    menu->size_multiplier = 0U;
    menu->scanlines_mode = CONFIG_DEFAULT_SCANLINES_MODE;
    menu->video_output_mono = CONFIG_DEFAULT_VIDEO_OUTPUT_MONO;
    menu->video_mono_color = CONFIG_DEFAULT_VIDEO_MONO_COLOR;
    menu->video_color_mode = CONFIG_DEFAULT_VIDEO_COLOR_MODE;
    menu->video_legacy_crt_blending = 0U;
    menu->video_legacy_crt_explicit = 0U;
    menu->video_blending_vertical_explicit = 0U;
    menu->video_blending_horizontal_explicit = 0U;
    menu->video_pixel_mask = CONFIG_DEFAULT_VIDEO_PIXEL_MASK;
    menu->video_tone = VIDEO_TONE_DEFAULT;
    menu->video7_auto_mono_enabled = CONFIG_DEFAULT_VIDEO7_AUTO_MONO_ENABLED;
    menu->dhgr_col140m_enabled = CONFIG_DEFAULT_DHGR_COL140M_ENABLED;
    menu->video_ghosting_strength = CONFIG_DEFAULT_VIDEO_GHOSTING_STRENGTH;
    menu->video_blur_strength = CONFIG_DEFAULT_VIDEO_BLUR_STRENGTH;
    menu->video_glow_strength = CONFIG_DEFAULT_VIDEO_GLOW_STRENGTH;
    menu->video_dot_bleed = CONFIG_DEFAULT_VIDEO_DOT_BLEED;
    menu->format_badge_enabled = CONFIG_DEFAULT_FORMAT_BADGE_ENABLED;
    menu->border_enabled = CONFIG_DEFAULT_BORDER_ENABLED;
    menu->border_color = CONFIG_DEFAULT_BORDER_COLOR;
    menu->border_flood = CONFIG_DEFAULT_BORDER_FLOOD;
    menu->clean_video_phase_cycles = CONFIG_DEFAULT_CLEAN_VIDEO_PHASE_CYCLES;
    menu->pal_video_phase_cycles = CONFIG_DEFAULT_PAL_VIDEO_PHASE_CYCLES;
    menu->show_debugging = CONFIG_DEFAULT_SHOW_DEBUGGING;
    menu->show_bezel = CONFIG_DEFAULT_SHOW_BEZEL;
    menu->bezel_path[0] = '\0';
    for (uint8_t device = 1U; device <= SMARTPORT_DEVICE_COUNT; ++device) {
        config_menu_default_smartport_path(device,
                                           menu->smartport_disk_paths[device - 1U],
                                           sizeof(menu->smartport_disk_paths[device - 1U]));
    }
    menu->smartport_slots[0] = CONFIG_DEFAULT_SMARTPORT_DISK1_ENABLED;
    menu->disk2_slot6_enabled = CONFIG_DEFAULT_DISK2_SLOT6_ENABLED;
    menu->applicard_slot5_enabled = CONFIG_DEFAULT_APPLICARD_SLOT5_ENABLED;
    menu->slot5_processor = CONFIG_DEFAULT_SLOT5_PROCESSOR;
    menu->applicard_resource_max = 0U;
    menu->vtw_enabled = CONFIG_DEFAULT_VTW_ENABLED;
    menu->vtw_iigs_speed = VTW_GS_DEFAULT_INDEX;
    menu->vtw_iigs_ram = GS_RAM_8MB;
    menu->vtw_iigs_video_mirror = 1U;
    menu->vtw_cpu = VTW_CPU_DEFAULT;
    menu->vtw_65816_speed = (vtw_speed_t)VTW_65816_DEFAULT_SPEED;
    menu->vtw_65c02_speed.mode = CONFIG_DEFAULT_VTW_SPEED_MODE;
    menu->vtw_turbo_enabled = CONFIG_DEFAULT_VTW_TURBO_ENABLED;
    menu->vtw_65c02_speed.divider = CONFIG_DEFAULT_VTW_PACE_DIVIDER;
    menu->vtw_ignore_c074 = CONFIG_DEFAULT_VTW_IGNORE_C074;
    menu->vtw_disable_disk2_accel = CONFIG_DEFAULT_VTW_DISABLE_D2_ACCEL;
    menu->vtw_slug_key_enabled = CONFIG_DEFAULT_VTW_SLUG_KEY;
    menu->vtw_iiplus_buttons = CONFIG_DEFAULT_VTW_IIPLUS_BUTTONS;
    memcpy(menu->vtw_keys, k_vtw_key_defaults, sizeof(menu->vtw_keys));
    menu->vtw_slowdown_mask = CONFIG_DEFAULT_VTW_SLOWDOWN_MASK;
    menu->vtw_slowdown_cycles = CONFIG_DEFAULT_VTW_SLOWDOWN_CYCLES;
    menu->disk2_activity_visible = CONFIG_DEFAULT_DISK2_ACTIVITY_VISIBLE;
    menu->disk2_sound_volume = CONFIG_DEFAULT_DISK2_SOUND_VOLUME;
    config_menu_slot2_reset(menu);
    menu->mouse_sensitivity = CONFIG_DEFAULT_MOUSE_SENSITIVITY;
    menu->supersprite_enabled = 0U;
    menu->sdd_stream_enabled = 0U;
    menu->usb0_sd_remote_active = 0U;
    config_menu_usb_bindings_set_defaults(menu);
    onee_input_service_default_joystick_config(&menu->joystick_config);
    menu->usb_bindings_editable = 1U;
    menu->usb_owned = 0U;
    menu->mockingboard_slot4_enabled = CONFIG_DEFAULT_MOCKINGBOARD_SLOT4_ENABLED;
    config_menu_phasor_set_defaults(menu);
    menu->ethernet_slot1_enabled = CONFIG_DEFAULT_ETHERNET_SLOT1_ENABLED;
    menu->ssc_slot1_enabled = CONFIG_DEFAULT_SSC_SLOT1_ENABLED;
    menu->ethernet_config_enabled = CONFIG_DEFAULT_ETHERNET_CONFIG_ENABLED;
    menu->ethernet_address_mode = CONFIG_DEFAULT_ETHERNET_ADDRESS_MODE;
    menu->ethernet_edit_index = 0U;
    menu->ethernet_dhcp_pending = 0U;
    menu->ethernet_dhcp_acquired = 0U;
    menu->ethernet_dhcp_report = 0U;
    uthernet2_default_config(&menu->ethernet_config);
    menu->clock_enabled = CONFIG_DEFAULT_CLOCK_ENABLED;
    menu->ram_enabled = CONFIG_DEFAULT_RAM_ENABLED;
    menu->ramworks_enabled = menu->ram_enabled;
    menu->ramworks_16mb = 0U;
    menu->vtw_private_ram = 0U;
    menu->sp_ramdisk_enabled = CONFIG_DEFAULT_SP_RAMDISK_ENABLED;
    config_menu_clock_default(menu);
    config_menu_profiles_init(menu);
    config_menu_set_status(menu, 0U, "SESSION DEFAULTS");
}

void config_menu_bind_platform(config_menu_t *menu, const config_menu_platform_t *platform)
{
    if (menu == NULL) {
        return;
    }

    if (platform != NULL) {
        menu->platform = *platform;
    } else {
        memset(&menu->platform, 0, sizeof(menu->platform));
    }

    config_menu_load_platform_defaults(menu);
    config_menu_load_settings(menu);
    config_menu_restore_onee_intent(menu);
    config_menu_apply_boot_runtime_internal(menu, 1U);
    if (menu->ethernet_address_mode == CONFIG_MENU_ETHERNET_ADDRESS_STATIC) {
        (void)config_menu_apply_ethernet_config(menu, 0U);
    }
    config_menu_apply_disk2_sound(menu);
    if (config_menu_apply_media(menu)) config_menu_set_status(menu, 1U, "IMAGE SETUP FAILED");
}

void config_menu_poll_onee_mode(config_menu_t *menu)
{
    uint8_t state;
    uint8_t persist_enable;
    uint8_t retrying_write = 0U;
    uint8_t standard_was_visible;

    if (menu == NULL) {
        return;
    }
    standard_was_visible = config_menu_onee_fixed_bindings_active(menu);
    if (menu->platform.get_onee_mode_state == NULL ||
        menu->platform.get_onee_mode_status == NULL) {
        menu->onee_mode_state = CONFIG_MENU_ONEE_MODE_LOCKED;
        menu->onee_mode_status = 0U;
        if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
            menu->item_focus == CONFIG_MENU_BOOT_ONEE_STANDARD_ITEM &&
            standard_was_visible != 0U) {
            menu->item_focus = CONFIG_MENU_BOOT_ONEE_ITEM;
        }
        return;
    }

    state = menu->platform.get_onee_mode_state(menu->platform.ctx);
    menu->onee_mode_state =
        (state <= CONFIG_MENU_ONEE_MODE_LOCKED) ?
            state : CONFIG_MENU_ONEE_MODE_LOCKED;
    menu->onee_mode_status =
        menu->platform.get_onee_mode_status(menu->platform.ctx);

    /* The standard row becomes Reset USB Bindings when ONE//e stops. Do not let a
     * focused standard row silently turn into that destructive action. */
    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
        menu->item_focus == CONFIG_MENU_BOOT_ONEE_STANDARD_ITEM &&
        standard_was_visible != 0U &&
        config_menu_onee_fixed_bindings_active(menu) == 0U) {
        menu->item_focus = CONFIG_MENU_BOOT_ONEE_ITEM;
    }

    if (menu->platform.get_onee_mode_persist_update == NULL ||
        menu->platform.ack_onee_mode_persist_update == NULL ||
        menu->platform.get_onee_mode_persist_update(
            menu->platform.ctx, &persist_enable) == 0U) {
        return;
    }

    menu->onee_persisted_enabled = (persist_enable != 0U) ? 1U : 0U;
    /* Keep the pending update unacknowledged until SD ownership is released. */
    if (menu->ethernet_ftp_sd_remote_active != 0U || menu->usb0_sd_remote_active != 0U ||
        http_download_active()) {
        return;
    }
    if (menu->onee_persist_write_failed != 0U) {
        if (menu->onee_persist_retry_polls != 0U) {
            --menu->onee_persist_retry_polls;
            return;
        }
        retrying_write = 1U;
        menu->onee_persist_write_failed = 0U;
    }

    if (config_menu_save_settings_to_path(
            menu, APPLETINI_CFG_PATH, NULL) == 0U) {
        /* Do not acknowledge a failed write. After an Apple event the service
         * remains locked, and the menu error states that OFF was not saved. */
        menu->onee_persist_write_failed = 1U;
        menu->onee_persist_retry_polls = ONEE_PERSIST_RETRY_POLL_LIMIT;
        return;
    }

    menu->onee_persist_retry_polls = 0U;
    menu->platform.ack_onee_mode_persist_update(
        menu->platform.ctx, menu->onee_persisted_enabled);
    if (retrying_write != 0U) {
        config_menu_set_status(menu, 0U, "ONE//e STATE WRITE RECOVERED");
    }
}

uint8_t config_menu_is_active(const config_menu_t *menu)
{
    return (menu != NULL && menu->active != 0U) ? 1U : 0U;
}

uint8_t config_menu_storage_activity_page_visible(const config_menu_t *menu)
{
    if (!config_menu_is_active(menu) || menu->browser_active != 0U) {
        return 0U;
    }

    if (menu->tab == CONFIG_TAB_SMARTPORT &&
        menu->supersprite_enabled != 0U) {
        return 0U;
    }

    return (menu->tab == CONFIG_TAB_SMARTPORT ||
            menu->tab == CONFIG_TAB_DISK2) ? 1U : 0U;
}

void config_menu_focus_onee_setup(config_menu_t *menu)
{
    if (menu != NULL) {
        menu->tab = CONFIG_TAB_BOOT_SETTINGS;
        menu->item_focus = CONFIG_MENU_BOOT_ONEE_ITEM;
    }
}

void config_menu_set_active(config_menu_t *menu, uint8_t active)
{
    if (menu == NULL) {
        return;
    }
    /* Opening probes settings and thumbnails before the next UI draw. */
    if (active != 0U && menu->active == 0U && http_download_active()) {
        return;
    }
    menu->active = (active != 0U) ? 1U : 0U;
    if (menu->active != 0U) {
        if (menu->usb0_sd_remote_active || menu->ethernet_ftp_sd_remote_active) {
            return;
        }
        /* A menu reopen prompts an immediate retry; background polling also
         * retries after a bounded delay when the menu remains closed. */
        menu->onee_persist_retry_polls = 0U;
        config_menu_retry_settings_if_needed(menu);
        /* Load the live hardware time so the Clock tab shows the RTC, not
         * the session default or a stale copy from the last open. */
        config_menu_try_read_rtc(menu, 0U);
        if (menu->tab == CONFIG_TAB_ABOUT) {
            config_menu_refresh_golden_boot(menu);
        }
    } else {
#ifdef APPLETINI_HTTP_SERVICE
        config_menu_close_cogs(menu);
#endif
        menu->golden_boot_update_confirm = 0U;
        menu->golden_boot_confirm_update = 0U;
        menu->online_update_confirm = 0U;
        menu->online_update_confirm_update = 0U;
        menu->about_credits_active = 0U;
        config_menu_about_reset_scroll();
        menu->disk_fault = menu->discard_selected = menu->discard_confirm = 0;
        if (!menu->usb_save_failed) config_menu_stop_usb0_sd_remote(menu);
        if (menu->usb0_sd_remote_active) {
            menu->active = 1U;
            return;
        }
        config_menu_stop_ethernet_ftp_sd_remote(menu);
        menu->joystick_page_active = 0U;
        menu->keyboard_page_active = 0U;
        menu->computer_confirm = CONFIG_COMPUTER_NONE;
        menu->usb_owned = 0U;
        menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
        config_menu_browser_close(menu);
        menu->profile_carousel_active = 0U;
        menu->profile_name_editor_active = 0U;
        menu->printout_action_active = 0U;
        menu->printout_editor_active = 0U;
        menu->printout_delete_confirm_active = 0U;
    }
}

void config_menu_toggle(config_menu_t *menu)
{
    if (menu == NULL) {
        return;
    }
    menu->usb_owned = 0U;
    config_menu_set_active(menu, menu->active == 0U);
}

void config_menu_set_usb_bindings_editable(config_menu_t *menu, uint8_t editable)
{
    if (menu == NULL) {
        return;
    }

    menu->usb_bindings_editable = (editable != 0U) ? 1U : 0U;
    if (!menu->keyboard_page_active && menu->usb_bindings_editable == 0U) {
        menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
    }
}

void config_menu_set_usb_owned(config_menu_t *menu, uint8_t usb_owned)
{
    if (menu == NULL) {
        return;
    }

    menu->usb_owned = (usb_owned != 0U) ? 1U : 0U;
    if (!menu->keyboard_page_active && menu->usb_owned != 0U &&
        config_menu_onee_fixed_bindings_active(menu) == 0U) {
        menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
    }
}

uint8_t config_menu_handle_usb_fixed_tab(config_menu_t *menu, int direction)
{
    if (menu == NULL || menu->active == 0U || direction == 0) {
        return 0U;
    }
    if (menu->usb_binding_capture != CONFIG_MENU_USB_BIND_CAPTURE_NONE ||
        menu->golden_boot_update_pending != 0U || menu->usb0_sd_remote_active != 0U ||
        menu->ethernet_ftp_sd_remote_active != 0U ||
#ifdef APPLETINI_HTTP_SERVICE
        config_menu_cogs_active(menu) != 0U ||
#endif
        config_menu_online_update_busy(menu) != 0U) {
        return 1U;
    }
    /* Leave child views without accepting edits or confirming an operation. */
    config_menu_browser_close(menu);
    menu->keyboard_page_active = 0U;
    menu->computer_confirm = CONFIG_COMPUTER_NONE;
    menu->joystick_page_active = 0U;
    menu->profile_carousel_active = 0U;
    menu->profile_name_editor_active = 0U;
    menu->printout_action_active = 0U;
    menu->printout_editor_active = 0U;
    menu->printout_delete_confirm_active = 0U;
    menu->golden_boot_update_confirm = 0U;
    menu->golden_boot_confirm_update = 0U;
    menu->online_update_confirm = 0U;
    menu->online_update_confirm_update = 0U;
    if (direction < 0) {
        config_menu_prev_tab(menu);
    } else {
        config_menu_next_tab(menu);
    }
    return 1U;
}

static uint8_t config_menu_joystick_handle_input(config_menu_t *menu,
                                                 ui_input_t input)
{
    onee_input_joystick_paddle_config_t *config;
    int delta;
    int value;
    if (!menu->joystick_page_active) {
        return 0U;
    }
    if (input.key == UI_KEY_ESC || input.key == UI_KEY_BACK ||
        (input.key == UI_KEY_ENTER && menu->joystick_focus == 7U)) {
        menu->joystick_page_active = 0U;
        menu->item_focus = CONFIG_USB_ITEM_JOYSTICK;
        return 1U;
    }
    if (input.key == UI_KEY_UP || input.key == UI_KEY_PAGE_UP ||
        input.key == UI_KEY_SHIFT_TAB) {
        menu->joystick_focus = (uint8_t)((menu->joystick_focus +
            CONFIG_JOYSTICK_ITEM_COUNT - 1U) % CONFIG_JOYSTICK_ITEM_COUNT);
        return 1U;
    }
    if (input.key == UI_KEY_DOWN || input.key == UI_KEY_PAGE_DOWN ||
        input.key == UI_KEY_TAB) {
        menu->joystick_focus = (uint8_t)((menu->joystick_focus + 1U) %
                                          CONFIG_JOYSTICK_ITEM_COUNT);
        return 1U;
    }
    if (input.key != UI_KEY_LEFT && input.key != UI_KEY_RIGHT &&
        input.key != UI_KEY_ENTER && input.key != UI_KEY_SPACE) {
        return 1U;
    }
    delta = input.key == UI_KEY_LEFT ? -1 : 1;
    config = &menu->joystick_config.paddle[menu->joystick_paddle];
    switch (menu->joystick_focus) {
    case 0U:
        menu->joystick_paddle = (uint8_t)((menu->joystick_paddle + 4 + delta) % 4);
        return 1U;
    case 1U:
        if (usb_controller_identity_valid(&config->identity)) {
            const uint8_t slot = usb_controller_identity_resolve(
                &config->identity, config->device, UINT8_MAX);
            if (slot < ONEE_INPUT_DEVICE_SLOT_COUNT) {
                config->device = slot + 1U;
            }
        }
        config->device = (uint8_t)((config->device +
            (int)ONEE_INPUT_DEVICE_SLOT_COUNT + 1 + delta) %
            ((int)ONEE_INPUT_DEVICE_SLOT_COUNT + 1));
        (void)usb_controller_identity_bind(config->device, &config->identity);
        break;
    case 2U:
        /* Keep Off last in the menu without changing its saved value. */
        {
            static const uint8_t sources[] = {
                ONEE_INPUT_JOYSTICK_SOURCE_AUTO,
                ONEE_INPUT_JOYSTICK_SOURCE_X, ONEE_INPUT_JOYSTICK_SOURCE_Y,
                ONEE_INPUT_JOYSTICK_SOURCE_Z, ONEE_INPUT_JOYSTICK_SOURCE_RX,
                ONEE_INPUT_JOYSTICK_SOURCE_RY, ONEE_INPUT_JOYSTICK_SOURCE_RZ,
                ONEE_INPUT_JOYSTICK_SOURCE_SLIDER, ONEE_INPUT_JOYSTICK_SOURCE_DIAL,
                ONEE_INPUT_JOYSTICK_SOURCE_WHEEL, ONEE_INPUT_JOYSTICK_SOURCE_PAN,
                ONEE_INPUT_JOYSTICK_SOURCE_OFF
            };
            unsigned selected = 0U;
            for (unsigned index = 0U; index < ONEE_INPUT_JOYSTICK_SOURCE_COUNT; ++index) {
                if (sources[index] == config->source) {
                    selected = index;
                    break;
                }
            }
            config->source = sources[(selected + ONEE_INPUT_JOYSTICK_SOURCE_COUNT +
                                      delta) % ONEE_INPUT_JOYSTICK_SOURCE_COUNT];
        }
        break;
    case 3U:
        config->invert = !config->invert;
        break;
    case 4U:
        value = (int)config->sensitivity_percent + delta * 5;
        config->sensitivity_percent = (uint16_t)(value < 25 ? 25 : value > 200 ? 200 : value);
        break;
    case 5U:
        value = (int)config->deadzone_percent + delta * 5;
        config->deadzone_percent = (uint8_t)(value < 0 ? 0 : value > 50 ? 50 : value);
        break;
    case 6U:
        if (input.key != UI_KEY_ENTER && input.key != UI_KEY_SPACE) {
            return 1U;
        }
        onee_input_service_default_joystick_config(&menu->joystick_config);
        break;
    default:
        return 1U;
    }
    onee_input_service_set_joystick_config(&menu->joystick_config);
    config_menu_save_settings(menu);
    return 1U;
}

static void config_menu_about_scroll(int direction, uint8_t page)
{
    if (FB16_WIDTH < 1680 || FB16_HEIGHT < 1000) {
        const uint32_t visible = cmui_compact_visible_rows();
        const int step = page != 0U && visible > 1U ? (int)visible - 1 : 1;
        cmui_compact_scroll(direction < 0 ? -step : step);
    } else {
        const uint32_t maximum = g_about_credits_rows > g_about_credits_visible ?
            g_about_credits_rows - g_about_credits_visible : 0U;
        const uint32_t step = page != 0U && g_about_credits_visible > 1U ?
            g_about_credits_visible - 1U : 1U;
        if (g_about_credits_top > maximum) g_about_credits_top = maximum;
        if (direction < 0) {
            g_about_credits_top = g_about_credits_top > step ? g_about_credits_top - step : 0U;
        } else {
            g_about_credits_top = step < maximum - g_about_credits_top ?
                g_about_credits_top + step : maximum;
        }
    }
}

static uint8_t config_menu_about_handle_input(config_menu_t *menu, ui_input_t input)
{
    const uint8_t compact = (uint8_t)(FB16_WIDTH < 1680 || FB16_HEIGHT < 1000);
    const uint32_t actions = menu->golden_boot_file_present != 0U ? 5U : 4U;
    if (menu->tab != CONFIG_TAB_ABOUT) return 0U;
    if (menu->about_credits_active == 0U) {
        if (input.key != UI_KEY_PAGE_DOWN && input.key != UI_KEY_PAGE_UP &&
            !(input.key == UI_KEY_DOWN && menu->item_focus + 1U >= actions)) return 0U;
        menu->about_credits_active = 1U;
        menu->item_focus = actions;
        g_about_credits_top = 0U;
        if (compact != 0U)
            config_menu_about_scroll(input.key == UI_KEY_PAGE_UP ? -1 : 1,
                (uint8_t)(input.key != UI_KEY_DOWN));
        return 1U;
    }
    switch (input.key) {
    case UI_KEY_UP:
        if ((compact != 0U ? cmui_compact_scroll_offset() : g_about_credits_top) == 0U) {
            menu->about_credits_active = 0U;
            menu->item_focus = actions - 1U;
        } else config_menu_about_scroll(-1, 0U);
        break;
    case UI_KEY_DOWN: config_menu_about_scroll(1, 0U); break;
    case UI_KEY_PAGE_UP: config_menu_about_scroll(-1, 1U); break;
    case UI_KEY_PAGE_DOWN: config_menu_about_scroll(1, 1U); break;
    case UI_KEY_ENTER:
    case UI_KEY_BACK:
    case UI_KEY_ESC:
        menu->about_credits_active = 0U;
        menu->item_focus = 0U;
        g_about_credits_top = 0U;
        cmui_compact_scroll(-1000000);
        break;
    case UI_KEY_TAB:
    case UI_KEY_SHIFT_TAB:
        menu->about_credits_active = 0U;
        return 0U;
    case UI_KEY_MENU:
        return 0U;
    default: break;
    }
    return 1U;
}

uint8_t config_menu_handle_input(config_menu_t *menu, ui_input_t input)
{
    if (menu == NULL || input.pressed == 0U) {
        return 0U;
    }

#ifdef APPLETINI_HTTP_SERVICE
    if (config_menu_is_active(menu) && config_menu_cogs_active(menu) != 0U) {
        config_menu_cogs_handle_input(menu, input.key);
        return 1U;
    }
#endif
    if (config_menu_is_active(menu) &&
        config_menu_online_update_handle_input(menu, input) != 0U) {
        return 1U;
    }
    if (config_menu_is_active(menu) &&
        config_menu_golden_boot_handle_input(menu, input) != 0U) {
        return 1U;
    }
    if (config_menu_is_active(menu) &&
        menu->ethernet_ftp_sd_remote_active != 0U) {
        if (input.key == UI_KEY_ENTER ||
            input.key == UI_KEY_BACK ||
            input.key == UI_KEY_ESC ||
            input.key == UI_KEY_MENU) {
            config_menu_stop_ethernet_ftp_sd_remote(menu);
        }
        return 1U;
    }

    if (config_menu_is_active(menu) &&
        (menu->usb0_sd_remote_active || menu->disk_fault)) {
        if (menu->usb_save_failed || menu->disk_fault) {
            config_menu_recovery_key(menu, input.key);
            return 1U;
        }
        if (input.key == UI_KEY_ENTER ||
            input.key == UI_KEY_BACK ||
            input.key == UI_KEY_ESC ||
            input.key == UI_KEY_MENU) {
            config_menu_stop_usb0_sd_remote(menu);
        }
        return 1U;
    }

    if (config_menu_is_active(menu) &&
        config_menu_text_reader_handle_input(input) != 0U) {
        return 1U;
    }

    if (input.key == UI_KEY_MENU) {
        config_menu_toggle(menu);
        return 1U;
    }
    if (!config_menu_is_active(menu)) {
        return 0U;
    }

    if (config_menu_joystick_handle_input(menu, input) != 0U) {
        return 1U;
    }

    if (menu->usb_binding_capture != CONFIG_MENU_USB_BIND_CAPTURE_NONE) {
        if (input.key == UI_KEY_ESC || input.key == UI_KEY_BACK) {
            menu->usb_binding_capture = CONFIG_MENU_USB_BIND_CAPTURE_NONE;
            config_menu_set_status(menu, 0U, "USB BIND CANCELLED");
        }
        return 1U;
    }

    if (menu->computer_confirm) {
        if (input.key == UI_KEY_LEFT || input.key == UI_KEY_RIGHT) {
            menu->computer_accept = input.key == UI_KEY_RIGHT;
        } else if (input.key == UI_KEY_ESC || input.key == UI_KEY_BACK ||
                   input.key == UI_KEY_ENTER) {
            if (input.key == UI_KEY_ENTER && menu->computer_accept)
                menu->computer_request = menu->computer_confirm;
            menu->computer_confirm = CONFIG_COMPUTER_NONE;
            config_menu_set_status(menu, 0U, "");
        }
        return 1U;
    }
    if (menu->keyboard_page_active) {
        switch (input.key) {
        case UI_KEY_BACK:
        case UI_KEY_ESC:
            menu->keyboard_page_active = 0U;
            break;
        case UI_KEY_TAB:
        case UI_KEY_DOWN:
        case UI_KEY_PAGE_DOWN:
            menu->keyboard_focus = (menu->keyboard_focus + 1U) % (VTW_KEY_COUNT + 1U);
            break;
        case UI_KEY_SHIFT_TAB:
        case UI_KEY_UP:
        case UI_KEY_PAGE_UP:
            menu->keyboard_focus = (menu->keyboard_focus + VTW_KEY_COUNT) % (VTW_KEY_COUNT + 1U);
            break;
        case UI_KEY_ENTER:
            if (menu->keyboard_focus == VTW_KEY_COUNT) {
                memcpy(menu->vtw_keys, k_vtw_key_defaults, sizeof(menu->vtw_keys));
                config_menu_save_settings(menu);
            } else {
                menu->usb_binding_capture = CONFIG_MENU_USB_BIND_ACTION_COUNT + menu->keyboard_focus;
                config_menu_set_status(menu, 0U, "PRESS A USB KEY OR ESC TO CANCEL");
            }
            break;
        default: break;
        }
        return 1U;
    }

    if (config_menu_profiles_handle_input(menu, input) != 0U) {
        return 1U;
    }

    /* Printout action picker / rename editor / delete confirm run over the
     * browser, so they must consume input before the browser block does. */
    if (config_menu_printing_handle_input(menu, input) != 0U) {
        return 1U;
    }

    if (menu->browser_active != 0U) {
        switch (input.key) {
        case UI_KEY_TAB:
        case UI_KEY_SHIFT_TAB:
            return 1U;
        case UI_KEY_PAGE_DOWN:
        case UI_KEY_DOWN:
            config_menu_browser_move(menu, 1);
            return 1U;
        case UI_KEY_PAGE_UP:
        case UI_KEY_UP:
            config_menu_browser_move(menu, -1);
            return 1U;
        case UI_KEY_LEFT:
            config_menu_browser_parent(menu);
            return 1U;
        case UI_KEY_RIGHT:
        case UI_KEY_ENTER:
            config_menu_browser_select(menu);
            return 1U;
        case UI_KEY_SPACE:
            if (menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT) {
                char name[CONFIG_MENU_PATH_LEN];
                char path[CONFIG_MENU_PATH_LEN];

                if (config_menu_browser_selected_file(menu,
                                                      name, sizeof(name),
                                                      path, sizeof(path)) != 0U) {
                    config_menu_printing_start_delete(menu, name, path);
                }
            }
            return 1U;
        case UI_KEY_BACK:
        case UI_KEY_ESC:
            /* Exit the browser outright. LEFT (or selecting [..]) still
             * navigates up a level; ESC/BACK leaves the browser. */
            config_menu_browser_close(menu);
            return 1U;
        default:
            break;
        }
        return 1U;
    }

    if (config_menu_about_handle_input(menu, input) != 0U) return 1U;

    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
        menu->item_focus >= CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM &&
        menu->item_focus < CONFIG_MENU_BOOT_ITEM_COUNT) {
        switch (input.key) {
        case UI_KEY_PAGE_UP:
        case UI_KEY_UP:
            (void)config_menu_boot_usb_binding_move_vertical(menu, -1);
            return 1U;
        case UI_KEY_PAGE_DOWN:
        case UI_KEY_DOWN:
            (void)config_menu_boot_usb_binding_move_vertical(menu, 1);
            return 1U;
        case UI_KEY_LEFT:
            (void)config_menu_boot_usb_binding_move_horizontal(menu, -1);
            return 1U;
        case UI_KEY_RIGHT:
            (void)config_menu_boot_usb_binding_move_horizontal(menu, 1);
            return 1U;
        default:
            break;
        }
    }

    switch (input.key) {
    case UI_KEY_TAB:
        config_menu_next_tab(menu);
        return 1U;
    case UI_KEY_SHIFT_TAB:
        config_menu_prev_tab(menu);
        return 1U;
    case UI_KEY_PAGE_UP:
    case UI_KEY_UP:
        config_menu_prev_item(menu);
        return 1U;
    case UI_KEY_PAGE_DOWN:
    case UI_KEY_DOWN:
        config_menu_next_item(menu);
        return 1U;
    case UI_KEY_LEFT:
        (void)config_menu_adjust_focused_value(menu, -1);
        return 1U;
    case UI_KEY_RIGHT:
        (void)config_menu_adjust_focused_value(menu, 1);
        return 1U;
    case UI_KEY_ENTER:
        config_menu_activate_item(menu);
        return 1U;
    case UI_KEY_ESC:
    case UI_KEY_BACK:
        config_menu_set_active(menu, 0U);
        return 1U;
    default:
        break;
    }

    return 0U;
}

static int hgr_px(int v)
{
    return v * HGR_SCALE;
}

static void hgr_fill_rect(uint16_t *fb, int x, int y, int w, int h, uint32_t color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    fb16_fill_rect(fb,
                   HGR_X + hgr_px(x),
                   HGR_Y + hgr_px(y),
                   hgr_px(w),
                   hgr_px(h),
                   color);
}

void hgr_focus_band(uint16_t *fb, int x, int y, int w, uint8_t focused)
{
    hgr_fill_rect(fb, x, y, w, CMUI_ROW_H, focused ? CMUI_COLOR_ROW_ACTIVE :
                  CMUI_COLOR_ROW);
    if (focused != 0U) {
        hgr_fill_rect(fb, x, y, 5, CMUI_ROW_H, CMUI_COLOR_ACCENT);
        fb16_rect(fb, x, y, w, CMUI_ROW_H, CMUI_COLOR_BORDER);
    }
}

void hgr_draw_lock_icon(uint16_t *fb,
                        int x,
                        int y,
                        uint8_t locked,
                        uint8_t focused,
                        uint32_t color)
{
    const uint32_t bg = focused ? CMUI_COLOR_ROW_ACTIVE : CMUI_COLOR_ROW;

    (void)color;
    if (locked == 0U) {
        return;
    }
    cmui_lock(fb, x, y, locked, focused, bg);
}

static void hgr_draw_item_with_lock_ex(uint16_t *fb,
                                       int x,
                                       int y,
                                       int w,
                                       uint8_t focused,
                                       const char *text,
                                       uint32_t color,
                                       uint8_t show_lock,
                                       uint8_t locked,
                                       uint8_t dimmed)
{
    const uint32_t bg = (dimmed != 0U) ? CMUI_COLOR_ROW_DISABLED :
                        (focused ? CMUI_COLOR_ROW_ACTIVE : CMUI_COLOR_ROW);
    int text_x = x + 2;

    if (cmui_compact_active() != 0U) {
        cmui_compact_entry(text, (show_lock && locked) ? "Read only" : NULL,
                           focused, dimmed);
        return;
    }
    if (show_lock != 0U) {
        fb16_fill_rect(fb, x, y, w, CMUI_ROW_H, bg);
        if (focused != 0U) {
            fb16_fill_rect(fb, x, y, 5, CMUI_ROW_H,
                           (dimmed != 0U) ? CMUI_COLOR_DISABLED_EDGE :
                           CMUI_COLOR_ACCENT);
            fb16_rect(fb, x, y, w, CMUI_ROW_H, CMUI_COLOR_BORDER);
        } else if (dimmed != 0U) {
            fb16_fill_rect(fb, x, y, 5, CMUI_ROW_H, CMUI_COLOR_DISABLED_EDGE);
        }
        hgr_draw_lock_icon(fb, x + 16, y, locked, focused, color);
        text_x = x + 46;
        cmui_text_clipped(fb,
                          text_x,
                          y + 11,
                          w - (text_x - x) - 18,
                          text,
                          (dimmed != 0U) ? CMUI_COLOR_DIM :
                          (focused ? CMUI_COLOR_TEXT : color),
                          bg,
                          CMUI_BODY_SCALE);
        return;
    }
    cmui_row(fb, x, y, w, focused, dimmed, text);
}

static void hgr_draw_item_ex(uint16_t *fb,
                             int x,
                             int y,
                             int w,
                             uint8_t focused,
                             const char *text,
                             uint32_t color,
                             uint8_t dimmed)
{
    hgr_draw_item_with_lock_ex(fb,
                               x,
                               y,
                               w,
                               focused,
                               text,
                               color,
                               0U,
                               0U,
                               dimmed);
}

void hgr_draw_item(uint16_t *fb,
                   int x,
                   int y,
                   int w,
                   uint8_t focused,
                   const char *text,
                   uint32_t color)
{
    hgr_draw_item_ex(fb,
                     x,
                     y,
                     w,
                     focused,
                     text,
                     color,
                     (uint8_t)(color == HGR_DIMMED));
}

void hgr_draw_item_dimmed(uint16_t *fb,
                          int x,
                          int y,
                          int w,
                          uint8_t focused,
                          const char *text)
{
    hgr_draw_item_ex(fb, x, y, w, focused, text, HGR_WHITE, 1U);
}

void hgr_draw_item_with_lock(uint16_t *fb,
                             int x,
                             int y,
                             int w,
                             uint8_t focused,
                             const char *text,
                             uint32_t color,
                             uint8_t locked)
{
    hgr_draw_item_with_lock_ex(fb,
                               x,
                               y,
                               w,
                               focused,
                               text,
                               color,
                               1U,
                               locked,
                               0U);
}

void hgr_draw_check_item(uint16_t *fb,
                         int x,
                         int y,
                         int w,
                         uint8_t focused,
                         uint8_t checked,
                         const char *text)
{
    cmui_check_row(fb, x, y, w, focused, checked, text);
}

void hgr_draw_check_item_dimmed(uint16_t *fb,
                                int x,
                                int y,
                                int w,
                                uint8_t focused,
                                uint8_t checked,
                                const char *text)
{
    cmui_check_row_ex(fb, x, y, w, focused, checked, 1U, text);
}

void hgr_draw_value_item(uint16_t *fb,
                         int x,
                         int y,
                         int w,
                         uint8_t focused,
                         const char *label,
                         const char *value)
{
    cmui_value_row(fb, x, y, w, focused, 0U, label, value);
}

void hgr_draw_value_item_dimmed(uint16_t *fb,
                                int x,
                                int y,
                                int w,
                                uint8_t focused,
                                const char *label,
                                const char *value)
{
    cmui_value_row(fb, x, y, w, focused, 1U, label, value);
}

void hgr_draw_mouse_sensitivity_item(uint16_t *fb,
                                     int x,
                                     int y,
                                     int w,
                                     uint8_t focused,
                                     uint8_t sensitivity)
{
    char value[8];
    uint32_t index;

    sensitivity = config_menu_mouse_sensitivity_clamp(sensitivity);
    index = config_menu_mouse_sensitivity_index(sensitivity);
    (void)snprintf(value, sizeof(value), "%u%%", (unsigned)sensitivity);
    cmui_slider(fb,
                x,
                y,
                w,
                focused,
                0U,
                "Sensitivity",
                "3",
                "150",
                index,
                MOUSE_SENSITIVITY_STEP_COUNT - 1U,
                MOUSE_SENSITIVITY_DEFAULT_INDEX,
                value);
}

void hgr_draw_video_ghosting_item(uint16_t *fb,
                                  int x,
                                  int y,
                                  int w,
                                  uint8_t focused,
                                  uint8_t strength,
                                  int label_w)
{
    if (cmui_compact_active() != 0U) {
        cmui_compact_entry("Phosphor ghosting", appletini_video_ghosting_name(strength),
                           focused, 0U);
        return;
    }

    const uint32_t bg = (focused != 0U) ? CMUI_COLOR_ROW_ACTIVE : CMUI_COLOR_ROW;
    const uint32_t label_fg = (focused != 0U) ? CMUI_COLOR_TEXT :
                              CMUI_COLOR_MUTED;
    const uint32_t value_fg = (focused != 0U) ? CMUI_COLOR_ACCENT :
                              CMUI_COLOR_TEXT;
    const int value_x = x + 18 + label_w + 30;
    const int value_w = w - label_w - 48;
    const char *value;
    const int value_text_w = cmui_text_width(
        appletini_video_ghosting_name(strength), CMUI_BODY_SCALE);
    const int warning_x = value_x + value_text_w + 38;
    const int warning_w = (x + w - 18) - warning_x;

    if (w <= 0) {
        return;
    }
    strength = appletini_video_ghosting_clamp(strength);
    value = appletini_video_ghosting_name(strength);

    fb16_fill_rect(fb, x, y, w, CMUI_ROW_H, bg);
    if (focused != 0U) {
        fb16_fill_rect(fb, x, y, 5, CMUI_ROW_H, CMUI_COLOR_ACCENT);
        fb16_rect(fb, x, y, w, CMUI_ROW_H, CMUI_COLOR_BORDER);
    }
    cmui_text_clipped(fb, x + 18, y + 9, label_w, "Phosphor ghosting",
                      label_fg, bg, CMUI_BODY_SCALE);
    cmui_text_clipped(fb, value_x, y + 9, value_w, value, value_fg, bg,
                      CMUI_BODY_SCALE);
    if ((warning_w > 0) && (strength > APPLETINI_VIDEO_GHOSTING_OFF)) {
        cmui_text_clipped(fb, warning_x, y + 9, warning_w, "(lower FPS)",
                          CMUI_COLOR_WARN, bg, CMUI_BODY_SCALE);
    }
}

void hgr_draw_video_blur_item(uint16_t *fb,
                              int x,
                              int y,
                              int w,
                              uint8_t focused,
                              uint8_t strength,
                                  int label_w)
{
    if (cmui_compact_active() != 0U) {
        cmui_compact_entry("Phosphor blur", appletini_video_blur_name(strength),
                           focused, 0U);
        return;
    }

    const uint32_t bg = (focused != 0U) ? CMUI_COLOR_ROW_ACTIVE : CMUI_COLOR_ROW;
    const uint32_t label_fg = (focused != 0U) ? CMUI_COLOR_TEXT :
                              CMUI_COLOR_MUTED;
    const uint32_t value_fg = (focused != 0U) ? CMUI_COLOR_ACCENT :
                              CMUI_COLOR_TEXT;
    const int value_x = x + 18 + label_w + 30;
    const int value_w = w - label_w - 48;
    const char *value;
    const int value_text_w = cmui_text_width(
        appletini_video_blur_name(strength), CMUI_BODY_SCALE);
    const int warning_x = value_x + value_text_w + 38;
    const int warning_w = (x + w - 18) - warning_x;

    if (w <= 0) {
        return;
    }
    strength = appletini_video_blur_clamp(strength);
    value = appletini_video_blur_name(strength);

    fb16_fill_rect(fb, x, y, w, CMUI_ROW_H, bg);
    if (focused != 0U) {
        fb16_fill_rect(fb, x, y, 5, CMUI_ROW_H, CMUI_COLOR_ACCENT);
        fb16_rect(fb, x, y, w, CMUI_ROW_H, CMUI_COLOR_BORDER);
    }
    cmui_text_clipped(fb, x + 18, y + 9, label_w, "Phosphor blur",
                      label_fg, bg, CMUI_BODY_SCALE);
    cmui_text_clipped(fb, value_x, y + 9, value_w, value, value_fg, bg,
                      CMUI_BODY_SCALE);
    if ((warning_w > 0) && (strength > APPLETINI_VIDEO_BLUR_OFF)) {
        cmui_text_clipped(fb, warning_x, y + 9, warning_w, "(lower FPS)",
                          CMUI_COLOR_WARN, bg, CMUI_BODY_SCALE);
    }
}

void hgr_draw_video_glow_item(uint16_t *fb,
                              int x,
                              int y,
                              int w,
                              uint8_t focused,
                              uint8_t strength,
                                  int label_w)
{
    if (cmui_compact_active() != 0U) {
        cmui_compact_entry("Phosphor glow", appletini_video_glow_name(strength),
                           focused, 0U);
        return;
    }

    const uint32_t bg = (focused != 0U) ? CMUI_COLOR_ROW_ACTIVE : CMUI_COLOR_ROW;
    const uint32_t label_fg = (focused != 0U) ? CMUI_COLOR_TEXT :
                              CMUI_COLOR_MUTED;
    const uint32_t value_fg = (focused != 0U) ? CMUI_COLOR_ACCENT :
                              CMUI_COLOR_TEXT;
    const int value_x = x + 18 + label_w + 30;
    const int value_w = w - label_w - 48;
    const char *value;
    const int value_text_w = cmui_text_width(
        appletini_video_glow_name(strength), CMUI_BODY_SCALE);
    const int warning_x = value_x + value_text_w + 38;
    const int warning_w = (x + w - 18) - warning_x;

    if (w <= 0) {
        return;
    }
    strength = appletini_video_glow_clamp(strength);
    value = appletini_video_glow_name(strength);

    fb16_fill_rect(fb, x, y, w, CMUI_ROW_H, bg);
    if (focused != 0U) {
        fb16_fill_rect(fb, x, y, 5, CMUI_ROW_H, CMUI_COLOR_ACCENT);
        fb16_rect(fb, x, y, w, CMUI_ROW_H, CMUI_COLOR_BORDER);
    }
    cmui_text_clipped(fb, x + 18, y + 9, label_w, "Phosphor glow",
                      label_fg, bg, CMUI_BODY_SCALE);
    cmui_text_clipped(fb, value_x, y + 9, value_w, value, value_fg, bg,
                      CMUI_BODY_SCALE);
    if ((warning_w > 0) && (strength > APPLETINI_VIDEO_GLOW_OFF)) {
        cmui_text_clipped(fb, warning_x, y + 9, warning_w, "(lower FPS)",
                          CMUI_COLOR_WARN, bg, CMUI_BODY_SCALE);
    }
}

static void config_menu_draw_tabs(uint16_t *fb, const config_menu_t *menu,
                                  int x, int y, int w, const char *const *labels)
{
    uint32_t i;

    if (menu == NULL) {
        return;
    }

    for (i = 0U; i < CONFIG_TAB_COUNT; ++i) {
        const uint8_t active = (uint8_t)(menu->tab == i);
        cmui_rect_t row = {
            x,
            y + (int)(i * (CMUI_ROW_H + 8)),
            w,
            CMUI_ROW_H
        };

        cmui_nav_item(fb, &row, labels[i], active, 1U);
        if (i == CONFIG_TAB_ABOUT && menu->online_update.available_mask != 0U) {
            cmui_text_clipped(fb, row.x + 104, row.y + 13, row.w - 116,
                "Update available", CMUI_COLOR_WARN,
                active != 0U ? CMUI_COLOR_ROW_ACTIVE : CMUI_COLOR_PANEL, 1);
        }
    }
}

static void config_menu_draw_about_section(uint16_t *fb,
                                           int x,
                                           int *y,
                                           int w,
                                           int bottom,
                                           const char *title,
                                           const char * const *lines,
                                           uint32_t line_count)
{
    const int line_h = 28;

    if (y == NULL || *y >= bottom) {
        return;
    }

    cmui_text(fb, x, *y, title, CMUI_COLOR_ACCENT, CMUI_COLOR_BG,
              CMUI_BODY_SCALE);
    *y += 38;

    for (uint32_t i = 0U; i < line_count; ++i) {
        if (*y + FB16_BUILTIN_FONT_HEIGHT * CMUI_SMALL_SCALE > bottom) {
            break;
        }
        cmui_text_clipped(fb,
                          x + 18,
                          *y,
                          w - 36,
                          lines[i],
                          CMUI_COLOR_TEXT,
                          CMUI_COLOR_BG,
                          CMUI_SMALL_SCALE);
        *y += line_h;
    }
    *y += 26;
    if (cmui_compact_active() != 0U) cmui_compact_entry(" ", NULL, 0U, 0U);
}

static size_t config_menu_about_columns(int width)
{
    const uint8_t compact = cmui_compact_active();
    const int scale = compact != 0U ?
        ((FB16_WIDTH >= 1024 && FB16_HEIGHT >= 768) ? 2 : 1) : CMUI_SMALL_SCALE;
    const int available = compact != 0U ? FB16_WIDTH - 32 : width;
    const size_t columns = available > 0 ?
        (size_t)(available / (FB16_BUILTIN_FONT_ADVANCE_X * scale)) : 1U;
    return columns == 0U ? 1U : columns > 159U ? 159U : columns;
}

static const char *config_menu_about_wrap(const char *text, char line[160], size_t columns)
{
    size_t count;
    while (*text == ' ' || *text == '\t') ++text;
    count = strlen(text);
    if (count > columns) {
        count = columns;
        while (count != 0U && text[count] != ' ') --count;
        if (count == 0U) count = columns;
    }
    memcpy(line, text, count);
    line[count] = '\0';
    text += count;
    while (*text == ' ' || *text == '\t') ++text;
    return text;
}

/* Counting and drawing use one wrapped-row iterator, without a virtual
 * framebuffer or a truncated copy of the wide credits. */
static uint32_t config_menu_about_credit_lines(uint16_t *fb, int x, int y, int width,
                                               uint32_t first, uint32_t visible)
{
    const size_t columns = config_menu_about_columns(width);
    const uint8_t compact = cmui_compact_active();
    uint32_t row = 0U;
    char line[160];
    for (uint32_t i = 0U; i < sizeof(k_about_third_party) / sizeof(k_about_third_party[0]); ++i) {
        const char *text = k_about_third_party[i];
        do {
            text = config_menu_about_wrap(text, line, columns);
            if (fb != NULL && row >= first && row - first < visible) {
                if (compact != 0U && line[0] == '\0') cmui_compact_entry(" ", NULL, 0U, 0U);
                else cmui_text_clipped(fb, x, y + (int)(row - first) * 28,
                    width, line, CMUI_COLOR_TEXT, CMUI_COLOR_BG, CMUI_SMALL_SCALE);
            }
            ++row;
        } while (*text != '\0');
    }
    return row;
}

static void config_menu_draw_about_credits(uint16_t *fb, const config_menu_t *menu,
                                           int x, int y, int width, int bottom)
{
    const config_menu_help_block_t intro = config_menu_help_resolve(CONFIG_TAB_ABOUT, 0U);
    const size_t columns = config_menu_about_columns(width - 36);
    char line[160];
    cmui_text(fb, x, y, "Third-party codebases and inspiration",
        CMUI_COLOR_ACCENT, CMUI_COLOR_BG, CMUI_BODY_SCALE);
    y += 38;
    for (uint32_t i = 0U; i < intro.count; ++i) {
        const char *text = intro.lines[i];
        const uint8_t signature = (uint8_t)(i + 1U == intro.count);
        do {
            text = config_menu_about_wrap(text, line, columns);
            if (signature != 0U && cmui_compact_active() != 0U) {
                cmui_compact_entry_right(line);
            } else {
                const int text_width = cmui_text_width(line, CMUI_SMALL_SCALE);
                const int text_x = signature != 0U ?
                    x + width - 18 - text_width : x + 18;
                cmui_text_clipped(fb, text_x, y, x + width - 18 - text_x, line,
                    signature != 0U ? CMUI_COLOR_MUTED : CMUI_COLOR_TEXT,
                    CMUI_COLOR_BG, CMUI_SMALL_SCALE);
            }
            y += 28;
        } while (*text != '\0');
    }
    y += 24;
    if (cmui_compact_active() != 0U) {
        cmui_compact_entry(" ", NULL, 0U, 0U);
        (void)config_menu_about_credit_lines(fb, x + 18, y, width - 36, 0U, UINT32_MAX);
        return;
    }
    g_about_credits_rows = config_menu_about_credit_lines(NULL, 0, 0, width - 36, 0U, 0U);
    g_about_credits_visible = bottom > y + 28 ? (uint32_t)((bottom - y - 28) / 28) : 0U;
    {
        const uint32_t maximum = g_about_credits_rows > g_about_credits_visible ?
            g_about_credits_rows - g_about_credits_visible : 0U;
        if (g_about_credits_top > maximum) g_about_credits_top = maximum;
    }
    (void)config_menu_about_credit_lines(fb, x + 18, y, width - 36,
        g_about_credits_top, g_about_credits_visible);
    {
        const uint32_t end = g_about_credits_top + g_about_credits_visible;
        (void)snprintf(line, sizeof(line), "Credits %lu-%lu of %lu%s",
            (unsigned long)(g_about_credits_visible != 0U ? g_about_credits_top + 1U : 0U),
            (unsigned long)(end < g_about_credits_rows ? end : g_about_credits_rows),
            (unsigned long)g_about_credits_rows,
            menu->about_credits_active != 0U ? "" : " - Down after the last action to scroll");
        cmui_text_clipped(fb, x + 18, bottom - 20, width - 36, line,
            CMUI_COLOR_MUTED, CMUI_COLOR_BG, CMUI_SMALL_SCALE);
    }
}

static void config_menu_draw_update_message(uint16_t *fb, int x, int *y,
                                             int w, const char *text,
                                             uint32_t color)
{
    const uint8_t compact = cmui_compact_active();
    const int scale = compact != 0U ?
        ((FB16_WIDTH >= 1024 && FB16_HEIGHT >= 768) ? 2 : 1) : CMUI_SMALL_SCALE;
    const int available = compact != 0U ? FB16_WIDTH - 32 : w;
    size_t columns = (size_t)(available / (FB16_BUILTIN_FONT_ADVANCE_X * scale));
    char line[160];
    if (columns == 0U) columns = 1U;
    if (columns >= sizeof(line)) columns = sizeof(line) - 1U;
    while (text != NULL && text[0] != '\0') {
        size_t count = strlen(text);
        if (count > columns) {
            count = columns;
            while (count != 0U && text[count] != ' ') --count;
            if (count == 0U) count = columns;
        }
        memcpy(line, text, count);
        line[count] = '\0';
        cmui_text_clipped(fb, x, *y, w, line, color, CMUI_COLOR_BG, scale);
        *y += 28;
        text += count;
        while (*text == ' ') ++text;
    }
}

static void config_menu_draw_online_update_result(uint16_t *fb,
                                                  const config_menu_t *menu,
                                                  int x, int *y, int w)
{
    const online_update_snapshot_t *update = &menu->online_update;
    const uint8_t local_error = (uint8_t)(menu->online_update_ui_error[0] != '\0');
    const uint8_t failed = (uint8_t)(local_error != 0U || update->state == ONLINE_UPDATE_FAILED);
    const uint32_t color = failed != 0U ? CMUI_COLOR_WARN : CMUI_COLOR_MUTED;
    const char *state = "Not checked";
    char line[192];
    if (menu->ethernet_slot1_enabled == 0U && update->state != ONLINE_UPDATE_READY) {
        config_menu_draw_update_message(fb, x, y, w, "Enable Ethernet to check online", CMUI_COLOR_MUTED);
        *y += 8;
        return;
    }
    switch (update->state) {
    case ONLINE_UPDATE_CHECKING: state = "Checking GitHub"; break;
    case ONLINE_UPDATE_CURRENT: state = update->multitini_failed ? "Partial check" : "Up to date"; break;
    case ONLINE_UPDATE_AVAILABLE: state = "Update available"; break;
    case ONLINE_UPDATE_DOWNLOADING: state = "Downloading"; break;
    case ONLINE_UPDATE_VERIFYING: state = "Verifying download"; break;
    case ONLINE_UPDATE_READY: state = "Download verified"; break;
    case ONLINE_UPDATE_FAILED: state = "Failed"; break;
    case ONLINE_UPDATE_CANCELLED: state = "Cancelled"; break;
    default: break;
    }
    (void)snprintf(line, sizeof(line), "Last update: %s%s%s",
        local_error != 0U ? "Could not complete" : state,
        failed != 0U && local_error == 0U && update->stage[0] != '\0' ? " - " : "",
        failed != 0U && local_error == 0U ? update->stage : "");
    config_menu_draw_update_message(fb, x, y, w, line, color);
    if (local_error != 0U || update->detail[0] != '\0') {
        config_menu_draw_update_message(fb, x, y, w,
            local_error != 0U ? menu->online_update_ui_error : update->detail, color);
    }
    if (failed == 0U && (update->state == ONLINE_UPDATE_CHECKING ||
        update->state == ONLINE_UPDATE_DOWNLOADING || update->state == ONLINE_UPDATE_VERIFYING) &&
        (update->received != 0U || update->elapsed_ms != 0U)) {
        (void)snprintf(line, sizeof(line), "Received %lu / %lu bytes",
            (unsigned long)update->received, (unsigned long)update->total);
        config_menu_draw_update_message(fb, x, y, w, line, color);
        (void)snprintf(line, sizeof(line), "Elapsed %lu.%lu s   %lu.%lu KiB/s",
            (unsigned long)(update->elapsed_ms / 1000U),
            (unsigned long)((update->elapsed_ms / 100U) % 10U),
            (unsigned long)(update->bytes_per_second / 1024U),
            (unsigned long)(((update->bytes_per_second % 1024U) * 10U) / 1024U));
        config_menu_draw_update_message(fb, x, y, w, line, color);
    }
    if (failed != 0U && update->state == ONLINE_UPDATE_FAILED) {
        (void)snprintf(line, sizeof(line), "Report code: %d", update->result);
        config_menu_draw_update_message(fb, x, y, w, line, color);
        if (update->http_status != 0U || update->http_result != 0 ||
            (update->tls_verify != 0U && update->tls_verify != UINT32_MAX)) {
            char verification[24];
            if (update->tls_verify == UINT32_MAX) {
                (void)snprintf(verification, sizeof(verification), "not run");
            } else {
                (void)snprintf(verification, sizeof(verification), "%08lX", (unsigned long)update->tls_verify);
            }
            (void)snprintf(line, sizeof(line), "HTTP %u; transport %d; TLS verify %s",
                (unsigned)update->http_status, update->http_result, verification);
            config_menu_draw_update_message(fb, x, y, w, line, color);
        }
        if (update->fatfs_result != 0 || update->validation_result != 0 || update->cleanup_result != 0) {
            (void)snprintf(line, sizeof(line), "SD result %d; image check %d; cleanup %d",
                update->fatfs_result, update->validation_result, update->cleanup_result);
            config_menu_draw_update_message(fb, x, y, w, line, color);
        }
    }
    *y += 8;
}

static void config_menu_draw_online_update_row(uint16_t *fb,
                                               const config_menu_t *menu,
                                               uint8_t kind,
                                               int x, int y, int w)
{
    const online_update_snapshot_t *update = &menu->online_update;
    const uint8_t multi = kind == ONLINE_UPDATE_MULTITINI;
    const char *installed = multi ? (!update->multitini_supported ? "Unavailable" :
        update->installed_m[0] ? update->installed_m : "Not installed") : kind == ONLINE_UPDATE_FIRMWARE ?
        APPLETINI_FIRMWARE_IMAGE_VERSION_SHORT : menu->golden_boot_version;
    const char *latest = multi ? (update->multitini_failed ? "Check failed" : update->latest_m) :
        kind == ONLINE_UPDATE_FIRMWARE ? update->latest_f : update->latest_b;
    const uint8_t staged = (uint8_t)(update->state == ONLINE_UPDATE_READY && update->kind == kind);
    const uint8_t disabled = (uint8_t)(!config_menu_online_update_allowed(menu, kind) ||
        config_menu_online_update_busy(menu) != 0U || update->state == ONLINE_UPDATE_CHECKING ||
        (staged == 0U && (menu->ethernet_slot1_enabled == 0U ||
                        (update->available_mask & (1U << kind)) == 0U)));
    const uint8_t focused = (uint8_t)(menu->about_credits_active == 0U &&
        menu->item_focus == (multi ? 2U : kind == ONLINE_UPDATE_BOOT ? 3U : 1U));
    const char *button = staged != 0U ?
        (kind == ONLINE_UPDATE_BOOT ? "Install staged boot..." : "Install staged firmware...") :
        (kind == ONLINE_UPDATE_BOOT ? "Update boot..." :
         multi && !update->installed_m[0] && update->multitini_supported ?
             "Install firmware..." : "Update firmware...");
    char line[128];
    (void)snprintf(line, sizeof(line), "%s: %s   Available: %s",
        multi ? "Multitini Firmware" :
        kind == ONLINE_UPDATE_FIRMWARE ? "Appletini Firmware" : "Golden Boot",
        installed[0] != '\0' ? installed : "Unknown",
        latest[0] != '\0' ? latest : "Not checked");
    if (cmui_compact_active() != 0U) {
        cmui_compact_entry(line, NULL, 0U, 0U);
        cmui_compact_entry(button, NULL, focused, disabled);
    } else {
        const int button_w = cmui_text_width(button, CMUI_BODY_SCALE) + 40;
        cmui_text_clipped(fb, x + 18, y + 8, w - button_w - 60,
            line, CMUI_COLOR_TEXT, CMUI_COLOR_BG, CMUI_SMALL_SCALE);
        cmui_row(fb, x + w - 18 - button_w, y, button_w, focused, disabled, button);
    }
}

static void config_menu_draw_about(uint16_t *fb,
                                   const config_menu_t *menu,
                                   int x,
                                   int y,
                                   int w,
                                   int h)
{
    int cursor = y + 10;
    const int bottom = cmui_compact_active() ? 10000 : y + h - 8;
    const uint8_t button_disabled = (uint8_t)(menu->golden_boot_update_allowed == 0U);
    const uint8_t check_allowed = menu->online_update.state == ONLINE_UPDATE_CHECKING ||
                                  config_menu_online_update_check_allowed(menu);
    const char *check_button = "Check for updates";
    if (!check_allowed) {
        check_button = "Check from initial boot menu";
    } else if (menu->online_update.state == ONLINE_UPDATE_CHECKING) {
        check_button = "Checking GitHub... (Enter to cancel)";
    } else if (menu->ethernet_slot1_enabled && menu->online_update.check_wait != ONLINE_UPDATE_WAIT_NONE) {
        if (menu->ethernet_dhcp_pending || menu->online_update.check_wait == ONLINE_UPDATE_WAIT_DHCP) {
            check_button = "Getting IP address (Enter to cancel)";
        } else {
            switch (menu->online_update.check_wait) {
            case ONLINE_UPDATE_WAIT_LINK: check_button = "Waiting for cable (Enter to cancel)"; break;
            case ONLINE_UPDATE_WAIT_IP: check_button = "Waiting for IP address (Enter to cancel)"; break;
            case ONLINE_UPDATE_WAIT_DHCP_RETRY: check_button = "DHCP failed (Enter to retry)"; break;
            default: check_button = "Update check queued (Enter to cancel)"; break;
            }
        }
    } else if (menu->ethernet_slot1_enabled && menu->online_update.check_timeout != ONLINE_UPDATE_WAIT_NONE) {
        check_button = "Check timed out (Enter to retry)";
    }

    cmui_text(fb, x, cursor, "Versions", CMUI_COLOR_ACCENT,
               CMUI_COLOR_BG, CMUI_BODY_SCALE);
    cursor += 38;
    cmui_row(fb, x + 18, cursor, w - 36,
        (uint8_t)(menu->about_credits_active == 0U && menu->item_focus == 0U),
        (uint8_t)(!check_allowed || menu->platform.request_online_update_check == NULL ||
                  menu->ethernet_slot1_enabled == 0U ||
                  config_menu_online_update_busy(menu) != 0U),
        check_button);
    cursor += 42;
    config_menu_draw_online_update_result(fb, menu, x + 18, &cursor, w - 36);
    config_menu_draw_online_update_row(fb, menu, ONLINE_UPDATE_FIRMWARE, x, cursor, w);
    cursor += 42;
    config_menu_draw_online_update_row(fb, menu, ONLINE_UPDATE_MULTITINI, x, cursor, w);
    cursor += 42;
    config_menu_draw_online_update_row(fb, menu, ONLINE_UPDATE_BOOT, x, cursor, w);
    cursor += 42;
    if (menu->golden_boot_file_present != 0U) {
        cmui_row(fb, x + 18, cursor, w - 36,
            (uint8_t)(menu->about_credits_active == 0U && menu->item_focus == 4U), button_disabled,
            "Update Golden Boot... (local BOOT.BIN)");
        cursor += 42;
    }
    cursor += 24;
    if (cmui_compact_active() != 0U) cmui_compact_entry(" ", NULL, 0U, 0U);

    config_menu_draw_about_section(
        fb,
        x,
        &cursor,
        w,
        bottom,
        "Contributors",
        k_about_contributors,
        (uint32_t)(sizeof(k_about_contributors) /
                   sizeof(k_about_contributors[0])));
    config_menu_draw_about_credits(fb, menu, x, cursor, w, bottom);
}

static void config_menu_draw_golden_boot_modal(uint16_t *fb,
                                              const config_menu_t *menu,
                                              const cmui_rect_t *body)
{
    cmui_rect_t panel = {body->x, body->y + 56, body->w, 326};
    const uint8_t busy = menu->golden_boot_update_pending;

    cmui_panel(fb, &panel, CMUI_COLOR_PANEL);
    cmui_text(fb, panel.x + 28, panel.y + 28,
        "Update Golden Boot", CMUI_COLOR_ACCENT,
        CMUI_COLOR_PANEL, CMUI_TITLE_SCALE);
    cmui_text_clipped(fb, panel.x + 28, panel.y + 86, panel.w - 56,
        busy != 0U ? "Checking BOOT.BIN, saving media and updating Golden Boot..." :
        "Update Golden Boot from BOOT.BIN on the SD card and restart?",
        CMUI_COLOR_TEXT, CMUI_COLOR_PANEL, CMUI_BODY_SCALE);
    cmui_text_clipped(fb, panel.x + 28, panel.y + 126, panel.w - 56,
        busy != 0U ? "Keep power on. The system restarts after verification." :
        "Keep power on until the update finishes.",
        CMUI_COLOR_TEXT, CMUI_COLOR_PANEL, CMUI_BODY_SCALE);
    if (busy != 0U) {
        return;
    }
    if (cmui_compact_active() != 0U) {
        cmui_compact_entry("Cancel", NULL,
            (uint8_t)(menu->golden_boot_confirm_update == 0U), 0U);
        cmui_compact_entry("Update and reboot", NULL,
            menu->golden_boot_confirm_update, 0U);
    } else {
        const int gap = 24;
        const int button_w = (panel.w - 56 - gap) / 2;
        cmui_row(fb, panel.x + 28, panel.y + 202, button_w,
            (uint8_t)(menu->golden_boot_confirm_update == 0U), 0U, "Cancel");
        cmui_row(fb, panel.x + 28 + button_w + gap, panel.y + 202,
            button_w, menu->golden_boot_confirm_update, 0U, "Update and reboot");
    }
    cmui_text_clipped(fb, panel.x + 28, panel.y + 264, panel.w - 56,
        "Choose with Left/Right. Enter or USB OK confirms; Back cancels.",
        CMUI_COLOR_MUTED, CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);
}

static void config_menu_draw_online_update_modal(uint16_t *fb,
                                                const config_menu_t *menu,
                                                const cmui_rect_t *body)
{
    cmui_rect_t panel = {body->x, body->y + 56, body->w, 350};
    const uint8_t busy = config_menu_online_update_busy(menu);
    const uint8_t install = menu->online_update_install_pending;
    const uint8_t kind = busy != 0U && menu->online_update_download_pending == 0U &&
        menu->online_update_install_pending == 0U ?
        menu->online_update.kind : menu->online_update_confirm_kind;
    const char *title = kind == ONLINE_UPDATE_BOOT ? "Update boot" :
        kind == ONLINE_UPDATE_MULTITINI ? "Multitini Firmware" : "Appletini Firmware";
    const char *confirm = menu->online_update_confirm_install != 0U ?
        "Install and restart" : "Download, install and restart";
    char line[128];
    cmui_panel(fb, &panel, CMUI_COLOR_PANEL);
    cmui_text(fb, panel.x + 28, panel.y + 28, title,
        CMUI_COLOR_ACCENT, CMUI_COLOR_PANEL, CMUI_TITLE_SCALE);
    if (busy != 0U) {
        (void)snprintf(line, sizeof(line), "%s: %lu / %lu bytes",
            install != 0U ? "Installing" :
            menu->online_update.state == ONLINE_UPDATE_VERIFYING ? "Verifying" : "Downloading",
            (unsigned long)menu->online_update.received,
            (unsigned long)menu->online_update.total);
    } else if (kind == ONLINE_UPDATE_MULTITINI) {
        (void)snprintf(line, sizeof(line), "%s", menu->online_update_confirm_install ?
            "Install verified Multitini firmware and restart?" :
            "Update Multitini firmware and SD files, then restart?");
    } else {
        (void)snprintf(line, sizeof(line), "%s %s and restart?",
            menu->online_update_confirm_install != 0U ? "Install verified" : "Download and install",
            kind == ONLINE_UPDATE_BOOT ? "BOOT.BIN" : "FIRMWARE.BIN");
    }
    cmui_text_clipped(fb, panel.x + 28, panel.y + 86, panel.w - 56,
        line, CMUI_COLOR_TEXT, CMUI_COLOR_PANEL, CMUI_BODY_SCALE);
    cmui_text_clipped(fb, panel.x + 28, panel.y + 126, panel.w - 56,
        install != 0U ? "Keep power on. The system restarts after verification." :
        busy != 0U ? "Back or Enter cancels before installation starts." :
        kind == ONLINE_UPDATE_MULTITINI ? "Replaces core files and keeps your media. Keep power on." :
        "Keep power on during installation. Cancel is selected by default.",
        CMUI_COLOR_TEXT, CMUI_COLOR_PANEL, CMUI_BODY_SCALE);
    if (busy != 0U && install == 0U) {
        (void)snprintf(line, sizeof(line), "Elapsed %lu.%lu s   %lu.%lu KiB/s",
            (unsigned long)(menu->online_update.elapsed_ms / 1000U),
            (unsigned long)((menu->online_update.elapsed_ms / 100U) % 10U),
            (unsigned long)(menu->online_update.bytes_per_second / 1024U),
            (unsigned long)(((menu->online_update.bytes_per_second % 1024U) * 10U) / 1024U));
        cmui_text_clipped(fb, panel.x + 28, panel.y + 164, panel.w - 56,
            line, CMUI_COLOR_TEXT, CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);
    }
    if (busy != 0U && menu->online_update.detail[0] != '\0') {
        cmui_text_clipped(fb, panel.x + 28, panel.y + 196, panel.w - 56,
            menu->online_update.detail, CMUI_COLOR_MUTED, CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);
    }
    if (install != 0U) {
        return;
    }
    if (cmui_compact_active() != 0U) {
        cmui_compact_entry("Cancel", NULL,
            (uint8_t)(busy != 0U || menu->online_update_confirm_update == 0U), 0U);
        if (busy == 0U) {
            cmui_compact_entry(confirm, NULL, menu->online_update_confirm_update, 0U);
        }
    } else {
        const int button_w = (panel.w - 80) / 2;
        cmui_row(fb, panel.x + 28, panel.y + 224, button_w,
            (uint8_t)(busy != 0U || menu->online_update_confirm_update == 0U), 0U, "Cancel");
        if (busy == 0U) {
            cmui_row(fb, panel.x + 52 + button_w, panel.y + 224, button_w,
                menu->online_update_confirm_update, 0U, confirm);
        }
    }
}

/* Max lines the help panel assembles per frame: the largest centralized
 * block plus a couple of runtime-computed status lines, with headroom. */
#define CONFIG_MENU_HELP_MAX_LINES 16U

static void config_menu_draw_help(uint16_t *fb,
                                  const config_menu_t *menu,
                                  const cmui_rect_t *rect)
{
    const char *lines[CONFIG_MENU_HELP_MAX_LINES];
    config_menu_help_block_t base;
    uint32_t help_item;
    uint32_t count = 0U;

    if (menu == NULL || rect == NULL) {
        return;
    }

    /* Static text (tab default, or a per-item override) comes from the
     * centralized table in config_menu_help.c. The ONE//e standard reuses
     * the reset row's focus index while that reset row is hidden. */
    help_item = menu->item_focus;
    if (menu->tab == CONFIG_TAB_TRANSWARP && config_menu_physical_iigs(menu)) {
        help_item = menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_MIRROR ?
                    CONFIG_TRANSWARP_GS_MIRROR_HELP :
                    menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_SPEED ?
                    CONFIG_TRANSWARP_GS_SPEED_HELP :
                    menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_RAM ?
                    CONFIG_TRANSWARP_GS_RAM_HELP : CONFIG_TRANSWARP_GS_ENABLE_HELP;
    }
    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS && config_menu_physical_iigs(menu) &&
        menu->item_focus >= CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM &&
        config_menu_boot_usb_binding_action_for_item(menu->item_focus) >= CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_TOGGLE) {
        help_item = CONFIG_MENU_BOOT_GS_SPEED_HELP_ITEM;
    }
    if (menu->tab == CONFIG_TAB_BOOT_SETTINGS &&
        help_item == CONFIG_MENU_BOOT_ONEE_STANDARD_ITEM &&
        config_menu_onee_fixed_bindings_active(menu) != 0U) {
        help_item = CONFIG_MENU_BOOT_ONEE_STANDARD_HELP_ITEM;
    }
    if (menu->tab == CONFIG_TAB_USB && menu->joystick_page_active) {
        base = config_menu_help_resolve_joystick(menu->joystick_focus);
    } else {
        base = config_menu_help_resolve(menu->tab, help_item);
    }

    switch (menu->tab) {
    case CONFIG_TAB_VIDEO:
        /* Base lines, then a live note when PAL-accurate modes apply. */
        for (uint32_t i = 0U;
             i < base.count && count < CONFIG_MENU_HELP_MAX_LINES; ++i) {
            lines[count++] = base.lines[i];
        }
        if (config_menu_video_pal_accurate_help_visible(menu) != 0U &&
            count < CONFIG_MENU_HELP_MAX_LINES) {
            lines[count++] = "SHR uses its normal renderer in PAL Accurate modes.";
        }
        break;

    case CONFIG_TAB_CLOCK:
        /* base[0], live link-state, then the remaining base lines. */
        if (base.count > 0U) {
            lines[count++] = base.lines[0];
        }
        lines[count++] = (menu->clock_enabled != 0U) ?
            "Current state: no-slot clock link active." :
            "Current state: no-slot clock link disabled.";
        for (uint32_t i = 1U;
             i < base.count && count < CONFIG_MENU_HELP_MAX_LINES; ++i) {
            lines[count++] = base.lines[i];
        }
        break;

    default:
        /* Every other tab: show the resolved block verbatim. Per-item
         * overrides are already applied by resolve(). */
        for (uint32_t i = 0U;
             i < base.count && count < CONFIG_MENU_HELP_MAX_LINES; ++i) {
            lines[count++] = base.lines[i];
        }
        break;
    }

    cmui_help_panel(fb, rect, "Help", lines, count);
}

static void config_menu_blit_scaled_bgra(uint16_t *fb,
                                         int dst_x,
                                         int dst_y,
                                         int dst_w,
                                         int dst_h,
                                         const uint32_t *src,
                                         unsigned src_w,
                                         unsigned src_h)
{
    if (fb == NULL || src == NULL || dst_w <= 0 || dst_h <= 0 ||
        src_w == 0U || src_h == 0U) {
        return;
    }

    for (int y = 0; y < dst_h; ++y) {
        const int out_y = dst_y + y;
        const uint32_t sy = (uint32_t)(((uint64_t)(uint32_t)y * src_h) /
                                      (uint32_t)dst_h);

        if (out_y < 0 || out_y >= FB16_HEIGHT) {
            continue;
        }
        for (int x = 0; x < dst_w; ++x) {
            const int out_x = dst_x + x;
            const uint32_t sx = (uint32_t)(((uint64_t)(uint32_t)x * src_w) /
                                          (uint32_t)dst_w);

            if (out_x < 0 || out_x >= FB16_WIDTH) {
                continue;
            }
            fb[((size_t)out_y * FB16_WIDTH) + (size_t)out_x] =
                fb16_from_bgra32(src[((size_t)sy * src_w) + sx]);
        }
    }
}

static void config_menu_fit_image_rect(unsigned src_w,
                                       unsigned src_h,
                                       int max_w,
                                       int max_h,
                                       int *out_w,
                                       int *out_h)
{
    int dst_w;
    int dst_h;

    if (out_w == NULL || out_h == NULL ||
        src_w == 0U || src_h == 0U || max_w <= 0 || max_h <= 0) {
        if (out_w != NULL) {
            *out_w = 0;
        }
        if (out_h != NULL) {
            *out_h = 0;
        }
        return;
    }

    dst_w = max_w;
    dst_h = (int)(((uint64_t)src_h * (uint64_t)(uint32_t)dst_w) /
                  (uint64_t)src_w);
    if (dst_h > max_h) {
        dst_h = max_h;
        dst_w = (int)(((uint64_t)src_w * (uint64_t)(uint32_t)dst_h) /
                      (uint64_t)src_h);
    }
    if (dst_w <= 0) {
        dst_w = 1;
    }
    if (dst_h <= 0) {
        dst_h = 1;
    }

    *out_w = dst_w;
    *out_h = dst_h;
}

static void config_menu_draw_browser_preview(uint16_t *fb,
                                             const config_menu_t *menu,
                                             int x,
                                             int y,
                                             int w,
                                             int h)
{
    config_browser_entry_t entry;
    const uint8_t has_entry =
        (uint8_t)(config_menu_browser_get_entry(menu, menu->browser_selected, &entry) == FR_OK);
    const uint8_t selected_file =
        (uint8_t)(has_entry != 0U && entry.type == CONFIG_BROWSER_ENTRY_FILE);
    const uint8_t loaded =
        (uint8_t)(selected_file != 0U &&
                  g_browser_preview_cache.loaded != 0U &&
                  strcmp(g_browser_preview_cache.path, entry.path) == 0);
    const int image_x = x + CONFIG_BROWSER_PROFILE_PREVIEW_PAD_X;
    const int image_y = y + CONFIG_BROWSER_PROFILE_PREVIEW_TITLE_H;
    const int image_w = w - (2 * CONFIG_BROWSER_PROFILE_PREVIEW_PAD_X);
    const int image_h = h - CONFIG_BROWSER_PROFILE_PREVIEW_TITLE_H - 2;

    fb16_fill_rect(fb, x, y, w, h, CMUI_COLOR_PANEL_2);
    fb16_rect(fb, x, y, w, h, CMUI_COLOR_BORDER_SOFT);
    cmui_text(fb, x + 16, y + 14, "Preview", CMUI_COLOR_WARN,
              CMUI_COLOR_PANEL_2, CMUI_BODY_SCALE);

    if (selected_file == 0U) {
        cmui_text(fb, x + 16, image_y + 24, "Select PNG",
                  CMUI_COLOR_DIM, CMUI_COLOR_PANEL_2, CMUI_BODY_SCALE);
        return;
    }
    if (loaded == 0U || g_browser_preview_cache.valid == 0U ||
        g_browser_preview_cache.pixels == NULL) {
        cmui_text(fb, x + 16, image_y + 24, "No preview",
                  CMUI_COLOR_DIM, CMUI_COLOR_PANEL_2, CMUI_BODY_SCALE);
        return;
    }

    {
        const int image_fb_x = image_x;
        const int image_fb_y = image_y;
        const int image_fb_w = image_w;
        const int image_fb_h = image_h;
        int dst_w;
        int dst_h;
        int dst_x;
        int dst_y;

        config_menu_fit_image_rect(g_browser_preview_cache.w,
                                   g_browser_preview_cache.h,
                                   image_fb_w,
                                   image_fb_h,
                                   &dst_w,
                                   &dst_h);
        dst_x = image_fb_x + ((image_fb_w - dst_w) / 2);
        dst_y = image_fb_y + ((image_fb_h - dst_h) / 2);

        fb16_fill_rect(fb, image_fb_x, image_fb_y, image_fb_w, image_fb_h,
                       FB16_RGB(0x08, 0x0A, 0x0D));
        config_menu_blit_scaled_bgra(fb,
                                     dst_x,
                                     dst_y,
                                     dst_w,
                                     dst_h,
                                     g_browser_preview_cache.pixels,
                                     g_browser_preview_cache.w,
                                     g_browser_preview_cache.h);
    }
}

static void config_menu_draw_browser(uint16_t *fb,
                                     const config_menu_t *menu,
                                     int x,
                                     int y,
                                     int w)
{
    const uint8_t show_preview =
        (uint8_t)(menu != NULL &&
                  (menu->browser_target == CONFIG_BROWSER_TARGET_PROFILE_IMAGE ||
                   menu->browser_target == CONFIG_BROWSER_TARGET_PRINTOUT));
    const int box_y = y;
    const int box_bottom = CMUI_SCREEN_H - CMUI_MARGIN_Y - CMUI_FOOTER_H - 24;
    const int box_h = box_bottom - box_y;
    const int row_y = y + CONFIG_BROWSER_HEADER_H;
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;
    const uint16_t visible_rows = config_menu_browser_visible_rows(menu);
    const uint16_t first_row = config_menu_browser_first_row(menu);
    const int preview_w = show_preview ? 360 : 0;
    const int preview_gap = show_preview ? 24 : 0;
    const int preview_h = show_preview ? 320 : 0;
    const int list_w = w - preview_w - preview_gap;
    char line[180];

    if (menu == NULL || menu->browser_active == 0U) {
        return;
    }

    fb16_fill_rect(fb, x - 20, y - 18, w + 40, box_h + 36,
                   CMUI_COLOR_PANEL);
    fb16_rect(fb, x - 20, y - 18, w + 40, box_h + 36,
              CMUI_COLOR_BORDER);
    cmui_text(fb, x, y + 10, config_menu_browser_title(menu->browser_target),
              CMUI_COLOR_WARN, CMUI_COLOR_PANEL, CMUI_TITLE_SCALE);
    cmui_text_clipped(fb, x, y + 58, w - 300, menu->browser_dir,
                      CMUI_COLOR_MUTED, CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);

    (void)snprintf(line,
                   sizeof(line),
                   "Items %u-%u/%u",
                   (unsigned)((menu->browser_count == 0U) ? 0U : (first_row + 1U)),
                   (unsigned)(((uint32_t)first_row + visible_rows < menu->browser_count) ?
                              first_row + visible_rows : menu->browser_count),
                   (unsigned)menu->browser_count);
    cmui_text_clipped(fb, x + w - 280, y + 24, 270, line,
                      CMUI_COLOR_TEXT, CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);

    if (menu->browser_more && menu->browser_long_path) {
        cmui_text(fb, x + w - 510, y + 24, "PATH TOO LONG",
                  CMUI_COLOR_WARN, CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);
    }
    if (menu->browser_more || menu->browser_long_path) {
        (void)snprintf(line, sizeof(line), "+%lu MORE", (unsigned long)menu->browser_more);
        cmui_text(fb, x + w - 280, y + 58, menu->browser_more ? line : "PATH TOO LONG",
                  CMUI_COLOR_WARN, CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);
    }

    for (uint16_t row = 0U; row < visible_rows; ++row) {
        const uint16_t index = (uint16_t)(first_row + row);
        config_browser_entry_t entry;
        uint8_t focused;
        uint8_t dimmed;
        uint32_t color;

        if (index >= menu->browser_count) {
            break;
        }
        if (config_menu_browser_get_entry(menu, index, &entry) != FR_OK) {
            break;
        }

        if (entry.type == CONFIG_BROWSER_ENTRY_DIR) {
            (void)snprintf(line, sizeof(line), "[DIR] %.128s", entry.name);
        } else if (entry.type == CONFIG_BROWSER_ENTRY_PARENT) {
            (void)snprintf(line, sizeof(line), "%.128s", entry.name);
        } else {
            (void)snprintf(line, sizeof(line), "%.128s", entry.name);
        }
        focused = (uint8_t)(index == menu->browser_selected);
        dimmed = config_menu_browser_entry_is_disabled(menu, &entry);
        if (entry.type == CONFIG_BROWSER_ENTRY_TEXT) {
            /* Two blank character cells align with Disk II's lock column. */
            if (config_menu_browser_is_disk2_target(menu->browser_target) != 0U) {
                (void)snprintf(line, sizeof(line), "  %.128s", entry.name);
            }
            cmui_row_colored(fb, x, row_y + ((int)row * row_h), list_w,
                             focused, dimmed, line, CMUI_COLOR_DOCUMENT);
            continue;
        }
        color = (entry.type == CONFIG_BROWSER_ENTRY_EMPTY) ? HGR_ORANGE :
                ((entry.type == CONFIG_BROWSER_ENTRY_CLOSE) ? HGR_GREEN : HGR_WHITE);
        hgr_draw_item_with_lock_ex(
            fb,
            x,
            row_y + ((int)row * row_h),
            list_w,
            focused,
            line,
            color,
            (uint8_t)(config_menu_browser_is_disk2_target(menu->browser_target) != 0U &&
                      (entry.type == CONFIG_BROWSER_ENTRY_FILE ||
                       entry.type == CONFIG_BROWSER_ENTRY_FILTERED)),
            entry.read_only,
            dimmed);
    }

    if (show_preview != 0U && cmui_compact_active() == 0U) {
        config_menu_draw_browser_preview(fb,
                                         menu,
                                         x + list_w + preview_gap,
                                         row_y,
                                         preview_w,
                                         preview_h);
    }
}

#ifdef APPLETINI_HTTP_SERVICE
static void config_menu_draw_cogs(uint16_t *fb, const config_menu_t *menu,
                                 const cmui_rect_t *body)
{
    const cogs_service_status_t *status = cogs_service_status();
    const cogs_catalog_page_t *page = cogs_service_page();
    const int x = body->x + 18;
    const int w = body->w - 36;
    const int list_y = body->y + 48;
    const unsigned selected = menu->cogs_selected < page->count ?
        menu->cogs_selected : 0U;
    const char *detail = status->detail;
    char line[160];

    if (cmui_compact_active()) {
        cmui_compact_use_dense_rows();
    }
    cmui_panel(fb, body, CMUI_COLOR_PANEL);
    cmui_text(fb, x, body->y + 8, "CoGS games",
              CMUI_COLOR_TEXT, CMUI_COLOR_PANEL, CMUI_TITLE_SCALE);
    if (status->state == COGS_SAVED) {
        detail = "";
    } else if (status->state == COGS_DOWNLOADING && status->total != 0U) {
        if (status->bytes_per_second >= 1024U) {
            (void)snprintf(line, sizeof(line), "Downloading %lu / %lu bytes at %lu KiB/s",
                           (unsigned long)status->received, (unsigned long)status->total,
                           (unsigned long)(status->bytes_per_second / 1024U));
        } else {
            (void)snprintf(line, sizeof(line), "Downloading %lu / %lu bytes",
                           (unsigned long)status->received, (unsigned long)status->total);
        }
        detail = line;
    } else if (detail[0] == '\0') {
        if (status->state == COGS_LOADING) detail = "Loading games";
        else if (status->state == COGS_DOWNLOADING) detail = "Downloading disk image";
        else if (status->state == COGS_FAILED) detail = "Request failed";
        else if (page->count == 0U) detail = "No compatible games on this page";
    }
    cmui_text_clipped(fb, x, body->y + 28, w, detail,
                      status->state == COGS_FAILED ? CMUI_COLOR_WARN : CMUI_COLOR_TEXT,
                      CMUI_COLOR_PANEL, CMUI_SMALL_SCALE);

    if (status->state == COGS_LOADING || status->state == COGS_DOWNLOADING) {
        return;
    }
    for (unsigned index = 0; index < page->count; ++index) {
        cmui_row(fb, x, list_y + (int)index * CMUI_ROW_H, w,
                 (uint8_t)(index == selected), 0U, page->entries[index].title);
    }
}
#endif

static void config_menu_draw_usb0_sd_remote_modal(const config_menu_t *menu, uint16_t *fb,
                                                  const cmui_rect_t *body,
                                                  uint8_t usb_owned)
{
    const char *lines[] = {
        "USB0 is exposing the SD card to the host computer.",
        "Appletini is servicing the USB mass-storage bridge only.",
        "Eject the disk on the host before exiting this mode."
    };
    char drive_name[96];
    const char *title = "SD Card Remote Mounting";
    if (menu->disk_fault) {
        const char *path = menu->platform.disk2_path(menu->fault_drive);
        snprintf(drive_name, sizeof(drive_name), "Disk II drive %u   %s",
                 menu->fault_drive + 1U, config_menu_basename(path));
        title = drive_name;
        lines[0] = menu->disk_fault == DISK2_FAULT_DDR ?
            "DDR write failed. Both drives wait for discard." :
            menu->disk_fault == DISK2_FAULT_LAYOUT ?
            "Cannot save this track layout. The drive is protected." :
            "SD write failed. Insert the original card to retry.";
        lines[1] = "Discard loses the unsaved track. Any WOZ redo file stays.";
        lines[2] = "Use Left/Right, then OK. Back cancels.";
    } else if (menu->usb_handover_waiting) {
        lines[0] = "Waiting for local writes before attaching USB0.";
        lines[1] = "For a disk error, cancel and select the drive in Slot 6.";
        lines[2] = "USB0 is still detached.";
    } else if (menu->usb_save_failed) {
        title = "USB0 write failure";
        lines[0] = "USB0 detached. Reinsert the original SD card to retry.";
        lines[1] = "Discard loses writes already accepted from the host.";
        lines[2] = "This can corrupt the filesystem. Left/Right, then OK.";
    }
    cmui_rect_t panel;

    if (fb == NULL || body == NULL) {
        return;
    }

    panel.x = body->x;
    panel.y = body->y + 56;
    panel.w = body->w;
    panel.h = 280;
    cmui_panel(fb, &panel, CMUI_COLOR_PANEL);
    cmui_text(fb,
              panel.x + 28,
              panel.y + 28,
              title,
              CMUI_COLOR_WARN,
              CMUI_COLOR_PANEL,
              CMUI_TITLE_SCALE);
    for (uint32_t i = 0U; i < (sizeof(lines) / sizeof(lines[0])); ++i) {
        cmui_text_clipped(fb,
                          panel.x + 28,
                          panel.y + 88 + ((int)i * 38),
                          panel.w - 56,
                          lines[i],
                          CMUI_COLOR_TEXT,
                          CMUI_COLOR_PANEL,
                          CMUI_BODY_SCALE);
    }
    const char *keysRespond = (usb_owned != 0U) ? "Press USB OK, BACK or MENU to detach USB0." :
        "Press Enter, Esc, Back, or Menu to detach USB0.";
    if (menu->usb_handover_waiting) keysRespond = "Press Back to cancel";
    if (menu->usb_save_failed || menu->disk_fault) {
        if (menu->discard_confirm) {
            keysRespond = menu->discard_selected ? " Cancel   [Confirm discard]" :
                                                   "[Cancel]   Confirm discard";
        } else if (menu->disk_fault && menu->disk_fault != DISK2_FAULT_SD) {
            keysRespond = menu->discard_selected ? " Cancel   [Discard...]" :
                                                   "[Cancel]   Discard...";
        } else {
            keysRespond = menu->discard_selected ? " Retry    [Discard...]" :
                                                      "[Retry]    Discard...";
        }
    }
    cmui_text_clipped(fb,
                        panel.x + 28,
                        panel.y + 88 + ((int)(sizeof(lines) / sizeof(lines[0])) * 38),
                        panel.w - 56,
                        keysRespond,
                        CMUI_COLOR_ACCENT,
                        CMUI_COLOR_PANEL,
                        CMUI_BODY_SCALE);
    }

static void config_menu_draw_ethernet_ftp_sd_modal(uint16_t *fb,
                                                    const cmui_rect_t *body,
                                                    uint8_t usb_owned)
{
    static const char * const lines[] = {
        "Ethernet is sharing the SD card by anonymous read/write FTP.",
        "Only the control client on the configured local subnet may connect.",
        "FTP is not encrypted; use this mode only on a trusted network."
    };
    const char *keys_respond;
    cmui_rect_t panel;

    if (fb == NULL || body == NULL) {
        return;
    }

    panel.x = body->x;
    panel.y = body->y + 56;
    panel.w = body->w;
    panel.h = 280;
    cmui_panel(fb, &panel, CMUI_COLOR_PANEL);
    cmui_text(fb,
              panel.x + 28,
              panel.y + 28,
              "SD Card FTP Sharing",
              CMUI_COLOR_WARN,
              CMUI_COLOR_PANEL,
              CMUI_TITLE_SCALE);
    for (uint32_t i = 0U; i < (sizeof(lines) / sizeof(lines[0])); ++i) {
        cmui_text_clipped(fb,
                          panel.x + 28,
                          panel.y + 88 + ((int)i * 38),
                          panel.w - 56,
                          lines[i],
                          CMUI_COLOR_TEXT,
                          CMUI_COLOR_PANEL,
                          CMUI_BODY_SCALE);
    }
    keys_respond = (usb_owned != 0U) ?
        "Press USB OK, BACK or MENU to stop FTP sharing." :
        "Press Enter, Esc, Back, or Menu to stop FTP sharing.";
    cmui_text_clipped(fb,
                      panel.x + 28,
                      panel.y + 88 +
                          ((int)(sizeof(lines) / sizeof(lines[0])) * 38),
                      panel.w - 56,
                      keys_respond,
                      CMUI_COLOR_ACCENT,
                      CMUI_COLOR_PANEL,
                      CMUI_BODY_SCALE);
}

static void config_menu_draw_page(uint16_t *fb, const config_menu_t *menu,
                                  int x, int y, int w, int h)
{
    int help_h;
    cmui_rect_t help;
    int content_h;

    if (menu == NULL) {
        return;
    }
    help_h = (h > (CONFIG_MENU_HELP_H + 160)) ?
        CONFIG_MENU_HELP_H : (h / 3);
    if (menu->tab == CONFIG_TAB_VIDEO && h < 810 && help_h > 190) {
        help_h = 190;
    }
    help.x = x;
    help.y = y + h - help_h;
    help.w = w;
    help.h = help_h;
    content_h = (menu->tab == CONFIG_TAB_ABOUT) ?
        h : (h - help_h - CONFIG_MENU_HELP_GAP);
    if (content_h < 0) {
        content_h = 0;
    }

    switch (menu->tab) {
    case CONFIG_TAB_BOOT_SETTINGS:
        config_menu_draw_boot_settings(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_PROFILES:
        config_menu_profiles_draw(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_VIDEO:
        config_menu_draw_video(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_SMARTPORT:
        config_menu_draw_smartport(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_DISK2:
        config_menu_draw_disk2(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_MOUSE:
        config_menu_draw_mouse(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_MOCKINGBOARD:
        config_menu_phasor_draw(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_ETHERNET:
        config_menu_draw_ethernet(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_APPLICARD:
        config_menu_draw_applicard(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_TRANSWARP:
        config_menu_draw_transwarp(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_CLOCK:
        config_menu_draw_clock(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_RAM:
        config_menu_draw_ram(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_USB:
        config_menu_draw_usb(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_PRINTING:
        config_menu_draw_printing(fb, menu, x, y, w);
        break;
    case CONFIG_TAB_ABOUT:
        config_menu_draw_about(fb, menu, x, y, w, content_h);
        break;
    default:
        break;
    }

    if (menu->tab != CONFIG_TAB_ABOUT) {
        config_menu_draw_help(fb, menu, &help);
    }
}

uint8_t config_menu_output_mode(const config_menu_t *menu)
{
    return (menu != NULL) ? display_mode_clamp(menu->output_mode) :
        DISPLAY_MODE_DEFAULT;
}

uint8_t config_menu_size_multiplier(const config_menu_t *menu)
{
    return (menu != NULL) ? display_size_multiplier_clamp(menu->size_multiplier) : 0U;
}

void config_menu_draw(uint16_t *fb, const config_menu_t *menu, uint8_t usb_owned)
{
    cmui_rect_t nav;
    cmui_rect_t body;
    cmui_rect_t footer;
    const char *input_hint = NULL;
#ifdef APPLETINI_HTTP_SERVICE
    char cogs_input_hint[128];
#endif

    if (!config_menu_is_active(menu)) {
        return;
    }
    const char *footer_status = menu->status;
    uint8_t footer_warning = menu->status_warning;
    char unsaved[CONFIG_MENU_STATUS_LEN];
    if (menu->session_only) {
        (void)snprintf(unsaved, sizeof(unsaved), "UNSAVED - %.84s", menu->status);
        footer_status = unsaved;
        footer_warning = 1U;
    }

    cmui_set_update_badge((uint8_t)(menu->online_update.available_mask != 0U));
    if (menu->profile_name_editor_active || menu->printout_editor_active) {
        const uint8_t virtual_keyboard = menu->profile_name_editor_active ?
            menu->profile_name_editor_virtual : menu->printout_editor_virtual;
        input_hint = virtual_keyboard ?
            "D-pad: Move | A: Select | B: Delete | Y/Triangle: Hide keyboard" :
            "Type name | Enter: Save | Esc: Cancel | Y/Triangle: Keyboard";
    }
#ifdef APPLETINI_HTTP_SERVICE
    if (config_menu_cogs_active(menu) != 0U) {
        const cogs_service_status_t *status = cogs_service_status();
        const uint8_t state = status->state;
        const cogs_catalog_page_t *page = cogs_service_page();
        if (state == COGS_SAVED) {
            footer_status = status->detail;
            footer_warning = 0U;
        }
        if (state == COGS_LOADING || state == COGS_DOWNLOADING) {
            input_hint = usb_owned ? "B: Cancel" : "Esc: Cancel";
        } else if (page->count == 0U) {
            if (state == COGS_FAILED) {
                input_hint = usb_owned ? "A: Retry | B: Back" : "Enter: Retry | Esc: Back";
            } else {
                input_hint = usb_owned ? "B: Back" : "Esc: Back";
            }
        } else if (page->pages <= 1U) {
            input_hint = usb_owned ?
                "Up/Down: Select | A: Download | B: Back" :
                "Up/Down: Select | Enter: Download | Esc: Back";
        } else {
            input_hint = usb_owned ?
                "Up/Down: Select | Left/Right: Page | A: Download | B: Back" :
                "Up/Down: Select | Left/Right: Page | Enter: Download | Esc: Back";
        }
        if (status->page != 0U && page->pages != 0U && state != COGS_LOADING) {
            (void)snprintf(cogs_input_hint, sizeof(cogs_input_hint), "Page %u of %u | %s",
                           (unsigned)status->page, (unsigned)page->pages, input_hint);
            input_hint = cogs_input_hint;
        }
    }
#endif
    if (input_hint == NULL && menu->tab == CONFIG_TAB_ABOUT && menu->about_credits_active != 0U &&
        menu->online_update_confirm == 0U && config_menu_online_update_busy(menu) == 0U &&
        menu->golden_boot_update_confirm == 0U && menu->golden_boot_update_pending == 0U &&
        menu->usb0_sd_remote_active == 0U && menu->ethernet_ftp_sd_remote_active == 0U &&
        menu->browser_active == 0U && config_menu_text_reader_active() == 0U) {
        input_hint = "Credits: Up/Down scroll | PgUp/PgDn page | Enter/Back return";
    }

    const uint8_t compact = FB16_WIDTH < 1680 || FB16_HEIGHT < 1000;
    const char *labels[CONFIG_TAB_COUNT];
    const char *title = config_menu_tab_labels(labels, menu->tab, compact,
                                               config_menu_physical_iigs(menu));
    if (compact) {
        const cmui_rect_t logical_body = {0, 0, 1480, 812};
        cmui_compact_begin();
        if (menu->online_update_confirm != 0U || config_menu_online_update_busy(menu) != 0U) {
            config_menu_draw_online_update_modal(fb, menu, &logical_body);
        } else if (menu->golden_boot_update_confirm != 0U ||
            menu->golden_boot_update_pending != 0U) {
            config_menu_draw_golden_boot_modal(fb, menu, &logical_body);
        } else if (menu->ethernet_ftp_sd_remote_active != 0U) {
            config_menu_draw_ethernet_ftp_sd_modal(fb, &logical_body, usb_owned);
        } else if (menu->usb0_sd_remote_active || menu->disk_fault) {
            config_menu_draw_usb0_sd_remote_modal(menu, fb, &logical_body, usb_owned);
#ifdef APPLETINI_HTTP_SERVICE
        } else if (config_menu_cogs_active(menu) != 0U) {
            config_menu_draw_cogs(fb, menu, &logical_body);
#endif
        } else if (config_menu_text_reader_active() != 0U) {
            config_menu_text_reader_draw(fb, &logical_body);
        } else if (menu->printout_action_active || menu->printout_editor_active ||
                   menu->printout_delete_confirm_active) {
            config_menu_printing_draw_overlays(fb, menu, 0, 0, logical_body.w);
        } else if (menu->browser_active != 0U) {
            config_menu_draw_browser(fb, menu, 0, 0, logical_body.w);
        } else {
            config_menu_draw_page(fb, menu, 0, 0, logical_body.w, logical_body.h);
        }
        cmui_compact_finish(fb, title, labels, CONFIG_TAB_COUNT,
                            menu->tab, footer_status, footer_warning,
                            usb_owned,
                            (uint8_t)(boot_menu_service_machine_mode() ==
                                      CARD_MACHINE_MODE_IIPLUS), input_hint);
        return;
    }

    cmui_screen_rects(&nav, &body, &footer);
    cmui_clear(fb);
    cmui_header(fb,
                "Appletini",
                APPLETINI_FIRMWARE_IMAGE_VERSION_FULL,
                usb_owned);
    fb16_fill_rect(fb,
                   nav.x + nav.w + (CMUI_NAV_GAP / 2),
                   nav.y,
                   1,
                   nav.h,
                   CMUI_COLOR_BORDER_SOFT);

    if (menu->online_update_confirm != 0U || config_menu_online_update_busy(menu) != 0U) {
        config_menu_draw_online_update_modal(fb, menu, &body);
    } else if (menu->golden_boot_update_confirm != 0U ||
        menu->golden_boot_update_pending != 0U) {
        config_menu_draw_golden_boot_modal(fb, menu, &body);
    } else if (menu->ethernet_ftp_sd_remote_active != 0U) {
        config_menu_draw_ethernet_ftp_sd_modal(fb, &body, usb_owned);
    } else if (menu->usb0_sd_remote_active || menu->disk_fault) {
        config_menu_draw_usb0_sd_remote_modal(menu, fb, &body, usb_owned);
#ifdef APPLETINI_HTTP_SERVICE
    } else if (config_menu_cogs_active(menu) != 0U) {
        config_menu_draw_cogs(fb, menu, &body);
#endif
    } else {
        config_menu_draw_tabs(fb, menu, nav.x, nav.y, nav.w, labels);
        config_menu_draw_page(fb, menu, body.x, body.y, body.w, body.h);
    }
    cmui_footer(fb,
                &footer,
                footer_status,
                footer_warning,
                usb_owned,
                (uint8_t)(boot_menu_service_machine_mode() ==
                          CARD_MACHINE_MODE_IIPLUS), input_hint);
    if (menu->usb0_sd_remote_active == 0U &&
        menu->ethernet_ftp_sd_remote_active == 0U &&
        config_menu_cogs_active(menu) == 0U &&
        menu->golden_boot_update_confirm == 0U &&
        menu->golden_boot_update_pending == 0U &&
        menu->online_update_confirm == 0U && config_menu_online_update_busy(menu) == 0U) {
        config_menu_draw_browser(fb, menu, body.x, body.y - 4, body.w);
        /* Printout rename editor / delete confirm draw over the browser. */
        config_menu_printing_draw_overlays(fb, menu, body.x, body.y, body.w);
        config_menu_text_reader_draw(fb, &body);
    }
}
