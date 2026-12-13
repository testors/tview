#pragma once

#include <wx/image.h>
#include <cstdint>
#include <vector>

namespace PngWriter {

// An 8-bit PNG through LodePNG, with alpha when the image has it. No metadata is written. Throws TViewError.
std::vector<uint8_t> encode(const wxImage &image);

} // namespace PngWriter
