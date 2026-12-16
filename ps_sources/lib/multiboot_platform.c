/* SPDX-License-Identifier: GPL-3.0-only */
#include "multiboot_platform.h"
#include "board_revision.h"
#include "qspi_nor.h"
#include "xstatus.h"

#include <string.h>
#include <stdio.h>

static qspi_nor_t nor;
static mb_flash_t flash;
static int opened;
static int golden_cached;
static int golden_cached_available;
static int golden_cached_b1_multiboot;
static int golden_cached_version_status = MB_E_UNAVAILABLE;
static char golden_cached_version[32];

static int golden_available(uint32_t *offset)
{
    switch (board_revision_current()) {
    case BOARD_REV_A3: return mb_golden_available(&flash, offset);
    case BOARD_REV_B1: return mb_golden_available_b1(&flash, offset);
    default: return MB_E_UNAVAILABLE;
    }
}

static int flash_read(void *context, uint32_t offset, void *destination, uint32_t length)
{
    return qspi_nor_read((qspi_nor_t *)context, offset, destination, length) == XST_SUCCESS ? 0 : -1;
}

static int flash_erase(void *context, uint32_t offset, uint32_t length)
{
    return qspi_nor_erase_region((qspi_nor_t *)context, offset, length) == XST_SUCCESS ? 0 : -1;
}

static int flash_program(void *context, uint32_t offset, const void *source, uint32_t length)
{
    return qspi_nor_program((qspi_nor_t *)context, offset, source, length) == XST_SUCCESS ? 0 : -1;
}

int mb_platform_open(void)
{
    if (opened) return MB_OK;
    if (qspi_nor_init(&nor, 3U, MB_SECTOR_SIZE) != XST_SUCCESS ||
        qspi_nor_capacity_bytes(&nor) < MB_FLASH_SIZE) return MB_E_READ;
    flash.context = &nor;
    flash.read = flash_read;
    flash.erase = flash_erase;
    flash.program = flash_program;
    flash.capacity = MB_FLASH_SIZE;
    opened = 1;
    return MB_OK;
}

const mb_flash_t *mb_platform_flash(void)
{
    return mb_platform_open() == MB_OK ? &flash : NULL;
}

int mb_platform_status(uint32_t current_product, mb_platform_status_t *status)
{
    const board_revision_t board = board_revision_current();
    mb_metadata_t metadata;
    mb_selection_t selection;
    uint32_t golden_offset;
    if (status == NULL) return MB_E_ARGUMENT;
    memset(status, 0, sizeof(*status));
    if (mb_platform_open() != MB_OK) return MB_E_READ;
    status->golden_available = golden_available(&golden_offset) == MB_OK;
    if (board == BOARD_REV_B1) {
        status->appletini_present = mb_slot_verify_b1(&flash, MB_PRODUCT_APPLETINI, NULL) == MB_OK;
        status->multitini_present = mb_golden_multiboot_b1(&flash, NULL) == MB_OK &&
            mb_slot_verify_b1(&flash, MB_PRODUCT_MULTITINI, NULL) == MB_OK;
    } else if (board == BOARD_REV_A3) {
        status->appletini_present = mb_slot_verify(&flash, MB_PRODUCT_APPLETINI, NULL) == MB_OK;
        status->multitini_present = mb_slot_verify(&flash, MB_PRODUCT_MULTITINI, NULL) == MB_OK;
    } else {
        return MB_E_UNAVAILABLE;
    }
    if (mb_metadata_load(&flash, &metadata) == MB_OK) {
        status->default_product = metadata.default_product;
        status->request_product = metadata.request_product;
    }
    if ((board == BOARD_REV_B1 ? mb_select_b1(&flash, &selection) :
         mb_select(&flash, MB_PRODUCT_NONE, &selection)) == MB_OK) {
        status->legacy_present = selection.legacy != 0U;
        if (status->default_product == MB_PRODUCT_NONE && selection.product != MB_PRODUCT_NONE)
            status->default_product = selection.product;
    }
    /* Before migration a verified legacy image has no product identity.
     * The running application's identity may label its startup fallback,
     * but never advertises an untagged image as an installed peer. */
    if (status->default_product == MB_PRODUCT_NONE && status->legacy_present)
        status->default_product = current_product;
    return MB_OK;
}

static int cache_golden_identity(void)
{
    if (golden_cached) return MB_OK;
    if (mb_platform_open() != MB_OK) return MB_E_READ;
    golden_cached_available = golden_available(NULL) == MB_OK;
    golden_cached_b1_multiboot = board_revision_current() == BOARD_REV_B1 &&
        mb_golden_multiboot_b1(&flash, NULL) == MB_OK;
    golden_cached_version_status = mb_golden_installed_version(&flash,
        golden_cached_version, (uint32_t)sizeof(golden_cached_version), NULL);
    /* Flash writes and boot decisions still validate live images. A successful
     * Golden replacement restarts the PS and therefore clears this UI cache. */
    golden_cached = 1;
    return MB_OK;
}

int mb_platform_golden_version_cached(char *version, uint32_t capacity)
{
    uint32_t length;
    if (version == NULL || capacity == 0U) return MB_E_ARGUMENT;
    version[0] = '\0';
    if (cache_golden_identity() != MB_OK) return MB_E_READ;
    if (golden_cached_version_status != MB_OK) return golden_cached_version_status;
    length = (uint32_t)strlen(golden_cached_version);
    if (length >= capacity) return MB_E_ARGUMENT;
    memcpy(version, golden_cached_version, length + 1U);
    return MB_OK;
}

int mb_platform_multitini_version(char *version, uint32_t capacity)
{
    const board_revision_t board = board_revision_current();
    if (!version || !capacity) return MB_E_ARGUMENT;
    version[0] = 0;
    if (cache_golden_identity() != MB_OK || !golden_cached_available ||
        (board != BOARD_REV_A3 && !(board == BOARD_REV_B1 && golden_cached_b1_multiboot)))
        return MB_E_UNAVAILABLE;
    int rc = mb_multitini_installed_version(&flash, version, capacity);
    if (rc == MB_E_UNAVAILABLE || rc == MB_E_IMAGE || rc == MB_E_MANIFEST) {
        version[0] = 0;
        return MB_OK;
    }
    return rc;
}

int mb_platform_status_ui(uint32_t current_product, mb_platform_status_t *status)
{
    const board_revision_t board = board_revision_current();
    mb_metadata_t metadata;
    int rc;
    if (status == NULL) return MB_E_ARGUMENT;
    memset(status, 0, sizeof(*status));
    if (cache_golden_identity() != MB_OK) return MB_E_READ;
    status->golden_available = golden_cached_available;
    rc = mb_metadata_load(&flash, &metadata);
    if (rc == MB_E_READ) return rc;
    if (rc == MB_OK) {
        status->default_product = metadata.default_product;
        status->request_product = metadata.request_product;
    }
    if (board == BOARD_REV_B1) {
        status->appletini_present = mb_slot_probe_b1(&flash, MB_PRODUCT_APPLETINI, NULL) == MB_OK;
        status->multitini_present = golden_cached_b1_multiboot &&
            mb_slot_probe_b1(&flash, MB_PRODUCT_MULTITINI, NULL) == MB_OK;
    } else if (board == BOARD_REV_A3) {
        status->appletini_present = mb_slot_probe(&flash, MB_PRODUCT_APPLETINI, NULL) == MB_OK;
        status->multitini_present = mb_slot_probe(&flash, MB_PRODUCT_MULTITINI, NULL) == MB_OK;
    } else {
        return MB_E_UNAVAILABLE;
    }
    if (status->default_product == MB_PRODUCT_NONE) {
        if (status->appletini_present) status->default_product = MB_PRODUCT_APPLETINI;
        else if (status->multitini_present) status->default_product = MB_PRODUCT_MULTITINI;
        else status->default_product = current_product;
    }
    return MB_OK;
}

int mb_platform_set_default(uint32_t product)
{
    if (mb_platform_open() != MB_OK) return MB_E_READ;
    if (board_revision_current() == BOARD_REV_B1)
        return mb_set_choice_b1(&flash, product, 0, NULL);
    return board_revision_current() == BOARD_REV_A3 ? mb_set_default(&flash, product) : MB_E_UNAVAILABLE;
}

int mb_platform_request(uint32_t product)
{
    uint32_t offset;
    return mb_platform_prepare_request(product, &offset);
}

int mb_platform_prepare_request(uint32_t product, uint32_t *golden_offset)
{
    if (golden_offset == NULL) return MB_E_ARGUMENT;
    *golden_offset = UINT32_MAX;
    if (mb_platform_open() != MB_OK) return MB_E_READ;
    switch (board_revision_current()) {
    case BOARD_REV_B1: return mb_set_choice_b1(&flash, product, 1, golden_offset);
    case BOARD_REV_A3: return mb_prepare_request(&flash, product, golden_offset);
    default: return MB_E_UNAVAILABLE;
    }
}

int mb_platform_read_report(char *text, uint32_t capacity)
{
    qspi_nor_read_stats_t stats;
    int length;
    if (text == NULL || capacity == 0U) return MB_E_ARGUMENT;
    text[0]='\0';
    if (mb_platform_open() != MB_OK) return MB_E_READ;
    qspi_nor_get_read_stats(&nor,&stats);
    length=snprintf(text,capacity,
        "[MB] reads jedec=%02X%02X%02X mode=%s hz=%lu chunk=%lu bytes=%llu commands=%llu fallback=%lu probe_failed=%u\r\n",
        (unsigned)stats.jedec_id[0],(unsigned)stats.jedec_id[1],(unsigned)stats.jedec_id[2],
        qspi_nor_read_mode(&nor),(unsigned long)stats.clock_hz,
        (unsigned long)stats.chunk_bytes,(unsigned long long)stats.bytes,
        (unsigned long long)stats.transactions,(unsigned long)stats.fallback_count,
        (unsigned)stats.probe_failed);
    if (length<0 || (uint32_t)length>=capacity) { text[0]='\0';return MB_E_ARGUMENT; }
    return MB_OK;
}

int mb_platform_clear_request(void)
{
    return mb_platform_open() == MB_OK ? mb_clear_request(&flash) : MB_E_READ;
}

int mb_platform_golden_offset(uint32_t *offset)
{
    return mb_platform_open() == MB_OK ? golden_available(offset) : MB_E_READ;
}
