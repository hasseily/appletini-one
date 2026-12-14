# FPGA fabric timing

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
normal setup target. The working tree retains the original loader.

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

Dev26 uses the passing isolation build above. Its HDL inputs match the
working design. We tested three other designs at both starting margins.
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
reset path to data direction missed by 75 ps. We kept all three trials
out of the default HDL. All six routes passed the hold, pulse width,
bus skew and constraint checks.

## Direction register copies

When the IIgs DMA probe and SmartPort both need a copy of
`drive_q_reg`, Vivado can route the copies into two inputs of the
same LUT. The hierarchy connection command uses the leaf net name.
Reusing it joined the outputs and gave the net two drivers.

The placement hook now numbers duplicate output names and checks for
exactly one driver per net. It still compares the inputs, clock, reset,
initial state and load lists. The last four trials in the table used
unique numbers on every copy. The final hook changes only duplicates
to keep existing placement inputs stable. We checked it on the three
optimized checkpoints before placement. All 30 original output names
stayed the same on dev26. On the 37-copy and 29-copy trials the two
outputs reached distinct I2 and I0 pins. The full routes above predate
this last naming change.

## Repeat the checks

Run the focused regressions before a full build.

```powershell
python scripts/test_onee_integration.py
python scripts/test_onee_mode_safety_guard.py
python scripts/test_onee_bus_integration.py
python scripts/test_slot7_pads.py
python scripts/test_iigs_bus_safety.py
python scripts/test_apple_timing_reset.py
python scripts/test_gs_dma_probe.py --phi975
python scripts/test_vtw.py
```

Use the stock full build and signoff limits. To inspect a routed run, pass
the routed checkpoint and a fresh output directory to the report script.

```powershell
$env:APPLETINI_FULL_BUILD = '1'
$env:APPLETINI_POSITIVE_SLACK_ONLY = '0'
$env:APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS = '0.200'
vivado -mode batch -source scripts/create_project.tcl
vivado -mode batch -source scripts/build_and_export_xsa.tcl
vivado -mode batch -source scripts/report_fabric_timing.tcl -tclargs project/appletini_yarz.runs/impl_1/appletini_yarz_top_routed.dcp build/fabric-report
```

The report checks the 10 ns output limits, the 8 ns PHI0 release limit and
the fabric setup uncertainty. It writes hierarchy and fanout reports plus
`near.tsv` and `pad_sources.tsv`. Vivado counts the worst path per fabric endpoint before rounding
slack to picoseconds, up to 5,000 endpoints. The pad rows list up to 30
paths per output. The per-source file gives the worst path from each
register to each pad, even when one source takes all 30 rows. Use the
build manifest for overall signoff. The dev26 board run exercised native
IIe file reads. It does not qualify the IIgs bus or prove timing across
multiple placements.
