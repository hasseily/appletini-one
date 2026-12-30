# Apple IIgs safety profile

**The Apple IIgs requires ONE+ (B1).** We support the original ONE (A3)
only on the Apple //e. Both cards can use slots 1–7 on the //e.

On the IIgs, ONE+ can boot and use SmartPort in any physical slot from
1 through 7. For native video, use slot 3 on ROM 0/1 or slots 1–6 on
ROM 3. These slots supply M2B0. Set **Slot 7** to **Your Card** and
boot from logical slot 7. Keep other cards out of slot 7 and the slots
you assign to virtual cards.

> [!WARNING]
> **On an Apple II, II+ or Europlus, do not install ONE+ in physical slot 7.**
> Use slots 1–6 and leave slot 7 empty. Some motherboards put the 14 MHz
> clock on [the same pin that ONE+ drives for DMA OUT](README_A3_B1.md#b1-probe-points).
> The boot menu and SmartPort still work in **logical slot 7**.

Keep **Slots → Slot 3** on **Built-in Text Display**, even when Appletini
occupies connector 3. Check this setting after power loss on a IIgs without
a battery. BenchmarkeD v1.1 uses the slot 3 text driver. On a ROM 01 with
slot 3 set to **Your Card**, both RGB and HDMI showed only the title and
the prompt. Switching slot 3 back and reopening the app restored all four
menu choices with the same firmware.

## Boot and identity

After board identification and reset release, the first external C7 read
gets the boot ROM. A3 uses the sampled address and soft switches. B1 also
checks its local select on reads of its learned connector. Before host
identification a GS fast access can resemble a legacy C7 read at the pins.
This contention risk needs measurement.

The owned C700 entry and WINDOW_BEGIN open the report session. The ROM
tests CPU behaviour and the //e switches or GS video counters. It runs the
existing `A:APPLETINI` menu. Apple warm reset retains the confirmed host.
Conflicting families and malformed reports fault the physical interface.

- `$20` ends an inconclusive probe. Physical bus mastering stays disabled.
- `$21–$24` report the legacy or GS family. Both //e variants use `$22`.
- `$26` starts the auxiliary memory probe and `$30/$31` report its result.
- On `$24` the PL starts qualifying accesses with active-low `/M2SEL`.
  The ROM replays `$C068` and eight switch settings, then supplies four
  video register bytes under `$28`. It brackets a V counter read with H reads.
- `$27` introduces the raw slot map. A qualified live write after `$24`
  wins over the reported snapshot. A raw report with slot 7 internal faults.

## Live ownership and interrupts

C0n I/O, Cn ROM, and the shared C8 window have separate rules. Appletini
seeds the live `$C02D` map from the boot report if it has not observed a
qualified write. It then follows qualified writes to `$C02D`, `$C068`, and
the legacy switches. `$C02D` maps slots 1, 2, and 4 through 7. Slots 3 and 4
have permanent C0n windows on the IIgs. Slot 3's ROM follows `$C00A/$C00B`.
The global internal-ROM switch overrides Cn and C8 while leaving C0n
available. Native video uses M2B0 on pin 35.

A selected external Cn access claims C8. An observed internal C3 access
keeps C8 internal until a selected CFFF access or reset. CFFF releases the
claim and receives no card data. Turning a slot internal or enabling the
global internal-ROM override revokes the external C8 claim. Software must
access Cn again after restoring the mapping. The card cannot see internal
C3 or CFFF cycles that run without `/M2SEL`. Measure how ROM 1 and ROM 3
expose those sequences before qualifying GS/OS slot switching.

Live permissions gate side effects, early PC Transporter prefetch, and
buffered read replies. A remap closes the affected windows without
resetting an enabled card's private state. PHI0 continues to advance video
timing, Mockingboard timers, and Disk II rotation during fast-memory cycles.
Mapped and configured Mousecard, Mockingboard/Phasor, PC Transporter, and
SuperSprite can request IRQ on a confirmed IIgs. Their physical IRQ
permission depends on live ROM ownership and the selected device mode.
An unrelated or fast-memory access does not release a pending IRQ.

| Logical slot | Appletini service | IIgs service displaced by external ROM |
| --- | --- | --- |
| 1 | Uthernet II and SSC printer interface in separate I/O windows | Printer port |
| 2 | Mousecard, 4Play, SNES MAX, or Phasor | Modem port |
| 4 | Mockingboard or Phasor | ROM 1 native mouse firmware |
| 5 | Z80 Appli-Card or PC Transporter with private memory | Internal 3.5-inch disk service |
| 6 | Disk II | Internal 5.25-inch disk service |
| 7 | Boot menu and SmartPort, or SuperSprite after handoff | AppleTalk |

The no-slot clock is available only under its enabled Appletini ROM windows.
It checks both halves of the 64-bit key using the existing bit counter.
Run `python scripts/test_no_slot_clock.py` to check the slot and expansion
ROM windows, all 64 single-bit key errors, read and write timing, mixed
transfers, reset and the slot mask.

The Phasor can occupy slot 2 or slot 4, with one shared set of audio
settings. F1.3.7dev16 includes this selectable placement and has passed
build and package checks. Board tests remain pending. See the
[Phasor diagnosis and validation record](README_PHASOR_GS.md).
Leave slot 4 internal to retain native mouse support on ROM 1. ROM 3 removes
that firmware dependency. The virtual Mousecard does not replace the ADB
mouse automatically. [Apple Technical Note 26](https://apple2.gs/technotes/tn-iigs-026/)

Before identification, the separate LINTXT path may
serve C0F with active `/M2SEL` and physical `/DEVSEL` when SuperSprite is off.
It grants no SmartPort ROM/FIFO access or boot commands.

## Physical output policy

The GS policy blocks `/INH`, host-memory replacement, RamWorks, legacy
vTW/TURBO, AD8088 host-memory access and general PS host-memory DMA.
Only a B1 can drive `/DMA` and address/RW on a confirmed IIgs. Its GS
controller serves one of the diagnostic probe, GS vTW or native SmartPort
at a time. RDY and `/NMI` remain released. The dedicated open-collector reset
path retains the boot hold and reset behavior. Only a supported legacy ROM
report can grant legacy host-memory rights. The PS cannot grant them.

The physical arbiter discards prohibited ownership tuples. The wrapper
checks buffered replies against the live physical policy and applies
reset, fault, and ONE//e isolation at the pad boundary. The private ONE//e
arbiter stays separate.

## IIgs reset from Boot Settings

Both choices flush pending disk writes and stop a running GS guest.
The FPGA accepts a reset request only on an identified IIgs with the
GS bus engines idle and the probe disarmed. CPU0 verifies that RESET
goes low, holds it for 10 ms, releases it and checks for high. It sends
the release even if the low check fails. This uses the reset transistor
without taking DMA or changing the warm vector. If CPU0 stops during
the pulse, the FPGA releases RESET after about 31 ms.

For **Computer reboot**, hold Open Apple on the IIgs keyboard through
reset. The ROM checks the key. Appletini watches the first native slow
read of `$C061` in the reset window without driving data. A pressed key
restores the slot 7 boot menu. Plain reset keeps a completed storage
handoff. Reset cancels a redirect that has yet to fetch its target.
The IIgs window lasts up to 500 ms. The IIe keeps its 5,000,000 ticks
(about 38 ms). After a warm or cold reset from storage, check
`dma gs boot status` for `C061.7=0` or `C061.7=1`. If it says `unseen`,
the boot card did not sample a qualifying read in the window. A known
pressed and released pair tests whether the slot can see the button.

## B1 IIgs 5.25-inch disk timing

GS vTW watches slot 6 accesses from the guest. It does no DMA slot search.
Motor on (`$C0E9`) or Q7 high (`$C0EF`) starts stock timing on that cycle.
Q7 low (`$C0EE`) ends write mode. Motor off (`$C0E8`) clears both flags.
When both flags clear, vTW resumes acceleration without a restart. This
also covers boot reads and the code that sets up a write. On the internal
IWM, a write to `$C031` with bit 6 set selects 3.5-inch drives and clears
the flags. An external slot 6 ignores that bit.

The accelerated 65816 still runs the program. For a same-bank disk loop
it advances once per PHI0, including internal cycles. The controller
bypasses both caches and parks at `$BFD2` on internal cycles. Each disk
switch restarts the 128-cycle handback count. The controller defers
periodic handback while Q7 stays high. It still honors reset and lost
grant. Bank changes still take extra cycles.

For SCC and Sound GLU writes, vTW starts in bank `$E0` or `$E1` with A14
low, then raises A14 nine fabric clocks after the filtered PHI0 rise.
The internal IWM uses this sequence for mode writes to `$C0EF` with
either drive selected. Timed 5.25-inch writes and external slot 6 keep
`$C0EF` from the start of the write. The wrapper samples the address at
tap 20 only for writes that switch A14. This keeps the temporary `$80xx`
address out of video memory capture. Other cycles keep tap 8.

The bus wrapper samples read data at tap 47 for this path. That lets
the next CPU request reach the controller before PHI0 falls. The normal
data strobe still drives card effects. Address, R/W and write data keep
their normal hold times. See the [IIgs Hardware Reference, Table 8-11](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf#page=112).

In simulation, `python scripts/test_gs_dma_probe.py` runs the same three
write loops on the motherboard and vTW at 975 ns per PHI0. Each CPU
wrote all 195 bytes with 32 PHI0 cycles between bytes in each loop.
`python scripts/test_slot7_pads.py` checks nine writes with slot 6
internal and nine with it external. Only the latter reach Appletini's
Disk II. It also checks the first Q7 store with the motor off for both
values of `DISKREG.6` with internal and external slot 6. It verifies
that video capture records a real `$8039` write but skips the temporary
addresses of SCC, Sound GLU and IWM writes. Board validation still needs
a B1, a spare disk, and readback on the motherboard CPU after a write.

## B1 IIgs SmartPort block DMA

The native IIgs and the accelerator use the same 512-byte block
protocol for ProDOS, SmartPort and extended SmartPort reads and writes.
The ARM still services each disk command. The FPGA moves the payload.

The first external slot 7 ROM access claims the card on the B1 bus.
While the claim holds, the GS guest can read the slot and expansion
ROMs and use the SmartPort FIFO and DMA registers inside the FPGA.
It still uses the GS command flags and soft switches. The //e direct
copy flag stays clear. Internal ROM, flat RAM and another card's
expansion window keep their own mapping. The guest releases the
expansion claim at `$CFFF` on the physical bus.

The card offers CTRL bit 4 for a complete frame with a linear mapping.
The ROM masks interrupts, saves `$C037`, selects the buffer bank, writes
the low address to `$CFF3/4` and sends `$D1` to RAM or `$D2` from RAM
at `$CFF5`. Each transfer needs a fresh bank selection and a poll.
The accelerator drains pending RAM stores and invalidates guest RAM
aliases before the copy. Buffers in banks 0 and 1 must fit in
`$0200–BFFF`. The guest also reserves `$01/BFE0–BFFF` for the native
helper. A block in expansion RAM can cross into the next installed bank.

- The guest reads source blocks directly from Appletini RAM. A disk
  read into RAM also stays local unless it needs a motherboard write.
  With mirroring on, the hardware checks both ends of the block against
  the active video shadows. With mirroring off, it checks for any
  overlap with the 200 enabled scan controls at `$01/9D00–9DC7`.
  Local video updates wait for the renderer to accept each byte.
- The B1 sends physical blocks in bursts of up to 64 bytes. The native
  engine parks at `$FFFF` and releases the bus between bursts. The
  accelerator keeps the boot master in charge of the pins and reserves
  room for each burst before the next handback. Each burst needs a new
  poll. A physical bank crossing requests a new bank through status
  `$02`.

The ROM polls while bit 7 stays set. Only `$01` skips the CPU copy.
The ROM restores the bank and interrupt state before it returns or
retries. The card advances the public FIFO pointer only after the full
block succeeds. A lost grant leaves the original payload or command
header available for a retry.

## GS accelerated video and RAM ordering

With mirroring on, the guest can retire a video store after it updates
local RAM and queues the byte. Eight entries hold addresses and bytes
for the current physical bank. The bus sends them in order on PHI0
cycles. Pending writes can overlap low RAM, fixed ROM and CPU cache
hits. A full queue stalls the guest. The queue drains before a bank
change, a slow RAM read, I/O, DMA, handback or a normal stop. Reset or
loss of the grant cancels outstanding writes. The scan controls, timed
floppy cycles and guest slow mode keep synchronous writes.

Run `python scripts/test_gs_dma_probe.py` for RAM ordering, mirror
backpressure, 1,024 ordered HGR writes, the following slow read and
SHADOW change, DMA retries and handbacks. Run
`python scripts/test_slot7_pads.py` for B1 pin ownership, private
SmartPort registers, main and auxiliary payload bytes and physical
bursts. `python scripts/test_smartport_rom.py` checks the ROM protocol.
For a board check, use RAM32, compare known blocks in both directions
and check the saved bank. Compare the same disk, file and speed when
measuring throughput.

With `--phi975`, the 14 MB XSim fixture sent all 1,024 HGR writes in
1.263 ms with the queue, compared with 2.444 ms with synchronous
writes. Both times include the final motherboard write. The CPU
completed 4,010 cache reads while writes waited for the bus. The
fixture models PHI0 and memory. It does not measure the physical card.

## B1 read probe

**Removed on December 23, 2026.** The probe module
`hdl/apple/apple_gs_dma_probe.sv`, its registers `0xC9` to `0xCB` and
the commands `dma gs read`, `scratch`, `block`, `bank`, `handoff` and
`cpu` are no longer in the source. `dma gs status` and `dma gs boot`
remain, and register `0xC8` still arms the IIgs bus masters. The text
below records the probe and the bench tests that used it.

The B1 DMA probe in `hdl/apple/apple_gs_dma_probe.sv` tested the grant
chain and `/DMA` timing at the connector.
The [ROM 01 bench run](#rom-01-bench-run) checked reads over UART.
The timings below still come from simulation.

On a read, the probe takes the bus, reads 1 to 32 consecutive bytes and
gives the bus back. It drives `/DMA` and the address, holds R/W high and
leaves the data bus alone. The [scratch test](#guarded-scratch-write)
and [dev17 tests](#dev17-bench-order) each have a separate command.
None of these commands can assert `/INH`.

The probe refuses commands while it sees slot 6 motor or write activity
or the virtual disk still spins. A slot 6 access also cancels a command
waiting for a grant. For `dma gs read`, the UART and FPGA reject the
whole request if any byte falls in `$C000–CFFF` or wraps past `$FFFF`.
This covers soft switches and slot ROM selection in every bank.

Its permission is separate from the legacy one and needs all of:

- a board ID the FPGA has accepted as B1;
- a IIgs confirmed by the boot ROM report, with no identity or slot fault;
- ONE//e off and no output isolation;
- an arm word from the ARM, which the firmware writes for one transfer and
  clears after it.

The FPGA checks the first three itself; the arm word cannot stand in for
them. Any of them going false disarms the probe and releases the pads in
the same clock. The physical arbiter passes the permission to the probe's
client alone. vTW, the AD8088 and every INH user stay blocked on a IIgs.
On an A3 the permission reaches neither `/DMA` driver nor the address
drivers, and the firmware refuses the command.

### Sequence

One step for each Apple cycle:

1. Late in PHI0 high the probe raises its request. The B1 arbiter blocks
   the outgoing grant at once.
2. When PHI0 falls, and only with the incoming grant high and `/DMA`
   reading high, the arbiter drives `/DMA` low.
3. Once the sense buffer reads `/DMA` low, the probe drives a read of
   `$FFFF` and holds it for a whole cycle.
4. It reads one address in each cycle. The address changes when PHI0
   falls. The byte, `/M2SEL` and M2B0 are sampled late in PHI0 high.
5. It drives `$FFFF` for one more cycle.
6. When PHI0 falls it releases `/DMA`, the address and R/W together. The
   outgoing grant passes again after `/DMA` reads high.

With no grant for 8 cycles the probe gives up without driving anything.
Grant loss, reset or a stopped PHI0 releases every driver at once.

`scripts/test_gs_dma_probe.py` checks this at the pads against a model of
the IIgs side. Limits are those of Technical Note 68 and the Hardware
Reference, Table 8-11. Times are at the FPGA pads; the level shifters add
to them.

| Event | Simulated on dev49 | Limit |
| --- | --- | --- |
| `/DMA` driver on after fall | 59.8 ns maximum | 100 ns |
| First address on after fall | 97.2 ns maximum | 120 ns |
| Address setup before next rise | 392.8 ns minimum | 370 ns for a 490 ns low phase |
| `/DMA` release after fall | 67.2 ns maximum | 100 ns |

The grant is blocked at least 30 ns before `/DMA` asserts. The first
address comes on about 32 ns after the `/DMA` line reads low; the
motherboard may take 30 ns to float its buffers. That margin is the one
to measure first.

### What the bank is

A slot master gives 16 address bits. The IIgs adds the bank from its DMA
bank register at `$C037`. Set it from the IIgs before a read. Only
the dev17 bank test tries to change it under grant. Its value after
reset is not documented.

Apple's rules for the IIgs side:

- Run the IIgs at 1 MHz (`$C036` bit 7 clear) before a DMA to I/O, slot or
  video memory. At 2.8 MHz only RAM banks `$00-$7F` work.
- A DMA read of `$D000-$FFFF` in banks `$00`, `$01`, `$E0` or `$E1` returns
  ROM if `/DMA` falls while the CPU pulls an interrupt vector. Turn
  interrupts off for exact results there.

### UART commands

```
dma gs status
dma gs read <addr16> [count<=32]
dma gs scratch
dma gs block
dma gs bank
dma gs handoff
dma gs cpu
```

`status` prints the firmware verdict and the FPGA's view: `b1`, `iigs`,
`fault`, `armed`. `read` prints each byte with the `/M2SEL` and M2B0
levels seen in its cycle. Errors name the cause: not allowed, no grant, or
aborted.

### Bench procedure

Probe PHI0, the incoming grant at Y13, DMAO_EN at Y20, the outgoing grant
after U434, `/DMA` at the connector, DIR_A, DIR_D and XCVR_OE#.

1. Boot the IIgs to the monitor with the B1 card alone. `dma gs status`
   must show `fw_allowed=1 b1=1 iigs=1 fault=0 armed=0`.
2. From the monitor write `00` to `$C037` and store a known pattern at
   `$0800`. Run the [test loop](#rom-01-bench-run) to hold 1 MHz.
3. `dma gs read 0x0800 4`. Check the four bytes. On the scope check each
   row of the table above at the connector, that DIR_D never changes, and
   that the outgoing grant drops before `/DMA` and returns after `/DMA`
   is high again.
4. Check that the address bus shows no contention where the card's
   drivers come on and where they go off.
5. Tap Space to exit the loop. Write `E0` to `$C037`, restart the loop
   with `300G` and read `$0400` over UART. `/M2SEL` must read low for
   these cycles, and the bytes must match the text screen. Exit the
   loop and restore the original DMA bank after the test.
6. Repeat reads in a loop while the IIgs runs a program. It must carry on
   unharmed.
7. Hold the incoming grant low, or put a DMA card in a lower slot and keep
   it busy. The read must report no grant, with `/DMA` and DIR_A quiet.
8. Press reset during a run of reads. Every driver must release at once
   and the IIgs must restart.
9. Put a second DMA card in a higher slot. It must get the grant while
   the probe is idle and lose it only while the probe owns the bus.

Repeat with B1 on a ROM 01 and a ROM 3 machine.

Check the A3 interlock separately on an isolated bench fixture. With a
IIgs host report, `dma gs read` must print `BLOCKED`, and `/DMA` and
DIR_A must stay quiet.

### ROM 01 bench run

On 2026-12-09 a B1 running F1.4.0dev14 completed 99 UART DMA reads
(1,560 bytes) on a physical IIgs ROM 01. Each transfer reported the
requested count, no error and `armed=0` afterward.

| DMA bank | Reads | Bytes | `/M2SEL` | M2B0 | Check |
|---|---:|---:|---:|---:|---|
| `$00` | 50 | 592 | 1 | 0 | The pattern at `$0800` matched. Reads at `$0300` matched the monitor dump for every length from 1 to 32. |
| `$E0` | 49 | 968 | 0 | 0 | The first eight bytes at `$0400`, then all 24 rows of 40 bytes, matched the Appletini text mirror. |

The CPU counter at `$0321` changed between reads (`7F 4B 54 8C 3C`).
The speed byte at `$0320` stayed at `00`. During the full screen check
`busdbg` counted one PHI0 ringing event. Short edges, extra strobes,
write mismatches and ghost writes stayed at zero. Missing strobes and
read mismatches already stood at 65535 before the first transfer, so
those counters could not show any change.

The monitor showed `80 00` at `$C036.C037` even after `00/C036:00`.
We used this loop from the ProDOS BASIC monitor (`CALL -151`) with
scratch RAM at `$0300-$0321` and `$0800-$0807`. Record the original
DMA bank first. Check the dump against the three lines before `300G`.

```text
00/C036.C037
00/C037:00
00/0800:5A A5 3C C3 00 FF 96 69
300:AD 36 C0 48 29 7F 8D 36 C0 AD 36 C0
30C:8D 20 03 EE 21 03 AD 00 C0 10 F2
317:2C 10 C0 68 8D 36 C0 60 EA
300.31F
300G
```

The loop saves `$C036`, clears bit 7, copies the live speed register to
`$0320` and increments `$0321`. Run `dma gs read 0x0320 2` several times
while bank `$00` is selected. A keypress restores the saved speed and
returns to the monitor. After the `$E0` test we pressed Space and wrote
`00/C037:00`. The monitor again showed `80 00` at `$C036.C037`.

Connector timing, contention, grant loss, reset during DMA, a second
master, the A3 block and ROM 3 still need hardware checks.

### ROM 01 Fast mode and expansion RAM

On the same B1 and dev14 firmware, we changed the loop with
`00/0304:09 80` to set the Fast bit. We kept `$C037` at `00` and read
only fast RAM. All 46 reads (555 bytes) completed. The code at `$0300`
matched at every length from 1 to 32. The loop reported `$80` at
`$0320`, its counter advanced, and Space returned to the monitor with
the code intact. The loop polls the keyboard, so the CPU also runs slow
cycles. We did not measure the CPU clock at the start of each transfer.

During that sweep the dev14 `busdbg` ghost count rose from zero to one
at `$010E`. Its counter checks a DMA request before the arbiter confirms
ownership. In simulation a CPU write to `$010E` during that wait triggered
the same warning while the motherboard still drove the bus. The UART
log alone cannot tell whether the hardware event was a CPU write or an
unintended write. Repeat the test with the updated counter and check
`/DMA`, R/W and address direction at the connector.

The B1 counter in `apple_bus_wrapper.sv` now waits for the arbiter to
confirm ownership. `scripts/test_gs_dma_probe.py` checks delayed and
denied grants, then injects two owned cycles with R/W low and no master
driving the address. Both must count. This change affects diagnostics
only. The board still ran dev14 for these tests.

For expansion RAM we restored the Normal loop with `00/0304:29 7F`.
The monitor showed distinct bytes at `02/0000.001F` and `3F/0000.001F`.
We selected each bank at `$C037` and ran `300G` from bank zero. Seven
reads per bank (107 bytes each, including overlapping reads) matched
those dumps. `/M2SEL` stayed high. M2B0 read 0 in `$02` and 1 in `$3F`.
The ghost count stayed at one. The PHI0 ringing count rose from one to
two during the `$3F` run, with zero short edges. These checks cover only
the sampled addresses on this RAM card.

### Dev15 counter check

F1.4.0dev15 includes the B1 ownership check. Full build
`20261209T193010Z-f5f1bbc9-full` passed the development timing checks
with +0.005 ns setup, +0.063 ns hold and +0.265 ns pulse-width slack.
The tightest setup path runs from `sh_oe_tape_reg[31]` to
`psram_oe_reg[0]` in the PSRAM driver. The image audit verified the
bitstream, both ARM images and the Appletini firmware manifest.

On the ROM 01 with B1, UART reported F1.4.0dev15 and Golden B2.0.8.
We ran the dev14 Fast sequence five times in bank `$00`. Each run used
the same 46 reads (555 bytes), including all lengths from 1 to 32 at
`$0300`. We checked `busdbg` after every read.

- All 230 reads (2,775 bytes) completed with the requested counts, no
  DMA errors and the probe disarmed. All fixed bytes matched. Every
  sample had `/M2SEL=1` and `M2B0=0`.
- All 65 speed samples read `80`. The 60 counter samples showed CPU
  progress throughout the runs. Space returned to the BASIC prompt.
- The ghost count, PHI0 ringing, short edges, extra strobes and write
  mismatches stayed at zero. Missing strobes and read mismatches had
  already saturated before the first read.

The dev14 warning did not recur. UART cannot establish whether the CPU
or an undriven bus caused that earlier event, or measure the timing at
the connector.

To avoid typing the loop, we placed a 60-byte ProDOS BIN file named
`FAST` on the empty, volatile SmartPort volume `RAM32`. From BASIC,
`BRUN /RAM32/FAST` loads it at `$2000`. The first 28 bytes save `$C037`,
select bank zero, copy the Fast loop to `$0300`, call it and restore
the bank on return. The remaining bytes match the dev14 Fast loop.

```text
2000: AD 37 C0 48 A9 00 8D 37 C0 A2 1F BD 1C 20 9D 00
2010: 03 CA 10 F7 20 00 03 68 8D 37 C0 60 AD 36 C0 48
2020: 09 80 8D 36 C0 AD 36 C0 8D 20 03 EE 21 03 AD 00
2030: C0 10 F2 2C 10 C0 68 8D 36 C0 60 EA
```

### Guarded scratch write

The dev16 source adds one bench command, `dma gs scratch`. It accepts no
arguments. **No dev16 image passed timing.** Use the procedure below
only with a later timing-clean build that includes the command.
Run the IIgs helper from a standalone
BASIC.SYSTEM session with no other DMA master active. The slot cannot
read back the bank or CPU speed. A matching marker alone cannot prove
the bank, and a reset can leave old bytes in RAM.

1. Run `python scripts/test_gs_dma_helper.py` with ca65, ld65 and py65.
   Copy `build/gs_dma_probe/WRITE#062000` to an empty RAM32 as a ProDOS
   BIN named `WRITE` with load address `$2000`.
2. Check `dma gs status` for `fw_allowed=1 b1=1 iigs=1 fault=0 armed=0`.
   Record `busdbg`. At the BASIC prompt run `BRUN /RAM32/WRITE`.
   The helper saves the speed, bank and nine RAM bytes. It checks Normal
   speed, bank zero and main RAM before it sets the marker. It masks
   IRQs while it waits. A key cancels the test. It also times out.
3. Read `dma gs read 0x0340 9`. Expect `D3 6C 96 39 5A C6 69 93 2C`
   and `m2sel_n=1` throughout. Send `dma gs scratch` once. Firmware
   first reads and checks all nine bytes. Under a new grant the FPGA
   checks all nine again, parks at `$FFFF`, writes `$A5` to `$0344`
   for one cycle, parks again and reads back all nine before handback.
4. Require the UART verification, eight intact guards and `DMA OK` from
   the IIgs CPU. The CPU checks RAM after handback and restores the
   original bytes, bank and speed before printing the result. Check
   `armed=0` and compare `busdbg` with the baseline. On an abort or
   timeout, stop and inspect the machine. A write may have reached RAM.

The address drivers use parallel requests from the vTW, slot 5 and the
GS master. The final gate checks permission, isolation and grant. The
arbiter still selects the address and data and the wrapper still checks
the selected target before allowing a diagnostic write.

On II+ and IIe, the local write counter starts on a synchronized rise
outside the ringing lockout. The window opens 18 clocks later and
closes at clock 40. On the IIgs, dev49 uses the same filtered PHI0 for
the boot controller, SmartPort DMA, probe and write window. The counter
includes the four clocks the filter adds to a clean rise. A short dip
cannot release the data or restart the window. A stretched write lasts
through the filtered fall. Grant loss still cuts off the drivers directly.

These times come from RTL simulation at the FPGA pads. Check the
translator delays, timing and contention at the connector.

| Host | Apple requirement | Simulated data drive |
| --- | --- | --- |
| II+ and IIe | Start 155–210 ns after rise. Hold until 55 ns after CAS falls, about 265 ns after rise. | 158.8–323.8 ns after rise on A3, 163.8–328.8 ns on B1 |
| IIgs | Start at least 100 ns after rise. Hold at least 10 ns after fall. | Earliest start 157.8 ns after rise. Hold 45.2–52.2 ns after fall, including stretched cycles. |

See [Apple IIe Technical Note 2](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/misc/Apple%20IIe%20Technical%20Notes.pdf#page=10)
and [IIgs Hardware Reference, Table 8-11](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf#page=112).
`python scripts/test_gs_dma_probe.py` checks both release rules. It also
checks each guard, a missing sample, a slow-bank read, a dropped write,
replay, and loss of grant or permission during the write. The legacy
models completed 6,197 A3 and 6,199 B1 sessions with zero ghost writes.

#### Dev16 build result

Vivado run `20261209T203322Z-ad52b073-full` failed final setup timing
at 223 endpoints. Nominal slack reached −0.551 ns on the vTW RamWorks
bank decode through cache invalidation to the auxiliary shadow RAM write
enable. Routing took 6.149 ns of that path's 7.422 ns. Other failures
included address direction (−0.476 ns), data direction (−0.415 ns) and
`/DMA` (−0.334 ns). Hold, pulse width, bus skew and constraint checks
passed. Vivado refused export. The board ran dev15 until the dev17 build.

### Dev17 bench order

Dev17 includes the dev16 scratch test. It decodes the shadow RAM write
intent separately from the port enable. The port enable still checks
invalidation and permissions. The pad logic uses the existing isolation
input for faults, reset and ONE//e. It still checks the live grant.

Use the same B1, standalone BASIC.SYSTEM and empty RAM32 setup as for
[WRITE](#guarded-scratch-write). The helper build produces all six BIN
files at `$2000`. Run each row separately. First type the BASIC command,
then send the UART command once while the helper waits. Check the UART
result, host result, disarm and `busdbg` after each row. Stop on any
failure or new warning. Never repeat a command against an old marker.

| BASIC.SYSTEM | UART | Expected result |
|---|---|---|
| `BRUN /RAM32/WRITE` | `dma gs scratch` | Normal speed. One write to `$0344`. Expect `DMA OK`. |
| `BRUN /RAM32/BLOCK` | `dma gs block` | Normal speed. Invert 16 bytes at `$22FC–$230B` across the page boundary. Expect `DMA OK`. |
| `BRUN /RAM32/FASTBLOCK` | `dma gs block` | Repeat the same transfer at Fast speed. Expect `DMA OK`. |
| `BRUN /RAM32/BANK` | `dma gs bank` | Check the UART bank comparison. Tap Space after handback. Expect `DMA HOST OK`. |
| `BRUN /RAM32/HANDOFF` | `dma gs handoff` | Check the marker and park for 16 more cycles without writing. Tap Space after handback. Expect `DMA HOST OK`. |
| `BRUN /RAM32/CPU` | `dma gs cpu` | Check 13 uncached reads and one store of `$A5` at `$230B`. Expect `DMA OK`. |

The helpers save the original RAM, speed and bank, mask IRQs and
select bank zero. Only FASTBLOCK sets Fast speed. Firmware checks the
marker before each diagnostic. The FPGA checks it again under grant.
The four new modes wait for the slow keyboard read at `$C000` and give
up if the grant misses that cycle. All write addresses and data come
from the test logic. The UART accepts no arguments for these commands.

BANK copies nine bytes from `$01/0340` to `$00/0349`. Firmware requires
the snapshot to differ from the main marker. Under one grant the FPGA
checks the main marker, writes `01` to `$C037`, reads the auxiliary bytes,
writes `00` to `$C037` and rechecks the main marker. Firmware compares
the DMA samples with the CPU snapshot. The test never writes auxiliary
RAM. A grant loss can strand the bank at `01`. The helper checks for
this on return and reports `DMA BANK ERROR`. After a reset or clock
loss, check the bank and speed manually. A host pass alone cannot
prove that the board accepted the switch.

CPU borrows the idle vTW 65816 with caching and interrupts off. The
probe supplies a local reset vector to `$22FC`. It serves instruction
and data reads from the physical bus and checks each byte. The core
executes `CLC / XCE / LDA.l $00230B / EOR #$FF / STA.l $00230B`.
The probe stops the core at the one permitted store and checks all
24 bytes before handback. This tests a short native sequence in bank
zero. The normal vTW master, general writes and GS acceleration stay off.

The B1 pad simulation passed all five commands with the production
65816 core. It also caught a model that ignored the bank switch.
The six helper tests cover damaged guards, timeouts, setup failures
and restoration. They model the BANK helper's long load separately
because py65 emulates a 65C02.

#### Dev17 scratch write on ROM 01

On 2026-12-10 a B1 running F1.4.0dev17 passed one guarded DMA write
on the physical ROM 01 IIgs at Normal speed. The CPU ran `/RAM32/WRITE`
from BASIC.SYSTEM. Its loop counter advanced from 1,179,528 to 1,187,842
before the UART sent `dma gs scratch` once.

| Bank `$00`, addresses `$0340–$0348` | Bytes |
|---|---|
| Before the write | `D3 6C 96 39 5A C6 69 93 2C` |
| FPGA readback under grant | `D3 6C 96 39 A5 C6 69 93 2C` |

The FPGA reported `$60090100` and disarmed. All nine samples had
`/M2SEL=1` and `M2B0=0`. After handback, the IIgs checked the target
and all eight guards, restored its saved state, printed `DMA OK` and
returned to the BASIC prompt. The ghost-write, write-mismatch,
short-edge and extra-data-enable counters read zero before and after.
The read-mismatch and missing-data-enable counters already read 65,535
at baseline and could not record further increments.

With the IIgs waiting at the BASIC prompt and DMA disarmed, we recorded
then cleared the counters. About 31 ms later, `missing data_en` read
31,323 and `rd mismatch` read 19,437. Both reached 65,535 within
about 0.21 s of the clear. Ghost writes and write mismatches stayed at zero.
The strobe counter checks every PHI0 period, including periods when the
IIgs holds `/M2SEL` high and the wrapper intentionally suppresses
`data_en`. The DMA probe has a separate data tick for those cycles.
The read counter compares the bus at taps 46 and 58, about 90 ns apart.
It includes unselected reads when the card's data driver is off. A changed
byte at those taps alone cannot establish what the CPU or DMA master read.

#### Dev17 Normal-speed block write on ROM 01

On 2026-12-10 the same B1 and IIgs passed one `dma gs block` command.
The `/RAM32/BLOCK` helper selected and checked Normal speed and bank
zero. The FPGA inverted all 16 bytes at `$22FC–$230B`. Its readback
across the page boundary gave `$22FF=F4` and `$2300=DC`. All 24
result bytes matched, including four guards on each side. The FPGA
reported `$60180200` and disarmed. The IIgs independently checked the
bytes, restored its saved state, printed `DMA OK` and returned to BASIC.
Ghost writes, write mismatches, short edges and extra data strobes all
read zero before and after the transfer.

#### Dev17 Fast-speed block write on ROM 01

On 2026-12-10 the same B1 and IIgs passed one `dma gs block` command
with `/RAM32/FASTBLOCK`. The helper set and read back the Fast bit
in `$C036` and selected DMA bank zero. The FPGA inverted all 16 bytes
at `$22FC–$230B`. Its readback matched the Normal-speed run byte for
byte, including `$22FF=F4`, `$2300=DC` and all eight guards.
The FPGA reported `$60180200` and disarmed. The IIgs checked the bytes,
restored its saved state, printed `DMA OK` and returned to BASIC.
Ghost writes, write mismatches, short edges and extra data strobes
read zero before and after. We confirmed the prompt with a second
display read after the first capture included the cursor after `]`.

#### Dev17 bank switching on ROM 01

On 2026-12-10 the B1 switched the physical DMA bank from `$00` to
`$01` and back under one grant on the ROM 01 IIgs at Normal speed.
The FPGA wrote `$01` to `$C037`, read nine bytes, wrote `$00` to
`$C037` and reread the main-bank marker before releasing the bus.

| DMA read at `$0340–$0348` | Readback | M2B0 on all nine reads |
|---|---|---|
| Bank `$01` | `F9 60 C9 04 D0 04 A9 07 D0` | 1 |
| Bank `$00` after the return | `D3 6C 96 39 B1 C6 69 93 2C` | 0 |

All nine bank `$01` bytes matched the CPU's independent long reads.
The FPGA reported `$60120300` and disarmed. The CPU checked both sets
of bytes after handback, restored its saved state, printed
`DMA HOST OK` and returned to BASIC. The ghost-write and write-mismatch
counters read zero before and after the command.

#### Dev17 bus handoff on ROM 01

On 2026-12-10 a B1 running dev17 completed one read-only handoff on
the ROM 01 IIgs at Normal speed. The probe took the bus during the
helper's keyboard read at `$C000`, checked all 24 marker bytes at
`$00/22F8–$00/230F`, then reported 16 additional parked cycles and
released the bus. The status word was `$40180400` with the write-attempt
bit clear. The probe disarmed.

After Space, the motherboard CPU checked the same 24 bytes, restored
its saved state, printed `DMA HOST OK` and returned to BASIC. Ghost
writes, write mismatches, short edges and extra data strobes all read
zero before and after the handoff.

#### Dev17 vTW 65816 test on ROM 01

On 2026-12-10 the B1 accepted one `dma gs cpu` command with the
physical IIgs at Normal speed and DMA bank zero. Before the command,
the helper's loop counter advanced and all 24 marker bytes matched,
including `$5A` at `$00/230B`. The vTW 65816 completed two of the
13 expected uncached physical reads. The probe then stopped with
status `$47180502` (CPU mode, error 7, write-attempt bit clear) and
disarmed. Error 7 covers a timeout, an unexpected core request, or a
failed read check. The completion register does not distinguish them.

The ghost-write and write-mismatch counters read zero before and after.
After Space the motherboard CPU printed `DMA CANCELLED` and returned
to BASIC. UART reported `machine=IIgs`, `session=off` and a persisted
vTW setting of OFF. This UART diagnostic starts the idle 65816 directly.
The helper sets the motherboard speed and bank itself.

A second run with the same helper and image stopped after four reads
(`$47180504`). The 24-byte marker passed again, the write-attempt bit
stayed clear, and BASIC returned after Space. The stop position varies.
The dev17 slot recorder captured 4,444 events during the test, including
keyboard polls and writes to the helper's counter. It saw no accesses
to `$22F8–230F`. The recorder uses the IIgs-qualified data strobe;
the probe reads this RAM with `/M2SEL` high on a separate sampling strobe.
The bytes in the probe's sample registers come from the marker scan.
They cannot identify the failed instruction fetch.

The routed dev17 checkpoint contains no integrated logic analyzer.
To distinguish a timeout on the installed card, bracket the helper's
keyboard poll with reads of the IIgs video counters and record them
with the slot tap. A bench simulation with two accepted reads held the
bus for 42 cycles when the third read returned a wrong byte, 41 when
the probe rejected the next address, and 126 when the core stopped
issuing requests. The hardware counter measures the poll overhead too.
See [Apple IIgs Technical Note 39](https://apple2.gs/technotes/tn-iigs-039/)
for the horizontal and vertical counts.

On the ROM 01, `CPUTIME` bracketed the keyboard read with video-counter
reads. Ordinary polls took 11 cycles. The following times come from the
physical IIgs. The surrounding vertical and horizontal timestamps confirm
that each interval includes every scanline it crossed.

| Run | Accepted reads | Probe status | Poll cycles | Cycles added by CPU test |
| --- | ---: | --- | ---: | ---: |
| 1 | 2 | `$47180502` | 53 | 42 |
| 2 | 4 | `$47180504` | 57 | 46 |
| 3 | 1 | `$47180501` | 51 | 40 |
| 4 | 2 | `$47180502` | 53 | 42 |

In the last run, a separate poll immediately before the CPU test took
37 cycles, consistent with the preliminary 24-byte marker read adding
26 cycles. All four CPU tests stopped early, before the store. A simulated
timeout took 125–128 owned cycles at these read counts. In a clock-phase
sweep, after two accepted reads, a bad byte or a lost valid signal during
the third read took 42–43 cycles. Rejecting the next request before the
physical read took 41. With one accepted read, the machine took 40
cycles and the simulated read check took 39. Allowing a one-cycle
offset between the model and the machine also fits the rejected-request
times across all four runs. The timing rules out the watchdog and
leaves both early exits open.

The marker scans and all 124 independent one-byte DMA reads of the same
RAM region matched. The marker scan checks the same address, R/W,
`/M2SEL` and data at the same sampling strobe as a core read. The
one-byte reads also exercise the transition from the parked address to
RAM and back. This makes a frequent RAM sampling fault less likely.
The core's next request and whether `cpu_valid` holds through its
acknowledgment remain the first signals to capture. The accepted-read
counts place the stops before expected reads 3, 5, 2 and 3, respectively.
The recorder cannot identify the actual next request.
The ghost-write and write-mismatch counters stayed at zero. After Space,
the helper printed `DMA CANCELLED` and returned to BASIC. To identify the
exact fault in a future capture, latch the state and failure reason,
requested address, R/W, VPA, VDA, active and write data, plus the sampled
address, expected and sampled bytes, sampled R/W, `/M2SEL` and
`cpu_valid` when error 7 occurs.

#### Dev17 repeat with the 3 ps route

On 2026-12-10 the same ROM 01 and B1 repeated the four timed tests after
the operator installed the 3 ps image. Both routes report dev17 over
UART. The 371-byte `CPUTIME` helper, Normal speed, DMA bank zero, and
UART command matched the 41 ps test above.

| Run | Accepted physical reads | Probe status | Poll cycles | Cycles above the 11-cycle baseline |
| --- | ---: | --- | ---: | ---: |
| 1 | 5 | `$47180505` | 60 | 49 |
| 2 | 0 | `$47180500` | 47 | 36 |
| 3 | 5 | `$47180505` | 60 | 49 |
| 4 | 4 | `$47180504` | 58 | 47 |

The slot recorder captured 2,107 ordinary 11-cycle polls and one extended
poll per attempt. The surrounding vertical and horizontal counts confirm
all four intervals. At four accepted reads, the 41 ps route added 46 cycles
and the 3 ps route added 47. Simulated watchdog stops at zero, four and five
accepted reads took 124, 128 and 129 cycles, respectively.

All four 24-byte marker scans and all 124 standalone byte reads matched.
Every attempt returned error 7 with the write-attempt bit clear and DMA
disarmed. The ghost-write and write-mismatch counters stayed at zero.
After Space the screen showed `DMA CANCELLED` and the BASIC prompt.

Both routes reproduce the early stop. Run 2 reached it before the probe
acknowledged any physical RAM byte to the core. The first opcode should
come from `$00/22FC` after the probe supplies the reset vector locally.
Capturing that first request and its read check would distinguish an
unexpected request from a failed sample or loss of `cpu_valid`.

#### Dev17 failure capture with the 77 ps route

On 2026-12-10 the ROM 01 and B1 repeated the four `CPUTIME` attempts at
Normal speed in bank zero. Before each CPU command, the host read sample
slots 24–31. After each handback it read the status, failing request and all
eight slots again. This distinguishes a fresh sample from a slot left by an
earlier transfer.

| Run | Accepted reads | Status | Failing request | Sample slot and word | Added poll cycles |
| --- | ---: | --- | --- | --- | ---: |
| 1 | 5 | `$5F980505` | `$0B002301` | 29, `$300` | 49 |
| 2 | 0 | `$5F980500` | `$0F0022FC` | 24, `$318` | 36 |
| 3 | 5 | `$5F980505` | `$0B002301` | 29, `$300` | 49 |
| 4 | 0 | `$5F980500` | `$0F0022FC` | 24, `$318` | 37 |

All four stops took the read-check branch with `cpu_valid=1` and
`sampled_q=0`. The requests match the expected instruction sequence.
Slot 24 changed from `$1AD` to `$318` on the first opcode fetch (`CLC`,
`$18`). Slot 29 changed from `$12C` to `$300` on the bank operand
(`$00`) of `LDA.l $00230B`. Both capture words have `sample_ok=1` and
`/M2SEL=1`. All 124 standalone reads and four 24-byte marker scans
matched. The four CPU commands disarmed before any store. The IIgs
returned to BASIC after Space.

The B1 pad simulation reproduced both sets of failure registers with the
capture RTL unchanged. The bench swept only the PHI0 high time of the
selected CPU read, from 452 to 494 ns in 2 ns steps. At 480 ns both
addresses gave the same reason, flags, request and sample word as the
card. At the failing fabric edge, `data_tick` and `phi0_fell` were both
high. The probe wrote the correct sample and scheduled `sampled_q <= 1`,
but the completion check saw the previous zero. At 490 ns both runs
completed all 13 reads and the store. The card did not record the two
strobes themselves, so the exact hardware edge spacing remains unmeasured.

#### Dev18 CPU read completion

When the data strobe and PHI0 fall reach the probe on the same fabric
clock, `CPU_READ` checks the current address, R/W, `/M2SEL` and data.
When the strobe arrives earlier, it uses the saved result. Both paths
require `cpu_valid` at completion.

The B1 pad simulation swept the PHI0 high time from 452 to 494 ns in
2 ns steps on the first opcode fetch (`$0022FC`) and the sixth read
(`$002301`). At 480 ns both reads sampled on the completion edge. At
490 ns both sampled earlier. All four runs completed 13 reads and one
verified store, changing `$00230B` from `$5A` to `$A5`. Reads with
no sample by completion still stopped with reason 3. Seven runs with
a corrupted opcode also stopped before the store, including three
that sampled on the completion edge.

The first dev18 build used fresh synthesis and the 77 ps capture
checkpoint for incremental placement and routing. At nominal constraints,
794 endpoints missed setup. Worst setup slack was −0.522 ns on the vTW
core data input to decimal-result path. Worst hold slack was +0.029 ns.
The build stopped before firmware packaging.

The ROM 01 and B1 then ran dev18 with the +24 ps setup, +60 ps hold
bitstream. At the ProDOS BASIC prompt, the operator loaded the same
371-byte `CPUTIME` helper and called it four times. Each call selected
Normal speed and DMA bank zero. Before each vTW attempt, all 31
standalone byte reads and the full 24-byte marker matched.

All four attempts completed 13 physical reads. Each bus trace showed
one `W 230B A5` during the keyboard poll. The probe returned
`$6018050D` with the other 23 bytes intact. The IIgs independently
printed `DMA OK` four times and returned to BASIC. The card reported
`armed=0`, zero ghost writes and zero write mismatches after handback.

| Run | Poll containing the store (IIgs cycles) | Cycles above the 11-cycle baseline |
| --- | ---: | ---: |
| 1 | 101 | 90 |
| 2 | 102 | 91 |
| 3 | 100 | 89 |
| 4 | 101 | 90 |

The horizontal and vertical raster reads bracketed the store in all
four traces. All 2,837 ordinary polls took 11 cycles. These counts
measure the stall the IIgs saw during this bounded test at Normal speed.

On the same ROM 01 and dev18 B1, all four Fast-speed tests also passed.
`CPUFAST` differs from `CPUTIME` by three bytes. It sets bit 7 of
`$C036` and checks that bit before publishing the marker in bank zero.
Each vTW command accepted 13 physical reads, stored `$A5` at
`$00/230B`, verified the other 23 bytes and returned `$6018050D`.
All 31 standalone byte reads preceding each completed command matched.
The IIgs printed four new `DMA OK` lines and returned to BASIC. The
card reported `armed=0`.

| Fast run | Poll containing the store (raster cycles) | Cycles above the usual 7-cycle poll |
| --- | ---: | ---: |
| 1 | 96 | 89 |
| 2 | 97 | 90 |
| 3 | 98 | 91 |
| 4 | 99 | 92 |

Each trace contains one `W 230B A5` between the timed keyboard read and
the next horizontal counter read. The surrounding vertical reads confirm
all four intervals. Of 4,997 ordinary Fast polls, 4,942 took seven
raster cycles and 55 took six.

The raw PHI0 ringing counter rose from 0 to 7 during the control-read
intervals. Three preliminary read sequences stopped before issuing a
vTW command. The bench rechecked the counters with DMA disarmed before
resuming. Immediately before and after the four vTW commands, the ring
counts were 0/0, 1/1, 6/6 and 7/7. Filtered short edges, extra data
strobes, ghost writes and write mismatches stayed at zero. The missing
strobe and read-mismatch counters had already saturated before testing.

### Banked vTW test after dev18

The next B1 diagnostic runs a RAM program in banks `$00` and `$01`.
The installed dev18 image supports the single-bank CPU test. Check bit
7 of `0x40000320` before using the banked command on a later image.

At the BASIC prompt use `BRUN /RAM32/BANKCPU` for Normal or
`BRUN /RAM32/BANKFAST` for Fast. When the helper is polling, issue
`dma gs bankcpu` over UART. The motherboard saves both 24-byte windows,
selects DMA bank zero, and inhibits HGR page 1 and SHR shadow writes
while the test uses fast RAM. It restores both windows, the shadow
register, speed and the caller's DMA bank on exit. On success it prints
`DMA OK` and returns to BASIC. Space cancels a waiting helper.

The vTW 65816 enters native mode, reads `$3C` from `$01/230B`, stores
`$C3` there and executes `JML $0122FC`. The routine in bank one loads
the result and stores `$A5` at `$00/230C`. This program takes 28 physical
CPU reads, six writes to `$C037` and two RAM stores in the pad simulation.
The FPGA checks the physical bank tag at `$22FB` after each selector
write. The motherboard checks every byte in both test windows. A live
ROM 01 with a B1 passed at Normal and Fast on 2026-12-11 using
`F1.4.0dev19` (setup WNS −25 ps). Each run reported `$6018061C`
(28 CPU reads). The FPGA read back `$A5` at `$00/230C`. The native
helper checked `$C3` at `$01/230B` and both windows' guard bytes,
printed `DMA OK` and returned to BASIC. The probe disarmed after
each run. Ghost writes and write mismatches stayed at zero. The
read-mismatch and missing-strobe counters were saturated before either
test. Connector timing measurements are still pending.

The UART command can run other RAM programs inside the same windows.
The FPGA bounds all CPU reads to `$22FC–230F` in banks zero and one.
It allows an aux data store only at `$01/230B`. To complete, the core
must have stored in aux RAM and fetched an opcode from bank one before
storing `$A5` at `$00/230C`. A disallowed request leaves its address
in the capture register. With grant held, the probe returns the selector
to zero and checks its tag. On loss of grant, it releases the pads and
leaves recovery to the motherboard helper.

### Dev19 cache-off boot on B1

`GSBOOT` starts a new boot from BASIC on a confirmed IIgs. Save work
before running it. Boot code uses the motherboard's RAM and peripherals.
This bench mode expects Appletini to be the only DMA master.

1. Make `GSBOOT#062000` from `software/gs_dma_probe/gsboot.a65`
   with `python scripts/test_gs_dma_probe.py`. Put it on the RAM disk
   as a ProDOS BIN named `GSBOOT` with load address `$2000`. On the
   test B1 an Open-Apple + Control + Reset emptied RAM32. Check the
   directory after a reset and put the file back if needed.
2. With the desired SmartPort boot disk mounted and slot 7 external,
   enter `BRUN /RAM32/GSBOOT` at BASIC. The native CPU masks IRQ,
   selects Normal speed, sets the startup memory switches and enters
   a loop in auxiliary RAM. Use the helper built for the installed FPGA.
   Dev19 uses a 16-byte loop. The Sound GLU revision uses 32 bytes and
   a different pair of slow reads. The BASIC prompt disappears.
3. Issue `dma gs boot start` over UART. Use `dma gs boot status` to
   read the last opcode address and completed physical transfer count.
   The expected first opcode on ROM 01 is `$00/FA62`. Look for slot 7,
   then the ProDOS boot block at `$00/0801`. On the ROM 01 bench,
   startup returned to a BASIC prompt with no new disk reads. Uppercase
   `PR#7` at that prompt started the disk boot with the vTW still running.
4. To end the session, issue `dma gs boot stop`. Check for state 0,
   `run=0` and DMA disarmed. Use the motherboard Reset chord to
   restart the native system. A board reset or lost grant also stops
   the boot master.

The FPGA serves mapped RAM and system ROM locally. The motherboard
handles external slot cycles, I/O, slow language-card RAM and the
shared RAM described below. For an Appletini slot read the master takes the selected card
reply internally while its slave data driver stays off. The vTW FIFO
carries VPB with each request. When I/O and language-card mapping is
enabled, vector pulls read the local copy of bank `$FF`. The native
CPU waits on a slow RAM read during takeover. IRQ and NMI feed the vTW
core during boot.

The native loop selects `$E0` through `$E0/C037` and performs two
recognizable slow reads. The FPGA can select any DMA bank without a
handback when the current physical bank maps `$C037`. Banks `$E0` and
`$E1` always map it. Banks `$00` and `$01` map it when `$C035` bit 6
is clear. The same rule applies before a SmartPort burst. From any
other mapping, the FPGA returns the bus to the native loop for a bank
change. A selector write in flat or expansion RAM would overwrite data.
The grant limits still apply. The FPGA keeps the guest driver's
DMA-bank byte separate. Guest accesses to `$01/BFE0–BFFF` and its
auxiliary aliases use Appletini RAM. The native loop at the same
addresses in motherboard RAM stays intact.

The boot control/status register is at `0x40000330`. The start word is
`0x47531901` and the stop word is `0x47531900`. The start also requires
the keyed GS probe arm, a confirmed B1/IIgs and an idle diagnostic
port. Bits 31–24 read `$19`, 23–16 give the current DMA bank and 15–8
give the guest DMA bank. Bits 7–5 give the error (0 none, 1 native
loop timeout, 2 no grant, 3 read mismatch, 4 reset or revocation).
Bits 4–1 give the state and bit 0 reports the running vTW core.
Read `0x40000334` for the last opcode fetch the GS controller saw and
`0x40000338` for completed guest transfers through that controller.
Local CPU hits and delegated SmartPort bytes do not count. These
registers retain their observations after a UART stop.

On dev66 or later, run `xsdb scripts/measure_gs_speed.tcl` during a
steady workload. It reads the running card over JTAG for two seconds.
An optional argument sets the interval in milliseconds (250 to 20000).
The script divides the change in `0x4000035C` modulo 2^32 by elapsed
microseconds to give effective MHz. It also reports physical transfers
for the same interval. A wrap takes at least 32 seconds at 133.33 MHz.

The counter follows the 65816 core by one fabric clock. It includes
cache hits and internal cycles and excludes stalls and time spent
waiting in `WAI` or `STP`. It holds after a stop and clears on reset
or a new takeover.

The simulation runs separate motherboard and vTW 65816 cores. The
motherboard executes the assembled `GSBOOT` helper. With the supplied
ROM 01 the vTW fetched 15,000 opcodes, starting at `$00/FA62` and
ending at `$FF/B670` in the clock/PRAM code. In a separate test, a
small reset ROM exercises guest IRQ and NMI, cross-bank RAM, the
language card, video shadowing and slot ROM selection. The production
slot-7 firmware then reads all 512 bytes of the ProDOS 2.4.3 boot
block through modeled SmartPort registers and starts it at `$00/0801`.
The simulation holds the native CPU's NMI input inactive. Connector
timing and native NMI during handback still need board testing.

On the ROM 01 B1 with the −25 ps dev19 image, `PR#7` booted ProDOS
2.4.3 into Bitsy Bye. Selecting `BASIC.SYSTEM` loaded ProDOS BASIC
1.7, which printed `42` for `PRINT 19+23`. SmartPort reads went
from 92 to 174 and writes stayed at zero. UART stop returned
`state=0 run=0 err=0` and `armed=0` after 40,830,656 physical
transfers. The bus counters matched their pre-boot values.

On the same B1 the cache-off vTW stopped during System 6.0.4 startup
from `System 6_0_4 and Free Games.hdv`. The first takeover after a
media change timed out waiting for the native helper (`err=1`, zero
transfers). After Control + Reset, the helper's 79 bytes still matched
at `$2000`. With the image already mounted, `CALL 8192` restarted the
helper and takeover succeeded. From the vTW BASIC prompt, `PR#7`
started the disk boot. SmartPort completed 41 reads (261 to 302) and
zero writes. The graphics page showed the System 6.0.4 Welcome screen.
The text page showed `Unclaimed Sound Interrupt 08FF`.

The vTW continued fetching ROM instructions after the message. A passive
trace taken with the message on screen contained a write of `$E0` to
`$C03E` and two reads of `$80` from `$C03D`. The trace starts after
the error, so the first interrupt source is still unknown. UART stop
gave `state=0 run=0 err=0`, 25,839,166 physical transfers and
`armed=0`. Ghost writes and write mismatches stayed at zero. With
the same image still mounted, Open-Apple + Control + Reset booted the
motherboard 65816 into Finder.

#### ROM 01 Sound GLU capture on dev19

The motherboard 65816 also reached Finder after `PR#7` from the
System 6.0.4 disk's own `BASIC.SYSTEM`. USB0 recorded 10,728 complete
ROM sound polls around that boot. In each poll the ROM read `$C3`
from `$C03D` twice and stored `$C3` at `$E1/00CC`. The tap paused
six times on repeated bus addresses during the native recording.

On the next cache-off vTW takeover the error appeared before `PR#7`.
The trace from takeover through the first failing poll has no gaps or
slot-7 accesses. ROM 01 wrote 32 copies of `$01` to `$C03D` after
selecting the oscillator controls at `$A0` with auto-increment on.
It then wrote `$05` to `$C03C` and `$E0` to `$C03E` before reading
`$E1/C03D` 35 times. A separate native BASIC helper repeated those
35 reads at Normal speed and checked the pointer and the poll result.
It preserved the native oscillator settings. Both read sequences fit
entirely in their respective captures.

| Observation | Native helper | Cache-off vTW running ROM 01 |
| --- | --- | --- |
| 35 reads from the data port | `$C3` on all 35 | `$C3`, `$FF`, then 33 copies of `$00` |
| Low pointer at the following check | `$E0` | `$22` |
| Two reads after selecting `$E0` again | `$C3, $C3` | `$00, $01` |

The native helper printed `A0E0C3` (pointer high, pointer low, final
data byte). On the vTW, ROM stored `$01` at `$E1/00CC` and fetched
`5C F4 3F FF` at `$E1/002C`. This jumps to the default sound handler
at `$FF/3FF4`, which reports `08FF`. The guest's low pointer readback
already differed before that dispatch. The capture leaves open when
the pointer changed and which accesses the GLU itself accepted. UART
stop returned `state=0 run=0 err=0` after 4,335,681 transfers, with
`armed=0`.

Two later recordings measured the pointer on the motherboard CPU after
the vTW wrote it. The native loop read the pointer at each bank handoff.
These reads leave the DOC data port alone. In the first recording the
slot showed a write of `$05` to `$C03C`. The motherboard then read
`$3F` from control, with auto-increment still set. The next slot write
put `$E0` on `$C03E`. Before the first data read the motherboard read
`$A0` twice from the pointer. The first and second vTW data reads
advanced it to `$A1` and `$A2`. In the second recording the native
loop cleared the Fast bit at each handoff. The pointer read `$66`
immediately after the `$E0` write, then `$67` and `$68`.
Both capture windows are continuous. This puts a wrong control or
pointer value before the data reads. The slot trace cannot measure
the data setup and hold times at the Sound GLU.

### IIgs acceleration RAM and video on B1

In the boot menu, open **Acceleration**, turn on **Accelerate the Apple
IIgs** and choose **Fast RAM**. The choice applies when the guest starts.
The menu locks both RAM settings while a guest runs.

| Fast RAM | Banks the guest uses | Where the data lives |
| --- | --- | --- |
| Appletini 8 MB (default) | `$00–7F` | FPGA RAM for `$00–01`, Appletini PSRAM above it |
| Appletini 14 MB | `$00–DE` | Same layout, with bank `$DF` reserved |

Both Appletini choices replace the GS fast RAM. The sizes include the
first two banks. The 65816 has a 16 MiB address space. Slow RAM starts
at `$E0` and the high banks also contain ROM. In 14 MB mode the guest
sees three changed operands when executing the ROM 01 or ROM 03 sizing
routine. Like KEGS, we cap fast RAM at 223 banks. ROM 01 can reject
a full-bank allocation if the free block ends at `$E0/0000`. Bank
`$DF` stays local but outside the ROM's memory map. Data reads,
including checksum reads, still see the original ROM bytes.

**Mirror video RAM to motherboard** starts on. Leave it on for a monitor
on the IIgs. The guest sends screen writes to the motherboard and
Appletini captures them for its display. With the box clear, Appletini
updates its own video memory and display directly. The motherboard
screen can show old data. Video register writes still reach the IIgs.

The local video copy covers both text pages and `$2000–9FFF` in both
slow banks, including SHR controls and palettes. Fast writes follow
the shadow switches. A direct slow-bank video read of a byte the guest has
yet to write reads the motherboard. The guest keeps separate fast
and slow values when it inhibits shadowing.

The FPGA clears both low fast banks at takeover. Appletini SmartPort
can transfer blocks to and from local RAM. A separate physical DMA
card cannot see this RAM. Leave acceleration off to share motherboard
RAM with a physical DMA card. Save work to disk before restarting.

Profiles store `vtw.iigs.local_ram` (8 or 14) and `vtw.iigs.video_mirror`
(ON or OFF). A missing, zero or invalid size selects 8 MB. Mirroring
defaults to ON and keeps its own saved value across RAM size changes.
The boot register at word offset `$08` reports support in bit 5.
Bit 0 enables acceleration. Bits 4–3 read 1 for 8 MB and 2 for 14 MB.
Writes of 0 and 3 select 8 MB. Bit 6 requests private video.
Hardware samples the settings at takeover.

### GS accelerator on B1

Turn on **Accelerate the Apple IIgs** in the Appletini boot menu and
leave the menu with the boot disk mounted. A saved setting also applies
at the next cold boot. The native slot ROM redirects the final handoff
to a small program at `$CB00` after the B1 has identified the GS.
It copies the startup code to fast auxiliary RAM, restores the initial
bank mapping and invalidates the warm reset vector checksum. The FPGA
takes the bus after observing the native helper. The slot ROM uses the
documented power-up byte for a disk reboot. [Apple IIgs Technical Note 49](https://apple2.gs/technotes/tn-iigs-049/)

The //e and IIgs share the 65816 and its tagged CPU cache. The IIgs
serves low RAM from the FPGA and expansion RAM from Appletini PSRAM.
At each takeover the FPGA reads the installed ROM through the slot before
it starts the guest. It copies banks `$FE–FF` to the same addresses in
Appletini PSRAM. If the ROM revision byte at `$FF/FB59` is 3, it also
copies `$FC–FD`. This uses 128 KiB on ROM 01 and 256 KiB on ROM 03,
above the 14 MB guest range. The firmware contains no motherboard ROM.

After the ROM copy, the loader copies 28 KiB of slow RAM to the same
addresses in PSRAM. It reads `$0000–03FF`, `$0C00–1FFF` and `$A000–BFFF`
in both `$E0` and `$E1`. These ranges exclude text, graphics, I/O and
the language card. If `$C029` bit 0 is clear at the end of the ROM copy,
the loader cannot distinguish the two banks, so it leaves both on
the motherboard for this session.

The guest uses the two 8-byte CPU lines for this RAM. Each access
selects the physical bank before lookup or queuing a store. This
accounts for ALTZP, RAMRD, RAMWRT and the bank latch. The logical CPU
cache does not allocate these aliases. The controller uses the same
PSRAM addresses for paced accesses. Native handbacks keep the copy.
Stores stay private until the next takeover discards the copy.
Offset `$15FF` in both banks keeps the existing physical access and
the guest's separate RAM-valid bit in auxiliary memory. SmartPort
still uses the CPU loop for buffers in slow RAM. A physical DMA card
cannot see the private copy.

The loader selects a bank through `$C037` after the native helper restores
`$E0`. It reads eight consecutive bytes, parks on `$BFD2` and writes one
PSRAM line. It yields at bank boundaries and before the grant expires.
Status states 11 and 12 mean copy read and PSRAM wait. The loader
expects `/M2SEL` high for ROM and low for slow RAM. A wrong select,
missing sample, wrong address or write ends the copy with error 3.
Stop, reset and grant loss cannot start a partial image.
The guest starts after the final PSRAM write completes and the native
helper restores `$E0`. The boot trace and guest counters exclude the copy.

Both the CPU and controller check the current mapping on every ROM
read. The CPU tags each cached byte with its logical bank and ROMBANK
selection. The controller tags its 2 KiB cache and last eight-byte line
with the physical ROM address. A miss reads PSRAM without changing the
DMA bank or writing back dirty expansion RAM. Reset and takeover clear
the tags. Bus handbacks keep them.

At Max the CPU may consume the first address byte with a cached opcode.
RAM fills supply all four bytes. ROM fills supply just one, so the
opcode probe checks the next byte's valid bit too. If the opcode ends
a four-byte word, the next word needs its own tag hit. RAM must match
the current generation. ROM must match the bank, ROMBANK selection
and first byte's valid bit. The CPU checks the saved word address on
use and discards the byte on a flush or a conflicting write.
The CPU skips cross-word folds across pages and in the `$C07x` alias.
An alias at `$CFFE` fetches `$CFFF` separately to
preserve the slot release. The same offsets in fixed ROM have no slot
side effect. Paced operation and disk timing keep both reads separate.

- Direct reads use the installed banks only. In 14 MB mode the CPU skips
  fills on the two sizing pages. The controller adjusts instruction
  operands after lookup and keeps the original bytes for data reads.
- Banks 00/01 map I/O and the language card unless SHADOW bit 6 selects
  flat RAM. SPEED bit 4 extends that mapping to installed expansion
  banks. E0/E1 keep their I/O and language-card windows in either mode.
- In those windows, ROM reads at $D000–FFFF and vector pulls use the
  bank FF copy. The language-card switches and $C068 still select RAM
  and control writes behind ROM. Reads at $C071–C07F use the ROM copy.
  On ROM 01, $C028 toggles ROMBANK and $C068 bit 1 sets it. This bit
  clears address bit 14 on the aliases. ROM 03 keeps the normal address.
- Internal $C100–C7FF reads follow INTCXROM, the slot mask at $C02D
  and the separate slot 3 switch. Internal C3 can claim $C800–CFFE.
  The first claim and the $CFFF release reach the controller even
  when the byte is in the CPU cache. With INTCXROM on, the entire
  $C800–CFFF window reads ROM. External slots and unclaimed expansion
  space still use the bus.

Run `python scripts/test_gs_dma_probe.py` for the two-CPU ROM map checks,
including indexed reads at $00/F800, both language-card banks, writes
through ROM, flat RAM, all-bank mapping and external slot re-selection.

The controller requests handback after 128 PHI0 cycles except during
[disk activity](#b1-iigs-525-inch-disk-timing). The native helper writes `$E0` to
`$C037` and reads `$BFD4` and `$BFD5`. The FPGA watches the reads to
request the bus again. The IIgs can hide the write from the slot.

When the current and requested banks both map motherboard I/O, the
controller keeps the current bank for `$C000–C06F`. Flat RAM, vector
pulls, the private DMA bank, native Sound GLU writes and slot accesses
retain their own rules.

In private video mode the IIgs uses the AUX half of the //e video
mirror for its two 32 KiB graphics banks. Only one host can run at a
time. The IIgs holds the //e scanner in reset while it owns the RAM,
including during native handbacks and SmartPort DMA. It clears all
65,536 entries before the guest starts. Each byte uses the //e dirty
bit to record whether the IIgs wrote it. Until then a read goes to the
motherboard. On release the scanner clears both //e dirty maps before
accepting a new write.

The shared mirror uses 36 RAMB36E1 blocks. The GS controller uses one
more each for text, the ROM cache, the boot trace and L2 data, plus
one RAMB18E1 for L2 tags. Run
`vivado -mode batch -source scripts/test_gs_cache_resources.tcl` and
`vivado -mode batch -source scripts/test_vtw_video_resources.tcl`
when changing the memory ports.

On a physical read, the GS controller captures the slot reply, motherboard
byte, slot select and address/R/W check together on `data_tick`. If the
tick comes before PHI0 falls, the controller returns the byte on the fall.
If both occur on the same fabric edge, it parks the bus on that edge and
returns the byte one fabric clock later. The CPU and cache use the same
registered sample. `tb_gs_boot_read_reply` checks both phases with the
reply changing at the sampling edge.

`vtw status` reports the GS run state, error, last fetch and physical
transfer count. `dma gs boot stop` releases the bus. Use a motherboard
reset to leave the native helper. The UART bench start still requires
the matching `GSBOOT` BIN. The old 16-entry vTW instruction and I/O
history buffers are disabled in this card build. Use the USB0 physical
bus capture to check the Sound GLU sequence on the real machine.

#### Sound GLU write handoff

The revised boot master handles writes to mapped `$C03C–C03F` through
the motherboard CPU. It writes the data byte at `$01/BFF3` and then
the command byte at `$01/BFEC` before releasing DMA. The native
helper accepts commands 1 through 4, writes that byte to the selected
register in bank `$E0`, and clears the command. The master checks the
address and data of the native write and waits for the helper's next
`$E0/BFD4,BFD5` read pair. It completes the guest store when it
regains the bus. A missing write times out with error 1. A wrong or
duplicate observed write stops with error 5. Neither path retries.
After a stop or loss of grant, a command already in native RAM can
still execute once as the motherboard resumes. Restart the helper
from BASIC before a new bench session.

The 32-byte helper runs at `$01/BFE0–BFFF` in native memory.
The guest uses its own copy of auxiliary RAM at these addresses.
Reads of the Sound GLU still use DMA. Flat low-bank RAM and expansion
RAM at the same offsets use the usual memory path. The earlier helper
polls `$E0/BFD0,BFD1`, so mixing the two revisions times out before
the FPGA takes the bus.

The two-core simulation drove all four registers through the native
helper. Seven guest stores produced seven physical writes, including
two identical data writes with auto-increment on. With auto-increment
off, the model held the low pointer at `$E0` for 35 data reads. The
test also injected a wrong write sample and a missing write sample.
Each stopped the guest without a second physical write. The model
checks register access order and pointer behavior. The System 6.0.4
Finder boot on a ROM 01 B1 remains the hardware acceptance test.

### IIgs boot trace

Each accepted GS vTW start clears the count. The recorder keeps up to
512 completed bus requests at the boot controller. It ignores internal
cycles and ROM hits inside the CPU island. It includes controller cache
hits. Stop, grant loss and Apple RESET preserve the rows until another
guest start or FPGA reset. A request that failed before ACK has no row.

The recorder starts in rolling mode. The first native COP or BRK vector read
(`$00/FFE4` or `$00/FFE6`) or opcode fetch in banks `$02–DF` marks one
row. After 31 more requests the recorder freezes. A full capture then
has 480 requests before the trigger. An early trigger gives fewer.
If the guest stops before a trigger, read the last 512 requests or as
many as it completed. Code in expansion RAM can be valid after startup.

Dev50 also keeps the first completed data read and write at `$00/C068`
in a separate register. It ignores the earlier `$E1/C068` read. Later
writes, including the ROM's restore, leave the first write intact. This
works through ring wrap and while skipping requests before a fixed
window. Both records stop at the end of the capture and clear together
on the next guest start.

`:dma gs boot status` and each trace page show a line such as
`GS boot=1 00/C068 R=0D W=0C`. A missing byte shows as `--`. The boot
number counts accepted guest starts modulo 256 since FPGA reset.
These bytes show what the CPU received and sent. They cannot prove
that the motherboard latched the write.

Use `:dma gs boot skip 0` on CPU0 UART to capture the first 512 requests
as on dev48. Substitute a decimal count up to 16777215 to skip requests.
Use `:dma gs boot trigger` to restore automatic capture. Each setting
takes effect at the next guest start and persists until changed or FPGA
reset. The header describes the current capture. It shows `fixed`,
`rolling` or `triggered` and the offset of the oldest row modulo 2²⁴ in
`skip`. UART refuses to read a rolling trace while the guest runs. A
trigger freezes only the recorder. The CPU keeps running.

Error 3 leaves the failed request in a separate register, even after the
trace fills. Save the `:dma gs boot status` output with the trace. The
Python reader prints the failing address, direction, path and reason
when it reads the first page. A late failure can follow a much earlier
wrong read. Other stop codes do not set this register.

When the guest stops or the recorder finishes a capture,
run `:dma gs boot trace 0` over CPU0 UART. Use decimal offsets 32, 64
and so on for later pages.
Row zero always gives the oldest request. Each line gives the decimal
index and a 64-bit hex word, high half first.
The command only sets the RAM read index. It neither arms DMA nor
restarts the guest.

To collect all pages and compare the first differing bus request, use
the CPU0 port in place of COM3. Use a matching ROM and RAM mode.

```powershell
python scripts/gs_boot_trace.py --port COM3 --save board.trace --reference build/gs_dma_probe/boot.trace
```

Generate the local reference with
`python scripts/test_gs_dma_probe.py --boot-only --phi975 --rom01 <chip-dump> --rom-opcodes 15000 --trace`.
This uses a private 128 KiB ROM 01 dump in FF then FE order and motherboard
RAM. For a later window add `--trace-skip 512` with the same count as
the board. Keep the skip count with saved files. The reader rejects a
boot change during download. On dev50, `--save` prefixes the words with
one `# GS boot=...` line. Use `--input board.trace` to review either this
format or an older file containing only words. Keep dumps and traces local.

| Bits | Meaning |
|---|---|
| 31–8, 7–0 | Guest address and byte returned to the CPU or sent by it. |
| 39–32 | DMA bank tracked by the controller. For a local hit this is the parked bank. |
| 40, 41, 42, 43 | Read, VDA, VPA, vector pull inactive. VPA and VDA together mark an opcode fetch. |
| 44 | The physical transfer counter advanced for this request. |
| 47–45 | Sampled R/W, M2B0 and /M2SEL. The reader hides these on local completions. |
| 55–48 | Last byte sampled on a write at address `$C037`. The connector does not report the full bank latched by the IIgs. |
| 57–56 | Sampled /NMI and /IRQ at completion. |
| 58 | First trigger. The Python reader prints `TRIGGER` on this row. |

The comparison uses bits 43–40 and 31–0. Check the bank, physical
transfer flag and pins separately since a yield can change them. A D3
difference on a `$C022` or `$C033` read warrants a native latch check.

Check the initial speed register before attributing a mismatch to DMA.
The ROM 01 model returns `$00` at `$C036` on row 53. On the physical
ROM 01, ROMPEEK read `$0C` after applying the same `AND #$6F` as GSBOOT.
If row 53 reads `$0C`, expect a push of `$0C` to `$01F6` at row 55 and
a write of `$8C` to `$C036` at row 61. Keep the raw values for comparison.

The ROM 01 motherboard model reaches `$FF/A134` at row 231. It pushes `$A1`
and `$36` at rows 234–235 and pulls `$36` and `$A1` at rows 246–247.

### Probe registers

Words `0xC9`, `0xCA` and `0xCB` left the source with the probe. Bits 7:5
of the `0xC8` read word now read zero.

| Word index | Address | Access | Fields |
| --- | --- | --- | --- |
| `0xC8` | `0x40000320` | Write | Bits 31:16 must be `0x65D3`. Bit 0 arms or disarms. A set bit takes effect only while the FPGA's own conditions hold. |
| `0xC8` | `0x40000320` | Read | Bit 0 armed. Bit 1 confirmed IIgs. Bit 2 valid B1. Bit 3 identity fault. Bit 4 probe allowed. Bit 5 scratch support. Bit 6 extended tests. Bit 7 banked CPU support. Bit 8 enables the IIgs reset commands. A confirmed B1 IIgs reads `0x1E6` at idle with reset support and `0xE6` on dev47. |
| `0xC9` | `0x40000324` | Write | For reads set bit 31 and clear bits 30:22. Bits 21:16 hold the count, 1 to 32. Bits 15:0 hold the first address. Exact diagnostic words are `0xED090340` scratch, `0xD11822F8` block, `0xD2090340` bank, `0xD31822F8` handoff, `0xD41822F8` CPU and `0xD51822F8` banked CPU. |
| `0xC9` | `0x40000324` | Read | Bit 31 busy. Bit 30 done. Bit 29 write attempted (RAM store in banked CPU mode). Bits 26:24 give the error code. 0 none, 1 denied, 2 no grant, 3 aborted, 4 bad request, 5 guard failed, 6 verification failed, 7 CPU stopped. Bits 21:16 count result bytes. Bits 10:8 give the mode from 0 (read) through 6 (banked CPU) in command order. Bits 7:0 count CPU reads. |
| `0xCA` | `0x40000328` | Write | Bits 4:0 select a sample. |
| `0xCA` | `0x40000328` | Read | Bits 7:0 byte. Bit 8 `/M2SEL`. Bit 9 M2B0. Bits 20:16 the selected index. |
| `0xCC` | `0x40000330` | Write | Boot Settings sends `0x47531902` to assert IIgs RESET and `0x47531903` to release it. |
| `0xCE` | `0x40000338` | Read | Completed guest transfers through the GS controller. |
| `0xCF` | `0x4000033C` | Read/write | Read signature `0x4754` in bits 31–16, frozen in bit 13, rolling mode in bit 12, Open Apple seen and pressed in bits 11 and 10, and count in bits 9–0. Write a physical row index. In rolling mode add the oldest offset to the logical row modulo 512. |
| `0xD1`, `0xD2` | `0x40000344`, `0x40000348` | Read | Low and high words of the selected boot trace row. |
| `0xD3` | `0x4000034C` | Read/write | Read the oldest offset in bits 23–0. Write bit 24 set for automatic capture or clear for a fixed skip in bits 23–0 on future starts. |
| `0xD4` | `0x40000350` | Read | Error 3. Bits 31–24 mark failure, early disk path, read, invalid at completion, missing tick, invalid at sample, address mismatch and R/W mismatch. Bits 23–0 give the guest address. The next guest start clears the register. |
| `0xD5` | `0x40000354` | Read | Guest start number in bits 31–24. Bits 17 and 16 mark the first valid write and read to `$00/C068`. Bits 15–8 hold the write byte and bits 7–0 hold the read byte. |
| `0xD6` | `0x40000358` | Read | Signature `0x4744` in bits 31–16. Bits 4–0 report external slot 6, timed disk access, 3.5-inch select, write and motor. |
| `0xD7` | `0x4000035C` | Read | Retired 65816 cycles since takeover, modulo 2^32. |

The 77 ps capture image adds three fields to the status word for CPU error
7. Bits 28:27 give the reason (1 watchdog, 2 disallowed request, 3 failed
read check). Bit 23 holds `cpu_valid`. Bit 22 holds `sampled_q` for reason
3. Word `0xCB` at `0x4000032C` holds the failing request, with active,
VDA, VPA and R/W in bits 27 down to 24 and the address in bits 23:0.
For CPU reads the probe writes slots 24–31 in rotation. Bit 9 there holds
`sample_ok` for the CPU sample. After a reason-3 stop with N accepted
reads, select slot `24 + (N mod 8)`. Read the capture before starting
another DMA command.

The Sound GLU revision retains the two-bit stop reason. It drops the
saved FIFO request, the two sampled flags and the rotating CPU read
capture used to diagnose dev17. Register `0x4000032C` and bits 23:22
of the status word read zero. Ordinary probe reads still return all
32 samples. USB0 can still record the actual slot bus for the Finder
comparison.

The GS video path captures M2B0 and replays video events in order. It requires confirmed GS identity and observed scanner phase.
The 704x232 output carries text colors, native SHR, and captured borders.
Source tests do not qualify the physical sampling, exact raster timing,
C029 bit-6 address behavior, or GS alternate language fonts. See the
[capture contract](README_IIGS_CAPTURE_PROTOCOL.md) and
[validation record](README_IIGS_VALIDATION.md) before using a GS test image.

## Card-control registers

Addresses below use the default `APPLE_DEBUG_BASE` of `0x40000000`.

| Word index | Address | Access | Fields |
| --- | --- | --- | --- |
| `0xB6` | `0x400002D8` | Read | Bits 7:0 hold the live `$C02D` mask with reserved bits clear. Bit 8 marks the mask valid. Bits 23:16 hold the profile's live C0n mask. Bits 31:24 hold its live Cn mask. Bits 15:9 read zero. |
| `0xB7` | `0x400002DC` | Read | Bit 0 reports a confirmed GS. Bit 1 reports the combined identity/slot-policy fault. Bits 31:2 read zero. |

The C0n and Cn masks report live host ownership for slots 1, 2, and
4–7. Ignore the masks until bit 8 is set. Outside active GS ownership,
`0xB6` reads zero.

Apple documents the slot map in the [IIgs Hardware Reference, chapter 8](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf).
See [IIgs Technical Note 68](https://apple2.gs/technotes/tn-iigs-068/) for
`/M2SEL`, M2B0, and IRQ behavior.
