#ifdef APPLETINI_HTTP_SERVICE
#include "http_service.h"
#include "http_seed.h"
#include "http_roots.h"
#include "http_entropy.h"
#include "http_bench.h"
#include "net_service.h"
#include "uthernet2_control.h"
#include "ftp_sd_service.h"
#include "card_control_regs.h"
#include "usb_sdd_service.h"
#include "../lib/common.h"
#include "../lib/uart.h"
#include "sd_volume.h"
#include "timer_us.h"
#include <limits.h>
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "mbedtls/memory_buffer_alloc.h"
#include "mbedtls/platform_time.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SOCKET_TCP 0U
#define SOCKET_DNS 1U
#define UDP_MODE 2U
#define UDP_READY 0x22U
#define REQUEST_MAX 4096U
/* One transfer profile serves every client. A poll runs for one slice.
 * Outside the updater, the first socket read of a poll always runs and
 * later reads stop when the slice is over. So one poll holds the main loop
 * for about one 4 KiB read more than the slice. */
#define STREAM_RING HTTP_STREAM_BYTES
#define IO_CHUNK HTTP_IO_BYTES
#define SLICE_US 2000U
#define SLICE_STEPS 64U
#define IO_CALLS 32U
/* A saved TLS session is offered to the same host and port for this long. */
#define SESSION_REUSE_US 600000000ULL
#define REQUEST_TIMEOUT 30000000ULL
#ifndef HTTP_DOWNLOAD_IDLE_US
#define HTTP_DOWNLOAD_IDLE_US 30000000ULL
#endif
#ifndef HTTP_DOWNLOAD_TOTAL_US
#define HTTP_DOWNLOAD_TOTAL_US 86400000000ULL
#endif
#define DNS_TIMEOUT 3000000ULL
#define CONNECT_RETRY_US 200000ULL
#define RESTORE_GRACE_US 100000U

static struct {
    http_status_t status;
    http_url_t url;
    http_parser_t parser;
    char method[16], headers[2049], request[REQUEST_MAX];
    uint8_t body[2048], receive[IO_CHUNK], stream[STREAM_RING], retained[HTTP_RETAIN_MAX];
    size_t body_length, sent, request_length, rx_at, rx_length, read_at, ring_at, ring_count;
    uint8_t dns[4], peer[4], credit, sending, owns_eth, redirects, strip_credentials;
    uint8_t crypto_ready, trust_ready, entropy_used, reseed_needed, owner;
    uint8_t rx_update, cancel_pending, read_calls;
    uint8_t close_issued, reset_attempted;
    uint64_t close_deadline, restore_deadline;
    uthernet2_network_config_t saved_network;
    uint8_t entropy[HTTP_SEED_BYTES];
    uint16_t source_port, dns_id;
    uint32_t saved_mask, io_bytes, consumed;
    uint64_t started, completed, deadline, dns_deadline, connect_at, handshake_started;
    uint64_t download_idle, read_deadline;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_x509_crt ca;
    mbedtls_ctr_drbg_context drbg;
} g_http;
static uint8_t tls_heap[512U * 1024U] __attribute__((aligned(32)));
/* The last verified TLS session. The server resumes it only when it still
 * holds the keys of that handshake, so the certificate check stays valid.
 * It lives in tls_heap: free it before that heap is cleared. */
static struct {
    mbedtls_ssl_session session;
    char host[HTTP_HOST_MAX];
    uint16_t port;
    uint8_t valid;
    uint64_t saved_at;
} g_resume;
static uint8_t trust_pem[65568U] __attribute__((aligned(32)));
static const char *const seed_paths[] = {"0:/ATNETA.SED", "0:/ATNETB.SED"};
static uint32_t rtc_local;
static uint64_t rtc_at;
static uint8_t rtc_valid;
static int rtc_offset;
static int storage_busy;
static uint8_t configured_dns[4], boot_prepared;
static uint8_t seed_autoprovisioned;
static int prepare_error;
static uint32_t prepare_us;
/* Paint only unused foreground stack, below a guard under the current SP.
 * The untouched guard makes the later used-byte result an upper bound. */
#if defined(__arm__)
extern uint32_t _stack_end[], _stack[];
static uint8_t stack_painted;
static void stack_prepare(void)
{
    uintptr_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp));
    if(stack_painted || sp<(uintptr_t)_stack_end+512U || sp>(uintptr_t)_stack)return;
    volatile uint32_t *end=(volatile uint32_t *)((sp-512U)&~3U);
    for(volatile uint32_t *p=_stack_end;p<end;++p)*p=0xA56C39E7U;
    stack_painted=1;
}
static uint32_t stack_used_upper(void)
{
    if(!stack_painted)return 0;
    volatile uint32_t *p=_stack_end;
    while(p<_stack && *p==0xA56C39E7U)++p;
    return (uint32_t)((uintptr_t)_stack-(uintptr_t)p);
}
#else
static void stack_prepare(void){}
static uint32_t stack_used_upper(void){return 0;}
#endif
static uint8_t trace_enabled;
static struct { uint8_t active; uint32_t uart; mbedtls_sha256_context hash; } console;
static void trace(const char *text)
{ if (trace_enabled && console.active) { uart_puts(console.uart,"[http-stage] ");uart_puts(console.uart,text);uart_puts(console.uart,"\r\n"); } }

static uint64_t microseconds(void)
{
    XTime ticks;
    XTime_GetTime(&ticks);
    return timer_ticks_us(ticks);
}
static void maximum(uint32_t *out, uint64_t value)
{ if (value > *out) *out = value > UINT32_MAX ? UINT32_MAX : (uint32_t)value; }

mbedtls_ms_time_t mbedtls_ms_time(void)
{ return (mbedtls_ms_time_t)(microseconds() / 1000U); }

static uint32_t utc_now(void)
{
    uint64_t age = microseconds() - rtc_at;
    int64_t value = (int64_t)rtc_local - rtc_offset * 60 + (int64_t)(age / 1000000U);
    return rtc_valid && age < 5000000ULL && value >= 1704067200LL && value <= UINT32_MAX ? (uint32_t)value : 0;
}
static mbedtls_time_t tls_time(mbedtls_time_t *out)
{
    mbedtls_time_t now = (mbedtls_time_t)utc_now();
    if (out) *out = now;
    return now;
}
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *input, struct tm *out)
{
    const struct tm *value = gmtime(input);
    if (!value) return NULL;
    *out = *value; return out;
}
void http_service_clock(unsigned year, unsigned month, unsigned day,
                         unsigned hour, unsigned minute, unsigned second, int valid)
{
    uint32_t epoch;
    if (!valid || http_rtc_epoch(year,month,day,hour,minute,second,0,&epoch)) { rtc_valid = 0; return; }
    if (!rtc_valid || epoch != rtc_local) { rtc_local = epoch; rtc_at = microseconds(); rtc_valid = 1; }
}

static int ensure_fs(void)
{
    FILINFO info;
    if (!sd_volume_local()) return -1;
    FRESULT result = f_stat("0:/ATNET.CFG", &info);
    /* Mount only when no FATFS is registered. Remounting an active filesystem
     * would invalidate SmartPort's long-lived FIL objects. */
    if (result == FR_NOT_ENABLED) return sd_volume_mount() == FR_OK ? 0 : -1;
    return result == FR_OK || result == FR_NO_FILE ? 0 : -1;
}
static int file_read(const char *path, uint8_t *out, size_t length)
{
    FIL file;
    UINT got = 0;
    if (ensure_fs() || f_open(&file, path, FA_READ) != FR_OK) return -1;
    int result = f_size(&file) != length || f_read(&file, out, (UINT)length, &got) != FR_OK || got != length;
    if (f_close(&file) != FR_OK) result = 1;
    return result ? -1 : 0;
}
static int file_write_mode(const char *path, const uint8_t *data, size_t length, unsigned mode)
{
    FIL file;
    UINT wrote = 0;
    if (ensure_fs() || f_open(&file, path, FA_WRITE | mode) != FR_OK) return -1;
    int result = f_write(&file, data, (UINT)length, &wrote) != FR_OK || wrote != length;
    if (!result && f_sync(&file) != FR_OK) result = 1;
    if (f_close(&file) != FR_OK) result = 1;
    return result ? -1 : 0;
}
static int file_write(const char *path, const uint8_t *data, size_t length)
{ return file_write_mode(path, data, length, FA_CREATE_ALWAYS); }
static int seed_read(void *ctx, unsigned slot, uint8_t *out, size_t length)
{
    (void)ctx;
    FILINFO info;
    FRESULT fr = f_stat(seed_paths[slot], &info);
    if (fr == FR_NO_FILE || (fr == FR_OK && info.fsize != length)) return 1;
    if (fr != FR_OK) return -1;
    return file_read(seed_paths[slot], out, length);
}
static int seed_write(void *ctx, unsigned slot, const uint8_t *data, size_t length)
{ (void)ctx; return file_write(seed_paths[slot], data, length); }
static int seed_create(void *ctx, unsigned slot, const uint8_t *data, size_t length)
{ (void)ctx; return file_write_mode(seed_paths[slot], data, length, FA_CREATE_NEW); }

static int seed_prepare(uint64_t *generation, unsigned *slot, uint8_t *sample)
{
    FILINFO info;
    FRESULT a, b;
    if (ensure_fs()) return HTTP_E_SEED;
    a = f_stat(seed_paths[0], &info);
    b = f_stat(seed_paths[1], &info);
    if (a == FR_NO_FILE && b == FR_NO_FILE) {
        /* First use only. Never replace partial, unreadable or corrupt state.
         * Exclusive creation also refuses a file that appears after stat. */
        int result = http_entropy_seed(g_http.entropy);
        if (!result) result = http_seed_commit(seed_read, seed_create, NULL, 0, 1, g_http.entropy);
        if (!result) result = http_seed_commit(seed_read, seed_create, NULL, 1, 1, g_http.entropy);
        if (result) return HTTP_E_SEED;
        seed_autoprovisioned = 1;
        *generation = 1;
        *slot = 1;
        return 0;
    }
    if ((a != FR_OK && a != FR_NO_FILE) || (b != FR_OK && b != FR_NO_FILE))
        return HTTP_E_SEED;

    int selected = http_seed_select(seed_read, NULL, g_http.entropy, generation, slot);
    if (selected < 0) return HTTP_E_SEED;
    if (http_entropy_sample(sample) && selected == HTTP_SEED_SINGLE) return HTTP_E_SEED;
    return 0;
}
static int entropy(void *ctx, unsigned char *out, size_t length)
{
    (void)ctx;
    if (g_http.entropy_used || length != HTTP_SEED_BYTES) return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
    memcpy(out, g_http.entropy, length);
    mbedtls_platform_zeroize(g_http.entropy, sizeof(g_http.entropy));
    g_http.entropy_used = 1; return 0;
}
static int random_bytes(void *ctx, unsigned char *out, size_t length)
{
    int result = mbedtls_ctr_drbg_random(ctx, out, length);
    /* A boot seed is single-use. If automatic reseeding reaches that boundary,
     * fail this request, then rotate persisted state before the next request. */
    if (result) g_http.reseed_needed = 1;
    return result;
}
static void session_forget(void)
{
    if (g_resume.valid) mbedtls_ssl_session_free(&g_resume.session);
    mbedtls_ssl_session_init(&g_resume.session);
    g_resume.valid = 0;
}
static void crypto_reset(void)
{
    session_forget();
    mbedtls_ssl_free(&g_http.ssl);
    mbedtls_ssl_config_free(&g_http.config);
    mbedtls_x509_crt_free(&g_http.ca);
    mbedtls_ctr_drbg_free(&g_http.drbg);
    mbedtls_platform_zeroize(tls_heap, sizeof(tls_heap));
    g_http.crypto_ready = g_http.trust_ready = g_http.reseed_needed = 0;
}
static int ipv4(const char *text, uint8_t out[4])
{
    unsigned a,b,c,d;
    char tail;
    if (sscanf(text,"%u.%u.%u.%u%c",&a,&b,&c,&d,&tail) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return -1;
    out[0]=(uint8_t)a; out[1]=(uint8_t)b; out[2]=(uint8_t)c; out[3]=(uint8_t)d; return 0;
}
static int load_config(void)
{
    uint8_t bytes[8];
    FILINFO info;
    if (ensure_fs()) return HTTP_E_IO;
    FRESULT found = f_stat("0:/ATNET.CFG", &info);
    memset(configured_dns, 0, sizeof(configured_dns));
    rtc_offset = 0; /* With no override, keep the RTC in UTC and use menu/DHCP DNS. */
    if (found == FR_OK) {
        if (file_read("0:/ATNET.CFG", bytes, sizeof(bytes)) || bytes[0] != 'N' || bytes[1] != 1) return HTTP_E_ARGUMENT;
        memcpy(configured_dns, bytes + 2, 4);
        rtc_offset = (int16_t)((unsigned)bytes[6] | ((unsigned)bytes[7] << 8));
        if (rtc_offset < -840 || rtc_offset > 840) return HTTP_E_TIME;
    } else if (found != FR_NO_FILE) {
        return HTTP_E_IO;
    }
    memcpy(g_http.dns, configured_dns, 4);
    if (!(g_http.dns[0] | g_http.dns[1] | g_http.dns[2] | g_http.dns[3])) {
        uthernet2_cached_dns(g_http.dns);
    }
    return 0;
}
static int crypto_init(void)
{
    uint8_t next[HTTP_SEED_BYTES];
    uint64_t generation;
    unsigned slot;
    int result;
    if (g_http.crypto_ready && !g_http.reseed_needed) return 0;
    if (g_http.reseed_needed) crypto_reset();
    mbedtls_memory_buffer_alloc_init(tls_heap, sizeof(tls_heap));
    mbedtls_ssl_session_init(&g_resume.session);
    g_resume.valid = 0;
    mbedtls_ssl_init(&g_http.ssl);
    mbedtls_ssl_config_init(&g_http.config);
    mbedtls_x509_crt_init(&g_http.ca);
    mbedtls_ctr_drbg_init(&g_http.drbg);
    static const char label[] = "Appletini HTTP service v1";
    uint8_t personal[sizeof(label) - 1U + HTTP_ENTROPY_BYTES + sizeof(uint64_t)] = {0};
    memcpy(personal, label, sizeof(label) - 1U);
    result = seed_prepare(&generation, &slot, personal + sizeof(label) - 1U);
    if (!result) {
        uint64_t now = microseconds();
        memcpy(personal + sizeof(personal) - sizeof(now), &now, sizeof(now));
        g_http.entropy_used = 0;
        mbedtls_ctr_drbg_set_entropy_len(&g_http.drbg, HTTP_SEED_BYTES);
        result = mbedtls_ctr_drbg_seed(&g_http.drbg, entropy, NULL, personal, sizeof(personal));
    }
    mbedtls_platform_zeroize(personal, sizeof(personal));
    if (!result) mbedtls_ctr_drbg_set_reseed_interval(&g_http.drbg, INT_MAX);
    if (!result) result = mbedtls_ctr_drbg_random(&g_http.drbg, next, sizeof(next));
    /* No socket is opened and no random output is exposed before this commits. */
    if (!result) result = http_seed_commit(seed_read, seed_write, NULL, slot, generation + 1U, next);
    mbedtls_platform_zeroize(next, sizeof(next));
    mbedtls_platform_zeroize(g_http.entropy, sizeof(g_http.entropy));
    if (result) { mbedtls_ctr_drbg_free(&g_http.drbg); return HTTP_E_SEED; }
    g_http.status.seed_generation = generation + 1U;
    g_http.crypto_ready = 1;
    (void)mbedtls_platform_set_time(tls_time);
    mbedtls_ecp_set_max_ops(32);
    return 0;
}
static int trust_load(void)
{
    FIL file;
    UINT got;
    int result;
    if (g_http.trust_ready) return 0;
    FRESULT opened = f_open(&file, "0:/ATNETCA.PEM", FA_READ);
    if (opened == FR_NO_FILE) {
        result = http_builtin_roots_load(&g_http.ca);
    } else if (opened != FR_OK) {
        result = -1;
    } else {
        /* An existing override replaces the defaults. Invalid or unreadable
         * overrides fail closed instead of changing the chosen trust set. */
        size_t length = f_size(&file);
        result = !length || length >= sizeof(trust_pem) ||
            f_read(&file, trust_pem, (UINT)length, &got) != FR_OK || got != length;
        if (f_close(&file) != FR_OK) result = 1;
        if (!result) {
            trust_pem[length] = 0;
            result = mbedtls_x509_crt_parse(&g_http.ca, trust_pem, length + 1U);
        }
        memset(trust_pem, 0, sizeof(trust_pem));
    }
    if (result) { mbedtls_x509_crt_free(&g_http.ca); mbedtls_x509_crt_init(&g_http.ca); return HTTP_E_TRUST; }
    g_http.trust_ready = 1; return 0;
}

int http_service_boot_prepare(void)
{
    stack_prepare();
    uint64_t started = microseconds();
    int result;
    if (http_service_active() || g_http.owner != HTTP_OWNER_NONE) return HTTP_E_BUSY;
    boot_prepared = 1;
    prepare_error = load_config();
    if (!prepare_error) prepare_error = crypto_init();
    result = prepare_error ? prepare_error : trust_load();
    prepare_us = (uint32_t)(microseconds() - started);
    return result;
}

static int request_config(void)
{
    if (!boot_prepared) return HTTP_E_SEED;
    if (prepare_error) return prepare_error;
    if (!g_http.crypto_ready || g_http.reseed_needed) return HTTP_E_SEED;
    memcpy(g_http.dns,configured_dns,4);
    if (!(g_http.dns[0] | g_http.dns[1] | g_http.dns[2] | g_http.dns[3])) {
        uthernet2_cached_dns(g_http.dns);
    }
    return 0;
}

static int io_failure(const char *operation, int socket)
{
    g_http.status.io_operation = operation;
    g_http.status.io_socket = (int8_t)socket;
    return HTTP_E_IO;
}

static int close_socket(uint8_t socket)
{
    if (uthernet2_w5100_socket_command(socket, W5100_CR_CLOSE) ||
        uthernet2_write_reg(uthernet2_w5100_socket_reg(socket, W5100_SN_IR), 0xFF))
        return io_failure("close socket", socket);
    g_http.close_deadline = microseconds() + RESTORE_GRACE_US;
    return 0;
}

/* CLOSE can clear Sn_CR before Sn_SR reports CLOSED. Wait across polls
 * before reallocating memory or reopening TCP on a retry. */
static int wait_for_closed_sockets(void)
{
    for (uint8_t socket = 0; socket < 4; ++socket) {
        uint8_t state;
        if (uthernet2_w5100_socket_status(socket, &state))
            return io_failure("read socket status", socket);
        if (state != W5100_SR_CLOSED) {
            if (microseconds() >= g_http.close_deadline)
                return io_failure("wait for closed", socket);
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
    }
    return 0;
}
static int connection_timeout(unsigned socket, uint8_t *timed_out)
{
    uint8_t flags;
    if (uthernet2_read_reg(uthernet2_w5100_socket_reg((uint8_t)socket,W5100_SN_IR),&flags))
        return io_failure("read interrupt", socket);
    *timed_out = (flags & W5100_IR_TIMEOUT) != 0;
    /* UDP SEND times out on ARP; TCP CONNECT can also time out on SYN.
     * Acknowledge the flag before retrying, while retaining the request deadline. */
    if (*timed_out && uthernet2_write_reg(uthernet2_w5100_socket_reg((uint8_t)socket,W5100_SN_IR),W5100_IR_TIMEOUT))
        return io_failure("clear timeout", socket);
    return 0;
}
static void release_slot(void)
{
    const uint32_t slot = 1U << 1;
    uint32_t mask = REG_READ(CARD_CTRL_SLOT_ENABLE_REG);
    REG_WRITE(CARD_CTRL_SLOT_ENABLE_REG, (mask & ~slot) | (g_http.saved_mask & slot));
    uthernet2_release(ETH_HTTP);
    g_http.owns_eth = 0;
    g_http.status.ethernet_restore_pending = 0;
}

static int normal_layout(void)
{
    uint8_t tx;
    return uthernet2_w5100_set_rx_layout(0) ||
           uthernet2_write_reg(W5100_REG_TMSR, W5100_SOCKET_MEM_4_2_1_1) ||
           uthernet2_read_reg(W5100_REG_TMSR, &tx) || tx != W5100_SOCKET_MEM_4_2_1_1;
}

static int claim(void)
{
    if (ftp_sd_service_active() || usb_sdd_service_active()) return HTTP_E_STORAGE_BUSY;
    if (uthernet2_claim(ETH_HTTP)) return HTTP_E_BUSY;
    g_http.saved_mask = REG_READ(CARD_CTRL_SLOT_ENABLE_REG);
    REG_WRITE(CARD_CTRL_SLOT_ENABLE_REG, g_http.saved_mask & ~(1UL << 1));
    g_http.owns_eth = 1;
    if (uthernet2_read_config_owned(&g_http.saved_network)) {
        release_slot();
        return io_failure("read network settings", -1);
    }
    for (uint8_t i = 0; i < 4; ++i)
        if (close_socket(i)) return HTTP_E_IO;
    return 0;
}
static int cleanup_failure(const char *operation, int socket)
{
    g_http.status.cleanup_operation = operation;
    g_http.status.cleanup_socket = (int8_t)socket;
    return HTTP_E_IO;
}

static int restore_sockets(void)
{
    for (uint8_t socket = 0; socket < 4; ++socket) {
        const uint8_t bit = 1U << socket;
        if (!(g_http.close_issued & bit)) {
            if (uthernet2_w5100_socket_command(socket, W5100_CR_CLOSE))
                return cleanup_failure("close socket", socket);
            g_http.close_issued |= bit;
        }
    }
    for (uint8_t socket = 0; socket < 4; ++socket) {
        uint8_t state;
        if (uthernet2_w5100_socket_status(socket, &state) || state != W5100_SR_CLOSED)
            return cleanup_failure("wait for closed", socket);
        if (uthernet2_write_reg(uthernet2_w5100_socket_reg(socket, W5100_SN_IR), 0xFF))
            return cleanup_failure("clear interrupt", socket);
    }
    if (normal_layout()) return cleanup_failure("restore socket buffers", -1);
    return 0;
}

static int release_ethernet(void)
{
    if (!g_http.owns_eth) return 0;
    uint64_t now = microseconds();
    if (!g_http.status.ethernet_restore_pending) {
        g_http.status.ethernet_restore_pending = 1;
        g_http.restore_deadline = now + RESTORE_GRACE_US;
        g_http.close_issued = g_http.reset_attempted = 0;
    }
    if (g_http.reset_attempted) {
        if (now < g_http.restore_deadline) return HTTP_E_IO;
        /* A failed readback keeps slot 1 isolated. Retry at most ten times
         * per second without resetting the chip again. */
        g_http.restore_deadline = now + RESTORE_GRACE_US;
        if (uthernet2_restore_network_config(&g_http.saved_network))
            return cleanup_failure("restore network settings", -1);
    }
    if (restore_sockets()) {
        if (!g_http.reset_attempted && now >= g_http.restore_deadline) {
            g_http.reset_attempted = 1;
            g_http.close_issued = 0;
            int failed = uthernet2_write_reg(W5100_REG_MR, W5100_MR_RESET);
            g_http.restore_deadline = microseconds() + W5100_RESET_WAIT_US;
            if (failed) return cleanup_failure("reset controller", -1);
        }
        return HTTP_E_IO;
    }
    g_http.rx_update = 0;
    release_slot();
    return 0;
}
static void finish(int result)
{
    int restored=release_ethernet();
    /* A complete catalog page can be parsed while CoGS waits for release
     * before its next request. Keep its body and successful result. */
    if (g_http.owner == HTTP_OWNER_COGS && g_http.status.retained && !result) restored = 0;
    if (g_http.url.tls) g_http.status.verify = mbedtls_ssl_get_verify_result(&g_http.ssl);
    g_http.status.result = result?result:restored;
    if (result && g_http.status.retained) g_http.ring_count = g_http.read_at = 0;
    g_http.status.state = result || restored ? HTTP_S_FAILED : HTTP_S_DONE;
    g_http.completed = microseconds();
    mbedtls_ssl_free(&g_http.ssl);
    mbedtls_ssl_init(&g_http.ssl);
}
int http_service_active(void)
{ return g_http.status.state >= HTTP_S_PREPARE && g_http.status.state <= HTTP_S_READ; }
uint8_t http_service_getowner(void) { return g_http.owner; }
uint32_t http_service_filter_slot_mask(uint32_t desired)
{
    const uint32_t ethernet=1UL<<1;
    if (!g_http.owns_eth) return desired;
    g_http.saved_mask=(g_http.saved_mask&~ethernet)|(desired&ethernet);
    return desired&~ethernet;
}
int http_service_cancel_owned(uint8_t owner)
{
    if (owner != g_http.owner) return HTTP_E_BUSY;
    if (http_service_active()) finish(HTTP_E_CANCELLED);
    if (g_http.owns_eth && release_ethernet()) {
        g_http.cancel_pending=1;
        return HTTP_E_IO;
    }
    g_http.ring_count = g_http.read_at = 0;
    g_http.owner = HTTP_OWNER_NONE; g_http.download_idle = 0;
    g_http.cancel_pending=0;
    return 0;
}
void http_service_cancel(void) { (void)http_service_cancel_owned(HTTP_OWNER_NONE); }
int http_service_release_owned(uint8_t owner)
{
    if (owner != g_http.owner || http_service_active() || g_http.owns_eth ||
        (g_http.status.retained ? g_http.ring_count != g_http.read_at : g_http.ring_count != 0)) return HTTP_E_BUSY;
    g_http.owner = HTTP_OWNER_NONE; g_http.download_idle = 0;
    return 0;
}
int http_service_handoff_download_owned(uint8_t owner)
{
    uint64_t now = microseconds();
    if ((owner != HTTP_OWNER_NET && owner != HTTP_OWNER_COGS) ||
        g_http.owner != owner || g_http.download_idle || g_http.status.retained || g_http.consumed ||
        !g_http.parser.headers_ready || g_http.parser.status < 200 || g_http.parser.status >= 300 ||
        (g_http.status.state != HTTP_S_READ && g_http.status.state != HTTP_S_DONE)) return HTTP_E_ARGUMENT;
    if (g_http.status.state != HTTP_S_DONE && now >= g_http.deadline) return HTTP_E_TIMEOUT;
    if (owner == HTTP_OWNER_NET) g_http.owner = HTTP_OWNER_DOWNLOAD;
    g_http.deadline = now + HTTP_DOWNLOAD_TOTAL_US;
    g_http.download_idle = now + HTTP_DOWNLOAD_IDLE_US;
    return 0;
}
int http_service_handoff_download(void)
{
    return http_service_handoff_download_owned(HTTP_OWNER_NET);
}
void http_service_storage_busy(int busy)
{ storage_busy = busy != 0; if (storage_busy) { if (http_service_active()) finish(HTTP_E_CANCELLED);net_service_reset(); } }

static int socket_send(void *ctx, const unsigned char *bytes, size_t length)
{
    uint8_t flags;
    uint16_t room, pointer;
    (void)ctx;
    if (!g_http.credit) return MBEDTLS_ERR_SSL_WANT_WRITE;
    --g_http.credit;
    if (g_http.sending) {
        if (uthernet2_read_reg(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_IR),&flags))
            return io_failure("read interrupt", SOCKET_TCP);
        if (flags & W5100_IR_TIMEOUT) return HTTP_E_TIMEOUT;
        if (!(flags & W5100_IR_SENDOK)) return MBEDTLS_ERR_SSL_WANT_WRITE;
        if (uthernet2_write_reg(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_IR),W5100_IR_SENDOK))
            return io_failure("clear send interrupt", SOCKET_TCP);
        g_http.sending = 0;
    }
    int count = uthernet2_w5100_read16_stable(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_TX_FSR),&room);
    if (count == UTHERNET2_COUNTER_CHANGING) return MBEDTLS_ERR_SSL_WANT_WRITE;
    if (count) return io_failure("read TX space", SOCKET_TCP);
    if (!room) return MBEDTLS_ERR_SSL_WANT_WRITE;
    if (length > IO_CHUNK) length = IO_CHUNK;
    if (length > room) length = room;
    if (uthernet2_w5100_read16(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_TX_WR),&pointer) ||
        uthernet2_w5100_socket_ring_write(SOCKET_TCP,pointer,bytes,(uint16_t)length) ||
        uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_TX_WR),(uint16_t)(pointer + length)) ||
        uthernet2_w5100_socket_command(SOCKET_TCP,W5100_CR_SEND)) return io_failure("send data", SOCKET_TCP);
    g_http.sending = 1; g_http.io_bytes += (uint32_t)length; return (int)length;
}
static int socket_receive(void *ctx, unsigned char *bytes, size_t length)
{
    uint16_t available,pointer;
    uint8_t status;
    (void)ctx;
    if (!g_http.credit) return MBEDTLS_ERR_SSL_WANT_READ;
    /* TLS asks for a whole record in one call chain. End that chain when the
     * slice is over, after at least one read, so the main loop runs again.
     * The updater runs in the safe menu and keeps its longer chain. */
    if (g_http.owner != HTTP_OWNER_UPDATE && g_http.read_calls &&
        microseconds() >= g_http.read_deadline) return MBEDTLS_ERR_SSL_WANT_READ;
    --g_http.credit;
    int count = uthernet2_w5100_read16_stable(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_RX_RSR),&available);
    if (count == UTHERNET2_COUNTER_CHANGING) return MBEDTLS_ERR_SSL_WANT_READ;
    if (count) return io_failure("read RX count", SOCKET_TCP);
    if (!available) {
        if (uthernet2_w5100_socket_status(SOCKET_TCP,&status)) return io_failure("read socket status", SOCKET_TCP);
        if (status == W5100_SR_CLOSED) return io_failure("connection closed", SOCKET_TCP);
        if (status != W5100_SR_CLOSE_WAIT) return MBEDTLS_ERR_SSL_WANT_READ;
        /* FIN may have followed the last packet between the two reads. */
        count = uthernet2_w5100_read16_stable(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_RX_RSR),&available);
        if (count == UTHERNET2_COUNTER_CHANGING) return MBEDTLS_ERR_SSL_WANT_READ;
        if (count) return io_failure("read final RX count", SOCKET_TCP);
        if (!available) return 0;
    }
    if (length > IO_CHUNK) length = IO_CHUNK;
    if (available > length) available = (uint16_t)length;
    if (uthernet2_w5100_read16(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_RX_RD),&pointer) ||
        uthernet2_w5100_socket_ring_read(SOCKET_TCP,pointer,bytes,available) ||
        uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_RX_RD),(uint16_t)(pointer + available)) ||
        uthernet2_w5100_socket_command(SOCKET_TCP,W5100_CR_RECV)) return io_failure("receive data", SOCKET_TCP);
    g_http.io_bytes += available;
    if (g_http.read_calls != UINT8_MAX) ++g_http.read_calls;
    if (g_http.owner == HTTP_OWNER_DOWNLOAD || g_http.owner == HTTP_OWNER_UPDATE ||
        (g_http.owner == HTTP_OWNER_COGS && g_http.download_idle != 0U))
        g_http.download_idle = microseconds() + HTTP_DOWNLOAD_IDLE_US;
    return available;
}
static int body_sink(void *ctx, const uint8_t *data, size_t length)
{
    (void)ctx;
    if (g_http.parser.status >= 300 && g_http.parser.status <= 399 && g_http.parser.location[0]) return 0;
    if (g_http.status.retained) {
        if (length > HTTP_RETAIN_MAX - g_http.ring_count) return -1;
        memcpy(g_http.retained + g_http.ring_count,data,length); g_http.ring_count += length;
    } else {
        const size_t capacity=STREAM_RING;
        if (length > capacity - g_http.ring_count) return 1;
        const size_t at=(g_http.ring_at+g_http.ring_count)&(capacity-1U);
        size_t first=capacity-at;
        if (first>length) first=length;
        memcpy(g_http.stream+at,data,first);
        memcpy(g_http.stream,data+first,length-first);
        g_http.ring_count += length;
    }
    return 0;
}
size_t http_service_read_owned(uint8_t owner, uint8_t *out, size_t capacity)
{
    if (owner != g_http.owner || !out) return 0;
    size_t n = g_http.status.retained ? g_http.ring_count - g_http.read_at : g_http.ring_count;
    if (n > capacity) n = capacity;
    if (g_http.status.retained) { memcpy(out,g_http.retained + g_http.read_at,n); g_http.read_at += n; }
    else {
        const size_t ring_capacity=STREAM_RING;
        size_t first=ring_capacity-g_http.ring_at;
        if (first>n) first=n;
        memcpy(out,g_http.stream+g_http.ring_at,first);
        memcpy(out+first,g_http.stream,n-first);
        g_http.ring_at = (g_http.ring_at + n)&(ring_capacity-1U); g_http.ring_count -= n;
    }
    g_http.consumed += (uint32_t)n;
    return n;
}
size_t http_service_read(uint8_t *out, size_t capacity)
{ return http_service_read_owned(HTTP_OWNER_NONE, out, capacity); }
const uint8_t *http_service_retained_owned(uint8_t owner, size_t *length)
{
    if (owner != g_http.owner) { *length = 0; return NULL; }
    *length = g_http.status.retained ? g_http.ring_count : 0;
    return g_http.retained;
}
const uint8_t *http_service_retained(size_t *length)
{ return http_service_retained_owned(HTTP_OWNER_NONE, length); }
void http_service_status(http_status_t *out)
{
    *out = g_http.status;
    out->crossed_origin = g_http.strip_credentials;
    out->status = g_http.parser.status;
    out->body_bytes = g_http.parser.body_bytes;
    memcpy(out->content_type,g_http.parser.content_type,sizeof(out->content_type));
    out->headers_ready = g_http.parser.headers_ready;
    out->attachment = (uint8_t)(out->headers_ready && g_http.parser.attachment);
    out->content_length_known = (uint8_t)(out->headers_ready && g_http.parser.has_length);
    out->content_length = out->headers_ready ? g_http.parser.content_length : 0;
    if (out->headers_ready)
        memcpy(out->suggested_filename, g_http.parser.suggested_filename, sizeof(out->suggested_filename));
    else out->suggested_filename[0] = '\0';
    out->buffered = (uint32_t)(g_http.status.retained ? g_http.ring_count - g_http.read_at : g_http.ring_count);
    out->elapsed_us = g_http.started ? (http_service_active() ? microseconds() : g_http.completed) - g_http.started : 0;
    if (g_http.crypto_ready) {
        size_t peak,blocks;
        mbedtls_memory_buffer_alloc_max_get(&peak,&blocks); out->tls_heap_peak = (uint32_t)peak;
    }
}

static void prepare_connection(void)
{
    http_parser_init(&g_http.parser, !strcmp(g_http.method, "HEAD"),
                     g_http.status.retained ? HTTP_RETAIN_MAX : UINT32_MAX);
    g_http.status.state = HTTP_S_PREPARE;
}

static int begin_connection(void)
{
    uint8_t random[4];
    int result = wait_for_closed_sockets();
    if (result) return result;
    /* DNS on S1 needs its normal buffers, including after a redirect. */
    if (normal_layout()) return io_failure("set socket buffers", -1);
    g_http.rx_update = 0;
    if (random_bytes(&g_http.drbg,random,sizeof(random))) return HTTP_E_SEED;
    g_http.source_port = (uint16_t)(49152U + ((((unsigned)random[0] << 8) | random[1]) & 16383U));
    g_http.dns_id = (uint16_t)(((unsigned)random[2] << 8) | random[3]);
    g_http.sent = g_http.rx_at = g_http.rx_length = 0; g_http.sending = 0; g_http.connect_at = 0;
    if (!ipv4(g_http.url.host,g_http.peer)) g_http.status.state = HTTP_S_OPEN;
    else {
        if (!(g_http.dns[0] | g_http.dns[1] | g_http.dns[2] | g_http.dns[3])) return HTTP_E_DNS;
        if (uthernet2_write_reg(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_MR),UDP_MODE) ||
            uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_PORT),g_http.source_port) ||
            uthernet2_w5100_socket_command(SOCKET_DNS,W5100_CR_OPEN)) return io_failure("open DNS", SOCKET_DNS);
        g_http.status.state = HTTP_S_DNS_OPEN;
        g_http.dns_deadline = microseconds() + DNS_TIMEOUT;
    }
    return 0;
}
static int cogs_origin_allowed(const http_url_t *url)
{
    static const char *const hosts[] = {
        "a2cogs.com", "disks.a2cogs.com", "github.com",
        "release-assets.githubusercontent.com", "objects.githubusercontent.com",
        "archive.org",
    };
    if (!url->tls || url->port != 443U) return 0;
    for (size_t i = 0; i < sizeof(hosts) / sizeof(hosts[0]); ++i)
        if (!strcmp(url->host, hosts[i])) return 1;
    const size_t host_length = strlen(url->host);
    const char archive_suffix[] = ".archive.org";
    return host_length >= sizeof(archive_suffix) &&
           !strcmp(url->host + host_length - (sizeof(archive_suffix) - 1U), archive_suffix);
}

static int redirect(void)
{
    char target[HTTP_URL_MAX];
    http_url_t next;
    uint16_t status = g_http.parser.status;
    if (status < 300 || status > 399 || !g_http.parser.location[0] || status == 304) return 1;
    if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) return HTTP_E_REDIRECT;
    if (++g_http.redirects > 3U || http_url_resolve(g_http.status.url,g_http.parser.location,target,sizeof(target)) ||
        http_url_parse(target,&next) || (g_http.url.tls && !next.tls)) return HTTP_E_REDIRECT;
    if (g_http.owner == HTTP_OWNER_COGS && !cogs_origin_allowed(&next)) return HTTP_E_REDIRECT;
    if (strcmp(next.host,g_http.url.host) || next.port != g_http.url.port || next.tls != g_http.url.tls) {
        g_http.strip_credentials = 1;
        if (g_http.owner == HTTP_OWNER_NET) g_http.headers[0] = 0;
    }
    if ((status == 303 && strcmp(g_http.method,"HEAD")) || ((status == 301 || status == 302) && !strcmp(g_http.method,"POST"))) {
        strcpy(g_http.method,"GET"); g_http.body_length = 0;
    }
    if (close_socket(SOCKET_TCP)) return HTTP_E_IO;
    mbedtls_ssl_free(&g_http.ssl); mbedtls_ssl_init(&g_http.ssl);
    g_http.url = next; strcpy(g_http.status.url,target);
    if (next.tls) {
        if (!utc_now()) return HTTP_E_TIME;
        if (!g_http.trust_ready) return HTTP_E_TRUST;
    }
    prepare_connection();
    return begin_connection();
}

int http_service_start_owned(const http_request_t *request, uint8_t owner)
{
    http_url_t parsed;
    if (owner > HTTP_OWNER_NET && owner != HTTP_OWNER_UPDATE && owner != HTTP_OWNER_COGS &&
        owner != HTTP_OWNER_WWW)
        return HTTP_E_ARGUMENT;
    if (g_http.owner != HTTP_OWNER_NONE || g_http.owns_eth || http_service_active() || console.active) return HTTP_E_BUSY;
    if (storage_busy || ftp_sd_service_active() || usb_sdd_service_active()) return HTTP_E_STORAGE_BUSY;
    if (!request || !request->url || !request->method || request->body_length > sizeof(g_http.body) ||
        (request->body_length && !request->body) || strlen(request->method) >= sizeof(g_http.method) ||
        (request->headers && strlen(request->headers) >= sizeof(g_http.headers)) ||
        http_url_parse(request->url,&parsed)) return HTTP_E_ARGUMENT;
    if (owner == HTTP_OWNER_COGS && (!cogs_origin_allowed(&parsed) || strcmp(request->method,"GET") ||
                                    request->body_length)) return HTTP_E_ARGUMENT;
    uint64_t generation = g_http.status.seed_generation;
    memset(&g_http.status,0,sizeof(g_http.status));
    g_http.status.seed_generation = generation;
    http_core_accept_gzip(owner == HTTP_OWNER_WWW);
    g_http.url = parsed; strcpy(g_http.status.url,request->url);
    strcpy(g_http.method,request->method);
    strcpy(g_http.headers,request->headers ? request->headers : "");
    g_http.body_length = request->body_length;
    if (request->body_length) memcpy(g_http.body,request->body,request->body_length);
    g_http.status.retained = request->retain != 0;
    g_http.ring_at = g_http.ring_count = g_http.read_at = 0;
    g_http.owner = owner; g_http.consumed = 0; g_http.download_idle = 0;
    g_http.rx_update=g_http.cancel_pending=0;
    g_http.redirects = g_http.strip_credentials = 0;
    g_http.started = microseconds(); g_http.completed = 0; g_http.deadline = g_http.started + REQUEST_TIMEOUT;
    if (owner == HTTP_OWNER_UPDATE && request->retain == 0U) {
        g_http.deadline = g_http.started + HTTP_DOWNLOAD_TOTAL_US;
        g_http.download_idle = g_http.started + HTTP_DOWNLOAD_IDLE_US;
    }
    g_http.status.verify = UINT32_MAX;
    prepare_connection();
    return 0;
}
int http_service_start(const http_request_t *request)
{ return http_service_start_owned(request, HTTP_OWNER_NONE); }

static int step(void)
{
    uint8_t status;
    int result;
    static uint8_t traced_state = 255;
    if (trace_enabled && console.active && traced_state != g_http.status.state) {
        char line[32];traced_state=g_http.status.state;
        (void)snprintf(line,sizeof(line),"state=%u",traced_state);trace(line);
    }
    if (g_http.status.state == HTTP_S_PREPARE) {
        if (g_http.owns_eth) return begin_connection();
        trace("config");
        result = request_config();
        if (result == HTTP_E_IO) return io_failure("read network setup", -1);
        if (result) return result;
        if (g_http.url.tls && !utc_now()) return HTTP_E_TIME;
        if (g_http.url.tls && !g_http.trust_ready) return HTTP_E_TRUST;
        trace("claim");
        if ((result = claim())) return result;
        return begin_connection();
    }
    if (g_http.status.state >= HTTP_S_DNS_OPEN && g_http.status.state <= HTTP_S_DNS_WAIT) {
        if (g_http.status.state == HTTP_S_DNS_OPEN) {
            if (uthernet2_w5100_socket_status(SOCKET_DNS,&status)) return io_failure("read DNS status", SOCKET_DNS);
            if (status == UDP_READY) g_http.status.state = HTTP_S_DNS_SEND;
        } else if (g_http.status.state == HTTP_S_DNS_SEND) {
            uint8_t query[300]; uint16_t pointer;
            result = http_dns_query(g_http.url.host,g_http.dns_id,query,sizeof(query));
            if (result < 0) return HTTP_E_DNS;
            if (uthernet2_write_block(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_DIPR),g_http.dns,4) ||
                uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_DNS,0x10),53) ||
                uthernet2_w5100_read16(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_TX_WR),&pointer) ||
                uthernet2_w5100_socket_ring_write(SOCKET_DNS,pointer,query,(uint16_t)result) ||
                uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_TX_WR),(uint16_t)(pointer + result)) ||
                uthernet2_w5100_socket_command(SOCKET_DNS,W5100_CR_SEND)) return io_failure("send DNS query", SOCKET_DNS);
            g_http.dns_deadline = microseconds() + DNS_TIMEOUT;
            g_http.status.state = HTTP_S_DNS_WAIT;
        } else {
            uint16_t count,pointer;
            uint8_t wire[520], timed_out;
            if ((result = connection_timeout(SOCKET_DNS,&timed_out))) return result;
            if (timed_out) { trace("DNS ARP retry");g_http.status.state = HTTP_S_DNS_SEND;return 0; }
            result = uthernet2_w5100_read16_stable(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_RX_RSR),&count);
            if (result == UTHERNET2_COUNTER_CHANGING) return 0;
            if (result) return io_failure("read DNS count", SOCKET_DNS);
            if (count < 8) {
                if (microseconds() >= g_http.dns_deadline) {
                    trace("DNS reply retry");g_http.status.state = HTTP_S_DNS_SEND;
                }
                return MBEDTLS_ERR_SSL_WANT_READ;
            }
            if (uthernet2_w5100_read16(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_RX_RD),&pointer) ||
                uthernet2_w5100_socket_ring_read(SOCKET_DNS,pointer,wire,8)) return io_failure("read DNS header", SOCKET_DNS);
            unsigned length = ((unsigned)wire[6] << 8) | wire[7];
            if (length > 512U || count < length + 8U) return HTTP_E_DNS;
            if (uthernet2_w5100_socket_ring_read(SOCKET_DNS,(uint16_t)(pointer + 8U),wire + 8,(uint16_t)length) ||
                uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_DNS,W5100_SN_RX_RD),(uint16_t)(pointer + length + 8U)) ||
                uthernet2_w5100_socket_command(SOCKET_DNS,W5100_CR_RECV)) return io_failure("read DNS reply", SOCKET_DNS);
            if (memcmp(wire,g_http.dns,4) || wire[4] || wire[5] != 53) return MBEDTLS_ERR_SSL_WANT_READ;
            if (http_dns_answer(wire + 8,length,g_http.dns_id,g_http.url.host,g_http.peer)) return HTTP_E_DNS;
            if (close_socket(SOCKET_DNS)) return HTTP_E_IO;
            g_http.status.state = HTTP_S_OPEN;
        }
        return 0;
    }
    if (g_http.status.state == HTTP_S_OPEN) {
        if (microseconds() < g_http.connect_at) return MBEDTLS_ERR_SSL_WANT_WRITE;
        if ((result = wait_for_closed_sockets())) return result;
        /* The Apple cannot reach the chip while a request owns it, so the
         * TCP socket takes all 8 KiB of receive memory. DNS, when needed,
         * has finished on the normal map before this point. */
        if (!g_http.rx_update) {
            if (uthernet2_w5100_set_rx_layout(1)) return io_failure("set TCP buffers", -1);
            g_http.rx_update=1;
        }
        /* W5100S 4.3.3: ND sends TCP ACKs immediately instead of waiting for
         * RTR/window growth. */
        const uint8_t mode=W5100_SN_MR_TCP | W5100_SN_MR_ND;
        if (uthernet2_write_reg(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_MR),mode) ||
            uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_PORT),g_http.source_port) ||
            uthernet2_w5100_socket_command(SOCKET_TCP,W5100_CR_OPEN)) return io_failure("open TCP", SOCKET_TCP);
        g_http.status.state = HTTP_S_CONNECT; g_http.sending = 0; return 0;
    }
    if (g_http.status.state == HTTP_S_CONNECT) {
        uint8_t timed_out;
        if (uthernet2_w5100_socket_status(SOCKET_TCP,&status)) return io_failure("read TCP status", SOCKET_TCP);
        if ((result = connection_timeout(SOCKET_TCP,&timed_out))) return result;
        if (timed_out || status == W5100_SR_CLOSED) {
            trace("TCP connect retry");
            if (close_socket(SOCKET_TCP)) return HTTP_E_IO;
            g_http.sending = 0;
            g_http.connect_at = microseconds() + CONNECT_RETRY_US;
            g_http.status.state = HTTP_S_OPEN;return 0;
        }
        if (status == W5100_SR_INIT && !g_http.sending) {
            if (uthernet2_write_block(uthernet2_w5100_socket_reg(SOCKET_TCP,W5100_SN_DIPR),g_http.peer,4) ||
                uthernet2_w5100_write16(uthernet2_w5100_socket_reg(SOCKET_TCP,0x10),g_http.url.port) ||
                uthernet2_w5100_socket_command(SOCKET_TCP,4)) return io_failure("connect TCP", SOCKET_TCP);
            g_http.sending = 1;
        } else if (status == W5100_SR_ESTABLISHED) {
            g_http.sending = 0;
            trace("request build");
            result = http_request_build(&g_http.url,g_http.method,g_http.headers,g_http.body_length,
                                        g_http.strip_credentials,g_http.request,sizeof(g_http.request));
            if (result < 0) return result;
            g_http.request_length = (size_t)result;
            if (g_http.url.tls) {
                static const int suites[] = { MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
                                              MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,0 };
                trace("config free");
                if (trace_enabled) {
                    char line[80];
                    (void)snprintf(line,sizeof(line),"heap=%d key_cert=%08lX ssl=%lu config=%lu",
                        mbedtls_memory_buffer_alloc_verify(),(unsigned long)g_http.config.MBEDTLS_PRIVATE(key_cert),
                        (unsigned long)sizeof(g_http.ssl),(unsigned long)sizeof(g_http.config));
                    trace(line);
                }
                mbedtls_ssl_config_free(&g_http.config); mbedtls_ssl_config_init(&g_http.config);
                trace("config defaults");
                if ((result = mbedtls_ssl_config_defaults(&g_http.config,MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT))) return result;
                mbedtls_ssl_conf_authmode(&g_http.config,MBEDTLS_SSL_VERIFY_REQUIRED);
                mbedtls_ssl_conf_ca_chain(&g_http.config,&g_http.ca,NULL);
                mbedtls_ssl_conf_rng(&g_http.config,random_bytes,&g_http.drbg);
                mbedtls_ssl_conf_ciphersuites(&g_http.config,suites);
                trace("ssl setup");
                if ((result = mbedtls_ssl_setup(&g_http.ssl,&g_http.config)) ||
                    (result = mbedtls_ssl_set_hostname(&g_http.ssl,g_http.url.host))) return result;
                if (g_resume.valid && g_resume.port == g_http.url.port &&
                    !strcmp(g_resume.host,g_http.url.host) &&
                    microseconds() - g_resume.saved_at < SESSION_REUSE_US &&
                    mbedtls_ssl_set_session(&g_http.ssl,&g_resume.session)) {
                    /* Reuse is optional. Go on with a full handshake. */
                    session_forget();
                    if ((result = mbedtls_ssl_session_reset(&g_http.ssl)) ||
                        (result = mbedtls_ssl_set_hostname(&g_http.ssl,g_http.url.host))) return result;
                }
                trace("ssl ready");
                mbedtls_ssl_set_bio(&g_http.ssl,NULL,socket_send,socket_receive,NULL);
                g_http.handshake_started = microseconds(); g_http.status.state = HTTP_S_HANDSHAKE;
            } else { g_http.status.verify = 0; g_http.status.state = HTTP_S_WRITE; }
        }
        return 0;
    }
    if (g_http.status.state == HTTP_S_HANDSHAKE) {
        if (!utc_now()) return HTTP_E_TIME;
        result = mbedtls_ssl_handshake_step(&g_http.ssl);
        if (!result && mbedtls_ssl_is_handshake_over(&g_http.ssl)) {
            g_http.status.verify = mbedtls_ssl_get_verify_result(&g_http.ssl);
            g_http.status.handshake_us += microseconds() - g_http.handshake_started;
            session_forget();
            if (!mbedtls_ssl_get_session(&g_http.ssl,&g_resume.session)) {
                strcpy(g_resume.host,g_http.url.host);
                g_resume.port = g_http.url.port;
                g_resume.saved_at = microseconds();
                g_resume.valid = 1;
            } else {
                mbedtls_ssl_session_free(&g_resume.session);
                mbedtls_ssl_session_init(&g_resume.session);
            }
            g_http.status.state = HTTP_S_WRITE;
        }
        return result;
    }
    if (g_http.status.state == HTTP_S_WRITE) {
        const uint8_t *data;
        size_t length;
        if (g_http.sent < g_http.request_length) {
            data = (const uint8_t *)g_http.request + g_http.sent; length = g_http.request_length - g_http.sent;
        } else { size_t at = g_http.sent - g_http.request_length; data = g_http.body + at; length = g_http.body_length - at; }
        if (!length) { g_http.status.state = HTTP_S_READ; return 0; }
        result = g_http.url.tls ? mbedtls_ssl_write(&g_http.ssl,data,length) : socket_send(NULL,data,length);
        if (result > 0) { g_http.sent += (size_t)result; return 0; }
        return result;
    }
    if (g_http.status.state == HTTP_S_READ) {
        if (g_http.rx_at == g_http.rx_length) {
            result = g_http.url.tls ? mbedtls_ssl_read(&g_http.ssl,g_http.receive,IO_CHUNK) :
                                      socket_receive(NULL,g_http.receive,IO_CHUNK);
            if (result == 0 || result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                if (http_parser_eof(&g_http.parser) != HTTP_COMPLETE) return HTTP_FORMAT;
                result = redirect(); if (result == 1) finish(0); return result < 0 ? result : 0;
            }
            if (result < 0) return result;
            g_http.rx_at = 0; g_http.rx_length = (size_t)result;
        }
        size_t used;
        result = http_parser_feed(&g_http.parser,g_http.receive + g_http.rx_at,g_http.rx_length - g_http.rx_at,&used,body_sink,NULL);
        g_http.rx_at += used;
        if (result == HTTP_PAUSED) return MBEDTLS_ERR_SSL_WANT_READ;
        if (result == HTTP_COMPLETE) { result = redirect(); if (result == 1) finish(0); return result < 0 ? result : 0; }
        return result;
    }
    return 0;
}

void http_service_console_begin(uint32_t uart)
{
    console.active = 1;
    console.uart = uart;
    mbedtls_sha256_init(&console.hash);
    (void)mbedtls_sha256_starts(&console.hash, 0);
}
static void console_poll(void)
{
    uint8_t bytes[512];
    size_t n;
    if (!console.active) return;
    for (unsigned i=0;i<8 && (n = http_service_read(bytes,sizeof(bytes))) != 0;++i)
        (void)mbedtls_sha256_update(&console.hash,bytes,n);
    if (!http_service_active() && (g_http.status.retained ?
        g_http.read_at == g_http.ring_count : !g_http.ring_count)) {
        http_status_t status;
        uint8_t hash[32]; char line[512];
        http_service_status(&status);
        (void)mbedtls_sha256_finish(&console.hash,hash);
        (void)snprintf(line,sizeof(line),"[http-result] rc=%d verify=0x%08lX status=%u body=%lu handshake_us=%llu elapsed_us=%llu step_max_us=%lu slice_max_us=%lu tls_heap_peak=%lu seed_generation=%llu\r\n",
            status.result,(unsigned long)status.verify,status.status,(unsigned long)status.body_bytes,
            (unsigned long long)status.handshake_us,(unsigned long long)status.elapsed_us,
            (unsigned long)status.max_step_us,(unsigned long)status.max_slice_us,(unsigned long)status.tls_heap_peak,
            (unsigned long long)status.seed_generation);
        uart_puts(console.uart,line); uart_puts(console.uart,"[http-sha256] ");
        for (unsigned i=0;i<32;++i) { (void)snprintf(line,sizeof(line),"%02x",hash[i]); uart_puts(console.uart,line); }
        uart_puts(console.uart,"\r\n[http] done\r\n");
        mbedtls_sha256_free(&console.hash); console.active = 0;
    }
}
static void poll_http(uint32_t max_us)
{
    if (!http_service_active() && g_http.status.ethernet_restore_pending &&
        !release_ethernet() && g_http.cancel_pending) {
        g_http.ring_count=g_http.read_at=0;
        g_http.owner=HTTP_OWNER_NONE;g_http.download_idle=0;g_http.cancel_pending=0;
    }
    if (http_service_active()) {
        uint64_t start = microseconds();
        unsigned slice=SLICE_US;
        if (max_us && max_us<slice) slice=max_us;
        g_http.credit = IO_CALLS;
        g_http.read_calls = 0;
        g_http.read_deadline = start + slice;
        for (unsigned i=0;i<SLICE_STEPS && http_service_active();++i) {
            uint64_t before = microseconds();
            uint8_t old_state = g_http.status.state;
            uint32_t bytes = g_http.io_bytes;
            if (before >= g_http.deadline || (g_http.download_idle && before >= g_http.download_idle)) {
                finish(old_state >= HTTP_S_DNS_OPEN && old_state <= HTTP_S_CONNECT ?
                       HTTP_E_NETWORK_NOT_READY : HTTP_E_TIMEOUT);
                break;
            }
            int result = step();
            maximum(&g_http.status.max_step_us,microseconds() - before);
            if (result < 0 && result != MBEDTLS_ERR_SSL_WANT_READ && result != MBEDTLS_ERR_SSL_WANT_WRITE && result != MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS) { finish(result); break; }
            if ((result == MBEDTLS_ERR_SSL_WANT_READ || result == MBEDTLS_ERR_SSL_WANT_WRITE) &&
                (g_http.io_bytes == bytes || !g_http.credit)) break;
            if (old_state < HTTP_S_HANDSHAKE || microseconds() - start >= slice) break;
        }
        maximum(&g_http.status.max_slice_us,microseconds() - start);
    }
}
void http_service_poll(void)
{
    poll_http(0U);
    console_poll();
    http_bench_poll();
}
void http_service_poll_budget(uint32_t max_us)
{
    if (max_us && g_http.owner==HTTP_OWNER_UPDATE) poll_http(max_us);
}

#ifdef APPLETINI_HTTP_DIAGNOSTICS
static int hex(char c)
{ if (c>='0'&&c<='9') return c-'0'; if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1; }
#endif
int http_service_command(int argc, char **argv, uint32_t uart)
{
    char line[360];
    int result = 0;
    if (argc < 1 || strcmp(argv[0],"http")) return 0;
    if (argc == 2 && !strcmp(argv[1],"cancel")) {
        if (g_http.owner != HTTP_OWNER_NONE) uart_puts(uart,"[http] busy\r\n");
        else { http_bench_cancel();http_service_cancel(); }
        return 1;
    }
    if (argc == 2 && !strcmp(argv[1],"status")) {
        http_status_t status;http_service_status(&status);
        if (status.io_operation || status.cleanup_operation) {
            (void)snprintf(line, sizeof(line),
                "[http-io] operation=%s socket=%d cleanup=%s socket=%d pending=%u\r\n",
                status.io_operation ? status.io_operation : "ok", status.io_operation ? status.io_socket : -1,
                status.cleanup_operation ? status.cleanup_operation : "ok",
                status.cleanup_operation ? status.cleanup_socket : -1, status.ethernet_restore_pending);
            uart_puts(uart, line);
        }
        (void)snprintf(line,sizeof(line),"[http-status] state=%u result=%d verify=0x%08lX status=%u bytes=%lu step_max_us=%lu slice_max_us=%lu heap_peak=%lu utc=%lu rtc_offset=%d crypto=%u trust=%u seed_generation=%llu dns=%u.%u.%u.%u\r\n",
            status.state,status.result,(unsigned long)status.verify,status.status,(unsigned long)status.body_bytes,
            (unsigned long)status.max_step_us,(unsigned long)status.max_slice_us,(unsigned long)status.tls_heap_peak,
            (unsigned long)utc_now(),rtc_offset,g_http.crypto_ready,g_http.trust_ready,
            (unsigned long long)status.seed_generation,g_http.dns[0],g_http.dns[1],g_http.dns[2],g_http.dns[3]);
        uart_puts(uart,line);
        (void)snprintf(line,sizeof(line),"[http-json] slice_max_us=%lu boot_prepare_us=%lu ready=%u prepare_error=%d stack_used_upper=%lu stack_guard=512\r\n",(unsigned long)net_service_json_max_us(),(unsigned long)prepare_us,boot_prepared,prepare_error,(unsigned long)stack_used_upper());
        uart_puts(uart,line);
        http_entropy_stats_t noise;
        http_entropy_status(&noise);
        (void)snprintf(line,sizeof(line),"[http-entropy] source=experimental-xadc auto_created=%u result=%s samples=%lu changes=%lu min=%u max=%u max_repeat=%u max_symbol=%u elapsed_us=%lu\r\n",
            seed_autoprovisioned, (noise.samples || noise.result) ? http_entropy_result_name(noise.result) : "not-run",
            (unsigned long)noise.samples,(unsigned long)noise.changes,noise.min_raw,noise.max_raw,
            noise.max_repeat,noise.max_symbol_count,(unsigned long)noise.elapsed_us);
        uart_puts(uart,line);return 1;
    }
    if (g_http.owner != HTTP_OWNER_NONE || http_service_active() || console.active || http_bench_active() || storage_busy || ftp_sd_service_active() || usb_sdd_service_active()) { uart_puts(uart,"[http] busy\r\n"); return 1; }
#ifdef APPLETINI_HTTP_BENCH
    if(argc==3&&!strcmp(argv[1],"stress")) {
        char *end;unsigned long seconds=strtoul(argv[2],&end,10);
        result=*end||seconds>600U?HTTP_E_ARGUMENT:http_bench_stress_start((unsigned)seconds,uart);
        (void)snprintf(line,sizeof(line),"[http-stress] armed rc=%d\r\n",result);uart_puts(uart,line);return 1;
    }
    if (argc == 3 && !strcmp(argv[1], "bench")) {
        result = http_bench_start(argv[2], uart);
        (void)snprintf(line,sizeof(line),"[http-bench] armed rc=%d\r\n",result);
        uart_puts(uart,line); return 1;
    }
#endif
#ifdef APPLETINI_HTTP_DIAGNOSTICS
    if (argc==3 && !strcmp(argv[1],"trace")) {trace_enabled=!strcmp(argv[2],"on");uart_puts(uart,"[http] trace set\r\n");return 1;}
    if (argc==2 && !strcmp(argv[1],"prepare")) {
        crypto_reset();
        result=http_service_boot_prepare();
        (void)snprintf(line,sizeof(line),"[http] prepare rc=%d us=%lu\r\n",result,(unsigned long)prepare_us);uart_puts(uart,line);return 1;
    }
    if (argc==2 && !strcmp(argv[1],"net")) {
        uthernet2_test_result_t net;
        if (uthernet2_claim(ETH_DIAG)) { uart_puts(uart, "[http-net] busy\r\n"); return 1; }
        if (!uthernet2_test_owned(&net)) { (void)snprintf(line,sizeof(line),"[http-net] link=%u ip=%u.%u.%u.%u gateway=%u.%u.%u.%u\r\n",net.link_up,
            net.config.ip[0],net.config.ip[1],net.config.ip[2],net.config.ip[3],net.config.gateway[0],net.config.gateway[1],net.config.gateway[2],net.config.gateway[3]);uart_puts(uart,line); }
        for (unsigned group=0;group<3;++group) {
            uint8_t bytes[64];uint16_t base=group?uthernet2_w5100_socket_reg((uint8_t)(group-1),0):0;
            size_t count=group?64:32;
            if(uthernet2_read_block(base,bytes,(uint16_t)count)) {uart_puts(uart,"[http-net] register read failed\r\n");continue;}
            (void)snprintf(line,sizeof(line),"[http-net-reg] %04X:",base);uart_puts(uart,line);
            for(size_t i=0;i<count;++i){(void)snprintf(line,sizeof(line)," %02X",bytes[i]);uart_puts(uart,line);}
            uart_puts(uart,"\r\n");
        }
        uthernet2_release(ETH_DIAG);
        return 1;
    }
#endif
#ifdef APPLETINI_HTTP_DIAGNOSTICS
    if (argc == 2 && !strcmp(argv[1],"erase-test-provisioning")) {
        if (ensure_fs()) { uart_puts(uart,"[http] SD filesystem unavailable\r\n"); return 1; }
        crypto_reset();
        for (unsigned i = 0; i < 2; ++i) {
            FRESULT removed = f_unlink(seed_paths[i]);
            if (removed != FR_OK && removed != FR_NO_FILE) result = HTTP_E_SEED;
        }
        (void)snprintf(line,sizeof(line),"[http] erase-test-provisioning rc=%d\r\n",result);
        uart_puts(uart,line); return 1;
    }
    if (argc == 3 && !strcmp(argv[1],"provision")) {
        if (ensure_fs()) { uart_puts(uart,"[http] SD filesystem unavailable\r\n"); return 1; }
        uint8_t seed[HTTP_SEED_BYTES], record[HTTP_SEED_RECORD];
        FILINFO info;
        if (strlen(argv[2]) != HTTP_SEED_BYTES * 2U || f_stat(seed_paths[0],&info) != FR_NO_FILE ||
            f_stat(seed_paths[1],&info) != FR_NO_FILE) result = HTTP_E_SEED;
        else {
            for (unsigned i=0;i<HTTP_SEED_BYTES;++i) {
                int high=hex(argv[2][i*2]),low=hex(argv[2][i*2+1]);
                if (high<0||low<0) { result=HTTP_E_ARGUMENT;break; }
                seed[i]=(uint8_t)(high*16+low);
            }
            if (!result) {
                http_seed_encode(record,1,seed);
                result = seed_write(NULL,0,record,sizeof(record)) || seed_write(NULL,1,record,sizeof(record)) ? HTTP_E_SEED : 0;
            }
        }
        mbedtls_platform_zeroize(argv[2],strlen(argv[2]));
        mbedtls_platform_zeroize(seed,sizeof(seed)); mbedtls_platform_zeroize(record,sizeof(record));
        (void)snprintf(line,sizeof(line),"[http] provision rc=%d\r\n",result); uart_puts(uart,line); return 1;
    }
#endif
    if (argc == 4 && !strcmp(argv[1],"config")) {
        if (ensure_fs()) { uart_puts(uart,"[http] SD filesystem unavailable\r\n"); return 1; }
        uint8_t bytes[8]={'N',1}; char *end;
        long offset=strtol(argv[3],&end,10);
        if (*end || offset < -840 || offset > 840 || ipv4(argv[2],bytes+2)) result=HTTP_E_ARGUMENT;
        else { bytes[6]=(uint8_t)offset;bytes[7]=(uint8_t)((uint16_t)offset>>8);result=file_write("0:/ATNET.CFG",bytes,sizeof(bytes)); }
        if (!result) { result=load_config();if (!result && prepare_error==HTTP_E_ARGUMENT) prepare_error=HTTP_E_SEED; }
        (void)snprintf(line,sizeof(line),"[http] config rc=%d\r\n",result);uart_puts(uart,line);return 1;
    }
    if ((argc == 3 && (!strcmp(argv[1],"get") || !strcmp(argv[1],"retain"))) || (argc == 4 && !strcmp(argv[1],"post"))) {
        http_request_t request={argv[2],argc==4?"POST":"GET",argc==4?"Content-Type: application/json\r\n":"",
                                argc==4?(const uint8_t *)argv[3]:NULL,argc==4?strlen(argv[3]):0,!strcmp(argv[1],"retain")};
        result=http_service_start(&request);
        if (!result) http_service_console_begin(uart);
        (void)snprintf(line,sizeof(line),"[http] start rc=%d\r\n",result);uart_puts(uart,line);return 1;
    }
    uart_puts(uart,"usage: http status | config <DNS IPv4> <RTC UTC offset minutes> | get <URL> | post <URL> <JSON> | cancel\r\n");
    return 1;
}
#endif
