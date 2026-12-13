#include "Store.h"
#include "Album.h"
#include "Formats.h"
#include "Text.h"

#include <wx/config.h>
#include <wx/filename.h>
#include <wx/tokenzr.h>
#include <algorithm>

namespace Store {

static wxConfigBase &config() { return *wxConfigBase::Get(); }

wxString string(const wxString &key, const wxString &fallback) { return config().Read("/" + key, fallback); }
void setString(const wxString &key, const wxString &value) {
    config().Write("/" + key, value);
    config().Flush();
}
long number(const wxString &key, long fallback) { return config().ReadLong("/" + key, fallback); }
void setNumber(const wxString &key, long value) {
    config().Write("/" + key, value);
    config().Flush();
}
bool flag(const wxString &key, bool fallback) { return config().ReadBool("/" + key, fallback); }
void setFlag(const wxString &key, bool value) {
    config().Write("/" + key, value);
    config().Flush();
}

// Lists are kept as one value: lines, with a tab between path and name. Neither holds tabs or newlines.
std::vector<wxString> strings(const wxString &key) {
    std::vector<wxString> out;
    wxStringTokenizer lines(string(key), "\n", wxTOKEN_STRTOK);
    while (lines.HasMoreTokens()) out.push_back(lines.GetNextToken());
    return out;
}
void setStrings(const wxString &key, const std::vector<wxString> &list) {
    wxString joined;
    for (const wxString &item : list) joined += (joined.empty() ? "" : "\n") + item;
    setString(key, joined);
}
std::vector<Entry> entries(const wxString &key) {
    std::vector<Entry> out;
    for (const wxString &line : strings(key)) out.push_back({line.BeforeFirst('\t'), line.AfterFirst('\t')});
    return out;
}
void setEntries(const wxString &key, const std::vector<Entry> &list) {
    std::vector<wxString> lines;
    for (const Entry &e : list) lines.push_back(e.path + "\t" + e.name);
    setStrings(key, lines);
}

} // namespace Store

namespace ReadingPositions {
static const char *key = "readingPositions";

bool enabled() { return Store::flag("resumePosition", true); }

wxString page(const std::vector<wxString> &paths) {
    if (paths.size() != 1 || !enabled()) return {};
    const wxString path = Text::cleanPath(paths.front());
    if (!Formats::isFolder(path) && !Formats::isArchive(path)) return {};
    for (const Store::Entry &e : Store::entries(key))
        if (Text::samePath(e.path, path)) return e.name;
    return {};
}

void save(const Page &page, const Album &album) {
    if (!album.isArchive && !album.isListing) return;
    const wxString path = Text::cleanPath(album.location);
    std::vector<Store::Entry> saved = Store::entries(key);
    if (!saved.empty() && Text::samePath(saved.front().path, path) && saved.front().name == page.name) return;
    saved.erase(std::remove_if(saved.begin(), saved.end(), [&](const Store::Entry &e) { return Text::samePath(e.path, path); }), saved.end());
    saved.insert(saved.begin(), {path, page.name});
    if (saved.size() > limit) saved.resize(limit);
    Store::setEntries(key, saved);
}
} // namespace ReadingPositions

namespace Bookmarks {
std::vector<Store::Entry> all() { return Store::entries("bookmarks"); }
void add(const Store::Entry &entry) {
    std::vector<Store::Entry> saved = all();
    saved.erase(std::remove(saved.begin(), saved.end(), entry), saved.end());
    saved.insert(saved.begin(), entry);
    if (saved.size() > 50) saved.resize(50);
    Store::setEntries("bookmarks", saved);
}
} // namespace Bookmarks

namespace RecentItems {
static const char *key = "recentItems";

std::vector<wxString> all() {
    std::vector<wxString> out;
    for (const wxString &path : Store::strings(key))
        if (wxFileName::Exists(path)) out.push_back(path);
    return out;
}
void note(const wxString &path) {
    const wxString clean = Text::cleanPath(path);
    std::vector<wxString> saved = Store::strings(key);
    saved.erase(std::remove_if(saved.begin(), saved.end(), [&](const wxString &p) { return Text::samePath(p, clean); }), saved.end());
    saved.insert(saved.begin(), clean);
    if (saved.size() > limit) saved.resize(limit);
    Store::setStrings(key, saved);
}
void clear() { Store::setStrings(key, {}); }
} // namespace RecentItems
