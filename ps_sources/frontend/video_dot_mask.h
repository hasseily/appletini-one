#ifndef VIDEO_DOT_MASK_H
#define VIDEO_DOT_MASK_H

#include <stdint.h>
#include "video_tone.h"

/* One 2x2 tile per Apple dot. Pack the four RGB565 samples in raster order.
 * Three small tables let the compositor shade a whole dot with three loads.
 * The second row may also carry the 2x scanline attenuation. */
typedef struct video_dot_mask {
    uint64_t red[32], green[64], blue[32];
} video_dot_mask_t;

static inline uint64_t video_dot_mask_channel(const video_tone_lut_t *tone,
    unsigned input, unsigned shift, unsigned bits, unsigned lower_keep)
{
    /* Dim the horizontal gap more than the vertical gap. Match the preview's
     * RGB565 expansion and rounding, including after a black level lift. */
    static const uint8_t dim[4] = {0, 3, 2, 4};
    uint64_t tile = 0;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned code = i < 2 ? input : input * lower_keep / 4U;
        if (tone) code = (tone->rgb[code] >> shift) & ((1U << bits) - 1U);
        unsigned v = (code << (8 - bits)) | (code >> (2 * bits - 8));
        v -= (v * dim[i]) >> 4;
        tile |= (uint64_t)(v >> (8 - bits)) << (16 * i + shift);
    }
    return tile;
}

static inline void video_dot_mask_build(video_dot_mask_t *mask,
    const video_tone_lut_t *tone, unsigned lower_keep)
{
    for (unsigned n = 0; n < 32; ++n) {
        mask->red[n] = video_dot_mask_channel(tone, n, 11, 5, lower_keep);
        mask->blue[n] = video_dot_mask_channel(tone, n, 0, 5, lower_keep);
    }
    for (unsigned n = 0; n < 64; ++n)
        mask->green[n] = video_dot_mask_channel(tone, n, 5, 6, lower_keep);
}

static inline uint64_t video_dot_mask_tile(const video_dot_mask_t *mask, uint16_t p)
{
    return mask->red[p >> 11] | mask->green[(p >> 5) & 63U] | mask->blue[p & 31U];
}

static inline uint16_t video_dot_mask_sample(uint64_t tile, unsigned x, unsigned y)
{
    return (uint16_t)(tile >> (16U * (x & 1U) + 32U * (y & 1U)));
}

#endif
