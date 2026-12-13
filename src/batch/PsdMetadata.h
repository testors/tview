#pragma once

#include <wx/string.h>
#include <atomic>

// Removes descriptive metadata from a layered PSD while keeping layers, masks, composite pixels,
// the ICC profile and editing data: EXIF, XMP, IPTC, captions, print settings, the preview,
// document notes and layer timestamps.
namespace PsdMetadata {

// Throws TViewError or CancelledError. `output` must not exist yet.
void strip(const wxString &input, const wxString &output, const std::atomic<bool> *cancel = nullptr);

} // namespace PsdMetadata
