# Moonshot accelerator plan

Start from Appletini `1.4.0dev2` on branch `moonshot`. Use the 65816 from Multitini commit `b345be549c3620d327a062eac6f73ae517251bfd`. Qualify one change at a time in this order.

| Milestone | Where the 65816 runs | What earns a pass |
|---|---|---|
| 1 | Isolated ONE//e on A3 and B1 | Real software boots in emulation mode. Native-mode code runs across banks. The Apple connector stays inactive. |
| 2 | Physical //e first, then II and II+ on A3 and B1 | The same CPU and memory map pass real slot I/O, interrupt, DMA takeover, reset and handback tests. |
| 3 | Physical IIgs on B1 only | The accelerator boots GS software and shares memory transparently with an independent DMA card. ROM 0/1 and ROM 3 each need hardware evidence. |

**A3 must never become a IIgs bus master.** The ARM must reject that request from the menu, UART and saved profiles. Enforce it independently at the FPGA pads. Unknown board IDs and unknown or conflicting host reports must also keep the master drivers inactive. Board revision, host model and the CPU running the menu are three separate facts.

## 1. Replace the CPU and prove it in ONE//e

- **FPGA.** Connect the Multitini core at `hdl/apple/vtw_core_top.sv`. Keep its full 24-bit address until decode. Advance one CPU cycle per accepted response. Internal cycles and WAI/STP must cause no memory or I/O side effects. Keep NMI edges across waits and qualify instruction prefetch with the program bank. The old CPU can serve as a comparison build during bring-up.
- **Memory.** Keep the existing Apple map in bank zero. Give native programs a documented range of Appletini RAM. Check long loads, stores and jumps at the same offset in different banks, including offsets that decode as I/O in bank zero. Prove that RamWorks and SmartPort transfers cannot corrupt a native bank, including across a mode change, flush or reset. Size and benchmark the backing RAM before fixing the published map.
- **ARM and ROM.** Use the existing ONE//e launch and speed controls. Reset the 65816 into 8-bit emulation mode and test the transition to and from native mode. On an accelerated restart, keep the motherboard identity learned by the physical slot-7 ROM. Preserve the SmartPort signature and the existing boot handoff.
- **Pass.** Run Multitini's pinned instruction vectors and interrupt/stall tests against the imported core. Boot DOS 3.3 and ProDOS through the actual ONE//e motherboard. Exercise Disk II, SmartPort, keyboard, video, reset and native code. Run the same programs at 1 MHz, divided speeds, MAX and TURBO. Record timings and throughput against dev2. WDC's emulation mode supports the documented 6502 instruction set with differences. Software that depends on NMOS undocumented opcodes needs separate coverage. [W65C816S data sheet](https://www.wdc65xx.com/wdc/documentation/w65c816s.pdf)

## 2. Run the same core on the physical Apple II family

Start with a //e. Qualify A3 and B1 there before repeating on the II and II+. Reuse the existing legacy-host DMA path and board-specific pad controls. Test a real slot card, physical IRQ/NMI, reset during a transfer, accelerator disable, pending video writes and the II/II+ refresh behavior. Boot through logical slot 7 and check SmartPort transfers in both directions. The original host CPU must resume through the documented handback sequence.

Use the normal Vivado implementation, constraint audit and packaging flow for a bench candidate. Require routed setup slack of at least +0.050 ns and passing hold, pulse-width, pad and bus-skew checks. Report application throughput separately from FPGA slack. Keep physical IIgs master permission off through this milestone.

## 3. Build the B1 IIgs master around shared memory

**Transparent third-party DMA is part of the first supported IIgs version.** A stock card and its existing driver must see the latest CPU write to any RAM bank the accelerator advertises as GS memory within the card's addressing range. The accelerated CPU must see a DMA write immediately after handback, including a change to an instruction already in its cache. A driver-specific buffer or a private bank visible only to the accelerator does not meet that requirement.

1. **Prove the two-master memory contract first.** Appletini RAM can cache GS memory. Start with physically installed, DMA-visible RAM as the authoritative copy. Prototype write-through or drain writes before yielding, freeze new CPU stores, and invalidate cached data and instructions changed by the other master. Invalidation of the entire cache on handback is a valid first implementation. Verify whether an upstream master can revoke the grant before dirty data drains. If it can, shared writes must already be visible when that happens. Advertise extra Appletini-backed GS banks only after an unmodified card can DMA to every advertised bank.
2. **Prove B1 arbitration at the connector.** Give the GS accelerator its own master permission, conditional on a validated B1, a confirmed IIgs and a controlled motherboard-CPU handoff. Keep unrelated master requests behind their existing permissions. Schedule takeover on a known slow access, handle the physical CPU's interrupt-vector hazard, and arrange a defined parked CPU state when yielding. B1 must respect incoming priority, give downstream cards a chance to acquire the bus, and recover from grant loss, reset, stopped PHI0 and reconfiguration. Test two cards requesting together in both priority orders. Apple specifies the grant-chain protocol and the timing of the physical signals. [IIgs Hardware Reference, chapter 8](https://downloads.reactivemicro.com/Apple%20II%20Items/Documentation/Manuals/IIgs/IIgs%20Hardware%20Reference.pdf) · [Apple IIgs Technical Note 68](https://apple2.gs/technotes/tn-iigs-068/)
3. **Implement the GS memory and I/O map.** Reuse Multitini's GS MMU decode where it matches the motherboard. Distinguish private CPU work, shared fast RAM, slow banks, shadowed video writes, motherboard I/O and slot I/O. Track the physical DMA bank register at `$C037` and preserve the bank the third-party driver selected across every grant. Handle vector pulls, IRQ/NMI, reset, slot-ROM ownership and ROM revision. Load or map the installed system ROM without using its contents as a host-ID fingerprint. Apple documents expansion cards whose RAM does not support native GS DMA. Record those hardware limits explicitly. [Apple IIgs Technical Note 21](https://apple2.gs/technotes/tn-iigs-021/)
4. **Demonstrate the full path.** In simulation, make the two masters alternate reads and writes to the same byte, the same cache line and the same offset in different banks. Include dirty writes, instruction fetches, bank changes, concurrent requests, reset and aborted transfers. On B1 measure PHI0, incoming grant at Y13, DMAO_EN at Y20, outgoing grant after U434, the shared /DMA line, DIR_A, DIR_D and XCVR_OE#. Check Apple's 100 ns /DMA and 120 ns address deadlines from PHI0 falling. Measure release at the connector. Then boot GS/OS on each supported ROM family and exercise interrupts, video, storage and an independent physical DMA card in both directions. Run A3 negative pad tests in the same suite.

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
shadow memory. The 65816 fetches operands individually. Bank-zero RAM and ROM
use the Appletini shadow cache, with a separate store for zero page and stack.
Multitini's IIgs adapter also has an eight-entry cache of 64-bit words,
a 32 KiB DDR cache with 32-byte lines, and a
four-entry merging write buffer. These remain possible speed improvements
for a later phase. Measure CPU cycles and elapsed fabric clocks over the same
completed copy when comparing designs.

The 65816 clock runs at 66.67 MHz. XSim counted the following hot 8-bit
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

### ONE//e hardware results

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
   F1.4.0dev3. Verify keyboard input, video, a Disk II boot and a SmartPort
   boot. Repeat a warm reset and return to the menu.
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
