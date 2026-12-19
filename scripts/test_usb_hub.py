"""Exercise external hub connect, polling and disconnect against CherryUSB's real structs."""
from test_http_download_media import ROOT, find_native_c_compiler
import subprocess


def main():
    out = ROOT / "build/usb-hub-tests"
    out.mkdir(parents=True, exist_ok=True)
    src = (ROOT / "ps_sources/frontend/cherryusb_usbh_hub_poll.c").read_text()
    (out / "hub.inc").write_text(
        src[src.index("#define DEV_FORMAT"):src.index("static int _usbh_hub_get_hub_descriptor")]
        + src[src.index("static void hub_int_complete_callback"):src.index("static void usbh_hub_events")])
    exe = out / "hub.exe"
    subprocess.run([str(find_native_c_compiler()), "-std=c11", "-I", str(out), "-Ips_sources/frontend",
                    "-Ithird_party/CherryUSB/common", "-Ithird_party/CherryUSB/core",
                    "-Ithird_party/CherryUSB/class/hub", "scripts/fixtures/usb_hub_host.c",
                    "-o", str(exe)], cwd=ROOT, check=True)
    subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
