/* Headless KEGS adapter. Only the slot bus, FIFO registers and image
 * storage live here. The guest executes the same ROM bytes as the FPGA. */
#include "defc.h"
#include "smartport_host.h"

extern int g_audio_enable, g_limit_speed;
extern word32 g_vbl_count;
extern byte *g_slow_memory_ptr, *g_memory_ptr;
extern Engine_reg engine;

static FILE *disk, *trace;
static uint8_t rom[0x900];
static uint32_t popped;
static int selected;
#ifdef SP_DMA_RTL
void dma_init(const char *);
unsigned dma_bus(unsigned, unsigned, unsigned);
unsigned dma_count(void);
unsigned dma_drain(unsigned char *);
void dma_reply(const unsigned char *, unsigned);
void dma_inject(int);
void dma_check(unsigned, unsigned, unsigned);
#endif

static int host_read(uint32_t block, uint8_t *buffer)
{
    CHECK(!fseek(disk, (long)block * SP_BLOCK_SIZE, SEEK_SET));
    CHECK(fread(buffer, 1, SP_BLOCK_SIZE, disk) == SP_BLOCK_SIZE);
    return 0;
}

static int host_write(uint32_t block, const uint8_t *buffer)
{
    CHECK(!fseek(disk, (long)block * SP_BLOCK_SIZE, SEEK_SET));
    CHECK(fwrite(buffer, 1, SP_BLOCK_SIZE, disk) == SP_BLOCK_SIZE);
    return 0;
}

/* Return -1 for accesses that KEGS should handle normally. */
int slot_read(unsigned loc)
{
#ifdef SP_DMA_RTL
    if (loc == 0xc037) return dma_bus(loc, 1, 0);
#endif
    if (loc == 0xcfff) selected = 0;
    if (loc >= 0xc700 && loc < 0xc800) selected = 1;
    if (!selected || loc < 0xc700) return -1;
    if (loc < 0xcff0) return rom[loc - 0xc700];
#ifdef SP_DMA_RTL
    if (loc <= 0xcff5) return dma_bus(loc, 1, 0);
#else
    if (loc == 0xcff1) return popped < g_response_len ? 0x80 : 0;
    if (loc == 0xcff0) {
        CHECK(popped < g_response_len);
        return g_response[popped];
    }
#endif
    return -1;
}

void slot_write(unsigned loc, unsigned value)
{
    if (loc == 0xcfff) selected = 0;
#ifdef SP_DMA_RTL
    if (loc == 0xc037 || (selected && loc >= 0xcff0 && loc <= 0xcff5))
        dma_bus(loc, 0, value);
    if (selected && loc == 0xcff1) {
        request_length = dma_drain(g_cmd_buf);
#else
    if (!selected) return;
    if (loc == 0xcff0) {
        CHECK(request_length < sizeof(g_cmd_buf));
        g_cmd_buf[request_length++] = value;
    } else if (loc == 0xcff2) {
        CHECK(popped < g_response_len);
        ++popped;
    } else if (loc == 0xcff1) {
        CHECK(popped == g_response_len && request_length > 0);
#endif
        family = value;
        execute_command();
        CHECK(ready == (SP_CTL_SET_READY | SP_CTL_ACK_EXEC | SP_CTL_CLR_IN));
        CHECK(!g_response_overflow && g_response_len);
        fprintf(trace, "%u %02x ", g_vbl_count, family);
        /* Log only the header, never disk contents. */
        unsigned header = request_length > SP_BLOCK_SIZE ? request_length - SP_BLOCK_SIZE : request_length;
        for (unsigned i = 0; i < header; ++i) fprintf(trace, "%02x", g_cmd_buf[i]);
        fprintf(trace, " %02x %u\n", g_response[0], g_response_len);
#ifdef SP_DMA_RTL
        dma_reply(g_response, g_response_len);
        request_length = 0;
#else
        popped = request_length = 0;
#endif
    }
}

/* Run separately from the OS boot. The inline pointer, the list and the
 * buffer all cross boundaries. Loop at the return PC to inspect registers. */
static void call_at(unsigned cmd, unsigned count, unsigned arg, unsigned status, unsigned address)
{
    const byte code[] = {0x20, 0x0d, 0xc7, cmd, 0xfd, 0xff, 2, 0, 0x80, 0xfe};
    const byte list[] = {count, 1, address, address >> 8, address >> 16, 0,
                         arg, arg >> 8, arg >> 16, arg >> 24};
    const byte saved[] = {0x42, 0x43, 0x44, 0x45, 0x46, 0x47};
    memcpy(g_memory_ptr + 0x06fb, code, sizeof(code));
    memcpy(g_memory_ptr + 0x02fffd, list, sizeof(list));
    memcpy(g_memory_ptr + 0x42, saved, sizeof(saved));
    engine.kpc = 0x06fb;
    engine.stack = 0x01ef;
    for (int i = 0; i < 8 && engine.kpc != 0x0703; ++i) CHECK(!run_16ms());
    CHECK(engine.kpc == 0x0703 && engine.stack == 0x01ef);
    CHECK((engine.acc & 255) == status && (engine.psr & 1) == !!status);
    CHECK((engine.psr & 0x134) == 0x134 && !engine.dbank && !engine.direct);
    CHECK(!memcmp(g_memory_ptr + 0x42, saved, sizeof(saved)));
#ifdef SP_DMA_RTL
    CHECK(!dma_count() && slot_read(0xc037) == 0x12);
#else
    CHECK(!request_length && popped == g_response_len);
#endif
}

static void call(unsigned cmd, unsigned count, unsigned arg, unsigned status)
{
    call_at(cmd, count, arg, status, 0x04fff7);
}

static void probe(void)
{
    set_memory_c(0xc02d, 0x80, 1);
    set_memory_c(0xc006, 0, 1);
    set_memory_c(0xc037, 0x12, 1);
    byte *buf = g_memory_ptr + 0x04fff7;
    memset(buf - 1, 0x55, 514);
    call(0x43, 3, 0, 1);
    call(0x41, 2, 0, 4);
    CHECK(ftell(trace) == 0);
    call(0x41, 3, 0x01000000, 0x27);
    for (int i = 0; i < 512; ++i) CHECK(buf[i] == 0x55);
    call(0x40, 3, 3, 0);
    CHECK(engine.xreg == 26 && !engine.yreg && buf[23] == 0xa0 && buf[26] == 0x55);
    for (int i = 0; i < 512; ++i) buf[i] = (byte)(i * 73 + (i >> 8));
    call(0x42, 3, 37, 0);
    memset(buf, 0, 512);
    call(0x41, 3, 37, 0);
    CHECK(!engine.xreg && engine.yreg == 2);
    CHECK(buf[-1] == 0x55 && buf[512] == 0x55);
    for (int i = 0; i < 512; ++i) CHECK(buf[i] == (byte)(i * 73 + (i >> 8)));
#ifdef SP_DMA_RTL
    dma_check(2, 0, 2);
    for (int i = 0; i < 512; ++i) buf[i] ^= 0xab;
    dma_inject(91);
    call(0x42, 3, 37, 0);
    memset(buf, 0, 512);
    dma_inject(91);
    call(0x41, 3, 37, 0);
    dma_check(2, 2, 4);
    for (int i = 0; i < 512; ++i) CHECK(buf[i] == (byte)((i * 73 + (i >> 8)) ^ 0xab));
    // Test the last safe block and the first overlap with the vTW helper.
    // KEGS models the guest's view of aux RAM. XSim checks the native loop.
    int guest = strcmp(getenv("SP_MODE"), "native") != 0;
    unsigned done = 2, retries = 2;
    for (int pass = 0; pass < 3; ++pass) {
        unsigned addr = pass == 0 ? 0x01bde0 : pass == 1 ? 0x01bde1 : 0x010bee;
        byte *aux = g_memory_ptr + addr;
        memset(aux - 1, 0x55, 514);
        memset(aux - 0x10000, 0x77, 512);
        for (int i = 0; i < 512; ++i) aux[i] = (byte)(i * 39 + pass);
        if (pass == 2) dma_inject(91);
        call_at(0x42, 3, 37, 0, addr);
        memset(aux, 0, 512);
        if (pass == 2) dma_inject(91);
        call_at(0x41, 3, 37, 0, addr);
        CHECK(aux[-1] == 0x55 && aux[512] == 0x55);
        for (int i = 0; i < 512; ++i) {
            CHECK(aux[i] == (byte)(i * 39 + pass));
            CHECK(aux[i - 0x10000] == 0x77);
        }
        if ((guest && pass == 1) || pass == 2) retries += 2;
        else done += 2;
        dma_check(done, retries, 4);
    }
#endif
    puts("PASS extended ROM calls across banks, errors, stack, zero page and return counts");
}

int main(int argc, char **argv)
{
    FILE *card = fopen("slot.bin", "rb");
    CHECK(card && fread(rom, 1, sizeof(rom), card) == sizeof(rom));
    fclose(card);
    int testing = argc == 2 && !strcmp(argv[1], "probe");
    trace = testing ? tmpfile() : fopen("trace.txt", "w");
    disk = testing ? tmpfile() : fopen("disk.po", "rb+");
    CHECK(trace && disk && !fseek(disk, 0, SEEK_END));
    g_devices[0].image_open = 1;
    g_devices[0].image_blocks = testing ? 38 : ftell(disk) / SP_BLOCK_SIZE;
    CHECK(!parse_argv(testing ? 1 : argc, argv, 1));
    g_audio_enable = 0;
    CHECK(!kegs_init(32, 1600, 1000, 0));
#ifdef SP_DMA_RTL
    dma_init(getenv("SP_MODE"));
#endif
    g_limit_speed = 3;
    if (testing) {
        probe();
        return 0;
    }
    for (int frame = 0; frame < 2400; ++frame) {
        CHECK(!run_16ms());
        if ((frame + 1) % 120 == 0) {
            printf("frame %d PC %06x\n", frame + 1, engine.kpc);
            fflush(trace);
            FILE *screen = fopen("screen.bin", "wb");
            CHECK(screen && fwrite(g_slow_memory_ptr + 0x12000, 1, 32768, screen) == 32768);
            fclose(screen);
        }
    }
#ifdef SP_DMA_RTL
    CHECK(!dma_count());
#else
    CHECK(!request_length && popped == g_response_len);
#endif
    fclose(trace);
    fclose(disk);
    return 0;
}
