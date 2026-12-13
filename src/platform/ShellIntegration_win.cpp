#include "ShellIntegration.h"
#include "core/Errors.h"

#include <wx/stdpaths.h>
#include <algorithm>

#include <wx/msw/wrapwin.h>
#include <shlobj.h>
#include <wx/msw/winundef.h>

namespace ShellIntegration {

bool supported() { return true; }

bool isInstalled() {
    const std::vector<wxString> keys = windowsKeys();
    return std::all_of(keys.begin(), keys.end(), [](const wxString &key) { return WindowsRegistry::exists(key + "\\command"); });
}

void install() {
    WindowsRegistry::write(windowsValues(wxStandardPaths::Get().GetExecutablePath()));
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void uninstall() {
    for (const wxString &key : windowsKeys()) WindowsRegistry::remove(key);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

wxString description() { return K("탐색기 우클릭 메뉴에 ‘TView로 일괄 처리’ 표시"); }

} // namespace ShellIntegration
