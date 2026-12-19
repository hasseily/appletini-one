#include "fatfs_ram_disk.h"
#include "../../ps_sources/frontend/sd_volume.c"
static const FIL *sp_file;
const FIL *smartport_open_image(unsigned index, const char **path)
{
    *path = "0:/Mounted Volume.po";
    return index == 0 ? sp_file : NULL;
}
#include "../../ps_sources/frontend/disk2_service.h"
#include "../../ps_sources/lib/crc32.h"

static uint8_t staging[8192];
static uint32_t regs[256], generation, cid = 1;
#undef DISK2_DDR_STAGING_BASE
#define DISK2_DDR_STAGING_BASE ((uintptr_t)staging)
#define Xil_SetTlbAttributes(...) ((void)0)
#define Xil_DCacheInvalidateRange(...) ((void)0)
#define uart_puts(...) ((void)0)
#define uart_putdec(...) ((void)0)
#define uart_puthex(...) ((void)0)
#define REG_WRITE(addr, value) reg_write(((addr) - DISK2_BASE) / 4, value)
#define REG_READ(addr) reg_read(((addr) - DISK2_BASE) / 4)
static uint32_t reg_read(unsigned reg);
static void reg_write(unsigned reg, uint32_t value);
static unsigned short_at;
static FRESULT short_write(FIL *file, const void *data, UINT len, UINT *wrote)
{
    if (short_at && f_tell(file) == short_at) {
        short_at = 0;
        len /= 2;
    }
    return f_write(file, data, len, wrote);
}
#define f_write short_write
#include "disk2_under_test.h"
#undef f_write

int appletini_sd_card_id(uint32_t words[4])
{
    memset(words, 0, 16);
    words[0] = cid;
    return 1;
}

static uint32_t reg_read(unsigned reg)
{
    return reg == DISK2_REG_WRITE_SNAPSHOT ? generation : regs[reg];
}

static void reg_write(unsigned reg, uint32_t value)
{
    if (reg == DISK2_REG_WRITE_INFO) {
        if ((value & DISK2_WRITE_INFO_DISCARD) || regs[DISK2_REG_WRITE_SNAPSHOT] == generation)
            regs[reg] = 0;
    } else if (reg == DISK2_REG_TRACK_INFO) {
        /* The Apple owns the request bits even while the PS unloads. */
        regs[reg] = (regs[reg] & 0x1ff00) | (value & ~0x1ff00U);
    } else regs[reg] = value;
}

static void test_alias(void)
{
    const char *path = "0:/Mounted Volume.po";
    FIL file;
    FILINFO info;
    char alias[32];
    assert(!f_open(&file, path, FA_CREATE_ALWAYS | FA_WRITE));
    assert(!f_lseek(&file, 35 * 4096) && !f_close(&file));
    assert(!f_stat(path, &info) && info.altname[0]);
    snprintf(alias, sizeof(alias), "0:/%s", info.altname);
    assert(!disk2_service_set_image_path(0, path));
    const char *paths[SD_IMAGE_COUNT] = {path, NULL, alias};
    unsigned first, second;
    assert(sd_check_images(paths, &first, &second) == 1 && !first && second == SD_SP_FIRST);
    assert(!f_open(&file, alias, FA_READ));
    assert(sd_image_busy(SD_SP_FIRST, &file) && !strcmp(disk2_open_path(0), path));
    assert(!disk2_service_set_image_path(0, "") && !sd_image_busy(SD_SP_FIRST, &file));
    sp_file = &file;
    assert(disk2_service_set_image_path(0, alias) && !disk2_open_path(0));
    sp_file = NULL;
    assert(!f_close(&file));
}

static void test_snapshot(void)
{
    static BYTE image[35 * DISK2_NIB_TRACK_BYTES];
    FIL file;
    UINT n;
    for (unsigned d = 0; d < 2; ++d) {
        const char *path = d ? "0:/B.NIB" : "0:/A.NIB";
        assert(f_open(&file, path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
        assert(f_write(&file, image, sizeof(image), &n) == FR_OK && n == sizeof(image));
        assert(f_close(&file) == FR_OK && !disk2_service_set_image_path(d, path));
    }
    /* A valid entry with invalid contents fails only at the second probe. */
    assert(!f_open(&file, "0:/BAD.NIB", FA_CREATE_ALWAYS | FA_WRITE) && !f_close(&file));
    assert(disk2_service_set_images("0:/B.NIB", "0:/BAD.NIB") != 0);
    assert(!strcmp(disk2_open_path(0), "0:/A.NIB") && !strcmp(disk2_open_path(1), "0:/B.NIB"));
    assert(!disk2_service_set_images(disk2_open_path(1), disk2_open_path(0)));
    assert(!strcmp(disk2_open_path(1), "0:/A.NIB"));
    assert(!disk2_service_set_images("0:/A.NIB", "0:/B.NIB"));
    regs[DISK2_REG_WRITE_INFO] = DISK2_WRITE_INFO_DIRTY_BIT;
    regs[DISK2_REG_TRACK_LENGTH] = DISK2_NIB_TRACK_BYTES;
    generation = 42;
    memset(staging, 0xa5, sizeof(staging));
    fail_write = 1;
    assert(disk2_service_flush_dirty_now() && !regs[DISK2_REG_WRITE_INFO]);
    assert(disk2_service_fault(0) == DISK2_FAULT_SD && disk2_service_set_image_path(0, ""));
    assert(disk2_service_recover(0, DISK2_FAULT_SD, 0));
    fail_write = 0;
    regs[DISK2_REG_TRACK_INFO] = 1U << DISK2_TRACK_INFO_CUR_DRIVE_SHIFT;
    assert(!load_track(1, 0) && !staging[0]);
    cid++;
    assert(disk2_service_recover(0, DISK2_FAULT_SD, 0));
    cid--;
    assert(!disk2_service_recover(0, DISK2_FAULT_SD, 0));
    assert(!read_drive_bytes(0, 0, image, DISK2_NIB_TRACK_BYTES));
    for (int i = 0; i < DISK2_NIB_TRACK_BYTES; ++i) assert(image[i] == 0xa5);
    regs[DISK2_REG_WRITE_INFO] = DISK2_WRITE_INFO_DDR_ERROR | DISK2_WRITE_INFO_BUSY_BIT | 1;
    unsigned before = written;
    assert(disk2_service_flush_dirty_now() && disk2_service_recover(0, DISK2_FAULT_DDR, 0));
    assert(!disk2_service_recover(0, DISK2_FAULT_DDR, 1) && written == before);
}

static void test_woz(unsigned version)
{
    const char *path = "0:/DISK.WOZ";
    uint8_t image[1536] = "WOZ1\xff\n\r\n";
    uint32_t size = version == 1 ? 256 : sizeof(image);
    image[3] = '0' + version;
    memcpy(image + 12, "INFO", 4);
    image[16] = 60;
    image[20] = version;
    image[21] = 1;
    memcpy(image + 80, "TMAP", 4);
    image[84] = 160;
    memset(image + 88, 0xff, 160);
    memcpy(image + 248, "TRKS", 4);
    le32_store(image + 252, size - 256);
    memcpy(image + 256, "oldentry", 8);
    FIL file;
    assert(f_open(&file, path, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
    assert(!file_write_exact_at(&file, 0, image, size) && !f_close(&file));
    assert(!disk2_service_set_image_path(0, path));
    disk2_image_info_t *info = &g_disk2_info[0];
    assert(!info->read_only);
    memset(staging, 0x55, 6400);
    if (version == 2) {
        short_at = size;
        assert(write_woz_physical_qtrack(0, 0, staging, 6400) && !short_at);
        assert(info->woz_tmap[0] == 255 && woz_read_record(0, 0) == 1);
        short_at = size;
        assert(!probe_file(0) && !short_at && info->read_only && info->file_size == size);
        assert(!read_drive_bytes(0, 0, g_scan_buf, size) && !memcmp(g_scan_buf, image, size));
        assert(woz_read_record(0, 0) == 1 && !probe_file(0));
    } else {
        short_at = 88;
        assert(write_woz_physical_qtrack(0, 0, staging, 6400) && !short_at);
        assert(info->woz_tmap[0] == 255 && info->file_size == size);
        memcpy(g_track_buf, staging, 6400);
        assert(!persist_track(0, 0, 6400, 51200, generation));
    }
    assert(!info->read_only && info->woz_tmap[0] == 0 && info->woz_tmap[1] == 0);
    assert(info->file_size == size + 6656 && !woz_read_record(0, 0));
    uint32_t bits = version == 1 ? size + DISK2_WOZ1_TRK_OFFSET + 2 : 260;
    uint16_t count = 6400 * 8 - 3;
    assert(!f_open(&file, path, FA_WRITE));
    assert(!file_write_exact_at(&file, bits, &count, 2));
    assert(!file_write_exact_at(&file, 8, image + 8, 4) && !f_close(&file));
    assert(!probe_file(0));
    staging[5]++;
    unsigned before = syncs;
    assert(!write_woz_physical_qtrack(0, 0, staging, 6400) && syncs - before == 3);
    assert(!probe_file(0) && info->woz_header_crc);
    assert(!read_drive_bytes(0, bits, image, 2) && le16_load(image) == count);
    short_at = 8; /* Torn header CRC after a complete overwrite. */
    staging[5]++;
    assert(write_woz_physical_qtrack(0, 0, staging, 6400) && !short_at);
    assert(woz_read_record(0, 0) == 1);
    assert(disk2_service_set_images("0:/B.NIB", path) == -4 && !strcmp(disk2_open_path(0), path));
    assert(!probe_file(0) && !woz_read_record(0, 0));
    assert(!read_drive_bytes(0, size, g_scan_buf, 6400) && !memcmp(staging, g_scan_buf, 6400));
    assert(!disk2_service_set_image_path(0, ""));
}

int main(void)
{
    static FATFS fs;
    static BYTE work[4096];
    MKFS_PARM opts = { .fmt = FM_FAT | FM_SFD, .au_size = 4096 };
    assert(f_mkfs("0:", &opts, work, sizeof(work)) == FR_OK);
    assert(f_mount(&fs, "0:", 1) == FR_OK);
    static uint8_t track[6656], original[6656];
    memset(track, 0x5a, sizeof(track));
    for (unsigned pos = 0; pos + 3 <= sizeof(track); pos = pos * 2 + 1) {
        memcpy(original, track, sizeof(track));
        uint32_t crc = buffer_crc32(original, sizeof(original));
        memset(track + pos, pos, 3);
        assert(crc32_replace(crc, original + pos, track + pos, 3, sizeof(track) - pos - 3)
               == buffer_crc32(track, sizeof(track)));
    }
    test_alias();
    test_snapshot();
    test_woz(1);
    test_woz(2);
    puts("Disk II FatFs retry and discard passed");
    return 0;
}
