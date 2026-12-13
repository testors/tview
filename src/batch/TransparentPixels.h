#pragma once

#include <wx/image.h>
#include <atomic>

namespace TransparentPixels {

// A copy whose fully transparent pixels have RGB 0 (alpha stays 0). A mask becomes an alpha channel.
// Images without transparency come back unchanged. Throws CancelledError.
wxImage clear(const wxImage &image, const std::atomic<bool> *cancel = nullptr);

} // namespace TransparentPixels
