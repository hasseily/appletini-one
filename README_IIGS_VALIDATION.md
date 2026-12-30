# Apple IIgs support validation

**The Apple IIgs requires ONE+ (B1).** We support the original ONE (A3)
only on the Apple //e. Some simulations also run the shared logic with
an A3 board model to check bus isolation and host detection.

The IIgs menu calls the uncapped speed **TURBO**. Earlier tests call it
**Max** or **Max (cached)**. All three names refer to saved preset 0.

## Boot prompt and GS/OS settings

- The boot timer runs at about 133 MHz. The old comparator treated
  "Wait for key" ($FFFFFFFF) as a finite delay of about 32 seconds.
  The FPGA now excludes both that value and "Open menu" ($FFFFFFFE)
  from expiration. The ROM still distinguishes them. The XSim test
  in tb_boot_menu_iigs_policy.sv checks rollover, A and Escape, both
  timed delays and transition from a temporary USB hold.
- On a powered IIgs, check that the prompt still accepts A or Escape
  after two minutes. Check both timed choices separately.
- GS/OS uses native IIgs RGB. The GS/OS panel leaves legacy decoder
  settings alone. Hide the border after selecting the border color fill.
  Show and hide the bezel and debug overlay separately. Enable the
  border again and confirm that fill hides both. Choose Bezel around
  the border to restore the saved choices.

## Reboot card on a physical IIgs

**Boot Settings → Golden updater → Reboot card** saves media and settings,
checks the Golden boot address, then stops any running GS accelerator.
The FPGA can refuse RESET during a SmartPort transfer. The ARM checks
the RESET pin and retries once after 10 ms. It then parks the board
before stopping CPU1. Park keeps RESET low and returns the DMA grant.
This path leaves the startup firmware choice and legacy DMA policy alone.

- Run `python scripts/test_multiboot_frontend.py` for native and accelerated
  reboots, failed saves, a busy probe, a missed RESET and park failures.
- Run `python scripts/test_slot7_pads.py` to check the physical RESET
  input, DMA grant and board park acknowledgment in simulation.
- On a board, use an SD card with no pending updates. Try Reboot card
  from the initial prompt, then from a running system with acceleration
  off and on. Check the Golden startup log and saved boot choice each
  time. Finish all disk writes before each reboot.

## About updates on a physical IIgs

- Run `python scripts/test_online_update_main.py` and
  `python scripts/test_golden_about_menu.py` for both slot 1 settings,
  confirmation, cancellation, staged retries and the boot menu restriction.
  Run `python scripts/test_online_update.py` for download, verification,
  conflicting SD files and cleanup.
- Run `python scripts/test_multiboot_frontend.py` for the GS reboot after
  either firmware download. Losing the menu during command drain or SD
  sync must cancel the reboot before the accelerator stops.
- On B1 hardware, start with no pending firmware files and a compatible
  Golden. Enable Ethernet. In the initial menu, try a version check with
  slot 1 set to Printer, then Your Card. Cancel and retry. Confirm that
  About offers Golden updates when RESET is available. After boot, open
  About again and verify it directs you to the initial menu.
- Run `python scripts/test_golden_menu_runtime.py` for both local and online
  Golden updates. The host test injects failures during media sync,
  preflight, RESET, park, trial programming and the final reboot. It checks
  that a failed park prevents trial writes and that a failed reboot restores
  the old boot register. The test models the flash and connector.
- On a B1 IIgs with a compatible older Golden, enter **About** in the
  initial menu. For the local test, disable Ethernet and put `BOOT.BIN` in
  the SD root. Select **Update Golden Boot...**. For the online test, start
  with an older Golden, enable Ethernet, remove pending update files and
  select **Update boot...** when a newer stable image is available. Check
  Cancel first. After confirmation, keep power on through both reboots.
  Check the UART log for trial verification and primary repair, then check
  `BOOT.OK`, the Golden version in About and the saved startup choice.
- When a newer stable release is available, install one product at a
  time from the initial menu. Verify the product and version in Golden's
  log, check that the saved startup choice still boots, and check both
  versions in About. Include a first Multitini install on a spare card.

## IIgs RAM cache

Run `python scripts/test_gs_dma_probe.py --phi975`. The L2 bench fills
all 512 lines, reads them back in reverse order without a PSRAM request,
then forces two banks into the same slot. It checks delayed PSRAM grants
and replies, CPU writeback, paced accesses, aborted and completed
SmartPort writes, split RAMRD/RAMWRT, all sixteen 4 KiB graphics regions
and a new takeover. The boot bench runs both RAM sizes and both video modes.

Run `python scripts/test_vtw.py` to check that a stalled line request
keeps its data. The GS allows one blocking request at a time, so the CPU
holds its outgoing line, incoming line and RAM map in registers. The
test changes the reply inputs outside the valid clock and sends cache
invalidation notices before and with a reply.

Run `python scripts/test_vtw_video_path.py` to check the //e mirror
against its reference and switch the same RAM between both hosts.
XSim matched 1,338,990 //e cycles. The shared test counted two
65,536-byte GS clears and eight graphics writes. Only the three //e
writes reached the //e mirror output. The test checks both sides of
`$7FFF/$8000` in banks `$E0` and `$E1`, stalls the renderer and checks
that the next takeover sees no stale bytes.

Vivado synthesis outside the full design gave these block counts.

- `vivado -mode batch -source scripts/test_gs_cache_resources.tcl`
  used four RAMB36E1 blocks for GS text, ROM cache, boot trace and L2
  data, plus one RAMB18E1 for L2 tags.
- `vivado -mode batch -source scripts/test_vtw_video_resources.tcl`
  connected GS fast RAM to the //e mirror. The mirror and GS graphics
  together used 36 RAMB36E1 blocks. GS text and L2 added two full
  blocks and one half block. Sharing graphics saves 18 full blocks.

## Slow RAM in PSRAM

Run `python scripts/test_gs_dma_probe.py --phi975`. On ROM 01 and 03 the
loader must copy 28,672 bytes of slow RAM after the ROM. The test checks
the address and value of every byte, the gaps around video memory, a
wrong bus select and startup without the bank latch. The full boot must
preserve the native ROM 01 text-page setting through the slow memory
reads at `$BFD7` and `$BFD9`.

The 65816 fixture writes a jump vector in `$E1/0000`, then calls it 128
times with `JSL $E10000`. Each call reads the vector, two bytes in
`$E1/0312` and `$E0/1D22`, and returns. The guest must cross a native
handback, get the expected result each time and make no motherboard
access to those bytes. The control run uses physical RAM and counts
774 transfers, including six setup stores. The local path needs three
PSRAM reads to merge the partial stores and three writes. All later
refills hit the L2. The fixture times the 127 intervals between entries.
At Max with 975 ns PHI0, the average fell from 1.312 µs on dev71 to
0.862 µs with L2 on both ROM revisions. XSim measures this loop without
the SANE floating-point code. Use Benchmark 5.2 tests 3 and 4 for a
board comparison at the same acceleration and mirroring settings.

## Expansion data and retired cycles

Run `python scripts/test_gs_dma_probe.py --phi975`. The motherboard
cache bench checks bank tags, code and data sharing, store invalidation,
empty-socket readback, all-bank shadowing, SmartPort and competing DMA.
At Max the boot bench counts each CPU advance once and each accepted
address fold once more. It checks the result in `GS_RETIRED_CYCLES`,
including stops in `WAI` and `STP` and a fresh start. For ROM 01 and 03
it runs the same map test with folding off, with same-word folds only
and with cross-word folds too. The traces include
the operand read that shares an opcode edge. Both the expanded memory
trace and the guest cycle total must match.

Run `python scripts/test_vtw.py` for the island tests. They check cold
and warm ROM lanes, a change of ROMBANK, the last byte of a word,
the CFFF release, fixed ROM at the same offset, a fixed speed and a
guest slowdown. They also hold off folding for one warm pass in RAM
and ROM, then check that it resumes on the next pass.

With a 975 ns PHI0 period, the simulated loop in bank `$02` read a
byte in bank `$03` and stored a byte in bank `$00` on each pass. Over
64 warm passes both controllers took 1,152 guest cycles. The dev65
controller made 64 physical data reads and reached 0.537 effective MHz.
The dev66 controller hit on all 64 reads and reached 6.453 effective
MHz. Both runs made 64 physical stores. This loop measures repeated
cross-bank reads in simulation. Actual speed depends on the workload.

Run `xsdb scripts/measure_gs_speed.tcl --self-test` to check wrap and
sample rejection offline. Omit `--self-test` to measure a running dev66
card over JTAG.

## IIgs Max operand folding

XSim ran the same guest code on dev80 and dev81 with 14 MB of fast RAM,
private graphics, 975 ns PHI0 and a 7.5 ns fabric clock. The table shows
warm fabric clocks. All expanded memory traces and guest cycle counts
matched. These windows exclude boot and external bus traffic.

| Workload | dev80 | dev81 | Guest cycles | Less time |
|---|---:|---:|---:|---:|
| Speedo 1.02, 42 instruction loops | 361,329 | 347,091 | 269,388 | 3.94% |
| 8,192 stores, bank `$00` | 119,900 | 110,684 | 90,144 | 7.69% |
| 8,192 stores, bank `$02` | 119,900 | 110,684 | 90,144 | 7.69% |
| 1,024 graphics writes and readbacks at PC `$8000` | 54,124 | 54,124 | 21,504 | 0% |
| Same code at PC `$8001` | 54,124 | 51,740 | 21,504 | 4.40% |
| 1,024 fixed ROM iterations at `$FF/F900` | 33,792 | 27,648 | 17,408 | 18.18% |

The 42 loops include loop overhead. Of those, 36 ran faster and six
took the same time. At `$8000` the long STA and CMP opcodes both fell
at the end of a word. Shifting the loop by one byte let both fold.
The ROM loop folded two direct-page loads and an absolute load per
iteration. Each saved two fabric clocks. These tests measure specific
loops in simulation. Use a real machine for application timings.

The 128-call dispatcher test took 723.96 ns per call on dev80 and
694.19 ns on dev81 for both ROM 01 and ROM 03. Turning folding off on
dev81 restored the dev80 time. The physical RAM control took 18,678.54
ns per call on both builds.

The dev81 whole-card route kept the shared 7.499 ns clock. The first
route had 4 ps of setup slack at the board limits. Three extra physical
optimization passes raised setup slack to 59 ps. Hold slack reached
48 ps and pulse width slack reached 265 ps. Vivado used 41,536 LUTs
and 118 of 140 block RAM tiles. The //e tests matched dev80 clock for
clock.

### Max across four-byte words

XSim repeated the same tests on dev81 and dev82 and added a second
placement of the ROM loop. Each PC marks the start of a loop. The
counts measure fabric clocks after warm-up.

| Workload | dev81 | dev82 | New folds | Less time |
|---|---:|---:|---:|---:|
| Speedo 1.02, 42 instruction loops | 347,091 | 342,807 | 4,284 | 1.23% |
| 8,192 stores, bank `$00` | 110,684 | 108,632 | 2,052 | 1.85% |
| 8,192 stores, bank `$02` | 110,684 | 108,632 | 2,052 | 1.85% |
| 1,024 graphics writes and readbacks at PC `$8000` | 54,124 | 51,740 | 2,048 | 4.40% |
| Same code at PC `$8001` | 51,740 | 51,740 | 0 | 0% |
| 1,024 fixed ROM iterations at `$FF/F900` | 27,648 | 27,648 | 0 | 0% |
| Same code at `$FF/F903` | 31,744 | 27,648 | 2,048 | 12.90% |

Fifteen Speedo loops ran faster and 27 took the same time. The empty
and NOP controls also matched. All seven expanded traces matched over
532,036 guest cycles, including both controls. Dev82 credited 480,486
CPU advances and 51,550 folds. Of the 12,484 new folds, 6,490 crossed
an eight-byte line. The dispatcher still took 694.19 ns per call on
both ROM revisions. These are simulation results.

The dev82 whole-card build kept the shared 7.499 ns period. Its three
first routes missed setup by 100, 549 and 254 ps at the board limits.
Further routing and physical optimization on the third design gave
60 ps of setup slack, 51 ps of hold slack and 265 ps of pulse-width
slack. The paths into and out of the new registers had at least 81 ps
and 137 ps of setup slack, respectively. Vivado used 41,516 LUTs and
118 of 140 block RAM tiles.

## Direct IIgs DMA bank changes

`tb_gs_motherboard_cache` tracks the DMA bank from the bus pins. It
checks the selector byte and counts handbacks for CPU and SmartPort
requests. The `$00` to `$E1` case took one extra handback on dev64.
The test also covers direct entry into expansion RAM and ROM, native
returns from both, flat low banks, and the 64-cycle SmartPort limit.
The boot fixture injects a competing DMA write on return from bank
`$02` so it still tests cache invalidation after a real handback.

With a 975 ns PHI0 period, the motherboard RAM boot fixture counted
176 quiet returns on dev64 and 117 on dev65. Both runs detected the
one competing DMA grant. These counts measure the synthetic boot in
XSim. GS/OS boot time still needs a board test.

## IIgs motherboard RAM cache and DMA handback

Two physical IIgs captures with dev63 at Max and motherboard RAM showed
507 pairs of `$BFD4` and `$BFD5` reads and no slot-selected write to
`$C037`. The native helper still executes that store. The bank-loop
fixture now hides the store from the slot and lets the native CPU finish
`$BFD5` before the DMA grant. The old fixture stalled on the request
and repeated the last poll at release.

With that bus model, dev63 timed out on the bank `$02` test and made
10 extra reads on the bank `$01` test. In XSim, dev64 retained the cache
on every clean handback. Each 832-cycle loop made 64 physical stores
and zero physical reads after warmup. Bank `$02` ran at 4.661 guest
cycles per microsecond and bank `$01` at 5.432 with a 975 ns PHI0
period. Physical speed and third-party DMA still need a board test.

### Earlier simulations with a visible bank reset

These XSim runs use Max, motherboard RAM and a 975 ns PHI0 period.
Each loop ran 64 times after warmup. Rates count guest cycles per
microsecond. The address, VPA, VDA, R/W and data traces matched dev62
byte for byte. The two bank tests run a 13-cycle loop in the indicated
bank and increment a byte at `$00/0050`.

| Loop | dev62 | Write-through and quiet handback |
|---|---:|---:|
| Speedo mixed | 0.538 | 4.225 |
| Speedo register | 0.656 | 17.287 |
| Bank `$01` code | 0.097 | 5.398 |
| Bank `$02` code | 0.097 | 4.610 |

The mixed loop still sent all 448 stores to the motherboard. Physical
reads fell from 3,392 to 38. The synthetic GS boot test ran the same
22,957 guest cycles in 59.11 ms, down from 82.48 ms. It includes
SmartPort, Sound GLU and interrupt checks. These measurements do not
predict a GS/OS boot time. A physical IIgs and an independent DMA card
still need to confirm the gains and the handoff behavior.

### Regression tests

Run these checks from the project root.

- `python scripts/test_apple_b1_bus.py` checks incoming grant loss,
  downstream /DMA, a late release and recovery on the next clean grant.
- `python scripts/test_gs_dma_probe.py --phi975` runs the B1 arbiter
  with the GS cache, checks stack and zero-page stores, split main/aux
  mapping, direct bank switches, expansion code, NMI, unexpected host
  activity, hidden and visible bank resets, out-of-order and duplicate
  reads, and missing data strobes. Both bank loops must complete 832
  cycles with 64 physical stores and no physical reads after warmup,
  across at least one quiet handback. The boot fixture changes `$00/1234`
  during another master's grant. The guest must read `$94` in place of
  the cached `$72`.
- `python scripts/test_slot7_pads.py` replays the native helper through
  the modeled pins with /M2SEL high on the native bank write and checks
  the return signal at the GS controller.

## Shared 133 MHz clock experiment

The 65816 and its two caches use the fabric clock. Both shadow RAM ports,
the request and reply queues and the PSRAM controller use that clock too.
A cache lookup registers the word before decode. A second read port looks
up the next program word. Only a matching bank and address can use it.
Stores and invalidations discard the buffered word. This read port never
issues a bus cycle. The IIgs still orders all stores and paces timed disk
accesses with PHI0.

Run `python scripts/test_vtw.py` to check both queue sizes, microcode
steps and random programs. Run `python scripts/test_gs_dma_probe.py --phi975`
to check both RAM sizes, SmartPort, disk timing and live speed changes.
The expansion RAM loop checks 30 ns, 352.5 ns and 7.5 ns per guest cycle
as the divider changes from 4 to 47 to Max. A taken branch at the end of
a word must keep the loop in the buffer.

Use these Vivado checks from the project root. The first measures internal
paths in the CPU and caches alone. For the second, pass the final candidate
checkpoint from the timing run. The check covers both ports of the shadow
RAMs and the PSRAM output clock.

```powershell
vivado -mode batch -source scripts/check_65816_timing.tcl -tclargs build/cpu_timing
vivado -mode batch -source scripts/check_onee_cpu_clock.tcl -tclargs build/F1.4.0dev62/inputs/candidate.dcp build/board_clock
```

These Max measurements use the same simulated loops on both revisions.
The RAM figures count the clocks from the local request through completion.
The line read includes the PSRAM driver and uses a memory model for the
data pins.

| Measurement | dev61 | Shared clock |
|---|---:|---:|
| Bank-zero store | 30 ns | 22.5 ns |
| Expansion store that hits a local line | 50 ns | 37.5 ns |
| Streaming expansion read that fetches a line, median | 340 ns | 300 ns |
| Speedo mixed loop, guest cycles per microsecond | 84.48 | 88.40 |
| Speedo register loop, guest cycles per microsecond | 96.67 | 122.75 |

Both revisions matched the guest cycle counts in all 42 Speedo cases.
At 33 MHz the estimate from elapsed time also matched all 42. At Max
that estimate matched 24 cases on dev61 and 7 here. Memory waits and
handoffs affect each loop differently. These figures describe simulation.
Measure GS/OS boot time and Speedo on the board separately.

### IIgs speed keys in dev62

Boot Settings uses the same USB bindings as the //e. Assign **GS 2.8MHz**,
**GS SPEED+** and **GS SPEED-** there. On a running IIgs, the first key
switches between 2.8 MHz and the speed saved under Acceleration. The other
two step from 1 MHz to Max and stop at each end. Reset restores the saved
speed. The keys leave the RAM size and video mirror setting alone. The
0.05 MHz binding stays available on the //e only.

New profiles and profiles without a valid IIgs speed start at 2.8 MHz.
Existing profiles keep their speed, including Max at index zero. The host
tests in `test_profile_usb_text.py` send USB keyboard reports through the
menu handler. `test_transwarp_cpu_selector.py` checks the live register,
reset and menu navigation with a simulated IIgs.

### IIgs DMA timing in the dev62 slot test

XSim ran the production Apple bus and B1 pad logic with a temporary
monitor on the device-write cases in `tb_slot7_pads.sv`. Eight PH0 offsets
covered 42 grants, 308 read address changes outside the parking cycles and
106 writes. This model connects the /DMA driver directly to the sense pin.
It excludes routed delays, external buffers and the rise time of /DMA.

| Interval | FPGA logic in XSim |
|---|---:|
| PH0 fall to /DMA assertion | 52.51–59.99 ns |
| /DMA assertion to first address and R/W, a read of `$BFD2` | 37.50 ns |
| PH0 fall to that first address | 90.01–97.49 ns |
| PH0 fall to a subsequent read or write address | 52.51–59.99 ns |
| PH0 rise to DIR_D driving a write | 52.51–59.99 ns |
| PH0 rise to deliberate A14 change on selected device writes | 120.01–127.49 ns |
| PH0 fall to DIR_D releasing write data | 45.01–52.49 ns |
| Final PH0 fall to release of address and R/W | 52.51–59.99 ns |
| Final PH0 fall to release of /DMA | 60.01–67.49 ns |

The controller keeps /DMA low across transfers. In the first trace it
drove a parking read, then put the bank register `$C037` on the bus
1,950 ns after asserting /DMA. Across the sweep the earliest write
address came 1,942.5 ns after /DMA. The 18-clock delay in the wrapper
belongs to legacy DMA. IIgs stores use filtered PH0. The direct
PH0-to-DIR_D timing limit on card replies does not set the duration
of a GS DMA write.

### Apple II and II+ release checks

The physical machine ID 1 selects the same path for the Apple II and
II+. A wrapper simulation swept 15 clock phases. Synchronous vTW writes
and posted writes released DIR_D at the raw PH0 fall in RTL. The separate
DMA-only write window closed 159.75–166.75 ns before the fall. The FPGA
route and transceiver add delay.

When Appletini supplied a read byte, the saved-byte hold kept DIR_D high
for 52.75–59.75 ns after the fall. This applied to both native CPU reads
and vTW reads of a card on Appletini. A read from the motherboard leaves
the data bus as an input. Check the two read holds on a physical II+
before changing their timing.

### F1.4.0dev62 timing results

Vivado 2025.2 routed the full design with a 7.499 ns fabric period.
The first route of this placement missed setup by 0.025 ns at seven
endpoints. One further AggressiveExplore pass used 0.035 ns of extra
setup margin. With the temporary margin removed, the board had
+0.037 ns setup, +0.023 ns hold and +0.265 ns pulse width slack. The
test build meets the positive-slack gate. The usual release gate calls
for +0.050 ns setup.

On the final checkpoint the CPU and local memory met setup by 0.060 ns
and hold by 0.091 ns. The clock check covered the CPU, both queues,
1,311 local RAM write clocks, both ports of 36 shadow RAMs and the PSRAM
output register. Both GS cache read enables matched the request capture
enable. The RAM enable had +1.484 ns setup and +1.341 ns hold. The ROM
enable had +1.598 ns setup and +1.303 ns hold.

The raw PH0 input to DIR_D path took 7.421 ns against the project limit
of 8 ns. This exceeds a 7 ns target by 0.421 ns at the FPGA pins. The
IIgs write override to DIR_D took 6.788 ns and the filtered PH0 register
to DIR_D took 6.797 ns. Those last two delays start at a clocked register.
They exclude PH0 filtering. All three figures exclude external buffers.

## F1.4.0dev61 private RAM

During a GS takeover the 100 MHz 65816 uses port A of main and auxiliary
RAM. Port B handles clear, SmartPort, video shadow writes and timed
cycles at 133 MHz. The CPU takes its memory map from completed bus
replies. Screen writes that need a copy still wait for the video path.

Two 8-byte entries hold private expansion RAM on the CPU clock. An
unfilled byte triggers a PSRAM read. The CPU keeps bytes it already
wrote. Before the guest issues an ordered bus access, the controller
drains dirty entries and drops its local lines. This includes changes
to the memory map and the SmartPort command that starts DMA. The PSRAM
driver still runs at 133 MHz. A fresh takeover resets private RAM state.

Run `python scripts/test_gs_dma_probe.py --phi975` for the CPU RAM
test, the 8 and 14 MB boots, DMA transfers and timed floppy cases.
The CPU RAM bench checks that 128 aligned byte stores issue 16 line
writes and no reads. It also checks partial writes, forwarding, DMA
visibility, backpressure and 4,096 randomized operations. On hardware,
compare the same System 6.0.1 warm boot at 33 MHz and Max with the same
disk, RAM size and video settings.

## GSCHECK 1 on physical ROM 01 and ROM 3 machines

- **ROM 01** had a TransWarp in slot 3, a LiteSound drawing only power
  from slot 6, an Apple High-Speed SCSI card in slot 7 and a 4/8 MB
  memory card set to 4 MB.
- **ROM 3** had a Grappler+ in slot 1, a ZipGSX in slot 4, an Xdrive
  in slot 7 and an OctoRAM with 4 MB.

Neither tester specified whether the accelerator was active.

| Check | ROM 01 | ROM 3 |
|---|---|---|
| Slot selection `$C02D` | `80` | `80` |
| `$C068` in banks `00 01 E0 E1` | `0C 0C 0C 0C` | `0C 0C 0C 0C` |
| `$C035` in banks `00 01 E0 E1` | `08 08 08 08` | `28 28 28 28` |
| Initial `$C036` and `$C037` | `84 00` | `84 00` |
| Write `$E0/C037`, read `$00/C037` | `00 01 E0 E1 FE FF` | `00 01 E0 E1 FE FF` |
| `$C022` and `$C033` mismatch masks over all 256 values | `00 00` | `00 00` |
| Reset vector at `$FF/FFFC` | `62 FA` | `62 FA` |
| Interrupt entry at `$E1/0010` | `5C CC B7 FF` (`JML $FF/B7CC`) | `5C 6C BC FF` (`JML $FF/BC6C`) |
| Open Apple (`$C061 & $80`) | `00` released, `80` held per tester | `80` in photo, no released sample |

All four banks agree on each machine. The ROM 01 button reading matches
dev48's polarity. GSCHECK cannot show what reaches the slot pins during
reset or verify a DMA transfer. Both slot masks select only slot 7.
A single sample cannot show whether settings survive a reboot.

The [ROM 01 used for dev47 testing](#f140dev47-on-a-b1-and-a-rom-01-iigs-20-december-2026)
has the same interrupt entry as the volunteer's ROM 01. Its VGC has two
broken pins. The [256K board schematic, sheet 3](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple_IIgs_256K_Schematic.pdf#page=3)
shows BD3 on pin 27 and BD4 on pin 28. The `$08` mismatch masks caught
D3 only. They do not establish that D4 works. The `$08` at `$C035` above
is a register value, independent of the latch tests.

## F1.4.0dev60 live speed menu, 24 December 2026

Dev59 reduced the reported System 6.0.1 warm boot from 22 to 17 seconds.
Its FPGA accepted divider changes, but the running USB menu dimmed
Speed, prevented navigation to it and rejected edits. The original
simulation drove the divider directly.

On a running accelerated IIgs, open **Acceleration** (**Accel** on compact
screens), press Down once to select Speed and use Left or Right. The
same row count now controls drawing, navigation and edits. Only the
boot menu can change CPU ownership, Fast RAM size or mirroring.
The host test checks the divider field at `$40040020` for all eight
settings in each RAM mode. Check the change on hardware by timing
the same CPU loop at 2.8 MHz, 33 MHz and Max without a reset.

## F1.4.0dev59 IWM, expansion cache and divider, 24 December 2026

The FPGA accepts divider changes during acceleration. A guest that clears `$C036.7`
stays slow until it sets that bit again, then resumes at the latest
selection. During timed floppy transfers PHI0 alone sets the pace.
The latest speed applies when the transfer ends. Fast RAM and video
mirroring still change at the next boot.

On dev58, System 6.0.1 probed the internal IWM during warm boot.
The driver set Q6, read `$C0EF` to raise Q7, wrote `$04` to `$C0ED` and
polled motor status at `$02/A6EA`. Six writes on the B1 produced mode
bits `03 1D 0F 1D 1D 00`. On two other boots the interval between the
first and last poll samples varied from 1.16 to 5.83 seconds.

Dev59 tracks Q6, Q7 and the motor switch for both internal drive
selections. With both lines already high and the motor off, the
`$C0ED` store starts at `$80ED` in a slow bank and raises A14 during
PHI0. External slot 6 and timed byte streams keep their normal cycles.

The CPU now caches four-byte words from installed expansion RAM in
8 MB and 14 MB modes. The tag includes the bank. Stores still wait
for the controller and update matching words. SmartPort polls and
changes to `$C036.4` flush RAM entries. With all-bank mapping active,
expansion reads use the controller so aliases and I/O stay visible.

In XSim, 126 repeats of the same register loop in bank `$02` took
93.33 µs at both 33 MHz and Max on dev58. Dev59 took 34.01 µs at
33 MHz and 11.34 µs at Max. These times include any handbacks during
the loop. The board still needs a mode readback and a timed warm boot.

## F1.4.0dev58 accelerator tests, 24 December 2026

The guest starts at the selected speed. A mapped write that clears
`$C036.7` selects the 1 MHz divider. Setting it restores the selected
speed. The reply FIFO carries the change with the store. The native
helper stays slow and floppy timing still takes priority.

The Christmas demo saves D at `$43BC`, clears the Fast bit, then waits
for a scan position. If `$C02F` falls outside `$46–4D`, the demo jumps
to `$43BC` and pushes D again. Two retries and a hit can return to
`$C001`. With the captured keyboard value `$1B`, the CPU executes TCS
and reaches BRK at `$C011`. A ROM 01 simulation reproduced all three
lines of the monitor dump. The board trace ended before that return.

XSim ran the original routine at four scan phases each at Max and 7 MHz.
Dev57 read `$41` or `$42` in all eight tests. Dev58 read `$47–4B` and
returned to the caller in all eight. These tests model the counters
and run the routine in isolation. They do not cover every scan phase.

With mirroring on, the dev57 boot capture showed 905 writes to `$C034`.
All copied the preceding read's color. The color changed 110 times
between 6 and E. The owner reports broken VGC data pins. After the first
mapped border write, dev58 keeps the last written color on guest reads
and takes the upper four clock bits from the bus. The test covers a
noisy `$4E` after a write of `$46`, deliberate color E, flat RAM and
timed disk cycles. It leaves the physical VGC and `$C022` alone.

In 8 and 14 MB mode, the CPU caches aligned four-byte reads from bank
zero below `$C000`, including the stack and direct page. Stores still
wait for the controller. Writes update matching entries or evict possible
aliases. Map changes and SmartPort polls drop the cached RAM view.
The motherboard RAM mode keeps its existing path.

XSim ran 126 passes of the Speedo 1.02 mixed loop with 8 MB, private
video and 975 ns PHI0. At Max the same 9,702 cycles took 807.00 µs on
dev57 and 184.56 µs on dev58, including native handoffs. Dev58 served
6,672 cycles from local RAM. That gives 52.57 MHz equivalent for this
loop. Speedo's on-screen estimate also depends on frame timing and the
cost of each instruction.

XSim replayed all 12,427 captured `$C034` accesses through both versions
of the controller. The replay kept the original clock controls and used
the color from each preceding guest read. Dev57 reproduced all 110 color
changes. Dev58 kept color 6 across all 905 writes.

Build `20261224T081547Z-dfd3ad06-full` used a 0.215 ns setup margin.
The first route passed at nominal limits with **+56 ps setup, +46 ps
hold and +265 ps pulse width**. Both cache read enables share the
capture signal for all 24 address bits. The audit matched all four
partitions, the CPU1 image and the bitstream in the XSA. The A3 and B1
host boot checks accepted dev58 with Golden B2.0.8.

The owner reported that dev58 ran well on the IIgs. The Speedo figures,
border replay and individual demo timing results above come from XSim.

Firmware SHA-256 `9586d1a448fd9b8b1182ed5db86f7e46da72a55b30312923c637f2a7d904eabf`.

## F1.4.0dev57 test image, 24 December 2026

The owner confirmed that dev56 boots GS/OS, then reported slow cursor
redraw with Max cache and mirroring off. On that machine, 16 captured
interrupts entered the scan handler at `$E1/0028`. None of the 14,744
sampled bus cycles accessed `$C031` or `$C0E0–EF`. A latch can stay set
between accesses. The captures alone cannot rule out disk timing.

With mirroring off, dev57 keeps a local copy and forwards writes to the
200 scan control bytes at `$E1/9D00–9DC7` so the motherboard video chip
sees both sets and clears of the scan interrupt bit. Direct slow writes
always reach those bytes. Fast CPU and SmartPort writes follow the SHR
shadow setting in `$C035`. Pixels, padding and palettes stay private.

Use `:vtw status` or `:dma gs boot status` while the guest runs. Each
reads a single snapshot at `0x40000358` with `4744` in bits 31–16.
Bits 0 through 4 give `motor`, `q7`, `select35`, `timing` and `external6`
in that order. Either latch sets `timing`. The values describe the
accelerator's timing state. They cannot measure physical drive speed.

XSim checked all 200 CPU stores, both boundaries, RAMWRT, inhibited
shadowing and a direct interrupt clear. An unaligned 512-byte SmartPort
read at `$01/9CF9` wrote all 512 bytes locally and exactly 200 on the
bus. The reverse transfer and the inhibited read sent no physical stores.
The floppy tests covered all five internal latch states and external
slot 6. All four 975 ns runs kept the 32-cycle write intervals. The
first 130,000 ROM 01 instructions matched dev56 across 279,340 trace rows.

Vivado 2025.2 built commit `4d2b1d5b` from scratch. Run
`20261224T055314Z-4d2b1d5b-full` used a 0.320 ns setup margin. The first
route passed at nominal limits with **+126 ps setup, +53 ps hold and
+265 ps pulse width**. Both cache read enables share the capture
signal for all 24 address bits. The routed motor and Q7 latches feed
their status bits and bit 3. Drive select feeds bit 2.

The audit matched all four partitions, the CPU1 image and the bitstream
in the XSA. The A3 and B1 host boot checks accepted dev57 with Golden
B2.0.8. The owner confirmed on the IIgs that dev57 resolved the GS/OS
slowdown and slow cursor redraw reported on dev56.

Firmware SHA-256 `020f3322efd20b35d0e0f357f93d91e807b79fb98c3bf62ecaccc3feee86b4fb`.

## F1.4.0dev56 test image, 24 December 2026

The IIgs boot master now reads both caches only when it accepts a CPU
request. It uses the saved address and cache choice for a later fill.
The new XSim check caught a cache read on dev55 when the CPU changed
the empty FIFO head. It passed on dev56. With ROM 01, 8 MB of private
RAM and 975 ns PHI0, the first 130,000 instructions matched the good
reset simulation across all 279,340 trace rows. This test does not
confirm that GS/OS boots on the board.

Vivado 2025.2 built commit `253019cc` from scratch. Run
`20261223T222402Z-253019cc-full` started with a 0.215 ns setup margin.
The first route passed at nominal limits with **+136 ps setup, +59 ps
hold and +265 ps pulse width**. The IRQ path took 9.738 ns of its 10 ns
limit. Routing, bus skew and constraint checks passed.

In the final routed checkpoint, both `ENBWREN` pins share the clock
enable for all 24 bits of `issue_addr`. Vivado tied both pins high
in dev55. The fill ports now take all 11 ROM index bits and all
10 RAM index bits from the saved address.

| Cache | Read port | Setup slack | Hold slack |
| --- | --- | ---: | ---: |
| ROM | `RAMB36_X2Y7/ENBWREN` | +1.076 ns | +1.197 ns |
| RAM | `RAMB36_X2Y4/ENBWREN` | +0.710 ns | +1.374 ns |

Vitis rebuilt both ARM programs and the FSBL from that XSA. The audit
matched all four partitions, the CPU1 image and the bitstream. The A3
and B1 host boot validators accepted dev56 with Golden B2.0.8.

Firmware SHA-256 `6626bfb549a907180826b9667cc7e90ce3b41f9bb41d08a4f06fb338621b8223`.

## F1.4.0dev55 test image, 23 December 2026

The internal IWM uses the A14 switch for `$C0EF` mode writes with either
drive selected. In XSim the 3.5-inch test first reproduced a write that
held `$C0EF` for the whole cycle. With the fix, the guest set or cleared
`$C031` bit 6 and both cases drove `$80EF` first, raised A14 at clock 9
and sampled `$C0EF` once at tap 20. External slot 6 kept `$C0EF` from the
start and received one Disk II write in each case. The video FIFO recorded
the real `$8039` write and skipped the temporary device addresses.

At 975 ns per PHI0 the native CPU and all three guest RAM modes each
completed 195 floppy writes with 32 cycles between bytes in each loop.
These checks used simulation. The image still needs a board test.

Vivado 2025.2 built commit `7bfe06be` from scratch. Run
`20261223T200452Z-7bfe06be-full` used a temporary 0.320 ns starting
margin and passed on its first route. With nominal limits it had
**+137 ps setup, +52 ps hold and +265 ps pulse width**. The IRQ pad
took 9.658 ns against its 10 ns limit. Routing, bus skew and constraint
checks passed.

Commit `f795e5c6` changed only the firmware label. Vitis rebuilt both
ARM programs and the FSBL from the selected XSA. The audit matched all
four partitions, the CPU1 image and the XSA bitstream. The A3 and B1
boot validators accepted dev55 with Golden B2.0.8.

Firmware SHA-256 `1fe719e8e5647afa0c55295afa1911b44d411022987e2db09b90b20bc5465f00`.

## F1.4.0dev54 test image, 22 December 2026

Vivado 2025.2 built `v54c231` from commit `e371c02e` with fresh
synthesis, placement and routing. The first route missed setup by
51 ps. After physical optimization the standard timing report showed
**+16 ps setup, +43 ps hold and +265 ps pulse width**. This passes
the positive-slack test gate. The usual release gate requires +50 ps
setup. The audit checked all four partitions, the CPU1 image, the bitstream
inside the XSA and the recovery manifest.

Firmware SHA-256 `fbd8347d39064daefcce33adb10969b17d786370b5fcc7d2c8af41a28fa74c3e`.

Dev54 starts driving write data earlier for the IIgs serial
communications controller (SCC) at `$C038–3B` when the IIgs maps
those addresses to I/O. After the PHI0 lockout, the B1 waits ten fabric clocks
and captures the first rise at the pin. The filtered clock takes over
before the capture clears. A dip after the rise does not reverse
the data buffer. The normal grant, isolation and release checks still
apply.

In XSim only the 64 SCC write starts moved in a 4,990-event comparison
with dev53. All read samples, transfer acknowledgements, other writes
and releases matched. ROM 01 and ROM 3 counted `$DF` fast banks in
14 MB mode and `$80` in 8 MB mode. The [reserved bank](#reserving-bank-df-after-dev53)
keeps the top 64 KiB out of the 14 MB allocation.

### SCC write timing across IIgs boards

The [dev53 split test](#sccsplit-hardware-result) isolated the write.
[SCCPARK](#sccpark-on-dev53) showed that the preceding byte could affect
the choice of register. We still need to measure /WR at the chip.

I checked the routed checkpoint with preset propagation on. The
standard report stops at the preset. The separate report applies
the 8 ns //e release bound to the SCC rise and reports 9.901 ns
to DIR. The guard clock path through the preset takes 10.771 ns
including clock insertion against a 10 ns output bound. Both paths
start drive. Neither can release it on PHI0 falling. Vivado reports
7.510 ns from PHI0 fall to DIR with either analysis setting.

Using the routed delays and B1 buffer limits, the model puts data
at the connector by 23.81 ns after the nominal rise. At the
[480 ns minimum PHI0 low](https://www.applelogic.org/files/GSHARDWAREREF.pdf#page=110)
the guard can extend that to 31.0 ns. Add the board delay and
[10 ns of SCC setup](https://ftpmirror.your.org/pub/misc/bitsavers/components/zilog/_dataBooks/1995_Zilog_Serial_Communications_Controllers.pdf#page=44)
to estimate the earliest usable /WR fall.

| PHI0 low | Assumed board delay | /WR after rise | Least setup in XSim | Below 10 ns |
|---|---:|---:|---:|---:|
| 488.9 ns | 12 ns | 50 ns | 14.2 ns | 0/64 |
| 480 ns | 12 ns | 50 ns | 7.0 ns | 26/64 |
| 480 ns | 12 ns | 55 ns | 12.0 ns | 0/64 |
| 488.9 ns | 20 ns | 50 ns | 6.2 ns | 64/64 |
| 480 ns | 20 ns | 65 ns | 14.0 ns | 0/64 |
| 480 ns | 30 ns | 75 ns | 14.0 ns | 0/64 |

XSim used an RTL model with routed delays on the SCC write path.
The model accepts any byte that arrives by /WR and counts setup
violations separately. All 256 interrupt jump reads matched in each
run. A 5 ns pulse 17 ns before the rise and a 10 ns dip
12 ns after it caused no false drive or early release in the test.

The model assumes the motherboard buffer already faces the SCC.
The [ROM 01 schematic](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple%20IIgs%20schematic.pdf#page=7)
shows UF2 and the [ROM 3 schematic](https://storage.googleapis.com/apple2gs-downloads/library/Apple_IIgs_1MB_Schematic.pdf#page=7)
shows UD5. The [HCT245 data sheet](https://www.ti.com/lit/ds/scls020h/scls020h.pdf#page=7)
illustrates the effect of load. [Apple Tech Note 68](https://apple2.gs/technotes/tn-iigs-068/)
allows up to 30 ns for buffer turnaround on card reads. It gives no
separate guarantee for this DMA write. Check PHI0, buffer direction
and enable, slot D0/D1 and SCC D0/D1 against /WR for overlap and
setup. These estimates cannot establish either on a physical board.

### Comparing boards

Run the same comparison on each board. The ROM 01 results below
cover one B1 and one host.

1. On each B1 host, leave both serial ports idle. Cold boot
   [GSIRQ](#gsirq-on-a-b1-and-rom-01) twice with 8 MB, video mirroring on
   and Max. Start with vTW off, then turn it on. Photograph both results
   and note the board revision, ROM and installed cards.
2. Compare RR1, RR3, GAP and E0 against that board's stable native
   samples. RR3 should stay zero on a quiet SCC. If the native readings
   vary, check for serial traffic first. On a mismatch use
   [SCCSPLIT](#sccsplit-on-dev53) to separate the writer from the reader.
3. Set 14 MB, keep mirroring on and check for `00DF 00DF 0001` in
   GSPROBE. Then boot System 6.0.1 and check that Finder responds.

### Dev54 on B1 and ROM 01

The owner reached Finder on System 6.0.1 with 14 MB and reported
that Finder saw all the RAM. AppleWorks GS froze after its splash
screen. CPU0 reported `F1.4.0dev54`. The live configuration read
`47000037` (14 MB, mirroring on, Max, vTW running). Both SmartPort
samples showed 2,803 reads, 29 writes and no pending request.

The startup trace had already triggered at `$02/151F`. The slot
recorder caught 161 complete interrupt passes during the freeze.
All 162 jumps read `5C CC B7 FF` at offsets `$0010–13`. The vTW
fetch samples place the entry in bank E1. The capture showed 163
`03` writes to `$C039`. The following reads gave 150 × `6C`, 7 ×
`06` and 6 × `E8`. None gave zero. This matches the dev52 AppleWorks
loop. The dev53 Finder loop had a different jump and no SCC access.

With IRQ held, the saved register values and the captured SCC bytes,
XSim replayed all 4,830 compared accesses in order. The comparison
covers the low address, direction and data at the jump, register
save area and SCC. Replacing one `6C` with zero let the ROM fall
through at `$FF/B85C` and read `$C068` and `$C018`. The replay
explains the loop once it starts. It does not identify the original
interrupt source.

On the same host, [SCCPARK](#sccpark-on-dev53) ran with 8 MB,
mirroring on and Max. The motherboard read each result. Two reads
of the 384 sample bytes agreed with each other and the screen.

| Park byte | Selector | Returned 6C | Returned 06 | Returned 00 |
|---|---|---:|---:|---:|
| 00 | 03 | 54 | 1 | 9 |
| 01 | 03 | 43 | 18 | 3 |
| 03 | 03 | 42 | 0 | 22 |
| 00 | 01 | 60 | 0 | 4 |
| 01 | 01 | 39 | 21 | 4 |
| 03 | 01 | 36 | 0 | 28 |

Using the native RR3 and RR1 values of `00` and `06`, dev54 matched
55 of 384 times and dev53 matched 63. In all 367 trials retained
in the ring, the slot recorder saw the intended selector and the
native read and store matched the log. The reads at `$BFD2` **on
both sides** of each write returned the same park byte. This test
cannot distinguish stale data at the start of the write from a
problem at its end. Check the data at the SCC pins through the
whole /WR pulse, including buffer direction, enable and /CE.

### SCCPARK edge isolation in simulation

**Check the start of the write first.** The [classic 8530 samples
data when /WR falls with /CE low](https://media.digikey.com/pdf/Data%20Sheets/ZiLOG%20PDFs/Z80C30_Z85C30_Z80230_Z85230_Z85233%20SCC-ESCC%20User%20Manual.pdf#page=30).
The [timing table, rows 29 and 30](https://media.digikey.com/pdf/Data%20Sheets/ZiLOG%20PDFs/Z80C30_Z85C30_Z80230_Z85230_Z85233%20SCC-ESCC%20User%20Manual.pdf#page=173)
calls for 10 ns of setup and stable data through /WR rise.

Both CPUs ran the SCCPARK boot block in XSim. The normal model
passed all 384 selections. Forcing the SCC to use either adjacent
RAM read gave the same screen. To separate them, a second test
changed only the following RAM byte and timed all 384 writes through
the dev54 bus master and pad logic. It used selected routed delays.
The motherboard delays below are assumptions.

| Test | Result |
|---|---|
| /WR falls 75.5 ns after slot PHI0 rise, UF2 takes 12 ns | At least 32.5 ns setup at both PHI0 low widths. |
| /WR falls at 50 ns, same UF2 | 149/384 below 10 ns setup at 480 ns low, none at 488.9 ns low. |
| /WR falls at 35 ns, or UF2 passes data at 85 ns with /WR at 75.5 ns | All writes start before the selector arrives. A previous byte can win if it persists. |
| /WR rises 60 ns after PHI0 fall, earliest release with zero external delay | All writes lose hold. None see the next RAM byte. |

The earliest estimated drive release was 48 ns after PHI0 fell.
The fixture supplied the next RAM byte 844–853 ns after that fall.
Even moving it to the next PHI0 rise leaves at least 480 ns.
Early release can leave the pins undefined. It cannot supply the
following byte in these cases.

The errors recur roughly every 10.37 rounds. A model fit to the
dev53 `13` and `31` trials used the park byte for 30% of each
9,893-record period and selected RR0 otherwise. With the same phase
on dev54, the results followed the park byte in 30/37 trials inside
that window and 16/91 outside it. Each `#` marks a result that
followed the park byte despite a different requested selector.

```text
13 Dev53 ##.....##........###........##........###.......####.......###..
13 Model .......###.......###........###.......###.......###........###..
13 Dev54 .......###........##........###.....#####........###........##..
31 Dev53 ......###........##.#......###...####.##........###........##...
31 Model ......###.......####.......###.......###........###.......###...
31 Dev54 ......###.#.#..##########...##........###........##.....##.####.
```

Feeding those selectors to XSim matched 321/384 dev54 bytes.
Always returning `6C` matched 274. The model gave `00 00 13 00 00 13`
against `09 03 16 04 04 1C` on hardware. Nine reads fit none of RR0,
the park byte or the requested selector. The fit captures part of
the pattern. It cannot identify the clock or circuit behind it.

On [ROM 01 sheet 4](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple%20IIgs%20schematic.pdf#page=4),
trigger on UE15 /WR falling (pin 40) with /CE low (pin 38).
Compare D0/D1 at the slot and UE15 through /WR rise. Check
[UF2 direction and enable](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple%20IIgs%20schematic.pdf#page=7)
before advancing the B1 drive again.

### SCCPARK and the video scan

The 10.37-round estimate above used slot records as a clock. The
[slot tap](hdl/apple/sdd_bus_tap.sv) sees only qualified data cycles.
It misses bank 01 instruction fetches and DMA bank writes. Counting
the missing cycles points to **one NTSC frame**.

XSim ran both CPUs through the [SCCPARK loop](software/gs_dma_probe/sccsplit.a65)
with 130 fabric clocks per PHI0. Between selector writes the native
helper took 112, 117, 122, 127, 132 and 132 cycles. The six cases
take different branches when storing the result. For each case the
slot log already includes 13 native cycles. Add one unrecorded B1
write to `$C037` to select bank E1. This adds 100, 105, 110, 115,
120 and 120 cycles to the recorded gaps. A typical round takes
`6 × 159 + 670 = 1,624` cycles. A frame takes `65 × 262 = 17,030`
cycles, or **10.49 rounds**. This estimate assumes a slow host and
no extra idle cycles at handoff.

I used the actual gaps where available and 159 for the missing start
of each log. [Apple TN 39](https://apple2.gs/technotes/tn-iigs-039/)
gives 40 visible columns and 192 visible text lines. I used only
the first 192 trials of each boot to estimate the initial scan
position. I scored the 17,030 possible starting positions by park
matches in vertical blanking and the concentration of reads other
than `6C` in horizontal blanking. The next vertical blank starts
10,271 ticks after trial one on dev53 and 11,002 ticks after it on
dev54 in this model. The recorder has no beam timestamp. These counts
cover the **remaining 192 trials** on each firmware.

| Predicted interval | dev53 | dev54 |
|---|---:|---:|
| Visible text, returned `6C` | 73/76 | 85/85 |
| Horizontal blank on a text line, returned `6C` | 40/65 | 32/56 |
| Vertical blank, followed the park byte in cases `13` and `31` | 15/17 | 15/16 |

As a check I kept the same vertical windows and varied the horizontal
timing by one tick per trial. Dev54 went from zero exceptions during
visible text to 13 with a tick less and 11 with a tick more.

On the [256K schematic](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple%20IIgs%20schematic.pdf#page=7),
UF2 connects the slot (A) to the motherboard data bus (B). A write
needs DIR high (Mega II MDIN/OUT, TP31) and /OE low (Slotmaker
EN245.L, TP23). [Apple TN 68](https://apple2.gs/technotes/tn-iigs-068/)
describes the video fetch during PHI0 low. If the SCC samples before
the selector reaches it, the last byte on the motherboard bus may
be a screen space (`A0`, low bits zero) or the park byte during blanking.

I replayed 384 dev54 pad timings in XSim. With 12 ns of propagation,
both controls ready at the rise and /WR falling at +75.5 ns, all
selectors met setup. Delaying either control's effect until +85 ns
or moving /WR to +35 ns left the selector absent at the sample in
every case. With late enable, even ideal slot data at the rise failed.
The model needs the last byte to persist to explain the pattern.
A floating bus alone gives an unknown value. The model treats
visible text as spaces, ignores the short title and leaves horizontal
blanking unspecified. It cannot distinguish late DIR, late /OE, early
/WR or bus contention. The board needs a measurement of all three
signals and data on both sides of UF2 at the write edge.

The **SCCVID3** diagnostic changes only the title and the screen fill
in the SCCPARK boot block. The fill changes from `A0` to `03` (inverse
C). Use the same two-CPU setup as SCCPARK. If the SCC sees the screen
byte, the zero counts should rise even in columns `01` and `11`, where
neither the park byte nor the selector is `03`. Compare against dev54's
`04` and `04`. The normal two-CPU control gave zero in both columns.
Replaying the dev54 scan positions with a held `03` on visible text
gave `20` and `1A` hex when I assigned RR0 to unknown horizontal
blanking samples. Look for the direction of the change. A fresh
boot can start at a different scan position.

### SCCVID3 on dev54

On the same ROM 01 with 8 MB, mirroring on and Max, the motherboard
CPU read the SCC after each guest write. Two reads of all 384 results
agreed with each other and the screen. The recorder reported no gaps.
In all 378 trials still in the ring, it saw the intended selector at
`$C039`, the same park byte on both sides and the native read and
store that match the log.

| Zero reads per 64 trials, hex | 03 | 13 | 33 | 01 | 11 | 31 |
|---|---:|---:|---:|---:|---:|---:|
| SCCPARK, fill `A0` | 09 | 03 | 16 | 04 | 04 | 1C |
| SCCVID3, fill `03` | 1D | 1D | 37 | 26 | 27 | 34 |

In columns `01` and `11`, zero reads rose from **8 to 77 of 128**.
Both request RR1 (`06`). Only the screen fill suggests RR3 (`00`).

I used the same scan model and scored the first 192 trials with
`00` as the expected visible result. Four start positions tied.
The same tie rule as above put vertical blank at tick 9,398.
In the remaining 192 trials, **94 of 95** predicted visible reads
returned `00`. The one `FF` fell on the first text row, near the
title. In columns `01` and `11`, all 40 visible reads returned
`00` and all 17 in vertical blank followed the park byte.
Across the four ties, 40 of 40 or 40 of 41 visible reads in those
two columns returned `00`.

This points to the SCC sampling a previous motherboard bus value
at the start of the write. The slot trace cannot tell whether UF2
changes direction or enables too late, /WR falls too early, or
two devices drive the bus at once. Check those signals at the
motherboard before changing the B1 write timing again.

### Native SCC writes in simulation

I tested a copy of dev54 with the motherboard CPU writing
[`$C038–$C03B`](https://www.applelogic.org/files/GSHARDWAREREF.pdf#page=93)
through the Sound GLU helper. Reads still used DMA. This experiment
has no hardware result.

- The loop still takes 32 bytes. Only `CPX #8` and the base of
  `STA $E0C038,X` changed. The slot image still takes 120 bytes.
- The controller sent commands 1–8 and checked all three address
  bits and the data before acknowledging the store. It used the
  SCC timing signal only for reads. The payload goes to RAM at
  `$01/BFF3` and needs normal RAM write timing.
- Sound GLU now uses commands 5–8. The old SCCPARK disk timed out
  on the first sound write. Rebuild the slot ROM, GSBOOT and the
  helper copies in SCCSPLIT, SCCPARK, SCCVID3, GSIRQ and E1WATCH
  together with the FPGA change.

XSim exercised all four SCC addresses, flat and expansion RAM
at `$C039`, and the seven Sound GLU writes. Corrupt and missing
Sound GLU samples still stopped the controller without retry.

The two-CPU fixture ran the updated diagnostic blocks at 975 ns
per PHI0. For every guest SCC store the bench checked one native
write to the right address with the right byte, command clear and
one acknowledgment. The register model assumes native writes work.

| Diagnostic | Screen counts, hex | Raw bytes matching the expected result |
|---|---|---:|
| SCCSPLIT | `40 40 40 40 00 00` | 384/384 |
| SCCPARK | `40 40 40 00 00 00` | 384/384 |
| SCCVID3 | `40 40 40 00 00 00` | 384/384 |

The last three columns of both park tests contained only `06`.
The diagnostic helpers do extra work. SCCPARK and SCCVID3 took
96.45 µs per guest store with bank E1 selected. The first run hit
the old 95 ms bench timeout. Extending that deadline let the
unchanged diagnostic finish.

At 975 ns per PHI0, a 12-byte `LDA #imm` / `STA $C03B` sequence
with the regular slot helper and 8 MB gave these times. The test
measured physical stores and skipped transmitter polling.

| Guest code | Store request to acknowledgment | Between native stores |
|---|---:|---:|
| Local RAM, DMA bank E0 | 47.3 µs | 47.775 µs |
| ROM, DMA bank FF | 74.0 µs | 85.8 µs |

The 23 µs SPEEDO figure covers an idle handoff. A write also needs
the payload, command, native store, command clear and a new grant.
Starting in bank FF costs another handoff. Even the local loop
exceeds the 34.7 µs per eight bits at
[LocalTalk's 230.4 kbit/s](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/advertisements/misc/localtalk-cabling-system-8710.pdf#page=3).

The ordinary Disk II test passed all 195 writes. In the Q7-high
loop I replaced two NOPs with one four-cycle `STA $C039`. Dev54
kept 32 PHI0 cycles between disk bytes. The helper released the
bus and stretched that interval to **108**. This case requires
an SCC write inside the timed loop. It says nothing about SCC
traffic outside the loop.

### Private video and the mouse

The owner reported a stalled cursor with working mouse input and
occasional stalls at the end of the 6.0.1 Welcome screen. The
[private RAM path](hdl/apple/apple_gs_fast_ram.sv) keeps the scan
control bytes at `$E1/9D00–9DC7` on the card. The physical VGC still
generates the interrupts. [Apple TN 39](https://apple2.gs/technotes/tn-iigs-039/)
describes QuickDraw's use of scan-line interrupts for the cursor.

I ran Finder under KEGS 1.38 with ROM 01, the dev54 bank count and
the local **6.0.4** disk. Twenty ADB movements produced the same
`$C024` displacement (+100, +40) in all movement tests. Only the scan
interrupt source changed. Counts cover frames 1,700–1,899.

| Physical scan flags | Scan handler calls | Changed SHR pixel bytes |
|---|---:|---:|
| Follow guest | 20 | 46 |
| All clear | 0 | 0 |
| Follow guest bit 6 only | 20 | 46 |
| All set | 5,391 | 46 |

With all flags clear, the guest requested an interrupt on line 40.
Restoring bit 6 after movement stopped produced a call and a redraw
without more input. Following bit 6 from boot gave the same final
pixels as full mirroring. All 46 changes fell in the old and new
cursor rows (16–26 and 39–49). The no-motion control changed zero pixels.
This reproduces the cursor fault. All runs reached Finder. The
[combined startup test](#scc-and-scan-line-interrupts) remains relevant
to the loading stall. Keep mirroring on for now. A focused fix would
forward the 200 control bytes, including clears and shadow writes,
and keep the bulk pixel data private.

### System 6.1 boot on dev54

ROM 01, Appletini 8 MB, SP1 `GSOS61_Clean_HardDisk_32MB`. Both
private-video stops left vTW running with error zero.

**7 MHz, mirroring off.** From power on, SmartPort saw zero reads.
In 350 samples the boot controller reported only `$FF/6A63` and
`$FF/6A64`. Slot 6 was internal. ROM loads Y with `07` at `$FF/65BF`
and calls `$FF/6A54`. With the motor off and Q6 high it writes the
IWM mode at `$C0EF` and compares the low five
[status bits](https://www.applelogic.org/files/GSHARDWAREREF.pdf#page=90)
at `$C0EE` with Y. The slot saw 424 writes of `07`. All 424 reads
failed the compare (`80` × 313, `9F` × 96, `92` × 12, `9E` × 2,
`8B` × 1). The same loop persisted minutes later.

In XSim I ran the ROM routine with the dev54 controller, 8 MB,
private video and 975 ns PHI0. At 7 MHz and Max it returned to
`$FF/65C4` after one write when the IWM model reflected the byte.
Replaying the captured status values forced 424 writes at each
speed. The first `87` then let the ROM return. After the first pass
each retry took 67 PHI0 cycles at 7 MHz and 66 at Max. This explains
the blue screen. It leaves open what the IWM latched and whether
DMA read it correctly.

**Max, mirroring off.** The Welcome bar stopped two-thirds of the
way through, with 2,252 SmartPort reads, zero writes and none pending.
All 135 IRQ entries had the intact `$E1/0010` jump to `$FF/B7CC`.
After selecting RR3, 85 reads returned `6C`. The other 50 returned
`00` and all reached the scan handler at `$E1/0028` (`JML $FE404E`).
Each read `E2` or `EA` at `$C023` and wrote `DF` to `$C032` to
[clear the scan interrupt](https://www.applelogic.org/files/GSHARDWAREREF.pdf#page=42).
The Appletini copy of all 200 scan control bytes held `80`, with
no interrupt requests. The trace cannot show the physical scan
bytes or distinguish a missed clear from a new interrupt.

**Max, mirroring on.** System 6.1 loaded. The boot controller showed
153 distinct fetch addresses in 224 samples, up from four. The
recorder saw no scan handler calls or scan clears. Both reads of
`$C023` (`4A`, `42`) had bit 5 clear. RR3 still looked wrong
(`2C` × 43, `E8` × 2, `00` × 2). The SCC issue can coexist with
a working desktop. The two Max tests support forwarding the scan
control bytes in private mode.

The B1 stayed up across the first three captures. Its boot counter
advanced from 1 to 2 to 3 and the display frame count kept rising.
The SmartPort read count of 4,867 on the desktop includes the
earlier 2,252. Treat this as a comparison of guest starts.

**7 MHz, mirroring on.** After a power cycle the B1 showed boot 1,
zero SmartPort reads and the same ROM loop. The recorder saw 426
writes of `07`. None of 427 reads matched (`80` × 310, `9F` × 101,
`92` × 12, `9E` × 2, `8B` × 2). Both 7 MHz traces contained the
same 14 slot records per retry apart from the status byte.

The status pattern repeated after 256 reads. The bytes matched
161/168 times with mirroring off and 169/171 with it on. I aligned
the two captures on the first `9E` in each. Repeating the first 256
private samples matched 408/427 mirrored samples. Only `80` and
`9F` differed. The slot tap lacks a video timestamp, so the period
alone cannot identify the source. The following test separates
the two sides of the transfer with the motor off.

### IWMSPLIT on dev54

**None of 128 mode writes gave the requested status.** On the same ROM 01, both guest
status reads and the motherboard CPU returned identical bytes on
every trial. Changing the text fill changed the mode bits that all
three reads saw. This puts the error before the guest samples the
status. The test measures the mode register, not floppy data writes.

Build [IWMSPLIT](software/gs_dma_probe/iwmsplit.a65) with
`python software/gs_native_check/build.py --iwm`. Use a B1, less than
8 MB of physical RAM, **internal slot 6 and no floppy media**.
Cold boot the disk on SP1 with vTW off, 8 MB selected, video
mirroring on and Max. At **IWMSPLIT 1 WAIT**, keep SP1 mounted,
enable vTW with `:vtw on` and run `:dma gs boot start` once.
The native helper checks slot 6, turns the motor off, sets Q6
and checks the motor bit before permitting a mode write. `E` means
the test stopped early. **Power-cycle before using a floppy.**
The test changes IWM mode and `:vtw on` saves the setting.

The guest alternates `0F` and `07` at `$E1/C0EF`. The first read
at `$E1/C0EE` lowers Q7 and uses the early disk reply. The next
uses the normal sample, 12 fabric clocks later in the cycle.
The motherboard CPU reads `$E0/C0EE` on the next handoff. Each
column counts matches in the low five bits, in hex. The 128-byte
logs start at `$E0/2000` (MB), `$E0/2080` (G1) and `$E0/2100` (G2).

| Case | MB | G1 | G2 |
|---|---:|---:|---:|
| XSim, normal register | 80 | 80 | 80 |
| XSim, wrong early reply only | 80 | 00 | 80 |
| XSim, wrong DMA reads only | 80 | 00 | 00 |
| XSim, IWM takes the fill byte on each write | 00 | 00 | 00 |
| ROM 01, dev54, boot 3 | 00 | 00 | 00 |

XSim also blocked mode writes with external slot 6 or a stuck
motor bit. On hardware the guest reached the done loop at
`$00/096B`. Two JTAG dumps of the 384 bytes agreed. The three
columns had the same distribution and matched trial by trial.

| Text fill | Status byte × count across 64 trials |
|---|---|
| `01` | `81` × 28, `80` × 28, `9F` × 6, `94` × 1, `92` × 1 |
| `03` | `83` × 30, `80` × 29, `9F` × 3, `92` × 1, `9E` × 1 |

The slot recorder ran past the end of the test and overwrote the
mode writes. It reported two gaps. The counts above come from the
three RAM logs. The earlier System 6.1 captures independently show
850 writes of `07` with a `$BFD2` read of `00` on each side.

### Direct DMA writes to the SCC, IWM and Sound GLU

These devices share [UF2 and the motherboard data bus](https://www.applelogic.org/files/GSHARDWAREREF.pdf#page=102).
The [ROM 01 schematic](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple%20IIgs%20schematic.pdf#page=6)
shows Slotmaker generating C038-F.L, INTDEV6.L and UF2 enable.
Mega II sets UF2 direction. The SCC needs the byte by the falling
edge of /WR. The [IWM specification](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/storage/disks/Apple%202%20IWM%20Spec%201982.pdf#page=17)
requires 50 ns setup and 10 ns hold at the rising edge of
`Q3 OR /DEV`. With normal select timing this falls near the end
of PHI0 high. We lack a measured Sound GLU sampling edge.

I used a simulation copy of dev54 with direct Sound GLU stores.
The second version extended the early SCC drive to the other two
devices on writes only. XSim used selected routed delays and
96 writes per address at each of two PHI0 widths. These figures
describe the connector model, **not measured pin timings**.

| Target | First valid data after PHI0 rise | With early drive |
|---|---:|---:|
| SCC `$C039` | 23.8–25.8 ns | unchanged |
| IWM `$C0EF` | 74.2–81.6 ns | 23.8–25.8 ns |
| Direct Sound GLU `$C03C–F` | 74.1–81.7 ns | 23.8–25.8 ns |
| RAM `$BFD2` | 74.1–81.7 ns | unchanged |

The slot model held data at least 66.6 ns past PHI0 fall. For
the motherboard model I varied when UF2 could first pass data.
I treated the previous bus byte as a separate input. An undriven
bus alone gives no defined byte.

- With UF2 passing data at +120 ns, the SCC missed a +75.5 ns
  /WR edge. The IWM still met setup at both widths. ROM 01
  returned at `$FF/65C4` after one mode write at 7 MHz and Max.
  The IWM timing check also passed with 8–35 ns propagation,
  enable or direction ready by +200 ns and sample skew of ±10 ns.
- Keeping the old byte through the write reproduced the SCC screen
  dependence and the IWM retry loop even with early drive. In the
  ROM test, twelve held `A0` bytes caused twelve retries. Passing
  the next write let the ROM return. On the SCC trials held back
  from the scan fit, the screen byte predicted 179 of 180 visible
  reads. The requested selector predicted 46.
- In the direct Sound GLU model, early drive helped at a hypothetical
  +70 ns sample only if UF2 was ready. With a held `A0` or `66`,
  bit 5 enabled increment and the first three pointer values
  matched the [dev19 observations](README_IIGS_SAFETY.md#rom-01-sound-glu-capture-on-dev19).
  A held `FF` gave `22` after 35 reads. The model assumes these
  bytes. It checks only pointer increments. It does not predict
  the observed `3F` control value or the full DOC data stream.
- Both Disk II simulations kept 32 PHI0 cycles between bytes in
  each of three 65-byte streams, including the case with 65 SCC
  stores inside the loop. This checks the schedule only.

**Keep dev54 timing for now.** An ordinary delay at the start of
the write fails to explain the IWM result. The leading common
suspect is a missing or interrupted path from the slot to MDBUS
during internal I/O writes. Check TP31 (DIR), TP23 (/OE) and
both sides of UF2 across a full write. Compare a working slow
RAM store with `$C039` and `$C0EF`. On IWMSPLIT, D2 is high in
both requested modes and low in both fills. On SCCPARK, D0 is
high in both selectors and low in the `A0` fill. Check /CE and
/WR at the SCC, and Q3 and /DEV at the IWM. The traces cannot
distinguish a disabled buffer, wrong direction, contention or
an unexpected sampling edge.

### SCCA14 and IWMA14 on a slim dev54 image

**A write that starts at a RAM address and gets A14 during PHI0 high
reached the SCC and the IWM every time. Plain DMA writes in the same
runs mostly did not.** Each disk ran once on the B1 and ROM 01.

| Write | SCC `$C039` correct | IWM `$C0EF` correct |
|---|---:|---:|
| Plain DMA write | 8 of 48 | 0 of 16 |
| Test write, seven delays | 336 of 336 | 112 of 112 |

The test image is dev54 with a test mode in the boot master. The
guest sets it with a store to its private byte at `$01/BFFE`:
bits 7–6 = `10`, bits 5–0 = delay *n*. For an SCC write or an IWM
write to `$C0EF`, the card then uses three PHI0 cycles in bank E0
or E1. It reads the RAM byte at the device address minus `$4000`.
It starts a write of the device byte at that RAM address and raises
only A14 *n* fabric clocks into PHI0 high. It then writes the saved
byte back. In the connector model, data reaches the slot 74–82 ns
after the PHI0 rise and A14 rises at about `80 + 7.5 n` ns. These
are **not measured pin timings**. In XSim a test write took 3.83 µs
and a plain write 1.88 µs.

To leave timing margin, the image has no Mockingboard, mouse card,
Appli-Card, PC Transporter, Uthernet II, Disk II card, 65C02 core
or TURBO cache, and it refuses ONE//e mode. Run `sa14b_m215` closed
at **+158 ps setup and +57 ps hold**. The image carries the dev54
ARM programs and reports `F1.4.0dev54`. Firmware SHA-256
`bbb1d0224814aa6b57a4831950b98d96fe24deaed6d3dc4576264aad34d17a0e`.
The sources, disks, logs and JTAG dumps are in `build/scc_a14`,
outside the repository.

The procedure is that of [IWMSPLIT](#iwmsplit-on-dev54). Cold boot
the disk on SP1 with vTW off. At **SCCA14 3 W** or **IWMA14 3 WAIT**
run `:vtw on` and `:dma gs boot start` once. The title ends in `D`
when the test is done. Both runs ended with controller error 0.
I read the text page and the logs at `$E0/2000` over JTAG.

**SCCA14** follows SCCPARK. In each trial the guest stores a park
byte at `$E1/BFD2`, checks it, and stores selector 3 or 1 at
`$E1/C039`. The motherboard CPU reads `$C039` on the next handoff.
The wanted reply is `00` for selector 3 and `06` for selector 1.
Each setting has eight rounds of six cases.

| Delay *n* | A14 rise after PHI0 rise (model) | Correct of 48 |
|---|---:|---:|
| Plain write | — | 8 |
| 4 | 110 ns | 48 |
| 8 | 140 ns | 48 |
| 12 | 170 ns | 48 |
| 16 | 200 ns | 48 |
| 20 | 230 ns | 48 |
| 28 | 290 ns | 48 |
| 36 | 350 ns | 48 |

| Park byte | Selector | Wanted | Plain write, replies in eight rounds |
|---|---|---|---|
| `00` | 3 | `00` | `6C` × 7, `00` × 1 |
| `01` | 3 | `00` | `6C` × 5, `06` × 3 |
| `03` | 3 | `00` | `6C` × 4, `00` × 4 |
| `00` | 1 | `06` | `6C` × 6, `00` × 2 |
| `01` | 1 | `06` | `6C` × 5, `06` × 3 |
| `03` | 1 | `06` | `6C` × 4, `00` × 4 |

With a plain write, park byte `01` gave the selector 1 reply on three
of eight rounds for either selector. Park byte `03` gave `00` on four
of eight. `6C` is the register 0 reply, which the `A0` text fill
selects. The 336 test writes returned `00` × 168 and `06` × 168.
`$E1/8039` held its `5A` at all 384 checks. `$E1/D039` held `5A`
in both language card banks at the end.

**IWMA14** follows IWMSPLIT with the same three reads. The guest
alternates `0F` and `07` at `$E1/C0EF`, eight writes per setting,
first with text fill `01` and then with `03`.

| Text fill | Plain write, status bytes | Test writes correct |
|---|---|---:|
| `01` | `80` × 4, `81` × 3, `94` × 1 | 56 of 56 |
| `03` | `83` × 6, `80` × 2 | 56 of 56 |

The motherboard CPU and both guest reads agreed on all 128 trials.
`$E1/80EF` held its `5A`. The Sound GLU, IWM data writes under disk
timing and a reset during the three cycles were not part of either test.

**The guest started without ROM code.** In version 3 of both disks
the native part selects the bank 00 language card RAM, copies the
boot block there so that a 20-byte loader lies at `$FA62`, and
leaves that RAM selected. The guest still pulls its reset vector
from `$FF/FFFC`. Its fetch at `$00/FA62` is a physical read, so it
gets the loader. The loader copies the block to guest RAM and
jumps into it. The helper has no Sound GLU part. XSim gave the
board digits before the board runs: `000000` then `888888` per
setting for the SCC and `0888888808888888` for the IWM.

### SCCA14 and IWMA14 version 4, write cycle only

**The write cycle alone, with no RAM read before it and no write
after it, reached the SCC and the IWM at every delay I tried, in
bank E1 and in bank 00. The RAM byte at the start address changed
at some delays in bank E1 and at none of the four delays in
bank 00.** Each disk ran once on the B1 and ROM 01.

The test image adds two modes to the byte at `$01/BFFE`. Bits 7–6
= `11` run only the write cycle, in bank E0 or E1. Bits 7–6 = `01`
run only the write cycle in the bank of the guest address, here
bank 00. Run `sa14c_m215` closed at **+185 ps setup and +41 ps
hold**. Firmware SHA-256
`5346035fee57d7836cd43b4b2d302d8e63fa4bc71fc64e2221aad17c15ec4d18`.
It also reports `F1.4.0dev54`. The disks show `SCCA14   4` and
`IWMA14   4`.

Before each write the RAM byte at the start address holds `5A`:
`$8039` for the SCC and `$80EF` for the IWM, in bank E1 and in
bank 00. After each write the guest reads the bank E1 byte and the
motherboard CPU reads the bank 00 byte. Each setting has 48 SCC
stores and 8 IWM mode writes.

| Write | Delay *n* | A14 rise (model) | SCC correct | IWM correct | RAM byte at the start address |
|---|---|---:|---:|---:|---|
| Plain | — | — | 8 of 48 | 0 of 8 | `5A` |
| Three cycles | 16 | 200 ns | 48 | 8 | `5A` |
| Write only, E1 | 0 | 80 ns | 48 | 8 | `5A` |
| Write only, E1 | 2 | 95 ns | 48 | 8 | `FF`, every write |
| Write only, E1 | 4, 8, 12 | 110–170 ns | 48 each | 8 each | `5A` |
| Write only, E1 | 16, 20, 28, 36 | 200–350 ns | 48 each | 8 each | The device byte, every write |
| Write only, bank 00 | 4, 12, 20, 28 | 110–290 ns | 48 each | 8 each | `5A` |

At *n* = 2 the byte read `FF` after all 48 SCC stores and all 8
IWM writes. The device bytes were `03`, `01`, `0F` and `07`. At
*n* = 16 and above the RAM byte equalled the device byte each time.
The plain SCC stores returned `6C` × 32, `00` × 9 and `06` × 7.
The plain IWM writes returned status `80` × 8.

The two disks read only the start address. They do not show whether
a different RAM cell changed. Bank 00 has four delays and bank E1
nine. XSim predicted a failed device write at *n* = 0, where its
model raises A14 before the data. The board wrote the device at
*n* = 0.

### IWMA14 versions 5 and 6, delay sweep and RAM cells

**With A14 raised in the first 100 ns of PHI0 high, Mega II RAM
cells changed to `FF`. With a bank E1 access before the write cycle,
no watched cell changed only for delays 4 to 13. In bank 00 no
watched cell changed for delays 10 to 37.** Version 5 ran three
times and version 6 once on the B1 and ROM 01, with the version 4
image.

Both disks run only the write cycle, at every delay *n* from 0 to
39, with eight IWM mode writes per delay. After each write the
motherboard CPU reads RAM cells and puts `5A` back: `$80EF`, and
`$D0EF` with language card bank 1 selected. In the Apple IIe layout
that cell is the RAM cell of `$C0EF`, the start address plus `$4000`.
I did not check that layout on this motherboard. Version 5 reads
the two cells in banks 00 and E1. Version 6 also reads bank E0.

In version 5 the write cycle follows the write to the bank register
`$C037` and one parked read. In version 6 the guest first makes an
access in the bank of the write cycle: a read of `$C0EE` (parts 0
and 2) or a write of `5A` to `$E1/80EF`, the version 4 order
(part 1). In version 6 the guest also reads `$E1/80EF` through DMA
after each write. That read equalled the motherboard CPU's read on
all 960 writes.

**Bank E1 after a bank E1 access** (version 6; parts 0 and 1 agree):

| Delay *n* | A14 rise (model) | IWM write | RAM cells |
|---|---:|---|---|
| 0 to 2, 3 on some writes | 80–102 ns | Correct | `FF` in `$80EF` or in `$D0EF`, in E0 and E1 on the same write |
| 4 to 13 | 110–178 ns | Correct | No change |
| 14 | 185 ns | 3 of 8 and 2 of 8 correct; status `9A`, `8B` | No change |
| 15 to 39 | 192–372 ns | Correct | `$E1/80EF` = the device byte, every write |

**Bank E1 directly after the bank register write** (version 5, three
runs): the cells at *n* = 0 to 3 changed as above. From *n* = 4 to
39 the IWM write was correct and neither bank E1 cell changed.
Version 5 did not read bank E0.

**Bank 00** (version 5 three times and version 6 part 2 agree):

| Delay *n* | A14 rise (model) | IWM write | RAM cells |
|---|---:|---|---|
| 0 to 2, 3 on some writes | 80–102 ns | Correct | `FF` in `$E1/D0EF`, and in `$E0/D0EF` where read |
| 4, 5 | 110–118 ns | Correct | No change |
| 6 to 9 | 125–148 ns | Correct | `$00/80EF` = `00` and `$00/D0EF` = `FF` on the same write: all at 7 and 8, some at 6 and 9 |
| 10 to 37 | 155–358 ns | Correct | No change |
| 38 | 365 ns | 4 or 5 of 8 | No change |
| 39 | 373 ns | 4 of 8 | `$00/80EF` = the device byte on 3 or 4 of 8 |

The runs differ only in the counts at the edges of each range. The
disks read six cells at most. They do not show changes in other
cells. I do not know where the version 5 write cycle in bank E1 put
the byte from *n* = 15, or whether it wrote it at all.

### A14WIDE and A14WSWP, wide RAM check of the write cycle in bank 00

**The write cycle alone in bank 00 wrote the IWM and the SCC at
delays 0 to 37, but at every delay it destroyed RAM in banks E0 and
E1. From delay 4 the lost cells are the whole page whose number is
the low byte of the device address: `$39xx` for `$C039` and `$EFxx`
for `$C0EF`.** Four disks ran once each on the B1 and ROM 01, with
the version 4 image.

Each round is: read `$C0EE`, write the IWM mode to `$C0EF` (`0F`,
`07` in turn), read `$C0EE`, write `01` to `$C039`, all in bank 00.
The motherboard CPU then reads the IWM status and SCC read register
1. A round is good when both match. Before the rounds the
motherboard CPU puts `5A` in a range of pages of each bank, with
language card bank 1 RAM selected. After the rounds it reads the
same pages and reports each cell that is not `5A`. The motherboard
CPU does the fill and the check, so they do not depend on DMA.

| Disk | Test mode | Rounds | Pages checked | Good rounds | Changed cells |
|---|---|---:|---|---:|---|
| A14WIDE 24 | Delay 24 | 4096 | `$10-$BB`, `$D0-$F8` of 00, 01, 02, 03, E0, E1 | 4096 | 512 in E1, 512 in E0, 0 in the other banks |
| A14W2 n=24 | Delay 24 | 4096 | `$40-$BB`, `$D0-$F8` of the same banks | 4096 | `$EF00-$EFFF` in E1 and in E0, 0 in the other banks |
| A14W2 PLN | Off (plain writes) | 4096 | As A14W2 | 0 | 0 |
| A14WSWP 00 | Delays 0 to 39 | 1024 per delay | `$34-$BB`, `$D0-$F8` of 00, 01, E0, E1 | See below | See below |

In `$EF00-$EFFF` each even offset held `FF` and each odd offset
`00`, in both banks. These are not the written bytes. The first
disk gave counts only. The second disk does not read page `$39`;
the difference of 256 cells per bank between the two disks fits
that page, and the fourth disk found it changed.

A14WSWP checks the four banks after each delay, logs the first six
changed cells of each bank and puts `5A` back:

| Delay *n* | A14 rise (model) | Good rounds | Changed cells |
|---|---:|---:|---|
| 0 to 2 | 80–95 ns | 1024 | 256 in E1 and 256 in E0, from `$D000`: the RAM cells of `$C0xx` |
| 3 | 102 ns | 1024 | 2304 in E1 from `$3800`, 2560 in E0 from `$3900` |
| 4, 5 | 110–118 ns | 1024 | 512 in E1 and 512 in E0, from `$3900` |
| 6 to 9 | 125–148 ns | 1024 | E1 and E0 from `$3900`; 98 cells in bank 00 and 98 in bank 01 at each delay, at `$xx39` and `$xxEF` |
| 10 | 155 ns | 1024 | E1 and E0 from `$3900`; `$00/8039` = `DA` |
| 11 to 33 | 163–328 ns | 1024 | E1 and E0 from `$3900`; none in banks 00 and 01 |
| 34 to 37 | 335–358 ns | 1024 | E1 and E0 from `$3900`; 68 and 109 more cells at delay 34 |
| 38 | 365 ns | 536 | E1 and E0 from `$3900` |
| 39 | 373 ns | 305 | E1 and E0 from `$3900`; `$00/8039` = `01`, `$00/80EF` = `07` |

At `$3900` the cells held `00`, `FF` in turn. The bank 00 cells at
delays 6 to 9 held `FF` and `00` in turn by page.

The bank 00 damage at delays 6 to 9 reached the test's own code in
bank 00 (`$08EF` and `$0939` are on the damaged lines). From delay
6 the scan no longer cleared its count, so the log holds the low
byte of a running sum. Read as differences, the E0 and E1 counts
from delay 6 are multiples of 256 and the bank 00 and 01 counts are
as in the table. The logged cell addresses do not depend on the
count. Above delay 5 this run therefore shows that page `$39`
changed in E0 and E1 at each delay, not how many pages changed.

IWMA14 versions 5 and 6 read only cells in pages `$80` and `$D0`.
That is why they showed no change in bank 00 mode at delays 10 to
37.

### A14WSWP E1, wide RAM check of the write cycle in bank E1

**With the write cycle in bank E1, after a bank E1 access, delays 4
to 13 wrote the IWM and the SCC on all 1024 rounds and changed no
checked RAM cell.** One run on the B1 and ROM 01. The image is the
version 4 image with the Sound GLU added to the test path
(`build/scc_a14/fw3`); its place and route differs from the image
of the bank 00 runs.

The disk is the A14WSWP disk above with the device addresses in
bank E1 and the test mode that keeps the write cycle in bank E0 or
E1. Each round reads `$E1/C0EE` before each of the two write cycles.
The check covers pages `$34-$BB` and `$D0-$F8` of banks 00, 01, E0
and E1. No test code was damaged in this run.

| Delay *n* | A14 rise (model) | Good rounds | Changed cells |
|---|---:|---:|---|
| 0 | 80 ns | 1024 | 256 in E1 and 256 in E0, from `$D000` |
| 1 | 87 ns | 1024 | 512 in E1 and 512 in E0, from `$8000` |
| 2 | 95 ns | 1024 | 512 in E1 from `$8000`, 256 in E0 from `$8000` |
| 3 | 102 ns | 1024 | 256 in E1 and 256 in E0, from `$8000` |
| 4 to 13 | 110–178 ns | 1024 | None |
| 14 | 185 ns | 0 | None |
| 15 | 192 ns | 964 | `$E1/8039` = `01`, `$E1/80EF` = `07` |
| 16 to 39 | 200–372 ns | 1024 | `$E1/8039` = `01`, `$E1/80EF` = `07` |

The changed cells at delays 0 to 3 held `FF`, `00` in turn. Banks
00 and 01 had no changed cell at any delay. The check does not cover
pages `$00-$33`, `$BC-$CF` and `$F9-$FF`, or banks 02 and above.

### A14WSWP GL, Sound GLU write cycle in bank E0

**The Sound GLU took the write cycle at every delay. Delays 4 to 13
changed no checked RAM cell, as for the IWM and the SCC.** One run
on the B1 and ROM 01 with the `build/scc_a14/fw3` image.

Each round reads the Sound GLU address pointer low at `$E1/C03E`,
writes it (`96`, `69` in turn) with the write cycle, and the
motherboard CPU reads `$C03E` back. For `$C000-$C06F` the controller
keeps the slow bank that is in use, so the read and the write cycle
ran in bank E0. The run did not test the Sound GLU data register
`$C03D`.

| Delay *n* | A14 rise (model) | Good rounds | Changed cells |
|---|---:|---:|---|
| 0 | 80 ns | 1024 | 256 in E1 and 256 in E0, from `$D000` |
| 1 | 87 ns | 1024 | 512 in E1 and 512 in E0, from `$8000` |
| 2 | 95 ns | 1024 | 512 in E1 from `$8000`, 256 in E0 from `$8000` |
| 3 | 102 ns | 1024 | 256 in E1 and 256 in E0, from `$8000` |
| 4 to 13 | 110–178 ns | 1024 | None |
| 14 | 185 ns | 1024 | `$E0/803E` = `ED` |
| 15 to 39 | 192–372 ns | 1024 | `$E0/803E` = `69` |

### A14VPLN on the `fw4` image, plain writes with a fixed delay

**Plain guest writes reached the IWM mode register and the SCC in
4096 of 4096 rounds, and no checked RAM cell changed.** One run on
the B1 and ROM 01.

The `build/scc_a14/fw4` image has the sources of commit `62ba04e`
with the slim stand-ins. Its controller sends each guest write to the
SCC, the IWM mode register and the Sound GLU as one write cycle in
bank E0 or E1, with A14 raised at delay 9 (about 148 ns after the
PHI0 rise in the model). It has no test byte. The same disk gave 0
good rounds on the `fw2` image, where plain writes had no A14 step.

| Check | Result |
|---|---|
| Good rounds (IWM mode byte and SCC byte, read by the motherboard CPU) | 4096 of 4096 |
| Changed cells, pages `$40-$BB` and `$D0-$F8` of banks 00, 01, 02, 03, E0, E1 | 0 |
| Controller status at the end | `19E00020`, as in simulation |

The disk does not write the Sound GLU. FPGA timing of the image:
setup +0.169 ns, hold +0.027 ns (`build/sa14f_hd_m215`).

### GS/OS start on the fw4 and fw5 slim images

Two slim test images started GS/OS from the card. Each run ended in a crash
during the GS/OS start. The slim images have no full-image GS/OS run on record.

- fw4 (commit `62ba04e`, final write cycle): screen `Fatal system error-> 0681`.
  The frozen guest trace shows ROM 01 at `$FF/2126` doing `JSL $00C7A1`, the
  internal slot 7 firmware entry. The guest read the card's SmartPort ROM at
  that address and ran into `BRK` at `$C7AE`.
- fw5 (commit `c606060`, final write cycle): the GS/OS loader at `$00/748A`
  called SetHeartBeat `$1203` and IntSource `$2303`. The tool dispatcher wrote
  `03 00` to `$FE/012F`. ROM 01 has `C7 05` (`CMP [$05]`) at `$FE/00E2`; the
  guest ran `87 05` (`STA [$05]`), which is `C7` with bit 6 lost. The dispatcher
  then left with "tool not found", and the loader returned into `BRK` at
  `$74BA`.

The fw5 trace matches the bad cached ROM byte of the next section: one lost
1 bit in a ROM opcode. The fw4 trace does not prove the same cause.

### Guest ROM boot on the slim image

**Two guest ROM boots on the slim image stopped on a ROM byte with
one lost 1 bit. Both bytes came from the controller ROM cache.**
Version 2 of the disks let the guest run the ROM boot, as IWMSPLIT
does. On this image the screen stayed at the ROM title and SmartPort
served no block. I read two of the frozen 512-row traces.

| Boot | First traced request | Address | Read | ROM 01 | Result |
|---|---:|---|---|---|---|
| 3 | 350,852 | `$FF/9F90` | `D2` | `F2` | `PEA $9FF2` pushed `9FD2`. The return ran data and hit BRK at `$FF/00D3`. |
| 5 | 373,946 | `$FE/0139` | `EF` | `FF` | The tool set 2 pointer became `$EF/0000`. The dispatcher read `FF FF` there, returned to `$FF/0002` and hit BRK. |

| Trace | FE/FF reads | Physical | From cache | Differ from ROM 01 |
|---|---:|---:|---:|---:|
| Boot 3 | 106 | 37 | 69 | 1, from cache |
| Boot 5 | 59 | 25 | 34 | 1, from cache |

Neither window holds the read that filled the bad cache entry.
The two dev51 cold boots in `build/dev51_live` failed the same way:
D1 missing at `$FE/013D` and D2 missing at `$FF/01C9`, both on
cache hits. Across the four captures, no physical FE/FF read in a
window differs from ROM 01.

The routed slim and dev54 designs agree at the pads.

| Path | Slim `sa14b_m215` | Dev54 candidate |
|---|---:|---:|
| Data, R/W and PHI0 pads to their first register | 1.38–1.46 ns | 1.38–1.46 ns |
| PHI0 pad to data pads D0, D4, D5, D7, slowest | 8.72–9.66 ns | 9.12–9.95 ns |
| PHI0 pad to data pads, fastest | 2.99–3.46 ns | 3.22–3.64 ns |
| PHI0 pad to DIR_D, slowest | 7.14 ns | 7.51 ns |

Neither build log reports an unbound constraint. Dev54 with the
full fabric ran IWMSPLIT through the same guest ROM boot. The
cause of the bad cache bytes is not known.

### SPEEDO on the IIgs

The owner saw 5.88 MHz at 7 MHz with all cycle checks passing and
11.77 MHz at 14 MHz and above with few checks passing. XSim ran
SPEEDO 1.02's assembled loops at their original addresses with
the GSBOOT helper, 14 MB, 100 MHz CPU clock and 975 ns PHI0.
These figures use 126 passes per loop and include native handoffs.
They exclude the dashboard's frame polling and calibration.

| Preset | Mixed MHz | SCREEN WR mirrored MHz | SCREEN WR private MHz |
|---|---:|---:|---:|
| 7 MHz | 5.85 | 1.88 | 5.84 |
| 14 MHz | 11.49 | 1.93 | — |
| 28 MHz | 12.02 | 1.93 | — |
| Max | 12.02 | 1.93 | 9.31 |

The [CPU cache](hdl/apple/vtw_acc_island.sv) accepts fixed ROM hits
in GS mode. Each mixed pass used 77 CPU cycles, 17 local idle cycles
and zero local cache hits. The other 60 accesses waited for the
controller. A handoff after 128 PHI0 cycles costs about 23 µs in
the native loop. At Max a NOP can finish its idle cycle locally.
An immediate load needs a second RAM read. Both still retire two
CPU cycles. SPEEDO uses half the elapsed NOP time as a cycle, so
those unequal waits change the reported counts.

Mirroring changed the mixed result by less than 0.01 MHz. The
mirrored SCREEN WR result matches the reported 1.94 MHz closely.
The private run exceeded the reported 3.87 MHz. The fixture supplies
a ready signal in place of the full capture FIFO and ARM renderer.
Check actual video wait time and the active preset before assigning
the difference to either.

With **Motherboard RAM** the owner reported 0.54 MHz. XSim at Max
ran 64 passes of the same mixed loop in 9,153.3 µs. That gives
`64 × 77 / 9,153.3 = 0.5384 MHz`. The register loop gave 0.6564 MHz.

The mixed loop had zero RAM cache hits. Each pass made 53 physical
reads (42 from the code page) and seven writes. The [boot master](hdl/apple/apple_gs_boot_master.sv)
invalidates the whole RAM cache on stores, including the six writes
per pass to the stack and zero page. Of 9,388 PHI0 cycles, 3,840
carried guest reads or writes, 4,023 read the parking address,
1,464 went to the native helper and 61 selected the DMA bank.
The processor spent most of its time waiting for the slot bus.

## F1.4.0dev53 test image, 22 December 2026

Vivado 2025.2 built commit `74f76822` from scratch. Both runs below
passed on the first route at the normal board limits. The firmware uses
`v53a215`. The package audit checked all four partitions, the CPU1
image, the bitstream in the XSA and the recovery manifest.

| Full build | Setup | Hold | Pulse width |
|---|---:|---:|---:|
| v53a215 | +62 ps | +10 ps | +265 ps |
| v53c258 | +31 ps | +48 ps | +265 ps |

Firmware SHA-256 `bc1451869409705f38ce21830028d83178b54ac8bd2f69a5b94fe579fa6dcc17`.

### Simulation

- With Appletini fast RAM, vTW keeps its own copy of bit 7 at
  `$E1/15FF`. Each takeover starts with that bit clear. vTW also
  clears the bit on writes to physical RAM so a keyboard reset cannot
  reuse a jump into guest RAM. Motherboard RAM mode passes it through.
  With the dev52 counts already in RAM, ROM 01 ran the sizing code
  and found 224 fast banks in 14 MB mode. The physical byte ended at
  `$7F`. The 8 MB sizing test found 128 fast banks.
- Only mapped SCC accesses at `$C038–3B` get the new timing. Write
  data reached the simulated connector 39.2–46.5 ns after PHI0 rose.
  With /WR falling at 75 ns and 12 ns through UF2, setup was at least
  16.5 ns. Reads sampled 30 ns earlier. With /RD falling at 165 ns,
  250 ns access and 17 ns to the input, all 64 RR3 reads returned
  zero even with no hold after PHI0 fell. At 280 ns access, 43 failed.
  We have no strobe measurements from the board.
- The old GS cached setting now reads **Max (cached)**. It leaves the
  65816 uncapped. The other settings limit CPU speed at the next vTW
  boot and leave motherboard DMA timing alone. In the 14 MB private
  video test, 1,024 HGR stores took 191 µs at Max, 589 µs at the
  nominal 14 MHz setting and 2,886 µs at 2.8 MHz.
- All hosts show `A:APPLETINI` in columns 30–40 of the last row.
  Moving the colon six columns right required a six-cycle cut to the
  II/II+ delay. The slot ROM tests passed on the A3 and B1 pad models.

### B1 and ROM 01 results

The owner confirmed that warm reboot worked. With mirroring on and
Max, GSPROBE reported `00E0 00E0 0000` at 14 MB. All 64 SCC samples
still had D6 set. Both the first byte and the OR were `$6C`.
System 6.0.1 stopped with `$0201` after 39 SmartPort reads. At 8 MB
it reached Finder and froze with the watch cursor after 1,906 reads.

### Reserving bank DF after dev53

In XSim, ROM 01 rejected a 64 KiB NewHandle request with attributes
`$8019` when the free region ended at `$E0/0000`. The bank check at
`$FF/0B8D` and the offset check at `$FF/0B9A` reject that candidate.
The test used the call from a 6.0.4 loader. The 6.0.1 board trace
did not cover the call.

With bank `$DF` reserved, ROM 01 and ROM 3 both found 223 fast banks.
ROM 01 allocated that handle at `$DE/0000`. The 8 MB control still
found 128 banks and allocated at `$7F/0000`. Verify the 14 MB setting
on hardware with GSPROBE (`00DF 00DF 0001`) and System 6.0.1.

I also booted **System 6.0.4** from fresh copies of the same disk in
a local KEGS 1.38 test build. I raised the emulator's RAM ceiling
to 224 banks in both 14 MB cases and changed the sizing constants in
the in-memory ROM patch. XSim checks the separate FPGA operand logic.

| ROM | Fast banks installed | Reported counts | Result | SmartPort reads |
|---|---:|---|---|---:|
| 01 | 224 | E0 E0 00 | `$0201` | 39 |
| 01 | 224 | DF DF 01 | Finder | 2,142 |
| 01 | 223 | DF DF 01 | Finder | 2,142 |
| 3 | 224 | DF DF 01 | Finder | 2,004 |

The failing ROM 01 run stopped at the same read count as dev53 on
6.0.1. The reserved bank still needs a board test.

### Finder interrupt loop

Two captures of the frozen guest contained 29 complete loops. Each
had the same 218 reads after removing the native helper traffic.
The slot recorder sees only 16 address bits. The B1 fetch register
placed the CPU at `$E1/0010`, `$E1/84F6–85CB` and `$00/C075`.

XSim reproduced all 218 addresses and bytes with the captured SHR
page, ROM 01 and the observed `FC 0C F7` in place of `5C CC B7`.
The test assumed X = 8. The board did not report X.

1. `JSR ($F70C,X)` reads `F6 84` from the ROM overlay at `$E1/F714`
   and executes pixels at `$E1/84F6`. X = 7 went elsewhere.
2. `$E1/85CB` contains BRK. In emulation mode the CPU takes the
   `$FFFE` vector to `$00/C074`, then jumps back to `$E1/0010`.
   Of 220 fetch and transfer-count samples, 204 fit the same five-count
   window modulo the simulated 297 transfers per loop. Native mode
   needed 300 with an 8-bit accumulator or 370 with 16 bits.
3. A single bad vector fetch with intact RAM reached `$FF/B7CC` on
   the next pass. Repeating the bad reads kept the loop going, as
   did bad bytes in RAM. The board capture missed the first bad fetch.
   D5–D7 differed. The damaged VGC pins carry D3 and D4.

The loop never accessed `$C039`. With the normal jump, supplying
`$6C` instead of zero at `$C039` made ROM 01 skip the remaining IRQ
checks as in AppleWorks. The vector stayed intact. After a remote
IIgs reset without Open Apple, the motherboard CPU reached Finder.
In 39 interrupt passes it read `5C CC B7 FF` and SCC RR3 = zero every time.
Restarting only the guest had left ROM 01 polling `$C0EE` at `$FF/6A64`.

### DMA timing and HDMI border

XSim interleaved 64 SCC selector/read pairs with 256 reads of the
four jump bytes through the B1 pad model. At 30 ns RAM data hold,
moving /WR from 75 to 45 ns made all 64 selectors miss in the model.
All 256 RAM reads still matched. The missed selector returns the
assumed RR0 byte. We have no board measurement of RR0 or /WR.
At 75 ns /WR, reducing RAM data hold from 7 to 4 ns caused 30 bad
reads. The released test bus read `$FF`, unlike the Finder sequence.
These tests show separate failure modes. They do not identify the
first corrupting access.

The owner saw intermittent color changes on Appletini HDMI. The
simulated border stayed at zero during the SCC and vector traffic.
A control write of `$12` to `$C034` changed it to 2. A native stack
can reach that register, but an emulation stack wraps in page one.
The captured Finder loop had no `$C034` writes.

An earlier dev50 boot did capture a border change. Request 454 read
`$2E` at `$E1/C034` after an earlier `$26`. ROM 01 at `$FF/B66D`
keeps D3 when it masks the byte with `$3F`. Replaying the recorded
writes `A6 AE E6` through the B1 pad and video models produced border
colors 6, E, 6. Clearing D3 on just that read and recalculating the
ROM writes kept the border at 6. The damaged VGC could explain this
bit. We still need a trace during the dev53 flicker.

### SCC and scan-line interrupts

The dev52 AppleWorks capture includes 164 complete interrupt passes.
With the ROM cache warm, XSim reproduced all 4,920 compared accesses
using ROM 01, a held IRQ, the saved register values and the recorded
SCC responses. The comparison covers the low addresses, directions
and bytes at the jump, save area and SCC. It excludes helper reads.
The ROM returned early for all three responses (`6C`, `06`, `E8`).
This explains the loop once the bad reads start.

In KEGS, dropping just the selector 3 writes at `$C039` let the SCC
return its own RR0 value of `$6C`. Starting the fault after 1,804
reads stalled 6.0.4 at 1,814. Over a million interrupts followed,
with one visit to `$E1/0028` in the whole boot. The jump at
`$E1/0010` stayed intact. The board may also have a read timing
fault. Compare RR0 and RR1 on the board before changing SCC timing.

The private-video stall on dev52 looked different. Both 6.0.1
boots stopped at 1,804 reads. On the second, 77 of 220 fetch samples
showed `$E1/0028`. ROM 01 checks `$C023` bits 7, 5 and 1 before it
calls that scan-line handler. Private video can leave the physical
VGC reading old scan control bytes at `$E1/9D00–9DC7`.

I varied the scan interrupt source in KEGS while keeping the guest's
video memory unchanged. With bit 6 set on all 200 physical lines,
the handler ran 38,517 times in 1,800 frames and Finder still came up.
Copying just the guest's bit 6 gave two calls, the same as mirroring.
Forcing a missed scan acknowledgement at `$C032` kept `$C023` at
`$E2` and stalled at 2,035 reads with 536,076 handler calls. That
models a stuck interrupt. We have no evidence yet of a missed
acknowledgement on the board.

At the 1 MHz setting I also dropped 11 of every 12 RR3 selects
after 1,804 reads. I chose that rate to stress the interrupt path.

| Physical scan flags | Missed selects | Reads at frame 6,000 | Screen |
|---|---|---:|---|
| Follow guest | None | 2,142 | Finder |
| Follow guest | 11 of 12 | 2,142 | Finder |
| All set | None | 2,048 | Drawing the menu bar |
| All set | 11 of 12 | 2,035 | Welcome, full bar |

The combined run spent the last 42 seconds at 2,035 reads. It reached
Finder at the emulator's ZipGS speed. All four runs kept the jump
intact. This shows how interrupt load can delay startup. It does
not reproduce the board's halfway stop. I excluded runs that added
an artificial IRQ delay because KEGS reported late events.

### GSIRQ on a B1 and ROM 01

Build with `python software/gs_native_check/build.py --gsirq`.
The boot block reads the SCC control port and writes only register
selectors to it. It makes no disk writes.

1. Cold boot `build/gs_irq/GSIRQ.po` on SP1 with vTW off. Use
   Appletini 8 MB, mirroring on and Max for the later guest run.
   Record the **GSIRQ 1** screen. A second cold boot with vTW on
   compares the two CPUs. Only a native boot can monitor a guest.
2. Each column takes 64 samples. RR0 reads directly. RR1 and RR3
   select 1 and 3 before reading. GAP adds two slow RAM reads after
   selecting 3. E0 repeats RR3 after a bank E0 access instead of E1.
   The four rows show the first byte, bitwise OR, nonzero count and
   count differing from the first, all in hex.
3. In KEGS the first row read `6C 07 00 00 00`. Suppressing both
   selector writes gave five `6C` bytes. Use the actual motherboard
   results as the baseline. If GAP alone recovers, check the delay
   between accesses. If E0 alone recovers, check bank selection.

XSim ran the boot block on the vTW CPU with a simple SCC model.
All 64 RR3 pairs used bank E1. GAP added exactly two physical reads
to each pair. All 64 E0 pairs used bank E0. The first row matched
the KEGS control.

For a Finder capture, leave the native GSIRQ boot running. It reads
the jumps every 256 idle polls and brackets them with `$E0/BFD0` and
`$E0/BFD1`. It keeps the Sound GLU handoff in physical bank 01.
Use Appletini fast RAM so guest writes cannot overwrite the monitor.

1. Switch SP1 to System 6.0.1 in the Appletini overlay without a
   reset. Run `:vtw on` on CPU0 UART. This saves the vTW setting.
   Verify the idle B1 configuration at `0x40040020` is `4700002D`.
   Take a short SDD bus capture and verify the native markers first.
2. Arm the rolling slot capture, run `:dma gs boot start` and save
   the ring as soon as the loop appears. Check for writes to
   `$0010–13` and `$C034` before the first bad read. The slot
   exposes only the low 16 bits. Use the guest fetch or trace for
   the bank. A capture that starts in the loop misses the cause.
3. Once disk I/O has stopped, use `:dma gs boot stop`. Verify
   state 0 and run 0. Take another short SDD capture **before RESET**.
   Reset can rebuild the table. Restore the original vTW setting
   after saving the samples.

Decode raw 64-bit SDD records with
`python scripts/gs_irq_capture.py bus.bin`. For a full wrapped ring
add `--next-byte N` with the producer offset at capture end. Use
`--guest` to find the three-byte guest reads separated by `$BFD2`
in the Finder loop. The tool reports changes and counts full matches.
A different bus sequence can escape this filter.

In a two-CPU XSim test, forcing the guest to read `FC 0C F7` and
placing those bytes in RAM gave identical 346-row guest traces.
After guest stop, the native monitor read `5C CC B7 FF` in the first
case and `FC 0C F7 FF` in the second. A later good sample cannot
exclude an earlier transient change. The monitor also adds bus
cycles, so compare a normal boot if the freeze disappears.

### GSIRQ results on dev53

On ROM 01 the motherboard read the same byte 64 times in each
column. Ten complete native samples showed `5C CC B7 FF` at
`$E1/0010` and `5C DE B5 FF` at `$E1/0028` before GS/OS loaded.
With vTW on, the B1 reported `4700002F` (8 MB, mirror, Max, running).

| Test | Native byte | vTW reads out of 64 |
|---|---|---|
| RR0 | `6C` | 64 × `6C` |
| RR1 | `06` | 54 × `6C`, 5 zero, 5 other nonzero, OR = `EE` |
| RR3 | `00` | 59 × `6C`, 5 zero |
| GAP | `00` | 58 × `6C`, 6 zero |
| E0 | `00` | 64 × `6C` |

Extra time between accesses and bank E0 both failed to restore
reliable RR3 reads. GSIRQ alone cannot tell which access failed.

### SCCSPLIT on dev53

Build with `python software/gs_native_check/build.py --split`.
Use a B1 on ROM 01 with **less than 8 MB of physical fast RAM**.
The boot block uses the bank count at `$E1/1624` to distinguish the
8 MB guest from the motherboard. It uses slow RAM for the handshake
and sample log. The only SCC writes select RR3 on channel A.

1. Put `build/gs_split/SCCSPLIT.po` on SP1. Cold boot with vTW off,
   Appletini 8 MB, mirroring on and Max. Leave **SCCSPLIT 1 WAIT**
   on screen. Keep the same disk mounted.
2. On CPU0 UART, run `:vtw on` to save the setting. Verify
   `0x40040020` reads `4700002D` with the guest idle. Run
   `:dma gs boot start` once without resetting the IIgs. The two
   CPUs now run different parts of the same boot block.
3. At **DONE** the screen shows counts of zero bytes in hex out of
   `40` samples. An E on the second row means the handoff timed out.
   Discard that run. To inspect individual bytes, read the six
   consecutive 64-byte columns in the B1 main video shadow starting
   at `0x3F102000` (slow RAM `$E0/2000–217F`).

For NN, NG, GN and GG the first letter selects RR3 and the second
reads it. N means the motherboard CPU and G means vTW. AN and AG
are unselected native reads immediately after NG and GG respectively.
They should read RR0 (`6C`) once the guest read has consumed the
selection. A zero there suggests the selection remained pending.
Check NN first. If NN and NG work but GN and GG fail, investigate
the guest write. If NN and GN work but NG and GG fail, investigate
the guest read.

In XSim both 65816 cores ran the assembled boot block. The test
modeled RR0 as `6C` and RR3 as zero. Each row took 64 samples per
column and completed one Sound GLU handoff before the test.

| Simulated SCC behavior | NN | NG | GN | GG | AN | AG |
|---|---|---|---|---|---|---|
| Control | 40 | 40 | 40 | 40 | 00 | 00 |
| Ignore guest selects | 40 | 40 | 00 | 00 | 00 | 00 |
| Guest samples `6C` on RR3 but consumes it | 40 | 00 | 40 | 00 | 00 | 00 |
| Guest samples RR3 correctly but leaves it selected | 40 | 40 | 40 | 40 | 40 | 40 |

### SCCSPLIT hardware result

The ROM 01 B1 booted SCCSPLIT on SP1 with vTW off. CPU0 then
enabled vTW with Appletini 8 MB, mirroring on and Max. The guest
booted the same block without resetting the motherboard. The B1
reported `4700002F` and the guest reached the final loop at
`$00/097F` with no controller error. SmartPort counted two reads
and zero writes. Two JTAG reads of the 384 sample bytes agreed
with each other and the screen (`40 40 02 05 00 00`).

| CPU selecting RR3 | CPU reading | Returned `00` | Returned `6C` |
|---|---|---:|---:|
| Motherboard | Motherboard | 64 | 0 |
| Motherboard | vTW | 64 | 0 |
| vTW | Motherboard | 2 | 62 |
| vTW | vTW | 5 | 59 |

The two follow-up columns each contained 64 copies of `6C`.
The failure follows the vTW selector write. The motherboard itself
read RR0 after 62 of the 64 guest selects. When the motherboard
selected RR3, vTW read it correctly every time. The test cannot
distinguish a missed write strobe from wrong data at the strobe.
Check the SCC write timing next and keep the read timing unchanged
for that comparison.

### SCCPARK on dev53

Build with `python software/gs_native_check/build.py --park`. Follow the
SCCSPLIT steps above with `build/gs_park/SCCPARK.po` on SP1. Use the same
disk for both CPUs. The guest saves the byte at `$E1/BFD2`, writes and
checks each test value there, then restores the byte on completion.
Discard a run that displays E. Either the check or the handoff failed.

Each label gives the byte the B1 reads at `$BFD2` just before the SCC
write, then the selector vTW writes to `$E1/C039`. The motherboard CPU
reads `$E0/C039` on the next handoff. The test runs all six cases in
order 64 times. The screen counts **zero bytes** in hex. Check the
raw log at `0x3F102000` as well. On this machine RR0 reads `6C`, RR1
reads `06` and RR3 reads `00`.

| Label | Previous byte | Selector | Returned 6C | Returned 06 | Returned 00 | Other |
|---|---|---|---:|---:|---:|---|
| 03 | 00 | 03 | 57 | 0 | 6 | 1 × E8 |
| 13 | 01 | 03 | 39 | 19 | 6 | 0 |
| 33 | 03 | 03 | 40 | 0 | 24 | 0 |
| 01 | 00 | 01 | 59 | 2 | 3 | 0 |
| 11 | 01 | 01 | 38 | 23 | 3 | 0 |
| 31 | 03 | 01 | 42 | 2 | 20 | 0 |

On ROM 01 with 8 MB, mirroring on and Max, the screen read
`06 06 18 03 03 14`. The slot recorder retained the last 369 of 384
cases. In all 369 the preceding read and selector matched the test,
and the native read and store matched the log. The recorder samples
late in the cycle. It cannot tell us what UE15 saw when /WR fell.

With selector `03`, 18 of the 19 rounds that returned `06` after
`01` returned `00` after `03`. With selector `01`, changing the prior
byte from `00` to `03` raised the zero count from 3 to 20. A missed
strobe alone does not explain this effect. Suspect stale data at
the write edge. Matching the previous byte to the selector still
gave `6C` in 40 of 64 RR3 tests.

In XSim both CPUs ran the same boot block. A model that took the
intended selector gave `40 40 40 00 00 00` and all 192 RR1 reads
returned `06`. Forcing the SCC to take the preceding byte gave
`00 00 40 00 00 40`. These controls check the test and show the
direction of the effect. Neither reproduces the exact hardware counts.

### SCC write timing budget

The dev53 v53a215 checkpoint gives 1.415 ns from PHI0 input to the
input register. The three sampled stages add 15–22.5 ns at 133 MHz.
From the last stage Vivado reports up to 6.809 ns to data direction
and 9.091 ns to data tri-state control. With the B1 buffer budgets
in `hdl/constraints/appletini_yarz.xdc`, the estimated connector delay
in ns is `5.1 + 1.415 + (15 to 22.5) + max(6.809 + 8.5, 9.091 + 6.3)`,
or about 37–44 ns. This estimate refines the earlier simulation.

XSim ran 64 RR3 pairs with those delays, a 12 ns delay through UF2
and the [Z8530 setup target of 10 ns](https://ftpmirror.your.org/pub/misc/bitsavers/components/zilog/_dataBooks/1995_Zilog_Serial_Communications_Controllers.pdf#page=44).
The test kept the dev53 read path and varied /WR relative to slot
PHI0. Counts include data that arrived after the edge in both columns.

| Assumed /WR fall | Data arrived after /WR fell | Setup below 10 ns |
|---|---:|---:|
| 45 ns | 64 | 64 |
| 50 ns | 54 | 64 |
| 55 ns | 11 | 64 |
| 60 ns | 0 | 54 |
| 75 ns | 0 | 0 |

At 50 ns, removing one sampling stage still left all 64 writes below
10 ns setup. Direct PHI0 gating gave 16.8 ns setup but dropped drive
on a 10 ns dip starting 12 ns after the rise. A 5 ns pulse 46 ns
before the rise could start drive early on both dev53 and the direct
path. These are injected faults. We have no measurement of such pulses
on this board.

An experimental circuit armed late in PHI0 low and held the first
rise until the filtered high phase. With an assumed 25 ns connector
delay it survived the dip and gave 13 ns setup at a 50 ns strobe.
Waiting nine more fabric clocks after lockout let a pulse 17 ns
before the nominal rise start drive early. Waiting ten rejected it
but missed setup on 39 of 64 writes with a 480 ns low phase. These
variants ran only in simulation. Keep read timing and other writes
unchanged while testing the SCC write path.

The [IIgs schematic](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple%20IIgs%20schematic.pdf#page=4)
shows UE13 and UD14 generating /WR. Sheet 7 shows UF2 between the
slot and motherboard data buses. The 12 ns assumption requires UF2
to be ready in the write direction. Check D0 and D1 at the slot and
at UE15 against /WR, /CE and PHI0. If the slot has the right data
in time but UE15 does not, check UF2 direction and enable before
advancing the B1 again.

### Next checks on ROM 01

- Capture the transition into the Finder loop on an 8 MB boot.
  The dev53 automatic trigger already fired on normal startup code
  at `$02/151F`. Use the slot recorder and native monitor above.
- Repeat SCCSPLIT and SCCPARK after changing the write path, then retest
  AppleWorks. Expect `40 40 40 40 00 00` and `40 40 40 00 00 00`
  respectively. Check all three SCCPARK RR1 columns for `06`. For the private
  video stop, capture `$C039`, `$C023` and `$C032` together. Check
  whether the scan request clears and how soon it returns.

## F1.4.0dev52 on B1 and ROM 01

### RAM count at vTW startup

With 14 MB and video mirroring on, System 6.0.1 reached Finder. About
This Apple IIgs showed 1,280K. GSPROBE read the same three words with
vTW on and off. The 18 fast banks plus two slow banks explain that total.

| ROM 01 test | `$E1/1624` | `$E1/173E` | `$E1/1746` | Reached `$FF/02FC` |
|---|---|---|---|---|
| Physical IIgs, either CPU | 0012 | 0012 | 00CE | Unknown |
| GSSquared 8 MB, keep marker | 0012 | 0012 | 00CE | No |
| GSSquared 8 MB, clear marker | 0080 | 0080 | 0060 | Yes |
| XSim 14 MB, keep marker | 0012 | 0012 | 00CE | No |
| XSim 14 MB, clear marker | 00E0 | 00E0 | 0000 | Yes |

GSSquared started with the board's three counts and the invalid reset
checksum that GSBOOT writes to `$00/03F4`. With `$A5` at `$E1/0168`,
ROM 01 skips clearing `$E1/15FF` and can reuse the old memory map at
`$FF/01EE`. Clearing only `$E1/15FF` before reset made the ROM size RAM
again. Both runs ended with `$FFFF` at `$E1/15FE`.

XSim ran the same ROM entry on the guest 65816 with the dev52 memory
controller and an initialized memory map. The cleared run made 667
PSRAM line requests. The control made none. These tests cover a new
takeover. They do not cover ROM 3, an in-guest restart or a change to
firmware on the board.

### Keyboard reset while the guest owns fast RAM

System 6.0.1 stopped halfway through startup with private video. Two
keyboard resets gave `$0682` before A:APPLETINI. After the first reset
vTW had stopped, the guest boot count stayed at one and SmartPort
still showed 1,804 reads. Finder Restart with mirroring on kept the
guest running and worked.

The dev52 capture from a later 6.0.1 boot shows a jump from shared
slow RAM at `$E1/1688` to guest fast RAM at `$03/905A`. Rows 173–190
show the jump and 14 bytes of code. GSSquared running System 6.0.4
at the loading bar had the same 14 bytes at `$04/905A` in its own
8 MB map.

1. An ordinary ROM 01 reset from Finder reached slot 7. Replacing only
   fast banks 00 and 01 with an earlier snapshot also reached slot 7.
2. At the 6.0.4 loading bar, the test restored banks `$00–11` and the
   private video ranges in E0/E1 from a fresh slot 7 boot. It kept
   the other slow RAM, invalidated the warm vector checksum as GSBOOT
   does and reset. It set bit 7 in the result of the ROM's Open Apple
   read at `$FF/8538`.
3. ROM 01 read `$FFFF` at `$E1/15FE`. At `$FF/01F4` it called
   `$E1/1688`. The jump still pointed to `$04/905A`. The motherboard
   copy held `$00` there, so the CPU executed BRK. A second reset
   took the same path. A separate run replacing only bank 04 also
   reached the missing code.
4. Clearing only `$E1/15FF` before retrying made the ROM size memory,
   restore the jump to `$FF/0199` and reach slot 7. This also worked
   with Open Apple released and the reset checksum already invalid.

This reproduces a pre-slot crash. The emulator did not report
`$0682`. ROM 01 raises that error at `$FE/C49A` or `$FE/C4C6` if the
Event Manager queue handle is zero. Neither trap fired. We have no
motherboard instruction trace of the two physical resets.

The ROM sets `$E1/15FF` back to `$FF` after sizing. A one-time clear
at takeover covers only the guest boot. For private fast RAM, test
keeping the valid bit clear in physical RAM and keeping the guest's
copy of that bit for the life of the guest. Preserve ordinary restarts
inside vTW and leave motherboard RAM mode alone.

### Serial interrupt loop

AppleWorks GS went black. In 164 complete interrupt passes the ROM
wrote `$03` to `$E1/C039`, read a nonzero value and returned before
checking the other interrupt sources. The capture has 165 reads in
all, including 152 of `$6C`, eight of `$06` and five of `$E8`. The
capture does not identify the first interrupt source.

GSPROBE repeated the same write and read before loading GS/OS. The
motherboard CPU read zero 64 times. With vTW, all 64 reads had D6 set.
The first value and the bitwise OR were both `$6C`.

The [256K schematic, sheet 4](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/Apple_IIgs_256K_Schematic.pdf#page=4)
shows UE13 and UD14 generating the strobes. The
[Z8530 timing table](https://ftpmirror.your.org/pub/misc/bitsavers/components/zilog/_dataBooks/1995_Zilog_Serial_Communications_Controllers.pdf#page=47)
requires 10 ns of setup before **/WR falls**. A write can meet the
RAM timing and still miss the SCC register select.

XSim ran 64 selector/read pairs through the dev52 master, arbiter and
pad logic. One read of `$BFD2` separated each write and read, as in
the bus capture. The test held /RD fall at 165 ns and varied /WR.
In this model data reached the connector
76.7–84.0 ns after PHI0 rose. Assuming another 12 ns through UF2,
/WR must fall at least 106 ns after that rise to cover all phases.

| Assumed /WR fall | Selects with under 10 ns setup | Selects with data still absent |
|---|---|---|
| 75 ns | 64 | 64 |
| 90 ns | 64 | 51 |
| 100 ns | 51 | 0 |
| 106 ns | 0 | 0 |

The model leaves RR0 selected when data arrives too late. It returns
the chosen RR0 byte in that case. Changing RR0 from `$6C` to `$04`
changed all 64 results at 75 ns. We have no measurement of RR0 or
the strobe phase on this board.

The input sampled 487.2–494.5 ns after PHI0 rose. With 250 ns of
access time and 17 ns to the input, data arrived at least 55.2 ns
before the sample. With PHI0 high for 488.9 ns, data held at
the input until 7 ns after the fall passed all 64 reads. Reducing
that hold to 4 ns lost 14. The next board check should compare the
selector at UE15 with /CE (TP69) and /WR (TP70), then compare /RD
(TP71) and read data with PHI0 falling at the connector.

## F1.4.0dev50

### Dev50 test image, 21 December 2026

- Vivado 2025.2 could not reuse the dev49 placement. Full build
  `v50w215` used commit `7e3997e0` and a 215 ps setup margin at logic
  optimization. The first route missed the IRQ limit by 65 ps.
  A second route from the pre-route checkpoint with extra physical
  optimization missed only IRQ by 55 ps. One more physical optimization
  pass targeted 9.8 ns on IRQ. Vivado restored the 10 ns limit and
  measured **+106 ps** there. IRQ behavior stays unchanged.
- Vivado reopened the final checkpoint with normal constraints. Setup
  slack reached **+30 ps** from `onee_run_q` to IIgs `raw_data[7]`,
  hold **+47 ps** and pulse width **+265 ps**. Routing, bus skew and
  constraint checks passed. This meets the test target and falls short
  of the 50 ps setup promotion threshold. The external I/O warnings
  match dev49.
- The firmware audit verified all four partitions, both ARM cores and
  the bitstream in the XSA. The image passed the recovery check.
  The ROM 01 board still fails to boot with vTW. See the captures below.
- `FIRMWARE.BIN` SHA-256
  `7734686f673b1d5b475c2817c8e851e19e09b40b424a029ca706fa0682181f5c`.

Two paths kept missing timing across placements. DMA now aligns DDR
bytes at the existing line start before merging a partial PSRAM write.
The bus logic computes the address and direction in parallel with
the grant and keeps the board inhibit live. Neither change adds a bus
cycle. The final PSRAM write registers had at least 474 ps of setup
slack, the data direction register 45 ps and the new recorder 610 ps.

XSim checked 1,023-byte DMA copies at offsets 1 and 7, untouched end
bytes, aborts, all 16,384 bus request masks and immediate board
isolation. The A3 and B1 Appli-Card benches each ran over 6,000 bus
sessions without a stray write.

### ROM 01 trace checks

The [boot recorder](README_IIGS_SAFETY.md#iigs-boot-trace) keeps the
first bank-zero `$C068` data read and write alongside the failure trace.
Leave automatic capture on. For the board check, cold boot System
Software 6.0.1 with vTW on, 14 MB and mirroring off. Leave vTW running
and save the trace before restarting. Compare the first pair with the
later restore from `$01EB` and the opcode bytes at `$00/F8B0`.

An isolated ROM 01 simulation with 14 MB and private video ran 221,820
opcodes in each case. Both guest logs and both 512-row windows matched
dev49 byte for byte.

| Case | First read / write | Later restore | Trigger |
|---|---|---|---|
| Control | `0D / 0C` | `0D` | None in 51,129 requests |
| Inject bit 1 on the read at `$FF/B6F6` | `0F / 0E` | `0F` | COP vector at request 50,836, row 480 |

The reply bench checked the `$E1` alias, repeated accesses, ring wrap,
a later read fault and restart. The UART page test recovered the pair
from a saved trace and rejected a changed boot number at the same
offset. The 15,000-opcode ROM 01 reset trace matched dev49. These tests
do not establish which value the physical IIgs latched.

### E1WATCH on a B1 and ROM 01

The dev50 cold boot with 14 MB and private video recorded the normal
`0D / 0C` pair. The later slot scan read and restored `0D`. At rows
389–390 the B1 issued writes of `5C AF` to `$E1/0000–0001`. At rows
474–475 it read `00 AF`. BRK pulled the correct `71 C0` vector. The
jump at `$E1/0010` read `5C CC B7 01` and went to `$01/B7CC`. The
trace records the guest write byte. It cannot show what RAM stored.

On the first E1WATCH run the B1 failed before the monitor's FE trigger.
Boot 10 called `$E1/006C` from `$FF/A05D`. Rows 332–336 read `5D DD 1D FF`
where the ROM 01 control had installed `5C DE B5 FF`. The first byte
changed JML to EOR. All 38 reads at `$E1/0000–007F` had bits 0, 2,
3 and 4 set. The previous boot showed the same mask on all 37 reads.
BRK at `$E1/00D9` pulled the right vector. All 230 checked ROM reads
on boot 10 matched. The early `$C068` pair was `0D / 0D`. The trace
does not show the instructions around that pair. A second start without
a motherboard reset looped at `$00/C074` before the first bank-zero
`$C068` access. Neither run logged a native sample. A subsequent
reset (boot 12) showed `5D DF 1D FF` at `$E1/006C` and the same four
bits high on all 37 reads in the range.

Build E1WATCH 2 with `python software/gs_native_check/build.py --e1watch`.
This disk needs dev50, a B1 and the motherboard 65816. Save any work
before starting. It uses RAM and issues no disk writes.

1. Mount `build/gs_e1watch/E1WATCH2.po` on SP1. Keep 14 MB and mirroring
   off, then turn vTW off. Save and cold boot SP1 on the motherboard CPU.
   Leave the IIgs at **E1WATCH 2 WAIT**. If it shows **SAVED** on a
   repeat native boot, Space arms a new capture and discards the old one.
2. On the host, check `python scripts/gs_e1watch.py --port COM3` at
   921600 baud. Expect only sample 0. Close other serial clients first.
   Use CPU0 UART commands `:dma gs boot trigger` and `:vtw on`. The
   latter saves the boot setting and reapplies the RAM options. Verify
   `0x40040020` reads `47000075` over JTAG before `:dma gs boot start`.
   The observer runs in physical bank 01 below the usual handoff code.
   Motherboard RAM mode could let the guest overwrite it.
3. Check `:dma gs boot status`. After the trigger, save the B1 trace
   with `python scripts/gs_boot_trace.py --port COM3 --save board.trace`.
   If the capture keeps rolling after a hang, stop first. Use
   `:dma gs boot stop`, confirm state 0 and run 0, then read the
   native log with `python scripts/gs_e1watch.py --port COM3` before
   resetting. Restore the original SP1 disk before the next normal boot.

E1WATCH 2 takes a baseline before the first poll. When the native
CPU sees E1 at `$C037` after a grant, it samples `$E1/0000–0001`,
`$E1/0010–0013`, `$E1/006C–006F` and `$E1/0136–0137`. It keeps
changes to the first three entries and the latest sample until 32
rows fill. Sample numbers count E1 handbacks modulo 65536. The log
uses `$E0/BC00–BDFF` with a signature and count at `$E0/BE00`.
The reader checks the XOR of each row's words against its byte offset
in a column. A baseline alone cannot tell us what vTW wrote.

In a short ROM 01 XSim replay the assembled boot block ran on the
motherboard core. A bad guest read left `5C AF` in the native log.
Dropping the store into initially zero RAM left `00 AF`. With the
same bad guest read of `01` at `$E1/0013`, both runs matched all 170
guest requests at rows 342–511. The native CPU saw `5C CC B7 FF` in
both. The control reached `$FE/00AF`. In a separate test, forcing a
guest BRK at `$E1/006C` without any FE fetch left `5C DE B5 FF` in the
E1WATCH 2 native log. The extra native reads change handoff timing.

### E1WATCH 2 on a B1 and ROM 01

For each run, the motherboard booted E1WATCH 2 with vTW off. JTAG
read `47000075` before the UART start (14 MB, private video). Each
native log matched on two reads and passed the row checksums.

- **Boot 14** went wrong at a different entry. The call at `$FF/841C`
  reached `$E1/004C`, where vTW read `5D DD BD FF`. The disk does
  not watch that entry. All 115 bank FF reads matched ROM 01,
  including the BRK at `$FF/C000`. The jump at `$E1/0010` was intact.
- **Boot 15** took the call at `$FF/A05D` to `$E1/006C`. The B1 read
  `5D DF 3D FF` there (rows 332–336). The `5D` made the CPU execute
  EOR instead of JML. BRK at `$E1/00D9` pulled the correct `71 C0`
  vector, then the B1 read `5D 1D BF 1D` at `$E1/0010` (rows 490–494).
  The motherboard CPU recorded both bad entries. Its samples below
  show the interrupt entry changing in the same descending byte order
  as the ROM 01 copy loop at `$FF/A1C9`. All 24 B1 reads in the range
  `$E1/00A8–00BF` returned `1D` where the ROM normally writes zeros.

| Native sample on boot 15 | `$E1/0010` | `$E1/006C` | `$E1/0136` |
| --- | --- | --- | --- |
| 0 | `5C CC B7 FF` | `5C DE B5 FF` | `00` |
| 478 | `5C CC B7 1D` | `5C DE B5 FF` | `1D` |
| 479 | `5C CC BF 1D` | `5C DE B5 FF` | `1D` |
| 480 | `5C 1D BF 1D` | `5C DE B5 FF` | `1D` |
| 481 | `5D 1D BF 1D` | `5C DE B5 FF` | `1D` |
| 488 and 15560 | `5D 1D BF 1D` | `5D DF 3D FF` | `1D` |

**Boot 16** used `:dma gs boot skip 0`. Rows 0–328 matched the dev50
ROM 01 simulation. All 43 writes to E1 RAM in the first 512 rows
matched its addresses and data. Each had the physical transfer flag,
DMA bank E1 and a sampled `$C037` of E1. At row 152, `STZ $0136` at
`$FF/A0FA` issued `00` to `$E1/0136`. The native baseline was `00`.
After a UART stop at 7,115 physical transfers, native sample 217
showed `1D` with all three jumps still intact. The trace ends before
that sample, so it cannot exclude a later write.

Both CPUs see the damage. A vTW fetch error alone cannot explain it.
Check the E1 DMA write path first. Compare the guest byte, the slot
data during the write and the first native read after it. The trace
does not measure the slot data on writes. The two broken VGC pins
carry D3 and D4. The `00` to `1D` change also affects D0 and D2.

### E1SPEED and DMA write timing, 21 December 2026

Two short runs on the same ROM 01 and dev50 B1 used 14 MB with
mirroring off. The native helper read `$E1/0136` and `$C036` before
the first grant and after each return with `$C037 = E1`. It then
rewrote `$C036` before each grant. A kept the value and B cleared
bit 7. The guest wrote `8C` to `$C036` at row 61 in both runs.

| Boot | Native `$E1/0136` at start | After first E1 return | After second E1 return | `$C036` at second return |
| --- | --- | --- | --- | --- |
| 17 (A) | `00` | `00` | `1D` | `8C` |
| 18 (B) | `00` | `00` | `1D` | `0C` |

The first E1 store wrote `FF` to `$0134` at row 140. The second
issued `00` to `$0136` at row 152. All 43 E1 RAM stores in the
first 512 requests match across boots 16–18 by row, address and
data. Both native logs gave the same bytes on two reads. Clearing
the speed bit before each grant did not prevent the change. Losing
the zero write alone would leave the original zero in place.

In XSim the first 360 guest requests matched each hardware run.
The ROM 01 model kept `$0136` at `00` in both modes. A separate
test replayed boot 16 through the B1 bus wrapper and added 32
stores from the ROM copy and clear loops. All 75 E1 writes passed
with clean PHI0 across phase shifts and short and stretched cycles.
This model samples the bus at PHI0 fall. It does not model the
motherboard DRAM strobes or electrical contention.

With estimated pad and buffer delays, the first park address
(`$BFD2`) took up to 134 ns after PHI0 fell. That exceeds the
120 ns target in [IIgs Technical Note 68, p. 5](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Computers/Apple%20II/Apple%20IIGS/Documentation/Apple%20IIGS%20Technical%20Notes%2065-79.pdf#page=13).
The park read precedes the bank select and RAM write. An injected
22.5 ns low pulse on the B1 PHI0 input 399 ns after the rise made
the RTL release the bus 39 ns before the true fall. Neither test
reproduced `1D`. Check PHI0, R/W, data and bus direction at the
slot against the slow RAM write strobe during the `$0136` write.

## F1.4.0dev49

### Dev49 test image, 21 December 2026

- Vivado 2025.2 built commit `4ce89c47` from scratch. Run `v49c245`
  used a 245 ps setup margin at logic optimization. Its first route
  passed after physical optimization. Vivado restored the normal
  clock and bus limits before signoff.
- Setup slack reached **+23 ps** on the address direction output
  `a2fpga_dir_a`. Hold slack reached **+5 ps** from address bit 11 to
  `dbg_tap_last_q[27]`. Pulse width slack reached **+265 ps**.
  Routing, bus skew and constraint checks passed. This meets the
  test target and falls short of the 50 ps setup promotion threshold.
- The firmware audit verified all four partitions, both ARM cores
  and the bitstream in the XSA. The image passed the recovery check.
- `FIRMWARE.BIN` SHA-256
  `2ff0d021a9c43d2fc28d5a54f5468c88ab41a07fd7ffe2594a0897b8f16b41d5`.

### PHI0 and boot trace tests

- In the B1 pad model a one-clock dip on the PHI0 pin no longer cut
  short the `$00/C068` read or the `$E1/0010` write. At all seven dip
  positions in the write test, the B1 drove `$5C` through the real fall
  and acknowledged the write once. The probe bench also passed stretched
  cycles, grant loss and handback. It measured a 157.8 ns earliest
  drive and 45.2–52.2 ns hold at the FPGA pads.
- The [boot trace](README_IIGS_SAFETY.md#iigs-boot-trace) kept the
  first trigger through repeated hits, buffer wrap and a later fault.
  A new guest start cleared it. A host test read all 512 rows through
  the UART page code and Python reader in order. The fixed windows at
  0 and 499 shared 13 identical requests. All 36,827 guest accesses
  matched across the two 15,000-opcode runs.
- With 8 MB, private video and the same injected odd-address read
  fault as on the dev48 model, the recorder marked the first native
  BRK vector at request 335,184. Row 471 caught the zero at `$E1/0001`,
  row 480 marked the vector and rows 490–493 showed `5C 00 B7 00`.
  All 512 rows matched the simulated bus. All 1,058,592 guest accesses
  matched the dev48 fault run. This test forced bad reads independently
  of PHI0.
- The 14 MB private-video control reached the model's IWM loop.
  Across 950,000 opcodes, all 2,280,730 guest accesses matched the
  dev48 control. The recorder kept requests 511,142 through 511,653
  without a trigger. This run did not boot GS/OS.

### ROM 01 cold boot, 21 December 2026

The B1 ran dev49 with vTW, 14 MB and private video. The user booted
System Software 6.0.1. UART reported no controller error. JTAG read
`$47000077` and a frozen 512-row trace starting at request 101,945.
The physical transfer count kept rising while the screen stayed frozen.

**ROMBANK was set before the first COP.** The [IIgs Hardware Reference,
Figure 3-5](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf#page=32)
identifies bit 1 of `$C068` as ROMBANK. All 17 bank-zero ROM reads
below matched the ROM 01 image with A14 clear. All 168 direct bank
`$FF` reads matched their original addresses.

| Rows | Board result |
|---|---|
| 362–391 | Four reads of `$00/FB06` returned `0E` from `$FF/BB06`. The internal slot reads at `$C605`, `$C505` and `$C405` matched `$8605`, `$8505` and `$8405`. |
| 425–429 | The ROM pulled `0F` from `$01EB` and restored it to `$C068`. The wrong mapping already affected the slot scan. |
| 468–475 | RTL returned to `$00/F8B0` as expected. The CPU read `18 C0 10 02 29` from `$FF/B8B0` in place of `68 8D 36 C0 68`. The `02` at `$F8B3` executed COP. |
| 480–487 | The direct `$FF/FFE4` vector read gave the correct target `$C07B`. The stub fetched `A2 FF 8E 47 00` from `$FF/807B` and wrote `FF` to `$0047`. |

An isolated XSim ROM 01 model applied the same ROMBANK rule to the
motherboard ROM windows. Changing just the `$C068` read at `$FF/B6F6`
from `0D` to `0F` made the ROM save `0F`, write `0E` and later restore
`0F`. The control wrote `0C`, restored `0D` and returned to the expected
`68` opcode. Neither run accessed `$C028` before that return.

From row 234 after the ADB polls through row 487, 252 of 254 guest
requests matched the fault run. The board read `00` at `$E1/0137` and
wrote it to `$C036`. The model used `80` for both. At row 488 the board
read `A0` from `$C080` where the model returned zero.

The trace does not cover the earlier `$C068` read. Capture it and the
write at `$FF/B6FE` before deciding whether the latch changed or the
DMA read returned a bad byte. No change to vector handling follows
from this capture.

### ROM 01 warm boot, 21 December 2026

On a different boot, requests 60,256–60,767 caught the second call to
`$FF/B53E`. The return address `B54B` occupied `$01E1–01E2`, eight bytes
below the first call's stack location. The routine had saved the
accumulator after the store to `$C068`. Row 47 pulled `0C` from `$01E0`
at `$FF/B655` and row 53 wrote `0C` to `$E1/C033`. The control simulation
gave `0C` there and the injected fault gave `0E`. This suggests the
guest wrote `0C` on this boot. The window missed the actual store.

Row 79 read `F7` from `$E1/C033`. The ROM compared this first parameter
byte with `02` and loaded defaults. All 256 writes to `$E1/02C0–03BF`
matched that path. The guest later stalled again. These observations
do not tie the clock data or Open Apple release time to the failure.

## F1.4.0dev48

### Test image, 21 December 2026

- Source commit `52603ec9`. Vivado 2025.2 first missed setup by 24 ps
  on the reset path to `a2fpga_irq_n`. From the same full build's
  placement, we repeated the first route and moved the last IRQ LUT
  to `SLICE_X112Y37/D6LUT`. This change affects only this test image.
  It leaves the IRQ logic and H2-2 decision unchanged.
- Vivado reopened the checkpoint and measured **+26 ps setup, +55 ps
  hold and +265 ps pulse width** at the normal limits. Routing, bus
  skew and constraint checks passed. This meets the positive slack
  target for testing. It falls short of the 50 ps promotion threshold.
- The firmware audit checked all four partitions, the XSA bitstream
  and both ARM cores.
- `FIRMWARE.BIN` SHA-256
  `94b02df3738667e44c344d2c14cbf8fa75099a4b184aca7e94d4435c88d4eb5a`.

### Reproductions and tests

- Two fast stack pushes with `$C713` on the pins and IOSEL high left
  the B1 unable to answer `$C874` before host ID. Keeping the learned
  slot's C8 owner through those pushes let the P65C816 run the menu
  on connectors 3 and 7. The competing card still blocked C8.
- On a warm reset after disk boot, GSSquared ROM 01 took 242,768 CPU
  cycles from `$00/FA62` to the first `$E1/C061` read at `$FF/8538`.
  The old 5,000,000 fabric clocks gave about 38 ms. The IIgs now gets
  up to 500 ms. XSim passed 28 slot, host and board combinations and
  eight more with external DMA. The bench also checked that RESET
  releases on timeout when CPU0 omits the release command.
- The 15,000-opcode ROM 01 simulation produced 7,992 controller
  completions. Moving the trace start to 499 reproduced rows 499-511
  exactly and left all 36,827 guest cycles unchanged. Injected address,
  direction and missing tick faults set separate flags. A bank and
  transfer flag change alone passed the comparison. A changed byte
  at `$00/01EA` failed at row 246.

### Physical ROM 01 with B1, 21 December 2026

UART confirmed dev48, host ID 4 and System Software 6.0.1 on SP1.
Ctrl–Open Apple–Reset returned to the menu. The B1 reported both
`C061.7=0` and `C061.7=1` across resets. The connector 7 identification
test and the two Boot Settings reset actions still need separate checks.

- **Cold start, first 512 completions.** The stack returned `36 A1` at
  rows 246–247. Row 266 read `$08` at `$E1/C035`, matching the volunteer's
  ROM 01. The first address mismatch at row 457 was another clock busy
  poll. Excluding 38 reads of `$E1/C034` with bit 7 set, all 474 remaining
  addresses, cycle flags and instruction bytes matched the start of
  the model trace. Some I/O data and values derived from it differed.
- **14 MB, private video, skip 750000.** The user saw a low-resolution
  image. All 512 requests stayed local. The CPU alternated between
  `BRK` at `$00/C500` and `COP` at `$00/0006`. Each trap pushed four bytes.
  The physical transfer count stopped at 310,274.
- **Motherboard RAM, skip 750000.** The screen showed garbage. Four
  times, `BRK` at `$00/077C` led through `$00/C071` to `$E1/0010`.
  There the CPU read `5C 00 07 00` and jumped into text page 1 at
  `$00/0700`, executing `$A0` screen bytes. Native ROMPEEK had read
  `5C CC B7 FF` at the same interrupt entry.
- **8 MB, private video, skip 436064.** JTAG read `$4700006F`.
  The B1 still pulled `71 C0` from ROM. The jump at `$E1/0010` read
  `5C 00 B7 00`. `$00/B700` held another BRK. The stack descended from
  `$C141` through `$C0DC` in this window. It had yet to cross `$C035`
  on this pass. IRQ and NMI stayed high at all 512 samples.
- **14 MB, private video, skip 353248, two successive starts.** On
  the first start, the controller stopped after 57,430 physical
  transfers. The last opcode at `$FF/B6F6` was `LDA $C068`. Fault
  `A800C068` means the controller saw no data tick for that read.
  The trace window had yet to open.
- After reset JTAG read `$47000077`. vTW ran with no reported error.
  All 32 BRKs in the new window pulled `71 C0` from ROM and jumped via
  `$00/C071` to `$E1/0010`. There, each physical read pair returned
  `00 00`. The first byte caused another BRK. The controller and the
  snooped `$C037` both indicated bank `E1`. Private video covers the
  display ranges only. The jump table still uses motherboard RAM.
  Later the fetch address kept changing with the physical transfer
  count fixed at 297,140. Both starts reported `C061.7=unseen`.
  Neither reading tells us how long the user held Open Apple.
- **14 MB, private video, skip 347200.** JTAG again read `$47000077`.
  All 512 requests stayed local. The CPU ran 14 complete iterations of
  a 36-request loop from `$AA/AF40` through `$AA/AF5D`. The `PHX` at
  `$AA/AF48` pushed `04 00` each time. Stack writes descended from
  `$00/00DB` to `$00/00C0`. No vector pulls or I/O appeared. IRQ and
  NMI stayed high at every sample. Later fetches included `$22/55FC`
  and `$22/5595`. The physical transfer count held at 311,068 with no
  controller error. The guest's virtual `$C037` held `$04`. JTAG showed
  41 ring events, up from 39.

The 750000 captures show the CPU looping before the user stopped it.
The controller reported no error while running. Error 4 appeared after
the stops. These captures do not identify the first bad instruction.
Bit 5 accounts for the `$08` versus `$28` difference in GSCHECK.
It controls text page 2 shadowing on the 1 MB board
([Apple IIgs Hardware Reference, Table 2-1](https://www.applelogic.org/files/GSHARDWAREREF.pdf#page=22)).
None of these windows touched text page 2.

### ROM 01 interrupt diagnosis

With `$C035` bit 6 clear, a native BRK pulls `71 C0` from ROM at
`$00/FFE6–FFE7`. The code at
`$00/C071` sets V and jumps to slow RAM at `$E1/0010`. ROM 01 normally
puts `5C CC B7 FF` there. Both the motherboard and 8 MB captures show
a correct ROM vector and stub, then zeros at `$E1/0011` and `$E1/0013`.
D3 and D4 alone cannot turn `CC` and `FF` into zeros. XSim reproduced
all 512 requests in each loop when given the bad jump operands, CPU
state and relevant memory contents.

- GSSquared ROM 01 and XSim both ran the copy at `$FF/A1C9` from
  `$FF/BBC2`. It writes `FF B7 CC 5C` to `$E1/0013` down to `$E1/0010`.
  GSSquared wrote `$08` at `$FF/B35F` to `$00/C035` and preserved the
  interrupt entry through sound initialization and the slot scan.
- In XSim with motherboard, 8 MB and private 14 MB RAM, an ordinary
  language-card read returned the test vector `$0600`. Five native
  BRKs with SHADOW set to `08 48 28 68 08` pulled `C071 0600 C071 0600 C071`.
  With bit 6 set, writes to `$00/C035` and `$01/C035` changed RAM only.
  Both `$E0/C035` and `$E1/C035` could restore I/O.
  The normal handler at `$FF/B7E5` masks bit 6 off on entry.
- A separate XSim test started a native BRK with S=`$C048`, A=`$C500`,
  carry set and a blank `$E1/0010`. It left the RAM vectors blank.
  Repeated BRKs pushed `$C5` into `$00/C035`. The next pull used RAM.
  The descending stack wrapped, wrote `$0002` and later `$0006` to the
  BRK vector, and wrote `$C500` to the COP vector. At simulated row 313,771, both
  private RAM sizes matched all 512 requests from the 14 MB capture.
  This explains how repeated traps can change the mapping and both
  vectors. The board trace starts too late to confirm that sequence.
- In a separate 14 MB replay, XSim started with a blank jump table,
  S=`$FC40` and a BRK at `$E1/0010`. Beginning at model request 40,
  all 512 guest requests matched the 353248 capture. The first stack
  write in the capture used `$FC3C`. The model continued the 16-request
  loop down to `$C038`. It pushed `E1 00 12 45` through `$C035` and
  immediately pulled `00 00` from the RAM BRK vector. This projects to
  request 414,711 for the SHADOW write on that run. The board did
  not capture that write. The earlier 436,320 estimate used a different
  trace and starting state.

### ROM 01 reset experiments

An isolated copy of the XSim bench ran the dev48 controller, CPU and
RAM logic with a private ROM 01 image. The model supplied clock and ADB
replies, separate slow RAM banks and the ROM stub at `$C071`. It used
a short bus period for long runs and omitted slot electrical timing,
floating pins and a complete IWM. Comparisons cover address, data,
R/W, VPA, VDA and VPB.

- With motherboard and private 14 MB RAM, the original ROM ran for
  950,000 opcodes. Both runs installed `5C CC B7 FF`, wrote only `$08`
  to SHADOW, issued 65,272 sound RAM fill writes and reached the
  model's IWM status loop at `$FF/6A5F`. Neither reached disk boot or
  executed BRK or COP.
- Forcing D3/D4 to `$00` or `$10` on selected VGC reads in 14 MB mode
  also reached that loop. With a shortened sound clear, `$08` and `$18`
  did too. The masks covered `$C022/23`, `$C029`, `$C02E/2F` and
  `$C033/34` subject to the model's register masks. Open pins need not
  return fixed values.
- A separate fault test returned zero on odd reads in `$E1/0000–007F`
  and left all writes intact. The call at `$FE/0043` then reads
  `5C 00 00 00` instead of `5C AF 00 FE` at `$E1/0000`. It jumps to
  `$00/0000`, which contains BRK. The correct ROM stub then reads
  `5C 00 B7 00` at `$E1/0010`. This explains the 8 MB target under the
  injected condition. It does not explain the extra change from `B7` to
  `07` in the motherboard capture.
- In the motherboard and 14 MB tests the first 974,068 guest accesses
  matched the respective controls before the injected read of `$E1/0001`.
  These runs stopped later when the stack hit the testbench's unqualified
  SmartPort command check at `$CFF5`. The 8 MB rerun checks this address
  only when the slot owns it.
- With 8 MB and private video, that single read fault reproduced
  **all 512 logical requests** at model offset 417,930 versus 436,064
  on the board. The model ran from reset without seeding a trap, stack
  contents or bad vectors. The first BRK used S=`$01E9`. The model
  later pushed the program bank `$00` onto `$C035` at request 419,280.
  Bit 6 stayed clear. That differs from the stack alignment in the
  separate 14 MB replay. The match identifies a sufficient fault, but
  cannot separate a lost store, an overwrite or a bad read on the B1.

### PHI0 and missed DMA cycles

In dev48 the GS boot master used the synchronized PHI0 pin to end a
transfer. The wrapper scheduled the data tick from a filtered rise.
A short low pulse could reach the master while the filter ignored it. JTAG
showed 35 ring events after the first run and 39 during the second.
The filtered short-edge count stayed at zero. Neither counter records
the address or time of an event.

An isolated XSim test connected the dev48 master and B1 pad wrapper
to a 975 ns bus model. Each pulse below affected only the FPGA's
PHI0 input for one 7.5 ns fabric clock.

- A clean `$00/C068` read with 65 or 64 high samples returned `$09`.
  An isolated 63-sample high phase or a dip at sample 20 of 65 gave
  the board's exact `A800C068` fault. Neither completed the read.
- A clean `$E1/0010` write drove `$5C` for 43 samples during PHI0 high.
  A dip at sample 15 left the data pins undriven for the entire write.
  The master still acknowledged it and counted one transfer with no
  error. A trace row alone cannot prove a write reached RAM.
- Feeding filtered PHI0 to the master alone fixed the early case.
  Dips at samples 50 and 60 still cut the pad drive short. A second
  experiment used the filtered level for the GS write hold too and
  blocked a second start while that level stayed high. Clean and
  disturbed writes held the byte through the fall at all seven tested
  positions (15, 25, 50, 60–63). The simulated hold was 41–49 ns.

These tests show a way to lose a write. They cannot identify the first
failure on this board. The [dev49 tests](#phi0-and-boot-trace-tests)
repeat both cases with the filter in the production RTL.

### Next hardware trace

The 347200 window missed the first bad jump. Replaying the captured
instruction and data bytes in XSim with inferred CPU and stack state
reproduced all 512 requests. A second replay started the same loop
with S=`$C03F`. It pushed `$04` into `$C037`, `$00` into `$C036` and `$04`
into `$C035`. Bit 6 stayed clear. This can explain the later guest bank
setting. Neither replay explains how execution reached bank `$AA` or
later moved to bank `$22`.

A fixed request count missed the first failure across these boots.
Dev49 [keeps the lead-up to the first trap or expansion RAM opcode](README_IIGS_SAFETY.md#iigs-boot-trace).
Compare the preceding instructions and slow RAM reads with a healthy
ROM 01 before changing the vector logic.

An offline check found one of these events in all five captures of
runaway code. Neither 950,000-opcode ROM 01 control run
triggered. Both fetched opcodes only in banks `00 FF FE E1`. This check
covers early boot only. A program can use expansion RAM for code.
Keep the separate missing-tick fault record for failed transfers.

The physical cold trace shows the guest writing `$8C` to `$C036` at
row 61. The launch helper had cleared bit 7. The controller forwards
guest speed writes. Check the handoff timing if slow RAM fails. [Apple
Technical Note 68](https://apple2.gs/technotes/tn-iigs-068/) says a DMA
grant started during a slow cycle stays slow. The helper polls in bank
`$E0`, so the speed byte alone does not prove a bad grant.

## F1.4.0dev47 on a B1 and a ROM 01 IIgs, 20 December 2026

### Physical results

- The host stayed unknown in connector 7. In connector 3 the B1 reported
  machine ID 4. Keep the B1 in connector 3 for ROM 01 native video.
- The physical cold boot shortcut skipped the Appletini menu after
  storage handoff. Both Boot Settings reset choices reported an error.
- Native System 6.0.1 reached Finder without Shift after fitting both
  expansion jumpers and swapping UB3 and UB4. RAMMAP then passed all 48
  checks. The earlier D3 error in banks `$04-07` did not follow either
  chip. Repeat RAMMAP if it returns.
- The IIgs kept only slot 7 external. A temporary change of `$C02D`
  from `$80` to `$84` let native code enable the USB MouseCard in slot 2
  and read changing coordinates. VGCTEST found a bit 3 mismatch at both
  `$C022` and `$C033`. Check both VGC connections (pins 27 and 28)
  and retest slot retention before diagnosing the clock or mouse driver.
- vTW stopped before the first SmartPort read with motherboard RAM,
  Appletini 8 MB with both video choices, and 14 MB with private video.
  ROMPEEK matched all 608 bytes and BANKCPU passed. Starting the guest
  via UART with the resident helper and motherboard RAM also failed.
  The first unexpected sample was `$FF/B7E5`. Error 3 at `$FF/BACD`
  came much later. These samples leave the first bad access unknown.
  Compare the early bank and stack accesses on a healthy ROM 01. Guest
  RAM sizing and accelerated Finder startup still need a hardware test.

### Checks for the next image

1. Boot natively in connectors 3 and 7. Check ID 4 and the first
   SmartPort block. Use UART for connector 7.
2. After boot, compare Ctrl-Reset with **Computer reset**. Both should
   leave SmartPort mapped. Compare Ctrl-Open Apple-Reset with **Computer
   reboot** while holding Open Apple on the IIgs keyboard. Both should
   restore the configured boot prompt. Repeat after selecting Disk II.
3. On a disposable SP1 image, log a block beyond the end of a smaller
   image. Switch to the smaller image and run `spverify`. Check its size
   and contents. Avoid this test on dev47, where the verifier extended
   the SD copy of VGCTEST.po from 1,600 to 6,437 blocks.

The slot pad simulation passed 28 host, connector and revision cases
plus eight with external DMA. It checked the IIgs reset capability and
rejected reset during an armed probe. The firmware harness checked that
a stuck guest prevents reset and that a missing reset signal still
triggers release. The dev47 bitstream lacks these reset commands and
the new bus decode. Physical results for the fixes remain open.

## F1.4.0dev28, 14 December 2026

### FPGA timing

Vivado 2025.2 exported the full build from `gv28c` at 18:39:51 UTC.
The dev28 build used `42cf36a` with the IIgs changes and existing local
edits to pad timing, the shared cache, disk logic and build scripts.
The timing figures describe that specific bitstream.
It used a 0.235 ns implementation margin. One route met the normal
0.050 ns setup requirement with no extra clock uncertainty at signoff.
The 10 ns direction and 8 ns PHI0 release limits held. The route had
no errors, missing constraint objects or unconstrained internal endpoints.
Bus skew and the video and Apple bus constraint checks passed.

| Check | Worst slack |
| --- | ---: |
| Setup | +87 ps |
| Hold | +69 ps |
| Pulse width | +265 ps |

The design used 133 of 140 block RAM tiles. The bitstream SHA-256 is
`93b24adf93e9e88c2c77c6e78e3cb8ed0979a23225317a8dc30a40c4f3ec2a99`.

### TransWarp RAM and video in simulation

The [TransWarp settings](README_IIGS_SAFETY.md#iigs-transwarp-ram-and-video-on-b1)
apply to a B1 with a physical IIgs. These tests use XSim. They do not
measure a card or a monitor.

At 975 ns per PHI0, the ROM 01 reset test reached `$FF/B670` after
15,000 opcodes. All three guest traces matched for 36,827 bus cycles,
including addresses, flags and data. This part of reset precedes the
memory size test.

| Fast RAM | Mirror | Physical transfers | Bank selects | Elapsed |
| --- | --- | ---: | ---: | ---: |
| Motherboard | On | 7,983 | 571 | 32.229 ms |
| Appletini 14 MB | On | 3,680 | 220 | 14.078 ms |
| Appletini 14 MB | Off | 3,680 | 220 | 14.078 ms |

Separate tests ran the original 54-byte sizing routine from each ROM.
Both ROM 01 and ROM 03 stored `$0080` at `$1624` for 8 MB and `$00E0`
for 14 MB. X held `$0060` and `$0000` respectively. The boot fixture also
checked writes at `$7FFFFF`, `$800000` and `$DFFFFF` against a PSRAM model.

The HGR loop wrote 1,024 bytes to `$2000–23FF`. Both RAM sizes took
2.683 ms with mirroring and 0.191 ms with local video. The test times
the first store request through the last acknowledgement. It checks
every address and byte and reads back through bank `$E0`. The model
uses a simulated video-ready signal. The result excludes real capture
FIFO load, the ARM renderer and display latency. A separate capture
test checks a local palette write on the same clock as a scanner tick.

SmartPort copied 512 bytes in each direction and retried a failed disk
read through PIO. The floppy test checked 195 writes and three sets of
64 intervals of 32 PHI0 cycles on the native CPU and all three guest
RAM settings. The IIgs policy suite passed 11 benches and the shared
vTW suite passed 33.

Run `python scripts/test_gs_dma_probe.py --phi975` for the public fixtures.
For the private checks, add `--sizing-rom01 <FE-FF dump>`,
`--sizing-rom03 <FC-FF dump>` and `--compare-rom01`. Supply the ROM
banks in ascending order. No ROM dump goes in the firmware.

On a physical B1, check a cold boot and GS/OS memory size on each ROM
revision. Check text, HGR, SHR pixels and palettes on both outputs with
mirroring on, then check Appletini video alone with it off. Check disk
reads and writes, an IRQ and a restart back to motherboard RAM.

## F1.4.0dev22, 13 December 2026

### FPGA timing

Vivado 2025.2 full run `20261212T220215Z-78fec387-full` used the working
tree based on `78fec38`. The final route met the 10 ns Apple output and
8 ns PHI0 release limits with zero extra fabric and pixel uncertainty.
All 63,707 routable nets connected. Vivado reported no missing
constraint objects or unconstrained internal endpoints. The bus and
video checks passed.

| Check | Worst slack |
| --- | ---: |
| Setup, board park to `a2fpga_dir_d` | +71 ps |
| Setup, 133 MHz fabric | +130 ps |
| Setup, 100 MHz CPU | +253 ps |
| Hold | +56 ps |
| Pulse width | +265 ps |
| Bus skew | +5.857 ns |

The routed design occupies 11,531 of 13,300 slices (86.70%). It uses
37,944 LUTs (71.32%), 28,211 registers (26.51%) and 112 of 140 block
RAM tiles (80%). This test build used the positive
setup criterion and also exceeded the usual +50 ps target. It still
needs board tests.

### Shared 65816 cache

Vivado 2025.2 XSim ran the same 15,000 ROM 01 opcodes with a 975 ns
PHI0 period. Both runs ended at `$FF/B670` after 46,504 guest cycles.
All 36,827 valid cycles matched byte for byte, including address, data,
R/W, VPA, VDA and vector state.

| IIgs boot metric | `78fec38` | Shared accelerator |
| --- | ---: | ---: |
| Elapsed time | 73.047 ms | 32.217 ms |
| Physical transfers | 7,983 | 7,983 |
| Physical bank selects | 1,993 | 571 |
| Local CPU ROM reads | 0 | 28,835 |
| Local internal cycles | 0 | 9,677 |

The CPU can now finish a fixed ROM hit without a request to the fabric.
For mapped motherboard I/O it can also keep the current DMA bank.
The 2 KiB controller ROM cache supplied the other nine ROM hits.
To repeat, run `python scripts/test_gs_dma_probe.py --phi975 --trace --rom01 <private-dump> --rom-opcodes 15000`
with a local 128 KiB ROM 01 dump in FF, FE order.

A separate //e TURBO simulation ran 45,647 warm Mandelbrot opcodes.
The 65816 took 1.954 ms, down from 2.110 ms. Blocking ROM requests
fell from 8,393 to 5,560. The 65C02 took 1.183 ms in both runs.
These times cover the sampled loop only.

Out-of-context synthesis for the same XC7Z020-2 summed the three
modules below. The total fell by 597 LUTs and 1,233 registers.
Block RAM stayed at 74.5 tiles across these modules. Top-level
placement and optimization can change those counts.

| Module | LUTs before | LUTs after | Registers before | Registers after |
| --- | ---: | ---: | ---: | ---: |
| `vtw_core_top` | 8,538 | 7,863 | 5,318 | 4,081 |
| `apple_gs_boot_master` | 464 | 533 | 235 | 236 |
| `apple_gs_smartport_dma` | 130 | 139 | 74 | 77 |

### SmartPort with and without vTW

The B1 connector simulation in `python scripts/test_slot7_pads.py`
checks both directions through the production FIFO and pin controls.
With vTW off and continuous polls, each block took 537 PHI0 cycles
(524 microseconds) in eight bursts. The guest test includes startup,
a short bank and command sequence, polling and stop. It took 765
cycles each way. The two tests have different start and stop points.

In the separate IIgs boot fixture, the production slot ROM read ProDOS
block zero. At 975 ns per PHI0, time from the CTRL command to the first
opcode at `$0801` fell from 19.855 ms with the byte loop to 1.260 ms
with DMA. The DMA portion took 816 microseconds. A bad RAM select after
91 bytes cancelled the copy. The ROM retried with the byte loop and
all 512 bytes matched the disk image.

The ONE//e TURBO copy test took 7.048 ms for the ROM byte loop to
`$9000` at 7.5 ns per fabric clock. That test shares the fabric clock
with the CPU. It bypasses the normal direct shadow RAM transfer.
None of these tests measures sustained file throughput or SD latency.
BenchmarkeD runs only on the IIgs. Repeat the tests below on the same
IIgs and media with vTW off and on. Record the ROM version and installed
RAM for each run. Use a separate ProDOS block test for the //e.

## ROM 01 bench and timing results, 12 December 2026

### Native SmartPort baseline

The motherboard 65816 ran System 6.0.4 with vTW off on Appletini
F1.4.0dev18. BenchmarkeD v1.1 ran from the 32 MiB volume in SP2.
Setting slot 3 to **Built-in Text Display** restored all four menu
choices on RGB and HDMI. Slot 7 stayed on **Your Card**.

| Read test | 512-byte reads | Seconds sampled | KiB/s |
| --- | ---: | ---: | ---: |
| 2 · 512 KiB file | 895 | 15.031 | 29.77 |
| 3 · 64 KiB block buffer | 5,656 | 78.266 | 36.13 |
| 4 · Single blocks | 1,806 | 30.062 | 30.04 |

These rates use steady intervals from the card's SmartPort counters.
The app reported 30 KB/s for the complete 512 KiB file in 17 seconds.
We stopped the volume reads early. The write count stayed at 96.
The new native DMA path still needs a board test.

### SmartPort DMA, split cache and pad timing

Vivado 2025.2 run `20261212T064522Z-5552b924-full` used the working
tree at `5552b92`. All 150 build inputs match commit `1d0a9fd` after
line-ending normalization. The final route missed setup on one output
at the original limits. Vivado stopped before XSA export.

| Output | Worst setup slack |
| --- | ---: |
| `a2ctrl_dma_n` | +253 ps |
| `a2fpga_rdy_n` | +163 ps |
| `a2fpga_dir_a` | +11 ps |
| `a2fpga_dir_d` | −101 ps |

SmartPort DMA state bit 0 (−101 ps), the probe scratch cycle (−89 ps)
and GS boot state bit 1 (−10 ps) reached the last data-direction gate
through `data_override_safe`. Peripheral reset (−94 ps) reached it through
`pad_drive_allowed`. Hold slack was +55 ps, PHI0 release slack was
+1,075 ps and bus skew passed. Vivado reported no missing constraint objects.

The 31 vTW tests, 11 IIgs tests and 36 board configurations passed in
simulation. The board test covered the isolation transition on the same
clock edge and a board inhibit between edges. Native SmartPort DMA moved
512 bytes each way in eight bursts and 537 PHI0 cycles per block. The
capture recovery test also passed. The card still needs a test of HDMI
recovery after overflow.

### F1.4.0dev21 prerelease

The later `moonshot-dev21-30ps` checkpoint met the nominal 10 ns Apple
output and 8 ns PHI0 release limits. Vivado 2025.2 reported +30 ps setup,
+67 ps hold and +265 ps pulse width slack. All 65,216 routable nets
routed without errors. Bus skew, video and bus bounds passed. The tightest
setup path runs from ONE//e mode to the vTW interrupt synchronizer.

| Output | Setup slack |
| --- | ---: |
| `a2fpga_dir_d` | +75 ps |
| `a2fpga_rdy_n` | +77 ps |
| `a2ctrl_dma_n` | +86 ps |
| `a2fpga_dir_a` | +124 ps |

This prerelease uses the positive-slack criterion. The standard promotion
target remains +50 ps. The dev18 throughput measurements above provide a
baseline for hardware tests of the new B1 DMA path.

## A3/B1 automatic slot selection

The tests below use simulated hosts. For physical slot choices, see the
[supported boards and hosts](README_SLOT_DECODE_PLAN.md#decisions).

| Test | Result |
| --- | --- |
| `scripts/test_slot7_pads.py` | The production Apple bus wrapper and pad logic served the boot and runtime signatures in 28 cases (two revisions, seven connectors, legacy or GS). It checked missed and live GS slot maps, the first SmartPort and Disk II opcodes, warm-reset storage access, isolation and fresh identification after a GS card restart. |
| GS memory and SmartPort at the pads | After a missed State write, replaying $C068 routed the first $4000 write to main or auxiliary RAM with pin 35 held low. Both board models delivered 512 bytes through SmartPort with pin 35 high, low and running at the colour-reference frequency. |
| `scripts/run_slot7_p65c816.py ../multitini-one` | Multitini’s P65C816 core at `b345be549c3620d327a062eac6f73ae517251bfd` executed the embedded and PS-patched ROMs. The fixture supplied motherboard register values. It checked the eight switch writes independently, State and colour import, the raw slot map, an inconclusive counter probe and all eleven prompt bytes. The same CPU also booted through the full A3 and B1 pad models from connectors 3 and 7, starting with the FPGA and host switch settings out of sync. |
| `scripts/test_native_slot3_boot.py` and `scripts/test_vtw_boot_start.py` | The enhanced IIe motherboard ROM reached $C700 from reset with and without auxiliary RAM. The tests exercised ProDOS and BASIC PR#3, both boot images, misleading monitor bytes and ARM host permissions. On the II/II+ model a pending A opened the prompt menu, a pending K reached an already-open menu once, and the next live key reached each menu once. The $C01F probe cleared the hardware keyboard strobe in both cases. |
| `scripts/test_smartport_rom.py` | Executed both public entry points ($C70A and $C70D) for 512-byte reads and writes and checked the buffer, FIFO, returned status and stack. |
| `scripts/test_iigs_phasor.py` and `scripts/test_iigs_video_renderer.py` | The elapsed VIA and AY clock tests and the native raster replay passed. |
| AD8088 physical bus-master simulation | Completed 6,197 sessions on A3 and 6,196 on B1 with zero unintended motherboard writes. The GS safety benches kept this master off the GS bus. |

During the CPU-to-pad boot, the motherboard fixture withheld `/M2SEL` for
reads of `$C068` and `$C02D` and left a stale C7 address at the connector.
Neither board drove those reads. Both imported the state from the later
slow write and received the map through the boot command port.

F1.4.0dev2 adds eight cold boots with external `/DMA` held low through
SmartPort handoff: both revisions, connectors 3 and 7, and legacy and GS
reports. The test drives U22 on A3 and V19 on B1. It checks the sampled
level, C7 signature, owned C8 ROM and scratch, and the host report.
A signature probe alone cannot open a report session. Both cards leave
address/RW, `/INH` and their own `/DMA` drivers released; B1 passes the
grant. The P65C816 also executes the GS ROM through both boards with
external `/DMA` low in connector 3 and released in connector 7.

The CPU tests supply both values of AN3 at `$C046` bit 5, as specified
by Apple's Hardware Reference. Multitini's motherboard model at the commit
above returns `irq_pending[7:0]` there without connecting AN3 to bit 5.
The ROM tests therefore check the choice of `$C05E` or `$C05F` for both
values. Confirm the readback on ROM 0/1 and ROM 3 hardware.
[Apple IIgs Hardware Reference, Table 4-7](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf#page=49)

Physical slot placement, first-reply drive timing, $C068 visibility on the
connector, the internal-slot restart case and native video remain bench checks.
[Board acceptance procedure](README_SLOT_DECODE_PLAN.md#evidence-and-board-acceptance)

## Earlier slot-3 builds

The F1.3.7dev16 package used the user-selected single-Phasor PL in
`build/gs-support-single-phasor-pl-m250`. Its +0.106 ns setup result clears
the separate +0.050 ns package gate; hold is +0.033 ns and pulse width is
+0.265 ns, with no failing endpoints. Its fresh matching ARM build and
image audit passed. Physical board acceptance remains pending.

The earlier F1.3.7dev15 package used `build/gs-support-pl-m350`, which passed
its supplied +0.050 ns gate at +0.051 ns. Those artifacts remain unchanged.

New source work after dev15 adds a continuous GS AY clock and a single
Phasor selectable in slot 4 or slot 2. The tester's Pure Noise detection
failure remains open. See the
[separate diagnosis and validation record](README_PHASOR_GS.md).
The discarded dual-Phasor run, `20261111T191525Z-09a3bd15-full`, repeated the
passing m350 recipe but failed detail placement: 53,989 combined LUTs
exceeded the 53,200 limit, and remaining logic needed 9,351 slices where
8,169 remained. No retry, ARM build, or package followed. The single-card
run `20261111T194546Z-09a3bd15-full` then ended during synthesis: its main
process exited without a result, leaving orphan workers. No placement or
timing result exists; the cause is unknown. No retry or ARM/package followed.

## Source and simulation

The focused checks cover live slot ownership, the opt-in slot-3 bootstrap,
continuous physical clocks, separate IRQ permission, and legacy/private bus
routing. The profile remains off by default.

| Check | Result |
| --- | --- |
| `python scripts/test_iigs_bus_safety.py` | All 11 XSim benches passed, including live slot ownership, default IIgs and IIe bootstrap, final pad isolation, and native bank/timing recovery. |
| `python scripts/test_pc_transporter.py --rtl-only` | PC Transporter and shared Disk II DDR benches passed. Remapping prevented C8 prefetch and side effects. The pointer and private register survived remap and became accessible after a new Cn claim. |
| `python scripts/test_smartport_data_phase.py` | Legacy and ONE//e routing equivalence passed with 1,272,185 checks. |
| `python scripts/test_slot2_card.py` | Mouse, FourPlay, SNES MAX, and slot selection checks passed. |
| `python scripts/test_onee_bus_integration.py` | Joined ONE//e bus simulation passed. |
| `python scripts/test_iigs_ps_policy.py` | All 9 checks passed, including compiled C policy tests and rejected profile readback holding Apple in reset. |
| `python scripts/test_uthernet2_card.py` | Deferred replies expired at the cycle boundary; a physical W5100 read could finish its bookkeeping without reopening the Apple reply. Both directed expiry cases fail against the original RTL. |
| Disk II simulations | All 7 benches passed. Rotation continued through unselected cycles and an internal slot-6 mapping without register side effects. |
| Timing and wrapper simulations | Continuous GS ticks advanced video timing through 260 unselected cycles. Reset timing reported 87,642 ticks, including 37,661 reset ticks; VBL and RDVBL each advanced 4 times. All 128 final isolation truth-table cases passed. |
| Firmware regressions | Boot reset 21/21, ONE//e config 12/12, online update integration 12/12, vTW startup, Appli-Card, PC Transporter host checks, and 5,632 Phasor UI combinations passed. |

The live slot bench runs the production boot card, soft-switch manager, and
phase and reply gates extracted from `apple_top.sv`. It uses synthetic host
cycles and does not model IIgs pin timing.

The existing `test_config_profiles.py` modern-shell assertion fails on both
the starting revision and this branch. It is not a passing check. Earlier
ARM syntax checks used the old BSP. The selected candidate below has a fresh
platform, BSPs, FSBL, CPU1, and CPU0 built from the matching XSA.

The Sol 6.1 coding agents reviewed each other's RTL and firmware changes.
The supervisor reviewed the combined policy and physical output paths before
starting the full FPGA build. The build inputs and the original artifact
hashes are recorded under `build/gs-support-validation/`.

## FPGA timing work

The first implementation run, `20261111T071915Z-2d5a594a-full`, exposed a
long path from GS C8 ownership to the physical data-direction output.
Placed setup WNS was -4.675 ns. The supervisor stopped that run during
routing at an intermediate WNS of -4.186 ns; these are diagnostic results,
not final routed qualification.

The revised source registers the qualified reply owner at the serve edge
and keeps a short live veto at the physical output. It also feeds the
soft-switch manager, Disk II, SSC, and Uthernet from the existing captured
write byte. This removes a long path through the ONE//e live reply mux.
The registered legacy ownership grant and direct pad fault isolation keep
their separate roles. Timing constraints remain unchanged.

All 10 GS benches and the affected ONE//e, SmartPort, SSC, Uthernet, and
7 Disk II benches passed again after these changes. A directed case also
confirmed that a new unselected address expires a buffered reply when the
preceding cycle has no data strobe.

The second implementation run, `20261111T073741Z-2d5a594a-full`, removed
the original long C8 path. Placed setup WNS improved to -1.994 ns. Routing
reported -1.557 ns, and post-route optimization reached -1.427 ns before
the supervisor stopped the run to address the remaining paths. This run
also failed the timing target and produced no qualified replacement image.
The intervening launcher attempt required resetting the interrupted run.

Later source changes register the internal identity-fault decision and a
per-cycle data owner, while retaining direct fault isolation at the pads.
The GS, SmartPort, PC Transporter, and ONE//e checks passed again. At that
point the older XSA and firmware predated these changes.

Full builds were deferred while the remaining source checkpoints and focused
checks completed. The next combined FPGA run finished on 2026-11-11
at 09:04:20 UTC and failed the timing gate:

| Failed run `20261111T084000Z-2d5a594a-full` | Result |
| --- | --- |
| Nominal setup WNS / required margin | -0.787 ns / +0.200 ns |
| Setup TNS / failing endpoints | -777.873 ns / 2,770 |
| Hold WHS / failing endpoints | +0.052 ns / 0 |
| Pulse-width slack / failing endpoints | +0.265 ns / 0 |
| Routing / bus skew / checked constraint bounds | Passed |
| Missing constraint objects / unconstrained internal endpoints | 0 / 0 |

The worst path runs from `machine_identity_fault_q_reg_replica_2` to the
physical data-direction output `a2fpga_dir_d`, with six logic levels.
The worst reported fabric paths run from the virtual bus's registered
address bit 11 through slot/card qualification to SuperSprite PSG envelope
counter reset inputs, at -0.760 ns.
The address-direction output also fails at -0.344 ns, from the ONE//e
isolation guard. The placed design occupies 98.55% of slices and 76.57% of
LUTs; timing work must account for that placement pressure.

Vivado wrote an unqualified bitstream in the implementation directory, but
the signoff script refused to export hardware. At that point the project
still held the older XSA with SHA-256
`95bf65e3329c13432de21d660d0f32dc05e70eaed1d6fc848f351985820d422f`.
Do not pair that older XSA with the failed run's bitstream.

The full reports are in `.timing_runs/20261111T084000Z-2d5a594a-full/`.
`build/gs-support-validation/final-source-inputs.json` records 907 source
hashes; they still matched after routing began. The final outcome and
selected failing paths are also recorded in `final-build-outcome.json`.

## Selected routed test candidate

The user selected run `20261111T110934Z-2d5a594a-full` from
`build/gs-support-pl-m350`. The run used a 0.350 ns implementation setup
margin. The figures below are nominal routed results. The test candidate
passes the supplied gate and falls short of the earlier +0.200 ns
release target.

| Check | Result |
| --- | --- |
| Setup WNS / supplied minimum | +0.051 ns / +0.050 ns |
| Hold WHS / pulse-width slack | +0.043 ns / +0.265 ns |
| Failing endpoints | 0 setup, 0 hold, 0 pulse width |
| Route, bus skew, and checked constraint bounds | Passed |
| Missing constraint objects / unconstrained internal endpoints | 0 / 0 |

The selected bitstream SHA-256 is
`dc65e9ca5042fae715dbea944d2f61e6af1418f41df970bc880e168b6d011014`.
The selected XSA SHA-256 is
`adf3ed9dcc549076f36635c492f28f49c4aae1b4b622c3bca1115477461fe45f`.
Both match the timing manifest. The project XSA matches the selected copy,
and all 676 entries in the saved PL source inventory match the working
tree. The timing run records base commit `2d5a594a` with working-tree changes.

The slot-policy reviewer checked the final timing changes across five RTL
files and two benches. All 11 GS benches passed. SmartPort routing
equivalence passed 1,272,185 checks. A later PS-only Phasor menu-help
correction passed the Phasor checks 12/12, GS policy checks 9/9, and the
video output configuration suite's 66 checks and 5,632 Phasor UI
combinations. The PL inventory still matches.

The matching F1.3.7dev15 ARM build and package passed. No further Vivado run
was started: the package uses the selected bitstream without changes.
The fresh Vitis completion receipt binds the source XSA, both platform
XSAs, FSBL, CPU0, CPU1, and generated CPU1 blob to this build. All 1,611
saved PL/script and ARM source hashes matched the source archive; the
production sources still matched after the build and package.

The test image is `build/gs-support-firmware-m350/FIRMWARE.BIN`,
4,972,844 bytes, SHA-256
`b97168535090f5d03998de6a7959eac538b26b2429027e1e6414ed4a193785a6`.
The recovery-capable manifest passes with payload CRC32 `0xCE71B3D6`.
The four-partition audit verifies the selected FPGA payload, all stored
FSBL and CPU0 ELF load bytes, and CPU1's generated and embedded image.
It also verifies the version, frontend memory limits, and both platform
XSAs. A second reviewer checked the audit inputs and completion receipt.

`ARM_BUILD.json`, `VITIS_COMPLETE.json`, `FIRMWARE_AUDIT.json`, source
archives, input copies, and build logs are in the same directory. The
root firmware, published firmware copies, and Golden `BOOT.BIN` retain
their prior hashes. This image has not been flashed or tested on a board.

## Native video source work

The native record format and replay order are documented in
[the capture contract](README_IIGS_CAPTURE_PROTOCOL.md). Capture tests now
cover native beam ticks through unselected cycles, ordered controls and
memory writes, snapshots, overflow notification, and a lost exit snapshot.
The capture, TURBO video/egress, ONE//e video and ROM boot, and 17 VidHD/SHR
checks passed. The native timing bench covers both sides of a counter wrap,
PAL and NTSC frame wrap, stale and incoherent samples, next-tick phase
seeding, clock loss, and warm reset. Production RTL also parsed with `xvlog`.

`python scripts/test_iigs_video_renderer.py` compiles production renderer
helpers and the egress write-dispatch body. It checks state, bank-write
replay, native SHR selection, 320/640 decode, line palettes, C022 colors,
border changes, mixed modes, phase gating, full-canvas coverage and gap
recovery. The VidHD/SHR and AppleWin SHR suites pass 17 and 6 checks.

`scripts/host_render_harness/build_and_run.ps1` runs the full C renderer.
Its `--gs-extended` checks cover separate field palettes, changed MAIN
pixels, SHR4 progressive, interlace and flip merge, invalid page controls,
HGRi, DHGRi, A2Li load hold, text, re-entry and return to native graphics.
On the host, the F1.4.0dev45 IIgs path matches the reference RGB values
at all 640 by 400 pixels for each of the 32 distinct Ring pictures and
15 Vortex pictures from GSLA Play. Physical IIgs playback remains untested.

Cross-review found and fixed three further cases: pre-ID writes now use
shadow-only records that bypass synthetic signatures; native legacy-only
frames get the IIgs badge; and gap recovery waits beyond the maximum older
FIFO backlog before accepting a new frame boundary. Directed tests cover
pre-ID A2Li/SHR hints, older and duplicate state snapshots, reset, phase loss,
and recovery. Missing video-memory bytes still require a host redraw.

Native composition, border/flood, effects, clipping, and buffer guards passed
compiled pixel checks at 1x and 2x. Mode transitions passed across all three
framebuffer slots and six output sizes. PNG checks validated every pixel in
the 1280x800 native crop, 1408x928 bordered image, and fallback image.
The legacy renderer/compositor oracle passed 29,088 frame checks. Compositor,
debug overlay, main, screenshot service, and UART passed ARM syntax checks.

The supervisor reran `python scripts/test_iigs_video_renderer.py --benchmark`
with GCC 9.5.0 and `-O2`. Over 120 selected NTSC frames, the host fixture
processed about 119.8 million tick/snapshot records per second, and about
146.3 million records per second with a separate write at every tick. These
short cached-memory runs omit ARM DDR, ring transfer, USB, the compositor,
and legacy text work. They are a host diagnostic, not a CPU1 capacity result.
At 1.024 MHz, native tick traffic is about 8.192 MB/s, or 16.384 MB/s with a
separate write every tick. Each selected canvas contains 653,312 bytes.

Phase acquisition needs a coherent observed C02F/C02E/C02F read sequence.
The slot-7 boot fixture now includes one on its GS path. Alternate-slot boot,
runtime standard changes, and clock recovery can remain unlocked until
another sequence occurs. A gap can recover control state at a snapshot,
but missing RAM writes remain stale until the host redraws them.

Native video retains the current enhanced Apple II glyph data. It does not
yet implement GS LANGSEL alternate character-ROM maps. C029 bit 6 is
retained in the native state; its legacy linear-address behavior and the
addresses visible at the slot still need a board trace. These limits must
not be described as complete GS video compatibility. A leading zero in
320-pixel color-fill mode uses palette entry zero; Apple's Hardware
Reference leaves that case undefined.

## ROM bootstrap trace

The enhanced IIe monitor fixture reached $C700 from its cold reset vector
with zero writes to $C02D, both with and without auxiliary RAM.
Run `python scripts/test_native_slot3_boot.py` to repeat this CPU/MMU trace.


Two separate GSSquared sessions ran the normal cold-start scan with slot 7
external. The debugger traced writes to `$C02D` and stepped the first
`$C705` probe. The ROM wrote `$80` at both listed program addresses before
the probe, which returned `$03` in each session.

| ROM | Program addresses of `$C02D` writes | Program address of first `$C705` probe |
| --- | --- | --- |
| ROM 01 | `$FF:B723`, `$FF:F9E5` | `$FF:FA05` |
| ROM 03 | `$FF:BBC3`, `$FF:F9E6` | `$FF:FA06` |

This establishes executed instruction order in the emulator. Apple's
description of internal I/O and the fast-side exceptions identifies the
slot and state register reads as fast. The writes are expected to use
slow I/O. A board trace still needs to show the writes reaching Appletini
before the first slot-7 probe after reset release. [IIgs Technical Note 68](https://apple2.gs/technotes/tn-iigs-068/)

## Pending acceptance

- The selected test image is built and audited. Release qualification still
  requires nominal setup WNS of at least +0.200 ns. This does not authorize
  another FPGA build; the user requested the selected m350 image.
- Check cold, warm, and alternate-slot boot on ROM 01 and ROM 03. Capture
  reset, `/M2SEL`, physical `/DEVSEL`, address, and data around C02D and the
  first C7 probe. Test the default physical-slot-7 setup alongside slot 3.
- Retest cold and warm boot on unenhanced and enhanced IIe, Europlus with
  ONE+ in physical slot 4, vTW reboot, and default-profile LINTXT when another
  slot boots.
- Confirm slot-3 SmartPort boot, reads, and writes before testing the other
  virtual cards. Scope data-direction release, shared IRQ, and the continued
  absence of Appletini `/INH`, `/DMA`, and address/RW drive. Measure GS read
  setup and hold at the connector and the IRQ level through the TXS0108.
- Measure internal C3, internal C8, and CFFF visibility. Test external C8
  reclaim after `$C007` or `$C068` enables internal ROM and after a
  `$C02D` remap. Run GS/OS and 8-bit software with both fast and slow CPU
  settings.
- Validate native M2B0 video and within-frame SHR changes in their own
  checkpoints.
