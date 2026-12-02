# Appletini ONE A3 and ONE+ B1 candidate

The comparison point is F1.3.11 at `d225b7512e7b1fdf7162a1d90a55e4ef2927ad9d`.
That release shipped with Golden B2.0.6. The B1 drawings and
`AppleTini ONE.NET` define the B1 connections. Karl's firmware note used
F1.3.6 as its starting point. The design targets one application bitstream
and one F1.3.12dev1 firmware package. B1 requires Golden B2.0.7.

## Build status

Golden B2.0.7 passed its standalone package audit. The build used the
existing PS platform, and the image contains only the FSBL and Golden
bootloader. Its SHA-256 is
`4b83d6b29e5d41afa17a348e152d7943433290f3f6c6bfaae8ea770c669c1d53`.

The best routed application build measured −0.309 ns setup slack,
+0.044 ns hold slack, and 103 failing setup endpoints. The release
gate requires at least +0.050 ns of setup slack, so the common
`FIRMWARE.BIN` and its package audit remain pending. The worst setup
path was in the PSRAM launch logic. The build passed route, hold, and
bus-skew checks. The corrected DVI check confirmed that all 27
data and sync outputs use distinct package-matched I/O registers.

The rerun with a 0.400 ns temporary optimization margin reduced the
failure count to 14, with −0.539 ns setup slack at the nominal limits.
Further physical optimization at nominal constraints brought that run
to −0.428 ns. The +0.050 ns release gate stayed in force for both runs.

In that routed checkpoint, the FPGA raw PHI0-to-DIR_D path measured
7.463 ns against its 8.000 ns limit. The raw DMA IN paths to T22,
DIR_A and DIR_D measured 9.092–9.251 ns against 10.000 ns limits.
The fabric-to-T22 and fabric-to-DIR_D paths still missed their bounds
by 0.105 ns and 0.125 ns respectively. These figures come from Vivado
static timing.

## Board and host identity

MIO16 and MIO17 read `11` on A3 and `00` on B1 with the internal pull-ups
enabled. A mixed reading leaves the Apple bus interface inactive. The
FPGA leaves V18 and Y20 high-impedance until it receives a valid board ID.
A3 and B1 tie PUDC_B high, which disables the global configuration pull-ups.
A3's resistors disable both translator groups while those pins float.
B1's resistors disable the main transceivers and pass the incoming
DMA grant. B1's U633 and U733 also keep the main transceivers off until
Apple 5 V passes the hardware supervisor delay.

On B1, a physical DMA request waits for the incoming grant and clock
activity. The arbiter commands DMA OUT to block four fabric clocks
(30 ns) before it asserts /DMA, allowing for the U334/U434 path and
FPGA pad skew. Handback
waits for the /DMA sense path to read high. A 512-cycle watchdog at
133.333 MHz cancels ownership after about 3.84 µs without a PHI0 edge.
It only governs physical DMA. ONE//e isolates the physical bus and can
run without an Apple clock.

The board ID controls the pad wiring and DMA arbitration. Host detection
still controls Apple model permissions. Keep the existing
[IIgs safety profile](README_IIGS_SAFETY.md) for a physical IIgs on either
board. The default B1 slot-7 setup learns its physical slot from a
qualified /IOSEL access. The B1 IIgs slot-3 setup retains the virtual
$C7 bootstrap with C02D and /M2SEL qualification. An expansion-window
response also requires /IOSTRB and an unambiguous owner.

## Installation and recovery

- **A3 with Golden B2.0.6.** The Appletini firmware manifest keeps the
  same layout. Use the normal [SD updater or serial recovery](README_BOOT_UPDATE.md)
  with the common `FIRMWARE.BIN`. The updated Golden still allows A3
  legacy recovery and multiboot.
- **Blank B1.** Start with erased QSPI. Select JTAG boot with S116 DIP2
  alone ON. Use `scripts/program_boot.bat` with the compatible
  `BOOT.BIN` at flash offset zero. Program the same `FIRMWARE.BIN` as A3
  with `scripts/program_firmware_slot.bat`, or install it through the
  compatible Golden SD or UART recovery monitor. Return all S116
  switches to OFF for normal QSPI boot. B1's SD connection supports the
  Golden updater after QSPI startup. The Zynq BootROM cannot boot
  directly from that SD connection.
- **Provisioned B1.** Use compatible Golden to install or recover
  Appletini firmware. Golden checks the application marker and the
  bitstream's AXSS ID before selecting a PL image. B1 requires a
  compatible Appletini image in its firmware slot. Legacy recovery
  images and the Multitini slot are for A3. B1 Golden self-update
  requires a compatible, PL-free Golden and a verified B1 fallback.

The Golden image contains no PL, and the FSBL can load the common
application bitstream before the board handshake because the FPGA
starts with its bus interface inactive. The B1 boot guarantee starts with
compatible Golden at flash offset zero. Use JTAG to restore erased or
untrusted flash. A directly programmed legacy boot image can reach the
Zynq BootROM before the compatible Golden check runs. If the FSBL loses
access to a partition after Golden has verified it, the FSBL requests a
forward BootROM scan. Power cycle to return to Golden. Use JTAG if
Golden itself cannot start.

## Build and audit

Follow the [standard build flow](scripts/SCRIPTS_README.md) in Vivado and
Vitis. Use the timing run printed by `build_and_export_xsa.tcl`. The
normal export gate requires at least +0.050 ns of setup WNS, nonnegative
hold and pulse-width slack, and no failing or unconstrained internal
endpoint.

```powershell
vivado -mode batch -source scripts/create_project.tcl
vivado -mode batch -source scripts/build_and_export_xsa.tcl
vitis -s .\scripts\create_vitis_workspace.py
```

In the example, set `$run` to the new passing run's directory. Keep both
candidate packages in a separate output directory. Pass the bitstream
explicitly to prevent fallback to a retained Vitis copy.

```powershell
$run = '.timing_runs\<passing-build-id>'
$ws = '.\vitis_workspace'
$out = '.\build\a3b1-review'
$platform = "$ws\appletini_platform"
$fsbl = "$platform\export\appletini_platform\sw\boot\fsbl.elf"
$frontend = "$ws\frontend\build\frontend.elf"
$golden = "$ws\bootloader\build\bootloader.elf"
$bit = "$run\appletini_yarz_top.bit"
$xsa = "$run\appletini_yarz_top.xsa"
New-Item -ItemType Directory -Force $out
scripts\make_firmware_bin.bat "$out\FIRMWARE.BIN" $fsbl $bit $frontend
scripts\make_boot_bin.bat "$out\BOOT.BIN" $fsbl $golden

python scripts/audit_firmware_release.py `
    --firmware "$out\FIRMWARE.BIN" --fsbl $fsbl --frontend $frontend `
    --bitstream $bit --xsa $xsa --candidate-dcp "$run\candidate.dcp" `
    --run-manifest "$run\manifest.txt" --version F1.3.12dev1 --boot-version B2.0.7 `
    --platform-xsa "$platform\hw\appletini_yarz_top.xsa" `
    --platform-xsa "$platform\export\appletini_platform\hw\appletini_yarz_top.xsa" `
    --core1-elf "$ws\frontend_core1\build\frontend_core1.elf" `
    --core1-blob "$ws\frontend\src\core1_blob.bin" `
    --golden "$out\BOOT.BIN" --golden-elf $golden --output "$out\FIRMWARE_AUDIT.json"
python scripts/test_a3b1_boot.py --images "$out\BOOT.BIN" "$out\FIRMWARE.BIN"
```

The package audit compares the flash layout, application PL payload,
linked programs and build inputs. The boot policy test compiles the
production validators with a native GCC or Clang. It can run under
Ubuntu in WSL with the two package paths expressed as Linux paths.

## Timing and measurements

The B1 bus budget includes up to 6.3 ns through the LVC245A, 8.5 ns
to enable it, 7.5 ns to disable it, 5.1 ns through the LVC541A strobe
and clock buffer, 3.6 ns through the LVC07A assertion driver, and
5.4 ns through the LVC2G17 input buffer. U434 adds the SN74AHCT1G08 gate
delay to the DMA OUT path. Check the pad path against the earliest
clock arrival as well as late address, control and data inputs.
Measure reply setup and direction turnover on both boards. Static
timing reports cover the FPGA. The external delays, shared-line rise
times and supervisor sequencing require bench measurements.
[U434 data sheet](https://www.ti.com/lit/ds/symlink/sn74ahct1g08.pdf)

### B1 probe points

Use the connector extender for the 5 V side and low-capacitance probes
for bus release measurements. The B1 PDF sheets 32–34 and netlist give
these points.

| Signal | Probe point |
| --- | --- |
| PHI0 (`A2BUS.CLK`) | TP133, J132 pin 40, or U533 pin 7. See the FPGA-side clock at U533 pin 13, ball Y18. |
| OE_EN | R1433 pin 1 or U733 pin 2, ball V18. |
| BUS_GOOD and XCVR_OE# | TP433 and TP533 respectively. XCVR_OE# also goes to pin 19 of U133, U233, U333 and U433. |
| Incoming DMA grant | J132 pin 27, R1334 pin 2 or U434 pin 1. See the FPGA-side sense at U734 pin 6, ball Y13. |
| Outgoing DMA grant | TP434, J132 pin 24 or U434 pin 4. Probe R2334 pin 1 or U334 pin 13 for FPGA DMAO_EN, ball Y20. |
| FPGA /DMA release command | R1934 pin 1 or U334 pin 3, ball T22. |
| Physical /DMA | J132 pin 22, R834 pin 2 or U334 pin 4. See the FPGA-side sense at R434 pin 2, ball V19. |
| Address and R/W driver direction | R233 pin 1 or pin 1 of U233, U333 or U433, ball U17. |
| Data driver direction | R133 pin 1 or U133 pin 1, ball V17. |
| Apple reset hold | R1534 pin 2, ball W20. See the physical /RESET at TP334 or J132 pin 31. |
| Slot strobes | J132 pin 1 for /IOSEL and pin 20 for /IOSTRB. Probe U533 pin 11 and pin 18 for the corresponding FPGA inputs. |

### A3 bench procedure

1. Cold boot on a supported Apple II. Confirm board ID `11`, host
   identification, Apple reset hold and release, and startup menu access.
   During configuration check that V18 and Y20 follow their board
   resistors. Check that the normal A3 main and auxiliary enable levels
   return after startup.
2. Read the card's slot ROM and expansion ROM with a second slot card
   present. Confirm both cards can use the shared window in turn.
   Exercise DMA on a host that allows it, then check IRQ timing and DMA
   handback. On a physical IIgs verify that the existing restrictions block
   physical DMA, even when the same feature can use memory in ONE//e.
3. Check that the activity interlock rejects ONE//e while the host is live.
   Enter ONE//e with PHI0 absent and verify that the drivers stay off.
   Restore PHI0 and check that the guard stops ONE//e. Compare audio
   phase and RGB output to F1.3.11. Test white, black and each primary
   color. Repeat after a warm restart and a firmware-controlled restart.

### B1 bench procedure

1. Cold boot from the compatible images. Observe the 3.3 V rail, Apple
   5 V, BUS_GOOD, PS reset and Apple /RESET on repeated starts. U633's
   12–28 ms bus delay and the PS supervisor's 120–280 ms delay are
   independent. Expect OE_EN low while the FPGA pins float and
   XCVR_OE# high until the hardware and FPGA both allow bus access.
   Check that W20 releases the Apple only when the firmware is ready.
2. With a second slot card present, start with host identity unset.
   Access the other card's $Cn page and its $C800–$CFFF window.
   Check that this card leaves data in receive mode. Then select this
   card through /IOSEL and read its expansion ROM using /IOSTRB.
   Check release at $CFFF, reselection of the other card, internal ROM
   accesses and /M2SEL on a physical IIgs.
3. On a host that permits physical DMA, hold the incoming grant low and
   request DMA. Confirm that T22 stays high and direction stays receive.
   With the inbound grant high, capture outgoing grant, T22, physical
   /DMA, PHI0 and both direction signals on acquisition and handback.
   DIR_A covers address and R/W together. DIR_D may turn around
   independently at a data boundary. Check for simultaneous driving,
   including when the transfer aborts, the grant disappears, PHI0 stops
   or the host resets. Verify that DMA OUT remains blocked through the
   release sequence and passes the grant afterward.
4. Measure T22 rising to physical /DMA rising through the receiver
   threshold. Record the time separately from the delay to DMA OUT.
   The roughly 0.9 µs estimate assumes a 9.1 kΩ pull-up, 200 pF and a
   2.0 V threshold. Record the observed loading and any change from
   adding a second card. On a physical IIgs keep physical DMA disabled.
   Use an isolated bus fixture to check this load case.
5. Capture a firmware-controlled reload at the same points. Check the
   order of direction parking, open-drain release, DMA grant handback
   and OE_EN disable. Check the inactive levels through configuration
   and the board-ID handshake. Test ONE//e without PHI0 and verify
   there is no physical request or drive when its emulator runs.
6. Test DVI black, white and one channel at a time. Full-scale active
   channels should use all eight bits. Both schematic exports put the
   low color bits on the same pins. Test stereo audio with the same
   in-phase signal on each channel and read DAC register 05H as `0x00`.
   Check USB peripherals and the console through J127.

### RAM checks on both boards

F1.3.11 already divides the logical PSRAM byte address by two in
`psram_driver.sv`. Each eight-byte line uses four bytes on each 8 MB chip.
The capacity simulation checks both chip addresses and distinct data
patterns at `0x000000`, `0x7FFFF8`, `0x800000` and `0xFFFFF8`. It also
checks soft-switch translation with the 8 MB and 16 MB options.

On the bench, select 16 MB RamWorks and use the memory diagnostic to
write and reread different patterns in auxiliary banks on either side
of 8 MB and in the last auxiliary bank. Use a disposable test session
for raw PSRAM writes at the four line addresses above. Repeat with the
8 MB compatibility option and confirm that out-of-range bank writes
leave the selected bank unchanged.

## Verification

Vivado Simulator passed the RamWorks capacity, PSRAM handshake and
ownership, and 11 IIgs bus benches. The physical NTSC/PAL reset timing
bench and ONE//e joined-bus bench passed. The IIgs PS policy regression
passed all nine cases. The Golden boot policy, metadata diagnostics,
TURBO configuration checks and frontend multiboot tests passed with
GCC. The multiboot test checks the park request before restart and a
timeout that leaves restart blocked.

The AD8088 pin-level simulation exercised 6,197 DMA sessions on A3 and
6,196 on B1 with no ghost writes. Both gave the host at least three
whole recovery cycles. The B1 model adds an artificial 120 ns rise delay
to check that DMA OUT waits for the physical /DMA sense path. The full
TransWarp pin-level session also passed through both board models.

The vTW USB joystick bench stops at its incidental $C07x trigger check.
The same assertion fails in a separate simulation built from the
F1.3.11 sources.

The bench steps above are pending on physical A3 and B1 boards.
The simulation gives no measurement of the B1 supervisor delay, bus
turnaround, electrical contention or /DMA rise time.
