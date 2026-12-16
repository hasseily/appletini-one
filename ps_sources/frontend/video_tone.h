#ifndef VIDEO_TONE_H
#define VIDEO_TONE_H

#include <math.h>
#include <stdint.h>

/* Percent of full scale, percent gain and gamma in hundredths. A zero
 * gamma is reserved for a disabled table in a cleared frame descriptor. */
typedef struct {
    int8_t brightness;
    uint8_t contrast, gamma;
} video_tone_t;

#define VIDEO_TONE_DEFAULT ((video_tone_t){0, 100, 100})

static inline int video_tone_active(video_tone_t t)
{
    return t.gamma && (t.brightness || t.contrast != 100 || t.gamma != 100);
}

/* Each entry holds the green mapping and, for indices 0..31, the
 * identical red and blue mappings. Round to the native display depth. */
typedef struct {
    uint16_t rgb[64];
} video_tone_lut_t;

static inline unsigned video_tone_channel(video_tone_t t, unsigned input, unsigned maximum)
{
    float level = ((float)input / maximum - 0.5f) * (t.contrast / 100.0f)
                + 0.5f + t.brightness / 100.0f;
    if (level <= 0.0f) return 0;
    if (level >= 1.0f) return maximum;
    if (t.gamma != 100 && t.gamma != 0) level = powf(level, 100.0f / t.gamma);
    return (unsigned)(level * maximum + 0.5f);
}

/* Only run on a settings change or when taking a screenshot. */
static inline void video_tone_build(video_tone_lut_t *lut, video_tone_t t)
{
    for (unsigned i = 0; i < 64; ++i) {
        unsigned rb = i < 32 ? video_tone_channel(t, i, 31) : 0;
        unsigned g = video_tone_channel(t, i, 63);
        lut->rgb[i] = (uint16_t)((rb << 11) | (g << 5) | rb);
    }
}

#endif
