#include "Dialogs.h"
#include "Playback.h"
#include "Reader.h"
#include "ViewerFrame.h"
#include "core/Errors.h"
#include "core/Store.h"
#include "core/Text.h"
#include "platform/ShellIntegration.h"
#include "ui/FileAssociationDialog.h"

#include <wx/aboutdlg.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dialog.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

void showMessage(wxWindow *parent, const wxString &message) {
    auto *dialog = new wxDialog(parent, wxID_ANY, "TView", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE);
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    auto *text = new wxStaticText(dialog, wxID_ANY, message);
    text->Wrap(dialog->FromDIP(380));
    sizer->Add(text, 0, wxALL, dialog->FromDIP(16));
    auto *ok = new wxButton(dialog, wxID_OK, K("확인"));
    ok->SetDefault();
    sizer->Add(ok, 0, wxALIGN_RIGHT | wxLEFT | wxRIGHT | wxBOTTOM, dialog->FromDIP(12));
    dialog->SetSizerAndFit(sizer);
    dialog->SetEscapeId(wxID_OK);
    dialog->Bind(wxEVT_BUTTON, [dialog](wxCommandEvent &) { dialog->Destroy(); }, wxID_OK);
    dialog->Bind(wxEVT_CLOSE_WINDOW, [dialog](wxCloseEvent &) { dialog->Destroy(); });
    dialog->CentreOnParent();
    dialog->Show();
    ok->SetFocus();
}

wxString askFileName(wxWindow *parent, const wxString &current) {
    wxDialog dialog(parent, wxID_ANY, K("이름 변경"));
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    auto *field = new wxTextCtrl(&dialog, wxID_ANY, current, wxDefaultPosition, wxSize(dialog.FromDIP(320), -1), wxTE_PROCESS_ENTER);
    sizer->Add(field, 0, wxEXPAND | wxALL, dialog.FromDIP(14));
    auto *buttons = new wxStdDialogButtonSizer;
    auto *ok = new wxButton(&dialog, wxID_OK, K("변경"));
    ok->SetDefault();
    buttons->AddButton(ok);
    buttons->AddButton(new wxButton(&dialog, wxID_CANCEL, K("취소")));
    buttons->Realize();
    sizer->Add(buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, dialog.FromDIP(10));
    dialog.SetSizerAndFit(sizer);
    field->Bind(wxEVT_TEXT_ENTER, [&dialog](wxCommandEvent &) { dialog.EndModal(wxID_OK); });
    const int dot = current.Find('.', true);
    field->SetFocus();
    field->SetSelection(0, dot > 0 ? dot : long(current.length()));
    dialog.CentreOnParent();
    if (dialog.ShowModal() != wxID_OK) return {};
    return field->GetValue();
}

// ---- Viewer dialogs

void ViewerFrame::help() {
    wxDialog dialog(this, wxID_ANY, K("단축키 안내"), wxDefaultPosition, FromDIP(wxSize(470, 440)), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto *sizer = new wxBoxSizer(wxVERTICAL);
#ifdef __WXOSX__
    sizer->Add(new wxStaticText(&dialog, wxID_ANY, K("Ctrl은 맥의 control, ⌥는 option 키입니다.")), 0, wxALL, FromDIP(10));
#else
    sizer->Add(new wxStaticText(&dialog, wxID_ANY, K("Alt+드래그는 일부 Linux 데스크톱에서 창 이동에 먼저 쓰일 수 있습니다.")), 0, wxALL, FromDIP(10));
#endif
    wxString text;
    for (Action action : Shortcuts::allActions()) {
        const std::vector<wxString> keys = Shortcuts::displayKeys(action);
        if (keys.empty()) continue;
        wxString joined;
        for (const wxString &k : keys) joined += (joined.empty() ? "" : "  /  ") + k;
        text += Shortcuts::label(action) + "    " + joined + "\n\n";
    }
    for (const char *line : {"GIF 재생·일시정지    Space", "전체 화면에서 창으로 돌아가기    Esc", "슬라이드 쇼 시작    Ctrl+1 … 9",
                             "자유 이동    Alt+드래그", "캔버스 스크롤    Ctrl+Shift+드래그", "외부 앱으로 파일 드래그    Ctrl+드래그",
                             "확대·축소 (포인터 위치 기준)    Ctrl+휠, 터치패드 핀치", "1% 확대·축소    Shift+휠",
                             "이전·다음 페이지    터치패드 좌우 쓸기, 휠 좌우 기울이기",
                             "PSD 레이어 단독 보기    , / . (원래대로 Shift+, · 눈 아이콘 ⌥+클릭)",
                             "휴지통 이동·이름 변경·보관함 이동 되돌리기    Ctrl+Z (다시 실행 Ctrl+Shift+Z)"})
        text += K(line) + "\n\n";
    auto *view = new wxTextCtrl(&dialog, wxID_ANY, text, wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY);
    sizer->Add(view, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));
    auto *close = new wxButton(&dialog, wxID_CANCEL, K("닫기"));
    sizer->Add(close, 0, wxALIGN_RIGHT | wxALL, FromDIP(10));
    dialog.SetSizer(sizer);
    dialog.CentreOnParent();
    dialog.ShowModal();
}

void ViewerFrame::about() {
    wxAboutDialogInfo info;
    info.SetName("TView");
    info.SetVersion(TVIEW_VERSION);
    info.SetDescription(K("반디뷰의 기본 조작에 익숙한 사용자를 위한 이미지 뷰어입니다.\n") + wxVERSION_STRING + " · libarchive\n" +
                        K("GNU GPL 3.0 이상으로 배포하는 자유 소프트웨어입니다."));
    info.SetIcon(GetIcon());
    wxAboutBox(info, this);
}

void ViewerFrame::preferences() {
    wxDialog dialog(this, wxID_ANY, K("환경 설정"));
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    const int gap = FromDIP(8);
    auto *stretch = new wxCheckBox(&dialog, wxID_ANY, K("작은 이미지도 창에 맞춰 확대"));
    auto *followImage = new wxCheckBox(&dialog, wxID_ANY, K("이미지 크기에 맞춰 창 크기 조절"));
    auto *cover = new wxCheckBox(&dialog, wxID_ANY, K("두 장 보기에서 첫 장을 표지로 표시"));
    auto *animation = new wxCheckBox(&dialog, wxID_ANY, K("애니메이션 자동 재생"));
    auto *checkerboard = new wxCheckBox(&dialog, wxID_ANY, K("투명한 부분을 체크무늬로 표시"));
    auto *resumeBox = new wxCheckBox(&dialog, wxID_ANY, K("압축 파일·폴더는 마지막으로 보던 이미지부터 열기"));
    stretch->SetValue(reader_->model().stretch());
    followImage->SetValue(windowFollowsImage());
    cover->SetValue(reader_->model().cover());
    animation->SetValue(Playback::autoplay());
    checkerboard->SetValue(Reader::checkerboardPreferred());
    resumeBox->SetValue(ReadingPositions::enabled());
    for (wxCheckBox *box : {stretch, followImage, cover, animation, checkerboard, resumeBox}) sizer->Add(box, 0, wxLEFT | wxRIGHT | wxTOP, gap * 2);
    wxCheckBox *shellMenu = nullptr;
    if (ShellIntegration::supported()) {
        shellMenu = new wxCheckBox(&dialog, wxID_ANY, ShellIntegration::description());
        shellMenu->SetValue(ShellIntegration::isInstalled());
        sizer->Add(shellMenu, 0, wxLEFT | wxRIGHT | wxTOP, gap * 2);
    }
    const wxString editor = Store::string("editorApp");
    sizer->Add(new wxStaticText(&dialog, wxID_ANY, K("외부 편집기   ") + (editor.empty() ? K("미지정") : Text::lastComponent(editor))), 0,
               wxLEFT | wxRIGHT | wxTOP, gap * 2);
    auto *row = new wxBoxSizer(wxHORIZONTAL);
    auto *chooseEditorButton = new wxButton(&dialog, wxID_ANY, K("편집기 선택…"));
    auto *associations = new wxButton(&dialog, wxID_ANY, K("파일 연결 설정…"));
    row->Add(chooseEditorButton, 0, wxRIGHT, gap);
    row->Add(associations);
    sizer->Add(row, 0, wxLEFT | wxRIGHT | wxTOP, gap * 2);
    bool pickEditor = false;
    associations->Bind(wxEVT_BUTTON, [&dialog](wxCommandEvent &) { FileAssociationDialog::present(&dialog); });
    chooseEditorButton->Bind(wxEVT_BUTTON, [&](wxCommandEvent &) {
        pickEditor = true;
        dialog.EndModal(wxID_OK);
    });
    auto *buttons = new wxStdDialogButtonSizer;
    auto *save = new wxButton(&dialog, wxID_OK, K("저장"));
    save->SetDefault();
    buttons->AddButton(save);
    buttons->AddButton(new wxButton(&dialog, wxID_CANCEL, K("취소")));
    buttons->Realize();
    sizer->Add(buttons, 0, wxEXPAND | wxALL, gap * 2);
    dialog.SetSizerAndFit(sizer);
    dialog.CentreOnParent();
    if (dialog.ShowModal() != wxID_OK) return;
    if (reader_->model().stretch() != stretch->GetValue()) reader_->change([](ReaderModel &m) { m.toggleStretch(); });
    if (reader_->model().cover() != cover->GetValue()) reader_->change([](ReaderModel &m) { m.toggleCover(); });
    if (windowFollowsImage() != followImage->GetValue()) {
        Store::setFlag("fitWindowToImage", followImage->GetValue());
        fittedPages_.clear(); // fit the image already shown
        followImageSize();
    }
    if (Playback::autoplay() != animation->GetValue()) {
        Store::setFlag("autoPlay", animation->GetValue());
        reader_->applyAutoplay(animation->GetValue());
    }
    if (Reader::checkerboardPreferred() != checkerboard->GetValue()) {
        Store::setFlag("checkerboard", checkerboard->GetValue());
        reader_->setBackgroundStyle(checkerboard->GetValue() ? 2 : 0);
    }
    Store::setFlag("resumePosition", resumeBox->GetValue());
    if (shellMenu && shellMenu->GetValue() != ShellIntegration::isInstalled()) {
        try {
            if (shellMenu->GetValue()) ShellIntegration::install();
            else ShellIntegration::uninstall();
        } catch (const TViewError &e) {
            alert(e.message);
        }
    }
    if (pickEditor) chooseEditor(false);
}

void ViewerFrame::gamma() {
    wxDialog dialog(this, wxID_ANY, K("감마 보정"));
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(new wxStaticText(&dialog, wxID_ANY, K("0.1부터 5.0 사이의 값을 입력하세요. 기본값은 1.0입니다.")), 0, wxALL, FromDIP(14));
    auto *field = new wxSpinCtrlDouble(&dialog, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0.1, 5.0, reader_->effects().gamma, 0.1);
    field->SetDigits(2);
    sizer->Add(field, 0, wxLEFT | wxRIGHT, FromDIP(14));
    auto *buttons = new wxStdDialogButtonSizer;
    auto *apply = new wxButton(&dialog, wxID_OK, K("적용"));
    apply->SetDefault();
    buttons->AddButton(apply);
    buttons->AddButton(new wxButton(&dialog, wxID_CANCEL, K("취소")));
    buttons->Realize();
    sizer->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(12));
    dialog.SetSizerAndFit(sizer);
    dialog.CentreOnParent();
    if (dialog.ShowModal() != wxID_OK) return;
    ImageEffects effects = reader_->effects();
    effects.gamma = field->GetValue();
    reader_->setEffects(effects);
}
