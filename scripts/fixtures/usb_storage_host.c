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
static u64 ticks;
#define COUNTS_PER_SECOND 1000U
#define XTime_GetTime(p) (*(p)=ticks)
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

enum { USB_WRITE_PIPE_DEPTH = 2, USB_WRITE_PIPE_INVALID = 2, USB_EP_STATE_COMMAND = 0 };
static int writeBlock, writeBlockCount, writeBlockFill, rxBytesLeft, phase, writeFailed;
static int writeCommandTick, writeRxStartTick, cswPending, cswQueued;
static struct { u32 write_async_failures; } ClassStats;
#define WritePipeIrqSave() 0
#define WritePipeIrqRestore(x) ((void)(x))
#define stats_update_pending_slots() ((void)0)
#define SENSE_CLEAR() ((void)0)
#include "write.inc"

int main(void)
{
    u8 data[512] = {0};
    assert(usb_storage_begin_share() == 0 && starts == 1);
    assert(usb_storage_block_count() == 64);
    for (int i = 0; i < 2; ++i) {
        assert(WritePipeAllocSlot(0) == i);
        WritePipeCommitActive(1 + i, 1, 512);
    }
    assert(!writes);
    invalid = 1; /* Card removal latched by disk_status. */
    cid++;
    XUsbPs_StoragePoll();
    ResetStorageState();
    assert(writePipeQueued == 2 && asyncWriteFailed && !usb_storage_block_count());
    assert(XUsbPs_StorageFlushPending() && !writes);
    assert(usb_storage_try_reinit() && usb_storage_write(1, 1, data) && !writes);
    cid--;
    serial++;
    assert(usb_storage_try_reinit());
    serial--;
    base++;
    assert(usb_storage_try_reinit());
    base--;
    assert(!usb_storage_try_reinit());
    assert(!XUsbPs_StorageRecover(0));
    assert(writes == 2 && sectors[0] == 11 && sectors[1] == 12 && !asyncWriteFailed);
    assert(usb_storage_end_share());
    assert(!usb_storage_begin_share());
    cid++;
    invalid = 1;
    assert(WritePipeAllocSlot(0) == 0);
    WritePipeCommitActive(3, 1, 512);
    assert(XUsbPs_StorageFlushPending());
    assert(!XUsbPs_StorageRecover(1) && !writePipeQueued && writes == 2);
    assert(!usb_storage_end_share());
    puts("USB card identity and mapping passed");
    return 0;
}
