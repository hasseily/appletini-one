#include <stddef.h>
#include "sd_volume.h"
#include "sd_entry.h"
#include <string.h>

/* CPU0 owns one FatFs registration until the last local file closes.
 * FTP registers its own volume only between suspend and resume. */
static FATFS volume;
static int shared;
static int mounted;

int sd_volume_local(void)
{
    return !shared;
}

int sd_volume_mounted(void)
{
    return mounted;
}

FRESULT sd_volume_mount(void)
{
    FRESULT result;
    if (shared) return FR_LOCKED;
    if (mounted) return FR_OK;
    /* An immediate mount can fail with a FATFS still registered. FatFs
     * retries on the next file access, so check before registering again. */
    FILINFO info;
    result = f_stat("0:/ATNET.CFG", &info);
    if (result == FR_NOT_ENABLED) {
        result = f_mount(&volume, "0:/", 1U);
    } else if (result == FR_NO_FILE) {
        result = FR_OK;
    }
    mounted = result == FR_OK;
    return result;
}

void sd_volume_suspend(void)
{
    shared = 1;
    (void)f_mount(NULL, "0:/", 0U);
    mounted = 0;
}

void sd_volume_resume(void)
{
    shared = 0;
}

/* A Disk II mount has no open FIL. Resolve its directory entry on demand.
 * For a proposed set use the live SmartPort handle only for the same path. */
static int image_key(unsigned pos, const char *const *paths, sd_entry_t *key)
{
    const char *path = paths ? paths[pos] : NULL;
    if (paths && (!path || !*path)) return 0;
    if (pos < SD_SP_FIRST) {
        if (!paths) path = disk2_open_path(pos);
    } else {
        const char *current;
        const FIL *file = smartport_open_image(pos - SD_SP_FIRST, &current);
        if (file && (!paths || !strcmp(path, current))) {
            *key = sd_entry(file);
            return 0;
        }
    }
    return path && *path ? sd_lookup_entry(path, key) : 0;
}

int sd_image_busy(unsigned position, const FIL *candidate)
{
    sd_entry_t key = sd_entry(candidate);
    for (unsigned i = 0; i < SD_IMAGE_COUNT; ++i) {
        sd_entry_t other = {0};
        if (position == i) continue;
        if (image_key(i, NULL, &other) || sd_same_entry(key, other)) return 1;
    }
    return 0;
}

int sd_check_images(const char *const paths[SD_IMAGE_COUNT], unsigned *first, unsigned *second)
{
    sd_entry_t keys[SD_IMAGE_COUNT] = {0};
    for (unsigned i = 0; i < SD_IMAGE_COUNT; ++i) {
        *second = i;
        if (image_key(i, paths, &keys[i])) return -1;
        for (unsigned j = 0; j < i; ++j) {
            if (sd_same_entry(keys[j], keys[i])) {
                *first = j;
                return 1;
            }
        }
    }
    return 0;
}
