#include "Quantize.h"
#include "vendor/exoquant.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { sample_limit = 32768, cache_size = 16 * 32 * 32 * 32 };
typedef struct {
    uint8_t samples[sample_limit][4];
    unsigned seen;
} Samples;

// Reservoir sampling bounds ExoQuant's histogram on high-resolution photos.
static void sample_pixel(Samples *s, const uint8_t *pixel, uint32_t *random) {
    unsigned index = s->seen++;
    if (index >= sample_limit) {
        *random ^= *random << 13;
        *random ^= *random >> 17;
        *random ^= *random << 5;
        index = *random % s->seen;
    }
    if (index < sample_limit) memcpy(s->samples[index], pixel, 4);
}

static unsigned map_group(uint8_t *rgba, size_t count, Samples *samples, int budget, int opaque, int gray) {
    exq_data *q = exq_init();
    int16_t *cache = malloc(cache_size * sizeof(*cache));
    unsigned error = 83;
    if (!q || !cache) goto done;
    memset(cache, 0xff, cache_size * sizeof(*cache));
    exq_feed(q, samples->samples[0], samples->seen < sample_limit ? samples->seen : sample_limit);
    if (q->outOfMemory) goto done;
    exq_quantize(q, budget);
    uint8_t palette[256][4];
    exq_get_palette(q, palette[0], q->numColors);
    for (int i = 0; i < q->numColors; ++i) {
        if (opaque) palette[i][3] = 255;
        else if (!palette[i][3]) palette[i][3] = 1;
        else if (palette[i][3] == 255) palette[i][3] = 254;
        if (gray) palette[i][0] = palette[i][2] = palette[i][1];
    }
    for (size_t i = 0; i < count; ++i) {
        uint8_t *p = rgba + 4 * i;
        if (!p[3] || (p[3] == 255) != opaque) continue;
        unsigned key = ((p[3] >> 4) << 15) | ((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3);
        if (cache[key] < 0) {
            uint8_t index;
            exq_map_image(q, 1, p, &index);
            cache[key] = index;
        }
        memcpy(p, palette[cache[key]], 4);
    }
    error = 0;
done:
    free(cache);
    if (q) exq_free(q);
    return error;
}

unsigned tv_quantize_rgba(uint8_t *rgba, size_t count, int gray) {
    Samples *groups = calloc(2, sizeof(*groups));
    if (!groups) return 83;
    int has_transparent = 0;
    uint32_t random = 0xb1d3a71u;
    for (size_t i = 0; i < count; ++i) {
        uint8_t *p = rgba + 4 * i;
        if (p[3]) sample_pixel(&groups[p[3] == 255], p, &random);
        else { has_transparent = 1; memset(p, 0, 3); }
    }
    // Reserve distinct palettes for opacity endpoints and translucent edges.
    int available = 256 - has_transparent, opaque = 0;
    if (groups[1].seen) {
        opaque = available;
        if (groups[0].seen) {
            double weight = sqrt((double)groups[1].seen);
            opaque = (int)round(available * weight / (weight + sqrt((double)groups[0].seen)));
            if (opaque < 1) opaque = 1;
            if (opaque >= available) opaque = available - 1;
        }
    }
    unsigned error = 0;
    if (groups[1].seen) error = map_group(rgba, count, &groups[1], opaque, 1, gray);
    if (!error && groups[0].seen) error = map_group(rgba, count, &groups[0], available - opaque, 0, gray);
    free(groups);
    return error;
}
