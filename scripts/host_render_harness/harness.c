/*
 * harness.c -- host-side regression harness for the CPU1 render stack.
 *
 * Compiles the REAL apple_cycle_renderer.c + appletini_ntsc.c +
 * appletini_csbits.c for x86 and drives them with synthetic capture
 * records, mimicking apple_cycle_egress.c's shadow-write + dispatch
 * order exactly. Scenarios mirroring hardware reports:
 *
 *   T1  dragons.shr4i (interlaced R4G4B4): full-frame decode dumped
 *       for pixel-exact comparison against scripts/render_shr4.py.
 *   T2  legacy A2Li weave: A2IMGVIEW-style flow (text menu -> HGR
 *       pair with the in-band signature) must publish LEGACY_I; then
 *       disarm paths (mode byte zero, drop to text).
 *   T3  A2IMGVIEW no-gap SHR transitions: beach.3200 -> eye320a
 *       (RGGB) -> fluidart (PAL256 interlace), loads replayed the way
 *       load_shr streams them while SHR stays on. After each load the
 *       published frame and the shadow banks are dumped; the checker
 *       re-decodes the banks and compares.
 *   T4  Standard DHGR must stay distinct from HGR and marked DHGRi;
 *       Video-7 MIX state 10 and its UI gate must select monochrome and
 *       color across 8, 8, 8, and 4 dots per 28 dots.
 *   T5  Per-switch scanner phase: TEXT/MIXED delay one cycle,
 *       80COL/ALTCHAR advance one, and DHIRES stays native, with and
 *       without the vTW capture normalization. The PAL-accurate
 *       renderer has its own table: MIXED/ALTCHAR delay one cycle.
 *   T6  Static DHGRi cadence: a settled 384-row double-hires weave
 *       publishes once, holds that slot across frame markers, and rebuilds
 *       exactly once after a shadow write settles.
 *   T7  Static DLORESi invalidation: writes to either low-resolution page
 *       advance the legacy cache generation without churning the SHR cache.
 *   T8  Video-7 MIX load transaction: with MIX selected before the first
 *       write, stream all four DHGRi banks across frame edges. The $FF A2Li
 *       marker must hold the old published slot until mode 1 commits the
 *       complete pair, then publish one pixel-identical settled weave.
 *   T9  Frame-coherent monochrome metadata, including mid-frame changes.
 *   T10 Every captured border pixel survives TEXT/HGR/DHGR/lores changes.
 *   T11 C034 border colors reach ordinary, A2Li weave/flip, and SHR frames.
 *       test_renderer_border_pipeline.py feeds these actual rendered slots
 *       through the production compositor at every output size/multiplier.
 *   T12 Enable the border after startup, visit every source slot, and retain
 *       cached paged graphics unchanged for 50 frame markers at a time.
 *   T13 Capture 262/312-line frames with phase shifts and delayed PAL work.
 *   T14 Keep C034 raster colors and publication order at negative phase edges.
 *   T15 Keep line-0 C034 raster colors across positive phase preroll.
 *
 * Usage: harness.exe <repo_root> <out_dir>
 * Then:  python scripts/host_render_harness/check_output.py <out_dir>
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "apple_cycle_egress.h"
#include "apple_cycle_renderer.h"
#include "apple_pal_video_timing.h"
#include "apple_fb_handoff.h"
#include "appletini_ntsc.h"
#include "compositor_layout.h"
#include "video_output.h"

/* ---------- fake hardware ---------- */

unsigned char g_fake_card_regs[8192];

static uint8_t s_main_mem[0x10000];
static uint8_t s_aux_mem[0x10000];
volatile uint8_t *const g_main_bank = s_main_mem;
volatile uint8_t *const g_aux_bank  = s_aux_mem;
volatile uint32_t g_resync_pending  = 0u;
volatile uint32_t g_video_shadow_generation = 1u;
volatile uint32_t g_legacy_video_shadow_generation = 1u;

static uint8_t s_slot_mem[COMP_APPLE_SLOT_COUNT][COMP_APPLE_SLOT_BYTES];
const uint32_t comp_apple_slot_addr[COMP_APPLE_SLOT_COUNT] = {
    (uint32_t)(uintptr_t)s_slot_mem[0],
    (uint32_t)(uintptr_t)s_slot_mem[1],
    (uint32_t)(uintptr_t)s_slot_mem[2],
};

/* ---------- handoff stubs ---------- */

static uint8_t  s_writer_slot = 0u;
static uint32_t s_settings;
static uint32_t s_pub_mode = 0xFFFFu;
static uint32_t s_pub_detail = APPLE_FB_FORMAT_UNKNOWN;
static uint8_t  s_pub_slot = 0xFFu;
static uint8_t  s_pub_border;
static uint32_t s_pub_count = 0u;

#ifdef HARNESS_BORDER_CALLBACK
static void verify_composited_border(void);
#else
#define verify_composited_border() ((void)0)
#endif

uint8_t apple_fb_writer_slot(void) { return s_writer_slot; }

void apple_fb_writer_publish_frame(uint32_t display_mode,
                                   uint8_t border_color)
{
    apple_fb_writer_publish_frame_detail(display_mode,
                                         APPLE_FB_FORMAT_UNKNOWN,
                                         border_color);
}

void apple_fb_writer_publish_frame_detail(uint32_t display_mode,
                                          uint32_t format_detail,
                                          uint8_t border_color)
{
    s_pub_mode = display_mode;
    s_pub_detail = format_detail;
    s_pub_border = border_color;
    s_pub_slot = s_writer_slot;
    s_pub_count++;
    s_writer_slot = (uint8_t)((s_writer_slot + 1u) % COMP_APPLE_SLOT_COUNT);
}

void apple_fb_handoff_secondary_init(void) {}
uint32_t apple_fb_video_settings_get(void) { return s_settings; }
#ifndef HARNESS_VIDEO_ROM_SERVICE
uint32_t apple_fb_video_rom_gen_get(void) { return 0u; }
uint32_t apple_fb_video_rom_mode_get(void) { return APPLE_FB_VIDEO_ROM_BUILT_IN; }
void apple_fb_video_rom_ack_set(uint32_t gen) { (void)gen; }
#endif
uint32_t apple_fb_reader_published_display_mode(void) { return s_pub_mode; }
uint32_t apple_fb_reader_published_format_detail(void) { return s_pub_detail; }

/* ---------- PAL-accurate model stubs (harness runs non-PAL modes) --- */

#ifndef HARNESS_REAL_PAL
uint8_t apple_pal_video_mode_is_active(uint8_t color_mode)
{
    return (uint8_t)((color_mode == APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE ||
                      color_mode == APPLE_VIDEO_COLOR_PAL_ACCURATE_TV) ? 1u : 0u);
}
void apple_pal_video_set_framebuffer(uint32_t *fb) { (void)fb; }
void apple_pal_video_set_video_output(uint8_t a, uint8_t b, uint8_t c)
{ (void)a; (void)b; (void)c; }
void apple_pal_video_reset(void) {}
int apple_cycle_egress_drained(void) { return 1; }
uint32_t test_cycles;
static int pending_pal;
void apple_pal_video_resync(void) { pending_pal = 0; }
void apple_pal_video_begin_frame(void) {}
uint8_t apple_pal_video_end_frame(void) { return 1u; }
void apple_pal_video_preroll_line0_cycle(uint32_t cycle, uint32_t sw)
{ (void)cycle; (void)sw; }
void apple_pal_video_on_cycle(uint32_t line, uint32_t cycle, uint32_t sw)
{ (void)line; (void)cycle; (void)sw; }
void apple_pal_video_pump(void) {}
#endif

/* ---------- uart stubs ---------- */

void uart_puts(uintptr_t base, const char *s) { (void)base; (void)s; }
void uart_putc(uintptr_t base, char c) { (void)base; (void)c; }

/* ---------- record builders (apple_cycle_egress.h layout) ---------- */

static uint64_t rec_frame(uint32_t line, uint32_t cycle, uint32_t sw11)
{
    return ((uint64_t)ACE_RECORD_KIND_LEGACY << ACE_BIT_RECORD_KIND_LO) |
           (1ULL << ACE_BIT_FRAME_EN) |
           ((uint64_t)(line & 0x1FFu) << ACE_BIT_LINE_IN_FRAME_LO) |
           ((uint64_t)(cycle & 0x7Fu) << ACE_BIT_CYCLE_IN_LINE_LO) |
           ((uint64_t)(sw11 & 0x7FFu) << ACE_BIT_SW_DHIRES);
}

static uint64_t rec_write(uint32_t addr24, uint8_t data)
{
    return ((uint64_t)ACE_RECORD_KIND_LEGACY << ACE_BIT_RECORD_KIND_LO) |
           ((uint64_t)(addr24 & 0xFFFFFFu) << ACE_BIT_ADDR_DECODE_LO) |
           (1ULL << ACE_BIT_ADDR_DECODE_EN) |
           (uint64_t)data;
}

static uint64_t rec_io(uint16_t addr, uint8_t data)
{
    return ((uint64_t)ACE_RECORD_KIND_IO_WRITE << ACE_BIT_RECORD_KIND_LO) |
           ((uint64_t)addr << ACE_BIT_IO_ADDR_LO) |
           ((uint64_t)data << ACE_BIT_IO_DATA_LO);
}

static uint64_t rec_softswitch(uint16_t addr, uint32_t sw11)
{
    return ((uint64_t)ACE_RECORD_KIND_SOFTSW_ACCESS << ACE_BIT_RECORD_KIND_LO) |
           ((uint64_t)(sw11 & 0x7FFu) << ACE_BIT_SW_DHIRES) |
           ((uint64_t)addr << ACE_BIT_ADDR_DECODE_LO);
}

/* Soft-switch words. */
#define SW_TEXT_ONLY  (1u << ACE_SWB_TEXT_BIT)
#define SW_HGR        (1u << ACE_SWB_HIRES_BIT)
#define SW_DHGR       ((1u << ACE_SWB_HIRES_BIT) | (1u << ACE_SWB_80COL_BIT) | \
                       (1u << ACE_SWB_DHIRES_BIT))
#define SW_DLORES     ((1u << ACE_SWB_80COL_BIT) | \
                       (1u << ACE_SWB_DHIRES_BIT))

/* ---------- egress mimic (apple_cycle_egress.c drain body) ---------- */

static void feed(uint64_t rec)
{
    if (rec == 0ULL) {
        g_resync_pending = 1u;
    } else if (ace_record_kind(rec) == ACE_RECORD_KIND_LEGACY &&
               ace_addr_decode_en(rec)) {
        uint32_t a = ace_addr_decode(rec);
        uint8_t  d = ace_data(rec);
        if ((a & 0x010000u) != 0u) {
            g_aux_bank[a & 0xFFFFu] = d;
            if ((a & 0xFFFFu) == 0x9DF8u) {
                apple_cycle_renderer_note_aux_ctrl_write(d);
            }
        } else {
            g_main_bank[a & 0xFFFFu] = d;
        }
        ace_shadow_write(a);
    }
    apple_cycle_renderer_on_record(rec);
}

/* One full legacy frame sweep: enough cycles per line to exercise the
 * frame-edge machinery (cycles 0/1 pend the edge, cycle 2 flushes it)
 * without simulating all 65 cycles. */
static void legacy_frame(uint32_t sw11)
{
    for (uint32_t line = 0u; line < 262u; ++line) {
        feed(rec_frame(line, 0u, sw11));
        feed(rec_frame(line, 1u, sw11));
        feed(rec_frame(line, 2u, sw11));
        feed(rec_frame(line, 30u, sw11));
        feed(rec_frame(line, 64u, sw11));
    }
}

static void legacy_full_frame_timed(uint32_t sw11, uint32_t lines,
                                    uint32_t pump_every_lines)
{
    for (uint32_t line = 0u; line < lines; ++line) {
        for (uint32_t cycle = 0u; cycle < 65u; ++cycle) {
            feed(rec_frame(line, cycle, sw11));
        }
        if (pump_every_lines != 0u &&
            ((line + 1u) % pump_every_lines) == 0u) {
            apple_pal_video_pump();
        }
    }
}

static void legacy_full_frame(uint32_t sw11)
{
    legacy_full_frame_timed(sw11, 262u, 1u);
}

static void shr_marker(void)
{
    feed(rec_frame(0u, 0u, SW_TEXT_ONLY));
}

static void video7_select_mode(uint8_t mode)
{
    uint32_t sw;

    /* Real-world select shape (A2Desktop lib/monocolor.s): five AN3
     * toggles $C05E,$C05F,$C05E,$C05F,$C05E. Each $C05F is an AN3
     * rising edge clocking !80COL into the card's shift register --
     * first edge into bit 1, second into bit 0 (AppleWin RGBMonitor
     * "latch F2,F1") -- and the final $C05E commits the mode with DHGR
     * left enabled. The interleaved 80COL writes, including the restore
     * before the final toggle, must not disturb the sequence. */
    sw = ((mode & 0x02u) != 0u) ? 0u : (1u << ACE_SWB_80COL_BIT);
    feed(rec_softswitch(((mode & 0x02u) != 0u) ? 0xC00Cu : 0xC00Du, sw));
    feed(rec_softswitch(0xC05Eu, sw));
    feed(rec_softswitch(0xC05Fu, sw));
    sw = ((mode & 0x01u) != 0u) ? 0u : (1u << ACE_SWB_80COL_BIT);
    feed(rec_softswitch(((mode & 0x01u) != 0u) ? 0xC00Cu : 0xC00Du, sw));
    feed(rec_softswitch(0xC05Eu, sw));
    feed(rec_softswitch(0xC05Fu, sw));
    sw = (1u << ACE_SWB_80COL_BIT);
    feed(rec_softswitch(0xC00Du, sw));
    feed(rec_softswitch(0xC05Eu, sw));
}

/* ---------- file + dump helpers ---------- */

static char s_repo[1024];
static char s_out[1024];

static uint8_t *load_file(const char *rel, size_t *out_len)
{
    char path[2048];
    FILE *f;
    uint8_t *buf;
    long n;

    snprintf(path, sizeof path, "%s/%s", s_repo, rel);
    f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "cannot seek %s\n", path);
        fclose(f);
        exit(2);
    }
    n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fprintf(stderr, "cannot measure %s\n", path);
        fclose(f);
        exit(2);
    }
    buf = (uint8_t *)malloc((n != 0) ? (size_t)n : 1u);
    if (buf == NULL) {
        fprintf(stderr, "cannot allocate %ld bytes for %s\n", n, path);
        fclose(f);
        exit(2);
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "cannot read %s\n", path);
        free(buf);
        fclose(f);
        exit(2);
    }
    if (fclose(f) != 0) {
        fprintf(stderr, "cannot close %s\n", path);
        free(buf);
        exit(2);
    }
    *out_len = (size_t)n;
    return buf;
}

static uint8_t *load_file_exact(const char *rel, size_t expected_len)
{
    size_t actual_len;
    uint8_t *buf = load_file(rel, &actual_len);

    if (actual_len != expected_len) {
        fprintf(stderr, "%s has %zu bytes; expected %zu\n",
                rel, actual_len, expected_len);
        free(buf);
        exit(2);
    }
    return buf;
}

static void dump(const char *name, const void *data, size_t len)
{
    char path[2048];
    FILE *f;

    snprintf(path, sizeof path, "%s/%s", s_out, name);
    f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); exit(2); }
    fwrite(data, 1, len, f);
    fclose(f);
}

static void dump_published_shr(const char *name)
{
    /* SHR frames: 400 rows x 640 BGRA at the SHR stride from row 0. */
    dump(name, s_slot_mem[s_pub_slot], 640u * 400u * 4u);
}

static void dump_banks(const char *main_name, const char *aux_name)
{
    dump(main_name, s_main_mem, 0x10000u);
    dump(aux_name, s_aux_mem, 0x10000u);
}

/* ---------- A2IMGVIEW load_shr replay (no text gap, SHR stays on) --- */

static void viewer_load_shr(const uint8_t *file, size_t len)
{
    uint8_t magic[4];
    size_t i;
    uint32_t tick = 0u;

    /* Gap disarm of the legacy holes (main writes). */
    feed(rec_write(0x00407Cu, 0u));
    feed(rec_write(0x00087Cu, 0u));

    /* load_shr: neutralize stale aux ctrl+magic first (aux writes). */
    for (i = 0u; i < 8u; ++i) {
        feed(rec_write(0x019DF8u + (uint32_t)i, 0u));
    }

    /* Stage first 32K into main $2000-$9FFF; markers interleave the
     * way frames keep running during a real load. */
    for (i = 0u; i < 0x8000u && i < len; ++i) {
        feed(rec_write(0x002000u + (uint32_t)i, file[i]));
        if ((++tick & 0x0FFFu) == 0u) shr_marker();
    }

    /* Hold back the mode magic while the AUX page paints in. */
    for (i = 0u; i < 4u; ++i) {
        magic[i] = s_main_mem[0x9DFCu + i];
        feed(rec_write(0x009DFCu + (uint32_t)i, 0u));
    }
    feed(rec_io(0xC029u, 0xC1u));

    /* copy_aux_range: main $2000-$9FFF -> aux (RAMWRT writes). */
    for (i = 0u; i < 0x8000u && i < len; ++i) {
        const uint32_t addr = 0x002000u + (uint32_t)i;
        feed(rec_write(0x010000u + addr, s_main_mem[addr]));
        if ((++tick & 0x0FFFu) == 0u) shr_marker();
    }
    /* Viewer zeroes MAIN $9DF8-$9DFF after staging. */
    for (i = 0u; i < 8u; ++i) {
        feed(rec_write(0x009DF8u + (uint32_t)i, 0u));
    }
    /* Remaining payload straight into main $2000+. */
    for (i = 0x8000u; i < len; ++i) {
        feed(rec_write(0x002000u + (uint32_t)(i - 0x8000u), file[i]));
        if ((++tick & 0x0FFFu) == 0u) shr_marker();
    }

    /* Commit magic last. The next marker rebuilds the completed image;
     * later unchanged markers must reuse that published frame. */
    for (i = 0u; i < 4u; ++i) {
        feed(rec_write(0x019DFCu + (uint32_t)i, magic[i]));
    }
    for (i = 0u; i < 6u; ++i) shr_marker();
}

/* ---------- tests ---------- */

static int s_failures = 0;

static void expect(int cond, const char *what)
{
    printf("%-58s %s\n", what, cond ? "PASS" : "FAIL");
    if (!cond) s_failures++;
}

static void t1_dragons(void)
{
    uint8_t *f = load_file_exact(
        "software/shr4_demo_images/dragons.shr4i", 0x10000u);
    size_t i;

    printf("--- T1 dragons.shr4i (interlaced R4G4B4) ---\n");
    for (i = 0u; i < 0x8000u; ++i) {
        s_aux_mem[0x2000u + i] = f[i];
        s_main_mem[0x2000u + i] = f[0x8000u + i];
    }
    feed(rec_io(0xC029u, 0xC1u));
    for (i = 0u; i < 6u; ++i) shr_marker();

    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR, "T1 published mode SHR");
    expect(s_pub_detail == APPLE_FB_FORMAT_DETAIL(
               APPLE_FB_FORMAT_SHR4_320,
               APPLE_FB_FORMAT_SELECTOR_R4G4B4,
               APPLE_FB_FORMAT_PAGE_INTERLACE),
           "T1 publishes SHR4 R4G4B4 320i detail");
    dump_published_shr("t1_dragons_frame.bin");
    dump_banks("t1_main.bin", "t1_aux.bin");
    free(f);
}

static void t2_legacy_weave(void)
{
    uint8_t *f = load_file_exact(
        "software/legacy_demo_images/eye.hgri", 0x4000u);
    size_t i;
    uint32_t weave_probe;
    int distinct_field_rows = 0;
    int colored_pixels = 0;

    printf("--- T2 legacy A2Li weave (eye.hgri) ---\n");

    /* Leave SHR: viewer's show_hgr writes NEWVIDEO=$01. */
    feed(rec_io(0xC029u, 0x01u));

    /* Text menu frames first (A2IMGVIEW inherits a text screen). */
    legacy_frame(SW_TEXT_ONLY);
    legacy_frame(SW_TEXT_ONLY);

    /* Load the pair as bus writes: page 1 then staged page 2. The
     * signature lands with page 2, but its mode byte stays zero until
     * the loader commits the complete pair. */
    feed(rec_write(0x00407Cu, 0u));          /* gap disarm */
    feed(rec_write(0x00087Cu, 0u));
    for (i = 0u; i < 0x2000u; ++i) {
        feed(rec_write(0x002000u + (uint32_t)i, f[i]));
    }
    for (i = 0u; i < 0x2000u; ++i) {
        const uint8_t d = (i == 0x7Cu) ? 0u : f[0x2000u + i];
        feed(rec_write(0x004000u + (uint32_t)i, d));
    }
    expect(g_main_bank[0x4078u] == 0xC1u && g_main_bank[0x407Cu] == 0x00u,
           "T2 A2Li signature staged with mode held off");

    legacy_frame(SW_HGR);
    legacy_frame(SW_HGR);
    legacy_frame(SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY,
           "T2 remains ordinary HGR before final mode commit");

    feed(rec_write(0x00407Cu, f[0x207Cu]));

    /* show_hgr restores all HGR switches after the MLI close. */
    legacy_frame(SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY,
           "T2 waits one stable frame before publishing the weave");
    legacy_frame(SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I,
           "T2 publishes the completed weave after the stable frame");
    legacy_frame(SW_HGR);
    legacy_frame(SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I,
           "T2 published mode LEGACY_I while armed");
    expect(s_pub_detail == APPLE_FB_FORMAT_DETAIL(
               APPLE_FB_FORMAT_HGR, 0u,
               APPLE_FB_FORMAT_PAGE_INTERLACE),
           "T2 publishes HGRi detail with the woven slot");

    /* Weave paints 384 rows from slot row 0; probe row 383. */
    memcpy(&weave_probe,
           s_slot_mem[s_pub_slot] +
               (383u * ATN_SCRATCH_ROW_PIXELS +
                ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X + 100u) * 4u,
           4u);
    expect(weave_probe != 0u, "T2 woven row 383 painted");
    for (i = 0u; i < 192u; ++i) {
        const uint8_t *even_row = s_slot_mem[s_pub_slot] +
            ((2u * i) * ATN_SCRATCH_ROW_PIXELS +
             ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X) * 4u;
        const uint8_t *odd_row = s_slot_mem[s_pub_slot] +
            ((2u * i + 1u) * ATN_SCRATCH_ROW_PIXELS +
             ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X) * 4u;

        if (memcmp(even_row, odd_row, ATN_ACTIVE_WIDTH * 4u) != 0) {
            distinct_field_rows++;
        }
    }
    expect(distinct_field_rows > 32,
           "T2 even and odd field rows come from distinct pages");

    /* Composite HGR must contain artifact color. The synthesized path does
     * not run horizontal blanking/colorburst cycles, so this catches a
     * missing burst latch that silently sends every dot through mono. */
    for (uint32_t row = 0u; row < 384u; ++row) {
        const uint32_t *pixels = (const uint32_t *)s_slot_mem[s_pub_slot] +
            row * ATN_SCRATCH_ROW_PIXELS +
            ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X;
        for (uint32_t x = 0u; x < ATN_ACTIVE_WIDTH; ++x) {
            const uint32_t p = pixels[x];
            const uint8_t b = (uint8_t)p;
            const uint8_t g = (uint8_t)(p >> 8);
            const uint8_t r = (uint8_t)(p >> 16);
            if (r != g || g != b) {
                colored_pixels++;
            }
        }
    }
    expect(colored_pixels > 100,
           "T2 HGRi weave retains composite artifact color");

    /* Drop to text (BASIC prompt): weave must suspend. Three frames:
     * the switch state propagates during frame 1, frame 2 selects
     * LEGACY at its start, and frame 3's edge publishes it. */
    legacy_frame(SW_TEXT_ONLY);
    legacy_frame(SW_TEXT_ONLY);
    legacy_frame(SW_TEXT_ONLY);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY,
           "T2 weave suspends when TEXT comes back");

    pending_pal = 1;
    /* HGR again: resumes. */
    legacy_frame(SW_HGR);
    legacy_frame(SW_HGR);
    legacy_frame(SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I,
           "T2 weave resumes when HGR returns");
    expect(!pending_pal, "T2 discard deferred PAL work before weaving");

    /* Mode-byte disarm. */
    feed(rec_write(0x00407Cu, 0u));
    legacy_frame(SW_HGR);
    legacy_frame(SW_HGR);
    legacy_frame(SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY,
           "T2 weave disarms when the hole mode byte clears");

    free(f);
}

static void t3_shr_transitions(void)
{
    size_t len_beach, len_eye, len_fluid;
    uint8_t *beach = load_file("software/shr4_demo_images/beach.3200", &len_beach);
    uint8_t *eye   = load_file("software/shr4_demo_images/eye320.shr4", &len_eye);
    uint8_t *fluid = load_file("software/shr4_demo_images/fluidart.shr4i", &len_fluid);
    uint32_t published;
    uint32_t skipped;
    uint32_t rebuilt;
    uint8_t old_pixel;

    printf("--- T3 A2IMGVIEW no-gap SHR transitions ---\n");

    feed(rec_io(0xC029u, 0xC1u));

    viewer_load_shr(beach, len_beach);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR, "T3 beach published as SHR");
    expect(s_pub_detail == APPLE_FB_FORMAT_DETAIL(
               APPLE_FB_FORMAT_SHR3200_320, 0u,
               APPLE_FB_FORMAT_PAGE_NONE),
           "T3 beach publishes SHR-3200 320 detail");
    dump_published_shr("t3_beach_frame.bin");
    dump_banks("t3_beach_main.bin", "t3_beach_aux.bin");

    published = s_pub_count;
    feed(rec_write(0x012000u, g_aux_bank[0x2000u] ^ 1u));
    shr_marker();
    feed(rec_write(0x006000u, 0x12u));
    shr_marker();
    expect(s_pub_count == published + 1u, "T3 unrelated main write permits SHR-3200 rebuild");
    published = s_pub_count;
    for (unsigned i = 0; i <= 5; ++i) {
        feed(rec_write(0x012000u, g_aux_bank[0x2000u] ^ 1u));
        shr_marker();
        test_cycles += 66700000u;
    }
    expect(s_pub_count == published + 1u, "T3 continuous SHR writes publish at half a second");

    viewer_load_shr(eye, len_eye);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR, "T3 eye320 published as SHR");
    expect(s_pub_detail == APPLE_FB_FORMAT_DETAIL(
               APPLE_FB_FORMAT_SHR4_320,
               APPLE_FB_FORMAT_SELECTOR_RGGB,
               APPLE_FB_FORMAT_PAGE_NONE),
           "T3 eye publishes SHR4 RGGB 320 detail");
    dump_published_shr("t3_eye_frame.bin");
    dump_banks("t3_eye_main.bin", "t3_eye_aux.bin");

    viewer_load_shr(fluid, len_fluid);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR, "T3 fluidart published as SHR");
    expect(s_pub_detail == APPLE_FB_FORMAT_DETAIL(
               APPLE_FB_FORMAT_SHR4_320,
               APPLE_FB_FORMAT_SELECTOR_PAL256,
               APPLE_FB_FORMAT_PAGE_INTERLACE),
           "T3 fluid publishes SHR4 PAL256 320i detail");
    dump_published_shr("t3_fluid_frame.bin");
    dump_banks("t3_fluid_main.bin", "t3_fluid_aux.bin");

    published = s_pub_count;
    skipped = g_acr_shr_frames_skipped;
    shr_marker();
    shr_marker();
    expect(s_pub_count == published,
           "T3 static SHR markers do not republish cached frame");
    expect(g_acr_shr_frames_skipped == skipped + 2u,
           "T3 static SHR markers count two cache skips");

    old_pixel = g_aux_bank[0x2000u];
    rebuilt = g_acr_shr_cache_rebuilds;
    feed(rec_write(0x012000u, (uint8_t)(old_pixel ^ 0x01u)));
    shr_marker();
    expect(s_pub_count == published,
           "T3 changed shadow waits one stable marker before rebuild");
    shr_marker();
    expect(s_pub_count == published + 1u,
           "T3 one shadow write rebuilds after its stable marker");
    expect(g_acr_shr_cache_rebuilds == rebuilt + 1u,
           "T3 one shadow write counts one cache rebuild");

    published = s_pub_count;
    shr_marker();
    expect(s_pub_count == published,
           "T3 rebuilt static frame returns to cache-hit state");

    published = s_pub_count;
    feed(rec_write(0x019DF8u, 0u));
    shr_marker();
    expect(s_pub_count == published + 1u,
           "T3 progressive PAL256 publishes at the first frame marker");
    expect(s_pub_detail == APPLE_FB_FORMAT_DETAIL(
               APPLE_FB_FORMAT_SHR4_320,
               APPLE_FB_FORMAT_SELECTOR_PAL256,
               APPLE_FB_FORMAT_PAGE_NONE),
           "T3 progressive PAL256 publishes 320x100 detail");
    expect(memcmp(s_slot_mem[s_pub_slot],
                  s_slot_mem[s_pub_slot] + 640u * 4u,
                  640u * 4u) == 0 &&
           memcmp(s_slot_mem[s_pub_slot],
                  s_slot_mem[s_pub_slot] + 640u * 4u * 3u,
                  640u * 4u) == 0,
           "T3 progressive PAL256 repeats each source row four times");

    free(beach); free(eye); free(fluid);
}

static void t4_dhgr_col140m(void)
{
    uint32_t color_pixels[28];
    uint32_t mixed_pixels[28];
    uint32_t disabled_pixels[28];
    uint32_t mixed_detail;
    uint32_t disabled_detail;
    const uint32_t row = 80u + ATN_ACTIVE_Y;
    int mono_changed = 0;
    int mono_is_bw = 1;
    int color_unchanged = 1;

    printf("--- T4 Video-7 MIX (COL140M) state gate and 8+8+8+4 alignment ---\n");
    apple_cycle_renderer_reset_local_video_state();
    feed(rec_io(0xC029u, 0x01u));
    memset(&s_aux_mem[0x2000u], 0x55, 0x2000u);
    memset(&s_main_mem[0x2000u], 0xAA, 0x2000u);
    memset(&s_aux_mem[0x4000u], 0x00, 0x2000u);
    memset(&s_main_mem[0x4000u], 0x00, 0x2000u);

    s_settings = apple_video_settings_pack_border_full(
        0u, 0u, APPLE_VIDEO_COLOR_RGB, 1u, 1u, 0, 0, 0u, 0u, 0u);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) ==
               APPLE_FB_FORMAT_DHGR,
           "T4 C00D/C05E mode is DHGR rather than HGR");
    expect((s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) ==
               (APPLE_FB_FORMAT_PAGE_NONE <<
                APPLE_FB_FORMAT_PAGE_SHIFT),
           "T4 unmarked DHGR remains standard rather than DHGRi");
    memcpy(color_pixels,
           s_slot_mem[s_pub_slot] +
               (row * ATN_SCRATCH_ROW_PIXELS +
                ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X) * 4u,
           sizeof(color_pixels));

    video7_select_mode(2u);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    memcpy(mixed_pixels,
           s_slot_mem[s_pub_slot] +
               (row * ATN_SCRATCH_ROW_PIXELS +
                ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X) * 4u,
           sizeof(mixed_pixels));
    mixed_detail = s_pub_detail;

    s_settings = apple_video_settings_pack_border_full(
        0u, 0u, APPLE_VIDEO_COLOR_RGB, 1u, 0u, 0, 0, 0u, 0u, 0u);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    memcpy(disabled_pixels,
           s_slot_mem[s_pub_slot] +
               (row * ATN_SCRATCH_ROW_PIXELS +
                ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X) * 4u,
           sizeof(disabled_pixels));
    disabled_detail = s_pub_detail;

    for (int i = 0; i < 28; ++i) {
        const int mono = (i < 8 || (i >= 16 && i < 24));
        const uint32_t p = mixed_pixels[i];
        const uint8_t b = (uint8_t)p;
        const uint8_t g = (uint8_t)(p >> 8);
        const uint8_t r = (uint8_t)(p >> 16);

        if (mono) {
            if (p != color_pixels[i]) {
                mono_changed++;
            }
            if (r != g || g != b) {
                mono_is_bw = 0;
            }
        } else if (p != color_pixels[i]) {
            color_unchanged = 0;
        }
    }

    expect(mono_changed > 0,
           "T4 AUX-controlled 8-dot spans switch to monochrome");
    expect(mono_is_bw,
           "T4 monochrome spans contain only neutral pixels");
    expect(color_unchanged,
           "T4 MAIN controls 8 dots then the final 4 dots");
    expect((mixed_detail & APPLE_FB_FORMAT_SELECTORS_MASK) ==
               (APPLE_FB_FORMAT_LEGACY_VIDEO7_MIX <<
                APPLE_FB_FORMAT_SELECTORS_SHIFT),
           "T4 DHGR badge metadata carries Video-7 MIX");
    expect(memcmp(disabled_pixels, color_pixels, sizeof(color_pixels)) == 0,
           "T4 checkbox off ignores latched Video-7 state 10");
    expect((disabled_detail & APPLE_FB_FORMAT_SELECTORS_MASK) == 0u,
           "T4 checkbox off removes the Video-7 MIX badge tag");

    s_settings = apple_video_settings_pack_border_full(
        0u, 0u, APPLE_VIDEO_COLOR_RGB, 1u, 1u, 0, 0, 0u, 0u, 0u);
    video7_select_mode(3u);
    legacy_full_frame(SW_HGR);
    legacy_full_frame(SW_HGR);
    legacy_full_frame(SW_HGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) == APPLE_FB_FORMAT_HGR &&
           (s_pub_detail & APPLE_FB_FORMAT_SELECTORS_MASK) ==
               (APPLE_FB_FORMAT_LEGACY_VIDEO7_MONO <<
                APPLE_FB_FORMAT_SELECTORS_SHIFT),
           "T4 HGR badge metadata carries Video-7 mono");

    video7_select_mode(2u);
    s_main_mem[0x4078u] = 0xC1u;
    s_main_mem[0x4079u] = 0xB2u;
    s_main_mem[0x407Au] = 0xCCu;
    s_main_mem[0x407Bu] = 0xE9u;
    s_main_mem[0x407Cu] = 1u;
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) == APPLE_FB_FORMAT_DHGR &&
           (s_pub_detail & APPLE_FB_FORMAT_SELECTORS_MASK) ==
               (APPLE_FB_FORMAT_LEGACY_VIDEO7_MIX <<
                APPLE_FB_FORMAT_SELECTORS_SHIFT) &&
           (s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) ==
               (APPLE_FB_FORMAT_PAGE_INTERLACE <<
                APPLE_FB_FORMAT_PAGE_SHIFT),
           "T4 DHGRi badge metadata carries Video-7 MIX");

    s_main_mem[0x407Cu] = 2u;
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) == APPLE_FB_FORMAT_DHGR &&
           (s_pub_detail & APPLE_FB_FORMAT_SELECTORS_MASK) ==
               (APPLE_FB_FORMAT_LEGACY_VIDEO7_MIX <<
                APPLE_FB_FORMAT_SELECTORS_SHIFT) &&
           (s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) ==
               (APPLE_FB_FORMAT_PAGE_FLIP_MERGE <<
                APPLE_FB_FORMAT_PAGE_SHIFT),
           "T4 DHGRp badge metadata carries Video-7 MIX");
}

static void t5_switch_phase(void)
{
    uint64_t prior;
    uint64_t current;
    uint64_t next1;
    uint64_t next2;
    uint32_t got;
    uint32_t expected;

    printf("--- T5 per-switch scanner phase ---\n");

    apple_cycle_renderer_reset_local_video_state();
    prior = rec_frame(10u, 10u, 1u << ACE_SWB_TEXT_BIT);
    current = rec_frame(10u, 11u, 1u << ACE_SWB_MIXED_BIT);
    next1 = rec_frame(10u, 12u,
                      (1u << ACE_SWB_80COL_BIT) |
                      (1u << ACE_SWB_ALTCHARSET_BIT));
    next2 = rec_frame(10u, 13u, 1u << ACE_SWB_DHIRES_BIT);
    apple_cycle_renderer_on_record_lookahead(prior, current, next1);
    apple_cycle_renderer_on_record_lookahead(current, next1, next2);
    got = apple_cycle_renderer_debug_phase_switches();
    expected = (1u << ACE_SWB_TEXT_BIT) |
               (1u << ACE_SWB_80COL_BIT) |
               (1u << ACE_SWB_ALTCHARSET_BIT);
    expect(got == expected,
           "T5 native phase delays C050/C052 and advances C00D/C00F one cycle");

    apple_cycle_renderer_reset_local_video_state();
    apple_cycle_renderer_set_vtw_1mhz(1u);
    prior = rec_frame(20u, 20u, 0u);
    current = rec_frame(20u, 21u,
                        (1u << ACE_SWB_TEXT_BIT) |
                        (1u << ACE_SWB_MIXED_BIT));
    next1 = rec_frame(20u, 22u,
                      (1u << ACE_SWB_80STORE_BIT) |
                      (1u << ACE_SWB_PAGE2_BIT) |
                      (1u << ACE_SWB_HIRES_BIT));
    next2 = rec_frame(20u, 23u,
                      (1u << ACE_SWB_80COL_BIT) |
                      (1u << ACE_SWB_DHIRES_BIT) |
                      (1u << ACE_SWB_ALTCHARSET_BIT));
    apple_cycle_renderer_on_record_lookahead(prior, current, next1);
    apple_cycle_renderer_on_record_lookahead(current, next1, next2);
    got = apple_cycle_renderer_debug_phase_switches();
    /* vTW reads each switch one record ahead first. TEXT/MIXED then take
     * the prior normalized state, 80COL/ALTCHAR the next normalized state,
     * and DHIRES stays at its normalized current state. */
    expected = (1u << ACE_SWB_TEXT_BIT) |
               (1u << ACE_SWB_MIXED_BIT) |
               (1u << ACE_SWB_80STORE_BIT) |
               (1u << ACE_SWB_PAGE2_BIT) |
               (1u << ACE_SWB_HIRES_BIT) |
               (1u << ACE_SWB_80COL_BIT) |
               (1u << ACE_SWB_ALTCHARSET_BIT);
    expect(got == expected,
           "T5 vTW normalization composes with the common phase correction");

    apple_cycle_renderer_set_vtw_1mhz(0u);

    /* The PAL-accurate renderer has its own table: TEXT, 80COL and DHIRES
     * native, MIXED and ALTCHAR one cycle late. The renderer reads the
     * colour mode at a frame start, so run one frame first. */
    {
        const uint32_t saved_settings = s_settings;

        s_settings = apple_video_settings_pack(
            0u, APPLE_VIDEO_MONO_GREEN,
            APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE);
        apple_cycle_renderer_reset_local_video_state();
        legacy_full_frame(1u << ACE_SWB_TEXT_BIT);
        legacy_full_frame(1u << ACE_SWB_TEXT_BIT);

        prior = rec_frame(10u, 10u,
                          (1u << ACE_SWB_MIXED_BIT) |
                          (1u << ACE_SWB_ALTCHARSET_BIT));
        current = rec_frame(10u, 11u,
                            (1u << ACE_SWB_TEXT_BIT) |
                            (1u << ACE_SWB_PAGE2_BIT));
        next1 = rec_frame(10u, 12u,
                          (1u << ACE_SWB_80COL_BIT) |
                          (1u << ACE_SWB_HIRES_BIT));
        next2 = rec_frame(10u, 13u, 1u << ACE_SWB_DHIRES_BIT);
        apple_cycle_renderer_on_record_lookahead(prior, current, next1);
        apple_cycle_renderer_on_record_lookahead(current, next1, next2);
        got = apple_cycle_renderer_debug_phase_switches();
        expected = (1u << ACE_SWB_MIXED_BIT) |
                   (1u << ACE_SWB_ALTCHARSET_BIT) |
                   (1u << ACE_SWB_TEXT_BIT) |
                   (1u << ACE_SWB_PAGE2_BIT);
        expect(got == expected,
               "T5 PAL-accurate phase keeps C050/C00D native and delays C052/C00F");

        apple_cycle_renderer_set_vtw_1mhz(1u);
        prior = rec_frame(20u, 20u, 0u);
        current = rec_frame(20u, 21u,
                            (1u << ACE_SWB_MIXED_BIT) |
                            (1u << ACE_SWB_ALTCHARSET_BIT));
        next1 = rec_frame(20u, 22u,
                          (1u << ACE_SWB_TEXT_BIT) |
                          (1u << ACE_SWB_80COL_BIT) |
                          (1u << ACE_SWB_PAGE2_BIT));
        next2 = rec_frame(20u, 23u, 1u << ACE_SWB_DHIRES_BIT);
        apple_cycle_renderer_on_record_lookahead(prior, current, next1);
        apple_cycle_renderer_on_record_lookahead(current, next1, next2);
        got = apple_cycle_renderer_debug_phase_switches();
        /* vTW reads each switch one record ahead first. MIXED and ALTCHAR
         * then take the prior normalized state, which is the current raw
         * state. No switch takes the state two records ahead. */
        expected = (1u << ACE_SWB_MIXED_BIT) |
                   (1u << ACE_SWB_ALTCHARSET_BIT) |
                   (1u << ACE_SWB_TEXT_BIT) |
                   (1u << ACE_SWB_80COL_BIT) |
                   (1u << ACE_SWB_PAGE2_BIT);
        expect(got == expected,
               "T5 PAL-accurate phase composes with the vTW normalization");
        apple_cycle_renderer_set_vtw_1mhz(0u);

        s_settings = saved_settings;
        apple_cycle_renderer_reset_local_video_state();
        legacy_full_frame(1u << ACE_SWB_TEXT_BIT);
        legacy_full_frame(1u << ACE_SWB_TEXT_BIT);
    }
}

static void t6_dhgri_static_cache(void)
{
    uint8_t *f = load_file_exact(
        "software/legacy_demo_images/face.dhri", 0x8000u);
    const uint8_t mode = f[0x607Cu];
    uint32_t published;
    uint32_t skipped;
    uint32_t rebuilt;

    printf("--- T6 static DHGRi render cadence ---\n");
    memset(s_main_mem, 0, sizeof(s_main_mem));
    memset(s_aux_mem, 0, sizeof(s_aux_mem));
    apple_cycle_renderer_reset_local_video_state();

    /* File layout matches A2IMGVIEW: page-1 AUX/main, then page-2
     * AUX/main. Hold the A2Li mode byte at zero until all four banks have
     * reached the renderer shadow. */
    for (size_t i = 0u; i < 0x2000u; ++i) {
        feed(rec_write(0x012000u + (uint32_t)i, f[i]));
        feed(rec_write(0x002000u + (uint32_t)i, f[0x2000u + i]));
        feed(rec_write(0x014000u + (uint32_t)i, f[0x4000u + i]));
        feed(rec_write(0x004000u + (uint32_t)i,
                       (i == 0x7Cu) ? 0u : f[0x6000u + i]));
    }
    legacy_frame(SW_DHGR);
    legacy_frame(SW_DHGR);
    feed(rec_write(0x00407Cu, mode));

    legacy_frame(SW_DHGR);  /* observe mode and arm settling */
    legacy_frame(SW_DHGR);  /* render and publish once */
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I,
           "T6 publishes the settled DHGRi weave");
    expect((s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) ==
               APPLE_FB_FORMAT_DHGR,
           "T6 publishes DHGR rather than HGR detail");

    published = s_pub_count;
    skipped = g_acr_legacy_frames_skipped;
    rebuilt = g_acr_legacy_cache_rebuilds;
    for (uint32_t frame = 0u; frame < 64u; ++frame) {
        legacy_frame(SW_DHGR);
    }
    expect(s_pub_count == published,
           "T6 64 unchanged frame markers reuse one complete DHGRi slot");
    expect(g_acr_legacy_frames_skipped - skipped == 64u,
           "T6 static cadence skips all 64 costly DHGRi rebuilds");
    expect(g_acr_legacy_cache_rebuilds == rebuilt,
           "T6 static cadence does not report a hidden rebuild");

    /* A real shadow change must wait one quiet marker, rebuild once, then
     * return to the static hold. */
    feed(rec_write(0x012000u, (uint8_t)(g_aux_bank[0x2000u] ^ 0x7Fu)));
    legacy_frame(SW_DHGR);
    expect(s_pub_count == published,
           "T6 changed DHGRi shadow waits one settling frame");
    legacy_frame(SW_DHGR);
    expect(s_pub_count == published + 1u,
           "T6 changed DHGRi shadow rebuilds exactly once");
    published = s_pub_count;
    for (uint32_t frame = 0u; frame < 16u; ++frame) {
        legacy_frame(SW_DHGR);
    }
    expect(s_pub_count == published,
           "T6 rebuilt DHGRi frame returns to a stable hold");

    free(f);
}

static void t7_dloresi_cache_invalidation(void)
{
    uint32_t published;
    uint32_t shr_generation;
    uint32_t legacy_generation;

    printf("--- T7 DLORESi cache invalidation ---\n");
    memset(s_main_mem, 0, sizeof(s_main_mem));
    memset(s_aux_mem, 0, sizeof(s_aux_mem));
    apple_cycle_renderer_reset_local_video_state();

    /* Seed both text/lores pages and arm A2Li interlace through the page-2
     * screen hole. The final mode-byte write is the commit edge. */
    for (uint32_t i = 0u; i < 0x400u; ++i) {
        feed(rec_write(0x010400u + i, (uint8_t)(i ^ 0x55u)));
        feed(rec_write(0x000400u + i, (uint8_t)(i ^ 0xAAu)));
        feed(rec_write(0x010800u + i, (uint8_t)(i + 0x31u)));
        feed(rec_write(0x000800u + i, (uint8_t)(i + 0x73u)));
    }
    feed(rec_write(0x000878u, 0xC1u));
    feed(rec_write(0x000879u, 0xB2u));
    feed(rec_write(0x00087Au, 0xCCu));
    feed(rec_write(0x00087Bu, 0xE9u));
    feed(rec_write(0x00087Cu, 0x00u));
    legacy_frame(SW_DLORES);
    legacy_frame(SW_DLORES);
    feed(rec_write(0x00087Cu, 0x01u));
    legacy_frame(SW_DLORES);
    legacy_frame(SW_DLORES);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I,
           "T7 publishes the settled DLORESi weave");
    expect((s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) ==
               APPLE_FB_FORMAT_DGR,
           "T7 publishes DGR interlace detail");

    published = s_pub_count;
    legacy_frame(SW_DLORES);
    legacy_frame(SW_DLORES);
    expect(s_pub_count == published,
           "T7 unchanged DLORESi markers hold the cached frame");

    shr_generation = g_video_shadow_generation;
    legacy_generation = g_legacy_video_shadow_generation;
    feed(rec_write(0x010400u, (uint8_t)(g_aux_bank[0x0400u] ^ 0x0Fu)));
    expect(g_video_shadow_generation == shr_generation,
           "T7 lores write does not invalidate the SHR cache");
    expect(g_legacy_video_shadow_generation == legacy_generation + 1u,
           "T7 lores write advances the legacy cache generation");
    legacy_frame(SW_DLORES);
    expect(s_pub_count == published,
           "T7 changed DLORESi shadow waits one settling frame");
    legacy_frame(SW_DLORES);
    expect(s_pub_count == published + 1u,
           "T7 changed DLORESi shadow rebuilds exactly once");
}

static void stream_dhgr_bank_with_frame_edges(uint32_t addr24,
                                               const uint8_t *data,
                                               uint8_t hold_mode_byte)
{
    for (size_t chunk = 0u; chunk < 0x2000u; chunk += 0x400u) {
        for (size_t i = chunk; i < chunk + 0x400u; ++i) {
            uint8_t value = data[i];

            if (hold_mode_byte != 0u && i == 0x7Cu) {
                value = 0xFFu;
            }
            feed(rec_write(addr24 + (uint32_t)i, value));
        }
        legacy_frame(SW_DHGR);
    }
}

static void t8_video7_mix_load_hold(void)
{
    uint8_t *f = load_file_exact(
        "software/legacy_demo_images/face.dhri", 0x8000u);
    uint8_t *held_frame;
    uint8_t *committed_frame;
    const uint8_t mode = f[0x607Cu];
    uint32_t published;
    uint32_t committed_slot;

    printf("--- T8 active Video-7 MIX DHGRi load hold ---\n");
    held_frame = (uint8_t *)malloc(COMP_APPLE_SLOT_BYTES);
    committed_frame = (uint8_t *)malloc(COMP_APPLE_SLOT_BYTES);
    if (held_frame == NULL || committed_frame == NULL) {
        fprintf(stderr, "T8 allocation failed\n");
        exit(2);
    }

    memset(s_main_mem, 0xAA, sizeof(s_main_mem));
    memset(s_aux_mem, 0x55, sizeof(s_aux_mem));
    apple_cycle_renderer_reset_local_video_state();
    s_settings = apple_video_settings_pack_border_full(
        0u, 0u, APPLE_VIDEO_COLOR_RGB, 1u, 1u, 0, 0, 0u, 0u, 0u);

    /* Match the user's order: Video-7 MIX is already selected before any
     * field bytes move. Publish one complete old MIX frame to hold. */
    video7_select_mode(2u);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    legacy_full_frame(SW_DHGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_SELECTORS_MASK) ==
               (APPLE_FB_FORMAT_LEGACY_VIDEO7_MIX <<
                APPLE_FB_FORMAT_SELECTORS_SHIFT),
           "T8 starts with Video-7 MIX selected");
    published = s_pub_count;
    memcpy(held_frame, s_slot_mem[s_pub_slot], COMP_APPLE_SLOT_BYTES);

    /* First viewer entry starts in TEXT. Reset local mode state, then prove a
     * frame edge during MLI open cannot clear the transaction before the
     * loader selects Video-7 MIX and DHGR. */
    apple_cycle_renderer_reset_local_video_state();

    /* First-ever load: there is no old A2Li marker. Stamp both signatures
     * before the $FF mode writes, exactly as A2IMGVIEW does. */
    feed(rec_write(0x004078u, 0xC1u));
    feed(rec_write(0x004079u, 0xB2u));
    feed(rec_write(0x00407Au, 0xCCu));
    feed(rec_write(0x00407Bu, 0xE9u));
    feed(rec_write(0x000878u, 0xC1u));
    feed(rec_write(0x000879u, 0xB2u));
    feed(rec_write(0x00087Au, 0xCCu));
    feed(rec_write(0x00087Bu, 0xE9u));
    feed(rec_write(0x00407Cu, 0xFFu));
    feed(rec_write(0x00087Cu, 0xFFu));
    legacy_frame(SW_TEXT_ONLY);
    expect(s_pub_count == published,
           "T8 TEXT/open frame edge preserves the first-load hold");
    video7_select_mode(2u);
    legacy_frame(SW_DHGR);
    expect(s_pub_count == published,
           "T8 MIX/DHGR select stays private before the first field write");

    /* A wide MAIN staging read may replace the active hires marker. The
     * matching lores sentinel is part of the same transaction and must keep
     * publication held until the loader closes it. */
    for (uint32_t i = 0u; i < 5u; ++i) {
        feed(rec_write(0x004078u + i, 0u));
    }
    legacy_frame(SW_DHGR);
    expect(s_pub_count == published,
           "T8 surviving lores sentinel holds after MAIN $4078 is staged over");
    feed(rec_write(0x004078u, 0xC1u));
    feed(rec_write(0x004079u, 0xB2u));
    feed(rec_write(0x00407Au, 0xCCu));
    feed(rec_write(0x00407Bu, 0xE9u));
    feed(rec_write(0x00407Cu, 0xFFu));

    unsigned toggles = 0;
    for (unsigned i = 0; i < 16; ++i) {
        uint16_t flash = g_nTextFlashMask;
        legacy_frame(SW_DHGR | (1u << ACE_SWB_MIXED_BIT));
        toggles += g_nTextFlashMask != flash;
    }
    expect(toggles == 1 && published == s_pub_count, "T8 FLASH advances while publication is held");

    /* Replay A2IMGVIEW's exact DHGRi order and cross a frame edge after every
     * 1K read/copy chunk. Bank 0 first lands in MAIN $2000, then copies to
     * AUX $2000. Bank 2 stages in spare MAIN $6000 before its AUX $4000 copy,
     * preserving MAIN $407C. Bank 3 also stages at $6000; only the destination
     * MAIN $407C is forced to $FF until the final commit. */
    stream_dhgr_bank_with_frame_edges(0x002000u, f + 0x0000u, 0u);
    stream_dhgr_bank_with_frame_edges(0x012000u, f + 0x0000u, 0u);
    stream_dhgr_bank_with_frame_edges(0x002000u, f + 0x2000u, 0u);
    stream_dhgr_bank_with_frame_edges(0x006000u, f + 0x4000u, 0u);
    stream_dhgr_bank_with_frame_edges(0x014000u, f + 0x4000u, 0u);
    stream_dhgr_bank_with_frame_edges(0x006000u, f + 0x6000u, 0u);
    feed(rec_write(0x00607Cu, 0xFFu));
    legacy_frame(SW_DHGR);
    stream_dhgr_bank_with_frame_edges(0x004000u, f + 0x6000u, 1u);
    expect(s_pub_count == published,
           "T8 partial active-MIX load publishes no interim frame");
    expect(memcmp(held_frame, s_slot_mem[s_pub_slot],
                  COMP_APPLE_SLOT_BYTES) == 0,
           "T8 DVI reader slot remains byte-stable throughout the load");

    /* Match show_dhgr: close the unused lores sentinel first. Even if a frame
     * edge lands between these writes, MAIN $407C=$FF still holds the slot. */
    feed(rec_write(0x00087Cu, 0u));
    legacy_frame(SW_DHGR);
    expect(s_pub_count == published,
           "T8 hires sentinel holds between lores close and final commit");

    /* The hires mode byte is the transaction commit. One marker observes the
     * new weave and arms settling; the next publishes the complete shadow. */
    feed(rec_write(0x00407Cu, mode));
    legacy_frame(SW_DHGR);
    expect(s_pub_count == published,
           "T8 A2Li commit waits for one quiet frame marker");
    legacy_frame(SW_DHGR);
    expect(s_pub_count == published + 1u,
           "T8 settled active-MIX DHGRi publishes exactly once");
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I &&
           (s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) ==
               APPLE_FB_FORMAT_DHGR &&
           (s_pub_detail & APPLE_FB_FORMAT_SELECTORS_MASK) ==
               (APPLE_FB_FORMAT_LEGACY_VIDEO7_MIX <<
                APPLE_FB_FORMAT_SELECTORS_SHIFT) &&
           (s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) ==
               (APPLE_FB_FORMAT_PAGE_INTERLACE <<
                APPLE_FB_FORMAT_PAGE_SHIFT),
           "T8 committed frame is Video-7 MIX DHGRi");
    committed_slot = s_pub_slot;
    memcpy(committed_frame, s_slot_mem[committed_slot],
           COMP_APPLE_SLOT_BYTES);

    for (uint32_t frame = 0u; frame < 16u; ++frame) {
        legacy_frame(SW_DHGR);
    }
    expect(s_pub_count == published + 1u,
           "T8 settled MIX frame stays cached without flicker");
    expect(memcmp(committed_frame, s_slot_mem[committed_slot],
                  COMP_APPLE_SLOT_BYTES) == 0,
           "T8 committed DVI source slot stays byte-stable");

    /* Re-render the same complete banks without a load transaction. This is
     * the reference for the post-commit pixels and catches a hidden partial
     * bank even if the cadence checks above pass. */
    apple_cycle_renderer_reset_local_video_state();
    video7_select_mode(2u);
    legacy_frame(SW_DHGR);
    legacy_frame(SW_DHGR);
    legacy_frame(SW_DHGR);
    expect(memcmp(committed_frame, s_slot_mem[s_pub_slot],
                  COMP_APPLE_SLOT_BYTES) == 0,
           "T8 committed load matches a clean complete-shadow render");

    /* Reset aborts an interrupted loader. A stale $FF in retained Apple RAM
     * must not freeze the post-reset TEXT screen. */
    feed(rec_write(0x000878u, 0xC1u));
    feed(rec_write(0x000879u, 0xB2u));
    feed(rec_write(0x00087Au, 0xCCu));
    feed(rec_write(0x00087Bu, 0xE9u));
    feed(rec_write(0x00087Cu, 0xFFu));
    feed(rec_write(0x004078u, 0xC1u));
    feed(rec_write(0x004079u, 0xB2u));
    feed(rec_write(0x00407Au, 0xCCu));
    feed(rec_write(0x00407Bu, 0xE9u));
    feed(rec_write(0x00407Cu, 0xFFu));
    apple_cycle_renderer_reset_local_video_state();
    expect(g_main_bank[0x087Cu] == 0u && g_main_bank[0x407Cu] == 0u,
           "T8 Apple reset clears an interrupted $FF transaction");

    free(committed_frame);
    free(held_frame);
    free(f);
}

static void t9_mono_frame_tags(void)
{
    printf("--- T9 complete-frame mono shaping tags ---\n");
    memset(s_main_mem, 0, sizeof s_main_mem);
    memset(s_aux_mem, 0, sizeof s_aux_mem);
    s_settings = apple_video_settings_pack(1u, APPLE_VIDEO_MONO_GREEN,
                                            APPLE_VIDEO_COLOR_COMPOSITE_MONITOR);
    apple_cycle_renderer_reset_local_video_state();
    for (unsigned mode = 0; mode < 2; ++mode) {
        const uint32_t sw = mode ? SW_DHGR : SW_HGR;
        legacy_full_frame(sw);
        legacy_full_frame(sw);
        legacy_full_frame(sw);
        expect((s_pub_detail & APPLE_FB_FORMAT_MONO_MASK) ==
                   (APPLE_FB_FORMAT_MONO_ENABLE |
                    (APPLE_VIDEO_MONO_GREEN << APPLE_FB_FORMAT_MONO_COLOR_SHIFT)),
               "T9 HGR/DHGR publishes the frame's green mono tint");
    }

    s_settings = apple_video_settings_pack(0u, APPLE_VIDEO_MONO_GREEN,
                                            APPLE_VIDEO_COLOR_COMPOSITE_MONITOR);
    legacy_full_frame(SW_HGR);
    legacy_full_frame(SW_HGR);
    legacy_full_frame(SW_HGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_MONO_MASK) == 0u,
           "T9 color frame clears mono metadata despite saved green tint");

    video7_select_mode(3u);
    legacy_full_frame(SW_HGR);
    legacy_full_frame(SW_HGR);
    legacy_full_frame(SW_HGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_MONO_MASK) ==
               (APPLE_FB_FORMAT_MONO_ENABLE |
                (APPLE_VIDEO_MONO_WHITE << APPLE_FB_FORMAT_MONO_COLOR_SHIFT)),
           "T9 Video-7 whole-frame mono carries white tint");

    for (uint32_t line = 0; line < 262; ++line) {
        if (line == 96) {
            video7_select_mode(0u);
        }
        for (uint32_t cycle = 0; cycle < 65; ++cycle) {
            feed(rec_frame(line, cycle, SW_HGR));
        }
    }
    for (uint32_t cycle = 0; cycle < 3; ++cycle) {
        feed(rec_frame(0u, cycle, SW_HGR));
    }
    expect((s_pub_detail & APPLE_FB_FORMAT_MONO_MASK) == 0u,
           "T9 mid-frame mono/color switch disables shaping for that slot");

    s_settings = apple_video_settings_pack(1u, APPLE_VIDEO_MONO_GREEN,
                                            APPLE_VIDEO_COLOR_COMPOSITE_MONITOR);
    feed(rec_io(0xC029u, 0xC1u));
    shr_marker();
    shr_marker();
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR &&
           (s_pub_detail & APPLE_FB_FORMAT_MONO_MASK) == 0u,
           "T9 SHR never inherits legacy mono shaping metadata");
}

static void t10_captured_borders(void)
{
    static const uint32_t modes[] = {
        SW_TEXT_ONLY, SW_HGR, SW_DHGR, 0u, SW_DLORES, SW_TEXT_ONLY
    };
    printf("--- T10 real CPU1 captured borders across text/graphics ---\n");
    memset(s_main_mem, 0, sizeof s_main_mem);
    memset(s_aux_mem, 0, sizeof s_aux_mem);
    for (uint8_t output = 0; output < APPLE_VIDEO_COLOR_COUNT; ++output) {
        s_settings = apple_video_settings_pack_border_full(
            0u, APPLE_VIDEO_MONO_GREEN, output, 1u, 1u,
            0, 0, 1u, APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
        apple_cycle_renderer_reset_local_video_state();
        for (unsigned mode = 0; mode < sizeof modes / sizeof modes[0]; ++mode) {
            legacy_full_frame(modes[mode]);
            legacy_full_frame(modes[mode]);
            legacy_full_frame(modes[mode]);
            const uint32_t *pixels = (const uint32_t *)s_slot_mem[s_pub_slot];
            const uint32_t expected = apple_video_legacy_border_bgra(
                APPLE_VIDEO_IIGS_BORDER_DEFAULT);
            unsigned bad = 0;
            unsigned first_x = 0, first_y = 0;
            for (unsigned y = 0; y < COMP_APPLE_VISIBLE_HEIGHT; ++y) {
                for (unsigned x = 0; x < COMP_APPLE_VISIBLE_WIDTH; ++x) {
                    if (y >= COMP_APPLE_BORDER_V_LINES &&
                        y < COMP_APPLE_BORDER_V_LINES + COMP_APPLE_HEIGHT &&
                        x >= COMP_APPLE_BORDER_H_PIXELS &&
                        x < COMP_APPLE_BORDER_H_PIXELS + COMP_APPLE_WIDTH) {
                        continue;
                    }
                    if (pixels[y * COMP_APPLE_ROW_PIXELS +
                               COMP_APPLE_LEFT_BORDER_PIXELS + x] != expected) {
                        if (bad++ == 0) { first_x = x; first_y = y; }
                    }
                }
            }
            printf("border output=%u sw=%03x mode=%u detail=%x color=%u bad=%u first=%u,%u\n",
                   output, modes[mode], s_pub_mode, s_pub_detail,
                   s_pub_border, bad, first_x, first_y);
            expect(bad == 0, "T10 every captured border pixel retains the IIgs color");
            verify_composited_border();
        }
    }
}

static void t11_synthesized_border_metadata(void)
{
    printf("--- T11 real CPU1 A2Li/SHR border handoff ---\n");
    memset(s_main_mem, 0, sizeof s_main_mem);
    memset(s_aux_mem, 0, sizeof s_aux_mem);
    s_settings = apple_video_settings_pack_border_full(
        1u, APPLE_VIDEO_MONO_GREEN, APPLE_VIDEO_COLOR_COMPOSITE_MONITOR,
        1u, 1u, 0, 0, 1u, APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
    apple_cycle_renderer_reset_local_video_state();
    const uint8_t colors[] = {6u, 1u, 0u, 15u};
    const uint32_t switches[] = {SW_HGR, SW_DHGR, 0u, SW_DLORES};
    for (unsigned ci = 0; ci < sizeof colors; ++ci) {
        feed(rec_io(0xC034u, colors[ci]));
        for (unsigned mode = 0; mode < sizeof switches / sizeof switches[0]; ++mode) {
            const uint16_t hole = (switches[mode] & SW_HGR) ? 0x4078u : 0x0878u;
            for (unsigned page = 0; page < 3; ++page) {
                static const uint8_t magic[] = {0xC1u, 0xB2u, 0xCCu, 0xE9u};
                for (unsigned i = 0; i < sizeof magic; ++i) feed(rec_write(hole + i, magic[i]));
                feed(rec_write(hole + 4, (uint8_t)page));
                legacy_full_frame(switches[mode]);
                legacy_full_frame(switches[mode]);
                legacy_full_frame(switches[mode]);
                expect(s_pub_border == colors[ci], "T11 ordinary/weave/flip preserves the C034 border latch");
                expect(s_pub_mode == (page == 1 ? APPLE_FB_DISPLAY_MODE_LEGACY_I : APPLE_FB_DISPLAY_MODE_LEGACY),
                       "T11 requested legacy geometry reached publication");
                expect(((s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) >> APPLE_FB_FORMAT_PAGE_SHIFT) == page,
                       "T11 page mode reached publication");
                verify_composited_border();
            }
        }
        feed(rec_io(0xC029u, 0xC1u));
        shr_marker();
        shr_marker();
        shr_marker();
        expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR && s_pub_border == colors[ci],
               "T11 SHR preserves the C034 border latch");
        verify_composited_border();
        feed(rec_io(0xC029u, 0x01u));
    }
}

static void check_graphics_switches(void)
{
    const unsigned col80 = 1u << ACE_SWB_80COL_BIT;
    const unsigned dbl = 1u << ACE_SWB_DHIRES_BIT;
    memset(s_main_mem, 0, sizeof s_main_mem);
    memset(s_aux_mem, 0, sizeof s_aux_mem);
    s_settings = apple_video_settings_pack_border_full(
        0u, APPLE_VIDEO_MONO_GREEN, APPLE_VIDEO_COLOR_RGB,
        0u, 0u, 0, 0, 0u, APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
    apple_cycle_renderer_reset_local_video_state();
    for (unsigned i = 0; i < 4; ++i) {
        unsigned switches = i < 2 ? SW_HGR | (i ? dbl : 0u) : col80 | (i == 3 ? dbl : 0u);
        uint8_t *page = i < 2 ? s_main_mem + 0x2000 : s_aux_mem + 0x400;
        memset(page, 0x15, 40);
        for (unsigned k = 0; k < 3; ++k) legacy_full_frame(switches);
        uint32_t first[560];
        unsigned offset = ATN_ACTIVE_Y * ATN_SCRATCH_ROW_PIXELS +
                          ATN_SCRATCH_LEFT_BORDER_PIXELS + ATN_ACTIVE_X;
        memcpy(first, (uint32_t *)s_slot_mem[s_pub_slot] + offset, sizeof(first));
        memset(page, i < 2 ? 0x95 : 0xff, 40);
        for (unsigned k = 0; k < 3; ++k) legacy_full_frame(switches);
        int changed = memcmp(first, (uint32_t *)s_slot_mem[s_pub_slot] + offset, sizeof(first)) != 0;
        expect(changed == (i == 0 || i == 3), i < 2 ?
               "HGR bit 7 shifts only with AN3 high" : "80-column lores uses AUX only with DHIRES");
    }
}

static void t12_border_enable_and_static_cache(void)
{
    printf("--- T12 enable borders after rendering; all slots and static cache ---\n");
    const uint32_t switches[] = {SW_HGR, SW_DHGR, 0u, SW_DLORES};
    for (unsigned mode = 0; mode < sizeof switches / sizeof switches[0]; ++mode) {
        for (unsigned page = 0; page < 3; ++page) {
            memset(s_main_mem, 0, sizeof s_main_mem);
            memset(s_aux_mem, 0, sizeof s_aux_mem);
            memset(s_slot_mem, 0, sizeof s_slot_mem);
            s_settings = apple_video_settings_pack_border_full(
                0u, APPLE_VIDEO_MONO_GREEN, APPLE_VIDEO_COLOR_COMPOSITE_MONITOR,
                1u, 1u, 0, 0, 0u, APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
            apple_cycle_renderer_reset_local_video_state();
            const uint16_t hole = (switches[mode] & SW_HGR) ? 0x4078u : 0x0878u;
            static const uint8_t magic[] = {0xC1u, 0xB2u, 0xCCu, 0xE9u};
            for (unsigned i = 0; i < sizeof magic; ++i) feed(rec_write(hole + i, magic[i]));
            feed(rec_write(hole + 4, (uint8_t)page));
            for (unsigned i = 0; i < 8; ++i) legacy_full_frame(switches[mode]);
            s_settings |= 1u << APPLE_VIDEO_SETTINGS_BORDER_ENABLE_SHIFT;
            for (unsigned i = 0; i < 3; ++i) legacy_full_frame(switches[mode]);
            unsigned slots = 0;
            for (unsigned slot = 0; slot < COMP_APPLE_SLOT_COUNT; ++slot) {
                /* A new video write forces each cached mode through settling
                 * and a fresh writer slot, without changing its format. */
                feed(rec_write((switches[mode] & SW_HGR) ? 0x2000u : 0x0400u,
                               (uint8_t)(slot + 1)));
                for (unsigned i = 0; i < 3; ++i) legacy_full_frame(switches[mode]);
                slots |= 1u << s_pub_slot;
                verify_composited_border();
                const uint32_t publications = s_pub_count;
                for (unsigned i = 0; i < 50; ++i) legacy_full_frame(switches[mode]);
                if (page != 0) {
                    expect(s_pub_count == publications,
                           "T12 static paged graphics retains the same complete frame for 50 frames");
                }
                verify_composited_border();
            }
            /* The ordinary path publishes three times per batch, so sample
             * its three rotating slots on adjacent frame edges as well. */
            if (page == 0) {
                for (unsigned slot = 0; slot < COMP_APPLE_SLOT_COUNT; ++slot) {
                    legacy_full_frame(switches[mode]);
                    slots |= 1u << s_pub_slot;
                    verify_composited_border();
                }
            }
            expect(slots == (1u << COMP_APPLE_SLOT_COUNT) - 1u,
                   "T12 enabled graphics borders verified in every source slot");
        }
    }
}

static void check_captured_border(const char *label, uint32_t lines,
                                 uint8_t output, int8_t phase, uint32_t sw,
                                 uint32_t pump_every_lines)
{
    const uint32_t *pixels = (const uint32_t *)s_slot_mem[s_pub_slot];
    const uint32_t expected = apple_video_legacy_border_bgra(s_pub_border);
    unsigned bad = 0, first_x = 0, first_y = 0;
    uint32_t first_value = 0;
    for (unsigned y = 0; y < COMP_APPLE_VISIBLE_HEIGHT; ++y) {
        for (unsigned x = 0; x < COMP_APPLE_VISIBLE_WIDTH; ++x) {
            if (y >= COMP_APPLE_BORDER_V_LINES &&
                y < COMP_APPLE_BORDER_V_LINES + COMP_APPLE_HEIGHT &&
                x >= COMP_APPLE_BORDER_H_PIXELS &&
                x < COMP_APPLE_BORDER_H_PIXELS + COMP_APPLE_WIDTH) {
                continue;
            }
            const uint32_t got = pixels[y * COMP_APPLE_ROW_PIXELS +
                                        COMP_APPLE_LEFT_BORDER_PIXELS + x];
            if (got != expected) {
                if (bad++ == 0) {
                    first_x = x;
                    first_y = y;
                    first_value = got;
                }
            }
        }
    }
    printf("%s lines=%u output=%u phase=%d sw=%03x pump=%u color=%u bad=%u first=%u,%u value=%08x\n",
           label, lines, output, (int)phase, sw, pump_every_lines,
           s_pub_border, bad, first_x, first_y, first_value);
    expect(bad == 0, "captured border survives real frame lengths, phase and delayed PAL work");
    if (bad == 0 && phase == 0) {
        verify_composited_border();
    }
}

static void t13_capture_timing_borders(void)
{
    static const uint32_t modes[] = {
        SW_TEXT_ONLY, SW_HGR, SW_DHGR, 0u, SW_DLORES
    };
    static const uint32_t frame_lines[] = {262u, 312u};
    static const int8_t phases[] = {-64, -2, -1, 0, 1, 2, 22, 23, 24, 25, 63};
    static const uint8_t outputs[] = {
        APPLE_VIDEO_COLOR_COMPOSITE_MONITOR,
        APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE
    };
    printf("--- T13 captured borders with actual PAL length and phase calibration ---\n");
    for (unsigned timing = 0; timing < sizeof frame_lines / sizeof frame_lines[0]; ++timing) {
        for (unsigned output = 0; output < sizeof outputs / sizeof outputs[0]; ++output) {
            for (unsigned phase = 0; phase < sizeof phases / sizeof phases[0]; ++phase) {
                for (unsigned mode = 0; mode < sizeof modes / sizeof modes[0]; ++mode) {
                    memset(s_main_mem, 0, sizeof s_main_mem);
                    memset(s_aux_mem, 0, sizeof s_aux_mem);
                    memset(s_slot_mem, 0, sizeof s_slot_mem);
                    s_settings = apple_video_settings_pack_border_full(
                        0u, APPLE_VIDEO_MONO_GREEN, outputs[output], 1u, 1u,
                        phases[phase], phases[phase], 1u,
                        APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
                    apple_cycle_renderer_reset_local_video_state();
                    const uint32_t publications = s_pub_count;
                    for (unsigned frame = 0; frame < 4; ++frame) {
                        legacy_full_frame_timed(modes[mode], frame_lines[timing], 1u);
                    }
                    expect(s_pub_count != publications, "T13 calibrated capture publishes a complete frame");
                    check_captured_border("phase-border", frame_lines[timing],
                        outputs[output], phases[phase], modes[mode], 1u);
                }
            }
        }
    }

    printf("--- T13 PAL frames finish through bounded frame-edge work without line pumps ---\n");
    for (unsigned timing = 0; timing < sizeof frame_lines / sizeof frame_lines[0]; ++timing) {
        for (unsigned mode = 0; mode < sizeof modes / sizeof modes[0]; ++mode) {
            memset(s_main_mem, 0, sizeof s_main_mem);
            memset(s_aux_mem, 0, sizeof s_aux_mem);
            memset(s_slot_mem, 0, sizeof s_slot_mem);
            s_settings = apple_video_settings_pack_border_full(
                0u, APPLE_VIDEO_MONO_GREEN, APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE,
                1u, 1u, 0, 0, 1u, APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
            apple_cycle_renderer_reset_local_video_state();
            const uint32_t publications = s_pub_count;
            for (unsigned frame = 0; frame < 10; ++frame) {
                legacy_full_frame_timed(modes[mode], frame_lines[timing], 0u);
            }
            expect(s_pub_count != publications, "T13 delayed PAL capture eventually publishes");
            check_captured_border("delayed-border", frame_lines[timing],
                APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE, 0, modes[mode], 0u);
        }
    }
}

static void t14_border_raster_frame_edge(void)
{
    static const int8_t phases[] = {-64, -2, -1};
    static const uint32_t frame_lines[] = {262u, 312u};
    static const uint8_t outputs[] = {
        APPLE_VIDEO_COLOR_COMPOSITE_MONITOR,
        APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE
    };
    printf("--- T14 C034 raster colors retain their phase-adjusted frame-edge positions ---\n");
    for (unsigned timing = 0; timing < sizeof frame_lines / sizeof frame_lines[0]; ++timing) {
        for (unsigned output = 0; output < sizeof outputs / sizeof outputs[0]; ++output) {
            for (unsigned p = 0; p < sizeof phases / sizeof phases[0]; ++p) {
                uint32_t expected[COMP_APPLE_VISIBLE_WIDTH];
                memset(s_main_mem, 0, sizeof s_main_mem);
                memset(s_aux_mem, 0, sizeof s_aux_mem);
                memset(s_slot_mem, 0, sizeof s_slot_mem);
                s_settings = apple_video_settings_pack_border_full(
                    0u, APPLE_VIDEO_MONO_GREEN, outputs[output], 1u, 1u,
                    phases[p], phases[p], 1u, APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
                apple_cycle_renderer_reset_local_video_state();
                for (unsigned frame = 0; frame < 4; ++frame) {
                    legacy_full_frame_timed(SW_HGR, frame_lines[timing], 1u);
                }
                for (unsigned x = 0; x < COMP_APPLE_VISIBLE_WIDTH; ++x) {
                    expected[x] = apple_video_legacy_border_bgra(APPLE_VIDEO_IIGS_BORDER_DEFAULT);
                }
                const uint32_t publications = s_pub_count;
                const uint32_t close_cycle = 2u - (int32_t)phases[p];
                for (uint32_t raw = 0; raw < close_cycle; ++raw) {
                    const uint8_t color = (uint8_t)((raw % 15u) + 1u);
                    const int adjusted = (int)raw + phases[p];
                    const int cycle = (adjusted < 0) ? 65 + adjusted : adjusted;
                    int x = -1;
                    if (adjusted < 0 && cycle >= 23) {
                        x = (cycle - 23) * 14;
                    } else if (adjusted >= 0 && cycle < 2) {
                        x = (int)COMP_APPLE_BORDER_H_PIXELS +
                            (int)COMP_APPLE_WIDTH + cycle * 14;
                    }
                    if (x >= 0) {
                        for (unsigned i = 0; i < 14; ++i) {
                            expected[x + i] = apple_video_legacy_border_bgra(color);
                        }
                    }
                    feed(rec_io(0xC034u, color));
                    feed(rec_frame(raw / 65u, raw % 65u, SW_HGR));
                }
                expect(s_pub_count == publications,
                       "T14 holds the writer until every previous-frame border cycle arrives");
                feed(rec_frame(close_cycle / 65u, close_cycle % 65u, SW_HGR));
                expect(s_pub_count == publications + 1u,
                       "T14 publishes once after the last adjusted border cycle");
                const uint32_t *row = (const uint32_t *)s_slot_mem[s_pub_slot] +
                    (COMP_APPLE_BORDER_V_LINES - 1u) * COMP_APPLE_ROW_PIXELS +
                    COMP_APPLE_LEFT_BORDER_PIXELS;
                unsigned bad = 0;
                for (unsigned x = 0; x < COMP_APPLE_VISIBLE_WIDTH; ++x) {
                    if (row[x] != expected[x]) ++bad;
                }
                printf("raster-border lines=%u output=%u phase=%d bad=%u\n",
                       frame_lines[timing], outputs[output], (int)phases[p], bad);
                expect(bad == 0, "T14 preserves each C034 color in its captured 14-pixel segment");
            }
        }
    }
}

static void t15_border_positive_preroll(void)
{
    static const int8_t phases[] = {22, 23, 24, 25, 63};
    static const uint32_t frame_lines[] = {262u, 312u};
    static const uint8_t outputs[] = {
        APPLE_VIDEO_COLOR_COMPOSITE_MONITOR,
        APPLE_VIDEO_COLOR_PAL_ACCURATE_COMPOSITE
    };
    printf("--- T15 C034 line-0 colors cross positive-phase publication boundaries ---\n");
    for (unsigned timing = 0; timing < sizeof frame_lines / sizeof frame_lines[0]; ++timing) {
        for (unsigned output = 0; output < sizeof outputs / sizeof outputs[0]; ++output) {
            for (unsigned p = 0; p < sizeof phases / sizeof phases[0]; ++p) {
                memset(s_main_mem, 0, sizeof s_main_mem);
                memset(s_aux_mem, 0, sizeof s_aux_mem);
                memset(s_slot_mem, 0, sizeof s_slot_mem);
                s_settings = apple_video_settings_pack_border_full(
                    0u, APPLE_VIDEO_MONO_GREEN, outputs[output], 1u, 1u,
                    phases[p], phases[p], 1u, APPLE_VIDEO_IIGS_BORDER_DEFAULT, 0u);
                apple_cycle_renderer_reset_local_video_state();
                const uint32_t publications = s_pub_count;
                for (unsigned frame = 0; frame < 4; ++frame) {
                    for (uint32_t line = 0; line < frame_lines[timing]; ++line) {
                        for (uint32_t cycle = 0; cycle < 65u; ++cycle) {
                            const uint32_t shifted = cycle + (uint32_t)phases[p];
                            int line0_cycle = -1;
                            if (line == frame_lines[timing] - 1u && shifted >= 65u) {
                                line0_cycle = (int)shifted - 65;
                            } else if (line == 0u && shifted < 65u) {
                                line0_cycle = (int)shifted;
                            }
                            if (line0_cycle == 23 || line0_cycle == 24) {
                                feed(rec_io(0xC034u, (uint8_t)(line0_cycle - 14)));
                            }
                            feed(rec_frame(line, cycle, SW_HGR));
                        }
                        apple_pal_video_pump();
                    }
                }
                expect(s_pub_count != publications, "T15 positive-phase raster capture publishes");
                const uint32_t *row = (const uint32_t *)s_slot_mem[s_pub_slot] +
                    COMP_APPLE_BORDER_V_LINES * COMP_APPLE_ROW_PIXELS +
                    COMP_APPLE_LEFT_BORDER_PIXELS;
                unsigned bad = 0;
                for (unsigned x = 0; x < COMP_APPLE_BORDER_H_PIXELS; ++x) {
                    const uint8_t color = (x < 14u) ? 9u : 10u;
                    if (row[x] != apple_video_legacy_border_bgra(color)) ++bad;
                }
                printf("preroll-border lines=%u output=%u phase=%d bad=%u\n",
                       frame_lines[timing], outputs[output], (int)phases[p], bad);
                expect(bad == 0, "T15 preserves both captured C034 colors in the next writer slot");
            }
        }
    }
}

/* Replay ordered GS snapshots and scanner ticks through the full renderer.
 * feed() already handles memory writes between frames. */
static void gs_frame(uint8_t newvideo, uint32_t sw)
{
    feed(((uint64_t)ACE_RECORD_KIND_GS_STATE << ACE_BIT_RECORD_KIND_LO) |
         (1ULL << ACE_BIT_FRAME_EN) | (1ULL << ACE_BIT_GS_PHASE_LOCKED) |
         (1ULL << ACE_BIT_GS_FRAME_SELECTED) |
         ((uint64_t)newvideo << ACE_BIT_GS_C029_LO) |
         ((uint64_t)sw << ACE_BIT_SW_DHIRES));
    for (unsigned line = 0; line < 262; ++line) {
        for (unsigned cycle = 0; cycle < 65; ++cycle) {
            const uint64_t rec = rec_frame(line, cycle, sw);
            apple_cycle_renderer_before_record(rec);
            feed(rec);
        }
    }
}

static void gs_extended_frames(void)
{
    static const uint8_t shr4[] = {0xD3, 0xC8, 0xD2, 0xB4};
    static const uint8_t a2li[] = {0xC1, 0xB2, 0xCC, 0xE9};
    for (unsigned i = 0; i < 4; ++i) {
        feed(rec_write(0x019DFC + i, shr4[i]));
        feed(rec_write(0x009DFC + i, shr4[i]));
        feed(rec_write(0x004078 + i, a2li[i]));
    }
    feed(rec_write(0x019DF8, 1));
    feed(rec_write(0x00407C, 1));
    feed(rec_write(0x019E01, 0x0F));
    feed(rec_write(0x009E00, 0x0F));
    gs_frame(0xC1, SW_HGR);
    expect(s_pub_count == 0, "GS paired upload waits for a stable frame");
    gs_frame(0xC1, SW_HGR);
    const uint32_t *rgb = (const uint32_t *)s_slot_mem[s_pub_slot % COMP_APPLE_SLOT_COUNT];
    expect(s_pub_count == 1 && s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR &&
           rgb[0] == 0xFFF00000 && rgb[640] == 0xFF0000F0,
           "GS SHR4 interlace uses the two field palettes");
    gs_frame(0xC1, SW_HGR);
    expect(s_pub_count == 1, "GS reuses unchanged SHR4 frame");
    feed(rec_write(0x009E00, 0xF0));
    gs_frame(0xC1, SW_HGR);
    gs_frame(0xC1, SW_HGR);
    expect(s_pub_count == 2 && ((uint32_t *)s_slot_mem[s_pub_slot])[640] == 0xFF00F000,
           "GS main field change reaches the next frame");
    feed(rec_write(0x019DF8, 2));
    gs_frame(0xC1, SW_HGR);
    gs_frame(0xC1, SW_HGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) ==
           (APPLE_FB_FORMAT_PAGE_FLIP_MERGE << APPLE_FB_FORMAT_PAGE_SHIFT),
           "GS SHR4 flip merge");
    feed(rec_write(0x019DF8, 0));
    gs_frame(0xC1, SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_SHR &&
           (s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) == APPLE_FB_FORMAT_PAGE_NONE,
           "GS progressive SHR4");
    feed(rec_write(0x019DF8, 3));
    gs_frame(0xC1, SW_HGR);
    gs_frame(0xC1, SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_GS, "GS invalid page uses native SHR");
    gs_frame(1, SW_HGR);
    gs_frame(1, SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I &&
           (s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) == APPLE_FB_FORMAT_HGR,
           "GS HGRi with stale SHR4 bytes");
    gs_frame(1, SW_TEXT_ONLY);
    gs_frame(1, SW_TEXT_ONLY);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_GS, "GS TEXT ignores both signatures");
    gs_frame(1, SW_HGR);
    gs_frame(1, SW_HGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I,
           "GS HGRi re-entry without memory writes");
    gs_frame(1, SW_DHGR);
    gs_frame(1, SW_DHGR);
    expect((s_pub_detail & APPLE_FB_FORMAT_BASE_MASK) == APPLE_FB_FORMAT_DHGR,
           "GS DHGRi");
    uint32_t count = s_pub_count;
    feed(rec_write(0x00407C, 0xFF));
    gs_frame(1, SW_DHGR);
    gs_frame(1, SW_DHGR);
    expect(s_pub_count == count, "GS A2Li load hold");
    feed(rec_write(0x00407C, 2));
    gs_frame(1, SW_DHGR);
    gs_frame(1, SW_DHGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_LEGACY &&
           (s_pub_detail & APPLE_FB_FORMAT_PAGE_MASK) ==
           (APPLE_FB_FORMAT_PAGE_FLIP_MERGE << APPLE_FB_FORMAT_PAGE_SHIFT),
           "GS DHGR flip merge");
    feed(rec_write(0x004078, 0));
    gs_frame(1, SW_DHGR);
    gs_frame(1, SW_DHGR);
    expect(s_pub_mode == APPLE_FB_DISPLAY_MODE_GS, "GS A2Li removal restores raster");
}

int main(int argc, char **argv)
{
    if (argc == 5 && strcmp(argv[1], "--check-exact-file") == 0) {
        const size_t expected_len = (size_t)strtoul(argv[4], NULL, 0);
        uint8_t *file;

        snprintf(s_repo, sizeof s_repo, "%s", argv[2]);
        file = load_file_exact(argv[3], expected_len);
        free(file);
        return 0;
    }
    const int mono_only = argc == 2 && strcmp(argv[1], "--mono-only") == 0;
    const int border_only = argc == 2 && strcmp(argv[1], "--border-only") == 0;
    const int gs_only = argc == 2 && strcmp(argv[1], "--gs-extended") == 0;
    if (argc != 3 && !mono_only && !border_only && !gs_only) {
        fprintf(stderr,
                "usage: harness <repo_root> <out_dir>\n"
                "       harness --check-exact-file <root> <file> <bytes>\n");
        return 2;
    }
    if (argc == 3) {
        snprintf(s_repo, sizeof s_repo, "%s", argv[1]);
        snprintf(s_out, sizeof s_out, "%s", argv[2]);
    }

    s_settings = apple_video_settings_pack_border_full(
        0u, 0u, APPLE_VIDEO_COLOR_COMPOSITE_MONITOR, 1u, 1u,
        0u, 0u, 0, 0, 0u);

    if (apple_cycle_renderer_init() != 0) {
        fprintf(stderr, "renderer init failed\n");
        return 2;
    }

    if (gs_only) {
        gs_extended_frames();
        return s_failures ? 1 : 0;
    }
    if (mono_only) {
        t9_mono_frame_tags();
        return s_failures ? 1 : 0;
    }
    if (border_only) {
        t10_captured_borders();
        t11_synthesized_border_metadata();
        t12_border_enable_and_static_cache();
        t13_capture_timing_borders();
        t14_border_raster_frame_edge();
        t15_border_positive_preroll();
        return s_failures ? 1 : 0;
    }
    t1_dragons();
    t2_legacy_weave();
    t3_shr_transitions();
    t4_dhgr_col140m();
    t5_switch_phase();
    t6_dhgri_static_cache();
    t7_dloresi_cache_invalidation();
    t8_video7_mix_load_hold();
    t9_mono_frame_tags();
    t10_captured_borders();
    t11_synthesized_border_metadata();
    t12_border_enable_and_static_cache();
    t13_capture_timing_borders();
    t14_border_raster_frame_edge();
    t15_border_positive_preroll();
    check_graphics_switches();

    printf("harness: %d failure(s)\n", s_failures);
    return s_failures ? 1 : 0;
}
