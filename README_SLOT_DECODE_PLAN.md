# Slot placement and IIgs detection plan

Design for the common A3/B1 image on `a3b1`. The plan compares the slot RTL at `f379034` with the F1.3.11 compatibility reference.
The [A3/B1 validation record](README_IIGS_VALIDATION.md#a3b1-automatic-slot-selection)
lists results for the implementation and pending board tests.

## Decisions

We support the **original ONE (A3) only on the Apple //e**.
**ONE+ (B1)** supports the Apple II, II+, Europlus, //e and IIgs.

> [!WARNING]
> **Do not install ONE+ in physical slot 7 on an Apple II, II+ or Europlus.**
> Use physical slots **1–6** and leave slot 7 empty. Some motherboards
> route the 14 MHz clock to pin 24, where ONE+ drives DMA OUT. This can
> stop the computer from booting. The boot menu and SmartPort still use
> **logical slot 7**. [ONE+ hardware details](README_A3_B1.md)

1. **SmartPort is required in logical slot 7 on every supported host.** Keep the
   boot menu, SmartPort discovery signature, entry points and existing
   handoff behaviour there. Keep bit 7 required in both the PL and PS
   slot masks. Reserve logical slot 7 even when the board is elsewhere.
   Disk II boot and the existing SuperSprite choice keep their current
   handoff behaviour.
2. Serve the first valid external read of logical slot 7 on either board.
   The FPGA needs a valid **board revision** to enable its pads. It can
   serve the boot ROM while the connector number and Apple host are both
   unknown. Appletini's running ROM identifies the host from hardware
   behaviour, including with a replacement monitor such as ROMx.
   The cold slot-7 entry runs the existing `A:APPLETINI` boot menu.
   Until its host report, use F1.3.11's default C7 decode. Removing the
   old slot-3 profile extends its pre-report contention risk to slot 3.
   Remove the “IIgs physical slot 3” setting. Native GS video placement
   follows the motherboard wiring for M2B0.
3. Follow the placement rules below for each board. Every listed connector
   supports boot and SmartPort. On a GS, placement decides whether the
   native GS picture is correct. The card does not check the placement.
   In the other GS slots the picture is undefined, and the video output
   is not for use there.

| Physical host | Boot and SmartPort | Appletini video placement |
| --- | --- | --- |
| II, II+ or Europlus with ONE+ (B1) | **Physical slots 1–6 only**, logical slot 7 | Legacy Apple video in slots 1–6 |
| Unenhanced, enhanced or Platinum //e (6502 or 65C02) with ONE (A3) or ONE+ (B1) | Physical slots 1–7, logical slot 7 | Legacy Apple video in slots 1–7 |
| IIgs ROM 0/1 motherboard with ONE+ (B1) | Physical slots 1–7, logical slot 7 | Native GS video correct in slot 3 only |
| IIgs ROM 3 motherboard with ONE+ (B1) | Physical slots 1–7, logical slot 7 | Native GS video correct in slots 1–6 only |

The GS rows follow the motherboard wiring even with a replacement ROM.
Set GS slot 7 to **Your Card** and the startup slot to 7, or use a
scan that selects 7. Keep slot 3 on **Built-in Text Display** so GS/OS
text apps such as BenchmarkeD can use the internal text driver. On a
non-autostart monitor, enter the slot-7 ROM manually. The card cannot
execute its ROM if the host explicitly boots elsewhere. Keep a second
physical slot-7 ROM/device from responding at the reserved addresses.

Reserve each additional enabled virtual slot against conflicting physical
cards. On a IIgs, set those logical slots to **Your Card**. Physical GS
DMA, address/RW drive and `/INH` remain blocked. Physical card location
does not determine host identity or grant host-memory rights.
[Apple IIgs Hardware Reference, expansion-slot pinout](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf#page=100)

### Changes by component

| Component | Change |
| --- | --- |
| FPGA gateware | In `apple_top.sv` and `apple_b1_slot_decode.sv`, admit the slot-7 boot session before host or connector ID. In `boot_menu_card.sv`, accept the ROM reports and address the larger C8 ROM. Qualify GS windows in `soft_switch_manager.sv` and `apple_slot7_devsel_guard.sv`. Start native GS video at the GS report as described in Part C. Keep the existing B1 arbiter and physical GS DMA veto. |
| ARM firmware | Remove the slot-3 setting and startup write from the menu, `main.c` and `boot_menu_service.c`. Widen the C8 patch offset. Preserve the required slot-7 mask and reject physical GS vTW/TURBO starts from every control path. |
| Apple ROMs | In `software/boot_menu_slot7.a65`, keep the C7 entry and prompt and identify the host without monitor bytes. On a confirmed GS, read and write back `$C068`, seed the eight other switches, then report the video registers and slot map. Regenerate the PL and vTW C8 images with `build_boot_menu_rom.py` and `build_vtw_boot_start_rom.py`. The SmartPort ROM does not change. |

### Host-visible slot-7 contract

| What software reads | Bytes presented by the card |
| --- | --- |
| Boot menu during the slot scan, at `$C701/$C703/$C705/$C707` | `20 00 03 3C`. The boot-menu hardware supplies the last byte. |
| SmartPort after handoff, at `$C700–$C707` | `C9 20 C9 00 C9 03 C9 00`. Probes at the same four odd offsets read `20 00 03 00`. |
| ProDOS block entry at `$C70A`, SmartPort dispatcher at `$C70D`, entry offset at `$C7FF` | `4C 23 C7`, `4C 26 C7`, and `0A`, respectively. |

Compare the served bytes with F1.3.11 through the physical read path,
including the transition between the two ROMs. Keep the existing
`LINTXT` discovery marker and its separate I/O permissions. The boot page
retains the F1.3.11 signature and calls the new C8 helpers. The generated
SmartPort ROMs match F1.3.11 byte for byte.
[Boot menu](hdl/apple/boot_menu_card.sv) · [SmartPort ROM checks](scripts/test_smartport_rom.py)

## Prior slot decoder at `f379034`

On B1, `b1_runtime_virtual_slots` waits for host identity. Outside physical
slot 7, the card's `/IOSEL` stays high on a `$C7xx` probe. The host cannot
execute the ROM that would report its identity. A //e with internal C3
can also withhold the physical slot-3 `/IOSEL` indefinitely. Park or
isolation currently clears the learned physical slot.

The GS checkbox supplies pre-report qualification today. It arms active-low
`/M2SEL` and the live slot map before the first reply. After the report it
also enables virtual slots, mapped IRQs and native video. Without it, the
default GS profile requires the card's own `/DEVSEL` for `$C0F0–$C0FF`,
which assumes physical slot 7. These are separate decisions in the new design.
[Top-level routing](hdl/apple/apple_top.sv) · [B1 decoder](hdl/apple/apple_b1_slot_decode.sv)

## Part A. B1 slot decoding

On B1, keep learning the connector number in the background when a
sampled external `$Cnxx` access asserts the card's own `/IOSEL` with
Apple RESET released. Use the number to enforce the physical select on
later accesses to that connector. The first valid external C7 read
already selects the reserved boot ROM, even if the connector is unknown
or the card sits in another slot. A virtual reply never teaches a slot
number.

| Sampled cycle | B1 select and ownership checks |
| --- | --- |
| Cn for the learned physical slot | Require its `/IOSEL` low, even if the virtual mask includes that slot. Internal Cn stays closed. |
| Device I/O for the learned physical slot | Require its `/DEVSEL` low, including slot 7. |
| Cn or device I/O elsewhere, or connector still unknown | Accept the card's own select or a reserved virtual slot under its normal access rules. Before the host report, admit the slot-7 boot session described below. |
| `$C800–$CFFE` | Require `/IOSTRB` low, one current Appletini expansion owner, that owner's claim still live, and neither internal C8 nor a foreign claim. |
| `$CFFF` | Release the expansion claim without driving read data. |

Keep the sampled decision aligned with both the serve and data phases.
A foreign Cn access still blocks C8 until release. Revoke a reply when
its map or owner changes. Keep the learned connector across an Apple warm
reset while board identity remains valid. Park, isolation and PL reset
clear it. On return, clear stale claims and allow a fresh qualified
bootstrap from the unknown state. A3 uses its existing address and
soft-switch decoder under the same external-read rule.

## Part B. Boot first, then identify the host

### First slot-7 read

On both revisions, decode a sampled host CPU read at `$C700–$C7FF` in
the external slot-ROM window. Return the boot byte in its read phase,
including on the very first signature probe. Route this permission to
the boot-menu decoder and the physical data driver independently of the
runtime virtual-slot mask. On B1 remove the `learned_or_configured`
prerequisite for that session. Require valid board ID, released reset
and an active physical interface. Park, isolation or a bus fault turn
the drivers off. ONE//e activity cannot qualify a physical read.

| What the card sees | Boot-menu response |
| --- | --- |
| Valid external C7 read, including the first after reset | Return the addressed byte. When B1 sits in slot 3 its `/IOSEL` can stay high throughout this read. A3 uses its address and soft-switch decoder. |
| Internal Cx ROM selected on a //e, or internal or fast C7 access on a **confirmed** GS | Leave the data pins released and do not claim C8. The //e's internal **C3** setting alone still permits external C7. |
| Internal or fast GS access **before its report** | If the sampled pins satisfy the default legacy C7 decode, the card may drive. Simulate both revisions and measure B1 on the IIgs. |
| Write to C7, stale address outside the CPU read phase, or bus parked | No boot-ROM data drive. |

Once the Apple enters `$C700`, follow the existing sequence. The ROM
reads `$CFFF` to release any previous expansion owner, reclaims C8 on
its next C7 fetch, opens its command session at `$C0F0` and calls
`machine_id_report`. Then run the normal `A:APPLETINI` prompt on the
Apple text screen and hand off to the selected device. The existing
always-open-menu setting goes directly to the menu after identification.
This sequence does not depend on the video output.
Allow its owned C8 code, `$CA00` scratch and boot
commands through this sequence, including from a virtual slot 7.
Retain B1's `/IOSTRB` and C8 ownership checks and the separate physical
LINTXT guards. A signature read alone cannot open a command session or
enable SmartPort FIFO access, other virtual cards or physical DMA.
[Boot entry and host report](software/boot_menu_slot7.a65) · [Session and handoff logic](hdl/apple/boot_menu_card.sv)

### Before the report: host unknown

Before the report the card cannot tell the hosts apart at the connector.
The cause is pin 39:

| Host | Pin 39 | Level on a C7 read |
| --- | --- | --- |
| II, II+ | USER1 | B1 biases it high through 100 kΩ (R533). |
| //e | CPU SYNC | High on each opcode fetch, low on data reads. |
| IIgs | `/M2SEL` | Low on slow external slot-ROM reads. High on fast internal slot-ROM reads. |

On A3, and on B1 outside physical slot 7, the decoder can see a C7
address, R/W high and pin 39 high on a legacy host. On a GS, the fast
CPU clock and slot PHI0 run at different rates. Low `/M2SEL` qualifies
the address for a slow bus cycle. With `/M2SEL` high, a PHI0-timed
sample may still resemble `$C7xx` or `$C0xx`. Measure the address and
R/W at the card's sample point to establish whether and how often that
happens. Today's `cycle_valid` skips the `/M2SEL` check until the host
is known or the slot-3 profile is set.
[Apple IIgs Technical Note 68, Mega II Select](https://apple2.gs/technotes/tn-iigs-068/)

Use F1.3.11's default-profile C7 rule while the host is unknown.
Decode the sampled address, R/W, PHI0 and internal-ROM state, and ignore
pin 39. This keeps the pre-report contention risk on a GS that
`README_IIGS_SAFETY.md` records. It ends at the report. On a GS that
keeps slot 7 internal the ROM never runs, so it lasts as long as the
card is powered, as it does in F1.3.11. No timeout, motherboard ROM
bytes or reset-code fingerprint enters this decision.
[Bus sampling](hdl/apple/apple_bus_wrapper.sv) · [Connector inputs](hdl/constraints/appletini_yarz.xdc)

### Confirmed IIgs with no map

During a normal slot-7 boot this state lasts from the `$24` report to
the map byte that follows `$27`. Keep the present rule for it
(`iigs_legacy_bootstrap` in `soft_switch_manager.sv`): admit just the
slot-7 boot session and require active-low `/M2SEL` on the sampled C7
address and read phase. A clear bit 7 in a known map closes slot 7.

### When the physical session ends

If the user powers on the host while ONE//e is active, the interlock
stops ONE//e and keeps the physical bus isolated. This holds for every
host. The host may miss the slot-7 ROM. To recover, turn the host off,
disable ONE//e, and cold-start the card and host in physical mode. Test the connector drivers for contention
during the mistaken power-on. Automatic boot in that sequence is outside
the supported workflow.
[ONE//e interlock](hdl/apple/onee_mode_safety_guard.sv)

A bus park ends the physical session. The ARM requests it before a card
reboot into another flash image, including a Golden trial, or at startup
if the FPGA still has a valid board ID or fails to acknowledge a fresh
valid ID. The FPGA holds Apple RESET and disables the main bus buffers.
On B1 it releases any DMA it owns and waits for handback before
acknowledging park. The park latch clears on FPGA reset. On the next
Appletini boot the FPGA starts with board ID invalid. On a GS, the
boot-menu ROM supplies the slot map after it identifies the host.
[ARM park request](ps_sources/lib/board_revision.c) · [Reboot paths](ps_sources/frontend/main.c) · [Pad enables](hdl/apple/apple_bus_board.sv)

### Host report and slot map

Only Appletini's ROM reports the host family. For a GS it writes `$24`,
does the video setup in Part C, then writes `$27`, reads the current
`$C02D` **on the Apple CPU**, and sends the raw map byte through the
owned boot command port. The register read is
fast-side. The PL receives the value from the command write. Preserve
the boot session and its C8 claim through those writes even with no
earlier map and with B1 outside physical slot 7. Use the reported map
to start normal slot decoding. Apply a remap that closes C7 immediately
and cancel stale claims or pending replies.
Keep the existing sticky fault for a contradictory boot-ROM report that
claims external C7 while its raw mask has bit 7 clear. A genuine live
remap closes the window normally.

Start live `$C02D` tracking at the `$24` report, not before. From then
on, sample physical writes with R/W low and `/M2SEL` low on the valid
data phase and keep `data & 8'hF6` as the live map. A write seen after
`$24` takes precedence over the reported byte. Ignore `$C02D` writes
while the host is unknown and after a legacy `$21–$23` report; on those
hosts the address is the cassette output. The ROM reads the register
itself, so an earlier write can never be newer than its report. Accept
reports only from the owned boot session and preserve fault handling for
conflicting confirmed families or malformed reports. Keep physical DMA,
address/RW drive and `/INH` blocked while the host is unknown and on
every confirmed GS.

On Apple warm reset clear pending accesses and C8 ownership. Keep the
confirmed host and map while the card can still observe physical map
writes. Discard stale maps and partial reports when ONE//e takes over.
A bus park disables the receivers. PL reset clears host and board ID.
After a fresh physical boot, apply the first-read rule and accept the
new ROM report. An old report cannot reopen a slot.

### ROM-independent host report

Replace the monitor call at `$FE1F` and the `$FBB3/$FBC0` comparisons in
`machine_id_report`. Run hardware probes in Appletini's ROM after entry.
Validate GS video-counter behaviour against legacy floating-bus reads
and //e MMU switch readback with and without auxiliary RAM. Preserve
switch and memory state around probes. Cover the II/II+ explicitly and
leave an inconclusive family unknown. Both //e IDs map to the same PS
mode, so enhancement status can remain unspecified. Preserve aux-RAM
and vTW eligibility. The FPGA consumes the owned report directly.

A legacy report grants DMA, `/INH` and address drive, and a GS has
//e-style switches. A GS must never report as legacy. Run the CPU test
first: it tells a 65816 from a 6502 or 65C02 by how an opcode behaves.
Every GS has a 65816, so a 6502 or 65C02 rules out a GS by itself. Send
the legacy ID then, chosen by the //e switch probe. No second test can
overrule that result, so a floating-bus read cannot leave a II, II+ or
//e unidentified. Run the video-counter probe only on a 65816. A pass
reports `$24`. A fail sends a dedicated end-report command (`$20` in the
owned session): leave ID zero, end the session without a fault and
continue the boot menu with a bounded wait. An inconclusive repeat
cannot grant rights or replace a locked host. A //e fitted with a 65802
or 65816 stays unidentified. It gets the boot menu and no virtual cards
or DMA. Non-GS hosts with CPUs other than a 6502 or 65C02 are outside
the supported configurations.

Treat the value of an undriven GS fast-side read as unspecified. Host
identification must work for any byte such a read returns.

On a II or II+ a read of `$C010–$C01F` clears the keyboard strobe. This
is from memory; confirm it on a board. Run the //e switch-readback probe
where it cannot lose a key the boot menu waits for.

Put the new probe routines in the owned C8 ROM. Extend it from 256 to
512 bytes (`$C800–$C9FF`). Use nine-bit HDL read and patch indices.
Pass offsets as `uint16_t` through the ARM patch helper and its callers. Grow
the ROM builder's size check and the vTW image together. Keep the C7
public entry addresses and `$CA00–$CA0F` scratch file in place.
[Boot-menu ID routine](software/boot_menu_slot7.a65) · [Frontend host modes](ps_sources/frontend/boot_menu_service.c) · [Physical bus permissions](hdl/apple/apple_machine_safety_policy.sv)

### Confirmed IIgs policy

The shared logic applies the same slot checks to a GS host report on
both revisions. Only ONE+ (B1) supports a physical IIgs.
Keep live `$C02D`, global
internal ROM, slot-3 soft switches, active-low `/M2SEL` and C8 ownership
checks in `apple_iigs_slot_access`. Apply masks for C0n I/O and Cn ROM
separately. Beyond the boot session, a confirmed ID, valid live map,
configured device and applicable slot permissions gate runtime replies,
side effects and device IRQs. The GS virtual-card mask is `8'hF6`.
Remove the assumption that virtual
C0F requires **the connector's** `/DEVSEL` on every GS. Keep the B1
known-physical-slot strobe check, the LINTXT exception's guards and the
final pad checks. Keep `/DMA`, address/RW drive and `/INH` blocked for
unknown hosts and confirmed GS hosts.
[Machine safety policy](hdl/apple/apple_machine_safety_policy.sv) · [GS window qualification](hdl/apple/apple_slot7_devsel_guard.sv)

### B1 DMA on a physical IIgs

The present RTL and ARM code already behave this way; this section
needs tests and no code change. The arbiter's `permitted` input follows
the legacy host report (`apple_bus_wrapper.sv:318`), so on a GS it stays
in `IDLE` and passes the grant (`apple_b1_dma_owner.sv:55`). The ARM
gate `boot_menu_service_host_bus_master_allowed` admits a II+ or //e only.

Keep the B1 DMA priority chain working in every slot. In idle, Y20
(`DMAO_EN`) high lets U434 pass DMA IN (sensed at Y13) to DMA OUT.
Another card may take the bus. Appletini holds T22 high so U334 releases
the open-drain `/DMA` line, senses that line at V19 and leaves its
address/RW drivers off. Preserve reset, park, grant-loss and PHI0-loss
handling in the existing B1 arbiter. If returning from an allowed
ownership state, release `/DMA` and wait for the physical line to rise
before passing the grant again. Before board ID is valid, keep the
existing high-impedance pad defaults.

The physical IIgs cannot run the current 65C02 vTW/TURBO accelerator.
Keep its startup, menu, UART and hardware takeover paths disabled even
when a grant is present or native video is off. SmartPort's host CPU
can still perform ordinary device I/O. A3 retains its own pad wiring
and the same GS host-master restrictions. ONE//e keeps its private bus.
[B1 arbiter](hdl/apple/apple_b1_dma_owner.sv) · [Bus wrapper](hdl/apple/apple_bus_wrapper.sv) · [DMA probe points](README_A3_B1.md)

## Part C. Native video and M2B0

Show the legacy picture until the host report, as F1.3.11 does, and
keep it on a confirmed non-GS in any slot. An unidentified host keeps
it too. The shared video logic starts native GS capture at the `$24`
report regardless of the connector. This is what the slot-3 setting did. It
needs no motherboard ROM version byte or user setting.

The card does not test whether its connector carries M2B0 on pin 35.
Where it does not, the picture is undefined: ROM 0/1 slots 1, 2 and
4–7, and ROM 3 slot 7. The user does not connect the video output
there. During normal physical GS operation, video capture uses pin 35
to select the memory bank. Slot replies, IRQ permissions and DMA grant
pass-through are independent of its level. The ONE//e interlock also
watches transitions on the raw pin for host activity, and the diagnostic
bus trace records its sampled level.
[Capture bank decode](hdl/apple/soft_switch_manager.sv) · [ONE//e interlock](hdl/apple/onee_mode_safety_guard.sv) · [Bus trace](hdl/apple/sdd_bus_tap.sv) · [Apple IIgs Technical Note 68](https://apple2.gs/technotes/tn-iigs-068/)

Start native observation at the `$24` report. Immediately afterwards, on
the confirmed GS path, use an 8-bit accumulator to replay the current
State register before acquiring video timing.

```asm
        LDA $C068
        STA $C068
```

The GS reads the byte on its fast side. Writing the exact byte back
preserves the host's switch settings and lets the existing FPGA decoder
sample them on the slow bus with `/M2SEL` low.
[Apple IIgs Hardware Reference, State register](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf#page=32) · [FPGA write decoder](hdl/apple/soft_switch_manager.sv)

Then seed the eight switches the State register does not hold. If a
pre-report sample resembles a switch access, the FPGA can update its
copy even if the host left that switch alone. Read each switch's status
bit and write to the address that selects its present value. The host's setting does
not change, and the FPGA samples the write on the slow bus.

| Switch | Status read, bit 7 | Write if clear / if set |
| --- | --- | --- |
| 80STORE | `$C018` | `$C000` / `$C001` |
| SLOTC3ROM | `$C017` | `$C00A` / `$C00B` |
| 80COL | `$C01F` | `$C00C` / `$C00D` |
| ALTCHARSET | `$C01E` | `$C00E` / `$C00F` |
| TEXT | `$C01A` | `$C050` / `$C051` |
| MIXED | `$C01B` | `$C052` / `$C053` |
| HIRES | `$C01D` | `$C056` / `$C057` |
| AN3 | `$C046`, bit 5 | `$C05E` / `$C05F` |

Apple's Hardware Reference lists $C046 bit 5 as the AN3 readback.
A clear bit selects double hi-res. [Display soft switches, Table 4-7](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf#page=49) Use one table-driven loop to keep the routine small.

Then have the GS ROM read the current
text colour, New-Video, language/video standard and border registers
(`$C022/$C029/$C02B/$C034`) and seed their FPGA copies through the
owned session. Accept these four bytes as one data payload. Preserve
the motherboard registers, including the clock control bits of `$C034`.
Move the ROM's existing `$C02F/$C02E/$C02F` timing reads here. Finish
the video setup before `$27` and its raw map byte end the report
session. Always finish the slot-map report, whatever the video state.
Switch the renderer at a frame boundary only with valid timing and a
state snapshot. On loss of observation
or phase, use the existing gap and reacquisition protocol. Missing
video-memory writes need a host redraw. Drive Phasor/VIA ticks from the
qualified GS device mode and physical PHI0 cadence, independently of
video observation and phase lock.
[Capture contract](README_IIGS_CAPTURE_PROTOCOL.md)

The normal acceptance path boots Appletini's required slot-7 ROM. A GS
can explicitly boot another slot without running that ROM. The card
then has no host report. It shows the legacy picture as F1.3.11 does;
native video stays off and no virtual card opens until the ROM runs. A video observation never grants permission to
drive the physical Apple bus.

## Part D. PS settings and status

- Remove `iigs_slot3_profile` from the saved settings writer, defaults,
  menu action, row and help. Continue to accept and ignore old
  `host.iigs.slot3` keys. Remove `control_prepare_iigs_slot3` and its
  pre-reset-release register write. Replace the help text with the
  physical placement table and logical slot-7 setup.
- Make the profile register `0xB7` (`0x400002DC`) read-only. Use bit 0
  for confirmed GS policy and retain bit 1 for a real identity/slot
  fault. Reserve bits 2 and 3.
  Update `boot_menu_service.c`, `main.c`,
  `card_control_regs.h` and `uart_control.c` together.
- Keep the required slot-7 mask, signature and entry points. Keep the
  owned host-report and slot-map transport. Rebuild both the PL boot-menu
  ROM and the PS-supplied vTW C8 image from the revised ID routine.
  The routine needs the larger C8 ROM described under the host report.
  Check the C7 entry addresses against the slot-7 contract. Golden and
  the FSBL do not run the Apple-side ID routine.
- The boot-menu ROM supplies the host ID for physical bus permissions
  and handles keyboard input. The [SmartPort ROM](6502_SMARTPORT.S)
  reads the SP1 boot block directly after handoff.

## Verification and release

1. **Signature and handoff.** Run `scripts/test_smartport_rom.py`.
   Simulate the real scan sequence at the pads on both boards, the
   `$CFFF` release and reclaim, menu handoff and a fresh software
   discovery probe. Verify both rows of signature bytes, execute both
   entry points and exercise a block read and write. Include Apple warm
   reset, Disk II handoff and the existing SuperSprite selection. At
   cold slot-7 entry execute the ROM on the host. Check the ID report,
   the `A:APPLETINI` text on the normal prompt path, and a SmartPort
   block read on a GS with pin 35 as M2B0, held low and as the colour
   reference.
2. **First C7 read and missed GS map.** Start each run with a valid
   A3/B1 board ID, unknown host, unknown connector and no observed
   `$C02D` write. Drive the real wrapper inputs through the read phase
   and check data, direction, output enables and C8 ownership.

   | Stimulus | Expected result |
   | --- | --- |
   | Simulated external C7 probe on II/II+/IIe, with no prior connector access | Both boards return the first signature byte requested. Model B1 in slots 7 and 3 in simulation only. Only slot 7 asserts its local `/IOSEL`. Both complete the boot sequence. |
   | //e internal Cx, then only C3 internal | C7 stays silent with global internal ROM. With only C3 internal, external C7 boots from connector 3. |
   | GS **Your Card**, earlier map write deliberately omitted | A real slow external C7 starts the session from a supported connector. Complete `$24`, `$27` and map import through virtual C0F. A later live remap takes effect. |
   | GS slot 7 internal, host unknown | Record any false legacy C7 reply or C8 claim. Check that the ordinary internal-slot boot does not open a report session or grant DMA. |
   | GS between the `$24` report and the map byte | Fast/internal access causes no data drive, C8 claim or boot command. Include a stale C7 address with `/M2SEL` high and ordinary slow traffic to other addresses. |
   | The map changes during or after the report | A contradictory raw boot report with bit 7 clear faults. A live write clearing bit 7 closes C7 without fault. A newer live write wins over a stale snapshot. |
   | `$C02D` write on a host that is unknown or reported legacy, either value of bit 7 | Ignored. C7 boots and the ROM reports legacy without a fault. |

   Repeat the GS cases after a card restart on a running host, which
   leaves the host unknown. On a confirmed GS, check that an internal or
   fast read cannot enable the data driver even for one cycle. Include
   foreign C8 ownership, conflicting reports, and pending `/DMA`, `/INH`
   and address/RW requests. Run ONE//e with the host off, then start the
   GS clock. Check that the interlock stops ONE//e and keeps Appletini's
   address, R/W, data and open-drain drivers released while isolated.
3. **B1 selects and ownership.** Extend `hdl/sim/tb_apple_b1_bus.sv`.
   Exercise an unknown connector and a learned connector in every slot.
   Put the learned slot in the virtual mask and deassert its own
   `/IOSEL` or `/DEVSEL`; expect no reply or side effect. Exercise an
   explicitly virtual slot 7 from physical slot 3 with C3 internal.
   Add a foreign Cn claim, missing `/IOSTRB`, remap, `$CFFF`, reset,
   park and return from ONE//e. Use realistic strobe inputs in the
   system bench. On a confirmed GS toggle DMA IN low and high and have a
   second card assert and release shared `/DMA`. Check DMA OUT tracks
   DMA IN in idle, T22 stays high and the address/RW drivers stay off even
   with Appletini accelerator or other master requests pending.
4. **GS policy and video.** Update `scripts/test_iigs_bus_safety.py`,
   `scripts/test_iigs_ps_policy.py` and `scripts/test_slot2_config_menu.py`
   to check the new policy and removal of the checkbox. Cover a live map
   write just after the `$24` report, a `$C02D` write before it (ignored),
   map invalidation on entry to ONE//e, fresh identification after park
   and FPGA reset, native timing acquisition from the moved
   `$C02F/$C02E/$C02F` reads,
   mid-frame transition and uninterrupted Phasor timer ticks. Check
   first-frame colours and 50 Hz timing after pre-boot setup. Set
   `$C068 = $10` (RAMWRT) before identification so the FPGA misses the
   write. After `$24`, check that the ROM writes the same byte back and
   the first bank-0 write to `$4000` is captured in auxiliary memory.
   Repeat with `$C068 = $00` and expect main memory. Hold pin 35 low in
   both runs so the State register alone picks the bank. For each of
   the eight other switches, flip the FPGA copy with an unqualified
   fast-cycle access before `$24`. After the seed, check that the copy
   matches the host model and that the model's switch did not change.
   Run each switch in both states.
   In physical GS mode, drive pin 35 low, high and as the colour
   reference. Check for identical bus replies, IRQs and SmartPort
   results. In ONE//e, toggle pin 35 alone and check that the interlock
   detects host activity. Trace a direct boot from another slot separately.
5. **Host reports with replacement ROMs.** Update the fixed `IDGS`
   sequence assertion in `scripts/test_iigs_bus_safety.py` and the model
   in `scripts/test_vtw_boot_start.py` that supplies the stock ID bytes.
   Run both boot-menu images against the same emulated hardware with
   different monitor bytes, including misleading stock ID values and a
   monitor without the `$FE1F` API. Check reported family, aux-RAM
   handling, vTW eligibility and physical bus permissions. Test inconclusive probes
   and a GS with //e-compatible switches. On a 6502 or 65C02 model,
   force the video-counter read to look like a GS and expect the legacy
   report all the same. On a GS model, fail the video-counter probe and
   expect unknown, never legacy. Model a //e with a 65816 and expect
   unknown. On the II/II+ model, check that no probe
   loses a pending key. Check the grown C8 ROM through the PL image, the
   PS patch path and the vTW image. Compare the served boot and
   runtime C7 signatures to the F1.3.11 table in every configuration.
6. **Timing and package.** Update `README_A3_B1.md`,
   `README_IIGS_SAFETY.md`, `README_IIGS_SUPPORT_PLAN.md` and
   `README_IIGS_VALIDATION.md` with qualified results. The current
   routed baseline has +0.078 ns setup slack. Run full synthesis,
   implementation and the normal timing gate, then package and audit a
   common `FIRMWARE.BIN` containing the newly built PL. Keep Golden
   B2.0.7. Deliver the candidate for review before flashing or release.

## Evidence and board acceptance

- **Existing software evidence.** The enhanced //e cold-ROM trace reached
  `$C700` with zero writes to `$C02D`, with and without auxiliary RAM.
  GSSquared traces for ROM 01 and ROM 03 show two `$80` writes to
  `$C02D` before `$C705` with slot 7 external. These traces cover cold
  CPU execution for those monitor builds. Use them as boot examples.
  The design no longer depends on that order. Electrical qualification
  still needs pin traces, including after a restart and on a ROM 0
  motherboard. The record below gives the //e and GS traces.
  [Emulator trace record](README_IIGS_VALIDATION.md#rom-bootstrap-trace)
- **Legacy boards.** On the II, II+ and Europlus, test only ONE+ (B1)
  in slots 1–6. Leave physical slot 7 empty. On unenhanced and enhanced
  //e systems, test both ONE (A3) and ONE+ (B1) in slots 1–7.
  Capture pin 39, connector selects and the data-driver
  enable against PHI0 through the first C7 read. Include PAL/Europlus,
  cold and warm starts, manual slot-7 entry, SmartPort I/O and return
  from ONE//e. On B1 probe `/IOSEL`, `/IOSTRB` and `/DEVSEL`.
  Repeat on the same host with a stock monitor and a ROMx replacement.
  Record the motherboard, selected ROMx image, physical slot, first
  reply and reported family. Mark unexercised configurations pending.
- **Primary GS bench.** On ROM 1, install ONE+ (B1) in slot 3,
  keep slot 3 internal and set slot 7 to **Your Card**. With the GS
  checkbox removed, verify cold boot, warm reset, both signatures,
  SmartPort reads/writes, native video and continued physical DMA
  blocking. On **each** GS motherboard, repeat the
  boot and a SmartPort block read in **all seven slots**. Check the
  native GS picture in the slots the placement table lists; the other
  slots need boot and SmartPort only. Capture the ROM's `$C068` write at
  the connector and check that `/M2SEL` is low in that cycle. On B1 probe Y20, DMA IN, DMA OUT and
  physical `/DMA` with a second DMA card in the priority chain. For the
  ONE//e power-on case, scope the connector driver enables against PHI0
  as GS power comes up. Verify that Appletini leaves the
  shared lines released throughout isolation.
- **Restart bench.** Restart the card on a running GS, which leaves the
  host unknown. Test slot 7 set to **Your Card** and then internal.
  Capture PHI0, `/M2SEL`, address, R/W, data direction and data-driver
  enable through the first C7 probe. For external C7 record the returned
  byte and the ROM's map report. For internal C7 record how often the
  card drives and whether anything else drives the data pins in those
  cycles; this measures the accepted pre-report risk. Record available bench
  results separately from simulation and static timing.
