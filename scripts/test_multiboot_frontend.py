#!/usr/bin/env python3
"""Run real menu/switch/sync/CPU1 helpers with simulated flash and bus failures."""

import os
import re
import shutil
import subprocess
from pathlib import Path

from test_joystick_config_menu import function
from test_amp_startup import main as test_amp_startup

ROOT = Path(__file__).resolve().parents[1]
FRONT = ROOT / "ps_sources/frontend"
OUT = ROOT / "build/multiboot_frontend_test"


def main():
    menu = (FRONT / "config_menu.c").read_text()
    header = (FRONT / "config_menu.h").read_text()
    runtime = (FRONT / "main.c").read_text()
    boot = (FRONT / "boot_menu_service.c").read_text()
    vtw = (FRONT / "vtw_service.c").read_text()
    tabs = (FRONT / "config_menu_main_tabs.c").read_text()
    amp = (ROOT / "ps_sources/lib/amp.c").read_text()
    smartport = (FRONT / "smartport_service.c").read_text()
    assert "CONFIG_MENU_BOOT_GOLDEN_UPDATER_ITEM 5U" in header
    assert "CONFIG_MENU_BOOT_STARTUP_FIRMWARE_ITEM 6U" in header
    assert "CONFIG_MENU_BOOT_SWITCH_FIRMWARE_ITEM 7U" in header
    assert "CONFIG_MENU_BOOT_USB_BIND_RESET_ITEM 8U" in header
    activate = function(menu, "config_menu_activate_item")
    assert "CONFIG_MENU_BOOT_STARTUP_FIRMWARE_ITEM" in activate
    assert "CONFIG_MENU_BOOT_SWITCH_FIRMWARE_ITEM" in activate
    assert "config_menu_cycle_startup_firmware(menu);" in activate
    assert "config_menu_switch_firmware(menu);" in activate
    assert "config_menu_reboot_golden_updater(menu);" in activate
    assert "config_menu_cycle_startup_firmware(menu);" in function(menu, "config_menu_adjust_focused_value")
    assert "startup_firmware" not in function(menu, "config_menu_build_settings")
    boot_draw = function(tabs, "config_menu_draw_boot_settings")
    assert '"Startup firmware"' in boot_draw and '"Switch to Multitini"' in boot_draw
    assert "hgr_draw_value_item_dimmed" in boot_draw and '"Not installed"' in boot_draw
    assert "y + (row_h * 5)" in boot_draw
    assert "control_service_firmware_switch(&config_menu);" in runtime
    assert "g_firmware_switch_active != 0U" in function(runtime, "cherryusb_background_poll")
    assert "g_firmware_switch_active != 0U" in function(runtime, "usb0_priority_checkpoint")
    release = function(amp, "amp_release_core1")
    assert "amp_hold_core1()" not in release and "amp_resume_held_core1" not in amp
    assert release.index("core1_launch_attempted = 1U") < release.index("memcpy(dst")
    assert release.index("Xil_Out32(AMP_CPU1_START_ADDR") < release.index("amp_wake_core1();")

    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "card_control_regs.h"
#include "online_update_core.h"
#include "../lib/framebuffer.h"
#include "../lib/psdma.h"
#define APPLETINI_HTTP_SERVICE 1
#define COUNTS_PER_SECOND 100000000U / 2U
enum { MB_OK=0, MB_PRODUCT_NONE=0, MB_PRODUCT_APPLETINI=0x100,
       MB_PRODUCT_MULTITINI=0x200, MB_GOLDEN_OFFSET=0 };
#define CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER UINT32_MAX
typedef uint64_t XTime;
typedef struct { uint8_t golden_available, appletini_present, multitini_present;
                 uint32_t default_product, request_product; uint8_t legacy_present; } mb_platform_status_t;
typedef struct {
    void *ctx;
    uint8_t (*get_multiboot_status)(void *, uint8_t *, uint32_t *);
    int (*set_startup_firmware)(void *, uint32_t);
    int (*request_firmware_switch)(void *, uint32_t);
} config_menu_platform_t;
typedef struct {
    config_menu_platform_t platform;
    uint8_t usb_save_failed, multiboot_ready, multiboot_present_mask, session_only;
    uint8_t onee_persist_write_failed, status_warning, applicard_slot5_enabled;
    uint8_t online_update_install_pending, active;
    uint32_t startup_firmware;
    char status[96];
} config_menu_t;
#define APPLETINI_CFG_PATH "0:/appletini_cfg.txt"
#define UART0_BASE 0U
static mb_platform_status_t live_status, g_multiboot_status;
static uint8_t g_multiboot_status_valid, g_firmware_switch_active, g_firmware_switch_fault;
static uint8_t g_golden_boot_update_request;
static uint8_t g_golden_boot_update_gs;
static uint32_t g_firmware_switch_request, g_card_slot_enable_mask;
static unsigned status_rc, golden_rc, request_rc, default_rc, menu_request_rc;
static unsigned clear_rc, multiboot_fail, multiboot_restore_fail, multiboot_writes, hw_multiboot;
static unsigned screenshot_busy, printer_busy, printer_queued, usb_remote, ftp_remote, download_busy;
static unsigned isolated, host_allowed, hold_timeout, pause_ok;
static unsigned disk_rc, settings_ok, sync_error, pending_count;
static unsigned default_calls, menu_request_calls, requests, clears, resets, holds;
static unsigned disk_calls, sync_calls, settings_calls, golden_checks;
static unsigned stop_calls, worker_calls, hw_dma, hw_features, hw_onee, hw_vtw;
static unsigned isolation_fail, isolation_hazard;
static unsigned reset_ctrl_fail, reset_ack_delay, reset_reads, reset_syncs, legacy_reads, legacy_writes;
static uint32_t reset_status;
static psdma_owner_t dma_owner;
static unsigned dma_busy,dma_claims,dma_releases,dma_granted;
static unsigned reset_cleanups,late_pending;
static unsigned cpu1_hold_error;
static unsigned park_error;
enum { VTW_ST_IDLE=0 };
static unsigned g_state, gs_mode, gs_id, gs_probe, gs_boot, gs_b1, gs_no_golden;
static unsigned gs_stop_stuck, gs_arm_stuck, gs_holds, gs_stops, gs_parks, gs_reset_lost;
static unsigned gs_drop_hold, gs_hold_attempts;
static unsigned gs_late_fault, gs_late_pending, gs_busy, gs_dirty, gs_late_dirty;
static unsigned gs_golden_checks, gs_initial, gs_slots, gs_start, gs_handoff;
static unsigned gs_close_at_drain, gs_close_at_sync, gs_share_at_sync;
static uint8_t g_machine_identity_fault;
static uint8_t boot_menu_service_machine_mode(void) { return (uint8_t)gs_mode; }
static uint8_t boot_menu_service_machine_id(void) { return (uint8_t)gs_id; }
static uint8_t boot_menu_service_initial_menu_active(void) { return (uint8_t)gs_initial; }
static uint8_t control_iigs_virtual_slots_active(void) { return (uint8_t)gs_slots; }
static uint8_t config_menu_is_active(const config_menu_t *menu) { return menu && menu->active; }
static uint8_t vtw_service_boot_start_pending(void) { return (uint8_t)gs_start; }
static uint8_t vtw_service_boot_handoff_pending(void) { return (uint8_t)gs_handoff; }
typedef struct { uint8_t write_busy, write_dirty; } disk2_activity_t;
static int disk2_service_get_activity(disk2_activity_t *disk) {
    disk->write_busy=gs_busy; disk->write_dirty=gs_dirty;
    return 0;
}
static unsigned online_busy, update_allowed, online_failures, last_request_product;
static unsigned online_prepare_calls;
static int online_prepare_result;
static XTime time_now;
static char events[256]; static unsigned event_count;
static void event(char value) { assert(event_count < sizeof(events)-1); events[event_count++]=value; events[event_count]=0; }
static int mb_platform_status_ui(uint32_t product, mb_platform_status_t *out) {
    assert(product==MB_PRODUCT_APPLETINI); event('V'); *out=live_status; return (int)status_rc;
}
static int mb_platform_set_default(uint32_t product) {
    ++default_calls; if (!default_rc) live_status.default_product=product; return (int)default_rc;
}
static int mb_platform_prepare_request(uint32_t product,uint32_t *offset) { assert(product==MB_PRODUCT_MULTITINI || product==MB_PRODUCT_APPLETINI); last_request_product=product; ++golden_checks; event('G'); *offset=0x100000; ++requests; event('R'); return golden_rc ? (int)golden_rc:(int)request_rc; }
static int mb_platform_read_report(char *text,uint32_t size) { assert(size);text[0]=0;return MB_OK; }
static int mb_platform_clear_request(void) { ++clears; return (int)clear_rc; }
static void config_menu_set_status(config_menu_t *menu, uint8_t warning, const char *text) {
    menu->status_warning=warning; snprintf(menu->status,sizeof(menu->status),"%s",text);
}
static uint8_t config_menu_save_settings_to_path(config_menu_t *menu, const char *path, const char *message) {
    (void)menu; (void)message; assert(strcmp(path,APPLETINI_CFG_PATH)==0); ++settings_calls; event('C'); return (uint8_t)settings_ok;
}
static uint8_t screenshot_service_busy(void) { return (uint8_t)screenshot_busy; }
static uint8_t http_download_active(void) { return (uint8_t)download_busy; }
static int cogs_service_active(void) { return 0; }
static uint8_t online_update_active(void) { return (uint8_t)online_busy; }
static online_update_snapshot_t staged;
static const char *staged_path;
static void online_update_status(online_update_snapshot_t *status) { *status=staged; }
static const char *online_update_ready_path(void) { return staged_path; }
static int online_update_prepare_restart(void) {
    ++online_prepare_calls;
    return online_prepare_result;
}
static uint8_t control_legacy_update_allowed(void) { return (uint8_t)update_allowed; }
static void config_menu_online_update_finished(config_menu_t *menu,const char *error) {
    assert(error && error[0]); ++online_failures; menu->online_update_install_pending=0;
}
static uint8_t printer_service_job_active(void) { return (uint8_t)printer_busy; }
static uint8_t config_menu_usb0_sd_remote_active(const config_menu_t *menu) { (void)menu; return (uint8_t)usb_remote; }
static uint8_t config_menu_ethernet_ftp_sd_remote_active(const config_menu_t *menu) { (void)menu; return (uint8_t)ftp_remote; }
static uint8_t control_onee_isolated(void) { return (uint8_t)isolated; }
static uint8_t boot_menu_service_host_bus_master_allowed(void) { return (uint8_t)host_allowed; }
static uint8_t g_shared_sd_active, g_usb0_sd_handover_pending;
static config_menu_t *g_config_menu_state;
enum { BOARD_REV_B1 = 1 };
static int board_revision_current(void) { return gs_b1 ? BOARD_REV_B1 : 0; }
static int mb_platform_golden_offset(uint32_t *offset) {
    ++gs_golden_checks; *offset = MB_GOLDEN_OFFSET; return gs_no_golden ? -1 : MB_OK;
}
static int disk2_service_fault(unsigned drive) { (void)drive; return disk_rc != 0; }
static uint8_t vtw_service_onee_running(void) { return 1; }
static uint8_t vtw_service_onee_paused(void) { return 0; }
static uint8_t vtw_service_onee_set_paused(uint8_t paused) { if (!paused) { event('j'); return 1; } event('J'); return (uint8_t)pause_ok; }
static unsigned reg_read(unsigned address) {
    if (address==CARD_CTRL_GS_PROBE_CTRL_REG)
        return gs_probe | (gs_late_fault && multiboot_writes ? CARD_CTRL_GS_PROBE_FAULT_BIT : 0);
    if (address==CARD_CTRL_GS_BOOT_REG) return gs_boot;
    if(address==0xF800702CU) return hw_multiboot;
    if (address==CARD_CTRL_SSC_STATUS_REG) return printer_queued;
    if (address==CARD_CTRL_VTW_CTRL_REG) return hw_vtw;
    if (address==CARD_CTRL_APPLE_RESET_STATUS_REG) {
        ++reset_reads;
        if(((hw_vtw&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT)||gs_holds)&&!hold_timeout&&
            reset_reads>=reset_ack_delay) reset_status &= ~CARD_CTRL_APPLE_RESET_RES_BIT;
        if(gs_parks && (gs_reset_lost==1 || (gs_reset_lost==2 && worker_calls)))
            return reset_status | CARD_CTRL_APPLE_RESET_RES_BIT;
        return reset_status;
    }
    if (address==CARD_CTRL_ONEE_MODE_REG) {
        if(hw_onee & CARD_CTRL_ONEE_CTRL_REQUEST_BIT) {
            if(isolation_hazard) return hw_onee|CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT;
            if(!isolation_fail) return hw_onee|CARD_CTRL_ONEE_STATUS_ISOLATED_BIT;
        }
        return hw_onee;
    }
    if (address==CARD_CTRL_FEATURE_ENABLE_REG) return hw_features;
    assert(address==AT_DMA_CTRL_REG);
    /* The retained FPGA ignores this retired debug hold window. */
    ++legacy_reads; return 0;
}
static void reg_write(unsigned address, unsigned value) {
    if(address==0xF8000008U || address==0xF8000004U) return;
    if(address==0xF800702CU) {
        ++multiboot_writes; event('P');
        if(gs_late_pending) pending_count=1;
        if((multiboot_writes==1 && multiboot_fail) || (multiboot_writes==2 && multiboot_restore_fail)) return;
        hw_multiboot=value & 0x1fffU; return;
    }
    if(address==CARD_CTRL_GS_BOOT_REG) {
        assert(!requests && !worker_calls && !gs_parks && !pending_count);
        assert(multiboot_writes==1 && hw_multiboot==MB_GOLDEN_OFFSET && dma_granted);
        if(value==CARD_CTRL_GS_BOOT_STOP) {
            assert(gs_boot & CARD_CTRL_GS_BOOT_ACTIVE_MASK);
            ++gs_stops; event('T');
            if(!gs_stop_stuck) {
                gs_boot &= ~CARD_CTRL_GS_BOOT_ACTIVE_MASK;
                if(!gs_arm_stuck) gs_probe &= ~(CARD_CTRL_GS_PROBE_ARM_BIT|CARD_CTRL_GS_PROBE_ALLOWED_BIT);
            }
        } else if(value==CARD_CTRL_GS_RESET_HOLD) {
            assert(!(gs_boot & CARD_CTRL_GS_BOOT_ACTIVE_MASK) && !(gs_probe & CARD_CTRL_GS_PROBE_ARM_BIT));
            assert(reset_status&CARD_CTRL_APPLE_RESET_RES_BIT);
            ++gs_hold_attempts;
            if(gs_drop_hold && gs_hold_attempts==1) return; /* independent GS SmartPort DMA */
            if(gs_holds) return;
            reset_reads=0; ++gs_holds; event('H');
            if(gs_late_dirty) gs_dirty=1;
        } else {
            assert(value==CARD_CTRL_GS_RESET_RELEASE && hold_timeout);
            event('L');
        }
        return;
    }
    if(address==CARD_CTRL_ONEE_MODE_REG) {
        assert(!gs_mode);
        hw_onee=(hw_onee & ~CARD_CTRL_ONEE_CTRL_REQUEST_BIT) | (value & CARD_CTRL_ONEE_CTRL_REQUEST_BIT);
        event(value?'I':'i'); return;
    }
    if(address==CARD_CTRL_VTW_CTRL_REG) {
        assert(!gs_mode);
        if(!(value&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT) && strchr(events,'H')) {
            assert(reset_cleanups==((reset_status&CARD_CTRL_APPLE_RESET_RES_BIT)==0));
        }
        if(!reset_ctrl_fail) hw_vtw=value;
        if(value&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT) {
            assert(!pending_count); /* Drain live commands before asserting reset. */
            if(!worker_calls) { ++holds; event('H'); }
            if(late_pending) pending_count=1;
        }
        return;
    }
    if (address==CARD_CTRL_FEATURE_ENABLE_REG) { hw_features=value; return; }
    assert(address==AT_DMA_CTRL_REG); ++legacy_writes; (void)value;
}
#define REG_READ(a) reg_read(a)
#define REG_WRITE(a,v) reg_write(a,v)
static void XTime_GetTime(XTime *now) { time_now+=50000; *now=time_now; }
static void card_control_sync_apple_reset_seq(void) {
    assert(!(reg_read(CARD_CTRL_APPLE_RESET_STATUS_REG)&CARD_CTRL_APPLE_RESET_RES_BIT));
    ++reset_syncs; event('A');
}
static void card_control_write_slot_mask(uint32_t value) { g_card_slot_enable_mask=value|0x80; event(value?'s':'S'); }
static void control_apply_slot5_service(uint8_t enabled) { if(!enabled) ++stop_calls; }
static uint8_t smartport_service_has_pending(void) { return pending_count!=0; }
static void smartport_service_poll(void) {
    assert(reset_status&CARD_CTRL_APPLE_RESET_RES_BIT);
    if(pending_count) --pending_count;
    if(gs_close_at_drain) gs_initial=0;
}
static void smartport_service_apple_reset(void) {
    assert(strchr(events,'H') && !worker_calls); ++reset_cleanups; pending_count=0; event('K');
}
static int disk2_service_flush_dirty_now(void) { ++disk_calls; event('D'); return (int)disk_rc; }
typedef int FRESULT;
enum { FR_OK=0, SP_MAX_DEVICES=4 };
typedef struct { uint8_t image_open, is_ram, read_only; unsigned image_file; } sp_device_t;
static sp_device_t g_devices[SP_MAX_DEVICES];
static unsigned g_write_error_count, invalidated;
static void sp_cache_invalidate_device(uint8_t index) { assert(index==0); ++invalidated; }
static void smartport_devices_ensure_defaults(void) {}
static FRESULT f_sync(unsigned *file) {
    assert(*file==7); ++sync_calls; event('F');
    if(gs_close_at_sync) gs_initial=0;
    if(gs_share_at_sync) g_usb0_sd_handover_pending=1;
    return (int)sync_error;
}
static void compositor_set_paused(uint8_t paused) { if (!paused) event('V'); }
static void vtw_service_onee_stop(void) { assert(!gs_mode); ++stop_calls; }
static void vtw_service_set_enabled(uint8_t enabled) { assert(!gs_mode && !enabled); hw_vtw=0; ++stop_calls; }
static void usb_hid_service_stop(void) { ++stop_calls; }
static void usb_sdd_service_stop(void) { ++stop_calls; }
static uint8_t usb_storage_service_disconnect(void) { ++stop_calls; return 0; }
psdma_result_t psdma_acquire(psdma_owner_t owner) {
    assert(owner==PSDMA_OWNER_FIRMWARE_UPDATE && !pending_count && !holds && !strchr(events,'J'));
    ++dma_claims;
    if(dma_owner!=PSDMA_OWNER_NONE) return PSDMA_ERR_OWNED;
    if(dma_busy) return PSDMA_ERR_BUSY;
    dma_owner=owner; dma_granted=1; event('Q'); return PSDMA_OK;
}
void psdma_release(psdma_owner_t owner) {
    assert(owner==PSDMA_OWNER_FIRMWARE_UPDATE && dma_owner==owner);
    dma_owner=PSDMA_OWNER_NONE; ++dma_releases;
}
static int amp_hold_core1(void) { ++worker_calls; event('W'); return (int)cpu1_hold_error; }

static void compositor_request_full_refresh(void) {}
static void Xil_DCacheFlush(void) {}
static void uart_puts(uint32_t uart, const char *text) { (void)uart; (void)text; }
static int board_revision_park_bus(void) {
    if(gs_mode) {
        assert(!worker_calls && gs_holds==1 && !gs_parks && events[event_count-1]=='H');
        assert(!(reset_status&CARD_CTRL_APPLE_RESET_RES_BIT));
        ++gs_parks; event('K');
    } else event('P');
    return (int)park_error;
}
static void control_reboot_preselected_golden(void) {
    if(gs_mode) {
        assert(gs_parks==1 && !park_error && !gs_reset_lost && worker_calls==1);
        assert(!requests && !default_calls && !clears && !holds && !reset_syncs);
    } else assert(event_count && events[event_count-1]=='P');
    assert(hw_multiboot==(requests ? 32U : MB_GOLDEN_OFFSET));
    if(!isolated && host_allowed) {
        assert(hw_vtw&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT);
        assert(!(reg_read(CARD_CTRL_APPLE_RESET_STATUS_REG)&CARD_CTRL_APPLE_RESET_RES_BIT));
    }
    assert(!legacy_reads&&!legacy_writes); ++resets; event('B');
}
'''
    code += re.search(r"^#define CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE .*", header, re.M).group(0) + "\n"
    code += function(runtime, "ticks_to_us") + "\n"
    for name in ("control_write_multiboot_checked", "control_prepare_golden_boot",
                 "control_refresh_multiboot", "menu_platform_get_multiboot_status",
                 "menu_platform_set_startup_firmware", "menu_platform_request_firmware_switch"):
        body = re.sub(r'__asm__ volatile \(.*?\);', '(void)0;', function(runtime, name), flags=re.S)
        code += body + "\n"
    for name in ("config_menu_flush_settings", "config_menu_refresh_multiboot",
                 "config_menu_cycle_startup_firmware", "config_menu_switch_firmware",
                 "config_menu_reboot_golden_updater"):
        code += function(menu, name) + "\n"
    code += function(smartport, "smartport_service_sync_sd") + "\n"
    code += function(boot, "boot_menu_service_gs_probe_allowed") + "\n"
    for name in ("vtw_ms_elapsed", "vtw_wait_status", "vtw_service_hold_iigs_reset"):
        code += function(vtw, name) + "\n"
    for name in ("control_iigs_reboot_ready", "control_iigs_media_idle"):
        code += function(runtime, name) + "\n"
    code += function(runtime, "control_hold_quiet_connector") + "\n"
    code += function(runtime, "control_hold_apple_reset") + "\n"
    for name in ("control_sd_shared", "control_uart_sd_blocked",
                 "control_gs_update_check_allowed", "control_gs_update_allowed",
                 "menu_platform_request_golden_boot_update", "control_online_update_kind_allowed",
                 "menu_platform_request_online_update_install", "control_request_restart"):
        code += function(runtime, name) + "\n"
    code += runtime[runtime.index("typedef struct handoff_state"):runtime.index("static void control_service_firmware_switch(")]
    code += function(runtime, "control_service_firmware_switch") + "\n"
    code += r'''
static int menu_request(void *ctx, uint32_t product) { (void)ctx; assert(product==MB_PRODUCT_MULTITINI); ++menu_request_calls; return (int)menu_request_rc; }
static config_menu_t prepare(void) {
    config_menu_t menu={0};
    memset(&live_status,0,sizeof(live_status));
    live_status.golden_available=live_status.appletini_present=live_status.multitini_present=1;
    live_status.default_product=MB_PRODUCT_APPLETINI;
    status_rc=golden_rc=request_rc=default_rc=menu_request_rc=0;
    clear_rc=multiboot_fail=multiboot_restore_fail=multiboot_writes=0; hw_multiboot=64;
    screenshot_busy=printer_busy=printer_queued=usb_remote=ftp_remote=download_busy=hold_timeout=0;
    isolated=host_allowed=pause_ok=settings_ok=1;
    disk_rc=sync_error=pending_count=0;
    g_write_error_count=invalidated=0;
    default_calls=menu_request_calls=requests=clears=resets=holds=disk_calls=sync_calls=settings_calls=golden_checks=stop_calls=worker_calls=0;
    g_firmware_switch_fault=g_firmware_switch_active=0; g_firmware_switch_request=MB_PRODUCT_MULTITINI;
    g_golden_boot_update_request=0;
    g_card_slot_enable_mask=0xB0; hw_features=7; hw_dma=0; time_now=0;
    hw_onee=hw_vtw=isolation_fail=isolation_hazard=0;
    reset_ctrl_fail=reset_reads=reset_syncs=legacy_reads=legacy_writes=0;
    reset_ack_delay=1; reset_status=CARD_CTRL_APPLE_RESET_RES_BIT|0x55U;
    dma_owner=PSDMA_OWNER_NONE; dma_busy=dma_claims=dma_releases=dma_granted=0;
    reset_cleanups=late_pending=0;
    cpu1_hold_error=0;
    park_error=0;
    g_state=VTW_ST_IDLE; gs_b1=1; gs_drop_hold=gs_hold_attempts=0;
    gs_no_golden=gs_mode=gs_id=gs_probe=gs_boot=g_machine_identity_fault=0;
    gs_stop_stuck=gs_arm_stuck=gs_holds=gs_stops=gs_parks=gs_reset_lost=0;
    gs_late_fault=gs_late_pending=gs_busy=gs_dirty=gs_late_dirty=0;
    gs_golden_checks=gs_initial=gs_start=gs_handoff=0;
    gs_close_at_drain=gs_close_at_sync=gs_share_at_sync=0;
    gs_slots=1; g_shared_sd_active=g_usb0_sd_handover_pending=0;
    g_config_menu_state=NULL;
    online_busy=online_failures=last_request_product=0; update_allowed=1;
    online_prepare_calls=0; online_prepare_result=0;
    event_count=0; events[0]=0;
    memset(g_devices,0,sizeof(g_devices));
    g_devices[0].image_open=1; g_devices[0].image_file=7;
    g_devices[1].image_open=1; g_devices[1].is_ram=1;
    g_devices[2].image_open=1; g_devices[2].read_only=1;
    menu.session_only=1; menu.applicard_slot5_enabled=1;
    menu.platform.get_multiboot_status=menu_platform_get_multiboot_status;
    menu.platform.set_startup_firmware=menu_platform_set_startup_firmware;
    menu.platform.request_firmware_switch=menu_request;
    control_refresh_multiboot(); config_menu_refresh_multiboot(&menu);
    return menu;
}
static void cancelled(const config_menu_t *menu) {
    assert(!resets && !worker_calls && !g_firmware_switch_active);
    assert(stop_calls==0);
    assert(g_card_slot_enable_mask==0xB0 && hw_features==7 && hw_dma==0);
    assert(hw_multiboot==64);
    assert(!legacy_reads&&!legacy_writes);
    assert((hw_onee & CARD_CTRL_ONEE_CTRL_REQUEST_BIT)==0);
    assert(dma_owner==PSDMA_OWNER_NONE || (dma_owner==PSDMA_OWNER_SMARTPORT&&!dma_releases));
    assert(menu->status_warning && g_firmware_switch_request==MB_PRODUCT_NONE);
    assert(dma_releases==dma_granted);
    assert(reset_cleanups==(holds!=0 && (reset_status&CARD_CTRL_APPLE_RESET_RES_BIT)==0));
}
static config_menu_t gs_host(unsigned accelerating) {
    config_menu_t menu=prepare();
    isolated=host_allowed=0;
    update_allowed=0;
    menu.active=1;
    hw_onee=CARD_CTRL_ONEE_STATUS_APPLE_POWER_BIT|CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT;
    gs_mode=CARD_MACHINE_MODE_IIGS; gs_id=4;
    gs_probe=0x106U; /* RESET available, valid B1 and physical IIgs, no fault */
    gs_boot=0x19000000U;
    if(accelerating) {
        gs_probe|=0x11U;
        gs_boot|=0x0fU; /* ACCESS_WRITE, run */
    }
    g_firmware_switch_request=MB_PRODUCT_NONE;
    menu.platform.request_firmware_switch=menu_platform_request_firmware_switch;
    return menu;
}
static config_menu_t gs_prepare(unsigned accelerating) {
    config_menu_t menu=gs_host(accelerating);
    config_menu_reboot_golden_updater(&menu);
    assert(g_firmware_switch_request==CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER);
    return menu;
}
static void check_gs_reboot(void) {
    for(unsigned accelerating=0;accelerating<2;++accelerating) {
        config_menu_t menu=gs_prepare(accelerating);
        /* Reboot card must also work in a menu opened after storage handoff. */
        g_config_menu_state=&menu;
        assert(!gs_initial && !control_gs_update_allowed());
        pending_count=3; reset_ack_delay=4;
        control_service_firmware_switch(&menu);
        assert(resets==1 && gs_stops==accelerating && gs_holds==1 && gs_parks==1 && !pending_count);
        assert(disk_calls==1 && settings_calls==1 && sync_calls==1 && !g_firmware_switch_fault);
        assert(strstr(events,accelerating ? "QDCFPTHKWSB" : "QDCFPHKWSB"));
        assert(live_status.default_product==MB_PRODUCT_APPLETINI && !dma_releases);
    }
    config_menu_t retry=gs_prepare(0);
    gs_drop_hold=1;
    control_service_firmware_switch(&retry);
    assert(resets==1 && gs_hold_attempts==2 && gs_parks==1 && !gs_stops && !g_firmware_switch_fault);
    for(unsigned fault=0;fault<22;++fault) {
        config_menu_t menu=gs_prepare(1);
        switch(fault) {
        case 0: gs_id=3; break;
        case 1: gs_b1=0; break;
        case 2: g_machine_identity_fault=1; break;
        case 3: gs_probe|=8; break;
        case 4: gs_probe&=~2U; break;
        case 5: gs_probe&=~4U; break;
        case 6: gs_probe&=~0x100U; break;
        case 7: gs_boot=0; break;
        case 8: reset_status=0; break;
        case 9: gs_no_golden=1; break;
        case 10: gs_late_fault=1; break;
        case 11: gs_late_pending=1; break;
        case 12: gs_busy=1; break;
        case 13: gs_dirty=1; break;
        case 14: disk_rc=1; break;
        case 15: sync_error=1; break;
        case 16: settings_ok=0; break;
        case 17: multiboot_fail=1; break;
        case 18: dma_busy=1; break;
        case 19: g_firmware_switch_request=MB_PRODUCT_MULTITINI; break;
        case 20: gs_boot=0x19000000U; break; /* idle, but probe still armed */
        case 21: g_state=1; break;
        }
        control_service_firmware_switch(&menu);
        cancelled(&menu);
        assert(!gs_stops && !gs_hold_attempts && !gs_parks && !requests && !g_firmware_switch_fault);
    }
    for(unsigned fault=0;fault<8;++fault) {
        config_menu_t menu=gs_prepare(1);
        switch(fault) {
        case 0: gs_stop_stuck=1; break;
        case 1: gs_arm_stuck=1; break;
        case 2: hold_timeout=1; break;
        case 3: park_error=1; break;
        case 4: gs_reset_lost=1; break;
        case 5: gs_late_dirty=1; break;
        case 6: cpu1_hold_error=1; break;
        case 7: gs_reset_lost=2; break;
        }
        control_service_firmware_switch(&menu);
        assert(!resets && !requests && gs_stops==1 && gs_holds==(fault>=2) && gs_parks==(fault>=3));
        assert(worker_calls==(fault>=6) && (stop_calls!=0)==(fault==7) && hw_multiboot==64);
        assert(g_firmware_switch_active && g_firmware_switch_fault && menu.status_warning);
        assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE && !dma_releases);
        if(fault<3) assert(time_now<2000000 && time_now>=500000);
    }
    puts("PASS IIgs Reboot card: native and accelerated, storage checks, reset interlock and sticky park");
}
static void gs_stage_install(config_menu_t *menu, unsigned accelerating, uint8_t kind, unsigned first_install) {
    *menu=gs_host(accelerating);
    g_config_menu_state=menu;
    gs_initial=1;
    live_status.multitini_present=!first_install;
    live_status.default_product=first_install ? MB_PRODUCT_APPLETINI : MB_PRODUCT_MULTITINI;
    control_refresh_multiboot();
    config_menu_refresh_multiboot(menu);
    assert(control_gs_update_allowed());
    /* Only the verified installer can queue this internal target. */
    assert(menu_platform_request_firmware_switch(NULL,CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE)!=0);
    staged=(online_update_snapshot_t){.state=ONLINE_UPDATE_READY,.kind=ONLINE_UPDATE_BOOT};
    staged_path="0:/BOOT.BIN";
    assert(!menu_platform_request_online_update_install(NULL,ONLINE_UPDATE_BOOT));
    assert(g_golden_boot_update_request && g_golden_boot_update_gs);
    assert(g_firmware_switch_request==MB_PRODUCT_NONE);
    g_golden_boot_update_request=g_golden_boot_update_gs=0;
    staged.kind=kind;
    assert(menu_platform_request_online_update_install(NULL,kind)!=0);
    assert(g_firmware_switch_request==MB_PRODUCT_NONE);
    staged_path=kind==ONLINE_UPDATE_MULTITINI ? "0:/" ONLINE_UPDATE_MULTI_FILE : "0:/FIRMWARE.BIN";
    assert(menu_platform_request_online_update_install(NULL,kind)==0);
    assert(g_firmware_switch_request==CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE);
    menu->online_update_install_pending=1;
}
static void check_gs_install(void) {
    config_menu_t menu;
    for(unsigned accelerating=0;accelerating<2;++accelerating) {
        for(unsigned product=0;product<3;++product) {
            /* Appletini update, Multitini update, and first Multitini install. */
            gs_stage_install(&menu,accelerating,product ? ONLINE_UPDATE_MULTITINI : ONLINE_UPDATE_FIRMWARE,
                             product==2);
            const uint32_t startup=live_status.default_product;
            pending_count=3;
            control_service_firmware_switch(&menu);
            assert(online_prepare_calls==1 && gs_golden_checks==1 && !online_failures);
            assert(resets==1 && !pending_count && !g_firmware_switch_fault);
            assert(gs_stops==accelerating && gs_holds==1 && gs_parks==1);
            assert(strstr(events,accelerating ? "QDCFPTHKWSB" : "QDCFPHKWSB"));
            assert(!requests && !clears && !default_calls && !golden_checks);
            assert(live_status.default_product==startup && menu.startup_firmware==startup);
        }
    }
    enum {
        CLOSED, HIDDEN, NO_SLOTS, START, HANDOFF, ISOLATED, WRONG_HOST, NO_B1,
        BAD_ID, NO_RESET, BAD_PROBE, BAD_SIGNATURE, RESET_LOW, NO_GOLDEN,
        SHARED, HANDOVER, USB, FTP, SAVE_FAILED, CLEANUP, DRAIN_CLOSE, SYNC_FAILED,
        LATE_CLOSE, LATE_SHARE, LATE_FAULT, LATE_SMARTPORT, CASES
    };
    for(unsigned fault=0;fault<CASES;++fault) {
        gs_stage_install(&menu,1,ONLINE_UPDATE_MULTITINI,1);
        switch(fault) {
        case CLOSED: gs_initial=0; break;
        case HIDDEN: menu.active=0; break;
        case NO_SLOTS: gs_slots=0; break;
        case START: gs_start=1; break;
        case HANDOFF: gs_handoff=1; break;
        case ISOLATED: isolated=1; break;
        case WRONG_HOST: gs_id=3; break;
        case NO_B1: gs_b1=0; break;
        case BAD_ID: g_machine_identity_fault=1; break;
        case NO_RESET: gs_probe &= ~CARD_CTRL_GS_RESET_AVAILABLE_BIT; break;
        case BAD_PROBE: gs_probe |= CARD_CTRL_GS_PROBE_FAULT_BIT; break;
        case BAD_SIGNATURE: gs_boot=0; break;
        case RESET_LOW: reset_status=0; break;
        case NO_GOLDEN: gs_no_golden=1; break;
        case SHARED: g_shared_sd_active=1; break;
        case HANDOVER: g_usb0_sd_handover_pending=1; break;
        case USB: usb_remote=1; break;
        case FTP: ftp_remote=1; break;
        case SAVE_FAILED: menu.usb_save_failed=1; break;
        case CLEANUP: online_prepare_result=-1; break;
        case DRAIN_CLOSE: pending_count=1; gs_close_at_drain=1; break;
        case SYNC_FAILED: sync_error=1; break;
        case LATE_CLOSE: gs_close_at_sync=1; break;
        case LATE_SHARE: gs_share_at_sync=1; break;
        case LATE_FAULT: gs_late_fault=1; break;
        case LATE_SMARTPORT: gs_late_pending=1; break;
        }
        control_service_firmware_switch(&menu);
        cancelled(&menu);
        assert(online_failures==1 && !menu.online_update_install_pending);
        assert(!gs_stops && !gs_hold_attempts && !gs_parks && !g_firmware_switch_fault);
        assert(!requests && !clears && !default_calls && !golden_checks);
        assert(live_status.default_product==MB_PRODUCT_APPLETINI);
        if(fault<DRAIN_CLOSE) {
            assert(!dma_claims && !disk_calls && !settings_calls && !sync_calls && !multiboot_writes);
        } else if(fault==DRAIN_CLOSE) {
            assert(!pending_count && dma_releases==1);
            assert(!disk_calls && !settings_calls && !sync_calls && !multiboot_writes);
        } else {
            assert(dma_releases==1 && disk_calls==1 && settings_calls==1 && sync_calls==1);
            /* A late loss must restore the previous boot register before returning. */
            assert(multiboot_writes==(fault==SYNC_FAILED ? 0U : 2U));
        }
    }
    g_config_menu_state=NULL;
    puts("PASS IIgs online installs preserve startup, permit first install, and cancel safely before STOP");
}
int main(void) {
    check_gs_reboot();
    check_gs_install();
    config_menu_t menu=prepare();
    config_menu_cycle_startup_firmware(&menu);
    assert(default_calls==1 && menu.startup_firmware==MB_PRODUCT_MULTITINI && !menu.status_warning);
    assert(live_status.default_product==MB_PRODUCT_MULTITINI);
    config_menu_cycle_startup_firmware(&menu);
    assert(default_calls==2 && menu.startup_firmware==MB_PRODUCT_APPLETINI);
    menu=prepare(); live_status.multitini_present=0; control_refresh_multiboot();
    config_menu_cycle_startup_firmware(&menu); assert(!default_calls && menu.status_warning);
    config_menu_switch_firmware(&menu); assert(!menu_request_calls && menu.status_warning);
    menu=prepare(); live_status.golden_available=0; control_refresh_multiboot();
    config_menu_cycle_startup_firmware(&menu); config_menu_switch_firmware(&menu);
    assert(!default_calls && !menu_request_calls && menu.status_warning);
    menu=prepare(); default_rc=1; config_menu_cycle_startup_firmware(&menu);
    assert(default_calls==1 && menu.startup_firmware==MB_PRODUCT_APPLETINI && menu.status_warning);
    menu=prepare(); config_menu_switch_firmware(&menu);
    assert(menu_request_calls==1 && !menu.status_warning && live_status.default_product==MB_PRODUCT_APPLETINI);
    menu_request_rc=1; config_menu_switch_firmware(&menu); assert(menu.status_warning);
    menu=prepare(); g_firmware_switch_request=MB_PRODUCT_NONE;
    assert(menu_platform_request_firmware_switch(NULL,MB_PRODUCT_MULTITINI)==0);
    assert(menu_platform_request_firmware_switch(NULL,MB_PRODUCT_MULTITINI)!=0);
    assert(menu_platform_request_firmware_switch(NULL,MB_PRODUCT_APPLETINI)!=0);

    /* The updater uses the same quiesce path without a one-shot product request. */
    menu=prepare(); g_firmware_switch_request=MB_PRODUCT_NONE;
    menu.platform.request_firmware_switch=menu_platform_request_firmware_switch;
    live_status.golden_available=live_status.multitini_present=0;
    config_menu_reboot_golden_updater(&menu);
    assert(g_firmware_switch_request==CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER && !menu.status_warning);
    control_service_firmware_switch(&menu);
    assert(resets==1 && hw_multiboot==MB_GOLDEN_OFFSET);
    assert(disk_calls==1 && settings_calls==1 && sync_calls==1);
    assert(!requests && !clears && !default_calls && live_status.default_product==MB_PRODUCT_APPLETINI);
    menu=prepare(); g_firmware_switch_request=CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER;
    sync_error=1; control_service_firmware_switch(&menu); cancelled(&menu);
    assert(invalidated==1 && g_write_error_count==1);
    assert(!requests && !clears && !multiboot_writes);

    /* A terminal GitHub response can leave only Ethernet restore pending.
     * Direct menu reboots depend on storage readiness, including in that case. */
    enum { UPDATE_504_CLEAN, UPDATE_504_RESTORE, UPDATE_DOWNLOAD, UPDATE_SD_CLEANUP, UPDATE_CASES };
    for(unsigned golden=0;golden<2;++golden) {
        for(unsigned update=0;update<UPDATE_CASES;++update) {
            const int storage_busy = update==UPDATE_DOWNLOAD || update==UPDATE_SD_CLEANUP;
            menu=prepare(); g_firmware_switch_request=MB_PRODUCT_NONE;
            menu.platform.request_firmware_switch=menu_platform_request_firmware_switch;
            online_busy=update!=UPDATE_504_CLEAN;
            online_prepare_result=storage_busy ? -1 : 0;
            if(golden) config_menu_reboot_golden_updater(&menu);
            else config_menu_switch_firmware(&menu);
            assert(g_firmware_switch_request==(golden ? CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER : MB_PRODUCT_MULTITINI));
            control_service_firmware_switch(&menu);
            assert(online_prepare_calls==1);
            if(storage_busy) {
                cancelled(&menu);
                assert(!disk_calls && !requests);
                assert(!strcmp(menu.status,"FINISH THE ONLINE UPDATE OR ITS CLEANUP FIRST"));
            } else {
                assert(resets==1 && disk_calls==1 && settings_calls==1 && sync_calls==1);
                assert(requests==!golden && hw_multiboot==(golden ? MB_GOLDEN_OFFSET : 32U));
            }
        }
    }
    puts("PASS: direct menu reboots permit terminal HTTP cleanup and reject update storage ownership");

    /* UI presence goes stale: the live target and golden decide every switch. */
    menu=prepare(); live_status.multitini_present=0;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(!disk_calls && !requests);
    menu=prepare(); status_rc=1;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(!requests);
    menu=prepare(); golden_rc=1;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(requests==1 && disk_calls==1 && clears==1);
    for(unsigned mode=0;mode<6;++mode) {
        menu=prepare();
        if(mode==0) screenshot_busy=1; if(mode==1) printer_busy=1;
        if(mode==2) usb_remote=1; if(mode==3) ftp_remote=1;
        if(mode==4) printer_queued=1;
        if(mode==5) download_busy=1;
        control_service_firmware_switch(&menu); cancelled(&menu);
        assert(!requests && !disk_calls && !online_prepare_calls);
        assert(!strcmp(menu.status,"FINISH DOWNLOADS, SD SHARING, SCREENSHOTS AND PRINTING FIRST"));
    }
    menu=prepare(); isolated=host_allowed=0;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(!holds && !disk_calls);
    menu=prepare(); isolated=0; hold_timeout=1;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(holds==1 && !disk_calls);
    assert(time_now>=5000000 && time_now<=5100000);
    menu=prepare(); pause_ok=0;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(!disk_calls);
    menu=prepare(); pending_count=65;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(pending_count==1 && !disk_calls);
    menu=prepare(); disk_rc=1;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(disk_calls==64 && !settings_calls && !requests);
    menu=prepare(); settings_ok=0;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(settings_calls==1 && !sync_calls && !requests);
    menu=prepare(); sync_error=3;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(sync_calls==1 && !requests);
    menu=prepare(); request_rc=1;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(requests==1 && clears==1);
    menu=prepare(); request_rc=clear_rc=1;
    control_service_firmware_switch(&menu); cancelled(&menu);
    assert(requests==1 && clears==1 && strstr(menu.status,"FLASH WRITE FAILED"));
    menu=prepare(); multiboot_fail=1;
    control_service_firmware_switch(&menu); cancelled(&menu);
    assert(requests==1 && clears==1 && !worker_calls && multiboot_writes==2);
    menu=prepare(); cpu1_hold_error=1;
    control_service_firmware_switch(&menu);
    assert(!resets && worker_calls==1 && strchr(events,'V') && !stop_calls && clears==1);
    assert(g_firmware_switch_active && g_firmware_switch_fault && menu.status_warning);
    assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE&&!dma_releases);
    assert(!reset_cleanups);
    assert(g_card_slot_enable_mask==0xB0 && hw_features==7 && !hw_dma);
    menu=prepare(); isolated=0; cpu1_hold_error=1;
    control_service_firmware_switch(&menu);
    assert(!resets && strchr(events,'V') && !stop_calls && clears==1);
    assert(g_firmware_switch_active && g_firmware_switch_fault && (hw_vtw&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT));
    assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE&&!dma_releases);
    assert(!reset_cleanups);
    assert(g_card_slot_enable_mask==0xB0 && hw_features==7 && menu.status_warning);
    menu=prepare(); isolated=0; cpu1_hold_error=multiboot_restore_fail=1;
    control_service_firmware_switch(&menu);
    assert(!resets && strchr(events,'V') && !stop_calls && clears==1);
    assert(g_firmware_switch_active && g_firmware_switch_fault && (hw_vtw&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT));
    assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE&&!dma_releases);
    assert(!reset_cleanups);
    assert(hw_multiboot==32 && strstr(menu.status,"CPU1 HOLD FAILED"));
    menu=prepare(); park_error=1;
    control_service_firmware_switch(&menu);
    assert(strchr(events,'P') && !strchr(events,'B'));
    assert(!resets && hw_multiboot==64 && clears==1);
    assert(g_firmware_switch_active && g_firmware_switch_fault && menu.status_warning);
    assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE && !dma_releases);
    menu=prepare(); g_config_menu_state=&menu; g_firmware_switch_request=MB_PRODUCT_NONE;
    menu.usb_save_failed=1;
    assert(control_request_restart(NULL,0) && control_uart_sd_blocked());
    menu.usb_save_failed=0; disk_rc=1;
    assert(!control_request_restart(NULL,0));
    control_service_firmware_switch(&menu); cancelled(&menu);
    assert(control_uart_sd_blocked() && disk_calls && !sync_calls);
    assert(strchr(events,'j'));
    disk_rc=0; event_count=0; events[0]=0;
    assert(!control_uart_sd_blocked() && !control_request_restart(NULL,0));
    control_service_firmware_switch(&menu);
    assert(resets==1 && sync_calls==1 && !requests);
    menu=prepare(); pending_count=80; menu.online_update_install_pending=1;
    control_service_firmware_switch(&menu); cancelled(&menu);
    assert(online_failures==1 && !menu.online_update_install_pending);
    pending_count=0;
    assert(!menu_platform_request_firmware_switch(NULL, MB_PRODUCT_MULTITINI));
    control_service_firmware_switch(&menu);
    assert(resets==1 && online_failures==1);
    menu=prepare(); pending_count=3;
    control_service_firmware_switch(&menu);
    assert(resets==1 && worker_calls==1 && requests==1 && !pending_count);
    assert(settings_calls==1 && sync_calls==1 && disk_calls==1);
    assert(strchr(events,'D') < strchr(events,'C') && strchr(events,'C') < strchr(events,'F'));
    assert(strchr(events,'F') < strchr(events,'R') && strchr(events,'R') < strchr(events,'W') && strchr(events,'W') < strchr(events,'B'));
    assert(live_status.default_product==MB_PRODUCT_APPLETINI);
    assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE&&dma_claims==1&&!dma_releases);
    menu=prepare(); isolated=0;
    control_service_firmware_switch(&menu); assert(resets==1 && holds==1 && reset_syncs==1);
    menu=prepare(); isolated=0; reset_ack_delay=3;
    control_service_firmware_switch(&menu); assert(resets==1 && reset_reads>=3 && reset_syncs==1);
    menu=prepare(); isolated=0; reset_ctrl_fail=1;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(!requests&&!reset_syncs&&hw_vtw==0);
    /* Preserve every speed/pause bit when any pre-worker failure cancels. */
    menu=prepare(); isolated=0; settings_ok=0; hw_vtw=0x123400E0U;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(hw_vtw==0x123400E0U && reset_syncs==2);
    menu=prepare(); isolated=0; hold_timeout=1; hw_vtw=0x123400E0U;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(hw_vtw==0x123400E0U && !reset_syncs);
    menu=prepare(); isolated=0; pending_count=3;
    control_service_firmware_switch(&menu); assert(resets==1 && !pending_count && holds==1 && reset_syncs==1);
    menu=prepare(); isolated=0; late_pending=1;
    control_service_firmware_switch(&menu); cancelled(&menu); assert(!pending_count && !requests && reset_cleanups==1);
    menu=prepare(); isolated=0; dma_owner=PSDMA_OWNER_SMARTPORT;
    control_service_firmware_switch(&menu); cancelled(&menu);
    assert(!requests && !holds && !disk_calls && !settings_calls && !sync_calls && dma_owner==PSDMA_OWNER_SMARTPORT && !dma_releases);
    menu=prepare(); isolated=0; dma_busy=1;
    control_service_firmware_switch(&menu); cancelled(&menu);
    assert(!requests && !holds && !disk_calls && !settings_calls && !sync_calls && dma_owner==PSDMA_OWNER_NONE);
    menu=prepare(); menu.session_only=0;
    control_service_firmware_switch(&menu); assert(resets==1 && !settings_calls);
    /* A quiet unattached connector can enter hardware isolation without starting ONE//e. */
    uint32_t quiet=(CARD_CTRL_ONEE_STATUS_SIGNATURE<<CARD_CTRL_ONEE_STATUS_SIGNATURE_SHIFT) |
        CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT | CARD_CTRL_ONEE_STATUS_QUIET_BIT |
        CARD_CTRL_ONEE_STATUS_RESELECT_ARMED_BIT | CARD_CTRL_ONEE_STATUS_OUTPUTS_OFF_BIT;
    menu=prepare(); isolated=host_allowed=0; hw_onee=quiet;
    control_service_firmware_switch(&menu); assert(resets==1 && !holds && hw_onee&1);
    assert(hw_vtw==0 && live_status.default_product==MB_PRODUCT_APPLETINI);
    for(unsigned fault=0;fault<9;++fault) {
        menu=prepare(); isolated=host_allowed=0; hw_onee=quiet;
        if(fault==0) hw_onee|=CARD_CTRL_ONEE_STATUS_ACTIVITY_BIT;
        if(fault==1) hw_onee|=CARD_CTRL_ONEE_STATUS_LOCKOUT_BIT;
        if(fault==2) hw_onee|=CARD_CTRL_ONEE_STATUS_APPLE_POWER_BIT;
        if(fault==3) hw_onee &= ~CARD_CTRL_ONEE_STATUS_QUIET_BIT;
        if(fault==4) hw_onee &= ~CARD_CTRL_ONEE_STATUS_HDL_PRESENT_BIT;
        if(fault==5) hw_vtw=CARD_CTRL_VTW_CTRL_CORE_RUN_BIT;
        if(fault==6) isolation_fail=1;
        if(fault==7) isolation_hazard=1;
        if(fault==8) disk_rc=1;
        control_service_firmware_switch(&menu); cancelled(&menu); assert(!requests);
    }
    for(unsigned fault=0;fault<11;++fault) {
        menu=prepare(); g_firmware_switch_request=MB_PRODUCT_APPLETINI; menu.online_update_install_pending=1;
        if(fault==1) update_allowed=0;
        if(fault==2) online_busy=1;
        if(fault==3) disk_rc=1;
        if(fault==4) settings_ok=0;
        if(fault==5) sync_error=1;
        if(fault==6) request_rc=1;
        if(fault==7) dma_busy=1;
        if(fault==8) { isolated=0; reset_ctrl_fail=1; }
        if(fault==9) cpu1_hold_error=1;
        if(fault==10) live_status.appletini_present=0;
        control_service_firmware_switch(&menu);
        assert(!online_prepare_calls);
        if(fault==0) {
            assert(resets==1 && worker_calls==1 && requests==1 && last_request_product==MB_PRODUCT_APPLETINI);
            assert(settings_calls==1 && sync_calls==1 && disk_calls==1 && !online_failures);
            assert(strchr(events,'D') < strchr(events,'C') && strchr(events,'C') < strchr(events,'F'));
            assert(strchr(events,'F') < strchr(events,'R') && strchr(events,'R') < strchr(events,'W') && strchr(events,'W') < strchr(events,'B'));
        } else if(fault==9) {
            assert(!resets && worker_calls==1 && strchr(events,'V') && g_firmware_switch_fault);
            assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE && !dma_releases && !stop_calls);
        } else {
            cancelled(&menu); assert(online_failures==1 && !menu.online_update_install_pending);
            if(fault==6) assert(last_request_product==MB_PRODUCT_APPLETINI && clears==1);
        }
    }
    puts("PASS: online APPLETINI update uses the complete retained save/sync/DMA/host-hold/CPU1/recovery path and safe-fails ten injected faults");
    puts("PASS: menu presence, startup persistence, one-shot switch, physical Apple reset/delay/readback/timeout, pre-reset command drain and quiet isolation cleanup");
    return 0;
}
'''
    OUT.mkdir(parents=True, exist_ok=True)
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        compiler = "C:/msys64/ucrt64/bin/gcc.exe"
    env = dict(os.environ, PATH=str(Path(compiler).parent) + os.pathsep + os.environ.get("PATH", ""))
    source = OUT / "frontend.c"
    exe = OUT / "frontend.exe"
    source.write_text(code)
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I",str(FRONT),
                    "-Wno-misleading-indentation", str(source), "-o", str(exe)], check=True, env=env)
    subprocess.run([str(exe)], check=True, env=env)

    # Compile the complete production helper, replacing only ARM operations and MMIO.
    test_amp_startup()

    draw_code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define CMUI_ROW_H 34
#define CMUI_BODY_SCALE 2
#define HGR_TEXT_SCALE_X 2
#define HGR_SCALE 1
#define HGR_WHITE 1U
#define CMUI_COLOR_ACCENT 1U
#define CMUI_COLOR_BG 0U
#define CMUI_COLOR_BORDER_SOFT 2U
#define FB16_BUILTIN_FONT_ADVANCE_X 7
#define CONFIG_MENU_USB_BIND_ACTION_COUNT 14U
#define MB_PRODUCT_MULTITINI 0x200U
'''
    ui_header = (FRONT / "config_menu_ui.h").read_text()
    draw_code += re.search(r"^#define CMUI_VALUE_LABEL_W .*", ui_header, re.M).group(0) + "\n"
    draw_code += header[header.index("#define CONFIG_MENU_BOOT_RESET_COMPUTER_ITEM"):
                        header.index("#define CONFIG_MENU_PROFILE_ITEM_COUNT")]
    draw_code += re.search(r"typedef enum \{\s+CONFIG_MENU_ONEE_MODE_OFF.*?\} config_menu_onee_mode_state_t;", header, re.S).group(0) + "\n"
    draw_code += re.search(r"typedef enum \{\s+CONFIG_MENU_USB_BIND_ACTION_UP.*?\} config_menu_usb_bind_action_t;", header, re.S).group(0) + "\n"
    draw_code += re.search(r"static const uint8_t k_boot_usb_binding_action_order\[.*?\] = \{.*?\n\};", menu, re.S).group(0) + "\n"
    draw_code += r'''
typedef struct {
    uint8_t fixed, gs, usb_bindings_editable, usb_binding_capture;
    uint8_t boot_timeout_mode, boot_device, onee_mode_state;
    uint8_t computer_confirm, computer_accept;
    uint8_t usb_save_failed, multiboot_ready, multiboot_present_mask;
    uint32_t startup_firmware, item_focus;
    uint8_t usb_menu_bindings[14];
} config_menu_t;
static unsigned screen_w, help_y, focus_count, saw_startup, saw_switch, switch_dim;
static int golden_y, startup_y;
static unsigned value_count, active_item;
static int value_x[8];
static int cmui_text_width(const char *text, int scale) {
    return (int)strlen(text)*FB16_BUILTIN_FONT_ADVANCE_X*scale;
}
static uint8_t config_menu_physical_iigs(const config_menu_t *menu) { return menu->gs; }
static uint8_t config_menu_onee_fixed_bindings_active(const config_menu_t *menu) { return menu->fixed; }
static const char *config_menu_boot_timeout_text(unsigned value) { return value ? "Always show menu" : "3 seconds"; }
static const char *config_menu_boot_device_text(unsigned value) { (void)value; return "SmartPort"; }
static const char *config_menu_onee_mode_text(const config_menu_t *menu) { (void)menu; return "OFF"; }
static const char *config_menu_onee_video_standard_text(const config_menu_t *menu) { (void)menu; return "NTSC"; }
static const char *mb_product_name(unsigned product) { return product==MB_PRODUCT_MULTITINI ? "Multitini" : "Appletini"; }
static const char *config_menu_usb_binding_source_text(unsigned source) { (void)source; return "Space"; }
static unsigned config_menu_usb_open_close_binding_source(const config_menu_t *menu) { (void)menu; return 0; }
static void record_item(int x, int y, int w, uint8_t focus, uint8_t dimmed, const char *text) {
    assert(x>=0 && x+w<=(int)screen_w);
    assert(y>=154 && y+CMUI_ROW_H <= (int)help_y-4);
    assert((int)strlen(text)*14+48<=w);
    focus_count+=focus!=0;
    if(!strcmp(text,"Golden updater: Reboot card")) { assert(!dimmed); golden_y=y; }
    if(strstr(text,"Startup firmware")) { ++saw_startup; startup_y=y; }
    if(strstr(text,"Switch to Multitini")) {
        ++saw_switch; switch_dim=dimmed;
        if(!dimmed) assert(!strcmp(text,"Switch to Multitini: Restart into Multitini"));
    }
}
static void hgr_draw_item(uint16_t *fb,int x,int y,int w,uint8_t focus,const char *text,uint32_t color) {
    (void)fb; (void)color; record_item(x,y,w,focus,0,text);
}
static void hgr_draw_item_dimmed(uint16_t *fb,int x,int y,int w,uint8_t focus,const char *text) {
    (void)fb; record_item(x,y,w,focus,1,text);
}
static void cmui_value_row_aligned(uint16_t *fb,int x,int y,int w,uint8_t focus,uint8_t dimmed,
                                   const char *label,const char *text,int label_w) {
    static const char *labels[]={"Boot menu","Boot device","Computer reset","Computer reboot",
                                "ONE//e standalone","Golden updater","Startup firmware","Switch to Multitini"};
    static const int rows[]={0,0,1,1,2,3,4,5};
    if(value_count<8) {
        assert(!strcmp(labels[value_count],label));
        assert(y==154+rows[value_count]*(CMUI_ROW_H+1));
        assert(!!focus==(value_count==active_item));
        value_x[value_count]=x+48+label_w;
        assert(cmui_text_width(text,CMUI_BODY_SCALE)<=w-48-label_w);
    }
    ++value_count;
    char combined[128]; (void)fb; snprintf(combined,sizeof(combined),"%s: %s",label,text);
    record_item(x,y,w,focus,dimmed,combined);
}
static void cmui_text(uint16_t *fb,int x,int y,const char *text,uint32_t fg,uint32_t bg,int scale) {
    (void)fb; (void)fg; (void)bg;
    assert(x+(int)strlen(text)*7*scale<=(int)screen_w && y+8*scale<(int)help_y);
}
static void fb16_fill_rect(uint16_t *fb,int x,int y,int w,int h,uint32_t color) {
    (void)fb; (void)color; assert(x+w<=(int)screen_w && y+h<(int)help_y);
}
'''
    draw_code += function((FRONT / "config_menu_ui.c").read_text(), "cmui_value_row") + "\n"
    draw_code += re.search(r"static const char \* const k_usb_binding_action_text\[.*?\] = \{.*?\n\};", menu, re.S).group(0) + "\n"
    for name in ("config_menu_usb_binding_action_text", "hgr_draw_value_item", "hgr_draw_value_item_dimmed",
                 "config_menu_boot_usb_binding_item_for_action"):
        draw_code += function(menu, name) + "\n"
    for name in ("usb_binding_draw_label", "hgr_draw_usb_binding_item", "config_menu_draw_boot_settings"):
        draw_code += function(tabs, name) + "\n"
    draw_code += r'''
int main(void) {
    unsigned checks=0;
    for(unsigned mode=0;mode<2;++mode) {
        screen_w=mode?1920:1680;
        unsigned height=mode?1080:1050;
        help_y=height-38-58-18-210;
        for(unsigned host=0;host<3;++host) for(unsigned ready=0;ready<2;++ready)
        for(unsigned present=0;present<4;++present) for(unsigned focus=0;focus<CONFIG_MENU_BOOT_ITEM_COUNT;++focus)
        for(unsigned confirm=0;confirm<3;++confirm) {
            config_menu_t menu={0}; menu.fixed=host==1; menu.gs=host==2;
            if(menu.gs && focus==config_menu_boot_usb_binding_item_for_action(
                    CONFIG_MENU_USB_BIND_ACTION_VTW_SLUG_TOGGLE)) continue;
            menu.usb_bindings_editable=1; menu.usb_binding_capture=0xff;
            menu.multiboot_ready=(uint8_t)ready; menu.multiboot_present_mask=(uint8_t)present;
            menu.startup_firmware=0x100; menu.item_focus=focus;
            menu.computer_confirm=confirm!=0; menu.computer_accept=confirm==2;
            menu.boot_timeout_mode=confirm!=0;
            active_item=focus; value_count=0;
            focus_count=saw_startup=saw_switch=0;
            golden_y=startup_y=0;
            config_menu_draw_boot_settings(NULL,&menu,380,154,(int)screen_w-428);
            assert(focus_count==1 && saw_startup==1 && saw_switch==1);
            assert(value_count>=8 && value_x[0]==value_x[2] && value_x[1]==value_x[3]);
            for(unsigned i=4;i<8;++i) assert(value_x[0]==value_x[i]);
            assert(golden_y!=0 && startup_y-golden_y==CMUI_ROW_H+1);
            assert(switch_dim==(!ready || !(present&2)));
            ++checks;
        }
    }
    printf("PASS: %u Boot Settings focus/presence layouts fit above help at 1680x1050 and 1920x1080\n",checks);
    return 0;
}
'''
    source = OUT / "layout.c"
    exe = OUT / "layout.exe"
    source.write_text(draw_code)
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(source), "-o", str(exe)], check=True, env=env)
    subprocess.run([str(exe)], check=True, env=env)


if __name__ == "__main__":
    main()
