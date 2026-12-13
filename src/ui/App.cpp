#include "App.h"
#include "BatchWindow.h"
#include "AppIcons.h"
#include "MenuBar.h"
#include "ViewerFrame.h"
#include "core/Errors.h"
#include "core/Formats.h"
#include "core/Housekeeping.h"
#include "core/Text.h"
#include "platform/Platform.h"
#include "platform/SingleInstance.h"
#include "ui/FileAssociationDialog.h"

#include <wx/cmdline.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/iconbndl.h>
#include <wx/image.h>
#include <wx/log.h>
#include <wx/menu.h>
#include <wx/mstream.h>
#include <wx/stdpaths.h>
#include <thread>


bool App::OnInit() {
    SetAppName("TView");
    SetVendorName("TView");
    SetAppDisplayName("TView");
    wxInitAllImageHandlers();
    // TView reports failures in its own words. wx's log messages (such as "can't create file" when a
    // name is taken and TView picks another) go to stderr instead of modal error dialogs.
    delete wxLog::SetActiveTarget(new wxLogStderr);

    std::vector<wxString> paths;
    bool batch = false;
    for (int i = 1; i < argc; ++i) {
        const wxString argument = argv[i];
        if (argument == "--batch") batch = true;
        else if (!argument.StartsWith("--") && !argument.StartsWith("-psn") && wxFileName::Exists(argument)) paths.push_back(Text::cleanPath(argument));
    }

    // Explorer and file managers start a new process for each opened file; hand it to the running one.
    instance_ = std::make_unique<SingleInstance>();
    if (instance_->forward(paths, batch)) return false;
    instance_->listen();
    instance_->onOpen = [this](const std::vector<wxString> &requested) { open(requested); };
    instance_->onBatch = [this](const std::vector<wxString> &requested) {
        if (requested.empty()) chooseBatchInputs(nullptr);
        else showBatch(requested);
    };
    // The Finder service "TView로 일괄 처리" (macOS only; nothing elsewhere).
    Platform::setBatchServiceHandler([this](const std::vector<wxString> &selection) { showBatch(selection); });
#ifdef __WXOSX__
    buildMenuBar();
#endif

    if (batch) {
        // Merged with the other processes Explorer starts for the same selection.
        instance_->submit(paths, true);
    } else {
        ViewerFrame *viewer = newWindow();
        if (!paths.empty()) viewer->open(paths);
        FirstRun::offerFileAssociations(viewer);
    }
    std::thread([] { TemporaryFiles::purge(); }).detach();
    return true;
}

App::App() = default;
App::~App() = default;

int App::OnExit() {
    instance_.reset();
    return wxApp::OnExit();
}

static wxIconBundle appIcons() {
    wxIconBundle icons;
    for (const auto &png : tviewIcons()) {
        wxMemoryInputStream stream(png.first, png.second);
        wxImage image(stream, wxBITMAP_TYPE_PNG);
        if (!image.IsOk()) continue;
        wxIcon icon;
        icon.CopyFromBitmap(wxBitmap(image));
        icons.AddIcon(icon);
    }
    return icons;
}

ViewerFrame *App::newWindow() {
    auto *viewer = new ViewerFrame;
    static const wxIconBundle icons = appIcons();
    viewer->SetIcons(icons);
    windows_.push_back(viewer);
    viewer->onClosed = [this, viewer] { windows_.erase(std::remove(windows_.begin(), windows_.end(), viewer), windows_.end()); };
    viewer->createWindow = [this] { newWindow(); };
    viewer->chooseBatch = [this, viewer] { chooseBatchInputs(viewer); };
    // Later windows cascade from the previous one.
    if (windows_.size() > 1) viewer->Move(windows_[windows_.size() - 2]->GetPosition() + viewer->FromDIP(wxPoint(28, 28)));
    viewer->Show();
    return viewer;
}

ViewerFrame *App::active() {
    for (ViewerFrame *viewer : windows_)
        if (viewer->IsActive()) return viewer;
    return windows_.empty() ? newWindow() : windows_.back();
}

void App::open(const std::vector<wxString> &paths) {
    ViewerFrame *viewer = active();
    if (viewer->IsIconized()) viewer->Iconize(false);
    viewer->Show();
    viewer->Raise();
    if (!paths.empty()) viewer->open(paths);
}

BatchWindow *App::showBatch(const std::vector<wxString> &paths) {
    auto *batch = new BatchWindow(paths);
    batches_.push_back(batch);
    batch->onClosed = [this, batch] { batches_.erase(std::remove(batches_.begin(), batches_.end(), batch), batches_.end()); };
    batch->Show();
    batch->Raise();
    return batch;
}

void App::chooseBatchInputs(wxWindow *parent) {
    // Images and folders together: a file dialog for images, or a folder dialog when cancelled.
    wxFileDialog dialog(parent, K("일괄 처리할 이미지 또는 폴더"), {}, {}, Formats::dialogWildcard(), wxFD_OPEN | wxFD_FILE_MUST_EXIST | wxFD_MULTIPLE);
    if (dialog.ShowModal() != wxID_OK) return;
    wxArrayString chosen;
    dialog.GetPaths(chosen);
    if (!chosen.empty()) showBatch(std::vector<wxString>(chosen.begin(), chosen.end()));
}

#ifdef __WXOSX__
void App::MacOpenFiles(const wxArrayString &files) {
    std::vector<wxString> paths;
    for (const wxString &file : files) paths.push_back(Text::cleanPath(file));
    // Finder may send files before OnInit made a window; open() makes one.
    if (instance_) instance_->submit(paths, false);
    else open(paths);
}

void App::MacReopenApp() {
    if (windows_.empty()) newWindow();
    else open({});
}

// The macOS menu bar, filled from the active viewer whenever a menu opens.
void App::buildMenuBar() {
    wxMenuBar::MacSetCommonMenuBar(MenuBar::create([this](bool create) -> ViewerFrame * {
        if (windows_.empty()) return create ? newWindow() : nullptr;
        return active();
    }));
}
#endif
