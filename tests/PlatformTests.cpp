#include "Test.h"
#include "core/Errors.h"
#include "core/Formats.h"
#include "core/Store.h"
#include "core/Text.h"
#include "platform/DesktopEntry.h"
#include "platform/FileAssociations.h"
#include "platform/FreedesktopTrash.h"
#include "platform/MacService.h"
#include "platform/Platform.h"
#include "platform/ShellIntegration.h"
#include "platform/SingleInstance.h"
#include "ui/FileAssociationDialog.h"

#include <wx/app.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/ffile.h>
#include <wx/filename.h>
#include <wx/frame.h>
#include <wx/scrolwin.h>
#include <wx/stattext.h>
#include <wx/utils.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <thread>

namespace {

wxString uniqueName() {
    static std::atomic<int> counter{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    return wxString::Format("tview-test-%lu-%llx-%d", wxGetProcessId(), static_cast<unsigned long long>(now), counter++);
}

// Runs the event loop, idle processing included (destroyed dialogs go away there), until `done`.
bool pump(const std::function<bool()> &done, int timeoutMs = 5000) {
    return Test::waitFor(
        [&] {
            if (wxTheApp) wxTheApp->ProcessIdle();
            return done();
        },
        timeoutMs);
}

void sleepMs(int ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    pump([&] { return std::chrono::steady_clock::now() >= until; }, ms + 1000);
}

template <typename T> T *withLabel(wxWindow *root, const wxString &label) {
    for (wxWindow *child : root->GetChildren()) {
        if (child->IsTopLevel()) continue;
        if (T *control = dynamic_cast<T *>(child))
            if (control->GetLabelText() == label) return control;
        if (T *found = withLabel<T>(child, label)) return found;
    }
    return nullptr;
}

template <typename T> std::vector<T *> all(wxWindow *root) {
    std::vector<T *> out;
    for (wxWindow *child : root->GetChildren()) {
        if (child->IsTopLevel()) continue;
        if (T *control = dynamic_cast<T *>(child)) out.push_back(control);
        const std::vector<T *> more = all<T>(child);
        out.insert(out.end(), more.begin(), more.end());
    }
    return out;
}

// A dialog owned by `window` and not destroyed yet.
wxDialog *dialogNamed(wxWindow *window, const wxString &name) {
    for (wxWindow *child : window->GetChildren())
        if (auto *dialog = dynamic_cast<wxDialog *>(child))
            if (dialog->GetName() == name && !wxPendingDelete.Member(dialog)) return dialog;
    return nullptr;
}

void click(wxButton *button) {
    wxCommandEvent event(wxEVT_BUTTON, button->GetId());
    event.SetEventObject(button);
    button->GetEventHandler()->ProcessEvent(event);
}

void check(wxCheckBox *box, bool value) {
    box->SetValue(value);
    wxCommandEvent event(wxEVT_CHECKBOX, box->GetId());
    event.SetEventObject(box);
    event.SetInt(value);
    box->GetEventHandler()->ProcessEvent(event);
}

bool hasValue(const std::vector<WindowsRegistry::Value> &values, const wxString &key, const wxString &name, const wxString &data) {
    return std::any_of(values.begin(), values.end(),
                       [&](const WindowsRegistry::Value &v) { return v.key == key && v.name == name && v.data == data; });
}

bool contains(const std::vector<wxString> &list, const wxString &value) { return std::find(list.begin(), list.end(), value) != list.end(); }

std::future<bool> forwardLater(const wxString &name, const std::vector<wxString> &paths, bool batch) {
    // A separate thread, like a separate process: forward() blocks until the primary answers.
    return std::async(std::launch::async, [name, paths, batch] {
        SingleInstance other(name);
        return other.forward(paths, batch);
    });
}

wxString temp(const wxString &name) { return Text::cleanPath(Text::joinPath(wxFileName::GetTempDir(), name)); }

wxString readText(const wxString &path) {
    wxFFile file(path, "rb");
    wxString text;
    if (file.IsOpened()) file.ReadAll(&text, wxConvUTF8);
    return text;
}

void writeText(const wxString &path, const char *utf8) {
    wxFFile file(path, "wb");
    file.Write(wxString::FromUTF8(utf8), wxConvUTF8);
}

wxString execLine(const wxString &content) {
    for (const wxString &line : wxSplit(content, '\n', '\0'))
        if (line.StartsWith("Exec=")) return line.Mid(5);
    return {};
}

const std::vector<wxString> commonTypes = {"image/jpeg", "image/png", "image/gif", "image/webp", "image/heif", "image/avif", "image/tiff", "image/bmp"};

} // namespace

// ---- File association catalog

TEST(Platform, catalogGroupsExtensionsWithCommonFormatsFirst) {
    const std::vector<wxString> images = {"jpg", "jpeg", "jpe", "png", "apng", "gif", "webp", "heic", "heif", "avif", "tif", "tiff",
                                          "bmp", "psd", "psb", "ico", "tga", "dng", "nef", "cr3", "unknownext"};
    const std::vector<AssociationFormat> formats = FileAssociations::catalog(images);
    std::vector<wxString> extensions, types;
    for (const AssociationFormat &format : formats) {
        extensions.insert(extensions.end(), format.extensions.begin(), format.extensions.end());
        CHECK(!contains(types, format.mimeType));
        types.push_back(format.mimeType);
        CHECK(std::is_sorted(format.extensions.begin(), format.extensions.end()));
    }
    std::vector<wxString> unique = extensions;
    std::sort(unique.begin(), unique.end());
    CHECK(std::unique(unique.begin(), unique.end()) == unique.end());
    REQUIRE(formats.size() > 8);
    CHECK_EQ(formats[0].mimeType, wxString("image/jpeg"));
    CHECK(formats[0].extensions == (std::vector<wxString>{"jpe", "jpeg", "jpg"}));
    CHECK_EQ(formats[0].label(), wxString(".jpe, .jpeg, .jpg"));
    CHECK_EQ(formats[1].mimeType, wxString("image/png"));
    CHECK_EQ(formats[2].mimeType, wxString("image/gif"));
    CHECK(!contains(extensions, "unknownext"));
    for (const wxString &archive : Formats::archiveExtensions()) CHECK(contains(extensions, archive));
    bool seenOther = false;
    for (const AssociationFormat &format : formats) {
        const bool common = contains(commonTypes, format.mimeType);
        CHECK(!(common && seenOther));
        seenOther = seenOther || !common;
    }

    const auto formatOf = [&](const wxString &ext) {
        for (const AssociationFormat &format : formats)
            if (contains(format.extensions, ext)) return format;
        return AssociationFormat{};
    };
    CHECK_EQ(formatOf("heic").label(), wxString(".heic, .heif"));
    CHECK_EQ(formatOf("psb").mimeType, wxString("image/vnd.adobe.photoshop"));
    // Comic book archives get rows of their own.
    CHECK_EQ(formatOf("cbz").mimeType, wxString("application/vnd.comicbook+zip"));
    CHECK(formatOf("cbr").extensions == std::vector<wxString>{"cbr"});
    CHECK_EQ(formatOf("rar").mimeType, wxString("application/vnd.rar"));
    CHECK(formatOf("zip").group() == AssociationFormat::Group::Archive);
    CHECK(formatOf("7z").group() == AssociationFormat::Group::Archive);
    CHECK(formatOf("cbz").group() == AssociationFormat::Group::Comic);
    CHECK(formatOf("cb7").group() == AssociationFormat::Group::Comic);
    CHECK(formatOf("png").group() == AssociationFormat::Group::Image);
    CHECK(formatOf("dng").group() == AssociationFormat::Group::Image);
    CHECK_EQ(AssociationFormat::title(AssociationFormat::Group::Comic), K("만화 압축 파일"));
    CHECK_EQ(AssociationFormat::title(AssociationFormat::Group::Archive), K("일반 압축 파일"));

    // The real catalog: every image extension it lists is one this build opens.
    const std::vector<AssociationFormat> real = FileAssociations::supported();
    REQUIRE(!real.empty());
    CHECK_EQ(real.front().mimeType, wxString("image/jpeg"));
    for (const AssociationFormat &format : real)
        for (const wxString &ext : format.extensions) CHECK(Formats::isArchiveExtension(ext) || Formats::isImage("/sample." + ext));
}

TEST(Platform, linuxMimeTypesCoverAliasesAndTheSystemDatabase) {
    const std::vector<wxString> types = FileAssociations::linuxMimeTypes({{"application/vnd.rar", {"rar"}}, {"image/png", {"png"}}});
    REQUIRE(!types.empty());
    CHECK_EQ(types.front(), wxString("application/vnd.rar"));
    CHECK(contains(types, "application/x-rar"));
    CHECK(contains(types, "image/png"));
    CHECK(!contains(types, "inode/directory"));

    // Where shared-mime-info is installed, the type a file manager sees for each extension is covered.
    const wxString globs = "/usr/share/mime/globs2";
    if (!wxFileName::FileExists(globs)) SKIP("no shared-mime-info database");
    std::map<wxString, std::vector<wxString>> system;
    for (const wxString &line : wxSplit(readText(globs), '\n', '\0')) {
        const wxArrayString parts = wxSplit(line, ':', '\0');
        if (parts.size() < 3 || !parts[2].StartsWith("*.")) continue;
        system[parts[2].Mid(2).Lower()].push_back(parts[1]);
    }
    for (const AssociationFormat &format : FileAssociations::supported()) {
        const std::vector<wxString> names = FileAssociations::linuxMimeTypes({format});
        for (const wxString &ext : format.extensions) {
            const auto found = system.find(ext);
            if (found == system.end()) continue; // not in the database: nothing to match
            const bool covered = std::any_of(found->second.begin(), found->second.end(), [&](const wxString &t) { return contains(names, t); });
            if (!covered) Test::fail(__FILE__, __LINE__, ("." + ext + " is " + found->second.front() + ", not " + format.mimeType).utf8_string());
        }
    }
}

// ---- The association dialog

TEST(Platform, onlySelectedTypesChangeAndStoppedRunResumes) {
    std::map<wxString, bool> current = {{"image/jpeg", true}};
    std::vector<wxString> calls;
    bool deny = true;
    FileAssociations::Backend backend;
    backend.current = [&](const std::vector<AssociationFormat> &formats) {
        std::vector<FileAssociations::CurrentApp> apps;
        for (const AssociationFormat &format : formats)
            apps.push_back(current[format.mimeType] ? FileAssociations::CurrentApp{"TView", true} : FileAssociations::CurrentApp{"Preview", false});
        return apps;
    };
    backend.associate = [&](const AssociationFormat &format) {
        calls.push_back(format.mimeType);
        if (deny && format.mimeType == "image/gif") throw TViewError(K("사용자가 취소했습니다."));
        current[format.mimeType] = true;
    };
    FileAssociationDialog dialog(nullptr,
                                 {{"image/jpeg", {"jpeg", "jpg"}},
                                  {"image/png", {"png"}},
                                  {"image/gif", {"gif"}},
                                  {"image/tiff", {"tiff"}},
                                  {"application/zip", {"zip"}}},
                                 backend);
    dialog.Show();
    const auto button = [&](const wxString &text) { return withLabel<wxButton>(&dialog, text); };
    const auto box = [&](const wxString &text) { return withLabel<wxCheckBox>(&dialog, text); };
    wxButton *apply = button(K("선택한 형식 연결"));
    REQUIRE(apply && box(".jpeg, .jpg") && box(".zip") && box(".gif"));
    CHECK(!apply->IsEnabled());
    CHECK(!box(".jpeg, .jpg")->IsEnabled());
    CHECK(box(".jpeg, .jpg")->GetValue());
    CHECK(!box(".zip")->GetValue());
    CHECK(withLabel<wxStaticText>(&dialog, "Preview") != nullptr);

    REQUIRE(button(K("이미지 모두 선택")));
    click(button(K("이미지 모두 선택")));
    REQUIRE(button(K("이미지 선택 해제")));
    click(button(K("이미지 선택 해제")));
    CHECK(!apply->IsEnabled());
    click(button(K("이미지 모두 선택")));
    CHECK(!box(".zip")->GetValue());
    CHECK(apply->IsEnabled());
    CHECK(calls.empty());

    click(apply);
    dialog.requestClose(); // ignored while connecting
    CHECK(dialog.IsShown());
    REQUIRE(pump([&] { return apply->IsEnabled() && calls.size() >= 2; }));
    CHECK(calls == (std::vector<wxString>{"image/png", "image/gif"}));
    CHECK_EQ(dialog.statusText(), K("1개 형식 연결 완료. .gif 연결을 중단했습니다. 사용자가 취소했습니다."));
    CHECK(!box(".png")->IsEnabled());
    CHECK(box(".gif")->IsEnabled() && box(".gif")->GetValue());
    CHECK(box(".tiff")->GetValue());

    deny = false;
    click(apply);
    REQUIRE(pump([&] { return !apply->IsEnabled() && calls.size() == 4 && current["image/tiff"]; }));
    CHECK(calls == (std::vector<wxString>{"image/png", "image/gif", "image/gif", "image/tiff"}));
    CHECK_EQ(dialog.statusText(), K("2개 형식을 연결했습니다."));
    CHECK(current.find("application/zip") == current.end() || !current["application/zip"]);
    REQUIRE(button(K("이미지 모두 선택")));
    CHECK(!button(K("이미지 모두 선택"))->IsEnabled());
    dialog.requestClose();
    CHECK(!dialog.IsShown());
}

TEST(Platform, unverifiedDefaultsLeaveTheChoiceToTheUser) {
    // Windows: TView is registered and the user confirms the default in the system settings.
    std::vector<wxString> calls;
    std::vector<int> finished;
    FileAssociations::Backend backend;
    backend.current = [](const std::vector<AssociationFormat> &formats) {
        return std::vector<FileAssociations::CurrentApp>(formats.size(), {K("사진"), false});
    };
    backend.associate = [&](const AssociationFormat &format) { calls.push_back(format.mimeType); };
    backend.finish = [&](int count) {
        finished.push_back(count);
        return wxString::Format(K("%d개 형식에 등록했습니다."), count);
    };
    FileAssociationDialog dialog(nullptr, {{"image/png", {"png"}}, {"application/zip", {"zip"}}, {"application/vnd.comicbook+zip", {"cbz"}}},
                                 backend);
    dialog.Show();
    wxCheckBox *cbz = withLabel<wxCheckBox>(&dialog, ".cbz");
    wxCheckBox *zip = withLabel<wxCheckBox>(&dialog, ".zip");
    REQUIRE(cbz && zip);
    CHECK(withLabel<wxStaticText>(&dialog, K("만화 압축 파일")) && withLabel<wxStaticText>(&dialog, K("일반 압축 파일")));
    check(cbz, true);
    check(zip, true);
    click(withLabel<wxButton>(&dialog, K("선택한 형식 연결")));
    REQUIRE(pump([&] { return dialog.statusText() == K("2개 형식에 등록했습니다."); }));
    CHECK(calls == (std::vector<wxString>{"application/vnd.comicbook+zip", "application/zip"}));
    CHECK(finished == std::vector<int>{2});
    CHECK(cbz->IsEnabled() && cbz->GetValue());
    CHECK(!withLabel<wxCheckBox>(&dialog, ".png")->GetValue());
    dialog.requestClose();
}

TEST(Platform, firstLaunchAsksOnceAndOpensTheSettings) {
    const wxString key = "didOfferFileAssociations";
    Store::setFlag(key, false);
    auto *window = new wxFrame(nullptr, wxID_ANY, "TView", wxDefaultPosition, wxSize(800, 600));
    window->Show();
    struct Cleanup {
        wxFrame *window;
        ~Cleanup() {
            window->Destroy();
            pump([] { return false; }, 50);
        }
    } cleanup{window};

    FirstRun::offerFileAssociations(window);
    wxDialog *question = dialogNamed(window, "fileAssociationQuestion");
    REQUIRE(question);
    auto *detail = dynamic_cast<wxStaticText *>(question->FindWindow("detail"));
    REQUIRE(detail);
    CHECK(detail->GetLabelText().StartsWith(Platform::fileManagerName()));
    REQUIRE(withLabel<wxButton>(question, K("건너뛰기")));
    click(withLabel<wxButton>(question, K("건너뛰기")));
    CHECK(pump([&] { return !dialogNamed(window, "fileAssociationQuestion"); }));
    CHECK(Store::flag(key, false));
    CHECK(window->IsEnabled());
    sleepMs(50);
    CHECK(!dialogNamed(window, "fileAssociations"));
    FirstRun::offerFileAssociations(window);
    CHECK(!dialogNamed(window, "fileAssociationQuestion"));

    Store::setFlag(key, false);
    FirstRun::offerFileAssociations(window);
    question = dialogNamed(window, "fileAssociationQuestion");
    REQUIRE(question);
    click(withLabel<wxButton>(question, K("파일 형식 선택…")));
    REQUIRE(pump([&] { return dialogNamed(window, "fileAssociations") && !dialogNamed(window, "fileAssociationQuestion"); }));
    CHECK(Store::flag(key, false));
    auto *dialog = dynamic_cast<FileAssociationDialog *>(dialogNamed(window, "fileAssociations"));
    REQUIRE(dialog);
    CHECK(pump([&] { return dialog->IsShown(); }));
    CHECK(dialog->GetSize().x > 450);
    CHECK(dialog->list()->GetClientSize().y > 100);
    wxCheckBox *jpeg = nullptr;
    for (wxCheckBox *box : all<wxCheckBox>(dialog->list()))
        if (box->GetLabelText().Contains(".jpg")) jpeg = box;
    REQUIRE(jpeg);
    CHECK(jpeg->GetPosition().y >= 0 && jpeg->GetPosition().y + jpeg->GetSize().y <= dialog->list()->GetClientSize().y);
    dialog->requestClose();
    CHECK(pump([&] { return !dialogNamed(window, "fileAssociations"); }));
    CHECK(window->IsEnabled());
}

// ---- Registry values, shell entries and desktop files

TEST(Platform, windowsRegistrationOffersOnlySelectedTypes) {
    const wxString exe = "C:\\Users\\me\\AppData\\Local\\Programs\\TView\\TView.exe";
    const std::vector<AssociationFormat> formats = {{"image/jpeg", {"jpeg", "jpg"}}, {"application/vnd.comicbook+zip", {"cbz"}}};
    const auto values = FileAssociations::windowsValues(exe, formats);
    const wxString quoted = "\"C:\\Users\\me\\AppData\\Local\\Programs\\TView\\TView.exe\" ";
    const wxString app = "Software\\Classes\\Applications\\TView.exe";
    CHECK(hasValue(values, "Software\\Classes\\TView.Image\\shell\\open\\command", {}, quoted + "\"%1\""));
    CHECK(hasValue(values, "Software\\Classes\\TView.Archive\\DefaultIcon", {}, exe + ",0"));
    CHECK(hasValue(values, "Software\\Classes\\.jpg\\OpenWithProgids", "TView.Image", {}));
    CHECK(hasValue(values, "Software\\Classes\\.cbz\\OpenWithProgids", "TView.Archive", {}));
    CHECK(hasValue(values, app + "\\SupportedTypes", ".jpeg", {}));
    CHECK(hasValue(values, app + "\\Capabilities\\FileAssociations", ".cbz", "TView.Archive"));
    CHECK(hasValue(values, "Software\\RegisteredApplications", "TView", app + "\\Capabilities"));
    CHECK(hasValue(values, "Software\\Classes\\TView.Image", {}, K("TView 이미지")));
    for (const auto &value : values) {
        CHECK(!value.key.Contains(".png") && value.name != ".png");
        CHECK_EQ(value.none, value.key.EndsWith("\\OpenWithProgids"));
    }

    const auto menu = ShellIntegration::windowsValues(exe);
    for (const wxString &key : ShellIntegration::windowsKeys()) {
        CHECK(hasValue(menu, key, "MUIVerb", K("TView로 일괄 처리")));
        CHECK(hasValue(menu, key, "MultiSelectModel", "Player"));
        CHECK(hasValue(menu, key + "\\command", {}, quoted + "--batch \"%1\""));
    }
    CHECK(contains(ShellIntegration::windowsKeys(), "Software\\Classes\\SystemFileAssociations\\image\\shell\\TViewBatch"));
    CHECK(contains(ShellIntegration::windowsKeys(), "Software\\Classes\\Directory\\shell\\TViewBatch"));
    CHECK_EQ(WindowsRegistry::command("C:/Apps/TView.exe", "x"), wxString("\"C:\\Apps\\TView.exe\" x"));
}

TEST(Platform, linuxEntriesStartTheBatchWithTheSelection) {
    const wxString binary = "/home/me/My Apps/TView-x86_64.AppImage";
    const auto files = ShellIntegration::linuxFiles(binary, "/home/me/.local/share");
    REQUIRE(files.size() == 3);
    const std::vector<wxString> selection = {"/pics/a b.jpg", "/pics/folder"};
    std::vector<wxString> expected = {binary, "--batch"};
    expected.insert(expected.end(), selection.begin(), selection.end());

    CHECK_EQ(files[0].path, wxString("/home/me/.local/share/kio/servicemenus/tview-batch.desktop"));
    CHECK(files[0].executable);
    CHECK(files[0].content.Contains("MimeType=image/*;inode/directory;\n"));
    CHECK(files[0].content.Contains(K("Name=TView로 일괄 처리\n")));
    CHECK(DesktopEntry::execArguments(execLine(files[0].content), selection) == expected);

    CHECK_EQ(files[1].path, K("/home/me/.local/share/nautilus/scripts/TView로 일괄 처리"));
    CHECK(files[1].executable);
    CHECK_EQ(files[1].content, wxString("#!/bin/sh\nexec '/home/me/My Apps/TView-x86_64.AppImage' --batch \"$@\"\n"));

    CHECK_EQ(files[2].path, wxString("/home/me/.local/share/nemo/actions/tview-batch.nemo_action"));
    CHECK(files[2].content.StartsWith("[Nemo Action]\n"));
    CHECK(files[2].content.Contains("Selection=notnone\n"));
    CHECK(files[2].content.Contains("Mimetypes=image/*;inode/directory;\n"));
    CHECK(DesktopEntry::execArguments(execLine(files[2].content), selection) == expected);

    const std::vector<wxString> types = FileAssociations::linuxMimeTypes({{"application/vnd.rar", {"rar"}}, {"image/png", {"png"}}});
    const wxString entry = FileAssociations::linuxDesktopEntry(binary, types);
    wxString joined;
    for (const wxString &type : types) joined += type + ";";
    CHECK(entry.StartsWith("[Desktop Entry]\nType=Application\n"));
    CHECK(entry.Contains("\nMimeType=" + joined + "\n"));
    CHECK(!entry.Contains("inode/directory"));
    std::vector<wxString> opened = {binary};
    opened.insert(opened.end(), selection.begin(), selection.end());
    CHECK(DesktopEntry::execArguments(execLine(entry), selection) == opened);
}

TEST(Platform, linuxShellEntriesInstallIntoDataHome) {
#if defined(__UNIX__) && !defined(__APPLE__)
    wxString saved;
    const bool had = wxGetEnv("XDG_DATA_HOME", &saved);
    const wxString home = Test::tempDir();
    wxSetEnv("XDG_DATA_HOME", home);
    CHECK(!ShellIntegration::isInstalled());
    ShellIntegration::install();
    CHECK(ShellIntegration::isInstalled());
    CHECK(wxFileName::IsFileExecutable(home + "/kio/servicemenus/tview-batch.desktop"));
    CHECK(wxFileName::IsFileExecutable(home + K("/nautilus/scripts/TView로 일괄 처리")));
    CHECK(readText(home + "/nemo/actions/tview-batch.nemo_action").Contains(DesktopEntry::quoteArgument(DesktopEntry::launcher())));
    ShellIntegration::uninstall();
    CHECK(!ShellIntegration::isInstalled());
    CHECK(!wxFileName::FileExists(home + "/kio/servicemenus/tview-batch.desktop"));
    if (had) wxSetEnv("XDG_DATA_HOME", saved);
    else wxUnsetEnv("XDG_DATA_HOME");
#else
    CHECK(ShellIntegration::description().Contains(K("TView로 일괄 처리")));
#ifdef __APPLE__
    CHECK(!ShellIntegration::supported());
#else
    CHECK(ShellIntegration::supported());
#endif
    SKIP("Linux file managers only");
#endif
}

TEST(Platform, desktopEntryQuotingRoundTrips) {
    for (const wxString &argument : {wxString("/usr/bin/tview"), wxString("/opt/My Apps/tview"), wxString("/a\"quote"), wxString("/back\\slash"),
                                     wxString("/cost$HOME"), wxString("/100%/x"), wxString("/tick`x`"), K("/홈/뷰어")}) {
        const wxString exec = DesktopEntry::quoteArgument(argument) + " --open %f";
        CHECK(DesktopEntry::execArguments(exec, {"/f.jpg"}) == (std::vector<wxString>{argument, "--open", "/f.jpg"}));
    }
    CHECK_EQ(DesktopEntry::quoteArgument("/usr/bin/tview"), wxString("/usr/bin/tview"));
    CHECK(DesktopEntry::execArguments("gimp-2.10 %U", {"/a.jpg", "/b.jpg"}) == (std::vector<wxString>{"gimp-2.10", "/a.jpg", "/b.jpg"}));
    CHECK(DesktopEntry::execArguments("krita %i %f", {}) == std::vector<wxString>{"krita"});
    CHECK(DesktopEntry::execArguments("editor --new-window", {"/a.jpg"}) == (std::vector<wxString>{"editor", "--new-window", "/a.jpg"}));

    const wxString file = Text::joinPath(Test::tempDir(), "editor.desktop");
    writeText(file, "[Desktop Entry]\nName=Editor\nName[ko]=편집기\nExec=editor\\s2 %F\n\n[Desktop Action window]\nExec=other\n");
    CHECK_EQ(DesktopEntry::value(file, "Exec"), wxString("editor 2 %F"));
    CHECK_EQ(DesktopEntry::value(file, "Name", "ko_KR.UTF-8"), K("편집기"));
    CHECK_EQ(DesktopEntry::value(file, "Name", "en_US.UTF-8"), wxString("Editor"));
    CHECK_EQ(DesktopEntry::value(file, "Name", "C"), wxString("Editor"));
    CHECK(DesktopEntry::value(file, "Icon").empty());
}

// ---- macOS Launch Services and the Finder service

TEST(Platform, macBackendReadsDefaultsAndNeedsTheBundle) {
#ifdef __APPLE__
    const FileAssociations::Backend backend = FileAssociations::systemBackend();
    const std::vector<AssociationFormat> formats = {{"image/jpeg", {"jpeg", "jpg"}}, {"application/vnd.comicbook+zip", {"cbz"}}};
    const std::vector<FileAssociations::CurrentApp> apps = backend.current(formats);
    REQUIRE(apps.size() == 2);
    // Preview or another viewer opens JPEG on every Mac; the test runner is no app bundle.
    CHECK(!apps[0].name.empty());
    CHECK(!apps[0].isTView);
    CHECK(!backend.finish);
    bool threw = false;
    try {
        backend.associate(formats[0]);
    } catch (const TViewError &error) {
        threw = true;
        CHECK_EQ(error.message, K("파일 연결은 TView.app을 실행한 뒤 설정할 수 있습니다."));
    }
    CHECK(threw);
    for (const wxString &path : Platform::currentWallpapers()) CHECK(wxIsAbsolutePath(path));
#else
    SKIP("macOS Launch Services only");
#endif
}

TEST(Platform, finderServiceHandsTheSelectionToTheBatch) {
#ifdef __APPLE__
    auto received = std::make_shared<std::vector<std::vector<wxString>>>();
    Platform::setBatchServiceHandler([received](const std::vector<wxString> &paths) { received->push_back(paths); });
    REQUIRE(MacService::installed());
    const wxString folder = Test::tempDir();
    const wxString image = Text::joinPath(folder, "a.png");
    writeText(image, "");
    CHECK(MacService::send({image, folder}).empty());
    CHECK(received->empty()); // handed over from the event loop, after Finder's call returns
    REQUIRE(pump([&] { return received->size() == 1; }));
    CHECK(received->front() == (std::vector<wxString>{Text::cleanPath(image), Text::cleanPath(folder)}));

    CHECK_EQ(MacService::send({}), K("처리할 이미지 파일이나 폴더를 선택하세요."));
    Platform::setBatchServiceHandler({});
    sleepMs(50);
    CHECK(received->size() == 1);
#else
    Platform::setBatchServiceHandler([](const std::vector<wxString> &) {}); // does nothing here
    SKIP("macOS Finder service only");
#endif
}

// ---- Single instance

TEST(Platform, forwardsToTheRunningInstance) {
    const wxString name = uniqueName();
    SingleInstance primary(name);
    REQUIRE(primary.listen());
    std::vector<std::vector<wxString>> opened;
    primary.onOpen = [&](const std::vector<wxString> &paths) { opened.push_back(paths); };
    std::future<bool> sent = forwardLater(name, {"relative.jpg"}, false);
    REQUIRE(pump([&] { return opened.size() == 1; }));
    CHECK(sent.get());
    CHECK(opened.front() == std::vector<wxString>{Text::cleanPath("relative.jpg")});

    sent = forwardLater(name, {}, false);
    REQUIRE(pump([&] { return opened.size() == 2; }));
    CHECK(opened.back().empty());
    CHECK(sent.get());

    SingleInstance second(name);
    CHECK(!second.listen());
    SingleInstance nobody(uniqueName());
    CHECK(!nobody.forward({"a.jpg"}, false, 200));
}

TEST(Platform, batchRequestsArrivingTogetherMerge) {
    const wxString name = uniqueName();
    SingleInstance primary(name);
    // Explorer starts one process per selected file; the first becomes the primary.
    CHECK(!primary.forward({temp("a.jpg")}, true, 300));
    std::vector<std::future<bool>> others;
    for (const char *file : {"b.jpg", "c.jpg", "d.jpg"}) others.push_back(forwardLater(name, {temp(file)}, true));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::vector<std::vector<wxString>> batches;
    primary.onBatch = [&](const std::vector<wxString> &paths) { batches.push_back(paths); };
    REQUIRE(primary.listen());
    primary.submit({temp("a.jpg")}, true);
    REQUIRE(pump([&] { return batches.size() == 1; }, 8000));
    for (std::future<bool> &future : others) CHECK(future.get());
    std::vector<wxString> merged = batches.front();
    REQUIRE(!merged.empty());
    CHECK_EQ(merged.front(), temp("a.jpg"));
    std::sort(merged.begin(), merged.end());
    CHECK(merged == (std::vector<wxString>{temp("a.jpg"), temp("b.jpg"), temp("c.jpg"), temp("d.jpg")}));
    sleepMs(SingleInstance::batchMergeMs + 200);
    CHECK(batches.size() == 1);

    // A later request starts a new batch.
    std::future<bool> later = forwardLater(name, {temp("e.jpg")}, true);
    REQUIRE(pump([&] { return batches.size() == 2; }));
    CHECK(batches.back() == std::vector<wxString>{temp("e.jpg")});
    CHECK(later.get());
}

TEST(Platform, staleEndpointIsReplaced) {
#ifdef __WINDOWS__
    SKIP("named pipes vanish with their process");
#else
    const wxString name = uniqueName();
    SingleInstance instance(name);
    // What a crashed primary leaves behind.
    writeText(instance.endpoint(), "");
    REQUIRE(wxFileName::FileExists(instance.endpoint()));
    CHECK(!instance.forward({}, false, 200));
    REQUIRE(instance.listen());
    std::vector<std::vector<wxString>> opened;
    instance.onOpen = [&](const std::vector<wxString> &paths) { opened.push_back(paths); };
    std::future<bool> sent = forwardLater(name, {temp("x.png")}, false);
    REQUIRE(pump([&] { return opened.size() == 1; }));
    CHECK(sent.get());
    CHECK(opened.front() == std::vector<wxString>{temp("x.png")});
#endif
}

// ---- Trash

TEST(Platform, freedesktopTrashBookkeeping) {
    CHECK_EQ(FreedesktopTrash::encodePath("/home/me/a b/\xEC\x82\xAC\xEC\xA7\x84#1.jpg"), std::string("/home/me/a%20b/%EC%82%AC%EC%A7%84%231.jpg"));
    CHECK_EQ(FreedesktopTrash::decodePath("/home/me/a%20b/%EC%82%AC%EC%A7%84%231.jpg"), std::string("/home/me/a b/\xEC\x82\xAC\xEC\xA7\x84#1.jpg"));
    CHECK_EQ(FreedesktopTrash::decodePath("/odd%2"), std::string("/odd%2"));
    CHECK_EQ(FreedesktopTrash::infoText("/home/me/a b.jpg", "2024-05-01T12:30:00"),
             std::string("[Trash Info]\nPath=/home/me/a%20b.jpg\nDeletionDate=2024-05-01T12:30:00\n"));
    CHECK(FreedesktopTrash::isTrashedPath("/home/me/.local/share/Trash/files/a.jpg"));
    CHECK(FreedesktopTrash::isTrashedPath("/media/usb/.Trash-1000/files/a.jpg"));
    CHECK(FreedesktopTrash::isTrashedPath("/media/usb/.Trash/1000/files/a.jpg"));
    CHECK(!FreedesktopTrash::isTrashedPath("/media/usb/.Trash/x/files/a.jpg"));
    CHECK(!FreedesktopTrash::isTrashedPath("/home/me/files/a.jpg"));
    CHECK(!FreedesktopTrash::isTrashedPath("/home/me/Trash/a.jpg"));
    CHECK_EQ(FreedesktopTrash::infoPathFor("/home/me/.local/share/Trash/files/a.jpg"),
             wxString("/home/me/.local/share/Trash/info/a.jpg.trashinfo"));
    CHECK(FreedesktopTrash::infoPathFor("/home/me/a.jpg").empty());
    CHECK_EQ(FreedesktopTrash::candidateName("a.jpg", 0), wxString("a.jpg"));
    CHECK_EQ(FreedesktopTrash::candidateName("a.jpg", 1), wxString("a.2.jpg"));
    CHECK_EQ(FreedesktopTrash::candidateName("folder", 2), wxString("folder.3"));
    CHECK_EQ(FreedesktopTrash::candidateName(".hidden", 1), wxString(".hidden.2"));
}

TEST(Platform, trashAndPutBack) {
    const wxString folder = Test::tempDir();
    const wxString path = Text::joinPath(folder, uniqueName() + ".txt");
    writeText(path, "trash me");
    CHECK(!Platform::isInTrash(path));
    const wxString trashed = Platform::moveToTrash(path);
    if (trashed.empty()) SKIP("this system deleted the file instead of keeping it in a trash");
    CHECK(!wxFileName::FileExists(path));
    REQUIRE(wxFileName::FileExists(trashed));
    CHECK(Platform::isInTrash(trashed));
#if defined(__UNIX__) && !defined(__APPLE__)
    const wxString info = FreedesktopTrash::infoPathFor(trashed);
    REQUIRE(wxFileName::FileExists(info));
    CHECK(readText(info).Contains("Path="));
#elif defined(__WINDOWS__)
    const wxString info = Text::joinPath(wxFileName(trashed).GetPath(), "$I" + wxFileName(trashed).GetFullName().Mid(2));
    CHECK(wxFileName::FileExists(info));
#endif
    // Undo: the file goes back, and the trash forgets it.
    REQUIRE(wxRenameFile(trashed, path, false));
    Platform::forgetTrashed(trashed);
    CHECK(wxFileName::FileExists(path));
    CHECK_EQ(readText(path), wxString("trash me"));
#if defined(__UNIX__) && !defined(__APPLE__) || defined(__WINDOWS__)
    CHECK(!wxFileName::FileExists(info));
#endif
    CHECK_THROWS(Platform::moveToTrash(Text::joinPath(folder, "missing-" + uniqueName())));
}

TEST(Platform, systemNamesAndFolders) {
    CHECK(!Platform::fileManagerName().empty());
    CHECK(Platform::applicationWildcard().Contains("|"));
    CHECK(!Platform::applicationsFolder().empty());
    CHECK_THROWS(Platform::openWithApplication(Text::joinPath(Test::tempDir(), "missing-editor"), "/x.jpg"));
}
