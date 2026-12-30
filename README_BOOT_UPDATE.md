# Boot and firmware updates

ONE (A3) and ONE+ (B1) share current firmware downloads.
We support the original ONE (A3) only on the Apple //e.
For a physical Apple II, II+, Europlus or IIgs, use
[ONE+ (B1)](README_SLOT_DECODE_PLAN.md#decisions).

Golden boot validates and installs firmware from the physical SD card or
the USB-to-UART console. Appletini and Multitini occupy separate flash slots.
Golden itself has a primary slot and a trial slot for updates.

A normal firmware update uses `FIRMWARE.BIN`. Update Golden only when the
release or migration instructions provide a new `BOOT.BIN`; a firmware-only
release can keep the installed Golden version.

## GitHub updates from About

The configuration menu checks the latest published stable releases from
[hasseily/appletini-one](https://github.com/hasseily/appletini-one/releases/latest)
and, on cards with a compatible multiboot Golden,
[hasseily/multitini-one](https://github.com/hasseily/multitini-one/releases/latest).
Drafts, prereleases and version tags with prerelease suffixes are excluded.
The card queues an automatic check at boot and when you enable Ethernet.
The check runs when the initial boot menu or an isolated ONE//e menu is open,
SD storage is available, and the Ethernet card has an IP address.
Use **Check for updates** in About to retry a failed check.
On a IIgs, open **About** in the initial Appletini boot menu. Leave
Ethernet enabled in Appletini. Slot 1 can use either Printer or Your Card.
After boot, About shows the last result and asks you to check from the
initial menu. A new check would close the running Apple's Ethernet sockets.

On a B1 IIgs with working RESET, About can install Appletini and Multitini
firmware. A first Multitini install needs a compatible multiboot Golden.
The card verifies the download, saves media and settings, then uses the
same RESET and bus park sequence as **Reboot card**. Golden installs the
firmware from SD and keeps the saved startup choice. If the reboot fails
after verification, the file stays on SD. Retry **Install staged firmware**
or move the file out of the SD root before the next reboot.

The same B1 IIgs initial menu supports Golden Boot updates. Choose
**Update boot...** for an online update or **Update Golden Boot...** for
a local `BOOT.BIN`. The local option works without Ethernet. A IIgs
without a working B1 RESET path can still check versions.

The About row and footer show when the check waits for a cable, an IP
address or DHCP. Reconnecting the cable during the wait starts a fresh
DHCP request if the saved configuration uses DHCP. With static addressing,
the check starts once the link and IP address are available.

A manual check waits up to 30 seconds to start. An automatic check waits
up to 90 seconds, starting when you open a menu that allows checks with
Ethernet enabled. Press Enter on the row to cancel a wait, or to retry
after a DHCP failure or timeout. A timeout leaves the last result and
any verified download intact. Once the footer shows **Checking GitHub
for updates**, the HTTP transfer has its own time limits.

Closing the menu during a check cancels the check. The menu finishes closing
as soon as the updater releases its HTTP and SD resources. ONE//e resumes
after the menu closes and the controls are released.

On the dev14 board retest, switching between Standard and Maximum resource
usage during an update check allowed the menu to close and ONE//e to resume.

An **Update available** badge appears beside About when an update is available.
About lists **Appletini Firmware**, **Multitini Firmware**, then **Golden Boot**.
Each row compares its own installed and published versions. About reads the boot version
from the verified `BOOT.BIN` image, so including the same boot image in another
firmware release does not trigger a boot update.

Select **Update firmware...** or **Update boot...**, then confirm **Download,
install and restart**. The initial choice is Cancel. The card downloads the
release asset directly over HTTPS to the physical SD card, checks its exact
size, GitHub SHA-256 digest, image manifest, product and linked version, then
uses the normal firmware or Golden updater. Escape cancels the download.
Keep the card powered once installation starts.

The transfer uses a 128 KiB HTTP ring and a separate 128 KiB SD write buffer
in the card's ARM RAM. Full SD writes use 128 KiB blocks; only the final write
can be smaller. The progress view shows elapsed time and average KiB/s.
During a transfer, progress redraws run at 10 Hz while input and error changes
still refresh at once. The Apple II's RAM is not used for these buffers.

The Appletini release assets must be named exactly `FIRMWARE.BIN` and `BOOT.BIN`, under a
stable firmware tag such as `F1.3.6`. Only newer versions are offered. Missing
assets do not enable an update button. No update is installed merely because
a check found one.

Appletini and Golden downloads use `.part` files until verification and close succeed. Existing
SD-root files stay in place. Move any pending `FIRMWARE.BIN`,
`FIRMWARE-APPLETINI.BIN` or `FIRMWARE-MULTITINI.BIN` out of the SD root
before downloading firmware. Clear any matching `.part` file too. Where
Golden self-update is available, **Update Golden Boot...** accepts a
manually copied `BOOT.BIN`.

### Multitini firmware and SD files

Use **About → Multitini Firmware → Install firmware...** for a first install
or **Update firmware...** for a newer stable version. The card reads the
installed version from the Multitini slot. A missing or invalid Multitini
release does not block the Appletini check. Golden updates still come from
the Appletini release.

The updater downloads the main installer ZIP for the M tag. For example,
`M0.9.1` supplies `Multitini-091.zip`. Leave enough free space for one extra
copy of all the unpacked files, about 64 MiB plus filesystem overhead for
M0.9.1. Move any pending `FIRMWARE.BIN` or `FIRMWARE-APPLETINI.BIN` out of the
SD root first. Golden checks those files on reboot too.

The updater checks the size and GitHub SHA-256 before unpacking the ZIP.
It maps the contents of `sd/` to the card root, checks that the two firmware
copies agree, then writes one `FIRMWARE-MULTITINI.BIN`. It checks the firmware
product, recovery marker, linked version and board compatibility. Core
binaries, `core.cfg`, release instructions and the supplied IIgs `hdd.rom`
replace their earlier copies. Existing user media, saves, settings and
user-supplied ROMs stay in place. The updater does not clear directories.

Each file passes a CRC check and SD readback before the updater renames
any replacement. The updater keeps the old files during the rename pass,
publishes the firmware last and restores prior names if a rename fails.
Keep power on throughout. A power cut or card removal can interrupt a
rename or rollback. Preserve any `MTU*.bak` files for recovery in that case.
Golden installs the Multitini image on restart and leaves your startup
selection intact.

The installer accepts ZIP32 archives up to 24 MiB with stored or deflated
files, up to 256 destination files and 256 MiB total unpacked data.
The host replay of M0.9.1 checked all 43 destination files against their
SHA-256 hashes. It also exercised cancellation, write and read errors,
rollback and collisions with user media. Card testing is still pending.

The installed Golden can stay at B2.0.6. The online updater needs working
Ethernet, a writable FAT SD card, and the correct RTC time for HTTPS.
You can leave **SuperDuperDisplay stream (USB0)** enabled. USB or FTP
SD sharing, printing, screenshots, or a firmware handoff can delay or
cancel an update.
It does not take Ethernet from a running physical Apple session.

About keeps the last update result in the page, including the failed step and
the underlying error. HTTP status, certificate verification, image validation,
and SD errors appear when available. These details remain visible if another
menu action changes the bottom status bar. If cleanup also fails, the first
failure is kept and the cleanup error is shown separately.

To read all About credits, press Down past the last update button. Up and Down
scroll the credits; Page Up and Page Down move by a page. Enter, Back or Esc
returns to the update buttons. The gamepad's direction pad and default A/B
buttons use the same controls. Long credit lines wrap to the display width.

## Flash layout

The production card has 16 MiB of QSPI flash. The current layout is defined
in [multiboot.h](ps_sources/lib/multiboot.h).

| Region | Offset | Capacity |
| --- | ---: | ---: |
| Primary Golden | `0x00000000` | `0x00100000` (1 MiB) |
| Trial Golden | `0x00100000` | `0x00100000` (1 MiB) |
| Appletini firmware | `0x00200000` | `0x00600000` (6 MiB) |
| Multitini firmware | `0x00800000` | `0x007E0000` (7.875 MiB) |
| Metadata copy A | `0x00FE0000` | `0x00010000` (64 KiB) |
| Metadata copy B | `0x00FF0000` | `0x00010000` (64 KiB) |

Current firmware images have a 32-byte manifest containing product identity,
size and CRCs, plus identity markers in the executable. Golden validates
these before installation and selects the slot from the image's contents.
Renaming a file does not change its product. See [multiboot](README_MULTIBOOT.md)
for migration from older layouts and startup selection.

## Firmware update from SD

1. Copy the firmware image supplied for your product to the SD card's FAT
   root as `FIRMWARE.BIN`.
2. Finish downloads, printing and other SD writes, then stop USB or FTP SD
   sharing.
3. In Boot Settings, select **Golden updater → Reboot card**. The firmware
   console command `:reboot` also enters Golden.
4. Keep power on while Golden checks the file, programs its firmware slot
   and verifies the flash contents.
5. Check the update log and the firmware version after boot. The normal SD
   acknowledgement renames `FIRMWARE.BIN` to `FIRMWARE.OK`.

Golden scans these filenames in order:

| Candidate file | Acknowledged file |
| --- | --- |
| `FIRMWARE.BIN` | `FIRMWARE.OK` |
| `FIRMWARE-APPLETINI.BIN` | `FIRMWARE-APPLETINI.OK` |
| `FIRMWARE-MULTITINI.BIN` | `FIRMWARE-MULTITINI.OK` |

This permits installing both products in one pass. A bad candidate does
not prevent a later valid candidate from being checked. If several valid
files target the same product, the last successful installation wins.

Firmware installation writes the selected product slot and its metadata;
the other firmware slot and both Golden slots remain available. Golden
boots a verified selection after processing the complete batch.

The `.OK` rename follows flash verification and closing the source file.
An SD close or rename error can leave `.BIN` present even after successful
programming. Use the log and booted version to establish the result before
retrying. Keep user media and settings backed up when maintaining the card.

## Golden boot update

Use the Appletini configuration menu for the normal Golden update:

1. Boot a compatible working firmware and copy the supplied `BOOT.BIN` to
   the SD card's FAT root.
2. Finish downloads, printing, screenshots and other SD writes. Stop USB
   and FTP SD sharing.
3. On a physical Apple II, enter the **initial boot configuration menu**.
   Reopening the menu after handing storage to the Apple does not enable
   this operation. The isolated ONE//e configuration menu also supports it.
4. Open **About**, select **Update Golden Boot...** beside the Golden
   version, then select **Update and reboot** in the confirmation dialog.
   The initial selection is **Cancel**.
5. Keep the card powered and leave the SD card installed until the automatic
   reboots finish and the normal firmware returns.
6. Check the installed Golden version in **About** and the `BOOT.OK`
   acknowledgement on SD.

The button appears when `BOOT.BIN` is present. It is disabled outside the
allowed startup/isolation state; file presence alone does not validate it.
The updater checks the image and a verified recovery-capable firmware before
writing. The menu also saves media and obtains a safe Apple-bus hold.

On a IIgs, the card checks the file, primary Golden and recovery firmware
before it stops the accelerator. It then checks menu ownership and disk
activity again, asserts RESET and parks the bus before writing the trial
slot. Park keeps RESET low during the write. A failure before shutdown
returns to the menu. If the display asks for a power cycle, the updater
has stopped. Power the card off and back on before retrying.

The update writes and verifies trial Golden at `0x00100000`, then boots it.
That running trial verifies and repairs primary Golden at `0x00000000`,
leaving the trial copy intact, and boots the verified primary.

After the primary image is verified and matches the SD file byte for byte,
Golden renames `BOOT.BIN` to `BOOT.OK`. An SD acknowledgement error leaves
the file for a later retry; it does not invalidate a verified primary image.

The console command `:selfupdate` can also stage SD-root `BOOT.BIN`. Finish
all downloads, printing, screenshots and SD activity before using this
serial alternative; it does not perform all the menu's activity checks.

## Serial recovery

Connect the card's CP2105 USB-to-UART bridge and select one of its serial
ports. Both console UARTs use **921600 baud, 8 data bits, no parity, one stop
bit and no flow control**. Port numbers depend on the PC. The serial tools
require Python and `pyserial`. Finish SD activity before rebooting a running
frontend for a serial upload.

List available ports:

```bat
python scripts\serial_firmware_update.py --list-ports
```

Replace `COM3` below with the card's console port. Close any terminal using
that port before starting the upload tool.

To upload firmware from a running compatible frontend:

```bat
python scripts\serial_firmware_update.py .\FIRMWARE.BIN --port COM3 --reboot-golden
```

`--reboot-golden` sends `:reboot` and catches the Golden monitor. If the card
is already in that monitor, omit this option. Golden receives the image
with XMODEM-CRC and validates it before installing it.

To upload a Golden image through the monitor:

```bat
python scripts\serial_firmware_update.py .\BOOT.BIN --golden --port COM3 --reboot-golden
```

`--golden` selects the monitor's `selfrx` command. This receives the image
into RAM and uses the verified trial-to-primary procedure; it needs no
SD-root `BOOT.BIN`. A verified recovery-capable firmware must still be
installed. Keep power on through the automatic reboots.

For a local image check that does not open a serial port:

```bat
python scripts\image_manifest.py verify .\BOOT.BIN --role golden --require-recovery-capable
python scripts\image_manifest.py verify .\FIRMWARE.BIN --role firmware --require-recovery-capable
```

Factory/JTAG programming tools are described in
[the scripts guide](scripts/SCRIPTS_README.md).
