/* Native file-level regression. Device services and unrelated setting helpers
 * are substitutes; serialization/parser/reset/profile/apply code is production. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "config_menu_internal.h"
#include "profile_manager.h"
#include "card_control_regs.h"
#include "display_modes.h"
#include "video_mono.h"
#include "video_blur.h"
#include "video_ghosting.h"
#include "video_glow.h"
#include "video_filter_config.h"
#include "video_pixel_mask.h"

/* CONSTANTS */
#define SD_IMAGE_COUNT 10
#define SD_SP_FIRST 2
static int conflict;
static int sd_check_images(const char *const paths[SD_IMAGE_COUNT], unsigned *first, unsigned *second)
{
    (void)paths;
    *first = 0;
    *second = SD_SP_FIRST;
    return conflict;
}
static int sd_volume_local(void) { return 1; }
static void boot_menu_service_set_gs_options(uint8_t mode, uint8_t mirror, uint8_t divider)
{ (void)mode; (void)mirror; (void)divider; }

#define CHECK(condition, message) do { if (!(condition)) { \
    fprintf(stderr, "FAIL line %u: %s\n", __LINE__, message); exit(1); } } while (0)

typedef struct {
    char path[CONFIG_MENU_PATH_LEN];
    char bytes[APPLETINI_CFG_MAX];
    unsigned length;
    unsigned writes;
} memory_file_t;
static memory_file_t files[16];
static unsigned file_count;
static uint8_t fail_read;
static unsigned desired_calls, mode_calls, restore_calls;
static uint8_t desired, active;

static memory_file_t *file_for(const char *path, int create)
{
    unsigned index;
    for (index = 0; index < file_count; ++index) {
        if (strcmp(files[index].path, path) == 0) return &files[index];
    }
    if (!create) return NULL;
    for (index = 0; index < file_count; ++index) {
        if (!files[index].path[0]) {
            snprintf(files[index].path, sizeof(files[index].path), "%s", path);
            return &files[index];
        }
    }
    CHECK(file_count < 16, "file adapter capacity");
    snprintf(files[file_count].path, sizeof(files[file_count].path), "%s", path);
    return &files[file_count++];
}

static FRESULT config_menu_open_path(FIL *file, const char *path, BYTE mode)
{
    memory_file_t *data = file_for(path, (mode & FA_CREATE_ALWAYS) != 0);
    if (data == NULL) return FR_NO_FILE;
    if ((mode & FA_CREATE_ALWAYS) != 0) data->length = 0;
    file->slot = (unsigned)(data - files);
    file->position = 0;
    return FR_OK;
}
#define f_size(file) files[(file)->slot].length
static FRESULT f_read(FIL *file, void *buffer, UINT length, UINT *read)
{
    memory_file_t *data = &files[file->slot];
    if (fail_read == 1) return FR_DISK_ERR;
    *read = data->length < length ? data->length : length;
    if (fail_read == 2 && *read) --*read;
    memcpy(buffer, data->bytes, *read);
    return FR_OK;
}
static unsigned attempts;
static FRESULT f_write(FIL *file, const void *buffer, UINT length, UINT *written)
{
    memory_file_t *data = &files[file->slot];
    ++attempts;
    CHECK(length < sizeof(data->bytes), "serialized file fits");
    memcpy(data->bytes, buffer, length);
    data->bytes[length] = '\0';
    data->length = length;
    ++data->writes;
    *written = length;
    return FR_OK;
}
static FRESULT f_close(FIL *file) { (void)file; return FR_OK; }
static FRESULT f_sync(FIL *file) { (void)file; return FR_OK; }
static int fail_publish;
static FRESULT f_stat(const char *path, FILINFO *info)
{
    (void)info;
    return file_for(path, 0) ? FR_OK : FR_NO_FILE;
}
static FRESULT f_unlink(const char *path)
{
    memory_file_t *file = file_for(path, 0);
    if (!file) return FR_NO_FILE;
    memset(file, 0, sizeof(*file));
    return FR_OK;
}
static FRESULT f_rename(const char *from, const char *to)
{
    memory_file_t *file = file_for(from, 0);
    if (!file) return FR_NO_FILE;
    if (file_for(to, 0)) return FR_EXIST;
    if (fail_publish && strstr(from, ".tmp")) return FR_DISK_ERR;
    snprintf(file->path, sizeof(file->path), "%s", to);
    return FR_OK;
}
void config_menu_set_status(config_menu_t *menu, uint8_t error, const char *message)
{
    menu->status_warning = error;
    snprintf(menu->status, sizeof(menu->status), "%s", message ? message : "");
}
static void config_menu_set_sd_error(config_menu_t *menu, const char *message, FRESULT error)
{
    (void)error; config_menu_set_status(menu, 1, message);
}
void uthernet2_default_config(uthernet2_network_config_t *config)
{
    memset(config, 0, sizeof(*config));
    config->mac[0] = 2;
}
void onee_input_service_default_joystick_config(onee_input_joystick_config_t *config)
{
    memset(config, 0, sizeof(*config));
}
void onee_input_service_set_joystick_config(const onee_input_joystick_config_t *config)
{
    (void)config;
}

/* DECLARATIONS */
/* UNRELATED_HELPER_STUBS */
/* PRODUCTION_FUNCTIONS */

static void set_desired(void *context, uint8_t standard)
{
    (void)context;
    desired = standard;
    ++desired_calls;
}
static uint8_t get_active(void *context) { (void)context; return active; }
static uint8_t set_mode(void *context, uint8_t enabled)
{
    (void)context; (void)enabled;
    ++mode_calls;
    return 1;
}
static void restore_mode(void *context, uint8_t enabled)
{
    (void)context; (void)enabled;
    ++restore_calls;
}
static void raw_profile(const char *dir, const char *text)
{
    char path[CONFIG_MENU_PATH_LEN];
    memory_file_t *file;
    CHECK(profile_manager_cfg_path(dir, path, sizeof(path)), "raw fixture path");
    file = file_for(path, 1);
    snprintf(file->bytes, sizeof(file->bytes), "%s", text);
    file->length = (unsigned)strlen(file->bytes);
}
static void verify_load(config_menu_t *menu, const char *dir, uint8_t expected)
{
    unsigned before = desired_calls;
    uint8_t enabled = menu->onee_persisted_enabled;
    CHECK(config_menu_load_profile_settings(menu, dir), "profile load succeeds");
    CHECK(menu->onee_video_50hz == expected && desired == expected,
          "saved profile standard reaches desired callback");
    CHECK(desired_calls == before + 1, "desired standard applied once");
    CHECK(menu->onee_persisted_enabled == enabled, "profile leaves global ONEe enable unchanged");
    CHECK(mode_calls == 0 && restore_calls == 0, "profile never starts or restores ONEe");
    CHECK(strcmp(menu->profile_source_dir, dir) == 0, "loaded profile source selected");
    CHECK(strstr(file_for(APPLETINI_CFG_PATH, 0)->bytes,
                 expected ? "onee.video.standard=PAL\n" : "onee.video.standard=NTSC\n"),
          "working autosave records loaded standard");
}

static void count_apply(void *ctx, uint8_t value)
{
    (void)ctx;
    (void)value;
    ++desired_calls;
}

int main(void)
{
    config_menu_t menu;
    memory_file_t *pal, *ntsc;
    unsigned saved_pal_writes, saved_ntsc_writes, before;
    char saved_pal[APPLETINI_CFG_MAX];
    memset(&menu, 0, sizeof(menu));
    uthernet2_default_config(&menu.ethernet_config);
    menu.vtw_65c02_speed.divider = menu.vtw_65816_speed.divider = 2;
    char dir[111];
    memset(dir, 'A', sizeof(dir));
    dir[109] = 0;
    CHECK(profile_paths_fit(dir, 128), "109 byte directory fits");
    dir[109] = 'A'; dir[110] = 0;
    CHECK(!profile_paths_fit(dir, 128), "110 byte directory cannot hold config");
    menu.platform.set_scanlines = count_apply;
    menu.platform.set_slot5_processor = count_apply;
    menu.item_focus = CONFIG_VIDEO_ITEM_SCANLINES;
    config_menu_apply_video_item(&menu);
    CHECK(desired_calls == 1, "scanlines must not reapply slot 5");
    desired_calls = 0;
    menu.platform.set_scanlines = NULL;
    menu.platform.set_slot5_processor = NULL;
    menu.platform.set_onee_video_50hz = set_desired;
    menu.platform.get_onee_video_active_50hz = get_active;
    menu.platform.set_onee_mode = set_mode;
    menu.platform.restore_onee_mode_intent = restore_mode;
    menu.onee_persisted_enabled = 1;
    menu.onee_video_50hz = 1;
    menu.vtw_cpu = VTW_CPU_65C02;
    CHECK(config_menu_save_profile_settings(&menu, "0:/profiles/PAL"), "save PAL profile");
    pal = file_for("0:/profiles/PAL/appletini_cfg.txt", 0);
    CHECK(strstr(pal->bytes, "onee.video.standard=PAL\n"), "PAL serialized into profile");
    CHECK(strstr(pal->bytes, "onee.standalone.persisted") == NULL,
          "profile omits global enable latch");
    memcpy(saved_pal, pal->bytes, pal->length + 1);
    menu.onee_video_50hz = 0;
    menu.vtw_cpu = VTW_CPU_65816;
    CHECK(config_menu_save_profile_settings(&menu, "0:/profiles/NTSC"), "save NTSC profile");
    ntsc = file_for("0:/profiles/NTSC/appletini_cfg.txt", 0);
    CHECK(strstr(ntsc->bytes, "onee.video.standard=NTSC\n"), "NTSC serialized into profile");
    CHECK(strstr(pal->bytes, "vtw.cpu=65C02\n") &&
          strstr(ntsc->bytes, "vtw.cpu=65816\n"), "save both CPU selections");
    saved_pal_writes = pal->writes;
    saved_ntsc_writes = ntsc->writes;
    fail_publish = 1;
    menu.session_only = 1;
    CHECK(!config_menu_save_profile_settings(&menu, "0:/profiles/PAL"), "fail final rename");
    CHECK(menu.session_only && file_for("0:/profiles/PAL/appletini_cfg.txt", 0) == pal &&
          !strcmp(pal->bytes, saved_pal), "restore old profile and retain pending global save");
    fail_publish = 0;
    CHECK(!f_rename(pal->path,"0:/profiles/PAL/appletini_cfg.bak"), "cut before publish");
    puts("PASS PAL/NTSC profile serialization excludes global enable");

    menu.onee_persisted_enabled = 0;
    active = 0;
    conflict = 1;
    CHECK(!config_menu_load_profile_settings(&menu, "0:/profiles/PAL") &&
          !menu.onee_video_50hz && !desired_calls, "image conflict preserves the current profile");
    conflict = 0;
    verify_load(&menu, "0:/profiles/PAL", 1);
    CHECK(menu.vtw_cpu == VTW_CPU_65C02, "load 65C02 profile");
    CHECK(active == 0 && strcmp(config_menu_onee_video_standard_text(&menu), "PAL (pending reset)") == 0,
          "PAL desired does not immediately switch active NTSC");
    menu.onee_persisted_enabled = 1;
    active = 1;
    verify_load(&menu, "0:/profiles/NTSC", 0);
    CHECK(menu.vtw_cpu == VTW_CPU_65816, "load 65816 profile");
    CHECK(active == 1 && strcmp(config_menu_onee_video_standard_text(&menu), "NTSC (pending reset)") == 0,
          "NTSC desired does not immediately switch active PAL");
    verify_load(&menu, "0:/profiles/PAL", 1);
    CHECK(pal->writes == saved_pal_writes && ntsc->writes == saved_ntsc_writes &&
          strcmp(pal->bytes, saved_pal) == 0, "loading never overwrites source profiles");
    puts("PASS alternating profile restore, desired callback, pending reset and working autosave");

    raw_profile("0:/profiles/legacy", "appletini.config.version=117\nram.enabled=ON\n");
    menu.onee_video_50hz = 1;
    verify_load(&menu, "0:/profiles/legacy", 0);
    CHECK(menu.vtw_cpu == VTW_CPU_DEFAULT, "missing CPU key uses the host default");
    CHECK(config_menu_save_profile_settings(&menu, "0:/profiles/legacy"), "legacy profile can be resaved");
    CHECK(strstr(file_for("0:/profiles/legacy/appletini_cfg.txt", 0)->bytes,
                 "onee.video.standard=NTSC\n"), "legacy resave records explicit default");
    puts("PASS legacy profile defaults NTSC instead of inheriting PAL");

    raw_profile("0:/profiles/forged", "onee.standalone.persisted=ON\nONEE.VIDEO.STANDARD=pal # comment\n");
    menu.onee_persisted_enabled = 0;
    verify_load(&menu, "0:/profiles/forged", 1);
    raw_profile("0:/profiles/forged", "onee.standalone.persisted=OFF\nonee.video.standard=not-a-standard\n");
    menu.onee_persisted_enabled = 1;
    CHECK(!config_menu_load_profile_settings(&menu, "0:/profiles/forged"), "invalid legacy standard");
    menu.ethernet_dhcp_pending = 1;
    before = desired_calls;
    char *standard = strstr(pal->bytes, "standard=PAL") + 9;
    memcpy(standard, "BAD", 3);
    CHECK(!config_menu_load_profile_settings(&menu, "0:/profiles/PAL") &&
          menu.ethernet_dhcp_pending && desired_calls == before && menu.onee_video_50hz,
          "reject invalid marked profile before cancelling DHCP");
    memcpy(standard, "PAL", 3);
    puts("PASS case-insensitive PAL, invalid settings rejected, forged enable ignored");

    menu.onee_video_50hz = 1;
    before = desired_calls;
    CHECK(!config_menu_load_profile_settings(&menu, "0:/profiles/missing"), "missing profile reports failure");
    CHECK(menu.onee_video_50hz == 1 && desired_calls == before, "failed open preserves selected standard");
    fail_read = 1;
    CHECK(!config_menu_load_profile_settings(&menu, "0:/profiles/NTSC"), "failed read reports failure");
    CHECK(menu.onee_video_50hz == 1 && desired_calls == before && mode_calls == 0 && restore_calls == 0,
          "failed read preserves standard without platform side effects");
    fail_read = 2;
    CHECK(!config_menu_load_profile_settings(&menu, "0:/profiles/NTSC"), "reject short read");
    fail_read = 0;
    ntsc->length = APPLETINI_CFG_MAX;
    CHECK(!config_menu_load_profile_settings(&menu, "0:/profiles/NTSC"), "reject full buffer");
    CHECK(menu.onee_video_50hz == 1 && desired_calls == before, "no partial apply");
    puts("PASS failed profile open/read preserve standard and avoid platform writes");

    CHECK(config_menu_save_settings_to_path(&menu, APPLETINI_CFG_PATH, NULL), "global config save succeeds");
    CHECK(strstr(file_for(APPLETINI_CFG_PATH, 0)->bytes, "onee.standalone.persisted=ON\n") &&
          strstr(file_for(APPLETINI_CFG_PATH, 0)->bytes, "onee.video.standard=PAL\n"),
          "global config keeps enable and desired standard");
    puts("PASS global configuration retains enable plus video standard");
    pal = file_for("0:/profiles/PAL/appletini_cfg.txt", 0);
    const char *unknown = "future.key=\"keep #this\"\r\n";
    size_t added = strlen(unknown);
    memmove(pal->bytes + added, pal->bytes, pal->length + 1);
    memcpy(pal->bytes, unknown, added);
    pal->length += added;
    strcpy(menu.profile_source_dir, "0:/profiles/PAL");
    menu.vtw_cpu = VTW_CPU_65816;
    menu.show_bezel = 1;
    config_menu_save_active_profile_if_selected(&menu, 0);
    pal = file_for("0:/profiles/PAL/appletini_cfg.txt", 0);
    CHECK(strstr(pal->bytes, unknown) && strstr(pal->bytes, "vtw.cpu=65C02\n") &&
          strstr(pal->bytes, "video.bezel.visible=ON\n"), "only bezel key changed");
    CHECK(config_menu_load_profile_settings(&menu, menu.profile_source_dir) &&
          menu.vtw_cpu == VTW_CPU_65C02 && menu.show_bezel, "reload edited profile");
    menu.border_flood = menu.show_bezel = menu.show_debugging = 1;
    CHECK(config_menu_save_profile_settings(&menu, "0:/profiles/PAL"), "save flood");
    menu.show_bezel = menu.show_debugging = 0;
    CHECK(config_menu_load_profile_settings(&menu, "0:/profiles/PAL") &&
          menu.border_flood && menu.show_bezel && menu.show_debugging, "preserve hidden choices");
    menu.vtw_enabled = menu.applicard_slot5_enabled = 1;
    menu.slot5_processor = CONFIG_SLOT5_PROCESSOR_Z80;
    before = attempts;
    fail_publish = 1;
    config_menu_cycle_slot5_processor(&menu, 1);
    CHECK(menu.session_only && menu.status_warning && strstr(menu.status, "WRITE FAILED") &&
          attempts == before + 1, "one failed save keeps live edit and write warning");
    fail_publish = 0;
    CHECK(config_menu_save_settings(&menu) == CONFIG_SAVED && !menu.session_only &&
          !menu.status_warning, "successful retry clears warning");
    menu.usb0_sd_remote_active = 1;
    CHECK(config_menu_save_settings(&menu) == CONFIG_SAVE_DEFERRED && menu.session_only &&
          attempts == before + 2, "share defers save without a write");
    menu.usb0_sd_remote_active = 0;
    CHECK(menu.slot5_processor == CONFIG_SLOT5_PROCESSOR_TRANSPORTER, "skip AD8088 forward");
    config_menu_cycle_slot5_processor(&menu, -1);
    CHECK(menu.slot5_processor == CONFIG_SLOT5_PROCESSOR_Z80, "skip AD8088 backward");
    menu.item_focus = CONFIG_ETHERNET_ITEM_MAC;
    menu.ethernet_edit_index = 0;
    uint8_t *mac = menu.ethernet_config.mac;
    memset(mac, 0, 6);
    mac[0] = 254;
    mac[5] = 1;
    config_menu_ethernet_adjust_value(&menu, 1);
    CHECK(!mac[0], "even MAC wraps");
    menu.ethernet_edit_index = 5;
    config_menu_ethernet_adjust_value(&menu, -1);
    CHECK(mac[5] == 1, "reject zero MAC");
    puts("6 ONEe profile video groups passed (native; no hardware)");
    return 0;
}
