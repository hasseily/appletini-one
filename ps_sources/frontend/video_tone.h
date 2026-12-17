#ifndef VIDEO_TONE_H
#define VIDEO_TONE_H

#include <math.h>
#include <stdint.h>

/* Levels and gain use percent. Gamma uses hundredths. A zero gamma
 * marks a disabled table in a cleared frame descriptor. */
typedef struct {
    int8_t brightness;
    uint8_t contrast, gamma;
    int8_t black_level;
} video_tone_t;

#define VIDEO_TONE_DEFAULT ((video_tone_t){0, 100, 100, 0})
#define VIDEO_BLACK_LEVEL_LIMIT 25

static inline int video_tone_active(video_tone_t t)
{
    return t.gamma && (t.brightness || t.contrast != 100 || t.gamma != 100 || t.black_level);
}

/* Each entry holds the green mapping and, for indices 0..31, the
 * identical red and blue mappings. Round to the native display depth. */
typedef struct {
    uint16_t rgb[64];
} video_tone_lut_t;

static inline unsigned video_tone_channel(video_tone_t t, unsigned input, unsigned maximum)
{
    float output = (float)input;
    if (t.brightness || t.contrast != 100 || t.gamma != 100) {
        float level = ((float)input / maximum - 0.5f) * (t.contrast / 100.0f)
                    + 0.5f + t.brightness / 100.0f;
        if (level >= 1.0f) return maximum;
        if (level <= 0.0f) level = 0.0f;
        else if (t.gamma != 100 && t.gamma != 0) level = powf(level, 100.0f / t.gamma);
        output = level * maximum;
    }
    /* Adjust black after gamma. Work in channel units to keep white fixed
     * and round half steps only once, even when black level acts alone. */
    output += (maximum - output) * t.black_level / 100.0f;
    if (output <= 0.0f) return 0;
    return (unsigned)(output + 0.5f);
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
