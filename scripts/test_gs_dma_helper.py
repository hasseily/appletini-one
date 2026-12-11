#!/usr/bin/env python3
"""Build the ProDOS BINs and test their guards, exits and restoration."""
from pathlib import Path
import subprocess

from py65.devices.mpu65c02 import MPU

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "gs_dma_probe"
ENTRY = 0x2000
PROGRAMS = ("WRITE", "BLOCK", "BANK", "HANDOFF", "CPU", "FASTBLOCK", "BANKCPU", "BANKFAST")
BANKED = ("BANKCPU", "BANKFAST")
FAST = ("FASTBLOCK", "BANKFAST")
BANKCPU_AUX = bytes.fromhex("D3 6C 96 B7 AF 0B 23 01 49 66 8F 0C 23 00 EA EA EA EA EA 3C 77 69 93 2C")


def build(name):
    BUILD.mkdir(parents=True, exist_ok=True)
    src = ROOT / "software" / "gs_dma_probe" / "write.a65"
    test = PROGRAMS.index(name) + 1
    subprocess.run(["ca65", src, "-D", f"TEST={test}", "-o", name + ".o"],
                   cwd=BUILD, check=True)
    subprocess.run(["ld65", "-t", "none", "-S", hex(ENTRY), "-Ln", name + ".lbl",
                    "-o", name + "#062000", name + ".o"], cwd=BUILD, check=True)
    labels = {}
    for line in (BUILD / (name + ".lbl")).read_text().splitlines():
        _, addr, label = line.split()
        labels[label] = int(addr, 16)
    payload = (BUILD / (name + "#062000")).read_bytes()
    assert 0 < len(payload) <= 512 and ENTRY + len(payload) <= 0x22F8
    return payload, labels


def marker(name):
    if name in BANKED:
        return bytes.fromhex("D3 6C 96 B6 18 FB AF 0B 23 01 49 FF 8F 0B 23 01 5C FC 22 01 5A 69 93 2C")
    if name in ("WRITE", "BANK"):
        return bytes.fromhex("D3 6C 96 39 " + ("B1" if name == "BANK" else "5A")
                             + " C6 69 93 2C")
    tag = {"HANDOFF": "48", "CPU": "16"}.get(name, "B0")
    return bytes.fromhex("D3 6C 96 " + tag +
                         " 18 FB AF 0B 23 00 49 FF 8F 0B 23 00 EA 80 FE 5A C6 69 93 2C")


def exercise(name, payload, labels, speed, bank, mode, expected, corrupt=None):
    cpu = MPU()
    mem = cpu.memory
    aux_original = bytes(range(0x71, 0x71 + (24 if name in BANKED else 9)))
    aux = list(aux_original)
    before = marker(name) + (bytes(aux) if name == "BANK" else b"")
    base = 0x0340 if name in ("WRITE", "BANK") else 0x22F8
    end = base + len(before)
    original = bytes(range(0x20, 0x20 + len(before) + 2))
    mem[base-1:end+1] = original
    mem[ENTRY:ENTRY+len(payload)] = payload
    mem[0xC036], mem[0xC037] = speed, bank
    cpu.pc = ENTRY
    cpu.a, cpu.x, cpu.y = 18, 19, 20
    cpu.p = cpu.UNUSED | (cpu.INTERRUPT if bank else 0)
    saved_interrupt = cpu.p & cpu.INTERRUPT
    cpu.stPushWord(0x5677)
    if mode in ("aux_read", "aux_write", "io"):
        mem[{"aux_read": 0xC013, "aux_write": 0xC014, "io": 0xC035}[mode]] = 0xC0
    if mode in ("page_map", "page_one", "text_page_two"):
        mem[0xC018] = 0x80
        mem[0xC01C] = 0 if mode == "page_one" else 0x80
        mem[0xC01D] = 0 if mode == "text_page_two" else 0x80
    if mode != "io":
        mem[0xC035] = 0x12 if bank else 0x00
    saved_shadow = mem[0xC035]
    output = []
    launched = False
    for _ in range(3000):
        if cpu.pc == 0x5678:
            break
        if mode == "bank":
            mem[0xC037] = bank
        if mode == "speed":
            mem[0xC036] = speed
        if mode == "shadow":
            mem[0xC035] = saved_shadow
        if cpu.pc == labels[".poll"] and not launched:
            assert bytes(mem[base:end]) == before
            assert mem[0xC036] == (speed | 0x80 if name in FAST else speed & 0x7F)
            assert mem[0xC037] == 0 and cpu.p & cpu.INTERRUPT
            if name in BANKED:
                assert bytes(aux) == BANKCPU_AUX
                assert mem[0xC035] == (saved_shadow | 0x0A)
            launched = True
            if mode == "cancel":
                mem[0xC000] = 0xA0
            elif mode == "timeout":
                ticks = labels[".ticks"]
                mem[ticks:ticks+3] = [0xFF, 0xFF, 63]
            elif mode == "lost_bank":
                mem[0xC037] = 1
            else:
                if name in ("BANK", "HANDOFF"):
                    mem[0xC000] = 0xA0
                elif name in ("BLOCK", "FASTBLOCK"):
                    for i in range(4, 20):
                        mem[base+i] ^= 0xFF
                elif name in BANKED:
                    aux[19] = 0xC3
                    mem[base+20] = 0xA5
                else:
                    mem[base + (4 if name == "WRITE" else 19)] = 0xA5
                if name in BANKED and corrupt is not None and corrupt >= 24:
                    aux[corrupt-24] ^= 1
                elif corrupt is not None:
                    mem[base+corrupt] ^= 1
                if mode == "aux_changed":
                    aux[7] ^= 1
        if cpu.pc == 0xFDED:
            assert mem[0xC036] == speed and mem[0xC037] == bank
            assert mem[0xC035] == saved_shadow
            assert bytes(mem[base-1:end+1]) == original
            if name in BANKED:
                assert bytes(aux) == aux_original
            assert (cpu.p & cpu.INTERRUPT) == saved_interrupt
            output.append(cpu.a & 0x7F)
            cpu.x = 0  # Do not assume COUT preserves X.
            cpu.pc = cpu.stPopWord() + 1
        elif mem[cpu.pc] in (0xBF, 0x9F):
            # py65 has no 65816. Model the helpers' 8-bit LDA/STA long,X.
            assert name == "BANK" or name in BANKED
            assert mem[cpu.pc+1:cpu.pc+4] == [base & 255, base >> 8, 1]
            if mem[cpu.pc] == 0xBF:
                cpu.a = aux[cpu.x]
                cpu.FlagsNZ(cpu.a)
            else:
                assert name in BANKED
                aux[cpu.x] = cpu.a
            cpu.pc += 4
        else:
            cpu.step()
    assert cpu.pc == 0x5678 and cpu.sp == 0xFF, (name, mode, hex(cpu.pc))
    assert (cpu.a, cpu.x, cpu.y) == (18, 19, 20)
    assert launched == (expected != "SETUP ERROR")
    assert bytes(output) == ("DMA " + expected + "\r").encode(), (name, mode, bytes(output))


if __name__ == "__main__":
    for program in PROGRAMS:
        code, symbols = build(program)
        read_only = program in ("HANDOFF", "BANK")
        cases = [("complete", "HOST OK" if read_only else "OK"),
                 ("timeout", "TIMEOUT"), ("aux_read", "SETUP ERROR"),
                 ("aux_write", "SETUP ERROR")]
        if not read_only:
            cases.append(("cancel", "CANCELLED"))
        if program == "BANK":
            cases += [("io", "SETUP ERROR"), ("lost_bank", "BANK ERROR"),
                      ("aux_changed", "FAILED")]
        if program in BANKED:
            cases += [("io", "SETUP ERROR"), ("page_map", "SETUP ERROR"), ("lost_bank", "BANK ERROR"),
                      ("shadow", "SETUP ERROR"), ("page_one", "OK"), ("text_page_two", "OK")]
        extra_bytes = 24 if program in BANKED else (9 if program == "BANK" else 0)
        for initial in [(0x80, 0), (0x04, 0x02), (0x84, 0x3F)]:
            for action, result in cases:
                exercise(program, code, symbols, *initial, action, result)
            for index in range(len(marker(program)) + extra_bytes):
                exercise(program, code, symbols, *initial, "complete", "FAILED", index)
        for action in ("bank", "speed"):
            exercise(program, code, symbols, 0 if program in FAST else 0x80,
                     0x3F, action, "SETUP ERROR")
        print(f"PASS {len(code)}-byte {program} at $2000, guards, exits and restoration")
