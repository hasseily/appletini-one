#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define UART0_BASE 0U
#define CARD_CTRL_SLOT_BIT(n) (1U << (n))
#define CARD_CTRL_SLOT_ETHERNET 3U
#define CARD_CTRL_SLOT_DISK2 6U
#define SMARTPORT_SERVICE_ALL_DEVICES 255U
typedef struct { uint8_t sd_share_verified, usb_handover_waiting; } config_menu_t;
static config_menu_t menu, *g_config_menu_state = &menu;
static void control_restore_shared_sd(void);
static int same_card = 1;
static int usb_storage_begin_share(void) { return 0; }
static int usb_storage_end_share(void) { return same_card; }
static uint8_t g_usb0_sd_handover_pending;
static uint8_t g_shared_sd_active;
static uint32_t g_card_slot_enable_mask, g_shared_sd_saved_slot_mask;
static int active, cleanup_failure, connects, disconnects, busy;
static int screenshot_busy, screenshot_cancels, flushes;
static int ftp_starts, ftp_running, sdd_running, sdd_stops;
static int http_running, probe_running, bench_running;
static int http_download_active(void) { return active; }
static int http_download_quiesce(void)
{ if (!cleanup_failure) active=0; return cleanup_failure; }
static void http_service_storage_busy(int value) { busy=value; }
static int http_service_active(void) { return http_running; }
static int https_probe_active(void) { return probe_running; }
static int http_bench_active(void) { return bench_running; }
static int screenshot_service_busy(void) { return screenshot_busy; }
static int screenshot_service_cancel(void)
{ screenshot_busy=0; screenshot_cancels++; return 0; }
static int usb_sdd_service_active(void) { return sdd_running; }
static void usb_sdd_service_stop(void) { sdd_running=0; sdd_stops++; }
#define DISK2_DRIVE_COUNT 2U
#define SP_MAX_DEVICES 2U
typedef struct { int is_ram, image_open, cached; } sp_device_t;
typedef int FATFS;
static sp_device_t g_devices[SP_MAX_DEVICES] = {{0, 1, 1}, {1, 1, 55}};
static int g_fs_mounted = 1, fs_mounted = 1, flush_failure;
static int sd_bytes[] = {1, 2}, cached_bytes[] = {1, 2};
static int probes[DISK2_DRIVE_COUNT];

static int flush_drive_before_media_change(uint8_t drive)
{
    assert(drive < DISK2_DRIVE_COUNT && fs_mounted);
    assert(!(g_card_slot_enable_mask & CARD_CTRL_SLOT_BIT(CARD_CTRL_SLOT_DISK2)));
    flushes++;
    return flush_failure;
}
static void clear_drive_state(uint8_t drive) { cached_bytes[drive] = -1; }
static int probe_file(uint8_t drive)
{
    assert(fs_mounted && !(g_card_slot_enable_mask & CARD_CTRL_SLOT_BIT(CARD_CTRL_SLOT_DISK2)));
    probes[drive]++;
    cached_bytes[drive] = sd_bytes[drive];
    return cached_bytes[drive] < 0 ? -1 : 0;
}
static void smartport_devices_ensure_defaults(void) {}
#define SP_FAMILY_PRODOS 1
static struct { uint8_t active, family, interrupted, prefix[10]; } g_vtw_write_preflight;
static sp_device_t *device_for_blk_unit(uint8_t unit) { return &g_devices[unit >> 7]; }
static sp_device_t *device_for_sp_unit(uint8_t unit) { return &g_devices[unit - 1]; }
static int mailbox;
static int smartport_service_has_pending(void) { return mailbox; }
static void smartport_service_poll(void) { assert(mailbox); mailbox = 0; }
static int smartport_service_sync_sd(void) { return 0; }
static void close_device(sp_device_t *dev) { assert(!dev->is_ram); dev->image_open = 0; }
static void sp_cache_invalidate_device(uint8_t i) { g_devices[i].cached = -1; }
static void sd_volume_suspend(void) { fs_mounted = g_fs_mounted = 0; }
static void sd_volume_resume(void) { assert(!ftp_running); }
static int ensure_sd_mounted(void)
{
    assert(!ftp_running && !g_fs_mounted);
    fs_mounted = g_fs_mounted = 1;
    return 0;
}
static int load_device(sp_device_t *dev)
{
    assert(fs_mounted && !dev->is_ram && !dev->image_open && dev->cached == -1);
    dev->image_open = 1;
    dev->cached = sd_bytes[1];
    return 0;
}
static void usb_storage_service_connect(void) { assert(!fs_mounted); connects++; }
#define CONFIG_USB_SD_DISCARD 2
static int drain_failure;
static int usb_storage_service_discard(void) { return -1; }
static int usb_storage_service_disconnect(void) { disconnects++; return drain_failure; }
static void uart_puts(uint32_t uart, const char *message) { (void)uart; (void)message; }
static int ftp_sd_service_active(void) { return ftp_running; }
static int ftp_sd_service_start(char *detail, size_t size)
{ (void)detail; (void)size; ftp_starts++; ftp_running=1; return 0; }
static void ftp_sd_service_stop(void) { ftp_running=0; }
#define xil_printf printf
static void card_control_write_slot_mask(uint32_t mask) { g_card_slot_enable_mask=mask; }
#include "main_download_media.inc"

int main(void)
{
    char detail[96];
    g_card_slot_enable_mask=0xff;
    active=1; cleanup_failure=1; screenshot_busy=1;
    control_set_usb0_sd_remote_mount(NULL,1);
    assert(busy && g_usb0_sd_handover_pending && !connects && !flushes);
    assert(screenshot_cancels==1);
    control_poll_usb0_sd_handover();
    assert(!connects && g_usb0_sd_handover_pending);
    cleanup_failure=0;
    mailbox = g_vtw_write_preflight.active = 1;
    g_vtw_write_preflight.family = SP_FAMILY_PRODOS;
    g_vtw_write_preflight.prefix[1] = 0x70;
    control_poll_usb0_sd_handover();
    assert(!mailbox && g_vtw_write_preflight.active && g_vtw_write_preflight.interrupted);
    g_vtw_write_preflight.active = 0;
    assert(connects==1 && flushes==2 && !g_usb0_sd_handover_pending && !active);
    control_poll_usb0_sd_handover();
    assert(connects==1);
    assert(cached_bytes[0] == -1 && cached_bytes[1] == -1 && !g_devices[0].image_open);
    sd_bytes[0] = 2;
    sd_bytes[1] = 7;
    drain_failure = -1;
    assert(control_set_usb0_sd_remote_mount(NULL,0) < 0);
    assert(busy && !fs_mounted && !probes[0] && g_shared_sd_active);
    drain_failure = 0;
    control_set_usb0_sd_remote_mount(NULL,0);
    assert(menu.sd_share_verified);
    assert(!busy && disconnects==2 && cached_bytes[0]==2 && probes[0]==1 && probes[1]==1 && g_card_slot_enable_mask==0xff);

    assert(g_devices[0].cached == 7 && g_devices[1].cached == 55);
    active=1; cleanup_failure=1;
    control_set_usb0_sd_remote_mount(NULL,1);
    control_set_usb0_sd_remote_mount(NULL,0);
    cleanup_failure=0;
    control_poll_usb0_sd_handover();
    assert(connects==1 && !g_usb0_sd_handover_pending && probes[0]==1 && probes[1]==1);

    active=1;
    assert(control_set_ethernet_ftp_sd_remote(NULL,1,detail,sizeof detail)==-1);
    assert(!ftp_starts && strstr(detail,"HTTP/S"));
    active=0;
    assert(control_set_ethernet_ftp_sd_remote(NULL,1,detail,sizeof detail)==0);
    assert(ftp_starts==1 && g_shared_sd_active);
    sd_bytes[0] = -1;
    sd_bytes[1] = 8;
    g_vtw_write_preflight.active = 1;
    g_vtw_write_preflight.interrupted = 0;
    g_vtw_write_preflight.prefix[1] = 0xf0;
    same_card = 0;
    control_set_ethernet_ftp_sd_remote(NULL,0,detail,sizeof detail);
    assert(!menu.sd_share_verified);
    assert(g_vtw_write_preflight.active && !g_vtw_write_preflight.interrupted);
    assert(probes[0]==2 && probes[1]==2 && cached_bytes[0]==-1 && !g_shared_sd_active && g_card_slot_enable_mask==0xff);
    assert(cached_bytes[1] == 8 && g_devices[0].cached == 8 && g_devices[1].cached == 55);
    flush_failure=-1;
    control_set_usb0_sd_remote_mount(NULL,1);
    assert(connects==1 && g_usb0_sd_handover_pending && g_card_slot_enable_mask==0xff);
    flush_failure=0;
    control_poll_usb0_sd_handover();
    assert(connects==2 && g_shared_sd_active);
    control_set_usb0_sd_remote_mount(NULL,0);
    puts("PASS: USB and FTP reload replaced or missing media and preserve pending handovers");
    puts("PASS: actual main callbacks defer SD handover, retry cleanup, cancel pending USB, and block FTP during downloads");
    return 0;
}
