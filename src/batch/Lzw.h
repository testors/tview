#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// LZW encoders for the GIF and TIFF writers. Both use 12-bit codes with a clear code when the table fills.
namespace Lzw {

// GIF image data: least significant bit first, without the sub-block framing.
// `minCodeSize` is 2–8 and every value in `data` is below 1 << minCodeSize.
std::vector<uint8_t> gif(const uint8_t *data, size_t count, int minCodeSize);
// One TIFF strip: most significant bit first, with the early code width change libtiff expects.
std::vector<uint8_t> tiff(const uint8_t *data, size_t count);

} // namespace Lzw
