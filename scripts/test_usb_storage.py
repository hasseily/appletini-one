from test_http_download_media import ROOT, find_native_c_compiler, function
import subprocess

def main():
    cc = find_native_c_compiler()
    out = ROOT / "build/usb-storage-tests"
    out.mkdir(parents=True, exist_ok=True)
    front = ROOT / "ps_sources/frontend"
    backend = (front / "usb_storage_sd.c").read_text()
    (out / "backend.inc").write_text(backend[backend.index("#define SD_INIT_MAX"):])
    (out / "xil_types.h").write_text("#include <stdint.h>\ntypedef uint8_t u8; typedef uint16_t u16; "
                                    "typedef uint32_t u32; typedef int32_t s32; typedef uint64_t u64;\n")
    bot = (front / "xusbps_class_storage.c").read_text()
    slot = bot[bot.index("typedef struct {\n\tu8 Data["):bot.index("/* Pre-manufactured")]
    state = bot[bot.index("static volatile u32 writePipeHead"):bot.index("static volatile u32 hostEject")]
    handlers = ("ResetStorageState", "WritePipeError", "WritePipeFlushOne", "WritePipeSync",
                "XUsbPs_StorageFlushPending", "XUsbPs_StorageRecover", "XUsbPs_StoragePoll",
                "WritePipeHasFreeSlot", "WritePipeAllocSlot", "WritePipeCommitActive")
    (out / "write.inc").write_text(slot + state + "static usb_write_pipe_slot_t WritePipe[2];\n"
                                   + "\n".join(function(bot, name) for name in handlers))
    service = (front / "usb_storage_service.c").read_text()
    header = (front / "xusbps_class_storage.h").read_text()
    hooks = ("UsbQueueStorageReq", "UsbResetStorageQueue", "UsbResetLocalStorageState",
             "usb_storage_command_current", "usb_storage_halt_out", "usb_storage_mass_reset",
             "usb_storage_clear_halt_allowed", "UsbProcessQueuedStorageReq")
    (out / "transport.inc").write_text(
        header[header.index("#define USB_RBC_FORMAT"):header.index("} usb_storage_class_stats_t;")]
        + "} usb_storage_class_stats_t;\n"
        + header[header.index("typedef struct {\n\tu32 dCBWSignature"):header.index("SCSI_READ_CAPACITY;\n#endif") + len("SCSI_READ_CAPACITY;\n#endif")]
        + "\n" + service[service.index("#define USB_STORAGE_REQ_QUEUE_DEPTH"):service.index("static int UsbStorageStarted")]
        + service[service.index("static u32 UsbStorageQueueDepth(u32 Head, u32 Tail)\n{"):
                  service.index("static void UsbNoteStorageOut(u32 BufferLen)\n{")]
        + "\n".join(function(service, name) for name in hooks)
        + "\n" + bot[bot.index("static u32 LimitToRequested("):bot.index("static int WritePipeHasFreeSlot(")]
        + "\n" + function(bot, "StorageValidCommand") + "\n" + function(bot, "StorageEp1Send"))
    ch9 = (front / "xusbps_ch9.c").read_text()
    vendor = (front / "xusbps_ch9_sddvendor.c").read_text()
    (out / "control.inc").write_text(
        function(ch9, "ValidEndpointRequest") + "\n" + function(ch9, "XUsbPs_Ep0GuardedSend")
        + "\n" + function(ch9, "XUsbPs_HandleVendorReq") + "\n"
        + vendor[vendor.index("#define SDDV_PROPERTY "):vendor.index("void XUsbPs_SetConfiguration_")]
        + function(vendor, "usb_sdd_vendor_req"))
    sdd = (front / "usb_sdd_service.c").read_text()
    (out / "sdd_rx.inc").write_text(
        "\n".join(line for line in sdd.splitlines() if line.startswith("#define SDD_ADDR_RAM_"))
        + "\n" + sdd[sdd.index("static u8 SddRxBuf"):sdd.index("/* stats */")]
        + "\n".join(function(sdd, name) for name in
                    ("usb_sdd_service_reset_rx", "sdd_pump_rx", "SddEpDataEventHandler")))
    menu = (front / "config_menu.c").read_text()
    (out / "recovery.inc").write_text("\n".join(function(menu, name) for name in (
        "config_menu_finish_sd_save", "config_menu_close_usb0_sd_remote",
        "config_menu_stop_usb0_sd_remote", "config_menu_recovery_key")))
    exe = out / "storage.exe"
    subprocess.run([str(cc), "-std=c11", "-Werror", "-Wall", "-I", str(out), "-I", str(front),
                    str(ROOT / "scripts/fixtures/usb_storage_host.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

if __name__ == "__main__":
    main()
