#include <stdarg.h>
#include "fatfs_ram_disk.h"
#define SCREENSHOT_SERVICE_H
void screenshot_service_note_local_sd_write_complete(void);
static int fail_publish;
static FRESULT test_rename(const char *from, const char *to)
{
    if (fail_publish && strstr(from, ".ATPART")) return FR_DISK_ERR;
    return f_rename(from, to);
}
#define f_rename test_rename
#include "../../ps_sources/frontend/ftp_sd_service.c"
#undef f_rename

static uint8_t state;
static unsigned changing;
static uint16_t available;

int http_seed_path_private(const char *path) { return 0; }
void screenshot_service_note_local_sd_write_complete(void) {}
int uthernet2_claim(uthernet2_owner_t owner) { (void)owner; return 0; }
void uthernet2_release(uthernet2_owner_t owner) { (void)owner; }
int uthernet2_read_config_owned(uthernet2_network_config_t *c) { return -1; }
uint16_t uthernet2_w5100_socket_reg(uint8_t s, uint16_t r) { return r; }
int uthernet2_w5100_socket_command(uint8_t s, uint8_t cmd) { return 0; }
int uthernet2_w5100_socket_status(uint8_t s, uint8_t *out) { *out = state; return 0; }
int uthernet2_w5100_read16_stable(uint16_t r, uint16_t *out)
{
    if (changing) { --changing; return UTHERNET2_COUNTER_CHANGING; }
    *out = available;
    return 0;
}
int uthernet2_w5100_read16(uint16_t r, uint16_t *p) { *p = 0; return 0; }
int uthernet2_w5100_write16(uint16_t r, uint16_t p) { return 0; }
int uthernet2_read_reg(uint16_t r, uint8_t *p) { return -1; }
int uthernet2_write_reg(uint16_t r, uint8_t p) { return 0; }
int uthernet2_read_block(uint16_t a, uint8_t *b, uint16_t n) { return -1; }
int uthernet2_write_block(uint16_t a, const uint8_t *b, uint16_t n) { return -1; }
int uthernet2_w5100_socket_ring_write(uint8_t s, uint16_t p, const uint8_t *b, uint16_t n)
{ return -1; }
int uthernet2_w5100_socket_ring_read(uint8_t s, uint16_t p, uint8_t *b, uint16_t n)
{
    assert(n == available);
    memset(b, 0xa5, n);
    available = 0;
    return 0;
}

static ftp_session_t *start(void)
{
    ftp_session_t *s = &g_ftp.sessions[0];
    memset(s, 0, sizeof(*s));
    s->used = s->data_connected = s->data_socket = 1;
    strcpy(s->cwd, "/");
    state = W5100_SR_ESTABLISHED;
    assert(!ftp_prepare_transfer(s, FTP_TRANSFER_STOR, "/test.bin", 0, 0));
    s->control_out_len = 0;
    return s;
}

static void check_upload(void)
{
    FIL file;
    UINT n;
    BYTE data[128];
    assert(!f_open(&file, "0:/test.bin", FA_READ) && f_size(&file) == sizeof(data));
    assert(!f_read(&file, data, sizeof(data), &n) && n == sizeof(data));
    for (unsigned i = 0; i < n; ++i) assert(data[i] == 0xa5);
    assert(!f_close(&file));
}

static void test_reservation(void)
{
    FIL file;
    FILINFO info;
    const char *name = "0:/Long Directory/Long file name.bin";
    assert(!f_mkdir("0:/Long Directory"));
    assert(!f_open(&file, name, FA_CREATE_NEW | FA_WRITE) && !f_close(&file));
    assert(!f_stat(name, &info) && *info.altname);
    char alias[128];
    snprintf(alias, sizeof(alias), "0:/Long Directory/%s", info.altname);
    sd_entry_t saved, reloaded;
    static FATFS other;
    assert(!sd_lookup_entry(name, &saved));
    assert(!f_mount(&other, "0:", 1) && !sd_lookup_entry(alias, &reloaded));
    assert(sd_same_entry(saved, reloaded));
    assert(!f_mount(&g_ftp.fs, "0:", 1));

    ftp_session_t *s = &g_ftp.sessions[0];
    s->used = s->data_connected = s->data_socket = 1;
    state = W5100_SR_ESTABLISHED;
    assert(!ftp_prepare_transfer(s, FTP_TRANSFER_STOR, name + 2, 0, 0));
    assert(!ftp_can_mutate(alias) && !ftp_can_mutate("0:/Long Directory"));
    assert(ftp_can_mutate("0:/Long Directory/other.bin"));
    assert(!f_stat("0:/Long Directory", &info) && *info.altname);
    char parent[32];
    snprintf(parent, sizeof(parent), "0:/%s", info.altname);
    assert(!ftp_can_mutate(parent));
    ftp_abort_transfer(s);
    assert(ftp_can_mutate(alias) && ftp_can_mutate("0:/Long Directory"));
}

int main(void)
{
    static BYTE work[4096];
    MKFS_PARM opts = { .fmt = FM_FAT | FM_SFD, .au_size = 4096 };
    assert(!f_mkfs("0:", &opts, work, sizeof(work)) && !f_mount(&g_ftp.fs, "0:", 1));
    test_reservation();
    ftp_session_t *s = start();
    ftp_data_poll(s);
    state = W5100_SR_CLOSE_WAIT;
    changing = 1;
    available = 128;
    ftp_data_poll(s);
    assert(!s->store_len && !s->control_out_len);
    ftp_data_poll(s);
    assert(s->store_len == 128 && !s->control_out_len);
    ftp_data_poll(s);
    assert(!strncmp(s->control_out, "226", 3) && !s->file_open);
    check_upload();
    s = start();
    changing = 100;
    for (int i = 0; i < 100; ++i) ftp_data_poll(s);
    assert(!strncmp(s->control_out, "426", 3));
    check_upload();
    changing = 0;
    s = start();
    ftp_data_poll(s);
    state = W5100_SR_CLOSED;
    ftp_data_poll(s);
    assert(!strncmp(s->control_out, "426", 3));
    check_upload();
    s = start();
    FILINFO info;
    assert(!f_stat(s->stage, &info) && *info.altname);
    char alias[64];
    snprintf(alias, sizeof(alias), "0:/%s", info.altname);
    assert(!ftp_can_mutate(alias));
    fail_publish = 1;
    state = W5100_SR_CLOSE_WAIT;
    ftp_data_poll(s);
    assert(!strncmp(s->control_out, "426", 3));
    check_upload();
    assert(!ftp_can_mutate("0:/test.bin"));
    assert(!f_unlink(s->stage));
    state = W5100_SR_ESTABLISHED;
    s->data_socket = s->data_connected = 1;
    assert(ftp_prepare_transfer(s, FTP_TRANSFER_STOR, "/test.bin", 129, 0));
    check_upload();
    puts("FTP FatFs final packet, abort, timeout and replacement passed");
    return 0;
}
