# Appletini ONE and ONE+

We support the **original Appletini ONE (A3) only on the Apple //e**.
This includes enhanced and unenhanced models, NTSC and PAL.
**Appletini ONE+ (B1)** supports the Apple II, II+, Europlus, //e and IIgs.

> [!WARNING]
> **Do not install Appletini ONE+ in physical slot 7 on an Apple II, II+ or Europlus.**
> Turn off the computer and the card, then use a free slot from **1 through 6**.
> Leave physical slot 7 empty. Some motherboards put the 14 MHz clock on
> pin 24, where ONE+ drives its DMA priority signal. The two signals can
> conflict and stop the computer from booting, even with acceleration off.
>
> **Logical slot 7 still works.** The boot menu and SmartPort use it
> automatically. Leave the jumpers and settings as they are.
> [Slot choices for each Apple model](README_SLOT_DECODE_PLAN.md#decisions)

Both cards share firmware and FPGA logic for the Xilinx Zynq-7020.
The PL handles cycle-sensitive Apple bus behavior;
the two ARM cores provide storage, video rendering, USB services, configuration,
and higher-level peripheral emulation.

The current stable firmware is [F1.3.11](docs/releases/F1.3.11.md). It makes
the virtual 65C02 much faster, adds a 16 MB RamWorks option and uses less
FPGA logic. [F1.3.9](docs/releases/F1.3.9.md) added the
[ONEWWW web browser](README_ONEWWW.md) and an FTP server for three clients.

## Virtual Hardware

- SmartPort storage and Disk II disk-image support
- Selectable slot-5 coprocessor: PCPI-compatible Z80 Appli-Card, 640 KB ALF
  AD8088 Plus, or PC Transporter (no floppy drives)
- Phasor/Mockingboard audio with dual SSI-263 speech
- Uthernet II compatible W5100 interface
- Mouse card, RamWorks memory, and no-slot clock
- VidHD-compatible video controls and SuperSprite graphics
- Accurate Apple //e video capture, HDMI output, borders, scanlines, and profiles
- USB keyboard, mouse, storage, firmware update, and SuperDuperDisplay support
- CoGS game-disk browsing and downloads over Ethernet

The [native SSI-263 FPGA engine](docs/SSI263_NATIVE.md) drives both speech
sockets. The Phasor menu controls SSI volume and independent pan.
SSI volume defaults to 0 dB; saved settings still take precedence.

Speech now uses output gain 2, a 6.02 dB increase at the same AY and menu levels.
This follows the user's comparison with a real Mockingboard. The change keeps
the voice/consonant balance and needs a test on the card to confirm the level.

The boot menu configures virtual cards, storage images, video, audio, networking,
USB behavior, and named profiles. Settings are stored on the card's SD volume.
All config-menu file choosers hide names that start with a dot, including
dot-prefixed directories. The parent-directory row remains available.

The slot 6 and slot 7 disk-image browsers select the first usable image when
opening or entering a directory. Unsupported files and images already mounted
in another drive remain visible in grey; navigation skips them. If no usable
image exists, the cursor stays on the parent or close row. When the directory
list reaches its entry limit, usable images and directories take priority
over unsupported files.

TXT files appear in light brown in both disk-image browsers. Select one to
open a large text reader without changing the mounted image. Up/Down scroll
by line on both the Apple boot keyboard and USB controls; Left/Right or
Page Up/Page Down scroll by page. II/II+ users can scroll by line with O/L.
Esc returns to the
same directory, selection, and scroll position. The reader wraps long lines,
handles CRLF, LF, and CR line endings and tabs, and reads at most 256 KiB with
a visible notice when a file is longer. It uses the menu's ASCII font and
replaces unsupported characters. Images and directories take priority over
text files when the 96-entry browser list fills up.

## Repository Layout

- `hdl/`: SystemVerilog/VHDL sources and the active source manifest
- `hdl/constraints/`: board pin and timing constraints
- `ps_sources/`: golden updater, frontend, renderer, and shared bare-metal code
- `scripts/`: Vivado, Vitis, image-generation, programming, and regression tools
- `software/`: Apple II demos, diagnostics, and disk images
- `tools/mcp/`: serial control server for automated Apple II interaction
- `Datasheets/`: hardware and compatibility references
- `third_party/`: external components with their own license terms

`project/` and `vitis_workspace/` are generated and are not source directories.

## Toolchain

- Vivado 2025.2
- Vitis 2025.2
- A compatible JTAG programmer for hardware generation and bench work
- UART access for diagnostics and serial firmware recovery

## Build

Generate the Vivado project, build the bitstream/XSA, and build all Vitis apps:

```bat
vivado -mode batch -source scripts/create_project.tcl
vivado -mode batch -source scripts/build_and_export_xsa.tcl
vitis -s .\scripts\create_vitis_workspace.py
```

Create the two flash images:

```bat
scripts\make_boot_bin.bat
scripts\make_firmware_bin.bat
```

- `BOOT.BIN` contains the FSBL and golden updater.
- `FIRMWARE.BIN` contains the FSBL, PL bitstream, CPU1 renderer, and frontend.

Both build scripts append an image-role, recovery, size, and CRC32 manifest.
Use the images specified by the release or migration instructions for each
component. The BOOT build fails if the final file exceeds either 1 MiB
Golden slot.

C-only frontend changes require a Vitis rebuild and a new `FIRMWARE.BIN`; HDL,
clock, AXI, or constraint changes require the full Vivado and Vitis sequence.

The ARM-only [copy/fill API](README_MEMORY_API.md) documents the SmartPort
memory service, its private-memory contract, and ca65 examples.

See [README_VIVADO.md](README_VIVADO.md) for hardware-build details and
[README_BOOT_UPDATE.md](README_BOOT_UPDATE.md) for the flash layout and update
steps. Script-specific usage is in
[scripts/SCRIPTS_README.md](scripts/SCRIPTS_README.md).

## Firmware Installation

The normal update path is:

1. Put `FIRMWARE.BIN` in the root of the card's SD volume.
2. Reboot into the golden updater.
3. Let the updater program and verify the firmware slot.
4. Confirm that it renames the file to `FIRMWARE.OK` and boots the frontend.

Serial recovery is available through the golden monitor:

```bat
python scripts\serial_firmware_update.py .\FIRMWARE.BIN --port COM3 --reboot-golden
```

### Golden Boot Update

Put the supplied `BOOT.BIN` in the SD root and use **About > Update Golden
Boot...** in the initial boot configuration menu, or the isolated ONE//e
menu. Confirm **Update and reboot**, then keep power on until the normal
firmware returns. The updater stages a verified trial copy before repairing
the primary Golden image.

See [Boot and firmware updates](README_BOOT_UPDATE.md) for the current flash
layout, preparation, serial alternatives and `BOOT.OK` acknowledgement.

## Validation

Source-level regression scripts live in `scripts/test_*.py`. Hardware behavior
is additionally checked through UART/JTAG and the serial MCP tools. Generated
images report their firmware, golden-updater, and RTL versions at runtime so a
mixed build is visible immediately.

The Appli-Card interface and demo media are documented in
[README_APPLICARD.md](README_APPLICARD.md). Disk II drive sounds and their
simulation checks are documented in [README_DISK2_SOUND.md](README_DISK2_SOUND.md).
USB1 PHY startup, power checks, and diagnostics are documented in
[README_USB1.md](README_USB1.md).
Apple II software can identify the
card through the documented SmartPort interface described in
[the detection example](https://github.com/hasseily/appletini-software/blob/main/examples/detect_appletini/README.md).

## Licensing

External components and bundled compatibility software retain their own
license and attribution files. No repository-wide license is granted by this
README.
