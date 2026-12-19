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
    exe = out / "storage.exe"
    subprocess.run([str(cc), "-std=c11", "-Werror", "-Wall", "-I", str(out), "-I", str(front),
                    str(ROOT / "scripts/fixtures/usb_storage_host.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

if __name__ == "__main__":
    main()
