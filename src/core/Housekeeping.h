#pragma once

#include <wx/datetime.h>
#include <wx/string.h>
#include <set>

// Images extracted from archives for copying, dragging and external editors.
namespace TemporaryFiles {
// Removes extraction folders ("TView-…" in the temp folder) from earlier sessions. Recent ones stay,
// because a copied file may still be pasted and an external editor may still have its image open.
void purge(const wxString &folder = {}, long ageSeconds = 86400, const wxDateTime &now = wxDateTime::Now());
} // namespace TemporaryFiles

// Lasting copies of archive images set as the desktop picture.
namespace Wallpapers {
wxString folder();
// Copies `file` into a folder named after its contents, so setting the same image again reuses it.
wxString store(const wxString &file, const wxString &root = {});
// Keeps copies in use and the `keep` most recently set ones.
void prune(const wxString &root = {}, int keep = 10, const std::set<wxString> &inUse = {});
} // namespace Wallpapers
