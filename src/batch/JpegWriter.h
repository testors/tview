#pragma once

#include <wx/image.h>
#include <cstdint>
#include <vector>

namespace JpegWriter {

// A baseline JPEG through libjpeg; `quality` is 0–1. Transparent areas become white. No metadata is written.
// Throws TViewError.
std::vector<uint8_t> encode(const wxImage &image, double quality);

} // namespace JpegWriter
