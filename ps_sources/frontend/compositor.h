/*
 * compositor.h -- PS-driven compositor that produces RGB565
 * output frames for fb_reader.
 *
 * Each output frame is composited back-to-front as:
 *   - The static UI background / bezel.
 *   - The Apple subwindow (including its optional border), scaled from the
 *     latest published Apple FB slot.
 *   - Foreground UI such as the debug HUD, activity badges, status text, or
 *     the full-screen boot/config menu.
 *
 * Triple buffer: 3 slots in DDR (comp_out_slot_addr[]). The compositor
 * picks a slot that is neither currently scanning out (per
 * FB_LAST_LATCHED_REG) nor already pending for scanout, composites into
 * it, and writes FB_BASE_ADDR_REG to publish. The PL latches the latest
 * base at vblank-start, so a newer publish may supersede an older pending
 * frame before it is ever scanned out.
 *
 * Pacing: compositor_tick() is non-blocking. It normally redraws after
 * vblank for UI refresh, but it can also publish immediately when the
 * Apple renderer has produced a fresher frame, reducing one full-frame
 * worth of output latency.
 */

#ifndef COMPOSITOR_H
#define COMPOSITOR_H

#include <stdint.h>
#include "video_pixel_mask.h"

typedef enum {
    COMPOSITOR_UI_PHASE_BASE = 0,
    COMPOSITOR_UI_PHASE_OVERLAY = 1
} compositor_ui_phase_t;

/* UI draw callback. Implemented in main.c (ui_compose_frame). The
 * compositor hands the chosen output slot to this callback twice per
 * frame: BASE before the Apple blit, then OVERLAY after it. This keeps the
 * Apple border directly above the bezel while all status overlays remain
 * visible above the border. Forward-declared as opaque pointers because
 * compositor.c doesn't know about ui_state_t / config_menu_t internals.
 *
 * The compositor claims the Apple frame before BASE; callbacks may read
 * apple_fb_reader_display_mode() to restore that frame's background.
 * During BASE, a non-zero return tells the compositor to suppress the Apple
 * subwindow for this frame. The return value from OVERLAY is ignored. */
typedef int (*compositor_ui_draw_fn)(uint16_t *fb,
                                     const void *ui_state,
                                     const void *config_menu,
                                     compositor_ui_phase_t phase);

/* One-time setup. Marks the output slots non-cacheable and primes the
 * publish-counter handshake. Must be called after the AXI register
 * region has been marked DEVICE_MEMORY and after
 * apple_cycle_renderer_init() (so the Apple FB ring is initialized). */
void compositor_init(compositor_ui_draw_fn draw_fn);

/* Apply drawing geometry after the driver switches PL scanout. The caller
 * must pause publication during the switch. This resets the publish pacing
 * from the current PL registers and forces all output slots to repaint. */
void compositor_set_output_mode(uint8_t mode);
uint8_t compositor_output_mode(void);

/* Apple picture size: 0 = Max, 1 = 1x, 2 = 2x. Each picture format
 * clamps the preference to what fits. Only drawing geometry changes;
 * the output resolution stays fixed. Retained across output mode changes. */
void compositor_set_size_multiplier(uint8_t multiplier);
uint8_t compositor_size_multiplier(void);

/* Bind the user-state pointers the draw callback receives. Called once
 * after compositor_init() before the main loop starts. */
void compositor_set_draw_context(const void *ui_state,
                                 const void *config_menu);

/* Apple subwindow scanline strength: APPLETINI_SCANLINES_* values. */
void compositor_set_scanlines(uint8_t mode);

/* Completed output-slot crop, including an enabled border, excluding flood.
 * Invalid for uncomposed slots or frames whose menu suppresses Apple video. */
uint8_t compositor_frame_picture_rect(uint8_t slot, int *x, int *y, int *width, int *height);
/* Completed slot stride and height. Invalid while output switching pauses
 * composition, or until a slot is composed after a resolution change. */
uint8_t compositor_frame_output_size(uint8_t slot, int *width, int *height);

typedef struct {
    const uint16_t *pixels;
    int width, height;
    uint8_t slot, mode;
    video_pixel_mask_frame_t pixel_mask;
} compositor_output_frame_t;

/* Pair one completed slot with its geometry and final scanout mask. CPU0
 * callers must copy the pixels before yielding to another compositor tick.
 * Metadata is copied by value and remains valid after settings change.
 * The pixels already contain scanlines, ghosting, blur, glow and dot bleed;
 * replay only pixel_mask when exporting the final displayed output. */
uint8_t compositor_capture_output_frame(compositor_output_frame_t *frame);

/* FPGA output-pixel grille. Per-slot metadata also drives screenshot masks.
 * UI painters register opaque overlay bounds while composing that slot. */
void compositor_set_video_pixel_mask(uint8_t mode);
void compositor_set_video_tone(video_tone_t tone);
uint8_t compositor_video_pixel_mask(void);
uint8_t compositor_frame_pixel_mask(uint8_t slot, video_pixel_mask_frame_t *frame);
void compositor_pixel_mask_exclude(int x, int y, int width, int height);

/* Apple subwindow phosphor ghosting strength. */
void compositor_set_video_ghosting(uint8_t strength);
uint8_t compositor_video_ghosting(void);

/* Apple subwindow phosphor blur (spatial softening) strength. Display-only:
 * it shapes what is emitted to the framebuffer and never feeds back into the
 * ghosting history, so persistence and blur compose independently. */
void compositor_set_video_blur(uint8_t strength);
uint8_t compositor_video_blur(void);

/* Apple subwindow phosphor glow (additive halo) strength. Independent of
 * blur, SDD-style: a scaled tent-filtered copy is saturating-added on top
 * of the (sharp or blurred) base, so brights bleed light without softening
 * the underlying image. Display-only like blur. */
void compositor_set_video_glow(uint8_t strength);
uint8_t compositor_video_glow(void);

/* Apple subwindow dot bleed: CRT-spot shaping of complete monochrome
 * frames during the 2x row expansion (APPLETINI_VIDEO_DOT_BLEED_*).
 * Display-only like blur; Off keeps the plain RGB expansion. */
void compositor_set_video_dot_bleed(uint8_t level);
uint8_t compositor_video_dot_bleed(void);

/* Corner overlay naming the current Apple video format (HGR, DHGR,
 * SHR4, 3200, ...). Derived per frame from the PL soft-switch state
 * and the aux shadow's in-band SDD bytes. */
void compositor_set_format_badge(uint8_t enabled);
uint8_t compositor_format_badge(void);

/* IIgs-style border ring and optional outer flood. */
void compositor_set_border(uint8_t enabled, uint8_t flood);

/* Temporarily stop publishing new output frames. The currently latched
 * scanout slot remains on screen, which lets slow operations read from it
 * without the compositor racing ahead. */
void compositor_set_paused(uint8_t paused);

/* Return the current-size RGB565 output slot currently latched by the PL.
 * If the PL has not reported a recognizable slot yet, this falls back to
 * the last slot published by the compositor. */
const uint16_t *compositor_latched_framebuffer(uint8_t *slot_out);

/* Force the next compositor_tick() to redraw and publish a frame even if
 * neither vblank pacing nor a fresh Apple frame would otherwise do it. */
void compositor_request_full_refresh(void);

/* Debug/measurement toggle. When enabled, compositor_tick() composites and
 * publishes on every call, bypassing the vblank + fresh-Apple-frame pacing.
 * This exposes the raw composite-and-publish ceiling (read it off the
 * "FPS comp" HUD line) independent of the 50/60 Hz vblank+renderer cap --
 * e.g. a PAL machine pins both the renderer and HDMI vblank to 50 Hz.
 * Default off; leave off for normal use (uncapped publishing produces
 * frames the PL never scans out and can tear). */
void compositor_set_uncapped(uint8_t uncapped);
uint8_t compositor_uncapped(void);

/* Nonzero while the current composite is a forced full refresh. UI draw
 * callbacks use this to drop cached static state (per-slot backgrounds)
 * so a full refresh really repaints everything -- otherwise a slot whose
 * background content was ever damaged keeps its stale pixels forever
 * (generation matches, so it is never repainted). */
uint8_t compositor_full_refresh_active(void);

/* Run zero or one composite-and-publish cycles. Non-blocking. Returns
 * non-zero when a frame was actually composited and published. */
int compositor_tick(void);

/* Diagnostic counters. */
extern volatile uint32_t g_compositor_frames_published;
extern volatile uint32_t g_compositor_frames_skipped;     /* PL not ready */
extern volatile uint32_t g_compositor_apple_frames_drawn; /* Apple subwin blits */
extern volatile uint32_t g_compositor_last_apple_slot;    /* 0..2 or 0xFF */
extern volatile uint32_t g_compositor_last_apple_mode;    /* APPLE_FB_DISPLAY_MODE_* */
extern volatile uint32_t g_compositor_last_ui_us;
extern volatile uint32_t g_compositor_last_apple_us;
extern volatile uint32_t g_compositor_last_sync_us;
extern volatile uint32_t g_compositor_last_total_us;
extern volatile uint32_t g_compositor_last_apple_drawn;
extern volatile uint32_t g_compositor_last_suppress_apple;

#endif /* COMPOSITOR_H */
