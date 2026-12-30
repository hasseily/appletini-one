#!/usr/bin/env python3
"""Exercise the production deferred Golden update with injected failures."""
import os
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

from test_joystick_config_menu import function

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/golden-menu-runtime-test"

PREAMBLE = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "card_control_regs.h"
#include "../lib/framebuffer.h"
#include "../lib/psdma.h"
#include "../lib/golden_self_update.h"
#define APPLETINI_HTTP_SERVICE 1
typedef uint64_t XTime;
typedef struct { unsigned pending,online_update_install_pending,status_warning,usb_save_failed; char status[128]; } config_menu_t;
enum { UART0_BASE=0,UART1_BASE=1 };
enum { FAULT_COGS_BUSY=35, FAULT_PARK_TIMEOUT };
enum { GS_OK, GS_CLOSED, GS_DRAIN, GS_SYNC, GS_SOURCE, GS_PRIMARY,
       GS_FALLBACK, GS_HANDOFF, GS_MEDIA, GS_BUSY, GS_HOLD_FAILED,
       GS_PARK_FAILED, GS_PIN_HIGH, GS_LATE_MEDIA, GS_FLASH, GS_LOST_RESET,
       GS_REGISTER, GS_CPU1, GS_SHUTDOWN, GS_COUNT };
static unsigned gs, gs_case, flash_calls, power_cycle;
/* Match the BSP's deliberately unparenthesized expression. */
#define COUNTS_PER_SECOND 100000000U / 2U
static unsigned fault,events,gsu_calls,holds,stops,finished,rebooted,prepare,restores,refreshes;
static unsigned reset_polls,reset_syncs,legacy_reads,legacy_writes,smartport_polls;
static unsigned handed_off,pending_count,dma_claims,dma_releases,dma_busy,dma_granted;
static unsigned reset_cleanups;
static unsigned park_calls;
static unsigned online_finished;
static psdma_owner_t dma_owner;
static uint8_t g_golden_boot_update_request,g_firmware_switch_active,g_firmware_switch_fault;
static uint8_t g_golden_boot_update_gs;
static uint32_t vtw_ctrl,onee,boot_register,reset_status;
static XTime ticks;
static jmp_buf reset_jump;
static char order[128];
static void event(char c) { order[events++]=c; order[events]=0; }
static uint32_t read_reg(unsigned reg) {
    if(reg==CARD_CTRL_SSC_STATUS_REG) return fault==3 ? 1U:0U;
    /* This old diagnostic address is unmapped in the retained FPGA. */
    if(reg==AT_DMA_CTRL_REG) { ++legacy_reads; return 0; }
    if(reg==CARD_CTRL_VTW_CTRL_REG) return vtw_ctrl;
    assert(reg==CARD_CTRL_APPLE_RESET_STATUS_REG);
    ++reset_polls;
    if((vtw_ctrl&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT)&&fault!=5 &&
       (fault!=25 || reset_polls>=3)) reset_status &= ~CARD_CTRL_APPLE_RESET_RES_BIT;
    return reset_status;
}
static void write_reg(unsigned reg,uint32_t value) {
    if(reg==AT_DMA_CTRL_REG) { ++legacy_writes; return; }
    if(reg==CARD_CTRL_VTW_CTRL_REG) {
        if(!(value&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT)&&strchr(order,'d')) {
            assert(reset_cleanups==((reset_status&CARD_CTRL_APPLE_RESET_RES_BIT)==0));
        }
        if(fault!=26) vtw_ctrl=value;
        if(value&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT) {
            if(fault==5||fault==25) reset_status |= CARD_CTRL_APPLE_RESET_RES_BIT;
            if(fault==32) pending_count=1;
        }
        event('d');
    }
    else if(reg==CARD_CTRL_ONEE_MODE_REG) { onee=value; event('i'); }
    else { assert(reg==CARD_CTRL_FEATURE_ENABLE_REG && value==0); event('f'); }
}
#define REG_READ(a) read_reg(a)
#define REG_WRITE(a,v) write_reg(a,v)
static unsigned screenshot_service_busy(void) { return fault==1; }
static unsigned printer_service_job_active(void) { return fault==2; }
static unsigned http_download_active(void) { return fault==33; }
static unsigned online_update_active(void) { return fault==34; }
static int cogs_service_active(void) { return fault==FAULT_COGS_BUSY; }
static unsigned config_menu_usb0_sd_remote_active(const config_menu_t *m) { (void)m;return fault==4; }
static unsigned config_menu_ethernet_ftp_sd_remote_active(const config_menu_t *m) { (void)m;return fault==21; }
static unsigned menu_platform_get_golden_boot_file_present(void *p) { assert(p==NULL);return fault!=6; }
static unsigned control_onee_isolated(void) { return fault==19 || fault==20; }
static unsigned boot_menu_service_host_bus_master_allowed(void) { return !gs && fault!=18 && fault!=22; }
static unsigned boot_menu_service_initial_menu_active(void) { return !handed_off; }
static unsigned control_iigs_reboot_ready(void) { return gs && (reset_status&CARD_CTRL_APPLE_RESET_RES_BIT); }
static unsigned control_gs_update_allowed(void) { return !handed_off && control_iigs_reboot_ready(); }
static unsigned control_iigs_media_idle(void) { return !pending_count; }
static unsigned vtw_service_hold_iigs_reset(uint8_t *sent) {
    assert(gs && !flash_calls && !prepare && !holds);
    if(gs_case==GS_BUSY) return 0;
    *sent=1;event('H');
    if(gs_case==GS_HOLD_FAILED) return 0;
    reset_status=0;
    return 1;
}
static int control_hold_quiet_connector(uint32_t *saved,uint8_t *requested) {
    *saved=onee;onee=1;*requested=1;event('i');return fault==18 ? -1:0;
}
static void XTime_GetTime(XTime *value) { ticks+=1250000;*value=ticks; }
static void card_control_sync_apple_reset_seq(void) {
    assert(!(read_reg(CARD_CTRL_APPLE_RESET_STATUS_REG)&CARD_CTRL_APPLE_RESET_RES_BIT));
    ++reset_syncs; event('a');
}
static uint8_t g_shared_sd_active, g_usb0_sd_handover_pending;
static unsigned vtw_service_onee_running(void) { return 1; }
static unsigned vtw_service_onee_paused(void) { return 0; }
static unsigned vtw_service_onee_set_paused(unsigned paused) { if (!paused) return 1;event('p');return fault!=19; }
static unsigned smartport_service_has_pending(void) { return pending_count!=0; }
static void smartport_service_poll(void) {
    /* Reset clears the hardware command: draining afterwards is stale. */
    assert(!(vtw_ctrl&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT));
    if(fault!=7 && pending_count) --pending_count;
    if(fault==28 || gs_case==GS_DRAIN) handed_off=1;
    ++smartport_polls; event('s');
}
static void smartport_service_apple_reset(void) {
    assert(strchr(order,'d') && !holds); pending_count=0; ++reset_cleanups; event('k');
}
static int disk2_service_flush_dirty_now(void) { return fault==8 ? -1:0; }
static unsigned config_menu_flush_settings(config_menu_t *m) { assert(m->pending);event('c');return fault!=9; }
static int smartport_service_sync_sd(void) { event('s');return fault==10 || gs_case==GS_SYNC ? -1:0; }
psdma_result_t psdma_acquire(psdma_owner_t owner) {
    assert(owner==PSDMA_OWNER_FIRMWARE_UPDATE);++dma_claims;
    assert(!pending_count && !strchr(order,'d') && !strchr(order,'p'));
    if(dma_owner!=PSDMA_OWNER_NONE) return PSDMA_ERR_OWNED;
    if(dma_busy) return PSDMA_ERR_BUSY;
    dma_owner=owner;dma_granted=1;event('q');return PSDMA_OK;
}
void psdma_release(psdma_owner_t owner) {
    assert(owner==PSDMA_OWNER_FIRMWARE_UPDATE && dma_owner==owner);
    dma_owner=PSDMA_OWNER_NONE;++dma_releases;event('l');
}
static void compositor_request_full_refresh(void) { ++refreshes; }
static int compositor_tick(void) { event('v');return 1; }
/* Run the common staging code with synthetic preflight and flash I/O. */
typedef int image_reader_t, target_image_t, qspi_nor_t;
enum { XST_SUCCESS, XST_FAILURE, GSU_E_OK=0, GSU_E_TRIAL_GUARD=23 };
#define TRIAL_FLASH_OFFSET GOLDEN_SELF_UPDATE_TRIAL_OFFSET
#define log_puts(...) ((void)0)
#define log_printf(...) ((void)0)
#define qspi_preflight_init(n,c,o) ((void)(n), *(c)=0, XST_SUCCESS)
#define primary_bootgen_preflight(n,o) (gs_case==GS_PRIMARY)
static void result_error(golden_self_update_result_t *r,int code,const char *error) {
    r->error_code=code;
    snprintf(r->error_msg,sizeof r->error_msg,"%s",error);
}
static int target_preflight(const image_reader_t *reader,target_image_t *target,golden_self_update_result_t *r) {
    (void)reader;(void)target;
    if(fault==11 || gs_case==GS_SOURCE) { strcpy(r->error_msg,"source validation failed");return -1; }
    return 0;
}
static int fallback_preflight(qspi_nor_t *nor,uint32_t cap,const image_reader_t *reader,golden_self_update_result_t *r) {
    (void)nor;(void)cap;(void)reader;(void)r;
    if(gs_case==GS_HANDOFF) handed_off=1;
    if(gs_case==GS_MEDIA) pending_count=1;
    return gs_case==GS_FALLBACK;
}
static int install_slot_image(qspi_nor_t *nor,uint32_t offset,const image_reader_t *reader,
                              target_image_t *target,const char *name,golden_self_update_result_t *r) {
    (void)nor;(void)reader;(void)target;(void)name;(void)r;
    assert(offset==TRIAL_FLASH_OFFSET);
    if(gs) assert(park_calls==1 && !reset_status && !holds && !pending_count);
    ++flash_calls;event('W');
    if(gs_case==GS_LOST_RESET) reset_status=CARD_CTRL_APPLE_RESET_RES_BIT;
    return gs_case==GS_FLASH;
}
/* COMMON_STAGING */
int golden_self_update_run_guarded(const char *path,unsigned uart,unsigned mirror,
                                   golden_trial_guard_t guard,void *ctx,golden_self_update_result_t *r) {
    assert(!strcmp(path,"0:/BOOT.BIN")&&uart==UART0_BASE&&mirror==UART1_BASE);
    assert(g_firmware_switch_active && strchr(order,'c') && strchr(order,'s'));
    assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE);
    assert(!holds&&!prepare&&!stops);++gsu_calls;event('g');
    assert(!!guard==gs);
    if(golden_self_update_common(NULL,guard,ctx,r)) return -1;
    if(fault==12) r->verified=0;
    if(fault==13) r->boot_offset=0;
    if(fault==23) r->updated=0;
    if(fault==24) r->reset_required=0;
    return 0;
}
static int control_prepare_golden_boot(uint32_t offset,uint32_t *saved) {
    assert(gsu_calls==1 && offset==GOLDEN_SELF_UPDATE_TRIAL_OFFSET && !holds);
    *saved=boot_register;boot_register=offset/0x8000U;++prepare;event('b');
    return fault==14 || fault==17 || gs_case==GS_REGISTER ? -1:0;
}
static int control_write_multiboot_checked(uint32_t value) { ++restores;event('r');boot_register=value;return fault==17 ? -1:0; }
static int amp_hold_core1(void) { assert(prepare==1 && gsu_calls==1);++holds;event('h');return fault==15 || gs_case==GS_CPU1 ? -1:0; }
static void card_control_write_slot_mask(uint32_t mask) { assert(mask==0 && holds==1);event('m'); }
static void control_apply_slot5_service(unsigned value) { assert(value==0); }
static void compositor_set_paused(unsigned value) { assert(value==1 || g_firmware_switch_fault); }
static void vtw_service_onee_stop(void) {}
static void vtw_service_set_enabled(unsigned value) { assert(value==0); vtw_ctrl=0; event('t'); }
static void usb_hid_service_stop(void) { ++stops;event('u'); }
static void usb_sdd_service_stop(void) { ++stops; }
static int usb_storage_service_disconnect(void) { ++stops;return 0; }
static void Xil_DCacheFlush(void) { event('x');if(gs_case==GS_SHUTDOWN) reset_status=CARD_CTRL_APPLE_RESET_RES_BIT; }
static void uart_puts(unsigned uart,const char *text) {
    assert(uart==UART0_BASE && text);
    if(strstr(text,"Power cycle required")) ++power_cycle;
}
static int board_revision_park_bus(void) {
    if(gs) {
        assert(!park_calls && !prepare && !holds && !reset_status && order[events-1]=='H');
        ++park_calls; event('P');
        if(gs_case==GS_PIN_HIGH) reset_status=CARD_CTRL_APPLE_RESET_RES_BIT;
        if(gs_case==GS_LATE_MEDIA) pending_count=1;
        return gs_case==GS_PARK_FAILED ? -1:0;
    }
    assert(prepare==1 && boot_register==GOLDEN_SELF_UPDATE_TRIAL_OFFSET/0x8000U);
    assert(holds==1 && stops==3 && events>0 && order[events-1]=='x');
    ++park_calls;
    event('P');
    return fault==FAULT_PARK_TIMEOUT ? -1 : 0;
}
static void control_reboot_preselected_golden(void) {
    assert(fault!=FAULT_PARK_TIMEOUT && park_calls==1 && order[events-1]==(gs?'x':'P'));
    assert(boot_register==GOLDEN_SELF_UPDATE_TRIAL_OFFSET/0x8000U && holds==1 && stops==3);
    assert(strchr(order,'g')<strchr(order,'b') && strchr(order,'b')<strchr(order,'h'));
    if(gs) {
        assert(!reset_status && strstr(order,"gHPWbh"));
    } else if(fault!=20 && fault!=22) {
        assert(vtw_ctrl&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT);
        assert(!(read_reg(CARD_CTRL_APPLE_RESET_STATUS_REG)&CARD_CTRL_APPLE_RESET_RES_BIT));
        assert(vtw_ctrl==CARD_CTRL_VTW_CTRL_APPLE_RES_BIT && !strchr(order,'t'));
    }
    ++rebooted;event('z');longjmp(reset_jump,1);
}
static void config_menu_golden_boot_update_finished(config_menu_t *m,const char *error) {
    assert(error && *error);++finished;m->pending=0;snprintf(m->status,sizeof(m->status),"%s",error);
}
static void config_menu_online_update_finished(config_menu_t *m,const char *error) {
    assert(error && *error && !strcmp(m->status,error));
    assert(m->online_update_install_pending);++online_finished;m->online_update_install_pending=0;
}
'''

SCENARIOS = r'''
int main(void) {
    static config_menu_t menu;
    assert(ticks_to_us(0)==0 && ticks_to_us(1)==0);
    assert(ticks_to_us(4999999)==99999 && ticks_to_us(5000000)==100000);
    assert(ticks_to_us(5000001)==100000 && ticks_to_us(5000050)==100001);
    assert(ticks_to_us(100000000000ULL)==2000000000U);
    write_reg(AT_DMA_CTRL_REG,AT_DMA_CTRL_HOLD_REQ_BIT);
    assert(read_reg(AT_DMA_CTRL_REG)==0 && legacy_reads==1 && legacy_writes==1);
    /* An already asserted reset still needs both request readback and the
     * physical pin status; keep the complete original control word. */
    uint32_t original=0x123400E0U|CARD_CTRL_VTW_CTRL_APPLE_RES_BIT, saved=0;
    uint8_t requested=0;
    vtw_ctrl=original; reset_status=0x55U; fault=0;
    assert(control_hold_apple_reset(&saved,&requested)==0);
    assert(saved==original && requested && vtw_ctrl==original && reset_syncs==1);
    control_service_golden_boot_update(&menu);
    assert(!gsu_calls&&!holds&&!finished);
    for(fault=0;fault<=FAULT_PARK_TIMEOUT;++fault) {
        events=gsu_calls=holds=stops=finished=rebooted=prepare=restores=refreshes=0;
        park_calls=0;
        reset_polls=reset_syncs=legacy_reads=legacy_writes=smartport_polls=0;
        dma_claims=dma_releases=dma_granted=reset_cleanups=online_finished=0; handed_off=fault==27;
        dma_owner=fault==29 ? PSDMA_OWNER_SMARTPORT:PSDMA_OWNER_NONE;
        dma_busy=fault==30;
        pending_count=fault==7 ? 65:fault==31 ? 3:fault==28 ? 1:0;
        g_golden_boot_update_request=1;g_firmware_switch_active=g_firmware_switch_fault=0;
        menu.pending=menu.online_update_install_pending=1;menu.status[0]=0;order[0]=0;ticks=0;
        vtw_ctrl=0x123400E0U;reset_status=CARD_CTRL_APPLE_RESET_RES_BIT|0x55U;onee=0x40;boot_register=0x123;
        if(!setjmp(reset_jump)) control_service_golden_boot_update(&menu);
        assert(!g_golden_boot_update_request);
        assert(!legacy_reads&&!legacy_writes);
        if(fault==0||fault==16||fault==20||fault==25||fault==31) {
            assert(rebooted==1&&holds==1&&gsu_calls==1&&stops==3&&!finished);
            assert(menu.pending&&g_firmware_switch_active&&!g_firmware_switch_fault);
            assert(menu.online_update_install_pending && !online_finished);
            assert(dma_claims==1&&!dma_releases&&dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE);
            assert(!reset_cleanups);
        } else if(fault==FAULT_PARK_TIMEOUT) {
            assert(park_calls==1 && !rebooted && gsu_calls==1);
            assert(restores==1 && boot_register==0x123 && order[events-1]=='r');
            assert(g_firmware_switch_active && g_firmware_switch_fault);
            assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE && !dma_releases);
            assert(vtw_ctrl==CARD_CTRL_VTW_CTRL_APPLE_RES_BIT && !reset_cleanups);
            assert(!(read_reg(CARD_CTRL_APPLE_RESET_STATUS_REG)&CARD_CTRL_APPLE_RESET_RES_BIT));
            assert(finished==1 && !menu.pending && online_finished==1 && !menu.online_update_install_pending);
            assert(!strcmp(menu.status,"Apple bus park timed out; power cycle required"));
        } else {
            assert(!park_calls&&!rebooted&&!stops&&finished==1&&!menu.pending&&menu.status[0]);
            assert(online_finished==1 && !menu.online_update_install_pending);
            assert(holds==(fault==15 ? 1U:0U));
            if(fault==15||fault==17) {
                assert(g_firmware_switch_fault&&g_firmware_switch_active);
                assert(vtw_ctrl&CARD_CTRL_VTW_CTRL_APPLE_RES_BIT);
                assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE && !dma_releases);
                assert(!reset_cleanups);
            } else {
                assert(!g_firmware_switch_fault&&!g_firmware_switch_active&&vtw_ctrl==0x123400E0U&&onee==0x40);
                assert(dma_owner==(fault==29 ? PSDMA_OWNER_SMARTPORT:PSDMA_OWNER_NONE));
                assert(dma_releases==dma_granted);
                assert(reset_cleanups==(strchr(order,'d')!=NULL &&
                    (reset_status&CARD_CTRL_APPLE_RESET_RES_BIT)==0));
            }
            if(fault==14||fault==15||fault==17) assert(boot_register==0x123 && restores==1);
            else assert(!prepare&&!restores&&boot_register==0x123);
            if(fault<11||fault==18||fault==19||fault==21||fault==22||fault>=26) assert(!gsu_calls);
            else assert(gsu_calls==1);
            if(fault==11) assert(strstr(menu.status,"source validation failed"));
            if(fault==27||fault==28) assert(!reset_syncs&&smartport_polls==(fault==28) && !strchr(order,'d'));
            if(fault==27) assert(!dma_claims);
            if(fault==29||fault==30) assert(dma_claims==1 && !dma_granted && !strchr(order,'d') && !reset_syncs && !gsu_calls);
            if(fault==32) assert(!smartport_polls&&dma_claims==1&&dma_releases==1);
            if(fault==FAULT_COGS_BUSY) {
                assert(!dma_claims && !reset_syncs);
                assert(!strcmp(menu.status,"Finish downloads, SD sharing, screenshots and printing first"));
            }
        }
    }
    /* The same failure from a local SD update has no online modal to finish. */
    fault=6;events=finished=online_finished=0;order[0]=0;
    menu.pending=1;menu.online_update_install_pending=0;g_golden_boot_update_request=1;
    control_service_golden_boot_update(&menu);
    assert(finished==1 && !menu.pending && !online_finished);
    gs=1;
    fault=0;
    for(unsigned online=0;online<2;++online) for(gs_case=0;gs_case<GS_COUNT;++gs_case) {
        events=gsu_calls=holds=stops=finished=rebooted=prepare=restores=flash_calls=power_cycle=0;
        park_calls=dma_claims=dma_releases=online_finished=0;
        handed_off=gs_case==GS_CLOSED;
        pending_count=1;dma_owner=PSDMA_OWNER_NONE;dma_busy=0;
        g_firmware_switch_active=g_firmware_switch_fault=0;
        g_golden_boot_update_request=g_golden_boot_update_gs=1;
        reset_status=CARD_CTRL_APPLE_RESET_RES_BIT;vtw_ctrl=0;boot_register=0x123;
        menu.pending=1;menu.online_update_install_pending=online;menu.status[0]=0;order[0]=0;
        if(!setjmp(reset_jump)) control_service_golden_boot_update(&menu);
        assert(!g_golden_boot_update_request && !g_golden_boot_update_gs);
        assert(!strchr(order,'d') && !strchr(order,'i') && !strchr(order,'t'));
        if(gs_case==GS_OK) {
            assert(rebooted && flash_calls==1 && !finished && !online_finished);
            continue;
        }
        assert(!rebooted && finished && online_finished==online && boot_register==0x123);
        assert(flash_calls==(gs_case>=GS_FLASH));
        assert(park_calls==(gs_case>=GS_PARK_FAILED));
        assert(restores==(gs_case>=GS_REGISTER));
        if(gs_case<GS_HOLD_FAILED) {
            assert(!g_firmware_switch_fault && !g_firmware_switch_active && !holds);
            assert(dma_releases==dma_claims && dma_owner==PSDMA_OWNER_NONE && !strchr(order,'H'));
        } else {
            assert(g_firmware_switch_active && g_firmware_switch_fault && !dma_releases);
            assert(dma_owner==PSDMA_OWNER_FIRMWARE_UPDATE && power_cycle && menu.status[0]);
        }
    }
    puts("PASS IIgs local and online Golden preflight, park before trial writes, reset loss, rollback and power-cycle faults");
    puts("PASS: verified Golden trial reboots after bus park; timeout restores the boot register and holds Apple RESET and DMA ownership");
    puts("PASS: HTTP/update ownership blocks flash; every failed online BOOT installation clears its pending modal, local updates stay independent");
    puts("PASS: production deferred Golden update and physical-reset acknowledgement/readback/delay, unsupported legacy DMA, original-control recovery, and retained reset on safe halt");
    puts("PASS: real BSP frequency/2 expression and exact 100ms conversion boundary");
    return 0;
}
'''


def main():
    source = (ROOT / "ps_sources/frontend/main.c").read_text(encoding="utf-8")
    service = function(source, "control_service_golden_boot_update")
    assert "amp_release_core1" not in service
    assert "mb_platform_request" not in service
    assert service.index("smartport_service_sync_sd()") < service.index("golden_self_update_run_guarded(")
    assert service.index("result.verified == 0") < service.index("amp_hold_core1()")
    assert "AT_DMA_CTRL_REG" not in service
    helpers = function(source, "ticks_to_us") + function(source, "control_legacy_update_allowed") + function(source, "control_hold_apple_reset")
    OUT.mkdir(parents=True, exist_ok=True)
    harness = OUT / "runtime.c"
    helpers += function(source, "control_sd_shared")
    helpers += source[source.index("typedef struct handoff_state"):source.index("static void control_service_firmware_switch(")]
    helpers += function(source, "control_park_iigs_for_golden")
    golden = (ROOT / "ps_sources/lib/golden_self_update.c").read_text(encoding="utf-8")
    preamble = PREAMBLE.replace("/* COMMON_STAGING */", function(golden, "golden_self_update_common"))
    harness.write_text(preamble + helpers + service + SCENARIOS, encoding="utf-8")
    compiler = shutil.which("gcc") or "C:/msys64/ucrt64/bin/gcc.exe"
    env = dict(os.environ, PATH=str(Path(compiler).parent) + os.pathsep + os.environ.get("PATH", ""))
    executable = OUT / "runtime.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O0",
                    "-I",str(ROOT / "ps_sources/frontend"),
                    str(harness), "-o", str(executable)], check=True, env=env)
    result = subprocess.run([str(executable)], check=True, env=env,
                            capture_output=True,text=True,encoding="utf-8")
    print(result.stdout,end="")
    (OUT / "validation.json").write_text(json.dumps({
        "hardware_test":False,"native_production_helpers":True,
        "APPLETINI_HTTP_SERVICE":True,"legacy_scenarios":37,"iigs_scenarios":38,
        "main_sha256":hashlib.sha256((ROOT / "ps_sources/frontend/main.c").read_bytes()).hexdigest(),
        "harness_sha256":hashlib.sha256(harness.read_bytes()).hexdigest(),
        "exit_code":result.returncode,"stdout":result.stdout,
    },indent=2)+"\n",encoding="utf-8")


if __name__ == "__main__":
    main()
