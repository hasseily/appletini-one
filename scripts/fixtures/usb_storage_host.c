#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_storage_backend.h"

typedef int DRESULT, DSTATUS;
typedef u32 LBA_t, DWORD, UINT;
typedef uintptr_t UINTPTR;
typedef u64 XTime;
enum { STA_NOINIT=1, STA_NODISK=2, RES_OK=0, XST_SUCCESS=0, XST_FAILURE=1,
       CTRL_SYNC=0, GET_SECTOR_COUNT=1 };
#define mfcpsr() 0
#define XTime_GetTime(p) (*(p)=0)
#define Xil_DCacheInvalidateRange(a,n) ((void)(n))
#define Xil_DCacheFlushRange(a,n) ((void)(n))
#define usleep(n) ((void)0)
#define xil_printf(...) ((void)0)

static u32 cid = 1, serial = 7, base = 10, invalid, starts, writes, sectors[8];
static int disk_status(int d) { return invalid; }
static void appletini_sd_invalidate(void) { invalid = 1; }
static int appletini_sd_card_id(u32 id[4]) { *id = cid; return !invalid && cid; }
static int disk_initialize(int d) { starts += invalid; return invalid = 0; }
static int disk_ioctl(int d, int op, void *p)
{
    if (op == GET_SECTOR_COUNT) *(DWORD *)p = 1024;
    return invalid;
}
static int disk_read(int d, u8 *data, u32 block, u32 count)
{
    memset(data, 0, 512);
    data[510] = 0x55;
    data[511] = 0xaa;
    if (!block) {
        data[450] = 12;
        data[454] = base;
        data[458] = 64;
    } else {
        assert(block == base);
        data[12] = 2;
        data[67] = serial;
    }
    return invalid;
}
static int disk_write(int d, const u8 *data, u32 block, u32 count)
{
    if (invalid) return 1;
    sectors[writes++] = block;
    return RES_OK;
}

#include "backend.inc"

int main(void)
{
    u8 data[512] = {0};
    assert(usb_storage_begin_share() == 0 && starts == 1);
    assert(usb_storage_block_count() == 64);
    invalid = 1; /* Card removal latched by disk_status. */
    cid++;
    assert(usb_storage_write(1, 1, data) && !usb_storage_block_count());
    assert(usb_storage_try_reinit() && usb_storage_write(1, 1, data) && !writes);
    cid--;
    serial++;
    assert(usb_storage_try_reinit());
    serial--;
    base++;
    assert(usb_storage_try_reinit());
    base--;
    assert(!usb_storage_try_reinit());
    assert(!usb_storage_write(1, 1, data) && sectors[0] == 11);
    assert(usb_storage_end_share());
    assert(!usb_storage_begin_share());
    cid++;
    invalid = 1;
    assert(!usb_storage_end_share());
    puts("USB card identity and mapping passed");
    return 0;
}
