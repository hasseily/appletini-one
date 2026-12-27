#include "boot_menu_service.h"

#include <stddef.h>

#include "boot_menu_rom_patch.h"
#include "boot_menu_vtw_start_rom.h"
#include "gs_vtw_slot_rom.h"
#include "vtw_speed.h"
#include "card_control_regs.h"
#include "onee_service.h"

#include "../lib/board_revision.h"
#include "../lib/common.h"
#include "../lib/uart.h"

#define BOOT_MENU_MMIO_BASE             0x40040000U
#define BOOT_MENU_REG_STATUS           (BOOT_MENU_MMIO_BASE + 0x00U)
#define BOOT_MENU_REG_CONTROL          (BOOT_MENU_MMIO_BASE + 0x04U)
#define BOOT_MENU_REG_TIMEOUT_TICKS    (BOOT_MENU_MMIO_BASE + 0x08U)
#define BOOT_MENU_REG_KEYDATA          (BOOT_MENU_MMIO_BASE + 0x0CU)
#define BOOT_MENU_REG_HANDOFF_MODE     (BOOT_MENU_MMIO_BASE + 0x10U)
#define BOOT_MENU_REG_APPLE_STATUS     (BOOT_MENU_MMIO_BASE + 0x14U)
#define BOOT_MENU_REG_APPLE_TIMING     (BOOT_MENU_MMIO_BASE + 0x18U)
#define BOOT_MENU_REG_C8_PATCH         (BOOT_MENU_MMIO_BASE + 0x1CU)
#define BOOT_MENU_REG_GS_VTW           (BOOT_MENU_MMIO_BASE + 0x20U)
#define BOOT_MENU_REG_REBOOT           (BOOT_MENU_MMIO_BASE + 0x24U)
#define BOOT_MENU_REBOOT_KEY           0x424F4F54UL
#define BOOT_MENU_GS_VTW_SIGNATURE     0x47000000UL
#define BOOT_MENU_GS_ENABLED           (1UL << 0)
#define BOOT_MENU_GS_BUSY              (1UL << 1)
#define BOOT_MENU_GS_AVAILABLE         (1UL << 2)
#define BOOT_MENU_GS_FAST_RAM          (1UL << 5)
#define BOOT_MENU_GS_PRIVATE_VIDEO     (1UL << 6)
#define BOOT_MENU_GS_OPTIONS           (BOOT_MENU_GS_ENABLED | (3UL << 3) | BOOT_MENU_GS_PRIVATE_VIDEO)
/* Read side of the C8 patch port. The boot ROM publishes the IIgs $C02D
 * slot-owner byte here; writes still patch the C8 ROM as before. */
#define BOOT_MENU_REG_IIGS_SLOT_CONFIG (BOOT_MENU_MMIO_BASE + 0x1CU)

#define BOOT_MENU_STATUS_MENU_REQUESTED    (1U << 2)
#define BOOT_MENU_STATUS_BOOT_ELIGIBLE     (1U << 0)
#define BOOT_MENU_STATUS_WINDOW_ACTIVE     (1U << 1)
#define BOOT_MENU_STATUS_TIMEOUT_EXPIRED   (1U << 4)
#define BOOT_MENU_HANDOFF_SLOT_MODE_MASK   (3U << 2)
#define BOOT_MENU_HANDOFF_PENDING          (1U << 5)
#define BOOT_MENU_STATUS_CLOSE_REQUESTED   (1U << 3)
#define BOOT_MENU_STATUS_MENU_ACTIVE_ACK   (1U << 5)
#define BOOT_MENU_STATUS_KEY_VALID         (1U << 6)

#define BOOT_MENU_CONTROL_SET_ACTIVE       (1U << 0)
#define BOOT_MENU_CONTROL_CLEAR_ACTIVE     (1U << 1)
#define BOOT_MENU_CONTROL_CLEAR_REQUEST    (1U << 2)
#define BOOT_MENU_CONTROL_CLEAR_CLOSE      (1U << 3)
#define BOOT_MENU_CONTROL_POP_KEY          (1U << 4)
#define BOOT_MENU_CONTROL_CLEAR_OVERFLOW   (1U << 5)
#define BOOT_MENU_CONTROL_REQUEST_ROM_CLOSE (1U << 7)

#define BOOT_MENU_APPLE_TIMING_VALID       (1U << 0)
#define BOOT_MENU_APPLE_TIMING_50HZ        (1U << 1)
#define BOOT_MENU_MACHINE_ID_FAULT          (1U << 9)
#define BOOT_MENU_IIGS_SLOT_CONFIG_FAULT    (1U << 10)

#define BOOT_MENU_DEFAULT_TIMEOUT_TICKS    399000000U
#define BOOT_MENU_POP_BUDGET               8U

static uint8_t g_boot_menu_open_reported = 0U;
static uint8_t g_vtw_boot_rom_installed;
static uint8_t g_gs_boot_rom_installed;
static uint32_t g_gs_options;
static uint8_t g_vtw_boot_gate_armed;
static uint8_t g_native_boot_policy_pending;
static uint8_t g_native_c3_select = 0xFFU;
static uint8_t g_boot_gate_control = 0xFFU;
static uint8_t g_vtw_boot_scan_override;
static boot_menu_handoff_t g_vtw_boot_saved_handoff;

static void machine_refresh_boot_rom_policy(void);

static void boot_menu_service_patch_c8_byte(uint16_t offset, uint8_t value)
{
    REG_WRITE(BOOT_MENU_REG_C8_PATCH,
              ((uint32_t)offset << 8) | (uint32_t)value);
}

static void boot_menu_service_update_boot_gate(void)
{
    const uint8_t hold =
        (g_vtw_boot_gate_armed != 0U || g_native_boot_policy_pending != 0U)
            ? 1U : 0U;

    if (g_vtw_boot_rom_installed != 0U && hold != g_boot_gate_control) {
        boot_menu_service_patch_c8_byte(BOOT_MENU_VTW_C8_GATE_OFFSET, hold);
        g_boot_gate_control = hold;
    }
}

static void boot_menu_service_set_vbl_delay(uint8_t x_count, uint8_t y_count)
{
    const uint16_t x_offset = g_vtw_boot_rom_installed != 0U ?
        BOOT_MENU_VTW_C8_DELAY_X_OFFSET : BOOT_MENU_C8_PATCH_DELAY_X_OFFSET;
    const uint16_t y_offset = g_vtw_boot_rom_installed != 0U ?
        BOOT_MENU_VTW_C8_DELAY_Y_OFFSET : BOOT_MENU_C8_PATCH_DELAY_Y_OFFSET;

    boot_menu_service_patch_c8_byte(x_offset,
                                    x_count);
    boot_menu_service_patch_c8_byte(y_offset,
                                    y_count);
}

static void boot_menu_service_set_iiplus_vapor_delay(uint8_t x_count,
                                                     uint8_t y_count)
{
    boot_menu_service_patch_c8_byte(
        BOOT_MENU_C8_PATCH_IIPLUS_VAPOR_X_OFFSET,
        x_count);
    boot_menu_service_patch_c8_byte(
        BOOT_MENU_C8_PATCH_IIPLUS_VAPOR_Y_OFFSET,
        y_count);
}

void boot_menu_service_apply_video_rom_patch(void)
{
    const uint32_t timing = REG_READ(BOOT_MENU_REG_APPLE_TIMING);

    boot_menu_service_set_iiplus_vapor_delay(
        (uint8_t)BOOT_MENU_C8_IIPLUS_VAPOR_X,
        (uint8_t)BOOT_MENU_C8_IIPLUS_VAPOR_Y);

    if ((timing & (BOOT_MENU_APPLE_TIMING_VALID |
                   BOOT_MENU_APPLE_TIMING_50HZ)) ==
        (BOOT_MENU_APPLE_TIMING_VALID | BOOT_MENU_APPLE_TIMING_50HZ)) {
        boot_menu_service_set_vbl_delay((uint8_t)BOOT_MENU_C8_DELAY_PAL_X,
                                        (uint8_t)BOOT_MENU_C8_DELAY_PAL_Y);
        uart_puts(UART0_BASE, "boot menu VBL ROM patch: PAL\r\n");
    } else {
        boot_menu_service_set_vbl_delay((uint8_t)BOOT_MENU_C8_DELAY_NTSC_X,
                                        (uint8_t)BOOT_MENU_C8_DELAY_NTSC_Y);
        if ((timing & BOOT_MENU_APPLE_TIMING_VALID) != 0U) {
            uart_puts(UART0_BASE, "boot menu VBL ROM patch: NTSC\r\n");
        } else {
            uart_puts(UART0_BASE, "boot menu VBL ROM patch: NTSC default\r\n");
        }
    }
}

uint8_t boot_menu_service_is_apple_video_50hz(void)
{
    const uint32_t timing = REG_READ(BOOT_MENU_REG_APPLE_TIMING);

    return ((timing & (BOOT_MENU_APPLE_TIMING_VALID |
                       BOOT_MENU_APPLE_TIMING_50HZ)) ==
            (BOOT_MENU_APPLE_TIMING_VALID |
             BOOT_MENU_APPLE_TIMING_50HZ)) ? 1U : 0U;
}

static boot_menu_event_t boot_menu_no_event(void)
{
    boot_menu_event_t event;

    event.type = BOOT_MENU_EVENT_NONE;
    event.input.key = UI_KEY_NONE;
    event.input.pressed = 0U;
    event.input.ascii = 0U;
    event.raw_key = 0U;
    return event;
}

static uint8_t boot_menu_map_iiplus_key(uint8_t ascii, ui_input_t *input)
{
    if (boot_menu_service_machine_mode() != CARD_MACHINE_MODE_IIPLUS) {
        return 0U;
    }

    /* The II/II+ keyboard has no Up, Down, Tab, or Delete keys. Reserve
     * O/L for vertical navigation and Q/A for previous/next tab movement
     * while the boot menu owns the Apple keyboard. */
    switch (ascii) {
    case 'O':
    case 'o':
        input->key = UI_KEY_UP;
        break;
    case 'L':
    case 'l':
        input->key = UI_KEY_DOWN;
        break;
    case 'Q':
    case 'q':
        input->key = UI_KEY_SHIFT_TAB;
        break;
    case 'A':
    case 'a':
        input->key = UI_KEY_TAB;
        break;
    default:
        return 0U;
    }

    /* Preserve the printable character as well.  The profile-name editor
     * consumes ASCII before menu actions, so II/II+ users can still type
     * names containing Q, A, O, or L. */
    input->ascii = ascii;
    return 1U;
}

static uint8_t boot_menu_map_key(uint8_t raw_key, ui_input_t *input)
{
    const uint8_t ascii = raw_key & 0x7FU;

    if (input == NULL) {
        return 0U;
    }

    input->pressed = 1U;
    input->key = UI_KEY_NONE;
    input->ascii = 0U;

    if (boot_menu_map_iiplus_key(ascii, input) != 0U) {
        return 1U;
    }

    switch (ascii) {
    case 0x1B:
        input->key = UI_KEY_BACK;
        break;
    case 0x09:
        input->key = UI_KEY_TAB;
        break;
    case 0x0D:
        input->key = UI_KEY_ENTER;
        break;
    case 0x0B:
        input->key = UI_KEY_UP;
        break;
    case 0x0A:
        input->key = UI_KEY_DOWN;
        break;
    case 0x08:
        input->key = UI_KEY_LEFT;
        break;
    case 0x15:
        input->key = UI_KEY_RIGHT;
        break;
    case 0x7F:
        input->key = UI_KEY_SHIFT_TAB;
        break;
    default:
        if (ascii >= 0x20U && ascii <= 0x7EU) {
            input->ascii = ascii;
            break;
        }
        input->pressed = 0U;
        return 0U;
    }

    return 1U;
}

void boot_menu_service_init(void)
{
    g_boot_menu_open_reported = 0U;
    g_vtw_boot_rom_installed = 0U;
    g_gs_boot_rom_installed = 0U;
    g_gs_options = (VTW_IIGS_DIVIDER << 8) | (GS_RAM_8MB << 3);
    g_vtw_boot_gate_armed = 0U;
    g_native_boot_policy_pending = 0U;
    g_native_c3_select = 0xFFU;
    g_boot_gate_control = 0xFFU;
    g_vtw_boot_scan_override = 0U;
    boot_menu_service_apply_video_rom_patch();
    boot_menu_service_set_handoff(BOOT_MENU_HANDOFF_SMARTPORT);
    REG_WRITE(BOOT_MENU_REG_TIMEOUT_TICKS, BOOT_MENU_DEFAULT_TIMEOUT_TICKS);
    REG_WRITE(BOOT_MENU_REG_CONTROL,
              BOOT_MENU_CONTROL_CLEAR_ACTIVE |
              BOOT_MENU_CONTROL_CLEAR_REQUEST |
              BOOT_MENU_CONTROL_CLEAR_CLOSE |
              BOOT_MENU_CONTROL_CLEAR_OVERFLOW);
}

void boot_menu_service_set_timeout_ticks(uint32_t ticks)
{
    REG_WRITE(BOOT_MENU_REG_TIMEOUT_TICKS, ticks);
}

void boot_menu_service_set_handoff(boot_menu_handoff_t handoff)
{
    if (handoff == BOOT_MENU_HANDOFF_SMARTPORT) {
        uart_puts(UART0_BASE, "boot_menu_service_set_handoff: handoff set to SMARTPORT\r\n");
    } else if (handoff == BOOT_MENU_HANDOFF_DISK2) {
        uart_puts(UART0_BASE, "boot_menu_service_set_handoff: handoff set to DISK2\r\n");
    }
    if (handoff != BOOT_MENU_HANDOFF_SMARTPORT &&
        handoff != BOOT_MENU_HANDOFF_DISK2) {
        handoff = BOOT_MENU_HANDOFF_SMARTPORT;
        uart_puts(UART0_BASE, "boot_menu_service_set_handoff: invalid handoff mode\r\n");
    }
    if (g_vtw_boot_scan_override != 0U) {
        /* Reset handling and settings reapply may change the requested target
         * while CORE_RUN's first edge is still awaiting its checked echo. */
        g_vtw_boot_saved_handoff = handoff;
        REG_WRITE(BOOT_MENU_REG_HANDOFF_MODE, BOOT_MENU_HANDOFF_SMARTPORT);
    } else {
        REG_WRITE(BOOT_MENU_REG_HANDOFF_MODE, (uint32_t)handoff);
    }
}

void boot_menu_service_request_rom_close(void)
{
    REG_WRITE(BOOT_MENU_REG_CONTROL, BOOT_MENU_CONTROL_REQUEST_ROM_CLOSE);
}

uint8_t boot_menu_service_can_reboot(void)
{
    return REG_READ(BOOT_MENU_REG_REBOOT) == BOOT_MENU_REBOOT_KEY;
}

/* The PL accepts this command only under RESET on an identified II+/IIe. */
uint8_t boot_menu_service_rearm(void)
{
    REG_WRITE(BOOT_MENU_REG_REBOOT, BOOT_MENU_REBOOT_KEY);
    return REG_READ(BOOT_MENU_REG_REBOOT) == (BOOT_MENU_REBOOT_KEY | 1U);
}

void boot_menu_service_install_vtw_boot_gate(uint8_t armed)
{
    uint32_t i;

    /* This whole-page write is cold-start only. Warm resets continue to patch
     * only the timing immediates through apply_video_rom_patch(). */
    for (i = 0U; i < sizeof(boot_menu_vtw_start_c8_rom); ++i) {
        boot_menu_service_patch_c8_byte((uint16_t)i,
                                        boot_menu_vtw_start_c8_rom[i]);
    }
    if ((REG_READ(BOOT_MENU_REG_GS_VTW) & 0xFF000000UL) == BOOT_MENU_GS_VTW_SIGNATURE) {
        for (i = 0U; i < sizeof(gs_vtw_slot_rom); ++i) {
            REG_WRITE(BOOT_MENU_REG_C8_PATCH, 0x20000UL | (i << 8) | gs_vtw_slot_rom[i]);
        }
        g_gs_boot_rom_installed = 1U;
        boot_menu_service_set_gs_vtw(armed);
    }
    g_vtw_boot_rom_installed = 1U;
    g_vtw_boot_gate_armed = (armed != 0U) ? 1U : 0U;
    g_native_boot_policy_pending = 1U;
    g_native_c3_select = 0U;
    g_boot_gate_control = 0xFFU;
    if (g_vtw_boot_gate_armed != 0U) {
        boot_menu_service_patch_c8_byte(BOOT_MENU_VTW_C8_SYNC_OFFSET, 1U);
    }
    boot_menu_service_update_boot_gate();
    boot_menu_service_apply_video_rom_patch();
}

void boot_menu_service_set_gs_vtw(uint8_t enabled)
{
    if (g_gs_boot_rom_installed != 0U) {
        uint32_t control = 0U;
        if (enabled != 0U) {
            control = 1U;
            if (REG_READ(BOOT_MENU_REG_GS_VTW) & BOOT_MENU_GS_FAST_RAM)
                control |= g_gs_options;
        }
        REG_WRITE(BOOT_MENU_REG_GS_VTW, control);
    }
}

void boot_menu_service_set_gs_options(uint8_t mode, uint8_t mirror, uint8_t divider)
{
    /* A saved profile can load before the slot ROM or host ID is ready. */
    const uint32_t ram = mode == GS_RAM_14MB ? GS_RAM_14MB : GS_RAM_8MB;
    g_gs_options = ((uint32_t)divider << 8) | (ram << 3);
    if (!mirror) g_gs_options |= BOOT_MENU_GS_PRIVATE_VIDEO;
    if (g_gs_boot_rom_installed)
        boot_menu_service_set_gs_vtw(REG_READ(BOOT_MENU_REG_GS_VTW) & 1U);
}

uint8_t boot_menu_service_gs_ram_available(void)
{
    return boot_menu_service_gs_vtw_available() &&
           (REG_READ(BOOT_MENU_REG_GS_VTW) & BOOT_MENU_GS_FAST_RAM) != 0U;
}

uint8_t boot_menu_service_gs_vtw_available(void)
{
    return g_gs_boot_rom_installed &&
           (REG_READ(BOOT_MENU_REG_GS_VTW) & BOOT_MENU_GS_AVAILABLE) != 0U;
}

uint8_t boot_menu_service_gs_live_speed(void)
{
    const uint32_t required = BOOT_MENU_GS_ENABLED | BOOT_MENU_GS_BUSY |
                              BOOT_MENU_GS_AVAILABLE | BOOT_MENU_GS_FAST_RAM;
    if (!g_gs_boot_rom_installed) return 0xffU;
    const uint32_t live = REG_READ(BOOT_MENU_REG_GS_VTW);
    if ((live & 0xff000000U) != BOOT_MENU_GS_VTW_SIGNATURE ||
        (live & required) != required) return 0xffU;
    for (unsigned i = 0; i < VTW_GS_SPEED_COUNT; ++i) {
        if (vtw_gs_speeds[i].divider == (uint8_t)(live >> 8)) return (uint8_t)i;
    }
    return 0xffU;
}

/* A settings edit owns one field. Preserve live overrides and boot-only
 * fields even if the saved profile differs from the running system. */
static uint8_t gs_update_option(uint32_t field, uint32_t value)
{
    if (!boot_menu_service_gs_ram_available()) return 0;
    const uint32_t live = REG_READ(BOOT_MENU_REG_GS_VTW);
    if ((live & 0xff000000U) != BOOT_MENU_GS_VTW_SIGNATURE) return 0;
    if (live & BOOT_MENU_GS_ENABLED) {
        const uint32_t mask = 0xff00U | BOOT_MENU_GS_OPTIONS;
        const uint32_t next = (live & mask & ~field) | value;
        REG_WRITE(BOOT_MENU_REG_GS_VTW, next);
        if ((REG_READ(BOOT_MENU_REG_GS_VTW) & mask) != next) return 0;
    }
    g_gs_options = (g_gs_options & ~field) | value;
    return 1;
}

uint8_t boot_menu_service_gs_set_speed(uint8_t index)
{
    if (index >= VTW_GS_SPEED_COUNT) return 0;
    return gs_update_option(0xff00U, (uint32_t)vtw_gs_speeds[index].divider << 8);
}

uint8_t boot_menu_service_gs_set_mirror(uint8_t mirror)
{
    /* Fast RAM latches private video at the next takeover. */
    return gs_update_option(BOOT_MENU_GS_PRIVATE_VIDEO, mirror ? 0 : BOOT_MENU_GS_PRIVATE_VIDEO);
}

/* Read the live divider so a menu edit supersedes an override. The
 * saved options stay intact for a second toggle or the next reset. */
const char *boot_menu_service_gs_speed_key(int8_t direction)
{
    const uint32_t required = BOOT_MENU_GS_ENABLED | BOOT_MENU_GS_BUSY |
                              BOOT_MENU_GS_AVAILABLE | BOOT_MENU_GS_FAST_RAM;
    const uint32_t live = g_gs_boot_rom_installed ? REG_READ(BOOT_MENU_REG_GS_VTW) : 0U;
    if ((live & 0xFF000000UL) != BOOT_MENU_GS_VTW_SIGNATURE || (live & required) != required) {
        return "OFF";
    }

    const uint8_t current = (uint8_t)(live >> 8);
    uint8_t target = current;
    if (direction == 0) {
        target = current == VTW_IIGS_DIVIDER ? (uint8_t)(g_gs_options >> 8) : VTW_IIGS_DIVIDER;
    }
    unsigned index = 0U;
    while (index < VTW_GS_SPEED_COUNT && vtw_gs_speeds[index].divider != target) {
        ++index;
    }
    if (index == VTW_GS_SPEED_COUNT) {
        return "UNKNOWN SPEED";
    }

    /* The saved order is TURBO, 1 MHz, 2.8 MHz, ... . Clamp at each end. */
    if (direction > 0 && index != VTW_GS_TURBO_INDEX) {
        index = index + 1U == VTW_GS_SPEED_COUNT ? VTW_GS_TURBO_INDEX : index + 1U;
    } else if (direction < 0 && index != VTW_GS_MIN_INDEX) {
        index = index == VTW_GS_TURBO_INDEX ? VTW_GS_SPEED_COUNT - 1U : index - 1U;
    }
    target = vtw_gs_speeds[index].divider;
    if (target != current) {
        const uint32_t next = (live & BOOT_MENU_GS_OPTIONS) | ((uint32_t)target << 8);
        REG_WRITE(BOOT_MENU_REG_GS_VTW, next);
        const uint32_t echo = REG_READ(BOOT_MENU_REG_GS_VTW);
        if ((echo & 0xFF000000UL) != BOOT_MENU_GS_VTW_SIGNATURE || (echo & required) != required ||
            (echo & (0xFF00U | BOOT_MENU_GS_OPTIONS)) != next) {
            return "SPEED WRITE FAILED";
        }
    }
    return vtw_gs_speeds[index].name;
}

void boot_menu_service_release_vtw_boot_gate(void)
{
    if (g_vtw_boot_gate_armed != 0U) {
        boot_menu_service_patch_c8_byte(BOOT_MENU_VTW_C8_SYNC_OFFSET, 0U);
    }
    g_vtw_boot_gate_armed = 0U;
    /* A cancelled takeover still waits for a fresh native aux policy. */
    machine_refresh_boot_rom_policy();
    boot_menu_service_update_boot_gate();
}

uint8_t boot_menu_service_vtw_boot_gate_armed(void)
{
    return g_vtw_boot_gate_armed;
}

uint8_t boot_menu_service_vtw_boot_gate_waiting(void)
{
    const uint32_t status = REG_READ(BOOT_MENU_REG_STATUS);
    const uint32_t handoff = REG_READ(BOOT_MENU_REG_HANDOFF_MODE);
    const uint32_t event = status >> 24;
    const uint32_t id = (status >> 12) & 0xFU;

    /* The native IIe reports its ID, measures physical $C019, then holds
     * with CMD_VBL_START as the last event. Once vTW owns the bus, $C019
     * reflects our own scanner. The prompt timer may have expired by now. */
    return (g_vtw_boot_gate_armed != 0U &&
            boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIE &&
            event == 0x05U && (id == 2U || id == 3U) &&
            (status & (BOOT_MENU_STATUS_BOOT_ELIGIBLE |
                       BOOT_MENU_STATUS_WINDOW_ACTIVE |
                       BOOT_MENU_STATUS_TIMEOUT_EXPIRED)) != 0U &&
            (status & (BOOT_MENU_STATUS_MENU_REQUESTED |
                       BOOT_MENU_STATUS_CLOSE_REQUESTED)) == 0U &&
            (handoff & (BOOT_MENU_HANDOFF_SLOT_MODE_MASK |
                        BOOT_MENU_HANDOFF_PENDING)) == 0U) ? 1U : 0U;
}

void boot_menu_service_begin_vtw_boot_scan(void)
{
    if (g_vtw_boot_scan_override == 0U) {
        const uint32_t mode = REG_READ(BOOT_MENU_REG_HANDOFF_MODE) & 3U;

        g_vtw_boot_saved_handoff = mode == BOOT_MENU_HANDOFF_DISK2 ?
            BOOT_MENU_HANDOFF_DISK2 : BOOT_MENU_HANDOFF_SMARTPORT;
        g_vtw_boot_scan_override = 1U;
        /* CORE_RUN's rising edge samples the selected target to hide slot 7
         * for an accelerated Disk II cold scan. This first scan must instead
         * show the boot menu; the saved target returns after CORE_RUN echoes. */
        REG_WRITE(BOOT_MENU_REG_HANDOFF_MODE, BOOT_MENU_HANDOFF_SMARTPORT);
    }
}

void boot_menu_service_end_vtw_boot_scan(void)
{
    if (g_vtw_boot_scan_override != 0U) {
        REG_WRITE(BOOT_MENU_REG_HANDOFF_MODE,
                  (uint32_t)g_vtw_boot_saved_handoff);
        g_vtw_boot_scan_override = 0U;
    }
}

void boot_menu_service_debug_snapshot(boot_menu_debug_snapshot_t *snapshot)
{
    if (snapshot == NULL) {
        return;
    }

    snapshot->status_word = REG_READ(BOOT_MENU_REG_STATUS);
    snapshot->timeout_ticks = REG_READ(BOOT_MENU_REG_TIMEOUT_TICKS);
    snapshot->handoff_mode_word = REG_READ(BOOT_MENU_REG_HANDOFF_MODE);
    snapshot->apple_status_byte = REG_READ(BOOT_MENU_REG_APPLE_STATUS) & 0xFFU;
}

/* ---- Machine identification --------------------------------------- */

static uint8_t g_machine_id_raw;       /* status_word[15:12]; 0 = none */
static uint8_t g_aux_card_present;     /* boot ROM probe: physical aux card */
static uint8_t g_aux_probe_seen;
static uint8_t g_machine_mode_applied = 0xFFU;  /* force first apply   */
static uint8_t g_machine_forced;
static uint8_t g_iigs_seen;
static uint8_t g_machine_identity_fault;
static uint32_t g_iigs_slot_map;
static uint8_t g_iigs_policy_fault_seen;

static const char *machine_mode_name(uint8_t mode)
{
    switch (mode) {
    case CARD_MACHINE_MODE_IIPLUS: return "II/II+";
    case CARD_MACHINE_MODE_IIE:    return "IIe";
    case CARD_MACHINE_MODE_IIGS:   return "IIgs";
    default:                       return "unknown";
    }
}

static uint8_t machine_mode_from_id(uint8_t id)
{
    switch (id) {
    case 1U: return CARD_MACHINE_MODE_IIPLUS;
    case 2U:
    case 3U: return CARD_MACHINE_MODE_IIE;   /* IIe / enhanced IIe */
    case 4U: return CARD_MACHINE_MODE_IIGS;
    default: return CARD_MACHINE_MODE_UNKNOWN; /* incl. 5=IIc: no slots,
                                                * a report of it means
                                                * something is off --
                                                * stay safe. */
    }
}

/* From main.c: the config menu's RAM tab enable. Both settings are
 * valid working configurations: enabled = the card provides 64K aux
 * (+RamWorks) via INH; disabled = a physical aux-slot card provides
 * it and the Appletini leaves those cycles alone. */
extern uint8_t appletini_config_ram_enabled(void);
extern uint8_t appletini_config_ramworks_enabled(void);
extern uint8_t appletini_config_ramworks_16mb(void);
extern uint8_t appletini_config_vtw_private_ram(void);
/* From vtw_service.c: a virtual-TransWarp session owns the machine. */
extern uint8_t vtw_service_session_active(void);

static uint8_t g_aux_provide_applied = 0xFFU;
static uint8_t g_ramworks_applied = 0xFFU;

#define CARD_CTRL_RAMWORKS_EN_REG   CARD_CTRL_REG_ADDR(0x62U)
#define CARD_CTRL_AUX_PROBE_REG     CARD_CTRL_REG_ADDR(0x6AU)

static void machine_refresh_aux_policy(void)
{
    const uint8_t want =
        (boot_menu_service_host_bus_master_allowed() != 0U &&
         g_machine_mode_applied == CARD_MACHINE_MODE_IIE &&
         g_aux_card_present == 0U &&
         appletini_config_ram_enabled() != 0U) ? 1U : 0U;
    /* A physical AUX card owns all native AUX cycles. Its boot probe
     * can arm a separate bank selector used only by the accelerated //e. */
    const uint8_t private_banks =
        g_aux_probe_seen && g_aux_card_present &&
        g_machine_mode_applied == CARD_MACHINE_MODE_IIE &&
        boot_menu_service_host_bus_master_allowed() &&
        !onee_service_isolation_confirmed() && appletini_config_vtw_private_ram();
    const uint8_t vtw_owns_aux =
        ((boot_menu_service_host_bus_master_allowed() != 0U ||
          onee_service_isolation_confirmed() != 0U) &&
         vtw_service_session_active() != 0U &&
         g_aux_card_present == 0U) ? 1U : 0U;
    uint8_t rw_want = 0U;
    if (private_banks) {
        rw_want = 4U;
    } else if ((want || vtw_owns_aux) && appletini_config_ramworks_enabled()) {
        rw_want = 1U;
    }
    if (rw_want && appletini_config_ramworks_16mb()) {
        rw_want |= 2U;
    }
    if (want != g_aux_provide_applied) {
        g_aux_provide_applied = want;
        REG_WRITE(CARD_CTRL_AUX_PROVIDE_REG, (uint32_t)want);
        uart_puts(UART0_BASE, want ? "machine: aux provide ON\r\n"
                                   : "machine: aux provide OFF\r\n");
    }
    if (rw_want != g_ramworks_applied) {
        g_ramworks_applied = rw_want;
        REG_WRITE(CARD_CTRL_RAMWORKS_EN_REG, (uint32_t)rw_want);
        uart_puts(UART0_BASE, private_banks ? "machine: private vTW RamWorks armed\r\n" :
                              rw_want == 3U ? "machine: ramworks 16MB ON\r\n" :
                              rw_want ? "machine: ramworks 8MB ON\r\n"
                                      : "machine: ramworks OFF\r\n");
    }
}

static void machine_refresh_boot_rom_policy(void)
{
    uint8_t applied;
    uint8_t select;
    uint8_t private_aux_ready;

    if (g_vtw_boot_rom_installed == 0U) {
        return;
    }
    applied = (uint8_t)(REG_READ(CARD_CTRL_AUX_PROVIDE_REG) & 1U);
    private_aux_ready =
        (vtw_service_session_active() != 0U &&
         onee_service_isolation_confirmed() != 0U) ? 1U : 0U;
    select =
        (g_aux_probe_seen != 0U && g_aux_card_present == 0U &&
         g_machine_mode_applied == CARD_MACHINE_MODE_IIE &&
         g_aux_provide_applied == 1U && applied == 1U &&
         g_vtw_boot_gate_armed == 0U &&
         vtw_service_session_active() == 0U) ? 1U : 0U;
    if (select != g_native_c3_select) {
        boot_menu_service_patch_c8_byte(BOOT_MENU_NATIVE_C3_OFFSET, select);
        g_native_c3_select = select;
    }
    if (g_native_boot_policy_pending != 0U &&
        g_aux_provide_applied != 0xFFU && applied != g_aux_provide_applied) {
        /* Retry a missed policy write while the initial ROM still waits. */
        REG_WRITE(CARD_CTRL_AUX_PROVIDE_REG, (uint32_t)g_aux_provide_applied);
        return;
    }
    /* The IIe ROM reported its physical aux probe before entering the hold.
     * An active, isolated ONE//e has private aux RAM; its physical host may
     * have no IIe identity or physical probe verdict.
     * A known II/II+ or IIgs skips the native hold; clear it so a later
     * enhanced-ROM virtual boot cannot inherit an unused physical hold.
     * Publish C3 selection first, then release only after the PL confirms the
     * chosen aux policy. The separate vTW hold can stay armed for takeover. */
    if (g_native_boot_policy_pending != 0U &&
        ((g_aux_probe_seen != 0U &&
          (g_machine_id_raw == 2U || g_machine_id_raw == 3U)) ||
         g_machine_id_raw == 1U || g_machine_id_raw == 4U ||
         private_aux_ready != 0U) &&
        g_machine_mode_applied != 0xFFU &&
        g_aux_provide_applied != 0xFFU && applied == g_aux_provide_applied) {
        g_native_boot_policy_pending = 0U;
        boot_menu_service_update_boot_gate();
    }
}

static void machine_refresh_iigs_slot_policy(void)
{
    uint32_t map = 0U;

    if (g_machine_mode_applied == CARD_MACHINE_MODE_IIGS) {
        const uint32_t status = REG_READ(BOOT_MENU_REG_IIGS_SLOT_CONFIG);
        const uint32_t live = REG_READ(CARD_CTRL_IIGS_SLOT_MAP_REG);
        const uint32_t fault = status & (BOOT_MENU_MACHINE_ID_FAULT |
                                         BOOT_MENU_IIGS_SLOT_CONFIG_FAULT);

        if (g_machine_identity_fault == 0U && fault == 0U &&
            (live & CARD_CTRL_IIGS_SLOT_MAP_VALID_BIT) != 0U) {
            map = live & 0xFFFF01FFU;
        }
        if (fault != 0U && g_iigs_policy_fault_seen == 0U) {
            g_iigs_policy_fault_seen = 1U;
            uart_puts(UART0_BASE,
                      "machine: IIgs policy report fault; optional slots off\r\n");
        }
    }
    g_iigs_slot_map = map;
}

static void machine_apply_mode(uint8_t mode)
{
    if (mode == g_machine_mode_applied) {
        machine_refresh_aux_policy();
        return;
    }
    g_machine_mode_applied = mode;
    REG_WRITE(CARD_CTRL_MACHINE_MODE_REG, (uint32_t)mode);
    machine_refresh_aux_policy();
    machine_refresh_iigs_slot_policy();
    uart_puts(UART0_BASE, "machine: mode -> ");
    uart_puts(UART0_BASE, machine_mode_name(mode));
    uart_puts(UART0_BASE, "\r\n");
}

static void machine_observe_status(uint32_t status)
{
    const uint8_t id = (uint8_t)((status >> 12) & 0xFU);
    const uint8_t observed_mode = machine_mode_from_id(id);
    const uint32_t safety = REG_READ(BOOT_MENU_REG_IIGS_SLOT_CONFIG);
    const uint32_t profile = REG_READ(CARD_CTRL_IIGS_PROFILE_REG);

    if (g_machine_identity_fault == 0U &&
        ((safety & BOOT_MENU_MACHINE_ID_FAULT) != 0U ||
         (profile & CARD_CTRL_IIGS_PROFILE_ID_FAULT_BIT) != 0U)) {
        g_machine_identity_fault = 1U;
        uart_puts(UART0_BASE,
                  "machine: hardware identity fault; strict policy active\r\n");
    }

    if (id != 0U && id != g_machine_id_raw) {
        uart_puts(UART0_BASE, "machine: boot ROM reports id ");
        uart_putdec(UART0_BASE, id);
        uart_puts(UART0_BASE, "\r\n");

        if (observed_mode == CARD_MACHINE_MODE_IIGS) {
            if (g_iigs_seen == 0U) {
                uart_puts(UART0_BASE, "machine: IIgs identity latched\r\n");
            }
            g_iigs_seen = 1U;
            g_machine_id_raw = id;
        } else if (g_iigs_seen != 0U) {
            uart_puts(UART0_BASE,
                      "machine: non-IIgs report ignored after IIgs latch\r\n");
        } else if (g_machine_id_raw == 0U ||
                   machine_mode_from_id(g_machine_id_raw) == observed_mode) {
            g_machine_id_raw = id;
        } else {
            g_machine_identity_fault = 1U;
            uart_puts(UART0_BASE,
                      "machine: conflicting identity; strict policy active\r\n");
        }
    }
    if (id != 0U) {
        const uint32_t probe = REG_READ(CARD_CTRL_AUX_PROBE_REG);
        if ((probe & 2U) != 0U) {   /* fresh report, once per boot */
            if (vtw_service_session_active() != 0U) {
                /* Under the vTW the boot ROM's aux write/read test never
                 * leaves the BRAM shadow, so it always reads back "RAM
                 * present" -- it probed the accelerator, not the slot.
                 * Keep the verdict from the last stock boot; without this
                 * the false "physical card" verdict turns aux_provide and
                 * RamWorks off mid-session. The PL still force-dropped
                 * aux_provide during the probe, so re-apply the policy. */
                uart_puts(UART0_BASE,
                          "machine: aux probe ignored (vTW shadow)\r\n");
            } else {
                g_aux_card_present = (uint8_t)(probe & 1U);
                g_aux_probe_seen = 1U;
                uart_puts(UART0_BASE, g_aux_card_present
                    ? "machine: physical aux card detected\r\n"
                    : "machine: no aux card - Appletini may provide\r\n");
            }
            /* The ROM's probe force-dropped aux_provide in the PL;
             * invalidate the dedup so policy rewrites it, and consume
             * the report (write-one-to-clear) so this runs once. */
            g_aux_provide_applied = 0xFFU;
            machine_refresh_aux_policy();
            REG_WRITE(CARD_CTRL_AUX_PROBE_REG, 1U);
        }
    }
    if (g_machine_forced == 0U) {
        const uint8_t mode = g_iigs_seen != 0U ? CARD_MACHINE_MODE_IIGS :
            (g_machine_identity_fault != 0U ? CARD_MACHINE_MODE_UNKNOWN :
             machine_mode_from_id(g_machine_id_raw));
        machine_apply_mode(mode);
    }
    machine_refresh_iigs_slot_policy();
    machine_refresh_boot_rom_policy();
}

uint8_t boot_menu_service_aux_card_present(void)
{
    return g_aux_card_present;
}

uint8_t boot_menu_service_machine_id(void)
{
    return g_machine_id_raw;
}

uint8_t boot_menu_service_machine_mode(void)
{
    return (g_machine_mode_applied == 0xFFU) ? CARD_MACHINE_MODE_UNKNOWN
                                             : g_machine_mode_applied;
}

uint8_t boot_menu_service_host_bus_master_allowed(void)
{
    const uint8_t mode = boot_menu_service_machine_mode();

    return (g_machine_identity_fault == 0U &&
            (mode == CARD_MACHINE_MODE_IIPLUS ||
             mode == CARD_MACHINE_MODE_IIE)) ? 1U : 0U;
}

uint8_t boot_menu_service_gs_probe_allowed(void)
{
    return (board_revision_current() == BOARD_REV_B1 &&
            g_machine_identity_fault == 0U &&
            boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS) ? 1U : 0U;
}

static uint8_t machine_slot_allowed(uint8_t slot, uint8_t iigs_mask)
{
    const uint8_t mode = boot_menu_service_machine_mode();

    if (slot == 0U || slot > 7U || mode == CARD_MACHINE_MODE_UNKNOWN ||
        g_machine_identity_fault != 0U) {
        return 0U;
    }
    if (mode == CARD_MACHINE_MODE_IIGS) {
        return ((iigs_mask & (1U << slot)) != 0U) ? 1U : 0U;
    }
    return 1U;
}

uint8_t boot_menu_service_slot_io_allowed(uint8_t slot)
{
    return machine_slot_allowed(slot,
        (uint8_t)(g_iigs_slot_map >> CARD_CTRL_IIGS_SLOT_IO_SHIFT));
}

uint8_t boot_menu_service_slot_rom_allowed(uint8_t slot)
{
    return machine_slot_allowed(slot,
        (uint8_t)(g_iigs_slot_map >> CARD_CTRL_IIGS_SLOT_ROM_SHIFT));
}

uint32_t boot_menu_service_iigs_slot_map(void)
{
    return g_iigs_slot_map;
}

const char *boot_menu_service_machine_name(void)
{
    return machine_mode_name(boot_menu_service_machine_mode());
}

uint8_t boot_menu_service_slot7_handed_off(void)
{
    /* slot7_mode lives in handoff_mode_word[3:2] (see boot_menu_card.sv):
     * 0 = still the boot menu, 1 = handed off to a boot target. BOTH the
     * SmartPort and Disk II handoff paths latch mode 1, so this is
     * inherently target-agnostic. */
    uint32_t w = REG_READ(BOOT_MENU_REG_HANDOFF_MODE);
    return (((w >> 2U) & 0x3U) == 1U) ? 1U : 0U;
}

uint8_t boot_menu_service_initial_menu_active(void)
{
    const uint32_t status = REG_READ(BOOT_MENU_REG_STATUS);
    const uint32_t handoff = REG_READ(BOOT_MENU_REG_HANDOFF_MODE);

    /* The ROM clears eligibility before changing slot mode. A zero slot
     * mode or PS-owned menu acknowledgement alone cannot authorize RESET. */
    return ((status & BOOT_MENU_STATUS_BOOT_ELIGIBLE) != 0U &&
            (status & (BOOT_MENU_STATUS_WINDOW_ACTIVE |
                       BOOT_MENU_STATUS_MENU_REQUESTED)) != 0U &&
            (status & (BOOT_MENU_STATUS_CLOSE_REQUESTED |
                       BOOT_MENU_STATUS_TIMEOUT_EXPIRED)) == 0U &&
            (handoff & (BOOT_MENU_HANDOFF_SLOT_MODE_MASK |
                        BOOT_MENU_HANDOFF_PENDING)) == 0U) ? 1U : 0U;
}

void boot_menu_service_force_machine_mode(int mode)
{
    if (mode < 0) {
        g_machine_forced = 0U;
        machine_apply_mode(g_iigs_seen != 0U ? CARD_MACHINE_MODE_IIGS :
            (g_machine_identity_fault != 0U ? CARD_MACHINE_MODE_UNKNOWN :
             machine_mode_from_id(g_machine_id_raw)));
        return;
    }

    /* Bench overrides may tighten the policy, never relax it. An unsafe
     * IIe/II+ override on a real IIgs would reopen /INH and DMA. */
    if (mode != (int)CARD_MACHINE_MODE_IIGS) {
        uart_puts(UART0_BASE,
                  "machine: unsafe force refused; only IIgs is allowed\r\n");
        return;
    }
    g_machine_forced = 1U;
    machine_apply_mode(CARD_MACHINE_MODE_IIGS);
}

uint8_t boot_menu_service_machine_forced(void)
{
    return g_machine_forced;
}

void boot_menu_service_refresh_machine_policy(void)
{
    machine_observe_status(REG_READ(BOOT_MENU_REG_STATUS));
}

void boot_menu_service_apple_reset(void)
{
    /* USB enumeration can span RESET and a new ROM menu request. The PL
     * clears the old request on RESET. Let poll deliver the live one. */
    g_boot_menu_open_reported = 0U;
    /* A USB speed change belongs to the session that just ended. */
    if (g_gs_boot_rom_installed) {
        const uint32_t live = REG_READ(BOOT_MENU_REG_GS_VTW);
        if ((live & 0xFF000000UL) == BOOT_MENU_GS_VTW_SIGNATURE &&
            (live & BOOT_MENU_GS_ENABLED) && (live & BOOT_MENU_GS_FAST_RAM) &&
            (uint8_t)(live >> 8) != (uint8_t)(g_gs_options >> 8)) {
            boot_menu_service_set_gs_vtw(1U);
        }
    }
}

boot_menu_event_t boot_menu_service_poll(void)
{
    uint32_t budget;

    boot_menu_service_refresh_machine_policy();

    for (budget = 0U; budget < BOOT_MENU_POP_BUDGET; ++budget) {
        const uint32_t status = REG_READ(BOOT_MENU_REG_STATUS);
        boot_menu_event_t event = boot_menu_no_event();

        if ((status & BOOT_MENU_STATUS_MENU_REQUESTED) != 0U &&
            g_boot_menu_open_reported == 0U) {
            g_boot_menu_open_reported = 1U;
            REG_WRITE(BOOT_MENU_REG_CONTROL,
                      BOOT_MENU_CONTROL_SET_ACTIVE |
                      BOOT_MENU_CONTROL_CLEAR_OVERFLOW);
            event.type = BOOT_MENU_EVENT_OPEN;
            return event;
        }

        if ((status & BOOT_MENU_STATUS_CLOSE_REQUESTED) != 0U) {
            g_boot_menu_open_reported = 0U;
            REG_WRITE(BOOT_MENU_REG_CONTROL,
                      BOOT_MENU_CONTROL_CLEAR_ACTIVE |
                      BOOT_MENU_CONTROL_CLEAR_REQUEST |
                      BOOT_MENU_CONTROL_CLEAR_CLOSE |
                      BOOT_MENU_CONTROL_CLEAR_OVERFLOW);
            event.type = BOOT_MENU_EVENT_CLOSE;
            return event;
        }

        if ((status & BOOT_MENU_STATUS_KEY_VALID) != 0U) {
            const uint32_t keydata = REG_READ(BOOT_MENU_REG_KEYDATA);
            const uint8_t raw_key = (uint8_t)(keydata & 0xFFU);

            REG_WRITE(BOOT_MENU_REG_CONTROL, BOOT_MENU_CONTROL_POP_KEY);
            if (g_boot_menu_open_reported != 0U &&
                boot_menu_map_key(raw_key, &event.input) != 0U) {
                event.type = BOOT_MENU_EVENT_INPUT;
                event.raw_key = raw_key;
                return event;
            }
            continue;
        }

        if ((status & (BOOT_MENU_STATUS_MENU_REQUESTED |
                       BOOT_MENU_STATUS_MENU_ACTIVE_ACK)) == 0U) {
            g_boot_menu_open_reported = 0U;
        }
        return event;
    }

    return boot_menu_no_event();
}
