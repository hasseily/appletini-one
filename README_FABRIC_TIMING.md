# FPGA fabric timing

## First-route tests

For these tests Vivado starts from source with no reference checkpoint.
Each run uses one placement, the standard two pre-route physical
optimizations, one `route_design` and the standard routed physical
optimization. Set `APPLETINI_FIRST_ROUTE_ONLY=1` to skip all fallback
passes. Signoff still requires at least +50 ps setup, nonnegative hold
and pulse width, a complete route and the original board limits.

The data-direction LUT now takes the B1 grant inhibit and isolation on
separate inputs. Combining the two reply terms first frees an input.
Raw PHI0 still reaches the last LUT directly. The isolation bench checks
all 256 combinations of the original six inputs and both inhibits.

The IIgs boot controller captures the FIFO request on the dispatch edge.
The block RAM reads the same address on that edge. The controller uses
the captured request for tag checks and bus issue while it still checks
the live valid and grant signals. A register tracks bus ownership on
the same edges as entry to and exit from the idle state.

In a side-by-side simulation, all 14 boot controller outputs matched
the original controller on 20,018,930 falling fabric clock edges across
two runs of the boot, floppy, PIO and fault tests. The 975 ns PHI0
run gave the same 73 output lines as before. These tests exercise the
modeled bus and do not measure physical pin delays.

The existing routed optimization now gives the 100 MHz accelerator the
same temporary setup margin as the pixel clock. The hook checks both
clocks before applying the margin and verifies that it cleared. The
build log records the nominal slack before any fallback. New build
manifests record `first_route_wns_ns` and `route_design_calls`, including
any cleanup commands. The default build still allows three retries at
+5 ps or less.

The first three placements missed the target. At 0.200 and 0.220 ns the
data direction pin limited setup. At 0.240 ns the II+ saved read byte
and the SmartPort write strobe both missed setup.

For the next three placements the pre-placement hook first copies shared
LUTs that drive the Apple control pins. It then gives their source registers
local copies. It checks the functions, inputs and loads and leaves internal
consumers on the original logic. This lets the placer put the copies near
the connector without moving the internal logic.

The II+ data register can now save a byte even when DMA takes ownership
on the same edge. DMA still clears the saved reply flag, so the bus never
uses that byte. SmartPort writes use the slot owner that the address
strobe captured. Reset, slot enable and the slot 3 switch still act on
the write strobe itself. The data-phase test compares the write strobe
against the live selection and covers overlay-only cycles and reset.

Each entry below gives the final setup and hold slack in picoseconds.
Vivado restored nominal constraints after one route and the standard
routed physical optimization. No run used a fallback pass.

| Changes | 0.200 ns | 0.220 ns | 0.240 ns |
| --- | ---: | ---: | ---: |
| Direction gate and IIgs dispatch | −52 / +48 | −57 / +50 | −120 / +54 |
| Also copy shared LUTs and shorten II+ and SmartPort enables | +43 / +69 | −43 / +42 | −115 / +49 |

### Dev27 test image

The +43 ps run produced the dev27 test image. Its 133 MHz fabric paths
had at least +121 ps. The data direction pin had +43 ps and the DMA
request pin had +46 ps. Both fell short of the +50 ps export target.
The original run kept its failed status. A separate check reopened
the same design under the positive-slack test policy. Setup, hold,
pulse width, route, skew and constraint checks passed. The exported
bitstream matched the original byte for byte. This check did not run
placement or routing again.

### Placement review

The 0.220 ns run in the second row had one placement region and no
fixed net routes. Vivado reported three fixed slice locations. The
address and data direction gates occupy X112Y23 and X104Y23. The slot 5
enable copy occupies X98Y34. That copy had +369 to +776 ps of slack to
the address direction pin across these six builds. An earlier build
without that location constraint had −66 ps on the slot 5 path.

The soft region let the placer move a machine-ID register to X69Y41.
The path from that register to the data direction pin missed timing by
43 ps. The next trials use a hard boundary for the copied logic only.
They also select the cache write port before the mapping check finishes.
The cache still blocks writes during invalidation. The write-guard
bench compared 686,611 cycles across all 18 states and four speeds.
It also detected a deliberate omission of the pause guard.

Four trials started from the same unplaced optimized checkpoint with
the hard region and a 0.200 ns starting margin. Each trial changed
one setting from the control. The control reproduced the setup and
hold values of the corresponding full build. Each trial used a single
`route_design -directive Explore` with no fallback. The timings below
use the nominal board constraints.

| Trial | Setup (ps) | Hold (ps) | Slot 5 to DIR_A (ps) | Place through final optimization |
| --- | ---: | ---: | ---: | ---: |
| Control with X98Y34 fixed | −212 | +53 | +612 | 37 min 03 s |
| Free slot 5 inside the region | +55 | +43 | +504 | 36 min 30 s |
| Use Explore placement | −72 | +30 | +969 | 33 min 54 s |
| Omit the second pre-route optimization | +38 | +47 | +306 | 37 min 53 s |

Elapsed times sum Vivado's place, physical optimization and route times.
The jobs ran concurrently. The control missed setup on the half-cycle
PSRAM chip enable. Vivado moved the free slot 5 copy to X101Y34.
The worst path then ended at the DMA request pin. The change affected
placement throughout the design, so the 267 ps difference in worst
slack cannot predict the gain on another build.

The placement hook now lets the slot 5 copy move inside the region.
It retains the checks on the copy and keeps the direction gates fixed.
The two gates still need to meet the asynchronous release and grant
limits. The placement directive and physical optimization sequence
remain unchanged.

### Full builds with and without the slot 5 location

Each pair used the same RTL, the same hard region and fresh synthesis.
Only the placement hook differed among the build inputs. The table
gives whole-design setup and hold slack in picoseconds. The slot 5
column measures setup from the free copy to the address direction pin.

| Starting margin | Fixed at X98Y34 | Free in region | Slot 5 location | Slot 5 (ps) | Worst path with free placement |
| --- | ---: | ---: | --- | ---: | --- |
| 0.200 ns | −212 / +53 | +55 / +43 | X101Y34 | +504 | Machine policy to DMA request |
| 0.220 ns | +35 / +64 | −17 / +35 | X101Y36 | +674 | vTW cycle address to CPU result enable |
| 0.240 ns | −56 / +62 | −64 / +65 | X102Y34 | +647 | ONE//e run flag to physical data register |

The default 0.200 ns build reproduced the checkpoint trial. Its 64,702
routable nets all routed. It used 38,118 LUTs and 11,827 slices. The
fabric, accelerator and pixel setup minima were +139, +250 and +265 ps.
All three free placements left at least +1.401 ns setup and +1.110 ns
hold on the slot 5 data, enable and reset inputs.

Only the default placement cleared the +50 ps gate. The other two
placements lost slack relative to their fixed counterparts. These runs
support leaving slot 5 free at the default margin. They do not establish
reliable closure across placements. The 0.220 and 0.240 ns failures both
included paths from replicas of `onee_run_q`.

### ONE//e run flag fanout

Three more full builds kept slot 5 free and removed only the
`max_fanout = 32` attribute on `onee_run_q`. Each build used fresh
synthesis and one route. Both settings passed the +50 ps setup target
only at the default starting margin. Each timing pair gives setup and
hold in picoseconds.

| Starting margin | Limit 32 | No limit | Worst path without the limit |
| --- | ---: | ---: | --- |
| 0.200 ns | +55 / +43 | +80 / +41 | ONE//e run flag to PC Transporter reply data |
| 0.220 ns | −17 / +35 | −120 / +50 | Machine ID fault to address direction pin |
| 0.240 ns | −64 / +65 | −198 / +19 | IIgs ownership to SmartPort DMA drive reset |

The counts below include the copies that drive the pads. Peak loads
count leaf input pins on one register output after routing. Vivado can
exceed the synthesis limit during implementation. The last two columns
give the worst setup slack from any run flag copy to a fabric register.

| Margin | Registers, 32 / none | Peak loads, 32 / none | Limit 32 (ps) | No limit (ps) |
| --- | ---: | ---: | ---: | ---: |
| 0.200 ns | 33 / 25 | 32 / 104 | +139 | +80 |
| 0.220 ns | 38 / 24 | 36 / 104 | −13 | +63 |
| 0.240 ns | 34 / 29 | 31 / 104 | −64 | −196 |

Without the limit, the default build gained 25 ps overall but lost
59 ps on the worst fabric path. Eight fabric endpoints had less than
100 ps of slack, up from zero. At 0.220 ns the fabric cleared +63 ps
while both direction pins and the DMA request pin missed setup.
At 0.240 ns the IIgs ownership path crossed eight LUTs. Routing took
5.840 ns of its 7.113 ns delay. A run flag copy with 27 loads reached
the same DMA reset input at −196 ps.

Keep the limit of 32. Removing it gave no extra passes and made both
misses larger. Each setting has just one sample per starting margin.
Placement also changed on paths outside the run flag logic.

## Previous result with local repairs

The development RTL uses fewer LUTs and slices than the published dev26
image. One placement cleared the +50 ps setup target after a reset route
change. A second pass improved accelerator timing on that same placement.
The dev26 image keeps its original RTL and routing.

| Routed design | dev26 | Development after both passes |
| --- | ---: | ---: |
| Starting margin (ns) | 0.200 | 0.220 |
| LUTs | 38,510 | 37,874 |
| Slices | 11,632 | 11,370 |
| Registers | 28,497 | 28,594 |
| Control sets | 1,534 | 1,645 |
| 133 MHz endpoints below 250 ps | 148 | 55 |
| Worst 133 MHz setup (ps) | 123 | 145 |
| Worst 100 MHz accelerator setup (ps) | 76 | 154 |
| Whole-design setup (ps) | 76 | 69 |
| Whole-design hold (ps) | 26 | 57 |

These results include placement and margin effects. The smaller design
uses 97 more registers and 111 more control sets. The data direction pin
set the overall limit. It left 19 ps above the target, 7 ps less
than dev26. A new placement can still miss the target.

## ONE//e isolation

`apple_top` gives bus arbitration and vTW their own copies of the isolation
decision. Both registers take `onee_request_next || onee_isolation_state_next`
on the same edge as the existing pad copies. This removes the three-input
request, select and hold decode from the start of the arbitration and Disk II
timing paths. Sampling the current guard output would add a clock of delay.

The bus gate still checks the live fault, reset and board inhibits. vTW still
uses its own run permission. The connector drivers keep their original PHI0,
grant and isolation gates. The slot-7 bench compares all six registers with
the guard, checks the original vTW enable equation and exercises request,
deselect, lockout, park and reset.

## Vivado 2025.2 results

These full builds used the same XC7Z020-2 part, clock rates and board limits.
The margin column gives the starting optimization margin. Vivado clears the
temporary margins before the final checks. Setup and hold cover the whole
design. The last two columns count 133 MHz setup endpoints only.

| RTL | Margin (ns) | Setup (ps) | Hold (ps) | LUTs | Slices | Below 100 ps | Below 250 ps |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| dev25 | 0.200 | −54 | 36 | 38,519 | 12,185 | 134 | 539 |
| Separate bus and vTW copies | 0.200 | +76 | 26 | 38,510 | 11,632 | 0 | 148 |
| dev25 before manual repair | 0.220 | −30 | 48 | 38,462 | 11,833 | 18 | 236 |
| Separate bus and vTW copies | 0.220 | −332 | 38 | 38,503 | 11,791 | 97 | 285 |
| Copies and mask loader trial | 0.200 | −104 | 16 | 38,013 | 11,498 | 45 | 278 |
| Copies and mask loader trial | 0.220 | +24 | 48 | 38,013 | 11,915 | 1 | 84 |

Only the isolation change at the default 0.200 ns margin cleared the normal
+50 ps setup requirement in these full builds. It needed no manual repair.
Its worst path ran from the 100 MHz accelerator address generator to the
microcode ROM. The worst 133 MHz path had 123 ps of slack. The address,
data and DMA outputs had 80, 211 and 236 ps respectively. All 64,426
routable nets routed, and the constraint and bus-skew checks passed.
The final timing report lists zero unconstrained internal endpoints. Its
missing and partial I/O delay counts match dev25. The initial router
warnings used the tighter temporary margins.

The dev25 image on the bench had +10 ps setup after manual repair. In that
route, 72 of the 236 endpoints below 250 ps started at the isolation hold
register. None started there or at either new copy in the four new full
builds. Placement still matters. In the 0.220 ns isolation-only run, IIgs
SmartPort state drove the worst paths to both direction pins.

## Mask loader experiment

The trial shifted 19 successive words into the frame payload with one
shared enable. It kept the original copy time and passed the interrupted-copy
and pixel tests. Both full routes used fewer LUTs. Neither cleared the
normal setup target. The combined design below uses the shift loader.

On a copy of the +24 ps route, rerouting one accelerator cache write-enable
path raised setup slack to +41 ps. Giving the address gate a local copy of
`policy_q[1]` raised it to +67 ps with +48 ps hold. The copy used the same
clock, data, enable, reset and initial value. All 64,149 nets routed and the
bus-skew and clock-crossing checks passed. These numbers describe that
edited checkpoint only.

An incremental implementation of the trial used the passing isolation-only
checkpoint as its reference. Vivado reported 98.90% fully reused nets at
the start of routing. It finished at −228 ps setup with 38 failing endpoints.
The worst path ran from the ONE//e run gate to a PC Transporter error
counter. Use fresh placement for this change.

## IIgs pad and bank tests after dev25

Dev26 uses the passing isolation build above. We tested three other
designs at both starting margins.
Each row shows the final whole-design timing at the original limits.
The last column counts endpoints with negative setup slack on any clock
or output. Even when that count is zero, the build requires +50 ps.

| Changes on top of isolation | Margin (ns) | Setup (ps) | Hold (ps) | LUTs | Slices | Failing endpoints |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| IIgs pad registers | 0.200 | −96 | 40 | 38,539 | 11,497 | 3 |
| IIgs pad registers | 0.220 | −59 | 63 | 38,499 | 11,523 | 2 |
| Pads, Disk II lengths and mask loader | 0.200 | −116 | 60 | 37,938 | 11,310 | 7 |
| Pads, Disk II lengths and mask loader | 0.220 | +36 | 57 | 37,874 | 11,370 | 0 |
| Same with early IIgs bank selection | 0.200 | −286 | 51 | 38,169 | 11,729 | 253 |
| Same with early IIgs bank selection | 0.220 | −75 | 37 | 38,257 | 12,070 | 1 |

The first trial gave the pads a copy of the IIgs identity bit and kept
SmartPort busy in a register from start through DONE. This removed the
SmartPort state decode from the direction and DMA outputs. The next trial
also computed the Disk II nonzero flags when the ARM set each length and
shifted the mask payload. At 0.220 ns this saved 636 LUTs over dev26.
Only 55 fabric endpoints fell below 250 ps, down from 148. But the reset
path to the data direction pin had just 36 ps. Rerouting individual
branches, moving gates and swapping LUT inputs did not clear the target.

The last trial registered the IIgs target bank before ISSUE. It matched
the original simulated boot, floppy and block transfer timings. It left
a FIFO-to-state path at −230 ps in the 0.200 ns run. At 0.220 ns the
reset path to data direction missed by 75 ps. All six routes passed the
hold, pulse width, bus skew and constraint checks. The development RTL
uses the middle pair of changes and keeps the original bank selection.

## Direction register copies

When the IIgs DMA probe and SmartPort both need a copy of
`drive_q_reg`, Vivado can route the copies into two inputs of the
same LUT. The hierarchy connection command uses the leaf net name.
Reusing it joined the outputs and gave the net two drivers.

The placement hook numbers every output and checks for exactly one
driver per net. It also checks each register's inputs, clock, reset,
initial state and loads. This matches the last four routes in the table.
Using numbers only for duplicate names also passed the connection checks,
but changes the net names Vivado sees during placement.

## Board reset route

The 0.220 ns combined route had +36 ps setup on the data direction pin.
The usual post-route loop stops above +5 ps. Running all three extra
passes by hand left this path at +36 ps. Adding a register made it worse.

`scripts/refine_board_reset.tcl` tries one existing reset copy on a
separate checkpoint. It checks that the two FDREs share clock, data,
enable, reset, polarity and initial state. It moves one input of the
board isolation LUT and verifies both sets of loads. The gate also
feeds internal logic, so the script checks the entire design.
The inhibit still responds to reset between clock edges.

On the measured route, reset copy 5 shortened the path to the data
direction pin from 9.964 to 9.931 ns. Address direction slack rose from
112 to 145 ps and RDY slack from 64 to 97 ps. Whole-design setup rose
from 36 to 51 ps. Reopening the saved design
confirmed the timing. The functional netlists differed at one LUT input
and its hierarchy wiring. All 899 downstream endpoints matched.

Vivado routed all 64,461 nets. Pulse width slack was +265 ps and bus
skew slack was +5.850 ns. The design had zero unconstrained internal
endpoints and the same 68 design-rule warnings as before. The capture,
FIFO, mask and DVI placement checks passed. The simulations cover all
16 byte-write masks for track sizes, restarting the 19-word mask copy,
and matching the IIgs bus owner and pad permission on each clock.

The copy index depends on placement. Use a fresh output directory and
a routed checkpoint whose worst path starts at a reset register and
runs through the board isolation gate to a direction or RDY pin.
The final argument below selects the register with index 5. The script
refuses an already passing checkpoint and writes `refined.dcp` only if
timing, routing and constraint checks pass. It leaves the original
build, XSA and firmware unchanged.

```powershell
vivado -mode batch -source scripts/refine_board_reset.tcl -tclargs project/appletini_yarz.runs/impl_1/appletini_yarz_top_routed.dcp build/reset-route 5
```

## Accelerator timing

After the reset change, the worst setup path ran from `LOW_MODE[1]`
to microcode bit 36. To target the 100 MHz clock alone, use the optional
`accelerator` argument. Without it the script targets the 133 MHz fabric.

```powershell
vivado -mode batch -source scripts/refine_fabric_timing.tcl -tclargs build/reset-route/refined.dcp build/accelerator-route 0.150 0.050 accelerator
```

The script applies 150 ps of extra setup uncertainty during physical
optimization and clears it before checking the result. The accelerator
pass must improve its own slack and preserve both the 133 MHz and overall
setup margins. Both modes check the board limits, video timing, route,
bus skew and +50 ps setup floor before writing a candidate.

Accelerator slack rose from 51 to 154 ps. Whole-design setup rose to
69 ps and hold stayed at 57 ps. The 133 MHz, pixel and pixel-to-DVI
paths kept 145, 210 and 872 ps respectively. On a separate copy of the
dev26 route, the same trial raised accelerator slack from 76 to 155 ps
and whole-design setup from 76 to 80 ps. Neither run changed clock rates.

## Pad limits from the register clock pin

Until Dec 23 2026 the three 10 ns limits to the nine control pads had
no `-datapath_only` option. Vivado then counted the clock network delay
to the source register, about 2.6 ns, inside the 10 ns. Five full builds
of the tree without the diagnostic logic all failed on these pads. In
the last one the data paths were 7.45 to 7.47 ns and missed by 48 to
64 ps.

Each limit now starts at the fabric clock and counts only the data
path. `a2fpga_rdy_n` uses the fast output edge, which cut its data path
from 7.453 to 6.922 ns on the same routed design. The margin scripts
issue the limits in the same form.

A limit from a clock to a port overrides a limit to the port alone. The
old limits also covered the path from `a2fpga_dma_in` to `a2ctrl_inh_n`.
Without them that path falls under the 5 ns bus input limit, so it now
has its own 10 ns limit beside the other grant paths.

Full build `clean6_m231` used the new limits with a 0.231 ns starting
margin. The nine pads had +0.530 to +3.296 ns. The placer used the room:
the address direction data path grew to 8.224 ns and the `a2ctrl_dma_n`
path to 9.127 ns. The build still failed, by 62 ps on 47 endpoints, all on other
paths. Hold slack was +37 ps. Vivado reported no unbound constraints.

| Slack | Endpoints | Path |
|---:|---:|---|
| -62 ps | 32 | IIgs controller state, shadow RAM port enable, vTW core hold, video message FIFO write |
| -55 ps | 5 | Bus address, virtual bus decode, PC Transporter read counter reset |
| -50 ps | 1 | vTW core stack register to TURBO read valid |
| -43 ps | 1 | IIgs controller line cache RAM to controller state |
| -39 ps | 3 | Machine identity fault to the direction copies of the SmartPort DMA registers |
| -39 ps | 1 | Slot 2 mode register to `a2fpga_irq_n` |
| -37 ps | 1 | Accelerator request FIFO read pointer to the line cache RAM enable |
| -13 ps | 1 | vTW state to the core A register enable |
| -8 ps | 2 | Machine identity fault to Disk II stream registers |

`a2fpga_irq_n` is not one of the nine pads. Its 10 ns limit already
counted only the data path, and the margin scripts do not tighten it
during placement. Its data path was 9.841 ns in the build before and
10.039 ns in this one. `a2fpga_dma_n` under the same limit had +208 ps.

## Repeat the checks

Run the focused regressions before a full build.

```powershell
python scripts/test_onee_integration.py
python scripts/test_onee_mode_safety_guard.py
python scripts/test_onee_bus_integration.py
python scripts/test_slot7_pads.py
python scripts/test_smartport_data_phase.py
python scripts/test_smartport_native_pio.py
python scripts/test_smartport_copy_timing.py
python scripts/test_iigs_bus_safety.py
python scripts/test_apple_timing_reset.py
python scripts/test_gs_dma_probe.py --phi975
python scripts/test_disk2_woz.py
python scripts/test_disk2_turbo_time.py
python scripts/test_video_pixel_mask.py
python scripts/test_video_pixel_mask_rtl.py
python scripts/test_vtw.py
python scripts/test_vtw_turbo.py
python scripts/test_vtw_shadow_write_guards.py
python scripts/test_vtw_native_65816.py
python scripts/test_timing_margin_hooks.py
python scripts/test_timing_manifest_format.py
```

Use the stock full build and signoff limits. To repeat the first-route
tests, select a starting margin of 0.200, 0.220 or 0.240 ns in a fresh
PowerShell session. The build default remains 0.200 ns.
To inspect a routed run, pass the checkpoint and a fresh output directory.

```powershell
$env:APPLETINI_FULL_BUILD = '1'
$env:APPLETINI_POSITIVE_SLACK_ONLY = '0'
$env:APPLETINI_FIRST_ROUTE_ONLY = '1'
$env:APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS = '0.220'
vivado -mode batch -source scripts/create_project.tcl
vivado -mode batch -source scripts/build_and_export_xsa.tcl
vivado -mode batch -source scripts/report_fabric_timing.tcl -tclargs project/appletini_yarz.runs/impl_1/appletini_yarz_top_routed.dcp build/fabric-report
```

The report checks the 10 ns output limits, the 8 ns PHI0 release limit and
the fabric, pixel and accelerator clock margins. It writes hierarchy and fanout reports plus
`near.tsv` and `pad_sources.tsv`. For designs with the ONE//e run flag,
`onee_run.tsv` lists each copy, its location, its leaf load count and its
worst setup path to a fabric register. Copies that drive only pads have
no fabric slack or endpoint. Vivado counts the worst path per fabric endpoint before rounding
slack to picoseconds, up to 5,000 endpoints. The pad rows list up to 30
paths per output. The per-source file gives the worst path from each
register to each pad, even when one source takes all 30 rows. Use the
slot 5 rows in `near.tsv` for setup and hold on its inputs and the
report log for its location and fixed flag. Use the
build manifest for overall signoff. The dev26 board run exercised native
IIe file reads. It does not qualify the IIgs bus or prove timing across
multiple placements.
