#include <stddef.h>
#include "sd_volume.h"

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
