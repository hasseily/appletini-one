# Apple IIgs safety profile

A3 and B1 reserve logical slot 7 for the boot menu and SmartPort. Either board
can occupy connector 1–7 on a II, II+, //e or IIgs. Start Appletini from
logical slot 7. On a IIgs set that slot to **Your Card**. Leave other physical cards
out of the logical windows reserved for Appletini. The motherboard supplies
M2B0 for native video in slot 3 on ROM 0/1 and slots 1–6 on ROM 3.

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

The GS policy blocks `/INH`, `/DMA`, address/RW drive, host-memory
replacement, RamWorks, vTW/TURBO, AD8088 host-memory access, and PS host-memory
DMA. The one exception is the read probe on a B1 board, described
below. RDY and `/NMI` remain released. The dedicated open-collector reset
path retains the boot hold and reset behavior. Only a supported legacy ROM
report can grant legacy host-memory rights. The PS cannot grant them.

The physical arbiter discards prohibited ownership tuples. The wrapper
checks buffered replies against the live physical policy and applies
reset, fault, and ONE//e isolation at the pad boundary. The private ONE//e
arbiter stays separate.

## B1 read probe

One master may take a physical IIgs bus: the read probe in
`hdl/apple/apple_gs_dma_probe.sv`. It exists to prove the B1 grant chain
and `/DMA` timing at the connector before any other IIgs master is built.
The [ROM 01 bench run](#rom-01-bench-run) checked reads over UART.
The timings below still come from simulation.

The probe takes the bus, reads 1 to 32 bytes at consecutive addresses and
gives the bus back. It drives `/DMA`, the address and R/W. R/W stays high.
It cannot drive data or `/INH`.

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

| Event, from PHI0 falling | Simulated | Limit |
| --- | --- | --- |
| `/DMA` driver on | 59 ns | 100 ns |
| First address on | 96 ns | 120 ns |
| Later address changes | 44 ns | 120 ns |
| `/DMA` and address released | 44 ns | 100 ns, and at least 10 ns |

The grant is blocked at least 30 ns before `/DMA` asserts. The first
address comes on about 32 ns after the `/DMA` line reads low; the
motherboard may take 30 ns to float its buffers. That margin is the one
to measure first.

### What the bank is

A slot master gives 16 address bits. The IIgs adds the bank from its DMA
bank register at `$C037`. The probe cannot set it. Set it from the IIgs
before a read. Its value after reset is not documented.

Apple's rules for the IIgs side:

- Run the IIgs at 1 MHz (`$C036` bit 7 clear) before a DMA to I/O, slot or
  video memory. At 2.8 MHz only RAM banks `$00-$7F` work.
- A DMA read of `$D000-$FFFF` in banks `$00`, `$01`, `$E0` or `$E1` returns
  ROM if `/DMA` falls while the CPU pulls an interrupt vector. Turn
  interrupts off for exact results there.
- A read in `$C000-$C0FF` acts on the soft switch it names. Read RAM first.

While the probe holds the bus the card does not answer as a slot card, so
a probe read of the card's own slot ROM or registers returns no data.

### UART commands

```
dma gs status
dma gs read <addr16> [count<=32]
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
10. Fit an A3 in the same IIgs. `dma gs read` must print `BLOCKED`, and
    `/DMA` and DIR_A must stay quiet.

Repeat on a ROM 01 and a ROM 3 machine.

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

### Probe registers

| Word index | Address | Access | Fields |
| --- | --- | --- | --- |
| `0xC8` | `0x40000320` | Write | Bits 31:16 must be `0x65D3`. Bit 0 arms or disarms. A set bit takes effect only while the FPGA's own conditions hold. |
| `0xC8` | `0x40000320` | Read | Bit 0 armed. Bit 1 confirmed IIgs. Bit 2 valid B1. Bit 3 identity fault. Bit 4 probe allowed. |
| `0xC9` | `0x40000324` | Write | Bit 31 starts a read. Bits 21:16 hold the count, 1 to 32. Bits 15:0 hold the first address. |
| `0xC9` | `0x40000324` | Read | Bit 31 busy. Bit 30 done. Bits 26:24 error: 0 none, 1 not allowed, 2 no grant, 3 aborted, 4 bad count. Bits 21:16 bytes read. |
| `0xCA` | `0x40000328` | Write | Bits 4:0 select a sample. |
| `0xCA` | `0x40000328` | Read | Bits 7:0 byte. Bit 8 `/M2SEL`. Bit 9 M2B0. Bits 20:16 the selected index. |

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
