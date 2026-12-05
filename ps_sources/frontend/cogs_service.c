#ifdef APPLETINI_HTTP_SERVICE
#include "cogs_service.h"

#include "http_download.h"
#include "http_service.h"
#include "../lib/uart.h"

#include <stdio.h>
#include <string.h>

enum { P_IDLE, P_PAGE_START, P_PAGE_READ, P_IMAGE_START, P_IMAGE_READ,
       P_IMAGE_WRITE, P_HTTP_CLEANUP };

#define COGS_MAX_SOURCE_PAGES 256U
#define COGS_MAX_GAMES 256U

static cogs_catalog_page_t catalog;
static cogs_catalog_page_t incoming;
static cogs_catalog_entry_t games[COGS_MAX_GAMES];
static cogs_service_status_t status;
static uint16_t source_page;
static uint16_t source_pages;
static uint16_t game_count;
static uint8_t selected_row;
static uint8_t phase;
static uint8_t phase_after_cleanup;
static uint8_t page_retried;
static uint8_t cancel_requested;
static uint8_t cache_ready;

int cogs_service_active(void)
{
    return phase != P_IDLE;
}

const cogs_catalog_page_t *cogs_service_page(void)
{
    return &catalog;
}

const cogs_service_status_t *cogs_service_status(void)
{
    return &status;
}

static void set_status(uint8_t state, const char *detail)
{
    status.state = state;
    (void)snprintf(status.detail, sizeof(status.detail), "%s", detail);
}

static void show_page(uint16_t page)
{
    const unsigned offset = (page - 1U) * COGS_PAGE_CAPACITY;
    const unsigned remaining = game_count - offset;
    catalog.count = (uint8_t)(remaining < COGS_PAGE_CAPACITY ? remaining : COGS_PAGE_CAPACITY);
    memcpy(catalog.entries, &games[offset], catalog.count * sizeof(games[0]));
    status.page = catalog.pages != 0U ? page : 0U;
    status.received = status.total = status.bytes_per_second = 0U;
    set_status(COGS_READY, catalog.count != 0U ? "Choose a game to download" :
                                               "No 8-bit game disks");
}

int cogs_service_browse_first(void)
{
    if (cogs_service_active()) {
        return -1;
    }
    if (cache_ready) {
        show_page(1U);
        return 0;
    }
    source_page = 1U;
    page_retried = 0U;
    source_pages = game_count = 0U;
    cancel_requested = 0U;
    status.received = status.total = status.bytes_per_second = 0U;
    phase = P_PAGE_START;
    set_status(COGS_LOADING, "Loading games: 0%");
    return 0;
}

int cogs_service_browse(uint16_t page)
{
    if (cogs_service_active() || !cache_ready || page == 0U || page > catalog.pages) {
        return -1;
    }
    show_page(page);
    return 0;
}

int cogs_service_download(uint8_t row)
{
    if (cogs_service_active() || row >= catalog.count) {
        return -1;
    }
    selected_row = row;
    cancel_requested = 0U;
    status.received = status.bytes_per_second = 0U;
    status.total = catalog.entries[row].bytes;
    phase = P_IMAGE_START;
    set_status(COGS_DOWNLOADING, "Connecting to the disk image host");
    return 0;
}

void cogs_service_cancel(void)
{
    cancel_requested = 1U;
}

static void release_http_to(uint8_t next)
{
    phase = next;
    if (http_service_getowner() == HTTP_OWNER_COGS &&
        http_service_cancel_owned(HTTP_OWNER_COGS) != 0 &&
        http_service_getowner() == HTTP_OWNER_COGS) {
        phase_after_cleanup = next;
        phase = P_HTTP_CLEANUP;
        if (next == P_PAGE_START)
            (void)snprintf(status.detail, sizeof(status.detail),
                           "Waiting for Ethernet before page %u", (unsigned)source_page);
    }
}

static void release_http(void)
{
    release_http_to(P_IDLE);
}

static void finish(uint8_t state, const char *detail)
{
    set_status(state, detail);
    release_http();
}

static void transport_error(const char *what, unsigned code, int result)
{
    status.state = COGS_FAILED;
    if (code != 0U && (code < 200U || code >= 300U)) {
        (void)snprintf(status.detail, sizeof(status.detail), "%s HTTP %u", what, code);
    } else {
        (void)snprintf(status.detail, sizeof(status.detail), "%s failed (%d)", what, result);
    }
    release_http();
}

static void start_http(const char *url, uint8_t retain, uint8_t next)
{
    static const char catalog_headers[] = "Accept: application/json\r\n";
    static const char image_headers[] = "Referer: https://a2cogs.com/browse/\r\n";
    const http_request_t request = {url, "GET", retain ? catalog_headers : image_headers,
                                    NULL, 0U, retain};
    const int result = http_service_start_owned(&request, HTTP_OWNER_COGS);
    if (result != 0) {
        transport_error("CoGS connection", 0U, result);
        return;
    }
    phase = next;
}

static void read_catalog(void)
{
    size_t length = 0U;
    const uint8_t *data = http_service_retained_owned(HTTP_OWNER_COGS, &length);
    if (data == NULL || cogs_catalog_parse(data, length, &incoming) != 0 ||
        source_page > incoming.pages || (source_pages != 0U && source_pages != incoming.pages)) {
        finish(COGS_FAILED, "Invalid CoGS catalog page");
        return;
    }
    const unsigned new_count = (unsigned)game_count + incoming.count;
    if (incoming.pages > COGS_MAX_SOURCE_PAGES || new_count > COGS_MAX_GAMES) {
        finish(COGS_FAILED, "CoGS catalog exceeds the browser limit");
        return;
    }
    source_pages = incoming.pages;
    page_retried = 0U;
    memcpy(&games[game_count], incoming.entries, incoming.count * sizeof(games[0]));
    game_count = (uint16_t)new_count;

    if (source_page < source_pages) {
        /* The provider's page count means nothing to the user: most rows are
         * filtered out. Show the share of the catalog that has arrived. */
        (void)snprintf(status.detail, sizeof(status.detail), "Loading games: %u%%",
                       (unsigned)source_page * 100U / (unsigned)source_pages);
        ++source_page;
        release_http_to(P_PAGE_START);
        return;
    }
    catalog.pages = (uint16_t)((game_count + COGS_PAGE_CAPACITY - 1U) / COGS_PAGE_CAPACITY);
    cache_ready = 1U;
    show_page(1U);
    release_http();
}

static void catalog_transport_error(const http_status_t *response)
{
    const char *operation = response->io_operation ? response->io_operation : "request";
    char socket[12] = "";
    char log[160];
    if (response->io_operation && response->io_socket >= 0)
        (void)snprintf(socket, sizeof(socket), " S%d", response->io_socket);
    (void)snprintf(log, sizeof(log), "[CoGS] page=%u result=%d operation=%s%s cleanup=%s socket=%d pending=%u\r\n",
                   (unsigned)source_page, response->result, operation, socket,
                   response->cleanup_operation ? response->cleanup_operation : "ok",
                   response->cleanup_operation ? response->cleanup_socket : -1,
                   response->ethernet_restore_pending);
    uart_puts(UART0_BASE, log);
    if (page_retried) {
        status.state = COGS_FAILED;
        (void)snprintf(status.detail, sizeof(status.detail), "Page %u %s%s (%d)",
                       (unsigned)source_page, operation, socket, response->result);
        release_http();
        return;
    }
    page_retried = 1U;
    (void)snprintf(status.detail, sizeof(status.detail), "Retrying catalog page %u", (unsigned)source_page);
    release_http_to(P_PAGE_START);
}

static void begin_image(const http_status_t *response)
{
    const cogs_catalog_entry_t *entry = &catalog.entries[selected_row];
    http_url_t url;
    char name[HTTP_DOWNLOAD_NAME_MAX];
    if (http_url_parse(entry->url, &url) != 0) {
        finish(COGS_FAILED, "Invalid disk image URL");
        return;
    }
    const char *end = url.path + strcspn(url.path, "?");
    const char *extension = end;
    while (extension > url.path && extension[-1] != '/' && extension[-1] != '.') {
        --extension;
    }
    if (extension > url.path && extension[-1] == '.') {
        --extension;
    }
    const size_t extension_length = *extension == '.' ? (size_t)(end - extension) : 0U;
    if (extension_length == 0U || extension_length > 4U ||
        strncmp(response->content_type, "text/html", 9U) == 0 ||
        strncmp(response->content_type, "application/json", 16U) == 0) {
        finish(COGS_FAILED, "Response is not a disk image");
        return;
    }
    (void)snprintf(name, sizeof(name), "%s%.*s", entry->title, (int)extension_length, extension);
    const int result = http_download_begin_cogs(response, name, entry->bytes);
    if (result != 0) {
        transport_error("CoGS download", 0U, result);
        return;
    }
    phase = P_IMAGE_WRITE;
    set_status(COGS_DOWNLOADING, "Saving to _software/CoGS");
}

static void poll_image_writer(uint8_t allowed)
{
    if (!allowed || cancel_requested) {
        http_download_cogs_cancel();
    } else {
        http_download_cogs_poll();
    }
    http_download_status_t download;
    http_download_cogs_status(&download);
    status.received = download.written;
    if (http_service_getowner() == HTTP_OWNER_COGS) {
        static http_status_t source;
        http_service_status(&source);
        if (source.elapsed_us != 0U) {
            const uint64_t rate = (uint64_t)download.written * 1000000ULL / source.elapsed_us;
            status.bytes_per_second = rate > UINT32_MAX ? UINT32_MAX : (uint32_t)rate;
        }
    }
    if (http_download_cogs_active()) {
        if (download.state != HTTP_DL_WRITING) {
            set_status(COGS_DOWNLOADING, "Waiting for SD cleanup");
        }
        return;
    }
    if (download.state == HTTP_DL_DONE) {
        status.state = COGS_SAVED;
        (void)snprintf(status.detail, sizeof(status.detail), COGS_SAVED_PREFIX "%s",
                       http_download_cogs_path());
        release_http();
    } else if (cancel_requested || download.state == HTTP_DL_CANCELLED) {
        finish(COGS_READY, "Download cancelled");
    } else {
        transport_error("CoGS SD download", 0U, download.result);
    }
}

void cogs_service_poll(uint8_t allowed)
{
    if (phase == P_IDLE) {
        return;
    }
    if (phase == P_HTTP_CLEANUP) {
        if (phase_after_cleanup == P_PAGE_START && (cancel_requested || !allowed)) {
            finish(catalog.count != 0U ? COGS_READY : COGS_IDLE, "CoGS request cancelled");
        } else {
            release_http_to(phase_after_cleanup);
        }
        return;
    }
    if (phase == P_IMAGE_WRITE) {
        poll_image_writer(allowed);
        return;
    }
    if (cancel_requested) {
        finish(catalog.count != 0U ? COGS_READY : COGS_IDLE, "CoGS request cancelled");
        return;
    }
    if (!allowed) {
        finish(COGS_FAILED, "CoGS needs an idle card and Ethernet with an IP address");
        return;
    }
    if (phase == P_PAGE_START) {
        char url[96];
        (void)snprintf(url, sizeof(url),
                       "https://a2cogs.com/disks/search?q=&p=%u&cat=G&host=8", (unsigned)source_page);
        start_http(url, 1U, P_PAGE_READ);
        return;
    }
    if (phase == P_IMAGE_START) {
        start_http(catalog.entries[selected_row].url, 0U, P_IMAGE_READ);
        return;
    }
    if (http_service_getowner() != HTTP_OWNER_COGS) {
        transport_error("CoGS connection", 0U, HTTP_E_BUSY);
        return;
    }

    http_status_t response;
    http_service_status(&response);
    if (phase == P_PAGE_READ && response.state == HTTP_S_FAILED && response.status < 400U &&
        (response.result == HTTP_E_IO || response.result == HTTP_E_TIMEOUT)) {
        catalog_transport_error(&response);
    } else if (response.state == HTTP_S_FAILED ||
        (response.headers_ready && response.status >= 400U) ||
        (response.state == HTTP_S_DONE && response.status != 200U)) {
        transport_error("CoGS server", response.status, response.result);
    } else if (phase == P_PAGE_READ && response.state == HTTP_S_DONE) {
        read_catalog();
    } else if (phase == P_IMAGE_READ && response.headers_ready && response.status == 200U) {
        begin_image(&response);
    }
}
#endif
