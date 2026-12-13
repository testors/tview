#include "FileAssociationDialog.h"
#include "core/Errors.h"
#include "core/Store.h"
#include "platform/Platform.h"

#include <wx/app.h>
#include <wx/artprov.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dcscreen.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <algorithm>

// ---- WindowModalDialog

void WindowModalDialog::open(std::function<void(int)> closed) {
    m_closed = std::move(closed);
    m_open = true;
    wxWindow *parent = GetParent() ? wxGetTopLevelParent(GetParent()) : nullptr;
#ifdef __WXOSX__
    if (parent && parent->IsShownOnScreen()) {
        m_sheet = true;
        Bind(wxEVT_WINDOW_MODAL_DIALOG_CLOSED, [this](wxWindowModalDialogEvent &event) { finished(event.GetReturnCode()); });
        ShowWindowModal();
        return;
    }
#endif
    if (parent && parent->IsEnabled()) {
        parent->Disable();
        m_disabled = parent;
    }
    CentreOnParent();
    Show();
    Raise();
}

void WindowModalDialog::close(int id) {
    if (!m_open) {
        Hide();
        return;
    }
    if (m_sheet) {
        EndModal(id); // wxEVT_WINDOW_MODAL_DIALOG_CLOSED calls finished()
        return;
    }
    finished(id);
}

void WindowModalDialog::finished(int id) {
    if (!m_open) return;
    m_open = false;
    if (m_disabled) {
        m_disabled->Enable();
        m_disabled->Raise();
        m_disabled = nullptr;
    }
    std::function<void(int)> closed = std::move(m_closed);
    Hide();
    Destroy();
    if (closed) closed(id);
}

// ---- FileAssociationDialog

namespace {
wxString elided(wxWindow *label, const wxString &text, int width) {
    wxScreenDC dc;
    dc.SetFont(label->GetFont());
    return wxControl::Ellipsize(text, dc, wxELLIPSIZE_END, width, wxELLIPSIZE_FLAGS_NONE);
}

wxFont scaled(wxFont font, double factor) {
    font.SetFractionalPointSize(font.GetFractionalPointSize() * factor);
    return font;
}
} // namespace

FileAssociationDialog::FileAssociationDialog(wxWindow *parent, std::vector<AssociationFormat> formats, FileAssociations::Backend backend)
    : WindowModalDialog(parent, wxID_ANY, K("파일 연결"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      m_formats(std::move(formats)), m_backend(std::move(backend)) {
    SetName("fileAssociations");
    const wxColour secondary = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);

    auto *title = new wxStaticText(this, wxID_ANY, K("파일 연결"));
    title->SetFont(scaled(title->GetFont(), 1.3).Bold());
    auto *hint = new wxStaticText(this, wxID_ANY,
                                  wxString::Format(K("%s에서 TView로 열 형식을 선택하세요. 같은 줄의 확장자는 함께 연결됩니다."),
                                                   Platform::fileManagerName()));
    hint->Wrap(FromDIP(460));
    auto *header = new wxStaticText(this, wxID_ANY, K("현재 기본 앱"));
    header->SetFont(scaled(header->GetFont(), 0.9));
    header->SetForegroundColour(secondary);

    m_list = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_THEME);
    m_list->SetScrollRate(0, FromDIP(10));
    auto *rows = new wxBoxSizer(wxVERTICAL);
    m_selectImages = new wxButton(m_list, wxID_ANY, K("이미지 모두 선택"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_selectImages->SetFont(scaled(m_selectImages->GetFont(), 0.9));
    m_selectImages->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { toggleImages(); });
    m_rows.reserve(m_formats.size());
    bool images = false;
    for (const auto group : {AssociationFormat::Group::Image, AssociationFormat::Group::Comic, AssociationFormat::Group::Archive}) {
        std::vector<size_t> indices;
        for (size_t i = 0; i < m_formats.size(); ++i)
            if (m_formats[i].group() == group) indices.push_back(i);
        if (indices.empty()) continue;
        auto *heading = new wxStaticText(m_list, wxID_ANY, AssociationFormat::title(group));
        heading->SetFont(heading->GetFont().Bold());
        if (group == AssociationFormat::Group::Image) {
            images = true;
            auto *line = new wxBoxSizer(wxHORIZONTAL);
            line->Add(heading, 0, wxALIGN_CENTER_VERTICAL);
            line->AddSpacer(FromDIP(8));
            line->Add(m_selectImages, 0, wxALIGN_CENTER_VERTICAL);
            rows->Add(line, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
        } else {
            rows->Add(heading, 0, wxBOTTOM, FromDIP(4));
        }
        for (size_t index : indices) {
            auto *box = new wxCheckBox(m_list, wxID_ANY, m_formats[index].label());
            auto *app = new wxStaticText(m_list, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxALIGN_RIGHT);
            app->SetForegroundColour(secondary);
            box->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent &) { selectionChanged(); });
            auto *line = new wxBoxSizer(wxHORIZONTAL);
            line->Add(box, 0, wxALIGN_CENTER_VERTICAL);
            line->AddStretchSpacer();
            line->Add(app, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
            rows->Add(line, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
            m_rows.push_back({index, box, app});
        }
        rows->AddSpacer(FromDIP(12));
    }
    m_selectImages->Show(images);
    auto *padded = new wxBoxSizer(wxVERTICAL);
    padded->AddSpacer(FromDIP(8));
    padded->Add(rows, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));
    m_list->SetSizer(padded);

    m_status = new wxStaticText(this, wxID_ANY, wxEmptyString);
    m_status->SetName("status");
    m_close = new wxButton(this, wxID_CANCEL, K("닫기"));
    m_apply = new wxButton(this, wxID_OK, K("선택한 형식 연결"));
    m_apply->SetDefault();
    Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { requestClose(); }, wxID_CANCEL);
    Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { apply(); }, wxID_OK);
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent &event) {
        if (m_applying && event.CanVeto()) {
            event.Veto();
            return;
        }
        close(wxID_CANCEL);
    });
    // Back from the Windows settings: show what the user chose there.
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent &event) {
        event.Skip();
        if (event.GetActive() && m_awaitingSettings && !m_applying) CallAfter([this] { refresh(); });
    });

    auto *buttons = new wxBoxSizer(wxHORIZONTAL);
    buttons->AddStretchSpacer();
    buttons->Add(m_close, 0, wxRIGHT, FromDIP(8));
    buttons->Add(m_apply);
    auto *content = new wxBoxSizer(wxVERTICAL);
    content->AddSpacer(FromDIP(18));
    content->Add(title);
    content->AddSpacer(FromDIP(6));
    content->Add(hint, 0, wxEXPAND);
    content->AddSpacer(FromDIP(8));
    content->Add(header, 0, wxALIGN_RIGHT | wxRIGHT, FromDIP(10));
    content->AddSpacer(FromDIP(4));
    content->Add(m_list, 1, wxEXPAND);
    content->AddSpacer(FromDIP(8));
    content->Add(m_status, 0, wxEXPAND);
    content->AddSpacer(FromDIP(8));
    content->Add(buttons, 0, wxEXPAND);
    content->AddSpacer(FromDIP(14));
    auto *layout = new wxBoxSizer(wxHORIZONTAL);
    layout->Add(content, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(20));
    SetSizer(layout);
    SetMinSize(FromDIP(wxSize(420, 320)));
    SetSize(FromDIP(wxSize(500, 450)));

    refresh();
}

void FileAssociationDialog::present(wxWindow *parent) { (new FileAssociationDialog(parent))->open(); }

wxString FileAssociationDialog::statusText() const { return m_statusText; }

void FileAssociationDialog::requestClose() {
    if (!m_applying) close(wxID_CANCEL);
}

void FileAssociationDialog::setStatus(const wxString &text) {
    m_statusText = text;
    m_status->SetLabelText(text);
    m_status->Wrap(std::max(GetClientSize().x - FromDIP(40), FromDIP(200)));
    Layout();
}

bool FileAssociationDialog::opensWithTView(const AssociationFormat &format) const {
    const std::vector<FileAssociations::CurrentApp> apps = m_backend.current({format});
    return !apps.empty() && apps.front().isTView;
}

void FileAssociationDialog::refresh() {
    std::vector<AssociationFormat> formats;
    for (const Row &row : m_rows) formats.push_back(m_formats[row.format]);
    const std::vector<FileAssociations::CurrentApp> apps = m_backend.current(formats);
    const int width = FromDIP(190);
    for (size_t i = 0; i < m_rows.size(); ++i) {
        Row &row = m_rows[i];
        const FileAssociations::CurrentApp app = i < apps.size() ? apps[i] : FileAssociations::CurrentApp{};
        const wxString name = app.name.empty() ? K("미지정") : app.name;
        row.app->SetLabelText(elided(row.app, name, width));
        row.app->SetToolTip(name);
        // Formats chosen by the user stay checked; ones that just stopped being TView's do not.
        const bool chosen = row.box->GetValue() && !row.connected;
        row.connected = app.isTView;
        row.box->Enable(!app.isTView);
        row.box->SetValue(app.isTView || chosen);
    }
    m_list->Layout();
    m_list->FitInside();
    selectionChanged();
}

std::vector<FileAssociationDialog::Row *> FileAssociationDialog::selectableImages() {
    std::vector<Row *> rows;
    for (Row &row : m_rows)
        if (row.box->IsEnabled() && m_formats[row.format].group() == AssociationFormat::Group::Image) rows.push_back(&row);
    return rows;
}

void FileAssociationDialog::selectionChanged() {
    m_apply->Enable(!m_applying && std::any_of(m_rows.begin(), m_rows.end(), [](const Row &row) {
                        return row.box->IsEnabled() && row.box->GetValue();
                    }));
    const std::vector<Row *> images = selectableImages();
    const bool all = !images.empty() && std::all_of(images.begin(), images.end(), [](Row *row) { return row->box->GetValue(); });
    m_selectImages->Enable(!m_applying && !images.empty());
    const wxString label = all ? K("이미지 선택 해제") : K("이미지 모두 선택");
    if (m_selectImages->GetLabel() != label) {
        m_selectImages->SetLabel(label);
        m_list->Layout();
    }
}

void FileAssociationDialog::toggleImages() {
    if (m_applying) return;
    const std::vector<Row *> images = selectableImages();
    const bool check = !std::all_of(images.begin(), images.end(), [](Row *row) { return row->box->GetValue(); });
    for (Row *row : images) row->box->SetValue(check);
    selectionChanged();
}

void FileAssociationDialog::apply() {
    if (m_applying) return;
    m_queue.clear();
    for (const Row &row : m_rows)
        if (row.box->IsEnabled() && row.box->GetValue()) m_queue.push_back(row.format);
    if (m_queue.empty()) return;
    m_applying = true;
    m_next = 0;
    m_count = 0;
    for (const Row &row : m_rows) row.box->Disable();
    m_selectImages->Disable();
    m_apply->Disable();
    m_close->Disable();
    step();
}

// One format per event loop turn, so the status shows which one is being connected.
void FileAssociationDialog::step() {
    if (m_next == m_queue.size()) {
        if (!m_backend.finish) {
            endRun(wxString::Format(K("%d개 형식을 연결했습니다."), m_count));
            return;
        }
        m_awaitingSettings = true;
        try {
            endRun(m_backend.finish(m_count));
        } catch (const TViewError &error) {
            endRun(error.message);
        } catch (const std::exception &error) {
            endRun(wxString::FromUTF8(error.what()));
        }
        return;
    }
    setStatus(wxString::Format(K("%s 연결 중…"), m_formats[m_queue[m_next]].label()));
    CallAfter(&FileAssociationDialog::associateNext);
}

void FileAssociationDialog::associateNext() {
    const AssociationFormat &format = m_formats[m_queue[m_next]];
    wxString failure;
    bool failed = false;
    try {
        if (!opensWithTView(format)) m_backend.associate(format);
        // Where TView sets defaults itself, the change is checked; on Windows the user confirms it later.
        if (!m_backend.finish && !opensWithTView(format)) {
            endRun(wxString::Format(K("%d개 형식 연결 완료. %s의 기본 앱 변경을 확인할 수 없습니다."), m_count, format.label()));
            return;
        }
    } catch (const TViewError &error) {
        failure = error.message;
        failed = true;
    } catch (const std::exception &error) {
        failure = wxString::FromUTF8(error.what());
        failed = true;
    }
    if (failed) {
        endRun(wxString::Format(K("%d개 형식 연결 완료. %s 연결을 중단했습니다. %s"), m_count, format.label(), failure));
        return;
    }
    ++m_count;
    ++m_next;
    step();
}

void FileAssociationDialog::endRun(const wxString &status) {
    setStatus(status);
    m_applying = false;
    m_close->Enable();
    refresh();
}

// ---- First run

namespace {
// The question of the macOS app's first launch, as a dialog of its own so that it does not block.
class FileAssociationQuestion : public WindowModalDialog {
public:
    explicit FileAssociationQuestion(wxWindow *parent) : WindowModalDialog(parent, wxID_ANY, "TView") {
        SetName("fileAssociationQuestion");
        auto *icon = new wxStaticBitmap(this, wxID_ANY, wxArtProvider::GetBitmapBundle(wxART_QUESTION, wxART_MESSAGE_BOX));
        auto *message = new wxStaticText(this, wxID_ANY, K("TView로 열 파일 형식을 설정할까요?"));
        message->SetFont(message->GetFont().Bold());
        auto *detail = new wxStaticText(this, wxID_ANY,
                                        wxString::Format(K("%s에서 두 번 클릭하면 TView로 열릴 파일 형식을 고를 수 있습니다. "
                                                           "나중에 환경 설정에서도 변경할 수 있습니다."),
                                                         Platform::fileManagerName()));
        detail->SetName("detail");
        detail->Wrap(FromDIP(340));
        auto *skip = new wxButton(this, wxID_CANCEL, K("건너뛰기"));
        auto *choose = new wxButton(this, wxID_OK, K("파일 형식 선택…"));
        choose->SetDefault();
        choose->SetFocus();
        Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { close(wxID_OK); }, wxID_OK);
        Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { close(wxID_CANCEL); }, wxID_CANCEL);
        Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent &) { close(wxID_CANCEL); });

        auto *text = new wxBoxSizer(wxVERTICAL);
        text->Add(message, 0, wxBOTTOM, FromDIP(8));
        text->Add(detail);
        auto *top = new wxBoxSizer(wxHORIZONTAL);
        top->Add(icon, 0, wxRIGHT, FromDIP(14));
        top->Add(text, 1);
        auto *buttons = new wxBoxSizer(wxHORIZONTAL);
        buttons->AddStretchSpacer();
        buttons->Add(skip, 0, wxRIGHT, FromDIP(8));
        buttons->Add(choose);
        auto *layout = new wxBoxSizer(wxVERTICAL);
        layout->Add(top, 0, wxEXPAND | wxALL, FromDIP(20));
        layout->Add(buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(16));
        SetSizerAndFit(layout);
    }
};
} // namespace

namespace FirstRun {

void offerFileAssociations(wxWindow *window) {
    static const char *const key = "didOfferFileAssociations";
    if (Store::flag(key, false)) return;
    (new FileAssociationQuestion(window))->open([window](int id) {
        Store::setFlag(key, true);
        if (id != wxID_OK) return;
        // After the question closes, so that the two are not modal at the same time.
        if (window) window->CallAfter([window] { FileAssociationDialog::present(window); });
        else if (wxTheApp) wxTheApp->CallAfter([] { FileAssociationDialog::present(nullptr); });
    });
}

} // namespace FirstRun
