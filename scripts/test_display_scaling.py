#!/usr/bin/env python3
"""Compile production scaling and compare clipped output pixels and guards."""

import os
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "display_scaling_test"


def main():
    compiler = os.environ.get("CC") or shutil.which("gcc")
    if not compiler:
        for candidate in (
            "C:/msys64/ucrt64/bin/gcc.exe",
            "E:/AMDDesignTools/2025.2/tps/mingw/10.0.0/win64.o/nt/bin/gcc.exe",
        ):
            if Path(candidate).exists():
                compiler = candidate
                break
    if not compiler:
        raise RuntimeError("Set CC to a native GCC compiler")
    BUILD.mkdir(parents=True, exist_ok=True)
    compositor = (ROOT / "ps_sources/frontend/compositor.c").read_text(encoding="utf-8")
    timer = compositor[compositor.index("static uint32_t ticks_to_us"):compositor.index("/* ---------- Apple subwindow ghosting")]
    effects = compositor[compositor.index("#define EFFECT_HISTORY_STRIDE"):
                         compositor.index("/* ---------- Format badge")]
    borders = compositor[compositor.index("static void fill_border_rect"):
                         compositor.index("static int draw_apple_subwindow")]
    apple_drawing = compositor[compositor.index("static int draw_apple_subwindow"):
                               compositor.index("/* ---------- PC Transporter picture")]
    tick = compositor[compositor.index("int compositor_tick(void)"):]
    begin_picture = tick[tick.index("    memset(&s_pixel_mask[s_writer_idx]"):tick.index("    s_pixel_mask_collecting = 1U;")]
    finish_picture = tick[tick.index("    if (apple_drawn) {"):tick.index("    s_pixel_mask_collecting = 0U;")]
    size_api = compositor[compositor.index("void compositor_set_size_multiplier"):
                          compositor.index("void compositor_init")]
    overlay = (ROOT / "ps_sources/frontend/linear_text_overlay.c").read_text(encoding="utf-8")
    overlay_palette = overlay[overlay.index("#define RGB565_CONST"):
                              overlay.index("static linear_text_overlay_config_t")]
    overlay_drawing = overlay[overlay.index("static const uint8_t *glyph_for"):]
    # Supply the board clock to the same conversion helper the compositor uses.
    (BUILD / "xiltimer.h").write_text("#define COUNTS_PER_SECOND 666666687U / 2U\n")
    source = BUILD / "display_scaling.c"
    source.write_text(r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fb16.h"
#include "compositor_layout.h"
#include "display_modes.h"
#include "video_mono.h"
#include "video_blur.h"
#include "video_glow.h"
#include "video_ghosting.h"
#include "video_pixel_mask.h"
#include "scanlines.h"
#include "linear_text_overlay.h"
#include "linear_text_overlay_font.h"
#include "apple_fb_handoff.h"
static int smartport_service_has_pending(void) { return 0; }
static void smartport_service_poll(void) {}
static uint8_t s_video_dot_bleed = APPLETINI_VIDEO_DOT_BLEED_LIGHT;
static uint8_t s_video_pixel_mask;
static video_tone_t s_video_tone;
static video_tone_lut_t s_tone_lut;
static uint8_t s_force_full_refresh;
static uint8_t s_border_enabled, s_border_flood, s_scanlines_mode;
static uint8_t s_video_ghosting_strength, s_video_blur_strength, s_video_glow_strength;
typedef uint64_t XTime;
#include "timer_us.h"
static unsigned source_reads;
static void count_source_read(uint32_t *dst, const uint32_t *src, int width) {
    ++source_reads;
    fb16_copy_bgra32_row(dst, src, width);
}
#define fb16_copy_bgra32_row count_source_read
''' + timer + effects + size_api + borders + r'''
static uint32_t test_apple[COMP_APPLE_SLOT_BYTES / sizeof(uint32_t)];
static uintptr_t test_apple_slots[COMP_APPLE_SLOT_COUNT];
#define comp_apple_slot_addr test_apple_slots
static uint32_t test_display_mode, test_format_detail;
static uint8_t test_border_color = 12;
static uint8_t s_format_badge_enabled;
static int badge_x, badge_y, badge_width;
volatile uint32_t g_compositor_last_apple_slot, g_compositor_last_apple_mode;
uint32_t apple_fb_reader_display_mode(void) { return test_display_mode; }
static uint32_t test_claimed_seq;
uint32_t apple_fb_reader_claimed_seq(void) { return test_claimed_seq; }
uint32_t apple_fb_reader_format_detail(void) { return test_format_detail; }
uint8_t apple_fb_reader_border_color(void) { return test_border_color; }
const uint32_t *apple_fb_reader_override_frame(void) { return NULL; }
''' + compositor[compositor.index("static inline int compositor_apple_effects_active"):compositor.index("/* ---------- Slot picking")] + r'''
static void draw_format_badge(uint16_t *fb, int x, int y, int w) {
    (void)fb; badge_x = x; badge_y = y; badge_width = w;
}
''' + apple_drawing + r'''
static video_pixel_mask_frame_t s_pixel_mask[1];
static int s_dot_mask_supported = 1;
static void begin_picture(void) {
    const unsigned s_writer_idx = 0, s_pixel_mask_supported = 1, s_tone_supported = 1;
''' + begin_picture + r'''
}
static struct { int x, y, width, height, valid; } s_picture_rect[1];
static uint32_t g_compositor_apple_frames_drawn, s_composited_apple_seq;
static void finish_picture(int apple_drawn) {
    const unsigned s_writer_idx = 0, apple_seq = 1;
''' + finish_picture + r'''
}
''' + overlay_palette + r'''
static linear_text_overlay_config_t s_active;
static uint8_t s_visible = 1;
static const uint8_t overlay_cells[] = {'A', 0x1E, 'B', 0x42, 'C', 0x3F, 'D', 0x65};
static void process_frame_request(void) {}
static uint8_t blink_phase_on(void) { return 1; }
static const volatile uint8_t *shadow_slot(uint8_t slot) { (void)slot; return overlay_cells; }
#define REG_READ(reg) ((void)(reg), 0U)
''' + overlay_drawing + r'''
#define GUARD 128
#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)
static uint16_t *storage, *fb;
static uint32_t src[648 * 400];
static uint16_t overlay_reference[1280 * 800];

static void check_shr_reads(void) {
    const comp_viewport_t *v = &comp_shr_viewport;
    test_apple_slots[0] = (uintptr_t)test_apple;
    test_display_mode = APPLE_FB_DISPLAY_MODE_SHR;
    s_video_ghosting_strength = APPLETINI_VIDEO_GHOSTING_STRONG;
    s_video_blur_strength = s_video_glow_strength = s_scanlines_mode = 0;
    s_border_flood = s_border_enabled = 0;
    for (unsigned pass = 0; pass < 3; ++pass) {
        /* Progressive, interlaced, then mutable 400-line override. */
        test_claimed_seq = pass == 2 ? 0 : pass + 1;
        test_format_detail = APPLE_FB_FORMAT_DETAIL(APPLE_FB_FORMAT_SHR_320, 0,
            pass == 1 ? APPLE_FB_FORMAT_PAGE_INTERLACE : APPLE_FB_FORMAT_PAGE_NONE);
        for (unsigned y = 0; y < 400; ++y)
            for (unsigned x = 0; x < 640; ++x)
                test_apple[y*640+x] = (pass && (y & 1)) ? 0xff00ff00U : 0xffff0000U;
        effect_clear_history();
        source_reads = 0;
        CHECK(draw_apple_subwindow(fb, 0));
        CHECK(source_reads == (pass ? 400 : 200));
        for (int y = 0; y < 400; ++y)
            CHECK(fb[(v->y + y*v->scale)*FB16_WIDTH + v->x] ==
                  fb16_from_bgra32(test_apple[y*640]));
        source_reads = 0;
        CHECK(draw_apple_subwindow(fb, 0));
        CHECK(source_reads == (pass == 2 ? 400 : 0));
    }
    effect_clear_history();
    test_claimed_seq = 0;
    puts("PASS SHR input reads: 200 progressive, 400 interlaced/override, 0 settled");
}

static void check_settled_rows(void) {
    const uint32_t bright[18] = { [17] = 0xFFFFFFFFU };
    const uint32_t dark[18] = { 0 };
    effect_input_t interlace = {bright, 9, 0, NULL};
    effect_input_t paired = {dark, 9, 1, NULL};
    const uint8_t strength = APPLETINI_VIDEO_GHOSTING_MEDIUM;
    effect_clear_history();
    CHECK((effect_source_row(&interlace, 0, 9, strength, 7)[8] & 255U) == 0);
    CHECK((effect_source_row(&interlace, 1, 9, strength, 7)[8] & 255U) == 255);
    CHECK(interlace.loaded == bright + 9);
    effect_source_row(&paired, 0, 9, strength, 8);
    CHECK(paired.loaded == dark && s_effect_settled_seq[0] == 8);
    CHECK((effect_source_row(&paired, 1, 9, strength, 8)[8] & 255U) > 0);
    CHECK(paired.loaded == dark && s_effect_settled_seq[1] == 0);
    /* The even row has settled. The odd row must still load its input. */
    for (int i = 0; i < 48; ++i) {
        paired.loaded = NULL;
        effect_source_row(&paired, 0, 9, strength, 8);
        CHECK(paired.loaded == NULL);
        effect_source_row(&paired, 1, 9, strength, 8);
        if (!i) CHECK(paired.loaded == dark);
    }
    CHECK(paired.loaded == NULL && s_effect_settled_seq[1] == 8);
    interlace.loaded = NULL;
    CHECK((effect_source_row(&interlace, 1, 9, strength, 0)[8] & 255U) == 255);
    CHECK(!s_effect_settled_seq[1]);
    effect_clear_history();
    CHECK((effect_source_row(&paired, 1, 9, strength, 8)[8] & 255U) == 0);
    CHECK(paired.loaded == dark);
    effect_clear_history();
}

static void reset_output(void) {
    for (size_t i = 0; i < (size_t)FB16_MAX_WIDTH * FB16_MAX_HEIGHT + 2 * GUARD; ++i)
        storage[i] = 0x1357;
}
static void check_guards(void) {
    for (int i = 0; i < GUARD; ++i) CHECK(storage[i] == 0x1357);
    for (size_t i = GUARD + (size_t)FB16_WIDTH * FB16_HEIGHT;
         i < GUARD + (size_t)FB16_MAX_WIDTH * FB16_MAX_HEIGHT + GUARD; ++i)
        CHECK(storage[i] == 0x1357);
}
static uint16_t shade(uint16_t p,unsigned phase,unsigned sy,unsigned scan) {
    unsigned q=!scan || sy==1 ? 4 : sy==4 ? (phase>=4-scan ? 0:4) : phase==1 ? 4-scan:4;
    return (uint16_t)((((p>>11)*q/4)<<11)|(((((p>>5)&63)*q/4))<<5)|((p&31)*q/4));
}
static void check_blit(const comp_viewport_t *v, int shr, int woven,
                        unsigned scan, int effects_on) {
    const int sx = v->scale, sy = (shr || woven) ? sx : 2 * sx;
    const int w = shr ? 640 : woven ? 560 : 616;
    const int h = shr ? 400 : woven ? 384 : 224;
    const int stride = w + 8;
    const int ox = (shr || woven) ? v->x : v->border_x;
    const int oy = (shr || woven) ? v->y : v->border_y;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < stride; ++x)
            src[y * stride + x] = 0xFF000000U |
                ((uint32_t)((x * 17) & 255) << 16) |
                ((uint32_t)((y * 13) & 255) << 8) | ((x + y) & 255);
    reset_output();
    if (effects_on) {
        effect_clear_history();
        blit_apple_effects_scaled(fb, ox, oy, src, w, h, stride, sx, sy,
                                   scan, APPLETINI_VIDEO_GHOSTING_LIGHT, 0, 0, 0, 0);
    } else {
        blit_apple_scaled_serviced(fb, ox, oy, src, w, h, stride, sx, sy, scan);
    }
    check_guards();
    for (int y = 0; y < FB16_HEIGHT; ++y) {
        for (int x = 0; x < FB16_WIDTH; ++x) {
            uint16_t want = 0x1357;
            if (x >= ox && x < ox + w * sx && y >= oy && y < oy + h * sy) {
                want = shade(fb16_from_bgra32(src[((y - oy) / sy) * stride + (x - ox) / sx]),(y-oy)%sy,sy,scan);
            }
            CHECK(fb[y * FB16_WIDTH + x] == want);
        }
    }
}
static void check_shr_border(const comp_viewport_t *v, unsigned scan) {
    reset_output();
    draw_solid_border_ring(fb, v->border_x, v->border_y,
                             v->border_width, v->border_height,
                             v->x, v->y, v->width, v->height,
                             0xFFFF, scan, v->scale);
    draw_border_flood(fb, v->border_x, v->border_y,
                       v->border_width, v->border_height,
                       0xFFFF, scan, v->scale);
    check_guards();
    for (int y = 0; y < FB16_HEIGHT; ++y) {
        for (int x = 0; x < FB16_WIDTH; ++x) {
            const int active = x >= v->x && x < v->x + v->width &&
                y >= v->y && y < v->y + v->height;
            const unsigned phase = (unsigned)(y - v->border_y) & (v->scale - 1U);
            const uint16_t want = active ? 0x1357 : shade(0xFFFF,phase,v->scale,scan);
            CHECK(fb[y * FB16_WIDTH + x] == want);
        }
    }
}
static void check_overlay(int shr) {
    const int width = FB16_WIDTH, height = FB16_HEIGHT;
    const uint8_t preference = comp_layout_size_multiplier();
    const int canvas_w = shr ? 1280 : 1120;
    const int canvas_h = shr ? 800 : 768;
    /* Reference pixels always use the original 2x logical canvas. */
    comp_layout_set_size_multiplier(0);
    CHECK(comp_layout_set_output_size(1920, 1080));
    CHECK(fb16_set_size(1920, 1080));
    comp_viewport_t v = shr ? comp_shr_viewport : comp_legacy_viewport;
    memset(&s_active, 0, sizeof(s_active));
    s_active.config = LTO_CONFIG_CP437 | LTO_CONFIG_FONT_8X16;
    s_active.cols = s_active.rows = 2;
    s_active.origin_x = 5;
    s_active.origin_y = 7;
    s_active.scale = 0x12;
    reset_output();
    linear_text_overlay_draw(fb, shr);
    check_guards();
    for (int y = 0; y < canvas_h; ++y)
        memcpy(overlay_reference + y * canvas_w,
               fb + (y + v.y) * FB16_WIDTH + v.x, canvas_w * sizeof(*fb));
    comp_layout_set_size_multiplier(preference);
    CHECK(comp_layout_set_output_size(width, height));
    CHECK(fb16_set_size(width, height));
    v = shr ? comp_shr_viewport : comp_legacy_viewport;
    reset_output();
    linear_text_overlay_draw(fb, shr);
    check_guards();
    for (int y = 0; y < FB16_HEIGHT; ++y) {
        for (int x = 0; x < FB16_WIDTH; ++x) {
            uint16_t want = 0x1357;
            if (x >= v.x && x < v.x + v.width && y >= v.y && y < v.y + v.height)
                want = overlay_reference[((y - v.y) * 2 / v.scale) * canvas_w +
                                          (x - v.x) * 2 / v.scale];
            CHECK(fb[y * FB16_WIDTH + x] == want);
        }
    }
}
static void check_small_effects(void) {
    uint16_t reference[5][9];
    for (int i = 0; i < 45; ++i)
        src[i] = 0xFF000000U | ((i * 87159U) & 0xFFFFFFU);
    for (unsigned mono = 0; mono < 2; ++mono) {
        for (unsigned blur = 0; blur < 4; ++blur) {
            for (unsigned glow = 0; glow < 4; ++glow) {
                s_mono_x = s_mono_y = 0;
                s_mono_width = mono ? 9 : 0;
                s_mono_height = mono ? 5 : 0;
                s_mono_channel_shift = 16;
                s_video_dot_bleed = (uint8_t)blur;
                for (unsigned value = 0; value < 256; ++value)
                    s_mono_tint[value] = fb16_from_bgra32(0xFF000000U | value * 0x010101U);
                reset_output();
                effect_clear_history();
                blit_apple_effects_scaled(fb, 0, 0, src, 9, 5, 9, 1, 1, 0,
                                           APPLETINI_VIDEO_GHOSTING_LIGHT, blur, glow, 0, 0);
                for (int y = 0; y < 5; ++y)
                    memcpy(reference[y], fb + y * FB16_WIDTH, sizeof(reference[y]));
                reset_output();
                effect_clear_history();
                blit_apple_effects_scaled(fb, -3, -1, src, 9, 5, 9, 1, 1, 3,
                                           APPLETINI_VIDEO_GHOSTING_LIGHT, blur, glow, 0, 0);
                check_guards();
                for (int y = 0; y < 7; ++y) {
                    for (int x = 0; x < 12; ++x) {
                        uint16_t want = 0x1357;
                        if (y < 4 && x < 6) {
                            want = reference[y + 1][x + 3];
                        }
                        CHECK(fb[y * FB16_WIDTH + x] == want);
                    }
                }
            }
        }
    }
}
static void check_claimed_border_modes(void) {
    const comp_viewport_t *v = &comp_legacy_viewport;
    const uint32_t active = 0xFF224466U;
    const uint32_t raster = 0xFFF02244U;
    const uint16_t active565 = fb16_from_bgra32(active);
    const uint16_t raster565 = fb16_from_bgra32(raster);
    const uint16_t solid565 = fb16_from_bgra32(0xFF00DD00U); /* IIe light green */
    test_apple_slots[0] = (uintptr_t)test_apple;
    for (unsigned presentation = 0; presentation < 3; ++presentation) {
        const int woven = presentation == 1;
        const int synthetic = presentation != 0;
        const unsigned sy = woven ? v->scale : 2U * v->scale;
        test_display_mode = woven ? APPLE_FB_DISPLAY_MODE_LEGACY_I : APPLE_FB_DISPLAY_MODE_LEGACY;
        test_format_detail = APPLE_FB_FORMAT_DETAIL(APPLE_FB_FORMAT_HGR, 0, presentation);
        for (size_t i = 0; i < sizeof(test_apple) / sizeof(test_apple[0]); ++i)
            test_apple[i] = synthetic ? 0 : raster;
        const int source_y = woven ? 0 : COMP_APPLE_ACTIVE_Y;
        for (int y = 0; y < (woven ? 384 : 192); ++y)
            for (int x = 0; x < 560; ++x)
                test_apple[(source_y + y) * COMP_APPLE_ROW_PIXELS + COMP_APPLE_ACTIVE_X + x] = active;
        for (unsigned borders_on = 0; borders_on < 3; ++borders_on) {
            s_border_enabled = borders_on != 0;
            s_border_flood = borders_on == 2;
            for (unsigned scan = 0; scan < 4; scan += 3) {
                s_scanlines_mode = scan;
                for (unsigned fx = 0; fx < 2; ++fx) {
                    s_video_ghosting_strength = fx;
                    effect_clear_history();
                    reset_output();
                    CHECK(draw_apple_subwindow(fb, 0));
                    check_guards();
                    for (int y = 0; y < FB16_HEIGHT; ++y) {
                        for (int x = 0; x < FB16_WIDTH; ++x) {
                            uint16_t want = 0x1357;
                            const int in_active = x >= v->x && x < v->x + v->width &&
                                y >= v->y && y < v->y + v->height;
                            const int in_ring = x >= v->border_x && x < v->border_x + v->border_width &&
                                y >= v->border_y && y < v->border_y + v->border_height;
                            const unsigned phase = (unsigned)(y - v->border_y) & (sy - 1U);
                            if (in_active) want = shade(active565,phase,sy,scan);
                            else if (s_border_enabled && in_ring)
                                want = shade(synthetic ? solid565:raster565,phase,sy,scan);
                            else if (s_border_enabled && s_border_flood)
                                want = shade(solid565,phase,sy,scan);
                            CHECK(fb[y * FB16_WIDTH + x] == want);
                        }
                    }
                }
            }
        }
    }
    s_video_ghosting_strength = 0;
}
static void check_native_gs_canvas(void) {
    const comp_viewport_t *active = &comp_shr_viewport;
    const comp_viewport_t view = apple_picture_viewport(APPLE_FB_DISPLAY_MODE_GS);
    const int sx = active->scale, sy = 2 * sx;
    const int canvas_x = active->x - 32 * sx;
    const int canvas_y = active->y - 16 * sy;
    const uint16_t flood = fb16_from_bgra32(0xFF11DD00U); /* IIgs light green */
    CHECK(view.x == active->x && view.y == active->y &&
          view.width == 640 * sx && view.height == 200 * sy);
    CHECK(view.border_x == canvas_x && view.border_y == canvas_y &&
          view.border_width == 704 * sx && view.border_height == 232 * sy);
    for (unsigned y = 0; y < 232; ++y)
        for (unsigned x = 0; x < 704; ++x)
            test_apple[y * 704 + x] = 0xFF000000U |
                (((x * 7) & 255) << 16) | (((y * 3) & 255) << 8) |
                ((x + 2 * y) & 255);
    test_display_mode = APPLE_FB_DISPLAY_MODE_GS;
    s_format_badge_enabled = 1;
    for (unsigned borders = 0; borders < 3; ++borders) {
        s_border_enabled = borders != 0;
        s_border_flood = borders == 2;
        for (unsigned effects_on = 0; effects_on < 2; ++effects_on) {
            /* Native text and SHR publish exactly the same geometry. */
            test_format_detail = effects_on ? APPLE_FB_FORMAT_SHR_640 : APPLE_FB_FORMAT_TEXT;
            s_video_ghosting_strength = effects_on;
            s_scanlines_mode = effects_on ? 3 : 0;
            const int ox = borders ? canvas_x : active->x;
            const int oy = borders ? canvas_y : active->y;
            const int w = borders ? 704 : 640;
            const int h = borders ? 232 : 200;
            const uint32_t *source = test_apple + (borders ? 0 : 16 * 704 + 32);
            effect_clear_history();
            reset_output();
            CHECK(!draw_apple_subwindow(fb, COMP_APPLE_SLOT_COUNT));
            CHECK(draw_apple_subwindow(fb, 0));
            CHECK(badge_x == active->x && badge_y == active->y &&
                  badge_width == active->width);
            check_guards();
            for (int y = 0; y < FB16_HEIGHT; ++y) {
                for (int x = 0; x < FB16_WIDTH; ++x) {
                    uint16_t want = 0x1357;
                    if (x >= ox && x < ox + w * sx && y >= oy && y < oy + h * sy)
                        want = shade(fb16_from_bgra32(source[((y - oy) / sy) * 704 +
                                                            (x - ox) / sx]),
                                     (unsigned)(y - oy) & (sy - 1), sy, s_scanlines_mode);
                    else if (borders == 2)
                        want = shade(flood, (unsigned)(y - canvas_y) & (sy - 1),
                                     sy, s_scanlines_mode);
                    CHECK(fb[y * FB16_WIDTH + x] == want);
                }
            }
        }
    }
    s_format_badge_enabled = 0;
    s_video_ghosting_strength = 0;
}
static void check_flood_effects(void) {
    video_tone_t tone = {45, 130, 50, 0};
    video_tone_lut_t lut;
    s_scanlines_mode = 3;
    s_video_ghosting_strength = APPLETINI_VIDEO_GHOSTING_MEDIUM;
    for (unsigned kind = 0; kind < 5; ++kind) {
        test_display_mode = kind == 4 ? APPLE_FB_DISPLAY_MODE_LEGACY : kind;
        test_format_detail = kind == 4 ? APPLE_FB_FORMAT_PAGE_FLIP_MERGE << APPLE_FB_FORMAT_PAGE_SHIFT : 0;
        const comp_viewport_t v = apple_picture_viewport(test_display_mode);
        const int x = v.border_x, y = v.border_y;
        CHECK(x > 6 && y > 6);
        s_border_enabled = s_border_flood = 1;
        for (unsigned pass = 0; pass < 4; ++pass) {
            tone.black_level = pass == 0 ? 0 : pass == 1 ? -10 : 10;
            video_tone_build(&lut, tone);
            s_video_blur_strength = (pass + 1) % 4;
            s_video_glow_strength = pass;
            effect_clear_history();
            for (int step = 0; step < 3; ++step) {
                test_border_color = step == 0 ? 0 : step == 1 ? 5 : 0;
                for (size_t i = 0; i < sizeof(test_apple)/sizeof(*test_apple); ++i)
                    test_apple[i] = apple_video_iigs_border_bgra(test_border_color);
                reset_output();
                CHECK(draw_apple_subwindow(fb, 0));
                check_guards();
                video_pixel_mask_frame_t *f = &s_pixel_mask[0];
                *f = (video_pixel_mask_frame_t){.tone=tone, .exclusion_count=1, .excluded={{1,2,1,2}}};
                finish_picture(1);
                CHECK(s_picture_rect[0].x == x && s_picture_rect[0].y == y &&
                      s_picture_rect[0].width == v.border_width && s_picture_rect[0].height == v.border_height);
                if (!step) {
                    /* 0.30^2 before black level, then 0.09, 0 or 0.181. */
                    const uint16_t black = pass == 0 ? 0x18C3 : pass == 1 ? 0 : 0x3166;
                    CHECK(video_pixel_mask_frame_rgb565(f, &lut, fb[0], 0, 0) == black);
                }
                CHECK(f->viewport.x0 == 0 && f->viewport.y0 == 0 &&
                      f->viewport.x1 == FB16_WIDTH && f->viewport.y1 == FB16_HEIGHT);
                CHECK(video_pixel_mask_frame_rgb565(f, &lut, 0, 1, 1) == 0);
                if (step == 2) CHECK(fb[y*FB16_WIDTH+x] != 0);
                const video_pixel_mask_frame_t flood = *f;
                s_border_flood = 0;
                finish_picture(1);
                video_pixel_mask_frame_t ring = *f;
                s_border_flood = 1;
                *f = flood;
                for (unsigned mask = 0; mask <= 3; ++mask) {
                    f->mode = ring.mode = mask;
                    for (int row = y; row < y + 8; ++row) {
                        /* Both border styles keep the mask at output pixel pitch. */
                        for (int px = x; px < x + 12; ++px) {
                            const uint16_t expected = video_pixel_mask_rgb565(0xFFFF, mask, px - x, row - y, 0);
                            CHECK(video_pixel_mask_frame_rgb565(f, &lut, 0xFFFF, px, row) == expected);
                            CHECK(video_pixel_mask_frame_rgb565(&ring, &lut, 0xFFFF, px, row) == expected);
                        }
                        /* Compare matching mask and scanline phases across all four edges. */
                        const int col[] = {x-3, x+v.border_width, x, x};
                        const int line[] = {row, row, row-12, row+v.border_height+12-(v.border_height%12)};
                        for (int i = 0; i < 4; ++i) {
                            const int ref = i == 1 ? col[i]-3 : x;
                            CHECK(video_pixel_mask_frame_rgb565(f, &lut, fb[line[i]*FB16_WIDTH+col[i]], col[i], line[i]) ==
                                  video_pixel_mask_frame_rgb565(f, &lut, fb[row*FB16_WIDTH+ref], ref, row));
                        }
                    }
                }
            }
        }
        for (int border = 0; border <= 1; ++border) {
            s_border_enabled = border;
            s_border_flood = !border;
            finish_picture(1);
            CHECK(s_pixel_mask[0].viewport.x0 == (border ? x : v.x));
            CHECK(video_pixel_mask_frame_rgb565(&s_pixel_mask[0], &lut, 0, 0, 0) == 0);
        }
        finish_picture(0);
        CHECK(!s_pixel_mask[0].tone.gamma && !s_pixel_mask[0].mode);
    }
    puts("PASS Flood and border CRT pixels, 45%/130%/0.50, fixed mask origin, overlays and crop in five Apple layouts");
}
/* Use explicit output-pixel tiles, independent of the phase logic. */
static uint16_t dot_expected(uint16_t pixel, unsigned x, unsigned y, unsigned scale) {
    const unsigned shift[] = {0, 5, 11}, bits[] = {5, 6, 5};
    const unsigned original[2][2] = {{0, 6}, {4, 8}};
    const unsigned rounded[4][4] = {
        {14, 4, 4, 14}, {6, 0, 0, 6}, {6, 0, 0, 6}, {14, 4, 4, 14}
    };
    const unsigned amount = scale == 1 ? original[y%2][x%2] : rounded[y%4][x%4];
    unsigned out = 0;
    for (unsigned c = 0; c < 3; ++c) {
        unsigned v = pixel >> shift[c] & ((1U << bits[c]) - 1);
        v = c == 1 ? (v << 2) | (v >> 4) : (v << 3) | (v >> 2);
        v -= v * amount / 32;
        out |= (v >> (8 - bits[c])) << shift[c];
    }
    return (uint16_t)out;
}
static void check_dot_mask(void) {
    const video_tone_t tone = {15, 120, 85, 6};
    video_tone_build(&s_tone_lut, tone);
    s_dot_mask_supported = 0;
    s_video_pixel_mask = APPLETINI_VIDEO_PIXEL_MASK_DOT;
    begin_picture();
    CHECK(s_pixel_mask[0].mode == 0);
    s_video_pixel_mask = APPLETINI_VIDEO_PIXEL_MASK_LCD;
    begin_picture();
    CHECK(s_pixel_mask[0].mode == APPLETINI_VIDEO_PIXEL_MASK_LCD);
    s_dot_mask_supported = 1;
    for (unsigned scale = 1; scale <= 2; ++scale) {
        for (unsigned p = 0; p < 65536; ++p) {
            for (unsigned y = 0; y < 2*scale; ++y)
            for (unsigned x = 0; x < 2*scale; ++x) {
                CHECK(video_pixel_mask_rgb565(p, APPLETINI_VIDEO_PIXEL_MASK_DOT, x, y, scale == 2)
                      == dot_expected(p, x, y, scale));
            }
        }
    }
    uint16_t *plain = malloc(FB16_MAX_WIDTH * FB16_MAX_HEIGHT * sizeof(*fb));
    CHECK(plain != NULL);
    for (unsigned i = 0; i < sizeof(test_apple)/sizeof(*test_apple); ++i)
        test_apple[i] = 0xff000000U | (i * 87159U & 0xffffffU);
    test_apple_slots[0] = (uintptr_t)test_apple;
    test_claimed_seq = 0;
    s_format_badge_enabled = 0;
    s_video_dot_bleed = APPLETINI_VIDEO_DOT_BLEED_LIGHT;
    /* Start with the 1080p effect combinations. Then cycle all six
     * resolutions through Max, 1x and 2x, including forced 1x fits. */
    for (unsigned n = 0; n < 16 + DISPLAY_MODE_COUNT * 12; ++n) {
        unsigned cfg = n < 16 ? 0 : (n - 16) / 4;
        const display_mode_t *d = display_mode_get(n < 16 ? 4 : cfg / 3);
        const int w = d->width, h = d->height;
        comp_layout_set_size_multiplier(cfg % 3);
        CHECK(comp_layout_set_output_size(w, h) && fb16_set_size(w, h));
        test_display_mode = n % 4;
        const comp_viewport_t v = apple_picture_viewport(test_display_mode);
        test_format_detail = n == 8 || (n >= 16 && cfg % 3 == 1 && n % 4 == 0)
            ? APPLE_FB_FORMAT_MONO_ENABLE : 0;
        s_border_enabled = n >= 4;
        s_border_flood = n >= 8;
        s_scanlines_mode = n/4 % 4;
        s_video_ghosting_strength = s_video_blur_strength = s_video_glow_strength =
            n >= 8 && n < 12 ? 1 : 0;
        s_video_tone = n < 4 ? (video_tone_t){0} : tone;
        for (unsigned pass = 0; pass < 2; ++pass) {
            s_video_pixel_mask = pass ? APPLETINI_VIDEO_PIXEL_MASK_DOT : 0;
            effect_clear_history();
            reset_output();
            begin_picture();
            CHECK(draw_apple_subwindow(fb, 0));
            if (test_display_mode != APPLE_FB_DISPLAY_MODE_GS)
                linear_text_overlay_draw(fb, test_display_mode == APPLE_FB_DISPLAY_MODE_SHR);
            finish_picture(1);
            check_guards();
            CHECK(s_pixel_mask[0].mode == s_video_pixel_mask);
            CHECK(s_pixel_mask[0].dot_2x == (pass && v.scale == 2));
            CHECK(s_pixel_mask[0].tone.gamma == s_video_tone.gamma);
            if (!pass) {
                memcpy(plain, fb, w*h*sizeof(*fb));
                continue;
            }
            /* Dot Mask must leave every byte of the ARM framebuffer untouched. */
            CHECK(!memcmp(plain, fb, w*h*sizeof(*fb)));
            video_pixel_mask_frame_t unmasked = s_pixel_mask[0];
            unmasked.mode = 0;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    uint16_t want = video_pixel_mask_frame_rgb565(&unmasked, &s_tone_lut,
                                                                   plain[y*w+x], x, y);
                    if (video_pixel_mask_contains(&s_pixel_mask[0].viewport,x,y)) {
                        want = dot_expected(want, x - v.x, y - v.y, v.scale);
                    }
                    uint16_t got = video_pixel_mask_frame_rgb565(&s_pixel_mask[0], &s_tone_lut,
                                                               fb[y*w+x], x, y);
                    if (got != want)
                        fprintf(stderr, "Dot Mask case %u (%d,%d): %04x expected %04x\n",n,x,y,got,want);
                    CHECK(got == want);
                }
            }
        }
    }
    free(plain);
    puts("PASS FPGA Dot Mask: original 1x and rounded 2x, every RGB565 code, 88 identical ARM frame pairs, Max/1x/2x, all resolutions, tone, scanlines, effects, clipping, overlays and screenshots");
}
int main(void) {
    /* Explicit catalog expectations catch ID or mode-list drift. */
    static const int expected[][4] = {
        {1024, 768, 1, 1}, {1200, 800, 2, 1}, {1280, 1024, 2, 2},
        {1680, 1050, 2, 2}, {1920, 1080, 2, 2}, {1360, 768, 2, 1}
    };
    CHECK(DISPLAY_MODE_COUNT == sizeof(expected) / sizeof(expected[0]));
    storage = malloc(((size_t)FB16_MAX_WIDTH * FB16_MAX_HEIGHT + 2 * GUARD) * sizeof(*fb));
    CHECK(storage != NULL);
    fb = storage + GUARD;
    CHECK(compositor_size_multiplier() == 0);
    for (unsigned preference = 0; preference <= 2; ++preference) {
    s_force_full_refresh = 0;
    s_effect_row_strength[0] = APPLETINI_VIDEO_GHOSTING_LIGHT;
    s_effect_settled_seq[0] = 123U;
    compositor_set_size_multiplier(preference);
    CHECK(compositor_size_multiplier() == preference);
    if (preference != 0) {
        CHECK(s_force_full_refresh == 1);
        CHECK(!s_effect_row_strength[0] && !s_effect_settled_seq[0]);
    }
    for (unsigned mode = 0; mode < DISPLAY_MODE_COUNT; ++mode) {
        const display_mode_t *d = display_mode_get(mode);
        const int legacy_scale = preference == 1 ? 1 : expected[mode][2];
        const int shr_scale = preference == 1 ? 1 : expected[mode][3];
        CHECK(d->width == expected[mode][0] && d->height == expected[mode][1]);
        CHECK(comp_layout_set_output_size(d->width, d->height));
        CHECK(fb16_set_size(d->width, d->height));
        CHECK(comp_layout_size_multiplier() == preference);
        CHECK(comp_legacy_viewport.scale == legacy_scale);
        CHECK(comp_shr_viewport.scale == shr_scale);
        CHECK(comp_legacy_viewport.x == (d->width - 560 * legacy_scale) / 2);
        CHECK(comp_legacy_viewport.y == (d->height - 384 * legacy_scale) / 2);
        CHECK(comp_shr_viewport.x == (d->width - 640 * shr_scale) / 2);
        CHECK(comp_shr_viewport.y == (d->height - 400 * shr_scale) / 2);
        CHECK(comp_legacy_viewport.border_width == 616 * legacy_scale);
        CHECK(comp_legacy_viewport.border_height == 448 * legacy_scale);
        CHECK(comp_shr_viewport.border_width == 696 * shr_scale);
        CHECK(comp_shr_viewport.border_height == 464 * shr_scale);
        reset_output();
        fb16_clear(fb, 0xABCD);
        check_guards();
        for (int i = 0; i < FB16_WIDTH * FB16_HEIGHT; ++i) CHECK(fb[i] == 0xABCD);
        for (unsigned scan = 0; scan < 4; ++scan) {
            for (int fx = 0; fx < 2; ++fx) {
                check_blit(&comp_legacy_viewport, 0, 0, scan, fx);
                check_blit(&comp_legacy_viewport, 0, 1, scan, fx);
                check_blit(&comp_shr_viewport, 1, 0, scan, fx);
            }
            check_shr_border(&comp_shr_viewport, scan);
        }
        check_overlay(0);
        check_overlay(1);
        check_claimed_border_modes();
        if (preference == 0 && (mode == 0 || mode == 2))
            check_native_gs_canvas();
        printf("PASS %s preference %s: centered scale, borders, scanlines, effects, text overlay and guards\n",
               d->name, preference == 0 ? "Max" : preference == 1 ? "1x" : "2x");
    }
    }
    compositor_set_size_multiplier(255);
    CHECK(compositor_size_multiplier() == 0);
    CHECK(comp_layout_set_output_size(1920, 1080));
    CHECK(fb16_set_size(1920, 1080));
    CHECK(!comp_layout_set_output_size(1920, 1200));
    CHECK(!fb16_set_size(1920, 1200));
    CHECK(FB16_WIDTH == 1920 && FB16_HEIGHT == 1080);
    CHECK(comp_legacy_viewport.border_x == 344 && comp_legacy_viewport.border_y == 92);
    CHECK(comp_shr_viewport.border_x == 264 && comp_shr_viewport.border_y == 76);
    check_shr_reads();
    check_flood_effects();
    CHECK(ticks_to_us(333333343ULL) == 1000000U);
    CHECK(ticks_to_us(7000001ULL) == 21000U);
    check_settled_rows();
    check_small_effects();
    check_dot_mask();
    puts("PASS clipped 1x RGB/mono output with every blur/glow combination");
    free(storage);
    return 0;
}
''', encoding="utf-8")
    binary = BUILD / ("display_scaling.exe" if os.name == "nt" else "display_scaling")
    env = os.environ.copy()
    env["PATH"] = str(Path(compiler).resolve().parent) + os.pathsep + env["PATH"]
    subprocess.run([compiler, "-std=c11", "-O2", "-funsigned-char", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Wno-unused-variable",
                    "-I" + str(BUILD), "-I" + str(ROOT / "ps_sources/frontend"),
                    "-I" + str(ROOT / "ps_sources/lib"), str(source),
                    str(ROOT / "ps_sources/lib/fb16.c"),
                    str(ROOT / "ps_sources/frontend/compositor_layout.c"),
                    str(ROOT / "ps_sources/frontend/linear_text_overlay_font.c"),
                    "-o", str(binary)], check=True, env=env)
    subprocess.run([str(binary)], check=True, env=env)


if __name__ == "__main__":
    main()
