#pragma once

#include "batch/BatchOptions.h"

#include <wx/frame.h>
#include <atomic>
#include <functional>
#include <optional>
#include <thread>
#include <vector>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxCloseEvent;
class wxGauge;
class wxPanel;
class wxSlider;
class wxStaticText;
class wxTextCtrl;

// Converts, resizes and optimizes the selected images and folders into a chosen folder.
// The batch runs on its own thread; the window joins it before it is destroyed.
class BatchWindow : public wxFrame {
public:
    explicit BatchWindow(const std::vector<wxString> &selection); // shows nothing until Show()
    ~BatchWindow() override;
    bool isRunning() const;
    // Cancels a running batch; calls `done` on the main thread once the staging folder is removed (at once if idle).
    void stop(std::function<void()> done);
    std::function<void()> onClosed; // called when the window is destroyed

    // For tests: starts with the options shown, as if `output` was picked in the folder dialog.
    void runInto(const wxString &output);

private:
    std::vector<wxString> selection_;
    wxPanel *panel_;
    wxChoice *format_, *resize_, *rotation_;
    wxTextCtrl *pixels_;
    wxSlider *quality_;
    wxStaticText *percent_, *hint_, *status_;
    wxCheckBox *shrink_, *gray_, *stripPSD_, *clearRGB_, *quantize_, *recursive_;
    wxGauge *progress_;
    wxButton *start_, *stop_, *reveal_, *errors_;
    bool formatExplicit_ = false;
    wxString hintText_;
    wxString lastOutput_;
    std::vector<wxString> lastErrors_;
    bool running_ = false;
    bool destroying_ = false;
    std::atomic<bool> cancel_{false};
    std::thread thread_;
    std::vector<std::function<void()>> whenStopped_;

    std::optional<BatchFormat> chosenFormat() const;
    std::optional<BatchOptions> readOptions();
    void selectFormat();
    void selectOptimization();
    void updateControls();
    void chooseOutput();
    void run(const wxString &output, const BatchOptions &options);
    void updateProgress(int index, int total, const wxString &name);
    void finish(const BatchReport &report, const wxString &output);
    void cancel();
    void showOutput();
    void showErrors();
    void setStatus(const wxString &text);
    void onClose(wxCloseEvent &event);
};
