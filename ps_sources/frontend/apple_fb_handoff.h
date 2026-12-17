/*
 * apple_fb_handoff.h -- 3-slot async handoff between the Apple
 * cycle renderer and the compositor.
 *
 * The renderer (writer) and the compositor (reader) run at
 * independent rates: Apple frames are 50/60 Hz with jitter while DVI
 * scanout has its own cadence. The handoff lets each side run without
 * blocking:
 *
 *   - CPU1 publishes a writer-owned slot and monotonically advances
 *     a sequence number after pixel writes are visible.
 *   - CPU0 reserves and validates a fresh sequence when available,
 *     otherwise it keeps drawing the previously claimed slot.
 *   - CPU0 publishes reader_active so CPU1 can avoid the slot that
 *     the compositor is currently reading.
 *
 * The published slot word also carries APPLE_FB_DISPLAY_MODE_* and the
 * frame-end border color so the compositor chooses the Apple border-ring
 * path or VidHD SHR
 * 640x400 path from the same coherent read as the slot index.
 */

#ifndef APPLE_FB_HANDOFF_H
#define APPLE_FB_HANDOFF_H

#include <stdint.h>

#include "video_output.h"

#define APPLE_FB_NO_SLOT  0xFFu

#define APPLE_FB_DISPLAY_MODE_LEGACY 0U
#define APPLE_FB_DISPLAY_MODE_SHR    1U
/* Interlaced legacy weave: 384 rows (even from PAGE1, odd from PAGE2)
 * at the legacy row stride, starting at slot row 0, no border data.
 * The compositor blits it 2x2 into the same rect as legacy 2x4. */
#define APPLE_FB_DISPLAY_MODE_LEGACY_I 2U
#define APPLE_FB_DISPLAY_MODE_GS       3U

/* Frame format detail, published atomically with the slot and display mode.
 * CPU0 must not infer this from the renderer's cached main/AUX shadows: those
 * banks belong to CPU1 and are not cross-core coherent.
 *
 * Bits 3:0  base format
 * Bits 7:4  SHR4 selectors, or the active Video-7 legacy-mode tag
 * Bits 9:8  paged presentation (none/interlace/merged page flip)
 * Bit 10    whole legacy frame uses monochrome output
 * Bits 12:11 monochrome tint (APPLE_VIDEO_MONO_*) */
#define APPLE_FB_FORMAT_BASE_MASK          0x000FU
#define APPLE_FB_FORMAT_SELECTORS_SHIFT    4U
#define APPLE_FB_FORMAT_SELECTORS_MASK     0x00F0U
#define APPLE_FB_FORMAT_PAGE_SHIFT         8U
#define APPLE_FB_FORMAT_PAGE_MASK          0x0300U
#define APPLE_FB_FORMAT_MONO_ENABLE        0x0400U
#define APPLE_FB_FORMAT_MONO_COLOR_SHIFT   11U
#define APPLE_FB_FORMAT_MONO_COLOR_MASK    0x1800U
#define APPLE_FB_FORMAT_MONO_MASK          0x1C00U

#define APPLE_FB_FORMAT_UNKNOWN            0U
#define APPLE_FB_FORMAT_TEXT               1U
#define APPLE_FB_FORMAT_GR                 2U
#define APPLE_FB_FORMAT_DGR                3U
#define APPLE_FB_FORMAT_HGR                4U
#define APPLE_FB_FORMAT_DHGR               5U
#define APPLE_FB_FORMAT_SHR_320            6U
#define APPLE_FB_FORMAT_SHR_640            7U
#define APPLE_FB_FORMAT_SHR_MIXED          8U
#define APPLE_FB_FORMAT_SHR4_320           9U
#define APPLE_FB_FORMAT_SHR4_640          10U
#define APPLE_FB_FORMAT_SHR4_MIXED        11U
#define APPLE_FB_FORMAT_SHR3200_320       12U
#define APPLE_FB_FORMAT_SHR3200_640       13U
#define APPLE_FB_FORMAT_SHR3200_MIXED     14U
#define APPLE_FB_FORMAT_SHR_EXT_MIXED     15U

#define APPLE_FB_FORMAT_SELECTOR_STD       0x1U
#define APPLE_FB_FORMAT_SELECTOR_RGGB      0x2U
#define APPLE_FB_FORMAT_SELECTOR_PAL256    0x4U
#define APPLE_FB_FORMAT_SELECTOR_R4G4B4    0x8U

#define APPLE_FB_FORMAT_LEGACY_VIDEO7_NONE 0U
#define APPLE_FB_FORMAT_LEGACY_VIDEO7_MONO 1U
#define APPLE_FB_FORMAT_LEGACY_VIDEO7_MIX  2U

#define APPLE_FB_FORMAT_PAGE_NONE          0U
#define APPLE_FB_FORMAT_PAGE_INTERLACE     1U
#define APPLE_FB_FORMAT_PAGE_FLIP_MERGE    2U

#define APPLE_FB_FORMAT_DETAIL(base, selectors, page) \
    ((((uint32_t)(base)) & APPLE_FB_FORMAT_BASE_MASK) | \
     ((((uint32_t)(selectors)) << APPLE_FB_FORMAT_SELECTORS_SHIFT) & \
       APPLE_FB_FORMAT_SELECTORS_MASK) | \
     ((((uint32_t)(page)) << APPLE_FB_FORMAT_PAGE_SHIFT) & \
       APPLE_FB_FORMAT_PAGE_MASK))

/* Writer-side: returns the slot the renderer should paint into. */
uint8_t apple_fb_writer_slot(void);

/* Writer-side: publish the just-painted writer slot. Caller is
 * responsible for any dcache flush of the slot's contents BEFORE
 * calling -- this routine just performs the atomic ownership swap
 * and a release-store ordering barrier. */
void apple_fb_writer_publish(void);
void apple_fb_writer_publish_mode(uint32_t display_mode);
void apple_fb_writer_publish_frame(uint32_t display_mode, uint8_t border_color);
void apple_fb_writer_publish_frame_detail(uint32_t display_mode,
                                          uint32_t format_detail,
                                          uint8_t border_color);

/* Reader-side: claim the freshest frame the writer has published,
 * if any. Returns the slot index to read (0..2). If the writer has
 * not yet published a first frame, returns APPLE_FB_NO_SLOT and the
 * caller should skip the Apple subwindow blit.
 *
 * If no new frame is available since the last call, returns the
 * same slot the previous call returned (i.e. the reader keeps its
 * current frame). */
uint8_t apple_fb_reader_claim(void);
/* Sequence of the protected slot. An override has no immutable slot. */
uint32_t apple_fb_reader_claimed_seq(void);
uint32_t apple_fb_reader_display_mode(void);
uint8_t apple_fb_reader_border_color(void);
uint32_t apple_fb_reader_format_detail(void);
uint32_t apple_fb_reader_publish_seq(void);
uint32_t apple_fb_reader_published_display_mode(void);
uint32_t apple_fb_reader_published_format_detail(void);

/* CPU1-owned capture counters in strongly ordered OCM. Diagnostic readers
 * use a sequence check rather than reading CPU1's cached global variables. */
typedef struct {
    uint32_t records;
    uint32_t gaps;
    uint32_t oversized;
    uint32_t resyncs;
    uint32_t frames;
} apple_fb_health_t;
void apple_fb_health_publish(const apple_fb_health_t *health);

/* CPU1 stops after a data abort. CPU0 can still read this record. */
typedef struct {
    uint32_t pc;
    uint32_t dfsr;
    uint32_t dfar;
} apple_fb_abort_t;
void apple_fb_abort_publish(const apple_fb_abort_t *fault);
int apple_fb_abort_get(apple_fb_abort_t *fault);

/* CPU1 load figures for one interval of about one second, in CPU cycles
 * of the PMU cycle counter. CPU1 writes, CPU0 reads for the UART status.
 * A torn read gives one wrong line; the figures are diagnostic only. */
typedef struct {
    uint32_t interval;   /* length of the interval */
    uint32_t pixel;      /* in the pixel code of the legacy modes */
    uint32_t poll;       /* in the ring poll (it includes the pixel code) */
    uint32_t records;    /* records handled */
    uint32_t resyncs;    /* frames dropped after a gap */
    uint32_t gaps;       /* gap markers */
    uint32_t count;      /* number of intervals published */
    uint32_t ring;       /* in the copy of records out of the ring */
    uint32_t look;       /* in the search for the lookahead records */
    uint32_t render;     /* in the renderer call (it includes pixel) */
    uint32_t polls;      /* poll calls */
} apple_fb_load_t;
void apple_fb_load_publish(const apple_fb_load_t *load);
void apple_fb_load_get(apple_fb_load_t *load);
int apple_fb_health_get(apple_fb_health_t *health);

/* CPU0/shared init: reset shared handoff/control words to their boot defaults.
 * Call once at boot from CPU0. */
void apple_fb_handoff_init(void);

/* CPU1/local init: apply the shared OCM mapping and reset only this core's
 * local handoff cache. Does not overwrite CPU0-published controls. */
void apple_fb_handoff_secondary_init(void);

/* Diagnostic: snapshot of the current state word. Race-free read
 * for logging; callers should not interpret across writes. */
uint32_t apple_fb_handoff_state(void);

/* Shared CPU0->CPU1 renderer controls. The value is packed with
 * apple_video_settings_pack() from video_output.h. */
void apple_fb_video_settings_set(uint32_t settings);
uint32_t apple_fb_video_settings_get(void);

/* CPU0 publishes a ROM image and mode before a new generation. CPU1 reads
 * these at a frame boundary, copies/rebuilds its private tables, then ACKs.
 * CPU0 must wait for ACK == generation before changing the shared buffer or
 * mode again. Every change advances generation, including built-in restores. */
#define APPLE_FB_VIDEO_ROM_BUILT_IN 0U
#define APPLE_FB_VIDEO_ROM_OVERRIDE 1U
void apple_fb_video_rom_publish(uint32_t gen, uint32_t mode);
uint32_t apple_fb_video_rom_gen_get(void);
uint32_t apple_fb_video_rom_mode_get(void);
void apple_fb_video_rom_ack_set(uint32_t gen);
uint32_t apple_fb_video_rom_ack_get(void);

/* CPU0 only: a picture that takes the place of the Apple picture on the
 * screen (ONEWWW). `frame` is 640 x 400 pixels of 32 bits in the format
 * of an SHR frame slot; it must stay valid. Each call tells the
 * compositor that the picture changed. NULL gives the screen back to the
 * Apple picture of CPU1. While it is set, the reader functions report an
 * SHR 640 frame with a sequence number of its own. */
void apple_fb_reader_override(const uint32_t *frame);
const uint32_t *apple_fb_reader_override_frame(void);

/* Diagnostic shadow-dump request (CPU0 writes, CPU1 takes). CPU0 cannot
 * read the Apple memory shadow banks directly: they are cacheable and
 * written through CPU1's L1, so a CPU0 read may observe stale DDR/L2
 * content and falsify the diagnosis. Instead CPU0 posts a request here
 * and CPU1 prints the dump from its own coherent view of the shadow. */
#define APPLE_FB_DUMP_NONE      0U
#define APPLE_FB_DUMP_TEXT_MAIN 1U   /* main bank $0400-$07FF, decoded  */
#define APPLE_FB_DUMP_TEXT_AUX  2U   /* aux bank  $0400-$07FF, decoded  */
#define APPLE_FB_DUMP_A2LI      3U   /* A2Li holes + paged-gate state   */
void apple_fb_debug_dump_set(uint32_t req);
uint32_t apple_fb_debug_dump_take(void);

#endif /* APPLE_FB_HANDOFF_H */
