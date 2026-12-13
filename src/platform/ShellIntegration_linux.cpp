#include "ShellIntegration.h"
#include "DesktopEntry.h"
#include "core/Errors.h"

#include <wx/file.h>
#include <wx/filename.h>
#include <algorithm>
#include <sys/stat.h>

namespace ShellIntegration {
namespace {
std::vector<File> files() { return linuxFiles(DesktopEntry::launcher(), DesktopEntry::dataHome()); }
} // namespace

bool supported() { return true; }

bool isInstalled() {
    const std::vector<File> list = files();
    return std::all_of(list.begin(), list.end(), [](const File &file) { return wxFileName::FileExists(file.path); });
}

void install() {
    for (const File &file : files()) {
        wxTempFile out;
        if (!wxFileName::Mkdir(wxFileName(file.path).GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL) || !out.Open(file.path) ||
            !out.Write(file.content, wxConvUTF8) || !out.Commit())
            throw TViewError(wxString::Format(K("‘%s’ 파일을 만들 수 없습니다."), file.path));
        // Dolphin and Nautilus run only executable service menus and scripts.
        chmod(file.path.fn_str(), file.executable ? 0755 : 0644);
    }
}

void uninstall() {
    for (const File &file : files())
        if (wxFileName::FileExists(file.path) && !wxRemoveFile(file.path))
            throw TViewError(wxString::Format(K("‘%s’ 파일을 지울 수 없습니다."), file.path));
}

wxString description() { return K("파일 관리자 우클릭 메뉴에 ‘TView로 일괄 처리’ 표시 (Dolphin, Nemo, Nautilus 스크립트)"); }

} // namespace ShellIntegration
