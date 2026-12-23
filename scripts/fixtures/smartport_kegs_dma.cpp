// Bus adapter for the headless GS/OS regression. KEGS owns memory. The
// RTL must supply each address, data byte, direction and FIFO commit.
#include "Vsmartport_kegs_dma.h"
#include <cassert>
#include <cstdio>
#include <cstring>

extern "C" unsigned get_memory_c(unsigned);
extern "C" void set_memory_c(unsigned, unsigned, int);

static Vsmartport_kegs_dma d;
static unsigned steps, lines, transfers, retries, changes;
static int fail_at = -1;
static FILE *logfile;

static void clock_edge()
{
    d.clk = 0;
    d.eval();
    if (d.fast && d.bus_copy && d.tick) {
        // Model the private low-bank BRAM at its actual 17-bit address.
        assert(d.sh_en && d.sh_addr == d.base + steps && d.sh_we == d.to_ram);
        if (d.sh_we) set_memory_c(d.sh_addr, d.sh_wdata, 1);
        else d.sh_rdata = get_memory_c(d.sh_addr);
    }
    d.clk = 1;
    d.eval();
    if (d.start) {
        steps = lines = 0;
    }
    if (d.step) ++steps;
    if (d.finished) {
        assert(!d.success || steps == 512);
        if (d.success) ++transfers;
        else ++retries;
        fprintf(logfile, "%c %06x %u %u %u\n", d.to_ram ? 'R' : 'W',
                d.base, d.success, steps, lines);
        fail_at = -1;
    }
}

extern "C" void dma_init(const char *mode)
{
    logfile = fopen("dma.txt", "w");
    assert(logfile);
    d.guest = strcmp(mode, "native") != 0;
    d.fast = !strcmp(mode, "private");
    d.extended = 0;
    d.enable = 1;
    d.rstn = 0;
    clock_edge();
    d.rstn = 1;
    for (int i = 0; i < 8; ++i) clock_edge();
    for (unsigned i = 0; d.clearing; ++i) {
        assert(i < 65536);
        clock_edge();
    }
}

static void host(unsigned reg, unsigned byte)
{
    d.ps_reg = reg;
    d.ps_data = byte;
    d.ps_write = 1;
    clock_edge();
    d.ps_write = 0;
    clock_edge();
}

extern "C" unsigned dma_count()
{
    d.ps_reg = 0;
    clock_edge();
    return d.ps_value & 0x07ff07ff;
}

extern "C" unsigned dma_drain(unsigned char *request)
{
    unsigned n = dma_count();
    assert(n && n < 1024);
    for (unsigned i = 0; i < n; ++i) {
        d.ps_reg = 1;
        clock_edge();
        assert(d.ps_value & 256);
        request[i] = d.ps_value;
        host(3, 1);
    }
    return n;
}

extern "C" void dma_reply(const unsigned char *buf, unsigned size)
{
    host(3, 4);
    for (unsigned i = 0; i < size; ++i) host(2, buf[i]);
    host(3, 0x1a);
    clock_edge();
    clock_edge();
}

static void transfer()
{
    for (unsigned wait = 0; d.busy && !d.next_bank; ++wait) {
        assert(wait < 25000);
        if (d.local_active) {
            // One outstanding 64-bit PSRAM transaction, with a delayed response.
            d.phi = (wait & 8) != 0;
            d.fault = steps == unsigned(fail_at);
            if (d.line_valid) {
                unsigned addr = d.line_addr;
                assert(!(addr & 7) && addr >= 0x020000);
                ++lines;
                d.line_rdata = 0;
                for (int i = 0; i < 8; ++i) {
                    if (d.line_rw) d.line_rdata |= uint64_t(get_memory_c(addr + i)) << (8*i);
                    else set_memory_c(addr + i, (d.line_wdata >> (8*i)) & 255, 1);
                }
                d.line_accept = 1;
                clock_edge();
                d.line_accept = 0;
                clock_edge();
                d.line_done = 1;
                clock_edge();
                d.line_done = 0;
            }
            clock_edge();
            d.fault = 0;
        } else {
            d.phi = 1;
            for (int i = 0; i < 4; ++i) clock_edge();
            if (d.bus_copy) {
                unsigned addr = (d.bank << 16) | d.bus_addr;
                assert(addr == d.base + steps);
                d.fault = steps == unsigned(fail_at);
                if (!d.fast) {
                    if (d.to_ram) set_memory_c(addr, d.bus_data, 1);
                    else d.mem_data = get_memory_c(addr);
                }
            }
            d.tick = 1;
            clock_edge();
            d.tick = 0;
            d.phi = 0;
            clock_edge();
            d.fault = 0;
            for (int i = 0; i < 4; ++i) clock_edge();
            if (d.waiting) break; // next burst requires a CPU poll
        }
    }
    d.phi = 0;
    for (int i = 0; i < 4; ++i) clock_edge();
}

extern "C" unsigned dma_bus(unsigned addr, unsigned rw, unsigned data)
{
    if (addr == 0xc037) {
        if (rw) return d.bank;
        if (d.next_bank) ++changes;
        d.bank = data;
    }
    d.addr = addr;
    d.data = data;
    d.rw = rw;
    d.phi = 1;
    d.addr_en = 1;
    clock_edge();
    d.addr_en = 0;
    d.serve_en = 1;
    clock_edge();
    d.serve_en = 0;
    clock_edge();
    unsigned response = d.response;
    for (int i = 0; i < 3; ++i) clock_edge();
    d.data_en = 1;
    d.tick = 1;
    clock_edge();
    d.data_en = 0;
    d.tick = 0;
    clock_edge();
    d.phi = 0;
    clock_edge();
    for (int i = 0; i < 5; ++i) clock_edge();
    if (addr == 0xcff5 && rw && (response & 0x80)) transfer();
    return response;
}

extern "C" void dma_inject(int at) { fail_at = at; }

extern "C" void dma_check(unsigned done, unsigned failed, unsigned banks)
{
    assert(transfers == done && retries == failed);
    assert(changes == (d.fast ? 0 : banks));
    assert(!dma_count() && !d.busy);
}
