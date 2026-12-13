#include "BatchWindow.h"
#include "batch/BatchConversion.h"
#include "core/Text.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/gauge.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/slider.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>
#include <algorithm>
#include <climits>

namespace {

constexpr int windowWidth = 500, windowHeight = 514, margin = 20;

wxSizer *row(std::initializer_list<wxWindow *> windows) {
    auto *sizer = new wxBoxSizer(wxHORIZONTAL);
    bool first = true;
    for (wxWindow *window : windows) {
        sizer->Add(window, 0, wxALIGN_CENTER_VERTICAL | (first ? 0 : wxLEFT), 6);
        first = false;
    }
    return sizer;
}

} // namespace

BatchWindow::BatchWindow(const std::vector<wxString> &selection)
    : wxFrame(nullptr, wxID_ANY, K("TView 일괄 처리"), wxDefaultPosition, wxDefaultSize,
              wxDEFAULT_FRAME_STYLE & ~(wxRESIZE_BORDER | wxMAXIMIZE_BOX)),
      selection_(selection) {
    panel_ = new wxPanel(this);
    wxPanel *p = panel_;

    auto *selected = new wxStaticText(p, wxID_ANY, wxString(), wxDefaultPosition, wxDefaultSize,
                                      wxST_ELLIPSIZE_MIDDLE | wxST_NO_AUTORESIZE);
    wxFont title = selected->GetFont();
    title.SetPointSize(title.GetPointSize() + 2);
    title.SetWeight(wxFONTWEIGHT_BOLD);
    selected->SetFont(title);
    selected->SetLabel(selection.size() == 1 ? Text::lastComponent(selection.front())
                                             : wxString::Format(K("선택 항목 %d개"), int(selection.size())));
    wxString tip;
    for (size_t i = 0; i < selection.size() && i < 10; ++i) tip += (i ? "\n" : "") + selection[i];
    selected->SetToolTip(tip);
    // Labels that shorten their text keep one line's height, also while empty.
    selected->SetMinSize(wxSize(windowWidth - 2 * margin, selected->GetTextExtent("Ag").y));

    format_ = new wxChoice(p, wxID_ANY);
    for (const BatchFormat format : BatchFormat::available()) format_->Append(format.name());
    format_->Append(K("원본 형식 유지"));
    format_->SetSelection(0);
    format_->SetName("format");
    resize_ = new wxChoice(p, wxID_ANY);
    for (const wxString &label : BatchOptions::resizeLabels()) resize_->Append(label);
    resize_->SetSelection(0);
    resize_->SetName("resize");
    rotation_ = new wxChoice(p, wxID_ANY);
    for (const wxString &label : BatchOptions::rotationLabels()) rotation_->Append(label);
    rotation_->SetSelection(0);
    rotation_->SetName("rotation");
    pixels_ = new wxTextCtrl(p, wxID_ANY, "1920", wxDefaultPosition, wxSize(68, -1));
    pixels_->SetName("pixels");
    quality_ = new wxSlider(p, wxID_ANY, 85, 1, 100, wxDefaultPosition, wxSize(150, -1));
    quality_->SetName("quality");
    percent_ = new wxStaticText(p, wxID_ANY, "100%");
    percent_->SetMinSize(percent_->GetBestSize());
    shrink_ = new wxCheckBox(p, wxID_ANY, K("작은 이미지는 확대하지 않기"));
    shrink_->SetValue(true);
    shrink_->SetName("shrink");
    gray_ = new wxCheckBox(p, wxID_ANY, K("흑백으로 변환"));
    gray_->SetName("gray");
    stripPSD_ = new wxCheckBox(p, wxID_ANY, K("PSD 문서 메타데이터 제거"));
    stripPSD_->SetName("stripPSD");
    clearRGB_ = new wxCheckBox(p, wxID_ANY, K("완전히 투명한 픽셀의 RGB를 0으로"));
    clearRGB_->SetName("clearRGB");
    quantize_ = new wxCheckBox(p, wxID_ANY, K("PNG 손실 압축 (최대 256색)"));
    quantize_->SetName("quantize");
    stripPSD_->SetToolTip(K("원본 형식 유지에서 적용합니다. 레이어와 색상 프로필을 보존하고 EXIF, XMP, IPTC, 미리보기 등을 제거합니다."));
    clearRGB_->SetToolTip(K("알파가 0인 픽셀의 숨은 색을 검정으로 바꿉니다. PNG는 16비트 정밀도도 유지합니다."));
    quantize_->SetToolTip(K("이 컴퓨터에서 PNG 색상과 투명도를 최대 256색으로 줄입니다. 파일이 작아질 때 적용합니다."));
    recursive_ = new wxCheckBox(p, wxID_ANY, K("하위 폴더 포함"));
    recursive_->SetValue(true);
    recursive_->SetName("recursive");

    format_->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { selectFormat(); });
    resize_->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { updateControls(); });
    quality_->Bind(wxEVT_SLIDER, [this](wxCommandEvent &) { updateControls(); });
    for (wxCheckBox *box : {stripPSD_, clearRGB_, quantize_})
        box->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent &) { selectOptimization(); });

    auto *grid = new wxFlexGridSizer(2, 7, 8);
    auto add = [&](const wxString &label, wxWindow *control, wxSizer *sizer = nullptr) {
        if (label.empty()) grid->AddSpacer(0);
        else grid->Add(new wxStaticText(p, wxID_ANY, label), 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL);
        if (sizer) grid->Add(sizer, 0, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL);
        else grid->Add(control, 0, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL);
    };
    add(K("출력 형식"), format_);
    add(K("품질"), nullptr, row({quality_, percent_}));
    add(K("출력 크기"), nullptr, row({resize_, pixels_, new wxStaticText(p, wxID_ANY, "px")}));
    add({}, shrink_);
    add(K("추가 처리"), rotation_);
    add({}, gray_);
    add(K("이미지 최적화"), stripPSD_);
    add({}, clearRGB_);
    add({}, quantize_);
    add(K("폴더 탐색"), recursive_);

    hint_ = new wxStaticText(p, wxID_ANY, wxString());
    wxFont small = hint_->GetFont();
    small.SetPointSize(std::max(small.GetPointSize() - 1, 8));
    hint_->SetFont(small);
    hint_->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    progress_ = new wxGauge(p, wxID_ANY, 1);
    status_ = new wxStaticText(p, wxID_ANY, wxString(), wxDefaultPosition, wxDefaultSize,
                               wxST_ELLIPSIZE_MIDDLE | wxST_NO_AUTORESIZE);
    status_->SetName("status");
    status_->SetMinSize(wxSize(windowWidth - 2 * margin, status_->GetTextExtent("Ag").y));

    start_ = new wxButton(p, wxID_ANY, K("저장 폴더 선택 후 실행…"));
    stop_ = new wxButton(p, wxID_ANY, K("중단"));
    reveal_ = new wxButton(p, wxID_ANY, K("결과 폴더 열기"));
    errors_ = new wxButton(p, wxID_ANY, K("오류 보기"));
    start_->SetName("start");
    stop_->SetName("stop");
    reveal_->SetName("reveal");
    errors_->SetName("errors");
    start_->SetDefault(); // Return starts, like the macOS app
    start_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { chooseOutput(); });
    stop_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { cancel(); });
    reveal_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { showOutput(); });
    errors_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { showErrors(); });
    auto *buttons = new wxBoxSizer(wxHORIZONTAL);
    buttons->Add(errors_, 0, wxRIGHT, 6);
    buttons->Add(reveal_);
    buttons->AddStretchSpacer();
    buttons->Add(stop_, 0, wxRIGHT, 6);
    buttons->Add(start_);

    auto *root = new wxBoxSizer(wxVERTICAL);
    root->AddSpacer(18);
    root->Add(selected, 0, wxEXPAND | wxLEFT | wxRIGHT, margin);
    root->AddSpacer(16);
    root->Add(grid, 0, wxLEFT | wxRIGHT, margin);
    root->AddSpacer(12);
    root->Add(hint_, 0, wxEXPAND | wxLEFT | wxRIGHT, margin);
    root->AddStretchSpacer();
    root->AddSpacer(12);
    root->Add(progress_, 0, wxEXPAND | wxLEFT | wxRIGHT, margin);
    root->AddSpacer(6);
    root->Add(status_, 0, wxEXPAND | wxLEFT | wxRIGHT, margin);
    root->AddSpacer(8);
    root->Add(buttons, 0, wxEXPAND | wxLEFT | wxRIGHT, margin);
    root->AddSpacer(14);
    panel_->SetSizer(root);
    progress_->Hide();

    Bind(wxEVT_CLOSE_WINDOW, &BatchWindow::onClose, this);
    updateControls();
    const wxSize best = root->GetMinSize();
    SetClientSize(windowWidth, std::max(windowHeight, best.y));
    Centre();
}

BatchWindow::~BatchWindow() {
    destroying_ = true;
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    // The staging folder is gone once the thread has ended.
    const auto waiting = std::move(whenStopped_);
    for (const auto &done : waiting) {
        try {
            if (done) done();
        } catch (...) {
        }
    }
    if (onClosed) {
        const auto closed = std::move(onClosed);
        try {
            closed();
        } catch (...) {
        }
    }
}

bool BatchWindow::isRunning() const { return running_; }

std::optional<BatchFormat> BatchWindow::chosenFormat() const {
    const int index = format_->GetSelection();
    const auto &available = BatchFormat::available();
    if (index >= 0 && size_t(index) < available.size()) return available[size_t(index)];
    return std::nullopt;
}

void BatchWindow::selectFormat() {
    formatExplicit_ = true;
    updateControls();
}

void BatchWindow::selectOptimization() {
    if (!formatExplicit_) {
        const bool optimizing = stripPSD_->GetValue() || clearRGB_->GetValue() || quantize_->GetValue();
        format_->SetSelection(optimizing ? int(format_->GetCount()) - 1 : 0);
    }
    updateControls();
}

void BatchWindow::updateControls() {
    const bool ready = !running_;
    const std::optional<BatchFormat> chosen = chosenFormat();
    format_->Enable(ready);
    resize_->Enable(ready);
    rotation_->Enable(ready);
    quality_->Enable(ready && (!chosen || chosen->isLossy()));
    percent_->SetLabel(wxString::Format("%d%%", quality_->GetValue()));
    pixels_->Enable(ready && resize_->GetSelection() > 0);
    shrink_->Enable(pixels_->IsEnabled());
    gray_->Enable(ready);
    recursive_->Enable(ready);
    stripPSD_->Enable(ready && (!formatExplicit_ || !chosen));
    clearRGB_->Enable(ready && (!formatExplicit_ || chosen != BatchFormat::Jpeg));
    quantize_->Enable(ready && (!formatExplicit_ || !chosen || chosen == BatchFormat::Png));
    if (ready) {
        for (wxCheckBox *box : {stripPSD_, clearRGB_, quantize_})
            if (!box->IsEnabled()) box->SetValue(false);
    }
    stop_->Show(!ready);
    start_->Show(ready);
    reveal_->Show(ready && !lastOutput_.empty());
    errors_->Show(ready && !lastErrors_.empty());
    wxString frames;
    if (!chosen) frames = K("원본 형식을 유지합니다. PSD는 레이어를 보존하며 메타데이터만 정리할 수 있습니다.");
    else if (*chosen == BatchFormat::Gif) frames = K("애니메이션 프레임과 재생 간격을 저장합니다.");
    else if (*chosen == BatchFormat::Tiff) frames = K("여러 프레임은 여러 페이지로 저장합니다.");
    else frames = K("여러 프레임이 있으면 첫 이미지를 저장합니다.");
    const wxString hint = frames + K(" 같은 이름이 있으면 새 파일명에 번호를 붙입니다.");
    if (hintText_ != hint) {
        hintText_ = hint;
        hint_->SetLabel(hint);
        hint_->Wrap(windowWidth - 2 * margin);
    }
    panel_->Layout();
}

void BatchWindow::setStatus(const wxString &text) {
    status_->SetLabel(text);
    status_->SetToolTip(text);
}

std::optional<BatchOptions> BatchWindow::readOptions() {
    BatchOptions options;
    options.format = chosenFormat();
    options.resize = BatchOptions::Resize(std::max(0, resize_->GetSelection()));
    if (options.resize != BatchOptions::Resize::original) {
        long value = 0;
        if (!pixels_->GetValue().Strip(wxString::both).ToLong(&value) || value <= 0 || value > INT_MAX) {
            setStatus(K("크기를 1픽셀 이상으로 입력하세요."));
            pixels_->SetFocus();
            return std::nullopt;
        }
        options.pixels = int(value);
    }
    options.quality = quality_->GetValue() / 100.0;
    options.shrinkOnly = shrink_->GetValue();
    options.rotation = BatchOptions::Rotation(std::max(0, rotation_->GetSelection()));
    options.grayscale = gray_->GetValue();
    options.stripPSDMetadata = stripPSD_->GetValue();
    options.clearTransparentRGB = clearRGB_->GetValue();
    options.quantizePNG = quantize_->GetValue();
    options.includeSubfolders = recursive_->GetValue();
    return options;
}

void BatchWindow::chooseOutput() {
    if (running_) return;
    const std::optional<BatchOptions> options = readOptions();
    if (!options) return;
    const wxString from = !lastOutput_.empty() ? lastOutput_ : selection_.empty() ? wxString() : Text::parentFolder(selection_.front());
    wxDirDialog dialog(this, K("변환 결과를 저장할 폴더"), from, wxDD_DEFAULT_STYLE);
    if (dialog.ShowModal() != wxID_OK || running_ || destroying_) return;
    run(dialog.GetPath(), *options);
}

void BatchWindow::runInto(const wxString &output) {
    if (running_) return;
    if (const std::optional<BatchOptions> options = readOptions()) run(output, *options);
}

void BatchWindow::run(const wxString &output, const BatchOptions &options) {
    if (thread_.joinable()) thread_.join();
    lastErrors_.clear();
    setStatus(K("이미지를 찾는 중…"));
    progress_->SetRange(1);
    progress_->SetValue(0);
    progress_->Show();
    stop_->Enable();
    cancel_ = false;
    running_ = true;
    updateControls();
    thread_ = std::thread([this, selection = selection_, output, options] {
        BatchReport report;
        try {
            report = BatchConversion::run(
                selection, output, options,
                [this](int index, int total, const wxString &name) {
                    CallAfter([this, index, total, name] { updateProgress(index, total, name); });
                },
                &cancel_);
        } catch (...) {
            report = BatchReport();
            report.errors.push_back(K("일괄 처리를 마치지 못했습니다."));
        }
        CallAfter([this, report, output] { finish(report, output); });
    });
}

void BatchWindow::stop(std::function<void()> done) {
    if (!running_) {
        if (done) done();
        return;
    }
    if (done) whenStopped_.push_back(std::move(done));
    cancel();
}

void BatchWindow::finish(const BatchReport &report, const wxString &output) {
    if (thread_.joinable()) thread_.join();
    running_ = false;
    progress_->Hide();
    lastOutput_ = report.written > 0 ? output : wxString();
    lastErrors_ = report.errors;
    if (report.cancelled) setStatus(wxString::Format(K("중단됨 · %d개 저장"), report.written));
    else if (report.written == 0 && report.errors.empty()) setStatus(K("선택 항목에서 처리할 이미지를 찾지 못했습니다."));
    else setStatus(wxString::Format(K("%d개 저장 · 오류 %d개"), report.written, int(report.errors.size())));
    updateControls();
    const auto waiting = std::move(whenStopped_);
    whenStopped_.clear();
    for (const auto &done : waiting) {
        try {
            done();
        } catch (...) {
        }
    }
}

void BatchWindow::updateProgress(int index, int total, const wxString &name) {
    if (!running_) return;
    progress_->SetRange(std::max(1, total));
    progress_->SetValue(std::min(index, total));
    if (!cancel_) setStatus(wxString::Format("%d / %d", index + 1, total) + K(" · ") + name);
}

void BatchWindow::cancel() {
    if (!running_) return;
    cancel_ = true;
    stop_->Enable(false);
    setStatus(K("중단 중…"));
}

void BatchWindow::showOutput() {
    if (!lastOutput_.empty()) wxLaunchDefaultApplication(lastOutput_);
}

void BatchWindow::showErrors() {
    wxDialog dialog(this, wxID_ANY, GetTitle(), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto *heading = new wxStaticText(&dialog, wxID_ANY, wxString::Format(K("처리하지 못한 항목 %d개"), int(lastErrors_.size())));
    wxFont bold = heading->GetFont();
    bold.SetWeight(wxFONTWEIGHT_BOLD);
    heading->SetFont(bold);
    wxString lines;
    for (size_t i = 0; i < lastErrors_.size(); ++i) lines += (i ? "\n" : "") + lastErrors_[i];
    auto *text = new wxTextCtrl(&dialog, wxID_ANY, lines, wxDefaultPosition, wxSize(420, 150),
                                wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP);
    auto *close = new wxButton(&dialog, wxID_OK, K("닫기"));
    close->SetDefault();
    dialog.SetEscapeId(wxID_OK);
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(heading, 0, wxALL, 12);
    sizer->Add(text, 1, wxEXPAND | wxLEFT | wxRIGHT, 12);
    sizer->Add(close, 0, wxALIGN_RIGHT | wxALL, 12);
    dialog.SetSizerAndFit(sizer);
    dialog.CentreOnParent();
    dialog.ShowModal();
}

void BatchWindow::onClose(wxCloseEvent &event) {
    if (running_ && event.CanVeto()) {
        // The default answer, and Escape, keep the batch running.
        wxMessageDialog box(this, K("일괄 처리가 진행 중입니다."), GetTitle(), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
        box.SetYesNoLabels(K("중단하고 닫기"), K("계속 처리"));
        if (box.ShowModal() != wxID_YES) {
            event.Veto();
            return;
        }
        if (running_) {
            // Closes once the staging folder is gone; the batch may finish while the question is open.
            event.Veto();
            stop([this] {
                if (!destroying_) Close();
            });
            return;
        }
    }
    // A forced close while running: the destructor cancels and joins the thread.
    cancel_ = true;
    Destroy();
}
