#include "FreedesktopTrash.h"

#include <wx/filename.h>

namespace FreedesktopTrash {

std::string encodePath(const std::string &path) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : path) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                           c == '.' || c == '~' || c == '/';
        if (plain) {
            out += char(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string decodePath(const std::string &encoded) {
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (size_t i = 0; i < encoded.size(); ++i) {
        if (encoded[i] == '%' && i + 2 < encoded.size()) {
            const int high = digit(encoded[i + 1]), low = digit(encoded[i + 2]);
            if (high >= 0 && low >= 0) {
                out += char(high * 16 + low);
                i += 2;
                continue;
            }
        }
        out += encoded[i];
    }
    return out;
}

std::string infoText(const std::string &originalPath, const std::string &deletionDate) {
    return "[Trash Info]\nPath=" + encodePath(originalPath) + "\nDeletionDate=" + deletionDate + "\n";
}

namespace {
// Components of a '/'-separated path, without empty ones.
wxArrayString components(const wxString &path) {
    wxArrayString parts;
    wxString current;
    for (wxUniChar c : path) {
        if (c == '/') {
            if (!current.empty()) parts.Add(current);
            current.clear();
        } else {
            current += c;
        }
    }
    if (!current.empty()) parts.Add(current);
    return parts;
}
} // namespace

bool isTrashedPath(const wxString &path) {
    const wxArrayString parts = components(path);
    const size_t n = parts.size();
    if (n < 3 || parts[n - 2] != "files") return false;
    const wxString &trash = parts[n - 3];
    if (trash == "Trash" || trash.StartsWith(".Trash-")) return true;
    // $topdir/.Trash/$uid/files/<name>
    return n >= 4 && parts[n - 4] == ".Trash" && !trash.empty() && trash.find_first_not_of("0123456789") == wxString::npos;
}

wxString infoPathFor(const wxString &trashedPath) {
    if (!isTrashedPath(trashedPath)) return {};
    const wxString name = trashedPath.AfterLast('/');
    const wxString files = trashedPath.BeforeLast('/');
    return files.BeforeLast('/') + "/info/" + name + ".trashinfo";
}

wxString candidateName(const wxString &name, int attempt) {
    if (attempt == 0) return name;
    const wxString number = wxString::Format("%d", attempt + 1);
    const int dot = name.Find('.', true);
    // A leading dot (".hidden") is part of the name, not an extension.
    if (dot <= 0) return name + "." + number;
    return name.Left(size_t(dot)) + "." + number + name.Mid(size_t(dot));
}

} // namespace FreedesktopTrash
