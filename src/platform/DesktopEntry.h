#pragma once

#include <wx/string.h>
#include <vector>

// Freedesktop .desktop files and XDG folders: used on Linux, but plain text handling, so tests run everywhere.
namespace DesktopEntry {

// The program desktop entries start: the AppImage when running from one, otherwise this binary.
wxString launcher();
// One Exec argument as written in a .desktop file: quoted and escaped when needed.
wxString quoteArgument(const wxString &argument);
// The program and arguments for an Exec value as read from the file, with %f/%F/%u/%U replaced by
// `files`. Files are appended when the value has no file field code.
std::vector<wxString> execArguments(const wxString &exec, const std::vector<wxString> &files);
// The messages locale as the environment names it ("ko_KR.UTF-8"): LC_ALL, LC_MESSAGES or LANG.
wxString systemLocale();
// A key of the [Desktop Entry] group, localized for `locale` when the file has a translation.
// Empty when the key is missing.
wxString value(const wxString &path, const wxString &key, const wxString &locale = systemLocale());

// $XDG_DATA_HOME, normally ~/.local/share.
wxString dataHome();
// $XDG_DATA_DIRS, normally /usr/local/share and /usr/share.
std::vector<wxString> dataDirs();

} // namespace DesktopEntry
