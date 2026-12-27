/* Real GS option handling, menu ACL and snapshot filtering with mock I/O. */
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
static uint8_t is_gs = 1, external_slot2 = 1, usb_ready, mouse_speed;
static uint8_t g_video_blur_shadow, g_video_glow_shadow, rendered_glow;
static config_menu_t *g_config_menu_state;
static void compositor_set_video_blur(uint8_t blur) { assert(blur == g_video_blur_shadow); }
static void compositor_set_video_glow(uint8_t glow) { rendered_glow = glow; }
static void set_mouse_speed(void *ctx, uint8_t speed) { assert(!ctx); mouse_speed = speed; }
uint8_t boot_menu_service_slot_rom_allowed(uint8_t slot) { assert(slot == 2); return external_slot2; }
void usb_hid_service_get_status(usb_hid_service_status_t *s) { s->ready = usb_ready; }
static const char *config_menu_video_blur_config(uint8_t strength);
static const char *config_menu_video_glow_config(uint8_t strength);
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
    if ((item) == CONFIG_VIDEO_ITEM_BLUR) video_blur_set((menu)->video_blur_strength); \
    else if ((item) == CONFIG_VIDEO_ITEM_GLOW) video_glow_set((menu)->video_glow_strength); \
    else assert((item) == CONFIG_VIDEO_ITEM_BORDER || (item) == CONFIG_VIDEO_ITEM_BORDER_FLOOD); \
} while (0)
#define config_menu_apply_disk2_sound(menu) abort()
#define config_menu_phasor_apply(menu) abort()
#define config_menu_slot2_player_count(card) 2
uint8_t config_menu_physical_iigs(const config_menu_t *menu) { return is_gs && menu != NULL; }
uint32_t boot_menu_service_iigs_slot_map(void) { return 0x808001f6U; }
uint8_t config_menu_save_settings(config_menu_t *menu)
{
    ++saves;
    strcpy(menu->status, "SD unavailable");
    return save_result;
}

static int config_menu_build_settings(config_menu_t *m, int global, char *file)
{
    assert(global);
    return sprintf(file, "vtw.enabled=ON\nvtw.iigs.local_ram=14\n"
                   "smartport.disk.1.path=hidden\nethernet.ip=hidden\n"
                   "vtw.iigs.speed=%u\nvtw.iigs.video_mirror=%s\n"
                   "video.blur=%s\nvideo.glow=%s\nmouse.sensitivity=%u\n"
                   "video.border.enabled=%s\nvideo.border.outside=%s\n"
                   "video.bezel.visible=%s\nvideo.debug.overlay=%s\n",
                   m->vtw_iigs_speed, m->vtw_iigs_video_mirror ? "ON" : "OFF",
                   config_menu_video_blur_config(m->video_blur_strength),
                   config_menu_video_glow_config(m->video_glow_strength), (unsigned)m->mouse_sensitivity,
                   m->border_enabled ? "ON" : "OFF", m->border_flood ? "FLOOD" : "BEZEL",
                   m->show_bezel ? "ON" : "OFF", m->show_debugging ? "ON" : "OFF");
}

/* PRODUCTION */

static config_menu_t menu;
static settings_reply_t reply;
static int change(const char *key, const char *value)
{
    memset(&reply, 0, sizeof(reply));
    return ui_remote_settings(&menu, SETTINGS_SET, key, value, &reply);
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
    is_gs = 0;
    video_glow_set(3);
    assert(rendered_glow == 3);
    is_gs = 1;
    video_glow_set(3);
    assert(!rendered_glow && video_glow_get() == 3);

    menu.platform.set_mouse_sensitivity = set_mouse_speed;
    menu.mouse_sensitivity = 100;
    menu.slot2_card = SLOT2_CARD_MOUSE;
    before = saves;
    const char *mouse = "mouse.sensitivity";
    assert(change(mouse, "25") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    usb_ready = 1;
    external_slot2 = 0;
    assert(change(mouse, "25") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    external_slot2 = 1;
    menu.slot2_card = SLOT2_CARD_FOUR_PLAY;
    assert(change(mouse, "25") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    assert(saves == before && !mouse_speed && menu.mouse_sensitivity == 100);
    menu.slot2_card = SLOT2_CARD_MOUSE;
    assert(change(mouse, "25") == SETTINGS_OK && mouse_speed == 25);
    assert(strstr(reply.text, "mouse.sensitivity=25\n") && saves == before + 1);
    usb_ready = 0;
    assert(change(mouse, "100") == SETTINGS_LOCKED && !strstr(reply.text, mouse));
    assert(saves == before + 1 && mouse_speed == 25);
    puts("PASS settings menu, GS speed, mirror, Blur/Glow, USB MouseCard, locks and save errors");
}
