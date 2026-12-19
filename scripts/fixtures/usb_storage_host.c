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
typedef struct { u8 bmRequestType, bRequest; u16 wIndex, wValue, wLength; } XUsbPs_SetupData;
typedef struct { u8 CurrentConfig; } XUsbPs_Local;
typedef struct { struct { u8 NumBufs; } In, Out; } XUsbPs_EpConfig;
typedef struct {
    struct { u32 BaseAddress; } Config;
    struct { u32 NumEndpoints; XUsbPs_EpConfig EpCfg[2]; } DeviceConfig;
    XUsbPs_Local *UserDataPtr;
} XUsbPs;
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
static u8 requestSense[18], status_code;
#define SendStatusNoData(usb, cbw, code) (status_code = (code))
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
    USB_CBW probe = cbw;
    probe.bCBWCBLength = 10;
    const u8 ops[] = {USB_RBC_READ, USB_RBC_WRITE, USB_RBC_INQUIRY,
                      USB_RBC_READ_CAP, USB_RBC_MODE_SENSE, 0x5a};
    for (unsigned i = 0; i < sizeof ops; ++i) {
        probe.CBWCB[0] = ops[i];
        probe.bmCBWFlags = ops[i] == USB_RBC_WRITE ? 0 : 0x80;
        probe.CBWCB[4] = 8;
        probe.CBWCB[8] = 1;
        status_code = 0;
        assert(!StorageValidCommand(&UsbInstance, &probe, 31) && status_code == 2);
        assert(!LimitToRequested(&probe, 512) && !sends && !writePipeQueued);
        if (i < 2) {
            probe.CBWCB[8] = 0;
            assert(StorageValidCommand(&UsbInstance, &probe, 31));
        }
    }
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
       DISK2_FAULT_SD = 1, CONFIG_USB_SD_DISCARD = 2 };
typedef struct {
    int disk_fault, fault_drive;
    int sd_save_deferred, sd_share_verified, usb_save_failed, discard_selected;
    int discard_confirm, usb0_sd_remote_active;
    struct { int (*disk2_recover)(int, int, int); void *ctx; int (*set_usb0_sd_remote_mount)(void *, int); } platform;
} config_menu_t;
static int saves;
#define config_menu_set_status(m,fail,s) ((void)(s))
#define config_menu_save_settings_to_path(m,p,s) (++saves)
#include "recovery.inc"
static int recovered, discarded;
static int recover_disk(int drive, int fault, int discard)
{
    assert(drive == 1);
    if (discard) discarded++;
    else { assert(fault == DISK2_FAULT_SD); recovered++; }
    return 0;
}

static int recover(void *ctx, int action)
{
    return XUsbPs_StorageRecover(action == CONFIG_USB_SD_DISCARD) ? -1 : 0;
}

#undef XUsbPs_EpBufferSend
#undef XUsbPs_ReconfigureEp
static int ep0_full;
static u8 reply_bytes[256];
static u32 reply_len, g_sddv_vendor_in_count, g_sddv_vendor_out_count, g_sddv_msos_reads;
static int send_control(const u8 *data, u32 len)
{
    if (ep0_full) return XST_FAILURE;
    reply_len = len;
    memcpy(reply_bytes, data, len);
    return XST_SUCCESS;
}
#define XUsbPs_EpBufferSend(usb,ep,p,len) send_control(p,len)
#define XUsbPs_ReconfigureEp(...) (ep0_full = 0)
#define usb_storage_debug_note_ch9_error(s) ((void)0)
#define usb_storage_debug_note_ep0_stall() ((void)0)
enum { XUSBPS_REQ_GET_STATUS=0, XUSBPS_ENDPOINT_HALT=0, SDDV_MS_VENDOR_CODE=32,
       SDDV_MS_OS_20_DESC_SET=7 };
#include "control.inc"

static void control_test(void)
{
    XUsbPs_Local config = {1};
    XUsbPs usb = {.UserDataPtr=&config, .DeviceConfig.NumEndpoints=2};
    XUsbPs_SetupData setup = {.bmRequestType=0x82, .wLength=2, .wIndex=0x82};
    assert(!ValidEndpointRequest(&usb, &setup));
    setup.wIndex = 0x181;
    assert(!ValidEndpointRequest(&usb, &setup));
    setup.wIndex = 0x81;
    assert(!ValidEndpointRequest(&usb, &setup));
    usb.DeviceConfig.EpCfg[1].In.NumBufs = 2;
    assert(ValidEndpointRequest(&usb, &setup));

    int status, initial = stalls;
    setup = (XUsbPs_SetupData){0x40,32,7,0,256};
    assert(XUsbPs_HandleVendorReq(&usb, &setup) == XST_FAILURE);
    usb_sdd_vendor_req(&usb, &setup, &status);
    setup.bmRequestType = 0xc0;
    setup.wValue = 1;
    usb_sdd_vendor_req(&usb, &setup, &status);
    assert(stalls == initial + 3 && !reply_len);
    setup.wValue = 0;
    ep0_full = 1;
    usb_sdd_vendor_req(&usb, &setup, &status);
    assert(status == XST_FAILURE && !ep0_full);
    usb_sdd_vendor_req(&usb, &setup, &status);
    u8 bos[33];
    assert(XUsbPs_Ch9SetupBosDescReply_SddVendor(bos, sizeof bos) == sizeof bos);
    assert(!status && reply_len == 162 && bos[29] == reply_len && reply_bytes[8] == reply_len);
    assert(reply_bytes[30] == 132 && reply_bytes[80] == 80 && reply_bytes[156] == '}');
    assert(!memcmp(reply_bytes + 158, (u8[4]){0}, 4));
}

static u32 SddTxCompleted, SddRamBlocked, rx_words, releases, packet_len;
static u8 *packet;
enum { XUSBPS_EP_EVENT_DATA_RX, XUSBPS_EP_EVENT_DATA_TX };
static int XUsbPs_EpBufferReceive(XUsbPs *dev, u8 ep, u8 **data, u32 *size, u32 *handle)
{
    if (!packet_len) return XST_FAILURE;
    *data = packet; *size = packet_len; *handle = 1;
    packet_len = 0;
    return 0;
}
static void XUsbPs_EpBufferRelease(u32 handle) { ++releases; }
static unsigned masked;
static u32 sdd_irq_save(void) { return masked = 1; }
static void sdd_irq_restore(u32 flags) { masked = 0; }
static void sdd_handle_reg_write(u32 addr, u32 data)
{
    assert(!masked && addr == 8 && data == ++rx_words);
}
#include "sdd_rx.inc"
static void deliver(void *p, u32 len)
{
    u32 old = releases;
    packet = p; packet_len = len;
    SddEpDataEventHandler(&UsbInstance, 1, XUSBPS_EP_EVENT_DATA_RX, NULL);
    assert(releases == old + 1);
}
static void sdd_test(void)
{
    u32 msg[260] = {255,8};
    for (int i = 0; i < 255; ++i) msg[i+2] = i+1;
    msg[257] = 1; msg[258] = 8; msg[259] = 256;
    deliver(msg, 512); deliver(msg+128, 512);
    sdd_pump_rx();
    assert(!rx_words);
    deliver(msg+256, 16);
    sdd_pump_rx();
    assert(rx_words == 256 && !SddRxLen);
    msg[1] = SDD_ADDR_RAM_BASE;
    deliver(msg, 1028);
    sdd_pump_rx();
    assert(SddRamBlocked == 1 && rx_words == 256);
    int prior = stalls;
    for (int i = 0; i < 9; ++i) deliver(msg, 512);
    msg[259] = 257;
    deliver(msg+257, 12);
    sdd_pump_rx();
    assert(stalls == prior + 1 && rx_words == 256);
    usb_sdd_service_reset_rx();
    deliver(msg+257, 12);
    sdd_pump_rx();
    assert(rx_words == 257);
}

int main(void)
{
    reset_test();
    sdd_test();
    control_test();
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
    config_menu_recovery_key(&menu, UI_KEY_RIGHT);
    config_menu_recovery_key(&menu, UI_KEY_ENTER);
    config_menu_recovery_key(&menu, UI_KEY_ENTER); /* default cancel */
    assert(menu.usb_save_failed && writePipeQueued == 1);
    for (int i=0; i<2; ++i) {
        config_menu_recovery_key(&menu, UI_KEY_RIGHT);
        config_menu_recovery_key(&menu, UI_KEY_ENTER);
    }
    assert(!menu.usb0_sd_remote_active && !writePipeQueued && writes == 2 && !saves);
    menu.sd_save_deferred = 1;
    assert(!config_menu_finish_sd_save(&menu) && !saves);
    menu.sd_share_verified = menu.sd_save_deferred = 1;
    assert(config_menu_finish_sd_save(&menu) && config_menu_finish_sd_save(&menu) && saves == 1);
    assert(!usb_storage_end_share());
    menu.platform.disk2_recover = recover_disk;
    menu.fault_drive = 1;
    menu.disk_fault = DISK2_FAULT_SD;
    config_menu_recovery_key(&menu, UI_KEY_ENTER);
    assert(recovered == 1 && !menu.disk_fault);
    menu.disk_fault = 3; /* no retry for an incomplete DDR track */
    config_menu_recovery_key(&menu, UI_KEY_ENTER);
    assert(!discarded && !menu.disk_fault);
    menu.disk_fault = 3;
    for (int i = 0; i < 2; i++) {
        config_menu_recovery_key(&menu, UI_KEY_RIGHT);
        config_menu_recovery_key(&menu, UI_KEY_ENTER);
    }
    assert(discarded == 1 && !menu.disk_fault);
    puts("USB card identity and mapping passed");
    return 0;
}
