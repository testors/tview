#pragma once

#include <wx/string.h>
#include <atomic>

namespace GifTransparency {

// Sets the color of each frame's transparent index to black. A GIF transparent index belongs to one
// frame: the same global entry can be an opaque color in another frame or the disposal background, so
// frames that use a global entry get a local copy of the table. `output` may be `input` (a staging file,
// which is replaced). Throws TViewError or CancelledError.
void write(const wxString &input, const wxString &output, const std::atomic<bool> *cancel = nullptr);

} // namespace GifTransparency
