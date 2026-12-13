#include "FileAssociations.h"
#include "core/Errors.h"

#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <string>

#include <wx/msw/wrapwin.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wx/msw/winundef.h>

namespace FileAssociations {
namespace {
wxString executable() { return wxStandardPaths::Get().GetExecutablePath(); }

wxString assoc(ASSOCSTR what, const wxString &extension) {
    const std::wstring ext = ("." + extension).ToStdWstring();
    const ASSOCF flags = ASSOCF(ASSOCF_INIT_IGNOREUNKNOWN | ASSOCF_NOTRUNCATE);
    DWORD size = 0;
    if (AssocQueryStringW(flags, what, ext.c_str(), nullptr, nullptr, &size) != S_FALSE || size == 0) return {};
    std::wstring buffer(size, L'\0');
    if (FAILED(AssocQueryStringW(flags, what, ext.c_str(), nullptr, &buffer[0], &size))) return {};
    return wxString(buffer.c_str());
}

bool opensWithTView(const wxString &extension) {
    const wxString progId = assoc(ASSOCSTR_PROGID, extension);
    if (progId.Lower().StartsWith("tview.")) return true;
    const wxString exe = wxFileName(executable()).GetFullName().Lower();
    if (progId.Lower() == "applications\\" + exe) return true;
    return wxFileName(assoc(ASSOCSTR_EXECUTABLE, extension)).GetFullName().Lower() == exe;
}

// Windows associates extensions, not types: a row is TView's when all of its extensions are.
std::vector<CurrentApp> query(const std::vector<AssociationFormat> &formats) {
    std::vector<CurrentApp> apps;
    for (const AssociationFormat &format : formats) {
        CurrentApp app{"TView", true};
        for (const wxString &ext : format.extensions) {
            if (opensWithTView(ext)) continue;
            app = {assoc(ASSOCSTR_FRIENDLYAPPNAME, ext), false};
            break;
        }
        apps.push_back(app);
    }
    return apps;
}

void associate(const AssociationFormat &format) { WindowsRegistry::write(windowsValues(executable(), {format})); }

wxString finish(int count) {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    // Since Windows 8 only the user may pick defaults, on the Default Apps page.
    const auto open = [](const wchar_t *uri) { return INT_PTR(ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL)) > 32; };
    if (!open(L"ms-settings:defaultapps?registeredAppUser=TView") && !open(L"ms-settings:defaultapps"))
        return wxString::Format(K("%d개 형식에 TView를 등록했습니다. Windows 설정의 기본 앱에서 TView를 선택하세요."), count);
    return wxString::Format(K("%d개 형식에 TView를 등록했습니다. 열린 Windows 설정에서 TView를 기본 앱으로 선택하세요."), count);
}
} // namespace

Backend systemBackend() { return {query, associate, finish}; }

} // namespace FileAssociations
