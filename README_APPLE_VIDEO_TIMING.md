# Apple scanner timing

## FATDOG MAGIC on a PAL //e

FATDOG MAGIC's Brooks SHR-3200 320i pictures use format `0x10C`.
CPU1 reads both fields from memory and weaves AUX and MAIN into one
640×400 picture. This mode does not wait for a second refresh. CPU1 can
hold the same picture while CPU0 redraws the effects, border and overlays.
The `apple_fps` counter counts those draws, even on a paused slide.

On F1.4.0dev35, CPU0 took longer than the 19.97 ms refresh interval.
When the picture stayed still, CPU0 waited for scanout to latch each
draw and missed every other refresh. The old `:comp stats` reported
one quarter of the elapsed time because the timer macro expanded to
`cpu_clock / 2` inside another division. The table corrects the old times.

| ALBUM0088 paused, median of 152 samples over 60.4 s | dev35 | ARM test with dev35 FPGA |
| --- | ---: | ---: |
| HDMI refresh rate | 50.08 Hz | 50.08 Hz |
| Apple picture draws per second | 25.04 | 50.08 |
| Apple draw | 17.63 ms | 8.15 ms |
| Whole composite | 21.08 ms | 11.56 ms |

The same PAL //e ran both tests at TURBO, 1920×1080, 2× scale, Medium
ghosting, Light blur, glow off and Medium scanlines. Neither sample
window added scanout underruns. A separate 30-second check with
`:status` counted 1,502 Apple draws and 1,502 HDMI refreshes on the
test build. On the board, 128 source samples and
both output rows at each point matched across builds. During slide
changes some draws still took up to 40 ms. These tests cover PAL only.

CPU0 now reuses a row of ghosting history once every RGB channel
matches the source and the claimed SHR frame sequence still matches.
It keeps blending rows with a visible trail. It also keeps applying
blur, glow and scanlines on each draw. Mutable override pictures bypass
reuse. Medium and Strong scanlines use packed RGB565 shifts and masks.

Run `scripts/test_video_smoothing.py --neon` and
`scripts/test_fb16_video_copy.py --neon` with Python to check the ARM
paths. The first compares repeated draws with full recomputation through
ghost fades. The second checks all 65,536 RGB565 colors at each dim level.

## Per-pixel ghosting

The first draw after a reset seeds the history with the source RGB and
a fixed decay rate for each pixel. Each row has its own seed and repeats
the same pattern on every reset. The high byte of each history pixel
holds the rate, so the ARM reads it along with the color.

Only the dim end of a trail varies. When the brightest channel falls
between 4 and 31, about three quarters of the pixels use the normal
rate. One eighth fade faster and one eighth fade slower. At Medium
the three rates retain 59, 60 or 61 parts out of 64 per draw. Each
pixel uses one rate for all three channels. The bright and middle
stages, cutoff below 4 and uniform Flood color keep their prior
behavior. A still image keeps its original color.

To see the difference, move bright text or sprites over black. The
trailing edge should fade unevenly without any flicker in a stationary
picture. The scalar and NEON tests check all three strengths through
48 draws of a white-to-black transition, with and without blur and glow.

## Progressive SHR on a PAL //e

CPU1 writes each progressive SHR source line twice. With effects on,
CPU0 reads the line from uncached DDR once and blends each copy with
its own history. Either row can finish fading first. CPU0 still reads
both fields for interlaced pictures and every row for override frames.

Both uniform and variable decay took 33 ARM instructions per eight
pixels in the first two JTAG builds. Keeping the input row intact
removed one vector store. The final NEON loop uses 32 instructions,
including two vector loads and one vector store.

Both JTAG builds ran STARFALL on the same PAL //e at the 26 MHz
override with Strong per-pixel ghosting, Light blur, glow off and
Medium scanlines. The two runs used different stretches of gameplay.

| STARFALL during play | Before sharing reads | With shared reads |
| --- | ---: | ---: |
| Sample duration | 30 s | 35 s |
| Apple draws / HDMI refreshes | 1,364 / 1,503 | 1,752 / 1,752 |
| Apple draws per second | 45.46 | 50.08 |
| Median Apple draw | 17.34 ms | 14.05 ms |
| Median whole composite | 20.78 ms | 18.27 ms |

We then switched the same build to TURBO and sampled another 35 seconds
of play. The effect settings stayed the same. The game can run several
logic steps per draw. The compositor keeps drawing between game frames
so the trails continue to fade.

| STARFALL with shared reads | 26 MHz | TURBO |
| --- | ---: | ---: |
| Game frames per second | 25.70 | 30.47 |
| Game logic steps per second | 30.47 | 30.44 |
| SHR source frames published per second | 50.08 | 46.97 |
| Apple draws per second | 50.08 | 50.05 |
| Apple draws / HDMI refreshes | 1,752 / 1,752 | 1,752 / 1,753 |
| Median whole composite | 18.27 ms | 18.20 ms |

TURBO drew about one game frame per logic step. CPU1 published fewer
SHR frames than the compositor drew, so some draws reused the last
source. Neither sample added scanout underruns. These tests cover PAL only.

Run `python scripts/test_display_scaling.py` to check the read count.
The host test counted 200 source reads for a new progressive picture,
400 for interlace or a mutable override, and zero on a settled redraw
of the same claimed picture.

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

### Saved vTW and the DIX menu

On a PAL IIe with a B1 running F1.4.0dev35, the French Touch DIX menu
switched to page 2 near line 184, cycle 19 on a native boot. Enabling vTW
after that boot kept the switch near 184:20. Both displays scrolled smoothly.
Starting the card with vTW already enabled could leave the Chat Mauve Eve
CRT flickering while Appletini looked right. Turning vTW off and resetting
only the Apple then put the switch at 117:7 on Appletini while the CRT
looked right. In another bad capture it landed at 206:6. The ticker on
lines 185–191 moved by alternating steps of zero and seven pixels instead
of three and four.

The old startup hold stopped the physical CPU at the machine ID report.
The first VBL measurement then read vTW's own scanner through `$C019`.
The patched C8 ROM now has the physical IIe measure motherboard VBL after
the aux and ID reports. CPU0 waits for `CMD_VBL_START` (`$05`) before it
takes the bus. A prompt timeout, including **Never**, still lets the native
IIe send that calibration before handoff. A native boot with vTW off keeps
its usual single sync. The B1 reset sequence stays unchanged.

Run `python scripts/test_vtw_boot_start.py` for ROM timing and takeover
order, and `python scripts/test_iigs_bus_safety.py` for the timeout case.
To check the change on hardware, start the card with vTW saved on. Check
the ticker on both displays, then disable vTW and use Ctrl–Open Apple–Reset
without restarting Appletini. Both displays should keep the smooth scroll.
The captures above predate the fix.

### PAL mode and reset checks

PAL Accurate Composite and PAL Accurate TV stay saved when the live timing
is unknown or NTSC. The renderer uses Composite Monitor until it detects PAL,
then applies the saved mode. This includes ONE//e startup with PAL selected.

Run `python scripts/test_apple_timing_reset.py` for the reset regression.
It compiles the production PHI0/RES# sampler, activity detector, and timing
counter with the timing wiring and reset block extracted from `apple_top`.
It checks NTSC and PAL timing through repeated resets, active-display and frame boundaries,
a reset held for more than one frame, reset with PHI0 stopped, and later ROM
commands. It also checks calibration after host clock loss, ONE//e reset
behavior, and return to physical PHI0.

## Video tab picture controls

Left and Right adjust a value. Return restores the selected value to its
default. The main settings file and profiles store all four as integers.
Black Level sits beside Brightness. In the compact menu, brackets mark
which of the two controls you can adjust.

| Setting | Range | Step | Default | File key |
| --- | --- | --- | --- | --- |
| Brightness | −100% to +100% | 5% | 0% | `video.brightness` |
| Black Level | −25% to +25% | 1% | 0% | `video.black_level` |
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
mask across the full output in Flood mode. The pattern starts at the
first visible pixel at the top left of the border. The compositor
extends the pattern back to the screen edges and saves the phase with
each frame for screenshots. The picture crop and UI exclusions stay unchanged.
Run `python scripts/test_display_scaling.py` to check all four edges in
legacy, interlaced, flip-merge, SHR and native IIgs video.

The ARM builds an RGB565 table when the settings change. It applies contrast
around mid-gray, adds brightness, clips to the channel range and raises each
level to the power of 1/gamma. Higher gamma brightens midtones.

Black Level then shifts each channel by the selected percentage of its
remaining distance to white. Positive values lift black. Negative values
darken shadows and clip the darkest shades to black. White stays fixed.
At the settings in the Flood example, −10% brings the border and fill back
to black. At 0%, older profiles keep their original colors. The table
rounds each channel once to RGB565, so adjacent steps can look alike.

The ARM writes 64 words per free output slot when that slot needs a new table.
The display uses three dual-clock block RAMs, one for each color channel.
The frame mailbox selects the slot at vertical blank. The table lookup
shares the existing four pixel clocks with mask processing and runs before
mask attenuation. Neutral settings bypass the lookup.

Use matching FPGA and ARM builds. The ARM checks for `TON1` at framebuffer
offset `$28` and skips the adjustment on older FPGA builds. A write to this
offset supplies slot bits 23–22, index bits 21–16 and RGB565 bits 15–0.
Mask control bit 8 enables the lookup and bits 10–9 select the slot.

F1.4.0dev38 restores the dev36 mask size at 1×, 2× and Max. Each aperture
grille stripe spans one output pixel, with an RGB repeat every three
columns. The shadow mask shifts by one column on alternate output rows.
The LCD grid dims every third output column and row. Full output
screenshots use the same pitch and phase as the display.

The dev37 FPGA reports `MSK2` at offset `$2C`. Dev37 set mask control
bit 11 at 2×, which doubled stripe width and spacing. Dev38 leaves it
clear at every picture size. Bits 14–12 and 19–16 hold the X and Y
phases in output pixels. For the 1080p Flood capture with a border at
(344, 92), the phases are 1 and 4. The aperture grille control word
for tone slot 2 and one UI exclusion changes from `0x00044D11` to
`0x00041511`.

Run `python scripts/test_video_pixel_mask_rtl.py` to check one pixel per
clock and four clocks of latency. `scripts/test_video_pixel_mask.py` and
`scripts/test_screenshot_service.py` check the software and PNG pixels.
In dev37 the isolated mask and its configuration block routed on
the XC7Z020-2 with +2.410 ns setup and +0.098 ns hold slack on internal
pixel paths at a 6.733 ns clock period. All 457 mask bits and eight
frame-counter bits met their crossing bounds. This check omits top-level
routing and clock skew. Full-design timing and physical display checks
remain separate.

### Dot Mask

Choose **Video → Pixel mask → Dot Mask** after LCD grid. Profiles store
`video.pixel_mask=DOT`. F1.4.0dev39 skipped this mask at 1× and used
a fixed 2×2 tile at 2×. From dev40 the pattern follows the picture.
At 1× the base tile retains 100% and 81.25% of the channel values on
its top row and 87.5% and 75% on the bottom. Dev40 doubled each shade
at 2×. Dev41 centers the four brightest pixels of each 4×4 tile and
dims its corners to soften the outline. The picture still contains
280×192 tiles in legacy video and 320×200 in SHR and native IIgs video.

The 2× tile keeps these fractions of each channel before rounding to
RGB565. The top and bottom edges stay brighter than the sides so that
the dots look slightly taller than they are wide.

```text
 9/16  14/16  14/16   9/16
13/16  16/16  16/16  13/16
13/16  16/16  16/16  13/16
 9/16  14/16  14/16   9/16
```

Selecting 1× always gives a 2×2 tile. Max and a request for 2× use the
largest picture that fits. The table gives the tile size in output pixels.

| Output | Legacy | SHR and native IIgs |
| --- | --- | --- |
| 1024×768 | 2×2 | 2×2 |
| 1200×800 or 1360×768 | 4×4 | 2×2 |
| 1280×1024, 1680×1050 or 1920×1080 | 4×4 | 4×4 |

On dev42, CPU0 applied Dot Mask while drawing each frame. On a physical
Apple //e at 1080p, PAL and 2× with light blur, glow and ghosting, the
median frame time rose from 12.62 ms with the mask off to 19.06 ms with
it on. The test sampled 32 frames on, 64 off and 32 on again. The card
kept up with all 740 refreshes across those intervals. The mask left
about 0.91 ms of the 19.97 ms frame interval for other work.

From dev43, CPU0 draws the same RGB565 pixels with Dot Mask on or off.
It still applies scanlines. The FPGA applies tone and then shades the
picture and border as the display reads each pixel. Flood and clipped
borders keep the dots aligned to the Apple picture. Full output PNGs
replay tone and shading from the captured slot. Raw Apple screenshots
keep their source pixels.

The FPGA reports `MSK3` at framebuffer offset `$30`. Each slot uses
mask control bits 2–0 for the mode. Only Dot Mask (4) sets bit 11 at
2×. The other three masks keep their dev38 pitch. The third mode bit
brings the number of active mailbox bits to 458. An ARM build from
dev43 skips Dot Mask if it cannot read `MSK3` on an older FPGA.

Run `python scripts/test_display_scaling.py` to check every RGB565 input,
compare 88 pairs of ARM frames byte for byte and check the final pixels
against an independent mask calculation. These checks
cover all six resolutions at Max, 1× and 2×, including clipped borders,
tone, scanlines and text overlays.

## DVI pixel alignment

Through dev43 the FPGA delayed the framebuffer FIFO read by one pixel
clock. A test row starting with 1, 2, 3 and ending with 1919, 1920 came
out as 1, 1, 2 through 1918, 1919. That shifted the picture one pixel
right under the mask. Full output PNGs kept the correct pixel positions.

From dev44 the FIFO advances on the same edge that the mask samples each
active pixel. Run `python scripts/test_video_pixel_mask_rtl.py` to check
three rows at the DVI outputs with the Xilinx FIFO model. The test checks
both ends of each row and all repeated low color bits.

## Vertical bands in SD Card Remote Mounting

On F1.4.0dev35 the live 1920x1080 framebuffer at `$3E000000` contained
eight-pixel stripes starting on row 146. The repeating 32-bit words
matched USB string descriptor requests. For example, the last pattern
was `$80 $06 $0302 $0409`. The scanout underrun counter stayed at 54,344
across 2,700 frames. The card reported zero AXI read errors and zero
USB storage failures during the check.

The menu fill kept its color in NEON registers d16 and d17. A USB setup
interrupt reused those registers to record the four request fields.
The BSP saved only integer registers, so the fill continued with the
USB values. Remote mounting leaves the same picture on screen until a
redraw. The bands can last through a copy even if they start at USB
enumeration.

The frontend now saves d0 through d31 and FPSCR around the interrupt
dispatcher. The IRQ stack grows from 1 KiB to 4 KiB. With pyelftools and
Unicorn, run `python scripts/test_frontend_irq_context.py frontend.elf`
to interrupt a fill in the linked ARM code. Add `--expect-corruption`
for the dev35 comparison. For a hardware check, enter remote mounting
several times, let the host enumerate and inspect the screen before and
during a copy. Eject the disk on the host before exiting the menu.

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
