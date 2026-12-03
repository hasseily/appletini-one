# Appletini ONE A3 and ONE+ B1 candidate

The comparison point is F1.3.11 at `d225b7512e7b1fdf7162a1d90a55e4ef2927ad9d`.
That release shipped with Golden B2.0.6. The B1 drawings and
`AppleTini ONE.NET` define the B1 connections. Karl's firmware note used
F1.3.6 as its starting point. Both boards use one application bitstream
and one F1.4.0dev2 firmware package. B1 requires Golden B2.0.7.

## F1.4.0dev2 review candidate

The slot-7 boot ROM now answers qualified bus cycles while another card
holds `/DMA` low. The ROM can read its owned C8 window and write the
host report. The physical master arbiter still requires a legacy host
report. The A3 and B1 pad tests cover slot-7 entry, host identification,
SmartPort handoff, and idle Appletini master drivers under external DMA.

Vivado 2025.2 built clean commit `e2796fb9c133db4bfa7425bfbfd7d670b605dc96`
in full run `20261203T203227Z-e2796fb9-full` with a temporary 0.800 ns
setup margin. At nominal constraints, setup slack was **+0.052 ns**, hold
was **+0.044 ns** and pulse width was **+0.265 ns**. All three failing
endpoint counts were zero. Route, bus-skew and constraint checks passed.
The tightest path runs from the boot menu's machine ID bit 0 to DIR_D
(V17) against its 10.000 ns limit. PHI0 to DIR_D took 7.465 ns against
8.000 ns. The other full route used a 1.000 ns implementation margin
and reached +0.004 ns setup. The normal release flow requires at least
+0.050 ns and rejected that route.

| Review file in `build/a3b1-f1.4.0dev2/review` | SHA-256 |
| --- | --- |
| `FIRMWARE.BIN` | `7eb3d07bf638d22747678bce556f91c4961a8efa0f0eb80098b2aecc3a6a15fe` |
| `BOOT.BIN` (Golden B2.0.7) | `e8662455c1b3a7841dcec5e1f842b4efec8cdc1deba3a6ad8256ea6bc93f3316` |
| `appletini_yarz_top.bit` | `6eb40c8a07b99f90b4dec52e661a676a063fc6a61e95ac4b741fc3ed29eb6853` |
| `appletini_yarz_top.xsa` | `d5c60b00acf2d25f2cfa81b95bf566f0d30ff6b323965bc3f7cf31751e15ccfd` |

Regenerating the bitstream from the routed checkpoint reproduced all
2,646,736 FPGA configuration bytes in the XSA and `FIRMWARE.BIN`.
Both Vitis platform copies matched that XSA. The audit also matched
the frontend and its CPU1 image. The B2.0.7 Golden from dev1 accepts
dev2. The rebuilt Golden has the same FSBL; its bootloader differs
only in the UART firmware label and the GNU build ID. The stock F1.3.11
Golden installed dev2 on simulated A3 flash.

The slot and IIgs safety regressions passed. The wider vTW suite
reproduced the known USB joystick result of 29 triggers out of 30.
Physical cold boots with TransWarp and measurements on A3 and B1 are
pending. [External TransWarp bench procedure](#external-transwarp-cold-boot-on-a3-and-b1)

## F1.4.0dev1 build baseline

Vivado 2025.2 built the review image from clean commit
`6735d49698cac58dbcbf9a646ac588fc5056b3fb`, full run
`20261203T190321Z-6735d496-full`, with a temporary 0.800 ns setup margin.
This build preserves a II or II+ key pressed before the machine probe.

| Routed result at nominal constraints | Worst slack | Release minimum |
| --- | ---: | ---: |
| Setup | +0.480 ns | +0.050 ns |
| Hold | +0.045 ns | 0.000 ns |
| Pulse width | +0.265 ns | 0.000 ns |

The limiting path runs from the fabric reset register to the B1 T22
`/DMA` command. It meets its 10.000 ns limit at 9.520 ns including clock
insertion. All endpoint counts for failed setup, hold and pulse width are
zero. The route and bus-skew checks passed. Vivado reported zero missing
constraint objects and zero unconstrained internal endpoints.

The first routes missed setup at the Apple control pads. The revised RTL
registers B1 validity when the handshake completes, qualifies the individual
DMA ownership requests, and puts the physical output interlock on the final
data-direction LUT. PHI0 still goes directly to that LUT. A second full route
of the same source with 1.000 ns temporary margin passed at +0.056 ns.
Both clean builds reproduced the setup and hold slack of their respective
routes from before the boot ROM correction.

| Routed FPGA path | Delay | Limit |
| --- | ---: | ---: |
| PHI0 to DIR_D | 7.384 ns | 8.000 ns |
| DMA IN to the T22 /DMA command | 8.425 ns | 10.000 ns |
| DMA IN to DIR_A | 8.528 ns | 10.000 ns |
| DMA IN to DIR_D | 8.964 ns | 10.000 ns |

Vitis rebuilt the FSBL, Golden and both ARM applications from the selected
XSA. The package audit matched the firmware's PL partition to the new
bitstream, matched both platform XSA copies and verified the CPU1 image
embedded in the frontend. Golden B2.0.7 contains only the FSBL and Golden
bootloader. The stock F1.3.11 Golden installed this firmware in simulated
A3 flash. The B1 validator accepted the new images and rejected the stock
release images.

The review folder includes the XSA used by Vitis. Reopening its matching
routed checkpoint reproduced +0.480 ns setup slack. Regenerating the
bitstream from that checkpoint reproduced every configuration byte in the
XSA and in `FIRMWARE.BIN`. See `XSA_AUDIT.txt`. A separate check compared
all 512 bytes of the factory C8 ROM in the routed FPGA and all 512 bytes
of the ARM startup ROM in the packaged frontend against their respective
assembly outputs. See `KEYBOARD_ROM.txt`.

| Review file in `build/a3b1-f1.4.0dev1/review` | SHA-256 |
| --- | --- |
| `FIRMWARE.BIN` | `06dbaafb0216477f233deccd5dd39c97dc91d5715d526a8de4a1a196d5192246` |
| `BOOT.BIN` | `3c7034c0f0d166888a99f7fb028e01ee39457d270a7c023dd594bb63ec7108d9` |
| `appletini_yarz_top.bit` | `a95a78783b544dda6dd3e7b93578e5ce35ef27da9bf14315075e5b95f45f8f88` |
| `appletini_yarz_top.xsa` | `cc2706fd1d07dc0c56c06c61e5f4f25d32d992de6fbc6359890e749278cd7249` |

Simulation covers first C7 replies, SmartPort discovery and GS grant
pass-through on both revisions. The board procedures below cover driver
turnaround, physical /DMA rise, power-up and native video placement.
[Slot and CPU test results](README_IIGS_VALIDATION.md#a3b1-automatic-slot-selection)

### Timing options for the next build

Start with a clean full build of the **current RTL** using the normal
Vivado 2025.2 release profile, eight worker threads, and the existing soft
`pblock_dir_twins`. Dev1 reached +0.480 ns at both `e7fc078` and
`6735d49`. Dev2 used the same settings. The results below are worst
setup slack after the flow restored the nominal constraints.

| Temporary implementation margin | Direction-register pblock | Dev1 | Dev2 |
| ---: | --- | ---: | ---: |
| 0.800 ns | Soft (release default) | +0.480 ns | +0.052 ns |
| 1.000 ns | Soft | +0.056 ns | +0.004 ns |
| 0.800 ns | Hard (separate dev1 experiment, `d38cff91`) | +0.318 ns | Untested |

1. **Try the 0.800 ns soft run first.** From a fresh PowerShell session
   with the Vivado project created, run the commands below. The release
   hook applies the fabric and Apple pad margin before placement, adds
   pixel margin after routing, runs one `AggressiveExplore` physical
   optimization, and restores nominal timing for signoff.

   ```powershell
   $env:APPLETINI_FULL_BUILD = '1'
   $env:APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS = '0.800'
   vivado -mode batch -source scripts/build_and_export_xsa.tcl
   ```

2. **Choose the next change from the failing or lowest-slack paths.**
   Compare the start register, endpoint, logic delay and routing delay in
   `.timing_runs/paths.csv` and the run's `timing_summary.rpt`. Dev1 was
   limited by reset to T22. Dev2 was limited by host ID to V17. When a
   control pad dominates, check that the direction-register replication
   hook still reaches its source. Dev1 produced 39 twins. The RTL changes
   in `e7fc078` registered B1 validity at the handshake, qualified each
   DMA ownership request separately, and put PHI0 and the output interlock
   directly on the final DIR_D LUT.

3. **Compare one option per full run on the same source.** Try 1.000 ns
   with the soft pblock. If routing to the control pads dominates, also
   try 0.800 ns with `set_property IS_SOFT FALSE $area` on
   `pblock_dir_twins` in `scripts/replicate_direction_sources.tcl`,
   keeping its existing region. Record the margin and bitstream hash
   with the result. If a candidate needs a specific minimum, set
   `APPLETINI_MIN_SETUP_SLACK_NS` separately. That sets the export gate.
   Compare final routed WNS, hold, pulse width, constraint and route checks
   at the same nominal 10 ns control-pad and 8 ns PHI0-to-DIR_D limits.

## F1.3.12dev1 build baseline

Vivado 2025.2 exported the common A3/B1 application from clean commit
`348ca2f5e4daa4c4c8145f6628f029213cb61b04` in full build
`20261202T135634Z-348ca2f5-full`. It ran synthesis and implementation
from scratch with eight threads and a temporary setup margin of 0.800 ns.
The next clean full build, `20261202T143528Z-348ca2f5-full`, reproduced
all three slack values and the exact FPGA configuration payload. The review
package uses the first build.

| Routed result at nominal constraints | Worst slack | Release minimum |
| --- | ---: | ---: |
| Setup | +0.078 ns | +0.050 ns |
| Hold | +0.041 ns | 0.000 ns |
| Pulse width | +0.265 ns | 0.000 ns |

Vivado reported zero failing endpoints, unconstrained internal endpoints,
missing constraint objects and route errors. Bus skew passed. The limiting
setup path runs from bit 1 to bit 4 of the Disk II drive 0 bit-position
counter on the 7.499 ns fabric clock. All 27 DVI data and sync outputs
use distinct package-matched I/O registers.

F1.3.11 shipped at +0.214 ns setup slack. Its TURBO fixes moved address
selection earlier and shortened cache write paths. This candidate also
prepares the PSRAM command before the half-cycle pin launch, registers the
TURBO tag match, keeps DMA arbitration out of the IIgs slave data select,
and extends F1.3.11's local register replication to seven Apple control pads.

| Routed FPGA path | Delay | Limit |
| --- | ---: | ---: |
| PHI0 to DIR_D | 6.987 ns | 8.000 ns |
| DMA IN to the T22 /DMA command | 8.048 ns | 10.000 ns |
| DMA IN to DIR_A | 8.668 ns | 10.000 ns |
| DMA IN to DIR_D | 9.174 ns | 10.000 ns |

The smallest fabric-to-control-pad slack was +0.223 ns at DIR_D. The
external buffers, supervisor delays and physical /DMA rise time require
the bench checks below.

The package audit matched the PL partition byte for byte to the exported
bitstream and checked both Vitis platform copies of the XSA. The firmware
includes the verified CPU1 image. The B2.0.7 Golden contains only the FSBL
and Golden bootloader. The production B1 boot validator accepted both
packages. SHA-256 identifies the review files below.

| File | SHA-256 |
| --- | --- |
| `FIRMWARE.BIN` | `588a0ef2996d4c1977a2a2301f3d5cf4ae1e5821429cb5da26d5bc7a229b5eac` |
| `BOOT.BIN` | `d4e17c0f6dcbf5d4100e4537b80415b224cc76e2346089da1af6cee2479936cc` |
| `appletini_yarz_top.bit` | `f12ef31d9aa8959d204c972ee6795543a9e2e846062cc626daaf92427260ddb8` |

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
board. B1 learns its physical slot from a
qualified /IOSEL access. Both boards can serve the slot-7 boot ROM
before the host or connector is known. SmartPort stays in logical slot 7.
On the GS set slot 7 to Your Card. Use slot 3 on ROM 0/1 or slots 1–6
on ROM 3 for native video. Boot and storage use the same policy in all
seven connectors. See the [slot tests and bench procedure](README_SLOT_DECODE_PLAN.md#verification-and-release).

## Installation and recovery

- **A3 with Golden B2.0.6.** The Appletini firmware manifest keeps the
  same layout. Use the normal [SD updater or serial recovery](README_BOOT_UPDATE.md)
  with the common `FIRMWARE.BIN`. The original F1.3.11 Golden code
  installed and selected the candidate in simulated flash. The online
  updater accepts stable versions and skips this development build.
  The updated Golden still allows A3 legacy recovery and multiboot.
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
$env:APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS = '0.800'
vivado -mode batch -source scripts/create_project.tcl
vivado -mode batch -source scripts/build_and_export_xsa.tcl
$runId = '<passing-build-id>'
python scripts/package_timing_firmware.py $runId
```

The packager builds Vitis from the named run's exact XSA, passes its
bitstream to Bootgen and writes `FIRMWARE.BIN` inside the run directory.
Use a short checkout path on Windows so that the ARM compiler can write
its BSP dependency files. Set `$run` to the passing run's directory.

```powershell
$run = Join-Path '.timing_runs' $runId
$ws = '.\vitis_workspace'
$platform = "$ws\appletini_platform"
$fsbl = "$platform\export\appletini_platform\sw\boot\fsbl.elf"
$frontend = "$ws\frontend\build\frontend.elf"
$golden = "$ws\bootloader\build\bootloader.elf"
$bit = "$run\appletini_yarz_top.bit"
$xsa = "$run\appletini_yarz_top.xsa"
scripts\make_boot_bin.bat "$run\BOOT.BIN" $fsbl $golden

python scripts/audit_firmware_release.py `
    --firmware "$run\FIRMWARE.BIN" --fsbl $fsbl --frontend $frontend `
    --bitstream $bit --xsa $xsa --candidate-dcp "$run\candidate.dcp" `
    --run-manifest "$run\manifest.txt" --version F1.4.0dev2 --boot-version B2.0.7 `
    --platform-xsa "$platform\hw\appletini_yarz_top.xsa" `
    --platform-xsa "$platform\export\appletini_platform\hw\appletini_yarz_top.xsa" `
    --core1-elf "$ws\frontend_core1\build\frontend_core1.elf" `
    --core1-blob "$ws\frontend\src\core1_blob.bin" `
    --golden "$run\BOOT.BIN" --golden-elf $golden --output "$run\FIRMWARE_AUDIT.json"
python scripts/test_a3b1_boot.py --images "$run\BOOT.BIN" "$run\FIRMWARE.BIN"
```

The package audit compares the flash layout, application PL payload,
linked programs and build inputs. The boot policy test compiles the
production validators with a native GCC or Clang. It can run under
Ubuntu in WSL with the two package paths expressed as Linux paths. Add
`--legacy-images` followed by the published F1.3.11 Golden and firmware
to check that A3 still accepts both and B1 rejects them.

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

### External TransWarp cold boot on A3 and B1

On a II, II+ or IIe, disable Appletini's virtual TransWarp and install
the physical TransWarp with logical slot 7 reserved for Appletini.
Cold boot once with Appletini in slot 3 and once in slot 7. Trigger on
the first `$C705` read and capture PHI0, R/W, data and slot pin 22
(`/DMA`). With TransWarp holding `/DMA` low, expect `$03` at `$C705`,
`$A9` on entry at `$C700`, the `A:APPLETINI` prompt, the correct host
ID and SmartPort boot. Check that DIR_A stays in receive. On B1 also
check that T22 stays released and DMA OUT follows DMA IN.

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

## Earlier A3/B1 validation

For the dev1 and dev2 slot and host tests see the [automatic slot validation record](README_IIGS_VALIDATION.md#a3b1-automatic-slot-selection).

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
This checkout and F1.3.11 both count 29 of the 30 expected triggers.
In both runs all four paddles were active, USB polling was off and the
CPU stayed at the selected TURBO speed. All four paddle speed calibration
cases passed before that check.

The Disk II suite passed its seven timing benches, including physical
bus access, WOZ read/write and the TURBO speed matrix. All 20 standard
disk image checks and 66 WOZ checks passed.

The bench steps above are pending on physical A3 and B1 boards.
The simulation gives no measurement of the B1 supervisor delay, bus
turnaround, electrical contention or /DMA rise time.
