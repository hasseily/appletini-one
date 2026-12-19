/* Run the actual xilffs file and directory code. Only diskio uses host RAM. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ff.h"
#include "diskio.h"

#define SECTORS 32768U
static BYTE disk[SECTORS][512];
static unsigned syncs, written, read_sectors, read_calls;
static unsigned fail_read, fail_write;
static DWORD stamp = 0x5C8D0000;

DWORD get_fattime(void) { return stamp; }
DSTATUS disk_status(BYTE drive) { assert(!drive); return 0; }
DSTATUS disk_initialize(BYTE drive) { return disk_status(drive); }
DRESULT disk_read(BYTE drive, BYTE *dst, LBA_t lba, UINT n)
{
    assert(!drive && n && lba + n <= SECTORS);
    if (fail_read) {
        fail_read = 0;
        return RES_ERROR;
    }
    memcpy(dst, disk[lba], n * 512);
    read_sectors += n;
    read_calls++;
    return RES_OK;
}

DRESULT disk_write(BYTE drive, const BYTE *src, LBA_t lba, UINT n)
{
    assert(!drive && n && lba + n <= SECTORS);
    if (fail_write) return RES_ERROR;
    memcpy(disk[lba], src, n * 512);
    written += n;
    return RES_OK;
}

DRESULT disk_ioctl(BYTE drive, BYTE cmd, void *p)
{
    assert(!drive);
    switch (cmd) {
    case CTRL_SYNC: syncs++; break;
    case GET_SECTOR_COUNT: *(LBA_t *)p = SECTORS; break;
    case GET_BLOCK_SIZE: *(DWORD *)p = 1; break;
    case GET_SECTOR_SIZE: *(WORD *)p = 512; break;
    default: return RES_PARERR;
    }
    return RES_OK;
}
