#ifndef APPLETINI_MENU_PNG_H
#define APPLETINI_MENU_PNG_H

#include <stdint.h>
#include <stdlib.h>
#include "../lib/lodepng.h"

/* These fields must match the full LodePNGState built in lib/lodepng.c. */
#if !defined(LODEPNG_COMPILE_ENCODER) || !defined(LODEPNG_COMPILE_ANCILLARY_CHUNKS)
#error "Use the same LodePNG state layout as lib/lodepng.c"
#endif

#define MENU_PNG_MAX_BYTES (16U * 1024U * 1024U)

/* Inspect IHDR before LodePNG allocates the decompressed image. */
static inline unsigned menu_png_decode(unsigned char **rgba, unsigned *w, unsigned *h,
                                       const unsigned char *data, size_t size,
                                       unsigned max_w, unsigned max_h)
{
    LodePNGState state;
    unsigned error;
    *rgba = NULL;
    if (size > MENU_PNG_MAX_BYTES) return 77U;
    lodepng_state_init(&state);
    error = lodepng_inspect(w, h, &state, data, size);
    lodepng_state_cleanup(&state);
    if (error) return error;
    if (!*w || !*h || *w > max_w || *h > max_h || *w > SIZE_MAX / 4U / *h)
        return 92U;
    error = lodepng_decode32(rgba, w, h, data, size);
    if (error) {
        free(*rgba);
        *rgba = NULL;
    }
    return error;
}
#endif
