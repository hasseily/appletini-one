# P65C816 — 65C816 CPU core

A SystemVerilog conversion of the VHDL 65C816 CPU core written by
**srg320** for [SNES_MiSTer](https://github.com/MiSTer-devel/SNES_MiSTer),
with modifications for the Apple IIgs.

## Provenance

Appletini imports the CPU from Multitini commit
`b345be549c3620d327a062eac6f73ae517251bfd`. The top level and microcode
come from `hdl/core/apple_iigs/ports`. The other modules come from
`third_party/apple-iigs/upstream/rtl/65C816`. Appletini exposes the PC and
WAI/STP state to its bus controller and samples NMI on each processor clock,
including while a bus access stalls. In `AddSubBCD.sv` each nibble computes
both carry-in cases in parallel. `adder4.v` uses inferred FPGA carry logic.
The original nibble cell still defines decimal correction and overflow.
The ALU uses the unshifted operand for binary operations and computes the
increment and decrement zero flags from the input. A simulation assertion
in `mcode.sv` checks the microcode control combinations this relies on.
The CPU decodes the interrupt program-address qualifier in state 1 directly.
A second assertion checks it against the original last-cycle condition.

In ONE//e TURBO, the wrapper can offer the first operand together with
its opcode from a validated bank-zero instruction cache entry. For selected
absolute or long instructions the core loads the low address byte on the
opcode edge. For selected direct-page instructions it can also load the
direct-page address when D is page-aligned. The normal microcode executes
the rest of the instruction, including its interrupt boundary. The
microcode table assertion checks the complete control word for every
opcode eligible for this shortcut.

The Appletini ONE//e wrapper selects `PIPELINED=1`. The core presents the
address and write data during prepare, then captures the decoded control
word and ALU operands. It updates architectural state when the controller
asserts CE. The default fetch controls allow a validated bank-zero opcode
to follow a data hit on the next fabric clock. The slot ROM harnesses use
the single-step core as their Apple bus model.

The instruction harness and its list of 44 documented WDC boundary cases
in `hdl/sim/p65c816_*` come from the same Multitini commit. On Linux or WSL,
run `python3 scripts/test_p65c816_vectors.py --vectors <65816 test repo>`
with Verilator, a C++ compiler, and Git. The runner reads the published blobs
at commit `c5f9c8b32c7d9a207340df6960571bbda252c8fa` and reports exact
matches and documented boundary cases separately.
Pass `--fold-address` to offer the cached operand in the instruction tests.
The harness checks the expected number of folded operands as well as final
registers and memory.

Appletini's accelerator latches the `W65C02` input in reset. In 65C02 mode
the same sequencer uses spare words in the existing microcode ROM for the
WDC bit instructions, reserved NOPs and bus-cycle differences. The CPU
shares its registers, ALU and address generator between the two modes.
Run `python3 scripts/test_p65c816_w65_vectors.py --vectors <65x02 test repo>`
to check registers, RAM and bus cycles with cached operands enabled and
disabled. The runner uses the original Appletini fixture's dummy-read
correction for STA abs,X and STA abs,Y. Directed tests drive reset, RDY,
IRQ and NMI, including waking WAI on the very edge that accepts an NMI.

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
| `AddSubBCD.sv` | Binary and BCD add/subtract |
| `BCDAdder.v` | BCD adder used by `AddSubBCD` |
| `adder4.v`, `bit_adder.v` | Adder primitives |

## License

GPL-3.0-or-later, inherited from SNES_MiSTer. See `LICENSE` in this
directory for the full text.
