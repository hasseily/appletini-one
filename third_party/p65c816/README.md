# P65C816 — 65C816 CPU core

A SystemVerilog conversion of the VHDL 65C816 CPU core written by
**srg320** for [SNES_MiSTer](https://github.com/MiSTer-devel/SNES_MiSTer),
with modifications for the Apple IIgs.

## Provenance

Appletini imports the CPU from Multitini branch `0.9.0`, commit
`8b199d9b398f1cce9d45c0f2bbf71e84e58796b6`. This is the core that Multitini
qualified at 100.227 MHz on the XC7Z020-2. `P65C816.sv`, `mcode.sv`, `ALU.sv`
and `AddSubBCD.sv` come from `hdl/core/apple_iigs/ports`. `AddrGen.sv` and
`P65C816_pkg.sv` come from `third_party/apple-iigs/upstream/rtl/65C816`.

Appletini exposes the PC in `P65C816.sv`
(`DEBUG_PC`) and the WAI/STP state (`BUS_ACTIVE`) to its bus controller.
It samples NMI on each processor clock, including while a bus access stalls,
and retains the edge until the interrupt sequencer accepts it.

In `mcode.sv`, `state_minus_one` was a net
declared with an initial expression. With `SPLIT_READ=0` Vivado left it
without a driver (warning `Synth 8-3848`) and the built CPU stayed at
address 0, though simulation passed. A continuous assignment now drives it.

`hdl/apple/vtw_acc_island.sv` sets `SPLIT_READ=1` and `STAGE_ADDRESS=1`,
as Multitini does. `DIN_L0` carries the byte from the island's cache,
`DIN_OTHER` the byte from the bus controller, and `DIN_USE_L0` selects
between them. `D_IN` carries the selected byte. The island holds `CE` low
while `ADDRESS_READY` is low. `scripts/test_p65c816_vectors.py` builds
the core with `SPLIT_READ=1` and `STAGE_ADDRESS=0`.

Appletini adds an operand fold. `OPND_L0` and `OPND_OTHER` offer the byte
after an opcode, with a valid flag each. When the offered lane is the one
in use and the opcode is an absolute or long mode (`xD`, `xF`, `x19`), the
core takes the low address byte with the opcode and goes to state 2. A
direct mode (`x1`, `x5`, `x6`, `x7`, `x12`) with a zero low byte in D goes
to state 3. `FOLD_ADDRESS` reports a fold. `mcode.sv` checks at elaboration
that each skipped microcode word is the one the fold stands for. The
vector script runs this with `--fold-address`. The island enables it for
//e TURBO and IIgs Max. At the end of a word the island can offer the
first byte of the next cached word on the same page. It checks both
tags and matches the saved address to PC and the program bank. On IIgs
ROM hits it checks the operand's valid bit and preserves the mapped
CFFF read.
Paced modes and controller replies fetch each byte separately. Only an
accepted fold adds an extra guest cycle to the IIgs count.

The CPU and fabric share the 133 MHz clock. The CPU exposes the program
bank and marks sequential fetches. The cache can read the next program word
without issuing a bus cycle. A taken branch keeps the current word. On each
use the cache checks the full bank and word address against the current PC.

With both read and address staging enabled, the microcode ROM reads the
one-step and two-step successors in parallel. The page carry and mode bits
select the next word. The same register holds the default fetch word.
The address unit adds the saved carry and high index in one step. Binary
logic uses the unmodified operand. The microcode tests check these control
assumptions and compare both successors against the direct lookup.

The 65C02 uses a separate core in `hdl/apple/w65c02_core.sv`.

The instruction harness `hdl/sim/p65c816_single_step.cpp` and its list of 44
documented WDC boundary cases come from the same Multitini commit. On Linux
or WSL, run `python3 scripts/test_p65c816_vectors.py --vectors <65816 test repo>`
with Verilator, a C++ compiler, and Git. The runner reads the published blobs
at commit `c5f9c8b32c7d9a207340df6960571bbda252c8fa` and reports exact
matches and documented boundary cases separately.

The original core is the `P65C816` VHDL implementation in
`rtl/CPU/` of SNES_MiSTer (`P65C816.vhd`, `AddrGen.vhd`, `ALU.vhd`,
`AddSubBCD.vhd`, `BCDAdder.vhd`, `MCode.vhd`, `P65816_pkg.vhd`).
Those files were translated to SystemVerilog/Verilog, preserving the
microcode-driven structure and the cycle-level bus behaviour, and then
extended for this core's needs.

Upstream: https://github.com/MiSTer-devel/SNES_MiSTer
Author:   srg320 — https://github.com/srg320

## Changes from the original

- Translated from VHDL to SystemVerilog / Verilog.
- `ABORT_N` handling and the `VPA`/`VDA`/`VPB`/`MLB` bus-status outputs are
  exercised by the Apple IIgs memory controller, which needs them to
  distinguish opcode fetches, data cycles and vector pulls for shadowing
  and language-card decode.
- Timing adjusted for the IIgs FPI/Mega II bus: the core is driven by a
  clock enable (`CE`) and stalled via `RDY_IN` so the memory controller
  can insert the IIgs's RAM-refresh and slow-bus stretch cycles.
- Assorted fixes found while running the Apple IIgs ROM self-tests and
  the 65C816 instruction-level test suites.

## Files

| File | Role |
|------|------|
| `P65C816.sv` | Top level: state machine, registers, bus interface |
| `P65C816_pkg.sv` | Shared types and microcode record definitions |
| `mcode.sv` | Microcode ROM — decodes opcode to control signals |
| `AddrGen.sv` | Effective-address generation |
| `ALU.sv` | Arithmetic/logic unit |
| `AddSubBCD.sv` | Binary and BCD add/subtract with parallel nibble carries |

## License

GPL-3.0-or-later, inherited from SNES_MiSTer. See `LICENSE` in this
directory for the full text.
