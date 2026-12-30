# Virtual TransWarp

We support the original ONE (A3) only on the Apple //e.
ONE+ (B1) supports the Apple II, II+, Europlus, //e and IIgs.
See [slot placement](README_SLOT_DECODE_PLAN.md#decisions) before installation.

For the four USB keyboard bindings, Num Lock and the two Boot Settings
commands, see [USB keypad with TransWarp](README_USB1.md#usb-keypad-with-transwarp).

On a physical Apple II, II+, Europlus or //e, **Computer reset** pulses
RESET and leaves the current CPU and slot 7 handoff in place.
**Computer reboot** gives the ARM the bus with the accelerated CPU
stopped. The ARM selects main RAM on the //e and clears the warm
vector high byte and check byte at `$03F3` and `$03F4` on all four hosts.

On the II, II+ and Europlus, RESET alone leaves the language card's
memory mapping intact. The ARM reads `$C082` on the Apple bus so the
6502 will fetch the reset vector from ROM even if a program had selected
language-card RAM. The ARM then asserts RESET, gives the bus back,
restores the logical slot 7 boot ROM and releases RESET. This works
with TransWarp off. The saved acceleration setting controls the next boot.

The boot ROM briefly enables 80 columns to identify a //e. On the II,
II+ and Europlus it returns HDMI to 40 columns before the prompt or
menu appears. On a //e it restores the previous column setting.

On a physical IIgs both actions stop the guest and pulse motherboard
RESET. For **Computer reboot**, hold **Open Apple** on the IIgs keyboard
from confirmation through reset. The IIgs ROM chooses the cold boot.
The card leaves the DMA bank and warm vector alone.

The fastest fixed preset is **33 MHz** for the 65C02 and **44.4 MHz** for
the 65816. Enabling **TURBO** adds one more choice after the fixed presets.
See [README_TURBO.md](README_TURBO.md) for the cache design, compatibility
rules, tests, and firmware build instructions.

The **CPU** row in the **TransWarp** tab selects **65C02** or **65816** on
the II, II+, IIe and in ONE//e. The profile stores the choice in `vtw.cpu`.
It takes effect at the next accelerator start or ONE//e cold restart.
Profiles without a CPU setting use 65C02 on a physical Apple and 65816 in
ONE//e. A physical IIgs always shows **65816** with the selector dimmed.
On a physical IIgs, only B1 supports GS vTW and slot DMA. GS vTW
automatically uses [stock timing for 5.25-inch disk access](README_IIGS_SAFETY.md#b1-iigs-525-inch-disk-timing).

Each CPU saves its own speed. The 65816 starts at **2.8 MHz** (IIgs) and
offers 1, 2.8, 7 (TransWarp GS), 14, 28, 33 and 44.4 MHz, plus TURBO when enabled.
The menu edits the selected CPU. USB speed keys act on the running CPU.
Profiles from dev7 or earlier keep their saved speed for the 65C02 and
start the 65816 at 2.8 MHz. The fixed rates are nominal: the divider is
the length of a guest cycle in fabric clocks (133.33 MHz), so the 65816
accelerated presets run at 2.84, 7.02, 14.8, 26.7, 33.3 and 44.4 MHz.
The 44.4 MHz preset uses divider 3. A profile that saved
divider 4 for the old 28 MHz preset now runs at 33.3 MHz.

A reply from the bus controller takes the 65816 about twelve fabric clocks,
so the controller paces it only from 16 clocks a cycle up (2.8 and 7 MHz).
There an odd divider alternates between the two even counts beside it.
At 14, 28, 33 and 44.4 MHz the 65816 runs as in TURBO, from its own cache, and
paces itself: each guest cycle is still one CPU cycle, and the mean cycle
time is the one set. A cycle that waits for a reply runs late; the cycles
after it make up at most twelve CPU clocks (120 ns). Code that misses the
cache more often than that falls behind the set speed, never ahead.
These presets share TURBO's memory rules in
[README_TURBO.md](README_TURBO.md), without its shortened instructions.

In XSim (`tb_vtw_native_65816`) a loop held in the cache took 22.50 ns a
cycle at 44.4 MHz (divider 3). The same loop took 30.00, 37.50, 67.50,
142.50 and 352.42 ns at dividers 4, 5, 9, 19 and 47, and 30.00 ns at
33 MHz. The 65C02 took 37.50, 142.50 and 382.41 ns at dividers
5, 19 and 51. Before this change a divided cycle lasted one clock more than
its divider, and the 65816 reached 11.45 MHz at most outside TURBO.

On a card (`SPEEDO.SYSTEM`, 5 December 2026) the 65816 measured:

| Preset | Speed | Workload rows | Cycle check |
| --- | --- | --- | --- |
| 33 MHz | 33.21 MHz | 33.06 to 33.26 | 42 of 42 |
| 44.4 MHz | 44.12 MHz | 44.05 and above | 42 of 42 |

The lowest rows are the ones with the most cache misses and stores
(READ 4K, COPY 256B). SCREEN WR reads 14.66 MHz at any fast preset: the
video write queue sets that rate, not the CPU. 44.4 MHz is the fastest
preset that keeps every instruction at its data-sheet cycle count; TURBO
runs faster but cannot make up a wait.

## Fixed Enhanced-//e acceleration

Accelerating presents a **fixed Enhanced //e on every host**, //e or II+.

- **Embedded CPU ROM.** The 16 KB Enhanced //e ROM (`docs/Apple2e_Enhanced.rom`
  → generated `ps_sources/frontend/apple2e_cpu_rom_data.c` via
  `scripts/gen_apple2e_cpu_rom_c.py`) is loaded into the shadow ROM region on
  every takeover (`VTW_ST_LOAD_ROM`).
- **One translate path.** The core always uses the //e MMU model. A
  II+ running the //e ROM drives the //e switches, which the private tracker
  follows.
- **Synthesized //e status reads.** `$C011–$C01F` are served internally from
  the tracked switch state without a bus cycle — a II+ has no //e IOU to
  answer them (`X_STATUS_DONE`). `$C019` RDVBLBAR uses the native VBL boundary
  at `192:0`; hardware validation showed that a vTW may be cycle accurate but
  it doesn't have the correct VBL timing. It fluctuates generally one cycle
  early.
  RDVBLBAR bit7 uses the //e AppleWin convention (1=active display, 0=vblank).
- Character ROM is the user's responsibility (Video ROM config); the built-in
  default is already a //e set. Functional coverage: `tb_vtw_video`.

Components:
- `hdl/apple/w65c02_core.sv` is the 65C02. `third_party/p65c816/P65C816.sv`
  is the 65816, on a clock at half the fabric rate. The wrapper selects
  one while both are in reset and holds the other in reset. In TURBO the
  65816 has its own read port on the cache; `README_MOONSHOT_PLAN.md`
  describes its fast paths.
- `globals.sv::translate_apple_addr` — the //e banking translator as a
  shared function over an explicit `TranslateState`: the vTW's private
  switch copy and the motherboard tracker use one source of truth.
- `hdl/apple/vtw_shadow.sv` — 144 KB dual-port shadow (main 64K, aux 64K,
  ROM 16K; LC folded by the translator's bit-12 remap). Port B = ARM.
- `hdl/apple/vtw_bus_engine.sv` — sync-cycle FSM, 512-deep posted write
  queue (flush-before-video-window + bank-steer flush ordering),
  parked-cycle driver, PHI1-disciplined /DMA with full bus release during
  Apple RES# windows (§2 RES# row). Drives addresses at the wrapper's
  `TAP_DRIVE_ADDR` strobe (`ab_read.drive_en`, fall+8).
- `hdl/apple/vtw_core_top.sv` — core socket + private `soft_switch_manager`
  instance (synthetic serve_en pulses) + routing + CE pacing (full / divided
  / cycle-locked 1 MHz on `data_en`) + $C074 decode + ARM boot-copy port.
- `apple_top.sv` — vtw_core_top as the arbiter's 11th client; effective
  enable = config bit AND machine ∈ {//e, II/II+}, latched for the whole
  session so CTRL-RESET cannot tear a running session down. Accelerated
  sessions are always an Enhanced //e (no per-host flavor); `video_vbl`
  feeds the core's synthesized `$C019`;
  AxiSimple window 0x6C–0x7F (CTRL, auto-incrementing shadow port, ARM
  sync-cycle command/status, status/counters, bus-trail rings).
- `ps_sources/frontend/vtw_service.c` — session sequencer: waits for the
  boot ROM's machine report (//e or II/II+), takes the bus, asserts RES#
  (~100 ms) so the takeover can never land mid-protocol, invalidates
  $03F3/F4 (forces the autostart cold path; the shadow persists across
  sessions), loads the embedded Enhanced //e ROM into the shadow via the
  port-B window (`VTW_ST_LOAD_ROM`), releases the core.
- UART `vtw [status|on|off|speed full|1mhz|div <n>]` + config-menu
  "TransWarp" tab (the slot-3 presentation): enable checkbox dimmed on a
  positive non-//e identification; presets 33 MHz / 26 / 13 / 7 / 3.6
  / 2.6 / 1 MHz cycle-exact (divided-mode dividers 5/10/19/37/51 against the
  133.333 MHz fabric clock). Persisted keys `vtw.enabled`,
  `vtw.speed.mode`, `vtw.pace.divider`, `vtw.c074.ignore`, and
  `vtw.disk2.acceleration.disabled`. RAM-tab interplay: under
  acceleration the machine always has 8MB (lives in the shadow);
- SmartPort transport state (FIFOs, exec/ready, control) clears on Apple
  RES#, on the card and via the PS sweep + hw-EXEC-gated poll
  (`tb_smartport_reset` covers it).

Operational notes:
- IRQ/NMI are sampled at the late-PHI0 data snap with a 2-consecutive-
  sample filter: bus-drive ground bounce otherwise forges IRQ edges, and
  an unenhanced //e vectors them through its internal handler.
- On a physical host at FULL or TURBO a short IRQ handler can run twice.
  A card such as the slot 2 mouse can pull the shared pin low. After the
  handler clears the card, the sampled line can still read low until the
  next late-PHI0 sample. For a short handler, enable slowdown on the slot
  with a window that covers the return. ONE//e has no slot pin delay.
  Ignoring the pin on return could hide another card's interrupt.
- Parked I/O-page addresses are sanitized to $FFFF: our parked cycles are
  clean, fully-decodable replays, and a replayed $C0xx read would
  re-execute read side effects every idle cycle.
- PAL/international //e: INTCXROM=1 with PC in internal $C2xx at an idle
  prompt is the machine's NORMAL keyboard-firmware wait state (mid-KEYIN
  via the $FBB4 trampoline), not a fault signature.

## 1. Goal and governing constraint

Add a virtual accelerator to the Appletini that makes the host Apple //e run
at configurable speed (well beyond 3.58 MHz), presented in the config menu as
a slot-3 device.

**Governing constraint: the bus contract is the physical Applied Engineering
TransWarp's, verbatim.** The Appletini's capture, serving, soft-switch, and
renderer paths are hardened and hardware-validated against exactly that
master behavior — full shadow, sparse bus traffic, held /DMA.
By emitting the same *contract* (which cycles appear on the bus and what they
mean), the virtual TransWarp requires **zero changes** to every other
subsystem, and every test we ran against the physical card doubles as its
acceptance suite. Speed is the only sanctioned deviation.

One deliberate electrical improvement that does not change the contract: our
bus cycles are driven with ideal 6502 timing (address/R-W asserted early in
PHI1, held through the whole cycle, bus actively parked between accesses).
The physical TW's late assertions and early releases are the root of its
compatibility problems; ours is the best-behaved master on the platform,
which also means our own snooping paths observe our cycles perfectly.

## 2. Bus contract (mirrors the physical TransWarp)

| Access class | Bus behavior |
|---|---|
| /DMA | Asserted (open-drain low) from Apple reset-release when the vTW is enabled; held for the whole session **except during Apple RES# windows, where the bus is fully released so the MMU/IOU process the reset under stock conditions (see RES# row)**. Transitions only during PHI1 (Apple IIe Tech Note #2). Motherboard 6502 sleeps; handback is via CTRL-RESET with the vTW disabled, exactly like `$C074 = 3` on the real card. //e and II/II+ (the `machine_inh_allowed` interlock covers both; a IIgs is refused). On a II/II+ the core's translator neutralizes the //e-only MMU switches (no aux, no internal $CX ROM, slot 3 owns $C3xx) — acceleration only, the machine's memory is what it is; the language card is tracked either way (slot-0 $C08x protocol, LC image lives in the shadow). |
| $C000–$CFFF | Real bus cycles, one per access, synchronized to PHI0, except for the Appletini's private SmartPort path and safe even reads of its virtual Disk II switches. Normal bus accesses stall the core for sync plus one Apple cycle. Disk II odd reads and all Disk II writes stay on this path; Q7 write mode also holds the whole core at 1 MHz. |
| Writes to $0400–$0BFF and $2000–$5FFF | Written through to motherboard RAM as posted bus writes (keeps a CRT/composite display live, matching AAL's documented TW behavior), for main (bank 0) AND base aux (bank 1): the bus cycle carries only the Apple address, and the motherboard's own switch state — which mirrors the core's, since it tracks the same $C0xx cycles — steers it into the right bank. A bank-steer flush rule (sync write to $C000–$C007 or any $C054–$C057 access flushes the posted queue) keeps queued writes retiring under the switch regime they were issued in; without it the capture shadow's aux banks never update and 80-col/DHGR render empty. Posted queue drains on idle bus cycles; the core does not stall unless the queue fills. |
| All other memory traffic | Invisible. Reads and writes hit the BRAM shadow only; motherboard RAM is deliberately stale outside the video windows (manual: "The Apple's memory is used only for video display"). |
| RamWorks banks (aux beyond base 64K) | When Appletini supplies AUX, vTW serves the selected 8 or 16 MB from PSRAM. On a physical //e with an AUX card, the boot menu also offers **Private vTW RamWorks with physical AUX**. It defaults off. When enabled, vTW keeps its usual base AUX shadow and video writes. Higher banks live in PSRAM, including their screen addresses. Writes to $C071/$C073 select a private bank and strobe the motherboard paddles at $C070. The physical AUX card keeps its bank selection. Returning to the motherboard CPU restores the native RAM map. |
| Idle cycles | Bus actively parked: last real address re-driven with R/W = 1 (I/O-page addresses sanitized to $FFFF so read side effects are never replayed). No floating, no decay. |
| $C074 | Decoded by the vTW (motherboard-space register, same as the real card): write 0 = full speed, 1 = cycle-locked 1 MHz, 3 = off-until-reset. RocketChip-compatible software expects this. The optional `Ignore $C074 Speed Switch` setting discards every value and clears any value latched before it was enabled. This keeps the chosen menu or USB speed in force, but can break timed I/O and copy protection. |
| RES# | Filtered RES# resets the core through the shadow's reset vector (autostart ROM). **The bus is released for the entire reset window** — /DMA deasserted, nothing driven — **and the motherboard 6502 then runs 80 stock cycles after RES# rises before the bus is re-taken.** Both halves are required by the //e MMU: it does not process a reset while a DMA master holds the bus, and its soft-switch clear is only completed by the 6502's own post-reset activity (reset sequence + $FFFC/$FFFD vector fetch). 80 cycles covers the vector fetch and INIT's display-mode switches (snooped by the tracker) while ending well before the reset handler's first MMU write (the $FA77 trampoline's `STA $C007`, ~cycle 160); the 6502's remaining traffic is zero-page/stack writes to real RAM, which is stale under the vTW anyway. The vTW core boots from shadow in parallel and stalls on its first $C0xx sync access until the engine re-owns the bus. CTRL-RESET with vTW disabled simply never re-takes: the machine returns to the motherboard 6502 cold. |
| IRQ/NMI | vTW combines the direct card IRQ with the sampled slot IRQ. It samples NMI at the slot. Vector reads use the shadow and current LC bank. |

## 3. Architecture — fabric 65C02

```
PL (fabric)                                        CPU0 (ARM)
+------------------------------------------+      +---------------------+
| vtw_core_top.sv                          |      | vtw_service.c       |
|  +-----------+   +--------------------+  | Axi  |  (thin: config,     |
|  | 65C02     |   | shadow BRAM        |  |Simple|   boot ROM copy,    |
|  | soft core |<->| ~172 KB dual-port  |<-+------+   $C074 state,     |
|  | (CE-      |   | A: core  B: ARM    |  |      |   diagnostics)     |
|  | throttled)|   +--------------------+  |      +---------------------+
|  +-----+-----+                           |
|        | route (translate_apple_addr)    |
|  +-----v-----------------------------+   |
|  | vtw_bus_engine.sv                 |   |
|  |  sync cycle FSM | posted wr queue |   |
|  |  /DMA + parked-cycle driver       |   |
|  |  (new ab_write arbiter client)    |   |
|  +-----------------------------------+   |
+------------------------------------------+
```

- **Core: soft 65C02 in fabric, supplied by the project owner.** The wrapper
  is written against a conventional synchronous 65C02 interface (clk, CE,
  addr[15:0], data in/out, we, irq_n, nmi_n, res_n, sync/rdy as available)
  so the specific core drops in. Regardless of source, the integration gate
  is a behavioral sanity suite in simulation (Klaus Dormann's 6502/65C02
  functional tests run against the BRAM shadow) before first hardware boot.
- **Shadow: dual-port BRAM, ~172 KB ≈ 40 RAMB36.** Budget measured against
  the current build: 36/140 tiles in use (25.7%), so shadow + core lands
  around ~55% — comfortable. Layout: 64 KB main, 64 KB aux, 16 KB main-LC,
  16 KB aux-LC, 12 KB ROM copy. Port A: the core, single-cycle. Port B:
  AxiSimple-mapped ARM access for boot-time ROM copy, debug peek/poke, and
  state dumps — a built-in debugger for free.
- **Memory routing: reuse `translate_apple_addr` in RTL.** The vTW's bank
  selection (main/aux/LC/ROM/bus classification) is exactly the function the
  soft-switch manager already owns. The core wrapper instantiates the same
  function against a private copy of the switch state, which the vTW tracks
  from its own accesses (it is the CPU; it sees every $C0xx access it makes
  before the bus does). One source of truth for //e banking semantics.
- **Speed: clock-enable throttling.** The core runs at fabric clock with a
  programmable CE pattern: full-rate bursts (BRAM-fed, tens of
  MHz-equivalent), M/N fractional rates for the config-menu presets, or
  CE locked to the wrapper's `sss_en` tick for an *exact* cycle-locked 1 MHz
  mode — which passes cycle-counting detection probes (A2DeskTop) that the
  real TW fails.
- **ARM's role is thin** — enable/config, orchestrating the boot ROM copy,
  mirroring $C074 state for the menu, and `:vtw status` diagnostics. CPU0's
  main loop gains no hot work.

## 4. PL bus engine specification

Timing in the wrapper's existing tap vocabulary (133 MHz fabric, PHI0 edges
from the majority filter; ~7.5 ns/tap).

**Synchronous cycle ($C000–$CFFF accesses routed to the Apple bus and boot-time ROM copy):**
1. Request from the core wrapper (or ARM port B during boot):
   `{addr[15:0], rw, wdata[7:0]}`; core CE deasserts.
2. Engine waits for the next PHI0 **fall**, then at `fall+TAP_DRIVE_ADDR`
   (~tap 8, inside early PHI1) drives address + R/W through
   `ab_write.wr_addr / wr_rw / wr_addr_rw_en`.
3. Writes: data driven from `data_phase_emit` (existing tap 25 after rise)
   until end of cycle, via `wr_data / wr_data_en`.
4. Reads: result latched from `data_clean` at `TAP_DATA_SNAP` (existing
   tap 59 after rise) — the same instant the capture path samples, so master
   and observer agree by construction.
5. Response releases the core CE. Stall cost: 0–1 µs sync + 1 µs cycle.
6. Address/R-W stay driven after the cycle (becomes the new parked state).

**Posted write-through (video windows only):**
- RTL address filter on core writes to $0400–$0BFF / $2000–$5FFF pushes
  `{addr, data}` to the posted queue (BRAM FIFO, 512 deep) in addition to the
  shadow write.
- Engine drains one posted write per idle PHI0 cycle. Idle bandwidth
  (~1M cycles/s minus I/O) vastly exceeds video write rates; queue-full
  back-pressures the core CE (mirrors the real TW's measured screen-write
  throttling, with a far deeper queue).
- Ordering rule: a synchronous request whose address falls in a video window
  flushes the posted queue first (read-after-write consistency); otherwise
  synchronous I/O may overtake posted writes, like the real card's decoupled
  engine.

**Parked-cycle driver:** whenever enabled and no cycle is active, re-drive
the last real address with R/W=1 with the same `fall+TAP_DRIVE_ADDR`
discipline. Every cycle on the bus is a clean, fully-driven cycle for the
motherboard, our own snoop path, and any third-party card.

**PHI0 edge lockout (`apple_bus_wrapper.sv`):** the vTW's own drive
activity rings the PHI0 input through the edge-connector translators. On a
PAL //e at Warp speed `busdbg` logged ring events saturated, 2576 short
edges (filtered PHI0 edges < 300 ns apart) and ~7.5k extra/missing
`data_en` pairs per session; stock mode logs 0 short edges. Each phantom
fall is an extra `sss_en`, so the 65-pulse line-period window closed one
cycle early (8402 < 8513 clocks) and the host standard read 60 Hz for one
line. `video_timing_gen` latches that verdict at every HDMI frame end, and a
frame end inside such a line switched H_TOTAL 2640 -> 2200 for one frame:
the monitor dropped sync for about a second (worse at higher speeds, never
in stock mode). The wrapper now holds the majority-filtered PHI0 level for
48 clocks (360 ns) after every accepted edge. The accepted edge itself is
not delayed, so every `TAP_*` constant holds; the shortest legal half-period
is 65 clocks, so no real edge can fall inside the window. The DMA write
phaser uses the same window to qualify each rise.

Run `busdbg clear`, run at Warp, then read `busdbg`. The short-edge count
measures changes at the majority filter output less than 40 clocks
(300 ns) apart, including edges the lockout rejects. A clean PHI0 gives
zero. A nonzero count alone cannot tell you whether the bus saw an extra
cycle. In simulation, `tb_phi0_edge_lockout` checks that the counter sees
the injected ringing while the wrapper still issues one set of strobes
and one DMA write window per period.

**SSI-263 Q3 input (`ssi263_xck_ce.sv`):** a reported Phasor.hdv fault
raises the speech demo's Pitch (FF) with vTW at 1 MHz, while stock mode
sounds correct. A clean-pin RTL test preserves every SSI write through
both stock and vTW bus paths, including the demo's FF value `$E8`.
The old Q3 edge detector counts short input glitches as extra speech
clocks: injected 25–45 ns pulses produced three enables per true Q3
period, and a two-pulse burst produced five.

The Q3 input now requires eight equal samples (60 ns at 133.333 MHz)
before it changes level. Normal Q3 phases are about 280 ns high and
210 ns low; see Figure 1 in the
[Apple IIe technical notes](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/misc/Apple%20IIe%20Technical%20Notes.pdf).
A pending-rise latch also keeps enables at least 62 fabric clocks apart.
This preserves at least 124 clocks per DIV2 step when a glitch delays
one edge and the next arrives on time; the native engine needs up to 121.
FF values and the clock divider stay unchanged.

Run `scripts/test_ssi263_xck_ce.py` for clean clocks and injected glitches,
`scripts/test_vtw_ssi263_bus.py` for stock/vTW register writes, and
`scripts/test_phasor_demo_filter.py` for both sockets' audio with clean
and noisy Q3. These are simulation checks. On 2026-10-09, the user
confirmed that firmware F1.2.5-d3 fixes the reported Phasor.hdv pitch
fault with vTW at 1 MHz on the board. No physical Q3 capture was taken,
so input noise remains the inferred cause.

**Host standard hysteresis (`apple_video_standard_detect.sv`):** the
PAL/NTSC verdict is a physical constant. The first complete line after
reset decides at once; after that the verdict changes only after 64
consecutive lines (~4 ms) that all measure the other standard, so no single
bad line can step the HDMI mode again. `apple_timing_gen` wraps on
`>= line_max` so a 50 -> 60 Hz step with the scanner above line 261 wraps
on the next line instead of running to 511 (`tb_apple_video_standard_detect`,
`tb_apple_timing_gen_wrap`).

**/DMA protocol:** assert during PHI1 following reset-release (TN#2), hold
until disabled+reset — with one exception: every Apple RES# window releases
the bus completely (MMU/IOU reset processing requires stock conditions),
and the engine re-arms through the same DMA-then-grace-then-drive sequence
at release. The arbiter's `inh_allowed` gate already blocks `assert_dma`
on non-//e machines; vTW enable additionally requires machine_mode == IIe.

**Arbitration note:** while the vTW masters the bus, the Appletini
simultaneously *serves* some of the cycles it issues (its own virtual cards'
I/O). Address drive (master) and data drive (server) use different
transceivers (`tini_addr_dir` vs `tini_data_dir`) — electrically and
logically sound; the serving path needs no changes because our cycles meet
the early-assert contract the serve path was built for.

## 5. Boot and control flow

1. PS asserts vTW mode before Apple reset-release (config/persisted); core
   held in reset. The engine waits out RES#, then asserts /DMA and the
   parked driver takes the bus.
2. ARM (via BRAM port B + the sync-cycle FIFO) copies motherboard ROM
   $D000–$FFFF into the shadow over real bus reads — works with any ROM
   revision, exactly like the real card's power-up copy.
3. Core released at the shadow reset vector; autostart proceeds; every
   $Cxxx access (slot scan, boot menu, disk boot) happens over the real bus.
4. $C074 writes are seen by the core wrapper (it issues them) and mirrored
   to a status register for the ARM/menu; semantics per §2.
5. Diagnostics: `vtw status` on the UART console — speed mode, core PC,
   posted-queue depth/high-water, soft-switch state. The cycle counters
   and the soft-switch and sync-cycle trails left the FPGA on December 23,
   2026; the benches have their own monitors.

## 6. No slot

The accelerator needs no slot decode to function — a DMA bus master has no
slot presence; its only software-visible surface is the $C074 register in
motherboard address space, decoded by watching the bus exactly as the real
card's PALs do.

## 7. Controls and accelerated I/O

1. **RamWorks at accelerator speed** (see the §2 RamWorks
   row). Select 8 or 16 MB under **RAM**. When the boot ROM detects a
   physical AUX card in a //e, **Private vTW RamWorks with physical AUX**
   enables the extra banks for the accelerator. The saved setting is
   `ram.vtw_private`. The physical IIgs keeps its existing memory map.
   The vTW bus simulation copies a byte from main RAM to the last private
   bank, reads it back, and checks distinct bytes in expansion bank 1
   and base AUX at the same screen address. It checks all four bank-select
   writes on the simulated connector. Each issues one paddle strobe at
   `$C070`. The test covers 8 MB at MAX and 16 MB at TURBO.
2. **Speed controls: config menu + assignable USB keymap actions.**
   $C074 stays the only decoded register (TW contract; claiming more I/O addresses
   risks colliding with 40 years of software). Four assignable keyboard
   actions in the Boot-settings USB keymap (global: they fire with the
   menu open or closed, unbound by default), all PS-side writes to the
   VTW control register:
   - *TW 1MHz* — 1 MHz ⇄ configured speed ($C074-style toggle).
   - *TW speed+ / TW speed−* — one step along the preset ladder
     1 → 2.6 → 3.6 → 7 → 13 → Warp.
   - *TW slug .05* — 0.05 MHz ⇄ configured speed, for single-stepping-
     grade debugging. Independent toggle, NOT on the ladder: +/− can
     never land on it (a step up from slug exits to 1 MHz). The pace
     divider is 16-bit (50 kHz = divider 2667, CTRL[31:16]). The slug key
     is **disarmed by default** and ignored until the TransWarp tab's
     "Enable 0.05 MHz slug debug key" checkbox is set — an accidental
     press must never silently near-halt the machine; disarming while
     slugged restores the configured speed immediately.
   Every speed action raises a **top-of-screen overlay** (`TW: 7 MHz`)
   so the change is visible even without the UART — anchored at the top
   so it never collides with the bottom screenshot overlay.
   With no active accelerator session, these keys show `TW: OFF` and
   leave the speed unchanged, even while the menu is open. They never
   queue a speed for the next session. Runtime overrides never persist
   and a configured (menu) speed change clears them, matching $C074
   semantics. Opening the menu, retrying an unavailable SD configuration,
   or reapplying unchanged settings keeps the live keypad speed. Selecting
   a speed explicitly in the menu or through UART clears the override,
   including a request for the same saved preset. Session enable/disable stays
   BOOT-mode-only; only speed is live. The boot beeps double as audible
   speed confirmation.
3. **SmartPort at core speed.**
   When the Appletini's SmartPort card owns slot 7 (`sp_active`, i.e. after
   the boot menu hands off), `vtw_core_top` classifies the core's accesses
   to the card's Apple surface — slot ROM $C700–$C7FF, expansion ROM
   $C800–$CFEE, and DATA/CTRL/DPOP at $CFF0–$CFF2 — using its **private**
   soft-switch state (correct on both //e INTCXROM/IOSEL and a II+ with no
   MMU), and serves them through a fabric-internal port on `smartport_card`
   (`X_SP_ISSUE`→`WAIT`→`DONE`, ~2-cycle latency) instead of a sync bus
   cycle. The card's fast port drives the **same** FIFO/exec/IRQ state as
   the bus path (unified `data_write_ev`/`ctrl_write_ev`/`pop_write_ev`
   events), so ROM and OUT-head reads stay side-effect-free and the PS
   protocol is unchanged. The gate on `sp_active` also resolves the
   shared slot-7 ownership: before hand-off the boot-menu card still sees
   $C7xx over the bus; after, SmartPort is short-circuited. The disk
   *service* latency (PS/USB) is unchanged — only the transport and driver
   execution accelerate, which is the dominant cost.
4. **Virtual Disk II reads at core speed.** When the Appletini Disk II owns
   slot 6, even reads of `$C0E0-$C0EE` use a private `disk2_card` port.
   One virtual Disk II tick is
   generated for each completed vTW CPU cycle, so standard nibble rotation,
   WOZ bit cells, empty-drive settling, and deferred head steps scale with the
   chosen CPU speed. A track-stage or DDR line-cache miss holds both the CPU
   and virtual disk time until valid data is ready; it cannot return a stale
   latch or consume a missing byte. The `Disable DiskII Acceleration` setting
   bypasses this private path and sends all Disk II accesses through the
   original physical 1 MHz route for problem disks. Odd reads still use the
   motherboard's floating bus. Every CPU write uses the physical Apple bus
   at 1 MHz. While Q7 write mode is active, the whole core stays at 1 MHz
   until Q7 clears, so the existing DSK/PO/NIB/WOZ write path and its
   copy-protection timing stay
   unchanged. Motor and seek audio remain tied to real time. Covered by
   `tb_disk2_vtw_read`, `test_disk2_standard.py`, and `test_disk2_woz.py`.
5. **Per-region slowdown (TW DIP block 2).** After the core
   touches an enabled timing-sensitive region it drops to cycle-locked
   1 MHz for a configurable window (retriggered per access), so speaker
   pitch, paddle timing, and per-slot device loops stay correct at high
   core speeds. `vtw_core_top` classifies the per-cycle address (speaker
   $C030-$C03F, paddle $C064-$C067 + PTRIG $C070, per-slot device I/O
   $C0n0-$C0nF for slots 1-7) and folds a one-shot counter into `eff_mode`;
   config lives in AxiSimple register 0x6B ([8:0] region enables,
   [31:16] window). Exposed in the TransWarp tab: speaker, paddle, a
   per-slot selector, and the window size — all **default OFF**. The
   virtual Mockingboard/Phasor slot (4) is **always** slowed regardless of
   config, because its 6522-VIA cycle-counted detection otherwise fails at
   warp. Validated by `tb_vtw_slowdown` (warp baseline runs fast; speaker
   slowdown collapses the rate to ~1 MHz; a non-matching region enable
   stays warp).

## 8. Compatibility limits

**Explicit non-goals:** IIgs support; mid-flight handback (impossible on
NMOS, same as the real TW); NMOS-cycle-timing emulation (the vTW is a
65C02 exactly as the physical TW is — for 100% NMOS cycle accuracy,
disable acceleration).

Do not enable vTW with a physical TransWarp or FastChip installed: both
devices would try to control the Apple bus.

## 9. Game port buttons on a II or II+

vTW runs the Enhanced //e ROM on every host. That ROM and much //e software
read the Apple keys at `$C061` and `$C062`. A II+ has no Apple keys; those
addresses are game port buttons 0 and 1, and with no joystick plugged in
they read as pressed. Left alone, each accelerated reset would enter the ROM
self-test or force a cold start, and programs would see both Apple keys held.

Two things guard against this on a II or II+ host:

- The firmware patches the two reset-time reads in its //e ROM copy to load
  zero.
- The core answers every read of `$C061` to `$C063` with zero and keeps the
  read off the bus.

The second also hides a real joystick's buttons. The TransWarp tab has
**Use II+ joystick buttons** for that case. It is saved as
`vtw.iiplus.buttons`, defaults to off, and takes effect at once. With it
checked the core reads the game port, so leave it off when no joystick is
plugged in. The ROM patch stays either way. The row is dimmed on every other
host, under ONE//e, and before the boot ROM has named the host. USB
controller buttons work with either setting.
