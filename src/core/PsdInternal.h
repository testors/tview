#pragma once

#include "Psd.h"

#include <cstdint>
#include <vector>

namespace Psd {
namespace Internal {

enum Mode { Bitmap = 0, Gray = 1, Indexed = 2, Rgb = 3, Cmyk = 4, Multichannel = 7, Duotone = 8, Lab = 9 };

constexpr uint64_t kMaxPixels = 500000000;

bool unpackBits(const uint8_t *src, uint64_t length, uint8_t *dst, uint64_t wanted);
bool inflateBytes(const uint8_t *src, uint64_t length, uint8_t *dst, uint64_t wanted);
void unpredictRow(uint8_t *row, uint64_t width, int depth, std::vector<uint8_t> &scratch);

// Decompresses one channel slice (starting with 2-byte compression method) into planar raw bytes.
bool decompressChannel(const uint8_t *src, uint64_t length, uint64_t width, uint64_t height, int depth, bool psb,
                       std::vector<uint8_t> &out);

// Converts one sample from a planar row (1, 8, 16, or 32-bit) to 0..255.
// `linear32`: true for alpha/mask channels (no 1/2.2 gamma curve on 32-bit floats).
uint8_t sampleToByte(const uint8_t *row, uint64_t x, int depth, bool linear32 = false);

// Computes the target composite size for `doc` at `longestEdge`.
void targetSize(const Info &info, int longestEdge, int &outW, int &outH);

} // namespace Internal
} // namespace Psd
