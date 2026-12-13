#pragma once

#include <wx/string.h>
#include <vector>

// macOS only (Platform_mac.mm): the Finder service provider that Platform::setBatchServiceHandler
// installs, driven the way the Services menu drives it. For tests.
namespace MacService {

bool installed();
// Calls the provider with a pasteboard holding `paths` as file URLs (nothing when empty) and returns
// the error text it reported; empty when it accepted the selection.
wxString send(const std::vector<wxString> &paths);

} // namespace MacService
