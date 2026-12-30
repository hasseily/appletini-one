#ifndef CONFIG_MENU_H
#define CONFIG_MENU_H

#include <stddef.h>
#include <stdint.h>
#include "settings_api.h"

#define CONFIG_USB_SD_DISCARD 2U

#include "../lib/rtc_pcf8563.h"
#include "uart_control.h"
#include "disk2_service.h"
#include "uthernet2_control.h"
#include "usb_hid_service.h"
#include "onee_input_service.h"
#include "slot2_gamepad_service.h"
#include "vtw_speed.h"
#include "video_tone.h"
#include "online_update_core.h"
#include "../lib/multiboot.h"

#define CONFIG_MENU_STATUS_LEN 96U

enum { CONFIG_SAVE_FAILED, CONFIG_SAVED, CONFIG_SAVE_DEFERRED };
#define CONFIG_MENU_PATH_LEN 128U

/* File-manager "remember last directory" categories. Each feature that
 * picks files gets its own remembered directory (smartport shares one
 * across its slots; disk2 shares one across both drives). */
#define CONFIG_BROWSER_CAT_SMARTPORT 0U
#define CONFIG_BROWSER_CAT_DISK2     1U
#define CONFIG_BROWSER_CAT_BEZEL     2U
#define CONFIG_BROWSER_CAT_ROM       3U
#define CONFIG_BROWSER_CAT_PROFILE   4U
#define CONFIG_BROWSER_CAT_PRINTOUT  5U
#define CONFIG_BROWSER_CAT_COUNT     6U
#define CONFIG_MENU_USB_BIND_ACTION_COUNT 14U
#define CONFIG_MENU_USB_BIND_CAPTURE_NONE 0xFFU
#define CONFIG_MENU_BOOT_RESET_COMPUTER_ITEM 2U
#define CONFIG_MENU_BOOT_REBOOT_COMPUTER_ITEM 3U
#define CONFIG_MENU_BOOT_ONEE_ITEM 4U
#define CONFIG_MENU_BOOT_GOLDEN_UPDATER_ITEM 5U
#define CONFIG_MENU_BOOT_STARTUP_FIRMWARE_ITEM 6U
#define CONFIG_MENU_BOOT_SWITCH_FIRMWARE_ITEM 7U
#define CONFIG_MENU_BOOT_USB_BIND_RESET_ITEM 8U
/* The USB reset row is hidden while ONE//e owns the menu, so its focus index can
 * select the ONE//e-only video-standard row in that mode. */
#define CONFIG_MENU_BOOT_ONEE_STANDARD_ITEM \
    CONFIG_MENU_BOOT_USB_BIND_RESET_ITEM
#define CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM (CONFIG_MENU_BOOT_USB_BIND_RESET_ITEM + 1U)
#define CONFIG_MENU_BOOT_ITEM_COUNT \
    (CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + CONFIG_MENU_USB_BIND_ACTION_COUNT)
#define CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER UINT32_MAX
/* A verified firmware install needs the initial GS menu until RESET.
 * A manual reboot into the same updater does not. */
#define CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE (UINT32_MAX - 1U)
#define CONFIG_MENU_PROFILE_ITEM_COUNT 5U
#define CONFIG_MENU_ETHERNET_ADDRESS_STATIC 0U
#define CONFIG_MENU_ETHERNET_ADDRESS_DHCP 1U

enum { CONFIG_COMPUTER_NONE, CONFIG_COMPUTER_RESET, CONFIG_COMPUTER_REBOOT };

typedef enum {
    CONFIG_MENU_ONEE_MODE_OFF = 0,
    CONFIG_MENU_ONEE_MODE_RUNNING,
    CONFIG_MENU_ONEE_MODE_LOCKED
} config_menu_onee_mode_state_t;

typedef enum {
    CONFIG_MENU_USB_BIND_ACTION_UP = 0,
    CONFIG_MENU_USB_BIND_ACTION_DOWN,
    CONFIG_MENU_USB_BIND_ACTION_LEFT,
    CONFIG_MENU_USB_BIND_ACTION_RIGHT,
    CONFIG_MENU_USB_BIND_ACTION_TAB_UP,
    CONFIG_MENU_USB_BIND_ACTION_TAB_DOWN,
    CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_A2,
    CONFIG_MENU_USB_BIND_ACTION_SCREENSHOT_1080P,
    CONFIG_MENU_USB_BIND_ACTION_OK,
    CONFIG_MENU_USB_BIND_ACTION_BACK,
    /* Global virtual-TransWarp speed actions (keyboard keys, fire with
     * the menu open or closed; unbound by default). */
    CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_TOGGLE,
    CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_UP,
    CONFIG_MENU_USB_BIND_ACTION_VTW_SPEED_DOWN,
    CONFIG_MENU_USB_BIND_ACTION_VTW_SLUG_TOGGLE
} config_menu_usb_bind_action_t;

typedef enum {
    CONFIG_SLOT5_PROCESSOR_Z80 = 0,
    CONFIG_SLOT5_PROCESSOR_AD8088,
    CONFIG_SLOT5_PROCESSOR_TRANSPORTER,
    CONFIG_SLOT5_PROCESSOR_COUNT
} config_slot5_processor_t;

typedef struct {
    void *ctx;
    void (*set_scanlines)(void *ctx, uint8_t mode);
    uint8_t (*get_scanlines)(void *ctx);
    void (*set_video_pixel_mask)(void *ctx, uint8_t mode);
    void (*set_video_tone)(void *ctx, video_tone_t tone);
    uint8_t (*get_video_pixel_mask)(void *ctx);
    void (*set_video_ghosting)(void *ctx, uint8_t strength);
    uint8_t (*get_video_ghosting)(void *ctx);
    void (*set_video_blur)(void *ctx, uint8_t strength);
    uint8_t (*get_video_blur)(void *ctx);
    void (*set_video_glow)(void *ctx, uint8_t strength);
    uint8_t (*get_video_glow)(void *ctx);
    void (*set_video_dot_bleed)(void *ctx, uint8_t level);
    uint8_t (*get_video_dot_bleed)(void *ctx);
    void (*set_format_badge)(void *ctx, uint8_t enabled);
    uint8_t (*get_format_badge)(void *ctx);
    void (*set_border)(void *ctx, uint8_t enabled, uint8_t color, uint8_t flood);
    uint8_t (*get_border_enabled)(void *ctx);
    uint8_t (*get_border_color)(void *ctx);
    uint8_t (*get_border_flood)(void *ctx);
    void (*set_video_output)(void *ctx,
                             uint8_t mono_enable,
                             uint8_t mono_color,
                             uint8_t color_mode,
                             uint8_t video7_auto_mono_enable,
                             uint8_t dhgr_col140m_enable,
                             int8_t clean_phase_cycles,
                             int8_t pal_phase_cycles);
    uint8_t (*get_video_output_mono)(void *ctx);
    uint8_t (*get_video_output_mono_color)(void *ctx);
    uint8_t (*get_video_output_color_mode)(void *ctx);
    uint8_t (*get_video7_auto_mono_enabled)(void *ctx);
    uint8_t (*get_dhgr_col140m_enabled)(void *ctx);
    int8_t (*get_clean_video_phase_cycles)(void *ctx);
    int8_t (*get_pal_video_phase_cycles)(void *ctx);
    uint8_t (*is_apple_video_50hz)(void *ctx);
    void (*set_onee_video_50hz)(void *ctx, uint8_t enable);
    uint8_t (*get_onee_video_50hz)(void *ctx);
    uint8_t (*get_onee_video_active_50hz)(void *ctx);
    void (*set_boot_timeout_ticks)(void *ctx, uint32_t ticks);
    void (*set_boot_handoff)(void *ctx, uint8_t handoff);
    uint8_t (*set_onee_mode)(void *ctx, uint8_t enable);
    void (*restore_onee_mode_intent)(void *ctx, uint8_t enable);
    uint8_t (*get_onee_mode_persist_update)(void *ctx, uint8_t *enable);
    void (*ack_onee_mode_persist_update)(void *ctx, uint8_t enable);
    uint8_t (*get_onee_mode_state)(void *ctx);
    uint32_t (*get_onee_mode_status)(void *ctx);
    /* Non-zero while the service still holds a saved ON as a pending restore
     * which has not yet passed the PL safety check. */
    uint8_t (*get_onee_restore_pending)(void *ctx);
    void (*set_clock_enabled)(void *ctx, uint8_t enable);
    void (*set_supersprite_enabled)(void *ctx, uint8_t enable);
    void (*set_ssc_enabled)(void *ctx, uint8_t enable);
    void (*set_sdd_stream_enabled)(void *ctx, uint8_t enable);
    int (*set_usb0_sd_remote_mount)(void *ctx, uint8_t enable);
    int (*set_ethernet_ftp_sd_remote)(void *ctx,
                                      uint8_t enable,
                                      char *detail,
                                      size_t detail_len);
    void (*set_slot_enabled)(void *ctx, uint8_t slot, uint8_t enable);
    uint8_t (*get_slot_enabled)(void *ctx, uint8_t slot);
    void (*set_slot2_card)(void *ctx, uint8_t card);
    uint8_t (*slot2_phasor_available)(void *ctx);
    void (*set_slot2_player_devices)(void *ctx, const uint8_t devices[4]);
    void (*set_slot5_processor)(void *ctx, uint8_t processor);
    void (*set_applicard_resource_max)(void *ctx, uint8_t maximum);
    void (*set_vtw_cpu)(void *ctx, vtw_cpu_t cpu);
    void (*set_vtw_config)(void *ctx,
                           uint8_t enable,
                           uint8_t ignore_c074,
                           uint8_t disable_disk2_accel);
    /* Explicit speed selection, distinct from reapplying saved settings. */
    void (*set_vtw_speed)(void *ctx, vtw_cpu_t cpu, vtw_speed_t speed, uint8_t force);
    void (*set_vtw_turbo_enabled)(void *ctx, uint8_t enable);
    void (*set_vtw_slug_key_enabled)(void *ctx, uint8_t enable);
    /* II/II+ host only: read the real game-port buttons under vTW. */
    void (*set_vtw_iiplus_buttons)(void *ctx, uint8_t use_real);
    /* Per-region slowdown (TransWarp DIP block 2): region enable mask +
     * 1 MHz window duration in Apple cycles. */
    void (*set_vtw_slowdown)(void *ctx, uint16_t region_mask, uint16_t cycles);
    /* Full USB1 host re-enumeration (stop + start), for devices too slow
     * to enumerate at power-on. */
    void (*refresh_usb1)(void *ctx);
    /* Presence is cached for drawing; mutations recheck flash in the platform. */
    uint8_t (*get_multiboot_status)(void *ctx, uint8_t *present_mask,
                                   uint32_t *default_product);
    int (*set_startup_firmware)(void *ctx, uint32_t product);
    int (*request_firmware_switch)(void *ctx, uint32_t target);
    /* Version is a verified flash snapshot; drawing never reads flash or SD. */
    void (*get_golden_boot_version)(void *ctx, char *dst, size_t capacity);
    uint8_t (*get_golden_boot_file_present)(void *ctx);
    /* ONE//e and the physical Apple II's initial boot menu are eligible.
     * The platform holds the host in RESET upon confirmation. After handing
     * off to the host OS, or without this callback, updating is unavailable. */
    uint8_t (*get_golden_boot_update_allowed)(void *ctx);
    /* Queue only. The main loop validates, saves media, writes, and reboots. */
    int (*request_golden_boot_update)(void *ctx);
    /* Snapshot only; requests queue work for the main loop. No network or
     * flash operation runs inside the menu input/render callbacks. */
    void (*get_online_update_status)(void *ctx, online_update_snapshot_t *status);
    uint8_t (*get_online_update_check_allowed)(void *ctx);
    uint8_t (*get_online_update_allowed)(void *ctx, uint8_t kind);
    int (*request_online_update_check)(void *ctx);
    int (*request_online_update_download)(void *ctx, uint8_t kind);
    void (*cancel_online_update)(void *ctx);
    int (*request_online_update_install)(void *ctx, uint8_t kind);
    void (*set_phasor_pan)(void *ctx, uint32_t pan_lo, uint32_t pan_hi);
    void (*set_phasor_audio)(void *ctx,
                             int8_t bass,
                             int8_t mid,
                             int8_t treble,
                             int8_t warmth,
                             int8_t volume,
                             int8_t ssi_volume_db,
                             uint8_t psg_ay_mode,
                             uint8_t mockingboard_only);
    void (*set_mouse_sensitivity)(void *ctx, uint8_t sensitivity);
    void (*set_mouse_source)(void *ctx, const usb_controller_identity_t *source);
    void (*set_disk2_sound_volume)(void *ctx, uint8_t volume);
    void (*play_disk2_sound_event)(void *ctx, uint8_t event);
    const char *(*get_smartport_image_path)(uint8_t device);
    int (*set_smartport_image_path)(void *ctx, uint8_t device, const char *path);
    int (*reset_smartport_media)(void *ctx, uint8_t device);
    int (*set_disk2_images)(const char *first, const char *second);
    int (*set_disk2_image_path)(void *ctx, uint8_t drive, const char *path);
    uint8_t (*disk2_fault)(uint8_t drive);
    int (*disk2_recover)(uint8_t drive, uint8_t expected, uint8_t discard);
    const char *(*disk2_path)(uint8_t drive);
    int (*reset_disk2_media)(void *ctx, uint8_t drive);
    uint8_t (*get_disk2_image_read_only)(void *ctx, uint8_t drive);
    int (*set_bezel_path)(void *ctx, const char *path);
    int (*read_rtc)(void *ctx, rtc_pcf8563_time_t *time);
    int (*write_rtc)(void *ctx, const rtc_pcf8563_time_t *time);
    int (*ethernet_read_config)(void *ctx, uthernet2_network_config_t *config);
    int (*ethernet_write_config)(void *ctx,
                                 const uthernet2_network_config_t *config);
    int (*ethernet_test)(void *ctx, uthernet2_test_result_t *result);
    int (*ethernet_dhcp_start)(void *ctx,
                               const uthernet2_network_config_t *initial,
                               const uint8_t mac[UTHERNET2_MAC_LEN],
                               char *detail,
                               size_t detail_len);
    int (*ethernet_dhcp_poll)(void *ctx,
                              uthernet2_network_config_t *lease,
                              char *detail,
                              size_t detail_len);
    void (*ethernet_dhcp_cancel)(void *ctx);
} config_menu_platform_t;

typedef struct {
    uint8_t active;
    uint32_t tab;
    uint32_t item_focus;
    uint8_t boot_timeout_mode;
    uint8_t boot_device;
    uint8_t onee_mode_state;     /* live service state */
    uint32_t onee_mode_status;   /* live PL supervisor readback */
    uint8_t onee_persisted_enabled; /* global config only; never profiled */
    uint8_t onee_video_50hz;     /* desired profile standard; 0 NTSC, 1 PAL */
    uint8_t onee_persist_write_failed;
    uint32_t onee_persist_retry_polls;
    uint8_t scanlines_mode;
    uint8_t video_pixel_mask;
    video_tone_t video_tone;
    uint8_t output_mode; /* display_modes.h ID; saved with each profile */
    uint8_t size_multiplier; /* 0: maximum fit; 1/2: requested picture scale */
    uint8_t video_output_mono;
    uint8_t video_mono_color;
    uint8_t video_color_mode;
    uint8_t video7_auto_mono_enabled;
    uint8_t dhgr_col140m_enabled;
    uint8_t video_ghosting_strength;
    uint8_t video_blur_strength;
    uint8_t video_glow_strength;
    uint8_t video_dot_bleed;
    /* Temporary legacy values used while loading a config or profile. */
    uint8_t video_legacy_horizontal;
    uint8_t video_filter_explicit;
    uint8_t video_legacy_vertical;
    uint8_t video_smoothing_explicit;
    uint8_t video_legacy_crt_blending;
    uint8_t video_legacy_crt_explicit;
    uint8_t video_blending_vertical_explicit;
    uint8_t video_blending_horizontal_explicit;
    uint8_t format_badge_enabled;
    uint8_t border_enabled;
    uint8_t border_color;
    uint8_t border_flood;
    int8_t clean_video_phase_cycles;
    int8_t pal_video_phase_cycles;
    char video_rom_path[CONFIG_MENU_PATH_LEN];  /* SD override; "" = built-in */
    uint8_t show_debugging;
    uint8_t show_bezel;
    char bezel_path[CONFIG_MENU_PATH_LEN];
    uint8_t smartport_slots[8];
    char smartport_disk_paths[8][CONFIG_MENU_PATH_LEN];
    uint8_t disk2_slot6_enabled;
    uint8_t disk2_activity_visible;
    uint8_t disk2_sound_volume;
    uint8_t disk2_slots[2][4];
    char disk2_disk_paths[2][CONFIG_MENU_PATH_LEN];
    uint8_t slot2_card;
    uint8_t slot2_displaced;
    uint8_t slot2_card_explicit; /* per-file key precedence over the legacy mouse key */
    uint8_t slot2_player_devices[4]; /* 0 Auto, 1..8 USB device, 9 Off */
    uint8_t mouse_slot2_enabled; /* derived from slot2_card for older callers */
    uint8_t mouse_sensitivity;
    usb_controller_identity_t mouse_source; /* Empty selects all mouse interfaces. */
    uint8_t applicard_slot5_enabled; /* selected coprocessor in slot 5 */
    uint8_t slot5_processor;         /* config_slot5_processor_t */
    uint8_t applicard_resource_max;  /* 0 = standard CPU share, 1 = maximum */
    uint8_t vtw_enabled;             /* virtual TransWarp accelerator */
    uint8_t vtw_iigs_ram;            /* GS_RAM_* on the next IIgs boot */
    uint8_t vtw_iigs_speed;          /* index in vtw_gs_speeds */
    uint8_t vtw_iigs_video_mirror;   /* keep motherboard video in sync */
    vtw_speed_t vtw_65c02_speed;
    vtw_speed_t vtw_65816_speed;
    vtw_cpu_t vtw_cpu;
    uint8_t vtw_turbo_enabled;       /* allow TURBO speed (default off) */
    uint8_t vtw_ignore_c074;         /* ignore every $C074 speed-switch write */
    uint8_t vtw_disable_disk2_accel; /* force Disk II onto physical 1MHz path */
    uint8_t vtw_slug_key_enabled;    /* arm the 0.05 MHz slug USB key (def off) */
    uint8_t vtw_keys[VTW_KEY_COUNT];
    uint8_t keyboard_page_active;
    uint8_t keyboard_focus;
    uint8_t computer_confirm;
    uint8_t computer_accept;
    uint8_t computer_request;
    uint8_t vtw_iiplus_buttons;      /* II/II+: read real game-port buttons (def off) */
    uint16_t vtw_slowdown_mask;      /* per-region 1MHz: [6:0] slots, [7] float/video, [8] paddle */
    uint16_t vtw_slowdown_cycles;    /* 1 MHz window per region access (0 = off) */
    uint8_t supersprite_enabled;   /* SuperSprite VDP in slot 7 (excl. SmartPort) */
    uint8_t sdd_stream_enabled;    /* USB0 bus-event stream for SuperDuperDisplay */
    uint8_t usb0_sd_remote_active; /* modal USB0 SD-card mass-storage bridge */
    onee_input_joystick_config_t joystick_config;
    uint8_t joystick_page_active;
    uint8_t joystick_paddle;
    uint8_t joystick_focus;
    uint8_t mockingboard_slot4_enabled;
    uint8_t mockingboard_pan[12];
    int8_t phasor_bass;
    int8_t phasor_mid;
    int8_t phasor_treble;
    int8_t phasor_warmth;
    int8_t phasor_volume;
    int8_t phasor_ssi_volume_db;
    uint8_t phasor_ssi_pan[2];
    uint8_t phasor_psg_ay_mode;
    uint8_t phasor_mockingboard_only;  /* lock card to Mockingboard mode */
    uint8_t ethernet_slot1_enabled;
    uint8_t ssc_slot1_enabled;     /* virtual SSC printer, shares slot 1 */
    uint8_t ethernet_config_enabled;
    uint8_t ethernet_address_mode;
    uint8_t ethernet_edit_index;
    uint8_t ethernet_dhcp_pending;
    uint8_t ethernet_dhcp_acquired; /* current session only */
    uint8_t ethernet_dhcp_report;
    uint8_t ethernet_ftp_sd_remote_active;
    uthernet2_network_config_t ethernet_config;
    uint8_t clock_enabled;
    uint8_t ram_enabled;
    uint8_t ramworks_enabled;
    uint8_t vtw_private_ram;
    uint8_t ramworks_16mb;          /* 255 banks in place of 127 */
    uint8_t sp_ramdisk_enabled;
    uint8_t settings_loaded;
    uint8_t media_live;
    uint8_t session_only;
    uint8_t usb_save_failed;
    uint8_t usb_handover_waiting;
    uint8_t disk_fault, fault_drive;
    uint8_t discard_confirm;
    uint8_t discard_selected;
    uint8_t sd_save_deferred;
    uint8_t sd_share_verified;
    uint8_t multiboot_ready;
    uint8_t multiboot_present_mask; /* bit 0 Appletini, bit 1 Multitini */
    uint32_t startup_firmware;
    char golden_boot_version[32];
    uint8_t golden_boot_file_present;
    uint8_t golden_boot_update_allowed;
    uint8_t golden_boot_update_confirm;
    uint8_t golden_boot_confirm_update; /* Cancel (0) is the initial choice. */
    uint8_t golden_boot_update_pending;
    online_update_snapshot_t online_update; /* transient, never serialized */
    char online_update_ui_error[CONFIG_MENU_STATUS_LEN];
    uint8_t online_update_confirm;
    uint8_t online_update_confirm_update; /* Cancel is the initial choice. */
    uint8_t online_update_confirm_kind;
    uint8_t online_update_confirm_install;
    uint8_t online_update_download_pending;
    uint8_t online_update_install_pending;
    uint8_t cogs_active;
    uint8_t cogs_selected;
    uint8_t about_credits_active; /* transient focus, independent of update actions */
    usb_hid_menu_source_t usb_menu_bindings[CONFIG_MENU_USB_BIND_ACTION_COUNT];
    uint8_t usb_binding_capture;
    uint8_t usb_bindings_editable;
    uint8_t usb_owned;
    uint8_t status_warning;
    uint8_t browser_active;
    uint8_t browser_target;
    uint16_t browser_selected;
    uint16_t browser_top;
    uint16_t browser_count;
    uint32_t browser_more;
    uint8_t browser_long_path;
    char browser_dir[CONFIG_MENU_PATH_LEN];
    /* Last-visited browse directory per feature category (see
     * CONFIG_BROWSER_CAT_*). The file manager reopens here next time, or
     * falls back to the feature default / card root if it is unreachable. */
    char browser_last_dir[CONFIG_BROWSER_CAT_COUNT][CONFIG_MENU_PATH_LEN];
    uint8_t profile_carousel_active;
    uint16_t profile_selected;
    uint16_t profile_count;
    uint8_t profile_more;
    uint8_t profile_long_path;
    char profile_dir[CONFIG_MENU_PATH_LEN];
    char profile_source_dir[CONFIG_MENU_PATH_LEN];
    uint8_t profile_name_editor_active;
    uint8_t profile_name_editor_mode;
    uint8_t profile_name_editor_virtual;
    uint8_t profile_name_editor_vk_index;
    char profile_name_editor_text[CONFIG_MENU_PATH_LEN];
    char profile_name_editor_target_dir[CONFIG_MENU_PATH_LEN];
    /* Printout browser file actions (action picker, rename, delete confirm). */
    uint8_t printout_action_active;
    uint8_t printout_action_focus;
    uint8_t printout_editor_active;
    uint8_t printout_editor_virtual;
    uint8_t printout_editor_vk_index;
    uint8_t printout_delete_confirm_active;
    char printout_editor_text[CONFIG_MENU_PATH_LEN];
    char printout_action_name[CONFIG_MENU_PATH_LEN];
    char printout_action_path[CONFIG_MENU_PATH_LEN];
    rtc_pcf8563_time_t clock_time;
    config_menu_platform_t platform;
    char status[CONFIG_MENU_STATUS_LEN];
} config_menu_t;

void config_menu_set_status(config_menu_t *menu, uint8_t warning, const char *text);
void config_menu_init(config_menu_t *menu);
void config_menu_bind_platform(config_menu_t *menu, const config_menu_platform_t *platform);
void config_menu_refresh_multiboot(config_menu_t *menu);
void config_menu_refresh_golden_boot(config_menu_t *menu);
void config_menu_golden_boot_update_finished(config_menu_t *menu, const char *error);
/* Copies live counters; returns true for immediate stage/state/error redraws.
 * Main paints progress-only changes on its monotonic 100ms schedule. */
uint8_t config_menu_poll_online_update(config_menu_t *menu);
uint32_t config_menu_about_credits_offset(void);
void config_menu_online_update_finished(config_menu_t *menu, const char *error);
uint8_t config_menu_flush_settings(config_menu_t *menu);
void config_menu_apply_boot_runtime(config_menu_t *menu);
void config_menu_apply_runtime(config_menu_t *menu);
uint8_t config_menu_effective_video_color_mode(const config_menu_t *menu);
void config_menu_apply_startup_assets(config_menu_t *menu);
void config_menu_start_boot_dhcp(config_menu_t *menu);
uint8_t config_menu_start_ethernet_dhcp(config_menu_t *menu, uint8_t report);
void config_menu_poll_onee_mode(config_menu_t *menu);
void config_menu_poll_ethernet(config_menu_t *menu);
void config_menu_retry_settings_if_needed(config_menu_t *menu);
void config_menu_set_sdd_stream(config_menu_t *menu, uint8_t enable);
void config_menu_set_phasor_slot(config_menu_t *menu, uint8_t slot);
uint8_t config_menu_phasor_slot_enabled(const config_menu_t *menu, uint8_t slot);
void config_menu_refresh_vtw_slowdown(config_menu_t *menu);
void config_menu_set_applicard_enabled(config_menu_t *menu, uint8_t enable);
void config_menu_set_vtw_enabled(config_menu_t *menu, uint8_t enable);
void config_menu_set_vtw_speed(config_menu_t *menu,
                               uint8_t speed_mode,
                               uint8_t pace_divider);
void config_menu_stop_usb0_sd_remote(config_menu_t *menu);
void config_menu_usb0_sd_remote_host_ejected(config_menu_t *menu);
uint8_t config_menu_usb0_sd_remote_active(const config_menu_t *menu);
void config_menu_start_ethernet_ftp_sd_remote(config_menu_t *menu);
void config_menu_stop_ethernet_ftp_sd_remote(config_menu_t *menu);
uint8_t config_menu_ethernet_ftp_sd_remote_active(const config_menu_t *menu);
uint8_t config_menu_cogs_active(const config_menu_t *menu);
uint8_t config_menu_is_active(const config_menu_t *menu);
uint8_t config_menu_output_mode(const config_menu_t *menu);
uint8_t config_menu_size_multiplier(const config_menu_t *menu);
uint8_t config_menu_storage_activity_page_visible(const config_menu_t *menu);
void config_menu_set_active(config_menu_t *menu, uint8_t active);
/* Focus the manual ONE//e switch without changing or saving its value. */
void config_menu_focus_onee_setup(config_menu_t *menu);
void config_menu_toggle(config_menu_t *menu);
void config_menu_set_usb_bindings_editable(config_menu_t *menu, uint8_t editable);
void config_menu_set_usb_owned(config_menu_t *menu, uint8_t usb_owned);
uint8_t config_menu_handle_input(config_menu_t *menu, ui_input_t input);
uint8_t config_menu_physical_iigs(const config_menu_t *menu);
uint8_t config_menu_border_fills_background(const config_menu_t *menu);
uint8_t config_menu_glow_locked(const config_menu_t *menu);
const char *config_menu_usb_binding_action_text(const config_menu_t *menu, uint32_t action);
const char *config_menu_usb_binding_source_text(usb_hid_menu_source_t source);
uint8_t config_menu_usb_binding_capture_action(const config_menu_t *menu);
uint8_t config_menu_capture_usb_binding(config_menu_t *menu,
                                        usb_hid_menu_source_t source);
ui_key_t config_menu_translate_usb_binding(const config_menu_t *menu,
                                           usb_hid_menu_source_t source);
/* Fixed controller actions bypass saved bindings. An additional source binding
 * uses only an explicit table entry, without the old mouse-button aliases. */
ui_key_t config_menu_translate_usb_fixed_action(usb_hid_menu_action_t action);
ui_key_t config_menu_translate_usb_binding_explicit(const config_menu_t *menu,
                                                    usb_hid_menu_source_t source);
/* Controller shoulders change tabs even from an ordinary child page. */
uint8_t config_menu_handle_usb_fixed_tab(config_menu_t *menu, int direction);
usb_hid_menu_source_t config_menu_usb_ok_binding_source(const config_menu_t *menu);
usb_hid_menu_source_t config_menu_usb_open_close_binding_source(const config_menu_t *menu);
usb_hid_menu_source_t config_menu_usb_screenshot_a2_binding_source(
    const config_menu_t *menu);
usb_hid_menu_source_t config_menu_usb_screenshot_1080p_binding_source(
    const config_menu_t *menu);
usb_hid_menu_source_t config_menu_usb_vtw_binding_source(
    const config_menu_t *menu, uint32_t action);
uint8_t config_menu_remote(void *ctx, uint8_t op, const char *key, const char *value,
                           settings_reply_t *reply);
void config_menu_draw(uint16_t *fb, const config_menu_t *menu, uint8_t usb_owned);

#endif
