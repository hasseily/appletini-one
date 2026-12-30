# SmartPort block transfers on the IIe and IIgs

We support the original ONE (A3) only on the Apple //e.
The //e can also use ONE+ (B1). A physical IIgs requires ONE+.

F1.4.0dev24 adds a faster 512-byte transfer for a physical Apple IIe with
vTW off. The motherboard CPU owns the bus throughout. The card supplies
instructions and samples completed bus cycles. It leaves /DMA and /RDY
alone.

## Drive numbers and empty drives

SmartPort keeps SP1 through SP8 at fixed unit numbers. Controller STATUS
and GETDIB report eight drives even if none has a disk. A client that scans
units 1 through 8 can find SP5 when only SP1 and SP5 hold images. The
activity display still uses the mounted drive mask.

An empty drive answers STATUS and GETDIB with the online bit clear and zero
blocks. Reads and writes return `$2F` (offline). STATUS, GETDIB, reads and writes
return `$28` (no device) for an invalid drive number. The older ProDOS
interface still addresses SP1 and SP2. Its status call also returns `$2F`
for an empty drive.

The boot menu handles keyboard input. The SmartPort ROM leaves pending
keys alone and reads block 0 of SP1 into `$0800`. It starts at `$0801` if
the first byte is `$01` and the second is nonzero. If the read or either
check fails, autostart resumes the slot scan at `$FABA`. A manual `PR#7`
instead prints `HDD ERROR` and returns to BASIC. Neither path tries SP2–SP8.

Run `python scripts/test_smartport_service.py` with a host C compiler to
check native and vTW requests across all 256 drive combinations. Run
`python scripts/test_smartport_rom.py` to check SP1 boot, pending keys,
slot scan fallback and manual boot errors. These host tests do not cover
physical bus timing.

## Extended SmartPort on the IIgs

The slot ROM sets bit 7 at `$C7FB` and the drive DIB reports subtype
`$A0`. GS/OS can use its generated driver. Call `$C70D` in emulation
mode with the command byte and a four-byte list pointer after the JSR.
The list starts with count 3, the unit number and a four-byte buffer
pointer. The 65816 uses the low 24 bits of each pointer. The list and
buffer can cross banks.

| Command | Last field | Result on success |
| --- | --- | --- |
| `$40` STATUS | One-byte selector | `$00` returns status, `$03` returns the DIB |
| `$41` READBLOCK | Four-byte block number | 512 bytes in the buffer |
| `$42` WRITEBLOCK | Four-byte block number | 512 bytes on disk |

The ROM returns the byte count in Y:X for status and reads. A drive
returns 5 or 26 bytes for extended status or DIB, including a four-byte
block count. Standard calls keep 4 and 25 bytes. Controller records
stay at 8 and 29 bytes. Use standard calls for private controller services.

The ROM sends an 8-byte status header or an 11-byte block header through
the FIFO. The card keeps the 24-bit buffer address from the block header.
Build the ROM, FPGA and ARM service together.

### IIgs block DMA

For a read, the ROM checks the disk status before it starts DMA. For a
write, it fills the FIFO before it submits the disk command. The ROM saves
`$C037`, selects the buffer bank, checks the readback and writes the low
word to `$CFF3–$CFF4`. A write to `$CFF5` starts a transfer with `$D1`
to RAM or `$D2` from RAM. The card checks the address against the header
and requires a fresh bank selection. Standard calls use bank zero.

| Read from `$CFF5` | ROM action |
| --- | --- |
| `$80` | Poll again |
| `$02` | Select the next bank at `$C037` and resume polling |
| `$01` | Return after the card commits all 512 bytes |
| `$00` | Copy the whole block with the CPU |

Native IIgs DMA releases the bus at least every 64 bytes. It stops
at `$FFFF` and releases the bus before asking the ROM to select the
next bank. The accelerated IIgs uses its existing grant for low-bank
DMA and advances the full 24-bit address in the FPGA for expansion RAM.
It merges writes into eight-byte PSRAM lines and waits for the last line
to finish before it commits the FIFO.

For private banks `$00` and `$01`, vTW uses all 17 address bits on the
RAM port. With private video, each DMA store follows the same `$C035`
shadow rules as a CPU store. This includes TEXT2 on ROM 03 and the
overlap between auxiliary HGR and SHR. A store updates the video copy
if either graphics mode enables shadowing for that byte.

The ROM restores the original `$C037` and interrupt state. A rejected
request, a lost grant or a failed transfer leaves the FIFO positions intact.
The 65816 can then retry from the original pointer with long indirect
loads or stores. A partial read may already have changed RAM. The retry
overwrites the whole block. A partial write never reaches the disk.

### Transfer limits

- DMA uses linear expansion RAM in banks `$02–$DF`. The 8 MiB private
  RAM mode ends at `$7F`. The full block must fit within the range.
  The caller must supply valid RAM on the motherboard.
- In bank `$00`, DMA requires the whole block to fit in `$0200–$BFFF`.
  The native IIgs also accepts this range in bank `$01`. With either
  vTW memory mode, the block must fit in `$01:0200–$01:BFDF`. A block
  starting at `$01:BDE0` fits exactly. Starting one byte later uses the
  CPU so the guest can access its own RAM without changing the native
  handoff loop at `$01:BFE0–$01:BFFF`.
  The ROM also uses the CPU when RAMRD or RAMWRT redirects memory, or
  when all-bank shadowing applies to a nonzero bank.
- The IIe keeps its standard calls, native transfer banks and separate
  vTW shortcut for 16-bit addresses and RamWorks.
- The image loader uses 32-bit byte lengths. Each file must be smaller
  than 4 GiB, so a raw image holds at most 8,388,607 complete blocks.
  The ProDOS block entry still reports at most 65,535 blocks.

### GS/OS boot test

Run this from Linux or WSL with GCC, G++, Make, Verilator (tested with
5.020), the KEGS 1.38 source ZIP, a IIgs ROM and a writable GS/OS
installation on a ProDOS-order image.
The test copies the disk to a temporary directory before booting.

```sh
python3 scripts/test_smartport_gsos.py --dma --kegs kegs.1.38.zip --rom ROM \
    --disk System.2mg --out build/smartport-gsos
```

The test loads the generated C700 and C800 bytes, disables KEGS's
high-level disk entries and runs the production command parser. With
`--dma`, Verilator runs the card, DMA engine and private RAM controller.
KEGS supplies the CPU and memory. The adapter models bus grants and
PSRAM responses. Omit `--dma` to test the CPU loops without Verilator.
Run `python scripts/test_gs_dma_probe.py` in XSim to check the guest
bus master and `python scripts/test_slot7_pads.py` to check the board pads.

A separate guest reads and writes blocks at `$04:FFF7`, `$01:BDE0`
and `$01:BDE1`. It tests CPU recovery after 91 bytes in both directions
at `$04:FFF7` and `$01:0BEE`. XSim also checks the resident helper,
the end of SHR and inhibited video stores. The block at `$01:0BEE`
covers the last 18 bytes of TEXT2. With private video, the test expects
18 shadow writes on ROM 03 and none on ROM 01.

The boot test compares banked requests with completed DMA transfers by
direction and address. For the System 6.0.4 image below, add
`--expect-dma-reads 2081` to require exactly 2,081 extended reads and
DMA for every block transfer, including the standard calls.
`trace.txt` lists the frame, family, request header, result and
response length. `dma.txt` lists the direction, address, success flag,
byte count and PSRAM transaction count. Pass `--expect-screen` with the
SHA256 of a known 32 KiB SHR desktop to check `screen.bin`.

With ROM 01, 8 MiB and System 6.0.4, GS/OS issued 20 extended status
calls, 2,081 extended reads and three extended writes. All four runs
reached the same Finder screen. These are simulation results.

| Mode | Extended reads by DMA | Of those, bank crossings | Extended writes by DMA |
| --- | ---: | ---: | ---: |
| Native IIgs | 2,081 | 7 | 3 |
| vTW with motherboard RAM | 2,081 | 7 | 3 |
| vTW with private RAM | 2,081 | 7 | 3 |
| CPU only | 0 | 0 | 0 |

Each DMA run completed 69 extended reads into bank `$00`, nine into
bank `$01` and 2,003 into expansion RAM with no CPU retries. GS/OS wrote
only from bank zero during boot. The separate guest covers writes from
bank `$01` and across banks.

## How the ROM chooses a standard transfer

ProDOS enters at `$C70A` and SmartPort at `$C70D`. The ProDOS slot stub
sends the six command bytes directly and skips the dispatch table on a
read. Standard SmartPort keeps its ten-byte header. The IIgs keeps its DMA path
and vTW keeps its existing direct copy path.

The card checks the host, command, buffer and memory switches. The whole
block must fit in `$0200–$BFFF`. RAMRD, RAMWRT or 80STORE with PAGE2
selects the original loop. Reads require a zero status and 512 single-byte
payload pushes from the ARM. A late or missing offer costs only the
capability check. The CPU can always use DATA and DPOP.

| Register | Function |
| --- | --- |
| `$CFF1` bit 3 | Read banks ready after the ROM pops the status byte |
| `$CFF1` bit 2 | Write banks ready before the ROM submits the command |
| `$CFF8` store | Enter the first bank, advance to the next bank or finish |
| `$CFF8` load | Return 1 on a complete transfer, 0 otherwise |
| `$CB80–$CEFF` | Temporary code for the active bank while slot 7 owns C8 |

A read groups offsets by byte value. The FPGA emits one `LDA #value`
per group and one `STA absolute` per destination. A block uses three
banks with 171, 171 and 170 stores. The accumulator survives bank
changes. The largest bank needs 856 bytes including RTS. Disk bytes
supply only immediate data. The FPGA supplies all opcodes and addresses.

A write uses two banks of 256 `LDA absolute` instructions each. The card
samples each expected source address at the data strobe. It stages the
bytes after the command prefix and publishes the new FIFO length only
after it sees all 512 loads. The final bank store also commits a complete
read. If a sample goes missing, the ROM retries the full block through
the original FIFO loop. An Apple reset drops the transfer. The ROM
saves interrupt state around the bank calls.

## Tests

Run `python scripts/test_smartport_native_pio.py` with XSim and py65 on
PATH. The test executes the production ROM and card together with the
65C02 core at 130 fabric clocks per CPU cycle. It also executes the bytes
read from the simulated C8 window in py65. It checks both public entry
points, a nonaligned buffer, the lowest and highest permitted buffers,
unsafe ranges, reset, missing samples, short replies and read errors.

For a block containing every byte value twice, XSim and py65 agreed on
these counts from JSR through return. The fixture answers between CPU
cycles. The rates below assume 1 MHz and exclude ARM, storage and ProDOS
MLI time.

| Entry | Read cycles | Read KiB/s | Write cycles | Write KiB/s |
| --- | ---: | ---: | ---: | ---: |
| ProDOS block driver | 2,794 | 178.95 | 2,303 | 217.11 |
| SmartPort | 3,221 | 155.23 | 2,703 | 184.98 |

The ProDOS driver takes two fewer read cycles for each distinct value
absent from a block. A single-value block takes 2,284 cycles. Measure
the same volume contents when comparing versions.

## ProDOS file tests

Use the same request size on both machines. Earlier BENCHTINI disks start
with 512-byte reads. Press 5, 7, then 2 to use 32 KiB reads on those disks.
The updated diagnostic starts at 32 KiB and displays both request sizes.

In a 1 MHz py65 run with ProDOS 2.4.3, the production slot ROM and a
model of the transfer banks, reading a 512 KiB file took 17,402,799 cycles
with 512-byte requests and 3,389,519 cycles with 32 KiB requests. The
slot driver took 2,887,432 cycles in both runs. For the smaller requests,
ProDOS sent all 1,024 file data blocks to its buffer at `$B800` and copied
them to the program. For 32 KiB requests it sent only 16 there.

The same model took 22,122,245 cycles to write and close the file in
32 KiB requests. The driver took 2,579,456 cycles. ProDOS staged all
1,024 data blocks through `$B800`. These figures exclude ARM and media
latency. The read comparison times READ and CLOSE after OPEN. The write
figure times WRITE and CLOSE after OPEN, while option 1 also times OPEN.

## Board test

For a physical test, boot a writable copy of BENCHTINI as slot 7 drive 1
with vTW off. Compare option 3 (ProDOS READ_BLOCK) with option 4 (slot
driver). Repeat after option 1 fills the disk with test files. Option 1
replaces the six benchmark files after confirmation. Option 2 measures
file reads. Record the medium, cache state and CPU setting. The cycle
tests do not establish physical throughput or verify the IIe data lines.

### Physical IIe run, 13 December 2026

The board reported F1.4.0dev24, a physical IIe and vTW off. Slot 7 unit 1
held an SD-backed BENCHTINI image. The operator selected 32 KiB requests
in the earlier test build. These are whole-file times from the IIe screen.

| Test | File | Elapsed (us) | KiB/s shown |
| --- | --- | ---: | ---: |
| Read | File512K | 3,919,116 | 130 |
| Read | File4M | 31,942,869 | 128 |
| Read | File8M | 64,536,685 | 126 |
| Write | File512K | 26,261,779 | 19 |

File1M and File2M were missing during the reads. The operator stopped
the test during the File16M read and the next test during the File1M
write. The read cache showed 25,965 more misses and no more hits between
the first read sample and the end of that run.

The UART console sampled the SDD bus ring with USB0 forwarding off.
The CPU executed grouped stores on reads. Both write samples showed
three complete sequences at `$CFF8`. Each started with a store of `$04`
and ended 2,084 bus cycles later with a load of `$01` (success). The
sampled accesses included loads from the ProDOS file buffer. Separate
queries for `WRBLOCK` and `WRPAGE` found no hits. The ring reported three
gaps over the session, so these checks cover samples only.

File512K took 25.65 ms per 512 bytes written. The two generated banks
and their control accesses took about 2 ms of that at 1 MHz. Over the
whole write session, including metadata and cancellation, 1,602 commands
increased the cumulative IRQ-to-READY average from 157 us at 130,461
samples to 167 us at 132,063 samples. That gives roughly 0.9–1.1 ms per
command during the session, allowing for integer truncation. This
includes ARM dispatch and SD sync. It excludes the Apple-side block
transfer and ProDOS work between calls.

## ARM service changes after dev24

These changes have host test results only. The physical IIe results above
use the older service. The operator also reported about 1,000 KB/s for
vTW block reads, 400 KB/s for 512-byte file reads and 86 KB/s for writes
on dev22. Keep those three tests separate when comparing builds.

The first native read fetches one block. A consecutive read on the same
unit enables fills of up to eight blocks. vTW can fill eight from the
first request. The service limits fills at the end of the image and
avoids crossing a cluster boundary on aligned images with clusters of
at least eight sectors. A write ends the sequence. These changes keep
the existing 16 KiB cache and the Apple bus transfer protocol.

A full overwrite skips the old block read. The service checks the image
size, seek position, byte count and sync result before updating the cache.
An I/O failure invalidates the affected unit's cache. RAM32 still uses DDR.

On this board, xilffs R0.15a passes aligned 512-byte overwrites directly
to the SD driver. The first write, a change in FAT time and every 64
writes trigger a full `f_sync`. Between them the service checks
`CTRL_SYNC` after each data write and skips the duplicate directory write.
Unaligned images such as a 2MG with a 64-byte header keep full syncs.
The driver waits for the polled transfer and checks disk status on
`CTRL_SYNC`. It sends no extra card flush command. Test power loss
separately on disposable media.

### Host checks

Run `python scripts/test_smartport_service.py` and
`python scripts/test_smartport_cache.py`. The latter needs a host C
compiler. Add `--bsp <standalone BSP directory>` to test the board's
`libsrc/xilffs/src/ff.c` with a disk in host RAM.

The cache harness read 1,024 sequential blocks in 129 native or 128 vTW
FatFs calls. The xilffs test used 4 KiB clusters and 130 cold overwrites,
with one change in FAT time during the run. The reference repeats the
dev24 read, seek, write and full sync for each block. Counts below include
filesystem metadata.

| Image and filesystem | Reference sectors read | New sectors read | Reference sectors written | New sectors written |
| --- | ---: | ---: | ---: | ---: |
| Aligned, FAT | 162 | 5 | 260 | 133 |
| Aligned, exFAT | 130 | 0 | 260 | 133 |
| 64-byte header, FAT | 423 | 163 | 390 | 390 |
| 64-byte header, exFAT | 391 | 131 | 390 | 390 |

All runs issued 130 syncs. After discarding the open file and caches
without calling close, the harness remounted the volume and verified the
file size, timestamp and all bytes. The aligned images took 18 disk reads
to read back through the native service.

### Native IIe prefetch after dev25

After consecutive reads on a native IIe, the ARM posts READY and records
the reply time before it checks the next block. If the file cursor already
points there and the FPGA still holds reply data, the ARM can fetch one
more group of up to eight blocks while the IIe copies the current reply.
It skips a pending command, a drained reply and images with an unaligned
header. It never seeks for a prediction. No work stays queued between
polls. The IIgs, vTW and RAM disk keep their original paths.

The cache accepts a group only after a full read. The ARM reads through
a temporary copy of the FatFs file cursor so an error on a speculative
read cannot put the live file into an error state. The next request can
retry. Writes still commit before cache publication.

On the host, 1,024 sequential aligned blocks took the same 129 reads.
Two fills delayed a reply and 127 ran after READY. With the board's xilffs
and 4 KiB clusters, 16 of 18 fills ran after READY on both FAT and exFAT.

The host test also replays a ProDOS 8 file read of 512 KiB in sixteen
32 KiB calls. OPEN read the first data block. The timed calls read 1,023
data blocks and seven index blocks. With 512-byte sectors, 126 of the 136
fills ran after READY and 10 held up a reply. With or without prefetch,
the test read 1,032 blocks from storage and issued 10 seeks.
The replay assumes the IIe has yet to drain each reply.
An SD read that lasts longer than the IIe copy can delay the next command.
Only a board run can measure the speed gain.

### Physical IIe file reads with F1.4.0dev26

On 14 December 2026, BENCHTINI option 2 used 32 KiB requests on slot 7,
unit 1, with vTW off. UART0 reported the dev26 firmware and these results
from the 80-column display. The last column uses the file size and the
elapsed time. BENCHTINI shows the whole part.

| File | Elapsed (µs) | KiB/s |
| --- | ---: | ---: |
| 512 KiB | 3,636,197 | 140.81 |
| 1 MiB | 7,273,788 | 140.78 |
| 2 MiB | 14,539,944 | 140.85 |
| 4 MiB | 29,205,556 | 140.25 |
| 8 MiB | 59,106,062 | 138.60 |
| 16 MiB less 512 bytes | 117,403,118 | 139.55 |

A session sample during the run showed 64,647 reads and zero writes.
Of 8,313 fills, 7,802 ran after READY (93.9%). The card reported no
prefetch errors, 79 µs average read IRQ-to-READY time, 511 demand misses,
no cache bypasses and no vTW direct transfers. The counts span
the session.

For comparison, a py65 run of READCOMPARE with the slot ROM, a model of
the transfer banks and immediate replies needed 3,391,509 cycles for the
same file size, byte pattern and 16 READ calls plus CLOSE. That gives
154.4 KiB/s at 1.023 MHz. At that clock, 170 KiB/s leaves about 3,081,035
cycles for the whole test. Getting there would require fewer Apple CPU
cycles even if every block were ready at once.

The measured 3.636197 seconds would display 170 KB/s with the whole-second
calculation in BenchmarkeD 8-bit v2. It divides 512 by 3 and truncates.
The other card's 170 reading alone cannot establish a speed difference.

### Next board run

Capture `sd status` before and after each test. Compare the changes in
`fills` and `blocks` for reads. The `prefetch` line counts successful
fills after READY and speculative errors. For writes, compare
`full-sync`, `data-sync` and `write-errors`. The separate read and write IRQ-to-READY
averages and sample counts cover the session. They exclude the vTW
write preflight. Three extra main-loop checks service pending interrupts
between other tasks. The regular poll still checks hardware for missed
interrupts.

Use option 4 with vTW off to check the 170 KB/s raw read target. Measure
option 2 at both 512 bytes and 32 KiB. Option 1 still pays for the
ProDOS file buffer copy on every block. Compare the same files and
request sizes again under vTW.
