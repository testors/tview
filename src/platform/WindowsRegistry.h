#pragma once

#include <wx/string.h>
#include <vector>

// Per-user registrations under HKEY_CURRENT_USER. The values are built by shared code so that tests
// check them on every system; only Windows reads and writes the registry.
namespace WindowsRegistry {

struct Value {
    wxString key;  // below HKEY_CURRENT_USER, e.g. "Software\\Classes\\TView.Image"
    wxString name; // empty for the key's default value
    wxString data;
    bool none = false; // REG_NONE marker without data, as in OpenWithProgids
};

// A command line that starts `exe`: command("C:\\TView.exe", "--batch \"%1\"") is "\"C:\\TView.exe\" --batch \"%1\"".
wxString command(const wxString &exe, const wxString &arguments);
// An icon reference to the first icon of `exe`.
wxString icon(const wxString &exe);

#ifdef __WINDOWS__
void write(const std::vector<Value> &values); // throws TViewError
bool exists(const wxString &key);
// Removes `key` with everything below it; a missing key is fine. Throws TViewError.
void remove(const wxString &key);
#endif

} // namespace WindowsRegistry
