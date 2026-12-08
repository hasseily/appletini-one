#include <stdint.h>
#include <string.h>
#include "xiltimer.h"

#include "../image_versions.h"
#include "../lib/board_revision.h"
#include "../lib/golden_self_update.h"
#include "../lib/uart.h"
#include "../lib/multiboot.h"
#include "../lib/multiboot_platform.h"

#include "updater.h"
#include "updater_layout.h"
#include "serial_boot.h"
#include "boot_control.h"
#include "golden_led.h"

#define GOLDEN_UART_BAUD  921600U
#define GOLDEN_SERIAL_BOOT_WINDOW_SECONDS  1U

static void print_hex32(uint32_t v)
{
    uart_puthex(UART0_BASE, v);
    uart_puthex(UART1_BASE, v);
}

static void print_count(const char *label, uint32_t value)
{
    uart_puts(UART0_BASE, label);
    uart_puts(UART1_BASE, label);
    uart_putdec(UART0_BASE, value);
    uart_putdec(UART1_BASE, value);
}

static void print_result(const updater_result_t *r)
{
    uart_puts(UART0_BASE, "[UPD] result: ");
    uart_puts(UART1_BASE, "[UPD] result: ");

    if (r->error_code == 0) {
        uart_puts(UART0_BASE, "OK");
        uart_puts(UART1_BASE, "OK");
    } else {
        uart_puts(UART0_BASE, "ERR");
        uart_puts(UART1_BASE, "ERR");
    }
    uart_puts(UART0_BASE, " code=");
    uart_puts(UART1_BASE, " code=");
    uart_putdec(UART0_BASE, (uint32_t)r->error_code);
    uart_putdec(UART1_BASE, (uint32_t)r->error_code);
    uart_puts(UART0_BASE, " msg=");
    uart_puts(UART1_BASE, " msg=");
    uart_puts(UART0_BASE, r->error_msg);
    uart_puts(UART1_BASE, r->error_msg);
    print_count(" found=", r->files_found);
    print_count(" installed=", r->files_updated);
    print_count(" failed=", r->files_failed);
    print_count(" renamed=", r->files_renamed);
    print_count(" rename_failures=", r->rename_failures);
    uart_puts(UART0_BASE, "\r\n");
    uart_puts(UART1_BASE, "\r\n");
}

static int boot_firmware_slot(void)
{
    uint32_t boot_offset;
    XTime started,now;
    const uint64_t clock_hz=(uint64_t)(COUNTS_PER_SECOND);
    int selection_rc;
    char read_report[192];
    XTime_GetTime(&started);
    selection_rc=updater_select_firmware(&boot_offset);
    XTime_GetTime(&now);
    print_count("[GOLDEN] Firmware selection ms=", clock_hz ?
        (uint32_t)(((now-started)/clock_hz)*1000ULL+
                   (((now-started)%clock_hz)*1000ULL)/clock_hz) : 0U);
    uart_puts(UART0_BASE,"\r\n"); uart_puts(UART1_BASE,"\r\n");
    if (mb_platform_read_report(read_report,sizeof read_report)==MB_OK) {
        uart_puts(UART0_BASE,read_report);uart_puts(UART1_BASE,read_report);
    }
    if (selection_rc != 0) {
        uart_puts(UART0_BASE, "[GOLDEN] No verified firmware; staying in monitor\r\n");
        uart_puts(UART1_BASE, "[GOLDEN] No verified firmware; staying in monitor\r\n");
        return -1;
    }

    uart_puts(UART0_BASE, "[GOLDEN] Booting firmware @0x");
    uart_puts(UART1_BASE, "[GOLDEN] Booting firmware @0x");
    print_hex32(boot_offset);
    uart_puts(UART0_BASE, "\r\n");
    uart_puts(UART1_BASE, "\r\n");
    /* Always hand off to firmware with the LED off, regardless of which
     * path reached here (normal boot, serial "boot", post-update). */
    golden_led_off();
    boot_control_boot_qspi_image_offset(boot_offset);
    return -1;
}

int main(void)
{
    updater_result_t res;
    golden_self_update_result_t repair_result;
    const flash_layout_t *layout = updater_layout_active();
    serial_boot_action_t action;
    uint32_t current_boot_offset;
    uint8_t metadata_sync_attempted = 0U;
    int run_rc;

    uart_init_both(GOLDEN_UART_BAUD);
    board_revision_read();
    uart_puts(UART0_BASE, "[GOLDEN] Board revision ");
    uart_puts(UART0_BASE, board_revision_name(board_revision_current()));
    uart_puts(UART0_BASE, "\r\n");
    golden_led_init();   /* MIO0 status LED, default off */
    current_boot_offset = boot_control_current_qspi_image_offset();
    /* Any reset after this point starts its search at primary. If primary is
     * being repaired, BootROM advances to the still-valid trial slot. */
    if (boot_control_select_qspi_image_offset(GOLDEN_SELF_UPDATE_PRIMARY_OFFSET) != 0) {
        uart_puts(UART0_BASE, "[GOLDEN] MULTIBOOT verification failed; flash untouched\r\n");
        for (;;) { __asm__ volatile("nop"); }
    }
    uart_puts(UART0_BASE, "\r\n[GOLDEN] boot_updater start @921600\r\n");
    uart_puts(UART1_BASE, "\r\n[GOLDEN] boot_updater start @921600\r\n");
    uart_puts(UART0_BASE, "[GOLDEN] Boot image version: " APPLETINI_BOOT_IMAGE_VERSION_FULL "\r\n");
    uart_puts(UART1_BASE, "[GOLDEN] Boot image version: " APPLETINI_BOOT_IMAGE_VERSION_FULL "\r\n");
    /* Linked proof that golden validates both product slots. */
    uart_puts(UART0_BASE, MB_GOLDEN_MARKER "\r\n");
    uart_puts(UART1_BASE, MB_GOLDEN_MARKER "\r\n");
    uart_puts(UART0_BASE, BOARD_REV_COMPAT_MARKER MB_B1_GOLDEN_SUFFIX "\r\n");

    if (current_boot_offset == GOLDEN_SELF_UPDATE_TRIAL_OFFSET) {
        uart_puts(UART0_BASE, "[GOLDEN] Running golden trial; repairing primary now\r\n");
        uart_puts(UART1_BASE, "[GOLDEN] Running golden trial; repairing primary now\r\n");
        if (golden_self_update_repair_primary(current_boot_offset,
                                              UART0_BASE,
                                              UART1_BASE,
                                              &repair_result) == 0 &&
            repair_result.updated != 0 && repair_result.verified != 0 &&
            repair_result.reset_required != 0 &&
            repair_result.boot_offset == GOLDEN_SELF_UPDATE_PRIMARY_OFFSET) {
            /* SD acknowledgement cannot block the verified primary boot. */
            (void)golden_self_update_complete_sd(current_boot_offset,
                &repair_result, UART0_BASE, UART1_BASE);
            uart_puts(UART0_BASE, "[GOLDEN] Primary repair verified; booting @0x");
            uart_puts(UART1_BASE, "[GOLDEN] Primary repair verified; booting @0x");
            print_hex32(repair_result.boot_offset);
            uart_puts(UART0_BASE, "\r\n");
            uart_puts(UART1_BASE, "\r\n");
            golden_led_off();
            boot_control_boot_qspi_image_offset(repair_result.boot_offset);
        }
        uart_puts(UART0_BASE, "[GOLDEN] Primary repair failed; staying in monitor\r\n");
        uart_puts(UART1_BASE, "[GOLDEN] Primary repair failed; staying in monitor\r\n");
        action = serial_boot_menu(layout, 0U);
    } else {
        /* Retry after power loss between primary commit and SD rename. */
        (void)golden_self_update_complete_sd(current_boot_offset, NULL,
            UART0_BASE, UART1_BASE);
        action = serial_boot_menu(layout, GOLDEN_SERIAL_BOOT_WINDOW_SECONDS);
    }

    for (;;) {
        if (action == SERIAL_BOOT_ACTION_REBOOT_GOLDEN) {
            boot_control_soft_reset();
        }

        if (action == SERIAL_BOOT_ACTION_BOOT_GOLDEN_TRIAL) {
            uint32_t boot_offset = serial_boot_staged_boot_offset();
            uart_puts(UART0_BASE, "[GOLDEN] Starting verified golden trial @0x");
            uart_puts(UART1_BASE, "[GOLDEN] Starting verified golden trial @0x");
            print_hex32(boot_offset);
            uart_puts(UART0_BASE, "\r\n");
            uart_puts(UART1_BASE, "\r\n");
            golden_led_off();
            boot_control_boot_qspi_image_offset(boot_offset);
        }

        if (action == SERIAL_BOOT_ACTION_BOOT_FIRMWARE) {
            (void)boot_firmware_slot();
            action = serial_boot_menu(layout, 0U);
            continue;
        }

        if (metadata_sync_attempted == 0U) {
            metadata_sync_attempted = 1U;
            if (updater_sync_boot_metadata() != 0) {
                uart_puts(UART0_BASE, "[GOLDEN] Metadata sync failed (continuing)\r\n");
                uart_puts(UART1_BASE, "[GOLDEN] Metadata sync failed (continuing)\r\n");
            }
        }

        run_rc = updater_run(&res);
        if (res.found_file || run_rc != 0 || res.error_code != 0) {
            print_result(&res);
        }
        if (res.updated && res.verified) {
            uart_puts(UART0_BASE, "[GOLDEN] Last verified update CRC file=0x");
            uart_puts(UART1_BASE, "[GOLDEN] Last verified update CRC file=0x");
            print_hex32(res.file_crc32);
            uart_puts(UART0_BASE, " flash=0x");
            uart_puts(UART1_BASE, " flash=0x");
            print_hex32(res.flash_crc32);
            uart_puts(UART0_BASE, "\r\n[GOLDEN] Update batch complete; selecting verified firmware.\r\n");
            uart_puts(UART1_BASE, "\r\n[GOLDEN] Update batch complete; selecting verified firmware.\r\n");
            golden_led_off();   /* update done */
            /* Boot the verified selection directly after the complete batch.
             * An intermediate Golden reset would reinstall any source whose
             * close or rename failed, potentially repeating indefinitely. */
        }

        if (run_rc != 0 || res.error_code != 0) {
            if (res.found_file) {
                uart_puts(UART0_BASE, "[GOLDEN] Batch completed with errors; checking verified firmware.\r\n");
                uart_puts(UART1_BASE, "[GOLDEN] Batch completed with errors; checking verified firmware.\r\n");
            }
        } else if (!res.found_file) {
            uart_puts(UART0_BASE, "[GOLDEN] No update files\r\n");
            uart_puts(UART1_BASE, "[GOLDEN] No update files\r\n");
        }

        /* Select and verify once after the complete update batch. The same
         * in-call selection is handed to BootROM; never carry it across reset. */
        if (boot_firmware_slot() != 0 && res.found_file &&
            (run_rc != 0 || res.error_code != 0)) {
            /* Only a dead end waits for the update-error blink pattern. */
            golden_led_error_code(res.error_code);
        }
        action = serial_boot_menu(layout, 0U);
    }

    for (;;) {
        /* Should not return */
    }
}
