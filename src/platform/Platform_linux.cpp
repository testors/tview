#include "Platform.h"
#include "DesktopEntry.h"
#include "FreedesktopTrash.h"
#include "Subprocess.h"
#include "core/Errors.h"
#include "core/Text.h"

#include <wx/app.h>
#include <wx/ffile.h>
#include <wx/filename.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace Platform {
namespace {

enum class Desktop { Gnome, Kde, Xfce, Cinnamon, Mate, Other };

wxString environment(const char *name) {
    wxString value;
    return wxGetEnv(name, &value) ? value : wxString();
}

Desktop desktop() {
    wxString names = environment("XDG_CURRENT_DESKTOP");
    if (names.empty()) names = environment("DESKTOP_SESSION");
    wxArrayString list = wxStringTokenize(names.Lower(), ":", wxTOKEN_STRTOK);
    const auto has = [&](const char *name) { return list.Index(name) != wxNOT_FOUND; };
    if (has("kde") || has("plasma")) return Desktop::Kde;
    if (has("xfce")) return Desktop::Xfce;
    if (has("x-cinnamon") || has("cinnamon")) return Desktop::Cinnamon;
    if (has("mate")) return Desktop::Mate;
    if (has("gnome") || has("unity") || has("ubuntu") || has("budgie") || has("pantheon") || has("gnome-classic") || has("gnome-flashback"))
        return Desktop::Gnome;
    return Desktop::Other;
}

// File names as bytes: the file system encoding, UTF-8 on any current system.
std::string native(const wxString &path) {
    const wxCharBuffer buffer = path.fn_str();
    if (buffer.data() && (*buffer.data() || path.empty())) return buffer.data();
    return path.utf8_string();
}

wxString fromNative(const std::string &path) {
    wxString text(path.c_str(), *wxConvFileName);
    if (text.empty() && !path.empty()) text = wxString::FromUTF8(path.c_str());
    if (text.empty() && !path.empty()) text = wxString::From8BitData(path.c_str());
    return text;
}

wxString fileUri(const wxString &path) { return "file://" + wxString::FromUTF8(FreedesktopTrash::encodePath(native(path)).c_str()); }

wxString localPath(const wxString &value) {
    if (!value.StartsWith("file://")) return value;
    return fromNative(FreedesktopTrash::decodePath(value.Mid(7).utf8_string()));
}

// gsettings prints strings as GVariant text: 'file:///home/me/a.jpg'.
wxString gsettingsPath(const wxString &schema, const wxString &key) {
    const Subprocess::Result out = Subprocess::run({"gsettings", "get", schema, key});
    if (!out.ok()) return {};
    wxString value = out.text().Strip(wxString::both);
    if (value.length() >= 2 && value.StartsWith("'") && value.EndsWith("'")) value = value.Mid(1, value.length() - 2);
    return localPath(value);
}

std::vector<wxString> xfceImageProperties() {
    const Subprocess::Result out = Subprocess::run({"xfconf-query", "-c", "xfce4-desktop", "-l"});
    std::vector<wxString> properties;
    wxStringTokenizer lines(out.text(), "\n", wxTOKEN_STRTOK);
    while (lines.HasMoreTokens()) {
        const wxString line = lines.GetNextToken().Strip(wxString::both);
        if (line.EndsWith("/last-image")) properties.push_back(line);
    }
    return properties;
}

wxString jsonString(const wxString &text) {
    wxString out = "\"";
    for (wxUniChar c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c.GetValue() < 0x20) {
            out += wxString::Format("\\u%04x", unsigned(c.GetValue()));
        } else {
            out += c;
        }
    }
    return out + "\"";
}

bool setPlasmaWallpaper(const wxString &path, const wxString &uri) {
    // Plasma 5.24 and later.
    if (Subprocess::run({"plasma-apply-wallpaperimage", path}).ok()) return true;
    // The URL goes through JSON so that quotes and backslashes in the path stay literal.
    const wxString script = "var url = " + jsonString(uri) +
                            ";"
                            "var all = desktops();"
                            "for (var i = 0; i < all.length; i++) {"
                            "  var d = all[i];"
                            "  d.wallpaperPlugin = 'org.kde.image';"
                            "  d.currentConfigGroup = ['Wallpaper', 'org.kde.image', 'General'];"
                            "  d.writeConfig('Image', url);"
                            "}";
    return Subprocess::run({"dbus-send", "--session", "--print-reply", "--dest=org.kde.plasmashell", "--type=method_call",
                            "/PlasmaShell", "org.kde.PlasmaShell.evaluateScript", "string:" + script})
        .ok();
}

// ---- freedesktop.org trash

bool statPath(const std::string &path, struct stat &info) { return lstat(path.c_str(), &info) == 0; }

std::string parentOf(const std::string &path) {
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) return "/";
    return path.substr(0, slash);
}

// The device of `path`, or of its nearest existing ancestor.
dev_t deviceOf(std::string path) {
    struct stat info;
    while (!statPath(path, info)) {
        if (path == "/") return 0;
        path = parentOf(path);
    }
    return info.st_dev;
}

// The mount point holding `path`: the highest ancestor on the same device.
std::string topDirectory(const std::string &path, dev_t device) {
    std::string dir = parentOf(path);
    while (dir != "/") {
        struct stat info;
        const std::string up = parentOf(dir);
        if (!statPath(up, info) || info.st_dev != device) break;
        dir = up;
    }
    return dir;
}

bool makeDirectory(const std::string &path) { return mkdir(path.c_str(), 0700) == 0 || errno == EEXIST; }

bool makeDirectories(const std::string &path) {
    if (path.empty() || path == "/") return true;
    struct stat info;
    if (statPath(path, info)) return S_ISDIR(info.st_mode);
    return makeDirectories(parentOf(path)) && makeDirectory(path);
}

// A trash folder of the current user: a real directory, not a link, owned by the user.
bool usable(const std::string &path) {
    struct stat info;
    return statPath(path, info) && S_ISDIR(info.st_mode) && info.st_uid == getuid();
}

// $topdir/.Trash/$uid when the administrator prepared a sticky $topdir/.Trash, else $topdir/.Trash-$uid.
std::string topTrash(const std::string &topdir) {
    const std::string base = topdir == "/" ? "" : topdir;
    const std::string uid = std::to_string(getuid());
    struct stat info;
    const std::string shared = base + "/.Trash";
    if (statPath(shared, info) && S_ISDIR(info.st_mode) && (info.st_mode & S_ISVTX)) {
        const std::string own = shared + "/" + uid;
        if (makeDirectory(own) && usable(own)) return own;
    }
    const std::string own = base + "/.Trash-" + uid;
    if (makeDirectory(own) && usable(own)) return own;
    return {};
}

std::string now() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
    localtime_r(&t, &local);
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%S", &local);
    return text;
}

[[noreturn]] void trashFailed(const wxString &name, int error) {
    throw TViewError(wxString::Format(K("‘%s’ 파일을 휴지통으로 옮길 수 없습니다: %s"), name, wxString(std::strerror(error))));
}

} // namespace

void revealInFileManager(const wxString &path) {
    const wxString absolute = Text::cleanPath(path);
    const wxString folder = Text::parentFolder(absolute);
    // org.freedesktop.FileManager1 selects the file in Nautilus, Dolphin, Nemo, Caja and Thunar. Starting the
    // file manager over D-Bus can take a moment, so the call runs aside; without it the folder opens.
    const std::vector<wxString> call = {"dbus-send", "--session", "--print-reply", "--reply-timeout=5000",
                                        "--dest=org.freedesktop.FileManager1", "--type=method_call",
                                        "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1.ShowItems",
                                        "array:string:" + fileUri(absolute), "string:"};
    std::thread([call, folder] {
        if (Subprocess::run(call, 6000).ok()) return;
        if (wxTheApp) wxTheApp->CallAfter([folder] { openFolder(folder); });
    }).detach();
}

wxString fileManagerName() { return K("파일 관리자"); }

wxString moveToTrash(const wxString &path) {
    const wxString clean = Text::cleanPath(path);
    const wxString name = Text::lastComponent(clean);
    const std::string file = native(clean);
    struct stat info;
    if (!statPath(file, info)) trashFailed(name, errno);

    std::string trash, original;
    const std::string home = native(DesktopEntry::dataHome());
    if (deviceOf(home) == info.st_dev) {
        trash = home + "/Trash";
        original = file;
        if (!makeDirectories(trash)) trashFailed(name, errno);
    } else {
        const std::string topdir = topDirectory(file, info.st_dev);
        trash = topTrash(topdir);
        // Paths in a top directory trash are relative to it, so they stay right when the disk mounts elsewhere.
        original = topdir == "/" ? file.substr(1) : file.substr(topdir.size() + 1);
    }
    if (trash.empty())
        throw TViewError(wxString::Format(K("‘%s’ 파일이 있는 디스크에는 휴지통을 만들 수 없습니다."), name));
    if (!makeDirectory(trash + "/files") || !makeDirectory(trash + "/info")) trashFailed(name, errno);

    const std::string base = native(name);
    for (int attempt = 0; attempt < 10000; ++attempt) {
        const std::string candidate = native(FreedesktopTrash::candidateName(fromNative(base), attempt));
        const std::string infoPath = trash + "/info/" + candidate + ".trashinfo";
        // Creating the info file first reserves the name against other programs trashing at the same time.
        const int fd = open(infoPath.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        if (fd < 0) {
            if (errno == EEXIST) continue;
            trashFailed(name, errno);
        }
        const std::string target = trash + "/files/" + candidate;
        struct stat existing;
        if (statPath(target, existing)) {
            close(fd);
            unlink(infoPath.c_str());
            continue;
        }
        const std::string text = FreedesktopTrash::infoText(original, now());
        const bool written = write(fd, text.data(), text.size()) == ssize_t(text.size());
        close(fd);
        if (!written || rename(file.c_str(), target.c_str()) != 0) {
            const int error = written ? errno : EIO;
            unlink(infoPath.c_str());
            trashFailed(name, error);
        }
        return fromNative(target);
    }
    trashFailed(name, EEXIST);
}

void forgetTrashed(const wxString &trashedPath) {
    const wxString info = FreedesktopTrash::infoPathFor(Text::cleanPath(trashedPath));
    if (!info.empty() && wxFileName::FileExists(info)) wxRemoveFile(info);
}

bool isInTrash(const wxString &path) { return FreedesktopTrash::isTrashedPath(Text::cleanPath(path)); }

void setWallpaper(const wxString &file) {
    const wxString path = Text::cleanPath(file);
    const wxString uri = fileUri(path);
    bool ok = false;
    switch (desktop()) {
    case Desktop::Gnome: {
        const wxString schema = "org.gnome.desktop.background";
        ok = Subprocess::run({"gsettings", "set", schema, "picture-uri", uri}).ok();
        // GNOME 42 and later show this one in dark mode; older versions have no such key.
        if (ok) Subprocess::run({"gsettings", "set", schema, "picture-uri-dark", uri});
        break;
    }
    case Desktop::Cinnamon:
        ok = Subprocess::run({"gsettings", "set", "org.cinnamon.desktop.background", "picture-uri", uri}).ok();
        break;
    case Desktop::Mate:
        ok = Subprocess::run({"gsettings", "set", "org.mate.background", "picture-filename", path}).ok();
        break;
    case Desktop::Xfce: {
        // One property per monitor and workspace.
        const std::vector<wxString> properties = xfceImageProperties();
        ok = !properties.empty();
        for (const wxString &property : properties)
            ok = Subprocess::run({"xfconf-query", "-c", "xfce4-desktop", "-p", property, "-s", path}).ok() && ok;
        break;
    }
    case Desktop::Kde:
        ok = setPlasmaWallpaper(path, uri);
        break;
    case Desktop::Other:
        throw TViewError(K("이 데스크톱 환경에서는 바탕 화면을 설정할 수 없습니다."));
    }
    if (!ok) throw TViewError(K("바탕 화면을 설정할 수 없습니다."));
}

std::set<wxString> currentWallpapers() {
    std::set<wxString> paths;
    const auto add = [&](const wxString &path) {
        if (!path.empty() && wxIsAbsolutePath(path)) paths.insert(Text::cleanPath(path));
    };
    switch (desktop()) {
    case Desktop::Gnome:
        add(gsettingsPath("org.gnome.desktop.background", "picture-uri"));
        add(gsettingsPath("org.gnome.desktop.background", "picture-uri-dark"));
        break;
    case Desktop::Cinnamon:
        add(gsettingsPath("org.cinnamon.desktop.background", "picture-uri"));
        break;
    case Desktop::Mate:
        add(gsettingsPath("org.mate.background", "picture-filename"));
        break;
    case Desktop::Xfce:
        for (const wxString &property : xfceImageProperties())
            add(Subprocess::run({"xfconf-query", "-c", "xfce4-desktop", "-p", property}).text().Strip(wxString::both));
        break;
    case Desktop::Kde: {
        wxString config = environment("XDG_CONFIG_HOME");
        if (config.empty()) config = wxGetHomeDir() + "/.config";
        wxFFile file(config + "/plasma-org.kde.plasma.desktop-appletsrc", "rb");
        wxString text;
        if (!file.IsOpened() || !file.ReadAll(&text, wxConvUTF8)) break;
        wxStringTokenizer lines(text, "\n", wxTOKEN_STRTOK);
        while (lines.HasMoreTokens()) {
            const wxString line = lines.GetNextToken().Strip(wxString::both);
            if (line.StartsWith("Image=")) add(localPath(line.Mid(6)));
        }
        break;
    }
    case Desktop::Other:
        break;
    }
    return paths;
}

void openWithApplication(const wxString &application, const wxString &file) {
    const wxString fileName = Text::lastComponent(application);
    if (!wxFileName::Exists(application)) throw TViewError(wxString::Format(K("‘%s’ 앱을 찾을 수 없습니다."), fileName));
    if (application.Lower().EndsWith(".desktop")) {
        wxString name = DesktopEntry::value(application, "Name");
        if (name.empty()) name = wxFileName(application).GetName();
        const wxString exec = DesktopEntry::value(application, "Exec");
        if (exec.Strip(wxString::both).empty()) throw TViewError(wxString::Format(K("‘%s’의 실행 명령을 찾을 수 없습니다."), name));
        const std::vector<wxString> arguments = DesktopEntry::execArguments(exec, {file});
        if (arguments.empty() || !Subprocess::startDetached(arguments, DesktopEntry::value(application, "Path")))
            throw TViewError(wxString::Format(K("‘%s’ 앱을 실행할 수 없습니다."), name));
        return;
    }
    if (!wxFileName::IsFileExecutable(application))
        throw TViewError(wxString::Format(K("‘%s’은(는) 실행할 수 있는 파일이 아닙니다."), fileName));
    if (!Subprocess::startDetached({Text::cleanPath(application), file}))
        throw TViewError(wxString::Format(K("‘%s’ 앱을 실행할 수 없습니다."), fileName));
}

wxString applicationsFolder() { return "/usr/share/applications"; }

wxString applicationWildcard() { return K("응용 프로그램 (*.desktop)|*.desktop|모든 파일|*"); }

void setBatchServiceHandler(std::function<void(const std::vector<wxString> &)>) {}

} // namespace Platform
