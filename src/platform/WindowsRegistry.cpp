#include "WindowsRegistry.h"

namespace WindowsRegistry {
namespace {
wxString backslashes(wxString path) {
    path.Replace("/", "\\");
    return path;
}
} // namespace

wxString command(const wxString &exe, const wxString &arguments) { return "\"" + backslashes(exe) + "\" " + arguments; }

wxString icon(const wxString &exe) { return backslashes(exe) + ",0"; }

} // namespace WindowsRegistry
