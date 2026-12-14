#!/usr/bin/env python3
"""Run the native SmartPort card in XSim, then run its copy code in py65."""
from pathlib import Path
import shutil

from py65.devices.mpu6502 import MPU
from test_smartport_rom import SmartportMemory, SLOT_MEM, CONT_MEM, read_mem
from test_w65c02_core import run, vivado_tool

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/smartport-native-pio"


def simulate():
    OUT.mkdir(parents=True, exist_ok=True)
    for path in (SLOT_MEM, CONT_MEM):
        shutil.copy2(path, OUT / path.name)
    sources = [str(ROOT / name) for name in (
        "hdl/globals.sv", "hdl/apple/w65c02_core.sv", "hdl/apple/linear_text_overlay_card.sv",
        "hdl/apple/smartport_card.sv", "hdl/sim/tb_smartport_native_pio.sv")]
    run([vivado_tool("xvlog"), "--sv", *sources], OUT, OUT / "xvlog.log")
    run([vivado_tool("xelab"), "tb_smartport_native_pio", "-s", "native_pio",
         "--timescale", "1ns/1ps"], OUT, OUT / "xelab.log")
    log = run([vivado_tool("xsim"), "native_pio", "--runall"], OUT, OUT / "xsim.log")
    if "NATIVE PIO PASS" not in log or "Fatal:" in log:
        raise RuntimeError(log[-1400:])
    print("NATIVE PIO PASS")
    for line in log.splitlines():
        if line.startswith("65C02 "):
            print(line)
    return [bytes.fromhex(line) for line in (OUT / "banks.txt").read_text().splitlines()]


class NativeCard(SmartportMemory):
    """Replay XSim bus bytes. Only an explicit $CFF8 store can switch banks."""

    def __init__(self, banks, base, reading, payload, drop):
        super().__init__(0, b"", response=b"\0" + (payload if reading else b""))
        self.data[0xC700:0xC800] = read_mem(SLOT_MEM)
        self.data[0xC800:0xD000] = read_mem(CONT_MEM)
        self.banks = list(banks)
        self.base = base
        self.reading = reading
        self.drop = drop
        self.success = False
        self.active = False
        self.accesses = []
        self.samples = bytearray()
        self.started = None
        self.offer_tick = None

    def __getitem__(self, address):
        if address == 0xCFF8:
            return int(self.success)
        if address == 0xCFF1 and self.banks and not self.active:
            if self.reading and len(self.fifo) == 512:
                self.offer_tick = self.cpu.processorCycles
                return self.ctrl | 8
            if not self.reading and self.started is not None:
                self.offer_tick = self.cpu.processorCycles
                return self.ctrl | 4
        value = super().__getitem__(address)
        if self.active and not self.reading and self.base <= address < self.base + 512:
            assert address == self.base + len(self.accesses)
            self.accesses.append(address)
            self.samples.append(value)
        return value

    def __setitem__(self, address, value):
        if address == 0xCFF8:
            assert self.cpu.p & self.cpu.INTERRUPT
            if self.banks:
                bank = self.banks.pop(0)
                assert len(bank) <= 896 and bank[-1] == 0x60
                self.data[0xCB80:0xCB80 + len(bank)] = bank
                self.active = True
            else:
                assert self.active
                assert sorted(self.accesses) == list(range(self.base, self.base + 512))
                self.active = False
                self.success = not self.drop
                if self.success:
                    if self.reading:
                        self.fifo.clear()
                    else:
                        self.command.extend(self.samples)
                self.data[0xCB80:0xCF00] = read_mem(CONT_MEM)[0x380:0x700]
            return
        if self.active and self.reading and self.base <= address < self.base + 512:
            self.accesses.append(address)
        if self.started is None and address == (0xCFF1 if self.reading else 0xCFF0):
            if self.reading or len(self.command) == self.prefix_length - 1:
                self.started = self.cpu.processorCycles
        super().__setitem__(address, value)


def execute(banks, base, reading, payload, smart, drop=False):
    card = NativeCard(banks, base, reading, payload, drop)
    m = card.data
    cmd = 1 if reading else 2
    args = base.to_bytes(2, "little") + bytes([37, 0])
    if smart:
        routine = bytes([0x20, 0x0D, 0xC7, cmd, 0x20, 0x08])
        prefix = bytes([cmd, 3, 1]) + args + bytes(3)
        m[0x820:0x829] = prefix[1:]
    else:
        routine = bytes([0x20, 0x0A, 0xC7])
        prefix = bytes([cmd, 0x70]) + args
        m[0x42:0x48] = prefix
    card.prefix_length = len(prefix)
    m[0x800:0x800 + len(routine)] = routine
    m[base - 1:base + 513] = b"!" + (bytes(512) if reading else payload) + b"?"
    zp = bytes(m[0x44:0x48])
    cpu = card.cpu = MPU(memory=card, pc=0x800)
    cpu.sp = 0xEF  # Leave the guard byte at $01FF clear for the $0200 case.
    cpu.p &= ~cpu.INTERRUPT
    for _ in range(15000):
        if cpu.pc == 0x800 + len(routine):
            break
        cpu.step()
    else:
        raise AssertionError(f"ROM did not return at ${cpu.pc:04X}")
    assert cpu.a == 0 and cpu.sp == 0xEF and not cpu.p & (cpu.CARRY | cpu.INTERRUPT)
    assert m[base - 1:base + 513] == b"!" + payload + b"?"
    assert m[0x44:0x48] == zp and not card.dry_pops and not card.dry_reads
    assert not card.fifo and card.command == prefix + (b"" if reading else payload)
    assert card.ctrl_writes == [2 if smart else 1]
    assert card.data_writes == len(prefix) + (512 if drop and not reading else 0)
    assert card.pops == 1 + (512 if drop and reading else 0)
    assert not card.banks and not card.active and card.success != drop
    # Subtract the instruction that posted the last header byte or CTRL.
    # For reads use the minimum wait from the first successful READY poll.
    assert card.offer_tick - card.started - 4 >= (29 if reading else 15)
    return cpu.processorCycles


def main():
    banks = simulate()
    assert len(banks) == 17
    patterns = [
        (0x42F1, bytes((i * 73 + i // 256) & 255 for i in range(512))),
        (0xBE00, bytes([0x8D]) * 512),
        (0x0200, bytes(340) + bytes(range(1, 173))),
    ]
    for i, (base, payload) in enumerate(patterns):
        for smart in (False, True):
            for reading in (True, False):
                group = banks[5*i:5*i+3] if reading else banks[5*i+3:5*i+5]
                cycles = execute(group, base, reading, payload, smart)
                print(f"{'SmartPort' if smart else 'ProDOS'} {'read' if reading else 'write'} "
                      f"${base:04X} {len(set(payload))} values, {cycles} cycles, "
                      f"{500000/cycles:.2f} KiB/s at 1 MHz excluding PS and media latency")
                execute(group, base, reading, payload, smart, drop=True)
    execute(banks[-2:], base, False, payload, True, drop=True)
    print("Native ROM execution and retry checks passed")


if __name__ == "__main__":
    main()
