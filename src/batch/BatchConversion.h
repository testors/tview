#pragma once

#include "BatchOptions.h"

#include <wx/string.h>
#include <atomic>
#include <functional>
#include <vector>

// Converts, resizes and optimizes many images into one folder. Originals are never changed and
// existing files are never replaced: results get " (2)" style names when their name is taken.
namespace BatchConversion {

using Progress = std::function<void(int index, int total, const wxString &name)>;

// A snapshot of the image files in `selection`, deduplicated by resolved path and naturally sorted.
// Folder scans skip hidden items, links and the output folder. Unreadable or unsupported items are
// added to `errors`. Throws CancelledError.
std::vector<wxString> inputs(const std::vector<wxString> &selection, const wxString &output, bool recursive,
                             std::vector<wxString> &errors, const std::atomic<bool> *cancel = nullptr);

// Results are made in a ".TView-<UUID>" folder inside `output`, which is removed at the end, also when
// cancelled; files already moved into `output` stay. Errors of single files don't stop the batch.
// Runs on any thread; `progress` is called on that thread before each file.
BatchReport run(const std::vector<wxString> &selection, const wxString &output, const BatchOptions &options,
                const Progress &progress = {}, const std::atomic<bool> *cancel = nullptr);

} // namespace BatchConversion
