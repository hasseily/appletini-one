// SPDX-License-Identifier: GPL-3.0-only
// Run a WDC instruction with each operand fetched or with a cached operand.
// The input is the same W65V file
// that tb_w65c02_vectors.sv consumes for the original Appletini core.
#include "VP65C816.h"
#include "VP65C816___024root.h"
#include "verilated.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
using Record = std::array<uint8_t, 260>;
using Memory = std::array<uint8_t, 65536>;
unsigned u16(const uint8_t *p) { return p[0] | (unsigned(p[1]) << 8); }

void tick(VP65C816 &cpu) {
    cpu.CLK = 1;
    cpu.eval();
    cpu.CLK = 0;
    cpu.eval();
}

void load_registers(VP65C816 &cpu, const uint8_t *p) {
    cpu.RST_N = 0;
    cpu.eval();
    tick(cpu);
    auto &r = *cpu.rootp;
    cpu.RST_N = 1;
    r.P65C816__DOT__AddrGen__DOT__PCr = u16(p);
    r.P65C816__DOT__SP = r.P65C816__DOT__SPW = 0x100 | p[2];
    r.P65C816__DOT__A = p[3];
    r.P65C816__DOT__X = p[4];
    r.P65C816__DOT__Y = p[5];
    r.P65C816__DOT__P = 0x100 | p[6];
    r.P65C816__DOT__oldXF = (p[6] >> 4) & 1;
    r.P65C816__DOT__PBR = r.P65C816__DOT__DBR = r.P65C816__DOT__D = 0;
    r.P65C816__DOT__GotInterrupt = r.P65C816__DOT__IsResetInterrupt = 0;
    cpu.eval();
}

bool check_registers(const VP65C816___024root &r, const uint8_t *p) {
    return r.P65C816__DOT__AddrGen__DOT__PCr == u16(p)
        && r.P65C816__DOT__SP == (0x100 | p[2]) && r.P65C816__DOT__A == p[3]
        && r.P65C816__DOT__X == p[4] && r.P65C816__DOT__Y == p[5]
        && r.P65C816__DOT__P == (0x100 | p[6]) && !r.P65C816__DOT__PBR
        && !r.P65C816__DOT__DBR && !r.P65C816__DOT__D;
}

void require(bool ok, const char *why) {
    if (!ok) {
        std::fprintf(stderr,"FAIL directed W65C02 %s\n",why);
        std::exit(1);
    }
}

void pin_cycle(VP65C816 &cpu, Memory &ram, unsigned address, bool fetch=false,
               int write=-1, bool vector=false, bool locked=false) {
    cpu.D_IN = ram[address];
    cpu.CE = 0;
    cpu.PREPARE = 1;
    cpu.eval();
    tick(cpu);
    cpu.CE = 1;
    cpu.PREPARE = 0;
    cpu.eval();
    if (cpu.A_OUT != address || !cpu.BUS_ACTIVE || !cpu.VPA && !cpu.VDA ||
        bool(cpu.VPA && cpu.VDA) != fetch || cpu.WE != (write < 0) ||
        (write >= 0 && cpu.D_OUT != write) || bool(cpu.VPB) == vector ||
        bool(cpu.MLB) == locked) {
        std::fprintf(stderr,"expected %04x %c data=%d fetch=%d vector=%d lock=%d; got %06x %c %02x VPA=%d VDA=%d active=%d VPB=%d MLB=%d state=%d\n",
            address,write<0?'R':'W',write,fetch,vector,locked,unsigned(cpu.A_OUT),
            cpu.WE?'R':'W',cpu.D_OUT,cpu.VPA,cpu.VDA,cpu.BUS_ACTIVE,cpu.VPB,cpu.MLB,
            cpu.rootp->P65C816__DOT__STATE);
        require(false,"bus cycle");
    }
    if (write>=0 && cpu.RDY_IN) ram[address] = cpu.D_OUT;
    tick(cpu);
}

void directed(VP65C816 &cpu, Memory &ram) {
    ram[0xfffc] = 0; ram[0xfffd] = 0x40;
    cpu.RST_N = 0; cpu.eval(); tick(cpu);
    cpu.RST_N = 1; cpu.eval();
    for (unsigned a : {0,0,0x1ff,0x1fe,0x1fd}) pin_cycle(cpu,ram,a);
    pin_cycle(cpu,ram,0xfffc,false,-1,true);
    pin_cycle(cpu,ram,0xfffd,false,-1,true);
    require(cpu.DEBUG_PC == 0x4000 && cpu.rootp->P65C816__DOT__SP == 0x1fc,"reset");
    // Decimal ADC accepts the result only when its extra cycle retires.
    uint8_t initial[] = {0,0x40,0xff,0x99,0,0,0x28};
    load_registers(cpu,initial);
    ram[0x4000]=0x69; ram[0x4001]=1;
    pin_cycle(cpu,ram,0x4000,true); pin_cycle(cpu,ram,0x4001);
    cpu.RDY_IN=0;
    pin_cycle(cpu,ram,0x007f);
    require(cpu.rootp->P65C816__DOT__A==0x99 && (cpu.rootp->P65C816__DOT__P&255)==0x28,"decimal RDY stall");
    cpu.RDY_IN=1; pin_cycle(cpu,ram,0x007f);
    require(!cpu.rootp->P65C816__DOT__A && (cpu.rootp->P65C816__DOT__P&255)==0x2b,"decimal retirement");
    ram[0x4002]=0xe6; ram[0x4003]=0x10; ram[0x10]=0x7f;
    pin_cycle(cpu,ram,0x4002,true); pin_cycle(cpu,ram,0x4003);
    pin_cycle(cpu,ram,0x10); pin_cycle(cpu,ram,0x10,false,-1,false,true);
    pin_cycle(cpu,ram,0x10,false,0x80,false,true);
    // An NMI pulse during a stalled opcode fetch wins over a simultaneous IRQ.
    ram[0x4004]=0xfb;
    ram[0xfffa]=0x00; ram[0xfffb]=0x50;
    cpu.RDY_IN=0; cpu.NMI_N=0;
    pin_cycle(cpu,ram,0x4004,true);
    cpu.NMI_N=1; cpu.IRQ_N=0; cpu.RDY_IN=1;
    pin_cycle(cpu,ram,0x4004,true);
    pin_cycle(cpu,ram,0x4004);
    pin_cycle(cpu,ram,0x1ff,false,0x40); pin_cycle(cpu,ram,0x1fe,false,4);
    pin_cycle(cpu,ram,0x1fd,false,0xa9);
    pin_cycle(cpu,ram,0xfffa,false,-1,true); pin_cycle(cpu,ram,0xfffb,false,-1,true);
    cpu.IRQ_N=1;
    for (unsigned masked : {0U,1U}) {
        initial[6]=0x20 | (masked<<2);
        load_registers(cpu,initial);
        ram[0x4000]=0xcb;
        ram[0xfffe]=0; ram[0xffff]=0x60;
        pin_cycle(cpu,ram,0x4000,true); pin_cycle(cpu,ram,0x4001);
        require(!cpu.BUS_ACTIVE,"WAI idle");
        cpu.IRQ_N=0; tick(cpu); cpu.IRQ_N=1; cpu.eval();
        if (masked) {
            pin_cycle(cpu,ram,0x4001,true);
        } else {
            pin_cycle(cpu,ram,0x4001);
            pin_cycle(cpu,ram,0x1ff,false,0x40); pin_cycle(cpu,ram,0x1fe,false,1);
            pin_cycle(cpu,ram,0x1fd,false,0x20);
            pin_cycle(cpu,ram,0xfffe,false,-1,true); pin_cycle(cpu,ram,0xffff,false,-1,true);
            require(cpu.DEBUG_PC==0x6000,"WAI IRQ vector");
        }
    }
    load_registers(cpu,initial);
    ram[0x4000]=0xcb;
    pin_cycle(cpu,ram,0x4000,true); pin_cycle(cpu,ram,0x4001);
    cpu.NMI_N=0; tick(cpu); cpu.NMI_N=1; cpu.eval();
    pin_cycle(cpu,ram,0x4001);
    pin_cycle(cpu,ram,0x1ff,false,0x40); pin_cycle(cpu,ram,0x1fe,false,1);
    pin_cycle(cpu,ram,0x1fd,false,0x24);
    pin_cycle(cpu,ram,0xfffa,false,-1,true); pin_cycle(cpu,ram,0xfffb,false,-1,true);
    require(cpu.DEBUG_PC==0x5000,"WAI NMI wake on the accepting edge");
    load_registers(cpu,initial);
    ram[0x4000]=0xdb;
    pin_cycle(cpu,ram,0x4000,true); pin_cycle(cpu,ram,0x4001);
    cpu.IRQ_N=cpu.NMI_N=0; tick(cpu); tick(cpu);
    require(!cpu.BUS_ACTIVE && cpu.DEBUG_PC==0x4001,"STP");
    cpu.IRQ_N=cpu.NMI_N=1;
    std::puts("PASS W65C02 reset, decimal stall, MLB, NMI priority, WAI and STP");
}

bool test_one(VP65C816 &cpu, Memory &ram, const Record &record, bool describe,
              bool offer_operand, unsigned &folds) {
    load_registers(cpu, record.data());
    const uint8_t *p = record.data() + 7;
    const unsigned initial_size = *p++;
    for (unsigned i = 0; i < initial_size; ++i, p += 3)
        ram[u16(p)] = p[2];
    const uint8_t *final_regs = p;
    p += 7;
    const unsigned final_size = *p++;
    const uint8_t *final_ram = p;
    p += 3 * final_size;
    unsigned cycles = *p++;
    for (unsigned i = 0; i < cycles; ++i, p += 4) {
        cpu.D_IN = ram[cpu.A_OUT & 0xffff];
        unsigned operand_address = (cpu.A_OUT + 1) & 0xffff;
        cpu.AHEAD_VALID = offer_operand && i == 0;
        cpu.AHEAD_DATA = ram[operand_address];
        cpu.PREPARE = 1;
        cpu.CE = 0;
        cpu.eval();
        tick(cpu);
        cpu.PREPARE = 0;
        cpu.CE = 1;
        cpu.eval();
        bool read = cpu.WE;
        bool active = cpu.BUS_ACTIVE && (cpu.VPA || cpu.VDA);
        bool fetch = cpu.VPA && cpu.VDA;
        unsigned data = read ? cpu.D_IN : cpu.D_OUT;
        if (!active || fetch != (i == 0) || cpu.A_OUT != u16(p) ||
            read == bool(p[3]) || data != p[2]) {
            if (describe)
                std::printf("  cycle %u of %u got %06x %c %02x active=%d fetch=%d, expected %04x %c %02x\n",
                            i+1, cycles, unsigned(cpu.A_OUT), read?'R':'W', data,
                            active, fetch, u16(p), p[3]?'W':'R', p[2]);
            return false;
        }
        if (!read) ram[cpu.A_OUT] = cpu.D_OUT;
        if (cpu.FOLD_ADDRESS) {
            if (!fetch || i + 1 >= cycles || p[7] || u16(p + 4) != operand_address ||
                p[6] != cpu.AHEAD_DATA) {
                if (describe) std::puts("  folded operand differs from the next bus read");
                return false;
            }
            ++folds;
            ++i;
            p += 4;
        }
        tick(cpu);
    }
    if (!cpu.VPA || !cpu.VDA || !check_registers(*cpu.rootp, final_regs)) {
        if (describe)
            std::printf("  final PC=%04x S=%04x A=%04x X=%04x Y=%04x P=%03x fetch=%d\n",
                        cpu.DEBUG_PC, cpu.rootp->P65C816__DOT__SP, cpu.rootp->P65C816__DOT__A,
                        cpu.rootp->P65C816__DOT__X, cpu.rootp->P65C816__DOT__Y,
                        cpu.rootp->P65C816__DOT__P, cpu.VPA && cpu.VDA);
        return false;
    }
    for (unsigned i = 0; i < final_size; ++i, final_ram += 3) {
        if (ram[u16(final_ram)] != final_ram[2]) {
            if (describe) std::printf("  final RAM[%04x] mismatch\n", u16(final_ram));
            return false;
        }
    }
    return true;
}
}

int main(int argc, char **argv) {
    bool offer_operand = argc == 3 && !std::strcmp(argv[2], "--fold-address");
    if (argc != 2 && !offer_operand) return 2;
    FILE *f = std::fopen(argv[1], "rb");
    uint8_t header[16];
    if (!f || std::fread(header, sizeof header, 1, f) != 1 || std::memcmp(header,"W65V",4)
        || u16(header+4) != 1 || u16(header+6) != 260 || header[13] != 1) return 2;
    unsigned tests = u16(header+8) | (u16(header+10) << 16);
    VerilatedContext context;
    VP65C816 cpu(&context);
    cpu.RDY_IN = cpu.IRQ_N = cpu.NMI_N = cpu.ABORT_N = 1;
    cpu.CE = cpu.CLK = cpu.PREPARE = cpu.AHEAD_VALID = 0;
    cpu.AHEAD_DATA = 0;
    cpu.W65C02 = 1;
    Memory ram{};
    directed(cpu,ram);
    Record record;
    std::array<unsigned,256> failures{};
    unsigned failed = 0;
    unsigned folds = 0;
    for (unsigned n = 0; n < tests; ++n) {
        if (std::fread(record.data(), record.size(), 1, f) != 1) return 2;
        const unsigned op = record[256];
        if (!test_one(cpu, ram, record, failures[op] == 0, offer_operand, folds)) {
            if (failures[op]++ == 0) std::printf("FAIL opcode=%02x test=%u\n", op, n);
            ++failed;
        }
    }
    std::fclose(f);
    std::printf("W65C02 shared core: %u/%u exact registers, memory and bus cycles, %u operands folded\n",
                tests-failed, tests, folds);
    return failed ? 1 : 0;
}
