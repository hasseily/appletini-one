/*
 * compositor.c -- See compositor.h.
 *
 * Owns the output FB triple buffer. Reads from the Apple FB ring
 * (apple_cycle_renderer.c) and renders the UI overlay around it.
 *
 * Synchronization with PL:
 *   - PS writes FB_BASE_ADDR_REG to request a slot for the next frame.
 *   - PL fb_reader latches the value at vblank-start, increments the
 *     vblank frame counter (FB_STATUS_REG) and snapshots the latched
 *     base into FB_LAST_LATCHED_REG.
 *   - PS waits for FB_STATUS_REG to advance past s_published_counter
 *     before reusing a slot. If FB_LAST_LATCHED_REG matches a slot
 *     base, that slot is being scanned out -- never reuse it.
 *
 * Synchronization with the Apple renderer uses apple_fb_handoff. The
 * compositor claims one published slot per frame; the three-slot ownership
 * protocol keeps that slot stable until the compositor finishes reading.
 *
 * UI drawing is delegated to a callback (compositor_ui_draw_fn) that
 * main.c registers via compositor_init(). Its base pass paints the bezel,
 * then the compositor blits the Apple subwindow, and its overlay pass paints
 * status UI above the Apple border.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#include "xil_cache.h"
#include "xil_mmu.h"
#include "xiltimer.h"

#include "../lib/common.h"
#include "../lib/fb16.h"
#include "../lib/framebuffer.h"
#include "../lib/uart.h"

#include "apple_cycle_renderer.h"
#include "apple_fb_handoff.h"
#include "card_control_regs.h"
#include "smartport_service.h"
#include "compositor.h"
#include "compositor_layout.h"
#include "display_modes.h"
#include "scanlines.h"
#include "video_dot_mask.h"
#include "linear_text_overlay.h"
#include "pc_transporter_machine.h"
#include "pc_transporter_regs.h"
#include "pc_transporter_service.h"
#include "pc_transporter_video.h"
#include "pc_transporter_cga_capture.h"
#include "supersprite_vdp.h"
#include "video_blur.h"
#include "video_mono.h"
#include "video_ghosting.h"
#include "video_glow.h"

/* ---------- Public counters ---------- */

volatile uint32_t g_compositor_frames_published     = 0u;
volatile uint32_t g_compositor_frames_skipped       = 0u;
volatile uint32_t g_compositor_apple_frames_drawn   = 0u;
volatile uint32_t g_compositor_last_apple_slot      = 0xFFu;
volatile uint32_t g_compositor_last_apple_mode      = APPLE_FB_DISPLAY_MODE_LEGACY;
volatile uint32_t g_compositor_last_ui_us           = 0u;
volatile uint32_t g_compositor_last_apple_us        = 0u;
volatile uint32_t g_compositor_last_sync_us         = 0u;
volatile uint32_t g_compositor_last_total_us        = 0u;
volatile uint32_t g_compositor_last_apple_drawn     = 0u;
volatile uint32_t g_compositor_last_suppress_apple  = 0u;

/* ---------- Private state ---------- */

/* 0xFF = no slot picked yet (the very first composite has no prior
 * publish to coordinate against). */
static uint8_t  s_writer_idx        = 0xFFu;
static uint8_t  s_published_idx     = 0xFFu;
static uint32_t s_composited_apple_seq = 0u;

/* Geometry belongs to completed output slots, not the current settings. */
static struct {
    int x, y, width, height;
    int output_width, output_height;
    uint8_t valid, output_mode;
} s_picture_rect[COMP_OUT_SLOT_COUNT];

static video_pixel_mask_frame_t s_pixel_mask[COMP_OUT_SLOT_COUNT];
static video_pixel_mask_frame_t s_pixel_mask_uploaded[COMP_OUT_SLOT_COUNT];
static uint8_t s_pixel_mask_upload_valid[COMP_OUT_SLOT_COUNT];
static uint8_t s_pixel_mask_supported;
static uint8_t s_tone_supported;
static video_tone_t s_video_tone;
static video_tone_lut_t s_tone_lut;
static uint8_t s_pixel_mask_collecting;
static uint8_t s_video_pixel_mask;

uint8_t compositor_frame_picture_rect(uint8_t slot, int *x, int *y, int *width, int *height)
{
    if (slot >= COMP_OUT_SLOT_COUNT || !s_picture_rect[slot].valid || !x || !y || !width ||
        !height) {
        return 0;
    }
    *x = s_picture_rect[slot].x;
    *y = s_picture_rect[slot].y;
    *width = s_picture_rect[slot].width;
    *height = s_picture_rect[slot].height;
    return 1;
}

/* Counter value we expect FB_STATUS_REG to reach (or exceed) before our
 * last publish is considered latched by the PL. Initialized below in
 * compositor_init(). */
static uint32_t s_published_counter = 0u;

/* UI draw callback + context (set by main.c at boot). */
static compositor_ui_draw_fn s_ui_draw   = NULL;
static const void           *s_ui_state  = NULL;
static const void           *s_ui_config = NULL;
static uint8_t               s_scanlines_mode = APPLETINI_SCANLINES_OFF;
static uint8_t               s_video_ghosting_strength = APPLETINI_VIDEO_GHOSTING_OFF;
static uint8_t s_video_blur_strength = APPLETINI_VIDEO_BLUR_OFF;
static uint8_t s_video_dot_bleed = APPLETINI_VIDEO_DOT_BLEED_LIGHT;
static uint8_t               s_video_glow_strength = APPLETINI_VIDEO_GLOW_OFF;
static uint8_t               s_format_badge_enabled = 0u;
static uint8_t               s_border_enabled = 0u;
static uint8_t               s_border_flood = 0u;
static volatile uint8_t      s_force_full_refresh = 0u;
static int s_pc_transporter_picture_active;
static volatile uint8_t      s_paused = 0u;
static uint8_t s_output_mode = DISPLAY_MODE_DEFAULT;

/* Debug/measurement: when set, compositor_tick() composites and publishes
 * on every call, bypassing the vblank + fresh-Apple-frame pacing. This
 * measures the raw composite-and-publish ceiling independent of the 50/60 Hz
 * cap (a PAL machine + 50 Hz HDMI pins both the renderer and vblank to 50).
 * Default off; leave off for normal use -- uncapped publishing produces
 * frames the PL never scans out and can tear. */
static volatile uint8_t      s_uncapped = 0u;

static uint32_t ticks_to_us(XTime ticks)
{
    uint64_t us;

    /* The BSP can define COUNTS_PER_SECOND as cpu_clock / 2. */
    const uint64_t frequency = (uint64_t)(COUNTS_PER_SECOND);
    if (ticks == 0U || frequency == 0U) {
        return 0U;
    }

    us = ((uint64_t)ticks * 1000000ULL) / frequency;
    return (us > UINT32_MAX) ? UINT32_MAX : (uint32_t)us;
}

/* ---------- Apple subwindow ghosting ---------- */

#define EFFECT_HISTORY_STRIDE COMP_APPLE_GS_WIDTH
#define EFFECT_HISTORY_PIXELS (EFFECT_HISTORY_STRIDE * COMP_APPLE_SHR_HEIGHT)
#define EFFECT_WEIGHT_FULL    64U

/* Decay numerators (per frame, in 64ths) -- THE tuning knobs for the
 * phosphor feel. BRIGHT = initial knock-down from full brightness,
 * KNEE = the hand-off band, TAIL = release rate (closer to 64 = longer
 * tail). Shared by the scalar and NEON blend paths via the
 * k_effect_numer_* tables below, indexed by ghosting strength
 * (OFF / LIGHT / MEDIUM / STRONG). */
#define EFFECT_NUMER_BRIGHT_LIGHT  14U
#define EFFECT_NUMER_BRIGHT_MEDIUM 18U
#define EFFECT_NUMER_BRIGHT_STRONG  24U
#define EFFECT_NUMER_KNEE_LIGHT    40U
#define EFFECT_NUMER_KNEE_MEDIUM   48U
#define EFFECT_NUMER_KNEE_STRONG    56U
#define EFFECT_NUMER_TAIL_LIGHT    58U
#define EFFECT_NUMER_TAIL_MEDIUM   60U
#define EFFECT_NUMER_TAIL_STRONG    61U

static const uint8_t k_effect_numer_bright[APPLETINI_VIDEO_GHOSTING_MAX + 1U] = {
    0U, EFFECT_NUMER_BRIGHT_LIGHT, EFFECT_NUMER_BRIGHT_MEDIUM,
    EFFECT_NUMER_BRIGHT_STRONG
};
static const uint8_t k_effect_numer_knee[APPLETINI_VIDEO_GHOSTING_MAX + 1U] = {
    0U, EFFECT_NUMER_KNEE_LIGHT, EFFECT_NUMER_KNEE_MEDIUM,
    EFFECT_NUMER_KNEE_STRONG
};
static const uint8_t k_effect_numer_tail[APPLETINI_VIDEO_GHOSTING_MAX + 1U] = {
    0U, EFFECT_NUMER_TAIL_LIGHT, EFFECT_NUMER_TAIL_MEDIUM,
    EFFECT_NUMER_TAIL_STRONG
};

/* History is private to the compositor. Its high byte holds a fixed
 * tail multiplier for the three RGB channels. Zero strength marks a
 * row that still needs its first source sample. */
static uint32_t s_effect_history[EFFECT_HISTORY_PIXELS]
    __attribute__((aligned(32)));
static uint8_t s_effect_row_strength[COMP_APPLE_SHR_HEIGHT];
static uint32_t s_effect_settled_seq[COMP_APPLE_SHR_HEIGHT];
static uint32_t s_effect_row[EFFECT_HISTORY_STRIDE]
    __attribute__((aligned(32)));
static uint16_t s_effect_2x_row[EFFECT_HISTORY_STRIDE * 2U]
    __attribute__((aligned(32)));
static video_dot_mask_t s_dot_full, s_dot_scan;
static const video_dot_mask_t *s_dots;
static int s_dot_origin_x;
static uint16_t s_dot_rows[2][EFFECT_HISTORY_STRIDE * 2U]
    __attribute__((aligned(32)));

/* Claimed-frame mono span. The optional colored border stays on the RGB
 * path. SHR, frames that changed mono mode during capture, and Dot bleed
 * Off have no span. */
static int s_mono_x, s_mono_y, s_mono_width, s_mono_height;
static unsigned s_mono_channel_shift;
static uint16_t s_mono_tint[256];
static uint8_t s_mono_tint_color = 0xFFU;
static uint32_t s_effect_mono_detail;

static int effect_mono_row_active(int row)
{
    return s_mono_width != 0 && row >= s_mono_y &&
           row < s_mono_y + s_mono_height;
}

static void effect_expand_2x_row(uint16_t *dst, const uint32_t *src,
                                 int width, int row)
{
    if (!effect_mono_row_active(row)) {
        fb16_expand_2x_row_bgra32src(dst, src, width);
        return;
    }
    if (s_mono_x != 0) {
        fb16_expand_2x_row_bgra32src(dst, src, s_mono_x);
    }
    video_mono_expand_row(dst + 2 * s_mono_x, src + s_mono_x,
                           s_mono_width, s_mono_channel_shift, s_mono_tint,
                           s_video_dot_bleed);
    const int end = s_mono_x + s_mono_width;
    if (end < width) {
        fb16_expand_2x_row_bgra32src(dst + 2 * end, src + end, width - end);
    }
}
static uint32_t s_flood_history;
static uint16_t s_effect_history_w = 0U;
static uint16_t s_effect_history_h = 0U;

/* Scale each RGB channel by numer/64. numer <= 64 keeps the pairwise
 * field trick overflow-free: 0xFF * 64 = 0x3FC0 stays clear of the
 * neighboring channel's field before the >> 6. */
static inline uint32_t effect_scale_64(uint32_t p, uint32_t numer)
{
    if (numer >= EFFECT_WEIGHT_FULL) {
        return p;
    }
    if (numer == 0U) {
        return 0U;
    }

    return 0xFF000000U |
        ((((p & 0x00FF00FFU) * numer) >> 6) & 0x00FF00FFU) |
        ((((p & 0x0000FF00U) * numer) >> 6) & 0x0000FF00U);
}

/* Seed only on the first draw after a reset. Restart xorshift32 at the
 * same place for each row so neither the frame nor the width moves the
 * pattern. Keep 6/8 of the pixels nominal, 1/8 faster and 1/8 slower. */
static void effect_seed_history_row(uint32_t *history, const uint32_t *src,
                                    int y, int width, uint8_t strength)
{
    const uint32_t base = (uint32_t)k_effect_numer_tail[strength] << 24;
    const uint32_t rates[8] = {
        base - (1U << 24), base + (1U << 24), base, base, base, base, base, base
    };
    uint32_t state = 0x9E3779B9U * (uint32_t)(y + 1);
    for (int x = 0; x < width; ++x) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        history[x] = rates[state >> 29] | (src[x] & 0x00FFFFFFU);
    }
}

/* Phosphor decay envelope, per frame, in 64ths. Three brightness bands
 * give the CRT feel: a SHARP initial drop from full brightness, then a
 * LONG slow release through the dim tail, then a snap to fully off so
 * near-black remnants don't dither forever.
 *
 * Only the tail (peak channel 4 through 31) varies by pixel. */
static inline uint8_t effect_decay_numer(uint32_t p, uint8_t strength)
{
    strength = appletini_video_ghosting_clamp(strength);
    if (strength == APPLETINI_VIDEO_GHOSTING_OFF) {
        return 0U;
    }

    if ((p & 0x00FCFCFCU) == 0U) {
        return 0U;      /* all channels < 4/255: off */
    }
    if ((p & 0x00808080U) != 0U) {
        return k_effect_numer_bright[strength];
    }
    if ((p & 0x00E0E0E0U) != 0U) {
        return k_effect_numer_knee[strength];
    }
    return (uint8_t)(p >> 24);
}

static inline uint32_t effect_max_rgb(uint32_t a, uint32_t b)
{
#if defined(__arm__)
    uint32_t tmp;
    uint32_t out;

    __asm__ volatile (
        "usub8 %0, %2, %3\n\t"
        "sel %1, %2, %3\n\t"
        : "=&r"(tmp), "=&r"(out)
        : "r"(a), "r"(b)
        : "cc");
    (void)tmp;
    return out | 0xFF000000U;
#else
    const uint32_t ar = (a >> 16) & 0xFFU;
    const uint32_t ag = (a >> 8) & 0xFFU;
    const uint32_t ab = a & 0xFFU;
    const uint32_t br = (b >> 16) & 0xFFU;
    const uint32_t bg = (b >> 8) & 0xFFU;
    const uint32_t bb = b & 0xFFU;
    const uint32_t r = (ar > br) ? ar : br;
    const uint32_t g = (ag > bg) ? ag : bg;
    const uint32_t bl = (ab > bb) ? ab : bb;

    return 0xFF000000U | (r << 16) | (g << 8) | bl;
#endif
}

/* Blend one cached source row with its temporal history. The NEON path
 * applies the same whole-pixel decay-band choice as effect_decay_numer(),
 * then scales and takes the per-channel maximum eight pixels at a time.
 * Return true once no RGB channel exceeds the current source. */
static int effect_blend_history_row(const uint32_t *row,
                                     uint32_t *history,
                                     int w,
                                     uint8_t strength)
{
    int x = 0;
    uint32_t delta = 0U;

#if defined(__ARM_NEON)
    const uint8x8_t zero = vdup_n_u8(0U);
    uint8x8_t diff = zero;
    const uint8x8_t bright_numer =
        vdup_n_u8(k_effect_numer_bright[strength]);
    const uint8x8_t knee_numer =
        vdup_n_u8(k_effect_numer_knee[strength]);

    for (; x + 8 <= w; x += 8) {
        const uint8x8x4_t current =
            vld4_u8((const uint8_t *)(row + x));
        const uint8x8x4_t old =
            vld4_u8((const uint8_t *)(history + x));
        const uint8x8_t rgb_or =
            vorr_u8(vorr_u8(old.val[0], old.val[1]), old.val[2]);
        const uint8x8_t active = vtst_u8(rgb_or, vdup_n_u8(0xFCU));
        const uint8x8_t knee = vtst_u8(rgb_or, vdup_n_u8(0xE0U));
        const uint8x8_t bright = vtst_u8(rgb_or, vdup_n_u8(0x80U));
        uint8x8_t numer = vbsl_u8(active, old.val[3], zero);
        uint8x8x4_t out;

        numer = vbsl_u8(knee, knee_numer, numer);
        numer = vbsl_u8(bright, bright_numer, numer);
        out.val[0] = vmax_u8(current.val[0],
            vshrn_n_u16(vmull_u8(old.val[0], numer), 6));
        out.val[1] = vmax_u8(current.val[1],
            vshrn_n_u16(vmull_u8(old.val[1], numer), 6));
        out.val[2] = vmax_u8(current.val[2],
            vshrn_n_u16(vmull_u8(old.val[2], numer), 6));
        out.val[3] = old.val[3];
        diff = vorr_u8(diff, veor_u8(current.val[0], out.val[0]));
        diff = vorr_u8(diff, veor_u8(current.val[1], out.val[1]));
        diff = vorr_u8(diff, veor_u8(current.val[2], out.val[2]));
        vst4_u8((uint8_t *)(history + x), out);
    }
    delta = vget_lane_u32(vreinterpret_u32_u8(diff), 0) |
            vget_lane_u32(vreinterpret_u32_u8(diff), 1);
#endif

    for (; x < w; ++x) {
        uint32_t p = row[x];
        const uint8_t decay_numer = effect_decay_numer(history[x], strength);

        p = effect_max_rgb(p, effect_scale_64(history[x], decay_numer));
        delta |= (p ^ row[x]) & 0x00FFFFFFU;
        history[x] = (history[x] & 0xFF000000U) | (p & 0x00FFFFFFU);
    }
    return delta == 0U;
}


/* ---------- Phosphor blur (spatial spot glow) ----------
 *
 * Display-only separable tent filter over the post-ghosting 8:8:8 rows,
 * applied at Apple source resolution before the 2x doubling. History keeps
 * the unblurred pixel, so persistence and glow never feedback-accumulate.
 *
 * The taps are SWAR halves/quarters/eighths on the 0x00RRGGBB fields; the
 * masked terms sum to at most 0xFD per channel, so no cross-field carry.
 * Truncation loses up to ~2 LSB per channel -- invisible next to the 565
 * pack that follows.
 *
 * Strengths: LIGHT = horizontal 1/4,1/2,1/4. MEDIUM = LIGHT plus the
 * 1/4,1/2,1/4 kernel vertically (the vertical tap is what softens the
 * scanline gap; the three-row ring below delays emission by one source
 * row so it stays symmetric). STRONG = the wider 1/8,1/4,1/4,1/4,1/8
 * horizontal tap plus the same vertical tent. */

static inline uint32_t effect_rgb_half(uint32_t p)
{
    return (p >> 1) & 0x007F7F7FU;
}

static inline uint32_t effect_rgb_quarter(uint32_t p)
{
    return (p >> 2) & 0x003F3F3FU;
}

static inline uint32_t effect_rgb_eighth(uint32_t p)
{
    return (p >> 3) & 0x001F1F1FU;
}

static uint32_t s_effect_blur_ring[3U][EFFECT_HISTORY_STRIDE]
    __attribute__((aligned(32)));

/* ---------- Phosphor glow (additive halo) ----------
 *
 * SDD-style bloom, independent of blur: the emitted pixel is the base
 * (sharp, or blurred when blur is enabled) plus a scaled copy of the
 * full separable tent of the same content, saturating per channel so
 * brights bleed toward white instead of wrapping. Strength picks the
 * halo weight in 64ths; the halo kernel is the MEDIUM tent whenever
 * blur itself is off. */
#define EFFECT_GLOW_SHIFT_LIGHT   3U
#define EFFECT_GLOW_SHIFT_MEDIUM  2U
#define EFFECT_GLOW_SHIFT_STRONG  1U

/* Sharp (pre-blur) rows for the glow-over-sharp base when blur is off,
 * plus scratch for the assembled base and halo rows at emit time. */
static uint32_t s_effect_sharp_ring[3U][EFFECT_HISTORY_STRIDE]
    __attribute__((aligned(32)));
static uint32_t s_effect_halo_row[EFFECT_HISTORY_STRIDE]
    __attribute__((aligned(32)));

/* Saturating per-channel add in the same pairwise-field style as
 * effect_scale_64: RB spread across 0x00FF00FF and G at 0x0000FF00
 * give every channel headroom, and the per-field overflow bit turns
 * into a 0xFF clamp without cross-field borrows. Alpha is ignored;
 * the 565 pack never reads it. */
static inline uint32_t effect_rgb_sat_add(uint32_t p, uint32_t q)
{
    uint32_t rb = (p & 0x00FF00FFu) + (q & 0x00FF00FFu);
    uint32_t g  = (p & 0x0000FF00u) + (q & 0x0000FF00u);
    const uint32_t sat_rb = (rb >> 8) & 0x00010001u;
    const uint32_t sat_g  = (g >> 16) & 0x1u;

    rb = (rb & 0x00FF00FFu) | ((sat_rb << 8) - sat_rb);
    g  = (g & 0x0000FF00u) | (0x0000FF00u & (0u - sat_g));
    return rb | g;
}

/* Glow weights are 1/8, 1/4, and 1/2. Keep them as shifts so the hot
 * output loop never pays for the generic per-channel multiply used by
 * temporal decay. */
static inline uint8_t effect_glow_shift(uint8_t glow)
{
    if (glow == APPLETINI_VIDEO_GLOW_LIGHT) {
        return EFFECT_GLOW_SHIFT_LIGHT;
    }
    if (glow == APPLETINI_VIDEO_GLOW_MEDIUM) {
        return EFFECT_GLOW_SHIFT_MEDIUM;
    }
    return EFFECT_GLOW_SHIFT_STRONG;
}

static inline uint32_t effect_glow_scale(uint32_t p, uint8_t glow)
{
    if (glow == APPLETINI_VIDEO_GLOW_LIGHT) {
        return effect_rgb_eighth(p);
    }
    if (glow == APPLETINI_VIDEO_GLOW_MEDIUM) {
        return effect_rgb_quarter(p);
    }
    return effect_rgb_half(p);
}

/* Vertical stage over the three H-filtered ring rows: the 1/4,1/2,1/4
 * tent for STRONG blur and for every glow halo; pass-through otherwise. */
static void effect_blur_v_row(const uint32_t *up, const uint32_t *mid,
                              const uint32_t *dn, uint32_t *dst, int w,
                              int tent)
{
    int x = 0;

    if (!tent) {
        memcpy(dst, mid, (size_t)w * sizeof(uint32_t));
        return;
    }
#if defined(__ARM_NEON)
    for (; x + 4 <= w; x += 4) {
        const uint32x4_t vu = vld1q_u32(up + x);
        const uint32x4_t vm = vld1q_u32(mid + x);
        const uint32x4_t vd = vld1q_u32(dn + x);
        const uint32x4_t half = vandq_u32(vshrq_n_u32(vm, 1),
                                          vdupq_n_u32(0x007F7F7FU));
        const uint32x4_t up_q = vandq_u32(vshrq_n_u32(vu, 2),
                                          vdupq_n_u32(0x003F3F3FU));
        const uint32x4_t dn_q = vandq_u32(vshrq_n_u32(vd, 2),
                                          vdupq_n_u32(0x003F3F3FU));
        vst1q_u32(dst + x, vaddq_u32(vaddq_u32(half, up_q), dn_q));
    }
#endif
    for (; x < w; ++x) {
        dst[x] = effect_rgb_half(mid[x]) + effect_rgb_quarter(up[x]) +
                 effect_rgb_quarter(dn[x]);
    }
}

static void effect_blur_h_row(const uint32_t *src,
                              uint32_t *dst,
                              int w,
                              uint8_t blur)
{
    if (blur == APPLETINI_VIDEO_BLUR_OFF || w < 4) {
        memcpy(dst, src, (size_t)w * sizeof(uint32_t));
        return;
    }

    if (blur == APPLETINI_VIDEO_BLUR_STRONG) {
        /* Wide 1/8,1/4,1/4,1/4,1/8 tap. Edge pixels clamp. */
        int x = 0;

        for (; x < w && x < 2; ++x) {
            const uint32_t c  = src[x];
            const uint32_t l1 = (x > 0) ? src[x - 1] : c;
            const uint32_t l2 = (x > 1) ? src[x - 2] : l1;
            const uint32_t r1 = (x + 1 < w) ? src[x + 1] : c;
            const uint32_t r2 = (x + 2 < w) ? src[x + 2] : r1;
            dst[x] = effect_rgb_quarter(c) +
                     effect_rgb_quarter(l1) + effect_rgb_quarter(r1) +
                     effect_rgb_eighth(l2) + effect_rgb_eighth(r2);
        }
#if defined(__ARM_NEON)
        for (; x + 5 < w; x += 4) {
            const uint32x4_t l2 = vld1q_u32(src + x - 2);
            const uint32x4_t l1 = vld1q_u32(src + x - 1);
            const uint32x4_t c  = vld1q_u32(src + x);
            const uint32x4_t r1 = vld1q_u32(src + x + 1);
            const uint32x4_t r2 = vld1q_u32(src + x + 2);
            const uint32x4_t quarter_mask = vdupq_n_u32(0x003F3F3FU);
            const uint32x4_t eighth_mask = vdupq_n_u32(0x001F1F1FU);
            uint32x4_t out = vandq_u32(vshrq_n_u32(c, 2), quarter_mask);

            out = vaddq_u32(out,
                vandq_u32(vshrq_n_u32(l1, 2), quarter_mask));
            out = vaddq_u32(out,
                vandq_u32(vshrq_n_u32(r1, 2), quarter_mask));
            out = vaddq_u32(out,
                vandq_u32(vshrq_n_u32(l2, 3), eighth_mask));
            out = vaddq_u32(out,
                vandq_u32(vshrq_n_u32(r2, 3), eighth_mask));
            vst1q_u32(dst + x, out);
        }
#endif
        for (; x < w; ++x) {
            const uint32_t c  = src[x];
            const uint32_t l1 = src[x - 1];
            const uint32_t l2 = src[x - 2];
            const uint32_t r1 = (x + 1 < w) ? src[x + 1] : c;
            const uint32_t r2 = (x + 2 < w) ? src[x + 2] : r1;
            dst[x] = effect_rgb_quarter(c) +
                     effect_rgb_quarter(l1) + effect_rgb_quarter(r1) +
                     effect_rgb_eighth(l2) + effect_rgb_eighth(r2);
        }
        return;
    }

    /* LIGHT and MEDIUM share the 1/4,1/2,1/4 horizontal tap. */
    {
        int x = 0;

        dst[0] = effect_rgb_half(src[0]) +
                 effect_rgb_quarter(src[0]) + effect_rgb_quarter(src[1]);
        x = 1;
#if defined(__ARM_NEON)
        for (; x + 4 < w; x += 4) {
            const uint32x4_t left = vld1q_u32(src + x - 1);
            const uint32x4_t c = vld1q_u32(src + x);
            const uint32x4_t right = vld1q_u32(src + x + 1);
            const uint32x4_t half = vandq_u32(vshrq_n_u32(c, 1),
                                              vdupq_n_u32(0x007F7F7FU));
            const uint32x4_t left_q = vandq_u32(vshrq_n_u32(left, 2),
                                                vdupq_n_u32(0x003F3F3FU));
            const uint32x4_t right_q = vandq_u32(vshrq_n_u32(right, 2),
                                                 vdupq_n_u32(0x003F3F3FU));
            vst1q_u32(dst + x,
                      vaddq_u32(vaddq_u32(half, left_q), right_q));
        }
#endif
        for (; x < w; ++x) {
            const uint32_t c = src[x];
            const uint32_t left = src[x - 1];
            const uint32_t r = (x + 1 < w) ? src[x + 1] : c;
            dst[x] = effect_rgb_half(c) +
                     effect_rgb_quarter(left) + effect_rgb_quarter(r);
        }
    }
}

static uint32_t s_effect_glow_ring[3U][EFFECT_HISTORY_STRIDE]
    __attribute__((aligned(32)));
static uint32_t s_effect_blurred_row[EFFECT_HISTORY_STRIDE]
    __attribute__((aligned(32)));

static inline uint32_t effect_glow_tent(uint32_t a, uint32_t b, uint32_t c)
{
    return ((((a & 0x00FF00FFU) + 2U * (b & 0x00FF00FFU) +
               (c & 0x00FF00FFU)) >> 2) & 0x00FF00FFU) |
           ((((a & 0x0000FF00U) + 2U * (b & 0x0000FF00U) +
               (c & 0x0000FF00U)) >> 2) & 0x0000FF00U);
}

#if defined(__ARM_NEON)
static inline uint32x4_t effect_glow_tent4(uint32x4_t a, uint32x4_t b, uint32x4_t c)
{
    return vreinterpretq_u32_u8(vhaddq_u8(vreinterpretq_u8_u32(b),
        vhaddq_u8(vreinterpretq_u8_u32(a), vreinterpretq_u8_u32(c))));
}
#endif

static void effect_glow_h_row(const uint32_t *src, uint32_t *dst, int width)
{
    int x = 0;
#if defined(__ARM_NEON)
    for (; x + 4 <= width; x += 4) {
        const uint32x4_t c = vld1q_u32(src + x);
        const uint32x4_t a = x ? vld1q_u32(src + x - 1) :
            vextq_u32(vdupq_n_u32(src[0]), c, 3);
        const uint32x4_t b = x + 4 < width ? vld1q_u32(src + x + 1) :
            vextq_u32(c, vdupq_n_u32(src[width - 1]), 1);
        vst1q_u32(dst + x, effect_glow_tent4(a, c, b));
    }
#endif
    for (; x < width; ++x) {
        dst[x] = effect_glow_tent(src[x ? x - 1 : 0], src[x],
                                 src[x + 1 < width ? x + 1 : x]);
    }
}

static void effect_glow_v_row(const uint32_t *up, const uint32_t *mid,
                               const uint32_t *dn, uint32_t *dst, int width)
{
    int x = 0;
#if defined(__ARM_NEON)
    for (; x + 4 <= width; x += 4) {
        vst1q_u32(dst + x, effect_glow_tent4(vld1q_u32(up + x),
            vld1q_u32(mid + x), vld1q_u32(dn + x)));
    }
#endif
    for (; x < width; ++x) {
        dst[x] = effect_glow_tent(up[x], mid[x], dn[x]);
    }
}

/* Assemble one output row from the rings, apply the optional glow
 * halo, and emit the 565 pack + horizontal doubling into
 * s_effect_2x_row -- one pass, same contract as the ghosting emit. */
static void effect_emit_2x_row(const uint32_t *sharp,
                               const uint32_t *up,
                               const uint32_t *mid,
                               const uint32_t *dn,
                               int w,
                               uint8_t blur,
                               uint8_t glow,
                               int row)
{
    const uint32_t *base;

    if (blur >= APPLETINI_VIDEO_BLUR_MEDIUM) {
        effect_blur_v_row(up, mid, dn, s_effect_blurred_row, w, 1);
    }

    if (blur == APPLETINI_VIDEO_BLUR_OFF) {
        base = sharp;
    } else if (blur == APPLETINI_VIDEO_BLUR_LIGHT) {
        base = mid;
    } else {
        base = s_effect_blurred_row;
    }

    if (glow != APPLETINI_VIDEO_GLOW_OFF) {
        if (effect_mono_row_active(row)) {
            int x = 0;

            /* Keep 8-bit channels for the neighboring-dot filter below;
             * the color loop packs and duplicates pixels too early. */
#if defined(__ARM_NEON)
            const int8x8_t shift =
                vdup_n_s8(-(int8_t)effect_glow_shift(glow));

            for (; x + 8 <= w; x += 8) {
                const uint8x8x4_t p =
                    vld4_u8((const uint8_t *)(base + x));
                const uint8x8x4_t h =
                    vld4_u8((const uint8_t *)(s_effect_halo_row + x));
                uint8x8x4_t out;

                out.val[0] = vqadd_u8(p.val[0], vshl_u8(h.val[0], shift));
                out.val[1] = vqadd_u8(p.val[1], vshl_u8(h.val[1], shift));
                out.val[2] = vqadd_u8(p.val[2], vshl_u8(h.val[2], shift));
                out.val[3] = vdup_n_u8(0U);
                vst4_u8((uint8_t *)(s_effect_row + x), out);
            }
#endif
            for (; x < w; ++x) {
                s_effect_row[x] = effect_rgb_sat_add(
                    base[x], effect_glow_scale(s_effect_halo_row[x], glow));
            }
            effect_expand_2x_row(s_effect_2x_row, s_effect_row, w, row);
            return;
        }
        int x = 0;
#if defined(__ARM_NEON)
        const int8x8_t shift =
            vdup_n_s8(-(int8_t)effect_glow_shift(glow));

        for (; x + 8 <= w; x += 8) {
            const uint8x8x4_t p =
                vld4_u8((const uint8_t *)(base + x));
            const uint8x8x4_t h =
                vld4_u8((const uint8_t *)(s_effect_halo_row + x));
            const uint8x8_t b =
                vqadd_u8(p.val[0], vshl_u8(h.val[0], shift));
            const uint8x8_t g =
                vqadd_u8(p.val[1], vshl_u8(h.val[1], shift));
            const uint8x8_t r =
                vqadd_u8(p.val[2], vshl_u8(h.val[2], shift));
            uint16x8_t px = vshll_n_u8(r, 8);
            uint16x8x2_t doubled;

            px = vsriq_n_u16(px, vshll_n_u8(g, 8), 5);
            px = vsriq_n_u16(px, vshll_n_u8(b, 8), 11);
            doubled = vzipq_u16(px, px);
            vst1q_u16(s_effect_2x_row + 2 * x, doubled.val[0]);
            vst1q_u16(s_effect_2x_row + 2 * x + 8, doubled.val[1]);
        }
#endif
        for (; x < w; ++x) {
            const uint32_t p = effect_rgb_sat_add(
                base[x], effect_glow_scale(s_effect_halo_row[x], glow));
            const uint32_t v = fb16_from_bgra32(p);
            ((uint32_t *)s_effect_2x_row)[x] = (v << 16) | v;
        }
        return;
    }

    effect_expand_2x_row(s_effect_2x_row, base, w, row);
}

static uint8_t effect_scanline_blank(uint8_t phase,
                                     uint8_t scale_y,
                                     uint8_t scanline_mode)
{
    scanline_mode = appletini_scanlines_clamp(scanline_mode);
    if (scale_y >= 4U) {
        return (uint8_t)(((phase == 1U && scanline_mode >= 3U) ||
                          (phase == 2U && scanline_mode >= 2U) ||
                          (phase == 3U && scanline_mode >= 1U)) ? 1U : 0U);
    }
    return (uint8_t)((phase == 1U && scanline_mode >= 2U) ? 1U : 0U);
}

static void effect_clear_history(void)
{
    memset(s_effect_row_strength, 0, sizeof(s_effect_row_strength));
    memset(s_effect_settled_seq, 0, sizeof(s_effect_settled_seq));
    s_flood_history = 0U;
    s_effect_history_w = 0U;
    s_effect_history_h = 0U;
}

#define COMPOSITOR_SP_ROWS_PER_SLICE 16

/* SmartPort may interrupt CPU0 while it copies an uncached Apple frame. A
 * whole RGGB pass can take several milliseconds, so check between short row
 * slices and run the normal foreground service there. This keeps FatFs and
 * DMA work out of IRQ context and never publishes a half-drawn frame. */
static inline void compositor_smartport_checkpoint(void)
{
    if (smartport_service_has_pending() != 0U) {
        smartport_service_poll();
    }
}

static void blit_apple_2x2_serviced(uint16_t *fb,
                                    int dst_x,
                                    int dst_y,
                                    const uint32_t *src,
                                    int src_w,
                                    int src_h,
                                    int src_stride,
                                    uint8_t scanline_mode)
{
    int row;

    for (row = 0; row < src_h; row += COMPOSITOR_SP_ROWS_PER_SLICE) {
        const int rows = (src_h - row < COMPOSITOR_SP_ROWS_PER_SLICE)
                             ? src_h - row : COMPOSITOR_SP_ROWS_PER_SLICE;

        fb16_blit_2x2_scanlines(fb, dst_x, dst_y + row * 2,
                                src + row * src_stride, src_w, rows,
                                src_stride, scanline_mode);
        compositor_smartport_checkpoint();
    }
}

static void blit_apple_2x4_serviced(uint16_t *fb,
                                    int dst_x,
                                    int dst_y,
                                    const uint32_t *src,
                                    int src_w,
                                    int src_h,
                                    int src_stride,
                                    uint8_t scanline_mode)
{
    int row;

    for (row = 0; row < src_h; row += COMPOSITOR_SP_ROWS_PER_SLICE) {
        const int rows = (src_h - row < COMPOSITOR_SP_ROWS_PER_SLICE)
                             ? src_h - row : COMPOSITOR_SP_ROWS_PER_SLICE;

        fb16_blit_2x4_scanlines(fb, dst_x, dst_y + row * 4,
                                src + row * src_stride, src_w, rows,
                                src_stride, scanline_mode);
        compositor_smartport_checkpoint();
    }
}

/* Keep the 2x paths for the usual modes; smaller outputs use the same
 * clipped blit with one horizontal sample per source pixel. */
static void blit_apple_scaled_serviced(uint16_t *fb, int dst_x, int dst_y,
                                       const uint32_t *src, int src_w,
                                       int src_h, int src_stride,
                                       uint8_t scale_x, uint8_t scale_y,
                                       uint8_t scanline_mode)
{
    if (scale_x == 2U) {
        if (scale_y == 4U) {
            blit_apple_2x4_serviced(fb, dst_x, dst_y, src, src_w, src_h,
                                    src_stride, scanline_mode);
        } else {
            blit_apple_2x2_serviced(fb, dst_x, dst_y, src, src_w, src_h,
                                    src_stride, scanline_mode);
        }
        return;
    }
    for (int row = 0; row < src_h; row += COMPOSITOR_SP_ROWS_PER_SLICE) {
        const int rows = (src_h - row < COMPOSITOR_SP_ROWS_PER_SLICE)
            ? src_h - row : COMPOSITOR_SP_ROWS_PER_SLICE;
        fb16_blit_scaled_scanlines(fb, dst_x, dst_y + row * scale_y,
                                    src + row * src_stride, src_w, rows,
                                    src_stride, scale_x, scale_y, scanline_mode);
        compositor_smartport_checkpoint();
    }
}

/* Repeat a shaded pair across a solid border or blank scanline. The pair
 * starts at x before clipping, so a clipped edge keeps its phase. */
static void dot_fill_row(uint16_t *fb, int x, int y, int width, uint32_t pair)
{
    if (y < 0 || y >= FB16_HEIGHT || x >= FB16_WIDTH) return;
    if (x < 0) {
        if (x & 1) pair = (pair << 16) | (pair >> 16);
        width += x;
        x = 0;
    }
    if (width > FB16_WIDTH - x) width = FB16_WIDTH - x;
    uint16_t *dst = fb + y * FB16_WIDTH + x;
#if defined(__ARM_NEON)
    const uint16x8_t p = vreinterpretq_u16_u32(vdupq_n_u32(pair));
    for (; width >= 8; width -= 8, dst += 8) vst1q_u16(dst, p);
#endif
    for (; width >= 2; width -= 2, dst += 2) memcpy(dst, &pair, sizeof(pair));
    if (width == 1) *dst = (uint16_t)pair;
}

/* Work in cached rows and write uncached DDR only once. A 192-line frame
 * repeats the tile twice vertically. Weave and SHR use it once. */
static void dot_store_row(uint16_t *fb, int x, int y, int width,
                          uint8_t scale_y, uint8_t scanline_mode)
{
    const video_dot_mask_t *table = scale_y == 2 && scanline_mode ? &s_dot_scan : s_dots;
    for (int i = 0; i < width; ++i) {
        const uint16_t a = s_effect_2x_row[2*i], b = s_effect_2x_row[2*i+1];
        uint64_t tile = video_dot_mask_tile(table, a);
        if (a != b) {
            /* Dot bleed can give the two columns different colors. */
            const uint64_t left = UINT64_C(0x0000ffff0000ffff);
            tile = (tile & left) | (video_dot_mask_tile(table, b) & ~left);
        }
        const uint32_t top = (uint32_t)tile, bottom = (uint32_t)(tile >> 32);
        memcpy(&s_dot_rows[0][2*i], &top, sizeof(top));
        memcpy(&s_dot_rows[1][2*i], &bottom, sizeof(bottom));
    }
    for (unsigned phase = 0; phase < scale_y; ++phase) {
        if (scale_y == 4 && !appletini_scanlines_keep_quarters(phase, scale_y, scanline_mode)) {
            /* Black can have a nonzero tone after brightness or black lift. */
            const uint64_t black = video_dot_mask_tile(s_dots, 0);
            dot_fill_row(fb, x, y + (int)phase, width * 2, (uint32_t)(black >> (32 * (phase & 1))));
        } else {
            fb16_copy_row(fb, x, y + (int)phase, s_dot_rows[phase & 1], width * 2, 0);
        }
    }
}

/* Dot bleed shapes two horizontal samples. At 1x, average their RGB565
 * channels before storing the row so the spot's brightness stays balanced. */
static void effect_store_row(uint16_t *fb, int x, int y, int width,
                               uint8_t scale_x, uint8_t scale_y,
                               uint8_t scanline_mode)
{
    if (s_dots) {
        dot_store_row(fb, x, y, width, scale_y, scanline_mode);
        return;
    }
    if (scale_x == 1U) {
        for (int i = 0; i < width; ++i) {
            const uint16_t a = s_effect_2x_row[2 * i];
            const uint16_t b = s_effect_2x_row[2 * i + 1];
            s_effect_2x_row[i] = (uint16_t)((a & b) +
                (((a ^ b) & 0xF7DEU) >> 1));
        }
    }
    for (uint8_t phase = 0U; phase < scale_y; ++phase) {
        fb16_copy_row_attenuated(fb, x, y + phase, s_effect_2x_row, width * scale_x,
                       appletini_scanlines_keep_quarters(phase, scale_y, scanline_mode));
    }
}

typedef struct {
    const uint32_t *pixels;
    int stride;
    int doubled;
    const uint32_t *loaded;
} effect_input_t;

/* Once history equals the source, max(source, decay(history)) cannot
 * change until CPU1 publishes a new picture. Keep applying the spatial
 * effects and scanlines on each draw. A zero sequence disables reuse. */
static const uint32_t *effect_source_row(effect_input_t *input, int y, int width,
                                         uint8_t strength, uint32_t seq)
{
    uint32_t *history = &s_effect_history[(uint32_t)y * EFFECT_HISTORY_STRIDE];
    if (strength != APPLETINI_VIDEO_GHOSTING_OFF && s_effect_row_strength[y] == strength &&
        seq != 0U && s_effect_settled_seq[y] == seq) {
        return history;
    }

    /* CPU1 duplicates progressive SHR rows. Share the uncached read,
     * keeping separate decay and RGB history even when one row settles
     * first. Track the actual load in case the even row skipped it. */
    const int sy = input->doubled ? (y & ~1) : y;
    const uint32_t *src = input->pixels + sy * input->stride;
    if (input->loaded != src) {
        fb16_copy_bgra32_row(s_effect_row, src, width);
        input->loaded = src;
    }
    if (strength == APPLETINI_VIDEO_GHOSTING_OFF) {
        return s_effect_row;
    }
    if (s_effect_row_strength[y] != strength) {
        /* With no prior light, the blend is exactly the source. */
        effect_seed_history_row(history, s_effect_row, y, width, strength);
        s_effect_row_strength[y] = strength;
        s_effect_settled_seq[y] = seq;
    } else {
        const int settled = effect_blend_history_row(s_effect_row, history, width, strength);
        s_effect_settled_seq[y] = settled ? seq : 0U;
    }
    return history;
}

static void blit_apple_effects_scaled(uint16_t *fb,
                                   int dst_x,
                                   int dst_y,
                                   const uint32_t *src,
                                   int src_w,
                                   int src_h,
                                   int src_stride,
                                   uint8_t scale_x,
                                   uint8_t scale_y,
                                   uint8_t scanline_mode,
                                   uint8_t strength,
                                   uint8_t blur,
                                   uint8_t glow,
                                   uint32_t seq,
                                   int doubled)
{
    if (src == NULL || src_w <= 0 || src_h <= 0 ||
        src_w > (int)EFFECT_HISTORY_STRIDE ||
        src_h > (int)COMP_APPLE_SHR_HEIGHT) {
        return;
    }
    if (src_stride <= 0) {
        src_stride = src_w;
    }
    effect_input_t input = {src, src_stride, doubled && seq != 0U, NULL};
    if ((scale_x != 1U && scale_x != 2U) ||
        (scale_y != 1U && scale_y != 2U && scale_y != 4U)) {
        return;
    }

    strength = appletini_video_ghosting_clamp(strength);
    blur = appletini_video_blur_clamp(blur);
    glow = appletini_video_glow_clamp(glow);
    if (strength == APPLETINI_VIDEO_GHOSTING_OFF &&
        blur == APPLETINI_VIDEO_BLUR_OFF &&
        glow == APPLETINI_VIDEO_GLOW_OFF && s_mono_width == 0 && !s_dots) {
        return;
    }

    if (strength != APPLETINI_VIDEO_GHOSTING_OFF &&
        (s_effect_history_w != (uint16_t)src_w ||
         s_effect_history_h != (uint16_t)src_h)) {
        effect_clear_history();
        s_effect_history_w = (uint16_t)src_w;
        s_effect_history_h = (uint16_t)src_h;
    }

    if (blur != APPLETINI_VIDEO_BLUR_OFF || glow != APPLETINI_VIDEO_GLOW_OFF) {
        /* Blur/glow path: same ghosting blend, but the row is kept in
         * 8:8:8, horizontally filtered into a three-row ring, and packed
         * to 565 one source row late so the vertical tap sees both
         * neighbors. Glow has its own ring. With glow alone, keep the
         * unfiltered base in the sharp ring. With ghosting OFF, skip the
         * temporal history entirely. The loop runs one extra iteration
         * to flush the delayed final row. */
        for (int sy = 0; sy <= src_h; ++sy) {
            if ((sy & (COMPOSITOR_SP_ROWS_PER_SLICE - 1)) == 0) {
                compositor_smartport_checkpoint();
            }
            if (sy < src_h) {
                const uint32_t *srow = effect_source_row(&input, sy, src_w, strength, seq);
                if (blur == APPLETINI_VIDEO_BLUR_OFF) {
                    memcpy(s_effect_sharp_ring[sy % 3], srow,
                           (size_t)src_w * sizeof(uint32_t));
                } else {
                    effect_blur_h_row(srow, s_effect_blur_ring[sy % 3],
                                      src_w, blur);
                }
                if (glow != APPLETINI_VIDEO_GLOW_OFF) {
                    const int inset = src_w == COMP_APPLE_VISIBLE_WIDTH &&
                        src_h == COMP_APPLE_VISIBLE_HEIGHT ? COMP_APPLE_BORDER_H_PIXELS : 0;
                    if (inset) {
                        effect_glow_h_row(srow, s_effect_glow_ring[sy % 3], inset);
                        effect_glow_h_row(srow + inset,
                            s_effect_glow_ring[sy % 3] + inset, src_w - 2 * inset);
                        effect_glow_h_row(srow + src_w - inset,
                            s_effect_glow_ring[sy % 3] + src_w - inset, inset);
                    } else {
                        effect_glow_h_row(srow, s_effect_glow_ring[sy % 3], src_w);
                    }
                }
            }
            if (sy < 1) {
                continue;
            }
            {
                const int ey = sy - 1;
                const uint32_t *up =
                    s_effect_blur_ring[((ey > 0) ? (ey - 1) : 0) % 3];
                const uint32_t *mid = s_effect_blur_ring[ey % 3];
                const uint32_t *dn =
                    s_effect_blur_ring[((sy < src_h) ? sy : ey) % 3];

                if (glow != APPLETINI_VIDEO_GLOW_OFF) {
                    int first = 0, last = src_h - 1;
                    if (src_w == COMP_APPLE_VISIBLE_WIDTH && src_h == COMP_APPLE_VISIBLE_HEIGHT) {
                        const int inset = COMP_APPLE_BORDER_V_LINES;
                        if (ey < inset) last = inset - 1;
                        else if (ey < src_h - inset) { first = inset; last = src_h - inset - 1; }
                        else first = src_h - inset;
                    }
                    effect_glow_v_row(s_effect_glow_ring[(ey > first ? ey - 1 : first) % 3],
                        s_effect_glow_ring[ey % 3],
                        s_effect_glow_ring[(ey < last ? ey + 1 : last) % 3],
                        s_effect_halo_row, src_w);
                }
                effect_emit_2x_row(s_effect_sharp_ring[ey % 3], up, mid, dn,
                                   src_w, blur, glow, ey);
                effect_store_row(fb, dst_x, dst_y + ey * scale_y, src_w,
                                   scale_x, scale_y, scanline_mode);
            }
        }
        return;
    }

    for (int sy = 0; sy < src_h; ++sy) {
        if ((sy & (COMPOSITOR_SP_ROWS_PER_SLICE - 1)) == 0) {
            compositor_smartport_checkpoint();
        }
        const uint32_t *srow = effect_source_row(&input, sy, src_w, strength, seq);
        effect_expand_2x_row(s_effect_2x_row, srow, src_w, sy);

        effect_store_row(fb, dst_x, dst_y + sy * scale_y, src_w,
                           scale_x, scale_y, scanline_mode);
    }
}

/* ---------- Format badge ----------
 *
 * CPU1 derives this from the exact frame it rendered and publishes it
 * atomically with the framebuffer slot. CPU0 must never inspect CPU1's
 * cached main/AUX shadows: invalidating CPU0's cache cannot make CPU1's
 * dirty lines reach DDR, so that old scheme reported stale HGR/SHR labels. */
static const char *format_badge_page_suffix(uint32_t detail)
{
    switch ((detail & APPLE_FB_FORMAT_PAGE_MASK) >>
            APPLE_FB_FORMAT_PAGE_SHIFT) {
    case APPLE_FB_FORMAT_PAGE_INTERLACE:  return "i";
    case APPLE_FB_FORMAT_PAGE_FLIP_MERGE: return "p";
    default:                               return "";
    }
}

static const char *format_badge_shr4_selector(uint32_t detail)
{
    const uint32_t selectors =
        (detail & APPLE_FB_FORMAT_SELECTORS_MASK) >>
        APPLE_FB_FORMAT_SELECTORS_SHIFT;

    switch (selectors) {
    case APPLE_FB_FORMAT_SELECTOR_STD:    return "STD";
    case APPLE_FB_FORMAT_SELECTOR_RGGB:   return "RGGB";
    case APPLE_FB_FORMAT_SELECTOR_PAL256: return "PAL256";
    case APPLE_FB_FORMAT_SELECTOR_R4G4B4: return "R4G4B4";
    default:                               return "MIXED";
    }
}

static const char *format_badge_video7_tag(uint32_t detail, uint32_t base)
{
    const uint32_t video7 =
        (detail & APPLE_FB_FORMAT_SELECTORS_MASK) >>
        APPLE_FB_FORMAT_SELECTORS_SHIFT;

    if (base >= APPLE_FB_FORMAT_TEXT && base <= APPLE_FB_FORMAT_DHGR) {
        if (video7 == APPLE_FB_FORMAT_LEGACY_VIDEO7_MONO) {
            return " Video-7 mono";
        }
        if (base == APPLE_FB_FORMAT_DHGR &&
            video7 == APPLE_FB_FORMAT_LEGACY_VIDEO7_MIX) {
            return " Video-7 MIX";
        }
    }
    return "";
}

static const char *format_badge_label(void)
{
    static char label[32];
    const uint32_t detail = apple_fb_reader_format_detail();
    const uint32_t base = detail & APPLE_FB_FORMAT_BASE_MASK;
    const char *suffix = format_badge_page_suffix(detail);
    const char *video7 = format_badge_video7_tag(detail, base);
    const char *name = NULL;
    const char *geometry = NULL;

    switch (base) {
    case APPLE_FB_FORMAT_TEXT: name = "TEXT"; break;
    case APPLE_FB_FORMAT_GR:   name = "GR";   break;
    case APPLE_FB_FORMAT_DGR:  name = "DGR";  break;
    case APPLE_FB_FORMAT_HGR:  name = "HGR";  break;
    case APPLE_FB_FORMAT_DHGR: name = "DHGR"; break;
    case APPLE_FB_FORMAT_SHR_320: name = "SHR 320"; break;
    case APPLE_FB_FORMAT_SHR_640: name = "SHR 640"; break;
    case APPLE_FB_FORMAT_SHR_MIXED: name = "SHR MIXED"; break;
    case APPLE_FB_FORMAT_SHR4_320: geometry = "320"; break;
    case APPLE_FB_FORMAT_SHR4_640: geometry = "640"; break;
    case APPLE_FB_FORMAT_SHR4_MIXED: geometry = "MIXED"; break;
    case APPLE_FB_FORMAT_SHR3200_320: name = "SHR-3200 320"; break;
    case APPLE_FB_FORMAT_SHR3200_640: name = "SHR-3200 640"; break;
    case APPLE_FB_FORMAT_SHR3200_MIXED: name = "SHR-3200 MIXED"; break;
    case APPLE_FB_FORMAT_SHR_EXT_MIXED: name = "SHR EXT MIXED"; break;
    default:
        name = (g_compositor_last_apple_mode == APPLE_FB_DISPLAY_MODE_GS) ?
               "IIGS VIDEO" :
               (g_compositor_last_apple_mode == APPLE_FB_DISPLAY_MODE_SHR ?
                "SHR ?" : "VIDEO ?");
        break;
    }

    if (geometry != NULL) {
        snprintf(label, sizeof(label), "SHR4 %s %s%s",
                 format_badge_shr4_selector(detail), geometry, suffix);
    } else {
        snprintf(label, sizeof(label), "%s%s%s", name, suffix, video7);
    }
    return label;
}

static void draw_format_badge(uint16_t *fb, int x, int y, int w_px)
{
    const char *label = format_badge_label();
    const int scale = 2;
    const int text_w =
        (int)strlen(label) * FB16_BUILTIN_FONT_ADVANCE_X * scale;
    const int badge_w = text_w + 16;
    const int badge_h = 8 * scale + 10;
    const int bx = x + w_px - badge_w - 10;
    const int by = y + 10;

    compositor_pixel_mask_exclude(bx, by, badge_w, badge_h);
    fb16_fill_rect(fb, bx, by, badge_w, badge_h, FB16_RGB(0x10, 0x14, 0x1C));
    fb16_rect(fb, bx, by, badge_w, badge_h, FB16_RGB(0x34, 0x48, 0x5C));
    fb16_string_scaled_xy(fb, bx + 8, by + 5, label,
                          FB16_RGB(0x62, 0xD8, 0xE8),
                          FB16_RGB(0x10, 0x14, 0x1C), scale, scale);
}

/* Nonzero when the Apple subwindow must route through the effects blit
 * (ghosting history blend and/or phosphor blur) instead of the fast
 * fb16 NEON path. */
static inline int compositor_apple_effects_active(void)
{
    return (s_video_ghosting_strength != APPLETINI_VIDEO_GHOSTING_OFF) ||
           (s_video_blur_strength != APPLETINI_VIDEO_BLUR_OFF) ||
           (s_video_glow_strength != APPLETINI_VIDEO_GLOW_OFF) ||
           s_mono_width != 0 || s_dots != NULL;
}

/* ---------- Slot picking ---------- */

static uint8_t pick_safe_slot(uint8_t avoid_a, uint8_t avoid_b)
{
    /* Return any slot in [0, COMP_OUT_SLOT_COUNT) that does not equal
     * avoid_a or avoid_b. With 3 slots and at most 2 unsafe, exactly
     * one or two slots are safe; we pick the lowest-numbered. */
    for (uint8_t i = 0u; i < COMP_OUT_SLOT_COUNT; ++i) {
        if (i != avoid_a && i != avoid_b) {
            return i;
        }
    }
    return 0u;  /* unreachable when COMP_OUT_SLOT_COUNT >= 3 */
}

static uint8_t fb_last_latched_slot(void)
{
    uint32_t addr = REG_READ(FB_LAST_LATCHED_REG);
    return comp_out_addr_to_slot(addr);   /* 0xFF if no match */
}

/* ---------- DDR setup ---------- */

static void fb_mark_noncached(uintptr_t base, uint32_t size)
{
    const uint32_t section_size = 0x00100000U;
    const uint32_t bytes = (size + section_size - 1U) & ~(section_size - 1U);
    for (uint32_t off = 0; off < bytes; off += section_size) {
        Xil_SetTlbAttributes(base + off, NORM_NONCACHE);
    }
}

/* ---------- Apple subwindow ---------- */

static void fill_border_rect(uint16_t *fb,
                             int x,
                             int y,
                             int w,
                             int h,
                             uint16_t color,
                             uint8_t scanline_mode,
                             int phase_origin_y,
                             uint8_t vertical_scale)
{
    vertical_scale = (vertical_scale >= 4U) ? 4U :
                     (vertical_scale >= 2U) ? 2U : 1U;
    if (s_dots) {
        if (w <= 0 || h <= 0) return;
        /* Align with the picture even when Flood starts at screen zero. */
        const unsigned start = (unsigned)(x - s_dot_origin_x) & 1U;
        for (int row = 0; row < h; ++row) {
            unsigned phase = (unsigned)(y + row - phase_origin_y) & (vertical_scale - 1U);
            uint16_t p = fb16_attenuate(color,
                appletini_scanlines_keep_quarters(phase, vertical_scale, scanline_mode));
            uint64_t tile = video_dot_mask_tile(s_dots, p);
            uint32_t pair = (uint32_t)(tile >> (32 * (phase & 1U)));
            if (start) pair = (pair >> 16) | (pair << 16);
            dot_fill_row(fb, x, y + row, w, pair);
        }
        return;
    }
    if (scanline_mode == APPLETINI_SCANLINES_OFF) {
        fb16_fill_rect(fb, x, y, w, h, color);
        return;
    }

    for (int row = 0; row < h; ++row) {
        const uint8_t phase = (uint8_t)((uint32_t)
            (y + row - phase_origin_y) & (uint32_t)(vertical_scale - 1U));
        const uint16_t row_color = fb16_attenuate(color,
            appletini_scanlines_keep_quarters(phase, vertical_scale, scanline_mode));

        fb16_fill_rect(fb, x, y + row, w, 1, row_color);
    }
}

static void draw_border_flood(uint16_t *fb,
                              int border_x,
                              int border_y,
                              int border_w,
                              int border_h,
                              uint16_t color,
                              uint8_t scanline_mode,
                              uint8_t vertical_scale)
{
    scanline_mode = appletini_scanlines_clamp(scanline_mode);
    fill_border_rect(fb, 0, 0,
                     (int)COMP_OUT_WIDTH, border_y,
                     color, scanline_mode, border_y, vertical_scale);
    fill_border_rect(
        fb, 0, border_y + border_h,
        (int)COMP_OUT_WIDTH,
        (int)COMP_OUT_HEIGHT - border_y - border_h,
        color, scanline_mode, border_y, vertical_scale);
    fill_border_rect(fb, 0, border_y,
                     border_x, border_h,
                     color, scanline_mode, border_y, vertical_scale);
    fill_border_rect(
        fb, border_x + border_w, border_y,
        (int)COMP_OUT_WIDTH - border_x - border_w,
        border_h, color, scanline_mode, border_y, vertical_scale);
}

static void draw_solid_border_ring(uint16_t *fb,
                                   int border_x,
                                   int border_y,
                                   int border_w,
                                   int border_h,
                                   int inner_x,
                                   int inner_y,
                                   int inner_w,
                                   int inner_h,
                                   uint16_t color,
                                   uint8_t scanline_mode,
                                   uint8_t vertical_scale)
{
    fill_border_rect(fb, border_x, border_y,
                     border_w, inner_y - border_y,
                     color, scanline_mode, border_y, vertical_scale);
    fill_border_rect(fb, border_x, inner_y + inner_h,
                     border_w, border_y + border_h - inner_y - inner_h,
                     color, scanline_mode, border_y, vertical_scale);
    fill_border_rect(fb, border_x, inner_y,
                     inner_x - border_x, inner_h,
                     color, scanline_mode, border_y, vertical_scale);
    fill_border_rect(fb, inner_x + inner_w, inner_y,
                     border_x + border_w - inner_x - inner_w, inner_h,
                     color, scanline_mode, border_y, vertical_scale);
}

/* A uniform field has one history sample. Match the row filters' tap
 * truncation before packing to RGB565. Glow uses the unblurred field. */
static uint16_t flood_color(uint32_t pixel)
{
    if (s_video_ghosting_strength != APPLETINI_VIDEO_GHOSTING_OFF) {
        /* Flood represents the entire field with one nominal sample. */
        s_flood_history = (s_flood_history & 0x00FFFFFFU) |
            ((uint32_t)k_effect_numer_tail[s_video_ghosting_strength] << 24);
        effect_blend_history_row(&pixel, &s_flood_history, 1, s_video_ghosting_strength);
        pixel = s_flood_history;
    }
    uint32_t base = pixel;
    if (s_video_blur_strength == APPLETINI_VIDEO_BLUR_STRONG) {
        base = 3U * effect_rgb_quarter(pixel) + 2U * effect_rgb_eighth(pixel);
    } else if (s_video_blur_strength != APPLETINI_VIDEO_BLUR_OFF) {
        base = effect_rgb_half(pixel) + 2U * effect_rgb_quarter(pixel);
    }
    if (s_video_blur_strength >= APPLETINI_VIDEO_BLUR_MEDIUM) {
        base = effect_rgb_half(base) + 2U * effect_rgb_quarter(base);
    }
    if (s_video_glow_strength != APPLETINI_VIDEO_GLOW_OFF) {
        base = effect_rgb_sat_add(base, effect_glow_scale(pixel, s_video_glow_strength));
    }
    return fb16_from_bgra32(base);
}

/* Run after the blit so a change in source size resets both histories
 * before the first frame. Captured borders keep their raster colors. */
static void draw_apple_border(uint16_t *fb, const comp_viewport_t *view,
                              uint32_t pixel, int synthetic, uint8_t vertical_scale)
{
    if (!s_border_enabled || (!synthetic && !s_border_flood)) return;
    const uint16_t color = s_border_flood ? flood_color(pixel) : fb16_from_bgra32(pixel);
    if (s_border_flood != 0u) {
        draw_border_flood(fb, view->border_x, view->border_y,
                          view->border_width, view->border_height,
                          color, s_scanlines_mode, vertical_scale);
    }
    if (synthetic) {
        draw_solid_border_ring(fb, view->border_x, view->border_y,
                               view->border_width, view->border_height,
                               view->x, view->y, view->width, view->height,
                               color, s_scanlines_mode, vertical_scale);
    }
}

static comp_viewport_t apple_picture_viewport(uint32_t mode)
{
    comp_viewport_t view = (mode == APPLE_FB_DISPLAY_MODE_SHR ||
                            mode == APPLE_FB_DISPLAY_MODE_GS) ?
                           comp_shr_viewport : comp_legacy_viewport;
    if (mode == APPLE_FB_DISPLAY_MODE_GS) {
        view.border_x = view.x - (int)COMP_APPLE_GS_ACTIVE_X * view.scale;
        view.border_y = view.y - (int)COMP_APPLE_GS_ACTIVE_Y * 2 * view.scale;
        view.border_width = (int)COMP_APPLE_GS_WIDTH * view.scale;
        view.border_height = (int)COMP_APPLE_GS_HEIGHT * 2 * view.scale;
    }
    return view;
}

static int draw_apple_subwindow(uint16_t *fb, uint8_t slot)
{
    s_dots = NULL;
    /* The frame was claimed before the background callback, so its
     * cleanup and this blit use the same display mode. */
    if (slot >= COMP_APPLE_SLOT_COUNT) {
        return 0;
    }
    const uint32_t display_mode = apple_fb_reader_display_mode();
    const int native_gs = display_mode == APPLE_FB_DISPLAY_MODE_GS;
    const comp_viewport_t view = apple_picture_viewport(display_mode);
    const uint8_t scale = view.scale;
    if (s_video_pixel_mask == APPLETINI_VIDEO_PIXEL_MASK_DOT && scale == 2U) {
        const video_tone_lut_t *tone = s_video_tone.gamma ? &s_tone_lut : NULL;
        s_dot_origin_x = view.x;
        video_dot_mask_build(&s_dot_full, tone, 4U);
        if (s_scanlines_mode)
            video_dot_mask_build(&s_dot_scan, tone,
                appletini_scanlines_keep_quarters(1, 2, s_scanlines_mode));
        s_dots = &s_dot_full;
    }
    const uint8_t border_index = apple_fb_reader_border_color();
    const uint32_t border_color = native_gs ? apple_video_iigs_border_bgra(border_index) :
                                             apple_video_legacy_border_bgra(border_index);
    const uint32_t format_detail = apple_fb_reader_format_detail();
    const uint32_t mono_detail = format_detail & APPLE_FB_FORMAT_MONO_MASK;
    const int synthetic_legacy_border =
        display_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I ||
        (display_mode == APPLE_FB_DISPLAY_MODE_LEGACY &&
         ((format_detail & APPLE_FB_FORMAT_PAGE_MASK) >>
          APPLE_FB_FORMAT_PAGE_SHIFT) == APPLE_FB_FORMAT_PAGE_FLIP_MERGE);
    s_mono_width = 0;
    if (display_mode != APPLE_FB_DISPLAY_MODE_SHR &&
        s_video_dot_bleed != APPLETINI_VIDEO_DOT_BLEED_OFF &&
        (mono_detail & APPLE_FB_FORMAT_MONO_ENABLE) != 0U) {
        const uint8_t color = (uint8_t)((mono_detail &
            APPLE_FB_FORMAT_MONO_COLOR_MASK) >> APPLE_FB_FORMAT_MONO_COLOR_SHIFT);
        const int woven = display_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I;
        s_mono_x = (!synthetic_legacy_border && s_border_enabled != 0U)
            ? (native_gs ? (int)COMP_APPLE_GS_ACTIVE_X :
               (int)COMP_APPLE_BORDER_H_PIXELS) : 0;
        s_mono_y = (!synthetic_legacy_border && s_border_enabled != 0U)
            ? (native_gs ? (int)COMP_APPLE_GS_ACTIVE_Y :
               (int)COMP_APPLE_BORDER_V_LINES) : 0;
        s_mono_width = native_gs ? (int)COMP_APPLE_GS_ACTIVE_WIDTH :
                                 (int)COMP_APPLE_WIDTH;
        s_mono_height = native_gs ? (int)COMP_APPLE_GS_ACTIVE_HEIGHT :
                                  (woven ? 384 : (int)COMP_APPLE_HEIGHT);
        s_mono_channel_shift = video_mono_channel_shift(color);
        if (color != s_mono_tint_color) {
            video_mono_build_tint(s_mono_tint, color);
            s_mono_tint_color = color;
        }
    }
    if (mono_detail != s_effect_mono_detail) {
        /* History belongs to the old tint/output mode. Shaping itself is
         * display-only and never feeds back into that history. */
        effect_clear_history();
        s_effect_mono_detail = mono_detail;
    }
    g_compositor_last_apple_slot = slot;
    g_compositor_last_apple_mode = display_mode;

    /* Slot is non-cacheable on both cores (CPU1 writer side in
     * apple_cycle_renderer_init, CPU0 reader side in
     * compositor_init below). Reads here go straight to DDR --
     * slower than cached reads but small at 25 MB/s and we avoid
     * the L1+L2 invalidate-on-every-blit cost which on CPU0
     * (with full BSP, no USE_AMP) walks the L2 line-by-line and
     * stalled the main loop to ~25 sec/iter. */
    /* Skip the leading invisible guard pixels. The renderer also keeps
     * right-side guard pixels in the row stride so shifted composite
     * writes at the right edge cannot spill into the next row. */
    const uint32_t *src_base = apple_fb_reader_override_frame() != NULL ?
        apple_fb_reader_override_frame() :
        (const uint32_t *)(uintptr_t)comp_apple_slot_addr[slot];
    if (display_mode == APPLE_FB_DISPLAY_MODE_SHR) {
        if (compositor_apple_effects_active()) {
            blit_apple_effects_scaled(fb,
                                   (int)COMP_SUBWIN_SHR_X_OFF,
                                   (int)COMP_SUBWIN_SHR_Y_OFF,
                                   src_base,
                                   (int)COMP_APPLE_SHR_WIDTH,
                                   (int)COMP_APPLE_SHR_HEIGHT,
                                   (int)COMP_APPLE_SHR_ROW_PIXELS,
                                   scale,
                                   scale,
                                   s_scanlines_mode,
                                   s_video_ghosting_strength,
                                   s_video_blur_strength,
                                   s_video_glow_strength,
                                   apple_fb_reader_claimed_seq(),
                                   (format_detail & APPLE_FB_FORMAT_PAGE_MASK) == 0U);
        } else {
            blit_apple_scaled_serviced(fb,
                                    (int)COMP_SUBWIN_SHR_X_OFF,
                                    (int)COMP_SUBWIN_SHR_Y_OFF,
                                    src_base,
                                    (int)COMP_APPLE_SHR_WIDTH,
                                    (int)COMP_APPLE_SHR_HEIGHT,
                                    (int)COMP_APPLE_SHR_ROW_PIXELS,
                                    scale, scale,
                                    s_scanlines_mode);
        }
        draw_apple_border(fb, &view, border_color, 1, scale);
        if (s_format_badge_enabled != 0u) {
            draw_format_badge(fb, (int)COMP_SUBWIN_SHR_X_OFF,
                              (int)COMP_SUBWIN_SHR_Y_OFF,
                              (int)COMP_SUBWIN_SHR_WIDTH);
        }
        return 1;
    }

    if (display_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I) {
        /* Woven 384-row frame at the legacy stride, starting at slot
         * row 0 with no border data. Its active rect matches legacy video. */
        const uint32_t *srcw = src_base + COMP_APPLE_ACTIVE_X;

        if (compositor_apple_effects_active()) {
            blit_apple_effects_scaled(fb,
                                   (int)COMP_SUBWIN_X_OFF,
                                   (int)COMP_SUBWIN_Y_OFF,
                                   srcw,
                                   (int)COMP_APPLE_WIDTH,
                                   384,
                                   (int)COMP_APPLE_ROW_PIXELS,
                                   scale,
                                   scale,
                                   s_scanlines_mode,
                                   s_video_ghosting_strength,
                                   s_video_blur_strength,
                                   s_video_glow_strength,
                                   0U, 0);
        } else {
            blit_apple_scaled_serviced(fb,
                                    (int)COMP_SUBWIN_X_OFF,
                                    (int)COMP_SUBWIN_Y_OFF,
                                    srcw,
                                    (int)COMP_APPLE_WIDTH,
                                    384,
                                    (int)COMP_APPLE_ROW_PIXELS,
                                    scale, scale,
                                    s_scanlines_mode);
        }
        draw_apple_border(fb, &view, border_color, 1, scale);
        if (s_format_badge_enabled != 0u) {
            draw_format_badge(fb, (int)COMP_SUBWIN_X_OFF,
                              (int)COMP_SUBWIN_Y_OFF,
                              (int)COMP_SUBWIN_WIDTH);
        }
        return 1;
    }

    const uint32_t *src;
    int dst_x;
    int dst_y;
    int src_w;
    int src_h;
    int src_stride = (int)COMP_APPLE_ROW_PIXELS;

    if (native_gs) {
        src_stride = (int)(COMP_APPLE_GS_STRIDE_BYTES / COMP_APPLE_BPP);
        if (s_border_enabled != 0u) {
            src = src_base;
            dst_x = view.border_x;
            dst_y = view.border_y;
            src_w = (int)COMP_APPLE_GS_WIDTH;
            src_h = (int)COMP_APPLE_GS_HEIGHT;
        } else {
            src = src_base + (int)COMP_APPLE_GS_ACTIVE_Y * src_stride +
                  (int)COMP_APPLE_GS_ACTIVE_X;
            dst_x = view.x;
            dst_y = view.y;
            src_w = (int)COMP_APPLE_GS_ACTIVE_WIDTH;
            src_h = (int)COMP_APPLE_GS_ACTIVE_HEIGHT;
        }
    } else if (s_border_enabled != 0u && !synthetic_legacy_border) {
        src = src_base + COMP_APPLE_LEFT_BORDER_PIXELS;
        dst_x = (int)COMP_BORDER_X_OFF;
        dst_y = (int)COMP_BORDER_Y_OFF;
        src_w = (int)COMP_APPLE_VISIBLE_WIDTH;
        src_h = (int)COMP_APPLE_VISIBLE_HEIGHT;
    } else {
        src = src_base + (COMP_APPLE_ACTIVE_Y * COMP_APPLE_ROW_PIXELS) +
              COMP_APPLE_ACTIVE_X;
        dst_x = (int)COMP_SUBWIN_X_OFF;
        dst_y = (int)COMP_SUBWIN_Y_OFF;
        src_w = (int)COMP_APPLE_WIDTH;
        src_h = (int)COMP_APPLE_HEIGHT;
    }
    if (compositor_apple_effects_active()) {
        blit_apple_effects_scaled(fb,
                               dst_x,
                               dst_y,
                               src,
                               src_w,
                               src_h,
                               src_stride,
                               scale,
                               (uint8_t)(2U * scale),
                               s_scanlines_mode,
                               s_video_ghosting_strength,
                               s_video_blur_strength,
                               s_video_glow_strength,
                               0U, 0);
    } else {
        blit_apple_scaled_serviced(fb,
                                dst_x,
                                dst_y,
                                src,
                                src_w,
                                src_h,
                                src_stride,
                                scale, (uint8_t)(2U * scale),
                                s_scanlines_mode);
    }
    draw_apple_border(fb, &view, border_color, synthetic_legacy_border, (uint8_t)(2U * scale));
    if (s_format_badge_enabled != 0u) {
        /* The badge belongs to the active Apple image, not to the optional
         * border ring. A border setting may arrive a few frames after the
         * first image during boot; a fixed anchor prevents the badge from
         * jumping between the ring and the picture. */
        draw_format_badge(fb,
                          view.x, view.y, view.width);
    }
    return 1;
}

/* ---------- PC Transporter picture ---------- */

typedef struct {
    uint32_t status;
    uint32_t crtc_low;
    uint32_t crtc_high;
    uint32_t geometry;
} pc_transporter_picture_t;

/* Read the CGA state without changing the shared CRTC index. */
static int read_pc_transporter_picture(pc_transporter_picture_t *picture)
{
    picture->status = pc_transporter_service_cga_state();
    if (picture->status == 0U) {
        return 0;
    }

    picture->crtc_low = REG_READ(PCT_CGA_CRTC_LOW);
    picture->crtc_high = REG_READ(PCT_CGA_CRTC_HIGH);
    picture->geometry = REG_READ(PCT_CGA_GEOMETRY);
    const uint32_t last_status = pc_transporter_service_cga_state();
    if (last_status == 0U) {
        return 0;
    }
    if (picture->status != last_status) {
        picture->status = last_status;
        picture->crtc_low = REG_READ(PCT_CGA_CRTC_LOW);
        picture->crtc_high = REG_READ(PCT_CGA_CRTC_HIGH);
        picture->geometry = REG_READ(PCT_CGA_GEOMETRY);
    }
    return pc_transporter_service_guest_running() ||
        ((picture->geometry & 0xFFU) != 0U && (picture->geometry & 0x7F00U) != 0U);
}

static void draw_pc_transporter_picture(uint16_t *fb,
                                        const pc_transporter_picture_t *picture)
{
    const uint32_t status = picture->status;
    const uint32_t low = picture->crtc_low;
    const uint32_t high = picture->crtc_high;
    const uint32_t geometry = picture->geometry;
    int width = COMP_SUBWIN_WIDTH;
    int height = COMP_SUBWIN_HEIGHT;

    if (width > (int)COMP_OUT_WIDTH) {
        width = (int)COMP_OUT_WIDTH;
    }
    if (height > (int)COMP_OUT_HEIGHT) {
        height = (int)COMP_OUT_HEIGHT;
    }
    if (width > (height * 4) / 3) {
        width = (height * 4) / 3;
    } else {
        height = (width * 3) / 4;
    }
    const int x = ((int)COMP_OUT_WIDTH - width) / 2;
    const int y = ((int)COMP_OUT_HEIGHT - height) / 2;
    const bool guest_running = pc_transporter_service_guest_running();
    const volatile uint8_t *captured = guest_running ?
        pc_transporter_cga_capture_claim(status, geometry, low) : NULL;
    const pc_transporter_video_state_t state = {
        .start_address = (uint16_t)(((low >> 16) & 0xFFU) << 8 | (low >> 24)),
        .cursor_address = (uint16_t)(((high & 0xFFU) << 8) | ((high >> 8) & 0xFFU)),
        .cursor_start = (uint8_t)low,
        .cursor_end = (uint8_t)(low >> 8),
        .mode = (uint8_t)status,
        .color = (uint8_t)(status >> 8),
        .horizontal_displayed = (uint8_t)geometry,
        .vertical_displayed = (uint8_t)(geometry >> 8),
        .maximum_scanline = (uint8_t)(geometry >> 16),
        .graphics_linear = captured != NULL,
    };
    const volatile uint8_t *vram = captured != NULL ? captured :
        (const volatile uint8_t *)(uintptr_t)(PCT_DDR_BASE + PCT_CGA_RAM_BASE);
    const volatile uint8_t *font =
        (const volatile uint8_t *)(uintptr_t)(PCT_DDR_BASE + PCT_CGA_FONT_OFFSET);
    const uint32_t cga_frame = (status & PCT_CGA_GRAPHICS) == 0U ?
        REG_READ(PCT_CGA_RASTER) >> 16 : 0U;

    pc_transporter_video_draw(fb + y * COMP_OUT_WIDTH + x, COMP_OUT_WIDTH,
                              (unsigned)width, (unsigned)height, &state,
                              vram, font, cga_frame,
                              guest_running ? pc_transporter_service_video_poll : NULL);
    if (captured != NULL) {
        pc_transporter_cga_capture_release();
    }
    s_picture_rect[s_writer_idx].x = x;
    s_picture_rect[s_writer_idx].y = y;
    s_picture_rect[s_writer_idx].width = width;
    s_picture_rect[s_writer_idx].height = height;
    s_picture_rect[s_writer_idx].valid = 1;
}

/* ---------- SuperSprite (TMS9918) overlay ---------- */

/* Render the software VDP and black-key it over the Apple subwindow: only
 * non-black VDP pixels are written, so the Apple video shows through where the
 * VDP is transparent/black (the SuperSprite's black-level overlay). The
 * 256x192 VDP image is nearest-neighbor scaled into the subwindow rect. */
static void draw_supersprite_overlay(uint16_t *fb)
{
    const ss_vdp_frame_t *f = supersprite_vdp_render();
    if (f == NULL || !f->active || f->pixels == NULL) {
        return;
    }

    const comp_viewport_t *view =
        g_compositor_last_apple_mode == APPLE_FB_DISPLAY_MODE_GS ?
        &comp_shr_viewport : &comp_legacy_viewport;
    for (int sy = 0; sy < SS_VDP_HEIGHT; ++sy) {
        const int oy0 = view->y + (sy * view->height) / SS_VDP_HEIGHT;
        const int oy1 = view->y + ((sy + 1) * view->height) / SS_VDP_HEIGHT;
        const uint32_t *srow = f->pixels + sy * SS_VDP_WIDTH;
        for (int sx = 0; sx < SS_VDP_WIDTH; ++sx) {
            const uint32_t p = srow[sx];
            if ((p & 0x00FFFFFFu) == 0u) {
                continue;  /* black => transparent, keep Apple pixel */
            }
            const uint16_t p565 = fb16_from_bgra32(p);
            const uint64_t tile = s_dots ? video_dot_mask_tile(s_dots, p565) : 0;
            const int ox0 = view->x + (sx * view->width) / SS_VDP_WIDTH;
            const int ox1 = view->x + ((sx + 1) * view->width) / SS_VDP_WIDTH;
            for (int oy = oy0; oy < oy1; ++oy) {
                uint16_t *drow = fb + oy * FB16_WIDTH;
                for (int ox = ox0; ox < ox1; ++ox) {
                    drow[ox] = s_dots ? video_dot_mask_sample(tile, ox - view->x, oy - view->y) : p565;
                }
            }
        }
    }
}

/* ---------- Public API ---------- */

void compositor_set_video_pixel_mask(uint8_t mode)
{
    s_video_pixel_mask = appletini_video_pixel_mask_clamp(mode);
    s_force_full_refresh = 1U;
}

void compositor_set_video_tone(video_tone_t tone)
{
    if (!video_tone_active(tone)) tone = (video_tone_t){0};
    if (memcmp(&tone, &s_video_tone, sizeof(tone)) == 0) return;
    s_video_tone = tone;
    if (tone.gamma) video_tone_build(&s_tone_lut, tone);
    s_force_full_refresh = 1U;
}

uint8_t compositor_video_pixel_mask(void)
{
    return s_video_pixel_mask;
}

uint8_t compositor_frame_pixel_mask(uint8_t slot, video_pixel_mask_frame_t *frame)
{
    if (slot >= COMP_OUT_SLOT_COUNT || frame == NULL) return 0U;
    *frame = s_pixel_mask[slot];
    return 1U;
}

uint8_t compositor_frame_output_size(uint8_t slot, int *width, int *height)
{
    if (s_paused || slot >= COMP_OUT_SLOT_COUNT || width == NULL || height == NULL ||
        s_picture_rect[slot].output_width <= 0 || s_picture_rect[slot].output_height <= 0)
        return 0U;
    *width = s_picture_rect[slot].output_width;
    *height = s_picture_rect[slot].output_height;
    return 1U;
}

uint8_t compositor_capture_output_frame(compositor_output_frame_t *frame)
{
    uint8_t slot = 0xFFU;
    int width, height;
    if (frame == NULL) return 0U;
    memset(frame, 0, sizeof(*frame));
    frame->slot = 0xFFU;
    const uint16_t *pixels = compositor_latched_framebuffer(&slot);
    if (pixels == NULL ||
        !compositor_frame_output_size(slot, &width, &height) ||
        width > (int)COMP_OUT_MAX_WIDTH || height > (int)COMP_OUT_MAX_HEIGHT)
        return 0U;
    frame->pixels = pixels;
    frame->width = width;
    frame->height = height;
    frame->slot = slot;
    frame->mode = s_picture_rect[slot].output_mode;
    (void)compositor_frame_pixel_mask(slot, &frame->pixel_mask);
    return 1U;
}

void compositor_pixel_mask_exclude(int x, int y, int width, int height)
{
    if (!s_pixel_mask_collecting || s_writer_idx >= COMP_OUT_SLOT_COUNT) return;
    video_pixel_mask_frame_t *frame = &s_pixel_mask[s_writer_idx];
    if ((!frame->mode && !frame->tone.gamma) || width <= 0 || height <= 0) return;
    video_pixel_mask_rect_t clipped;
    if (!video_pixel_mask_clip_rect(&clipped, x, y, width, height,
                                    COMP_OUT_WIDTH, COMP_OUT_HEIGHT)) return;
    if (frame->exclusion_count == VIDEO_PIXEL_MASK_EXCLUSIONS) {
        /* A future UI widget must never silently receive a picture effect. */
        frame->mode = APPLETINI_VIDEO_PIXEL_MASK_OFF;
        frame->tone = (video_tone_t){0};
        return;
    }
    frame->excluded[frame->exclusion_count++] = clipped;
}

static uint32_t pixel_mask_bounds(uint16_t low, uint16_t high)
{
    return (uint32_t)low | ((uint32_t)high << 16);
}

static void pixel_mask_stage(uint8_t slot)
{
    const video_pixel_mask_frame_t *frame = &s_pixel_mask[slot];
    if (!s_pixel_mask_supported || (s_pixel_mask_upload_valid[slot] &&
        memcmp(frame, &s_pixel_mask_uploaded[slot], sizeof(*frame)) == 0)) return;

    /* Only the free output slot is changed. Its bank stays immutable while
     * pending or scanning; the PL matches this tag to its latched FB base. */
    uint32_t control = frame->mode | ((uint32_t)frame->exclusion_count << 4) |
        ((uint32_t)frame->phase_x << 12) | ((uint32_t)frame->phase_y << 16);
    if (frame->tone.gamma) {
        /* A moved overlay only changes rectangles. Leave its LUT alone. */
        if (!s_pixel_mask_upload_valid[slot] ||
            memcmp(&frame->tone, &s_pixel_mask_uploaded[slot].tone, sizeof(frame->tone))) {
            for (unsigned i = 0; i < 64; ++i)
                REG_WRITE(FB_TONE_REG, ((uint32_t)slot << 22) | (i << 16) | s_tone_lut.rgb[i]);
        }
        control |= (1U << 8) | ((uint32_t)slot << 9);
    }
    REG_WRITE(FB_MASK_BANK_REG(slot, 1), control);
    REG_WRITE(FB_MASK_BANK_REG(slot, 2), pixel_mask_bounds(frame->viewport.x0, frame->viewport.x1));
    REG_WRITE(FB_MASK_BANK_REG(slot, 3), pixel_mask_bounds(frame->viewport.y0, frame->viewport.y1));
    for (unsigned i = 0; i < VIDEO_PIXEL_MASK_EXCLUSIONS; ++i) {
        const video_pixel_mask_rect_t *r = &frame->excluded[i];
        REG_WRITE(FB_MASK_BANK_REG(slot, 4 + 2 * i), pixel_mask_bounds(r->x0, r->x1));
        REG_WRITE(FB_MASK_BANK_REG(slot, 5 + 2 * i), pixel_mask_bounds(r->y0, r->y1));
    }
    REG_WRITE(FB_MASK_BANK_REG(slot, 0), comp_out_slot_addr[slot]);
    s_pixel_mask_uploaded[slot] = *frame;
    s_pixel_mask_upload_valid[slot] = 1U;
}

void compositor_set_output_mode(uint8_t mode)
{
    mode = display_mode_clamp(mode);
    const display_mode_t *output = display_mode_get(mode);
    (void)comp_layout_set_output_size(output->width, output->height);
    (void)fb16_set_size(output->width, output->height);
    s_output_mode = mode;
    effect_clear_history();
    s_writer_idx = 0xFFU;
    memset(s_picture_rect, 0, sizeof(s_picture_rect));
    memset(s_pixel_mask, 0, sizeof(s_pixel_mask));
    memset(s_pixel_mask_upload_valid, 0, sizeof(s_pixel_mask_upload_valid));
    s_published_idx = comp_out_addr_to_slot(REG_READ(FB_BASE_ADDR_REG));
    s_published_counter = REG_READ(FB_STATUS_REG);
    s_composited_apple_seq = 0U;
    s_force_full_refresh = 1U;
}

uint8_t compositor_output_mode(void)
{
    return s_output_mode;
}

void compositor_set_size_multiplier(uint8_t multiplier)
{
    multiplier = display_size_multiplier_clamp(multiplier);
    if (multiplier == comp_layout_size_multiplier()) {
        return;
    }
    comp_layout_set_size_multiplier(multiplier);
    effect_clear_history();
    s_force_full_refresh = 1U;
}

uint8_t compositor_size_multiplier(void)
{
    return comp_layout_size_multiplier();
}

void compositor_init(compositor_ui_draw_fn draw_fn)
{
    linear_text_overlay_init();
    s_pc_transporter_picture_active = 0;
    s_pixel_mask_supported = REG_READ(FB_MASK_CAPABILITY_REG) == FB_MASK_CAPABILITY;
    s_tone_supported = s_pixel_mask_supported && REG_READ(FB_TONE_REG) == FB_TONE_CAPABILITY;
    s_pixel_mask_collecting = 0U;
    memset(s_pixel_mask, 0, sizeof(s_pixel_mask));
    memset(s_pixel_mask_upload_valid, 0, sizeof(s_pixel_mask_upload_valid));
    for (uint8_t slot = 0; slot < COMP_OUT_SLOT_COUNT; ++slot) pixel_mask_stage(slot);
    /* USB/SD DMA and full-menu repaints share DDR bandwidth with HP0 scanout.
     * The full-screen UI throttle limits repaint bursts to 30 Hz. */

    /* Mark the full capacity of every output slot non-cacheable so a
     * later mode change needs no MMU update. HP0 sees PS writes at once. */
    for (uint32_t i = 0u; i < COMP_OUT_SLOT_COUNT; ++i) {
        fb_mark_noncached(comp_out_slot_addr[i], COMP_OUT_MAX_BYTES);
        memset((void *)(uintptr_t)comp_out_slot_addr[i], 0, COMP_OUT_MAX_BYTES);
    }

    /* CPU1 copies finished pixels from its own cached memory into these
     * slots. Both cores access the shared copies uncached. */
    for (uint32_t i = 0u; i < COMP_APPLE_SLOT_COUNT; ++i) {
        fb_mark_noncached(comp_apple_slot_addr[i], COMP_APPLE_BYTES);
    }

    __asm__ volatile ("dsb sy");

    s_ui_draw   = draw_fn;
    s_ui_state  = NULL;
    s_ui_config = NULL;

    /* Round-trip the FB control registers to sanity-check the AXI
     * register decode is wired correctly. If the bitstream is stale
     * or the register offsets are wrong, the read-back doesn't
     * match the write and the boot UART log makes that visible
     * before we spend cycles staring at a garbled screen.
     *
     * Use a benign magic value (0x3E000000 = comp_out_slot_addr[0])
     * so even if the read-back fails or fb_reader latches this
     * value before compositor_tick() fires, scanout points at our
     * own slot 0 (which we just memset to zero -> visible black,
     * not random PS RAM). */
    {
        uint32_t magic = comp_out_slot_addr[0];
        REG_WRITE(FB_BASE_ADDR_REG, magic);
        uint32_t back = REG_READ(FB_BASE_ADDR_REG);
        char line[96];
        snprintf(line, sizeof(line),
                 "compositor: FB_BASE_ADDR_REG round-trip: wrote 0x%08lX, "
                 "read 0x%08lX %s\r\n",
                 (unsigned long)magic, (unsigned long)back,
                 (back == magic) ? "[OK]" : "[FAIL: stale PL?]");
        uart_puts(UART0_BASE, line);

    }

    /* The diagnostic round-trip above already published slot 0
     * (FB_BASE_ADDR_REG = comp_out_slot_addr[0]). Treat that as the
     * compositor's first publish so compositor_tick() avoids drawing
     * into slot 0 while PL might be scanning it. The counter check
     * gates the next compose on FB_STATUS_REG advancing -- the first
     * tick will wait until PL latches the init-time publish, then
     * pick a different slot to draw into. */
    memset(s_picture_rect, 0, sizeof(s_picture_rect));
    s_writer_idx        = 0u;
    s_published_idx     = 0u;
    s_composited_apple_seq = 0u;
    s_published_counter = REG_READ(FB_STATUS_REG);

    g_compositor_frames_published   = 0u;
    g_compositor_frames_skipped     = 0u;
    g_compositor_apple_frames_drawn = 0u;
    g_compositor_last_apple_slot    = 0xFFu;
    g_compositor_last_apple_mode    = APPLE_FB_DISPLAY_MODE_LEGACY;
    g_compositor_last_ui_us         = 0u;
    g_compositor_last_apple_us      = 0u;
    g_compositor_last_sync_us       = 0u;
    g_compositor_last_total_us      = 0u;
    g_compositor_last_apple_drawn   = 0u;
    g_compositor_last_suppress_apple = 0u;

    uart_puts(UART0_BASE,
        "compositor_init: 3-slot output FB ring at 0x3E000000/0x3E400000/"
        "0x3E800000, 1920x1080 RGB565\r\n");

    /* Report which Apple-subwindow blit path the frontend was compiled
     * with. fb16.c shares these flags, so this is a faithful proxy for
     * whether its NEON burst-read path is active. If this says "scalar"
     * but you expected NEON, the -mfpu=neon flag didn't reach the build. */
#if defined(__ARM_NEON)
    uart_puts(UART0_BASE, "compositor: Apple blit = NEON (vld1q/vzipq burst reads)\r\n");
#else
    uart_puts(UART0_BASE, "compositor: Apple blit = scalar (no __ARM_NEON; build -mfpu=neon)\r\n");
#endif
}

void compositor_set_draw_context(const void *ui_state, const void *config_menu)
{
    s_ui_state  = ui_state;
    s_ui_config = config_menu;
}

void compositor_set_scanlines(uint8_t mode)
{
    s_scanlines_mode = appletini_scanlines_clamp(mode);
}

void compositor_set_video_ghosting(uint8_t strength)
{
    strength = appletini_video_ghosting_clamp(strength);
    if (s_video_ghosting_strength != strength) {
        s_video_ghosting_strength = strength;
        effect_clear_history();
    }
    s_force_full_refresh = 1u;
}

uint8_t compositor_video_ghosting(void)
{
    return s_video_ghosting_strength;
}

void compositor_set_video_blur(uint8_t strength)
{
    strength = appletini_video_blur_clamp(strength);
    s_video_blur_strength = strength;
    /* Display-only: no history reset needed, but the subwindow must be
     * recomposited so a strength change lands without waiting for the
     * next fresh Apple frame. */
    s_force_full_refresh = 1u;
}

uint8_t compositor_video_blur(void)
{
    return s_video_blur_strength;
}

void compositor_set_video_glow(uint8_t strength)
{
    strength = appletini_video_glow_clamp(strength);
    s_video_glow_strength = strength;
    /* Display-only, like blur: recomposite so the change lands without
     * waiting for the next fresh Apple frame. */
    s_force_full_refresh = 1u;
}

uint8_t compositor_video_glow(void)
{
    return s_video_glow_strength;
}

void compositor_set_video_dot_bleed(uint8_t level)
{
    level = appletini_video_dot_bleed_clamp(level);
    s_video_dot_bleed = level;
    /* Display-only, like blur. The mono span is claimed again on the
     * next composite, so force one instead of waiting for a new frame. */
    s_force_full_refresh = 1u;
}
uint8_t compositor_video_dot_bleed(void)
{
    return s_video_dot_bleed;
}

void compositor_set_format_badge(uint8_t enabled)
{
    s_format_badge_enabled = (enabled != 0u) ? 1u : 0u;
    s_force_full_refresh = 1u;
}

uint8_t compositor_format_badge(void)
{
    return s_format_badge_enabled;
}

void compositor_set_border(uint8_t enabled, uint8_t flood)
{
    enabled = (enabled != 0u) ? 1u : 0u;
    flood = (flood != 0u) ? 1u : 0u;
    if (s_border_enabled != enabled || s_border_flood != flood) {
        s_border_enabled = enabled;
        s_border_flood = flood;
        effect_clear_history();
        s_force_full_refresh = 1u;
    }
}

void compositor_set_paused(uint8_t paused)
{
    const uint8_t next = (paused != 0U) ? 1U : 0U;

    if (s_paused == next) {
        return;
    }

    s_paused = next;
    if (s_paused == 0U) {
        s_force_full_refresh = 1u;
    }
}

const uint16_t *compositor_latched_framebuffer(uint8_t *slot_out)
{
    uint8_t slot = fb_last_latched_slot();

    if (slot >= COMP_OUT_SLOT_COUNT) {
        if (s_published_idx < COMP_OUT_SLOT_COUNT) {
            slot = s_published_idx;
        } else if (s_writer_idx < COMP_OUT_SLOT_COUNT) {
            slot = s_writer_idx;
        } else {
            return NULL;
        }
    }

    if (slot_out != NULL) {
        *slot_out = slot;
    }
    return (const uint16_t *)(uintptr_t)comp_out_slot_addr[slot];
}

void compositor_request_full_refresh(void)
{
    s_force_full_refresh = 1u;
}

uint8_t compositor_full_refresh_active(void)
{
    return (s_force_full_refresh != 0u) ? 1u : 0u;
}

void compositor_set_uncapped(uint8_t uncapped)
{
    s_uncapped = (uncapped != 0U) ? 1U : 0U;
}

uint8_t compositor_uncapped(void)
{
    return s_uncapped;
}

int compositor_tick(void)
{
    if (s_paused != 0u) {
        return 0;
    }

    /* UI-only updates wait for FB_STATUS_REG to confirm the prior publish.
     * A fresh Apple frame may supersede a not-yet-latched output frame, which
     * preserves slot ownership while giving it a chance to catch the next
     * vblank. */
    const uint32_t now = REG_READ(FB_STATUS_REG);
    const int prior_publish_latched =
        (s_published_idx == 0xFFu) ||
        ((int32_t)(now - s_published_counter) > 0);
    const uint8_t overlay_poll = linear_text_overlay_poll_frame_latch(
        prior_publish_latched != 0 ? 1U : 0U);
    const int overlay_refresh =
        (overlay_poll & LTO_POLL_REFRESH) != 0U;
    const int overlay_wait_latch =
        (overlay_poll & LTO_POLL_WAIT_LATCH) != 0U;
    const uint32_t apple_seq = apple_fb_reader_publish_seq();
    const int fresh_apple_frame =
        (apple_seq != 0u) && (apple_seq != s_composited_apple_seq);
    const int force_full_refresh =
        (s_force_full_refresh != 0u) || (overlay_refresh != 0);

    if (s_published_idx != 0xFFu && !prior_publish_latched) {
        /* Once an overlay change has been drawn, keep that exact publish
         * queued until scanout latches it. Fresh Apple frames must not move
         * the counter target forward forever. */
        if (overlay_wait_latch) {
            return 0;
        }
        if (s_uncapped == 0u && !fresh_apple_frame && !force_full_refresh) {
            return 0;
        }
    }

    /* Full-screen-UI throttle: when the previous composite suppressed
     * the Apple subwindow (config menu / boot menu owns
     * the screen), halve the repaint rate to ~30 Hz. These modes fully
     * repaint every composite (~10 MB/frame of uncached writes), and
     * that traffic stacked on USB0 mass-storage DMA is what pushed DDR
     * arbitration into scanout underruns (blue flashes in the menu).
     * A settings menu doesn't need 60 Hz; input latency worst-case is
     * one throttle period. Full refreshes and uncapped measurement
     * bypass the throttle. */
    if (g_compositor_last_suppress_apple != 0u &&
        s_uncapped == 0u && !force_full_refresh) {
        static XTime s_last_fullscreen_ui_compose;
        XTime tnow;

        XTime_GetTime(&tnow);
        if (s_last_fullscreen_ui_compose != 0U &&
            (tnow - s_last_fullscreen_ui_compose) <
                ((XTime)COUNTS_PER_SECOND / 30U)) {
            return 0;
        }
        s_last_fullscreen_ui_compose = tnow;
    }

    XTime total_start = 0U;
    XTime ui_start = 0U;
    XTime ui_base_end = 0U;
    XTime ui_overlay_start = 0U;
    XTime ui_end = 0U;
    XTime apple_start = 0U;
    XTime apple_end = 0U;
    XTime sync_start = 0U;
    XTime sync_end = 0U;
    XTime total_end = 0U;
    XTime_GetTime(&total_start);

    /* Pick a slot that is neither published-but-unlatched nor
     * currently scanning. */
    uint8_t latched = fb_last_latched_slot();    /* 0xFF if unrecognized */
    s_writer_idx = pick_safe_slot(latched, s_published_idx);

    memset(&s_pixel_mask[s_writer_idx], 0, sizeof(s_pixel_mask[s_writer_idx]));
    /* The FPGA only takes modes 0..3. Dot Mask lives in the Apple blit. */
    if (s_pixel_mask_supported && s_video_pixel_mask != APPLETINI_VIDEO_PIXEL_MASK_DOT)
        s_pixel_mask[s_writer_idx].mode = s_video_pixel_mask;
    if (s_tone_supported) s_pixel_mask[s_writer_idx].tone = s_video_tone;
    s_pixel_mask_collecting = 1U;

    uint16_t *fb =
        (uint16_t *)(uintptr_t)comp_out_slot_addr[s_writer_idx];

    /* Claim once before restoring the background. CPU1 may publish a new
     * mode during that restore; keep this frame's mode and pixels paired. */
    const uint8_t apple_slot = apple_fb_reader_claim();

    /* Apple and CGA cover different pixels. Invalidate all output slots
     * before the base pass so each restores its background on next use. */
    pc_transporter_picture_t pc_transporter_picture;
    const int pc_transporter_picture_active =
        read_pc_transporter_picture(&pc_transporter_picture);
    if (pc_transporter_picture_active != s_pc_transporter_picture_active) {
        s_pc_transporter_picture_active = pc_transporter_picture_active;
        compositor_request_full_refresh();
    }

    /* Paint the static background first. The base callback returns non-zero
     * when the boot/config menu owns the whole screen and the Apple subwindow
     * must be suppressed. */
    int suppress_apple = 0;
    int apple_drawn = 0;
    XTime_GetTime(&ui_start);
    if (s_ui_draw != NULL) {
        suppress_apple = s_ui_draw(fb,
                                   s_ui_state,
                                   s_ui_config,
                                   COMPOSITOR_UI_PHASE_BASE);
    } else {
        fb16_clear(fb, FB16_COLOR_BLACK);
    }
    XTime_GetTime(&ui_base_end);
    s_picture_rect[s_writer_idx].valid = 0;
    if (suppress_apple) {
        s_composited_apple_seq = apple_seq;
        /* The boot and config screens own the picture, but frame-edge
         * commands must still complete while they are open. */
        linear_text_overlay_draw(NULL,
            g_compositor_last_apple_mode == APPLE_FB_DISPLAY_MODE_SHR, NULL);
    } else {
        XTime_GetTime(&apple_start);
        if (pc_transporter_picture_active) {
            draw_pc_transporter_picture(fb, &pc_transporter_picture);
            s_composited_apple_seq = apple_seq;
            linear_text_overlay_draw(NULL,
                g_compositor_last_apple_mode == APPLE_FB_DISPLAY_MODE_SHR, NULL);
        } else {
            apple_drawn = draw_apple_subwindow(fb, apple_slot);
            draw_supersprite_overlay(fb);
            linear_text_overlay_draw(
                g_compositor_last_apple_mode == APPLE_FB_DISPLAY_MODE_GS ? NULL : fb,
                g_compositor_last_apple_mode == APPLE_FB_DISPLAY_MODE_SHR, s_dots);
        }
        XTime_GetTime(&apple_end);
    }

    /* Foreground UI is always last so status text, the disk-access view, and
     * menus cannot be covered by the Apple border or its outer flood. */
    XTime_GetTime(&ui_overlay_start);
    if (s_ui_draw != NULL) {
        (void)s_ui_draw(fb,
                        s_ui_state,
                        s_ui_config,
                        COMPOSITOR_UI_PHASE_OVERLAY);
    }
    XTime_GetTime(&ui_end);
    if (apple_drawn) {
        const comp_viewport_t view = apple_picture_viewport(g_compositor_last_apple_mode);
        s_picture_rect[s_writer_idx].x = s_border_enabled ? view.border_x : view.x;
        s_picture_rect[s_writer_idx].y = s_border_enabled ? view.border_y : view.y;
        s_picture_rect[s_writer_idx].width = s_border_enabled ? view.border_width : view.width;
        s_picture_rect[s_writer_idx].height = s_border_enabled ? view.border_height : view.height;
        s_picture_rect[s_writer_idx].valid = 1;
        video_pixel_mask_frame_t *mask = &s_pixel_mask[s_writer_idx];
        /* The software tiles already include tone. Neither the FPGA nor
         * full output PNGs should process them a second time. */
        if (s_dots) mask->tone = (video_tone_t){0};
        (void)video_pixel_mask_clip_rect(&mask->viewport,
            s_picture_rect[s_writer_idx].x, s_picture_rect[s_writer_idx].y,
            s_picture_rect[s_writer_idx].width, s_picture_rect[s_writer_idx].height,
            COMP_OUT_WIDTH, COMP_OUT_HEIGHT);
        mask->phase_x = mask->phase_y = 0;
        if (s_border_enabled && s_border_flood) {
            /* Extend the clipped border's mask backwards to screen zero.
             * RGB and grid repeat every three dots, shadow rows every two. */
            mask->phase_x = (3u - mask->viewport.x0 % 3u) % 3u;
            mask->phase_y = (6u - mask->viewport.y0 % 6u) % 6u;
            mask->viewport = (video_pixel_mask_rect_t){
                0, COMP_OUT_WIDTH, 0, COMP_OUT_HEIGHT
            };
        }
        g_compositor_apple_frames_drawn++;
        s_composited_apple_seq = apple_seq;
    } else {
        s_pixel_mask[s_writer_idx].mode = APPLETINI_VIDEO_PIXEL_MASK_OFF;
        s_pixel_mask[s_writer_idx].tone = (video_tone_t){0};
    }
    s_pixel_mask_collecting = 0U;
    s_picture_rect[s_writer_idx].output_width = COMP_OUT_WIDTH;
    s_picture_rect[s_writer_idx].output_height = COMP_OUT_HEIGHT;
    s_picture_rect[s_writer_idx].output_mode = s_output_mode;

    /* Slots are non-cached; no flush needed. dsb makes sure all writes
     * retire in DDR before we tell the PL where to look. */
    XTime_GetTime(&sync_start);
    pixel_mask_stage(s_writer_idx);
    __asm__ volatile ("dsb sy");

    REG_WRITE(FB_BASE_ADDR_REG, comp_out_slot_addr[s_writer_idx]);
    XTime_GetTime(&sync_end);

    /* Counter we expect to see (or exceed) before the next publish:
     * the value we just observed plus one. We read FB_STATUS_REG
     * AFTER the base-addr write so any vblank that fires concurrently
     * with our write will already be reflected in the counter. */
    s_published_counter = REG_READ(FB_STATUS_REG);
    s_published_idx     = s_writer_idx;
    s_force_full_refresh = 0u;
    g_compositor_frames_published++;
    XTime_GetTime(&total_end);

    g_compositor_last_ui_us = ticks_to_us(
        (ui_base_end - ui_start) + (ui_end - ui_overlay_start));
    g_compositor_last_apple_us = ticks_to_us(apple_end - apple_start);
    g_compositor_last_sync_us = ticks_to_us(sync_end - sync_start);
    g_compositor_last_total_us = ticks_to_us(total_end - total_start);
    g_compositor_last_apple_drawn = (uint32_t)((apple_drawn != 0) ? 1U : 0U);
    g_compositor_last_suppress_apple =
        (uint32_t)((suppress_apple != 0) ? 1U : 0U);
    return 1;
}
