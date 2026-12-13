#include "CPNG.h"
#include "Quantize.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

enum { animated_png = 1000, image_too_large };

const char *tv_png_error(unsigned code) {
    if (code == animated_png) return "애니메이션 PNG는 프레임 보존을 위해 최적화에서 제외합니다.";
    if (code == image_too_large) return "PNG 최적화는 최대 1억 픽셀까지 지원합니다.";
    return lodepng_error_text(code);
}

static unsigned deflate_png(unsigned char **out, size_t *length, const unsigned char *in,
                            size_t size, const LodePNGCompressSettings *settings) {
    (void)settings;
    uLongf bound = compressBound(size);
    *out = malloc(bound);
    if (!*out) return 83;
    if (compress2(*out, &bound, in, size, Z_BEST_COMPRESSION) != Z_OK) return 111;
    *length = bound;
    return 0;
}

// Both depths are represented as straight RGBA, with 16-bit samples in network order.
static bool clear_hidden(uint8_t *rgba, size_t count, unsigned depth) {
    bool changed = false;
    size_t sample = depth / 8;
    for (size_t i = 0; i < count; ++i) {
        uint8_t *p = rgba + i * 4 * sample;
        if (p[3 * sample] || (sample == 2 && p[7])) continue;
        for (size_t j = 0; j < 3 * sample; ++j) {
            if (p[j]) { p[j] = 0; changed = true; }
        }
    }
    return changed;
}

static void reduce_to_rgba8(uint8_t *rgba, size_t count) {
    for (size_t i = 0; i < count * 4; ++i) {
        unsigned v = rgba[i * 2] * 256u + rgba[i * 2 + 1];
        unsigned rounded = (v + 128) / 257;
        if (i % 4 == 3 && v > 0 && v < 65535) {
            if (rounded == 0) rounded = 1;
            if (rounded == 255) rounded = 254;
        }
        rgba[i] = (uint8_t)rounded;
    }
}

unsigned tv_optimize_png(const uint8_t *source, size_t length, bool clean_alpha, bool quantize,
                         uint8_t **result, size_t *result_length) {
    *result = NULL;
    *result_length = length;
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned w = 0, h = 0;
    uint8_t *rgba = NULL, *candidate = NULL;
    size_t candidate_size = 0;
    unsigned error = lodepng_inspect(&w, &h, &state, source, length);
    if (error) goto done;
    if ((uint64_t)w * h > 100000000) { error = image_too_large; goto done; }
    if (lodepng_chunk_find_const(source + 8, source + length, "acTL")) { error = animated_png; goto done; }

    size_t count = (size_t)w * h;
    state.info_raw.bitdepth = state.info_png.color.bitdepth == 16 ? 16 : 8;
    state.decoder.zlibsettings.max_output_size = count * 8 + (size_t)h * 8 + 1024;
    state.encoder.zlibsettings.custom_zlib = deflate_png;
    error = lodepng_decode(&rgba, &w, &h, &state, source, length);
    if (error) goto done;
    if (clean_alpha && clear_hidden(rgba, count, state.info_raw.bitdepth)) {
        error = lodepng_encode(result, result_length, rgba, w, h, &state);
        if (error) goto done;
    }
    if (!quantize) goto done;

    if (state.info_raw.bitdepth == 16) {
        reduce_to_rgba8(rgba, count);
        state.info_raw.bitdepth = 8;
    }
    LodePNGColorStats stats;
    lodepng_color_stats_init(&stats);
    error = lodepng_compute_color_stats(&stats, rgba, w, h, &state.info_raw);
    if (error) goto done;
    if (stats.numcolors > 256) {
        error = tv_quantize_rgba(rgba, count, lodepng_is_greyscale_type(&state.info_png.color));
        if (error) goto done;
    }
    state.info_png.sbit_defined = 0;
    error = lodepng_encode(&candidate, &candidate_size, rgba, w, h, &state);
    if (!error && candidate_size < *result_length) {
        free(*result);
        *result = candidate;
        *result_length = candidate_size;
        candidate = NULL;
    }
done:
    free(candidate);
    free(rgba);
    lodepng_state_cleanup(&state);
    if (error) { free(*result); *result = NULL; }
    return error;
}
