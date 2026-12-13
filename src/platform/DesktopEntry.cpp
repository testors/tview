#include "DesktopEntry.h"

#include <wx/ffile.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>
#include <algorithm>

namespace DesktopEntry {
namespace {
// The string escapes of the specification, applied before Exec quoting.
wxString unescape(const wxString &raw) {
    wxString out;
    for (size_t i = 0; i < raw.length(); ++i) {
        const wxUniChar c = raw[i];
        if (c != '\\' || i + 1 == raw.length()) {
            out += c;
            continue;
        }
        const wxUniChar next = raw[++i];
        if (next == 's') out += ' ';
        else if (next == 'n') out += '\n';
        else if (next == 't') out += '\t';
        else if (next == 'r') out += '\r';
        else if (next == '\\') out += '\\';
        else {
            out += '\\';
            out += next;
        }
    }
    return out;
}

bool isSpace(wxUniChar c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

std::vector<wxString> split(const wxString &exec) {
    std::vector<wxString> tokens;
    wxString current;
    bool quoted = false, started = false;
    for (size_t i = 0; i < exec.length(); ++i) {
        const wxUniChar c = exec[i];
        if (quoted) {
            if (c == '\\' && i + 1 < exec.length()) current += exec[++i];
            else if (c == '"') quoted = false;
            else current += c;
        } else if (c == '"') {
            quoted = started = true;
        } else if (isSpace(c)) {
            if (started) tokens.push_back(current);
            current.clear();
            started = false;
        } else {
            current += c;
            started = true;
        }
    }
    if (started) tokens.push_back(current);
    return tokens;
}

wxString environment(const char *name) {
    wxString value;
    return wxGetEnv(name, &value) ? value : wxString();
}
} // namespace

wxString launcher() {
    const wxString appImage = environment("APPIMAGE");
    return appImage.empty() ? wxStandardPaths::Get().GetExecutablePath() : appImage;
}

wxString quoteArgument(const wxString &argument) {
    static const wxString reserved = " \t\n\"'\\><~|&;$*?#()`";
    wxString out = argument;
    out.Replace("%", "%%");
    const bool needsQuotes = out.empty() || std::any_of(out.begin(), out.end(), [](wxUniChar c) { return reserved.Find(c) != wxNOT_FOUND; });
    if (needsQuotes) {
        wxString quoted = "\"";
        for (wxUniChar c : out) {
            if (c == '"' || c == '`' || c == '$' || c == '\\') quoted += '\\';
            quoted += c;
        }
        out = quoted + "\"";
    }
    // The string escape rule applies before quoting, so every backslash is doubled once more.
    out.Replace("\\", "\\\\");
    return out;
}

std::vector<wxString> execArguments(const wxString &exec, const std::vector<wxString> &files) {
    std::vector<wxString> out;
    bool usedFiles = false;
    for (const wxString &token : split(unescape(exec))) {
        if (token == "%F" || token == "%U") {
            out.insert(out.end(), files.begin(), files.end());
            usedFiles = true;
            continue;
        }
        wxString arg;
        bool dropped = false;
        for (size_t i = 0; i < token.length(); ++i) {
            if (token[i] != '%' || i + 1 == token.length()) {
                arg += token[i];
                continue;
            }
            const wxUniChar code = token[++i];
            if (code == '%') {
                arg += '%';
            } else if (code == 'f' || code == 'u') {
                usedFiles = true;
                if (files.empty()) dropped = true;
                else arg += files.front();
            } else if (token.length() == 2) {
                dropped = true; // %i, %c, %k and deprecated codes standing alone
            }
        }
        if (!dropped) out.push_back(arg);
    }
    if (!usedFiles) out.insert(out.end(), files.begin(), files.end());
    return out;
}

wxString systemLocale() {
    for (const char *name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const wxString value = environment(name);
        if (!value.empty()) return value;
    }
    return {};
}

wxString value(const wxString &path, const wxString &key, const wxString &locale) {
    wxFFile file(path, "rb");
    wxString text;
    if (!file.IsOpened() || !file.ReadAll(&text, wxConvUTF8)) return {};
    // lang_COUNTRY.ENCODING@MODIFIER: the specification's order of preference.
    const wxString modifier = locale.Find('@') == wxNOT_FOUND ? wxString() : locale.AfterFirst('@');
    const wxString base = locale.BeforeFirst('@').BeforeFirst('.');
    const wxString lang = base.BeforeFirst('_');
    const wxString country = base.Find('_') == wxNOT_FOUND ? wxString() : base.AfterFirst('_');
    std::vector<wxString> candidates;
    if (!lang.empty() && lang != "C" && lang != "POSIX") {
        if (!country.empty() && !modifier.empty()) candidates.push_back(key + "[" + lang + "_" + country + "@" + modifier + "]");
        if (!country.empty()) candidates.push_back(key + "[" + lang + "_" + country + "]");
        if (!modifier.empty()) candidates.push_back(key + "[" + lang + "@" + modifier + "]");
        candidates.push_back(key + "[" + lang + "]");
    }
    candidates.push_back(key);
    std::vector<wxString> found(candidates.size());
    std::vector<bool> seen(candidates.size(), false);
    bool inEntry = false;
    wxStringTokenizer lines(text, "\n", wxTOKEN_RET_EMPTY_ALL);
    while (lines.HasMoreTokens()) {
        const wxString line = lines.GetNextToken().Strip(wxString::both);
        if (line.StartsWith("[")) {
            inEntry = line == "[Desktop Entry]";
            continue;
        }
        if (!inEntry || line.StartsWith("#")) continue;
        const int eq = line.Find('=');
        if (eq == wxNOT_FOUND) continue;
        const wxString name = line.Left(size_t(eq)).Strip(wxString::both);
        const auto it = std::find(candidates.begin(), candidates.end(), name);
        if (it == candidates.end()) continue;
        const size_t index = size_t(it - candidates.begin());
        if (seen[index]) continue;
        seen[index] = true;
        found[index] = unescape(line.Mid(size_t(eq) + 1).Strip(wxString::both));
    }
    for (size_t i = 0; i < candidates.size(); ++i)
        if (seen[i]) return found[i];
    return {};
}

wxString dataHome() {
    const wxString configured = environment("XDG_DATA_HOME");
    if (!configured.empty() && wxIsAbsolutePath(configured)) return configured;
    return wxGetHomeDir() + "/.local/share";
}

std::vector<wxString> dataDirs() {
    wxString configured = environment("XDG_DATA_DIRS");
    if (configured.empty()) configured = "/usr/local/share:/usr/share";
    std::vector<wxString> dirs;
    wxStringTokenizer parts(configured, ":", wxTOKEN_STRTOK);
    while (parts.HasMoreTokens()) {
        const wxString dir = parts.GetNextToken();
        if (wxIsAbsolutePath(dir)) dirs.push_back(dir);
    }
    return dirs;
}

} // namespace DesktopEntry
