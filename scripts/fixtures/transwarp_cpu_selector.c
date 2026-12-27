#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "config_menu_internal.h"
#include "card_control_regs.h"
#include "boot_menu_service.h"
#include "video_blur.h"

static uint8_t host, dimmed;
static unsigned draws, saves, requests;
static const char *cpu_label;
static vtw_cpu_t g_requested_cpu, g_active_cpu;
static uint8_t g_boot_menu_speed_hold, g_ignore_c074, g_disable_fuse;
static uint8_t g_iiplus_buttons_real;
static uint8_t g_disable_disk2_accel, g_onee_pause_requested;
static uint8_t b1, ram, mirror, ram_dim, mirror_dim, mirror_checked;
static const char *ram_label;
uint8_t boot_menu_service_machine_mode(void) { return host; }
static uint8_t gs_divider, speed_dim, speed_focus, busy, g_gs_boot_rom_installed = 1;
static uint32_t g_gs_options, gs_control = 1;
static unsigned gs_writes;
static uint8_t g_boot_menu_open_reported, reject_gs_write;
/* Model the read-only status bits and write fields at BM_REG_GS_VTW. */
static uint32_t read_gs(uint32_t address)
{
    assert(address == 0x40040020U);
    return 0x47000020U | (b1 << 2) | (busy << 1) | gs_control;
}
static void write_gs(uint32_t address, uint32_t value)
{
    assert(address == 0x40040020U);
    assert((value & ~0xff59U) == 0U);
    if (reject_gs_write) return;
    gs_control = value & 0xff59U;
    gs_divider = gs_control >> 8;
    ram = (gs_control >> 3) & 3U;
    mirror = !(gs_control & 0x40U);
    ++gs_writes;
}
#define REG_READ(a) read_gs(a)
#define REG_WRITE(a,v) write_gs(a,v)
#define config_menu_slot2_rows(c) 1U
#define config_menu_phasor_item_count() 1U
static unsigned vtw_eff_mode(void) { return 0; }
static unsigned vtw_eff_divider(void) { return 0; }

/* Capture the two real CPU row drawing paths and ignore unrelated rows. */
static void capture_row(const char *label, const char *value, uint8_t disabled, uint8_t focus)
{
    if (strcmp(label, "CPU") == 0) {
        draws++;
        cpu_label = value;
        dimmed = disabled;
    }
    if (strcmp(label, "Fast RAM") == 0) {
        ram_label = value;
        ram_dim = disabled;
    }
    if (strcmp(label, "Speed") == 0) {
        speed_dim = disabled;
        speed_focus = focus;
    }
}
static void capture_check(const char *label, uint8_t checked, uint8_t disabled) {
    if (strcmp(label, "Mirror video RAM to motherboard") == 0) {
        mirror_dim = disabled;
        mirror_checked = checked;
    }
}
#define hgr_draw_value_item(f,x,y,w,s,l,v) capture_row((l),(v),0,(s))
#define hgr_draw_value_item_dimmed(f,x,y,w,s,l,v) capture_row((l),(v),1,(s))
#define hgr_draw_check_item(f,x,y,w,s,c,l) capture_check((l),(c),0)
#define hgr_draw_check_item_dimmed(f,x,y,w,s,c,l) capture_check((l),(c),1)
#define hgr_draw_item(...) ((void)0)
#define vtw_key_name(...) "key"
#define config_menu_usb_binding_source_text(...) "key"
#define cmui_caption(...) ((void)0)
#define config_menu_phasor_slot_enabled(m,s) 0
#define config_menu_vtw_speed_label(m) "1 MHz"

uint8_t config_menu_save_settings(config_menu_t *menu) { (void)menu; saves++; return 1; }
void config_menu_set_status(config_menu_t *menu, uint8_t warning, const char *text)
{
    (void)warning;
    snprintf(menu->status, sizeof(menu->status), "%s", text);
}
#include "cpu_under_test.inc"

static void request_cpu(void *ctx, vtw_cpu_t cpu)
{
    (void)ctx;
    requests++;
    vtw_service_set_cpu(cpu);
}

static void check_row(config_menu_t *menu, const char *want, uint8_t locked)
{
    const char *labels[CONFIG_TAB_COUNT];
    const char *title = locked ? "Acceleration" : "TransWarp";
    for (unsigned compact = 0; compact < 2; ++compact) {
        const char *heading = config_menu_tab_labels(labels, CONFIG_TAB_TRANSWARP,
                                                     compact, config_menu_physical_iigs(menu));
        assert(!strcmp(heading, title));
        assert(!strcmp(labels[CONFIG_TAB_TRANSWARP],
                       compact ? (locked ? "Accel" : "TW") : title));
    }
    draws = 0;
    config_menu_draw_transwarp(NULL, menu, 0, 0, 640);
    assert(draws == 1 && strcmp(cpu_label, want) == 0 && dimmed == locked);
}

int main(void)
{
    config_menu_t menu = {.vtw_iigs_ram = GS_RAM_8MB, .vtw_iigs_video_mirror = 1};
    menu.platform.set_vtw_cpu = request_cpu;
    menu.item_focus = CONFIG_TRANSWARP_ITEM_CPU;
    for (unsigned i = 0; i < 3; i++) {
        const uint8_t hosts[] = {CARD_MACHINE_MODE_UNKNOWN, CARD_MACHINE_MODE_IIPLUS,
                                 CARD_MACHINE_MODE_IIE};
        host = hosts[i];
        menu.vtw_cpu = VTW_CPU_DEFAULT;
        g_active_cpu = VTW_CPU_65C02;
        check_row(&menu, "65C02", 0);
        config_menu_vtw_cycle_cpu(&menu);
        check_row(&menu, "65816", 0);
        assert(menu.vtw_cpu == VTW_CPU_65816 && g_requested_cpu == VTW_CPU_65816);
        assert(strstr(menu.status, "restart") && g_active_cpu == VTW_CPU_65C02);
        assert(vtw_ctrl_value(1,1,0) & CARD_CTRL_VTW_CTRL_65C02_BIT);
        config_menu_vtw_cycle_cpu(&menu);
        check_row(&menu, "65C02", 0);
    }
    unsigned previous_saves = saves, previous_requests = requests;
    host = CARD_MACHINE_MODE_IIGS;
    check_row(&menu, "65816", 1);
    config_menu_vtw_cycle_cpu(&menu);
    assert(saves == previous_saves && requests == previous_requests);
    assert(menu.vtw_cpu == VTW_CPU_65C02 && g_requested_cpu == VTW_CPU_65C02);
    assert((vtw_ctrl_value(1,1,0) & CARD_CTRL_VTW_CTRL_65C02_BIT) == 0);
    assert(ram_dim && mirror_dim && mirror_checked);
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_RAM;
    menu.vtw_enabled = 1;
    menu.vtw_iigs_video_mirror = 1;
    config_menu_adjust_gs_options(&menu, 1);
    assert(saves == previous_saves);
    b1 = 1;
    check_row(&menu, "65816", 1);
    assert(!ram_dim && !strcmp(ram_label,"Appletini 8 MB") && !mirror_dim && mirror_checked);
    config_menu_adjust_gs_options(&menu, -1);
    check_row(&menu, "65816", 1);
    assert(ram == GS_RAM_14MB && !strcmp(ram_label,"Appletini 14 MB") && !mirror_dim && mirror_checked);
    assert(strstr(menu.status, "NEXT IIgs BOOT"));
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_MIRROR;
    config_menu_adjust_gs_options(&menu, 1);
    check_row(&menu, "65816", 1);
    assert(ram == GS_RAM_14MB && !strcmp(ram_label,"Appletini 14 MB") && !mirror && !mirror_checked);
    menu.usb_owned = 1;
    config_menu_adjust_gs_options(&menu, 1);
    assert(!mirror && saves == previous_saves + 2);
    menu.usb_owned = 0;
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_RAM;
    config_menu_adjust_gs_options(&menu, 1);
    check_row(&menu, "65816", 1);
    assert(ram == GS_RAM_8MB && !strcmp(ram_label,"Appletini 8 MB") && !mirror_dim && !mirror_checked);
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_MIRROR;
    config_menu_adjust_gs_options(&menu, 1);
    assert(ram == GS_RAM_8MB && mirror);
    config_menu_adjust_gs_options(&menu, -1);
    assert(ram == GS_RAM_8MB && !mirror);
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_RAM;
    config_menu_adjust_gs_options(&menu, -1);
    assert(ram == GS_RAM_14MB && !mirror);
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_SPEED;
    const unsigned char dividers[] = {130, 47, 19, 9, 5, 4, 3, 0};
    for (unsigned i = 0; i < sizeof(dividers); ++i) {
        config_menu_adjust_gs_options(&menu, 1);
        assert(gs_divider == dividers[i] && ram == GS_RAM_14MB && !mirror);
        assert(!strcmp(menu.status, "IIgs SPEED SET"));
    }
    config_menu_adjust_gs_options(&menu, -1);
    assert(gs_divider == 3);
    check_row(&menu, "65816", 1);
    /* GS navigation skips Glow in both directions while Blur is off. */
    menu.tab = CONFIG_TAB_VIDEO;
    menu.item_focus = CONFIG_VIDEO_ITEM_BLUR;
    menu.video_blur_strength = APPLETINI_VIDEO_BLUR_OFF;
    config_menu_next_item(&menu);
    assert(menu.item_focus == CONFIG_VIDEO_ITEM_GHOSTING);
    config_menu_prev_item(&menu);
    assert(menu.item_focus == CONFIG_VIDEO_ITEM_BLUR);
    menu.video_blur_strength = APPLETINI_VIDEO_BLUR_LIGHT;
    config_menu_next_item(&menu);
    assert(menu.item_focus == CONFIG_VIDEO_ITEM_GLOW);
    /* The USB menu opens on Enable after takeover. Exercise real navigation,
     * row state and the register write, including the case with private RAM. */
    menu.tab = CONFIG_TAB_TRANSWARP;
    menu.usb_owned = 1;
    busy = 1;
    for (unsigned mode = GS_RAM_8MB; mode <= GS_RAM_14MB; ++mode) {
        menu.vtw_iigs_ram = mode;
        menu.vtw_iigs_video_mirror = mode == GS_RAM_8MB;
        boot_menu_service_set_gs_options(mode, menu.vtw_iigs_video_mirror, gs_divider);
        uint32_t old_control = gs_control;
        unsigned writes = gs_writes, saved = saves;
        menu.item_focus = CONFIG_TRANSWARP_ITEM_ENABLE;
        config_menu_next_item(&menu);
        assert(menu.item_focus == CONFIG_TRANSWARP_ITEM_GS_SPEED);
        check_row(&menu, "65816", 1);
        assert(!speed_dim && speed_focus && ram_dim && mirror_dim);
        config_menu_adjust_gs_options(&menu, 1);
        assert(gs_control == (old_control & 0xffU) && gs_divider == 0);
        for (unsigned i = 0; i < sizeof(dividers); ++i) {
            config_menu_adjust_gs_options(&menu, 1);
            assert(gs_divider == dividers[i] && (gs_control & 0xffU) == (old_control & 0xffU));
        }
        config_menu_next_item(&menu);
        assert(menu.item_focus == CONFIG_TRANSWARP_ITEM_ENABLE);
        config_menu_prev_item(&menu);
        assert(menu.item_focus == CONFIG_TRANSWARP_ITEM_GS_SPEED);
        config_menu_adjust_gs_options(&menu, -1);
        assert(gs_control == old_control && gs_divider == 3);
        menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_RAM;
        config_menu_adjust_gs_options(&menu, 1);
        menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_MIRROR;
        config_menu_adjust_gs_options(&menu, 1);
        assert(gs_writes == writes + 2 + sizeof(dividers));
        assert(saves == saved + 2 + sizeof(dividers) && gs_control == old_control);
    }
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_SPEED;
    /* Keys use the live request register and never save a profile. */
    const unsigned before_keys = saves;
    assert(vtw_gs_speeds[VTW_GS_DEFAULT_INDEX].divider == 47U);
    assert(VTW_GS_TURBO_INDEX == 0U && vtw_gs_speeds[0].divider == 0U);
    assert(!strcmp(vtw_gs_speeds[0].name, "TURBO"));
    for (unsigned mode = GS_RAM_8MB; mode <= GS_RAM_14MB; ++mode) {
        boot_menu_service_set_gs_options(mode, 0, 4);
        uint32_t saved_control = gs_control;
        assert(!strcmp(boot_menu_service_gs_speed_key(0), "2.8 MHz") && gs_divider == 47);
        assert(!strcmp(boot_menu_service_gs_speed_key(0), "33 MHz") && gs_control == saved_control);
        for (unsigned i = 5; i > 0; --i) {
            boot_menu_service_gs_speed_key(-1);
            assert(gs_divider == dividers[i - 1]);
        }
        boot_menu_service_gs_speed_key(-1);
        assert(gs_divider == 130);
        for (unsigned i = 1; i < sizeof(dividers); ++i) {
            boot_menu_service_gs_speed_key(1);
            assert(gs_divider == dividers[i] && (gs_control & 0xff) == (saved_control & 0xff));
        }
        assert(!strcmp(boot_menu_service_gs_speed_key(1), "TURBO"));
        assert(gs_divider == 0);
        boot_menu_service_gs_speed_key(-1);
        assert(gs_divider == 3);
        boot_menu_service_apple_reset();
        assert(gs_control == saved_control && saves == before_keys);
        reject_gs_write = 1;
        assert(strstr(boot_menu_service_gs_speed_key(1), "FAILED") && gs_control == saved_control);
        reject_gs_write = 0;
        boot_menu_service_set_gs_options(mode, 1, 0);
        boot_menu_service_gs_speed_key(0);
        assert(gs_divider == 47);
        assert(!strcmp(boot_menu_service_gs_speed_key(0), "TURBO"));
        assert(gs_divider == 0 && mirror);
        boot_menu_service_set_gs_options(mode, 1, 47);
        boot_menu_service_gs_speed_key(0);
        assert(gs_divider == 47);
        boot_menu_service_gs_speed_key(1);
        assert(gs_divider == 19);
        boot_menu_service_set_gs_options(mode, 1, 9);
        boot_menu_service_gs_speed_key(0);
        assert(gs_divider == 47);
        boot_menu_service_gs_speed_key(0);
        assert(gs_divider == 9);
    }
    menu.tab = CONFIG_TAB_BOOT_SETTINGS;
    menu.item_focus = CONFIG_MENU_BOOT_ITEM_COUNT - 2U;
    assert(config_menu_tab_item_count(&menu) == CONFIG_MENU_BOOT_ITEM_COUNT - 1U);
    assert(config_menu_boot_usb_binding_move_vertical(&menu, 1) && menu.item_focus == 0);
    host = CARD_MACHINE_MODE_IIE;
    menu.item_focus = CONFIG_MENU_BOOT_ITEM_COUNT - 2U;
    assert(config_menu_tab_item_count(&menu) == CONFIG_MENU_BOOT_ITEM_COUNT);
    assert(config_menu_boot_usb_binding_move_vertical(&menu, 1) && menu.item_focus == CONFIG_MENU_BOOT_ITEM_COUNT - 1U);
    host = CARD_MACHINE_MODE_IIGS;
    menu.tab = CONFIG_TAB_TRANSWARP;
    menu.item_focus = CONFIG_TRANSWARP_ITEM_GS_SPEED;
    boot_menu_service_set_gs_vtw(0);
    unsigned writes = gs_writes;
    assert(!strcmp(boot_menu_service_gs_speed_key(1), "OFF") && gs_writes == writes);
    boot_menu_service_set_gs_vtw(1);
    writes = gs_writes;
    busy = 0;
    assert(!strcmp(boot_menu_service_gs_speed_key(0), "OFF") && gs_writes == writes);
    busy = 1;
    b1 = 0;
    assert(!strcmp(boot_menu_service_gs_speed_key(-1), "OFF") && gs_writes == writes);
    config_menu_adjust_gs_options(&menu, 1);
    assert(config_menu_tab_item_count(&menu) == 1 && gs_writes == writes);
    b1 = 1;
    menu.vtw_enabled = 0;
    config_menu_adjust_gs_options(&menu, 1);
    assert(config_menu_tab_item_count(&menu) == 1 && gs_writes == writes);
    busy = menu.usb_owned = 0;
    config_menu_set_vtw_enabled(&menu, 0);
    assert(!strcmp(menu.status, "ACCELERATION OFF - CTRL-RESET TO RESUME"));
    config_menu_set_vtw_enabled(&menu, 1);
    assert(!strcmp(menu.status, "ACCELERATION ENABLED FOR BOOT"));
    host = CARD_MACHINE_MODE_IIE;
    config_menu_set_vtw_enabled(&menu, 1);
    assert(!strcmp(menu.status, "TRANSWARP ENABLED FOR BOOT"));
    check_row(&menu, "65C02", 0);
    host = CARD_MACHINE_MODE_IIGS; /* last physical identification */
    menu.onee_mode_state = CONFIG_MENU_ONEE_MODE_RUNNING;
    menu.vtw_cpu = VTW_CPU_DEFAULT;
    g_active_cpu = VTW_CPU_65816;
    check_row(&menu, "65816", 0);
    config_menu_vtw_cycle_cpu(&menu);
    check_row(&menu, "65C02", 0);
    assert(g_requested_cpu == VTW_CPU_65C02 && g_active_cpu == VTW_CPU_65816);
    assert((vtw_onee_ctrl_value(1,0) & CARD_CTRL_VTW_CTRL_65C02_BIT) == 0);
    puts("PASS TransWarp CPU selection and live IIgs speed navigation, display and register writes");
    return 0;
}
