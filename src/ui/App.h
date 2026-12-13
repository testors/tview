#pragma once

#include <wx/app.h>
#include <wx/string.h>
#include <memory>
#include <vector>

class ViewerFrame;
class BatchWindow;
class SingleInstance;
class wxMenuBar;
class wxWindow;

// The application: viewer and batch windows, the command line, single-instance forwarding,
// Finder open events and the macOS menu bar.
class App : public wxApp {
public:
    App();
    ~App() override;
    bool OnInit() override;
    int OnExit() override;
#ifdef __WXOSX__
    void MacOpenFiles(const wxArrayString &files) override;
    void MacReopenApp() override;
#endif

    ViewerFrame *newWindow();
    // The active viewer, or a new one when none is open.
    ViewerFrame *active();
    // Opens in the active viewer and brings it forward; with no paths, only brings it forward.
    void open(const std::vector<wxString> &paths);
    BatchWindow *showBatch(const std::vector<wxString> &paths);
    void chooseBatchInputs(wxWindow *parent);
    const std::vector<ViewerFrame *> &windows() const { return windows_; }

private:
    void buildMenuBar();
    std::vector<ViewerFrame *> windows_;
    std::vector<BatchWindow *> batches_;
    std::unique_ptr<SingleInstance> instance_;
};

wxDECLARE_APP(App);
