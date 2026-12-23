#!/usr/bin/env python3
"""Source-level checks for the generated SmartPort slot ROM ABI."""

from __future__ import annotations

import importlib.util
from pathlib import Path

from py65.devices.mpu6502 import MPU
from py65.devices.mpu65c02 import MPU as CMOS


REPO_ROOT = Path(__file__).resolve().parents[1]
BUILDER_PATH = REPO_ROOT / "scripts" / "build_smartport_rom.py"
SLOT_MEM = REPO_ROOT / "hdl" / "apple" / "smartport_a2retronet_style_c700.mem"
CONT_MEM = REPO_ROOT / "hdl" / "apple" / "smartport_a2retronet_style_c800.mem"
HDL_SOURCES = REPO_ROOT / "hdl" / "hdl_sources.txt"


class TestFailure(Exception):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise TestFailure(message)


def load_builder():
    spec = importlib.util.spec_from_file_location("build_smartport_rom", BUILDER_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError("could not load build_smartport_rom.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_mem(path: Path) -> bytearray:
    return bytearray(int(item, 16) for item in path.read_text(encoding="ascii").split())


def generated_roms() -> tuple[bytearray, bytearray, dict[str, int]]:
    builder = load_builder()
    source = builder.preprocess_reference_source()
    slot, cont, symbols = builder.assemble_source(source, include_symbols=True)
    slot[7] = 0x00
    builder.apply_appletini_entries(slot, symbols)
    return slot, cont, symbols


def test_generated_mem_files_are_current() -> None:
    slot, cont, _symbols = generated_roms()

    require(read_mem(SLOT_MEM) == slot,
            "SmartPort C700 mem file must match build_smartport_rom.py output")
    require(read_mem(CONT_MEM) == cont,
            "SmartPort C800 mem file must match build_smartport_rom.py output")


def test_rom_layout() -> None:
    import build_ssc_rom as ssc
    slot, expansion, _, _ = ssc.build()
    require(slot == read_mem(ssc.SLOT_MEM_PATH) and expansion == read_mem(ssc.CONT_MEM_PATH),
            "SSC ROM differs from the shared source")
    build = load_builder().assemble_source
    table = ".org $C800\nPDCMD: .byte <TARGET-1\n"
    for target in (0xC801, 0xC900):
        build(f"TARGET = {target}\n" + table)
    for source in (".org $C700\n.res 257", ".org $C800\n.res -1",
                   ".org $C800\n.byte 0\n.org $C800",
                   "TARGET = $C800\n" + table, "TARGET = $C901\n" + table):
        try:
            build(source)
        except ValueError:
            continue
        raise TestFailure(f"invalid ROM layout accepted: {source}")


def test_prodos_and_smartport_entries() -> None:
    slot = read_mem(SLOT_MEM)

    require(slot[0x00:0x08] == bytearray([0xC9, 0x20, 0xC9, 0x00,
                                          0xC9, 0x03, 0xC9, 0x00]),
            "SmartPort slot ROM must keep the standard signature bytes")
    require(slot[0x09] == 0x50,
            "SmartPort slot ROM must keep the autostart BVC opcode at Cn09")
    require(slot[0x0A:0x0D] == bytearray([0x4C, 0x23, 0xC7]),
            "Cn0A must be an executable ProDOS block-driver trampoline")
    require(slot[0x0D:0x10] == bytearray([0x4C, 0x26, 0xC7]),
            "Cn0D must be an executable SmartPort dispatcher trampoline")
    require(slot[0x57:0x5A] == bytearray([0x4C, 0x2D, 0xC7]),
            "Cn00 autostart BVC must land on a boot-entry trampoline")
    require(slot[0xB0:0xB8] == b"LINTXT\x4c\x10",
            "CnB0 must publish the side-effect-free overlay probe marker")
    require(slot[0xB8] == 0, "reserve CnB8 for the live board revision")
    require(slot[0xFB] == 0x80, "CnFB must advertise extended SmartPort")
    require(slot[0xFF] == 0x0A,
            "CnFF must publish the Appletini ProDOS entry offset Cn0A")

    bvc_target = 0x0B + slot[0x0A]
    require(bvc_target == 0x57,
            "the Cn00 BVC displacement must target the boot trampoline")


def assert_block_helper_restores_addrh(cont: bytearray,
                                       symbols: dict[str, int],
                                       helper_label: str,
                                       page_label: str) -> None:
    helper_addr = symbols[helper_label]
    page_addr = symbols[page_label]
    helper_off = helper_addr - 0xC800
    addrh_zp = symbols["ADDRH"] & 0xFF
    expected = bytearray([
        0xA0, 0x00,                         # LDY #$00
        0x20, page_addr & 0xFF, page_addr >> 8,  # JSR page helper
        0xE6, addrh_zp,                     # INC ADDRH
        0x20, page_addr & 0xFF, page_addr >> 8,  # JSR page helper
        0xC6, addrh_zp,                     # DEC ADDRH
        0x60,                               # RTS
    ])
    require(cont[helper_off:helper_off + len(expected)] == expected,
            f"{helper_label} must restore ADDRH after the second page transfer")


def test_block_helpers_preserve_prodos_buffer_page() -> None:
    _slot, cont, symbols = generated_roms()

    assert_block_helper_restores_addrh(cont, symbols, "RDBLK1", "RDPAGE")
    assert_block_helper_restores_addrh(cont, symbols, "WRBLOCK", "WRPAGE")


class SmartportMemory:
    """64K memory with the card's side-effect-free DATA and explicit DPOP."""

    def __init__(self, ctrl: int, fifo: bytes, *, response: bytes | None = None):
        self.data = bytearray(65536)
        self.ctrl = ctrl
        self.fifo = list(fifo)
        self.response = response
        self.command = bytearray()
        self.data_reads = 0
        self.data_writes = 0
        self.ctrl_writes: list[int] = []
        self.pops = 0
        self.dry_reads = 0
        self.dry_pops = 0

    def __getitem__(self, address: int) -> int:
        address &= 0xFFFF
        if address == 0xCFF0:
            self.data_reads += 1
            if self.fifo:
                return self.fifo[0]
            self.dry_reads += 1
            return 0
        if address == 0xCFF1:
            return self.ctrl
        return self.data[address]

    def __setitem__(self, address: int, value: int) -> None:
        address &= 0xFFFF
        if address == 0xCFF0:
            self.data_writes += 1
            self.command.append(value & 0xFF)
            return
        if address == 0xCFF1:
            self.ctrl_writes.append(value & 0xFF)
            if self.response is not None:
                self.fifo.extend(self.response)
                self.response = None
                self.ctrl |= 0x80
            return
        if address == 0xCFF2:
            if self.fifo:
                self.fifo.pop(0)
            else:
                self.dry_pops += 1
            self.pops += 1
            return
        self.data[address] = value & 0xFF


class BootMemory(SmartportMemory):
    def __init__(self, response: bytes, key: int = 0):
        super().__init__(0, b"", response=response)
        self.data[0xC700:0xC800] = read_mem(SLOT_MEM)
        self.data[0xC800:0xD000] = read_mem(CONT_MEM)
        self.data[0:2] = b"\x00\xC7"
        self.data[0xC000] = key

    def __getitem__(self, address: int) -> int:
        require(address not in (0xC000, 0xC010), "SmartPort boot polled the keyboard")
        return super().__getitem__(address)

    def __setitem__(self, address: int, value: int) -> None:
        require(address != 0xC010, "SmartPort boot cleared the keyboard strobe")
        super().__setitem__(address, value)


def run_boot(memory: BootMemory, target: int) -> MPU:
    cpu = MPU(memory=memory, pc=0xC700)
    cpu.sp = 0xFF
    for _ in range(10000):
        if cpu.pc == target:
            break
        cpu.step()
    require(cpu.pc == target and cpu.sp == 0xFF,
            f"Boot must reach {target:#06x} with the stack restored")
    require(memory.ctrl_writes == [1] and memory.command == b"\x01\x70\x00\x08\x00\x00",
            "Boot must issue only a read of SP1 block 0 into $0800")
    require(not memory.fifo and not memory.dry_pops and not memory.dry_reads,
            "Boot must consume the exact SP1 response")
    return cpu


def test_boot_ignores_pending_keys() -> None:
    block = b"\x01\x4C" + bytes(510)
    for key in [0, *(ord(c) | 0x80 for c in "CcNn12345678")]:
        memory = BootMemory(b"\x00" + block, key)
        cpu = run_boot(memory, 0x0801)
        require(cpu.x == 0x70 and memory.data[0x800:0xA00] == block,
                "Boot must pass SP1 in X and load the full block")


def test_empty_boot_drive_resumes_slot_scan() -> None:
    for response in (b"\x2F", b"\x00\x02\x4C" + bytes(510), b"\x00\x01" + bytes(511)):
        run_boot(BootMemory(response), 0xFABA)


def test_manual_boot_error() -> None:
    memory = BootMemory(b"\x2F")
    memory.data[0:2] = b"\x00\x00"  # No autostart slot pointer.
    _, _, symbols = generated_roms()
    for routine in ("SETSCR", "SETKBD", "SETTXT", "HOME"):
        memory.data[symbols[routine]] = 0x60  # RTS
    cout = symbols["COUT"]
    memory.data[cout:cout + 4] = b"\x9D\x00\x04\x60"  # STA $0400,X / RTS
    run_boot(memory, symbols["BASIC"])
    require(bytes(c & 0x7F for c in memory.data[0x400:0x409][::-1]) == b"HDD ERROR",
            "Manual boot failure must print HDD ERROR before returning to BASIC")


def test_config_entry_returns() -> None:
    memory = BootMemory(b"")
    cpu = MPU(memory=memory, pc=0xC7F0)
    cpu.sp = 0xFD
    memory.data[0x1FE:0x200] = b"\xFF\x05"  # Return to $0600.
    for _ in range(20):
        if cpu.pc == 0x0600:
            break
        cpu.step()
    require(cpu.pc == 0x0600 and cpu.sp == 0xFF and not memory.ctrl_writes,
            "The reserved $C7F0 entry must return without issuing CONFIG")


def run_rdbblk2(direct: bool) -> tuple[SmartportMemory, bytearray, int]:
    _slot, cont, symbols = generated_roms()
    pattern = bytearray(((i * 73) + 19) & 0xFF for i in range(512))
    memory = SmartportMemory(0xC0 if direct else 0x80,
                             b"" if direct else bytes(pattern))
    memory.data[0xC800:0xC800 + len(cont)] = cont

    destination = 0x1200
    if direct:
        memory.data[destination:destination + 512] = pattern
    memory.data[symbols["ADDRL"]] = destination & 0xFF
    memory.data[symbols["ADDRH"]] = destination >> 8

    sentinel = 0x0600
    mpu = MPU(memory=memory, pc=symbols["RDBLK2"])
    mpu.sp = 0xFD
    return_address = sentinel - 1
    memory.data[0x01FE] = return_address & 0xFF
    memory.data[0x01FF] = return_address >> 8

    for steps in range(20000):
        if mpu.pc == sentinel:
            return memory, pattern, steps
        mpu.step()
    raise TestFailure("RDBLK2 did not return within 20000 instructions")


def test_vtw_direct_block_rom_contract() -> None:
    direct_mem, pattern, direct_steps = run_rdbblk2(True)
    require(direct_mem.data[0x1200:0x1400] == pattern,
            "direct response must preserve the block already copied by PS")
    require(direct_mem.data_reads == 0 and direct_mem.pops == 0,
            "direct response must not touch the empty payload FIFO")
    require(direct_steps < 10,
            "direct response must return without entering the byte loop")

    fifo_mem, pattern, _steps = run_rdbblk2(False)
    require(fifo_mem.data[0x1200:0x1400] == pattern,
            "fallback response must copy all 512 FIFO bytes exactly")
    require(fifo_mem.data_reads == 512 and fifo_mem.pops == 512 and
            not fifo_mem.fifo,
            "fallback response must perform exactly 512 DATA/DPOP pairs")
    require(fifo_mem.data[generated_roms()[2]["ADDRH"]] == 0x12,
            "fallback response must restore the caller's buffer page")


def run_wrprep(ctrl: int) -> tuple[SmartportMemory, int]:
    _slot, cont, symbols = generated_roms()
    memory = SmartportMemory(ctrl, b"\x00" if (ctrl & 0x20) else b"")
    memory.data[0xC800:0xC800 + len(cont)] = cont
    source = 0x1200
    memory.data[source:source + 512] = bytes((i * 17) & 0xFF for i in range(512))
    memory.data[symbols["ADDRL"]] = source & 0xFF
    memory.data[symbols["ADDRH"]] = source >> 8

    sentinel = 0x0600
    mpu = MPU(memory=memory, pc=symbols["WRPREP"])
    mpu.a = 0x81
    mpu.sp = 0xFD
    return_address = sentinel - 1
    memory.data[0x01FE] = return_address & 0xFF
    memory.data[0x01FF] = return_address >> 8
    for steps in range(20000):
        if mpu.pc == sentinel:
            return memory, steps
        mpu.step()
    raise TestFailure("WRPREP did not return within 20000 instructions")


def test_vtw_write_preflight_rom_contract() -> None:
    direct, direct_steps = run_wrprep(0xE0)
    require(direct.ctrl_writes == [0x81] and direct.pops == 1,
            "direct vTW write must issue exactly one preflight")
    require(direct.data_writes == 0 and direct_steps < 30,
            "accepted direct write must omit the 512-byte payload")

    fallback, _steps = run_wrprep(0xA0)
    require(fallback.ctrl_writes == [0x81] and fallback.pops == 1,
            "rejected vTW direct write must still finish its preflight")
    require(fallback.data_writes == 512,
            "rejected vTW direct write must send the complete payload")

    native, _steps = run_wrprep(0x80)
    require(native.ctrl_writes == [] and native.pops == 0 and
            native.data_writes == 512,
            "native writes must keep the original payload-only flow")


class NativeGsMemory(SmartportMemory):
    def __init__(self, mode: str, reply: bytes):
        super().__init__(0 if mode == "pio" else 0x10, b"", response=reply)
        self.mode = mode
        self.data[0xC037] = 0x3F
        self.data[0xC068] = 0x10 if mode == "aux" else 0
        self.bank_writes = []
        self.keys = []
        self.polls = 0

    def __setitem__(self, address: int, value: int) -> None:
        if address == 0xC037:
            self.bank_writes.append(value)
            if self.mode == "bank":
                return
        if address == 0xCFF5:
            self.keys.append(value)
            require(self.data[0xC037] == 0, "DMA before selecting bank zero")
            base = int.from_bytes(self.data[0xCFF3:0xCFF5], "little")
            require(base == 0x42F1, "wrong DMA address")
            if self.mode == "success":
                if value == 0xD1:
                    self.data[base:base + 512] = bytes(self.fifo)
                    self.fifo.clear()
                else:
                    self.command.extend(self.data[base:base + 512])
            return
        super().__setitem__(address, value)

    def __getitem__(self, address: int) -> int:
        if address == 0xCFF5:
            self.polls += 1
            return 0x80 if self.polls < 9 else int(self.mode == "success")
        return super().__getitem__(address)


def test_command_bounds() -> None:
    for entry, invalid in ((0xC70A, 3), (0xC70D, 10), (0xC70D, 0x43), (0xC70D, 0x49)):
        memory = SmartportMemory(0, b"")
        memory.data[0xC700:0xC800] = read_mem(SLOT_MEM)
        memory.data[0xC800:0xD000] = read_mem(CONT_MEM)
        for cmd in ([invalid, 1] if entry == 0xC70A else [invalid, 1, 3]):
            call = bytes((0x20, entry & 255, 0xC7))
            if entry == 0xC70D:
                call += bytes((cmd, 0, 8))
                if cmd & 0x40:
                    call += bytes((2, 0))
            memory.data[0x600:0x600+len(call)] = call
            memory.data[0x800:0x806] = bytes((3, 1, 0, 0x40, 0, 0))
            memory.data[0x42:0x48] = bytes((cmd, 0x70, 0, 0x40, 0, 0))
            zp = memory.data[0x42:0x48]
            memory.response = b"\x00" + (b"\xA3" * 512 if cmd == 1 else b"")
            cpu = MPU(memory=memory, pc=0x600)
            cpu.sp = 0xFF
            for _ in range(15000):
                cpu.step()
                if cpu.pc == 0x600 + len(call):
                    break
            else:
                raise TestFailure(f"command {cmd} hung at ${cpu.pc:04X}")
            require(cpu.sp == 0xFF and memory.data[0x42:0x48] == zp and not memory.fifo,
                    "stack, zero page or reply FIFO changed")
            if cmd == invalid:
                require(cpu.a == 1 and cpu.p & cpu.CARRY and not memory.ctrl_writes and
                        not memory.data_writes, "bad command reached the card")
            else:
                require(cpu.a == 0 and not (cpu.p & cpu.CARRY) and memory.ctrl_writes,
                        "legal command rejected")
                if cmd == 1:
                    require(memory.data[0x4000:0x4200] == b"\xA3" * 512,
                            "read after error failed")
                memory.ctrl_writes.clear()


def test_standard_dib() -> None:
    # A //e still receives a 25-byte DIB through the 16-bit entry, even
    # when the device advertises support for the IIgs command format.
    dib = bytes.fromhex("f8 00 00 01 0c") + b"Appletini HD    " + bytes.fromhex("02 a0 01 00")
    for cpu_type in (MPU, CMOS):
        memory = BootMemory(bytes((0, len(dib), 0)) + dib)
        memory.data[0x06FB:0x0701] = bytes.fromhex("20 0d c7 00 00 08")
        params = bytes.fromhex("03 01 f9 40 03 00 00 00 00")
        memory.data[0x0800:0x0809] = params
        memory.data[0x40F8:0x4113] = b"!" * 27
        cpu = cpu_type(memory=memory, pc=0x06FB)
        cpu.sp = 0xFF
        for _ in range(1000):
            cpu.step()
            if cpu.pc == 0x0701:
                break
        require(cpu.pc == 0x0701 and cpu.sp == 0xFF and not cpu.a and not cpu.p & cpu.CARRY,
                "Standard STATUS must return past the two-byte pointer")
        require(cpu.x == 25 and cpu.y == 0 and memory.data[0x40F8:0x4113] == b"!" + dib + b"!",
                "Standard STATUS changed the DIB layout or return count")
        require(memory.command == bytes([0]) + params and memory.ctrl_writes == [2] and
                not memory.fifo and not memory.dry_pops, "Wrong //e STATUS transaction")


def test_public_block_read_write() -> None:
    for mode in ("pio", "success", "abort", "aux", "bank"):
        check_public_block(mode)


def check_public_block(mode: str) -> None:
    caller, params, buffer = 0x0600, 0x0800, 0x42F1
    pattern = bytes((i * 73 + i // 256) & 255 for i in range(512))
    for entry in (0xC70A, 0xC70D):
        for command in (1, 2):
            reading = command == 1
            reply = bytes([0]) + (pattern if reading else b"")
            memory = NativeGsMemory(mode, reply)
            memory.data[0xC700:0xC800] = read_mem(SLOT_MEM)
            memory.data[0xC800:0xD000] = read_mem(CONT_MEM)
            code = bytes([0x20, entry & 255, entry >> 8])
            if entry == 0xC70A:
                arguments = bytes([command, 0x70, buffer & 255, buffer >> 8, 37, 0])
                memory.data[0x42:0x48] = arguments
                selector = 1
            else:
                arglist = bytes([3, 1, buffer & 255, buffer >> 8, 37, 0, 0, 0, 0])
                arguments = bytes([command]) + arglist
                memory.data[params:params + 9] = arglist
                code += bytes([command, params & 255, params >> 8])
                selector = 2
            memory.data[caller:caller + len(code)] = code
            if not reading:
                memory.data[buffer:buffer + 512] = pattern
            cpu = MPU(memory=memory, pc=caller)
            cpu.sp = 0xFF
            cpu.p &= ~cpu.INTERRUPT
            for _ in range(20000):
                if cpu.pc == caller + len(code):
                    break
                if 0xCFF3 <= memory.data[cpu.pc + 1] + (memory.data[cpu.pc + 2] << 8) <= 0xCFF5:
                    require(cpu.p & cpu.INTERRUPT, "GS block setup must mask interrupts")
                cpu.step()
            require(cpu.pc == caller + len(code) and cpu.a == 0 and
                    not (cpu.p & cpu.CARRY) and cpu.sp == 0xFF,
                    f"block {command} via ${entry:04X} failed at ${cpu.pc:04X}")
            require(memory.ctrl_writes == [selector] and
                    memory.command == arguments + (b"" if reading else pattern),
                    f"block {command} via ${entry:04X} sent the wrong request")
            attempted = mode in ("success", "abort")
            require(memory.bank_writes == ([] if mode in ("pio", "aux") else [0, 0x3F]) and
                    memory.data[0xC037] == 0x3F and not (cpu.p & cpu.INTERRUPT),
                    f"{mode} changed the saved bank or interrupt state")
            require(memory.keys == ([0xD0 + command] if attempted else []) and
                    memory.polls == (9 if attempted else 0), f"{mode} wrong DMA request")
            require(memory.data_writes == len(arguments) + (0 if reading or mode == "success" else 512),
                    f"{mode} duplicate or missing write payload")
            require(memory.data[buffer:buffer + 512] == pattern and
                    memory.pops == (1 if mode == "success" else len(reply)) and
                    not memory.fifo and not memory.dry_pops,
                    f"block {command} via ${entry:04X} corrupted the transfer")


def test_character_read_rom_contract() -> None:
    slot = read_mem(SLOT_MEM)
    cont = read_mem(CONT_MEM)
    caller = 0x0600
    params = 0x0800
    destination = 0x12FE  # Exercise the indexed buffer across page boundaries.
    original = bytes([0xA5]) * 514
    saved_zp = b"\x11\x22\x33\x44"

    for requested, actual, status in (
        (512, 257, 0), (4, 1, 0), (512, 0, 0), (0, 0, 0),
        (1, 1, 0), (257, 257, 0), (512, 512, 0), (257, 0, 0x27),
    ):
        case = f"character READ requested={requested} actual={actual} status=0x{status:02X}"
        payload = bytes((i * 73 + i // 256 + 19) & 0xFF for i in range(actual))
        reply = bytes([status]) if status else b"\x00" + actual.to_bytes(2, "little") + payload
        memory = SmartportMemory(0, b"", response=reply)
        memory.data[0xC700:0xC800] = slot
        memory.data[0xC800:0xD000] = cont
        # JSR $C70D, inline SmartPort READ command and command-list address.
        memory.data[caller:caller + 6] = b"\x20\x0D\xC7\x08" + params.to_bytes(2, "little")
        param_list = (b"\x04\x01" + destination.to_bytes(2, "little") +
                      requested.to_bytes(2, "little") + b"\x00\x00\x00")
        memory.data[params:params + len(param_list)] = param_list
        memory.data[destination - 1:destination + 513] = original
        memory.data[0x44:0x48] = saved_zp
        mpu = MPU(memory=memory, pc=caller)
        mpu.sp = 0xFF
        for _ in range(20000):
            if mpu.pc == caller + 6:
                break
            mpu.step()
        else:
            raise TestFailure(f"{case} did not return after the inline parameters")

        require(memory.ctrl_writes == [0x02] and memory.command == b"\x08" + param_list,
                f"{case} must submit exactly one SmartPort command with the caller's count")
        require(mpu.a == status and bool(mpu.p & mpu.CARRY) == bool(status),
                f"{case} must return the response status in A and carry")
        if status == 0:
            require((mpu.x | (mpu.y << 8)) == actual,
                    f"{case} must return the actual byte count in X/Y")
        require(memory.data[destination - 1:destination + 513] ==
                original[:1] + payload + original[1 + actual:],
                f"{case} must write exactly the returned payload without touching adjacent bytes")
        require(memory.data_reads == len(reply) and memory.pops == len(reply) and
                not memory.fifo and not memory.dry_reads and not memory.dry_pops,
                f"{case} must consume exactly one DATA/DPOP pair per response byte")
        require(mpu.sp == 0xFF and memory.data[0x44:0x48] == saved_zp,
                f"{case} must preserve the caller's stack and buffer zero page")


def test_vivado_sources_include_active_smartport_roms() -> None:
    sources = HDL_SOURCES.read_text(encoding="utf-8")

    require("apple/smartport_a2retronet_style_c700.mem" in sources,
            "Vivado source list must include the active SmartPort C700 ROM")
    require("apple/smartport_a2retronet_style_c800.mem" in sources,
            "Vivado source list must include the active SmartPort C800 ROM")
TESTS = [
    test_generated_mem_files_are_current,
    test_rom_layout,
    test_prodos_and_smartport_entries,
    test_boot_ignores_pending_keys,
    test_empty_boot_drive_resumes_slot_scan,
    test_manual_boot_error,
    test_config_entry_returns,
    test_block_helpers_preserve_prodos_buffer_page,
    test_vtw_direct_block_rom_contract,
    test_vtw_write_preflight_rom_contract,
    test_character_read_rom_contract,
    test_command_bounds,
    test_standard_dib,
    test_public_block_read_write,
    test_vivado_sources_include_active_smartport_roms,
]


def main() -> int:
    failures = []
    for test in TESTS:
        try:
            test()
        except TestFailure as exc:
            failures.append((test.__name__, str(exc)))
            print(f"FAIL {test.__name__}: {exc}")
        else:
            print(f"PASS {test.__name__}")
    if failures:
        print(f"{len(TESTS) - len(failures)} of {len(TESTS)} SmartPort ROM tests passed; "
              f"{len(failures)} failed")
        return 1
    print(f"{len(TESTS)} SmartPort ROM tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
