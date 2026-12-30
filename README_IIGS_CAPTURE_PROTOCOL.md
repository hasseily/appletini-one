# Native IIgs capture records

In F1.4.0dev1 the slot-7 boot ROM identifies a physical IIgs and sends
`$24`. The FPGA then starts observing native video. The ROM replays the
State register and video switches and sends the current video controls.
Native rendering starts once the FPGA receives those controls.

The physical IIgs requires ONE+ (B1). We support the original ONE (A3)
only on the Apple //e. For the M2B0 bank signal, install ONE+ in slot 3
on ROM 0/1 or slots 1–6 on ROM 3. ONE//e uses
its private capture path. [Simulation and board checks](README_IIGS_VALIDATION.md#a3b1-automatic-slot-selection)

## Record layout

All records remain 64 bits. Kinds 0, 1, and 2 retain their existing layouts.
An all-zero record remains the capture-gap marker.

Kind 3 is a native GS register write. It uses the existing kind-1 address,
data, line, and cycle fields for `$C022`, `$C029`, `$C02B`, `$C034`, and
`$C068`. This distinguishes native `$C029` from the synthetic SHR control.

Kind 5 records a qualified memory write between the GS report and receipt of
the four video-control bytes. It uses the kind-0 memory fields, with the
address at bits 32:9, write-valid at bit 8 and data at bits 7:0. Bits 60:33
are zero. Egress updates the video shadow for these writes. A later native
entry snapshot starts timed rendering.

Kind 4 is an ordered native state snapshot:

| Bits | Field |
| --- | --- |
| 63:61 | Kind 4 |
| 60 | Native GS active |
| 59:51 | Scan line |
| 50:44 | Cycle in line |
| 43:33 | Existing 11 soft-switch bits |
| 32:25 | `$C022` text colors |
| 24:17 | `$C029` New-Video |
| 16:9 | `$C02B` language and video standard |
| 8 | Scanner phase locked |
| 7 | Frame selected for rendering |
| 6:5 | Reserved, zero |
| 4:1 | `$C034` border-color nibble |
| 0 | Reset notification |

Snapshots occur on native entry, exit, reset, phase-lock changes, and at each
native frame start. They travel through the same FIFO as writes. The renderer must not
read a newer live MMIO state ahead of queued records. Snapshot admission
must preserve chronology when a time marker or write occurs at the same
edge. If capture cannot retain a record, it must report a gap.

Native timing records use the kind-0 frame half on the scanner update pulse,
independent of `/M2SEL`. Native memory writes also carry their scan position.
The kind-4 frame-selection bit preserves the configured frame decimation.
Motherboard writes require a qualified bus cycle, including writes made
while SHR is off. The mirror covers both text pages and `$2000–$9FFF` in
main and auxiliary memory, including native SHR pixels, controls, and palettes.

When the IIgs TransWarp guest uses Appletini RAM and disables **Mirror
video RAM to motherboard**, the FPGA feeds local screen writes into the
same record stream. The address already includes the resolved main or
auxiliary bank. A write and a scanner tick can share a record. The CPU
waits for FIFO space before retiring the write. The controller reserves
space before each 64-byte SmartPort burst, which can then run at PHI0
speed. Physical register writes and scanner timing follow the usual path.

## Timing and memory

The physical PHI0 tick advances the scanner during fast-memory activity.
Its update pulse supplies a time marker before that cycle's CPU write.
GS horizontal counter values `$00,$40…$7F` map to cycles 0…64; active
pixels occupy cycles 25…64. Native SHR uses lines 0…199. VBL starts at
line 192 even in SHR. `$C02B` bit 4 selects 262 or 312 lines per frame.
Phase recovery uses observed horizontal, vertical, horizontal reads. The
measured PHI0 interval validates both horizontal samples and locates the
vertical read if the sequence crosses one scan line. Invalid or stale
sequences cannot establish phase lock.
[Apple Technical Note 39](https://apple2.gs/technotes/tn-iigs-039/) and
[Technical Note 40](https://apple2.gs/technotes/tn-iigs-040/) describe the counters
and GS VBL polarity.

The slot-7 GS boot path reads `$C02F`, `$C02E`, then `$C02F`. This can
establish phase without host-memory DMA. An alternate-slot boot may omit
that path. A change of standard or a stopped PHI0 clock clears the lock;
another coherent counter-read sequence must restore it. The renderer holds
the last completed image until it has locked phase and a complete new frame.
Warm reset preserves scanner phase while PHI0 continues; board tests must
check that assumption against both ROM revisions.

M2B0 identifies an odd slow-side bank. When `$C029` bit 0 enables its latch,
a high M2B0 selects auxiliary memory; otherwise the memory soft switches
select the bank. Native capture ignores RamWorks banks. Apple's prose and
the existing GS emulator implementation support this polarity, but the
Hardware Reference tables conflict with the prose. The physical matrix of
E0/E1, shadowed 00/01, RAMWRT, 80STORE, and PAGE2 remains required.
[Technical Note 68](https://apple2.gs/technotes/tn-iigs-068/) describes the
M2B0 sampling window and the soft-switch information it does not carry.

## Rendering order and output

Egress already applies memory writes one record at a time. A native
pre-record callback renders elapsed pixels from the old shadow before
applying the current write. The renderer then applies that record's control
change. Future records used by legacy lookahead must not affect native
pixels. Reuse the existing SHR palette and 320/640-pixel cell decoders.

Native replay latches each line's SCB and palette at the named
`GS_LINE_FETCH_CYCLE` boundary, currently the first active cycle. A later
palette write affects a later line. The real VGC fetches these values
before pixels; the exact fetch position is not yet measured on this card.
Tests prove the chosen replay order, not exact VGC raster timing. Pixel
writes retain cycle order within the line.

Native `$C029` bit 7 selects SHR without requiring bit 6. Bit 5 controls
legacy monochrome behavior and must not desaturate native SHR. `$C022`
supplies text foreground and background colors.

### Appletini extended pictures

At the start of a selected, phase-locked frame, CPU1 finishes the preceding
border, then checks the active mode and the captured memory. The native
raster handles text and ordinary unmarked pictures. The graphics modes
below use the full-frame renderer on Appletini video output.

* With SHR enabled, high-ASCII `SHR4` at AUX `$9DFC` selects the extended
  decoder. AUX `$9DF8` selects progressive (0), interlace (1) or flip
  merge (2). Each field supplies its own palette, controls and pixels.
  Use slow bank `$E0` for MAIN `$6000-$9FFF` in paired pictures. Normal
  GS shadowing of MAIN ends at the top of HGR page 2.
* With SHR and TEXT off, high-ASCII `A2Li` at MAIN `$4078` for hires or
  `$0878` for lores selects interlace (1) or flip merge (2) through the
  following byte. Use `$FF` to hold a picture during a paged load.
* Leave both fields unchanged across two frame starts for a paired
  update. Clear the signature or select text to resume native rendering.
  The renderer keeps tracking GS registers, writes and scanner time
  during extended playback. A gap, reset or loss of lock drops the
  pending frame. Video mirroring and CPU speed do not select the mode.

These modes affect the Appletini output. The IIgs motherboard output
follows its own video hardware.

### Native canvas

Display mode 3 carries a 704×232 BGRA canvas in the existing 1 MiB slot.
The 640×200 active area starts at (32,16). The compositor doubles native
rows vertically and uses the existing SHR viewport. Border pixels belong
to this canvas. Legacy video ends at line 192 and SHR continues through
line 199. Enable borders in the display settings to see the outer canvas.

The border follows the phase estimated from the Split segment of Xmas
Demo. A write to `$C034` takes effect two cells before the picture cell
at the same scanner count. The tick precedes its write, so the renderer
samples the color three ticks after deciding whether a cell shows the
picture or the border. This preserves SHR and legacy fetch timing.
Cycles 0 through 4 finish the preceding row before CRT settling and frame
publication.

In a host replay of the stock-speed Multitini Split trace, the settled
blue/white and white/red joins moved from x=272 and 528 to x=224 and
480. The 704-dot canvas shows 224 blue, 256 white and 224 red dots.
The two outer stripes each lose 32 dots. The replay checks the display
phase against Multitini. A physical IIgs capture still needs to verify it.

Native IIgs text, borders, Flood and indexed legacy graphics use the
16 master colors in [Apple IIgs Technical Note 63, Table 1](https://apple2.gs/technotes/tn-iigs-063/).
Light green (index `$C`) is `$1D0`. The optional IIe and synthetic VidHD
borders retain `$0D0`. SHR uses its own RAM palettes.

Native IIgs DHGR rotates each four-bit color code into the GS palette.
The host test checks all 16 colors in both cells of an AUX/main pair
before and after leaving native IIgs mode.

Legacy and SHR use the same 640-dot width on the IIgs. The renderer
expands each 14-dot legacy cell to 16 display dots as it arrives, even
when the whole frame uses legacy video. It weights adjacent colors by
the area each covers, rounded to sixteenths. SHR keeps its native dots.

The renderer tracks horizontal CRT settling across frames. It samples
`$C029` bit 7 six slow cycles before column zero and counts each source
line once, including blanking. The estimated initial shift is left by
nine 320-mode dots on entry to SHR and right by the same amount on return
to legacy. Each line retains 53/64 of the previous error. The renderer
shifts each row when its right border arrives. A late switch in blanking
can still move the top of a single-mode picture. The size and duration
of the shift are estimates from CRT photographs.
Synthetic VidHD and Apple IIe rendering stay separate.

`python scripts/test_iigs_video_renderer.py` replays captured record formats
on the host with synthetic pixels. It checks the full width of legacy
and mixed rows, early reversals and repeated lower-border writes.
Switches two lines before the picture leave 198/16 dots of shift on
line zero in either direction. A 40-line lead leaves no visible shift.
In the line-zero test, a legacy-to-SHR switch moves the first active
dot from x=32 to x=14 even if legacy returns only in the last active cell.
The reverse switch moves the first expanded legacy dot to x=50.
Physical CRT measurements and CPU1 headroom during mixed raster effects
still need verification on the card.

A gap invalidates the in-flight frame. A later snapshot can recover control
state, but it cannot reconstruct a lost RAM write. That data needs a host
redraw; no GS DMA rescan is permitted. Tests and board reports must keep
control recovery separate from complete memory recovery.

A ring-full gap can precede older records still in the capture FIFO
or egress staging. Native recovery therefore skips the first locked frame
boundary after a gap and consumes at least 4160 timed records before
accepting another boundary. This exceeds the 4096-entry capture FIFO, the
16-entry egress stage, and the small packing queues. An old state snapshot
cannot clear recovery early. If those queue sizes change, review this bound.
Reset or loss of phase clears the recovery count; another gap restarts it.

## Recovery after a full FIFO

On a B1 ROM 01 with dev20, RGB kept updating while HDMI repeated an old
screen. The HDMI frame counter kept advancing at 59.94 Hz. Two UART
reads of `$4000009C` returned the same record count (`$22A12C14`) while
the gap count at `$400000A0` rose from `$09501D06` to `$095C705F`.
All 4,096 sampled ring entries held zero. These observations identify
where capture stopped. They do not identify the first dropped record.

Capture drains both pending records before it writes one zero marker
into the FIFO. That marker covers any new physical write it displaces.
Capture holds direct writes until the marker enters the FIFO and retries
lost GS state updates. A full DDR ring still has its own gap rule. The
writer reserves space for the gap and drains a batch before another gap.

`python scripts/test_vtw_video_path.py` stops the simulated DDR reader
until a GS snapshot fails, then resumes the reader. The test checks that
the writer drains the FIFO, delivers the retried border value and sends
the next update. It does not repair earlier lost screen writes.
