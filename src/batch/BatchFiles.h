#pragma once

#include <wx/string.h>
#include <cstdint>
#include <vector>

// File helpers for batch results, which are made in a private staging folder.
namespace BatchFiles {

// The whole file in memory, so the file is not kept open or mapped. Throws TViewError.
std::vector<uint8_t> read(const wxString &path);
// Writes a new file; `path` may be a staging file that this replaces. Throws TViewError.
void write(const wxString &path, const std::vector<uint8_t> &bytes, bool replace);

} // namespace BatchFiles
