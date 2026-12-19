#include "fatfs_ram_disk.h"

static uint8_t *cache_ptr_from_addr(uint32_t);
#define sp_crclog_add2(...) ((void)0)
#include "../../ps_sources/frontend/sd_volume.c"
#include "smartport_cache_under_test.h"
const char *disk2_open_path(unsigned drive) { (void)drive; return NULL; }
const FIL *smartport_open_image(unsigned index, const char **path)
{
    *path = g_devices[index].image_path;
    return g_devices[index].image_open ? &g_devices[index].image_file : NULL;
}

static uint8_t *cache_ptr_from_addr(uint32_t addr)
{
    static BYTE cache[SP_BLOCK_SIZE * SP_CACHE_BLOCK_COUNT];
    assert(addr - SP_CACHE_DDR_BASE <= sizeof(cache) - SP_BLOCK_SIZE);
    return cache + (addr - SP_CACHE_DDR_BASE);
}

static void test_remount(BYTE format, unsigned base)
{
    static FATFS fs;
    static BYTE work[4096], expected[512 * 130 + 64], actual[sizeof(expected)];
    MKFS_PARM opts = { .fmt = format | FM_SFD, .au_size = 4096 };
    const char *name = "0:/TEST.HDV";
    const UINT size = 512 * 130 + base;
    sp_device_t *dev = &g_devices[0];
    FIL *file = &dev->image_file;
    FILINFO stat;
    UINT n;
    sp_cache_invalidate_device(SMARTPORT_SERVICE_ALL_DEVICES);
    *dev = (sp_device_t){ .image_open = 1, .image_blocks = 130, .image_data_offset = base };
    assert(f_mkfs("0:", &opts, work, sizeof(work)) == FR_OK);
    sd_volume_resume();
    assert(sd_volume_mount() == FR_OK);
    assert(f_open(file, name, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
    memset(expected, 0x6C, size);
    assert(f_write(file, expected, size, &n) == FR_OK && n == size);
    assert(f_close(file) == FR_OK);
    assert(f_open(file, name, FA_READ | FA_WRITE) == FR_OK);
    /* Keep a download and an image open across a missing thumbnail.
     * Either write below fails if another service re-registers the volume. */
    FIL download, thumb;
    assert(f_open(&download, "0:/DL.PART", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
    assert(sd_volume_mount() == FR_OK);
    assert(f_open(&thumb, "0:/THUMB.PNG", FA_READ) == FR_NO_FILE);
    assert(sd_volume_mount() == FR_OK);
    assert(f_write(&download, work, 1, &n) == FR_OK && n == 1);
    assert(f_close(&download) == FR_OK);
    /* Reference sequence for a dev24 cold overwrite, one block per call. */
    syncs = written = read_sectors = 0;
    for (unsigned i = 0; i < 130; ++i) {
        UINT offset = base + i * 512;
        assert(f_lseek(file, offset) == FR_OK);
        assert(f_read(file, work, 512, &n) == FR_OK && n == 512);
        assert(f_lseek(file, offset) == FR_OK);
        assert(f_write(file, work, 512, &n) == FR_OK && n == 512);
        assert(f_sync(file) == FR_OK);
    }
    assert(syncs == 130);
    const unsigned old_writes = written, old_reads = read_sectors;
    assert(f_close(file) == FR_OK);
    assert(f_open(file, name, FA_READ | FA_WRITE) == FR_OK);
    syncs = written = read_sectors = g_write_sync_count = g_write_data_sync_count = 0;
    stamp++;
    for (unsigned i = 0; i < 130; ++i) {
        BYTE *buf = expected + base + i * 512;
        memset(buf, (int)i, 512);
        if (i == 83) stamp++;
        assert(sp_write_block_to_image(dev, i, buf) == 0);
        assert(syncs == i + 1);
    }
    assert(g_write_sync_count == (base ? 130U : 3U));
    assert(g_write_data_sync_count == (base ? 0U : 127U));
    assert(written <= old_writes && read_sectors <= old_reads);
    if (!base) {
        assert(old_writes == 260 && written == 133);
    }
    printf("xilffs %s offset=%u: 130 overwrites, sectors written=%u->%u read=%u->%u CTRL_SYNC=%u\n",
           format == FM_EXFAT ? "exFAT" : "FAT", base,
           old_writes, written, old_reads, read_sectors, syncs);

    /* Lose FIL and all caches with no f_sync or f_close from the caller. */
    sd_volume_suspend();
    assert(sd_volume_mount() == FR_LOCKED);
    memset(&fs, 0, sizeof(fs));
    memset(file, 0, sizeof(*file));
    sp_cache_invalidate_device(0);
    assert(f_mount(&fs, "0:", 1) == FR_OK);
    assert(f_stat(name, &stat) == FR_OK && stat.fsize == size);
    assert(stat.ftime == (WORD)stamp && stat.fdate == (WORD)(stamp >> 16));
    assert(f_open(file, name, FA_READ) == FR_OK);
    assert(f_read(file, actual, size, &n) == FR_OK && n == size);
    assert(!memcmp(actual, expected, size));
    assert(f_lseek(file, 0) == FR_OK);
    read_calls = read_sectors = 0;
    g_prefetch_fills = g_prefetch_errors = g_cache_miss_count = 0;
    for (unsigned i = 0; i < 130; ++i) {
        uint32_t addr, next;
        assert(sp_read_command_block(dev, i, 0, &addr, &next) == 0);
        assert(!memcmp(cache_ptr_from_addr(addr), expected + base + i * 512, 512));
        if (next) sp_prefetch_next(dev, next);
    }
    printf("  native readback: %u disk_read calls for %u sectors, %u fills after READY\n",
           read_calls, read_sectors, g_prefetch_fills);
    if (!base) {
        assert(read_calls == 18 && read_sectors == 130);
        assert(g_cache_miss_count == 2 && g_prefetch_fills == 16);
        sp_cache_invalidate_device(0);
        uint32_t addr, next;
        for (unsigned i = 0; i < 8; ++i) {
            assert(sp_read_command_block(dev, i, 0, &addr, &next) == 0);
        }
        /* xilffs normally latches disk errors on the FIL. A speculative
         * error must still allow a normal demand retry on the open file. */
        fail_read = 1;
        sp_prefetch_next(dev, next);
        assert(!fail_read && g_prefetch_errors == 1 && !f_error(file));
        assert(sp_read_command_block(dev, 8, 0, &addr, &next) == 0);
        assert(!memcmp(cache_ptr_from_addr(addr), expected + 8 * 512, 512));
    } else {
        assert(!g_prefetch_fills);
    }
    assert(f_close(file) == FR_OK);
    assert(f_mount(NULL, "0:", 0) == FR_OK);
}

int main(void)
{
    test_remount(FM_FAT, 0);
    test_remount(FM_FAT, 64);
#if FF_FS_EXFAT
    test_remount(FM_EXFAT, 0);
    test_remount(FM_EXFAT, 64);
#endif
    return 0;
}
