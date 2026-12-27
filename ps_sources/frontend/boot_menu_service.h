#ifndef BOOT_MENU_SERVICE_H
#define BOOT_MENU_SERVICE_H

#include <stdint.h>

#include "uart_control.h"

typedef enum {
    BOOT_MENU_EVENT_NONE = 0,
    BOOT_MENU_EVENT_OPEN,
    BOOT_MENU_EVENT_INPUT,
    BOOT_MENU_EVENT_CLOSE
} boot_menu_event_type_t;

typedef struct {
    boot_menu_event_type_t type;
    ui_input_t input;
    uint8_t raw_key;
} boot_menu_event_t;

typedef enum {
    BOOT_MENU_HANDOFF_SMARTPORT = 1,
    BOOT_MENU_HANDOFF_DISK2 = 2
} boot_menu_handoff_t;

typedef struct {
    uint32_t status_word;
    uint32_t timeout_ticks;
    uint32_t handoff_mode_word;
    uint32_t apple_status_byte;
} boot_menu_debug_snapshot_t;

void boot_menu_service_init(void);
void boot_menu_service_apply_video_rom_patch(void);
uint8_t boot_menu_service_is_apple_video_50hz(void);
void boot_menu_service_set_timeout_ticks(uint32_t ticks);
void boot_menu_service_set_handoff(boot_menu_handoff_t handoff);
void boot_menu_service_request_rom_close(void);
void boot_menu_service_debug_snapshot(boot_menu_debug_snapshot_t *snapshot);
boot_menu_event_t boot_menu_service_poll(void);
void boot_menu_service_apple_reset(void);
void boot_menu_service_refresh_machine_policy(void);

/* Check support before taking the bus. Rearm slot 7 only under RESET. */
uint8_t boot_menu_service_can_reboot(void);
uint8_t boot_menu_service_rearm(void);

/* Install the C8 startup hold before releasing RESET on each cold boot.
 * The physical IIe report waits for the applied aux
 * policy, then selects internal slot-3 ROM only when Appletini supplies RAM.
 * The armed argument and queries describe the separate saved-vTW takeover;
 * II/II+, IIgs, and an unidentified host keep their original ROM path. */
void boot_menu_service_install_vtw_boot_gate(uint8_t armed);
void boot_menu_service_set_gs_vtw(uint8_t enabled);
uint8_t boot_menu_service_gs_vtw_available(void);
/* BM_REG_GS_VTW[4:3]. The controller latches this at takeover. */
enum {
    GS_RAM_8MB = 1,
    GS_RAM_14MB = 2
};
void boot_menu_service_set_gs_options(uint8_t mode, uint8_t mirror, uint8_t divider);
uint8_t boot_menu_service_gs_ram_available(void);
/* Step down or up, or pass zero to toggle 2.8 MHz and the saved speed. */
const char *boot_menu_service_gs_speed_key(int8_t direction);
uint8_t boot_menu_service_gs_live_speed(void);
uint8_t boot_menu_service_gs_set_speed(uint8_t index);
uint8_t boot_menu_service_gs_set_mirror(uint8_t mirror);
void boot_menu_service_release_vtw_boot_gate(void);
uint8_t boot_menu_service_vtw_boot_gate_armed(void);
uint8_t boot_menu_service_vtw_boot_gate_waiting(void);
/* Keep slot 7 visible on the first accelerated scan, then restore the user's
 * target only after the PL echoes CORE_RUN. No saved setting is changed. */
void boot_menu_service_begin_vtw_boot_scan(void);
void boot_menu_service_end_vtw_boot_scan(void);

/* The boot ROM reports the host machine through the boot-menu command channel.
 * The service maps it to a CARD_MACHINE_MODE_* and programs the PL
 * interlock register. Raw ids: 0=none yet, 1=II/II+, 2=IIe,
 * 3=enhanced IIe, 4=IIgs, 5=IIc. */
uint8_t boot_menu_service_machine_id(void);
uint8_t boot_menu_service_machine_mode(void);
/* Host bus masters are allowed only after a II/II+ or IIe report. UNKNOWN,
 * IIgs, and conflicting reports fail closed. */
uint8_t boot_menu_service_host_bus_master_allowed(void);
/* The IIgs read probe alone: a B1 board in a confirmed IIgs. An A3 must
 * never master a IIgs bus, so this is false there whatever the host. */
uint8_t boot_menu_service_gs_probe_allowed(void);
/* Permissions for the physical host. The IIgs maps I/O and slot ROM
 * separately. Unknown hosts and invalid maps grant neither permission. */
uint8_t boot_menu_service_slot_io_allowed(uint8_t slot);
uint8_t boot_menu_service_slot_rom_allowed(uint8_t slot);
/* See CARD_CTRL_IIGS_SLOT_MAP_REG for the packed live map. */
uint32_t boot_menu_service_iigs_slot_map(void);
const char *boot_menu_service_machine_name(void);
uint8_t boot_menu_service_aux_card_present(void);
/* True once the boot menu has handed slot 7 off to a boot target (SmartPort
 * or Disk II). Until then, taking the bus for acceleration would leave slot 7
 * in boot-menu mode and force the //e ROM to re-run the boot menu on the vTW
 * core -- which misbehaves on a II+. Target-agnostic. */
uint8_t boot_menu_service_slot7_handed_off(void);
/* Live initial ROM menu/window only; close, timeout and pending handoff deny. */
uint8_t boot_menu_service_initial_menu_active(void);
/* mode == IIGS: force the strict policy for bench testing;
 * mode < 0: return to automatic policy. Other modes are refused. */
void boot_menu_service_force_machine_mode(int mode);
uint8_t boot_menu_service_machine_forced(void);

#endif
