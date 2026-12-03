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
DMA. RDY and `/NMI` remain released. The dedicated open-collector reset
path retains the boot hold and reset behavior. Only a supported legacy ROM
report can grant legacy host-memory rights. The PS cannot grant them.

The physical arbiter discards prohibited ownership tuples. The wrapper
checks buffered replies against the live physical policy and applies
reset, fault, and ONE//e isolation at the pad boundary. The private ONE//e
arbiter stays separate.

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
