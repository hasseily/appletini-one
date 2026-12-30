#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xiltimer.h"
#include "sleep.h"
#include "xil_cache.h"
#include "xil_mmu.h"
#include "xparameters.h"
#include "xstatus.h"
#include "ff.h"

#include "../image_versions.h"
#include "../fw_update_metadata.h"

#include "../lib/fb16.h"
#include "../lib/framebuffer.h"
#include "../lib/uart.h"
#include "../lib/common.h"
#include "../lib/board_revision.h"
#include "../lib/axisimple_mmio.h"
#include "../lib/i2c.h"
#include "../lib/dac_ak4493.h"
#include "../lib/tmp102.h"
#include "../lib/rtc_pcf8563.h"
#include "../lib/crc32.h"
#include "../lib/psdma.h"
#include "../lib/golden_self_update.h"
#include "../lib/multiboot_platform.h"

#include "uart_control.h"
#include "card_control_regs.h"
#include "uthernet2_control.h"
#include "ftp_sd_service.h"
#include "bezel_default_png.h"
#include "bezel_loader.h"
#include "boot_menu_service.h"
#include "applicard_service.h"
#include "ad8088_service.h"
#include "pc_transporter_service.h"
#include "pc_transporter_cga_capture.h"
#include "applicard_regs.h"
#include "vtw_service.h"
#include "onee_service.h"
#include "compositor.h"
#include "compositor_layout.h"
#include "display_modes.h"
#include "display_output.h"
#include "config_menu.h"
#include "config_menu_ui.h"
#include "debug_overlay.h"
#include "disk2_service.h"
#include "disk2_sound_samples.h"
#include "psram_bench.h"
#include "printer_service.h"
#include "https_probe.h"
#include "http_service.h"
#include "http_entropy.h"
#include "http_download.h"
#include "online_update_service.h"
#include "online_update_bundle.h"
#include "sd_volume.h"
#include "cogs_service.h"
#include "net_service.h"
#include "http_bench.h"
#include "screenshot_service.h"
#include "smartport_service.h"
#include "usb_hid_service.h"
#include "onee_input_service.h"
#include "slot2_gamepad_service.h"
#include "onee_fixed_mode.h"
#include "usb_storage_backend.h"
#include "usb_storage_service.h"
#include "usb_sdd_service.h"
#include "video_blur.h"
#include "video_pixel_mask.h"
#include "video_ghosting.h"
#include "video_glow.h"
#include "video_mono.h"
#include "no_slot_clock_control.h"
#include "gic_init.h"
#include "apple_cycle_egress.h"
#include "apple_cycle_renderer.h"
#include "apple_fb_handoff.h"
#include "video_rom_service.h"
#include "onewww.h"
#include "settings_api.h"
#include "../lib/amp.h"

/*
    The AXI registers and PSRAM windows are configured as such:

    localparam [31:0] REG_BASE   = 32'h4500_0000;
    localparam [31:0] PSRAM_BASE = 32'h4600_0000;
    localparam [31:0] PSRAM_MASK = 32'hFF00_0000;

*/

#define APPLE_VIEW_BORDER 8
#define APPLE_VIEW_W ((int)COMP_SUBWIN_WIDTH + (APPLE_VIEW_BORDER*2))
#define APPLE_VIEW_H ((int)COMP_SUBWIN_HEIGHT + (APPLE_VIEW_BORDER*2))
#define APPLE_VIEW_X ((int)COMP_SUBWIN_X_OFF - APPLE_VIEW_BORDER)
#define APPLE_VIEW_Y ((int)COMP_SUBWIN_Y_OFF - APPLE_VIEW_BORDER)

#define UI_BEZEL_SD_PATH "0:/bezel.png"
#define UI_BEZEL_SD_FALLBACK_PATH "0:/bezels/bezel.png"
#define UI_BEZEL_BG_COLOR FB16_RGB(0x14, 0x18, 0x20)
#define UI_DISK_ACTIVITY_HOLD_FRAMES 8U
#define UI_DISK_WRITE_HOLD_FRAMES 16U
#define UI_DISK_ACTIVITY_W 360
#define UI_DISK_ACTIVITY_H 28
#define UI_DISK_ACTIVITY_X (APPLE_VIEW_X + APPLE_VIEW_W - UI_DISK_ACTIVITY_W)
#define UI_DISK_ACTIVITY_Y ((APPLE_VIEW_Y - UI_DISK_ACTIVITY_H - 10) > 0 ? \
                           (APPLE_VIEW_Y - UI_DISK_ACTIVITY_H - 10) : 0)
#define USB1_BOOT_SETTLE_QUIET_US 750000U
#define USB1_BOOT_SETTLE_LIMIT_US 5000000U
#define USB1_BOOT_HOLD_TIMEOUT_TICKS 0xFFFFFFFFU

typedef struct {
    uint32_t frame;
    uint32_t key_count;
    uint32_t input_seq;
    ui_key_t last_key;
} ui_state_t;

typedef struct {
    uint8_t active;
    uint32_t last_count;
    XTime started;
    XTime last_change;
} usb1_boot_settle_t;

static uint8_t ui_config_menu_has_close_consumer(const config_menu_t *menu);
static uint8_t ui_input_requests_menu_close(ui_input_t input);

static XIicPs g_i2c;
static uint8_t g_i2c_ready = 0U;
static uint8_t g_tmp102_ready = 0U;
static tmp102_temp_t g_temp = {0};
static rtc_pcf8563_time_t g_rtc = {0};
static uint32_t g_fps_x100 = 0U;
static uint32_t g_apple_fps_x100 = 0U;
static uint32_t g_compositor_fps_x100 = 0U;
static uint32_t g_renderer_fps_x100 = 0U;
static uint32_t g_renderer_publish_seq = 0U;
static XTime g_last_draw_ticks = 0U;
static usb1_boot_settle_t g_usb1_boot_settle = {0};
static uint8_t g_update_meta_valid = 0U;
static mb_platform_status_t g_multiboot_status;
static uint8_t g_multiboot_status_valid;
static uint32_t g_firmware_switch_request = MB_PRODUCT_NONE;
static uint8_t g_firmware_switch_active;
static uint8_t g_firmware_switch_fault;
static char g_installed_golden_version[32] = "Unknown";
static uint8_t g_golden_boot_update_request;
static uint8_t g_golden_boot_update_gs;
#ifdef APPLETINI_HTTP_SERVICE
typedef enum {
    UI_MENU_CLOSE_NONE,
    UI_MENU_CLOSE_OVERLAY,
    UI_MENU_CLOSE_ROM,
} ui_menu_close_t;
static ui_menu_close_t g_deferred_menu_close;
static uint8_t g_online_update_approved_kind = ONLINE_UPDATE_KIND_COUNT;
static uint8_t g_online_update_gs_approved;
static XTime g_online_update_network_probe_after;
static XTime g_online_update_queue_deadline;
static void menu_platform_cancel_online_update(void *ctx);
#endif
static uint8_t g_usb_menu_owned = 0U;
static uint8_t g_onee_ui_running_seen = 0U;
static uint16_t *g_bezel_565 = NULL;
static unsigned g_bezel_width = 0U;
static unsigned g_bezel_height = 0U;
static uint32_t g_bezel_generation = 1U;
static uint32_t g_output_slot_bg_generation[COMP_OUT_SLOT_COUNT];
static uint8_t g_output_slot_bg_show_bezel[COMP_OUT_SLOT_COUNT];
static uint8_t g_output_slot_apple_mode[COMP_OUT_SLOT_COUNT];
static uint8_t g_output_slot_debug_dirty[COMP_OUT_SLOT_COUNT];
static uint8_t g_output_slot_standby[COMP_OUT_SLOT_COUNT];
static uint8_t g_onee_standby_available;
static char g_bezel_status[160] = "not loaded";

typedef struct {
    uint8_t initialized;
    uint8_t source;
    uint8_t disk2_last_unit;
    uint8_t smartport_last_unit;
    uint8_t smartport_status_unit;
    uint32_t disk2_last_read_count;
    uint32_t disk2_last_write_count;
    uint32_t disk2_read_until_frame;
    uint32_t disk2_write_until_frame;
    uint32_t smartport_last_status_count;
    uint32_t smartport_last_read_count;
    uint32_t smartport_last_write_count;
    uint32_t smartport_status_until_frame;
    uint32_t smartport_read_until_frame;
    uint32_t smartport_write_until_frame;
} ui_storage_activity_state_t;

#define UI_STORAGE_SOURCE_DISK2     0U
#define UI_STORAGE_SOURCE_SMARTPORT 1U

static ui_storage_activity_state_t g_storage_activity = {0};

static int ui_vsync_enable = 1;
static volatile uint8_t g_rtc_write_pending = 0U;
static uint8_t g_audio_enable = 1U;
static uint8_t g_audio_mute = 0U;
static uint32_t g_audio_tone_hz = 1000U;
static uint32_t g_audio_amp = 0x00600000U;
static uart_control_t g_uart_control;
static uart_control_t g_uart0_control;
static ui_state_t *g_ui_state = NULL;
static config_menu_t *g_config_menu_state = NULL;

/* Config-menu RAM enable, consumed by the machine aux-provide policy
 * (boot_menu_service). Defaults ON when the menu is not yet up. */
uint8_t appletini_config_ram_enabled(void)
{
    return (g_config_menu_state == NULL) ? 1U
         : (g_config_menu_state->ram_enabled != 0U) ? 1U : 0U;
}

/* SmartPort volatile RAM disk enable. Defaults OFF. */
uint8_t appletini_config_sp_ramdisk(void)
{
    return (g_config_menu_state == NULL) ? 0U
         : (g_config_menu_state->sp_ramdisk_enabled != 0U) ? 1U : 0U;
}

/* RamWorks 8MB expansion enable (RAM tab). Defaults OFF. */
uint8_t appletini_config_ramworks_enabled(void)
{
    return (g_config_menu_state == NULL) ? 0U
         : (g_config_menu_state->ramworks_enabled != 0U) ? 1U : 0U;
}

uint8_t appletini_config_vtw_private_ram(void)
{
    return g_config_menu_state != NULL && g_config_menu_state->vtw_private_ram != 0U;
}

/* RamWorks size: 16 MB (255 banks) in place of 8 MB. Defaults OFF. */
uint8_t appletini_config_ramworks_16mb(void)
{
    return (g_config_menu_state == NULL) ? 0U
         : (g_config_menu_state->ramworks_16mb != 0U) ? 1U : 0U;
}
static uint32_t g_card_slot_enable_mask = CARD_CTRL_SLOT_ENABLE_RESET_MASK;
static uint32_t g_card_slot_effective_mask =
    CARD_CTRL_SLOT_ENABLE_REQUIRED_MASK;
static uint8_t g_slot5_processor = CONFIG_SLOT5_PROCESSOR_Z80;
static uint8_t g_clock_requested;
static uint8_t g_supersprite_requested;
static uint8_t g_ssc_requested;
static uint32_t g_host_policy_snapshot = UINT32_MAX;
static uint8_t g_apple_reset_seq_valid = 0U;
static uint8_t g_apple_reset_seq_last = 0U;
static uint8_t g_usb1_background_poll_active = 0U;
static uint8_t g_usb1_background_compositor_ready = 0U;
static uint8_t g_shared_sd_active = 0U;
static uint32_t g_shared_sd_saved_slot_mask = 0U;
static uint8_t g_usb0_sd_handover_pending = 0U;

static void ui_invalidate_static_backgrounds(void);

static psram_ui_state_t g_psram = {0};
static uint8_t g_scanlines_mode_shadow = APPLETINI_SCANLINES_OFF;
static uint8_t g_video_ghosting_shadow = APPLETINI_VIDEO_GHOSTING_OFF;
static uint8_t g_video_blur_shadow = APPLETINI_VIDEO_BLUR_OFF;
static uint8_t g_video_pixel_mask_shadow = APPLETINI_VIDEO_PIXEL_MASK_OFF;
static uint8_t g_video_glow_shadow = APPLETINI_VIDEO_GLOW_OFF;
static uint8_t g_video_dot_bleed_shadow = APPLETINI_VIDEO_DOT_BLEED_LIGHT;
static uint8_t g_format_badge_shadow = 0u;
static uint8_t g_text_mono_fg_color_shadow = 0U;
static uint8_t g_text_mono_bg_color_shadow = 0U;
static uint8_t g_display_mono_enable_shadow = 0U;
static uint8_t g_display_mono_color_shadow = APPLE_VIDEO_MONO_WHITE;
static uint8_t g_video_color_mode_shadow = APPLE_VIDEO_COLOR_COMPOSITE_MONITOR;
static uint8_t g_video7_auto_mono_enable_shadow = 1U;
static uint8_t g_dhgr_col140m_enable_shadow = 1U;
static uint8_t g_border_enabled_shadow = 0U;
static uint8_t g_border_color_shadow = APPLE_VIDEO_IIGS_BORDER_DEFAULT;
static uint8_t g_border_flood_shadow = 0U;
static int8_t g_clean_video_phase_cycles_shadow =
    (int8_t)APPLE_VIDEO_DEFAULT_CLEAN_PHASE_CYCLES;
static int8_t g_pal_video_phase_cycles_shadow =
    (int8_t)APPLE_VIDEO_DEFAULT_PAL_PHASE_CYCLES;
static XTime g_ethernet_dhcp_started = 0U;

static uint32_t ticks_to_us(XTime ticks)
{
    /* The BSP macro contains division; group the complete clock expression. */
    const uint64_t counts_per_second = (uint64_t)(COUNTS_PER_SECOND);
    if (counts_per_second == 0U) {
        return 0U;
    }
    return (uint32_t)((ticks / counts_per_second) * 1000000ULL +
                     ((ticks % counts_per_second) * 1000000ULL) /
                         counts_per_second);
}

static void boot_timing_log(const char *stage, XTime started)
{
    XTime now = 0U;
    char line[96];

    XTime_GetTime(&now);
    (void)snprintf(line,
                   sizeof(line),
                   "[boottime] cpu0 %s: %lu us\r\n",
                   stage != NULL ? stage : "stage",
                   (unsigned long)ticks_to_us(now - started));
    uart_puts(UART0_BASE, line);
}

static uint32_t ui_softswitch_state(void)
{
    return REG_READ(CARD_CTRL_SOFTSW_STATE_REG);
}

static uint8_t update_metadata_read_from_qspi(void)
{
    const mb_flash_t *flash = mb_platform_flash();
    mb_metadata_t metadata;
    fw_update_metadata_t tmp;
    uint32_t calc_crc;
    int rc;

    if (flash == NULL) {
        return 0U;
    }
    /* Diagnostic health only. Both multiboot copies have their own CRC and
     * sequence checks; menu presence is not proof of valid metadata. */
    rc = mb_metadata_load(flash, &metadata);
    if (rc == MB_OK) {
        return 1U;
    }
    if (rc != MB_E_METADATA) {
        /* A failed read may hide a newer invalidation. Keep the warning. */
        return 0U;
    }
    /* Golden 1.x writes FWMT/v4 at FF0000, independent of the new two-sector
     * layout's FE0000 base. Use command reads, never an unconfigured AXI alias. */
    if (flash->read(flash->context, MB_METADATA_B_OFFSET, &tmp,
                    (uint32_t)sizeof(tmp)) != 0) {
        return 0U;
    }
    if (tmp.magic != FW_UPDATE_METADATA_MAGIC ||
        tmp.version != FW_UPDATE_METADATA_VERSION ||
        tmp.length_bytes != (uint32_t)sizeof(tmp)) {
        return 0U;
    }
    calc_crc = crc32_finish(crc32_update(crc32_init(), &tmp,
                           sizeof(tmp) - sizeof(tmp.crc32)));
    return calc_crc == tmp.crc32 ? 1U : 0U;
}

/* Text-mono colors are software-owned settings. Display-mono/video-style
 * settings are
 * published to CPU1 through apple_fb_handoff's shared renderer word. */

static uint8_t text_mono_fg_color_get(void) { return g_text_mono_fg_color_shadow; }
static uint8_t text_mono_bg_color_get(void) { return g_text_mono_bg_color_shadow; }
static void    text_mono_set_colors(uint8_t fg, uint8_t bg)
{
    g_text_mono_fg_color_shadow = fg;
    g_text_mono_bg_color_shadow = bg;
}

static uint8_t display_mono_enable_get(void) { return g_display_mono_enable_shadow; }
static uint8_t display_mono_color_get(void)  { return g_display_mono_color_shadow; }
static uint8_t video_color_mode_get(void) { return g_video_color_mode_shadow; }
static uint8_t video7_auto_mono_enable_get(void) { return g_video7_auto_mono_enable_shadow; }
static uint8_t dhgr_col140m_enable_get(void) { return g_dhgr_col140m_enable_shadow; }
static int8_t clean_video_phase_cycles_get(void) { return g_clean_video_phase_cycles_shadow; }
static int8_t pal_video_phase_cycles_get(void) { return g_pal_video_phase_cycles_shadow; }

static void video_output_publish(void)
{
    apple_fb_video_settings_set(
        apple_video_settings_pack_border_full(
            g_display_mono_enable_shadow,
            g_display_mono_color_shadow,
            g_video_color_mode_shadow,
            g_video7_auto_mono_enable_shadow,
            g_dhgr_col140m_enable_shadow,
            g_clean_video_phase_cycles_shadow,
            g_pal_video_phase_cycles_shadow,
            g_border_enabled_shadow,
            g_border_color_shadow,
            g_border_flood_shadow));
}

static void ui_sync_video_color_mode(const config_menu_t *menu)
{
    if (apple_video_color_mode_is_pal_accurate(menu->video_color_mode) == 0U) {
        return;
    }
    const uint8_t mode = config_menu_effective_video_color_mode(menu);
    if (mode != g_video_color_mode_shadow) {
        g_video_color_mode_shadow = mode;
        video_output_publish();
        compositor_request_full_refresh();
    }
}

static void    display_mono_set(uint8_t enable, uint8_t color)
{
    g_display_mono_enable_shadow = (enable != 0U) ? 1U : 0U;
    g_display_mono_color_shadow  = apple_video_mono_color_clamp(color);
    video_output_publish();
}

static void video_output_set(uint8_t mono_enable,
                             uint8_t mono_color,
                             uint8_t color_mode,
                             uint8_t video7_auto_mono_enable,
                             uint8_t dhgr_col140m_enable,
                             int8_t clean_phase_cycles,
                             int8_t pal_phase_cycles)
{
    g_display_mono_enable_shadow = (mono_enable != 0U) ? 1U : 0U;
    g_display_mono_color_shadow = apple_video_mono_color_clamp(mono_color);
    g_video_color_mode_shadow = apple_video_color_mode_clamp(color_mode);
    g_video7_auto_mono_enable_shadow = (video7_auto_mono_enable != 0U) ? 1U : 0U;
    g_dhgr_col140m_enable_shadow = (dhgr_col140m_enable != 0U) ? 1U : 0U;
    g_clean_video_phase_cycles_shadow =
        apple_video_timing_phase_clamp(clean_phase_cycles);
    g_pal_video_phase_cycles_shadow =
        apple_video_timing_phase_clamp(pal_phase_cycles);
    video_output_publish();
}

static uint8_t scanlines_get(void) { return g_scanlines_mode_shadow; }
static void    scanlines_set(uint8_t mode)
{
    g_scanlines_mode_shadow = appletini_scanlines_clamp(mode);
    compositor_set_scanlines(g_scanlines_mode_shadow);
    screenshot_service_set_scanlines(g_scanlines_mode_shadow);
}

static uint8_t video_ghosting_get(void) { return g_video_ghosting_shadow; }
static void    video_ghosting_set(uint8_t strength)
{
    g_video_ghosting_shadow = appletini_video_ghosting_clamp(strength);
    compositor_set_video_ghosting(g_video_ghosting_shadow);
}

/* Keep the saved strength when Blur temporarily disables Glow on a IIgs. */
static uint8_t video_glow_effective(void)
{
    return config_menu_glow_locked(g_config_menu_state) ?
           APPLETINI_VIDEO_GLOW_OFF : g_video_glow_shadow;
}

static uint8_t video_blur_get(void) { return g_video_blur_shadow; }
static void    video_blur_set(uint8_t strength)
{
    g_video_blur_shadow = appletini_video_blur_clamp(strength);
    compositor_set_video_blur(g_video_blur_shadow);
    compositor_set_video_glow(video_glow_effective());
}

static uint8_t video_pixel_mask_get(void) { return g_video_pixel_mask_shadow; }
static void video_pixel_mask_set(uint8_t mode)
{
    g_video_pixel_mask_shadow = appletini_video_pixel_mask_clamp(mode);
    compositor_set_video_pixel_mask(g_video_pixel_mask_shadow);
}

static uint8_t video_glow_get(void) { return g_video_glow_shadow; }
static void    video_glow_set(uint8_t strength)
{
    g_video_glow_shadow = appletini_video_glow_clamp(strength);
    compositor_set_video_glow(video_glow_effective());
}

static uint8_t video_dot_bleed_get(void) { return g_video_dot_bleed_shadow; }
static void    video_dot_bleed_set(uint8_t level)
{
    g_video_dot_bleed_shadow = appletini_video_dot_bleed_clamp(level);
    compositor_set_video_dot_bleed(g_video_dot_bleed_shadow);
}

static uint8_t format_badge_get(void) { return g_format_badge_shadow; }
static void    format_badge_set(uint8_t enabled)
{
    g_format_badge_shadow = (enabled != 0u) ? 1u : 0u;
    compositor_set_format_badge(g_format_badge_shadow);
}

static void border_set(uint8_t enabled, uint8_t color, uint8_t flood)
{
    g_border_enabled_shadow = (enabled != 0u) ? 1u : 0u;
    g_border_color_shadow = apple_video_iigs_border_color_clamp(color);
    g_border_flood_shadow = (flood != 0u) ? 1u : 0u;
    video_output_publish();
    compositor_set_border(g_border_enabled_shadow, g_border_flood_shadow);
}

static void menu_chime_play(void)
{
    REG_WRITE(CARD_CTRL_MENU_CHIME_REG, 1U);
}

static void audio_apply_config(void)
{
    (void)g_audio_enable;
    (void)g_audio_mute;
    (void)g_audio_tone_hz;
    (void)g_audio_amp;
}

static uint8_t ui_apple_video_50hz(const config_menu_t *menu)
{
    return (menu != NULL && menu->platform.is_apple_video_50hz != NULL) ?
        menu->platform.is_apple_video_50hz(menu->platform.ctx) : 0U;
}

static int control_get_snapshot(void *ctx, uart_control_snapshot_t *snapshot)
{
    (void)ctx;
    if (snapshot == NULL || g_ui_state == NULL) {
        return -1;
    }

    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->frame_count = g_ui_state->frame;
    snapshot->key_count = g_ui_state->key_count;
    if (g_config_menu_state != NULL) {
        snapshot->config_boot_device = g_config_menu_state->boot_device;
        snapshot->config_boot_timeout_mode = g_config_menu_state->boot_timeout_mode;
        snapshot->config_disk2_slot6_enabled =
            g_config_menu_state->disk2_slot6_enabled;
        snapshot->config_settings_loaded = g_config_menu_state->settings_loaded;
        snapshot->config_session_only = g_config_menu_state->session_only;
    }
    snapshot->vsync_enable = (uint8_t)(ui_vsync_enable ? 1 : 0);
    snapshot->scanlines_mode = scanlines_get();
    snapshot->text_mono_fg_color = text_mono_fg_color_get();
    snapshot->text_mono_bg_color = text_mono_bg_color_get();
    snapshot->display_mono_enable = display_mono_enable_get();
    snapshot->display_mono_color = display_mono_color_get();
    snapshot->apple_fb_slot = g_compositor_last_apple_slot;
    snapshot->apple_fb_mode = g_compositor_last_apple_mode;
    snapshot->apple_video_50hz = ui_apple_video_50hz(g_config_menu_state);
    snapshot->fps_x100 = g_fps_x100;
    snapshot->apple_fps_x100 = g_apple_fps_x100;
    snapshot->apple_fb_blits = g_compositor_apple_frames_drawn;
    snapshot->compositor_frames_published = g_compositor_frames_published;
    snapshot->compositor_frames_skipped = g_compositor_frames_skipped;
    snapshot->fb_frame_count = REG_READ(FB_STATUS_REG);
    snapshot->fb_last_latched = REG_READ(FB_LAST_LATCHED_REG);
    snapshot->i2c_ready = g_i2c_ready;
    snapshot->tmp102_ready = g_tmp102_ready;
    snapshot->temp = g_temp;
    snapshot->rtc = g_rtc;
    snapshot->audio_enable = g_audio_enable;
    snapshot->audio_mute = g_audio_mute;
    snapshot->audio_tone_hz = g_audio_tone_hz;
    snapshot->audio_amp = g_audio_amp;
    snapshot->audio_clkcnt = 0;
    snapshot->audio_q3lvl = 0;
    snapshot->audio_q3tog = 0;
    snapshot->updater_meta_valid = g_update_meta_valid;
    memset(snapshot->updater_golden_version, 0, sizeof(snapshot->updater_golden_version));
    memset(snapshot->updater_firmware_version, 0, sizeof(snapshot->updater_firmware_version));
    (void)snprintf(snapshot->updater_golden_version, sizeof(snapshot->updater_golden_version),
                   "%s", g_installed_golden_version);
    (void)snprintf(snapshot->updater_firmware_version, sizeof(snapshot->updater_firmware_version),
                   "%s", APPLETINI_FIRMWARE_IMAGE_VERSION_FULL);
    return 0;
}

static int control_set_rtc(void *ctx, const rtc_pcf8563_time_t *t)
{
    (void)ctx;
    if (!g_i2c_ready || t == NULL) {
        return -1;
    }
    if (rtc_pcf8563_write_time(&g_i2c, t) != 0) {
        return -1;
    }
    g_rtc = *t;
    g_rtc.valid = 1U;
    g_rtc.status = 0U;
    no_slot_clock_control_publish_rtc(&g_rtc);
    g_rtc_write_pending = 1U;
    return 0;
}

static void control_set_vsync(void *ctx, uint8_t enable)
{
    (void)ctx;
    ui_vsync_enable = (enable != 0U) ? 1 : 0;
}

static void control_set_scanlines(void *ctx, uint8_t mode)
{
    (void)ctx;
    scanlines_set(mode);
}

static void control_set_video_ghosting(void *ctx, uint8_t strength)
{
    (void)ctx;
    video_ghosting_set(strength);
}

static void control_set_video_blur(void *ctx, uint8_t strength)
{
    (void)ctx;
    video_blur_set(strength);
}

static void control_set_video_tone(void *ctx, video_tone_t tone)
{
    (void)ctx;
    compositor_set_video_tone(tone);
}

static void control_set_video_pixel_mask(void *ctx, uint8_t mode)
{
    (void)ctx;
    video_pixel_mask_set(mode);
}

static void control_set_video_glow(void *ctx, uint8_t strength)
{
    (void)ctx;
    video_glow_set(strength);
}

static void control_set_video_dot_bleed(void *ctx, uint8_t level)
{
    (void)ctx;
    video_dot_bleed_set(level);
}

static void control_set_format_badge(void *ctx, uint8_t enabled)
{
    (void)ctx;
    format_badge_set(enabled);
}

static uint32_t card_control_normalize_slot_mask(uint32_t slot_mask)
{
    return (slot_mask & CARD_CTRL_SLOT_ENABLE_VALID_MASK) |
           CARD_CTRL_SLOT_ENABLE_REQUIRED_MASK;
}

static uint8_t control_onee_isolated(void)
{
    return onee_service_isolation_confirmed();
}

static uint8_t control_iigs_virtual_slots_active(void)
{
    return (boot_menu_service_iigs_slot_map() & CARD_CTRL_IIGS_SLOT_MAP_VALID_BIT) != 0U &&
           (REG_READ(CARD_CTRL_IIGS_PROFILE_REG) & CARD_CTRL_IIGS_CONFIRMED_BIT) != 0U;
}

static void card_control_sync_slot_mask_from_hw(void)
{
    g_card_slot_enable_mask =
        card_control_normalize_slot_mask(REG_READ(CARD_CTRL_SLOT_ENABLE_REG));
    g_card_slot_effective_mask = g_card_slot_enable_mask;
}

static void card_control_apply_slot_policy(void)
{
    const uint8_t onee_isolated = control_onee_isolated();
    const uint8_t iigs_virtual_slots = onee_isolated == 0U &&
        control_iigs_virtual_slots_active() != 0U;
    uint32_t capable = g_card_slot_enable_mask;
    uint32_t effective = 0U;
    uint32_t pl_mask;
    uint8_t slot;

    if (onee_isolated == 0U && g_slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 &&
        boot_menu_service_host_bus_master_allowed() == 0U) {
        capable &= ~(1UL << 5);
    }
    if (onee_isolated != 0U) {
        effective = capable;
    } else {
        for (slot = 1U; slot <= 7U; ++slot) {
            if (boot_menu_service_slot_io_allowed(slot) != 0U ||
                boot_menu_service_slot_rom_allowed(slot) != 0U) {
                effective |= capable & (1UL << slot);
            }
        }
    }
    /* On the GS the FPGA applies live ownership to the requested cards
     * before every access, including a remap between CPU0 polls. Bit 7 in
     * this register also enables the separate bootstrap responder. */
    pl_mask = http_service_filter_slot_mask(iigs_virtual_slots != 0U ? capable : effective);
    g_card_slot_effective_mask = effective;
    REG_WRITE(CARD_CTRL_SLOT_ENABLE_REG, pl_mask | CARD_CTRL_SLOT_ENABLE_REQUIRED_MASK);
}

static void card_control_write_slot_mask(uint32_t slot_mask)
{
    g_card_slot_enable_mask = card_control_normalize_slot_mask(slot_mask);
    card_control_apply_slot_policy();
}

static uint8_t card_control_read_apple_reset_seq(void)
{
    return (uint8_t)(REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) &
                     CARD_CTRL_APPLE_RESET_SEQ_MASK);
}

static uint8_t disk2_sound_volume_clamp(uint8_t volume)
{
    return (volume > CARD_CTRL_DISK2_SOUND_MAX_VOLUME) ?
        CARD_CTRL_DISK2_SOUND_MAX_VOLUME : volume;
}

static uint8_t g_disk2_sound_volume = CARD_CTRL_DISK2_SOUND_DEFAULT_VOLUME;
static uint8_t g_disk2_sound_samples_ready = 0U;

static uint32_t card_control_pack_disk2_sound_control(uint8_t volume)
{
    const uint8_t clamped = disk2_sound_volume_clamp(volume);

    if (clamped == 0U) {
        return 0U;
    }
    return CARD_CTRL_DISK2_SOUND_ENABLE_BIT |
        ((uint32_t)clamped << CARD_CTRL_DISK2_SOUND_VOLUME_SHIFT);
}

static void card_control_write_disk2_sound_volume(uint8_t volume)
{
    g_disk2_sound_volume = disk2_sound_volume_clamp(volume);
    REG_WRITE(CARD_CTRL_DISK2_SOUND_CONTROL_REG,
              g_disk2_sound_samples_ready != 0U ?
                  card_control_pack_disk2_sound_control(g_disk2_sound_volume) :
                  0U);
}

static void card_control_pulse_disk2_sound_event(uint8_t event)
{
    const uint32_t event_nibble =
        ((uint32_t)(event & CARD_CTRL_DISK2_SOUND_EVENT_MASK) <<
         CARD_CTRL_DISK2_SOUND_EVENT_SHIFT);

    if (g_disk2_sound_samples_ready == 0U) {
        return;
    }
    REG_WRITE(CARD_CTRL_DISK2_SOUND_CONTROL_REG,
              card_control_pack_disk2_sound_control(g_disk2_sound_volume) |
              event_nibble);
}

static void card_control_publish_disk2_sound_samples(void)
{
    const uintptr_t sample_addr = (uintptr_t)disk2_sound_samples;

    Xil_DCacheFlushRange((INTPTR)sample_addr, (INTPTR)DISK2_SOUND_SAMPLE_BYTES);
    REG_WRITE(CARD_CTRL_DISK2_SOUND_BASE_REG, (uint32_t)sample_addr);
    g_disk2_sound_samples_ready = 1U;
    card_control_write_disk2_sound_volume(g_disk2_sound_volume);
}

static void card_control_prepare_disk2_sound_samples(void)
{
    g_disk2_sound_samples_ready = 0U;
    REG_WRITE(CARD_CTRL_DISK2_SOUND_CONTROL_REG, 0U);
    REG_WRITE(CARD_CTRL_DISK2_SOUND_BASE_REG,
              (uint32_t)(uintptr_t)disk2_sound_samples);
}

static void card_control_sync_apple_reset_seq(void)
{
    g_apple_reset_seq_last = card_control_read_apple_reset_seq();
    g_apple_reset_seq_valid = 1U;
}

static void card_control_init(void)
{
    card_control_sync_slot_mask_from_hw();
    card_control_write_slot_mask(g_card_slot_enable_mask);
    card_control_prepare_disk2_sound_samples();
    card_control_sync_apple_reset_seq();
    no_slot_clock_control_init();
}

static void card_control_mark_cpu0_ready(void)
{
    REG_WRITE(RESET_RELEASE_REG, RESET_RELEASE_CPU0_READY_BIT);
}

static void control_apply_slot5_service(uint8_t enable)
{
    const bool virtual_slots_active = control_iigs_virtual_slots_active() != 0U;
    const bool active = enable != 0U &&
        ((g_card_slot_effective_mask & (1UL << 5)) != 0U || virtual_slots_active);
    const bool z80_active = active && g_slot5_processor == CONFIG_SLOT5_PROCESSOR_Z80;
    const bool pct_active = active && g_slot5_processor == CONFIG_SLOT5_PROCESSOR_TRANSPORTER;
    const bool ad8088_active = active && g_slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 &&
        (boot_menu_service_host_bus_master_allowed() != 0U || control_onee_isolated() != 0U);

    /* A temporary GS remap closes the FPGA apertures. Keep the selected
     * private processor running until its configuration or identity changes. */
    if (applicard_service_is_enabled() != (uint8_t)z80_active) {
        applicard_service_set_enabled((uint8_t)z80_active);
    }
    if (ad8088_service_is_enabled() != (uint8_t)ad8088_active) {
        ad8088_service_set_enabled((uint8_t)ad8088_active);
    }
    pc_transporter_service_set_enabled(pct_active);
}

static void control_set_slot5_processor(void *ctx, uint8_t processor)
{
    const uint8_t enabled =
        ((g_card_slot_enable_mask & (1UL << 5)) != 0U) ? 1U : 0U;
    const uint8_t next = processor < CONFIG_SLOT5_PROCESSOR_COUNT ?
        processor : CONFIG_SLOT5_PROCESSOR_Z80;

    (void)ctx;
    const uint32_t mode = next == CONFIG_SLOT5_PROCESSOR_TRANSPORTER ?
        APPLICARD_MODE_TRANSPORTER : next == CONFIG_SLOT5_PROCESSOR_AD8088 ?
        APPLICARD_MODE_AD8088 : APPLICARD_MODE_Z80;

    if (g_slot5_processor == next && REG_READ(APPLICARD_REG_MODE) == mode) {
        control_apply_slot5_service(enabled);
        return;
    }
    g_slot5_processor = next;
    control_apply_slot5_service(0U);
    if (g_slot5_processor == CONFIG_SLOT5_PROCESSOR_TRANSPORTER) {
        pc_transporter_service_init(UART0_BASE);
    }
    REG_WRITE(APPLICARD_REG_MODE, mode);
    card_control_apply_slot_policy();
    control_apply_slot5_service(enabled);
}

static void control_apply_disk2_policy(void)
{
    const uint32_t disk2_bit = 1UL << CARD_CTRL_SLOT_DISK2;

    vtw_service_set_disk2_config_enabled(
        (g_card_slot_effective_mask & disk2_bit) != 0U ||
        (control_iigs_virtual_slots_active() != 0U && (g_card_slot_enable_mask & disk2_bit) != 0U));
}

static void control_set_slot_enabled(void *ctx, uint8_t slot, uint8_t enable)
{
    uint32_t slot_mask;
    uint32_t slot_bit;

    (void)ctx;
    if (slot == 0U || slot > 7U) {
        return;
    }
    slot_bit = 1UL << slot;
    slot_mask = g_card_slot_enable_mask;
    if (enable != 0U) {
        slot_mask |= slot_bit;
    } else {
        slot_mask &= ~slot_bit;
    }
#ifdef APPLETINI_HTTP_SERVICE
    if (slot == 1U && ((slot_mask ^ g_card_slot_enable_mask) & slot_bit) != 0U) {
        g_online_update_network_probe_after = 0U;
        g_online_update_queue_deadline = 0U;
        online_update_set_check_wait(enable ? ONLINE_UPDATE_WAIT_QUEUED : ONLINE_UPDATE_WAIT_NONE);
    }
#endif
    card_control_write_slot_mask(slot_mask);
    if (slot == 5U) {
        /* Slot 5 is a mutually exclusive Z80/8088 personality. */
        control_apply_slot5_service(enable);
    }
    if (slot == 6U) {
        control_apply_disk2_policy();
    }
}

static void control_set_slot2_card(void *ctx, uint8_t card)
{
    slot2_gamepad_snapshot_t state;
    card = card < SLOT2_CARD_COUNT ? card : SLOT2_CARD_OFF;
    slot2_gamepad_service_get_snapshot(&state);
    /* Remove the old card only when its type changes. Reapplying unrelated
     * menu settings must not reset an initialized mouse. */
    if (state.card != card) {
        control_set_slot_enabled(ctx, 2U, 0U);
    }
    slot2_gamepad_service_set_card(card);
    const uint8_t supported = card == SLOT2_CARD_PHASOR ? slot2_phasor_available() :
        (card == SLOT2_CARD_MOUSE || state.available);
    control_set_slot_enabled(ctx, 2U,
        (uint8_t)(card != SLOT2_CARD_OFF && supported));
    if (card >= SLOT2_CARD_FOUR_PLAY && !supported) {
        uart_puts(UART0_BASE, card == SLOT2_CARD_PHASOR ?
            "[slot2] Phasor requires updated FPGA firmware\r\n" :
            "[slot2] Gamepad card requires updated FPGA firmware\r\n");
    }
}

static uint8_t control_slot2_phasor_available(void *ctx)
{
    (void)ctx;
    return slot2_phasor_available();
}

static void control_set_slot2_player_devices(void *ctx, const uint8_t devices[4])
{
    (void)ctx;
    slot2_gamepad_service_set_player_devices(devices);
}

static const char *boot_debug_handoff_name(uint32_t handoff)
{
    switch (handoff) {
    case BOOT_MENU_HANDOFF_DISK2:
        return "DISK2";
    case BOOT_MENU_HANDOFF_SMARTPORT:
        return "SMARTPORT";
    default:
        return "INVALID";
    }
}

static const char *boot_debug_slot7_mode_name(uint32_t mode)
{
    switch (mode) {
    case 0U:
        return "BOOTMENU";
    case 1U:
        return "SMARTPORT";
    default:
        return "UNKNOWN";
    }
}

static void boot_debug_log_snapshot(const char *label)
{
    char line[192];
    boot_menu_debug_snapshot_t snap;
    const uint32_t slot_mask_raw = REG_READ(CARD_CTRL_SLOT_ENABLE_REG);
    const uint32_t slot_mask_norm = card_control_normalize_slot_mask(slot_mask_raw);
    uint32_t handoff_mode;
    uint32_t slot7_mode;
    uint32_t handoff_pending;
    uint32_t apple_status;

    boot_menu_service_debug_snapshot(&snap);
    handoff_mode = snap.handoff_mode_word & 0x3U;
    slot7_mode = (snap.handoff_mode_word >> 2U) & 0x3U;
    handoff_pending = (snap.handoff_mode_word >> 7U) & 0x1U;
    apple_status = snap.apple_status_byte & 0xFFU;
    if (label == NULL) {
        label = "boot";
    }

    (void)snprintf(line,
                   sizeof(line),
                   "[bootdbg] %s slot_mask raw=0x%08lX norm=0x%08lX request=0x%08lX effective=0x%08lX slot6=%lu\r\n",
                   label,
                   (unsigned long)slot_mask_raw,
                   (unsigned long)slot_mask_norm,
                   (unsigned long)g_card_slot_enable_mask,
                   (unsigned long)g_card_slot_effective_mask,
                   (unsigned long)((slot_mask_norm >> CARD_CTRL_SLOT_DISK2) & 0x1U));
    uart_puts(UART0_BASE, line);

    (void)snprintf(line,
                   sizeof(line),
                   "[bootdbg] %s boot_regs status=0x%08lX timeout=0x%08lX handoff=0x%08lX mode=%s slot7=%s pending=%lu\r\n",
                   label,
                   (unsigned long)snap.status_word,
                   (unsigned long)snap.timeout_ticks,
                   (unsigned long)snap.handoff_mode_word,
                   boot_debug_handoff_name(handoff_mode),
                   boot_debug_slot7_mode_name(slot7_mode),
                   (unsigned long)handoff_pending);
    uart_puts(UART0_BASE, line);

    (void)snprintf(line,
                   sizeof(line),
                   "[bootdbg] %s apple_status=0x%02lX disk2=%lu smartport=%lu eligible=%lu active=%lu timeout_or_closed=%lu\r\n",
                   label,
                   (unsigned long)apple_status,
                   (unsigned long)((apple_status >> 4U) & 0x1U),
                   (unsigned long)((apple_status >> 3U) & 0x1U),
                   (unsigned long)((apple_status >> 2U) & 0x1U),
                   (unsigned long)((apple_status >> 1U) & 0x1U),
                   (unsigned long)(apple_status & 0x1U));
    uart_puts(UART0_BASE, line);
}

static uint8_t control_get_slot_enabled(void *ctx, uint8_t slot)
{
    uint32_t slot_bit;

    (void)ctx;
    if (slot == 0U || slot > 7U) {
        return 0U;
    }
    slot_bit = 1UL << slot;
    return ((g_card_slot_enable_mask & slot_bit) != 0U) ? 1U : 0U;
}

static void control_set_phasor_pan(void *ctx, uint32_t pan_lo, uint32_t pan_hi)
{
    (void)ctx;
    REG_WRITE(CARD_CTRL_PHASOR_PAN_LO_REG, pan_lo & 0x00FFFFFFUL);
    REG_WRITE(CARD_CTRL_PHASOR_PAN_HI_REG, pan_hi);
}

static uint32_t phasor_audio_pack5(int8_t value)
{
    return ((uint32_t)(uint8_t)value) & 0x1FUL;
}

static void control_set_phasor_audio(void *ctx,
                                     int8_t bass,
                                     int8_t mid,
                                     int8_t treble,
                                     int8_t warmth,
                                     int8_t volume,
                                     int8_t ssi_volume_db,
                                     uint8_t psg_ay_mode,
                                     uint8_t mockingboard_only)
{
    uint32_t packed;

    (void)ctx;
    packed = phasor_audio_pack5(bass) |
             (phasor_audio_pack5(mid) << 5) |
             (phasor_audio_pack5(treble) << 10) |
             (phasor_audio_pack5(warmth) << 15) |
             (phasor_audio_pack5(volume) << 20) |
             (((uint32_t)(psg_ay_mode != 0U)) << 25) |
             (phasor_audio_pack5(ssi_volume_db) << CARD_CTRL_PHASOR_AUDIO_SSI_VOLUME_SHIFT);
    if (mockingboard_only != 0U) {
        packed |= CARD_CTRL_PHASOR_AUDIO_MOCKINGBOARD_ONLY_BIT;
    }
    REG_WRITE(CARD_CTRL_PHASOR_AUDIO_REG, packed);
}

static void control_set_mouse_sensitivity(void *ctx, uint8_t sensitivity)
{
    (void)ctx;
    usb_hid_service_set_sensitivity(sensitivity);
}

static void control_set_mouse_source(void *ctx, const usb_controller_identity_t *source)
{
    (void)ctx;
    usb_hid_service_set_mouse_source(source);
}

static void control_set_disk2_sound_volume(void *ctx, uint8_t volume)
{
    (void)ctx;
    card_control_write_disk2_sound_volume(volume);
}

static void control_play_disk2_sound_event(void *ctx, uint8_t event)
{
    (void)ctx;
    card_control_pulse_disk2_sound_event(event);
}

static void control_apply_clock_policy(void)
{
    const uint32_t clock_slots =
        (1UL << 2) | (1UL << 4) | (1UL << 6) | (1UL << 7);
    /* The GS FPGA checks the owning ROM at each clock access. Keep
     * configured features armed across temporary internal mappings. */
    const uint8_t allowed = (control_onee_isolated() != 0U ||
                             control_iigs_virtual_slots_active() != 0U) ?
        (((g_card_slot_enable_mask & clock_slots) != 0U) ? 1U : 0U) :
        ((((g_card_slot_enable_mask & (1UL << 2)) != 0U &&
           boot_menu_service_slot_rom_allowed(2U) != 0U) ||
          ((g_card_slot_enable_mask & (1UL << 4)) != 0U &&
           boot_menu_service_slot_rom_allowed(4U) != 0U) ||
          ((g_card_slot_enable_mask & (1UL << 6)) != 0U &&
           boot_menu_service_slot_rom_allowed(6U) != 0U) ||
          ((g_card_slot_enable_mask & (1UL << 7)) != 0U &&
           boot_menu_service_slot_rom_allowed(7U) != 0U)) ? 1U : 0U);
    const uint8_t effective =
        (g_clock_requested != 0U && allowed != 0U) ? 1U : 0U;

    if (effective != 0U) {
        no_slot_clock_control_publish_rtc(&g_rtc);
    }
    no_slot_clock_control_set_enabled(effective);
}

static void control_set_clock_enabled(void *ctx, uint8_t enable)
{
    (void)ctx;
    g_clock_requested = (enable != 0U) ? 1U : 0U;
    control_apply_clock_policy();
}

static void control_apply_supersprite_policy(void)
{
    /* Live read-modify-write of the feature register (bit 1), preserving the
     * no-slot-clock bit -- all feature-mask owners RMW from hardware. */
    uint32_t feat = REG_READ(CARD_CTRL_FEATURE_ENABLE_REG);
    const uint8_t effective =
        (g_supersprite_requested != 0U &&
         (boot_menu_service_slot_rom_allowed(7U) != 0U ||
          control_iigs_virtual_slots_active() != 0U || control_onee_isolated() != 0U)) ? 1U : 0U;

    if (effective != 0U) {
        feat |= CARD_CTRL_FEATURE_SUPERSPRITE_ENABLE_BIT;
    } else {
        feat &= ~CARD_CTRL_FEATURE_SUPERSPRITE_ENABLE_BIT;
    }
    REG_WRITE(CARD_CTRL_FEATURE_ENABLE_REG, feat);
}

static void control_set_supersprite_enabled(void *ctx, uint8_t enable)
{
    (void)ctx;
    g_supersprite_requested = (enable != 0U) ? 1U : 0U;
    control_apply_supersprite_policy();
}

static void control_apply_ssc_policy(void)
{
    /* Live read-modify-write of the feature register (bit 2); the virtual
     * SSC shares slot 1 with the Uthernet II, so it never touches the
     * slot-enable mask. */
    uint32_t feat = REG_READ(CARD_CTRL_FEATURE_ENABLE_REG);
    const uint8_t effective =
        (g_ssc_requested != 0U &&
         (boot_menu_service_slot_rom_allowed(1U) != 0U ||
          control_iigs_virtual_slots_active() != 0U || control_onee_isolated() != 0U)) ? 1U : 0U;

    if (effective != 0U) {
        feat |= CARD_CTRL_FEATURE_SSC_ENABLE_BIT;
    } else {
        feat &= ~CARD_CTRL_FEATURE_SSC_ENABLE_BIT;
    }
    REG_WRITE(CARD_CTRL_FEATURE_ENABLE_REG, feat);
}

static void control_set_ssc_enabled(void *ctx, uint8_t enable)
{
    (void)ctx;
    g_ssc_requested = (enable != 0U) ? 1U : 0U;
    control_apply_ssc_policy();
}

static void control_refresh_machine_policy(void)
{
    const uint32_t slot_map = boot_menu_service_iigs_slot_map();
    const uint8_t machine_mode = boot_menu_service_machine_mode();
    const uint8_t onee_isolated = control_onee_isolated();
    const uint32_t snapshot = slot_map | ((uint32_t)machine_mode << 9) |
                              ((uint32_t)onee_isolated << 15);
    const uint32_t changed = snapshot ^ g_host_policy_snapshot;
    const uint8_t slot5_requested =
        ((g_card_slot_enable_mask & (1UL << 5)) != 0U) ? 1U : 0U;

    if (changed == 0U) {
        return;
    }
    g_host_policy_snapshot = snapshot;
    card_control_apply_slot_policy();
    /* The middle byte holds map validity, host mode and isolation. During
     * slot-3 remaps only effective status changes. The FPGA closes each
     * aperture immediately, and the UART machine command reports the map. */
    if ((changed & 0x0000FF00U) == 0U && control_iigs_virtual_slots_active() != 0U) {
        return;
    }
    control_apply_slot5_service(slot5_requested);
    control_apply_disk2_policy();
    control_apply_clock_policy();
    control_apply_supersprite_policy();
    control_apply_ssc_policy();

    uart_puts(UART0_BASE, "machine: requested logical slots 0x");
    uart_puthex(UART0_BASE, g_card_slot_enable_mask);
    uart_puts(UART0_BASE, " effective slots 0x");
    uart_puthex(UART0_BASE, g_card_slot_effective_mask);
    uart_puts(UART0_BASE,
              onee_isolated != 0U ?
                  " ONE//e private bus enabled\r\n" :
                  (boot_menu_service_host_bus_master_allowed() != 0U ?
                       " host bus master enabled\r\n" :
                       " host bus master blocked\r\n"));
    if (machine_mode == CARD_MACHINE_MODE_IIGS && onee_isolated == 0U) {
        if ((slot_map & CARD_CTRL_IIGS_SLOT_MAP_VALID_BIT) == 0U) {
            uart_puts(UART0_BASE, "machine: IIgs slot ownership unknown; optional slots off\r\n");
            return;
        }
        uart_puts(UART0_BASE, "machine: IIgs C02D 0x");
        uart_puthex(UART0_BASE, slot_map & 0xFFU);
        uart_puts(UART0_BASE, " logical I/O 0x");
        uart_puthex(UART0_BASE, (slot_map >> CARD_CTRL_IIGS_SLOT_IO_SHIFT) & 0xFFU);
        uart_puts(UART0_BASE, " logical ROM 0x");
        uart_puthex(UART0_BASE, slot_map >> CARD_CTRL_IIGS_SLOT_ROM_SHIFT);
        uart_puts(UART0_BASE, "\r\n");
    }
}

static uint8_t menu_platform_get_scanlines(void *ctx)
{
    (void)ctx;
    return scanlines_get();
}

static uint8_t menu_platform_get_video_ghosting(void *ctx)
{
    (void)ctx;
    return video_ghosting_get();
}

static uint8_t menu_platform_get_video_blur(void *ctx)
{
    (void)ctx;
    return video_blur_get();
}

static uint8_t menu_platform_get_video_pixel_mask(void *ctx)
{
    (void)ctx;
    return video_pixel_mask_get();
}

static uint8_t menu_platform_get_video_glow(void *ctx)
{
    (void)ctx;
    return video_glow_get();
}

static uint8_t menu_platform_get_video_dot_bleed(void *ctx)
{
    (void)ctx;
    return video_dot_bleed_get();
}

static uint8_t menu_platform_get_format_badge(void *ctx)
{
    (void)ctx;
    return format_badge_get();
}

static void menu_platform_set_border(void *ctx,
                                     uint8_t enabled,
                                     uint8_t color,
                                     uint8_t flood)
{
    (void)ctx;
    border_set(enabled, color, flood);
}

static uint8_t menu_platform_get_border_enabled(void *ctx)
{
    (void)ctx;
    return g_border_enabled_shadow;
}

static uint8_t menu_platform_get_border_color(void *ctx)
{
    (void)ctx;
    return g_border_color_shadow;
}

static uint8_t menu_platform_get_border_flood(void *ctx)
{
    (void)ctx;
    return g_border_flood_shadow;
}

static void menu_platform_set_video_output(void *ctx,
                                           uint8_t mono_enable,
                                           uint8_t mono_color,
                                           uint8_t color_mode,
                                           uint8_t video7_auto_mono_enable,
                                           uint8_t dhgr_col140m_enable,
                                           int8_t clean_phase_cycles,
                                           int8_t pal_phase_cycles)
{
    (void)ctx;
    video_output_set(mono_enable,
                     mono_color,
                     color_mode,
                     video7_auto_mono_enable,
                     dhgr_col140m_enable,
                     clean_phase_cycles,
                     pal_phase_cycles);
}

static uint8_t menu_platform_get_video_output_mono(void *ctx)
{
    (void)ctx;
    return display_mono_enable_get();
}

static uint8_t menu_platform_get_video_output_mono_color(void *ctx)
{
    (void)ctx;
    return display_mono_color_get();
}

static uint8_t menu_platform_get_video_output_color_mode(void *ctx)
{
    (void)ctx;
    return video_color_mode_get();
}

static uint8_t menu_platform_get_video7_auto_mono_enabled(void *ctx)
{
    (void)ctx;
    return video7_auto_mono_enable_get();
}

static uint8_t menu_platform_get_dhgr_col140m_enabled(void *ctx)
{
    (void)ctx;
    return dhgr_col140m_enable_get();
}

static int8_t menu_platform_get_clean_video_phase_cycles(void *ctx)
{
    (void)ctx;
    return clean_video_phase_cycles_get();
}

static int8_t menu_platform_get_pal_video_phase_cycles(void *ctx)
{
    (void)ctx;
    return pal_video_phase_cycles_get();
}

static uint8_t menu_platform_is_apple_video_50hz(void *ctx)
{
    (void)ctx;
    return boot_menu_service_is_apple_video_50hz();
}

static void menu_platform_set_onee_video_50hz(void *ctx, uint8_t enable)
{
    (void)ctx;
    REG_WRITE(CARD_CTRL_ONEE_VIDEO_REG,
              (enable != 0U) ?
                  CARD_CTRL_ONEE_VIDEO_DESIRED_50HZ_BIT : 0U);
}

static uint8_t menu_platform_get_onee_video_50hz(void *ctx)
{
    (void)ctx;
    return ((REG_READ(CARD_CTRL_ONEE_VIDEO_REG) &
             CARD_CTRL_ONEE_VIDEO_DESIRED_50HZ_BIT) != 0U) ? 1U : 0U;
}

static uint8_t menu_platform_get_onee_video_active_50hz(void *ctx)
{
    (void)ctx;
    return ((REG_READ(CARD_CTRL_ONEE_VIDEO_REG) &
             CARD_CTRL_ONEE_VIDEO_ACTIVE_50HZ_BIT) != 0U) ? 1U : 0U;
}

static void menu_platform_set_boot_timeout(void *ctx, uint32_t ticks)
{
    (void)ctx;
    boot_menu_service_set_timeout_ticks(ticks);
}

static void menu_platform_set_boot_handoff(void *ctx, uint8_t handoff)
{
    (void)ctx;
    boot_menu_service_set_handoff((boot_menu_handoff_t)handoff);
}

static uint8_t menu_platform_set_onee_mode(void *ctx, uint8_t enable)
{
    (void)ctx;
    if (enable != 0U) {
        return onee_service_request_start();
    }
    onee_service_request_stop();
    return 1U;
}

static void menu_platform_restore_onee_mode_intent(void *ctx, uint8_t enable)
{
    (void)ctx;
    onee_service_restore_persisted(enable);
}

static uint8_t menu_platform_get_onee_mode_persist_update(void *ctx,
                                                           uint8_t *enable)
{
    (void)ctx;
    return onee_service_persist_update_pending(enable);
}

static void menu_platform_ack_onee_mode_persist_update(void *ctx,
                                                        uint8_t enable)
{
    (void)ctx;
    onee_service_persist_update_ack(enable);
}

static uint8_t menu_platform_get_onee_mode_state(void *ctx)
{
    (void)ctx;
    return (uint8_t)onee_service_state();
}

static uint32_t menu_platform_get_onee_mode_status(void *ctx)
{
    (void)ctx;
    return onee_service_status();
}

static uint8_t menu_platform_get_onee_restore_pending(void *ctx)
{
    (void)ctx;
    return onee_service_restore_pending();
}

/* One line per ONE//e stop or durable-OFF decision, with the raw PL status
 * word, so a session loss or a rewritten saved choice can be traced. */
static void onee_platform_log(void *ctx, const char *event, uint32_t status)
{
    (void)ctx;
    uart_puts(UART0_BASE, "onee: ");
    uart_puts(UART0_BASE, event);
    uart_puts(UART0_BASE, " status=0x");
    uart_puthex(UART0_BASE, status);
    uart_puts(UART0_BASE, "\r\n");
}

static uint8_t onee_runtime_start(void *ctx)
{
    (void)ctx;
    control_refresh_machine_policy();
    return vtw_service_onee_start(
        ((g_card_slot_effective_mask & (1UL << CARD_CTRL_SLOT_DISK2)) != 0U) ?
            1U : 0U);
}

static void onee_runtime_suspend(void *ctx)
{
    (void)ctx;
    vtw_service_onee_suspend();
}

static void onee_runtime_stop(void *ctx)
{
    (void)ctx;
    vtw_service_onee_stop();
}

static uint8_t onee_runtime_running(void *ctx)
{
    (void)ctx;
    return vtw_service_onee_running();
}

static uint8_t onee_ui_set_paused(void *ctx, uint8_t pause)
{
    (void)ctx;
    return vtw_service_onee_set_paused(pause);
}

static void onee_ui_set_input_policy(void *ctx,
                                     uint8_t fixed_mode,
                                     uint8_t blocked)
{
    (void)ctx;
    usb_hid_service_set_onee_fixed_mode(fixed_mode);
    usb_hid_service_set_onee_input_blocked(blocked);
}

static uint8_t onee_ui_input_released(void *ctx)
{
    (void)ctx;
    return usb_hid_service_all_input_released();
}

static int menu_platform_read_rtc(void *ctx, rtc_pcf8563_time_t *t)
{
    int rc;

    (void)ctx;
    if (!g_i2c_ready || t == NULL) {
        return -1;
    }
    rc = rtc_pcf8563_read_time(&g_i2c, t);
    if (rc == 0 && t->valid != 0U) {
        g_rtc = *t;
        no_slot_clock_control_publish_rtc(&g_rtc);
    }
    return rc;
}

static int menu_platform_write_rtc(void *ctx, const rtc_pcf8563_time_t *t)
{
    return control_set_rtc(ctx, t);
}

static int menu_platform_ethernet_read_config(void *ctx,
                                              uthernet2_network_config_t *config)
{
    (void)ctx;
    return uthernet2_read_network_config(config);
}

static uint8_t menu_platform_ethernet_update_busy(void)
{
#ifdef APPLETINI_HTTP_SERVICE
    const uint8_t owner = http_service_getowner();
    return (uint8_t)(online_update_active() || owner == HTTP_OWNER_UPDATE ||
        owner == HTTP_OWNER_COGS);
#else
    return 0U;
#endif
}

static int menu_platform_ethernet_write_config(void *ctx,
                                               const uthernet2_network_config_t *config)
{
    XTime started = 0U;
    int result;

    (void)ctx;
    if (menu_platform_ethernet_update_busy()) return -1;
    XTime_GetTime(&started);
    result = uthernet2_write_network_config(config);
    boot_timing_log("Ethernet config write", started);
    return result;
}

static int menu_platform_ethernet_test(void *ctx,
                                       uthernet2_test_result_t *result)
{
    (void)ctx;
    return uthernet2_test(result);
}

static int menu_platform_ethernet_dhcp_start(
    void *ctx,
    const uthernet2_network_config_t *initial,
    const uint8_t mac[UTHERNET2_MAC_LEN],
    char *detail,
    size_t detail_len)
{
    int result;

    (void)ctx;
    if (menu_platform_ethernet_update_busy()) {
        if (detail != NULL && detail_len != 0U)
            (void)snprintf(detail, detail_len, "FINISH OR CANCEL ONLINE UPDATE FIRST");
        return -1;
    }
    result = uthernet2_dhcp_start(mac, initial, detail, detail_len);
    if (result == 0) {
        XTime_GetTime(&g_ethernet_dhcp_started);
    }
    return result;
}

static int menu_platform_ethernet_dhcp_poll(
    void *ctx,
    uthernet2_network_config_t *lease,
    char *detail,
    size_t detail_len)
{
    int result;

    (void)ctx;
    result = uthernet2_dhcp_poll(lease, detail, detail_len);
    if (result != 0 && g_ethernet_dhcp_started != 0U) {
        boot_timing_log(result > 0 ?
                            "background DHCP acquired" :
                            "background DHCP failed",
                        g_ethernet_dhcp_started);
        g_ethernet_dhcp_started = 0U;
    }
    return result;
}

static void menu_platform_ethernet_dhcp_cancel(void *ctx)
{
    (void)ctx;
    uthernet2_dhcp_cancel();
    g_ethernet_dhcp_started = 0U;
}

static void control_set_text_mono_colors(void *ctx, uint8_t fg_color, uint8_t bg_color)
{
    (void)ctx;
    text_mono_set_colors(fg_color, bg_color);
}

static void control_set_display_mono(void *ctx, uint8_t enable, uint8_t color)
{
    (void)ctx;
    display_mono_set(enable, color);
}

static void control_set_audio_enable(void *ctx, uint8_t enable)
{
    (void)ctx;
    g_audio_enable = (enable != 0U) ? 1U : 0U;
    audio_apply_config();
}

static void control_set_audio_mute(void *ctx, uint8_t mute)
{
    (void)ctx;
    g_audio_mute = (mute != 0U) ? 1U : 0U;
    audio_apply_config();
}

static void control_set_audio_tone_hz(void *ctx, uint32_t tone_hz)
{
    (void)ctx;
    if (tone_hz == 0U) {
        tone_hz = 1U;
    }
    g_audio_tone_hz = tone_hz;
    audio_apply_config();
}

static void control_set_audio_amp(void *ctx, uint32_t amp)
{
    (void)ctx;
    g_audio_amp = amp;
    audio_apply_config();
}

static int control_sd_shared(const config_menu_t *menu)
{
    return !menu || g_shared_sd_active || g_usb0_sd_handover_pending ||
           menu->usb_save_failed || config_menu_usb0_sd_remote_active(menu) ||
           config_menu_ethernet_ftp_sd_remote_active(menu);
}

static int control_uart_sd_blocked(void)
{
    return control_sd_shared(g_config_menu_state) || g_firmware_switch_active ||
           g_golden_boot_update_request || g_firmware_switch_request != MB_PRODUCT_NONE ||
           smartport_service_has_pending() || disk2_service_fault(0) || disk2_service_fault(1);
}

static int control_smartport_reset_media(void *ctx)
{
    (void)ctx;
    if (control_uart_sd_blocked() || smartport_service_sync_sd()) return -1;
    return smartport_service_reset_media(SMARTPORT_SERVICE_ALL_DEVICES);
}

static void control_set_sdd_stream_enabled(void *ctx, uint8_t enable)
{
    (void)ctx;
    if (enable) {
        if (!usb_sdd_service_active()) {
            (void)usb_sdd_service_start();
        }
    } else {
        usb_sdd_service_stop();
    }
}

static void control_restore_shared_sd(void);

static int control_suspend_shared_sd(uint32_t suppressed_slots)
{
    g_shared_sd_saved_slot_mask = g_card_slot_enable_mask;
    card_control_write_slot_mask(g_card_slot_enable_mask & ~suppressed_slots);
    int rc = smartport_service_sync_sd();
    if (rc == 0) rc = disk2_service_suspend_sd();
    if (rc != 0) {
        card_control_write_slot_mask(g_shared_sd_saved_slot_mask);
        return rc;
    }
    smartport_service_suspend_sd();
    g_shared_sd_active = 1U;
    if (usb_storage_begin_share() != 0) {
        control_restore_shared_sd();
        return -1;
    }
    return 0;
}

static void control_restore_shared_sd(void)
{
    if (g_shared_sd_active == 0U) {
        return;
    }
    const int same_card = usb_storage_end_share();
    /* Disk II opens its paths on the volume registered by SmartPort. */
    const int smartport_rc = smartport_service_resume_sd();
    const int disk2_rc = disk2_service_resume_sd();
    if (disk2_rc != 0 || smartport_rc != 0) {
        xil_printf("sd: media restore disk2=%d smartport=%d\r\n", disk2_rc, smartport_rc);
    }
    card_control_write_slot_mask(g_shared_sd_saved_slot_mask);
    g_shared_sd_active = 0U;
    if (g_config_menu_state != NULL) {
        g_config_menu_state->sd_share_verified = same_card && !smartport_rc && !disk2_rc;
    }
}

static int control_set_usb0_sd_remote_mount(void *ctx, uint8_t enable)
{
    (void)ctx;
    const int discard = enable == CONFIG_USB_SD_DISCARD;
    if (discard) enable = 0;
    if (g_config_menu_state) g_config_menu_state->usb_handover_waiting = enable;
    if (enable) http_service_storage_busy(1U);
    /* Finish local ownership before handing the filesystem to the host. */
    if (screenshot_service_busy() != 0U) {
        (void)screenshot_service_cancel();
    }
    if (enable) {
#ifdef APPLETINI_HTTP_SERVICE
        cogs_service_cancel();
        if (online_update_active()) {
            menu_platform_cancel_online_update(NULL);
            if (online_update_active()) {
                g_usb0_sd_handover_pending = 1U;
                return 0;
            }
        }
#endif
        /* Keep the host detached until every local download FIL is closed.
         * Retry a failed close/unlink in the foreground while the menu shows
         * the pending mount; Escape still cancels the handover. */
        if (http_download_quiesce() != 0) {
            if (g_usb0_sd_handover_pending == 0U) {
                uart_puts(UART0_BASE,
                          "usb0 sd remote: waiting for download cleanup\r\n");
            }
            g_usb0_sd_handover_pending = 1U;
            return 0;
        }
        if (usb_sdd_service_active()) {
            usb_sdd_service_stop();
        }
        if (g_shared_sd_active != 0U) {
            return 0;
        }
        if (control_suspend_shared_sd(CARD_CTRL_SLOT_BIT(CARD_CTRL_SLOT_DISK2)) != 0) {
            if (g_usb0_sd_handover_pending == 0U) {
                uart_puts(UART0_BASE, "usb0 sd remote: waiting for Disk II writeback\r\n");
            }
            g_usb0_sd_handover_pending = 1U;
            return 0;
        }
        g_usb0_sd_handover_pending = 0U;
        usb_storage_service_connect();
        if (g_config_menu_state) g_config_menu_state->usb_handover_waiting = 0;
    } else {
        g_usb0_sd_handover_pending = 0U;
        if (discard) {
            if (usb_storage_service_discard() != 0) return -1;
        } else if (usb_storage_service_disconnect() < 0) {
            return -1;
        }
        control_restore_shared_sd();
        http_service_storage_busy(0U);
    }
    return 0;
}

static void control_poll_usb0_sd_handover(void)
{
    if (g_usb0_sd_handover_pending != 0U && http_download_quiesce() == 0) {
        control_set_usb0_sd_remote_mount(NULL, 1U);
    }
}

static int control_set_ethernet_ftp_sd_remote(void *ctx,
                                               uint8_t enable,
                                               char *detail,
                                               size_t detail_len)
{
    const uint32_t suppressed_slots =
        CARD_CTRL_SLOT_BIT(CARD_CTRL_SLOT_ETHERNET) |
        CARD_CTRL_SLOT_BIT(CARD_CTRL_SLOT_DISK2);

    (void)ctx;
    if (enable != 0U && (https_probe_active() || http_service_active() ||
#ifdef APPLETINI_HTTP_SERVICE
                        online_update_active() ||
#endif
                        http_download_active() || http_bench_active())) {
        if (detail != NULL && detail_len != 0U)
            (void)snprintf(detail, detail_len, "Finish the HTTP/S request first");
        return -1;
    }
    if (screenshot_service_busy() != 0U) {
        (void)screenshot_service_cancel();
    }
    if (enable != 0U) {
        if (ftp_sd_service_active() != 0U) {
            return 0;
        }
        if (g_shared_sd_active || g_usb0_sd_handover_pending) {
            if (detail != NULL && detail_len != 0U) {
                (void)snprintf(detail, detail_len, "Stop USB SD sharing first");
            }
            return -1;
        }
        const int rc = control_suspend_shared_sd(suppressed_slots);
        if (rc != 0) {
            if (detail != NULL && detail_len != 0U) {
                (void)snprintf(detail, detail_len, "FTP START FAILED: DISK II FLUSH RC=%d", rc);
            }
            return -1;
        }
        if (ftp_sd_service_start(detail, detail_len) != 0) {
            control_restore_shared_sd();
            return -1;
        }
        return 0;
    }

    ftp_sd_service_stop();
    control_restore_shared_sd();
    if (detail != NULL && detail_len != 0U) {
        (void)snprintf(detail, detail_len, "SD CARD FTP SHARING STOPPED");
    }
    return 0;
}

static void control_set_applicard_resource_max(void *ctx, uint8_t maximum)
{
    (void)ctx;
    applicard_service_set_wall_cap(maximum != 0U ?
                                   APPLICARD_WALL_CAP_MAX_US :
                                   APPLICARD_WALL_CAP_STANDARD_US);
    ad8088_service_set_wall_cap(maximum != 0U ?
                                AD8088_WALL_CAP_MAX_US :
                                AD8088_WALL_CAP_STANDARD_US);
    pc_transporter_service_set_maximum_speed(maximum != 0U);
}

static void control_set_vtw_config(void *ctx,
                                   uint8_t enable,
                                   uint8_t ignore_c074,
                                   uint8_t disable_disk2_accel)
{
    (void)ctx;
    vtw_service_set_ignore_c074(ignore_c074);
    vtw_service_set_disk2_accel_disabled(disable_disk2_accel);
    vtw_service_set_enabled(enable);
}

static void control_set_vtw_speed(void *ctx, vtw_cpu_t cpu, vtw_speed_t speed, uint8_t force)
{
    (void)ctx;
    vtw_service_configure_speed(cpu, speed.mode, speed.divider, force);
}

static void control_set_vtw_turbo_enabled(void *ctx, uint8_t enable)
{
    (void)ctx;
    vtw_service_set_turbo_enabled(enable);
}

static void control_set_vtw_cpu(void *ctx, vtw_cpu_t cpu)
{
    (void)ctx;
    vtw_service_set_cpu(cpu);
}

static void control_set_vtw_slug_key_enabled(void *ctx, uint8_t enable)
{
    (void)ctx;
    vtw_service_set_slug_enabled(enable);
}

static void control_set_vtw_iiplus_buttons(void *ctx, uint8_t use_real)
{
    (void)ctx;
    vtw_service_set_iiplus_buttons(use_real);
}

static void control_set_vtw_slowdown(void *ctx, uint16_t region_mask,
                                     uint16_t cycles)
{
    (void)ctx;
    vtw_service_set_slowdown(region_mask, cycles);
}

static void control_refresh_usb1(void *ctx)
{
    (void)ctx;
    /* Tear the USB1 host down and bring it back up: usbh_deinitialize()
     * drops the hub/root port/HC, usbh_initialize() resets the controller
     * and restarts enumeration. Devices that missed the power-on window
     * re-enumerate as the main loop continues to pump usb_hid_service_poll().
     */
    uart_puts(UART0_BASE, "usb1: config-triggered re-enumeration\r\n");
    if (!usb_hid_service_shutdown_failed()) {
        usb_hid_service_stop();
        if (usb_hid_service_shutdown_failed()) return;
    }
    usb_hid_service_start();
}

static int menu_platform_set_smartport_image(void *ctx, uint8_t device, const char *path)
{
    (void)ctx;
    return smartport_service_set_image_path(device, path);
}

static int menu_platform_reset_smartport_media(void *ctx, uint8_t device)
{
    (void)ctx;
    return smartport_service_reset_media(device);
}

static int menu_platform_set_disk2_image(void *ctx, uint8_t drive, const char *path)
{
    (void)ctx;
    return disk2_service_set_image_path(drive, path);
}

static int control_disk2_reset_media(void *ctx, uint8_t drive)
{
    (void)ctx;
    return disk2_service_reset_media(drive);
}

static uint8_t menu_platform_get_disk2_image_read_only(void *ctx, uint8_t drive)
{
    disk2_image_info_t info;

    (void)ctx;
    if (disk2_service_get_image_info(drive, &info) != 0 || info.present == 0U) {
        return 0U;
    }
    return (info.read_only != 0U) ? 1U : 0U;
}

static int control_smartport_read_block(void *ctx,
                                        uint32_t block_num,
                                        uint8_t *buffer,
                                        uint32_t count,
                                        uint32_t *actual_out)
{
    (void)ctx;
    if (control_uart_sd_blocked()) return -1;
    return smartport_service_read_block(1U, block_num, buffer, count, actual_out);
}

static int control_write_multiboot_checked(uint32_t value)
{
    int rc;

    REG_WRITE(0xF8000008U, 0x0000DF0DU);
    REG_WRITE(0xF800702CU, value & 0x1FFFU);
    __asm__ volatile ("dsb sy" ::: "memory");
    rc = (REG_READ(0xF800702CU) & 0x1FFFU) == (value & 0x1FFFU) ? 0 : -1;
    REG_WRITE(0xF8000004U, 0x0000767BU);
    __asm__ volatile ("dsb sy" ::: "memory");
    return rc;
}

static int control_prepare_golden_boot(uint32_t offset, uint32_t *previous)
{
    *previous = REG_READ(0xF800702CU);
    if ((offset & 0x7FFFU) != 0U || offset / 0x8000U > 0x1FFFU) {
        return -1;
    }
    return control_write_multiboot_checked(offset / 0x8000U);
}

static void control_reboot_preselected_golden(void)
{
    /* The boot offset has already passed readback before services stop. */
    REG_WRITE(0xF8000008U, 0x0000DF0DU);
    __asm__ volatile ("dsb sy" ::: "memory");
    REG_WRITE(0xF8000200U, 0x00000001U);
    __asm__ volatile ("dsb sy" ::: "memory");
    REG_WRITE(0xF8000004U, 0x0000767BU);
    for (;;) {
        __asm__ volatile ("wfi");
    }
}

static void control_refresh_multiboot(void)
{
    memset(&g_multiboot_status, 0, sizeof(g_multiboot_status));
    g_multiboot_status_valid =
        mb_platform_status_ui(MB_PRODUCT_APPLETINI, &g_multiboot_status) == MB_OK;
}

static void control_refresh_installed_golden(void)
{
    if (mb_platform_golden_version_cached(g_installed_golden_version,
                                         sizeof(g_installed_golden_version)) != MB_OK) {
        (void)snprintf(g_installed_golden_version,
                       sizeof(g_installed_golden_version), "Unknown");
    }
}

static void menu_platform_get_golden_boot_version(void *ctx, char *dst, size_t cap)
{
    (void)ctx;
    if (dst != NULL && cap != 0U) {
        (void)snprintf(dst, cap, "%s", g_installed_golden_version);
    }
}

static uint8_t menu_platform_get_golden_boot_file_present(void *ctx)
{
    FILINFO info;

    (void)ctx;
    /* These services own the volume exclusively while active. */
    if (g_config_menu_state == NULL ||
        config_menu_usb0_sd_remote_active(g_config_menu_state) != 0U ||
        config_menu_ethernet_ftp_sd_remote_active(g_config_menu_state) != 0U) {
        return 0U;
    }
    return (f_stat("0:/BOOT.BIN", &info) == FR_OK &&
            (info.fattrib & AM_DIR) == 0U) ? 1U : 0U;
}

static uint8_t control_legacy_update_allowed(void)
{
    if (control_onee_isolated() != 0U) {
        return 1U;
    }
    /* The boot ROM itself is running in the initial menu. Only that phase
     * may assert RESET after confirmation; a menu reopened after storage
     * handoff must not reset the running Apple or discard its bus traffic. */
    return (boot_menu_service_host_bus_master_allowed() != 0U &&
            boot_menu_service_initial_menu_active() != 0U) ? 1U : 0U;
}

static uint8_t menu_platform_get_multiboot_status(void *ctx,
                                                  uint8_t *present_mask,
                                                  uint32_t *default_product)
{
    (void)ctx;
    *present_mask = (g_multiboot_status.appletini_present != 0U ? 1U : 0U) |
                   (g_multiboot_status.multitini_present != 0U ? 2U : 0U);
    *default_product = g_multiboot_status.default_product;
    return (g_multiboot_status_valid != 0U &&
            g_multiboot_status.golden_available != 0U) ? 1U : 0U;
}

static int menu_platform_set_startup_firmware(void *ctx, uint32_t product)
{
    int rc;

    (void)ctx;
    rc = mb_platform_set_default(product);
    control_refresh_multiboot();
    return rc;
}

static int menu_platform_request_firmware_switch(void *ctx, uint32_t target)
{
    (void)ctx;
    if ((target != MB_PRODUCT_MULTITINI &&
         target != CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER) ||
        g_firmware_switch_request != MB_PRODUCT_NONE ||
        g_golden_boot_update_request != 0U || g_firmware_switch_active != 0U ||
        g_firmware_switch_fault != 0U) {
        return -1;
    }
    /* Process this after input dispatch, outside the USB stack and drawing. */
    g_firmware_switch_request = target;
    return 0;
}

/* A release lookup needs the card's NIC, but never takes over the Apple
 * bus or resets the host. Keep the GS exception in the initial menu. */
static uint8_t control_gs_update_check_allowed(void)
{
    return (uint8_t)(boot_menu_service_machine_id() == 4U &&
        control_iigs_virtual_slots_active() && boot_menu_service_initial_menu_active());
}

static uint8_t control_iigs_reboot_ready(void);

static uint8_t control_gs_update_allowed(void)
{
    return (uint8_t)(config_menu_is_active(g_config_menu_state) &&
        !control_onee_isolated() && control_gs_update_check_allowed() &&
        !control_sd_shared(g_config_menu_state) && !vtw_service_boot_start_pending() &&
        !vtw_service_boot_handoff_pending() && control_iigs_reboot_ready());
}

static uint8_t menu_platform_get_golden_boot_update_allowed(void *ctx)
{
    (void)ctx;
    return control_legacy_update_allowed() || control_gs_update_allowed();
}

static int menu_platform_request_golden_boot_update(void *ctx)
{
    (void)ctx;
    if (g_golden_boot_update_request != 0U ||
        g_firmware_switch_request != MB_PRODUCT_NONE ||
        g_firmware_switch_active != 0U || g_firmware_switch_fault != 0U) {
        return -1;
    }
    /* Keep the approved reset path across deferred input dispatch. */
    const uint8_t gs = !control_legacy_update_allowed();
    if (gs && !control_gs_update_allowed()) return -1;
    g_golden_boot_update_gs = gs;
    g_golden_boot_update_request = 1U;
    return 0;
}

static uint8_t control_online_update_ethernet_enabled(const config_menu_t *menu)
{
    const uint32_t ethernet = 1UL << 1;
    /* The IIgs can keep its internal printer in slot 1. CPU0 can still
     * claim the configured NIC without exposing Uthernet to the Apple. */
    return (uint8_t)(menu != NULL && menu->ethernet_slot1_enabled != 0U &&
        ((g_card_slot_effective_mask & ethernet) != 0U ||
         ((g_card_slot_enable_mask & ethernet) != 0U && control_gs_update_check_allowed())));
}

#ifdef APPLETINI_HTTP_SERVICE
static uint8_t control_online_update_kind_allowed(uint8_t kind)
{
    if (kind >= ONLINE_UPDATE_KIND_COUNT) return 0U;
    if (control_legacy_update_allowed()) return 1U;
    return control_gs_update_allowed();
}

static uint8_t menu_platform_get_online_update_allowed(void *ctx, uint8_t kind)
{
    (void)ctx;
    return control_online_update_kind_allowed(kind);
}

static void menu_platform_get_online_update_status(void *ctx,
                                                   online_update_snapshot_t *status)
{
    (void)ctx;
    online_update_status(status);
}

static uint8_t control_online_update_network_wait(const config_menu_t *menu)
{
    uthernet2_test_result_t network;

    if (uthernet2_test(&network) != 0) return ONLINE_UPDATE_WAIT_QUEUED;
    if (network.link_up == 0U) return ONLINE_UPDATE_WAIT_LINK;
    /* A failed DHCP attempt may restore a previous lease to the NIC. */
    if (menu->ethernet_config_enabled != 0U &&
        menu->ethernet_address_mode == CONFIG_MENU_ETHERNET_ADDRESS_DHCP &&
        menu->ethernet_dhcp_acquired == 0U) {
        return ONLINE_UPDATE_WAIT_DHCP;
    }
    if ((network.config.ip[0] | network.config.ip[1] |
         network.config.ip[2] | network.config.ip[3]) == 0U)
        return ONLINE_UPDATE_WAIT_IP;
    return ONLINE_UPDATE_WAIT_NONE;
}

static uint8_t menu_platform_get_online_update_check_allowed(void *ctx)
{
    (void)ctx;
    return control_legacy_update_allowed() || control_gs_update_check_allowed();
}

static int menu_platform_request_online_update_check(void *ctx)
{
    XTime now;
    if (!menu_platform_get_online_update_check_allowed(ctx) ||
        !control_online_update_ethernet_enabled(g_config_menu_state) ||
        online_update_active()) return -1;
    XTime_GetTime(&now);
    g_online_update_queue_deadline = now + 30ULL * (COUNTS_PER_SECOND);
    g_online_update_network_probe_after = 0U;
    online_update_set_check_wait(ONLINE_UPDATE_WAIT_QUEUED);
    return 0;
}

static int menu_platform_request_online_update_download(void *ctx, uint8_t kind)
{
    int rc;
    (void)ctx;
    if (!control_online_update_kind_allowed(kind) ||
        !control_online_update_ethernet_enabled(g_config_menu_state) ||
        control_sd_shared(g_config_menu_state) ||
        online_update_active() || g_config_menu_state->ethernet_dhcp_pending != 0U ||
        control_online_update_network_wait(g_config_menu_state) != ONLINE_UPDATE_WAIT_NONE) return -1;
    rc = online_update_start(kind);
    if (rc == 0) {
        g_online_update_approved_kind = kind;
        g_online_update_gs_approved = !control_legacy_update_allowed();
    }
    return rc;
}

static void menu_platform_cancel_online_update(void *ctx)
{
    (void)ctx;
    g_online_update_approved_kind = ONLINE_UPDATE_KIND_COUNT;
    g_online_update_gs_approved = 0U;
    online_update_cancel();
}

static int menu_platform_request_online_update_install(void *ctx, uint8_t kind)
{
    online_update_snapshot_t status;
    const char *path = online_update_ready_path();
    (void)ctx;
    online_update_status(&status);
    if (!control_online_update_kind_allowed(kind) || status.state != ONLINE_UPDATE_READY ||
        status.kind != kind || path == NULL ||
        g_firmware_switch_request != MB_PRODUCT_NONE ||
        g_golden_boot_update_request != 0U || g_firmware_switch_active != 0U ||
        g_firmware_switch_fault != 0U || online_update_active() ||
        strcmp(path, kind == ONLINE_UPDATE_BOOT ? "0:/BOOT.BIN" :
                     kind == ONLINE_UPDATE_MULTITINI ? "0:/" ONLINE_UPDATE_MULTI_FILE : "0:/FIRMWARE.BIN"))
        return -1;
    if (kind == ONLINE_UPDATE_BOOT)
        return menu_platform_request_golden_boot_update(NULL);
    if (!control_legacy_update_allowed()) {
        /* Golden scans both firmware filenames. Preserve the startup
         * product and remember to recheck the GS menu before RESET. */
        g_firmware_switch_request = CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE;
        return 0;
    }
    /* Golden scans the SD root before boot selection. A new Multitini
     * install has no bootable target yet. Keep the startup choice intact. */
    g_firmware_switch_request = kind == ONLINE_UPDATE_MULTITINI ?
        CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER : MB_PRODUCT_APPLETINI;
    return 0;
}

static uint8_t control_online_update_allowed(const config_menu_t *menu)
{
    if (!config_menu_is_active(menu) || config_menu_cogs_active(menu) ||
        cogs_service_active() || g_firmware_switch_active || g_firmware_switch_fault ||
        g_golden_boot_update_request || g_firmware_switch_request != MB_PRODUCT_NONE ||
        vtw_service_boot_start_pending() || vtw_service_boot_handoff_pending())
        return 0U;
    online_update_snapshot_t status;
    if (g_online_update_gs_approved && g_online_update_approved_kind < ONLINE_UPDATE_KIND_COUNT) {
        online_update_status(&status);
        return status.kind == g_online_update_approved_kind &&
            (status.state == ONLINE_UPDATE_DOWNLOADING || status.state == ONLINE_UPDATE_VERIFYING ||
             status.state == ONLINE_UPDATE_READY) && control_gs_update_allowed();
    }
    if (control_legacy_update_allowed()) return 1U;
    if (!control_gs_update_check_allowed()) return 0U;
    /* The poller also drives file downloads. Only a queued lookup or a
     * live version check can proceed under the narrower GS permission. */
    if (!online_update_active()) return online_update_check_wait() != ONLINE_UPDATE_WAIT_NONE;
    online_update_status(&status);
    return status.state == ONLINE_UPDATE_CHECKING;
}

static uint8_t control_online_update_busy(const config_menu_t *menu)
{
    return (uint8_t)(control_sd_shared(menu) || http_download_active() ||
        screenshot_service_busy() || printer_service_job_active() ||
        menu->ethernet_dhcp_pending ||
        (REG_READ(CARD_CTRL_SSC_STATUS_REG) & CARD_CTRL_SSC_STATUS_COUNT_MASK));
}

static bool control_prepare_update_network(config_menu_t *menu, XTime now)
{
    if (now < g_online_update_network_probe_after ||
        http_service_getowner() != HTTP_OWNER_NONE || http_service_active())
        return false;

    uint8_t wait = control_online_update_network_wait(menu);
    if (wait == ONLINE_UPDATE_WAIT_NONE) {
        online_update_set_check_wait(ONLINE_UPDATE_WAIT_QUEUED);
        return true;
    }

    const uint8_t previous = online_update_check_wait();
    if (wait == ONLINE_UPDATE_WAIT_LINK) {
        menu->ethernet_dhcp_acquired = 0U;
    } else if (wait == ONLINE_UPDATE_WAIT_DHCP) {
        /* Starting DHCP marks this attempt. If it ends without a lease,
         * wait for a new link or an explicit retry. */
        if (previous == ONLINE_UPDATE_WAIT_DHCP || previous == ONLINE_UPDATE_WAIT_DHCP_RETRY ||
            !config_menu_start_ethernet_dhcp(menu, 0U))
            wait = ONLINE_UPDATE_WAIT_DHCP_RETRY;
    } else if (wait == ONLINE_UPDATE_WAIT_QUEUED) {
        /* A failed NIC read tells us nothing about a change of link. */
        wait = previous;
    }
    online_update_set_check_wait(wait);
    g_online_update_network_probe_after = now + (COUNTS_PER_SECOND) / 4U;
    return false;
}

static void control_service_online_update(ui_state_t *ui, config_menu_t *menu)
{
    online_update_snapshot_t status;
    XTime started, now;
    uint8_t allowed = control_online_update_allowed(menu);
    uint8_t busy = control_online_update_busy(menu);
    XTime_GetTime(&started);
    /* Foreground maintenance only. Each synchronous HTTP/SD call completes
     * before the 2ms budget is checked; it cannot be preempted here. */
    for (uint8_t pass = 0U; pass < 8U; ++pass) {
        allowed = control_online_update_allowed(menu);
        busy = control_online_update_busy(menu);
        /* Network availability gates network work only. An already verified
         * local file still uses the normal install authorization below. */
        const uint8_t ethernet = control_online_update_ethernet_enabled(menu);
        if (!ethernet && online_update_active()) {
            allowed = 0U;
            online_update_poll(allowed, busy);
            break;
        }
        if (!online_update_active() && online_update_check_wait() != ONLINE_UPDATE_WAIT_NONE) {
            /* Arm the boot/enable check only once the menu can show it. Allow
             * time to plug in a cable. A manual check already has a deadline.
             * Busy services, link changes and DHCP must not reset either clock. */
            if (!g_online_update_queue_deadline && config_menu_is_active(menu) &&
                menu->ethernet_slot1_enabled && menu_platform_get_online_update_check_allowed(NULL))
                g_online_update_queue_deadline = started + 90ULL * (COUNTS_PER_SECOND);
            if (g_online_update_queue_deadline && started >= g_online_update_queue_deadline) {
                online_update_expire_check();
                break;
            }
            if (!ethernet || !allowed || busy || !control_prepare_update_network(menu, started))
                break;
        }
        online_update_poll(allowed, busy);
        XTime_GetTime(&now);
        if (allowed == 0U || busy != 0U || !online_update_active() ||
            pass == 7U || ticks_to_us(now - started) >= 2000U) {
            break;
        }
        if (http_service_getowner() == HTTP_OWNER_UPDATE) {
            http_service_poll_budget(2000U - ticks_to_us(now - started));
        }
        XTime_GetTime(&now);
        if (ticks_to_us(now - started) >= 2000U) {
            break;
        }
    }
    if (config_menu_poll_online_update(menu)) ++ui->input_seq;
    online_update_status(&status);
    if (g_online_update_approved_kind < ONLINE_UPDATE_KIND_COUNT) {
        if (!allowed || busy || status.state == ONLINE_UPDATE_FAILED ||
            status.state == ONLINE_UPDATE_CANCELLED) {
            g_online_update_approved_kind = ONLINE_UPDATE_KIND_COUNT;
            g_online_update_gs_approved = 0U;
        } else if (status.state == ONLINE_UPDATE_READY &&
                   status.kind == g_online_update_approved_kind) {
            const uint8_t kind = g_online_update_approved_kind;
            g_online_update_approved_kind = ONLINE_UPDATE_KIND_COUNT;
            g_online_update_gs_approved = 0U;
            if (menu_platform_request_online_update_install(NULL, kind) == 0) {
                menu->online_update_install_pending = 1U;
            } else {
                config_menu_online_update_finished(menu, "UPDATE READY; INSTALL NOT AVAILABLE");
            }
            ++ui->input_seq;
        }
    }
}

static void control_service_cogs(config_menu_t *menu)
{
    if (!cogs_service_active()) {
        return;
    }
    const uint8_t owner = http_service_getowner();
    const uint8_t allowed = (uint8_t)(config_menu_cogs_active(menu) &&
        control_legacy_update_allowed() && !g_firmware_switch_active &&
        !g_golden_boot_update_request && g_firmware_switch_request == MB_PRODUCT_NONE &&
        !vtw_service_boot_start_pending() && !vtw_service_boot_handoff_pending() &&
        control_online_update_ethernet_enabled(menu) && !menu->ethernet_dhcp_pending &&
        !online_update_active() && !g_usb0_sd_handover_pending &&
        !usb_sdd_service_active() && !config_menu_usb0_sd_remote_active(menu) &&
        !config_menu_ethernet_ftp_sd_remote_active(menu) &&
        !screenshot_service_busy() && !printer_service_job_active() &&
        (REG_READ(CARD_CTRL_SSC_STATUS_REG) & CARD_CTRL_SSC_STATUS_COUNT_MASK) == 0U &&
        (owner == HTTP_OWNER_COGS ||
         (owner == HTTP_OWNER_NONE && !http_service_active() && !http_download_active() &&
          control_online_update_network_wait(menu) == ONLINE_UPDATE_WAIT_NONE)));
    cogs_service_poll(allowed);
}

/* A repaint holds the main loop for about 20 ms, and no network data moves
 * in that time. While a transfer runs, repaint at 10 Hz. Input still
 * repaints at once. This covers the online update, the CoGS browser while
 * it loads or downloads, and a file download that an Apple program started
 * (the Apple picture then also updates at 10 Hz until the file is saved). */
static uint8_t ui_transfer_composite_due(const ui_state_t *ui,
                                          const config_menu_t *menu)
{
    static XTime last_paint;
    static uint32_t last_input;
    static uint8_t throttled;
    XTime now;
    const uint8_t update = (uint8_t)(online_update_active() &&
        control_online_update_allowed(menu) && !control_online_update_busy(menu));
    const uint8_t download = (uint8_t)(
        (cogs_service_active() && config_menu_cogs_active(menu)) ||
        http_service_getowner() == HTTP_OWNER_DOWNLOAD ||
        net_service_image_active() || onewww_busy());
    if (!update && !download) {
        if (throttled != 0U) compositor_request_full_refresh();
        throttled = 0U;
        return 1U;
    }
    XTime_GetTime(&now);
    if (throttled == 0U || last_input != ui->input_seq ||
        compositor_full_refresh_active() || ticks_to_us(now - last_paint) >= 100000U) {
        if (throttled == 0U || last_input != ui->input_seq) compositor_request_full_refresh();
        last_paint = now;
        last_input = ui->input_seq;
        throttled = 1U;
        return 1U;
    }
    return 0U;
}
#endif

static int control_hold_quiet_connector(uint32_t *saved_request,
                                         uint8_t *requested)
{
    const uint32_t ready = CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT |
        CARD_CTRL_ONEE_STATUS_QUIET_BIT | CARD_CTRL_ONEE_STATUS_RESELECT_ARMED_BIT |
        CARD_CTRL_ONEE_STATUS_OUTPUTS_OFF_BIT;
    const uint32_t unsafe = CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT |
        CARD_CTRL_ONEE_STATUS_LOCKOUT_BIT | CARD_CTRL_ONEE_STATUS_APPLE_POWER_BIT |
        CARD_CTRL_ONEE_STATUS_REQUEST_BIT | CARD_CTRL_ONEE_STATUS_SELECTED_BIT |
        CARD_CTRL_ONEE_STATUS_EFFECTIVE_BIT;
    const uint32_t held = CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT |
        CARD_CTRL_ONEE_STATUS_QUIET_BIT | CARD_CTRL_ONEE_STATUS_REQUEST_BIT |
        CARD_CTRL_ONEE_STATUS_ISOLATED_BIT;
    const uint32_t hazard = CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT |
        CARD_CTRL_ONEE_STATUS_LOCKOUT_BIT | CARD_CTRL_ONEE_STATUS_APPLE_POWER_BIT;
    uint32_t status = REG_READ(CARD_CTRL_ONEE_MODE_REG);
    XTime started;
    XTime now;

    if ((status >> CARD_CTRL_ONEE_STATUS_SIGNATURE_SHIFT) !=
            CARD_CTRL_ONEE_STATUS_SIGNATURE ||
        (status & ready) != ready || (status & unsafe) != 0U ||
        (REG_READ(CARD_CTRL_VTW_CTRL_REG) & CARD_CTRL_VTW_CTRL_CORE_RUN_BIT) != 0U) {
        return -1;
    }
    *saved_request = status & CARD_CTRL_ONEE_CTRL_REQUEST_BIT;
    /* Switch to Multitini is an explicit stand-alone action. Ask the existing
     * PL guard to isolate the connector; do not start or persist ONE//e. */
    REG_WRITE(CARD_CTRL_ONEE_MODE_REG, CARD_CTRL_ONEE_CTRL_REQUEST_BIT);
    *requested = 1U;
    XTime_GetTime(&started);
    do {
        status = REG_READ(CARD_CTRL_ONEE_MODE_REG);
        if ((status >> CARD_CTRL_ONEE_STATUS_SIGNATURE_SHIFT) !=
                CARD_CTRL_ONEE_STATUS_SIGNATURE || (status & hazard) != 0U) {
            return -1;
        }
        if ((status & held) == held) {
            return 0;
        }
        XTime_GetTime(&now);
    } while (ticks_to_us(now - started) < 100000U);
    return -1;
}

static int control_hold_apple_reset(uint32_t *saved_ctrl, uint8_t *requested)
{
    XTime started;
    XTime now;

    /* The old slot-2 AT_DMA_CTRL debug window has no hold implementation in
     * the retained FPGA. The existing vTW RES# control drives the populated
     * open-collector reset transistor even when acceleration is disabled. */
    *saved_ctrl = REG_READ(CARD_CTRL_VTW_CTRL_REG);
    REG_WRITE(CARD_CTRL_VTW_CTRL_REG,
              *saved_ctrl | CARD_CTRL_VTW_CTRL_APPLE_RES_BIT);
    *requested = 1U;
    XTime_GetTime(&started);
    do {
        if ((REG_READ(CARD_CTRL_VTW_CTRL_REG) &
             CARD_CTRL_VTW_CTRL_APPLE_RES_BIT) != 0U &&
            (REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) &
             CARD_CTRL_APPLE_RESET_RES_BIT) == 0U) {
            /* This intentional reset must not close the About error/status
             * page on the next foreground loop if the update is cancelled. */
            card_control_sync_apple_reset_seq();
            return 0;
        }
        XTime_GetTime(&now);
    } while (ticks_to_us(now - started) < 100000U);
    return -1;
}

/* Only a physical IIgs may use the GS reset interlock.
 * Check both the boot ROM report and the live FPGA identity. */
static uint8_t control_iigs_reboot_ready(void)
{
    const uint32_t required = CARD_CTRL_GS_PROBE_IIGS_BIT |
        CARD_CTRL_GS_PROBE_B1_BIT | CARD_CTRL_GS_RESET_AVAILABLE_BIT;
    const uint32_t probe = REG_READ(CARD_CTRL_GS_PROBE_CTRL_REG);

    return boot_menu_service_machine_id() == 4U &&
           boot_menu_service_gs_probe_allowed() &&
           (probe & (required | CARD_CTRL_GS_PROBE_FAULT_BIT)) == required &&
           (REG_READ(CARD_CTRL_GS_BOOT_REG) & 0xFF000000U) == CARD_CTRL_GS_BOOT_SIGNATURE &&
           (REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) & CARD_CTRL_APPLE_RESET_RES_BIT) != 0U;
}

static uint8_t control_iigs_media_idle(void)
{
    disk2_activity_t disk;
    return !smartport_service_has_pending() &&
           disk2_service_get_activity(&disk) == 0 && !disk.write_busy && !disk.write_dirty;
}

typedef struct handoff_state {
    uint32_t saved_vtw_ctrl;
    uint32_t saved_onee_request;
    uint32_t saved_multiboot;
    uint8_t apple_reset_requested;
    uint8_t dma_reserved;
    uint8_t temporary_isolation;
    uint8_t resume_onee;
    uint8_t boot_register_attempted;
    uint8_t shutdown_started;
} handoff_state_t;

static void control_handoff_failed(config_menu_t *menu, const handoff_state_t *state,
                                   const char *error)
{
    uint8_t halted = state->shutdown_started;

    uart_puts(UART0_BASE, error);
    uart_puts(UART0_BASE, "\r\n");
    if (state->boot_register_attempted &&
        control_write_multiboot_checked(state->saved_multiboot) != 0) {
        uart_puts(UART0_BASE, "Cannot restore boot register\r\n");
        halted = 1U;
    }
#ifdef APPLETINI_HTTP_SERVICE
    if (menu->online_update_install_pending)
        config_menu_online_update_finished(menu, error);
#endif
    if (!halted && state->resume_onee && !vtw_service_onee_set_paused(0U)) {
        uart_puts(UART0_BASE, "Cannot resume ONE//e\r\n");
        halted = 1U;
    }
    if (halted) {
        /* We cannot resume a stopped GS guest, undo a board park or
         * restart CPU1 in place. Keep reset/isolation and the DMA claim. */
        g_firmware_switch_fault = 1U;
        uart_puts(UART0_BASE, "Power cycle required\r\n");
        compositor_set_paused(0U);
    } else {
        g_firmware_switch_active = 0U;
        if (state->dma_reserved)
            psdma_release(PSDMA_OWNER_FIRMWARE_UPDATE);
        if (state->apple_reset_requested) {
            if (!(REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) & CARD_CTRL_APPLE_RESET_RES_BIT)) {
                smartport_service_apple_reset();
                card_control_sync_apple_reset_seq();
            }
            REG_WRITE(CARD_CTRL_VTW_CTRL_REG, state->saved_vtw_ctrl);
        }
        if (state->temporary_isolation)
            REG_WRITE(CARD_CTRL_ONEE_MODE_REG, state->saved_onee_request);
    }
    menu->status_warning = 1U;
    (void)snprintf(menu->status, sizeof(menu->status), "%s", error);
    compositor_request_full_refresh();
}

/* Convert the timed GS RESET to a latched park before any slow work.
 * Once STOP or HOLD has gone out we cannot promise a return to the menu. */
static const char *control_park_iigs(handoff_state_t *state)
{
    if (!control_iigs_reboot_ready() || !control_iigs_media_idle())
        return "IIGS BUS OR STORAGE BUSY; REBOOT CANCELLED";
    if (!vtw_service_hold_iigs_reset(&state->shutdown_started))
        return state->shutdown_started ? "IIGS RESET HOLD FAILED; POWER CYCLE REQUIRED" :
                                         "IIGS BUS BUSY; REBOOT CANCELLED";
    state->shutdown_started = 1U;
    if (board_revision_park_bus() != 0 ||
        (REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) & CARD_CTRL_APPLE_RESET_RES_BIT))
        return "IIGS BUS PARK FAILED; POWER CYCLE REQUIRED";
    if (!control_iigs_media_idle())
        return "IIGS STORAGE BUSY AFTER PARK; POWER CYCLE REQUIRED";
    return NULL;
}

static void control_service_firmware_switch(config_menu_t *menu)
{
    const uint32_t product = g_firmware_switch_request;
    const uint8_t gs_install = product == CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE;
    const uint8_t golden_updater = gs_install || product == CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER;
    uint32_t golden_offset = MB_GOLDEN_OFFSET;
    handoff_state_t state = {0};
    uint8_t request_attempted = 0U;
    uint8_t gs_reboot = 0U;
    const char *error = NULL;

    if (product == MB_PRODUCT_NONE) {
        return;
    }
    g_firmware_switch_request = MB_PRODUCT_NONE;
    if (gs_install && !control_gs_update_allowed()) {
        error = "FIRMWARE STAGED; RETURN TO INITIAL IIGS BOOT MENU";
        goto failed;
    }
    if (screenshot_service_busy() != 0U || printer_service_job_active() != 0U ||
        http_download_active() ||
#ifdef APPLETINI_HTTP_SERVICE
        cogs_service_active() ||
#endif
        (REG_READ(CARD_CTRL_SSC_STATUS_REG) & CARD_CTRL_SSC_STATUS_COUNT_MASK) != 0U ||
        control_sd_shared(menu)) {
        error = "FINISH DOWNLOADS, SD SHARING, SCREENSHOTS AND PRINTING FIRST";
        goto failed;
    }
#ifdef APPLETINI_HTTP_SERVICE
    if (product == MB_PRODUCT_APPLETINI ? online_update_active() :
        online_update_prepare_restart() != 0) {
        error = "FINISH THE ONLINE UPDATE OR ITS CLEANUP FIRST";
        goto failed;
    }
#endif
    /* Presence is advisory. The request checks Golden before reset; Golden
     * fully checks target payload and fallback before executing firmware. */
    if (golden_updater && board_revision_current() == BOARD_REV_B1 &&
        mb_platform_golden_offset(&golden_offset) != MB_OK) {
        error = "NO COMPATIBLE GOLDEN IMAGE";
        goto failed;
    }
    if (!golden_updater) {
        control_refresh_multiboot();
        if (g_multiboot_status_valid == 0U ||
            (product == MB_PRODUCT_MULTITINI ?
                g_multiboot_status.multitini_present == 0U :
                g_multiboot_status.appletini_present == 0U)) {
            error = "MULTITINI OR MULTIBOOT GOLDEN NOT VERIFIED";
            goto failed;
        }
    }
#ifdef APPLETINI_HTTP_SERVICE
    if (product == MB_PRODUCT_APPLETINI && control_legacy_update_allowed() == 0U) {
        error = "UPDATE FIRMWARE FROM THE INITIAL BOOT MENU";
        goto failed;
    }
#endif
    /* Finish captured SmartPort commands before RESET clears its transport. */
    g_firmware_switch_active = 1U;
    for (uint32_t attempt = 0U; attempt < 64U &&
         smartport_service_has_pending() != 0U; ++attempt) {
        smartport_service_poll();
    }
    if (smartport_service_has_pending() != 0U) {
        error = "SMARTPORT BUSY; SWITCH CANCELLED";
        goto failed;
    }
    /* Refuse an undrained DMA before RESET changes any accelerator hold. */
    if (psdma_acquire(PSDMA_OWNER_FIRMWARE_UPDATE) != PSDMA_OK) {
        error = "PS DMA BUSY; SWITCH CANCELLED";
        goto failed;
    }
    state.dma_reserved = 1U;
    if (gs_install && (!control_gs_update_allowed() ||
                       boot_menu_service_machine_mode() != CARD_MACHINE_MODE_IIGS)) {
        error = "FIRMWARE STAGED; IIGS UPDATE REBOOT CANCELLED";
        goto failed;
    }
    if (control_onee_isolated() == 0U) {
        if (golden_updater && boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS) {
            if (!control_iigs_reboot_ready()) {
                error = "IIGS BUS NOT READY; REBOOT CANCELLED";
                goto failed;
            }
            gs_reboot = 1U;
        } else if (boot_menu_service_host_bus_master_allowed() == 0U) {
            if (control_hold_quiet_connector(&state.saved_onee_request,
                                               &state.temporary_isolation) != 0) {
                error = "APPLE BUS CANNOT BE ISOLATED FOR THIS SWITCH";
                goto failed;
            }
        } else {
            if (control_hold_apple_reset(&state.saved_vtw_ctrl,
                                         &state.apple_reset_requested) != 0) {
                error = "APPLE RESET HOLD TIMED OUT; SWITCH CANCELLED";
                goto failed;
            }
        }
    } else if (vtw_service_onee_running() && !vtw_service_onee_paused()) {
        if (!vtw_service_onee_set_paused(1U)) {
            error = "ONE//e PAUSE FAILED; SWITCH CANCELLED";
            goto failed;
        }
        state.resume_onee = 1U;
    }

    /* Reject a late command rather than service transport cleared by RESET.
     * CPU0 runs no emulation polls here. Keep services intact for cancellation. */
    if (smartport_service_has_pending() != 0U) {
        error = "SMARTPORT BUSY; SWITCH CANCELLED";
        goto failed;
    }
    {
        int rc = -1;
        for (uint32_t attempt = 0U; attempt < 64U; ++attempt) {
            rc = disk2_service_flush_dirty_now();
            if (rc == 0) {
                break;
            }
        }
        if (rc != 0) {
            error = "DISK II SAVE FAILED; SWITCH CANCELLED";
            goto failed;
        }
    }
    if (config_menu_flush_settings(menu) == 0U ||
        smartport_service_sync_sd() != 0) {
        error = "SD SAVE FAILED; SWITCH CANCELLED";
        goto failed;
    }
    /* A direct Golden reboot leaves the startup selection alone. Firmware
     * switches record a one-shot request for Golden to verify after reset. */
    if (!golden_updater) {
        XTime started,now;
        char timing[96];
        char read_report[192];
        int request_rc;
        request_attempted = 1U;
        XTime_GetTime(&started);
        request_rc=mb_platform_prepare_request(product,&golden_offset);
        XTime_GetTime(&now);
        (void)snprintf(timing,sizeof timing,
            "multiboot: Golden validation and request ms=%lu\r\n",
            (unsigned long)(ticks_to_us(now-started)/1000U));
        uart_puts(UART0_BASE,timing);
        if (mb_platform_read_report(read_report,sizeof read_report)==MB_OK)
            uart_puts(UART0_BASE,read_report);
        if (request_rc != MB_OK) {
            error = "FIRMWARE CHECK OR FLASH WRITE FAILED; SWITCH CANCELLED";
            goto failed;
        }
    }
    state.boot_register_attempted = 1U;
    if (control_prepare_golden_boot(golden_offset, &state.saved_multiboot) != 0) {
        error = "GOLDEN BOOT REGISTER CHECK FAILED; SWITCH CANCELLED";
        goto failed;
    }
    /* The IIgs keeps running during the SD writes. Recheck before STOP,
     * then convert the short RESET pulse to a sticky park without delay. */
    if (gs_install && (!gs_reboot || !control_gs_update_allowed())) {
        error = "FIRMWARE STAGED; IIGS UPDATE REBOOT CANCELLED";
        goto failed;
    }
    if (gs_reboot) {
        error = control_park_iigs(&state);
        if (error) goto failed;
    }
    state.shutdown_started = 1U;
    if (amp_hold_core1() != 0) {
        error = "CPU1 HOLD FAILED";
        goto failed;
    }

    card_control_write_slot_mask(0U);
    REG_WRITE(CARD_CTRL_FEATURE_ENABLE_REG, 0U);
    control_apply_slot5_service(0U);
    compositor_set_paused(1U);
    if (state.apple_reset_requested != 0U) {
        /* Clear acceleration without briefly releasing the host RESET. */
        REG_WRITE(CARD_CTRL_VTW_CTRL_REG, CARD_CTRL_VTW_CTRL_APPLE_RES_BIT);
    } else if (!gs_reboot) {
        vtw_service_onee_stop();
        vtw_service_set_enabled(0U);
    }
    usb_hid_service_stop();
    usb_sdd_service_stop();
    (void)usb_storage_service_disconnect();
    Xil_DCacheFlush();
    uart_puts(UART0_BASE, golden_updater ?
        "Saved media; rebooting into Golden updater\r\n" :
        "multiboot: saved media; rebooting through golden\r\n");
    if (gs_reboot && (REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) & CARD_CTRL_APPLE_RESET_RES_BIT)) {
        error = "IIGS RESET LOST; POWER CYCLE REQUIRED";
        goto failed;
    }
    if (!gs_reboot && board_revision_park_bus() != 0) {
        error = "APPLE BUS PARK TIMED OUT; POWER CYCLE REQUIRED";
        goto failed;
    }
    control_reboot_preselected_golden();
    return;

failed:
    if (request_attempted && mb_platform_clear_request() != MB_OK)
        uart_puts(UART0_BASE, "Boot request clear failed\r\n");
    config_menu_refresh_multiboot(menu);
    control_handoff_failed(menu, &state, error);
}

/* The file, primary and recovery checks can take seconds. Leave the GS
 * running until they pass, then recheck ownership before the first erase. */
static const char *control_park_iigs_for_golden(void *context)
{
    if (!control_gs_update_allowed())
        return "IIGS UPDATE NO LONGER SAFE; GOLDEN UNCHANGED";
    return control_park_iigs(context);
}

static void control_service_golden_boot_update(config_menu_t *menu)
{
    golden_self_update_result_t result;
    handoff_state_t state = {0};
    const char *error = NULL;

    if (g_golden_boot_update_request == 0U) {
        return;
    }
    const uint8_t gs_update = g_golden_boot_update_gs;
    g_golden_boot_update_request = 0U;
    g_golden_boot_update_gs = 0U;
    memset(&result, 0, sizeof(result));
    if (screenshot_service_busy() != 0U || printer_service_job_active() != 0U ||
        http_download_active() ||
#ifdef APPLETINI_HTTP_SERVICE
        online_update_active() || cogs_service_active() ||
#endif
        (REG_READ(CARD_CTRL_SSC_STATUS_REG) & CARD_CTRL_SSC_STATUS_COUNT_MASK) != 0U ||
        control_sd_shared(menu)) {
        error = "Finish downloads, SD sharing, screenshots and printing first";
        goto failed;
    }
    if (menu_platform_get_golden_boot_file_present(NULL) == 0U) {
        error = "BOOT.BIN is no longer available on SD";
        goto failed;
    }
    if (!(gs_update ? control_gs_update_allowed() : control_legacy_update_allowed())) {
        error = "Update Golden Boot from the initial boot menu";
        goto failed;
    }
    /* Finish captured commands before RESET clears the SmartPort transport. */
    g_firmware_switch_active = 1U;
    for (uint32_t attempt = 0U; attempt < 64U &&
         smartport_service_has_pending() != 0U; ++attempt) {
        smartport_service_poll();
    }
    if (smartport_service_has_pending() != 0U) {
        error = "SmartPort is busy; update cancelled";
        goto failed;
    }
    /* Apple RESET does not drain the independent PS-DMA engine. Claim checks
     * both its software owner and hardware BUSY before any reset assertion. */
    if (psdma_acquire(PSDMA_OWNER_FIRMWARE_UPDATE) != PSDMA_OK) {
        error = "PS DMA is busy; update cancelled";
        goto failed;
    }
    state.dma_reserved = 1U;
    if (gs_update) {
        if (!control_gs_update_allowed()) {
            error = "IIGS UPDATE NO LONGER SAFE; GOLDEN UNCHANGED";
            goto failed;
        }
    } else if (control_onee_isolated() == 0U) {
        if (boot_menu_service_host_bus_master_allowed() == 0U) {
            if (control_hold_quiet_connector(&state.saved_onee_request,
                                             &state.temporary_isolation) != 0) {
                error = "Apple bus cannot be held safely for the update";
                goto failed;
            }
        } else {
            /* Recheck after draining commands: the boot ROM may have handed off. */
            if (control_legacy_update_allowed() == 0U) {
                error = "Update Golden Boot from the initial boot menu";
                goto failed;
            }
            if (control_hold_apple_reset(&state.saved_vtw_ctrl,
                                         &state.apple_reset_requested) != 0) {
                error = "Apple reset hold timed out; update cancelled";
                goto failed;
            }
        }
    } else if (vtw_service_onee_running() && !vtw_service_onee_paused()) {
        if (!vtw_service_onee_set_paused(1U)) {
            error = "ONE//e pause failed; update cancelled";
            goto failed;
        }
        state.resume_onee = 1U;
    }
    /* A request racing the RESET edge cannot be serviced from cleared data. */
    if (smartport_service_has_pending() != 0U) {
        error = "SmartPort is busy; update cancelled";
        goto failed;
    }
    {
        int rc = -1;
        for (uint32_t attempt = 0U; attempt < 64U; ++attempt) {
            rc = disk2_service_flush_dirty_now();
            if (rc == 0) {
                break;
            }
        }
        if (rc != 0) {
            error = "Disk II save failed; update cancelled";
            goto failed;
        }
    }
    if (config_menu_flush_settings(menu) == 0U || smartport_service_sync_sd() != 0) {
        error = "SD save failed; update cancelled";
        goto failed;
    }
    compositor_request_full_refresh();
    (void)compositor_tick();
    /* This validates BOOT.BIN, primary and a live recovery firmware before
     * writing trial. It does not require the old Golden to support multiboot. */
    if (golden_self_update_run_guarded("0:/BOOT.BIN", UART0_BASE, UART1_BASE,
                                       gs_update ? control_park_iigs_for_golden : NULL,
                                       &state, &result) != 0 ||
        result.updated == 0 || result.verified == 0 || result.reset_required == 0 ||
        result.boot_offset != GOLDEN_SELF_UPDATE_TRIAL_OFFSET) {
        error = result.error_msg[0] != '\0' ? result.error_msg :
            "Golden trial was not verified; update cancelled";
        goto failed;
    }
    if (gs_update && (!state.shutdown_started ||
                      (REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) & CARD_CTRL_APPLE_RESET_RES_BIT))) {
        error = "IIGS RESET LOST; POWER CYCLE REQUIRED";
        goto failed;
    }
    state.boot_register_attempted = 1U;
    if (control_prepare_golden_boot(result.boot_offset, &state.saved_multiboot) != 0) {
        error = "Boot register check failed; verified trial retained";
        goto failed;
    }
    state.shutdown_started = 1U;
    if (amp_hold_core1() != 0) {
        error = "CPU1 hold failed; reboot the card";
        goto failed;
    }
    card_control_write_slot_mask(0U);
    REG_WRITE(CARD_CTRL_FEATURE_ENABLE_REG, 0U);
    control_apply_slot5_service(0U);
    compositor_set_paused(1U);
    if (state.apple_reset_requested != 0U) {
        REG_WRITE(CARD_CTRL_VTW_CTRL_REG, CARD_CTRL_VTW_CTRL_APPLE_RES_BIT);
    } else if (!gs_update) {
        vtw_service_onee_stop();
        vtw_service_set_enabled(0U);
    }
    usb_hid_service_stop();
    usb_sdd_service_stop();
    (void)usb_storage_service_disconnect();
    Xil_DCacheFlush();
    if (gs_update && (REG_READ(CARD_CTRL_APPLE_RESET_STATUS_REG) & CARD_CTRL_APPLE_RESET_RES_BIT)) {
        error = "IIGS RESET LOST; POWER CYCLE REQUIRED";
        goto failed;
    }
    if (!gs_update && board_revision_park_bus() != 0) {
        error = "Apple bus park timed out; power cycle required";
        goto failed;
    }
    uart_puts(UART0_BASE, "Golden Boot: trial verified; rebooting into the new Golden\r\n");
    control_reboot_preselected_golden();
    return;

failed:
    config_menu_golden_boot_update_finished(menu, error);
    control_handoff_failed(menu, &state, error);
}

static int control_request_restart(void *ctx, uint8_t self_update)
{
    if (control_sd_shared(g_config_menu_state)) return -1;
    return self_update ? menu_platform_request_golden_boot_update(ctx) :
        menu_platform_request_firmware_switch(ctx, CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER);
}

static const uart_control_ops_t g_uart_control_ops = {
    .ctx = NULL,
    .get_snapshot = control_get_snapshot,
    .set_rtc = control_set_rtc,
    .set_vsync = control_set_vsync,
    .set_scanlines = control_set_scanlines,
    .set_text_mono_colors = control_set_text_mono_colors,
    .set_display_mono = control_set_display_mono,
    .set_audio_enable = control_set_audio_enable,
    .set_audio_mute = control_set_audio_mute,
    .set_audio_tone_hz = control_set_audio_tone_hz,
    .set_audio_amp = control_set_audio_amp,
    .request_restart = control_request_restart,
    .smartport_reset_media = control_smartport_reset_media,
    .smartport_read_block = control_smartport_read_block
};

static void ui_poll_sensors(void)
{
    static XTime last_sense_tick = 0U;
    XTime now_tick = 0U;

    XTime_GetTime(&now_tick);
    if (g_i2c_ready) {
        (void)no_slot_clock_control_poll_apple_write(&g_i2c, &g_rtc);
    }

    if (last_sense_tick == 0U || (now_tick - last_sense_tick) > COUNTS_PER_SECOND) {
        if (g_i2c_ready) {
            if (pc_transporter_service_guest_running()) {
                i2c_set_wait_checkpoint(pc_transporter_service_i2c_poll);
            }
            (void)rtc_pcf8563_read_time(&g_i2c, &g_rtc);
            no_slot_clock_control_publish_rtc(&g_rtc);
            screenshot_service_update_fattime_from_rtc(&g_rtc);
            if (g_tmp102_ready) {
                (void)tmp102_read_temperature(&g_i2c, &g_temp);
            } else {
                g_temp.valid = 0U;
            }
            i2c_set_wait_checkpoint(NULL);
        } else {
            g_rtc.valid = 0U;
            g_temp.valid = 0U;
        }
        last_sense_tick = now_tick;
    }

    if (g_rtc_write_pending) {
        g_rtc_write_pending = 0U;
        if (g_i2c_ready) {
            (void)rtc_pcf8563_read_time(&g_i2c, &g_rtc);
            no_slot_clock_control_publish_rtc(&g_rtc);
            screenshot_service_update_fattime_from_rtc(&g_rtc);
        }
    }
}

static void usb0_priority_checkpoint(void)
{
    https_probe_service_tick(HTTPS_PROBE_USB0);
    if (g_firmware_switch_active != 0U) {
        return;
    }
    /* Exactly one personality owns USB0 at a time. */
    if (usb_sdd_service_active()) {
        usb_sdd_service_poll();
    } else {
        usb_storage_service_poll();
    }
    pc_transporter_service_poll();
}

/* CherryUSB's reset, debounce, and transfer waits can last for hundreds of
 * milliseconds. Keep Apple-facing work moving during those waits. Do not
 * call USB1 here: this callback runs from inside the USB1 stack. */
void cherryusb_background_poll(void)
{
    if (g_usb1_background_poll_active != 0U || g_firmware_switch_active != 0U) {
        return;
    }

    g_usb1_background_poll_active = 1U;
    usb0_priority_checkpoint();
    video_rom_service_poll();
    smartport_service_poll();
    video_rom_service_poll();
    disk2_service_poll();
    if (g_usb1_background_compositor_ready != 0U) {
        (void)compositor_tick();
    }
    g_usb1_background_poll_active = 0U;
}

static void usb1_boot_settle_begin(void)
{
    XTime now;

    XTime_GetTime(&now);
    g_usb1_boot_settle.active = 1U;
    g_usb1_boot_settle.started = now;
    g_usb1_boot_settle.last_count = usb_hid_service_activity_count();
    g_usb1_boot_settle.last_change = now;
    boot_menu_service_set_timeout_ticks(USB1_BOOT_HOLD_TIMEOUT_TICKS);
    uart_puts(UART0_BASE, "usb1: settling during boot prompt\r\n");
}

static void usb1_boot_settle_poll(config_menu_t *menu)
{
    uint32_t count;
    XTime now;
    char msg[80];

    if (g_usb1_boot_settle.active == 0U) {
        return;
    }

    count = usb_hid_service_activity_count();
    XTime_GetTime(&now);
    if (count != g_usb1_boot_settle.last_count) {
        g_usb1_boot_settle.last_count = count;
        g_usb1_boot_settle.last_change = now;
    }
    if (ticks_to_us(now - g_usb1_boot_settle.last_change) < USB1_BOOT_SETTLE_QUIET_US &&
        ticks_to_us(now - g_usb1_boot_settle.started) < USB1_BOOT_SETTLE_LIMIT_US) {
        return;
    }

    g_usb1_boot_settle.active = 0U;
    config_menu_apply_boot_runtime(menu);
    (void)snprintf(msg,
                   sizeof(msg),
                   "usb1: settled during prompt, %lu events\r\n",
                   (unsigned long)count);
    uart_puts(UART0_BASE, msg);
}

/* Config binding precedes USB storage initialization, so both the first
 * ready state and a later absent->present transition must run the settings
 * retry (0:/appletini_cfg.txt + runtime apply, which
 * pushes SmartPort/Disk II paths and re-probes Disk II, + bezel/video
 * ROM), then open the SmartPort images. Also heals remove/re-insert,
 * where the remount invalidates SmartPort's long-lived FILs. */
static void ui_poll_sd_media_arrival(config_menu_t *menu)
{
    static uint8_t last_ready = 0xFFU;
    const uint8_t ready = (usb_storage_medium_ready() != 0) ? 1U : 0U;
    int rc;

    if (g_shared_sd_active || g_usb0_sd_handover_pending || menu->usb0_sd_remote_active ||
        menu->ethernet_ftp_sd_remote_active || ready == last_ready) {
        return;
    }
    if (ready != 0U && (http_download_active()
#ifdef APPLETINI_HTTP_SERVICE
                       || online_update_active()
#endif
                       )) {
        return;
    }
    last_ready = ready;
    if (ready == 0U) {
        /* Removal needs no action: per-op failures already degrade to
         * DEVICE_NOT_CONNECTED / medium-not-present. */
        return;
    }

    uart_puts(UART0_BASE, "SD media attached: reloading settings and media\r\n");
    config_menu_retry_settings_if_needed(menu);
    usb0_priority_checkpoint();
    rc = smartport_service_reset_media(SMARTPORT_SERVICE_ALL_DEVICES);
    if (rc == 0) {
        uart_puts(UART0_BASE, "SD media: SmartPort mounted ");
        uart_puts(UART0_BASE, smartport_service_get_image_path(1U));
        uart_puts(UART0_BASE, "\r\n");
    } else {
        uart_puts(UART0_BASE, "SD media: SmartPort media unavailable rc=");
        uart_putdec(UART0_BASE, (uint32_t)(-rc));
        uart_puts(UART0_BASE, "\r\n");
    }
}

static void ui_handle_input(ui_state_t *s, ui_input_t in)
{
    if (!in.pressed) {
        return;
    }

    s->last_key = in.key;
    s->key_count++;
    s->input_seq++;

    if (in.key == UI_KEY_SCANLINES) {
        scanlines_set((uint8_t)((scanlines_get() + 1U) % APPLETINI_SCANLINES_COUNT));
    }
}

#ifdef APPLETINI_HTTP_SERVICE
static bool ui_defer_menu_close_for_update(config_menu_t *menu, ui_menu_close_t close)
{
    if (!online_update_active()) {
        online_update_set_check_wait(ONLINE_UPDATE_WAIT_NONE);
        return false;
    }
    if (g_deferred_menu_close == UI_MENU_CLOSE_NONE) {
        menu_platform_cancel_online_update(NULL);
    }
    /* A direct close also handles an Apple ROM that already sent CLOSE. */
    if (g_deferred_menu_close != UI_MENU_CLOSE_OVERLAY) {
        g_deferred_menu_close = close;
    }
    menu->status_warning = 1U;
    (void)snprintf(menu->status, sizeof(menu->status), "WAIT FOR UPDATE FILE CLEANUP");
    return true;
}
#endif

static void ui_request_boot_menu_close(config_menu_t *menu)
{
#ifdef APPLETINI_HTTP_SERVICE
    if (menu->online_update_install_pending != 0U ||
        ui_defer_menu_close_for_update(menu, UI_MENU_CLOSE_ROM)) {
        return;
    }
    g_deferred_menu_close = UI_MENU_CLOSE_NONE;
#endif
    /* Publish only the boot-critical slot/handoff/timeout state while the
     * ROM is still waiting in its menu loop.  The later CLOSE event is too
     * late for any operation that can remount or reprobe storage. */
    config_menu_apply_boot_runtime(menu);
    boot_menu_service_request_rom_close();
}

static void ui_handle_input_with_config(ui_state_t *s, config_menu_t *menu, ui_input_t in)
{
    if (!in.pressed) {
        return;
    }
    if (!config_menu_is_active(menu) && in.key == UI_KEY_MENU && http_download_active()) {
        screenshot_service_show_notice("FINISH OR CANCEL DOWNLOAD FIRST");
        s->last_key = in.key;
        s->key_count++;
        s->input_seq++;
        return;
    }

    if (config_menu_is_active(menu) &&
        g_usb_menu_owned == 0U &&
        ui_config_menu_has_close_consumer(menu) == 0U &&
        ui_input_requests_menu_close(in) != 0U) {
        ui_request_boot_menu_close(menu);
        s->last_key = in.key;
        s->key_count++;
        s->input_seq++;
        return;
    }

    if (config_menu_handle_input(menu, in) != 0U) {
        /* Checkpoints may poll USB again before the menu batch ends. Set
         * text focus now so the next report sees a newly opened editor. */
        usb_hid_service_set_text_capture((uint8_t)(config_menu_is_active(menu) &&
            (menu->profile_name_editor_active || menu->printout_editor_active)));
        s->last_key = in.key;
        s->key_count++;
        s->input_seq++;
        return;
    }

    if (config_menu_is_active(menu)) {
        s->last_key = in.key;
        s->key_count++;
        s->input_seq++;
        return;
    }

    ui_handle_input(s, in);
}

static uint8_t ui_bezel_matches_output(void)
{
    /* Partial-height banners retain their native pixels; fill below them.
     * A bezel for another width must not be stretched or silently cropped. */
    return g_bezel_565 != NULL && g_bezel_width == (unsigned)FB16_WIDTH &&
           g_bezel_height != 0U && g_bezel_height <= (unsigned)FB16_HEIGHT;
}

static void ui_draw_bezel_image(uint16_t *fb)
{
    unsigned copy_w;
    unsigned copy_h;
    unsigned y;

    if (ui_bezel_matches_output() == 0U) {
        return;
    }

    copy_w = g_bezel_width;
    copy_h = g_bezel_height;
    if (copy_w > (unsigned)FB16_WIDTH) {
        copy_w = (unsigned)FB16_WIDTH;
    }
    if (copy_h > (unsigned)FB16_HEIGHT) {
        copy_h = (unsigned)FB16_HEIGHT;
    }

    for (y = 0U; y < copy_h; ++y) {
        memcpy(&fb[(size_t)y * (size_t)FB16_WIDTH],
               &g_bezel_565[(size_t)y * (size_t)g_bezel_width],
               (size_t)copy_w * sizeof(uint16_t));
    }

    /* Fill only the margins the bezel image does not cover. A full-size
     * (1920x1080) bezel leaves no margins, so nothing extra is painted. */
    if (copy_w < (unsigned)FB16_WIDTH) {
        fb16_fill_rect(fb, (int)copy_w, 0,
                       FB16_WIDTH - (int)copy_w, (int)copy_h,
                       UI_BEZEL_BG_COLOR);
    }
    if (copy_h < (unsigned)FB16_HEIGHT) {
        fb16_fill_rect(fb, 0, (int)copy_h,
                       FB16_WIDTH, FB16_HEIGHT - (int)copy_h,
                       UI_BEZEL_BG_COLOR);
    }
}

static void ui_draw_bezel(uint16_t *fb)
{
    /* No clear-then-copy: painting the whole frame solid
     * UI_BEZEL_BG_COLOR before the bezel image lands gives an ~8 MB
     * window during which any scanout overlap (uncapped tearing, latch
     * races, mid-repaint publishes) flashes the screen blue -- observed
     * as blue flashes during config-menu use. The image is painted
     * directly and only uncovered margins get the background color; the
     * clear survives solely for the no-bezel case. */
    if (ui_bezel_matches_output() == 0U) {
        fb16_clear(fb, UI_BEZEL_BG_COLOR);
        return;
    }
    ui_draw_bezel_image(fb);
}

static void ui_invalidate_static_backgrounds(void)
{
    memset(g_output_slot_bg_generation, 0, sizeof(g_output_slot_bg_generation));
    memset(g_output_slot_bg_show_bezel, 0, sizeof(g_output_slot_bg_show_bezel));
    memset(g_output_slot_apple_mode, 0, sizeof(g_output_slot_apple_mode));
    memset(g_output_slot_debug_dirty, 0, sizeof(g_output_slot_debug_dirty));
    memset(g_output_slot_standby, 0, sizeof(g_output_slot_standby));
}

static void ui_restore_static_rect(uint16_t *fb,
                                   int x,
                                   int y,
                                   int w,
                                   int h,
                                   uint8_t show_bezel)
{
    int x0 = x;
    int y0 = y;
    int x1 = x + w;
    int y1 = y + h;

    if (fb == NULL || w <= 0 || h <= 0) {
        return;
    }
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > FB16_WIDTH) {
        x1 = FB16_WIDTH;
    }
    if (y1 > FB16_HEIGHT) {
        y1 = FB16_HEIGHT;
    }
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    if (show_bezel == 0U || ui_bezel_matches_output() == 0U) {
        fb16_fill_rect(fb, x0, y0, x1 - x0, y1 - y0,
                       (show_bezel != 0U) ? UI_BEZEL_BG_COLOR : FB16_COLOR_BLACK);
        return;
    }

    for (int row = y0; row < y1; ++row) {
        uint16_t *dst = &fb[(size_t)row * (size_t)FB16_WIDTH + (size_t)x0];
        int remaining = x1 - x0;

        if ((unsigned)row >= g_bezel_height || (unsigned)x0 >= g_bezel_width) {
            for (int col = 0; col < remaining; ++col) {
                dst[col] = UI_BEZEL_BG_COLOR;
            }
            continue;
        }

        unsigned copy_w = g_bezel_width - (unsigned)x0;
        if (copy_w > (unsigned)remaining) {
            copy_w = (unsigned)remaining;
        }
        memcpy(dst,
               &g_bezel_565[(size_t)row * (size_t)g_bezel_width + (size_t)x0],
               (size_t)copy_w * sizeof(uint16_t));
        if ((int)copy_w < remaining) {
            for (int col = (int)copy_w; col < remaining; ++col) {
                dst[col] = UI_BEZEL_BG_COLOR;
            }
        }
    }
}

static void ui_restore_screenshot_overlay_if_needed(uint16_t *fb, uint8_t show_bezel)
{
    screenshot_service_rect_t rect;

    /* Two overlays (top + bottom) may each have a rect to restore for
     * this frame; drain them all. */
    while (screenshot_service_restore_rect_for_frame(fb, &rect) != 0U) {
        ui_restore_static_rect(fb, rect.x, rect.y, rect.w, rect.h, show_bezel);
    }
}

static void ui_prepare_static_background(uint16_t *fb, uint8_t show_bezel)
{
    const uint8_t slot = comp_out_addr_to_slot((uint32_t)(uintptr_t)fb);
    const uint32_t generation = (show_bezel != 0U) ? g_bezel_generation : 1U;

    if (slot == 0xFFU ||
        g_output_slot_bg_generation[slot] != generation ||
        g_output_slot_bg_show_bezel[slot] != show_bezel) {
        if (pc_transporter_service_guest_running()) {
            /* A picture change can repaint every output slot. Keep the
             * V30 running between short writes to uncached video DDR. */
            for (int row = 0; row < FB16_HEIGHT; row += 4) {
                ui_restore_static_rect(fb, 0, row, FB16_WIDTH, 4, show_bezel);
                pc_transporter_service_video_poll();
            }
        } else if (show_bezel != 0U) {
            ui_draw_bezel(fb);
        } else {
            fb16_clear(fb, FB16_COLOR_BLACK);
        }
        if (slot != 0xFFU) {
            g_output_slot_bg_generation[slot] = generation;
            g_output_slot_bg_show_bezel[slot] = show_bezel;
            g_output_slot_apple_mode[slot] = APPLE_FB_DISPLAY_MODE_LEGACY;
            g_output_slot_debug_dirty[slot] = 0U;
        }
    }
}

static void ui_restore_apple_footprint_if_needed(uint16_t *fb, uint8_t show_bezel)
{
    const uint8_t slot = comp_out_addr_to_slot((uint32_t)(uintptr_t)fb);
    const uint32_t claimed_mode = apple_fb_reader_display_mode();
    const uint8_t next_mode =
        (claimed_mode == APPLE_FB_DISPLAY_MODE_SHR ||
         claimed_mode == APPLE_FB_DISPLAY_MODE_GS) ?
            (uint8_t)claimed_mode : APPLE_FB_DISPLAY_MODE_LEGACY;

    if (slot == 0xFFU) {
        return;
    }

    if (g_output_slot_apple_mode[slot] != next_mode) {
        /* The active fit and the border footprint can both change with
         * the claimed mode. Restore this slot before drawing the frame. */
        ui_restore_static_rect(fb,
                               0, 0, FB16_WIDTH, FB16_HEIGHT,
                               show_bezel);
    }

    g_output_slot_apple_mode[slot] = next_mode;
}

static void ui_mark_slot_dynamic(uint16_t *fb)
{
    const uint8_t slot = comp_out_addr_to_slot((uint32_t)(uintptr_t)fb);

    if (slot != 0xFFU) {
        g_output_slot_bg_generation[slot] = 0U;
        g_output_slot_apple_mode[slot] = APPLE_FB_DISPLAY_MODE_LEGACY;
        g_output_slot_debug_dirty[slot] = 0U;
        g_output_slot_standby[slot] = 0U;
    }
}

static void ui_update_fps(const ui_state_t *s)
{
    static XTime last_fps_tick = 0U;
    static uint32_t last_fps_vblank = 0U;
    static uint32_t last_apple_blits = 0U;
    static uint32_t last_compositor_published = 0U;
    static uint32_t last_renderer_publish_seq = 0U;
    XTime now_tick = 0U;
    uint32_t fb_vblank = REG_READ(FB_STATUS_REG);
    uint32_t apple_blits = g_compositor_apple_frames_drawn;
    uint32_t compositor_published = g_compositor_frames_published;
    uint32_t renderer_publish_seq = apple_fb_reader_publish_seq();

    (void)s;

    g_renderer_publish_seq = renderer_publish_seq;
    XTime_GetTime(&now_tick);
    if (last_fps_tick == 0U) {
        last_fps_tick = now_tick;
        last_fps_vblank = fb_vblank;
        last_apple_blits = apple_blits;
        last_compositor_published = compositor_published;
        last_renderer_publish_seq = renderer_publish_seq;
    } else {
        XTime dt = now_tick - last_fps_tick;
        if (dt > (COUNTS_PER_SECOND / 2U)) {
            uint32_t df = fb_vblank - last_fps_vblank;
            uint32_t apple_df = apple_blits - last_apple_blits;
            uint32_t compositor_df =
                compositor_published - last_compositor_published;
            uint32_t renderer_df =
                renderer_publish_seq - last_renderer_publish_seq;
            if (dt != 0U) {
                g_fps_x100 = (uint32_t)(((uint64_t)df * (uint64_t)COUNTS_PER_SECOND * 100ULL) / (uint64_t)dt);
                g_apple_fps_x100 = (uint32_t)(((uint64_t)apple_df * (uint64_t)COUNTS_PER_SECOND * 100ULL) / (uint64_t)dt);
                g_compositor_fps_x100 = (uint32_t)(((uint64_t)compositor_df * (uint64_t)COUNTS_PER_SECOND * 100ULL) / (uint64_t)dt);
                g_renderer_fps_x100 = (uint32_t)(((uint64_t)renderer_df * (uint64_t)COUNTS_PER_SECOND * 100ULL) / (uint64_t)dt);
            }
            last_fps_tick = now_tick;
            last_fps_vblank = fb_vblank;
            last_apple_blits = apple_blits;
            last_compositor_published = compositor_published;
            last_renderer_publish_seq = renderer_publish_seq;
        }
    }
}

static uint8_t ui_frame_active(uint32_t frame, uint32_t until_frame)
{
    if (until_frame == 0U) {
        return 0U;
    }
    return ((int32_t)(frame - until_frame) <= 0) ? 1U : 0U;
}

/* Pick the source that is doing useful work now. SmartPort data transfers
 * may share a frame with a spinning Disk II drive, so they take first place.
 * Disk II motor or data activity must, in turn, beat the STATUS calls made by
 * SmartPort discovery. A STATUS call may light SP briefly, but it must not
 * replace the last source that moved data. */
static uint8_t ui_storage_choose_source(uint8_t disk2_valid,
                                        uint8_t smartport_valid,
                                        uint8_t disk2_active,
                                        uint8_t smartport_data_active,
                                        uint8_t smartport_status_active,
                                        uint8_t retained_source)
{
    if (smartport_valid != 0U && smartport_data_active != 0U) {
        return UI_STORAGE_SOURCE_SMARTPORT;
    }
    if (disk2_valid != 0U && disk2_active != 0U) {
        return UI_STORAGE_SOURCE_DISK2;
    }
    if (smartport_valid != 0U && smartport_status_active != 0U) {
        return UI_STORAGE_SOURCE_SMARTPORT;
    }
    if ((retained_source == UI_STORAGE_SOURCE_SMARTPORT &&
         smartport_valid != 0U) ||
        (retained_source == UI_STORAGE_SOURCE_DISK2 && disk2_valid != 0U)) {
        return retained_source;
    }
    return (disk2_valid != 0U) ?
        UI_STORAGE_SOURCE_DISK2 : UI_STORAGE_SOURCE_SMARTPORT;
}

static void ui_draw_disk_lock_icon(uint16_t *fb,
                                   int x,
                                   int y,
                                   uint8_t present,
                                   uint8_t locked)
{
    const uint32_t fg = FB16_COLOR_ORANGE;

    if (present == 0U || locked == 0U) {
        return;
    }

    fb16_fill_rect(fb, x, y, 20, 18, FB16_COLOR_BLACK);
    fb16_rect(fb, x + 4, y + 8, 12, 9, fg);
    fb16_hline(fb, x + 8, y + 12, 4, fg);
    fb16_vline(fb, x + 10, y + 12, 3, fg);

    fb16_hline(fb, x + 8, y + 3, 4, fg);
    fb16_vline(fb, x + 6, y + 4, 5, fg);
    fb16_vline(fb, x + 13, y + 4, 5, fg);
}

static void ui_draw_disk_activity_light(uint16_t *fb,
                                        int x,
                                        int y,
                                        const char *label,
                                        uint8_t active,
                                        uint32_t color)
{
    uint32_t bg = active ? color : FB16_RGB(0x18, 0x18, 0x18);
    uint32_t fg = active ? FB16_COLOR_BLACK : FB16_COLOR_DARK_GRAY;

    fb16_fill_rect(fb, x, y, 34, 22, bg);
    fb16_rect(fb, x, y, 34, 22, active ? FB16_COLOR_WHITE : FB16_COLOR_DARK_GRAY);
    fb16_string_scaled(fb, x + 10, y + 3, label, fg, bg, 2);
}

static void ui_draw_storage_activity(uint16_t *fb, const ui_state_t *s)
{
    disk2_activity_t disk2_activity;
    smartport_activity_t smartport_activity;
    uint8_t disk2_valid = 0U;
    uint8_t smartport_valid = 0U;
    uint8_t source;
    uint8_t read_active = 0U;
    uint8_t write_active = 0U;
    uint8_t status_active = 0U;
    uint8_t disk2_read_active = 0U;
    uint8_t disk2_write_active = 0U;
    uint8_t disk2_active = 0U;
    uint8_t smartport_read_active = 0U;
    uint8_t smartport_write_active = 0U;
    uint8_t smartport_status_active = 0U;
    uint8_t smartport_data_active = 0U;
    uint8_t unit;
    uint8_t present;
    uint8_t drive_active;
    uint8_t write_protected;
    uint32_t title_color;
    uint32_t frame_color;
    uint32_t drive_color;
    char line[32];
    int x = UI_DISK_ACTIVITY_X;
    int y = UI_DISK_ACTIVITY_Y;

    /* The service snapshot already reports the effective Slot 6 state. Do not
     * apply a second UI-side gate. */
    if (disk2_service_get_activity(&disk2_activity) == 0) {
        disk2_valid = (disk2_activity.enabled != 0U) ? 1U : 0U;
    }
    if (smartport_service_get_activity(&smartport_activity) == 0) {
        smartport_valid = 1U;
    }
    if (disk2_valid == 0U && smartport_valid == 0U) {
        memset(&g_storage_activity, 0, sizeof(g_storage_activity));
        return;
    }

    if (g_storage_activity.initialized == 0U) {
        g_storage_activity.initialized = 1U;
        if (disk2_valid != 0U) {
            g_storage_activity.disk2_last_read_count = disk2_activity.read_count;
            g_storage_activity.disk2_last_write_count = disk2_activity.write_count;
            g_storage_activity.disk2_last_unit =
                (disk2_activity.drive < DISK2_DRIVE_COUNT) ?
                disk2_activity.drive : 0U;
            g_storage_activity.source =
                (disk2_activity.enabled != 0U) ?
                UI_STORAGE_SOURCE_DISK2 : UI_STORAGE_SOURCE_SMARTPORT;
        }
        if (smartport_valid != 0U) {
            g_storage_activity.smartport_last_status_count = smartport_activity.status_count;
            g_storage_activity.smartport_last_read_count = smartport_activity.read_count;
            g_storage_activity.smartport_last_write_count = smartport_activity.write_count;
            g_storage_activity.smartport_last_unit =
                (smartport_activity.device < SMARTPORT_SERVICE_DEVICE_COUNT) ?
                smartport_activity.device : 0U;
            g_storage_activity.smartport_status_unit =
                g_storage_activity.smartport_last_unit;
        }
    }

    if (disk2_valid != 0U) {
        if (disk2_activity.read_count != g_storage_activity.disk2_last_read_count) {
            g_storage_activity.disk2_last_read_count = disk2_activity.read_count;
            g_storage_activity.disk2_read_until_frame =
                s->frame + UI_DISK_ACTIVITY_HOLD_FRAMES;
            g_storage_activity.source = UI_STORAGE_SOURCE_DISK2;
            g_storage_activity.disk2_last_unit =
                (disk2_activity.drive < DISK2_DRIVE_COUNT) ?
                disk2_activity.drive : 0U;
        }
        if (disk2_activity.write_count != g_storage_activity.disk2_last_write_count) {
            g_storage_activity.disk2_last_write_count = disk2_activity.write_count;
            g_storage_activity.disk2_write_until_frame =
                s->frame + UI_DISK_WRITE_HOLD_FRAMES;
            g_storage_activity.source = UI_STORAGE_SOURCE_DISK2;
            g_storage_activity.disk2_last_unit =
                (disk2_activity.write_drive < DISK2_DRIVE_COUNT) ?
                disk2_activity.write_drive : 0U;
        }
        if (disk2_activity.write_busy != 0U || disk2_activity.write_dirty != 0U) {
            g_storage_activity.disk2_write_until_frame =
                s->frame + UI_DISK_ACTIVITY_HOLD_FRAMES;
            g_storage_activity.source = UI_STORAGE_SOURCE_DISK2;
            g_storage_activity.disk2_last_unit =
                (disk2_activity.write_drive < DISK2_DRIVE_COUNT) ?
                disk2_activity.write_drive : 0U;
        }
    }

    if (smartport_valid != 0U) {
        if (smartport_activity.status_count !=
            g_storage_activity.smartport_last_status_count) {
            g_storage_activity.smartport_last_status_count =
                smartport_activity.status_count;
            g_storage_activity.smartport_status_until_frame =
                s->frame + UI_DISK_ACTIVITY_HOLD_FRAMES;
            g_storage_activity.smartport_status_unit =
                (smartport_activity.device < SMARTPORT_SERVICE_DEVICE_COUNT) ?
                smartport_activity.device : 0U;
        }
        if (smartport_activity.read_count !=
            g_storage_activity.smartport_last_read_count) {
            g_storage_activity.smartport_last_read_count =
                smartport_activity.read_count;
            g_storage_activity.smartport_read_until_frame =
                s->frame + UI_DISK_ACTIVITY_HOLD_FRAMES;
            g_storage_activity.source = UI_STORAGE_SOURCE_SMARTPORT;
            g_storage_activity.smartport_last_unit =
                (smartport_activity.device < SMARTPORT_SERVICE_DEVICE_COUNT) ?
                smartport_activity.device : 0U;
        }
        if (smartport_activity.write_count !=
            g_storage_activity.smartport_last_write_count) {
            g_storage_activity.smartport_last_write_count =
                smartport_activity.write_count;
            g_storage_activity.smartport_write_until_frame =
                s->frame + UI_DISK_WRITE_HOLD_FRAMES;
            g_storage_activity.source = UI_STORAGE_SOURCE_SMARTPORT;
            g_storage_activity.smartport_last_unit =
                (smartport_activity.device < SMARTPORT_SERVICE_DEVICE_COUNT) ?
                smartport_activity.device : 0U;
        }
    }

    if (disk2_valid != 0U) {
        disk2_read_active = ui_frame_active(
            s->frame, g_storage_activity.disk2_read_until_frame);
        disk2_write_active = ui_frame_active(
            s->frame, g_storage_activity.disk2_write_until_frame);
        disk2_active = (disk2_activity.motor_on != 0U ||
                        disk2_activity.spinning != 0U ||
                        disk2_activity.write_busy != 0U ||
                        disk2_activity.write_dirty != 0U ||
                        disk2_read_active != 0U ||
                        disk2_write_active != 0U) ? 1U : 0U;
        if (disk2_active != 0U) {
            g_storage_activity.source = UI_STORAGE_SOURCE_DISK2;
            if (disk2_activity.motor_on != 0U ||
                disk2_activity.spinning != 0U) {
                g_storage_activity.disk2_last_unit =
                    (disk2_activity.drive < DISK2_DRIVE_COUNT) ?
                    disk2_activity.drive : 0U;
            }
        }
    }
    if (smartport_valid != 0U) {
        smartport_status_active = ui_frame_active(
            s->frame, g_storage_activity.smartport_status_until_frame);
        smartport_read_active = ui_frame_active(
            s->frame, g_storage_activity.smartport_read_until_frame);
        smartport_write_active = ui_frame_active(
            s->frame, g_storage_activity.smartport_write_until_frame);
        smartport_data_active =
            (smartport_read_active != 0U || smartport_write_active != 0U) ?
            1U : 0U;
        if (smartport_data_active != 0U) {
            g_storage_activity.source = UI_STORAGE_SOURCE_SMARTPORT;
        }
    }

    source = ui_storage_choose_source(disk2_valid,
                                      smartport_valid,
                                      disk2_active,
                                      smartport_data_active,
                                      smartport_status_active,
                                      g_storage_activity.source);

    if (source == UI_STORAGE_SOURCE_SMARTPORT && smartport_valid != 0U) {
        status_active = smartport_status_active;
        read_active = smartport_read_active;
        write_active = smartport_write_active;
        unit = ((smartport_data_active == 0U && status_active != 0U) ?
                g_storage_activity.smartport_status_unit :
                g_storage_activity.smartport_last_unit);
        unit = (unit <
                SMARTPORT_SERVICE_DEVICE_COUNT) ?
            unit : 0U;
        present = ((smartport_activity.present_mask & (uint8_t)(1U << unit)) != 0U) ?
            1U : 0U;
        write_protected = smartport_activity.read_only;
        drive_active = (status_active != 0U || read_active != 0U ||
                        write_active != 0U) ? 1U : 0U;
        title_color = (present != 0U && drive_active != 0U) ?
            FB16_COLOR_WHITE : FB16_COLOR_DARK_GRAY;
        frame_color = (drive_active != 0U) ? FB16_COLOR_SKY : FB16_COLOR_DARK_GRAY;
        drive_color = FB16_COLOR_SKY;
        snprintf(line, sizeof(line), "SMARTPORT SP%u", (unsigned)unit + 1U);
    } else if (disk2_valid != 0U) {
        read_active = disk2_read_active;
        write_active = disk2_write_active;
        unit = (g_storage_activity.disk2_last_unit < DISK2_DRIVE_COUNT) ?
            g_storage_activity.disk2_last_unit : 0U;
        present = ((disk2_activity.present_mask & (uint8_t)(1U << unit)) != 0U) ?
            1U : 0U;
        drive_active = (disk2_activity.motor_on != 0U ||
                        disk2_activity.spinning != 0U) ? 1U : 0U;
        write_protected = menu_platform_get_disk2_image_read_only(NULL, unit);
        title_color = (disk2_activity.enabled != 0U && present != 0U &&
                       (drive_active != 0U || read_active != 0U ||
                        write_active != 0U)) ?
            FB16_COLOR_WHITE : FB16_COLOR_DARK_GRAY;
        frame_color = (drive_active != 0U) ? FB16_COLOR_GOLD : FB16_COLOR_DARK_GRAY;
        drive_color = FB16_COLOR_GOLD;
        snprintf(line, sizeof(line), "DISK II D%u", (unsigned)unit + 1U);
    } else {
        return;
    }

    compositor_pixel_mask_exclude(x, y, UI_DISK_ACTIVITY_W, UI_DISK_ACTIVITY_H);
    fb16_fill_rect(fb, x, y, UI_DISK_ACTIVITY_W, UI_DISK_ACTIVITY_H, FB16_COLOR_BLACK);
    fb16_rect(fb,
              x,
              y,
              UI_DISK_ACTIVITY_W,
              UI_DISK_ACTIVITY_H,
              frame_color);

    fb16_string_scaled(fb, x + 8, y + 6, line, title_color, FB16_COLOR_BLACK, 2);
    ui_draw_disk_lock_icon(fb, x + 198, y + 3, present, write_protected);
    ui_draw_disk_activity_light(fb,
                                x + 232,
                                y + 3,
                                "R",
                                read_active,
                                FB16_COLOR_GREEN);
    ui_draw_disk_activity_light(fb,
                                x + 280,
                                y + 3,
                                "W",
                                write_active,
                                FB16_COLOR_ORANGE);
    if (drive_active != 0U) {
        fb16_fill_rect(fb, x + 328, y + 9, 10, 10, drive_color);
    } else {
        fb16_rect(fb, x + 328, y + 9, 10, 10, FB16_COLOR_DARK_GRAY);
    }
}

static void ui_restore_debug_overlay_regions(uint16_t *fb, uint8_t show_bezel)
{
    for (uint32_t i = 0U; i < debug_overlay_region_count(); ++i) {
        debug_overlay_rect_t rect = debug_overlay_region(i);

        ui_restore_static_rect(fb,
                               rect.x,
                               rect.y,
                               rect.w,
                               rect.h,
                               show_bezel);
    }
}

static uint8_t ui_debug_overlay_slot_dirty(uint16_t *fb)
{
    const uint8_t slot = comp_out_addr_to_slot((uint32_t)(uintptr_t)fb);

    return (slot != 0xFFU && g_output_slot_debug_dirty[slot] != 0U) ?
        1U : 0U;
}

static void ui_note_debug_overlay_drawn(uint16_t *fb)
{
    const uint8_t slot = comp_out_addr_to_slot((uint32_t)(uintptr_t)fb);

    if (slot != 0xFFU) {
        g_output_slot_debug_dirty[slot] = 1U;
    }
}

static void ui_note_debug_overlay_cleared(uint16_t *fb)
{
    const uint8_t slot = comp_out_addr_to_slot((uint32_t)(uintptr_t)fb);

    if (slot != 0xFFU) {
        g_output_slot_debug_dirty[slot] = 0U;
    }
}

static void ui_collect_debug_overlay_snapshot(debug_overlay_snapshot_t *snapshot,
                                              const ui_state_t *s,
                                              const config_menu_t *menu,
                                              uint8_t show_bezel)
{
    if (snapshot == NULL || s == NULL) {
        return;
    }

    memset(snapshot, 0, sizeof(*snapshot));
    (void)snprintf(snapshot->firmware_version,
                   sizeof(snapshot->firmware_version),
                   "%s",
                   APPLETINI_FIRMWARE_IMAGE_VERSION_SHORT);
    (void)snprintf(snapshot->golden_version,
                   sizeof(snapshot->golden_version),
                   "%s", g_installed_golden_version);
    (void)snprintf(snapshot->bezel_status,
                   sizeof(snapshot->bezel_status),
                   "%s",
                   g_bezel_status);

    snapshot->metadata_valid = g_update_meta_valid;
    snapshot->show_bezel = show_bezel;
    snapshot->usb_menu_owned = g_usb_menu_owned;
    snapshot->config_menu_active = config_menu_is_active(menu);
    snapshot->boot_device = (menu != NULL) ? menu->boot_device : 0U;
    snapshot->settings_loaded = (menu != NULL) ? menu->settings_loaded : 0U;
    snapshot->session_only = (menu != NULL) ? menu->session_only : 0U;
    snapshot->temp = g_temp;
    snapshot->rtc = g_rtc;
    snapshot->ui_frame_count = s->frame;
    snapshot->key_count = s->key_count;
    snapshot->fps_x100 = g_fps_x100;
    snapshot->apple_fps_x100 = g_apple_fps_x100;
    snapshot->compositor_fps_x100 = g_compositor_fps_x100;
    snapshot->renderer_fps_x100 = g_renderer_fps_x100;
    snapshot->draw_us = ticks_to_us(g_last_draw_ticks);

    snapshot->apple_mode = (uint8_t)g_compositor_last_apple_mode;
    snapshot->apple_video_50hz = ui_apple_video_50hz(menu);
    snapshot->scanlines_mode = scanlines_get();
    snapshot->video_output_mono = display_mono_enable_get();
    snapshot->video_mono_color = display_mono_color_get();
    snapshot->video_color_mode = video_color_mode_get();
    snapshot->video7_auto_mono = video7_auto_mono_enable_get();
    snapshot->video_ghosting_strength = video_ghosting_get();
    snapshot->video_blur_strength = video_blur_get();
    snapshot->video_glow_strength = video_glow_effective();
    snapshot->video_dot_bleed = video_dot_bleed_get();

    snapshot->compositor_frames_published = g_compositor_frames_published;
    snapshot->compositor_frames_skipped = g_compositor_frames_skipped;
    snapshot->compositor_apple_blits = g_compositor_apple_frames_drawn;
    snapshot->renderer_publish_seq = g_renderer_publish_seq;
    snapshot->compositor_ui_us = g_compositor_last_ui_us;
    snapshot->compositor_apple_us = g_compositor_last_apple_us;
    snapshot->compositor_sync_us = g_compositor_last_sync_us;
    snapshot->compositor_total_us = g_compositor_last_total_us;
    snapshot->compositor_apple_drawn = g_compositor_last_apple_drawn;
    snapshot->compositor_suppress_apple = g_compositor_last_suppress_apple;
    snapshot->fb_vblank_count = REG_READ(FB_STATUS_REG);
    snapshot->fb_last_latched = REG_READ(FB_LAST_LATCHED_REG);
    snapshot->fb_debug = REG_READ(FB_DEBUG_REG);
    snapshot->fb_debug2 = REG_READ(FB_DEBUG2_REG);
    snapshot->softswitch_state = ui_softswitch_state();

    if (disk2_service_get_activity(&snapshot->disk2_activity) == 0) {
        snapshot->disk2_valid =
            (snapshot->disk2_activity.enabled != 0U) ? 1U : 0U;
        if (snapshot->disk2_valid != 0U) {
            for (uint8_t drive = 0U; drive < DISK2_DRIVE_COUNT; ++drive) {
                snapshot->disk2_read_only[drive] =
                    menu_platform_get_disk2_image_read_only(NULL, drive);
            }
        }
    }
    if (smartport_service_get_activity(&snapshot->smartport_activity) == 0) {
        snapshot->smartport_valid = 1U;
    }
    usb_hid_service_get_status(&snapshot->hid_status);
    usb_storage_service_get_stats(&snapshot->usb_storage_stats);
    snapshot->usb_storage_attention =
        (usb_storage_service_needs_attention() != 0) ? 1U : 0U;
}

static void ui_sync_onee_standby(const config_menu_t *menu)
{
    /* This only offers setup on a stopped, quiet card. It does not infer
     * physical removal or grant a ONE//e request or bus ownership. */
    const uint8_t available = (menu != NULL &&
        onee_service_standby_available() != 0U &&
        vtw_service_session_active() == 0U &&
        vtw_service_boot_start_pending() == 0U &&
        vtw_service_boot_handoff_pending() == 0U &&
        g_golden_boot_update_request == 0U &&
        g_firmware_switch_request == MB_PRODUCT_NONE &&
        g_firmware_switch_active == 0U && g_firmware_switch_fault == 0U) ? 1U : 0U;

    if (available != g_onee_standby_available) {
        g_onee_standby_available = available;
        ui_invalidate_static_backgrounds();
        compositor_request_full_refresh();
    }
    usb_hid_service_set_onee_standby_mode(available);
}

static int ui_compose_onee_standby(uint16_t *fb, compositor_ui_phase_t phase)
{
    if (phase == COMPOSITOR_UI_PHASE_BASE) {
        const uint8_t slot = comp_out_addr_to_slot((uint32_t)(uintptr_t)fb);
        screenshot_service_rect_t rect;
        uint8_t restore = 0U;

        while (screenshot_service_restore_rect_for_frame(fb, &rect) != 0U) {
            restore = 1U;
        }
        if (slot == 0xFFU || g_output_slot_standby[slot] == 0U || restore != 0U) {
            cmui_onee_standby_draw(fb);
            ui_mark_slot_dynamic(fb);
            if (slot != 0xFFU) {
                g_output_slot_standby[slot] = 1U;
            }
        }
    } else {
        screenshot_service_draw_overlay(fb);
    }
    return 1;
}

/* Two-phase compositor callback. BASE paints/restores the bezel before the
 * Apple subwindow. OVERLAY paints all dynamic UI after the Apple blit so the
 * border never covers status text or the storage activity view. */
static int ui_compose_frame(uint16_t *fb,
                            const ui_state_t *s,
                            const config_menu_t *menu,
                            compositor_ui_phase_t phase)
{
    static XTime s_base_draw_ticks = 0U;
    XTime t0 = 0U, t1 = 0U;
    const uint8_t flood = config_menu_border_fills_background(menu);
    const uint8_t show_debugging = menu != NULL && !flood && menu->show_debugging;
    const uint8_t show_bezel = menu == NULL || (!flood && menu->show_bezel);
    const uint8_t show_disk_activity =
        (menu == NULL || menu->disk2_activity_visible != 0U) ? 1U : 0U;
    const uint8_t draw_disk_activity_after_menu =
        (show_disk_activity != 0U &&
         config_menu_storage_activity_page_visible(menu) != 0U) ? 1U : 0U;
    const int menu_active = (int)config_menu_is_active(menu);

    if (g_firmware_switch_fault) {
        if (phase == COMPOSITOR_UI_PHASE_BASE) {
            fb16_clear(fb, FB16_COLOR_BLACK);
            fb16_string_scaled(fb, 32, 64, menu->status, FB16_COLOR_WHITE, FB16_COLOR_BLACK, 1);
            fb16_string_scaled(fb, 32, 96, "POWER CYCLE THE CARD", FB16_COLOR_WHITE, FB16_COLOR_BLACK, 2);
        }
        return 1;
    }
    if (g_onee_standby_available != 0U && !menu_active) {
        return ui_compose_onee_standby(fb, phase);
    }
    XTime_GetTime(&t0);

    if (phase == COMPOSITOR_UI_PHASE_BASE) {
        ui_prepare_static_background(fb, show_bezel);
        ui_restore_apple_footprint_if_needed(fb, show_bezel);
        ui_restore_screenshot_overlay_if_needed(fb, show_bezel);
        if (show_debugging != 0U ||
            ui_debug_overlay_slot_dirty(fb) != 0U) {
            ui_restore_debug_overlay_regions(fb, show_bezel);
            ui_note_debug_overlay_cleared(fb);
        }
        if (show_disk_activity == 0U) {
            /* The widget sits wholly inside either enabled border. Do not
             * paint the static bezel/black background through that ring;
             * the Apple phase immediately redraws the frame-coherent border
             * in the same rectangle. With the border off, restore the real
             * static background because no Apple pixels cover this area. */
            if (menu->border_enabled == 0U) {
                ui_restore_static_rect(fb,
                                       UI_DISK_ACTIVITY_X,
                                       UI_DISK_ACTIVITY_Y,
                                       UI_DISK_ACTIVITY_W,
                                       UI_DISK_ACTIVITY_H,
                                       show_bezel);
            }
            memset(&g_storage_activity, 0, sizeof(g_storage_activity));
        }

        XTime_GetTime(&t1);
        s_base_draw_ticks = t1 - t0;
        return menu_active;
    }

    if (show_debugging != 0U) {
        debug_overlay_snapshot_t debug_snapshot;

        for (uint32_t i = 0U; i < debug_overlay_region_count(); ++i) {
            const debug_overlay_rect_t rect = debug_overlay_region(i);
            compositor_pixel_mask_exclude(rect.x, rect.y, rect.w, rect.h);
        }
        ui_collect_debug_overlay_snapshot(&debug_snapshot, s, menu, show_bezel);
        debug_overlay_draw(fb, &debug_snapshot);
        ui_note_debug_overlay_drawn(fb);
    }
    if (show_disk_activity != 0U &&
        draw_disk_activity_after_menu == 0U) {
        ui_draw_storage_activity(fb, s);
    }

    if (menu_active) {
        config_menu_draw(fb, menu, g_usb_menu_owned);
        ui_mark_slot_dynamic(fb);
    }
    if (draw_disk_activity_after_menu != 0U) {
        ui_draw_storage_activity(fb, s);
    }

    screenshot_service_draw_overlay(fb);
    XTime_GetTime(&t1);
    g_last_draw_ticks = s_base_draw_ticks + (t1 - t0);
    return menu_active;
}

/* Adapter for the compositor's typed-erased callback contract. */
static int ui_compose_thunk(uint16_t *fb,
                            const void *ui_state,
                            const void *config_menu,
                            compositor_ui_phase_t phase)
{
    /* A forced full refresh invalidates every per-slot background cache so
     * the complete static background is repainted. */
    if (phase == COMPOSITOR_UI_PHASE_BASE &&
        compositor_full_refresh_active() != 0U) {
        ui_invalidate_static_backgrounds();
    }
    return ui_compose_frame(fb,
                            (const ui_state_t *)ui_state,
                            (const config_menu_t *)config_menu,
                            phase);
}

static uint8_t ui_onee_selected(void)
{
    return onee_usb_fixed_mode_active(onee_service_status());
}

static void ui_sync_onee_menu_pause(config_menu_t *menu)
{
    onee_service_sync_menu_policy(config_menu_is_active(menu));
}

static void ui_set_boot_menu_visible(ui_state_t *s,
                                     config_menu_t *menu,
                                     uint8_t active)
{
    (void)s;
#ifdef APPLETINI_HTTP_SERVICE
    if (active == 0U && (menu->online_update_install_pending != 0U ||
        ui_defer_menu_close_for_update(menu, UI_MENU_CLOSE_OVERLAY))) {
        return;
    }
#endif
    if (active != 0U && !config_menu_is_active(menu) && http_download_active()) {
        screenshot_service_show_notice("FINISH OR CANCEL DOWNLOAD FIRST");
        return;
    }
#ifdef APPLETINI_HTTP_SERVICE
    g_deferred_menu_close = UI_MENU_CLOSE_NONE;
#endif
    if (active == 0U) {
        g_usb_menu_owned = 0U;
    }
    config_menu_set_usb_owned(
        menu,
        (uint8_t)(active != 0U && g_usb_menu_owned != 0U));
    config_menu_set_usb_bindings_editable(
        menu,
        (uint8_t)(active != 0U && g_usb_menu_owned == 0U));
    if (ui_onee_selected() != 0U) {
        config_menu_set_usb_bindings_editable(menu, 0U);
    }
    if (active != 0U) {
        menu_chime_play();
    }
    config_menu_set_active(menu, active);
    ui_sync_onee_menu_pause(menu);
}

static void ui_handle_apple_reset(ui_state_t *s, config_menu_t *menu)
{
    const uint8_t reset_seq = card_control_read_apple_reset_seq();

    if (g_apple_reset_seq_valid == 0U) {
        g_apple_reset_seq_last = reset_seq;
        g_apple_reset_seq_valid = 1U;
        return;
    }
    if (reset_seq == g_apple_reset_seq_last) {
        return;
    }

    g_apple_reset_seq_last = reset_seq;
    boot_menu_service_apple_reset();
    if (g_shared_sd_active || g_usb0_sd_handover_pending) {
        smartport_service_apple_reset();
        return;
    }
    if (menu != NULL) {
        config_menu_apply_boot_runtime(menu);
    }
    boot_menu_service_refresh_machine_policy();
    control_refresh_machine_policy();
    smartport_service_apple_reset();
    if (config_menu_is_active(menu)) {
        ui_set_boot_menu_visible(s, menu, 0U);
    }
}

static void ui_start_onee_cold_reboot(ui_state_t *s, config_menu_t *menu)
{
    if (onee_input_service_take_cold_reboot_request() == 0U) {
        return;
    }
    if (vtw_service_onee_cold_reboot() == 0U) {
        uart_puts(UART0_BASE,
                  "ONE//e cold reboot refused: runtime is not safe\r\n");
        if (menu) config_menu_set_status(menu, 1U, "ONE//e REBOOT UNAVAILABLE");
        return;
    }

    onee_input_service_prepare_cold_reboot();

    /* vTW now holds the private RES# line. Publish the selected cold-boot
     * target and clear the PS command state before that line can release;
     * the reset-sequence hook will repeat this harmlessly on its next poll. */
    if (menu != NULL) {
        config_menu_apply_boot_runtime(menu);
    }
    boot_menu_service_refresh_machine_policy();
    control_refresh_machine_policy();
    smartport_service_apple_reset();
    if (config_menu_is_active(menu)) {
        ui_set_boot_menu_visible(s, menu, 0U);
    }
}

static void ui_service_computer_reset(ui_state_t *s, config_menu_t *menu)
{
    const uint8_t request = menu->computer_request;
    const uint8_t cold = request == CONFIG_COMPUTER_REBOOT;
    if (!request) return;
    menu->computer_request = CONFIG_COMPUTER_NONE;

    if (g_firmware_switch_active || g_firmware_switch_request != MB_PRODUCT_NONE ||
        g_golden_boot_update_request || http_download_active() ||
        smartport_service_has_pending() || vtw_service_boot_start_pending()) {
        config_menu_set_status(menu, 1U, "COMPUTER BUSY - TRY AGAIN");
        return;
    }
    /* Finish buffered writes before resetting either computer. */
    int rc = -1;
    for (unsigned attempt = 0; attempt < 64U && rc != 0; ++attempt)
        rc = disk2_service_flush_dirty_now();
    if (rc != 0 || smartport_service_sync_sd() != 0) {
        config_menu_set_status(menu, 1U, "DISK SAVE FAILED - RESET CANCELLED");
        return;
    }

    if (ui_onee_selected()) {
        if (!onee_input_service_request_reset(cold)) {
            config_menu_set_status(menu, 1U, "ONE//e RESET UNAVAILABLE");
            return;
        }
        if (cold) {
            ui_start_onee_cold_reboot(s, menu);
            return;
        }
    } else {
        if (cold) config_menu_apply_boot_runtime(menu);
        if (!vtw_service_reset_host(cold)) {
            config_menu_set_status(menu, 1U, "RESET FAILED OR HOST UNSUPPORTED");
            return;
        }
        ui_handle_apple_reset(s, menu);
    }
    if (config_menu_is_active(menu)) ui_set_boot_menu_visible(s, menu, 0U);
}

static ui_input_t ui_make_input(ui_key_t key)
{
    ui_input_t input;

    input.key = key;
    input.pressed = (key != UI_KEY_NONE) ? 1U : 0U;
    input.ascii = 0U;
    return input;
}

static uint8_t ui_config_menu_has_close_consumer(const config_menu_t *menu)
{
    if (menu == NULL || !config_menu_is_active(menu)) {
        return 0U;
    }
    return (
            menu->about_credits_active != 0U ||
#ifdef APPLETINI_HTTP_SERVICE
            menu->online_update_confirm || menu->online_update_download_pending ||
            menu->online_update_install_pending || menu->cogs_active ||
#endif
            config_menu_usb0_sd_remote_active(menu) != 0U ||
            config_menu_ethernet_ftp_sd_remote_active(menu) != 0U ||
            menu->usb_binding_capture != CONFIG_MENU_USB_BIND_CAPTURE_NONE ||
            menu->browser_active != 0U ||
            menu->keyboard_page_active != 0U ||
            menu->computer_confirm != CONFIG_COMPUTER_NONE ||
            menu->joystick_page_active != 0U ||
            menu->profile_carousel_active != 0U ||
            menu->profile_name_editor_active != 0U ||
            menu->golden_boot_update_confirm != 0U ||
            menu->golden_boot_update_pending != 0U) ? 1U : 0U;
}

static uint8_t ui_input_requests_menu_close(ui_input_t input)
{
    if (input.pressed == 0U) {
        return 0U;
    }
    return (input.key == UI_KEY_BACK ||
            input.key == UI_KEY_ESC ||
            input.key == UI_KEY_MENU) ? 1U : 0U;
}

static void ui_close_config_menu_child(ui_state_t *s, config_menu_t *menu)
{
    ui_handle_input_with_config(s, menu, ui_make_input(UI_KEY_ESC));
}

static ui_key_t ui_key_from_usb_menu_source(const config_menu_t *menu,
                                            usb_hid_menu_source_t source)
{
    return config_menu_translate_usb_binding(menu, source);
}

static void ui_sync_usb_menu_capture(config_menu_t *menu)
{
    onee_input_service_set_vtw_keys(menu->vtw_keys);
    ui_sync_onee_standby(menu);
    const uint8_t gs = config_menu_physical_iigs(menu);
    if (!config_menu_is_active(menu)) {
        g_usb_menu_owned = 0U;
    }
    config_menu_set_usb_owned(
        menu,
        (uint8_t)(config_menu_is_active(menu) && g_usb_menu_owned != 0U));
    config_menu_set_usb_bindings_editable(
        menu,
        (uint8_t)(config_menu_is_active(menu) &&
                  (g_usb_menu_owned == 0U || ui_onee_selected() != 0U)));
    usb_hid_service_set_binding_capture((uint8_t)(config_menu_is_active(menu) &&
        config_menu_usb_binding_capture_action(menu) != CONFIG_MENU_USB_BIND_CAPTURE_NONE));
    {
        uint32_t gamepad_bindings = 0U;
        for (uint32_t i = 0U; i < CONFIG_MENU_USB_BIND_ACTION_COUNT; ++i) {
            if (gs && i == CONFIG_MENU_USB_BIND_ACTION_VTW_SLUG_TOGGLE) continue;
            const usb_hid_menu_source_t source = menu->usb_menu_bindings[i];
            if (usb_hid_menu_source_is_gamepad(source) != 0U) {
                gamepad_bindings |= 1UL << (source - USB_HID_MENU_SOURCE_GAMEPAD_BASE);
            }
        }
        usb_hid_service_set_gamepad_binding_mask(gamepad_bindings);
    }
    usb_hid_service_set_menu_ok_source(config_menu_usb_ok_binding_source(menu));
    usb_hid_service_set_menu_open_close_source(
        config_menu_usb_open_close_binding_source(menu));
    usb_hid_service_set_screenshot_sources(
        config_menu_usb_screenshot_a2_binding_source(menu),
        config_menu_usb_screenshot_1080p_binding_source(menu));
    {
        usb_hid_menu_source_t vtw_sources[USB_HID_VTW_SOURCE_COUNT];

        vtw_sources[0] = config_menu_usb_vtw_binding_source(
            menu, CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_TOGGLE);
        vtw_sources[1] = config_menu_usb_vtw_binding_source(
            menu, CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_UP);
        vtw_sources[2] = config_menu_usb_vtw_binding_source(
            menu, CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_DOWN);
        vtw_sources[3] = gs ? USB_HID_MENU_SOURCE_NONE : config_menu_usb_vtw_binding_source(
            menu, CONFIG_MENU_USB_BIND_ACTION_VTW_SLUG_TOGGLE);
        usb_hid_service_set_vtw_sources(vtw_sources);
    }
    usb_hid_service_set_menu_capture(config_menu_is_active(menu));
    usb_hid_service_set_text_capture((uint8_t)(config_menu_is_active(menu) &&
        (menu->profile_name_editor_active || menu->printout_editor_active)));
    usb_hid_service_set_joystick_preview(
        (uint8_t)(config_menu_is_active(menu) && menu->joystick_page_active));
    ui_sync_onee_menu_pause(menu);
}

#ifdef APPLETINI_HTTP_SERVICE
static void ui_poll_deferred_menu_close(ui_state_t *s, config_menu_t *menu)
{
    const ui_menu_close_t close = g_deferred_menu_close;
    if (close == UI_MENU_CLOSE_NONE || online_update_active()) {
        return;
    }
    g_deferred_menu_close = UI_MENU_CLOSE_NONE;
    if (!config_menu_is_active(menu) || menu->online_update_install_pending != 0U) {
        return;
    }
    if (close == UI_MENU_CLOSE_OVERLAY) {
        ui_set_boot_menu_visible(s, menu, 0U);
        ui_sync_usb_menu_capture(menu);
    } else {
        ui_request_boot_menu_close(menu);
    }
    ++s->input_seq;
}
#endif

static void ui_close_menu_on_onee_running(ui_state_t *s,
                                          config_menu_t *menu)
{
    const uint8_t running =
        (menu != NULL &&
         menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING) ? 1U : 0U;

    /* Close once, only after the soft core reports released. Keeping a
     * transition latch lets the user open the menu again while ONE//e runs
     * and select the same row to stop it. */
    if (running != 0U && g_onee_ui_running_seen == 0U &&
        config_menu_is_active(menu) != 0U) {
        ui_set_boot_menu_visible(s, menu, 0U);
        ui_sync_usb_menu_capture(menu);
        compositor_request_full_refresh();
    }
    g_onee_ui_running_seen = running;
}

static void ui_report_screenshot(const screenshot_service_result_t *result)
{
    char line[256];
    if (result->rc == 0) {
        (void)snprintf(line, sizeof(line), "screenshot saved: %s\r\n", result->path);
    } else {
        (void)snprintf(line, sizeof(line), "screenshot failed: %s%s%s\r\n",
                       result->message[0] != '\0' ? result->message : "error",
                       result->path[0] != '\0' ? " - " : "",
                       result->path);
    }
    uart_puts(UART0_BASE, line);
}

static void ui_save_screenshot(screenshot_service_kind_t kind)
{
    screenshot_service_result_t result;
#ifdef APPLETINI_HTTP_SERVICE
    if (online_update_active()) {
        screenshot_service_show_notice("FINISH THE UPDATE FIRST");
        return;
    }
#endif
    if (screenshot_service_request(kind, &g_rtc, &result) != 0) {
        screenshot_service_show_confirmation(result.message);
        ui_report_screenshot(&result);
    }
}

static void ui_toggle_usb_gamepad_menu(ui_state_t *s, config_menu_t *menu)
{
    if (!config_menu_is_active(menu)) {
        g_usb_menu_owned = 1U;
        ui_set_boot_menu_visible(s, menu, 1U);
        return;
    }
    /* An update must finish before any input can leave its progress page. */
    if (menu->golden_boot_update_pending != 0U) {
        return;
    }
    if (config_menu_usb0_sd_remote_active(menu) != 0U ||
        config_menu_ethernet_ftp_sd_remote_active(menu) != 0U) {
        ui_close_config_menu_child(s, menu);
        if (config_menu_usb0_sd_remote_active(menu) != 0U ||
            config_menu_ethernet_ftp_sd_remote_active(menu) != 0U) {
            return;
        }
    }
    if (g_usb_menu_owned == 0U) {
        ui_request_boot_menu_close(menu);
    } else {
        ui_set_boot_menu_visible(s, menu, 0U);
    }
}

static void ui_handle_usb_menu_event(ui_state_t *s,
                                     config_menu_t *menu,
                                     const usb_hid_menu_event_t *event)
{
    ui_key_t key;
    ui_key_t fixed_key = UI_KEY_NONE;

    if (event == NULL) {
        return;
    }
    if (config_menu_is_active(menu) &&
        config_menu_usb_binding_capture_action(menu) == CONFIG_MENU_USB_BIND_CAPTURE_NONE &&
        usb_hid_menu_source_is_keyboard(event->source) != 0U &&
        event->ascii != 0U) {
        if (menu->profile_name_editor_active || menu->printout_editor_active) {
            ui_input_t input = ui_make_input(UI_KEY_NONE);
            input.pressed = 1U;
            input.ascii = event->ascii;
            ui_handle_input_with_config(s, menu, input);
        }
        /* Text queued for a closed editor must not become a shortcut. */
        return;
    }
    /* Fixed ONE//e keyboard events carry their action directly. Saved
     * bindings must not add a second action to the same key press. */
    const ui_key_t keyboard_key =
        usb_hid_menu_source_is_keyboard(event->source) != 0U ?
            config_menu_translate_usb_fixed_action(event->action) : UI_KEY_NONE;
    /* Learn one physical source before its fixed or global action can fire. */
    if (event->fixed_action != USB_HID_MENU_ACTION_NONE || keyboard_key != UI_KEY_NONE) {
        if (config_menu_is_active(menu) &&
            config_menu_usb_binding_capture_action(menu) != CONFIG_MENU_USB_BIND_CAPTURE_NONE) {
            (void)config_menu_capture_usb_binding(menu, event->source);
            return;
        }
        if (event->fixed_action == USB_HID_MENU_ACTION_TOGGLE) {
            ui_toggle_usb_gamepad_menu(s, menu);
        } else {
            fixed_key = keyboard_key != UI_KEY_NONE ? keyboard_key :
                config_menu_translate_usb_fixed_action(event->fixed_action);
            if (config_menu_is_active(menu) && fixed_key != UI_KEY_NONE) {
                if (fixed_key == UI_KEY_SHIFT_TAB || fixed_key == UI_KEY_TAB) {
                    if (config_menu_handle_usb_fixed_tab(menu,
                            fixed_key == UI_KEY_SHIFT_TAB ? -1 : 1)) {
                        s->last_key = fixed_key;
                        s->key_count++;
                        s->input_seq++;
                    }
                } else {
                    ui_handle_input_with_config(s, menu, ui_make_input(fixed_key));
                }
            }
        }
        if (keyboard_key != UI_KEY_NONE ||
            event->fixed_action == USB_HID_MENU_ACTION_KEYBOARD) {
            return;
        }
    }

    switch (event->action) {
    case USB_HID_MENU_ACTION_OPEN:
        if (!config_menu_is_active(menu)) {
            if (g_onee_standby_available != 0U) {
                config_menu_focus_onee_setup(menu);
            }
            g_usb_menu_owned = 1U;
            ui_set_boot_menu_visible(s, menu, 1U);
        }
        return;
    case USB_HID_MENU_ACTION_CLOSE:
        if (config_menu_is_active(menu)) {
            if (ui_config_menu_has_close_consumer(menu) != 0U) {
                ui_close_config_menu_child(s, menu);
                return;
            }
            if (g_usb_menu_owned == 0U) {
                ui_request_boot_menu_close(menu);
            } else {
                ui_set_boot_menu_visible(s, menu, 0U);
            }
        }
        return;
    default:
        break;
    }

    if (event->fixed_action == USB_HID_MENU_ACTION_NONE && config_menu_is_active(menu) &&
        config_menu_usb_binding_capture_action(menu) !=
        CONFIG_MENU_USB_BIND_CAPTURE_NONE) {
        (void)config_menu_capture_usb_binding(menu, event->source);
        return;
    }

    if ((event->action == USB_HID_MENU_ACTION_SCREENSHOT_A2 ||
         event->action == USB_HID_MENU_ACTION_SCREENSHOT_1080P) &&
        (config_menu_usb0_sd_remote_active(menu) != 0U ||
         config_menu_ethernet_ftp_sd_remote_active(menu) != 0U)) {
        screenshot_service_show_notice("STOP SD SHARING FIRST");
        s->input_seq++;
        return;
    }
    /* The same three bindings control the physical IIgs through its slot
     * register. ONE//e still uses the vTW controller on every host. */
    if (event->action >= USB_HID_MENU_ACTION_VTW_SPEED_TOGGLE &&
        event->action <= USB_HID_MENU_ACTION_VTW_SLUG_TOGGLE &&
        config_menu_physical_iigs(menu)) {
        if (event->action != USB_HID_MENU_ACTION_VTW_SLUG_TOGGLE) {
            const int8_t step = event->action == USB_HID_MENU_ACTION_VTW_SPEED_UP ? 1 :
                                event->action == USB_HID_MENU_ACTION_VTW_SPEED_DOWN ? -1 : 0;
            char notice[40];
            (void)snprintf(notice, sizeof(notice), "GS: %s", boot_menu_service_gs_speed_key(step));
            screenshot_service_show_notice(notice);
        }
        return;
    }
    switch (event->action) {
    case USB_HID_MENU_ACTION_SCREENSHOT_A2:
        ui_save_screenshot(SCREENSHOT_SERVICE_KIND_A2);
        return;
    case USB_HID_MENU_ACTION_SCREENSHOT_1080P:
        ui_save_screenshot(SCREENSHOT_SERVICE_KIND_1080P);
        return;
    case USB_HID_MENU_ACTION_VTW_SPEED_TOGGLE:
        vtw_service_speed_toggle();
        screenshot_service_show_notice(vtw_service_last_action_text());
        return;
    case USB_HID_MENU_ACTION_VTW_SPEED_UP:
        vtw_service_speed_step(1);
        screenshot_service_show_notice(vtw_service_last_action_text());
        return;
    case USB_HID_MENU_ACTION_VTW_SPEED_DOWN:
        vtw_service_speed_step(-1);
        screenshot_service_show_notice(vtw_service_last_action_text());
        return;
    case USB_HID_MENU_ACTION_VTW_SLUG_TOGGLE:
        vtw_service_slug_toggle();
        screenshot_service_show_notice(vtw_service_last_action_text());
        return;
    default:
        break;
    }

    if (event->fixed_action == USB_HID_MENU_ACTION_TOGGLE || !config_menu_is_active(menu)) {
        return;
    }

    key = event->fixed_action != USB_HID_MENU_ACTION_NONE ?
        config_menu_translate_usb_binding_explicit(menu, event->source) :
        ui_key_from_usb_menu_source(menu, event->source);
    if (key == UI_KEY_NONE || key == fixed_key) {
        return;
    }

    ui_handle_input_with_config(s, menu, ui_make_input(key));
}

static void ui_set_bezel(uint16_t *pixels,
                         unsigned width,
                         unsigned height,
                         const char *source)
{
    if (g_bezel_565 != NULL) {
        bezel_loader_free_rgb565(g_bezel_565);
    }
    g_bezel_565 = pixels;
    g_bezel_width = width;
    g_bezel_height = height;
    ++g_bezel_generation;
    if (g_bezel_generation == 0U) {
        g_bezel_generation = 1U;
    }
    ui_invalidate_static_backgrounds();
    (void)snprintf(g_bezel_status,
                   sizeof(g_bezel_status),
                   "%s %ux%u",
                   (source != NULL) ? source : "bezel",
                   width,
                   height);
}

static int ui_load_bezel_file(const char *path, const char *source)
{
    uint16_t *pixels = NULL;
    unsigned width = 0U;
    unsigned height = 0U;
    char err[160];

    if (path == NULL || path[0] == '\0') {
        return -1;
    }

    if (bezel_loader_load_png_rgb565(path,
                                     &pixels,
                                     &width,
                                     &height,
                                     err,
                                     sizeof(err)) == 0) {
        ui_set_bezel(pixels, width, height, source);
        uart_puts(UART0_BASE, "loaded ");
        uart_puts(UART0_BASE, (source != NULL) ? source : "file");
        uart_puts(UART0_BASE, " bezel ");
        uart_putdec(UART0_BASE, width);
        uart_puts(UART0_BASE, "x");
        uart_putdec(UART0_BASE, height);
        uart_puts(UART0_BASE, " from ");
        uart_puts(UART0_BASE, path);
        uart_puts(UART0_BASE, "\r\n");
        return 0;
    }

    uart_puts(UART0_BASE, (source != NULL) ? source : "file");
    uart_puts(UART0_BASE, " bezel unavailable from ");
    uart_puts(UART0_BASE, path);
    uart_puts(UART0_BASE, ": ");
    uart_puts(UART0_BASE, err);
    uart_puts(UART0_BASE, "\r\n");
    return -1;
}

static int ui_load_embedded_bezel(void)
{
    uint16_t *pixels = NULL;
    unsigned width = 0U;
    unsigned height = 0U;
    char err[160];

    if (bezel_loader_decode_png_rgb565(bezel_default_png,
                                       bezel_default_png_len,
                                       "Assets/bezel_default.png",
                                       &pixels,
                                       &width,
                                       &height,
                                       err,
                                       sizeof(err)) == 0) {
        ui_set_bezel(pixels, width, height, "default");
        uart_puts(UART0_BASE, "loaded default bezel ");
        uart_putdec(UART0_BASE, width);
        uart_puts(UART0_BASE, "x");
        uart_putdec(UART0_BASE, height);
        uart_puts(UART0_BASE, "\r\n");
        return 0;
    }

    (void)snprintf(g_bezel_status, sizeof(g_bezel_status), "solid fallback");
    uart_puts(UART0_BASE, "default bezel unavailable: ");
    uart_puts(UART0_BASE, err);
    uart_puts(UART0_BASE, "\r\n");
    return -1;
}

static int ui_load_auto_bezel(const char *skip_path)
{
    static const char * const auto_paths[] = {
        UI_BEZEL_SD_PATH,
        UI_BEZEL_SD_FALLBACK_PATH
    };

    for (uint32_t i = 0U; i < (sizeof(auto_paths) / sizeof(auto_paths[0])); ++i) {
        const char *auto_path = auto_paths[i];

        if (skip_path != NULL && strcmp(skip_path, auto_path) == 0) {
            continue;
        }
        if (ui_load_bezel_file(auto_path, "SD") == 0) {
            return 0;
        }
    }

    return -1;
}

static int ui_apply_bezel_path(const char *path)
{
    if (path != NULL && path[0] != '\0') {
        if (ui_load_bezel_file(path, "custom") == 0) {
            return 0;
        }
        if (g_bezel_565 != NULL || ui_load_auto_bezel(path) == 0) {
            return -1;
        }
        (void)ui_load_embedded_bezel();
        return -1;
    }

    if (ui_load_auto_bezel(NULL) == 0) {
        return 0;
    }
    return ui_load_embedded_bezel();
}

static int menu_platform_set_bezel_path(void *ctx, const char *path)
{
    (void)ctx;
    return ui_apply_bezel_path(path);
}

static void ui_apply_size_multiplier(const config_menu_t *menu)
{
    const uint8_t requested = config_menu_size_multiplier(menu);

    if (requested == compositor_size_multiplier()) {
        return;
    }
    compositor_set_size_multiplier(requested);
    /* A smaller picture exposes pixels from the old picture and overlays
     * even when the Apple display mode has not changed. Clear every slot. */
    ui_invalidate_static_backgrounds();
    memset(&g_storage_activity, 0, sizeof(g_storage_activity));
}

/* A CDev edit does not close the OSD. Refresh even on a static desktop. */
static uint8_t ui_remote_settings(void *ctx, uint8_t op, const char *key,
                                  const char *value, settings_reply_t *reply)
{
    const uint8_t result = config_menu_remote(ctx, op, key, value, reply);
    if (op == SETTINGS_SET && (result == SETTINGS_OK || result == SETTINGS_UNSAVED) &&
        strncmp(key, "video.", 6) == 0) {
        compositor_request_full_refresh();
    }
    return result;
}

static void ui_apply_output_mode(config_menu_t *menu, uint8_t force)
{
    const uint8_t preview = settings_api_preview_mode();
    const uint8_t requested = preview == SETTINGS_NONE ? config_menu_output_mode(menu) : preview;

    if (force == 0U && requested == compositor_output_mode()) {
        if (preview != SETTINGS_NONE) settings_api_preview_result(1);
        return;
    }
    const int rc = display_output_apply(requested, cherryusb_background_poll);
    if (preview != SETTINGS_NONE) settings_api_preview_result(rc == 0);
    if (rc != 0) {
        if (preview == SETTINGS_NONE) menu->output_mode = compositor_output_mode();
        (void)snprintf(menu->status, sizeof(menu->status),
                       "Could not set %s; output remains %s",
                       display_mode_get(requested)->name,
                       display_mode_get(compositor_output_mode())->name);
        const uint32_t hw_status = REG_READ(FB_MODE_STATUS_REG);
        if ((hw_status & FB_MODE_SIGNATURE_MASK) == FB_MODE_SIGNATURE &&
            (hw_status & (FB_MODE_HELD | FB_MODE_LOCKED)) != FB_MODE_LOCKED) {
            (void)snprintf(menu->status, sizeof(menu->status),
                           "Output clock failed; restart to restore video");
        }
    }
    uart_puts(UART0_BASE, "Output resolution: ");
    uart_puts(UART0_BASE, display_mode_get(compositor_output_mode())->name);
    uart_puts(UART0_BASE, rc == 0 ? "\r\n" : " (mode change failed)\r\n");
    ui_invalidate_static_backgrounds();
    screenshot_service_clear_overlays();
    memset(&g_storage_activity, 0, sizeof(g_storage_activity));
    if (g_bezel_565 != NULL) {
        (void)snprintf(g_bezel_status, sizeof(g_bezel_status),
                       "%ux%u%s", g_bezel_width, g_bezel_height,
                       ui_bezel_matches_output() ? "" : " (does not fit output)");
    }
    compositor_request_full_refresh();
}

int main(void)
{
    ui_state_t ui;
    config_menu_t config_menu;
    uint32_t uart_budget;
    uint8_t gic_ready = 0U;
    uint8_t smartport_service_started = 0U;
    XTime boot_stage_started = 0U;

    axisimple_mmio_mmu_init();
    /* First BSP sleep zeroes the shared timer. Do this on CPU0 before
     * any deadlines, even when the board-ID probe skips its delays. */
    usleep(1U);
    uart_init_both(921600U);
    board_revision_read();
    uart_puts(UART0_BASE, "Board revision ");
    uart_puts(UART0_BASE, board_revision_name(board_revision_current()));
    uart_puts(UART0_BASE, "\r\n");
    if (board_revision_publish() != 0) {
        uart_puts(UART0_BASE, "Board ID handoff failed; Apple bus disabled\r\n");
        for (;;) {
            __asm__ volatile ("wfi");
        }
    }

    memset(&ui, 0, sizeof(ui));
    slot2_gamepad_service_init();
    config_menu_init(&config_menu);

    uart_puts(UART0_BASE, "\r\n==============================\r\n");
    uart_puts(UART0_BASE, "text_ui_test main start\r\n");
    uart_puts(UART0_BASE, "Firmware image: " APPLETINI_FIRMWARE_IMAGE_VERSION_FULL "\r\n");
    uart_puts(UART0_BASE, MB_APPLETINI_MARKER "\r\n");
    uart_puts(UART0_BASE, BOARD_REV_COMPAT_MARKER "\r\n");
    uart_puts(UART0_BASE, "Debug UART: UART0\r\n");
    uart_puts(UART0_BASE, "Control UART: UART1 + UART0\r\n");
    uart_puts(UART0_BASE, "==============================\r\n");

    g_update_meta_valid = update_metadata_read_from_qspi();
    if (mb_platform_open() == MB_OK) {
        control_refresh_multiboot();
        control_refresh_installed_golden();
    }

    /* Reset shared renderer handoff/control words before CPU1 can read them.
     * CPU1 applies its own MMU mapping but must not clear CPU0-published
     * settings after this point. */
    apple_fb_handoff_init();
    pc_transporter_cga_capture_reset();
    video_rom_service_init();

    if (apple_cycle_egress_init() != 0) {
        uart_puts(UART0_BASE, "Capture reset failed. Apple remains held.\r\n");
        return -1;
    }
    __asm__ volatile ("dsb sy" ::: "memory");

    /* Prepare the second Cortex-A9. amp_release_core1() copies the
     * core-1 image (embedded as .rodata.core1_blob via lib/core1_
     * blob.S) into DDR at 0x20000000, dcache-flushes it, and wakes CPU1. */
    if (amp_release_core1() == 0U) {
        uart_puts(UART0_BASE, "core 1: checked startup failed; Apple remains held\r\n");
        return -1;
    }
    uart_puts(UART0_BASE, "core 1: cold wake issued\r\n");
    g_ui_state = &ui;
    g_config_menu_state = &config_menu;
    uart_control_bind_config_menu(&config_menu);
    uart_control_init(&g_uart_control, UART1_BASE, UART0_BASE);
    uart_control_init(&g_uart0_control, UART0_BASE, UART0_BASE);
    boot_menu_service_init();
    uart_puts(UART0_BASE, "boot menu: register init complete\r\n");
    XTime_GetTime(&boot_stage_started);
    card_control_init();
    boot_timing_log("card_control_init", boot_stage_started);
    onee_service_init();
    onee_service_bind_log(onee_platform_log, NULL);
    screenshot_service_init();
    printer_service_init();

    {
        config_menu_platform_t menu_platform;

        memset(&menu_platform, 0, sizeof(menu_platform));
        menu_platform.ctx = NULL;
        menu_platform.set_scanlines = control_set_scanlines;
        menu_platform.get_scanlines = menu_platform_get_scanlines;
        menu_platform.set_video_ghosting = control_set_video_ghosting;
        menu_platform.get_video_ghosting = menu_platform_get_video_ghosting;
        menu_platform.set_video_blur = control_set_video_blur;
        menu_platform.get_video_blur = menu_platform_get_video_blur;
        menu_platform.set_video_pixel_mask = control_set_video_pixel_mask;
        menu_platform.set_video_tone = control_set_video_tone;
        menu_platform.get_video_pixel_mask = menu_platform_get_video_pixel_mask;
        menu_platform.set_video_glow = control_set_video_glow;
        menu_platform.get_video_glow = menu_platform_get_video_glow;
        menu_platform.set_video_dot_bleed = control_set_video_dot_bleed;
        menu_platform.get_video_dot_bleed = menu_platform_get_video_dot_bleed;
        menu_platform.set_format_badge = control_set_format_badge;
        menu_platform.get_format_badge = menu_platform_get_format_badge;
        menu_platform.set_border = menu_platform_set_border;
        menu_platform.get_border_enabled = menu_platform_get_border_enabled;
        menu_platform.get_border_color = menu_platform_get_border_color;
        menu_platform.get_border_flood = menu_platform_get_border_flood;
        menu_platform.set_video_output = menu_platform_set_video_output;
        menu_platform.get_video_output_mono = menu_platform_get_video_output_mono;
        menu_platform.get_video_output_mono_color = menu_platform_get_video_output_mono_color;
        menu_platform.get_video_output_color_mode = menu_platform_get_video_output_color_mode;
        menu_platform.get_video7_auto_mono_enabled =
            menu_platform_get_video7_auto_mono_enabled;
        menu_platform.get_dhgr_col140m_enabled =
            menu_platform_get_dhgr_col140m_enabled;
        menu_platform.get_clean_video_phase_cycles =
            menu_platform_get_clean_video_phase_cycles;
        menu_platform.get_pal_video_phase_cycles =
            menu_platform_get_pal_video_phase_cycles;
        menu_platform.is_apple_video_50hz = menu_platform_is_apple_video_50hz;
        menu_platform.set_onee_video_50hz =
            menu_platform_set_onee_video_50hz;
        menu_platform.get_onee_video_50hz =
            menu_platform_get_onee_video_50hz;
        menu_platform.get_onee_video_active_50hz =
            menu_platform_get_onee_video_active_50hz;
        menu_platform.set_boot_timeout_ticks = menu_platform_set_boot_timeout;
        menu_platform.set_boot_handoff = menu_platform_set_boot_handoff;
        menu_platform.set_onee_mode = menu_platform_set_onee_mode;
        menu_platform.restore_onee_mode_intent =
            menu_platform_restore_onee_mode_intent;
        menu_platform.get_onee_mode_persist_update =
            menu_platform_get_onee_mode_persist_update;
        menu_platform.ack_onee_mode_persist_update =
            menu_platform_ack_onee_mode_persist_update;
        menu_platform.get_onee_mode_state = menu_platform_get_onee_mode_state;
        menu_platform.get_onee_mode_status = menu_platform_get_onee_mode_status;
        menu_platform.get_onee_restore_pending =
            menu_platform_get_onee_restore_pending;
        menu_platform.set_clock_enabled = control_set_clock_enabled;
        menu_platform.set_supersprite_enabled = control_set_supersprite_enabled;
        menu_platform.set_ssc_enabled = control_set_ssc_enabled;
        menu_platform.set_sdd_stream_enabled = control_set_sdd_stream_enabled;
        menu_platform.set_usb0_sd_remote_mount = control_set_usb0_sd_remote_mount;
        menu_platform.set_ethernet_ftp_sd_remote =
            control_set_ethernet_ftp_sd_remote;
        menu_platform.set_slot_enabled = control_set_slot_enabled;
        menu_platform.get_slot_enabled = control_get_slot_enabled;
        menu_platform.set_slot2_card = control_set_slot2_card;
        menu_platform.slot2_phasor_available = control_slot2_phasor_available;
        menu_platform.set_slot2_player_devices = control_set_slot2_player_devices;
        menu_platform.set_slot5_processor = control_set_slot5_processor;
        menu_platform.set_applicard_resource_max = control_set_applicard_resource_max;
        menu_platform.set_vtw_config = control_set_vtw_config;
        menu_platform.set_vtw_cpu = control_set_vtw_cpu;
        menu_platform.set_vtw_speed = control_set_vtw_speed;
        menu_platform.set_vtw_turbo_enabled = control_set_vtw_turbo_enabled;
        menu_platform.set_vtw_slug_key_enabled = control_set_vtw_slug_key_enabled;
        menu_platform.set_vtw_iiplus_buttons = control_set_vtw_iiplus_buttons;
        menu_platform.set_vtw_slowdown = control_set_vtw_slowdown;
        menu_platform.refresh_usb1 = control_refresh_usb1;
        menu_platform.get_multiboot_status = menu_platform_get_multiboot_status;
        menu_platform.set_startup_firmware = menu_platform_set_startup_firmware;
        menu_platform.request_firmware_switch = menu_platform_request_firmware_switch;
        menu_platform.get_golden_boot_version = menu_platform_get_golden_boot_version;
        menu_platform.get_golden_boot_file_present = menu_platform_get_golden_boot_file_present;
        menu_platform.get_golden_boot_update_allowed = menu_platform_get_golden_boot_update_allowed;
        menu_platform.request_golden_boot_update = menu_platform_request_golden_boot_update;
#ifdef APPLETINI_HTTP_SERVICE
        menu_platform.get_online_update_status = menu_platform_get_online_update_status;
        menu_platform.get_online_update_check_allowed = menu_platform_get_online_update_check_allowed;
        menu_platform.get_online_update_allowed = menu_platform_get_online_update_allowed;
        menu_platform.request_online_update_check = menu_platform_request_online_update_check;
        menu_platform.request_online_update_download = menu_platform_request_online_update_download;
        menu_platform.cancel_online_update = menu_platform_cancel_online_update;
        menu_platform.request_online_update_install = menu_platform_request_online_update_install;
#endif
        menu_platform.set_phasor_pan = control_set_phasor_pan;
        menu_platform.set_phasor_audio = control_set_phasor_audio;
        menu_platform.set_mouse_sensitivity = control_set_mouse_sensitivity;
        menu_platform.set_mouse_source = control_set_mouse_source;
        menu_platform.set_disk2_sound_volume = control_set_disk2_sound_volume;
        menu_platform.play_disk2_sound_event = control_play_disk2_sound_event;
        menu_platform.get_smartport_image_path = smartport_service_get_image_path;
        menu_platform.set_smartport_image_path = menu_platform_set_smartport_image;
        menu_platform.reset_smartport_media = menu_platform_reset_smartport_media;
        menu_platform.set_disk2_images = disk2_service_set_images;
        menu_platform.set_disk2_image_path = menu_platform_set_disk2_image;
        menu_platform.reset_disk2_media = control_disk2_reset_media;
        menu_platform.disk2_fault = disk2_service_fault;
        menu_platform.disk2_recover = disk2_service_recover;
        menu_platform.disk2_path = disk2_service_get_image_path;
        menu_platform.get_disk2_image_read_only = menu_platform_get_disk2_image_read_only;
        menu_platform.set_bezel_path = menu_platform_set_bezel_path;
        menu_platform.read_rtc = menu_platform_read_rtc;
        menu_platform.write_rtc = menu_platform_write_rtc;
        menu_platform.ethernet_read_config = menu_platform_ethernet_read_config;
        menu_platform.ethernet_write_config = menu_platform_ethernet_write_config;
        menu_platform.ethernet_test = menu_platform_ethernet_test;
        menu_platform.ethernet_dhcp_start = menu_platform_ethernet_dhcp_start;
        menu_platform.ethernet_dhcp_poll = menu_platform_ethernet_dhcp_poll;
        menu_platform.ethernet_dhcp_cancel = menu_platform_ethernet_dhcp_cancel;
        XTime_GetTime(&boot_stage_started);
        config_menu_bind_platform(&config_menu, &menu_platform);
        config_menu_refresh_multiboot(&config_menu);
        boot_timing_log("config load and bind", boot_stage_started);
        boot_debug_log_snapshot("after config bind");
    }

    if (gic_init() != 0) {
        uart_puts(UART0_BASE, "gic_init failed\r\n");
    } else {
        gic_ready = 1U;
        uart_puts(UART0_BASE, "gic_init OK\r\n");
    }

    if (i2c_init(&g_i2c) == 0) {
        g_i2c_ready = 1U;
        if (dac_reset_ak4493(&g_i2c) != 0) {
            uart_puts(UART0_BASE, "DAC reset failed (audio muted)\r\n");
        }
        if (tmp102_init(&g_i2c) == 0) {
            g_tmp102_ready = 1U;
        }
    }
    if (!g_i2c_ready) {
        uart_puts(UART0_BASE, "I2C init failed (RTC/TMP102 disabled)\r\n");
    } else if (!g_tmp102_ready) {
        uart_puts(UART0_BASE, "TMP102 init failed (temp unavailable)\r\n");
    }
    if (g_i2c_ready) {
        char line[112];
        const int rtc_rc = rtc_pcf8563_read_time(&g_i2c, &g_rtc);

        no_slot_clock_control_publish_rtc(&g_rtc);
        /* Boot-time RTC evidence: a set VL bit here means the PCF8563 lost
         * its supply since the time was last written. The raw fields show
         * whether the chip kept counting or came up from power-on reset. */
        (void)snprintf(line,
                       sizeof(line),
                       "RTC boot read: rc=%d valid=%u status=0x%02X "
                       "%04u-%02u-%02u %02u:%02u:%02u\r\n",
                       rtc_rc,
                       (unsigned)g_rtc.valid,
                       (unsigned)g_rtc.status,
                       (unsigned)g_rtc.year,
                       (unsigned)g_rtc.month,
                       (unsigned)g_rtc.day,
                       (unsigned)g_rtc.hour,
                       (unsigned)g_rtc.min,
                       (unsigned)g_rtc.sec);
        uart_puts(UART0_BASE, line);
    }
    if (usb_storage_service_init() != 0) {
        uart_puts(UART0_BASE, "USB storage service: disabled\r\n");
    }
    /* The first config read can precede cold SD-card settling. Retry after
     * the storage backend's robust attach, while Apple RESET is still held. */
    config_menu_retry_settings_if_needed(&config_menu);
    (void)usb_sdd_service_init();
    /* Center the PSRAM read-capture delay before any data is staged so the
     * sampling point remains valid across boards and temperature. */
    (void)psram_calibrate_dcount(UART0_BASE);
    /* Arm the reset-forensics stickies (they latch the boot reset). */
    REG_WRITE(CARD_CTRL_RESET_FORENSICS_REG, 1U);
    (void)disk2_service_init(UART0_BASE);
    applicard_service_init(UART0_BASE);
    applicard_service_set_checkpoint(usb0_priority_checkpoint);
    printer_service_set_checkpoint(usb0_priority_checkpoint);
    ad8088_service_init(UART0_BASE);
    ad8088_service_set_checkpoint(usb0_priority_checkpoint);
    vtw_service_init(UART0_BASE);
    onee_service_bind_runtime(onee_runtime_start,
                              onee_runtime_suspend,
                              onee_runtime_stop,
                              onee_runtime_running,
                              NULL);

    uart_control_print_help(&g_uart_control, &g_uart_control_ops);
    uart_control_print_help(&g_uart0_control, &g_uart_control_ops);

    control_set_scanlines(NULL, config_menu.scanlines_mode);
    control_set_video_ghosting(NULL, config_menu.video_ghosting_strength);
    control_set_video_blur(NULL, config_menu.video_blur_strength);
    control_set_video_pixel_mask(NULL, config_menu.video_pixel_mask);
    control_set_video_tone(NULL, config_menu.video_tone);
    control_set_video_glow(NULL, config_menu.video_glow_strength);
    control_set_video_dot_bleed(NULL, config_menu.video_dot_bleed);
    control_set_format_badge(NULL, config_menu.format_badge_enabled);

    if (gic_ready == 0U) {
        uart_puts(UART0_BASE, "SmartPort service: skipped (GIC unavailable)\r\n");
    } else {
        int smartport_rc = smartport_service_init(UART0_BASE);
        if (smartport_rc != -100) {
            smartport_service_started = 1U;
        }
        if (smartport_rc == 0) {
            uart_puts(UART0_BASE, "SmartPort service: mounted ");
            uart_puts(UART0_BASE, smartport_service_get_image_path(1U));
            uart_puts(UART0_BASE, "\r\n");
        } else {
            uart_puts(UART0_BASE, "SmartPort service: media unavailable rc=");
            uart_putdec(UART0_BASE, (uint32_t)(-smartport_rc));
            uart_puts(UART0_BASE, " (sd synth still available)\r\n");
        }
    }
    /* Seed sync and public-CA parsing happen before the Apple starts, while
     * startup already owns the SD card. Requests only use the cached state. */
    http_service_clock(g_rtc.year,g_rtc.month,g_rtc.day,g_rtc.hour,g_rtc.min,g_rtc.sec,g_rtc.valid);
    {
        int http_rc = http_service_boot_prepare();
        http_entropy_stats_t noise;
        http_entropy_status(&noise);
        if (noise.result < 0) {
            uart_puts(UART0_BASE, "HTTP entropy sample failed: ");
            uart_puts(UART0_BASE, http_entropy_result_name(noise.result));
            uart_puts(UART0_BASE, "\r\n");
        }
        uart_puts(UART0_BASE,"HTTP boot preparation: ");
        uart_putdec(UART0_BASE,(uint32_t)(http_rc < 0 ? -http_rc : http_rc));
        uart_puts(UART0_BASE,http_rc ? " (check SD, entropy and HTTPS settings)\r\n" : " ready\r\n");
    }
#ifdef APPLETINI_HTTP_SERVICE
    online_update_init(APPLETINI_FIRMWARE_IMAGE_VERSION_SHORT, g_installed_golden_version);
    {
        char installed_m[ONLINE_UPDATE_VERSION_BYTES];
        if (sd_volume_local() &&
            update_bundle_recover(mb_platform_flash(), board_revision_current() == BOARD_REV_B1))
            uart_puts(UART0_BASE, "Multitini bundle recovery incomplete. Check SD backups.\r\n");
        if (mb_platform_multitini_version(installed_m, sizeof installed_m) == MB_OK)
            online_update_enable_multitini(installed_m, board_revision_current() == BOARD_REV_B1);
    }
#endif
    (void)usb_hid_service_init();
    // USB init clears input state after the saved profile has been loaded.
    // Restore its mapping before enumeration can deliver the first report.
    onee_input_service_set_joystick_config(&config_menu.joystick_config);
    onee_service_bind_ui_policy(onee_ui_set_paused,
                                onee_ui_set_input_policy,
                                onee_ui_input_released,
                                NULL);
    int hid_rc = usb_hid_service_start();
    if (hid_rc == 0) {
        uart_puts(UART0_BASE, "usb1 start: ok\r\n");
    } else {
        uart_puts(UART0_BASE, "usb1 start: failed rc=");
        uart_putdec(UART0_BASE, (uint32_t)(-hid_rc));
        uart_puts(UART0_BASE, "\r\n");
    }

    config_menu.media_live = 1U;
    config_menu_apply_runtime(&config_menu);
    boot_menu_service_refresh_machine_policy();
    control_refresh_machine_policy();
    boot_debug_log_snapshot("after runtime apply");
    /* The remaining boot-init steps (asset loads, SmartPort media reload,
     * PSRAM benchmark, compositor init) block for a while before the main
     * loop's storage poll starts. If the host has already enumerated USB0 and
     * issued a READ, that deferred request would otherwise sit unserviced for
     * the whole stretch (~700 ms first-read stall). Pump the USB0 storage poll
     * between the heavy steps so early reads are serviced promptly. */
    usb0_priority_checkpoint();
    config_menu_apply_startup_assets(&config_menu);
    usb0_priority_checkpoint();
    if (smartport_service_started != 0U) {
        int smartport_reload_rc =
            smartport_service_reset_media(SMARTPORT_SERVICE_ALL_DEVICES);
        if (smartport_reload_rc == 0) {
            uart_puts(UART0_BASE, "SmartPort service: media refreshed after startup assets\r\n");
        } else {
            uart_puts(UART0_BASE, "SmartPort service: media refresh failed rc=");
            uart_putdec(UART0_BASE, (uint32_t)(-smartport_reload_rc));
            uart_puts(UART0_BASE, "\r\n");
        }
    }
    usb0_priority_checkpoint();

    if (g_update_meta_valid) {
        uart_puts(UART0_BASE, "Updater meta boot: ");
        uart_puts(UART0_BASE, g_installed_golden_version);
        uart_puts(UART0_BASE, "\r\n");
        uart_puts(UART0_BASE, "Updater local firmware: ");
        uart_puts(UART0_BASE, APPLETINI_FIRMWARE_IMAGE_VERSION_FULL);
        uart_puts(UART0_BASE, "\r\n");
    } else {
        uart_puts(UART0_BASE, "Updater meta: unavailable/invalid\r\n");
    }
    audio_apply_config();
    usb0_priority_checkpoint();
    psram_bench_runtime_map();
    psram_bench_init_defaults(&g_psram);
    (void)psram_bench_startup(&g_psram);
    usb0_priority_checkpoint();

    /* Initialize RGB565 output-frame production before the main loop starts
     * publishing completed compositor slots to fb_reader. */
    compositor_init(ui_compose_thunk);
    compositor_set_draw_context(&ui, &config_menu);
    ui_apply_output_mode(&config_menu, 1U);
    ui_apply_size_multiplier(&config_menu);
    g_usb1_background_compositor_ready = 1U;
    usb0_priority_checkpoint();
    if (hid_rc == 0) {
        usb1_boot_settle_begin();
    }
    boot_debug_log_snapshot("pre apple release");
    vtw_service_prepare_boot_start();
    card_control_mark_cpu0_ready();
    config_menu_start_boot_dhcp(&config_menu);
    XTime_GetTime(&boot_stage_started);
    card_control_publish_disk2_sound_samples();
    boot_timing_log("deferred Disk II sound publish", boot_stage_started);

    /* USB0 is detached by default. The USB tab starts the SD-card bridge
     * only as a modal maintenance state; SDD remains the persistent opt-in
     * USB0 personality. */
    uint8_t usb0_modal_was_active = 0U;
    uint8_t usb0_modal_redraw_pending = 0U;
    uint32_t usb0_modal_last_input_seq = 0U;
    uint8_t ftp_modal_was_active = 0U;
    uint8_t ftp_modal_redraw_pending = 0U;
    uint32_t ftp_modal_last_input_seq = 0U;

    while (1) {
        if (g_firmware_switch_fault != 0U) {
            (void)compositor_tick();
            continue;
        }
        uart_budget = 32U;
        http_service_clock(g_rtc.year,g_rtc.month,g_rtc.day,g_rtc.hour,g_rtc.min,g_rtc.sec,g_rtc.valid);
        if (g_firmware_switch_active == 0U) {
            net_service_set_via_hz(onee_service_isolation_confirmed() ?
                ((REG_READ(CARD_CTRL_ONEE_VIDEO_REG) & CARD_CTRL_ONEE_VIDEO_ACTIVE_50HZ_BIT) ?
                    1017812U : 1025641U) : 0U);
            if (http_service_getowner() != HTTP_OWNER_UPDATE ||
                control_online_update_ethernet_enabled(&config_menu)) {
                http_service_poll();
            }
            net_service_poll();
        }
        control_poll_usb0_sd_handover();
        if (g_firmware_switch_active == 0U) https_probe_poll();
        onee_service_poll();
        config_menu_poll_onee_mode(&config_menu);
        ui_sync_onee_standby(&config_menu);
        ui_close_menu_on_onee_running(&ui, &config_menu);
        ui_sync_onee_menu_pause(&config_menu);
        boot_menu_service_refresh_machine_policy();
        control_refresh_machine_policy();
#ifdef APPLETINI_HTTP_SERVICE
        /* A takeover may skip the rest of this loop. Withdraw the updater's
         * HTTP and SD ownership before that early continuation. */
        control_service_online_update(&ui, &config_menu);
        ui_poll_deferred_menu_close(&ui, &config_menu);
        control_service_cogs(&config_menu);
#endif
        if (vtw_service_boot_start_pending() != 0U) {
            /* Keep RESET transport cleanup and HDMI alive during takeover.
             * USB enumeration and media work must not delay this first boot.
             * The native //e is waiting in the ROM gate, before storage code. */
            ui_handle_apple_reset(&ui, &config_menu);
            vtw_service_poll();
            (void)compositor_tick();
            continue;
        }
        if (vtw_service_boot_handoff_pending() != 0U) {
            /* Apply the requested speed before the first storage command.
             * A failed live write retries without delaying normal services. */
            vtw_service_poll();
        }
        config_menu_poll_ethernet(&config_menu);
        if (g_shared_sd_active || g_usb0_sd_handover_pending) {
            ui_handle_apple_reset(&ui, &config_menu);
            smartport_service_poll();
            vtw_service_poll();
        }
        if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) != 0U) {
            if (ftp_modal_was_active == 0U) {
                ftp_modal_was_active = 1U;
                ftp_modal_last_input_seq = ui.input_seq;
                ftp_modal_redraw_pending = 1U;
            }

            ftp_sd_service_poll();
            if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) != 0U) {
                usb_hid_service_poll();
                usb1_boot_settle_poll(&config_menu);
            }
            if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) != 0U) {
                uint32_t boot_menu_budget = 8U;

                do {
                    const boot_menu_event_t boot_event = boot_menu_service_poll();

                    if (boot_event.type == BOOT_MENU_EVENT_NONE) {
                        break;
                    }

                    switch (boot_event.type) {
                    case BOOT_MENU_EVENT_OPEN:
                        g_usb_menu_owned = 0U;
                        ui_set_boot_menu_visible(&ui, &config_menu, 1U);
                        break;
                    case BOOT_MENU_EVENT_CLOSE:
                        ui_set_boot_menu_visible(&ui, &config_menu, 0U);
                        ftp_modal_redraw_pending = 1U;
                        break;
                    case BOOT_MENU_EVENT_INPUT:
                        ui_handle_input_with_config(&ui, &config_menu, boot_event.input);
                        if (ui.input_seq != ftp_modal_last_input_seq) {
                            ftp_modal_last_input_seq = ui.input_seq;
                            ftp_modal_redraw_pending = 1U;
                        }
                        break;
                    default:
                        break;
                    }

                    ftp_sd_service_poll();
                    if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) == 0U) {
                        ftp_modal_redraw_pending = 1U;
                        break;
                    }
                    boot_menu_budget--;
                } while (boot_menu_budget != 0U);
            }
            if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) != 0U) {
                uint32_t usb_menu_budget = 8U;

                do {
                    usb_hid_menu_event_t usb_event;

                    if (!usb_hid_service_pop_menu_event(&usb_event)) {
                        break;
                    }

                    ui_handle_usb_menu_event(&ui, &config_menu, &usb_event);
                    if (ui.input_seq != ftp_modal_last_input_seq) {
                        ftp_modal_last_input_seq = ui.input_seq;
                        ftp_modal_redraw_pending = 1U;
                    }
                    ftp_sd_service_poll();
                    if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) == 0U) {
                        ftp_modal_redraw_pending = 1U;
                        break;
                    }
                    usb_menu_budget--;
                } while (usb_menu_budget != 0U);
            }
            ui_sync_usb_menu_capture(&config_menu);
            if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) != 0U) {
                do {
                    uart_control_event_t control_event;
                    ui_input_t in;

                    control_event = uart_control_poll(&g_uart0_control, &g_uart_control_ops);
                    in = control_event.input;
                    ui_handle_input_with_config(&ui, &config_menu, in);
                    if (ui.input_seq != ftp_modal_last_input_seq) {
                        ftp_modal_last_input_seq = ui.input_seq;
                        ftp_modal_redraw_pending = 1U;
                    }
                    ftp_sd_service_poll();
                    if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) == 0U) {
                        ftp_modal_redraw_pending = 1U;
                        break;
                    }

                    control_event = uart_control_poll(&g_uart_control, &g_uart_control_ops);
                    in = control_event.input;
                    ui_handle_input_with_config(&ui, &config_menu, in);
                    if (ui.input_seq != ftp_modal_last_input_seq) {
                        ftp_modal_last_input_seq = ui.input_seq;
                        ftp_modal_redraw_pending = 1U;
                    }
                    ftp_sd_service_poll();
                    if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) == 0U) {
                        ftp_modal_redraw_pending = 1U;
                        break;
                    }

                    if (!uart_control_has_pending_input(&g_uart0_control) &&
                        !uart_control_has_pending_input(&g_uart_control)) {
                        break;
                    }
                    uart_budget--;
                } while (uart_budget != 0U);
            }
            ui_sync_usb_menu_capture(&config_menu);
            if (ftp_modal_redraw_pending != 0U) {
                static uint32_t last_seen_vblank_ftp_modal = 0U;
                const uint32_t cur_vblank = REG_READ(FB_STATUS_REG);

                if (cur_vblank != last_seen_vblank_ftp_modal) {
                    last_seen_vblank_ftp_modal = cur_vblank;
                    ui.frame++;
                    ui_update_fps(&ui);
                    ftp_sd_service_poll();
                    compositor_request_full_refresh();
                    (void)compositor_tick();
                    ftp_sd_service_poll();
                    ftp_modal_redraw_pending = 0U;
                }
            }
            if (config_menu_ethernet_ftp_sd_remote_active(&config_menu) == 0U) {
                ftp_modal_was_active = 0U;
                ftp_modal_last_input_seq = ui.input_seq;
            }
            continue;
        }
        if (config_menu_usb0_sd_remote_active(&config_menu) != 0U) {
            if (usb0_modal_was_active == 0U) {
                usb0_modal_was_active = 1U;
                usb0_modal_last_input_seq = ui.input_seq;
                usb0_modal_redraw_pending = 1U;
            }

            usb_storage_service_poll();
            if (usb_storage_service_consume_host_eject_request() != 0U) {
                config_menu_usb0_sd_remote_host_ejected(&config_menu);
                usb0_modal_redraw_pending = 1U;
            }

            if (config_menu_usb0_sd_remote_active(&config_menu) != 0U) {
                usb_hid_service_poll();
                usb1_boot_settle_poll(&config_menu);
            }
            if (config_menu_usb0_sd_remote_active(&config_menu) != 0U) {
                uint32_t boot_menu_budget = 8U;

                do {
                    const boot_menu_event_t boot_event = boot_menu_service_poll();

                    if (boot_event.type == BOOT_MENU_EVENT_NONE) {
                        break;
                    }

                    switch (boot_event.type) {
                    case BOOT_MENU_EVENT_OPEN:
                        g_usb_menu_owned = 0U;
                        ui_set_boot_menu_visible(&ui, &config_menu, 1U);
                        break;
                    case BOOT_MENU_EVENT_CLOSE:
                        /* CMD_MENU_CLOSED has already committed the ROM to
                         * its storage handoff.  A full runtime apply here
                         * would reprobe Disk II media while the Apple may
                         * already be executing the target slot ROM.  Menu
                         * edits apply when they are made, so close only
                         * tears down the UI state. */
                        ui_set_boot_menu_visible(&ui, &config_menu, 0U);
                        usb0_modal_redraw_pending = 1U;
                        break;
                    case BOOT_MENU_EVENT_INPUT:
                        ui_handle_input_with_config(&ui, &config_menu, boot_event.input);
                        if (ui.input_seq != usb0_modal_last_input_seq) {
                            usb0_modal_last_input_seq = ui.input_seq;
                            usb0_modal_redraw_pending = 1U;
                        }
                        break;
                    default:
                        break;
                    }

                    usb_storage_service_poll();
                    if (config_menu_usb0_sd_remote_active(&config_menu) == 0U) {
                        usb0_modal_redraw_pending = 1U;
                        break;
                    }
                    boot_menu_budget--;
                } while (boot_menu_budget != 0U);
            }
            if (config_menu_usb0_sd_remote_active(&config_menu) != 0U) {
                uint32_t usb_menu_budget = 8U;

                do {
                    usb_hid_menu_event_t usb_event;

                    if (!usb_hid_service_pop_menu_event(&usb_event)) {
                        break;
                    }

                    ui_handle_usb_menu_event(&ui, &config_menu, &usb_event);
                    if (ui.input_seq != usb0_modal_last_input_seq) {
                        usb0_modal_last_input_seq = ui.input_seq;
                        usb0_modal_redraw_pending = 1U;
                    }
                    usb_storage_service_poll();
                    if (config_menu_usb0_sd_remote_active(&config_menu) == 0U) {
                        usb0_modal_redraw_pending = 1U;
                        break;
                    }
                    usb_menu_budget--;
                } while (usb_menu_budget != 0U);
            }
            ui_sync_usb_menu_capture(&config_menu);
            if (config_menu_usb0_sd_remote_active(&config_menu) != 0U) {
                do {
                    uart_control_event_t control_event;
                    ui_input_t in;

                    control_event = uart_control_poll(&g_uart0_control, &g_uart_control_ops);
                    in = control_event.input;
                    ui_handle_input_with_config(&ui, &config_menu, in);
                    if (ui.input_seq != usb0_modal_last_input_seq) {
                        usb0_modal_last_input_seq = ui.input_seq;
                        usb0_modal_redraw_pending = 1U;
                    }
                    usb_storage_service_poll();
                    if (config_menu_usb0_sd_remote_active(&config_menu) == 0U) {
                        usb0_modal_redraw_pending = 1U;
                        break;
                    }

                    control_event = uart_control_poll(&g_uart_control, &g_uart_control_ops);
                    in = control_event.input;
                    ui_handle_input_with_config(&ui, &config_menu, in);
                    if (ui.input_seq != usb0_modal_last_input_seq) {
                        usb0_modal_last_input_seq = ui.input_seq;
                        usb0_modal_redraw_pending = 1U;
                    }
                    usb_storage_service_poll();
                    if (config_menu_usb0_sd_remote_active(&config_menu) == 0U) {
                        usb0_modal_redraw_pending = 1U;
                        break;
                    }

                    if (!uart_control_has_pending_input(&g_uart0_control) &&
                        !uart_control_has_pending_input(&g_uart_control)) {
                        break;
                    }
                    uart_budget--;
                } while (uart_budget != 0U);
            }
            ui_sync_usb_menu_capture(&config_menu);
            if (usb0_modal_redraw_pending != 0U &&
                (config_menu_usb0_sd_remote_active(&config_menu) == 0U ||
                 usb_storage_service_needs_attention() == 0)) {
                static uint32_t last_seen_vblank_modal = 0u;
                uint32_t cur_vblank = REG_READ(FB_STATUS_REG);
                if (cur_vblank != last_seen_vblank_modal) {
                    last_seen_vblank_modal = cur_vblank;
                    ui.frame++;
                    ui_update_fps(&ui);
                }
                usb_storage_service_poll();
                compositor_request_full_refresh();
                (void)compositor_tick();
                usb_storage_service_poll();
                usb0_modal_redraw_pending = 0U;
            }
            if (config_menu_usb0_sd_remote_active(&config_menu) == 0U) {
                usb0_modal_was_active = 0U;
                usb0_modal_last_input_seq = ui.input_seq;
            }
            continue;
        }

        ui_handle_apple_reset(&ui, &config_menu);
        boot_menu_service_refresh_machine_policy();
        control_refresh_machine_policy();
        usb0_priority_checkpoint();
        if (usb_sdd_service_active() ||
            usb_storage_service_needs_attention() == 0) {
            usb_hid_service_poll();
        }
        ui_start_onee_cold_reboot(&ui, &config_menu);
        /* Check for a waiting Apple between services, after reset handling.
         * Keep the regular poll below for missed IRQs. */
        smartport_service_poll_queued();
        usb1_boot_settle_poll(&config_menu);
        usb0_priority_checkpoint();
        ui_poll_sensors();
        usb0_priority_checkpoint();
        video_rom_service_poll();
        smartport_service_poll();
        video_rom_service_poll();
        onewww_poll();
        XTime settings_time;
        XTime_GetTime(&settings_time);
        settings_api_poll((uint32_t)(settings_time / ((COUNTS_PER_SECOND) / 1000U)),
                          config_menu_is_active(&config_menu), ui_remote_settings, &config_menu);
        usb0_priority_checkpoint();
        disk2_service_poll();
        usb0_priority_checkpoint();
        applicard_service_poll();
        ad8088_service_poll();
        usb0_priority_checkpoint();
        vtw_service_poll();
        usb0_priority_checkpoint();
        smartport_service_poll_queued();
        ui_poll_sd_media_arrival(&config_menu);
        usb0_priority_checkpoint();
        screenshot_service_poll();
        {
            screenshot_service_result_t screenshot_result;
            if (screenshot_service_take_result(&screenshot_result) != 0U) {
                ui_report_screenshot(&screenshot_result);
            }
        }
        usb0_priority_checkpoint();
        printer_service_poll();
        usb0_priority_checkpoint();
        /* apple_cycle_egress_poll() and the per-cycle renderer
         * dispatch run on CPU1 in AMP mode -- not here. */
        {
            uint32_t boot_menu_budget = 8U;

            do {
                const boot_menu_event_t boot_event = boot_menu_service_poll();

                if (boot_event.type == BOOT_MENU_EVENT_NONE) {
                    break;
                }

                switch (boot_event.type) {
                case BOOT_MENU_EVENT_OPEN:
                    g_usb_menu_owned = 0U;
                    ui_set_boot_menu_visible(&ui, &config_menu, 1U);
                    break;
                case BOOT_MENU_EVENT_CLOSE:
                    /* The Apple starts the selected storage handoff before
                     * CPU0 observes this close event.  Do not remount or
                     * reprobe media here; settings are applied at edit time. */
                    ui_set_boot_menu_visible(&ui, &config_menu, 0U);
                    break;
                case BOOT_MENU_EVENT_INPUT:
                    ui_handle_input_with_config(&ui, &config_menu, boot_event.input);
                    break;
                default:
                    break;
                }

                usb0_priority_checkpoint();
                boot_menu_budget--;
            } while (boot_menu_budget != 0U);
        }
        {
            uint32_t usb_menu_budget = 8U;

            do {
                usb_hid_menu_event_t usb_event;

                if (!usb_hid_service_pop_menu_event(&usb_event)) {
                    break;
                }

                ui_handle_usb_menu_event(&ui, &config_menu, &usb_event);
                usb0_priority_checkpoint();
                usb_menu_budget--;
            } while (usb_menu_budget != 0U);
        }
        ui_sync_usb_menu_capture(&config_menu);
        usb0_priority_checkpoint();
        smartport_service_poll_queued();
        do {
            uart_control_event_t control_event;
            ui_input_t in;

            control_event = uart_control_poll(&g_uart0_control, &g_uart_control_ops);
            in = control_event.input;

            ui_handle_input_with_config(&ui, &config_menu, in);
            usb0_priority_checkpoint();

            control_event = uart_control_poll(&g_uart_control, &g_uart_control_ops);
            in = control_event.input;

            ui_handle_input_with_config(&ui, &config_menu, in);
            usb0_priority_checkpoint();

            if (!uart_control_has_pending_input(&g_uart0_control) &&
                !uart_control_has_pending_input(&g_uart_control)) {
                break;
            }
            uart_budget--;
        } while (uart_budget != 0U);
        ui_sync_usb_menu_capture(&config_menu);

        ui_service_computer_reset(&ui, &config_menu);
        control_service_golden_boot_update(&config_menu);
        control_service_firmware_switch(&config_menu);
        ui_apply_output_mode(&config_menu, 0U);
        ui_apply_size_multiplier(&config_menu);

        /* Keep UI animation time tied to scanout, but let the compositor
         * run every loop. It normally returns immediately; when CPU1
         * publishes a fresh Apple frame before the next HDMI vblank, this
         * lets us supersede the pending output frame instead of adding a
         * full extra frame of latency. */
        {
            static uint32_t last_seen_vblank = 0u;
            uint32_t cur_vblank = REG_READ(FB_STATUS_REG);
            if (cur_vblank != last_seen_vblank) {
                last_seen_vblank = cur_vblank;
                ui.frame++;
                ui_update_fps(&ui);
                ui_sync_video_color_mode(&config_menu);
            }
            usb0_priority_checkpoint();
#ifdef APPLETINI_HTTP_SERVICE
            if (ui_transfer_composite_due(&ui, &config_menu)) {
                (void)compositor_tick();
            }
#else
            (void)compositor_tick();
#endif
            usb0_priority_checkpoint();
        }


    }
}
