#ifndef TVIEW_PNG_H
#define TVIEW_PNG_H
#include "lodepng.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// On success, a null result means the original PNG is already the best candidate.
// The caller owns any returned buffer and releases it with free().
unsigned tv_optimize_png(const uint8_t *source, size_t length, bool clean_alpha, bool quantize,
                         uint8_t **result, size_t *result_length);
const char *tv_png_error(unsigned code);
#endif
