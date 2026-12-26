# Build and Utility Scripts

Run scripts from the repository root unless a script's help says otherwise.

The Appletini demo-disk, HGR asset, SuperSprite builders, and demo/network
software tests live in
[appletini-software](https://github.com/hasseily/appletini-software/blob/main/demos/appletini_demos/README.md).
The AUX, AD8088, and Appli-Card software builders and CP/M disk utility
live there under `diagnostics/`.

The border/overlay and AD8088 source checks use the sibling software
checkout; override its location with `APPLETINI_SOFTWARE_ROOT`.

## Hardware

- `create_project.tcl`: recreate the Vivado project from `hdl/hdl_sources.txt`.
- `build_and_export_xsa.tcl`: synthesize, implement, write the bitstream, and
  export `project/appletini_yarz_top.xsa`.
- `create_vitis_workspace.py`: recreate the Vitis platform, golden updater,
  CPU1 renderer, and frontend applications from `ps_sources/`.

```bat
vivado -mode batch -source scripts/create_project.tcl
vivado -mode batch -source scripts/build_and_export_xsa.tcl
vitis -s .\scripts\create_vitis_workspace.py
```

Normal builds start from current synthesis with no incremental reference.
Recreate the project when its source list or block design changes. To request
an incremental comparison, name a tested checkpoint explicitly:

```powershell
$env:APPLETINI_INCREMENTAL_REF_DCP = ".vivado_cache/appletini_yarz_top_known_good.dcp"
vivado -mode batch -source scripts/build_and_export_xsa.tcl
Remove-Item Env:APPLETINI_INCREMENTAL_REF_DCP
```

Set `APPLETINI_TIMING_DIAGNOSTICS=1` on a full build to add congestion,
high-fanout-net, and QoR reports. Each build writes an immutable record under
`.timing_runs/<build-id>/`. The two CSV files at the root of that directory
track build results and the top ten setup paths.

`create_project.tcl` sets the fabric MMCM to a 1,200 MHz VCO after the
block design propagates the input clock. Dividing by 9 and 6 keeps the
outputs at 133.33 and 200 MHz. `check_onee_cpu_clock.tcl` checks the
integer factors on the routed design.

`configure_vivado_run_profile.tcl` uses default synthesis, Explore logic
optimization, AltSpreadLogic_high placement, Explore then AggressiveExplore
pre-route physical optimization and Explore routing for new and existing
projects. It clears old hooks and extra options and sets eight
worker threads in each run. `-jobs 8` alone does not set the worker count.
The route hook runs the post-route physical optimization and repair; the
separate post-route run step stays disabled.

Before logic optimization, the flow applies a temporary fabric setup margin
and tightens the nine 10 ns Apple control pad limits and the 8 ns PHI0
release limit by the same amount.
The default margin is 0.200 ns. Set `APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS`
to select a margin from 0.200 to 1.000 ns in 0.001 ns steps.
For the dev72 test build (`t72o_gmsp340`), set
`APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS=0.340` and
`APPLETINI_POSITIVE_SLACK_ONLY=1`. This requires positive setup slack
at nominal limits. The release target remains +0.050 ns.

The margin moves in three stages, and the pad limits move with it:

| Stage | Hook | Margin at the default |
|---|---|---|
| Logic optimization | `apply_fabric_timing_margin.tcl` | 0.200 ns |
| Placement and physical optimization | `set_placement_timing_margin.tcl` | 0.300 ns (0.100 ns more) |
| Routing | `set_routing_timing_margin.tcl` | 0.120 ns (0.080 ns less) |

Placement with the larger margin leaves room for route delay. Routing with
the full margin lost about 0.3 ns on this design, because the router gave up
paths it could have met. `set_routing_timing_margin.tcl` also runs one
`phys_opt_design -directive AggressiveExplore` before it lowers the margin.

After routing, `finish_video_timing.tcl` applies the routing margin to the
pixel and accelerator clocks and runs one `phys_opt_design -directive AggressiveExplore`
across all path groups. It then restores all three clocks and the Apple
output requirements. If setup slack at nominal
limits is 0.005 ns or less, it runs `phys_opt_design` up to three more
times, with AggressiveExplore, AlternateFlowWithRetiming and
AggressiveExplore in turn. Between two of them it reroutes with
`route_design -tns_cleanup` and `route_design`. Applying the pixel margin
before placement was measured and rejected.

The hook measures the design after each of these commands. It saves the
design each time the slack is the best so far, and it reopens the saved
design at the end if the last result is worse. A plain `route_design`
rips up the failing nets of a routed design and loses slack, but the next
`phys_opt_design` then often ends better than the one before. One dev72
log shows -0.277 ns after the first route, -0.441 ns after the reroute and
-0.231 ns after the next `phys_opt_design`. Three `phys_opt_design` runs
on the same design with no reroute stayed at -0.277 ns. Until December 26,
2026 the hook also rerouted after the last `phys_opt_design` and kept that
result: -0.358 ns in the same log.

Three December 2026 moonshot builds failed the old profile by 0.16 to 0.52 ns.
The same steps, run by hand from each build's post-opt checkpoint, passed by
0.015 to 0.062 ns; one of the three needed the repair loop. Nearby margin
pairs gave results from -0.106 to +0.077 ns, so a later RTL change may still
miss.

Set `APPLETINI_FIRST_ROUTE_ONLY=1` to skip the fallback loop. The build
checks that Vivado ran exactly one `route_design` command. It records
`route_design_calls`, `first_route_only` and `first_route_wns_ns` in the
manifest. Vivado may still rework individual nets within that command.

Before placement, `replicate_direction_sources.tcl` gives the two direction pads,
the two translator enables, both RDY outputs and the IRQ, DMA and INH driver
inputs local source registers. It first copies shared LUTs for the pad paths
and checks each copy's function and inputs. For each eligible source with
loads outside these paths, the
hook adds a twin flip-flop with the same D, CE, reset and clock nets and
the same INIT. It moves only loads whose downstream paths all end at
Apple pads. A LUT that also drives an internal register stays on the
original source. Each twin equals its original in every clock cycle.
The hook skips synchronizers and protected registers. It checks the full
fanout of each twin after rewiring and stops the build on any difference.
The manifest records the hook hash and the twin count of the routed
design. In ten runs without the hook a direction path was the worst path
each time (-0.09 to -0.45 ns). With the original hook, the first run had
+0.27 ns on both pads.

The hook checks that it created the slot 5 enable copy. That copy can
move with the others inside the hard `pblock_dir_twins` region. The
original slot mask stays free to move. The [placement comparison](../README_FABRIC_TIMING.md#placement-review)
explains why the hook no longer fixes that register at `SLICE_X98Y34`.
When reviewing the route, check setup and hold on
its D, CE and reset inputs as well as the 10 ns limit to `a2fpga_dir_a`.

In the dev20 bench build, the slot 5 path improved from -0.066 ns to
+1.037 ns. Four paths still missed setup. Three ran from reset to
`a2fpga_dir_a`, `a2ctrl_dma_n` and `a2fpga_dir_d`. The fourth ran from
`ss_lcram_write` to the vTW message FIFO. Worst setup slack was -0.064 ns
and worst hold slack was +0.019 ns.

The [dev1 and dev2 timing notes](../README_A3_B1.md#historical-dev1-and-dev2-timing-options)
record the earlier +0.480 ns build settings and placement trials.

The fabric-only hooks reject any existing pixel or accelerator margin.
Only the routed hook sets and clears those two margins. Both checkpoint
refinement scripts check all three clocks before and after their changes.
Packaging, firmware audit and promotion require explicit zero values for
all three final user uncertainties. Older manifests without the accelerator
field lack that evidence and fail these checks.

The build reopens the final design and checks all three clocks' nominal
uncertainty, the original board requirements, all 32 Apple/Gray-pointer
bounds, and the full timing/route reports. Export requires global setup
WNS of at least `+0.050 ns`, nonnegative hold and pulse width, and no failing
or unconstrained internal endpoint. Never package a bitstream from a run
that stopped at that gate.

Promotion requires two consecutive clean full builds of the same commit. Both
must have setup WNS of at least `+0.050 ns`, nonnegative hold and pulse width,
no timing failure, no bad route or bus skew, no missing XDC object, and no
extra rescue pass. Both builds must also use the same Vivado version and the
same synthesis, placement, route, and physical-optimization settings. Package
the first build's exact XSA and bitstream, test its named firmware on hardware,
then bind that firmware hash to the build:

```powershell
python scripts/package_timing_firmware.py <tested-build-id>

vivado -mode batch -source scripts/mark_timing_hardware_validated.tcl `
  -tclargs <tested-build-id> `
  boot-menu,disk-ii,smartport,vtw,mb-audit,linear-overlay,sdd,uthernet,ssc,reset

vivado -mode batch -source scripts/promote_timing_candidate.tcl `
  -tclargs <tested-build-id> <confirm-build-id>
```

Promotion copies the tested build's checkpoint to the known-good incremental
reference.

Run the timing-tool tests after changing this flow:

```powershell
vivado -mode batch -source scripts/test_timing_tooling.tcl
python scripts/test_timing_margin_hooks.py
python scripts/test_vivado_run_profile.py
python scripts/test_timing_manifest_format.py
python scripts/test_timing_firmware_packaging.py
# After a normal full build; checks saved properties without changing them:
vivado -mode batch -source scripts/test_timing_run_properties.tcl
```

## Images and Programming

- `make_boot_bin.bat`: create manifest-appended `BOOT.BIN` from the FSBL and
  golden updater; fail if the final file exceeds a 1 MiB golden slot.
- `make_firmware_bin.bat`: create `FIRMWARE.BIN` from the FSBL, bitstream,
  CPU1 renderer, and frontend, then append its manifest.
- `image_manifest.py`: append or verify the fixed image role, recovery, size,
  and CRC32 manifest.
- `program_boot.bat`: factory and bench recovery tool that programs `BOOT.BIN`
  at QSPI offset `0x00000000`; it is not the field-update path.
- `program_firmware_slot.bat`: program tagged firmware at its product's
  flash-slot offset.
- `serial_firmware_update.py`: upload `FIRMWARE.BIN` through the golden UART
  monitor with XMODEM-CRC.

```bat
scripts\make_boot_bin.bat
scripts\make_firmware_bin.bat
python scripts\image_manifest.py verify .\BOOT.BIN --role golden --require-recovery-capable
python scripts\image_manifest.py verify .\FIRMWARE.BIN --role firmware --require-recovery-capable
python scripts\serial_firmware_update.py .\FIRMWARE.BIN --port COM3 --reboot-golden
```

The serial updater requires pyserial. The normal field-update path installs
`FIRMWARE.BIN` from the SD root and verifies the complete programmed image.
`make_boot_bin.bat` passes `--max-size 0x100000`; this limit includes the
32-byte manifest.

For a Golden update, put the supplied `BOOT.BIN` in the SD root and use
**About > Update Golden Boot... > Update and reboot** in the initial boot
configuration menu or isolated ONE//e menu. Finish downloads, printing,
screenshots and SD sharing first. The serial `:selfupdate` alternative
requires those activities to have finished manually. See the
[Golden Boot Update guide](../README_BOOT_UPDATE.md#golden-boot-update).

Self-update stages and checks the new file in golden B at `0x00100000`. B must
boot and validate itself before it copies the image to golden A at offset zero.
B stays valid as A's backup.

## Generated Apple II Artifacts

The `build_*` and `gen_*` scripts assemble ROMs and demo programs or convert
verified binary assets into C/SystemVerilog data. Generated source identifies
its generator and input where practical. Regenerate the artifact instead of
editing generated byte arrays by hand.

## Regression Checks

`test_*.py` scripts perform focused source, protocol, model, or simulator
checks. Most run directly with Python from the repository root:

```bat
python scripts\test_applicard_card.py
python scripts\test_uthernet2_card.py
python scripts\test_config_profiles.py
```

Run `python scripts\test_vtw.py` for the simulator-backed vTW gate. It includes
pin-level Disk II response timing, native and vTW raw WOZ read/write, and an
end-to-end vTW-core-to-Disk-II run at every speed preset plus the slug override.

Run `python scripts\test_axisimple_wrapper.py` after PS-to-PL AXI write-path
changes. It checks write-address/data skew, bursts, backpressure, reset, client
selection, and write-response order through the real AxiSimple wrapper.

Run `python scripts\test_psram_driver_iddr_reset.py` after PSRAM capture or
reset changes. It compares reset modes, both capture phases, a mid-read reset,
and the first read after reset through the real tape and input-DDR path.

Run `python scripts\test_ssi263_native_integration.py` after SSI263 bus,
response, or start changes. Run the focused `test_ssi263_native_*.py` checks
after changes to the native engine, source, tract, or pitch.

Simulator-backed checks require the Xilinx simulation tools on `PATH`.
Hardware-facing scripts document their required UART, JTAG, SD, or USB setup in
their command-line help.

## Flash Layout

The region offsets and capacities are defined in
[`multiboot.h`](../ps_sources/lib/multiboot.h) and used by
[`updater_layout.c`](../ps_sources/bootloader/updater_layout.c).
See [the current flash layout](../README_BOOT_UPDATE.md#flash-layout) for
both firmware slots, both Golden slots and the two metadata sectors.
