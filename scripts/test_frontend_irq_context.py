#!/usr/bin/env python3
"""Replay the USB setup interrupt during a menu fill (pyelftools and unicorn)."""

import argparse
from pathlib import Path
from struct import pack

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn import arm_const as arm


def load_elf(cpu, path):
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        for segment in elf.iter_segments():
            if segment["p_type"] == "PT_LOAD" and segment["p_filesz"]:
                cpu.mem_write(segment["p_vaddr"], segment.data())
        return {s.name: s["st_value"] for s in elf.get_section_by_name(".symtab").iter_symbols()
                if s.name and s["st_shndx"] != "SHN_UNDEF"}


def check(elf, expect_corruption):
    cpu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    cpu.ctl_set_cpu_model(arm.UC_CPU_ARM_CORTEX_A9)
    cpu.mem_map(0x100000, 0x6000000)
    sym = load_elf(cpu, elf)
    cpu.reg_write(arm.UC_ARM_REG_C1_C0_2, 0xF00000)
    cpu.reg_write(arm.UC_ARM_REG_FPEXC, 1 << 30)
    cpu.reg_write(arm.UC_ARM_REG_CPSR, 0xD3)
    cpu.reg_write(arm.UC_ARM_REG_SP, sym["_stack"])
    get, put = cpu.reg_read, cpu.reg_write
    r0, r1, r2 = arm.UC_ARM_REG_R0, arm.UC_ARM_REG_R1, arm.UC_ARM_REG_R2
    pc, lr, sp = arm.UC_ARM_REG_PC, arm.UC_ARM_REG_LR, arm.UC_ARM_REG_SP
    fpscr = arm.UC_ARM_REG_FPSCR
    vector = [arm.UC_ARM_REG_D0 + i for i in range(32)]
    stop, fb = 0x06000000, 0x3E000000
    cpu.mem_map(fb, 4096)
    irq_sp = sym["__irq_stack"]
    packet = pack("<BBHHH", 0x80, 6, 0x302, 0x409, 255)
    stripe = pack("<4I", 0x80, 6, 0x302, 0x409)
    dispatched = []
    packets = []

    # Keep the ELF's GIC registration, BSP IRQ entry and USB endpoint code.
    # Stand in for the controller, hardware packet read and descriptor reply.
    def device(uc, address, size, data):
        if address == sym["XScuGic_LookupConfig"]:
            put(r0, fb + 0x800)
        elif address == sym["XScuGic_CfgInitialize"]:
            put(r0, 0)
        elif address == sym["XScuGic_InterruptHandler"]:
            assert get(r0) == sym["g_gic"] and get(sp) % 8 == 0
            dispatched.append(irq_sp - get(sp))
            put(r1, 0)
            put(r2, 1)  # XUSBPS_EP_EVENT_SETUP_DATA_RECEIVED
            put(pc, sym["XUsbPs_Ep0EventHandler"])
            return
        elif address == sym["XUsbPs_EpGetSetupData"]:
            uc.mem_write(get(r2), packet)
            put(r0, 0)
        elif address == sym["XUsbPs_Ch9HandleSetupPacket"]:
            assert bytes(uc.mem_read(get(r1), 8)) == packet
            packets.append(packet)
            if not expect_corruption:
                # Exercise the whole context, including the status register.
                for reg in vector:
                    put(reg, 0)
                put(fpscr, 0)
            put(r0, 0)
        put(pc, get(lr))

    for func in ("XScuGic_LookupConfig", "XScuGic_CfgInitialize", "XScuGic_InterruptHandler",
                 "XUsbPs_EpGetSetupData", "XUsbPs_Ch9HandleSetupPacket"):
        cpu.hook_add(UC_HOOK_CODE, device, begin=sym[func], end=sym[func])
    put(lr, stop)
    cpu.emu_start(sym["gic_init"], stop, count=300)
    assert get(pc) == stop and get(r0) == 0
    cpu.mem_write(sym["fb16_width"], pack("<I", 128))
    cpu.mem_write(sym["fb16_height"], pack("<I", 4))
    color = 0x0841
    expected = pack("<H", color) * 512
    for reg in vector:
        put(reg, 0xABCDEF1234000000 + reg)
    put(fpscr, 0x01000010)
    put(r0, fb)
    put(r1, color)
    put(lr, stop)
    # Take an IRQ in the middle of the compiled fill loop.
    def pause(uc, access, addr, size, value, data):
        uc.emu_stop()

    hook = cpu.hook_add(UC_HOOK_MEM_WRITE, pause, begin=fb + 256, end=fb + 271)
    cpu.emu_start(sym["fb16_clear"], stop, count=2000)
    cpu.hook_del(hook)
    resume = get(pc)
    assert resume != stop and cpu.mem_read(fb, 256) == expected[:256]
    before = [get(reg) for reg in vector + [fpscr]]
    saved = get(arm.UC_ARM_REG_CPSR)
    saved_sp = get(sp)
    put(arm.UC_ARM_REG_CPSR, 0xD2)
    put(arm.UC_ARM_REG_SPSR, saved)
    put(sp, irq_sp)
    put(lr, resume + 4)
    mark = cpu.hook_add(UC_HOOK_CODE, lambda u, *_: u.emu_stop(), begin=resume, end=resume)
    cpu.emu_start(sym["IRQHandler"], stop, count=1000)
    cpu.hook_del(mark)
    assert get(pc) == resume and get(arm.UC_ARM_REG_CPSR) == saved
    assert len(dispatched) == 1 and packets == [packet] and get(sp) == saved_sp
    assert 0 < dispatched[0] < irq_sp - sym["_irq_stack_end"]
    after = [get(reg) for reg in vector + [fpscr]]
    cpu.emu_start(resume, stop, count=2000)
    assert get(pc) == stop and get(sp) == sym["_stack"]
    pixels = bytes(cpu.mem_read(fb, 1024))
    if expect_corruption:
        assert pack("<QQ", *after[16:18]) == stripe and stripe * 16 in pixels
        print("PASS reproduced the eight-pixel USB setup pattern on the old firmware")
    else:
        assert before == after and pixels == expected
        print("PASS USB setup IRQ preserved NEON, FPSCR and all 512 pixels")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path, help="linked CPU0 frontend ELF")
    parser.add_argument("--expect-corruption", action="store_true", help="check the old failure")
    args = parser.parse_args()
    check(args.elf, args.expect_corruption)
