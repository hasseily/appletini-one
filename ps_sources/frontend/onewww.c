/* ONEWWW service, CPU0 side. See onewww.h. */
#include "onewww.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../lib/lodepng.h"
#include "apple_fb_handoff.h"
#include "compositor.h"
#include "http_service.h"
#include "net_image.h"
#include "onewww_cookie.h"
#include "onewww_dom.h"
#include "onewww_render.h"
#include "onewww_task.h"
#include "timer_us.h"

#define OP_OPEN  1U
#define OP_CLOSE 2U
#define OP_KEY   3U
#define OP_MOUSE 4U
#define SP_OK     0x00U
#define SP_BADCTL 0x21U
#define SP_BUSY   0x2FU
#define STEP_ROWS 32
#define PAGE_STEP ((int32_t)ONEWWW_PAGE_VIEW - STEP_ROWS)
#define BODY_MAX  (4U * 1024U * 1024U)
#define PAGE_MAX  (16U * 1024U * 1024U)     /* a page after gzip */
#define HISTORY   16U

/* The layout runs for this time, then the main loop gets a turn. */
#define SLICE_US  3000U
/* While a page grows, show it this often. */
#define GROW_US   300000U

enum { M_CLOSED, M_VIEW, M_INPUT, M_LOADING, M_LAYOUT, M_SHEETS, M_FIELD };

static const char s_request_headers[] =
    "User-Agent: Mozilla/5.0 (compatible; ONEWWW/1.0; Appletini; Apple II)\r\n"
    "Accept: text/html,text/plain;q=0.9,*/*;q=0.5\r\n"
    "Accept-Language: en\r\n";

static const char s_image_headers[] =
    "User-Agent: Mozilla/5.0 (compatible; ONEWWW/1.0; Appletini; Apple II)\r\n"
    "Accept: image/png,image/jpeg,image/gif;q=0.9,*/*;q=0.1\r\n";

static const char s_post_headers[] =
    "User-Agent: Mozilla/5.0 (compatible; ONEWWW/1.0; Appletini; Apple II)\r\n"
    "Accept: text/html,text/plain;q=0.9,*/*;q=0.5\r\n"
    "Accept-Language: en\r\n"
    "Content-Type: application/x-www-form-urlencoded\r\n";

static void task_stop(void);
static int body_add(const uint8_t *piece, size_t n, size_t limit);

/* The picture on the screen: the compositor reads it in place of the
 * Apple picture (apple_fb_reader_override). */
static uint32_t s_frame[ONEWWW_FRAME_PIXELS];
static struct {
    uint8_t mode, dirty, release, owner, push, pointer, buttons;
    uint8_t shown;                  /* the compositor shows s_frame */
    uint8_t abort, closing;         /* stop the layout task */
    uint64_t slice_start, grow_shown;
    http_status_t done;             /* the response that the task works on */
    char old_url[HTTP_URL_MAX];     /* the page before, for the history */
    uint32_t old_top;
    unsigned sheet;                 /* style sheet in work */
    uint8_t sheet_loading, sheet_loads;
    uint64_t sheet_started;
    /* A form: the field that the user types in, and the data of a POST
     * that the next request sends. */
    int field;
    char post[2048];
    uint8_t post_next;
    /* Pictures: they come after the page shows. */
    uint8_t image_active, image_loading, image_loads;
    unsigned image, image_new;
    uint64_t image_started, image_laid;
    uint32_t top, restore_top;
    int32_t selected, px, py;
    char url[HTTP_URL_MAX];         /* the shown page; "" is the home page */
    char pending[HTTP_URL_MAX];     /* the page that is loading */
    char fragment[128];
    char input[HTTP_URL_MAX];
    uint32_t input_length;
    char message[200];
    uint8_t *body;
    size_t body_length, body_capacity;
    uint16_t body_status;
    uint32_t progress;
    char history[HISTORY][HTTP_URL_MAX];
    uint32_t history_top[HISTORY];
    uint32_t history_count;
} s;

/* ---- View -------------------------------------------------------------- */

static int32_t top_max(void)
{
    const uint32_t rows = onewww_page_rows();
    return rows > ONEWWW_PAGE_VIEW ? (int32_t)(rows - ONEWWW_PAGE_VIEW) : 0;
}

static void scroll_to(int32_t top)
{
    if (top > top_max()) top = top_max();
    if (top < 0) top = 0;
    if ((uint32_t)top != s.top) { s.top = (uint32_t)top; s.dirty = 1U; }
}

static void say(const char *text)
{
    snprintf(s.message, sizeof(s.message), "%s", text);
    s.dirty = 1U;
}

static void show_home(void)
{
    (void)onewww_page_build((const uint8_t *)onewww_home_page,
                            strlen(onewww_home_page), NULL, NULL, 1);
    s.url[0] = '\0'; s.top = 0U; s.selected = -1; s.mode = M_VIEW; s.dirty = 1U;
}

static int note_escape(char *out, size_t size, const char *text)
{
    for (; *text; ++text) {
        const char *entity = *text == '&' ? "&amp;" : *text == '<' ? "&lt;" :
                             *text == '>' ? "&gt;" : NULL;
        size_t n = entity ? strlen(entity) : 1U;
        if (n >= size) return 0;
        memcpy(out, entity ? entity : text, n);
        out += n;
        size -= n;
    }
    *out = '\0';
    return 1;
}

static void show_note(const char *heading, const char *detail)
{
    static char title[192], message[768], url[5U * HTTP_URL_MAX];
    static char page[sizeof(title) * 2U + sizeof(message) + sizeof(url) + 160U];
    int n = -1;
    if (note_escape(title, sizeof(title), heading) &&
        note_escape(message, sizeof(message), detail) &&
        note_escape(url, sizeof(url), s.pending)) {
        n = snprintf(page, sizeof(page),
            "<title>%s</title><h2>%s</h2><p>%s</p><p>%s</p>"
            "<p><small>B: back. G: go to an address. H: home page.</small></p>",
            title, title, message, url);
    }
    if (n < 0 || (size_t)n >= sizeof(page)) {
        strcpy(page, "The page did not load.");
        n = (int)strlen(page);
    }

    /* A stopped layout must finish without yielding inside its own error page. */
    int (*pause)(void) = onewww_pause;
    onewww_pause = NULL;
    int failed = onewww_page_build((const uint8_t *)page, (size_t)n, NULL, NULL, 0);
    onewww_pause = pause;
    if (failed) say("The page did not load.");
    s.top = 0U; s.selected = -1; s.mode = M_VIEW; s.dirty = 1U;
}

static void select_link(int32_t link)
{
    const uint32_t row = link >= 0 ? onewww_link_row((uint32_t)link) : UINT32_MAX;

    s.selected = link; s.dirty = 1U;
    if (row == UINT32_MAX) return;
    if (row < s.top || row + 20U > s.top + ONEWWW_PAGE_VIEW) {
        scroll_to((int32_t)row - (int32_t)ONEWWW_PAGE_VIEW / 3);
    }
}

static void step_link(int direction)
{
    const int32_t count = (int32_t)onewww_link_count();
    int32_t link = s.selected;

    if (count == 0) return;
    if (link >= 0 && onewww_link_row((uint32_t)link) != UINT32_MAX &&
        onewww_link_row((uint32_t)link) + 20U > s.top &&
        onewww_link_row((uint32_t)link) < s.top + ONEWWW_PAGE_VIEW) {
        link += direction;
    } else if (direction > 0) {         /* first link in the view or below */
        for (link = 0; link < count &&
             (onewww_link_row((uint32_t)link) == UINT32_MAX ||
              onewww_link_row((uint32_t)link) < s.top); link++) {}
    } else {                            /* last link in the view or above */
        for (link = count - 1; link >= 0 &&
             (onewww_link_row((uint32_t)link) == UINT32_MAX ||
              onewww_link_row((uint32_t)link) >= s.top + ONEWWW_PAGE_VIEW); link--) {}
    }
    while (link >= 0 && link < count &&
           onewww_link_row((uint32_t)link) == UINT32_MAX) link += direction;
    if (link >= 0 && link < count) select_link(link);
}

/* ---- Loading ----------------------------------------------------------- */

static void body_free(void)
{
    free(s.body); s.body = NULL;
    s.body_length = s.body_capacity = 0U;
}

/* Gives the HTTP engine back. A busy Ethernet release needs more calls. */
static void owner_drop(void)
{
    if (s.owner && (http_service_getowner() != HTTP_OWNER_WWW ||
                    http_service_cancel_owned(HTTP_OWNER_WWW) == 0)) {
        s.owner = 0U;
    }
}

static void go(const char *url, int push)
{
    char full[HTTP_URL_MAX];
    http_request_t request = { full, "GET", s_request_headers, NULL, 0, 0 };
    char *hash;
    int result;

    if (s.post_next) {                  /* the data of a form */
        s.post_next = 0U;
        request.method = "POST";
        request.headers = s_post_headers;
        request.body = (const uint8_t *)s.post;
        request.body_length = strlen(s.post);
    }
    task_stop();
    s.image_active = 0U; s.image_loading = 0U;
    if (s.owner) { owner_drop(); if (s.owner) { say("The network is busy. Try again."); return; } }
    if (url[0] == '\0') { s.pending[0] = '\0'; }
    snprintf(full, sizeof(full), "%s%s",
             url[0] == '\0' || strstr(url, "://") != NULL ? "" : "https://", url);
    s.fragment[0] = '\0';
    hash = strchr(full, '#');
    if (hash != NULL) {
        snprintf(s.fragment, sizeof(s.fragment), "%s", hash + 1);
        *hash = '\0';
    }
    if (push && s.history_count == HISTORY) {
        memmove(s.history[0], s.history[1], sizeof(s.history[0]) * (HISTORY - 1U));
        memmove(&s.history_top[0], &s.history_top[1], sizeof(uint32_t) * (HISTORY - 1U));
        s.history_count--;
    }
    s.push = (uint8_t)push;
    if (full[0] == '\0') {              /* the home page */
        if (push) {
            strcpy(s.history[s.history_count], s.url);
            s.history_top[s.history_count++] = s.top;
        }
        show_home();
        scroll_to((int32_t)s.restore_top); s.restore_top = 0U;
        return;
    }
    snprintf(s.pending, sizeof(s.pending), "%s", full);
    body_free();
    s.body_status = 0U; s.progress = 0U;
    result = http_service_start_owned(&request, HTTP_OWNER_WWW);
    if (result != 0) {
        char text[80];
        snprintf(text, sizeof(text), result == HTTP_E_ARGUMENT ?
                 "This address is not correct." :
                 "The network is busy (%d). Try again.", result);
        s.restore_top = 0U;
        say(text);
        return;
    }
    s.owner = 1U; s.mode = M_LOADING; s.message[0] = '\0'; s.dirty = 1U;
}

static const char *failure_text(int result)
{
    switch (result) {
    case HTTP_E_DNS: return "The name of the site was not found.";
    case HTTP_E_TIMEOUT: return "The site did not answer in time.";
    case HTTP_E_NETWORK_NOT_READY: return "The network is not ready. Examine the cable and the network settings.";
    case HTTP_E_TRUST: return "The certificate of the site is not trusted.";
    case HTTP_E_TIME: return "The clock of the card is not set. HTTPS needs the date.";
    case HTTP_E_SEED: return "HTTPS needs an SD card that the card can write.";
    case HTTP_E_STORAGE_BUSY: return "The SD card is busy.";
    case HTTP_E_REDIRECT: return "The site sent too many redirects.";
    default: return "The page did not load.";
    }
}

/* Replaces a gzip body by its content. Returns 0 on success. */
static int gunzip(void)
{
    LodePNGDecompressSettings settings = lodepng_default_decompress_settings;
    unsigned char *out = NULL;
    size_t out_size = 0U, at = 10U;
    uint8_t flags;

    if (s.body_length < 18U || s.body[2] != 8U) return -1;
    flags = s.body[3];
    if (flags & 4U) {
        if (at + 2U > s.body_length) return -1;
        at += 2U + (size_t)(s.body[at] | (s.body[at + 1U] << 8));
    }
    if (flags & 8U) { while (at < s.body_length && s.body[at++] != 0U) {} }
    if (flags & 16U) { while (at < s.body_length && s.body[at++] != 0U) {} }
    if (flags & 2U) at += 2U;
    if (at + 8U >= s.body_length) return -1;
    settings.max_output_size = PAGE_MAX;
    if (lodepng_inflate(&out, &out_size, s.body + at, s.body_length - at - 8U,
                        &settings) != 0U && out_size == 0U) {
        free(out);
        return -1;
    }
    body_free();
    s.body = out; s.body_length = s.body_capacity = out_size;
    return 0;
}

static int type_is(const char *content_type, const char *prefix)
{
    const size_t n = strlen(prefix);
    for (size_t i = 0; i < n; i++) {
        char c = content_type[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != prefix[i]) return 0;
    }
    return 1;
}

/* Changes plain text to a page: one <pre> block. */
static int plain_to_html(void)
{
    size_t extra = 16U, n = 0U;
    uint8_t *page;

    for (size_t i = 0; i < s.body_length; i++) {
        if (s.body[i] == '<' || s.body[i] == '&') extra += 4U;
    }
    page = malloc(s.body_length + extra);
    if (page == NULL) return -1;
    memcpy(page, "<pre>", 5U); n = 5U;
    for (size_t i = 0; i < s.body_length; i++) {
        if (s.body[i] == '<') { memcpy(page + n, "&lt;", 4U); n += 4U; }
        else if (s.body[i] == '&') { memcpy(page + n, "&amp;", 5U); n += 5U; }
        else page[n++] = s.body[i];
    }
    body_free();
    s.body = page; s.body_length = s.body_capacity = n;
    return 0;
}

static uint64_t now_us(void)
{
    XTime ticks;
    XTime_GetTime(&ticks);
    return timer_ticks_us(ticks);
}

/* The parser and the layout call this often (onewww_pause). */
static int layout_pause(void)
{
    if (s.abort) return 1;
    if (onewww_task_active() && now_us() - s.slice_start >= SLICE_US) {
        onewww_task_yield();
        s.slice_start = now_us();
    }
    return s.abort;
}

/* ---- Style sheet cache -------------------------------------------------
 * The pages of one site use the same sheets. Keep the last ones. */

#define CACHE_SHEETS 12U
#define CACHE_BYTES  (3U * 1024U * 1024U)
#define SHEET_MAX    (1024U * 1024U)        /* one sheet */
#define SHEET_US     8000000ULL             /* time for one sheet */
#define SHEET_LOADS  8U                     /* sheets fetched for one page */

static struct {
    char *url, *text;
    size_t length;
    uint32_t stamp;
} s_cache[CACHE_SHEETS];
static uint32_t s_cache_stamp;

static int cache_find(const char *url)
{
    for (unsigned i = 0; i < CACHE_SHEETS; i++) {
        if (s_cache[i].url != NULL && strcmp(s_cache[i].url, url) == 0) {
            s_cache[i].stamp = ++s_cache_stamp;
            return (int)i;
        }
    }
    return -1;
}

static void cache_put(const char *url, const uint8_t *text, size_t length)
{
    size_t total = length;
    unsigned oldest = 0U;

    for (;;) {                      /* make room: drop the oldest entries */
        unsigned used = 0U;
        total = length;
        for (unsigned i = 0; i < CACHE_SHEETS; i++) {
            if (s_cache[i].url == NULL) { oldest = i; continue; }
            total += s_cache[i].length; used++;
        }
        if (used < CACHE_SHEETS && total <= CACHE_BYTES) break;
        if (used == 0U) return;
        for (unsigned i = 0; i < CACHE_SHEETS; i++) {
            if (s_cache[i].url != NULL &&
                (s_cache[oldest].url == NULL || s_cache[i].stamp < s_cache[oldest].stamp)) oldest = i;
        }
        free(s_cache[oldest].url); free(s_cache[oldest].text);
        memset(&s_cache[oldest], 0, sizeof(s_cache[oldest]));
    }
    s_cache[oldest].url = malloc(strlen(url) + 1U);
    s_cache[oldest].text = malloc(length);
    if (s_cache[oldest].url == NULL || s_cache[oldest].text == NULL) {
        free(s_cache[oldest].url); free(s_cache[oldest].text);
        memset(&s_cache[oldest], 0, sizeof(s_cache[oldest]));
        return;
    }
    strcpy(s_cache[oldest].url, url);
    memcpy(s_cache[oldest].text, text, length);
    s_cache[oldest].length = length;
    s_cache[oldest].stamp = ++s_cache_stamp;
}

/* ---- Page pipeline ------------------------------------------------------
 * 1. parse_task: expand and parse the HTML (a task, in slices).
 * 2. sheets_poll: get the linked style sheets (main loop, one at a time).
 * 3. layout_task: styles and layout (a task, in slices). */

static void page_failed(int built)
{
    const int stopped = built == -2 || s.abort;

    body_free();
    strcpy(s.url, s.old_url);
    s.abort = 0U;
    if (s.closing) return;
    if (stopped) show_note("Stopped", "You stopped this page.");
    else show_note("The page did not load", "The card does not have sufficient memory.");
}

static void parse_task(void)
{
    const http_status_t *status = &s.done;
    const char *type = status->content_type;
    char text[160];

    s.slice_start = now_us();
    s.old_top = s.top;
    strcpy(s.old_url, s.url);
    if (s.body_length >= 3U && s.body[0] == 0x1FU && s.body[1] == 0x8BU &&
        gunzip() != 0) {
        body_free();
        show_note("The page did not load", "The compressed data has a fault.");
        return;
    }
    if (type[0] != '\0' && type_is(type, "text/plain")) {
        if (plain_to_html() != 0) s.body_length = 0U;
    } else if (type[0] != '\0' && !type_is(type, "text/html") &&
               !type_is(type, "application/xhtml")) {
        body_free();
        snprintf(text, sizeof(text), "This version cannot show the type %.100s.", type);
        show_note("Not a page", text);
        return;
    }
    if (s.body_length == 0U) {
        body_free();
        snprintf(text, sizeof(text), "The site answered with status %u and no text.",
                 (unsigned)status->status);
        show_note("Empty page", text);
        return;
    }
    snprintf(s.url, sizeof(s.url), "%s", status->url);
    s.top = 0U; s.selected = -1; s.dirty = 1U;
    if (onewww_page_parse(s.body, s.body_length, type, s.url, 0) != 0) {
        page_failed(-1);
        return;
    }
    body_free();
    s.sheet = 0U; s.sheet_loads = 0U; s.sheet_loading = 0U;
    s.mode = M_SHEETS;
}

static void layout_task(void)
{
    char text[80];
    int built;

    s.slice_start = now_us();
    built = onewww_page_layout();
    if (built != 0) { page_failed(built); return; }
    if (s.push) {
        strcpy(s.history[s.history_count], s.old_url);
        s.history_top[s.history_count++] = s.old_top;
    }
    s.top = 0U; s.selected = -1; s.mode = M_VIEW; s.dirty = 1U;
    if (s.fragment[0] != '\0') {
        const int row = onewww_anchor_row(s.fragment);
        if (row >= 0) scroll_to(row);
    } else {
        scroll_to((int32_t)s.restore_top);
    }
    s.restore_top = 0U;
    if (s.done.status >= 400U) {
        snprintf(text, sizeof(text), "The site answered with status %u.",
                 (unsigned)s.done.status);
        say(text);
    }
    s.image_active = onewww_page_images() != 0U;
    s.image = 0U; s.image_new = 0U; s.image_loads = 0U; s.image_loading = 0U;
    s.image_laid = now_us();
}

/* ---- Pictures ------------------------------------------------------------
 * The page shows first, with a text in place of each picture. Then the
 * card gets the pictures one at a time and lays the page out again. */

#define IMAGE_MAX   (3U * 1024U * 1024U)    /* one picture file */
#define IMAGE_US    12000000ULL             /* time for one picture */
#define IMAGE_LOADS 60U                     /* pictures fetched for one page */
#define IMAGE_LAY_US 2500000ULL             /* new layout at most this often */

static void relayout_task(void)
{
    /* Keep the place in the text: a link near the top is the mark. */
    const int mark = onewww_link_near(s.top);
    const uint32_t before = mark >= 0 ? onewww_link_row((uint32_t)mark) : UINT32_MAX;

    s.slice_start = now_us();
    if (onewww_page_layout() == 0 && before != UINT32_MAX && s.top != 0U) {
        const uint32_t after = onewww_link_row((uint32_t)mark);
        if (after != UINT32_MAX) {
            const int32_t top = (int32_t)s.top + (int32_t)after - (int32_t)before;
            s.top = (uint32_t)(top < 0 ? 0 : top > top_max() ? top_max() : top);
        }
    }
    if ((int32_t)s.top > top_max()) s.top = (uint32_t)top_max();
    s.abort = 0U;
    s.image_new = 0U; s.image_laid = now_us(); s.dirty = 1U;
}

/* Shows the page again after a field changed. */
static void layout_again(void)
{
    task_stop();
    s.abort = 0U;
    onewww_task_start(relayout_task);
}

static void images_poll(void)
{
    uint8_t piece[4096];
    http_status_t status;
    size_t n;

    if (s.image_loading) {
        int done = 0;
        if (http_service_getowner() != HTTP_OWNER_WWW) {
            s.owner = 0U; done = 1;
            onewww_page_image_failed(s.image);
        } else {
            http_service_status(&status);
            if (status.status != s.body_status) { s.body_status = status.status; s.body_length = 0U; }
            while ((n = http_service_read_owned(HTTP_OWNER_WWW, piece, sizeof(piece))) != 0U) {
                (void)body_add(piece, n, IMAGE_MAX);
            }
            http_service_status(&status);
            if (status.state == HTTP_S_DONE && status.buffered == 0U) {
                unsigned char *rgba = NULL;
                unsigned w = 0, h = 0;
                if (status.status >= 200U && status.status < 300U && s.body_length != 0U &&
                    net_image_decode(s.body, s.body_length, &rgba, &w, &h) == 0) {
                    onewww_page_image_data(s.image, rgba, w, h);
                    s.image_new++;
                } else {
                    onewww_page_image_failed(s.image);
                }
                free(rgba);
                done = 1;
            } else if (status.state == HTTP_S_FAILED ||
                       now_us() - s.image_started > IMAGE_US) {
                onewww_page_image_failed(s.image);
                done = 1;
            }
        }
        if (!done) return;
        owner_drop();
        body_free();
        s.image_loading = 0U; s.image++; s.dirty = 1U;
    }
    if (s.owner) { owner_drop(); if (s.owner) return; }
    for (; s.image < onewww_page_images(); s.image++) {
        const char *url = onewww_page_image_url(s.image);
        http_request_t request = { url, "GET", s_image_headers, NULL, 0, 0 };
        if (url == NULL) continue;
        if (s.image_new != 0U && now_us() - s.image_laid > IMAGE_LAY_US) break;
        if (s.image_loads >= IMAGE_LOADS ||
            http_service_start_owned(&request, HTTP_OWNER_WWW) != 0) {
            onewww_page_image_failed(s.image);
            continue;
        }
        s.owner = 1U; s.image_loading = 1U; s.image_loads++;
        s.image_started = now_us(); s.body_status = 0U; s.dirty = 1U;
        body_free();
        return;
    }
    if (s.image_new != 0U) {            /* show what came */
        s.abort = 0U;
        onewww_task_start(relayout_task);
        return;
    }
    if (s.image >= onewww_page_images()) { s.image_active = 0U; s.dirty = 1U; }
}

static int body_add(const uint8_t *piece, size_t n, size_t limit)
{
    if (s.body_length + n > limit) return -1;
    if (s.body_length + n > s.body_capacity) {
        size_t wanted = s.body_capacity ? s.body_capacity * 2U : 65536U;
        uint8_t *bigger;
        while (wanted < s.body_length + n) wanted *= 2U;
        bigger = realloc(s.body, wanted);
        if (bigger == NULL) return -1;
        s.body = bigger; s.body_capacity = wanted;
    }
    memcpy(s.body + s.body_length, piece, n);
    s.body_length += n;
    return 0;
}

/* Gets the linked style sheets, then starts the layout. */
static void sheets_poll(void)
{
    uint8_t piece[4096];
    http_status_t status;
    size_t n;

    if (s.sheet_loading) {
        const char *url = onewww_page_sheet_url(s.sheet);
        int done = 0;
        if (http_service_getowner() != HTTP_OWNER_WWW) {
            s.owner = 0U; done = 1;
        } else {
            http_service_status(&status);
            if (status.status != s.body_status) { s.body_status = status.status; s.body_length = 0U; }
            while ((n = http_service_read_owned(HTTP_OWNER_WWW, piece, sizeof(piece))) != 0U) {
                (void)body_add(piece, n, SHEET_MAX);
            }
            http_service_status(&status);
            if (status.state == HTTP_S_DONE && status.buffered == 0U) {
                if (status.status >= 200U && status.status < 300U && url != NULL &&
                    !(s.body_length >= 3U && s.body[0] == 0x1FU && s.body[1] == 0x8BU &&
                      gunzip() != 0) && s.body_length != 0U) {
                    cache_put(url, s.body, s.body_length);
                    onewww_page_sheet_text(s.sheet, (const char *)s.body, s.body_length);
                }
                done = 1;
            } else if (status.state == HTTP_S_FAILED ||
                       now_us() - s.sheet_started > SHEET_US) {
                done = 1;
            }
        }
        if (!done) return;
        owner_drop();
        body_free();
        s.sheet_loading = 0U; s.sheet++; s.dirty = 1U;
    }
    if (s.owner) { owner_drop(); if (s.owner) return; }
    for (; s.sheet < onewww_page_sheets(); s.sheet++) {
        const char *url = onewww_page_sheet_url(s.sheet);
        http_request_t request = { url, "GET", s_request_headers, NULL, 0, 0 };
        int hit;
        if (url == NULL) continue;
        hit = cache_find(url);
        if (hit >= 0) {
            onewww_page_sheet_text(s.sheet, s_cache[hit].text, s_cache[hit].length);
            continue;
        }
        if (s.sheet_loads >= SHEET_LOADS ||
            http_service_start_owned(&request, HTTP_OWNER_WWW) != 0) continue;
        s.owner = 1U; s.sheet_loading = 1U; s.sheet_loads++;
        s.sheet_started = now_us(); s.body_status = 0U; s.dirty = 1U;
        body_free();
        return;
    }
    s.abort = 0U; s.mode = M_LAYOUT; s.dirty = 1U;
    s.grow_shown = now_us();
    onewww_task_start(layout_task);
}

static void load_poll(void)
{
    uint8_t piece[4096];
    http_status_t status;
    size_t n;

    if (http_service_getowner() != HTTP_OWNER_WWW) {
        s.owner = 0U; s.mode = M_VIEW;
        say("The network stopped the request.");
        return;
    }
    http_service_status(&status);
    if (status.status != s.body_status) {       /* a redirect starts again */
        s.body_status = status.status; s.body_length = 0U;
    }
    while ((n = http_service_read_owned(HTTP_OWNER_WWW, piece, sizeof(piece))) != 0U) {
        if (s.body_length + n > BODY_MAX) continue;    /* keep the first part */
        if (s.body_length + n > s.body_capacity) {
            size_t wanted = s.body_capacity ? s.body_capacity * 2U : 65536U;
            uint8_t *bigger;
            while (wanted < s.body_length + n) wanted *= 2U;
            bigger = realloc(s.body, wanted);
            if (bigger == NULL) continue;
            s.body = bigger; s.body_capacity = wanted;
        }
        memcpy(s.body + s.body_length, piece, n);
        s.body_length += n;
    }
    if ((uint32_t)(s.body_length >> 14) != s.progress) {
        s.progress = (uint32_t)(s.body_length >> 14); s.dirty = 1U;
    }
    http_service_status(&status);
    if (status.state == HTTP_S_FAILED) {
        owner_drop();
        body_free();
        s.restore_top = 0U;
        show_note("The page did not load", failure_text(status.result));
    } else if (status.state == HTTP_S_DONE && status.buffered == 0U) {
        /* The data is complete. Expand, parse and lay out as a task. */
        owner_drop();
        s.done = status;
        s.abort = 0U; s.mode = M_LAYOUT; s.dirty = 1U;
        s.grow_shown = now_us();
        onewww_pause = layout_pause;
        onewww_task_start(parse_task);
    }
}

/* ---- Screen ------------------------------------------------------------ */

static void present(void)
{
    char left[HTTP_URL_MAX + 64U], right[48];
    const int32_t limit = top_max();
    int hover = -1;

    if (s.pointer && s.py < (int32_t)ONEWWW_PAGE_VIEW) {
        hover = onewww_link_at(s.px, s.top + (uint32_t)s.py);
    }
    if (s.mode == M_FIELD) {
        char label[64];
        onewww_field_label(s.field, label, sizeof(label));
        if (onewww_field_type(s.field) == ONEWWW_FIELD_PASSWORD) {
            char stars[64];
            size_t n = s.input_length < sizeof(stars) - 1U ? s.input_length : sizeof(stars) - 1U;
            memset(stars, '*', n); stars[n] = '\0';
            snprintf(left, sizeof(left), "%s: %s_", label, stars);
        } else {
            snprintf(left, sizeof(left), "%s: %s_", label, s.input);
        }
    } else if (s.mode == M_INPUT) {
        snprintf(left, sizeof(left), "Go to: %s_", s.input);
    } else if (s.mode == M_LOADING) {
        snprintf(left, sizeof(left), "Loading (%lu KiB, Escape stops): %s",
                 (unsigned long)(s.body_length >> 10), s.pending);
    } else if (s.mode == M_SHEETS) {
        snprintf(left, sizeof(left), "Styles (%u of %u, Escape skips): %s",
                 s.sheet + 1U, onewww_page_sheets(), s.pending);
    } else if (s.mode == M_LAYOUT) {
        snprintf(left, sizeof(left), "Layout (%lu rows, Escape stops): %s",
                 (unsigned long)onewww_page_rows(), s.pending);
    } else if (s.message[0] != '\0') {
        snprintf(left, sizeof(left), "%s", s.message);
    } else if (hover >= 0 || s.selected >= 0) {
        snprintf(left, sizeof(left), "%s",
                 onewww_link_href((uint32_t)(hover >= 0 ? hover : s.selected)));
    } else {
        const char *title = onewww_page_title();
        snprintf(left, sizeof(left), "%s%s%s", title,
                 title[0] != '\0' && s.url[0] != '\0' ? " - " : "", s.url);
    }
    if (s.image_active) {
        snprintf(right, sizeof(right), "pictures %u/%u   %ld%%",
                 s.image < onewww_page_images() ? s.image + 1U : onewww_page_images(),
                 onewww_page_images(),
                 limit > 0 ? (long)((int64_t)s.top * 100 / limit) : 100L);
    } else {
        snprintf(right, sizeof(right), "%ld%%",
                 limit > 0 ? (long)((int64_t)s.top * 100 / limit) : 100L);
    }
    onewww_compose(s.top, left, right, s.selected,
                   s.pointer ? (int)s.px : -1, (int)s.py, s_frame);
    /* Tell the compositor that the picture changed. */
    apple_fb_reader_override(s_frame);
    if (!s.shown) { s.shown = 1U; compositor_request_full_refresh(); }
}

void onewww_poll(void)
{
    if (s.owner && s.mode != M_LOADING && s.mode != M_SHEETS && !s.image_loading) owner_drop();
    if (s.mode == M_LOADING) load_poll();
    if (s.mode == M_SHEETS && !onewww_task_active()) sheets_poll();
    if (s.image_active && (s.mode == M_VIEW || s.mode == M_INPUT || s.mode == M_FIELD) &&
        !onewww_task_active()) images_poll();
    if (onewww_task_active()) {
        s.slice_start = now_us();
        if (onewww_task_resume()) {
            /* Show the page while it grows. */
            if (s.mode == M_LAYOUT && now_us() - s.grow_shown >= GROW_US) {
                s.grow_shown = now_us(); s.dirty = 1U;
            }
        } else {
            s.dirty = 1U;
        }
    }
    if (s.release) {                    /* the screen goes back to the Apple */
        s.release = 0U; s.shown = 0U;
        apple_fb_reader_override(NULL);
        compositor_request_full_refresh();
        return;
    }
    if (s.mode == M_CLOSED || !s.dirty) return;
    s.dirty = 0U;
    present();
}

/* ---- Input ------------------------------------------------------------- */

/* Sends the form of a field. */
static void send_form(int field)
{
    static char url[HTTP_URL_MAX];
    int post = 0;

    if (onewww_field_submit(field, url, sizeof(url), s.post, sizeof(s.post), &post) != 0) {
        say("This form cannot be sent (it is too long, or it has no address).");
        return;
    }
    s.post_next = (uint8_t)post;
    go(url, 1);
    s.post_next = 0U;
}

static void field_use(int field)
{
    switch (onewww_field_type(field)) {
    case ONEWWW_FIELD_TEXT: case ONEWWW_FIELD_PASSWORD:
        s.field = field; s.mode = M_FIELD; s.dirty = 1U;
        snprintf(s.input, sizeof(s.input), "%s", onewww_field_value(field));
        s.input_length = (uint32_t)strlen(s.input);
        break;
    case ONEWWW_FIELD_CHECK: case ONEWWW_FIELD_RADIO: case ONEWWW_FIELD_LIST:
        onewww_field_activate(field);
        layout_again();
        break;
    case ONEWWW_FIELD_SEND:
        send_form(field);
        break;
    default:
        break;
    }
}

static void follow(int32_t link)
{
    const char *href;

    if (link < 0) return;
    if (onewww_field_of_link((uint32_t)link) >= 0) {
        field_use(onewww_field_of_link((uint32_t)link));
        return;
    }
    href = onewww_link_href((uint32_t)link);
    if (href[0] == '#') {
        const int row = onewww_anchor_row(href + 1);
        if (row >= 0) scroll_to(row);
        else if (href[1] == '\0') scroll_to(0);
        return;
    }
    go(href, 1);
}

static void key_view(uint8_t code)
{
    const int32_t top = (int32_t)s.top;

    if (code >= 'a' && code <= 'z') code = (uint8_t)(code - 0x20U);
    if (s.message[0] != '\0') { s.message[0] = '\0'; s.dirty = 1U; }
    switch (code) {
    case 0x0A: case 'J': scroll_to(top + STEP_ROWS); break;
    case 0x0B: case 'K': scroll_to(top - STEP_ROWS); break;
    case ' ': scroll_to(top + PAGE_STEP); break;
    case 'P': scroll_to(top - PAGE_STEP); break;
    case 'T': scroll_to(0); break;
    case 'E': scroll_to(top_max()); break;
    case 0x09: case 0x15: case 'N': step_link(1); break;
    case 0x08: step_link(-1); break;
    case 0x0D: follow(s.selected); break;
    case 'G':
        s.mode = M_INPUT; s.input[0] = '\0'; s.input_length = 0U; s.dirty = 1U;
        break;
    case 'B':
        if (s.history_count != 0U) {
            s.history_count--;
            s.restore_top = s.history_top[s.history_count];
            go(s.history[s.history_count], 0);
        } else say("There is no page before this one.");
        break;
    case 'R': s.restore_top = s.top; go(s.url, 0); break;
    case 'H': go("", 1); break;
    case 'Q': onewww_reset(); break;
    case 0x1B:                          /* stop the pictures */
        if (s.image_active) {
            if (s.image_loading) { owner_drop(); body_free(); s.image_loading = 0U; }
            s.image_active = 0U;
            if (s.image_new != 0U && !onewww_task_active()) {
                s.abort = 0U;
                onewww_task_start(relayout_task);
            }
            s.dirty = 1U;
        }
        break;
    default: break;
    }
}

static void key(uint8_t code)
{
    code &= 0x7FU;
    if (s.mode == M_LOADING) {
        if (code == 0x1BU) {
            owner_drop();
            body_free();
            s.mode = M_VIEW; s.restore_top = 0U;
            say("Stopped.");
        }
    } else if (s.mode == M_INPUT) {
        if (code == 0x0DU) {
            s.mode = M_VIEW; s.dirty = 1U;
            if (s.input_length != 0U) go(s.input, 1);
        } else if (code == 0x1BU) {
            s.mode = M_VIEW; s.dirty = 1U;
        } else if (code == 0x08U || code == 0x7FU) {
            if (s.input_length != 0U) s.input[--s.input_length] = '\0';
            s.dirty = 1U;
        } else if (code > 0x20U && code < 0x7FU &&
                   s.input_length + 1U < sizeof(s.input)) {
            s.input[s.input_length++] = (char)code;
            s.input[s.input_length] = '\0';
            s.dirty = 1U;
        }
    } else if (s.mode == M_FIELD) {
        if (code == 0x0DU) {
            const int field = s.field;
            s.mode = M_VIEW; s.dirty = 1U;
            onewww_field_set(field, s.input);
            /* Return in the only text field of a form sends the form. */
            if (onewww_field_single(field)) send_form(field);
            if (s.mode == M_VIEW) layout_again();
        } else if (code == 0x1BU) {
            s.mode = M_VIEW; s.dirty = 1U;
        } else if (code == 0x08U || code == 0x7FU) {
            if (s.input_length != 0U) s.input[--s.input_length] = '\0';
            s.dirty = 1U;
        } else if (code >= 0x20U && code < 0x7FU && s.input_length + 1U < 500U) {
            s.input[s.input_length++] = (char)code;
            s.input[s.input_length] = '\0';
            s.dirty = 1U;
        }
    } else if (s.mode == M_SHEETS) {
        if (code == 0x1BU) {            /* go on without the other sheets */
            if (s.sheet_loading) { owner_drop(); body_free(); s.sheet_loading = 0U; }
            s.sheet_loads = SHEET_LOADS; s.dirty = 1U;
        }
    } else if (s.mode == M_LAYOUT) {
        /* The part of the page that exists can scroll. */
        const int32_t top = (int32_t)s.top;
        if (code >= 'a' && code <= 'z') code = (uint8_t)(code - 0x20U);
        switch (code) {
        case 0x1B: s.abort = 1U; break;
        case 0x0A: case 'J': scroll_to(top + STEP_ROWS); break;
        case 0x0B: case 'K': scroll_to(top - STEP_ROWS); break;
        case ' ': scroll_to(top + PAGE_STEP); break;
        case 'P': scroll_to(top - PAGE_STEP); break;
        case 'T': scroll_to(0); break;
        default: break;
        }
    } else if (s.mode == M_VIEW) {
        key_view(code);
    }
}

static void mouse(int32_t x, int32_t y, uint8_t buttons)
{
    const uint8_t pressed = (uint8_t)(buttons & ~s.buttons & 1U);

    if (!s.pointer || x != s.px || y != s.py) s.dirty = 1U;
    s.pointer = 1U; s.px = x; s.py = y; s.buttons = buttons;
    if (pressed && s.mode == M_VIEW && y < (int32_t)ONEWWW_PAGE_VIEW) {
        const int link = onewww_link_at(x, s.top + (uint32_t)y);
        if (link >= 0) { s.selected = link; s.dirty = 1U; follow(link); }
    }
}

/* Ends a layout that is in progress. With abort set it ends quickly. */
static void task_stop(void)
{
    if (onewww_task_active()) {
        s.abort = 1U; s.closing = 1U;
        while (onewww_task_resume()) {}
    }
    s.abort = 0U; s.closing = 0U;
}

uint8_t onewww_control(const uint8_t *payload, uint16_t length)
{
    if (payload == NULL || length < 3U || payload[0] != 1U) return SP_BADCTL;
    switch (payload[1]) {
    case OP_OPEN:
        if (length != 3U) return SP_BADCTL;
        task_stop();
        if (s.owner) owner_drop();
        body_free();
        s.sheet_loading = 0U; s.image_active = 0U; s.image_loading = 0U;
        onewww_pause = layout_pause;
        /* A new start of the browser has no cookies. */
        onewww_cookie_clear();
        http_core_cookie_hooks(onewww_cookie_load, onewww_cookie_store);
        s.post_next = 0U;
        s.release = 0U; s.history_count = 0U; s.pointer = 0U; s.message[0] = '\0';
        show_home();
        if (onewww_page_rows() == 0U) { s.mode = M_CLOSED; return SP_BUSY; }
        break;
    case OP_CLOSE:
        if (length != 3U) return SP_BADCTL;
        onewww_reset();
        break;
    case OP_KEY:
        if (length != 3U || s.mode == M_CLOSED) return SP_BADCTL;
        key(payload[2]);
        break;
    case OP_MOUSE:
        if (length != 7U || s.mode == M_CLOSED) return SP_BADCTL;
        mouse((int32_t)(payload[2] | (payload[3] << 8)),
              (int32_t)(payload[4] | (payload[5] << 8)), payload[6]);
        break;
    default:
        return SP_BADCTL;
    }
    onewww_poll();
    return SP_OK;
}

uint16_t onewww_status(uint8_t *out, uint16_t capacity)
{
    const uint32_t rows = onewww_page_rows();

    if (capacity < 16U) return 0U;
    memcpy(out, "ATNW", 4U);
    out[4] = 1U;
    out[5] = s.mode;
    out[6] = 0U;
    out[7] = 0U;
    out[8] = (uint8_t)rows; out[9] = (uint8_t)(rows >> 8);
    out[10] = (uint8_t)(rows >> 16); out[11] = (uint8_t)(rows >> 24);
    out[12] = (uint8_t)s.top; out[13] = (uint8_t)(s.top >> 8);
    out[14] = (uint8_t)(s.top >> 16); out[15] = (uint8_t)(s.top >> 24);
    return 16U;
}

uint8_t onewww_busy(void)
{
    return (uint8_t)(s.mode == M_LOADING || s.mode == M_LAYOUT || s.mode == M_SHEETS);
}

void onewww_reset(void)
{
    if (s.mode == M_CLOSED) return;
    task_stop();
    s.image_active = 0U; s.image_loading = 0U;
    owner_drop();
    body_free();
    onewww_page_free();
    s.mode = M_CLOSED; s.dirty = 0U; s.release = 1U;
}
