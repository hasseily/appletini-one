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
    menu = (front / "config_menu.c").read_text()
    (out / "recovery.inc").write_text("\n".join(function(menu, name) for name in (
        "config_menu_finish_sd_save", "config_menu_close_usb0_sd_remote",
        "config_menu_stop_usb0_sd_remote", "config_menu_usb_recovery_key")))
    exe = out / "storage.exe"
    subprocess.run([str(cc), "-std=c11", "-Werror", "-Wall", "-I", str(out), "-I", str(front),
                    str(ROOT / "scripts/fixtures/usb_storage_host.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

if __name__ == "__main__":
    main()
