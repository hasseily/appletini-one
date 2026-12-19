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
static struct { u32 write_async_failures, ep1_in_sends, last_ep1_send_len,
                    last_ep1_send_status, ep1_in_failures; } ClassStats;
#define WritePipeIrqSave() 0
#define WritePipeIrqRestore(x) ((void)(x))
#define stats_update_pending_slots() ((void)0)
#define SENSE_CLEAR() ((void)0)
#include "usb_storage_service.h"
typedef struct { struct { u32 BaseAddress; } Config; } XUsbPs;
static XUsbPs UsbInstance;
static usb_storage_service_stats_t StorageStats;
static int UsbLocallyDetached, stalls, sends;
#define XIL_EXCEPTION_IRQ 1
#define Xil_ExceptionDisableMask(mask) ((void)0)
#define Xil_ExceptionEnableMask(mask) ((void)0)
#define XUsbPs_WriteReg(base,offset,n) ((void)(base))
#define XUsbPs_ReadReg(base,offset) 0U
#define XUsbPs_ReconfigureEp(...) 0
#define XUsbPs_EpPrime(...) 0
#define XUsbPs_EpStall(...) (++stalls)
#define XUsbPs_EpBufferSend(...) (++sends, 0)
#define XUsbPs_StorageReset ResetStorageState
#define CbwRequestedBytes(p) ((p)->dCBWDataTransferLength)
#define StorageSetSense(...) ((void)0)
#define SendStatusNoData(...) ((void)0)
static void ResetStorageState(void);
static void XUsbPs_HandleStorageReq(XUsbPs *, u8, u8 *, u32);
#include "transport.inc"
#include "write.inc"

static void XUsbPs_HandleStorageReq(XUsbPs *usb, u8 ep, u8 *data, u32 len)
{
    USB_CBW *cmd = (USB_CBW *)data;
    if (cmd->dCBWTag == 1) {
        assert(WritePipeAllocSlot(0) == 0);
        assert(!usb_storage_mass_reset());
        assert(usb_storage_clear_halt_allowed(0x81) && usb_storage_clear_halt_allowed(1));
        USB_CBW next = *cmd;
        next.dCBWTag++;
        assert(!UsbQueueStorageReq((u8 *)&next, len));
        assert(cmd->dCBWTag == 1);
        WritePipeCommitActive(7, 1, 512);
        assert(!StorageValidCommand(usb, cmd, 2));
        assert(StorageEp1Send(usb, data, len) == XST_FAILURE);
    } else {
        assert(cmd->dCBWTag == 2 && StorageValidCommand(usb, cmd, len));
        assert(!StorageEp1Send(usb, data, len));
    }
}

static void reset_test(void)
{
    USB_CBW cbw = {.dCBWSignature=0x43425355, .dCBWTag=1, .bCBWCBLength=6};
    assert(!StorageValidCommand(&UsbInstance, &cbw, 1) && stalls == 2);
    assert(!usb_storage_clear_halt_allowed(0x81));
    assert(!usb_storage_mass_reset());
    assert(usb_storage_clear_halt_allowed(0x81) && usb_storage_clear_halt_allowed(1));
    for (int i = 0; i < 527; ++i) assert(!UsbQueueStorageReq((u8 *)&cbw, sizeof cbw));
    assert(UsbProcessQueuedStorageReq(&UsbInstance));
    assert(!writePipeQueued && !sends && stalls == 2);
    assert(UsbProcessQueuedStorageReq(&UsbInstance) && sends == 1 && UsbStorageQueueEmpty());
}

enum { UI_KEY_LEFT, UI_KEY_RIGHT, UI_KEY_ENTER, UI_KEY_ESC, UI_KEY_BACK, UI_KEY_MENU,
       CONFIG_USB_SD_DISCARD = 2 };
typedef struct {
    int sd_save_deferred, sd_share_verified, usb_save_failed, usb_discard_selected;
    int usb_discard_confirm, usb0_sd_remote_active;
    struct { void *ctx; int (*set_usb0_sd_remote_mount)(void *, int); } platform;
} config_menu_t;
static int saves;
#define config_menu_set_status(m,fail,s) ((void)(s))
#define config_menu_save_settings_to_path(m,p,s) (++saves)
#include "recovery.inc"
static int recover(void *ctx, int action)
{
    return XUsbPs_StorageRecover(action == CONFIG_USB_SD_DISCARD) ? -1 : 0;
}

int main(void)
{
    reset_test();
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
    config_menu_t menu = { .usb0_sd_remote_active=1, .usb_save_failed=1,
                           .sd_save_deferred=1, .platform.set_usb0_sd_remote_mount=recover };
    config_menu_usb_recovery_key(&menu, UI_KEY_RIGHT);
    config_menu_usb_recovery_key(&menu, UI_KEY_ENTER);
    config_menu_usb_recovery_key(&menu, UI_KEY_ENTER); /* default cancel */
    assert(menu.usb_save_failed && writePipeQueued == 1);
    for (int i=0; i<2; ++i) {
        config_menu_usb_recovery_key(&menu, UI_KEY_RIGHT);
        config_menu_usb_recovery_key(&menu, UI_KEY_ENTER);
    }
    assert(!menu.usb0_sd_remote_active && !writePipeQueued && writes == 2 && !saves);
    menu.sd_save_deferred = 1;
    assert(!config_menu_finish_sd_save(&menu) && !saves);
    menu.sd_share_verified = menu.sd_save_deferred = 1;
    assert(config_menu_finish_sd_save(&menu) && config_menu_finish_sd_save(&menu) && saves == 1);
    assert(!usb_storage_end_share());
    puts("USB card identity and mapping passed");
    return 0;
}
