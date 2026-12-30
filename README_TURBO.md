# vTW TURBO

The fixed presets reach **33 MHz** on the 65C02 and **44.4 MHz** on the 65816.
Check **Enable TURBO speed** in the TransWarp tab to add **TURBO** after the
fastest fixed preset. USB speed-up can then step from that preset to TURBO,
and speed-down returns to it. You can also select TURBO over UART with
`vtw speed turbo`. The checkbox defaults to off, and profiles store it as
`vtw.turbo.enabled`. Turning it off while TURBO is selected sets either CPU
to 33 MHz.

The 1 MHz toggle and optional slug toggle return to the selected TURBO
setting when released. Profiles store `vtw.speed.mode=3`; existing mode
values keep their meanings. The checkbox rows pair Enable TURBO speed with
the slug debug key, Ignore $C074 with Disable DiskII Acceleration, and Slow
Floating bus with Slow Paddles/joystick.

USB joystick and paddle setup is under **USB > Joystick / Paddles**; see
[the joystick guide](README_USB_JOYSTICK.md).

## Execution and memory

The existing four-clock memory path remains in place for modes 0–2.
A TURBO shadow-read miss issues RAM from the lookup stage, avoiding a
second route stage. The shared fabric clock stays at about 133 MHz.

`vtw_turbo_cache.sv` adds three independent stores:

- A 32-entry address table holds write mappings for 256-byte pages.
  Only shadow-backed pages outside `$C000–$CFFF` enter the table.
  A store can hit this table without a byte-cache hit. Reads use the
  page tags on the cached words.
- A 256-byte distributed-RAM cache holds 64 aligned four-byte words.
  A shadow read fills all four bytes through a real 32-bit BRAM port.
  Its index folds high address bits into low bits to reduce collisions
  between code and buffers. Logical tags identify words; physical-page
  tags make byte-write snoops independent of address-table eviction.
- A 512-byte direct store holds zero page and the stack (pages 0 and 1)
  as 128 four-byte words in distributed RAM. The address itself selects
  the word, so these pages never evict each other and no longer compete
  with code and data for the word cache. The index includes page bit 8.
  Translation preserves the offset, so each word needs just one bank bit
  to distinguish main from auxiliary RAM under ALTZP. Higher RamWorks
  banks bypass shadow RAM. The store uses the word cache's invalidation
  rules. Code in these pages gets no prefetch.

The //e 65816 and 65C02 share the primary fabric read port. The
65816 also has 512 bytes for zero page and stack and 1 KiB of tagged
words on the shared clock. A shadow RAM miss returns the whole word
to that cache. A hold, remap or host write cancels a pending fill.
On an aligned program read the //e can also install the following shadow
word in a spare write slot. After a data hit or a posted store, the second
read port fetches the word at PC again. Stores that could change that word
force a fresh lookup.

In //e TURBO and IIgs Max (TURBO), the 65816 can take the first address
byte with its opcode. Absolute and long modes can fold this read.
Direct-page modes also require a zero low byte in D. The CPU checks D
and interrupts when it accepts the opcode. The first 512 bytes of bank
zero, I/O, controller replies, fixed speeds and slow cycles keep the
two reads separate.

When the opcode ends a four-byte word, the second L0 port can supply
the first byte of the following word, even across an eight-byte line.
The CPU saves that byte and its tag check with the opcode word's bank
and address. It checks that address again on use. A cache flush, a
conflicting write or a pending spare fill cancels the saved byte.
The fold never crosses a 256-byte page or requests a fill.

The //e caches whole words in RAM and shadow ROM. On the IIgs a RAM
hit supplies the whole word. A ROM hit requires a separate valid bit
for the next byte. The CPU checks that bit on the same probe as the
opcode. It keeps the first internal C3 claim and the mapped `$CFFF`
release on the controller path. Each accepted fold
counts as two guest cycles for the IIgs retired-cycle counter or the
//e Disk II timer.

Native 65816 reads can fill tagged words from installed PSRAM banks.
The controller still handles all native stores and drops a matching word
from the CPU cache. Changing the RamWorks size flushes the mapping.
A selector outside the new range returns to base AUX, keeping RamWorks
writes out of native memory.

The IIgs uses the CPU cache for private RAM and the installed ROM,
including mapped ROM aliases. Its 2 KiB controller ROM cache handles
local ROM misses. The GS writes low RAM through a one-byte register
and queues up to four expansion stores for its two eight-byte lines.
A store updates or drops the matching CPU cache entry at retirement.
A read miss waits for older stores. The CPU merges partial lines before
it sends them to the controller.

The GS keeps the two CPU lines across shadow display stores and reads of
`$C000`, `$C011–C01F`, `$C02E–C02F` and `$C061–C063`. The motherboard
still supplies each status byte. Mapping changes, DMA, other devices
and loss of free execution drain the lines. See the
[GS bus rules](README_IIGS_SAFETY.md#gs-accelerated-video-and-ram-ordering)
for mirrored writes.

Both hosts use the same 4 KiB direct-mapped L2. It indexes 512 eight-byte
lines by physical PSRAM address after bank selection. On the //e, reads
check it after a miss in the eight-byte line buffer. Dirty lines still
write back to PSRAM. The controller clears all 512 tags on entry and
after an ARM DMA hold. It sends reads straight to PSRAM during the clear.
In XSim, a cold pair of reads at `$02:6010` and `$03:6010` took 108 fabric
clocks with the L2 and 102 without. Both addresses use the same CPU cache
slot. Repeating the pair 100 times took 4,800 clocks with the L2 and 10,320
without. The L2 eliminated all 200 warm PSRAM reads.

On the IIgs, CPU refills, paced byte accesses and SmartPort DMA
share this cache. A completed PSRAM read or write replaces the indexed
line. SmartPort holds partial writes separately until the end of a line
or block. Aborting a partial write leaves the clean copy intact.
The L2 survives I/O, map changes and native handbacks. Takeover clears
its tags while the FPGA clears the low banks. ROM, low RAM and the
private video copy use separate storage.

A 65C02 TURBO cache hit takes two fabric clocks. The first captures
the byte or write mapping and its tag. The second checks the tag and
completes the CPU cycle. A writable address hit commits its byte to
shadow BRAM on that edge.
The captured store selects the bank and byte lane early. The BRAM enable
waits for retirement, so a pause, remap or host write can still block the
store on that edge. The copy engine checks permission as it enters its
shadow write state and uses the same event for the write and invalidation.
Video and overlay writes use the direct renderer path described below.
The word cache snoops every CPU shadow write. It updates a byte only
when its physical read page matches the write page; this preserves distinct
RAMRD and RAMWRT banks and self-modifying code.

Every `$Cxxx` access takes the original path. Changes to the full translation
state invalidate both caches; harmless I/O polling retains cached RAM.
This preserves soft-switch ordering, language-card double-access rules,
and C8 ROM ownership. ARM shadow writes, RAMWorks DMA hold requests, resets,
mode changes, and changes to write-through policy also invalidate caches.
PSRAM and private-card responses never enter the 65C02 word cache.

### Extended-memory transfers

While vTW owns the Apple bus, PSRAM now admits each fixed eight-byte request
as soon as the service can accept it. Native bus operation keeps its bounded
admission window. Bus handback drains accepted work and the driver's CE-high
rest during the existing release guard before native reads resume.

The [AMEM copy/fill API](README_MEMORY_API.md) now submits each descriptor to
an FPGA engine. Copies and fills use shadow BRAM directly and retain PSRAM
source and destination lines in the engine. ARM no longer moves each word
through registers or a DDR buffer. Aligned shadow transfers use four-byte
accesses; partial PSRAM writes preserve bytes outside the destination range.
The API still holds the CPU for the batch and invalidates its caches.

In real-driver simulation, 32 PSRAM reads took 1,022 fabric clocks with vTW
ownership versus 4,042 clocks under native admission. This measures the
scheduler alone; it is not an application or hardware speed rating. The
largest observed handback drain was 45 clocks, within the 130-clock release
guard used by the test.

Run `python scripts/test_psram_owned.py`,
`python scripts/test_vtw_copy_engine.py`, `python scripts/test_memory_api.py`,
`python scripts/test_memory_api_hw.py`, and `python scripts/test_vtw.py` for
the transfer, reset, ownership, and CPU regressions.

The CPU keeps one set of architectural registers when modes change. TURBO
can retire ordinary implied and accumulator instructions at opcode fetch,
fold indexing into operand handling, and omit safe branch, indexed-access,
read-modify-write, and stack dummy cycles outside I/O. Actual stack accesses,
decimal correction, interrupts, WAI, and STP keep their required semantics.
JSR still fetches its high operand after the stack writes, including when
those writes modify the instruction itself. A false or unconnected CPU `turbo`
input selects the original cycle-exact behavior. Each instruction samples
TURBO permission at fetch; a slow request can cancel later shortcuts.

Both shadow ports now read aligned 32-bit words while retaining scalar byte
accesses. Aligned ARM packed reads/writes use one RAM access per word;
unaligned transfers retain the byte fallback. No decoded instruction/block
cache or ARM CPU translator is included.

## Timed I/O

Real bus transactions keep their electrical timing. `$C074`, per-region slowdowns, native Disk II accesses,
and Disk II write mode still take priority over the selected speed.

The private Disk II no longer forces 33 MHz while its motor spins. Each accepted
CPU step reports the number of classic cycles it represents, including
omitted cycles. The controller replays those ticks before the next access;
WOZ track data and weak-bit state must be ready before replay advances.
This retains the virtual bit-cell ratio without restoring idle CPU work.
Native accesses and Q7 write mode still force 1 MHz.

## Video writes

TURBO sends each video/overlay write directly into the ordered capture stream
at fabric speed. Renderer backpressure remains lossless. A separate BRAM
mirror retains the latest byte for each dirty motherboard address and drains
through the existing physical bus engine. Repeated writes may coalesce on
the motherboard; Appletini's renderer receives every accepted write.

The mirror accepts one byte per clock and holds it for one clock before
writing the BRAM. Drain checks include both the new byte and the held byte.
Each page has separate writer and scanner bits in distributed RAM. A
difference marks the page dirty. The scanner clears the flag on selection
unless a simultaneous write sets it again. The active flag follows the
same rule for active writes only. Counters track dirty pages per bank and
active pages across both banks.

`scripts/test_vtw_video_path.py` matched the reference for 1,338,990
clocks, including all 512 pages dirty at once. Standalone Vivado 2025.2
synthesis used 265 LUTs and 121 registers, down from 3,027 and 1,162
with the same input register. Both versions used 36 BRAM tiles.

On ONE//e and physical //e hosts, TURBO now separates renderer capture from
physical mirror urgency. Text/lores and MAIN HGR pages that the current
display mode does not use remain dirty in bank-tagged mirror RAM. Ordinary
I/O and RAMWRT changes can proceed without draining those inactive pages.
Every write still reaches the renderer, including hidden-page drawing.
Mixed mode retains text, and 80STORE keeps display page selection on page 1.
AUX graphics/SHR, paged MAIN SHR, armed overlays and the legacy Li control
holes retain conservative immediate mirroring. Physical II/II+ hosts retain
the immediate policy because their motherboard cannot steer AUX with //e
soft switches. All classic speed presets retain their existing write path.

Display-mode changes, card ROM/DEVSEL entry, RamWorks bank changes, speed
changes, ARM memory holds and handback drain the deferred banks first.
The flush saves the actual physical bank switches, writes each dirty bank,
and restores RAMWRT/PAGE2 before the waiting access resumes. It never changes
80STORE, HIRES or RamWorks switches. Renderer frame records retain the saved
switch values during this temporary steering. Apple RESET retains the existing
behavior of discarding queued mirror data.

When a mirror is pending, Cxxx accesses check video exposure after capturing
the CPU address and before applying any I/O side effect. This keeps the low
address-bit decoder off the wide capture enable. Only pending-video I/O gains
one fabric wait state; RAM and cache accesses keep their existing latency.

The integrated test writes 1,024 bytes before the physical copy has finished.
The bus remains owned until the final physical write and bank restoration finish.
Mirror cycles do not overwrite newer direct records in the renderer.
Motherboard video can lag the local display and omit intermediate values;
use a classic preset when those physical raster effects matter. The same
direct path removes the synthetic 1 MHz video bottleneck in ONE//e mode.

The mode-aware regression writes MAIN and AUX `$08DF` in full-screen DHGR,
switches RAMWRT and reads `$C020` without issuing a physical mirror write;
the renderer already holds both updated bytes. A later display-page switch
must flush both banks before it reaches the bus. Other cases cover hidden
graphics, mixed text, renderer backpressure, all classic speed codes, TURBO
exit/re-entry during a stalled write, and ARM holds or aborts between private
and physical switch updates. The focused
policy and bank-sync benches run through `scripts/test_vtw_video_policy.py`
and `scripts/test_vtw_video_bank_sync.py`. These are simulation checks;
physical-board validation is still pending.

The TURBO counters (fabric clocks, CPU steps, classic cycles, cache hits
and misses, invalidations, Disk II and video waits) and the `vtw perf`
command left the card image on December 23, 2026. The vTW core and its
bus engine hold no debug counters or traces now. The benches count core
cycles, bus cycles, posted writes and bus faults with two bench-side
monitors, `hdl/sim/vtw_core_probe.sv` and
`hdl/sim/vtw_bus_engine_probe.sv`.

Direct TURBO video writes now enter through a registered admission state.
Address classification and shadow writes finish before the renderer and
deferred mirror accept the saved byte together. Display policy uses the
switch state captured with that byte. An ARM hold waits for the staged write
and its mirror to drain. This adds one fabric clock (about 7.5 ns) when a
posted write could previously enter both consumers at once. A write that
already needed to wait gains no extra cycle. The video-wait counter includes
this admission cycle; classic posted writes keep their existing timing.

TURBO does not preserve cycle-counted RAM loops or dummy memory-read timing.
Use a fixed speed preset for software that depends on those details. Selecting
1 MHz restores the classic path; throttling TURBO instructions alone would
not restore omitted cycles. An instruction already shortened before a live
mode change cannot recover its elapsed cycles.

## //e 65816 measurements

XSim ran the same warm workloads on the physical //e bus model at 7.5 ns
per fabric clock. The middle column enables only `FOLD_OPERANDS` on dev79.
The last column includes the cache and video changes. Lower counts are faster.

| Workload in fabric clocks | dev79 | Fold only | dev80 |
| --- | ---: | ---: | ---: |
| 16-byte copy from either `$9000` or `$9080` | 349 | 333 | 284 |
| Zero page, stack and subroutines | 1,550 | 1,453 | 1,242 |
| Bank `$00`, 8-byte loop | 768 | 768 | 640 |
| Bank `$01`, 8-byte loop | 4,224 | 4,224 | 640 |
| Bank `$00`, 13-byte loop | 1,152 | 1,152 | 1,088 |
| Bank `$01`, 13-byte loop | 11,084 | 11,084 | 1,088 |
| Applesoft Mandelbrot inner loop | 256,512 | 244,488 | 216,468 |

The first two rows average eight warm passes. Each native loop covers
64 passes and fits in L0. The 13-byte bank-one loop made 128 PSRAM reads
on dev79 and none on dev80. The Mandelbrot sample covers 45,647 instructions
after warm-up. It took 1.624 ms with 11,865 folded reads. The expanded
trace matched all 151,231 guest cycles. These figures exclude boot and disk
I/O. Board measurements are still pending.

The dev80 whole-card route met the 7.499 ns fabric period after extra
post-route optimization. Setup, hold and pulse width slack reached
+0.050, +0.055 and +0.265 ns. The design uses 118 of 140 block RAM tiles,
down from 136. It uses 41,528 LUTs, up from 40,544.

### //e cross-word folding

XSim repeated these tests on dev81 and dev82. Each expanded trace
matched byte for byte. Mandelbrot took 1.602 ms with 14,817 folds and
151,231 guest cycles on dev82. The 65C02 control took 157,795 clocks
on both builds.

| Warm workload in fabric clocks | dev81 | dev82 | Less time |
| --- | ---: | ---: | ---: |
| 16-byte copy from either `$9000` or `$9080` | 284 | 284 | 0% |
| Zero page, stack and subroutines | 1,242 | 1,193 | 3.95% |
| Bank `$00` or `$01`, 8-byte loop | 640 | 640 | 0% |
| Bank `$00` or `$01`, 13-byte loop | 1,088 | 1,024 | 5.88% |
| Applesoft Mandelbrot inner loop | 216,468 | 213,596 | 1.33% |

## Validation and build

Run the instruction tests and integrated vTW tests before building:

```powershell
python scripts/test_w65c02_turbo.py --limit 0
python scripts/test_vtw.py
python scripts/test_vtw_turbo_frontend.py
python scripts/test_onee_vtw_runtime.py
python scripts/test_onee_bus_integration.py
python scripts/test_onee_video_path.py
python scripts/test_onee_disk2_boot.py
python scripts/test_disk2_turbo_time.py
python scripts/test_vtw_shadow_wide.py
python scripts/test_vtw_video_path.py
python scripts/test_vtw_video_integrated.py
```

The CPU tests compare both modes with the independent SingleStepTests
architectural results, retain exact bus-cycle checks for the classic mode,
run Klaus functional/extended/decimal/interrupt programs, and compare CPU
writes and I/O reads across modes. The integrated TURBO bench checks actual
program output, bank selection, CPU/ARM cache coherence, pause and DMA hold,
mode changes, reset, posted writes, and real I/O stalls. Disk II benches
include TURBO in their speed and WOZ read matrices.

The outbound Disk II time-ready logic keeps the live session bypass at the
last gate, shortening the path into TURBO shadow-RAM write enable without
adding a clock or changing local replay. The Disk II launcher compares the
production expression with the previous readiness rules across all
1,048,576 combinations of its input predicates before running the controller
benches.

Build a new bitstream and its matching XSA, then rebuild the PS applications:

```powershell
vivado -mode batch -source scripts/create_project.tcl
$env:APPLETINI_FULL_BUILD = '1'
$env:APPLETINI_TIMING_DIAGNOSTICS = '1'
Remove-Item Env:APPLETINI_POSITIVE_SLACK_ONLY -ErrorAction SilentlyContinue
vivado -mode batch -source scripts/build_and_export_xsa.tcl
vitis -s scripts/create_vitis_workspace.py
```

Follow [the Vivado build guide](README_VIVADO.md) for current timing gates and
image packaging.
