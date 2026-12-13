#pragma once

#include <wx/string.h>
#include <atomic>

// PNG cleanup and lossy compression through the optimizer shared with the macOS app. Works on the PNG
// itself, so 16-bit samples, the color profile and other chunks it recognizes are kept.
namespace PngOptimization {

// `output` may be `input` (a staging file, which is replaced). Throws TViewError (also for animated PNG)
// or CancelledError.
void write(const wxString &input, const wxString &output, bool clearTransparentRGB, bool quantize,
           const std::atomic<bool> *cancel = nullptr);

} // namespace PngOptimization
