#pragma once

#include "BatchOptions.h"

#include <wx/image.h>
#include <cstdint>
#include <vector>

// HEIC and AVIF output through libheif. Builds without libheif encode neither.
namespace HeifEncoder {

// Whether libheif has an HEVC (HEIC) or AV1 (AVIF) encoder here.
bool canEncode(BatchFormat format);
// One 8-bit image; `quality` is 0–1. Throws TViewError.
std::vector<uint8_t> encode(const wxImage &image, BatchFormat format, double quality);

} // namespace HeifEncoder
