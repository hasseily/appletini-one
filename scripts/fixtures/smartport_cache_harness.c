/* Model FatFs calls and addressable DDR, then run the service's own C code. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FILE_SYSTEM_INTERFACE_SD
#define FF_DEFINED 5380
#define FF_MIN_SS 512
#define FF_FS_TINY 0
#define FF_FS_NORTC 0
#define FR_OK 0
#define FR_DISK_ERR 1
#define CTRL_SYNC 0
#define RES_OK 0
typedef unsigned UINT;
typedef int FRESULT;
typedef uint32_t DWORD;
typedef uint32_t FSIZE_t;
typedef struct { uint8_t pdrv; uint16_t csize; } FATFS;
typedef struct {
    struct { FATFS *fs; } obj;
    FSIZE_t size, pos;
    uint8_t *bytes;
} FIL;
#define f_tell(f) ((f)->pos)
#define f_size(f) ((f)->size)

static unsigned seeks, reads, writes, syncs, barriers;
static DWORD stamp;
static FATFS fs = { 3, 64 };
enum fault { NONE, SEEK_ERROR, CLIPPED_SEEK, READ_ERROR, SHORT_READ,
             WRITE_ERROR, SHORT_WRITE, SYNC_ERROR, BARRIER_ERROR };
static enum fault fault;

static FRESULT f_lseek(FIL *file, FSIZE_t offset)
{
    seeks++;
    assert(offset <= file->size);
    if (fault == SEEK_ERROR) return FR_DISK_ERR;
    if (fault != CLIPPED_SEEK) file->pos = offset;
    return FR_OK;
}

static FRESULT f_read(FIL *file, void *dst, UINT size, UINT *done)
{
    reads++;
    assert(file->pos + size <= file->size);
    *done = (fault == SHORT_READ || fault == READ_ERROR) ? size - 1 : size;
    memcpy(dst, file->bytes + file->pos, *done);
    file->pos += *done;
    return fault == READ_ERROR ? FR_DISK_ERR : FR_OK;
}

static FRESULT f_write(FIL *file, const void *src, UINT size, UINT *done)
{
    writes++;
    assert(file->pos + size <= file->size);
    *done = (fault == SHORT_WRITE || fault == WRITE_ERROR) ? size / 2 : size;
    memcpy(file->bytes + file->pos, src, *done);
    file->pos += *done;
    return fault == WRITE_ERROR ? FR_DISK_ERR : FR_OK;
}

static FRESULT f_sync(FIL *file)
{
    assert(file->obj.fs == &fs);
    syncs++;
    return fault == SYNC_ERROR ? FR_DISK_ERR : FR_OK;
}

#if FF_MAX_SS == 512
static DWORD get_fattime(void) { return stamp; }

static int disk_ioctl(uint8_t drive, unsigned op, void *ptr)
{
    assert(drive == fs.pdrv && op == CTRL_SYNC && !ptr);
    barriers++;
    return fault == BARRIER_ERROR ? 1 : RES_OK;
}
#endif

static uint8_t *cache_ptr_from_addr(uint32_t);
#define TEST_RAM32
#define SD_SP_FIRST 2U
#define sd_image_busy(pos,file) 0
static uintptr_t cleaned, clean_size;
static int ordered;
#define Xil_DCacheFlushRange(base, count) (cleaned = (base), clean_size = (count))
#define dsb() (ordered = clean_size != 0)
#define FR_DENIED 7
#define FR_WRITE_PROTECTED 10
#define FA_READ 1
#define FA_WRITE 2
static uint8_t g_ramdisk_state, g_ramdisk_formatted, want_ram;
#define FR_LOCKED 16
static int sd_volume_local(void) { return 1; }
static uint32_t g_uart_base;
static uint8_t appletini_config_sp_ramdisk(void) { return want_ram; }
static void smartport_devices_ensure_defaults(void) {}
static void uart_puts(uint32_t port, const char *text) { (void)port; (void)text; }
static int ensure_sd_mounted(void) { return -1; }
#define f_open(...) FR_DISK_ERR
#define f_close(...) FR_OK
#define f_mount(...) FR_OK
#include "smartport_cache_under_test.h"

#define BLOCKS 1024U
#define IMAGE_BLOCKS 2048U
static uint8_t disk[2][IMAGE_BLOCKS * SP_BLOCK_SIZE + 64];
static uint8_t cache[SP_CACHE_BLOCK_COUNT * SP_BLOCK_SIZE];
static uint8_t ram[(SP_RAMDISK_USED_BLOCKS + 1) * SP_BLOCK_SIZE];
static uint8_t payload[SP_BLOCK_SIZE];

static uint8_t *cache_ptr_from_addr(uint32_t addr)
{
    if (addr >= SP_CACHE_DDR_BASE) {
        assert(addr - SP_CACHE_DDR_BASE <= sizeof(cache) - SP_BLOCK_SIZE);
        return cache + (addr - SP_CACHE_DDR_BASE);
    }
    assert(addr - SP_RAMDISK_BASE <= sizeof(ram) - SP_BLOCK_SIZE);
    return ram + (addr - SP_RAMDISK_BASE);
}

static sp_device_t *setup(unsigned base)
{
    fault = NONE;
    seeks = reads = writes = syncs = barriers = g_sp_crclog_idx = 0;
    memset(g_sp_crclog, 0, sizeof(g_sp_crclog));
    g_fill_count = g_fill_blocks = g_write_error_count = 0;
    g_cache_hit_count = g_cache_miss_count = 0;
    g_prefetch_fills = g_prefetch_errors = 0;
    machine_mode = CARD_MACHINE_MODE_IIE;
    status_word = SP_ST_READY | (512U << 16);
    g_write_sync_count = g_write_data_sync_count = 0;
    sp_cache_invalidate_device(SMARTPORT_SERVICE_ALL_DEVICES);
    for (unsigned d = 0; d < 2; ++d) {
        g_devices[d] = (sp_device_t){
            .image_open = 1, .image_blocks = BLOCKS, .image_data_offset = base,
            .image_file = { { &fs }, BLOCKS * SP_BLOCK_SIZE + base, 0, disk[d] }
        };
        for (unsigned i = 0; i < sizeof(disk[d]); ++i) {
            disk[d][i] = (uint8_t)((i / SP_BLOCK_SIZE) ^ (i >> 17) ^ (i * 31) ^ d);
        }
    }
    memset(payload, 0xA5, sizeof(payload));
    return &g_devices[0];
}

static uint32_t check_read(sp_device_t *dev, unsigned block, unsigned vtw)
{
    uint32_t addr, next;
    assert(sp_read_command_block(dev, block, vtw, &addr, &next) == 0);
    assert(!memcmp(cache_ptr_from_addr(addr), dev->image_file.bytes +
                   dev->image_data_offset + block * SP_BLOCK_SIZE, SP_BLOCK_SIZE));
    return next;
}

static void test_ram32(void)
{
    const unsigned block = SP_RAMDISK_USED_BLOCKS;
    uint8_t *dir = ram + 2 * SP_BLOCK_SIZE + 4;
    uint8_t *bitmap = ram + SP_RAMDISK_BITMAP_BLOCK * SP_BLOCK_SIZE;
    uint32_t address;
    want_ram = 1;
    assert(!smartport_service_reset_media(SMARTPORT_SERVICE_ALL_DEVICES));
    assert(g_devices[0].is_ram && dir[0] == 0xf5);
    dir[0x21] = 1;
    dir[0x27] = 0x11;
    dir[0x28] = 'A';
    dir[0x27 + 0x11] = block;
    sp_ramdisk_bitmap_mark_used(bitmap, block);
    memset(payload, 0x5a, sizeof(payload));
    assert(!sp_write_block_to_image(&g_devices[0], block, payload));
    assert(!smartport_service_set_image_path(1, ""));
    assert(!smartport_service_reset_media(1));
    assert(!smartport_service_reset_media(SMARTPORT_SERVICE_ALL_DEVICES));
    assert(g_devices[0].is_ram && g_devices[0].image_open);
    assert(!smartport_service_set_image_path(1, "0:/one.po"));
    assert(!g_devices[0].is_ram && g_devices[1].is_ram);
    for (unsigned i = 2; i < SP_MAX_DEVICES; ++i)
        strcpy(g_devices[i].image_path, "missing");
    assert(smartport_service_set_image_path(2, "0:/two.po") == SMARTPORT_SERVICE_ERR_NO_UNIT);
    assert(smartport_service_reset_media(SMARTPORT_SERVICE_ALL_DEVICES) != 0);
    assert(g_devices[1].is_ram);
    want_ram = 0;
    sp_ramdisk_refresh(0);
    assert(!g_devices[1].image_open);
    want_ram = 1;
    sp_ramdisk_refresh(0);
    assert(dir[0x21] == 1 && dir[0x28] == 'A' && !(bitmap[block / 8] & (0x80 >> (block % 8))));
    assert(!sp_cache_get_block(&g_devices[1], dir[0x27 + 0x11], 0, 0, &address));
    assert(!memcmp(cache_ptr_from_addr(address), payload, sizeof(payload)));
    sp_prepare_dma_source(SP_CACHE_DDR_BASE, 512);
    assert(!clean_size && !ordered);
    sp_prepare_dma_source(address + 8, 496);
    assert(ordered && cleaned == address && clean_size == 512);
}

static void test_2mg_layout(void)
{
    sp_device_t *dev = setup(64);
    uint8_t header[64] = { '2', 'I', 'M', 'G', [8] = 64, [12] = 1,
                           [20] = 1, [29] = 2 };
    uint32_t size;
    uint8_t locked;

    for (unsigned offset = 0; offset <= 64; offset += offset ? 1 : 63) {
        header[24] = offset;
        memcpy(disk[0], header, sizeof(header));
        int rc = image_parse_layout(dev, dev->image_file.size,
                                    &dev->image_data_offset, &size, &locked);
        assert((rc == 0) == (offset == 64));
    }
    assert(size == 512 && !locked);
    assert(sp_write_block_to_image(dev, 0, payload) == 0);
    assert(!memcmp(header, disk[0], sizeof(header)));
    assert(!memcmp(disk[0] + 64, payload, sizeof(payload)));
    disk[0][8] = 65;
    assert(image_parse_layout(dev, dev->image_file.size,
                              &dev->image_data_offset, &size, &locked) != 0);
}

static void test_reads(void)
{
    for (unsigned vtw = 0; vtw < 2; ++vtw) {
        sp_device_t *dev = setup(0);
        for (unsigned i = 0; i < BLOCKS; ++i) check_read(dev, i, vtw);
        assert(seeks == 0 && g_fill_blocks == BLOCKS);
        assert(reads == g_fill_count && reads == (vtw ? 128 : 129));
    }

    sp_device_t *dev = setup(64);
    check_read(dev, 41, 0);
    check_read(dev, 100, 0);
    assert(reads == 2 && g_fill_blocks == 2);
    check_read(&g_devices[1], 31, 0);
    check_read(dev, 101, 0);
    assert(reads == 4 && g_fill_blocks == 11);
    check_read(dev, 100, 0);
    assert(reads == 4);
    sp_cache_invalidate_device(0);
    check_read(&g_devices[1], 31, 0); /* hit past a vacant slot */
    assert(reads == 4 && !dev->next_read_block);
    check_read(dev, BLOCKS - 2, 1);
    assert(g_fill_blocks == 13);
    check_read(dev, BLOCKS - 1, 0);
    assert(reads == 5);

    dev = setup(0);
    check_read(dev, 22, 0);
    check_read(dev, 20, 1); /* replace overlapping copies of block 22 */
    assert(sp_write_block_to_image(dev, 22, payload) == 0);
    unsigned copies = 0;
    for (unsigned i = 0; i < SP_CACHE_BLOCK_COUNT; ++i) {
        if (g_cache[i].valid && g_cache[i].block_num == 22) copies++;
    }
    assert(copies == 1);
    check_read(dev, 22, 0);
    assert(reads == 2);
    for (enum fault f = SEEK_ERROR; f <= SHORT_READ; ++f) {
        uint32_t addr, next;
        dev = setup(0);
        fault = f;
        assert(sp_read_command_block(dev, 55, 1, &addr, &next) != 0);
        assert(!g_fill_count && !dev->next_read_block && !next);
        fault = NONE;
        check_read(dev, 56, 0);
        assert(g_fill_blocks == 1);
    }
}

/* ProDOS 8 trace for a 512 KiB tree file in sixteen 32 KiB reads.
 * OPEN reads the first data block. READ revisits the master index at
 * each 256-block boundary, including EOF. Leave the reply in the FIFO. */
static void test_prodos_file(void)
{
    const unsigned open_blocks[] = {2, 46, 47, 51};
    for (unsigned enable = 0; enable <= 1; ++enable) {
        sp_device_t *dev = setup(0);
        dev->image_blocks = IMAGE_BLOCKS;
        dev->image_file.size = IMAGE_BLOCKS * SP_BLOCK_SIZE;
        for (unsigned i = 0; i < sizeof(open_blocks) / sizeof(*open_blocks); ++i) {
            check_read(dev, open_blocks[i], 0);
        }
        reads = seeks = g_fill_blocks = g_cache_hit_count = g_cache_miss_count = 0;
        for (unsigned i = 1; i <= 1024; ++i) {
            if (i % 256 == 0) {
                assert(!check_read(dev, 46, 0));
                if (i == 1024) break;
                assert(!check_read(dev, 47 + i / 256, 0));
            }
            uint32_t next = check_read(dev, 51 + i, 0);
            if (enable && next) sp_prefetch_next(dev, next);
        }
        /* Only fixed 512-byte sectors clip reads at cluster boundaries.
         * In either mode, prefetch must not add any transfers or seeks. */
        const unsigned fills = FF_MAX_SS == 512 ? 136U : 135U;
        assert(reads == fills && seeks == 10 && g_fill_blocks == (FF_MAX_SS == 512 ? 1032U : 1031U));
        assert(g_cache_hit_count + g_cache_miss_count == 1030);
        assert(g_prefetch_fills == (enable ? fills - 10U : 0U));
        assert(g_cache_miss_count + g_prefetch_fills == reads);
        assert(!g_prefetch_errors && !writes && !syncs);
        printf("ProDOS file: %u demand fills, %u after READY, %u seeks\n",
               g_cache_miss_count, g_prefetch_fills, seeks);
    }
}

static void test_prefetch(void)
{
    sp_device_t *dev = setup(0);
    unsigned demand = 0;
    for (unsigned i = 0; i < BLOCKS; ++i) {
        unsigned before = reads;
        uint32_t next = check_read(dev, i, 0);
        demand += reads - before;
        assert(next == (i ? i + 1 : 0));
        if (next) sp_prefetch_next(dev, next);
    }
    assert(demand == 2 && g_prefetch_fills == 127 && !g_prefetch_errors);
    assert(reads == 129 && !seeks && g_fill_blocks == BLOCKS);
    assert(g_cache_miss_count == demand && g_cache_hit_count == BLOCKS - demand);
    printf("native stream: %u demand fills, %u after READY, %u blocks\n",
           demand, g_prefetch_fills, g_fill_blocks);

    dev = setup(0);
    assert(!check_read(dev, 8, 0));
    assert(!check_read(dev, 50, 0));
    assert(!check_read(dev, 51, 1));
    assert(!check_read(dev, 0, 0));
    for (unsigned i = 1; i <= 8; ++i) check_read(dev, i, 0);
    unsigned before = reads;
    /* A reset, drained reply, new input, other host or vTW rules out a fill. */
    const uint32_t ready = SP_ST_READY | (512U << 16);
    const uint32_t skip[] = {0, SP_ST_READY, ready | 1, ready | SP_ST_EXEC_PENDING,
                            ready | SP_ST_EXEC_VTW};
    for (unsigned i = 0; i < sizeof(skip) / sizeof(*skip); ++i) {
        status_word = skip[i];
        sp_prefetch_next(dev, 9);
    }
    status_word = ready;
    machine_mode = 3;
    sp_prefetch_next(dev, 9);
    assert(reads == before);
    machine_mode = CARD_MACHINE_MODE_IIE;
    sp_prefetch_next(dev, 9);
    assert(reads == before + 1 && g_prefetch_fills == 1);
    assert(sp_write_block_to_image(dev, 10, payload) == 0);
    check_read(dev, 10, 0);
    assert(reads == before + 1);
    sp_cache_invalidate_device(0);
    disk[0][10 * SP_BLOCK_SIZE] ^= 1;
    sp_prefetch_next(dev, 11);
    assert(!check_read(dev, 10, 0) && reads == before + 2);

    for (enum fault f = READ_ERROR; f <= SHORT_READ; ++f) {
        dev = setup(0);
        for (unsigned i = 0; i <= 8; ++i) check_read(dev, i, 0);
        fault = f;
        sp_prefetch_next(dev, 9);
        assert(g_prefetch_errors == 1 && !g_prefetch_fills && reads == 3);
        assert(f_tell(&dev->image_file) == 9 * SP_BLOCK_SIZE);
        fault = NONE;
        check_read(dev, 9, 0);
        assert(reads == 4 && !seeks);
    }
    dev = setup(64);
    for (unsigned i = 0; i <= 8; ++i) check_read(dev, i, 0);
    sp_prefetch_next(dev, 9);
    assert(!g_prefetch_fills && reads == 2);
    dev = setup(0);
    dev->is_ram = 1;
    uint32_t addr, next;
    for (unsigned i = 0; i < 4; ++i) {
        assert(sp_read_command_block(dev, i, 0, &addr, &next) == 0 && !next);
    }
    assert(!reads);
}

static void test_writes(void)
{
    sp_device_t *dev = setup(0);
    for (unsigned i = 0; i < BLOCKS; ++i) {
        payload[0] = (uint8_t)i;
        assert(sp_write_block_to_image(dev, i, payload) == 0);
        assert(!memcmp(disk[0] + i * SP_BLOCK_SIZE, payload, SP_BLOCK_SIZE));
        assert(syncs + barriers == i + 1);
        check_read(dev, i, 0);
    }
    assert(!reads && !seeks && g_sp_crclog_idx == BLOCKS && writes == BLOCKS);
    assert(g_write_sync_count == syncs && g_write_data_sync_count == barriers);
    assert(syncs == (FF_MAX_SS == 512 ? 16U : BLOCKS));
    printf("FF_MAX_SS=%d: 1024 blocks, read calls native=129 vTW=128, "
           "overwrite reads=%u full syncs=%u data syncs=%u\n", FF_MAX_SS, reads, syncs, barriers);
    stamp++;
    unsigned before = syncs;
    assert(sp_write_block_to_image(dev, 0, payload) == 0 && syncs == before + 1);
    sp_cache_invalidate_device(0);
    assert(sp_write_block_to_image(dev, 1, payload) == 0 && syncs == before + 2);

    dev = setup(64);
    uint8_t header[64];
    memcpy(header, disk[0], sizeof(header));
    assert(sp_write_block_to_image(dev, 0, payload) == 0);
    assert(sp_write_block_to_image(dev, 1, payload) == 0);
    assert(!memcmp(disk[0], header, sizeof(header)));
    assert(syncs == 2 && !barriers && !reads && seeks == 1);
    sp_cache_invalidate_device(0);
    check_read(dev, 0, 0);
    check_read(dev, 1, 0);
    dev->read_only = 1;
    assert(sp_write_block_to_image(dev, 1, payload) != 0);
    dev->read_only = 0;
    assert(sp_write_block_to_image(dev, BLOCKS, payload) != 0);
    dev->image_file.size--;
    assert(sp_write_block_to_image(dev, BLOCKS - 1, payload) != 0);
    assert(writes == 2);
    dev = setup(0);
    dev->is_ram = 1;
    dev->image_blocks = 4;
    assert(sp_write_block_to_image(dev, 3, payload) == 0);
    assert(!memcmp(ram + 3 * SP_BLOCK_SIZE, payload, SP_BLOCK_SIZE));
    assert(!writes && !reads && !syncs && !barriers);
}

static void test_failures(void)
{
    const enum fault faults[] = { SEEK_ERROR, CLIPPED_SEEK, WRITE_ERROR,
                                 SHORT_WRITE, SYNC_ERROR,
#if SP_DIRECT_SECTOR_SYNC
                                 BARRIER_ERROR,
#endif
    };
    for (unsigned i = 0; i < sizeof(faults) / sizeof(*faults); ++i) {
        sp_device_t *dev = setup(0);
        if (faults[i] == BARRIER_ERROR) {
            assert(sp_write_block_to_image(dev, 1, payload) == 0);
        }
        check_read(dev, 8, 0);
        check_read(&g_devices[1], 8, 0);
        unsigned prior = g_sp_crclog_idx;
        fault = faults[i];
        assert(sp_write_block_to_image(dev, 8, payload) != 0);
        assert(g_sp_crclog_idx == prior && g_write_error_count == 1 && !dev->writes_since_sync);
        fault = NONE;
        check_read(&g_devices[1], 8, 0);
        assert(reads == 2);
        check_read(dev, 8, 0);
        assert(reads == 3); /* uncertain media forces a fresh read */
        unsigned before = syncs;
        assert(sp_write_block_to_image(dev, 8, payload) == 0 && syncs == before + 1);
    }
}

static void test_verify_swap(void)
{
    sp_device_t *dev = setup(64);
    sp_crclog_add(0, 0, disk[0] + 64);
    sp_crclog_add(0, 100, disk[0] + 64 + 100 * SP_BLOCK_SIZE);
    sp_crclog_add(1, 0, disk[1] + 64);
    close_device(dev);
    uint8_t replacement[64 + 2 * SP_BLOCK_SIZE] = {0};
    dev->image_file = (FIL){ { &fs }, sizeof(replacement), 0, replacement };
    dev->image_open = 1;
    dev->image_blocks = 1; /* Trailing 2MG data is outside the image. */
    disk[1][64] ^= 1;
    assert(smartport_service_verify_crclog(0) == 1 && reads == 1);
    assert(!dev->image_file.pos && dev->image_file.size == sizeof(replacement));
    assert(!writes && !memcmp(replacement, (uint8_t[sizeof(replacement)]){0}, sizeof(replacement)));

    close_device(&g_devices[1]);
    sp_crclog_add(0, 1, replacement + 64);
    assert(smartport_service_verify_crclog(0) == -1 && reads == 1);
    dev->image_blocks = 2;
    dev->image_file.size--;
    assert(smartport_service_verify_crclog(0) == -1 && !dev->image_file.pos && reads == 1);
}

int main(void)
{
    test_verify_swap();
    test_ram32();
    test_2mg_layout();
    test_reads();
    test_prefetch();
    test_prodos_file();
    test_writes();
    test_failures();
    return 0;
}
