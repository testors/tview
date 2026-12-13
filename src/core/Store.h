#pragma once

#include <wx/string.h>
#include <vector>

class Album;
struct Page;

// Preferences and small lists kept between sessions in wxConfig (registry on Windows,
// ~/.config on Linux, preferences on macOS). Tests point wxConfigBase at a throwaway file.
namespace Store {

wxString string(const wxString &key, const wxString &fallback = {});
void setString(const wxString &key, const wxString &value);
long number(const wxString &key, long fallback);
void setNumber(const wxString &key, long value);
bool flag(const wxString &key, bool fallback);
void setFlag(const wxString &key, bool value);

struct Entry {
    wxString path;
    wxString name;
    bool operator==(const Entry &other) const { return path == other.path && name == other.name; }
};
std::vector<Entry> entries(const wxString &key);
void setEntries(const wxString &key, const std::vector<Entry> &list);
std::vector<wxString> strings(const wxString &key);
void setStrings(const wxString &key, const std::vector<wxString> &list);

} // namespace Store

// The last page viewed in each archive and folder, so that reopening one continues there.
namespace ReadingPositions {
constexpr size_t limit = 300;
bool enabled();
// The page to show when `paths` is a single archive or folder that was read before.
wxString page(const std::vector<wxString> &paths);
// Records `page` for its archive or folder. Explicit selections of several files are not recorded.
void save(const Page &page, const Album &album);
} // namespace ReadingPositions

namespace Bookmarks {
std::vector<Store::Entry> all();
void add(const Store::Entry &entry);
} // namespace Bookmarks

// Recently opened files and folders, newest first. Missing items are left out.
namespace RecentItems {
constexpr size_t limit = 10;
std::vector<wxString> all();
void note(const wxString &path);
void clear();
} // namespace RecentItems
