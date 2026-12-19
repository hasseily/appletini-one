#ifndef HTTP_SERVICE_H
#define HTTP_SERVICE_H
#include <stddef.h>
#include <stdint.h>
#include "http_core.h"

enum { HTTP_S_IDLE, HTTP_S_PREPARE, HTTP_S_DNS_OPEN, HTTP_S_DNS_SEND, HTTP_S_DNS_WAIT,
       HTTP_S_OPEN, HTTP_S_CONNECT, HTTP_S_HANDSHAKE, HTTP_S_WRITE, HTTP_S_READ,
       HTTP_S_DONE, HTTP_S_FAILED };
enum { HTTP_E_BUSY = -100, HTTP_E_ARGUMENT = -101, HTTP_E_IO = -102,
       HTTP_E_TIME = -103, HTTP_E_SEED = -104, HTTP_E_TRUST = -105,
       HTTP_E_DNS = -106, HTTP_E_TIMEOUT = -107, HTTP_E_CANCELLED = -108,
       HTTP_E_REDIRECT = -109, HTTP_E_STORAGE_BUSY = -110,
       HTTP_E_NETWORK_NOT_READY = -111 };
enum { HTTP_OWNER_NONE, HTTP_OWNER_NET, HTTP_OWNER_DOWNLOAD, HTTP_OWNER_UPDATE, HTTP_OWNER_COGS,
       HTTP_OWNER_WWW };
/* Body ring and largest single socket read, for every client. */
#define HTTP_STREAM_BYTES (128U * 1024U)
#define HTTP_IO_BYTES     4096U
typedef struct {
    const char *url, *method, *headers;
    const uint8_t *body;
    size_t body_length;
    uint8_t retain;
} http_request_t;
typedef struct {
    uint8_t state, retained, crossed_origin;
    uint16_t status;
    int result;
    uint32_t verify, body_bytes, buffered, max_step_us, max_slice_us, tls_heap_peak;
    uint64_t handshake_us, elapsed_us, seed_generation;
    char url[HTTP_URL_MAX];
    char content_type[128];
    uint8_t headers_ready, attachment, content_length_known;
    uint32_t content_length;
    char suggested_filename[HTTP_FILENAME_MAX];
    /* Ethernet remains isolated from the Apple until normal RX map restores. */
    uint8_t ethernet_restore_pending;
    const char *io_operation, *cleanup_operation;
    int8_t io_socket, cleanup_socket; /* -1 for a controller-wide operation. */
} http_status_t;

#ifdef APPLETINI_HTTP_SERVICE
/* Run once during boot, before Apple release. Missing seed pairs can use the
 * experimental XADC collector. No sampling, seed sync or CA parsing belongs
 * to the live request poll. Files changed later require a reboot. */
int http_service_boot_prepare(void);
int http_service_start(const http_request_t *request);
/* Foreground ownership survives HTTP completion until drained/released.
 * Legacy start/read/cancel use NONE and cannot disturb NET/DOWNLOAD. */
int http_service_start_owned(const http_request_t *request, uint8_t owner);
size_t http_service_read_owned(uint8_t owner, uint8_t *out, size_t capacity);
const uint8_t *http_service_retained_owned(uint8_t owner, size_t *length);
int http_service_cancel_owned(uint8_t owner);
int http_service_release_owned(uint8_t owner);
uint8_t http_service_getowner(void);
/* Keep the physical Ethernet slot disabled while its NIC is owned, while
 * remembering the latest configured enable bit for eventual restoration. */
uint32_t http_service_filter_slot_mask(uint32_t desired);
/* Atomically take an unread final 2xx NET stream, including buffered bytes.
 * No HTTP request is restarted. DOWNLOAD has a 30s idle / 24h total limit. */
int http_service_handoff_download(void);
/* CoGS retains its private owner after claiming an unread HTTPS stream. */
int http_service_handoff_download_owned(uint8_t owner);
void http_service_poll(void);
/* Extra safe-menu pump: UPDATE owner only, clamps its slice to max_us.
 * Zero does no work. One hardware/crypto operation can finish after the cap. */
void http_service_poll_budget(uint32_t max_us);
void http_service_cancel(void);
void http_service_storage_busy(int busy);
int http_service_active(void);
size_t http_service_read(uint8_t *out, size_t capacity);
const uint8_t *http_service_retained(size_t *length);
void http_service_status(http_status_t *out);
void http_service_clock(unsigned year, unsigned month, unsigned day,
                         unsigned hour, unsigned minute, unsigned second, int valid);
int http_service_command(int argc, char **argv, uint32_t uart);
void http_service_console_begin(uint32_t uart);
#else
static inline int http_service_boot_prepare(void) { return 0; }
static inline void http_service_poll(void) {}
static inline void http_service_poll_budget(uint32_t us) { (void)us; }
static inline int http_service_active(void) { return 0; }
static inline uint32_t http_service_filter_slot_mask(uint32_t mask) { return mask; }
static inline void http_service_storage_busy(int busy) { (void)busy; }
static inline void http_service_clock(unsigned y,unsigned m,unsigned d,unsigned h,unsigned n,unsigned s,int v)
{ (void)y;(void)m;(void)d;(void)h;(void)n;(void)s;(void)v; }
static inline int http_service_command(int c,char **a,uint32_t u) { (void)c;(void)a;(void)u;return 0; }
#endif
#endif
