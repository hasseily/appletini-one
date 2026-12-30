#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "config_menu.h"
#include "card_control_regs.h"
#define CONFIG_ETHERNET_ITEM_SLOT 0U
#define ETHERNET_CONTROL_SLOT 1U
#define APPLETINI_HTTP_SERVICE 1

typedef struct { uint32_t input_seq; } ui_state_t;
typedef uint64_t XTime;
#define COUNTS_PER_SECOND 1000000U / 1U
static XTime clock_ticks;
static uint32_t update_cost, http_cost;
static uint32_t last_http_budget;
static unsigned http_calls, outer_http_calls, refresh_calls;
static uint8_t force_refresh, lose_safe_after_http;
enum { HTTP_OWNER_NONE, HTTP_OWNER_NET, HTTP_OWNER_DOWNLOAD, HTTP_OWNER_UPDATE, HTTP_OWNER_COGS };
static uint8_t http_owner;
static uint8_t http_service_getowner(void) { return http_owner; }
static void http_service_poll(void) { ++outer_http_calls; }
static unsigned ready_after_polls;
static void XTime_GetTime(XTime *now) { *now=clock_ticks; }
static void compositor_request_full_refresh(void) { ++refresh_calls;force_refresh=1; }
static uint8_t compositor_full_refresh_active(void) { return force_refresh; }
static uint8_t g_online_update_approved_kind = ONLINE_UPDATE_KIND_COUNT;
static uint8_t g_online_update_gs_approved;
static XTime g_online_update_network_probe_after;
static XTime g_online_update_queue_deadline;
static config_menu_t *g_config_menu_state;
static uint8_t g_golden_boot_update_request, g_firmware_switch_active, g_firmware_switch_fault;
static uint8_t g_golden_boot_update_gs;
static uint8_t g_usb0_sd_handover_pending, g_shared_sd_active;
static uint32_t g_firmware_switch_request;
static online_update_snapshot_t live;
static uint8_t initial_menu, service_active, poll_allowed, poll_busy, disconnected;
static uint8_t boot_start, boot_handoff, http_busy, screenshot_busy, printer_busy;
static uint8_t sdd_busy, usb_remote, ftp_remote;
static uint32_t ssc_pending;
static int service_result;
static uint8_t check_pending, link_up, ip_assigned;
static uint8_t cogs_open, cogs_active, cogs_allowed, transport_active;
static unsigned cogs_polls;
static unsigned check_calls, start_calls, cancel_calls, poll_calls, finish_calls;
static uint8_t started_kind;
static const char *ready_path;
static XTime g_ethernet_dhcp_started;
static unsigned nic_reads,nic_tests,nic_writes,dhcp_starts,dhcp_polls,dhcp_cancels,timing_logs;
static unsigned writes_at_dhcp_start;
static int dhcp_result, nic_error;
static uint32_t g_card_slot_enable_mask,g_card_slot_effective_mask,slot_register,filter_seen;
static uint8_t onee_isolated,filter_hold;
static uint8_t control_onee_isolated(void) { return onee_isolated; }
static uint8_t g_slot5_processor = CONFIG_SLOT5_PROCESSOR_Z80;
static uint8_t legacy_host, machine_id, gs_reboot_ready;
static uint32_t gs_slots, gs_profile;
static uint8_t control_iigs_reboot_ready(void) { return gs_reboot_ready; }
static uint8_t boot_menu_service_initial_menu_active(void) { return initial_menu; }
static uint8_t boot_menu_service_host_bus_master_allowed(void) { return legacy_host; }
static uint8_t boot_menu_service_machine_id(void) { return machine_id; }
static uint32_t boot_menu_service_iigs_slot_map(void) { return gs_slots; }
static uint8_t boot_menu_service_slot_io_allowed(uint8_t slot)
{ return legacy_host || ((gs_slots >> CARD_CTRL_IIGS_SLOT_IO_SHIFT) & (1U << slot)); }
static uint8_t boot_menu_service_slot_rom_allowed(uint8_t slot)
{ return legacy_host || ((gs_slots >> CARD_CTRL_IIGS_SLOT_ROM_SHIFT) & (1U << slot)); }
static void control_apply_slot5_service(uint8_t enable) { (void)enable;assert(0); }
static void vtw_service_set_disk2_config_enabled(uint8_t enable) { (void)enable;assert(0); }
static uint32_t http_service_filter_slot_mask(uint32_t mask) {
    filter_seen=mask;return filter_hold?mask&~(1U<<1):mask;
}
static void write_register(uint32_t address,uint32_t value) {
    assert(address==CARD_CTRL_SLOT_ENABLE_REG);slot_register=value;
}
#define REG_WRITE(address,value) write_register(address,value)
static uint8_t config_menu_onee_fixed_bindings_active(const config_menu_t *menu) { (void)menu;return 0; }
int uthernet2_read_network_config(uthernet2_network_config_t *config) { (void)config;++nic_reads;return 0; }
int uthernet2_write_network_config(const uthernet2_network_config_t *config) { (void)config;++nic_writes;return 0; }
int uthernet2_test(uthernet2_test_result_t *result) {
    memset(result,0,sizeof(*result));
    result->link_up=link_up;
    result->config.ip[0]=ip_assigned?192U:0U;
    ++nic_tests;
    return nic_error;
}
int uthernet2_dhcp_start(const uint8_t mac[UTHERNET2_MAC_LEN],const uthernet2_network_config_t *initial,char *detail,size_t size) {
    if (initial) ++nic_writes;
    writes_at_dhcp_start = nic_writes;
    (void)mac;(void)detail;(void)size;++dhcp_starts;return 0;
}
int uthernet2_dhcp_poll(uthernet2_network_config_t *config,char *detail,size_t size) {
    (void)detail;(void)size;
    if (dhcp_result>0) {
        memset(config,0,sizeof(*config));
        config->ip[0]=192U;
    }
    ++dhcp_polls;
    return dhcp_result;
}
void uthernet2_dhcp_cancel(void) { ++dhcp_cancels; }
static void boot_timing_log(const char *text,XTime started) { (void)text;(void)started;++timing_logs; }

static uint8_t menu_platform_get_golden_boot_update_allowed(void *ctx);
static void http_service_poll_budget(uint32_t max_us) {
    assert(max_us && max_us<=2000);last_http_budget=max_us;
    ++http_calls;clock_ticks+=http_cost<max_us?http_cost:max_us;
    if(lose_safe_after_http) boot_handoff=1;
}
uint8_t config_menu_is_active(const config_menu_t *menu) { return menu->active; }
uint8_t config_menu_cogs_active(const config_menu_t *menu) { (void)menu; return cogs_open; }
static int cogs_service_active(void) { return cogs_active; }
static uint8_t net_image_active;
static int net_service_image_active(void) { return net_image_active; }
static uint8_t onewww_busy(void) { return 0U; }
static void cogs_service_poll(uint8_t safe) { ++cogs_polls; cogs_allowed=safe; }
static int http_service_active(void) { return transport_active; }
static uint8_t vtw_service_boot_start_pending(void) { return boot_start; }
static uint8_t vtw_service_boot_handoff_pending(void) { return boot_handoff; }
static uint8_t http_download_active(void) { return http_busy; }
static uint8_t screenshot_service_busy(void) { return screenshot_busy; }
static uint8_t printer_service_job_active(void) { return printer_busy; }
static uint8_t usb_sdd_service_active(void) { return sdd_busy; }
uint8_t config_menu_usb0_sd_remote_active(const config_menu_t *menu) { (void)menu; return usb_remote; }
uint8_t config_menu_ethernet_ftp_sd_remote_active(const config_menu_t *menu) { (void)menu; return ftp_remote; }
static uint32_t read_register(uint32_t address)
{
    if (address == CARD_CTRL_IIGS_PROFILE_REG) return gs_profile;
    assert(address == CARD_CTRL_SSC_STATUS_REG);
    return ssc_pending;
}
#define REG_READ(address) read_register(address)
static void online_update_status(online_update_snapshot_t *status) {
    *status = live;
    status->check_wait = check_pending;
}
static void online_update_set_check_wait(uint8_t wait) {
    check_pending=wait;
    if (wait) live.check_timeout=0;
}
static void online_update_expire_check(void) {
    assert(check_pending && !service_active);
    live.check_timeout=check_pending;
    check_pending=0;
}
static uint8_t online_update_check_wait(void) { return check_pending; }
static int online_update_start(uint8_t kind) { ++start_calls; started_kind = kind; return service_result; }
static void online_update_cancel(void) { ++cancel_calls; check_pending=0; }
static uint8_t online_update_active(void) { return service_active; }
static const char *online_update_ready_path(void) { return ready_path; }
static void online_update_poll(uint8_t safe, uint8_t busy)
{
    ++poll_calls; poll_allowed = safe; poll_busy = busy;
    if (check_pending == ONLINE_UPDATE_WAIT_QUEUED && safe && !busy && !service_active) {
        check_pending=0;
        ++check_calls;
    }
    clock_ticks+=update_cost;
    if(ready_after_polls && poll_calls>=ready_after_polls) {
        live.state=ONLINE_UPDATE_READY;service_active=0;
    }
    if (disconnected) { live.state = ONLINE_UPDATE_FAILED; live.result = -9984; }
}
void config_menu_set_status(config_menu_t *menu, uint8_t warning, const char *text)
{
    menu->status_warning = warning;
    snprintf(menu->status, sizeof(menu->status), "%s", text);
    if (warning) ++finish_calls;
}
void config_menu_refresh_golden_boot(config_menu_t *menu)
{ menu->golden_boot_update_allowed = menu_platform_get_golden_boot_update_allowed(NULL); }
uint8_t config_menu_save_settings(config_menu_t *menu) { (void)menu; return 1; }
static void config_menu_ethernet_set_status_ip(config_menu_t *menu,const char *prefix,
                                             uint8_t warning,const uthernet2_network_config_t *config)
{
    (void)config;
    config_menu_set_status(menu,warning,prefix);
}

/* PRODUCTION_FUNCTIONS */

static void reset(config_menu_t *menu, ui_state_t *ui)
{
    memset(menu, 0, sizeof(*menu)); memset(ui, 0, sizeof(*ui)); memset(&live, 0, sizeof(live));
    menu->active = initial_menu = legacy_host = 1;
    machine_id = 2U;
    gs_slots = gs_profile = outer_http_calls = 0;
    gs_reboot_ready = g_online_update_gs_approved = g_shared_sd_active = 0;
    menu->ethernet_slot1_enabled=1;
    g_config_menu_state=menu;
    g_online_update_network_probe_after=0;
    g_online_update_queue_deadline=0;
    check_pending=0;
    cogs_open=cogs_active=cogs_allowed=transport_active=g_usb0_sd_handover_pending=0U;
    cogs_polls=0U;
    link_up=ip_assigned=1;
    live.state = ONLINE_UPDATE_AVAILABLE; live.available_mask = (1U << ONLINE_UPDATE_KIND_COUNT) - 1U;
    g_online_update_approved_kind = ONLINE_UPDATE_KIND_COUNT;
    g_golden_boot_update_request = g_golden_boot_update_gs = g_firmware_switch_active = g_firmware_switch_fault = 0;
    g_firmware_switch_request = MB_PRODUCT_NONE;
    service_active = poll_allowed = poll_busy = disconnected = 0;
    boot_start = boot_handoff = http_busy = screenshot_busy = printer_busy = 0;
    sdd_busy = usb_remote = ftp_remote = 0; ssc_pending = 0;
    service_result = 0; check_calls = start_calls = cancel_calls = poll_calls = finish_calls = 0;
    ready_path = "0:/FIRMWARE.BIN";
    menu->platform.get_online_update_status = menu_platform_get_online_update_status;
    menu->platform.get_online_update_check_allowed = menu_platform_get_online_update_check_allowed;
    menu->platform.request_golden_boot_update = menu_platform_request_golden_boot_update;
    menu->platform.request_online_update_check=menu_platform_request_online_update_check;
    menu->platform.cancel_online_update=menu_platform_cancel_online_update;
    menu->platform.set_slot_enabled=control_set_slot_enabled;
    menu->platform.ethernet_write_config=menu_platform_ethernet_write_config;
    menu->platform.ethernet_dhcp_start=menu_platform_ethernet_dhcp_start;
    menu->platform.ethernet_dhcp_poll=menu_platform_ethernet_dhcp_poll;
    menu->platform.ethernet_dhcp_cancel=menu_platform_ethernet_dhcp_cancel;
    (void)ui_transfer_composite_due(ui,menu); /* reset the private pacing state in inactive mode */
    clock_ticks=update_cost=http_cost=http_calls=refresh_calls=force_refresh=lose_safe_after_http=ready_after_polls=0;
    last_http_budget=0;
    http_owner=HTTP_OWNER_UPDATE;
    g_ethernet_dhcp_started=0;
    dhcp_result=nic_error=0;
    nic_reads=nic_tests=nic_writes=dhcp_starts=dhcp_polls=dhcp_cancels=timing_logs=0;
    g_card_slot_enable_mask=g_card_slot_effective_mask=slot_register=filter_seen=0;
    g_card_slot_enable_mask=g_card_slot_effective_mask=1U<<1;
    onee_isolated=filter_hold=0;
}
static void no_install(void)
{
    assert(g_firmware_switch_request == MB_PRODUCT_NONE && !g_golden_boot_update_request);
}
static void ready(uint8_t kind)
{
    live.state = ONLINE_UPDATE_READY; live.kind = kind;
    ready_path = kind == ONLINE_UPDATE_BOOT ? "0:/BOOT.BIN" :
        kind == ONLINE_UPDATE_MULTITINI ? "0:/FIRMWARE-MULTITINI.BIN" : "0:/FIRMWARE.BIN";
}

static void select_iigs(unsigned external)
{
    const uint32_t slots = (1U << 7) | (external ? 1U << 1 : 0U);
    machine_id = 4U;
    legacy_host = 0;
    gs_profile = CARD_CTRL_IIGS_CONFIRMED_BIT;
    gs_slots = CARD_CTRL_IIGS_SLOT_MAP_VALID_BIT |
        (slots << CARD_CTRL_IIGS_SLOT_IO_SHIFT) | (slots << CARD_CTRL_IIGS_SLOT_ROM_SHIFT);
    card_control_apply_slot_policy();
    assert(!!(g_card_slot_effective_mask & (1U << 1)) == !!external);
    assert(!control_legacy_update_allowed());
}

static void check_iigs_discovery(config_menu_t *menu, ui_state_t *ui)
{
    for (unsigned external = 0; external < 2; ++external) {
        reset(menu,ui);
        select_iigs(external);
        http_owner = HTTP_OWNER_NONE;
        config_menu_online_update_check(menu);
        assert(!menu->status_warning && strstr(menu->status,"UPDATE CHECK QUEUED"));
        assert(check_pending == ONLINE_UPDATE_WAIT_QUEUED && !nic_tests);
        control_service_online_update(ui,menu);
        assert(check_calls == 1 && nic_tests == 1 && !check_pending);
        assert(!control_online_update_allowed(menu));
        // The UI still shows the last result when the service starts work.
        live.state = ONLINE_UPDATE_CHECKING;
        service_active = 1;
        http_owner = HTTP_OWNER_UPDATE;
        filter_hold = 1;
        card_control_apply_slot_policy();
        assert(!(slot_register & (1U << 1)) && (g_card_slot_enable_mask & (1U << 1)));
        poll_transport(*menu);
        control_service_online_update(ui,menu);
        assert(outer_http_calls == 1 && poll_allowed && http_calls && !start_calls);
        assert(!!(g_card_slot_effective_mask & (1U << 1)) == !!external);
        no_install();

        // Losing initial ROM ownership must stop even a mapped NIC.
        initial_menu = 0;
        http_calls = poll_calls = 0;
        control_service_online_update(ui,menu);
        assert(poll_calls == 1 && !poll_allowed && !http_calls);
        no_install();
        service_active = 0;
        menu->online_update.state = live.state = ONLINE_UPDATE_CANCELLED;
        menu->online_update.check_wait = check_pending = ONLINE_UPDATE_WAIT_QUEUED;
        config_menu_online_update_check(menu);
        assert(menu->status_warning && strstr(menu->status,"INITIAL BOOT MENU"));
        assert(check_pending && !cancel_calls && check_calls == 1 && nic_tests == 1);
    }
    puts("PASS IIgs initial menu checks releases with slot 1 internal or external and stops at handoff");

    // The boot queue can outlive a disconnected cable. Defer until
    // the menu owns the NIC, then resume on link without another Enter.
    reset(menu,ui);
    select_iigs(0);
    http_owner = HTTP_OWNER_NONE;
    online_update_set_check_wait(ONLINE_UPDATE_WAIT_QUEUED);
    menu->active = 0;
    control_service_online_update(ui,menu);
    menu->active = 1;
    boot_handoff = 1;
    control_service_online_update(ui,menu);
    boot_handoff = 0;
    cogs_open = cogs_active = 1;
    control_service_online_update(ui,menu);
    control_service_cogs(menu);
    assert(!cogs_allowed && !check_calls && !nic_tests);
    cogs_open = cogs_active = 0;
    link_up = 0;
    control_service_online_update(ui,menu);
    assert(check_pending == ONLINE_UPDATE_WAIT_LINK && !check_calls);
    link_up = 1;
    clock_ticks += 250000;
    control_service_online_update(ui,menu);
    assert(!check_pending && check_calls == 1);
    no_install();

    for (unsigned cause = 0; cause < 6; ++cause) {
        reset(menu,ui);
        select_iigs(cause < 4);
        http_owner = HTTP_OWNER_NONE;
        if (cause == 0) initial_menu = 0;
        if (cause == 1) machine_id = 0;
        if (cause == 2) gs_profile = 0;
        if (cause == 3) gs_slots = 0;
        if (cause == 4) menu->ethernet_slot1_enabled = 0;
        if (cause == 5) control_set_slot_enabled(NULL,1,0);
        assert(menu_platform_request_online_update_check(NULL) != 0 && !check_pending);
        online_update_set_check_wait(ONLINE_UPDATE_WAIT_QUEUED);
        control_service_online_update(ui,menu);
        assert(!check_calls && !nic_tests);
        online_update_set_check_wait(ONLINE_UPDATE_WAIT_NONE);
        service_active = 1;
        live.state = ONLINE_UPDATE_CHECKING;
        http_owner = HTTP_OWNER_UPDATE;
        control_service_online_update(ui,menu);
        assert(poll_calls && !poll_allowed && !http_calls);
        no_install();
    }
    puts("PASS IIgs rejects stale identity, invalid map, missing profile, handoff and disabled Ethernet");

    reset(menu,ui);
    select_iigs(0);
    for (uint8_t kind = 0; kind < ONLINE_UPDATE_KIND_COUNT; ++kind) {
        assert(menu_platform_request_online_update_download(NULL,kind) != 0 && !start_calls);
        ready(kind);
        assert(menu_platform_request_online_update_install(NULL,kind) != 0);
        no_install();
    }
    const uint8_t stages[] = {ONLINE_UPDATE_DOWNLOADING,ONLINE_UPDATE_VERIFYING};
    for (unsigned i = 0; i < sizeof(stages); ++i) {
        reset(menu,ui);
        assert(!menu_platform_request_online_update_download(NULL,ONLINE_UPDATE_FIRMWARE));
        assert(!g_online_update_gs_approved);
        select_iigs(1);
        gs_reboot_ready = 1;
        menu->online_update.state = ONLINE_UPDATE_CHECKING;
        service_active = 1;
        live.state = stages[i];
        control_service_online_update(ui,menu);
        assert(poll_calls == 1 && !poll_allowed && !http_calls);
        assert(g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
        no_install();
    }
    puts("PASS IIgs without reset can only check releases, and a legacy approval cannot carry over to IIgs");
}

static void begin_iigs_download(config_menu_t *menu, ui_state_t *ui, unsigned external, uint8_t kind)
{
    reset(menu,ui);
    select_iigs(external);
    gs_reboot_ready = 1;
    assert(control_gs_update_allowed());
    assert(!menu_platform_request_online_update_download(NULL,kind));
    assert(start_calls == 1 && started_kind == kind);
    assert(g_online_update_gs_approved && g_online_update_approved_kind == kind);
    ready(kind);
    live.state = ONLINE_UPDATE_DOWNLOADING;
    service_active = 1;
}

static void check_iigs_installs(config_menu_t *menu, ui_state_t *ui)
{
    const uint8_t targets[] = {ONLINE_UPDATE_FIRMWARE, ONLINE_UPDATE_MULTITINI, ONLINE_UPDATE_BOOT};
    for (unsigned external = 0; external < 2; ++external) {
        for (unsigned i = 0; i < sizeof(targets); ++i) {
            const uint8_t kind = targets[i];
            const uint8_t other = targets[(i+1)%sizeof(targets)];
            begin_iigs_download(menu,ui,external,kind);
            filter_hold = 1;
            card_control_apply_slot_policy();
            assert(!(slot_register & (1U << 1)));
            poll_transport(*menu);
            control_service_online_update(ui,menu);
            assert(outer_http_calls == 1 && poll_allowed && !poll_busy && http_calls);
            no_install();
            live.state = ONLINE_UPDATE_VERIFYING;
            control_service_online_update(ui,menu);
            assert(poll_allowed && g_online_update_gs_approved && g_online_update_approved_kind == kind);
            no_install();
            // READY can arrive during the pump or before the next poll.
            if (external) {
                ready_after_polls = poll_calls + 2;
            } else {
                service_active = 0;
                ready(kind);
            }
            control_service_online_update(ui,menu);
            assert(poll_allowed && menu->online_update_install_pending);
            if (external) assert(poll_calls == ready_after_polls);
            assert(!g_online_update_gs_approved && g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
            assert(g_golden_boot_update_request == (kind == ONLINE_UPDATE_BOOT));
            assert(g_golden_boot_update_gs == (kind == ONLINE_UPDATE_BOOT));
            assert(g_firmware_switch_request == (kind == ONLINE_UPDATE_BOOT ?
                MB_PRODUCT_NONE : CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE));

            // Retry a verified file after the NIC has been switched off.
            reset(menu,ui);
            select_iigs(external);
            gs_reboot_ready = 1;
            ready(kind);
            menu->ethernet_slot1_enabled = 0;
            control_set_slot_enabled(NULL,1,0);
            control_service_online_update(ui,menu);
            no_install();
            assert(menu_platform_request_online_update_download(NULL,kind) != 0 && !start_calls);
            assert(menu_platform_request_online_update_install(NULL,other) != 0);
            live.state = ONLINE_UPDATE_VERIFYING;
            assert(menu_platform_request_online_update_install(NULL,kind) != 0);
            ready(other);
            live.kind = kind;  // Status and path name different products.
            assert(menu_platform_request_online_update_install(NULL,kind) != 0);
            no_install();
            ready(kind);
            assert(!menu_platform_request_online_update_install(NULL,kind));
            assert(g_golden_boot_update_request == (kind == ONLINE_UPDATE_BOOT));
            assert(g_golden_boot_update_gs == (kind == ONLINE_UPDATE_BOOT));
            assert(g_firmware_switch_request == (kind == ONLINE_UPDATE_BOOT ?
                MB_PRODUCT_NONE : CONFIG_MENU_FIRMWARE_TARGET_GS_UPDATE));
        }
    }
    puts("PASS IIgs firmware and Golden queue distinct installers after verification, including offline retry with either slot 1 map");

    reset(menu,ui);
    select_iigs(1);
    menu->golden_boot_file_present = 1;
    config_menu_start_golden_boot_update(menu);
    assert(!menu->golden_boot_update_allowed && menu->status_warning && !menu->golden_boot_update_confirm);
    assert(menu_platform_request_golden_boot_update(NULL) != 0);
    gs_reboot_ready = 1;
    menu->ethernet_slot1_enabled = 0;
    config_menu_start_golden_boot_update(menu);
    assert(menu->golden_boot_update_allowed && menu->golden_boot_update_confirm);
    assert(!menu_platform_request_golden_boot_update(NULL) && g_golden_boot_update_gs);
    reset(menu,ui);
    select_iigs(1);
    gs_reboot_ready = 1;
    const uint8_t rejected[] = {ONLINE_UPDATE_KIND_COUNT, UINT8_MAX};
    for (unsigned i = 0; i < sizeof(rejected); ++i) {
        ready(rejected[i]);
        assert(menu_platform_request_online_update_download(NULL,rejected[i]) != 0 && !start_calls);
        assert(menu_platform_request_online_update_install(NULL,rejected[i]) != 0);
        no_install();
    }
    service_result = -1;
    assert(menu_platform_request_online_update_download(NULL,ONLINE_UPDATE_FIRMWARE) != 0 && start_calls == 1);
    assert(!g_online_update_gs_approved && g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
    puts("PASS local Golden needs RESET but no Ethernet; unknown targets and failed starts stay blocked");
}

static void check_iigs_revocation(config_menu_t *menu, ui_state_t *ui)
{
    for (unsigned test = 0; test < 26; ++test) {
        unsigned cause = test % 13;
        uint8_t kind = test < 13 ? ONLINE_UPDATE_MULTITINI : ONLINE_UPDATE_BOOT;
        begin_iigs_download(menu,ui,1,kind);
        live.state = ONLINE_UPDATE_VERIFYING;
        switch (cause) {
        case 0: gs_reboot_ready = 0; break;
        case 1: initial_menu = 0; break;
        case 2: machine_id = 0; break;
        case 3: gs_profile = 0; break;
        case 4: gs_slots = 0; break;
        case 5: menu->active = 0; break;
        case 6: boot_start = 1; break;
        case 7: boot_handoff = 1; break;
        case 8: g_shared_sd_active = 1; break;
        case 9: g_usb0_sd_handover_pending = 1; break;
        case 10: menu->usb_save_failed = 1; break;
        case 11: usb_remote = 1; break;
        case 12: ftp_remote = 1; break;
        }
        control_service_online_update(ui,menu);
        assert(!poll_allowed && !http_calls && !g_online_update_gs_approved);
        assert(g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
        service_active = 0;
        ready(kind);
        assert(menu_platform_request_online_update_install(NULL,live.kind) != 0);
        assert(menu_platform_request_online_update_download(NULL,live.kind) != 0 && start_calls == 1);
        no_install();
    }
    puts("PASS IIgs reset, menu, mapping, handoff and SD conflicts revoke approval and block staged retries");

    for (unsigned cause = 0; cause < 9; ++cause) {
        begin_iigs_download(menu,ui,0,ONLINE_UPDATE_FIRMWARE);
        menu->online_update = live;  // The displayed progress can lag the service.
        switch (cause) {
        case 0: live.kind = ONLINE_UPDATE_MULTITINI; break;
        case 1: live.kind = ONLINE_UPDATE_BOOT; break;
        case 2: live.kind = UINT8_MAX; break;
        case 3: live.state = ONLINE_UPDATE_AVAILABLE; break;
        case 4: live.state = UINT8_MAX; break;
        case 5: menu_platform_cancel_online_update(NULL); break;
        case 6: gs_reboot_ready = 0; break;
        case 7: live.state = ONLINE_UPDATE_CHECKING; break;
        case 8: onee_isolated = 1; break;
        }
        control_service_online_update(ui,menu);
        assert(!poll_allowed && !http_calls && !g_online_update_gs_approved);
        assert(g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
        onee_isolated = 0;
        gs_reboot_ready = 1;
        service_active = 0;
        ready(ONLINE_UPDATE_FIRMWARE);
        control_service_online_update(ui,menu);
        assert(!menu->online_update_install_pending);
        no_install();
    }
    puts("PASS IIgs ignores stale UI status and late READY after mismatched product, invalid state, cancellation, isolation or lost reset");
}

static void check_queue_timeout(config_menu_t *menu, ui_state_t *ui)
{
    /* Waiting for a service or a network probe must spend the same budget
     * as link, IP and DHCP waits, even if the reason changes. */
    for (unsigned cause=0;cause<8;++cause) {
        reset(menu,ui);
        http_owner=HTTP_OWNER_NONE;
        if (cause==0) http_owner=HTTP_OWNER_NET;
        if (cause==1) nic_error=-1;
        if (cause==2) usb_remote=1;
        if (cause==3) ftp_remote=1;
        if (cause==4) ssc_pending=1;
        if (cause==5) link_up=0;
        if (cause==6) ip_assigned=0;
        if (cause==7) menu->ethernet_dhcp_pending=1;
        clock_ticks=5000000000ULL;
        config_menu_online_update_check(menu);
        control_service_online_update(ui,menu);
        clock_ticks+=29999999;
        control_service_online_update(ui,menu);
        assert(check_pending && !check_calls && !menu->online_update.check_timeout);
        if (cause==1) assert(nic_tests==2);
        if (cause==2 || cause==3) {
            assert(menu_platform_request_online_update_download(NULL,ONLINE_UPDATE_FIRMWARE)!=0);
            assert(!nic_tests && !start_calls);
        }
        if (cause==5) assert(strstr(menu->status,"ETHERNET LINK"));
        if (cause==6) assert(strstr(menu->status,"IP ADDRESS"));
        clock_ticks++;
        const unsigned seq=ui->input_seq;
        control_service_online_update(ui,menu);
        assert(!check_pending && !check_calls && menu->online_update.check_timeout);
        assert(menu->status_warning && strstr(menu->status,"TIMED OUT") && ui->input_seq>seq);
        assert(!cancel_calls && !dhcp_cancels && !start_calls);
        assert(menu->online_update.state==ONLINE_UPDATE_AVAILABLE && menu->online_update.available_mask);
        http_owner=HTTP_OWNER_NONE;
        usb_remote=ftp_remote=nic_error=ssc_pending=menu->ethernet_dhcp_pending=0;
        link_up=ip_assigned=1;
        clock_ticks+=1000000;
        config_menu_set_status(menu,0,"OTHER ACTION");
        control_service_online_update(ui,menu);
        assert(!check_calls && !strcmp(menu->status,"OTHER ACTION"));
        config_menu_online_update_check(menu);
        assert(check_pending && !menu->online_update.check_timeout);
        control_service_online_update(ui,menu);
        assert(check_calls==1 && !check_pending);
        live.state=ONLINE_UPDATE_CHECKING;
        service_active=1;
        clock_ticks+=91000000;
        control_service_online_update(ui,menu);
        assert(!menu->online_update.check_timeout && strstr(menu->status,"CHECKING GITHUB"));
        no_install();
    }
    reset(menu,ui);
    http_owner=HTTP_OWNER_NONE;
    menu->active=0;
    online_update_set_check_wait(ONLINE_UPDATE_WAIT_QUEUED);
    control_service_online_update(ui,menu);
    clock_ticks+=100000000;
    menu->active=1;
    menu->ethernet_slot1_enabled=0;
    control_service_online_update(ui,menu);
    clock_ticks+=100000000;
    menu->ethernet_slot1_enabled=1;
    link_up=0;
    control_service_online_update(ui,menu);
    assert(check_pending==ONLINE_UPDATE_WAIT_LINK);
    clock_ticks+=89999999;
    link_up=1;
    ip_assigned=0;
    control_service_online_update(ui,menu);
    assert(check_pending==ONLINE_UPDATE_WAIT_IP);
    clock_ticks++;
    control_service_online_update(ui,menu);
    assert(!check_pending && !check_calls && menu->online_update.check_timeout==ONLINE_UPDATE_WAIT_IP);
    puts("PASS automatic and manual queue deadlines, wait transitions, late release, retry and active check");
}

int main(void)
{
    config_menu_t menu;
    ui_state_t ui;
    check_iigs_discovery(&menu,&ui);
    check_iigs_installs(&menu,&ui);
    check_iigs_revocation(&menu,&ui);
    check_queue_timeout(&menu,&ui);
    reset(&menu, &ui);
    sdd_busy=1;
    http_owner=HTTP_OWNER_NONE;
    assert(menu_platform_request_online_update_check(NULL) == 0 && !check_calls && check_pending);
    control_service_online_update(&ui,&menu);
    assert(check_calls==1 && !check_pending && nic_tests==1);
    initial_menu = 0;
    assert(menu_platform_request_online_update_check(NULL) != 0 && check_calls == 1);
    assert(menu_platform_request_online_update_download(NULL, ONLINE_UPDATE_BOOT) != 0 && !start_calls);
    initial_menu = 1;
    assert(menu_platform_request_online_update_download(NULL, ONLINE_UPDATE_KIND_COUNT) != 0 && !start_calls);
    service_result = -1;
    assert(menu_platform_request_online_update_download(NULL, ONLINE_UPDATE_FIRMWARE) != 0 && start_calls == 1);
    assert(g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
    puts("PASS queued check/download callbacks reject unsafe, invalid and failed starts without approval");

    reset(&menu,&ui);
    menu.ethernet_slot1_enabled=0;
    online_update_set_check_wait(ONLINE_UPDATE_WAIT_QUEUED);
    assert(menu_platform_request_online_update_check(NULL)!=0);
    assert(menu_platform_request_online_update_download(NULL,ONLINE_UPDATE_FIRMWARE)!=0);
    control_service_online_update(&ui,&menu);
    assert(check_pending && !check_calls && !nic_tests && !start_calls);
    menu.ethernet_slot1_enabled=1;
    menu.ethernet_config_enabled=1;
    menu.ethernet_address_mode=CONFIG_MENU_ETHERNET_ADDRESS_DHCP;
    menu.ethernet_dhcp_pending=1;
    assert(!menu_platform_request_online_update_check(NULL));
    control_service_online_update(&ui,&menu);
    assert(check_pending && !check_calls && !nic_tests);
    menu.ethernet_dhcp_pending=0;
    /* A foreign HTTP owner still has the NIC. */
    control_service_online_update(&ui,&menu);
    assert(check_pending && !check_calls && !nic_tests && !dhcp_starts);
    http_owner=HTTP_OWNER_NONE;
    link_up=0;
    control_service_online_update(&ui,&menu);
    assert(check_pending == ONLINE_UPDATE_WAIT_LINK && !check_calls && nic_tests==1);
    assert(menu_platform_request_online_update_download(NULL,ONLINE_UPDATE_FIRMWARE)!=0);
    assert(!start_calls && nic_tests==2);
    config_menu_online_update_check(&menu); /* Enter cancels while unplugged. */
    assert(!check_pending && cancel_calls==1);
    clock_ticks+=250000;
    link_up=1;
    control_service_online_update(&ui,&menu);
    assert(!check_calls && !dhcp_starts);

    reset(&menu,&ui);http_owner=HTTP_OWNER_NONE;
    ip_assigned=0;
    online_update_set_check_wait(ONLINE_UPDATE_WAIT_QUEUED);
    control_service_online_update(&ui,&menu);
    control_service_online_update(&ui,&menu);
    assert(check_pending && !check_calls && nic_tests==1);
    clock_ticks+=250000;
    link_up=0;ip_assigned=1;
    control_service_online_update(&ui,&menu);
    assert(check_pending && !check_calls && nic_tests==2);
    assert(menu_platform_request_online_update_download(NULL,ONLINE_UPDATE_FIRMWARE)!=0);
    assert(!start_calls && nic_tests==3);
    clock_ticks+=250000;
    link_up=1;
    control_service_online_update(&ui,&menu);
    assert(!check_pending && check_calls==1 && nic_tests==4 && !dhcp_starts);
    reset(&menu,&ui);
    menu.ethernet_slot1_enabled=0;
    service_active=1;
    control_service_online_update(&ui,&menu);
    assert(poll_calls==1 && !poll_allowed && !http_calls && !nic_tests);
    puts("PASS Ethernet OFF suppresses checks and cancels active work; current DHCP or live static IP and link release a coalesced check");

    reset(&menu,&ui);http_owner=HTTP_OWNER_NONE;
    config_menu_ethernet_toggle_slot(&menu);
    assert(!menu.ethernet_slot1_enabled && !check_pending);
    config_menu_online_update_check(&menu);
    assert(!check_pending && strstr(menu.status,"ENABLE ETHERNET"));
    menu.ethernet_config_enabled=1;
    menu.ethernet_address_mode=CONFIG_MENU_ETHERNET_ADDRESS_DHCP;
    menu.usb_owned=1;
    config_menu_ethernet_toggle_slot(&menu);
    assert(menu.ethernet_slot1_enabled && check_pending && !dhcp_starts && !nic_writes);
    config_menu_ethernet_toggle_slot(&menu);
    assert(!check_pending && !g_online_update_queue_deadline);
    menu.usb_owned=0;
    config_menu_ethernet_toggle_slot(&menu);
    assert(menu.ethernet_dhcp_pending && dhcp_starts==1 && writes_at_dhcp_start==1);
    link_up=0;
    dhcp_result=-1;
    config_menu_poll_ethernet(&menu);
    control_service_online_update(&ui,&menu);
    assert(check_pending == ONLINE_UPDATE_WAIT_LINK && !menu.ethernet_dhcp_pending);
    for (unsigned tick=0; tick<240; ++tick) {
        clock_ticks+=250000;
        control_service_online_update(&ui,&menu);
    }
    assert(dhcp_starts==1 && !check_calls);
    link_up=1; /* A stale nonzero chip IP must not release the update. */
    clock_ticks+=250000;
    control_service_online_update(&ui,&menu);
    assert(menu.ethernet_dhcp_pending && dhcp_starts==2 && writes_at_dhcp_start==2 && !check_calls);
    control_service_online_update(&ui,&menu);
    assert(dhcp_starts==2);
    dhcp_result=1;
    config_menu_poll_ethernet(&menu);
    clock_ticks+=250000;
    control_service_online_update(&ui,&menu);
    control_service_online_update(&ui,&menu);
    assert(menu.ethernet_dhcp_acquired && !menu.ethernet_dhcp_pending && check_calls==1);
    puts("PASS cable reconnected after boot DHCP timeout: one new lease and one update check");
    config_menu_ethernet_toggle_slot(&menu);
    assert(!menu.ethernet_dhcp_acquired);
    ready(ONLINE_UPDATE_FIRMWARE);
    assert(!menu_platform_request_online_update_install(NULL,ONLINE_UPDATE_FIRMWARE));

    reset(&menu,&ui);http_owner=HTTP_OWNER_NONE;
    menu.ethernet_config_enabled=1;
    menu.ethernet_address_mode=CONFIG_MENU_ETHERNET_ADDRESS_DHCP;
    config_menu_online_update_check(&menu);
    control_service_online_update(&ui,&menu);
    assert(dhcp_starts==1 && !check_calls);
    dhcp_result=-1;
    config_menu_poll_ethernet(&menu);
    for (unsigned tick=0; tick<8; ++tick) {
        clock_ticks+=250000;
        control_service_online_update(&ui,&menu);
    }
    assert(check_pending == ONLINE_UPDATE_WAIT_DHCP_RETRY && dhcp_starts==1 && !check_calls);
    clock_ticks+=27000000;
    config_menu_online_update_check(&menu); /* Enter retries a failed lease. */
    control_service_online_update(&ui,&menu);
    clock_ticks+=2000000; /* Past the first deadline. */
    control_service_online_update(&ui,&menu);
    assert(check_pending==ONLINE_UPDATE_WAIT_DHCP && !menu.online_update.check_timeout);
    assert(menu.ethernet_dhcp_pending && dhcp_starts==2);
    config_menu_online_update_check(&menu);
    dhcp_result=1;
    config_menu_poll_ethernet(&menu);
    clock_ticks+=31000000;
    control_service_online_update(&ui,&menu);
    assert(!check_pending && menu.ethernet_dhcp_acquired && !check_calls && cancel_calls==1);
    assert(!menu.online_update.check_timeout && strstr(menu.status,"CANCELLED"));
    puts("PASS failed DHCP waits for Retry, and cancelling a check during DHCP survives lease completion");

    reset(&menu,&ui);http_owner=HTTP_OWNER_NONE;
    assert(!menu.ethernet_config_enabled && config_menu_start_ethernet_dhcp(&menu,1));
    dhcp_result=1;
    config_menu_poll_ethernet(&menu);
    assert(dhcp_starts==1 && dhcp_polls==1 && !nic_writes && menu.ethernet_dhcp_acquired);
    puts("PASS runtime enable reapplies saved network settings only under existing ownership rules; DHCP failure, retry, and offline local install");

    for (uint8_t kind = 0; kind < ONLINE_UPDATE_KIND_COUNT; ++kind) {
        reset(&menu, &ui); ready(kind);
        control_service_online_update(&ui, &menu); no_install();
        assert(menu_platform_request_online_update_download(NULL, kind) == 0 && started_kind == kind);
        const uint8_t waiting[] = {ONLINE_UPDATE_DOWNLOADING, ONLINE_UPDATE_VERIFYING,
                                  ONLINE_UPDATE_CHECKING, ONLINE_UPDATE_AVAILABLE};
        for (unsigned i = 0; i < sizeof(waiting); ++i) {
            live.state = waiting[i]; control_service_online_update(&ui, &menu); no_install();
            assert(g_online_update_approved_kind == kind);
        }
        ready((uint8_t)((kind + 1U) % ONLINE_UPDATE_KIND_COUNT)); control_service_online_update(&ui, &menu); no_install();
        ready(kind); control_service_online_update(&ui, &menu);
        assert(menu.online_update_install_pending && g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
        assert(kind == ONLINE_UPDATE_BOOT ? g_golden_boot_update_request == 1 :
               g_firmware_switch_request == (kind == ONLINE_UPDATE_MULTITINI ?
                   CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER : MB_PRODUCT_APPLETINI));
        assert(ui.input_seq && poll_calls && poll_allowed && !poll_busy);
    }
    puts("PASS only approved matching READY queues the correct firmware/boot installer; no install while downloading/verifying");

    for (unsigned cause = 0; cause < 5; ++cause) {
        reset(&menu, &ui);
        assert(!menu_platform_request_online_update_download(NULL, ONLINE_UPDATE_FIRMWARE));
        ready(ONLINE_UPDATE_FIRMWARE);
        if (cause == 0) menu_platform_cancel_online_update(NULL);
        if (cause == 1) live.state = ONLINE_UPDATE_FAILED;
        if (cause == 2) live.state = ONLINE_UPDATE_CANCELLED;
        if (cause == 3) initial_menu = 0;
        if (cause == 4) disconnected = 1;
        control_service_online_update(&ui, &menu); no_install();
        assert(g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
        initial_menu = 1; disconnected = 0; ready(ONLINE_UPDATE_FIRMWARE);
        control_service_online_update(&ui, &menu); no_install();
    }
    puts("PASS cancel, failed verification/HTTP disconnect and safety loss revoke automatic install permanently");

    reset(&menu,&ui);
    sdd_busy=1;
    assert(!menu_platform_request_online_update_download(NULL,ONLINE_UPDATE_FIRMWARE));
    service_active=1;
    live.state=ONLINE_UPDATE_DOWNLOADING;
    control_service_online_update(&ui,&menu);
    assert(poll_allowed && !poll_busy && http_calls);
    service_active=0;
    ready(ONLINE_UPDATE_FIRMWARE);
    control_service_online_update(&ui,&menu);
    assert(menu.online_update_install_pending && g_firmware_switch_request==MB_PRODUCT_APPLETINI);
    puts("PASS SDD permits update checks, download and verified install request");

    for (unsigned cause = 0; cause < 10; ++cause) {
        reset(&menu, &ui);
        assert(!menu_platform_request_online_update_download(NULL, ONLINE_UPDATE_FIRMWARE));
        ready(ONLINE_UPDATE_FIRMWARE);
        if (cause == 0) http_busy = 1;
        if (cause == 1) screenshot_busy = 1;
        if (cause == 2) printer_busy = 1;
        if (cause == 3) g_usb0_sd_handover_pending = 1;
        if (cause == 4) menu.ethernet_dhcp_pending = 1;
        if (cause == 5) ssc_pending = CARD_CTRL_SSC_STATUS_COUNT_MASK;
        if (cause == 6) usb_remote = 1;
        if (cause == 7) ftp_remote = 1;
        if (cause == 8) g_shared_sd_active = 1;
        if (cause == 9) menu.usb_save_failed = 1;
        control_service_online_update(&ui, &menu); no_install();
        assert(poll_busy && g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
    }
    for (unsigned cause = 0; cause < 8; ++cause) {
        reset(&menu, &ui);
        assert(!menu_platform_request_online_update_download(NULL, ONLINE_UPDATE_FIRMWARE));
        ready(ONLINE_UPDATE_FIRMWARE);
        if (cause == 0) menu.active = 0;
        if (cause == 1) initial_menu = 0;
        if (cause == 2) g_firmware_switch_active = 1;
        if (cause == 3) g_firmware_switch_fault = 1;
        if (cause == 4) g_golden_boot_update_request = 1;
        if (cause == 5) g_firmware_switch_request = MB_PRODUCT_MULTITINI;
        if (cause == 6) boot_start = 1;
        if (cause == 7) boot_handoff = 1;
        control_service_online_update(&ui, &menu);
        assert(!poll_allowed && !menu.online_update_install_pending &&
               g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT);
        if (cause != 4 && cause != 5) no_install();
    }
    puts("PASS all 18 storage/service/boot/handoff conflicts revoke approval without starting installation");

    for (uint8_t kind = 0; kind < ONLINE_UPDATE_KIND_COUNT; ++kind) {
        for (unsigned cause = 0; cause < 10; ++cause) {
            reset(&menu, &ui); ready(kind);
            if (cause == 0) live.state = ONLINE_UPDATE_DOWNLOADING;
            if (cause == 1) live.kind = (uint8_t)((kind + 1U) % ONLINE_UPDATE_KIND_COUNT);
            if (cause == 2) ready_path = NULL;
            if (cause == 3) ready_path = "0:/downloads/FIRMWARE.BIN";
            if (cause == 4) initial_menu = 0;
            if (cause == 5) g_firmware_switch_request = MB_PRODUCT_MULTITINI;
            if (cause == 6) g_golden_boot_update_request = 1;
            if (cause == 7) g_firmware_switch_active = 1;
            if (cause == 8) g_firmware_switch_fault = 1;
            if (cause == 9) service_active = 1;
            assert(menu_platform_request_online_update_install(NULL, kind) != 0);
            if (cause != 5 && cause != 6) no_install();
        }
        reset(&menu, &ui); ready(kind);
        assert(!menu_platform_request_online_update_install(NULL, kind));
        assert(kind == ONLINE_UPDATE_BOOT ? g_golden_boot_update_request == 1 :
               g_firmware_switch_request == (kind == ONLINE_UPDATE_MULTITINI ?
                   CONFIG_MENU_FIRMWARE_TARGET_GOLDEN_UPDATER : MB_PRODUCT_APPLETINI));
    }
    puts("PASS staged retry requires exact verified root path, matching kind, idle owner and safe phase for all three installers");

    reset(&menu, &ui);
    assert(!menu_platform_request_online_update_download(NULL, ONLINE_UPDATE_FIRMWARE));
    ready(ONLINE_UPDATE_FIRMWARE); ready_path = "0:/wrong.bin";
    control_service_online_update(&ui, &menu); no_install();
    assert(g_online_update_approved_kind == ONLINE_UPDATE_KIND_COUNT && menu.status_warning &&
           strstr(menu.status, "INSTALL NOT AVAILABLE") && !menu.online_update_install_pending);
    puts("PASS late ready-path mismatch reports failure, clears approval and leaves the menu usable");
    reset(&menu,&ui);service_active=1;live.state=ONLINE_UPDATE_DOWNLOADING;
    update_cost=http_cost=10;control_service_online_update(&ui,&menu);
    assert(poll_calls==8 && http_calls==7 && clock_ticks==150);
    reset(&menu,&ui);service_active=1;live.state=ONLINE_UPDATE_DOWNLOADING;
    update_cost=http_cost=300;control_service_online_update(&ui,&menu);
    assert(poll_calls==4 && http_calls==3 && clock_ticks==2100);
    assert(last_http_budget==500);
    reset(&menu,&ui);service_active=1;update_cost=300;http_cost=2000;
    control_service_online_update(&ui,&menu);
    assert(poll_calls==1 && http_calls==1 && last_http_budget==1700 && clock_ticks==2000);
    for(unsigned conflict=0;conflict<2;++conflict) {
        reset(&menu,&ui);service_active=1;
        if(conflict) http_busy=1;else initial_menu=0;
        control_service_online_update(&ui,&menu);assert(poll_calls==1 && !http_calls);
    }
    reset(&menu,&ui);control_service_online_update(&ui,&menu);assert(poll_calls==1 && !http_calls);
    reset(&menu,&ui);service_active=1;http_owner=HTTP_OWNER_NET;
    control_service_online_update(&ui,&menu);assert(poll_calls==8 && !http_calls);
    reset(&menu,&ui);service_active=1;lose_safe_after_http=1;
    control_service_online_update(&ui,&menu);assert(poll_calls==2 && http_calls==1 && !poll_allowed);
    reset(&menu,&ui);service_active=1;live.kind=ONLINE_UPDATE_FIRMWARE;ready_after_polls=2;
    g_online_update_approved_kind=ONLINE_UPDATE_FIRMWARE;
    control_service_online_update(&ui,&menu);
    assert(poll_calls==2 && http_calls==1 && g_firmware_switch_request==MB_PRODUCT_APPLETINI);
    puts("PASS bounded foreground pump:8-pass cap,2ms cooperative budget, no foreign/unsafe/busy HTTP pumping, late handoff and immediate READY dispatch");

    reset(&menu,&ui);live.state=ONLINE_UPDATE_DOWNLOADING;
    assert(config_menu_poll_online_update(&menu));
    for(unsigned n=1;n<=100;++n) {
        live.received=n*512;live.total=4761708;live.elapsed_ms=n;live.bytes_per_second=n*1024;live.sd_writes=n/10;
        assert(!config_menu_poll_online_update(&menu));
        assert(menu.online_update.received==n*512 && menu.online_update.elapsed_ms==n);
    }
    strcpy(live.stage,"Image validation");assert(config_menu_poll_online_update(&menu));
    live.state=ONLINE_UPDATE_FAILED;assert(config_menu_poll_online_update(&menu));
    reset(&menu,&ui);service_active=1;unsigned paints=0;
    for(unsigned millisecond=0;millisecond<=1000;++millisecond) {
        clock_ticks=(XTime)millisecond*1000;
        paints+=ui_transfer_composite_due(&ui,&menu);force_refresh=0;
    }
    assert(paints==11); /* first paint, then ten 100ms intervals */
    clock_ticks+=1;++ui.input_seq;assert(ui_transfer_composite_due(&ui,&menu) && force_refresh);
    force_refresh=0;clock_ticks+=1;assert(!ui_transfer_composite_due(&ui,&menu));
    force_refresh=1;assert(ui_transfer_composite_due(&ui,&menu));force_refresh=0;
    ++ui.input_seq;live.state=ONLINE_UPDATE_FAILED;assert(ui_transfer_composite_due(&ui,&menu));force_refresh=0;
    service_active=0;assert(ui_transfer_composite_due(&ui,&menu) && force_refresh);
    force_refresh=0;assert(ui_transfer_composite_due(&ui,&menu));
    /* The CoGS browser, an Apple file download and a picture request use
     * the same 10 Hz limit. */
    for(unsigned source=0;source<3;++source) {
        reset(&menu,&ui);http_owner=source==1?HTTP_OWNER_DOWNLOAD:source==2?HTTP_OWNER_NET:HTTP_OWNER_NONE;
        cogs_open=cogs_active=(uint8_t)!source;net_image_active=source==2;paints=0;
        for(unsigned millisecond=0;millisecond<=1000;++millisecond) {
            clock_ticks=(XTime)millisecond*1000;
            paints+=ui_transfer_composite_due(&ui,&menu);force_refresh=0;
        }
        assert(paints==11);
        clock_ticks+=1;++ui.input_seq;assert(ui_transfer_composite_due(&ui,&menu) && force_refresh);
        force_refresh=0;clock_ticks+=1;assert(!ui_transfer_composite_due(&ui,&menu));
        /* The limit ends with the transfer, with one full repaint. */
        if(source) http_owner=HTTP_OWNER_NET; else cogs_active=0U;
        net_image_active=0;
        assert(ui_transfer_composite_due(&ui,&menu) && force_refresh);
        force_refresh=0;assert(ui_transfer_composite_due(&ui,&menu));
    }
    /* A CoGS transfer that lost its menu, or a page request, has no limit. */
    reset(&menu,&ui);cogs_active=1U;http_owner=HTTP_OWNER_NET;
    for(unsigned n=0;n<3;++n){clock_ticks+=1;assert(ui_transfer_composite_due(&ui,&menu));}
    http_owner=HTTP_OWNER_UPDATE;
    puts("PASS fresh progress snapshots without per-chunk invalidation;11 paints over1001 modeled1ms iterations, input/error/full-refresh/completion remain immediate");
    for(unsigned phase=0;phase<3;++phase) {
        reset(&menu,&ui);
        service_active=phase!=1;http_owner=phase!=0?HTTP_OWNER_UPDATE:HTTP_OWNER_NONE;
        g_ethernet_dhcp_started=123;
        char message[64]={0};uthernet2_test_result_t test={0};
        assert(menu_platform_ethernet_write_config(NULL,&menu.ethernet_config)!=0 && !nic_writes && !timing_logs);
        assert(menu_platform_ethernet_dhcp_start(NULL,NULL,menu.ethernet_config.mac,message,sizeof(message))!=0);
        assert(!dhcp_starts && strstr(message,"ONLINE UPDATE"));
        assert(menu_platform_ethernet_dhcp_start(NULL,NULL,menu.ethernet_config.mac,NULL,0)!=0);
        assert(menu_platform_ethernet_dhcp_poll(NULL,&menu.ethernet_config,message,sizeof(message))==0);
        assert(dhcp_polls==1 && g_ethernet_dhcp_started==123);
        menu_platform_ethernet_dhcp_cancel(NULL);assert(dhcp_cancels==1 && !g_ethernet_dhcp_started);
        assert(!menu_platform_ethernet_read_config(NULL,&menu.ethernet_config) && nic_reads==1);
        assert(!menu_platform_ethernet_test(NULL,&test) && nic_tests==1);
    }
    reset(&menu,&ui);http_owner=HTTP_OWNER_NONE;clock_ticks=123;
    char message[64]={0};
    assert(!menu_platform_ethernet_write_config(NULL,&menu.ethernet_config) && nic_writes==1 && timing_logs==1);
    assert(!menu_platform_ethernet_dhcp_start(NULL,NULL,menu.ethernet_config.mac,message,sizeof(message)) && dhcp_starts==1 && g_ethernet_dhcp_started==123);
    assert(!menu_platform_ethernet_dhcp_poll(NULL,&menu.ethernet_config,message,sizeof(message)) && dhcp_polls==1);
    menu_platform_ethernet_dhcp_cancel(NULL);assert(dhcp_cancels==1 && !g_ethernet_dhcp_started);
    const uint8_t blocked_states[]={ONLINE_UPDATE_CHECKING,ONLINE_UPDATE_DOWNLOADING,ONLINE_UPDATE_VERIFYING};
    menu.ethernet_slot1_enabled=1;
    for(unsigned n=0;n<sizeof(blocked_states);++n) {
        menu.online_update.state=blocked_states[n];
        assert(!config_menu_ethernet_card_access(&menu));
        assert(strstr(menu.status,"FINISH OR CANCEL ONLINE UPDATE"));
    }
    menu.online_update.state=ONLINE_UPDATE_IDLE;assert(config_menu_ethernet_card_access(&menu));
    onee_isolated=1;filter_hold=1;g_card_slot_enable_mask=CARD_CTRL_SLOT_ENABLE_REQUIRED_MASK|(1U<<1)|(1U<<5);
    card_control_apply_slot_policy();
    assert(g_card_slot_effective_mask==g_card_slot_enable_mask && filter_seen==g_card_slot_enable_mask);
    assert(slot_register==(g_card_slot_enable_mask&~(1U<<1)));
    filter_hold=0;card_control_apply_slot_policy();assert(slot_register==g_card_slot_enable_mask);
    puts("PASS all four mutating Ethernet callbacks defer during active UPDATE/restore ownership, read-only access remains, readable UI refusal and configured-vs-filtered slot policy preserved");

    reset(&menu,&ui);
    cogs_open=cogs_active=check_pending=1;
    http_owner=HTTP_OWNER_NONE;
    control_service_online_update(&ui,&menu);
    assert(!poll_allowed && !check_calls && check_pending);
    control_service_cogs(&menu);
    assert(cogs_polls==1U && cogs_allowed && nic_tests==1U);
    http_owner=HTTP_OWNER_COGS; transport_active=http_busy=1U;
    control_service_cogs(&menu);
    assert(cogs_polls==2U && cogs_allowed && nic_tests==1U);
    boot_start=1U;
    control_service_cogs(&menu);
    assert(cogs_polls==3U && !cogs_allowed);
    boot_start=0U; g_usb0_sd_handover_pending=1U;
    control_service_cogs(&menu);
    assert(cogs_polls==4U && !cogs_allowed);
    g_usb0_sd_handover_pending=0U; cogs_open=0U;
    control_service_cogs(&menu);
    assert(cogs_polls==5U && !cogs_allowed);
    cogs_open=1U; http_owner=HTTP_OWNER_NONE; transport_active=http_busy=0U; ip_assigned=0U;
    control_service_cogs(&menu);
    assert(cogs_polls==6U && !cogs_allowed);
    puts("PASS CoGS waits for network and storage, excludes update discovery, and cancels across menu close and boot takeover");
    puts("Online update main integration checks passed (native; service/flash mocked)");
    return 0;
}
