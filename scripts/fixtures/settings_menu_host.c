/* Test the settings menu and snapshot filters on both hosts with mock I/O. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config_menu.h"
#include "video_filter_config.h"
#include "video_glow.h"
#include "boot_menu_service.h"

static uint32_t host_control, g_gs_options;
static unsigned writes, saves, profile_saves, refreshes;
static uint8_t host_mode = CARD_MACHINE_MODE_IIGS, g_machine_identity_fault, usb_ready, mouse_speed;
static uint32_t g_iigs_slot_map = 0x848001f6U;
static uint8_t pal;
static unsigned video_item, speed_changes;
static vtw_cpu_t applied_cpu;
static vtw_speed_t applied_speed;
static void apply_speed(void *ctx, vtw_cpu_t cpu, vtw_speed_t speed, uint8_t force)
{
    assert(!ctx && force);
    applied_cpu = cpu;
    applied_speed = speed;
    ++speed_changes;
}
static uint8_t is_pal(void *ctx) { assert(!ctx); return pal; }
uint8_t boot_menu_service_machine_mode(void) { return host_mode; }
static uint8_t g_video_blur_shadow, g_video_glow_shadow, rendered_glow;
static config_menu_t *g_config_menu_state;
static void compositor_set_video_blur(uint8_t blur) { assert(blur == g_video_blur_shadow); }
static void compositor_set_video_glow(uint8_t glow) { rendered_glow = glow; }
static void set_mouse_speed(void *ctx, uint8_t speed) { assert(!ctx); mouse_speed = speed; }
void usb_hid_service_get_status(usb_hid_service_status_t *s) { s->ready = usb_ready; }
static const char *config_menu_video_blur_config(uint8_t strength);
static const char *config_menu_video_glow_config(uint8_t strength);
static const char *config_menu_video_mono_color_config(uint8_t color);
static const char *config_menu_video_color_mode_config(uint8_t mode);
static const char *config_menu_video_dot_bleed_config(uint8_t level);
static void compositor_request_full_refresh(void) { ++refreshes; }
static void config_menu_save_active_profile_if_selected(config_menu_t *m, uint8_t path_changed)
{
    assert(m && !path_changed);
    ++profile_saves;
}
#define apple_video_iigs_border_color_clamp(x) ((x) & 15U)
static uint8_t g_gs_boot_rom_installed = 1, accept_write = 1, save_result = CONFIG_SAVED;
#define REG_READ(addr) host_control
#define REG_WRITE(addr, val) do { \
    ++writes; \
    if (accept_write) host_control = (host_control & ~0xff59U) | ((val) & 0xff59U); \
} while (0)

#define CONFIG_BOOT_DEVICE_DISK2 1
#define CONFIG_BOOT_HANDOFF_SMARTPORT 1
#define CONFIG_BOOT_HANDOFF_DISK2 2
#define config_menu_boot_timeout_ticks(mode) 0
#define config_menu_apply_video_control(menu, item) do { \
    video_item = (item); \
    if ((item) == CONFIG_VIDEO_ITEM_BLUR) video_blur_set((menu)->video_blur_strength); \
    else if ((item) == CONFIG_VIDEO_ITEM_GLOW) video_glow_set((menu)->video_glow_strength); \
} while (0)
#define config_menu_apply_disk2_sound(menu) abort()
#define config_menu_phasor_apply(menu) abort()
#define config_menu_slot2_player_count(card) 2
uint32_t boot_menu_service_iigs_slot_map(void)
{
    assert(host_mode == CARD_MACHINE_MODE_IIGS);
    return g_iigs_slot_map;
}
uint8_t config_menu_save_settings(config_menu_t *menu)
{
    ++saves;
    strcpy(menu->status, "SD unavailable");
    return save_result;
}

static int config_menu_build_settings(config_menu_t *m, int global, char *file)
{
    assert(global);
    return sprintf(file, "vtw.enabled=%s\nvtw.iigs.local_ram=14\n"
                   "smartport.disk.1.path=hidden\nethernet.ip=hidden\n"
                   "vtw.iigs.speed=%u\nvtw.iigs.video_mirror=%s\n"
                   "video.blur=%s\nvideo.glow=%s\nmouse.sensitivity=%u\n"
                   "video.border.enabled=%s\nvideo.border.outside=%s\n"
                   "video.bezel.visible=%s\nvideo.debug.overlay=%s\n"
                   "video.output=%s\nvideo.mono.color=%s\nvideo.color.mode=%s\n"
                   "video.video7.monochrome=%s\nvideo.dhgr.col140m=%s\nvideo.dot.bleed=%s\n"
                   "vtw.cpu=%s\nvtw.turbo.enabled=%s\nvtw.speed.mode=hidden\nvtw.pace.divider=hidden\n",
                   m->vtw_enabled ? "ON" : "OFF",
                   m->vtw_iigs_speed, m->vtw_iigs_video_mirror ? "ON" : "OFF",
                   config_menu_video_blur_config(m->video_blur_strength),
                   config_menu_video_glow_config(m->video_glow_strength), (unsigned)m->mouse_sensitivity,
                   m->border_enabled ? "ON" : "OFF", m->border_flood ? "FLOOD" : "BEZEL",
                   m->show_bezel ? "ON" : "OFF", m->show_debugging ? "ON" : "OFF",
                   m->video_output_mono ? "MONOCHROME" : "COLOR",
                   config_menu_video_mono_color_config(m->video_mono_color),
                   config_menu_video_color_mode_config(m->video_color_mode),
                   m->video7_auto_mono_enabled ? "ON" : "OFF", m->dhgr_col140m_enabled ? "ON" : "OFF",
                   config_menu_video_dot_bleed_config(m->video_dot_bleed),
                   vtw_cpu_name(m->vtw_cpu), m->vtw_turbo_enabled ? "ON" : "OFF");
}

/* PRODUCTION */

static config_menu_t menu;
static settings_reply_t reply;
static int change(const char *key, const char *value)
{
    memset(&reply, 0, sizeof(reply));
    return ui_remote_settings(&menu, SETTINGS_SET, key, value, &reply);
}

static void test_host_dispatch(void)
{
    /* Boot ROM IDs: II/II+, //e, enhanced //e, IIgs. Exercise the queue
     * and the menu together. A SET must wait for the frontend poll. */
    uint8_t buf[512];
    uint8_t set[] = "\x02\x02\x01\x00" "video.blur=MEDIUM";
    menu.onee_mode_state = CONFIG_MENU_ONEE_MODE_OFF;
    save_result = CONFIG_SAVED;
    for (uint8_t id = 1; id <= 4; ++id) {
        host_mode = machine_mode_from_id(id);
        settings_api_reset();
        unsigned before = saves;
        menu.video_blur_strength = 0;
        assert(settings_api_control(set, sizeof(set) - 1) == 0);
        assert(settings_api_status(buf) == 128 && buf[15] == 1);
        assert(saves == before && !menu.video_blur_strength);
        settings_api_poll(1, 0, ui_remote_settings, &menu);
        assert(settings_api_status(buf) > 128 && buf[15] == 2 && buf[5] == SETTINGS_OK);
        assert(buf[96] == 1 && buf[100] == (id == 4));
        assert(menu.video_blur_strength == APPLETINI_VIDEO_BLUR_MEDIUM && saves == before + 1);
    }
    host_mode = machine_mode_from_id(1);
    assert(change("video.color.mode", "RGB") == SETTINGS_OK);
    assert(change("vtw.speed", "3") == SETTINGS_OK && applied_cpu == VTW_CPU_65C02);
    g_machine_identity_fault = 1;
    assert(change("video.output", "COLOR") == SETTINGS_LOCKED);
}

int main(void)
{
    const char *speed = "vtw.iigs.speed", *mirror = "vtw.iigs.video_mirror";
    /* Live keyboard override 44.4 MHz, saved 33 MHz. */
    menu.vtw_iigs_speed = 6;
    menu.vtw_iigs_ram = GS_RAM_14MB;
    menu.vtw_enabled = 1;
    host_control = 0x47000377U;
    g_gs_options = 0x450;
    assert(config_menu_remote(&menu, SETTINGS_READ, NULL, NULL, &reply) == SETTINGS_OK);
    assert(reply.slots_valid && reply.slots == 0xf6 && reply.live_speed == 7);
    assert(reply.length == strlen(reply.text) && !strstr(reply.text, "hidden"));
    assert(strstr(reply.text, "vtw.iigs.speed=6\n"));
    assert(!strstr(reply.text, "vtw.cpu=") && !strstr(reply.text, "video.output="));
    assert(change("vtw.speed", "3") == SETTINGS_UNKNOWN);
    for (size_t i = 0; i < sizeof(remote_settings)/sizeof(remote_settings[0]); ++i) {
        if (remote_settings[i].action == REMOTE_LOCKED)
            assert(change(remote_settings[i].key, "OFF") == SETTINGS_LOCKED);
    }
    assert(change("vtw.enabled", "OFF") == SETTINGS_LOCKED);
    assert(change("vtw.iigs.local_ram", "8") == SETTINGS_LOCKED);
    assert(change("smartport.supersprite.enabled", "ON") == SETTINGS_UNKNOWN);
    assert(change("ethernet.ip", "1") == SETTINGS_UNKNOWN);
    assert(change(speed, "8") == SETTINGS_INVALID && change(speed, "02") == SETTINGS_INVALID);
    assert(change(mirror, "yes") == SETTINGS_INVALID);
    menu.active = 1;
    assert(change(speed, "2") == SETTINGS_MENU_OPEN);
    menu.active = 0;
    assert(!writes && !saves && menu.vtw_iigs_speed == 6 && !menu.vtw_iigs_video_mirror);
    assert(change(mirror, "on") == SETTINGS_OK && reply.live_speed == 7);
    assert(host_control == 0x47000337U && g_gs_options == 0x410 && saves == 1);
    assert(change(speed, "2") == SETTINGS_OK && reply.live_speed == 2);
    assert(host_control == 0x47002f37U && g_gs_options == 0x2f10 && saves == 2);
    accept_write = 0;
    assert(change(speed, "3") == SETTINGS_FAILED && saves == 2 && menu.vtw_iigs_speed == 2);
    assert(change(mirror, "OFF") == SETTINGS_FAILED && menu.vtw_iigs_video_mirror);
    accept_write = 1;
    save_result = CONFIG_SAVE_DEFERRED;
    assert(change(speed, "0") == SETTINGS_UNSAVED && !reply.live_speed);
    assert(host_control == 0x47000037U && menu.vtw_iigs_speed == 0 && saves == 3);
    host_control = 0x4700002cU;
    writes = 0;
    save_result = CONFIG_SAVED;
    assert(change(speed, "5") == SETTINGS_OK && reply.live_speed == SETTINGS_NONE);
    assert(change(mirror, "OFF") == SETTINGS_OK && g_gs_options == 0x550);
    assert(!writes && host_control == 0x4700002cU && saves == 5);
    g_gs_boot_rom_installed = 0;
    assert(change(mirror, "ON") == SETTINGS_LOCKED && saves == 5);
    assert(change("video.output", "MONOCHROME") == SETTINGS_UNKNOWN);
    assert(change("video.color.mode", "RGB") == SETTINGS_UNKNOWN);
    assert(!refreshes && !profile_saves);
    menu.border_enabled = menu.border_flood = 1;
    assert(change("video.debug.overlay", "ON") == SETTINGS_LOCKED);
    assert(change("video.bezel.visible", "ON") == SETTINGS_LOCKED);
    assert(!refreshes && !profile_saves && saves == 5);
    assert(change("video.border.enabled", "OFF") == SETTINGS_OK && menu.border_flood);
    assert(change("video.bezel.visible", "ON") == SETTINGS_OK && menu.show_bezel);
    assert(change("video.debug.overlay", "ON") == SETTINGS_OK && menu.show_debugging);
    assert(refreshes == 3 && profile_saves == 1);
    assert(change("video.border.enabled", "ON") == SETTINGS_OK);
    assert(menu.show_debugging && menu.show_bezel && config_menu_border_fills_background(&menu));
    assert(change("video.border.outside", "BEZEL") == SETTINGS_OK);
    assert(!config_menu_border_fills_background(&menu) && menu.border_enabled);
    assert(change("video.debug.overlay", "OFF") == SETTINGS_OK && !menu.show_debugging);
    assert(change("video.bezel.visible", "OFF") == SETTINGS_OK && !menu.show_bezel);
    assert(refreshes == 7 && profile_saves == 2);
    g_config_menu_state = &menu;
    unsigned before = saves;
    assert(change("video.glow", "LIGHT") == SETTINGS_LOCKED && saves == before);
    assert(strstr(reply.message, "Blur") && !rendered_glow);
    assert(change("video.blur", "LIGHT") == SETTINGS_OK);
    assert(change("video.glow", "STRONG") == SETTINGS_OK && rendered_glow == 3);
    assert(change("video.blur", "OFF") == SETTINGS_OK && !rendered_glow);
    assert(video_glow_get() == 3 && strstr(reply.text, "video.glow=STRONG\n"));
    before = saves;
    assert(change("video.glow", "OFF") == SETTINGS_LOCKED && saves == before);
    assert(change("video.blur", "MEDIUM") == SETTINGS_OK && rendered_glow == 3);
    assert(change("video.blur", "OFF") == SETTINGS_OK && !rendered_glow);
    host_mode = CARD_MACHINE_MODE_IIE;
    video_glow_set(3);
    assert(rendered_glow == 3);
    host_mode = CARD_MACHINE_MODE_IIGS;
    video_glow_set(3);
    assert(!rendered_glow && video_glow_get() == 3);

    menu.platform.set_mouse_sensitivity = set_mouse_speed;
    menu.mouse_sensitivity = 100;
    menu.slot2_card = SLOT2_CARD_MOUSE;
    before = saves;
    const char *mouse = "mouse.sensitivity";
    assert(change(mouse, "25") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    usb_ready = 1;
    g_iigs_slot_map &= ~(4U << CARD_CTRL_IIGS_SLOT_ROM_SHIFT);
    assert(change(mouse, "25") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    g_iigs_slot_map |= 4U << CARD_CTRL_IIGS_SLOT_ROM_SHIFT;
    menu.slot2_card = SLOT2_CARD_FOUR_PLAY;
    assert(change(mouse, "25") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    assert(saves == before && !mouse_speed && menu.mouse_sensitivity == 100);
    menu.slot2_card = SLOT2_CARD_MOUSE;
    assert(change(mouse, "25") == SETTINGS_OK && mouse_speed == 25);
    assert(strstr(reply.text, "mouse.sensitivity=25\n") && saves == before + 1);
    usb_ready = 0;
    assert(change(mouse, "100") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    assert(saves == before + 1 && mouse_speed == 25);
    host_mode = CARD_MACHINE_MODE_UNKNOWN;
    before = saves;
    assert(change("video.output", "MONOCHROME") == SETTINGS_LOCKED);
    assert(!reply.length && saves == before);
    host_mode = CARD_MACHINE_MODE_IIE;
    menu.platform.is_apple_video_50hz = is_pal;
    menu.platform.set_vtw_speed = apply_speed;
    assert(config_menu_remote(&menu, SETTINGS_READ, NULL, NULL, &reply) == SETTINGS_OK);
    assert(!reply.slots_valid && !reply.slots && reply.live_speed == SETTINGS_NONE);
    assert(strstr(reply.text, "vtw.cpu=65C02\nvtw.speed=6\n") && !strstr(reply.text, "hidden"));
    assert(!strstr(reply.text, "vtw.iigs.") && strstr(reply.text, "video.output=COLOR\n"));
    assert(change(speed, "1") == SETTINGS_UNKNOWN && change(mirror, "ON") == SETTINGS_UNKNOWN);
    assert(change("vtw.cpu", "65816") == SETTINGS_LOCKED);
    assert(change("vtw.turbo.enabled", "ON") == SETTINGS_LOCKED);
    assert(change("vtw.speed", "7") == SETTINGS_LOCKED && strstr(reply.message, "Turbo"));
    assert(change("vtw.speed", "02") == SETTINGS_INVALID && change("vtw.speed", "8") == SETTINGS_INVALID);
    assert(change("vtw.speed", "CUSTOM") == SETTINGS_INVALID);
    assert(change("video.color.mode", "PAL_ACCURATE_TV") == SETTINGS_LOCKED);
    assert(change("video.output", "invalid") == SETTINGS_INVALID);
    assert(saves == before && !speed_changes && !writes && !menu.video_output_mono);
    assert(change("vtw.speed", "2") == SETTINGS_OK && applied_cpu == VTW_CPU_65C02);
    assert(applied_speed.mode == CARD_CTRL_VTW_SPEED_DIVIDED && applied_speed.divider == 37);
    assert(saves == before + 1 && speed_changes == 1 && strstr(reply.text, "vtw.speed=2\n"));
    assert(change("video.output", "MONOCHROME") == SETTINGS_OK && menu.video_output_mono);
    assert(video_item == CONFIG_VIDEO_ITEM_OUTPUT);
    assert(change("video.mono.color", "green") == SETTINGS_OK && menu.video_mono_color == APPLE_VIDEO_MONO_GREEN);
    assert(video_item == CONFIG_VIDEO_ITEM_VARIANT && strstr(reply.text, "video.mono.color=GREEN\n"));
    assert(change("video.dhgr.col140m", "ON") == SETTINGS_OK && video_item == CONFIG_VIDEO_ITEM_COL140M);
    assert(change("video.video7.monochrome", "ON") == SETTINGS_OK && video_item == CONFIG_VIDEO_ITEM_VIDEO7);
    assert(change("video.dot.bleed", "STRONG") == SETTINGS_OK && video_item == CONFIG_VIDEO_ITEM_DOT_BLEED);
    assert(change("video.glow", "LIGHT") == SETTINGS_OK && rendered_glow == 1);
    assert(change("video.output", "COLOR") == SETTINGS_OK && !menu.video_output_mono);
    assert(change("video.color.mode", "RGB") == SETTINGS_OK && menu.video_color_mode == APPLE_VIDEO_COLOR_RGB);
    pal = 1;
    assert(change("video.color.mode", "PAL_ACCURATE_TV") == SETTINGS_OK);
    assert(menu.video_color_mode == APPLE_VIDEO_COLOR_PAL_ACCURATE_TV);

    /* A stand-alone ONE//e defaults to the 65816 even without a host. */
    host_mode = CARD_MACHINE_MODE_UNKNOWN;
    menu.onee_mode_state = CONFIG_MENU_ONEE_MODE_RUNNING;
    menu.vtw_enabled = 0;
    usb_ready = 1;
    assert(change(mouse, "50") == SETTINGS_OK && mouse_speed == 50);
    menu.vtw_65816_speed = (vtw_speed_t){CARD_CTRL_VTW_SPEED_DIVIDED, 23};
    assert(change("vtw.speed", "7") == SETTINGS_LOCKED);
    assert(!menu.vtw_enabled && strstr(reply.text, "vtw.enabled=ON\nvtw.cpu=65816\nvtw.speed=CUSTOM\n"));
    assert(change("vtw.speed", "1") == SETTINGS_OK && applied_cpu == VTW_CPU_65816);
    assert(applied_speed.mode == CARD_CTRL_VTW_SPEED_DIVIDED && applied_speed.divider == 47);
    assert(menu.vtw_65c02_speed.divider == 37 && strstr(reply.text, "vtw.speed=1\n"));
    menu.vtw_turbo_enabled = 1;
    save_result = CONFIG_SAVE_DEFERRED;
    assert(change("vtw.speed", "7") == SETTINGS_UNSAVED && strstr(reply.message, "SD unavailable"));
    assert(applied_speed.mode == CARD_CTRL_VTW_SPEED_TURBO && strstr(reply.text, "vtw.speed=7\n"));
    test_host_dispatch();
    puts("PASS II/II+, IIe, enhanced IIe, IIgs and ONE//e settings, speed, video, USB MouseCard, locks and save errors");
}
