#include "FileAssociations.h"
#include "DesktopEntry.h"
#include "Subprocess.h"
#include "core/Errors.h"
#include "core/Text.h"

#include <wx/ffile.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>

namespace FileAssociations {
namespace {
const char *const desktopId = "tview.desktop";

wxString userApplications() { return DesktopEntry::dataHome() + "/applications"; }

bool installedSystemWide() {
    // An AppImage may list its own share folder, which the file manager cannot use.
    wxString appDir;
    wxGetEnv("APPDIR", &appDir);
    const wxString appRoot = appDir.empty() ? wxString() : Text::cleanPath(appDir) + "/";
    for (const wxString &dir : DesktopEntry::dataDirs()) {
        const wxString clean = Text::cleanPath(dir);
        if (!appRoot.empty() && (clean + "/").StartsWith(appRoot)) continue;
        if (wxFileName::FileExists(clean + "/applications/" + desktopId)) return true;
    }
    return false;
}

wxString readAll(const wxString &path) {
    wxFFile file(path, "rb");
    wxString text;
    if (!file.IsOpened() || !file.ReadAll(&text, wxConvUTF8)) return {};
    return text;
}

// The icons of an installed tree or an AppImage (usr/bin/tview next to usr/share/icons), for the menu entry.
void installIcons() {
    const wxString source = Text::cleanPath(wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath() + "/../share/icons/hicolor");
    const wxString target = DesktopEntry::dataHome() + "/icons/hicolor";
    for (int size : {16, 32, 48, 64, 128, 256, 512}) {
        const wxString folder = wxString::Format("%dx%d/apps", size, size);
        const wxString from = source + "/" + folder + "/tview.png", to = target + "/" + folder + "/tview.png";
        if (!wxFileName::FileExists(from) || wxFileName::FileExists(to)) continue;
        if (wxFileName::Mkdir(target + "/" + folder, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) wxCopyFile(from, to);
    }
}

// xdg-mime names the application by its desktop file, so one has to exist for TView.
void ensureDesktopFile() {
    if (installedSystemWide()) return;
    const wxString path = userApplications() + "/" + desktopId;
    const wxString content = linuxDesktopEntry(DesktopEntry::launcher(), linuxMimeTypes(supported()));
    if (wxFileName::FileExists(path) && readAll(path) == content) return;
    wxTempFile file;
    if (!wxFileName::Mkdir(userApplications(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL) || !file.Open(path) ||
        !file.Write(content, wxConvUTF8) || !file.Commit())
        throw TViewError(K("TView 데스크톱 항목을 만들 수 없습니다: ") + path);
    installIcons();
    Subprocess::run({"update-desktop-database", userApplications()});
}

wxString appName(const wxString &id) {
    if (id.empty()) return {};
    std::vector<wxString> folders = {DesktopEntry::dataHome()};
    for (const wxString &dir : DesktopEntry::dataDirs()) folders.push_back(dir);
    for (const wxString &folder : folders) {
        const wxString path = folder + "/applications/" + id;
        if (!wxFileName::FileExists(path)) continue;
        const wxString name = DesktopEntry::value(path, "Name");
        if (!name.empty()) return name;
        break;
    }
    wxString bare = id;
    bare.Replace(".desktop", "");
    return bare;
}

std::vector<CurrentApp> query(const std::vector<AssociationFormat> &formats) {
    // xdg-mime is a shell script and slow, so the queries run side by side.
    std::vector<std::vector<wxString>> commands;
    for (const AssociationFormat &format : formats) commands.push_back({"xdg-mime", "query", "default", format.mimeType});
    std::vector<CurrentApp> apps;
    for (const Subprocess::Result &result : Subprocess::runAll(commands)) {
        if (!result.ok()) {
            apps.push_back({});
            continue;
        }
        const wxString id = result.text().BeforeFirst('\n').Strip(wxString::both);
        apps.push_back({appName(id), id == desktopId});
    }
    return apps;
}

void associate(const AssociationFormat &format) {
    ensureDesktopFile();
    std::vector<wxString> arguments = {"xdg-mime", "default", desktopId};
    for (const wxString &type : linuxMimeTypes({format})) arguments.push_back(type);
    const Subprocess::Result result = Subprocess::run(arguments);
    if (!result.started) throw TViewError(K("xdg-mime을 찾을 수 없습니다. xdg-utils를 설치하세요."));
    if (!result.ok()) throw TViewError(K("xdg-mime이 기본 앱을 바꾸지 못했습니다."));
}
} // namespace

Backend systemBackend() { return {query, associate, {}}; }

} // namespace FileAssociations
