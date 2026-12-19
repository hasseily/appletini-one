#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include "apple_cycle_egress.h"
#include "apple_fb_handoff.h"
#include "compositor_layout.h"
#include "video_output.h"

#define ATN_SCANNER_MAX_HORZ 65u
#define ATN_SCANNER_HORZ_START 25u
#define GS_LINE_FETCH_CYCLE ATN_SCANNER_HORZ_START
#define GS_GAP_QUEUE_BOUND 4160u
#define ATN_SCANNER_Y_DISPLAY 192u
#define ATN_SCANNER_MAX_VERT_PAL 312u
#define ATN_SCANNER_MAX_VERT_NTSC 262u

static uint8_t s_vidhd_newvideo, s_gs_active, s_gs_newvideo, s_gs_screen_color;
enum { GS_NATIVE, GS_SHR4, GS_A2LI };
static uint8_t s_gs_extended, s_shr_cache_valid, s_shr_settle_armed;
static uint8_t s_legacy_cache_valid, s_legacy_settle_armed, s_legacy_load_hold_q;
static uint8_t s_legacy_flip_q, s_just_resynced;
#define SHR_CTRL_ADDR 0x9DF8u
#define SHR_MAGIC_ADDR 0x9DFCu
#define LEGACY_A2LI_LOAD_HOLD 0xFFu
#define SW_BIT(name) (1u << ACE_SWB_##name##_BIT)
static int sw_text(uint32_t sw) { return !!(sw & SW_BIT(TEXT)); }
static int sw_hires(uint32_t sw) { return !!(sw & SW_BIT(HIRES)); }
static unsigned extended_frames;
static void on_frame_start(void) { ++extended_frames; }
static uint8_t s_gs_langsel, s_gs_wait_state, s_vidhd_border_color;
static uint16_t s_gs_recovery_records;
static uint32_t g_acr_gs_capture_gaps;
static uint8_t s_border_default_color = 6;
static uint8_t s_shr_cache_invalidate, s_gs_previous_shr_cell;
static uint8_t s_gs_crt_valid;
static uint32_t s_gs_crt_lines, s_gs_crt_position;
static int s_gs_crt_shift;
static uint8_t s_gs_raster_armed, s_gs_raster_time_valid, s_gs_raster_finish;
static uint8_t s_gs_raster_start, s_gs_flash_frames, s_gs_line_scb, s_gs_phase_locked;
static uint32_t s_gs_line_palette[16];
static uint32_t s_current_sw, s_scanner_frame_lines, s_gs_raster_last_time;
static uint32_t s_frame_format_detail, s_frame_display_mode;
static uint8_t s_shr_badge_geometry_mask, s_shr_badge_family_mask, s_cached_writer_slot;
static int g_nVideoClockVert, g_nVideoClockHorz, g_nVideoCharSet;
static uint16_t g_aPixelDoubleMaskHGR[128], g_nTextFlashMask;
static uint32_t canvas[COMP_APPLE_GS_WIDTH * COMP_APPLE_GS_HEIGHT];
static uint32_t *g_atn_framebuffer = canvas, *g_pVideoAddress;
static volatile uint8_t aux_memory[65536], main_memory[65536];
volatile uint8_t *const g_aux_bank = aux_memory, *const g_main_bank = main_memory;
static const volatile uint8_t *s_shr_color_bank;
static volatile uint32_t g_acr_cycles_rendered;
volatile uint32_t g_gap_markers_seen, g_resync_pending, g_bus_writes_seen, g_frame_records_seen;
ace_video_ranges_t g_video_ranges;
volatile uint32_t g_video_shadow_generation, g_legacy_video_shadow_generation;
const uint32_t comp_apple_slot_addr[COMP_APPLE_SLOT_COUNT] = {0};
static unsigned publishes;
static void gs_raster_state(uint64_t rec);
static void apply_video_settings_if_changed(void) {}
static void shr_mode_switch_resync(void) {}
static void apply_video_rom_if_changed(void) {}
static uint32_t *acr_slot_open(uint32_t slot) { assert(slot == 0); return canvas; }
static uint32_t ace_cpu_cycles(void) { return 0; }
static uint32_t ace_frame_work_cycles(void) { return 0; }
volatile uint32_t g_ace_render_cpu_cycles;
uint8_t apple_fb_writer_slot(void) { return 0; }
static void appletini_ntsc_set_framebuffer(uint32_t *pixels)
{
    assert(pixels == canvas);
    g_atn_framebuffer = pixels;
}
static void shr_badge_begin(void)
{
    s_shr_badge_geometry_mask = 0;
    s_shr_badge_family_mask = 0;
}
static uint32_t shr_badge_detail(uint8_t page)
{
    return page + s_shr_badge_geometry_mask;
}
static void publish_current_frame(void) { ++publishes; }
static int sw_altcharset(uint32_t sw) { return !!(sw & 4u); }
static int sw_dhires(uint32_t sw) { return !!(sw & 1u); }
static int sw_80col(uint32_t sw) { return !!(sw & 2u); }
enum { MODE_TEXT40, MODE_TEXT80, MODE_HGR, MODE_DHGR, MODE_LORES, MODE_DLORES };
static int pick_mode(uint32_t sw, int line)
{ (void)sw; return line == 42 || line == 84 ? MODE_HGR : MODE_TEXT40; }
static uint16_t scanner_addr_hgr(int line, int cycle, uint32_t sw)
{ (void)line; (void)cycle; (void)sw; return 0x2000; }
static int test_dots;
static uint32_t test_dot(unsigned x)
{
    return 0xFF000000u | ((x & 1u) ? 0xFF0000u : 0u) | ((x * 13u) & 255u);
}
static void step_text40(uint32_t sw)
{
    (void)sw;
    for (unsigned i = 0; i < 14; ++i)
        *g_pVideoAddress++ = test_dots ? test_dot((g_nVideoClockHorz - 25) * 14 + i) :
                             apple_video_iigs_border_bgra(s_gs_screen_color >> 4);
}
static void step_text80(uint32_t sw) { step_text40(sw); }
static void step_hgr_rgb(uint32_t sw)
{
    (void)sw;
    for (unsigned i = 0; i < 14; ++i) *g_pVideoAddress++ = 0xFFFFFFFFu;
}
static void step_dhgr_rgb(uint32_t sw) { step_text40(sw); }
static void step_lores_crisp(uint32_t sw) { step_text40(sw); }
static void step_dlores_crisp(uint32_t sw) { step_text40(sw); }
static void linear_text_overlay_capture_on_gap(void) {}
static unsigned overlay_writes;
static void linear_text_overlay_capture_on_write(uint32_t a, uint8_t d)
{ (void)a; (void)d; ++overlay_writes; }
static void linear_text_overlay_capture_on_command(uint8_t d, uint32_t n) { (void)d; (void)n; }
static uint8_t post_wide;
static void shr_update_post_wide(uint8_t want) { post_wide = want; }
/* RENDERER */

static void apply_record(uint64_t rec, uint64_t next1, uint64_t next2)
{
    const unsigned sample = 0; /* The host fixture has no ARM cycle counter. */
    /* EGRESS */
}
static uint64_t cycle_record(unsigned line, unsigned cycle)
{
    return (1ULL << ACE_BIT_FRAME_EN) |
           ((uint64_t)line << ACE_BIT_LINE_IN_FRAME_LO) |
           ((uint64_t)cycle << ACE_BIT_CYCLE_IN_LINE_LO);
}
static uint64_t io_record(unsigned line, unsigned cycle, uint16_t addr, uint8_t data)
{
    return ((uint64_t)ACE_RECORD_KIND_GS_IO << ACE_BIT_RECORD_KIND_LO) |
           ((uint64_t)line << ACE_BIT_IO_LINE_LO) |
           ((uint64_t)cycle << ACE_BIT_IO_CYCLE_LO) |
           ((uint64_t)addr << ACE_BIT_IO_ADDR_LO) |
           ((uint64_t)data << ACE_BIT_IO_DATA_LO);
}
static void feed_record(uint64_t record) { apply_record(record, 0, 0); }
static void write_aux(uint64_t tick, uint16_t addr, uint8_t data)
{
    feed_record(tick | ((uint64_t)(0x10000u | addr) << ACE_BIT_ADDR_DECODE_LO) |
         (1ULL << ACE_BIT_ADDR_DECODE_EN) | data);
}
void apple_cycle_renderer_on_record_lookahead(uint64_t rec, uint64_t next1, uint64_t next2)
{
    (void)next1;
    (void)next2;
    if (!rec) {
        gs_raster_gap();
    } else {
        (void)dispatch_gs_record(rec);
    }
}

static void finish_top_border(void)
{
    const unsigned old = publishes;
    for (unsigned c = 1; c <= 4; ++c) {
        assert(publishes == old);
        feed_record(cycle_record(0, c));
    }
}

static double host_seconds(void)
{
#ifdef _WIN32
    LARGE_INTEGER value, frequency;
    assert(QueryPerformanceFrequency(&frequency));
    assert(QueryPerformanceCounter(&value));
    return (double)value.QuadPart / (double)frequency.QuadPart;
#else
    return (double)clock() / CLOCKS_PER_SEC;
#endif
}

static void benchmark(uint64_t snapshot, unsigned write_every_tick)
{
    enum { FRAMES = 120, LINES = 262, CYCLES = 65 };
    const unsigned records = FRAMES * (1 + LINES * CYCLES * (1 + write_every_tick)) + 5u;
    const unsigned initial_publishes = publishes;
    const unsigned initial_writes = g_bus_writes_seen;

    feed_record(0);
    feed_record(snapshot);
    for (unsigned i = 0; i < GS_GAP_QUEUE_BOUND; ++i)
        feed_record(cycle_record(i / CYCLES, i % CYCLES));
    const double before = host_seconds();
    for (unsigned frame = 0; frame < FRAMES; ++frame) {
        feed_record(snapshot);
        for (unsigned line = 0; line < LINES; ++line) {
            for (unsigned c = 0; c < CYCLES; ++c) {
                const uint64_t tick = cycle_record(line, c);
                feed_record(tick);
                if (write_every_tick)
                    write_aux(tick, (uint16_t)(0x2000u + (line * CYCLES + c) % 32000u),
                              (uint8_t)(frame + c));
            }
        }
    }
    feed_record(snapshot);
    finish_top_border();
    const double seconds = host_seconds() - before;
    assert(seconds > 0 && publishes - initial_publishes == FRAMES);
    assert(g_bus_writes_seen - initial_writes == FRAMES * LINES * CYCLES * write_every_tick);
    printf("Host -O2 %s: %u records in %.3f s, %.2f M records/s, %.1f selected frames/s\n",
           write_every_tick ? "ticks + separate write each tick" : "ticks only",
           records, seconds, records / seconds / 1000000.0, FRAMES / seconds);
}

static uint32_t reference_pixel(int line, int x)
{
    if (line == 194) {
        /* C034 written after cycles 25,28,...,64 on a pure border row. */
        const int cell = x / 16;
        return apple_video_iigs_border_bgra(cell >= 42 ? 2 : (cell / 3) % 2 + 1);
    }
    if (x < 32 || x >= 672) return apple_video_iigs_border_bgra(7);
    if ((line >= 2 && line < 42) || line == 82 || line == 83 || line == 85)
        return 0xFFFF0000u;
    if (line == 42 || line == 84) return 0xFFFFFFFFu;
    return apple_video_iigs_border_bgra(6);
}

static void check_crt_pixels(int line, int shift, int pattern)
{
    const uint32_t *row = canvas + (line + COMP_APPLE_GS_ACTIVE_Y) * COMP_APPLE_GS_WIDTH;
    for (int x = 0; x < 704; ++x) {
        int u = x * 16 - shift;
        if (u < 0) u = 0;
        if (u > 703 * 16) u = 703 * 16;
        const uint32_t a = reference_pixel(pattern, u / 16);
        const uint32_t b = reference_pixel(pattern, u / 16 + 1);
        for (int k = 0; k < 32; k += 8) {
            const int value = (((a >> k) & 255) * (16 - u % 16) +
                               ((b >> k) & 255) * (u % 16) + 8) / 16;
            assert((int)((row[x] >> k) & 255) == value);
        }
    }
}

static void check_crt_line(int line, int shift)
{
    check_crt_pixels(line, shift, line);
}

/* Switch before the first active row. A change in the last active cell
 * must have no effect on any of the earlier rows. */
static void check_first_rows(uint64_t legacy_snapshot, uint64_t shr_snapshot)
{
    for (unsigned pass = 0; pass < 4; ++pass) {
        const unsigned old = publishes;
        const int shr_first = !(pass & 1);
        const int mixed = pass < 2;
        const uint8_t first = shr_first ? 0xC1 : 0x41;
        for (unsigned line = 0; line < 262; ++line) {
            for (unsigned c = line ? 0 : 5; c < 65; ++c) {
                feed_record(cycle_record(line, c));
                if ((line == 0 && c == 18) || (line == 200 && c == 0))
                    feed_record(io_record(line, c, 0xC029, first));
                if (mixed && line == 199 && c == 63)
                    feed_record(io_record(line, c, 0xC029, first ^ 0x80));
            }
        }
        feed_record(shr_first ? shr_snapshot : legacy_snapshot);
        finish_top_border();
        assert(publishes == old + 1);
        const int sign = shr_first ? -1 : 1;
        check_crt_pixels(0, sign * 288, shr_first ? 2 : 0);
        check_crt_pixels(1, sign * 239, shr_first ? 2 : 0);
        check_crt_pixels(40, 0, shr_first ? 2 : 0);
    }
    puts("Line-zero CRT shifts in both directions with and without a last-cell switch");
}

/* Change mode in vertical blanking, then leave it alone for the
 * whole next picture. Line zero must inherit the remaining shift. */
static void check_blanking(uint64_t legacy_snapshot, uint64_t shr_snapshot)
{
    const unsigned lead[] = {2, 2, 40, 40};
    for (unsigned pass = 0; pass < 4; ++pass) {
        const int shr = !(pass & 1);
        const uint64_t next = shr ? shr_snapshot : legacy_snapshot;
        const unsigned old = publishes;
        for (unsigned frame = 0; frame < 2; ++frame) {
            for (unsigned line = 0; line < 262; ++line) {
                for (unsigned c = line ? 0 : 5; c < 65; ++c) {
                    feed_record(cycle_record(line, c));
                    if (!frame && line == 262 - lead[pass] && c == 18)
                        feed_record(io_record(line, c, 0xC029, shr ? 0xC1 : 0x41));
                }
            }
            feed_record(next);
            finish_top_border();
        }
        assert(publishes == old + 2);
        const int sign = shr ? -1 : 1;
        check_crt_pixels(0, lead[pass] == 2 ? sign * 198 : 0, shr ? 2 : 0);
        check_crt_pixels(1, lead[pass] == 2 ? sign * 164 : 0, shr ? 2 : 0);
        check_crt_pixels(40, 0, shr ? 2 : 0);
    }
    puts("Two or forty blank lines before a pure SHR or legacy picture");
}

static void check_crt_frame(uint64_t legacy_snapshot)
{
    const int profile[40] = {
        288,239,198,164,135,112,93,77,64,53,44,36,30,25,20,17,14,12,10,
        8,6,5,4,4,3,2,2,2,1,1,1,1,1
    };
    for (unsigned a = 0x2000; a < 0x9E20; ++a) aux_memory[a] = 0;
    aux_memory[0x9E01] = 0x0F;
    for (unsigned line = 0; line < 262; ++line) {
        for (unsigned c = line ? 0 : 5; c < 65; ++c) {
            feed_record(cycle_record(line, c));
            if (c == 18) {
                if (line == 2 || line == 82 || line == 85 || line == 128)
                    feed_record(io_record(line, c, 0xC029, 0xC1));
                if (line == 42 || line == 84 || line == 86 || line == 190)
                    feed_record(io_record(line, c, 0xC029, 0x41));
            }
            if (line == 194 && c >= 25 && (c - 25) % 3 == 0)
                feed_record(io_record(line, c, 0xC034, 1 + ((c - 25) / 3) % 2));
        }
    }
    feed_record(legacy_snapshot);
    finish_top_border();
    assert(publishes == 4);
    check_crt_line(0, 0);
    for (int i = 0; i < 40; ++i) {
        check_crt_line(2 + i, -profile[i]);
        check_crt_line(42 + i, profile[i]);
    }
    check_crt_line(82, -288);
    check_crt_line(83, -239);
    check_crt_line(84, 91);
    check_crt_line(85, -213);
    check_crt_line(194, 135);
    puts("Native CRT text/SHR/HGR, early reversals, both edges and C034 below row 191");
}

static void check_legacy_width(uint64_t legacy_snapshot)
{
    test_dots = 1;
    for (unsigned pass = 0; pass < 4; ++pass) {
        const unsigned old = publishes;
        for (unsigned line = 0; line < 262; ++line) {
            for (unsigned c = line ? 0 : 5; c < 65; ++c) {
                feed_record(cycle_record(line, c));
                /* One SHR cell, either at the very end or inside a text row.
                 * Every frame also switches in blanking. */
                if ((pass == 1 && line == 199 && c == 63) ||
                    (pass == 2 && line == 120 && c == 41) || (line == 210 && c == 8))
                    feed_record(io_record(line, c, 0xC029, 0xC1));
                if ((line == 120 && c == 42) || (line == 200 && c == 0) ||
                    (line == 210 && c == 12))
                    feed_record(io_record(line, c, 0xC029, 0x41));
            }
        }
        feed_record(legacy_snapshot);
        finish_top_border();
        assert(publishes == old + 1);
        for (unsigned y = 0; y < 192; ++y) {
            if (y == 42 || y == 84) { check_crt_line(y, 0); continue; }
            const uint32_t *row = canvas + (y + 16) * 704;
            for (unsigned x = 0; x < 32; ++x) {
                assert(row[x] == apple_video_iigs_border_bgra(7));
                assert(row[672 + x] == apple_video_iigs_border_bgra(7));
            }
            for (unsigned x = 0; x < 640; ++x) {
                if (pass == 2 && y == 120 && x / 16 == 17) {
                    assert(row[32 + x] == 0xFFFF0000u);
                    continue;
                }
                const unsigned a = x * 7 / 8;
                const unsigned b = (x * 7 + 6) / 8;
                const unsigned f = a == b ? 0 : (((x * 7 + 7) % 8) * 16 + 3) / 7;
                for (unsigned k = 0; k < 32; k += 8) {
                    const unsigned value = (((test_dot(a) >> k) & 255) * (16 - f) +
                                            ((test_dot(b) >> k) & 255) * f + 8) / 16;
                    assert(((row[32 + x] >> k) & 255) == value);
                }
            }
        }
    }
    test_dots = 0;
    puts("Full 640-dot legacy width before, during and after SHR, both borders");
}

static void check_border_phase(uint64_t snapshot)
{
    const unsigned old = publishes;
    /* Start from settled legacy after the blanking tests. */
    for (unsigned line = 0; line < 262; ++line) {
        for (unsigned c = line ? 0 : 5; c < 65; ++c) {
            feed_record(cycle_record(line, c));
            /* Stock Split trace in scanner cycles. Black follows the line wrap. */
            if (line == 195 || line == 205) {
                if (c == 23 || c == 31) feed_record(io_record(line, c, 0xC034, 2));
                if (c == 39 || c == 47) feed_record(io_record(line, c, 0xC034, 15));
                if (c == 55 || c == 63) feed_record(io_record(line, c, 0xC034, 1));
            }
            if ((line == 196 || line == 206) && c == 6)
                feed_record(io_record(line, c, 0xC034, 0));
            /* One SHR cell between two exposed legacy border runs. */
            if (line == 198 && (c == 62 || c == 63))
                feed_record(io_record(line, c, 0xC029, c == 62 ? 0xC1 : 0x41));
            if (line == 199 && c <= 3)
                feed_record(io_record(line, c, 0xC034, 3 + c));
        }
    }
    feed_record(snapshot);
    for (unsigned c = 1; c <= 4; ++c) {
        assert(publishes == old);
        feed_record(cycle_record(0, c));
        if (c == 3) feed_record(io_record(0, c, 0xC034, 9));
    }
    assert(publishes == old + 1);
    for (unsigned x = 0; x < 704; ++x) {
        const uint32_t color = apple_video_iigs_border_bgra(x < 224 ? 2 : x < 480 ? 15 : 1);
        assert(canvas[(195 + 16) * 704 + x] == color);
        assert(canvas[(205 + 16) * 704 + x] == color);
        const uint32_t tail = x < 640 ? apple_video_iigs_border_bgra(0) :
            x < 656 ? 0xFFFF0000u : apple_video_iigs_border_bgra(3 + (x - 640) / 16);
        assert(canvas[(198 + 16) * 704 + x] == tail);
        assert(canvas[15 * 704 + x] == apple_video_iigs_border_bgra(x < 640 ? 0 : x < 688 ? 7 : 9));
    }
    puts("Native Split joins at 224/480, mixed SHR tail, right border and frame wrap");
}

int main(int argc, char **argv)
{
    const uint64_t snapshot =
        ((uint64_t)ACE_RECORD_KIND_GS_STATE << ACE_BIT_RECORD_KIND_LO) |
        (1ULL << ACE_BIT_FRAME_EN) | (0x6AULL << ACE_BIT_GS_C022_LO) |
        (0xA0ULL << ACE_BIT_GS_C029_LO) | (7ULL << ACE_BIT_GS_BORDER_LO) |
        (1ULL << ACE_BIT_GS_PHASE_LOCKED) | (1ULL << ACE_BIT_GS_FRAME_SELECTED);
    const uint32_t border = COMP_APPLE_GS_ACTIVE_Y * COMP_APPLE_GS_WIDTH;
    const uint32_t first = border + COMP_APPLE_GS_ACTIVE_X;

    const uint64_t pre_id = (uint64_t)ACE_RECORD_KIND_GS_SHADOW << ACE_BIT_RECORD_KIND_LO;
    for (unsigned i = 0; i < 5; ++i) {
        static const uint8_t signature[] = {0xC1, 0xB2, 0xCC, 0xE9, 0xFF};
        feed_record(pre_id | ((uint64_t)(0x0878u + i) << ACE_BIT_ADDR_DECODE_LO) |
                    (1ULL << ACE_BIT_ADDR_DECODE_EN) | signature[i]);
    }
    write_aux(pre_id, 0x9DF8, 1);
    write_aux(pre_id, 0x2000, 0x11);
    assert(!s_gs_active && !overlay_writes && !post_wide);
    assert(g_main_bank[0x087C] == 0xFF && g_aux_bank[0x9DF8] == 1 && g_aux_bank[0x2000] == 0x11);
    assert(dispatch_gs_record(pre_id) && !apple_cycle_renderer_needs_phase_lookahead(pre_id));

    feed_record(snapshot & ~(1ULL << ACE_BIT_GS_PHASE_LOCKED));
    feed_record(cycle_record(0, 0));
    feed_record(cycle_record(0, 1));
    assert(!s_gs_raster_armed && publishes == 0);
    assert(!apple_cycle_renderer_needs_phase_lookahead(cycle_record(0, 2)));

    for (unsigned i = 0; i < sizeof(canvas) / sizeof(canvas[0]); ++i)
        canvas[i] = 0xDEADBEEF;
    write_aux(0, 0x9DF8, 1);
    write_aux(0, 0x9DFC, 0xD3);
    write_aux(0, 0x9DFD, 0xC8);
    write_aux(0, 0x9DFE, 0xD2);
    write_aux(0, 0x9DFF, 0xB5); /* Near miss must stay on the native raster. */
    assert(!post_wide);

    /* Prepare AUX while SHR is still off. */
    write_aux(0, 0x2004, 0x11);
    write_aux(0, 0x2008, 0x22);
    write_aux(0, 0x9E02, 0x12);
    write_aux(0, 0x9E04, 0x34);
    feed_record(snapshot);
    for (unsigned c = 0; c < 25; ++c) {
        feed_record(cycle_record(0, c));
    }

    /* The same-timestamp palette and pixel writes follow the rendered cell. */
    s_shr_color_bank = g_aux_bank;
    assert(shr_read_palette_color(0x9E00, 1) == 0xFF001122u);
    const uint32_t old = shr_read_palette_color(0x9E00, 1);
    write_aux(cycle_record(0, 25), 0x9E02, 0x56);
    assert(canvas[first] == old && g_aux_bank[0x9E02] == 0x56);
    const uint32_t updated = shr_read_palette_color(0x9E00, 1);
    assert(updated != old);
    write_aux(cycle_record(0, 26), 0x2004, 0x22);
    assert(canvas[first + 16] == old);
    feed_record(io_record(0, 26, 0xC034, 9));
    feed_record(cycle_record(0, 27));
    assert(canvas[border] == apple_video_iigs_border_bgra(7));
    assert(canvas[border + 16] == apple_video_iigs_border_bgra(9));
    feed_record(io_record(0, 27, 0xC029, 0));
    feed_record(cycle_record(0, 28));
    assert(canvas[first + 32] == shr_read_palette_color(0x9E00, 2));
    assert(canvas[first + 48] == apple_video_iigs_border_bgra(6));

    feed_record(io_record(0, 28, 0xC029, 0x80));
    write_aux(cycle_record(0, 29), 0x9D01, 0x80);
    write_aux(cycle_record(0, 30), 0x9E10, 0x78);
    for (unsigned c = 31; c < 65; ++c) feed_record(cycle_record(0, c));
    for (unsigned c = 0; c <= 25; ++c) feed_record(cycle_record(1, c));
    assert(canvas[first + COMP_APPLE_GS_WIDTH] == shr_read_palette_color(0x9E00, 8));
    assert(s_gs_line_palette[1] == updated);
    for (unsigned c = 26; c < 65; ++c) feed_record(cycle_record(1, c));
    for (unsigned line = 2; line < 262; ++line)
        for (unsigned c = 0; c < 65; ++c) feed_record(cycle_record(line, c));
    assert(publishes == 0);
    feed_record(snapshot);
    feed_record(cycle_record(0, 0));
    assert(publishes == 0);
    finish_top_border();
    assert(publishes == 1 && s_frame_display_mode == APPLE_FB_DISPLAY_MODE_GS);
    for (unsigned i = 0; i < sizeof(canvas) / sizeof(canvas[0]); ++i)
        assert(canvas[i] != 0xDEADBEEF);
    assert(g_main_bank[0x087C] == 0xFF);

    feed_record(0);
    assert(!s_gs_raster_armed && s_gs_wait_state);
    feed_record(io_record(0, 2, 0xC029, 0));
    assert(vidhd_shr_enabled());
    /* An older queued zero, an intervening reset snapshot and then a
     * partial old frame cannot arm or publish while recovering. */
    feed_record(snapshot);
    feed_record(snapshot);
    feed_record(snapshot | (1ULL << ACE_BIT_GS_RESET));
    feed_record(cycle_record(0, 0));
    feed_record(cycle_record(0, 1));
    assert(!s_gs_raster_armed && s_gs_wait_state && publishes == 1);
    for (unsigned i = 2; i < GS_GAP_QUEUE_BOUND + 2; ++i)
        feed_record(cycle_record(i / 65, i % 65));
    feed_record(snapshot & ~(1ULL << ACE_BIT_GS_PHASE_LOCKED));
    feed_record(snapshot);
    feed_record(cycle_record(0, 0));
    feed_record(cycle_record(0, 1));
    assert(!s_gs_raster_armed && s_gs_wait_state && publishes == 1);
    for (unsigned i = 2; i < 262u * 65u; ++i)
        feed_record(cycle_record(i / 65, i % 65));
    feed_record(snapshot);
    finish_top_border();
    assert(s_gs_raster_armed && !s_gs_wait_state && publishes == 1);

    /* A cadence change at the boundary can publish the completed old frame.
     * A rephase that truncates a PAL frame beyond line 262 cannot. */
    const uint64_t pal_snapshot = snapshot | (0x10ULL << ACE_BIT_GS_C02B_LO);
    for (unsigned line = 0; line < 262; ++line)
        for (unsigned c = (line == 0 ? 5 : 0); c < 65; ++c) feed_record(cycle_record(line, c));
    feed_record(io_record(261, 64, 0xC02B, 0x10));
    feed_record(pal_snapshot);
    finish_top_border();
    assert(publishes == 2 && s_scanner_frame_lines == 312 && s_gs_raster_armed);

    for (unsigned line = 0; line <= 280; ++line)
        for (unsigned c = (line == 0 ? 5 : 0); c < 65; ++c) feed_record(cycle_record(line, c));
    feed_record(io_record(280, 64, 0xC02B, 0));
    feed_record(snapshot);
    finish_top_border();
    assert(publishes == 2 && s_scanner_frame_lines == 262 && s_gs_raster_armed);
    const uint64_t legacy_snapshot = snapshot & ~(0x80ULL << ACE_BIT_GS_C029_LO);
    feed_record(legacy_snapshot & ~(1ULL << ACE_BIT_GS_PHASE_LOCKED));
    feed_record(legacy_snapshot);
    for (unsigned line = 0; line < 262; ++line)
        for (unsigned c = 0; c < 65; ++c) feed_record(cycle_record(line, c));
    feed_record(legacy_snapshot);
    finish_top_border();
    assert(publishes == 3 && s_frame_format_detail == APPLE_FB_FORMAT_UNKNOWN);
    assert(extended_frames == 0);
    puts("Native before-write raster replay, border, SCB, mode changes and gap recovery");
    check_crt_frame(legacy_snapshot);
    check_legacy_width(legacy_snapshot);
    check_first_rows(legacy_snapshot, snapshot);
    check_blanking(legacy_snapshot, snapshot);
    check_border_phase(legacy_snapshot);
    if (argc == 2 && strcmp(argv[1], "--benchmark") == 0) {
        printf("Host compiler %s\n", __VERSION__);
        benchmark(snapshot, 0);
        benchmark(snapshot, 1);
    }
    return 0;
}
