# Moonshot accelerator plan

Start from Appletini `1.4.0dev2` on branch `moonshot`. Use the 65816 from Multitini commit `b345be549c3620d327a062eac6f73ae517251bfd`. Qualify one change at a time in this order.

| Milestone | Where the 65816 runs | What earns a pass |
|---|---|---|
| 1 | Isolated ONE//e on A3 and B1 | Real software boots in emulation mode. Native-mode code runs across banks. The Apple connector stays inactive. |
| 2 | Physical //e on A3 and B1, then II and II+ on B1 only | The same CPU and memory map pass real slot I/O, interrupt, DMA takeover, reset and handback tests. |
| 3 | Physical IIgs on B1 only | The accelerator boots GS software and shares memory transparently with an independent DMA card. ROM 0/1 and ROM 3 each need hardware evidence. |

**A3 must never become a IIgs bus master.** The ARM must reject that request from the menu, UART and saved profiles. Enforce it independently at the FPGA pads. Unknown board IDs and unknown or conflicting host reports must also keep the master drivers inactive. Board revision, host model and the CPU running the menu are three separate facts.

## 1. Replace the CPU and prove it in ONE//e

- **FPGA.** Connect the Multitini core at `hdl/apple/vtw_core_top.sv`. Keep its full 24-bit address until decode. Advance one CPU cycle per accepted response. Internal cycles and WAI/STP must cause no memory or I/O side effects. Keep NMI edges across waits and qualify instruction prefetch with the program bank. The old CPU can serve as a comparison build during bring-up.
- **Memory.** Keep the existing Apple map in bank zero. Give native programs a documented range of Appletini RAM. Check long loads, stores and jumps at the same offset in different banks, including offsets that decode as I/O in bank zero. Prove that RamWorks and SmartPort transfers cannot corrupt a native bank, including across a mode change, flush or reset. Size and benchmark the backing RAM before fixing the published map.
- **ARM and ROM.** Use the existing ONE//e launch and speed controls. Reset the 65816 into 8-bit emulation mode and test the transition to and from native mode. On an accelerated restart, keep the motherboard identity learned by the physical slot-7 ROM. Preserve the SmartPort signature and the existing boot handoff.
- **Pass.** Run Multitini's pinned instruction vectors and interrupt/stall tests against the imported core. Boot DOS 3.3 and ProDOS through the actual ONE//e motherboard. Exercise Disk II, SmartPort, keyboard, video, reset and native code. Run the same programs at 1 MHz, divided speeds, MAX and TURBO. Record timings and throughput against dev2. WDC's emulation mode supports the documented 6502 instruction set with differences. Software that depends on NMOS undocumented opcodes needs separate coverage. [W65C816S data sheet](https://www.wdc65xx.com/wdc/documentation/w65c816s.pdf)

## 2. Run the same core on the physical Apple II family

We support the original ONE (A3) only on the Apple //e. Qualify A3 and B1
on the //e first. Repeat on the II and II+ with ONE+ (B1) only, using
[physical slots 1–6](README_SLOT_DECODE_PLAN.md#decisions).

Reuse the existing legacy-host DMA path and board-specific pad controls. Test a real slot card, physical IRQ/NMI, reset during a transfer, accelerator disable, pending video writes and the II/II+ refresh behavior. Boot through logical slot 7 and check SmartPort transfers in both directions. The original host CPU must resume through the documented handback sequence.

Use the normal Vivado implementation, constraint audit and packaging flow for a bench candidate. Dev3 used the +0.050 ns setup target. For dev4 and later development candidates, set `APPLETINI_POSITIVE_SLACK_ONLY=1` and require routed setup slack strictly above zero with passing hold, pulse-width, pad and bus-skew checks. Report application throughput separately from FPGA slack. Keep physical IIgs master permission off through this milestone.

## 3. Build the B1 IIgs master around shared memory

**Transparent third-party DMA is part of the first supported IIgs version.** A stock card and its existing driver must see the latest CPU write to any RAM bank the accelerator advertises as GS memory within the card's addressing range. The accelerated CPU must see a DMA write immediately after handback, including a change to an instruction already in its cache. A driver-specific buffer or a private bank visible only to the accelerator does not meet that requirement.

1. **Prove the two-master memory contract first.** Appletini RAM can cache GS memory. Start with physically installed, DMA-visible RAM as the authoritative copy. Prototype write-through or drain writes before yielding, freeze new CPU stores, and invalidate cached data and instructions changed by the other master. Invalidation of the entire cache on handback is a valid first implementation. Verify whether an upstream master can revoke the grant before dirty data drains. If it can, shared writes must already be visible when that happens. Advertise extra Appletini-backed GS banks only after an unmodified card can DMA to every advertised bank.
2. **Prove B1 arbitration at the connector.** Give the GS accelerator its own master permission, conditional on a validated B1, a confirmed IIgs and a controlled motherboard-CPU handoff. Keep unrelated master requests behind their existing permissions. Schedule takeover on a known slow access, handle the physical CPU's interrupt-vector hazard, and arrange a defined parked CPU state when yielding. B1 must respect incoming priority, give downstream cards a chance to acquire the bus, and recover from grant loss, reset, stopped PHI0 and reconfiguration. Test two cards requesting together in both priority orders. The B1 read-only probe passed UART reads of 1 to 32 bytes on a physical IIgs ROM 01. Connector timing and arbitration with a second card still need bench checks. See the [ROM 01 bench run](README_IIGS_SAFETY.md#rom-01-bench-run). Apple specifies the grant-chain protocol and the timing of the physical signals. [IIgs Hardware Reference, chapter 8](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf) · [Apple IIgs Technical Note 68](https://apple2.gs/technotes/tn-iigs-068/)
3. **Implement the GS memory and I/O map.** Reuse Multitini's GS MMU decode where it matches the motherboard. Distinguish private CPU work, shared fast RAM, slow banks, shadowed video writes, motherboard I/O and slot I/O. Track the physical DMA bank register at `$C037` and preserve the bank the third-party driver selected across every grant. Handle vector pulls, IRQ/NMI, reset, slot-ROM ownership and ROM revision. Load or map the installed system ROM without using its contents as a host-ID fingerprint. Apple documents expansion cards whose RAM does not support native GS DMA. Record those hardware limits explicitly. [Apple IIgs Technical Note 21](https://apple2.gs/technotes/tn-iigs-021/)
4. **Demonstrate the full path.** In simulation, make the two masters alternate reads and writes to the same byte, the same cache line and the same offset in different banks. Include dirty writes, instruction fetches, bank changes, concurrent requests, reset and aborted transfers. On B1 measure PHI0, incoming grant at Y13, DMAO_EN at Y20, outgoing grant after U434, the shared /DMA line, DIR_A, DIR_D and XCVR_OE#. Check Apple's 100 ns /DMA and 120 ns address deadlines from PHI0 falling. Measure release at the connector. Then boot GS/OS on each supported ROM family and exercise interrupts, video, storage and an independent physical DMA card in both directions. Run A3 negative pad tests in the same suite.

### B1 bench order and FPGA builds

Keep the tests independent even when they share a bitstream. Use UART
to select a test and RAM to load its program. Keep all test modes off
at reset. A fault or loss of grant must stop the active master. Keep
the production GS menu, saved profiles and general DMA paths closed
until the full checks above pass.

1. **Check one write first.** Run the [guarded scratch test](README_IIGS_SAFETY.md#guarded-scratch-write)
   at Normal speed on ROM 01. Require independent CPU and DMA readback,
   unchanged guards, clean handback and no new bus warnings.
2. **Check transfers and bank selection.** Under separate commands, try
   bounded blocks, page crossings, Fast mode and safe scratch areas in
   installed RAM and video banks. Check the same offset in two banks
   with different data. Prove a way to change the physical DMA bank
   during an accelerated session and restore the driver's bank before
   yielding. The read tests used the motherboard CPU to set `$C037`.
3. **Check takeover and return.** Exercise the slow-cycle handoff and
   parked CPU, grant loss, reset, stopped clock and interrupt cases.
   Verify timing at the connector. Keep the CPU test behind its own
   B1-only permission and exclude concurrent use of the UART probe.
4. **Run the first vTW test.** At low speed with caching off, fetch a
   short 65816 program from known RAM, change one guarded byte, then
   let the motherboard CPU check the result. Add native long loads,
   stores and jumps only after bank selection works.
5. **Boot the full map.** Verify the GS decode, installed ROM, interrupts,
   slot 7, shadowing and write-through on the bench. Test ProDOS and
   GS/OS before enabling caches, then repeat with DMA snooping or
   invalidation. Exercise both card priority orders and both ROM
   families. Repeat at higher speeds, including MAX and TURBO.

Dev16 missed timing. Dev17 combines the [six bench runs](README_IIGS_SAFETY.md#dev17-bench-order)
for steps 1–4 in one design. Qualify each command on the same board
before moving to the next. The first bank test checks a single round
trip between banks zero and one. The first CPU test runs a fixed native
sequence in bank zero. Neither proves arbitrary bank access, video
writes, interrupt handling or cooperation with another master.

Aim to cover the remaining checks and step 5 in the next design.
The bank and handback results will determine what that design needs.
Keep the same probe and test programs for retries. Require final routed
timing before installation. Changing a RAM test program or test order
alone needs no Vivado run.

Dev18 passed the fixed bank-zero 65816 test four times at Normal and
four times at Fast on the ROM 01 B1. The next board test runs a long
load, store and jump across banks zero and one. The two RAM helpers
select Normal or Fast on the same FPGA image. See the
[banked test and expected results](README_IIGS_SAFETY.md#banked-vtw-test-after-dev18).

Target one routed development image for the banked test and the first
cache-off ROM boot. Keep them separately selectable. First exercise
the banked command. Then trace the real ROM reset vector, ROM fetches
and slot-7 handoff. Reaching the ProDOS loader gives a repeatable first
boot checkpoint. The current diagnostic supplies a local reset vector
and masks interrupts. The boot path needs the GS memory map, shadow and
slot selection, interrupt delivery and a way to stop and release the
bus. Develop those in simulation while the scope is unavailable. Use
the same routed image for the connector measurements when it arrives.

Dev19 implements both paths. The cache-off boot uses the installed ROM
and motherboard memory decode. The UART starts and stops it independently
of the production accelerator menu. The simulation runs the native bank
helper and the vTW 65816, checks interrupt vectors, and transfers the
ProDOS boot block through the production slot-7 firmware. On a ROM 01
with a B1, the banked test passed at Normal and Fast. The cache-off vTW
reached a BASIC prompt. From there, `PR#7` booted ProDOS 2.4.3 from the
Appletini disk, and the launcher loaded `BASIC.SYSTEM`. The cache-off
vTW stopped during System 6.0.4 startup with `Unclaimed Sound Interrupt 08FF`.
The motherboard CPU booted the same disk into Finder. A second vTW
takeover caught the first sound-handler call before slot 7 booted.
After selecting DOC register `$E0`, the low pointer later read `$22`
on the vTW and `$E0` in a native control. At the next handoff the
motherboard observed a wrong pointer before the first data read, even
when the helper selected Normal speed at every handoff. The revised
GS master sends the four mapped Sound GLU register writes to the
native CPU. The two-core simulation passed the register sequence.
Dev20 uses this master for both cache misses and physical I/O. It serves
eligible reads from a 1 KB cache, and the boot menu can launch it on B1.
Repeat the ROM 01 Finder boot on the board to check the fix. The cached
two-master tests are still pending. See
the [dev19 boot procedure](README_IIGS_SAFETY.md#dev19-cache-off-boot-on-b1).

## SD sharing in dev8

USB host eject, leaving the USB or FTP sharing screen, and closing the menu
return the SD card to the Apple. Firmware remounts the volume, reopens the
SD-backed SmartPort images and reads both configured Disk II images again.
An image deleted during sharing leaves its drive empty. RAM32 keeps its
contents. The host regression exercises image replacement, deletion and a
cancelled USB handover.

## CPU choice on the Apple II family

The **CPU** selector on the **TransWarp** tab offers **65C02** and
**65816** in ONE//e and on supported physical II, II+ and IIe hosts.
The profile stores the request. The FPGA latches it while the CPU is in
reset. A live speed change or menu pause keeps the running CPU. On a
physical IIgs the menu shows a dimmed **65816**. Both the ARM and the
FPGA enforce the choice even if a profile requests 65C02. The profile
retains that choice for the user's next non-IIgs session.
B1 IIgs acceleration still depends on milestone 3.

Each choice has its own core. The 65C02 is `hdl/apple/w65c02_core.sv` on
the 133.33 MHz fabric clock. The 65816 is the Multitini 0.9.0 core in
`third_party/p65c816`, the one Multitini qualified at 100.227 MHz on the
XC7Z020-2. The current experiment puts the 65816 and its private read
cache on the fabric clock in `hdl/apple/vtw_acc_island.sv`. The core
in reset drives nothing.
Both use the same shadow memory and bus controller.

A trial with one shared core for both instruction sets passed its
instruction vectors but did not close timing on the whole card. Seven
builds missed setup by 0.23 to 2.32 ns. Its microcode block RAM limited
the paths on both sides of it. The two-core cost in LUTs is small:

| CPU instance | LUTs | Flip-flops | 36 Kb block RAMs |
|---|---:|---:|---:|
| Separate W65C02 | 2,124 | 305 | 0 |
| Separate 65816, previous core | 1,293 | 366 | 3 |
| Shared core as first merged, CPU-only synthesis | 1,459 | 389 | 3 |

The first two rows come from a routed dev5 trial. The 0.9.0 core holds
its microcode in LUTs with a registered output and uses no block RAM.

The first whole-card build with both cores closed at +0.168 ns setup and
+0.031 ns hold with `APPLETINI_POSITIVE_SLACK_ONLY=1`. On the card its
65C02 ran normally and its 65816 showed a text screen of `@`. With
`SPLIT_READ=0` Vivado had left the net `state_minus_one` in `mcode.sv`
without a driver (warning `Synth 8-3848`), and the built CPU stayed at
address 0. Simulation, the instruction vectors and timing all passed.
The net now has a continuous assignment and the core runs with
`SPLIT_READ=1`, as in Multitini. Before a build goes to the card, read
the synthesis log for undriven nets and run the synthesized core in
lockstep with its RTL.

Run `python scripts/test_vtw.py` for the 29 accelerator benches;
`tb_vtw_cpu_select` restarts into each core in turn. The 65816 vector
suite gave 5,119,956 exact matches and the 44 documented WDC cases out of
5,120,000 with `SPLIT_READ=1`. The synthesized core matched its RTL over
4 million cycles of random bus data, interrupts, stalls and resets. The
65C02 keeps its own suites (`scripts/test_w65c02_*.py`).

### 65816 on the shared fabric clock

The CPU, caches, both shadow RAM ports and the PSRAM controller now use
one clock. The request and reply queues preserve ordering on that clock.
The CPU registers a cache lookup before decode and reads the next program
word in parallel. See [IIgs validation](README_IIGS_VALIDATION.md) for
the timing checks and measured guest speeds.

### Earlier 100 MHz design

Through dev6 the 65816 ran on alternate fabric edges, at 66.67 MHz, and
read the TURBO cache across that clock boundary. Every cycle needed the
fabric twice, so the fabric clock set the limit. That version of the core had an 11.5 ns path.

The 100 MHz version of `vtw_acc_island` held the core, a cache and
two FIFOs. The clock wizard supplied a separate CPU clock. The module
treated the two clocks as unrelated and used `hdl/cdc_async_fifo.sv`
to move data between them.

- **Requests** go from the CPU to the bus controller, one entry for each
  bus cycle the controller must see, in order. Each entry carries the
  guest cycles spent since the entry before it, for Disk II time and the
  counters.
- **Messages** come back: the reply to a request, or a notice that
  cached bytes may be old.

In TURBO the controller grants a permit, and the CPU runs from its own
cache. A cached read or an internal cycle takes one CPU clock and sends
nothing. A bank-zero RAM store goes into the request FIFO and the CPU
goes on. Anything else waits for its reply: a read the cache does not
hold, any `$Cxxx` access, another bank. Without the permit every cycle
waits for its reply, and the controller paces the CPU as before.

The cache holds bank-zero bytes outside `$Cxxx` in LUT RAM: 128 words
for pages 0 and 1, and 256 tagged words for the rest. The controller's
own cache fills it. When a read hits there, the reply carries the whole
word and a flag that says a CPU store to that word lands in the same
memory. The CPU updates a word with that flag on a store and drops a
word without it. Each entry carries a generation number. A remap, a host
write or a flush request sends a notice, the CPU adds one to the
generation, and the cache is empty on the next clock. The FIFO keeps the
order, so a soft-switch write empties the cache before its own reply
releases the CPU.

Pause and the SmartPort flush drop the permit. The CPU then stops at its
next cycle, and `acc_locked` reports that once the stores already sent
have landed. The flush handshake waits for that. Pause has no handshake,
so the CPU may finish a few cached cycles after the ARM sets the bit.

| Hot XSim workload, TURBO | First two-core build | Dev6 | Now |
|---|---:|---:|---:|
| 16-byte copy at `$9000`, 65816 | 988 | 532 | 356 |
| Zero-page and stack loop, one iteration, 65816 | 4,196 | 2,060 | 1,546 |
| 16-byte copy at `$9000`, 65C02 | 197 | 197 | 197 |

The figures are fabric clocks. The copy runs 83 instructions in 266
guest cycles, so the 65816 reaches 99.6 effective MHz and 31.1 MIPS.
At MAX every cycle waits for a reply through both FIFOs, and the copy
takes 3,098 clocks against 2,032 in dev6.

The core can take an address operand on the opcode edge
(`OPND_L0`, `FOLD_ADDRESS`): absolute and long modes skip one cycle and
direct modes with a zero low byte in D skip two. The instruction vectors
pass with it, and it cut the copy to 313 clocks. It adds 1.3 ns to the
path from the cache into the microcode register, and the island then
missed 10 ns by that much. That build used `FOLD_OPERANDS=0`. The same
fold on the 66.67 MHz design missed whole-card timing by 0.137 ns.
The [current //e TURBO path](README_TURBO.md#execution-and-memory)
checks the program counter early and enables operand folding.

The whole-card build closed at +0.097 ns setup and +0.046 ns hold with
`APPLETINI_POSITIVE_SLACK_ONLY=1` and
`APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS=0.300`. Paths inside the
100.013 MHz CPU clock had +0.405 ns. That build allowed 5 ns for the clock crossings
and 10 ns for a FIFO word.

`hdl/sim/tb_vtw_acc_island.sv` runs the island against a plain core on
random memory with random reply delays, fills, notices and permit
changes, and compares every store. The synthesized island matched its
RTL in the same bench. Board tests are pending.

## Phase 1 implementation

The common dev3 design selects P65C816 while the isolated ONE//e is in reset.
Physical II, II+ and IIe sessions select the existing 65C02. The ARM policy
and pad logic continue to block physical IIgs mastership on both A3 and B1.
The 65816 starts in emulation mode. Its bus controller uses VPA and VDA to
distinguish opcodes, operands, data and internal cycles. Bank zero keeps the
Apple II map, including the SmartPort and Disk II interfaces.

| RamWorks configuration | Native CPU RAM banks, inclusive | Capacity outside bank zero |
|---|---|---|
| Off | `$01–$FF` | 15.9375 MiB |
| 8 MiB | `$01–$80` | 8 MiB |
| 16 MiB | `$01` | 64 KiB |

Bank `$01` uses PSRAM bank zero. Subsequent CPU banks count backward through
PSRAM from `$FF`. Unavailable banks read as `$FF` and discard writes. The
controller uses the existing 8-byte PSRAM line cache and flush handshake.
Changing the RamWorks allocation changes which memory the native program
owns. Select the allocation before running native code.

The 65816 uses the next opcode and state to look up its next microinstruction.
TURBO also reads ahead four sequential instruction bytes from the Appletini
shadow memory. In dev3 the 65816 fetched operands individually. Bank-zero RAM and ROM
use the Appletini shadow cache, with a separate store for zero page and stack.
Multitini's IIgs adapter also has an eight-entry cache of 64-bit words,
a 32 KiB DDR cache with 32-byte lines, and a
four-entry merging write buffer. These remain possible speed improvements
for a later phase. Measure CPU cycles and elapsed fabric clocks over the same
completed copy when comparing designs.

Dev3 ran the 65816 at 66.67 MHz. XSim counted the following hot 8-bit
copies at a 133.33 MHz fabric clock. Effective MHz counts guest CPU cycles
per microsecond. MIPS counts completed guest instructions per microsecond.

| Copy address | dev2 65C02 TURBO clocks/copy | dev3 65816 TURBO clocks/copy | dev3 effective MHz | dev3 MIPS |
|---|---:|---:|---:|---:|
| `$9000` | 197 | 988 | 35.90 | 11.20 |
| `$9080` | 284 | 1,114 | 31.84 | 9.93 |

The same dev3 copies at MAX took 2,032 fabric clocks each (17.45 effective
MHz, 5.45 MIPS). Both comparisons use emulation mode. Native 16-bit code
and workloads that miss in the cache need their own benchmarks.

Run `python scripts/test_vtw_native_65816.py` for the CPU, cache and native
bank simulations. After the standard release build, check the routed CPU
clock and both directions of the fabric interface with
`vivado -mode batch -source scripts/check_onee_cpu_clock.tcl -tclargs <run>/candidate.dcp <report-directory>`.

The dev3 full build used `APPLETINI_IMPLEMENTATION_SETUP_MARGIN_NS=1.000`
during implementation. After Vivado restored the normal constraints, worst
setup and hold slack were both +0.059 ns. The same RTL with a 0.800 ns
implementation margin reached +0.026 ns setup, below the +0.050 ns export
threshold.

### Dev4 ONE//e TURBO performance

This section records a past candidate. The current two-core design does
not include these changes.

Dev4 keeps the 66.67 MHz CPU clock. It retires internal cycles and qualified
cache hits sooner. Its 256-byte bank-zero cache mixes high address bits into
the set index so page-aligned code and data can stay cached together.
On a cached opcode the CPU can consume the low address operand on the same
edge. It does this for supported absolute and long modes, and for supported
direct-page modes when the low byte of D is zero. A write from the host
invalidates the affected cache data. The ordinary bus path handles I/O.

XSim counted fabric clocks for completed work and checked the result bytes.

| TURBO workload | Dev3 clocks | Dev4 clocks | Speedup |
|---|---:|---:|---:|
| 16-byte copy at `$9000`, 8-bit registers | 988 | 568 | 1.74× |
| 16-byte copy at `$9080`, 8-bit registers | 1,114 | 568 | 1.96× |
| Zero-page benchmark, one hot iteration | 4,196 | 2,418 | 1.74× |
| 16-byte copy with native 16-bit registers | 794 | 452 | 1.76× |
| Signed multiply from the shipped Speed Race binary, one product | 4,082 | 2,270 | 1.80× |

Both hot 8-bit copies execute 83 instructions in 568 fabric clocks, or
19.48 MIPS. The multiply calls the demo's `mul16s` subroutine and checks
all four result bytes. The physical-host 65C02 takes 197 clocks per copy
at either address in the bench. Whole-demo speed and DOOM FPS need a board run.

The pinned instruction suite checks 5,120,000 cases in each mode. With
operand folding disabled and enabled, each run matched 5,119,956 register
and memory results exactly and passed the checks for 44 documented WDC
boundary cases. The enabled run folded 805,588 operands.

The dev4 full build used a 0.800 ns implementation margin and closed at
+0.048 ns setup and +0.051 ns hold under the board constraints. The
data-direction path records whether each address-drive request came from
a B1 when it captures the request. Reset, grant loss and pad isolation
still gate the driver directly. The pad bench checks a request already
present when the board accepts its ID. Routed slack was +0.438 ns at
DIR_A and +0.217 ns at DIR_D against their 10 ns limits. Raw PHI0 release
had +0.507 ns of slack against its 8 ns limit.

An alternate route kept the dev3 pad logic and moved its last direction
gate to `SLICE_X113Y18/C6LUT`. That checkpoint reached +0.006 ns setup,
with +0.080 ns on the 10 ns V17 path and +1.108 ns on the 8 ns raw-PHI0
release path. This placement is an option if V17 limits a later build.

The Multitini IIgs adapter at the commit above runs its CPU on the
57.27 MHz core clock. Its fast local reads and posted writes can save bus
waits. On Appletini the standalone dev3 CPU routed at 100 MHz with
+0.010 ns setup slack. A dev4 core run at 100 MHz reached +0.114 ns
setup and +0.166 ns hold after removing a bank increment that no microcode
word selects. The full card also has paths between the CPU and the
133.33 MHz fabric. The standalone results cover only the core.

### Dev5 ONE//e shared clock

This section records a past candidate. The current two-core design does
not include these changes.

The 65816 and the bus controller use the same 133.33 MHz clock. A normal
microcycle prepares the bus pins and execution controls on one edge and
retires on a later edge. In TURBO, a bank-zero data hit in the first
512 bytes can retire on the first execute edge. A store updates the
translated shadow byte and snoops the cache on that edge. For a following
bank-zero opcode, the CPU can use the next fabric edge when its actual PC
matches the tagged program byte. Pause, a host write or a mapping change
can cancel the fetch. I/O and native-bank accesses use their normal routes.

| Hot XSim workload | Dev4 fabric clocks | Dev5 fabric clocks |
|---|---:|---:|
| Eight signed multiplies from Speed Race | 18,160 | 12,304 |
| Zero-page and stack loop, one iteration | 2,418 | 1,722 |
| 16-byte copy at `$9000`, 8-bit registers | 568 | 568 |
| 16-byte copy, native 16-bit registers | 452 | 452 |

### ONE//e hardware results

On dev4 the Speed Race demo showed **54×**, Mandelbrot took **72 seconds**
and DOOM ran slightly above **4 FPS**. The reported 65C02 Mandelbrot run
took **61 seconds**.

On December 4, 2026, the TURBO demo showed a **26× speedup** on hardware.
DOOM ran at **3.54 FPS** on the 65816 and **15.421 FPS** on the fastest
65C02 build tested. The 65C02 ran DOOM **4.36× faster**. The report did
not specify the board revision.

Apple II DeskTop showed **65802**. Its CPU detection routine recognizes the
658xx family, then uses the machine ID to choose the label. It displays
65816 on a IIgs and 65802 on a IIe. The routine skips any bank-address
test. [DeskTop CPU detection source](https://github.com/a2stuff/a2d/blob/158c0803015d501c2b7de3f4ae24a782fe980962/src/desk_acc/this.apple.s#L2232-L2236)

### Bench procedure for A3 and B1

1. Use the existing compatible Golden boot path. Start an isolated ONE//e
   session on each board. Check that the selected firmware identifies as
   F1.4.0dev7. Verify keyboard input, video, a Disk II boot and a SmartPort
   boot. Run the same TURBO demo and DOOM timedemo used for dev3 and record
   the multiplier and FPS. Repeat a warm reset and return to the menu.
2. In a fresh ONE//e monitor session, enter `2000:5A A5` to mark bank zero,
   then enter the following bytes. They save the
   status, enter native mode, store a 16-bit value in bank one, clear A, read
   the value back, and return to emulation mode. Run `300G`, then examine
   `380.381`. Expect `16 65`. Examine `2000.2001` and expect `5A A5`.
   The two values distinguish bank one from the same address in bank zero.
   Repeat at stock speed and TURBO.

   ```text
   0300:08 78 18 FB C2 20 A9 16 65 8F 00 20 01 A9 00 00
   0310:AF 00 20 01 8F 80 03 00 E2 20 38 FB 28 60
   ```

3. During isolated execution check the connector-side address, data and
   R/W drivers. On A3 check the translator isolation at Y20. On B1 check
   OE_EN at V18, XCVR_OE# after the supervisor gate, the grant at Y13 and
   after U434, and physical /DMA. Exercise startup, menu pause, resume and
   reset. Record board revision, host, speed setting and observed waveforms.

## Prototype before phase 1

The early prototype ran P65C816 in the physical legacy accelerator path and the 65C02 in ONE//e.

The prototype passed the native store, load and jump tests, bank-zero I/O isolation, both legacy system benches, and slot-ROM boot through both pad models. Restoring four fabric clocks per guest cycle at MAX fixed the Disk II speed-matrix test. The prototype missed the intended collision between a CPU store and an instruction-cache fill. The phase 1 ONE//e simulation exercises that collision on the 65816 and verifies that the CPU executes the modified byte.
