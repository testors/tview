#pragma once

#include <wx/string.h>
#include <string>

namespace Text {

// Explorer/Finder-like order: case-insensitive, digit runs compared by value ("2" < "10").
// Different spellings that compare equal fall back to a binary comparison, so sorting is stable.
int naturalCompare(const wxString &a, const wxString &b);
inline bool naturalLess(const wxString &a, const wxString &b) { return naturalCompare(a, b) < 0; }

// Lowercased suffix without the dot ("Photo.JPG" -> "jpg"); handles archive entry paths with '/'.
wxString suffix(const wxString &path);
// The last component of a local path or an archive entry name.
wxString lastComponent(const wxString &path);
// Path without its last suffix, lowercased; pairs RAW and JPEG files of the same shot.
wxString stemLower(const wxString &path);

// Absolute, normalized path. Separators are the platform's own.
wxString cleanPath(const wxString &path);
// The folder containing `path`.
wxString parentFolder(const wxString &path);
// `folder` joined with `name`.
wxString joinPath(const wxString &folder, const wxString &name);
// A path as compared for identity: lowercased on Windows, whose file names ignore case.
wxString pathKey(const wxString &cleanPath);
inline bool samePath(const wxString &a, const wxString &b) { return pathKey(a) == pathKey(b); }
// A file name the local file system accepts (Windows forbids <>:"/\|?* and trailing dots).
wxString sanitizeFileName(const wxString &name);
// Archive entry names without a UTF-8 flag: valid UTF-8, else Korean CP949, else CP932, else Latin-1.
wxString decodeLegacyName(const std::string &raw);

// Unicode NFC: macOS and archives made there store decomposed Hangul and accents.
wxString composed(const wxString &text);

// A shortcut as shown on Windows and Linux: ⌥ is Alt, macOS ⌘ variants are left out,
// and numeric keypad keys read "키패드 N". On macOS the chord is shown as written.
wxString displayChord(const wxString &chord);

} // namespace Text
