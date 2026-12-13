#include <stdint.h>
#include <stddef.h>

// Replace RGBA8 samples with up to 256 representative colors.
unsigned tv_quantize_rgba(uint8_t *rgba, size_t count, int gray);
