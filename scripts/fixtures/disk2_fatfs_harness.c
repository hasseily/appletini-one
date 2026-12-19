#include "fatfs_ram_disk.h"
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
#include "disk2_under_test.h"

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
    test_snapshot();
    puts("Disk II FatFs retry and discard passed");
    return 0;
}
