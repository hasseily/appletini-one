# Apple scanner timing

## Renderer fault on a physical //e

On F1.4.0dev31 a PAL //e in TURBO mode stopped updating the Apple
picture. The user had set brightness to 45%, contrast to 130% and gamma
to 0.50. The menu and HDMI continued at 50 Hz. After Ctrl-Open-Apple-Reset
the Apple PC stayed at `$C7BE`. The ring producer held at `0x18C08` and
the consumer at `0x18C10`, leaving only the reserved eight bytes.

JTAG showed CPU1 in `Xil_DataAbortHandler`. The saved PC `0x2000B5F0`
follows the final barrier in the PL310 row clean for slot 2, row 149.
DFSR `0x1C06` indicates an asynchronous external write abort. The saved
PC and DFAR do not identify the exact failing write. Resetting the Apple
leaves the ARM handler running.

Dev32 draws into private cached buffers and copies completed rows into
uncached shared slots. CPU1 finishes the copies before it publishes the
slot. The renderer no longer writes PL310 maintenance registers. If CPU1
aborts again, run `:vtw status` before cycling power. CPU0 reports the
saved PC, DFSR and DFAR from shared memory.

For a board check, repeat the PAL TURBO session with the same controls.
Check that `n` and `ring recs` advance, that gap counts stay steady, and
that Ctrl-Open-Apple-Reset completes a SmartPort boot. Also check moving
graphics and SHR for frame drops. The original capture only covers dev31.

## Scanner phase

On a physical Apple host, `apple_timing_gen` advances once per
`ab_read.sss_en` strobe from the PHI0 sampler in `apple_bus_wrapper`.
The counter uses 65 cycles per line and 262 NTSC or 312 PAL lines per frame.
VBL starts at line 192. The same line and cycle feed capture timestamps,
MouseCard VBL, the HDMI activity pulse, and vTW scanner reads.

Synthesized `$C019` RDVBLBAR changes one native cycle after the raw counter,
as on a //e: VBL starts at 192:1 and ends at 0:1. The vTW status path and the
ONE//e `onee_video_vblank` signal both apply this lag. Floating-bus reads use
the scanner position two cycles before the raw counter.

Apple RES# must neither stop this counter nor force it to frame zero.
The old `apple_top` connection seeded line 0, cycle 0 when RES# rose and
cleared the VBL phase lock while RES# stayed low. CTRL-RESET could therefore
shift both the scanner phase and the next VBL pulse.

The physical-host path now keeps its counter and phase lock through both
RES# edges. The first boot-ROM `CMD_VBL_START` after FPGA reset still
calibrates the counter to line 192, cycle 15. Later commands keep that phase.
The existing physical activity guard allows a fresh calibration after the
host clocks stop, so a host power cycle still works while the FPGA stays on.
Changing between physical PHI0 and the ONE//e virtual clock also allows a
fresh calibration. ONE//e keeps its existing frame-zero seed and calibration
reset on virtual CPU reset.

PAL Accurate Composite and PAL Accurate TV stay saved when the live timing
is unknown or NTSC. The renderer uses Composite Monitor until it detects PAL,
then applies the saved mode. This includes ONE//e startup with PAL selected.

Run `python scripts/test_apple_timing_reset.py` for the reset regression.
It compiles the production PHI0/RES# sampler, activity detector, and timing
counter with the timing wiring and reset block extracted from `apple_top`.
It checks NTSC
and PAL timing through repeated resets, active-display and frame boundaries,
a reset held for more than one frame, reset with PHI0 stopped, and later ROM
commands. It also checks calibration after host clock loss, ONE//e reset
behavior, and return to physical PHI0.

## Video tab picture controls

Left and Right adjust a value. Return restores the selected value to its
default. The main settings file and profiles store all three as integers.

| Setting | Range | Step | Default | File key |
| --- | --- | --- | --- | --- |
| Brightness | −100% to +100% | 5% | 0% | `video.brightness` |
| Contrast | 0% to 200% | 5% | 100% | `video.contrast` |
| Gamma | 0.50 to 2.50 | 0.05 | 1.00 | `video.gamma` in hundredths |

The controls affect the Apple picture and its optional border in both color
and monochrome. They leave the menu, bezel and status overlays alone. Full
output screenshots use the settings of the captured frame. Raw Apple
screenshots keep the source pixels.

With **Outside ring** set to **Flood**, the fill uses the last border
color of the frame. Dev32 applied scanlines to the fill but stopped the
tone table and pixel mask at the border. At 45% brightness, 130% contrast
and gamma 0.50, a black border became dark gray (RGB565 `0x18C3`) while
the fill stayed black.

The compositor now filters that one color for ghosting, blur and glow
before it draws the fill and its scanlines. A captured border keeps its
individual raster colors. The FPGA applies the same tone table and pixel
mask across the full output in Flood mode. The pattern stays anchored at
the visible top left of the border when Flood changes. The compositor
extends the pattern back to the screen edges and saves the phase with
each frame for screenshots. The picture crop and UI exclusions stay unchanged.
Run `python scripts/test_display_scaling.py` to check all four edges in
legacy, interlaced, flip-merge, SHR and native IIgs video.

The ARM builds an RGB565 table when the settings change. It applies contrast
around mid-gray, adds brightness, clips to the channel range and raises each
level to the power of 1/gamma. Higher gamma brightens midtones. The ARM
writes 64 words per free output slot when that slot needs a new table.
The display uses three dual-clock block RAMs, one for each color channel.
The frame mailbox selects the slot at vertical blank. The table lookup
shares the existing four pixel clocks with mask processing and runs before
mask attenuation. Neutral settings bypass the lookup.

Use matching FPGA and ARM builds. The ARM checks for `TON1` at framebuffer
offset `$28` and skips the adjustment on older FPGA builds. A write to this
offset supplies slot bits 23–22, index bits 21–16 and RGB565 bits 15–0.
Mask control bit 8 enables the lookup and bits 10–9 select the slot.
Bits 13–12 and 18–16 hold the horizontal and vertical mask phases at
screen zero in Flood mode. They are zero for a normal viewport. The
horizontal phase repeats every three pixels. Six rows cover both the
three-row grid and two-row shadow mask.

The pixel simulation checks one pixel per clock and four clocks of latency.
With Flood phase offsets, the isolated block routed at 148.5 MHz on the
XC7Z020-2 with +3.341 ns setup slack and +0.098 ns hold slack on internal
paths. This test omits top-level routing and clock skew. Full-design
timing and physical display checks remain separate.

## ONE//e legacy flicker on F1.3.9

With ONE//e in NTSC and the legacy picture visible at 1920×1080, the 1 MiB
Apple video capture ring reached 1,048,560 bytes in use and reported gaps.
The HDMI scanout underrun and AXI read error counts stayed flat. The ARM
consumer previously released ring space only at the end of a drain. It now
releases processed records in increments during long drains and retains any
records that still need lookahead. This change alone did not stop the gaps
in an HGR menu test on the board.

The composite NTSC renderer now selects its lookup table once per cell and
keeps the phase and signal history local until it has emitted the cell.
Capture checkpoints poll the CGA raster only when CGA graphics capture is
active. The CPU1 main loop still checks for changes to the CGA mode.

On the same ONE//e, the F1.3.9dev24 candidate rendered 3,362 frames over
56 seconds of NTSC tests. The HGR launcher ran at 1920×1080, and Ultima V
ran at 1920×1080 and 1024×768. The samples recorded zero new capture gaps,
renderer resyncs, HDMI underruns, or AXI read errors. The highest sampled
ring occupancy was 624 bytes. These checks measure the board counters.
