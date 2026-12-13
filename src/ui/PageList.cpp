#include "PageList.h"
#include "core/Errors.h"
#include "core/Store.h"
#include "core/Text.h"

#include <wx/button.h>
#include <wx/dcbuffer.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/srchctrl.h>
#include <wx/tglbtn.h>

// The list: a virtual report view of page numbers and names.
class PageListCtrl : public wxListCtrl {
public:
    PageListCtrl(wxWindow *parent, PageList *owner, const AlbumPtr &album)
        : wxListCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_VIRTUAL | wxLC_SINGLE_SEL), owner_(owner), album_(album) {
        AppendColumn(K("페이지"), wxLIST_FORMAT_LEFT, FromDIP(62));
        AppendColumn(K("파일 이름"), wxLIST_FORMAT_LEFT, FromDIP(470));
    }
    wxString OnGetItemText(long item, long column) const override {
        const int page = owner_->rows()[size_t(item)];
        return column == 0 ? wxString::Format("%d", page + 1) : album_->pages[size_t(page)].name;
    }

private:
    PageList *owner_;
    AlbumPtr album_;
};

// The grid: thumbnails drawn in cells; only cells in view ask for their thumbnail.
class ThumbnailGrid : public wxScrolled<wxWindow> {
public:
    ThumbnailGrid(wxWindow *parent, PageList *owner, const AlbumPtr &album) : wxScrolled<wxWindow>(parent, wxID_ANY), owner_(owner), album_(album) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, FromDIP(20));
        Bind(wxEVT_PAINT, &ThumbnailGrid::onPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent &e) { updateVirtualSize(); e.Skip(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent &e) {
            SetFocus();
            const int row = rowAt(e.GetPosition());
            if (row >= 0) owner_->selectRow(row);
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent &e) {
            if (rowAt(e.GetPosition()) >= 0) owner_->accept();
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent &e) {
            const int columns = std::max(1, GetClientSize().x / cellWidth());
            int row = owner_->selectedRow();
            switch (e.GetKeyCode()) {
            case WXK_LEFT: --row; break;
            case WXK_RIGHT: ++row; break;
            case WXK_UP: row -= columns; break;
            case WXK_DOWN: row += columns; break;
            case WXK_HOME: row = 0; break;
            case WXK_END: row = int(owner_->rows().size()) - 1; break;
            case WXK_RETURN: case WXK_NUMPAD_ENTER: owner_->accept(); return;
            default: e.Skip(); return;
            }
            owner_->selectRow(std::clamp(row, 0, std::max(0, int(owner_->rows().size()) - 1)));
        });
    }
    int cellWidth() const { return FromDIP(118); }
    int cellHeight() const { return FromDIP(138); }
    void updateVirtualSize() {
        const int columns = std::max(1, GetClientSize().x / cellWidth());
        const int lines = (int(owner_->rows().size()) + columns - 1) / columns;
        SetVirtualSize(GetClientSize().x, lines * cellHeight() + FromDIP(8));
        Refresh(false);
    }
    wxRect cell(int row) const {
        const int columns = std::max(1, GetClientSize().x / cellWidth());
        return wxRect(FromDIP(4) + (row % columns) * cellWidth(), FromDIP(4) + (row / columns) * cellHeight(), cellWidth() - FromDIP(6), cellHeight() - FromDIP(6));
    }
    // Whether a row is (partly) in view, in unscrolled coordinates.
    bool shows(int row) const {
        const wxPoint top = CalcUnscrolledPosition(wxPoint(0, 0));
        return wxRect(top, GetClientSize()).Intersects(cell(row));
    }
    void reveal(int row) {
        const wxRect rect = cell(row);
        const wxPoint top = CalcUnscrolledPosition(wxPoint(0, 0));
        const int step = FromDIP(20);
        if (rect.y < top.y) Scroll(-1, rect.y / step);
        else if (rect.GetBottom() > top.y + GetClientSize().y) Scroll(-1, (rect.GetBottom() - GetClientSize().y) / step + 1);
        Refresh(false);
    }

private:
    int rowAt(const wxPoint &point) const {
        const wxPoint p = CalcUnscrolledPosition(point);
        for (int row = 0; row < int(owner_->rows().size()); ++row)
            if (cell(row).Contains(p)) return row;
        return -1;
    }
    void onPaint(wxPaintEvent &) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        dc.SetBackground(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_LISTBOX)));
        dc.Clear();
        const wxPoint top = CalcUnscrolledPosition(wxPoint(0, 0));
        const wxRect view(top, GetClientSize());
        const int thumb = FromDIP(100);
        for (int row = 0; row < int(owner_->rows().size()); ++row) {
            const wxRect rect = cell(row);
            if (!view.Intersects(rect)) continue;
            const int page = owner_->rows()[size_t(row)];
            if (row == owner_->selectedRow()) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT)));
                dc.DrawRoundedRectangle(rect, FromDIP(5));
            }
            const wxRect picture(rect.x + (rect.width - thumb) / 2, rect.y + FromDIP(6), thumb, thumb);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(wxColour(31, 31, 31)));
            dc.DrawRectangle(picture);
            const wxImage image = owner_->thumbnail(page);
            if (image.IsOk()) {
                int w = image.GetWidth(), h = image.GetHeight();
                const double scale = std::min(double(thumb) / w, double(thumb) / h);
                w = std::max(1, int(w * scale));
                h = std::max(1, int(h * scale));
                dc.DrawBitmap(wxBitmap(image.Scale(w, h, wxIMAGE_QUALITY_HIGH)), picture.x + (thumb - w) / 2, picture.y + (thumb - h) / 2);
            } else {
                owner_->request(page);
            }
            dc.SetTextForeground(row == owner_->selectedRow() ? wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT)
                                                              : wxSystemSettings::GetColour(wxSYS_COLOUR_LISTBOXTEXT));
            const wxString caption = wxControl::Ellipsize(wxString::Format("%d  %s", page + 1, Text::lastComponent(album_->pages[size_t(page)].name)), dc,
                                                          wxELLIPSIZE_MIDDLE, rect.width - FromDIP(8));
            const wxSize extent = dc.GetTextExtent(caption);
            dc.DrawText(caption, rect.x + (rect.width - extent.x) / 2, picture.GetBottom() + FromDIP(8));
        }
    }

    PageList *owner_;
    AlbumPtr album_;
};

PageList::PageList(wxWindow *parent, const AlbumPtr &album, int selected)
    : wxDialog(parent, wxID_ANY, K("이미지 선택"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      album_(album), source_(album->independentReader()), showsGrid_(Store::flag("pageListGrid", false)) {
    // One archive reader reads entries in order; local files decode independently.
    pool_ = std::make_unique<TaskQueue>(album->isArchive ? 1 : 3);
    for (int i = 0; i < int(album->pages.size()); ++i) rows_.push_back(i);

    search_ = new wxSearchCtrl(this, wxID_ANY);
    search_->SetDescriptiveText(K("파일 이름 검색"));
    search_->Bind(wxEVT_TEXT, [this](wxCommandEvent &) { filter(search_->GetValue()); });
    listButton_ = new wxToggleButton(this, wxID_ANY, K("목록"));
    gridButton_ = new wxToggleButton(this, wxID_ANY, K("썸네일"));
    listButton_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent &) { setGrid(false); });
    gridButton_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent &) { setGrid(true); });
    previews_ = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(-1, FromDIP(71)));
    previews_->SetBackgroundColour(wxColour(31, 31, 31));
    previews_->SetSizer(new wxBoxSizer(wxHORIZONTAL));
    list_ = new PageListCtrl(this, this, album);
    list_->SetItemCount(long(rows_.size()));
    list_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent &e) {
        selected_ = int(e.GetIndex());
        updatePreviews();
    });
    list_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent &) { accept(); });
    grid_ = new ThumbnailGrid(this, this, album);

    auto *buttons = new wxStdDialogButtonSizer;
    auto *ok = new wxButton(this, wxID_OK, K("열기"));
    ok->SetDefault();
    buttons->AddButton(ok);
    buttons->AddButton(new wxButton(this, wxID_CANCEL, K("취소")));
    buttons->Realize();
    Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { accept(); }, wxID_OK);

    auto *top = new wxBoxSizer(wxHORIZONTAL);
    top->Add(search_, 1, wxEXPAND);
    top->AddSpacer(FromDIP(8));
    top->Add(listButton_);
    top->Add(gridButton_);
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(top, 0, wxEXPAND | wxALL, FromDIP(12));
    sizer->Add(previews_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));
    sizer->Add(list_, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(12));
    sizer->Add(grid_, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(12));
    sizer->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(10));
    SetSizer(sizer);
    SetSize(FromDIP(wxSize(600, 520)));
    SetMinSize(FromDIP(wxSize(510, 380)));
    CentreOnParent();
    setGrid(showsGrid_);
    selectRow(std::clamp(selected, 0, int(rows_.size()) - 1));
}

PageList::~PageList() {
    ++generation_;
    pool_->shutdown();
}

void PageList::accept() {
    if (selected_ < 0 || selected_ >= int(rows_.size())) return;
    chosen_ = rows_[size_t(selected_)];
    EndModal(wxID_OK);
}

void PageList::selectRow(int row) {
    if (row < 0 || row >= int(rows_.size())) return;
    selected_ = row;
    if (!showsGrid_) {
        list_->SetItemState(row, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
        list_->EnsureVisible(row);
    } else {
        grid_->reveal(row);
    }
    updatePreviews();
}

void PageList::setGrid(bool enabled) {
    const int row = selected_;
    showsGrid_ = enabled;
    listButton_->SetValue(!enabled);
    gridButton_->SetValue(enabled);
    Store::setFlag("pageListGrid", enabled);
    queue_.clear();
    previews_->Show(!enabled);
    list_->Show(!enabled);
    grid_->Show(enabled);
    Layout();
    grid_->updateVirtualSize();
    if (row >= 0) selectRow(row);
    (enabled ? static_cast<wxWindow *>(grid_) : list_)->SetFocus();
}

void PageList::filter(const wxString &term) {
    rows_.clear();
    for (int i = 0; i < int(album_->pages.size()); ++i)
        if (term.empty() || album_->pages[size_t(i)].name.Lower().Contains(term.Lower())) rows_.push_back(i);
    queue_.clear();
    list_->SetItemCount(long(rows_.size()));
    list_->Refresh();
    grid_->updateVirtualSize();
    selected_ = -1;
    selectRow(0);
    // The selected row number may stay the same while it now shows another page.
    updatePreviews();
}

wxImage PageList::thumbnail(int page) const {
    const auto found = thumbnails_.find(page);
    return found == thumbnails_.end() ? wxImage() : found->second;
}

bool PageList::wanted(int page) const {
    const auto found = std::find(rows_.begin(), rows_.end(), page);
    if (found == rows_.end()) return false;
    // Scrolled away before its thumbnail started: skip it.
    return !showsGrid_ || grid_->shows(int(found - rows_.begin()));
}

void PageList::request(int page) {
    if (thumbnails_.count(page) || running_.count(page)) return;
    requested_.insert(page);
    queue_.erase(std::remove(queue_.begin(), queue_.end(), page), queue_.end());
    queue_.push_back(page);
    CallAfter([this] { startNext(); });
}

void PageList::startNext() {
    const size_t limit = album_->isArchive ? 1 : 3;
    while (!queue_.empty() && running_.size() < limit) {
        const int page = queue_.back(); // the most recent request first
        queue_.pop_back();
        if (!wanted(page) || thumbnails_.count(page)) continue;
        running_.insert(page);
        const int generation = generation_;
        AlbumPtr source = source_;
        pool_->post([this, source, page, generation] {
            wxImage image;
            try {
                image = source->load(page, DecodeSize::thumbnail(200)).image;
            } catch (const TViewError &) {
            }
            CallAfter([this, page, image, generation] {
                if (generation != generation_) return;
                running_.erase(page);
                if (image.IsOk()) {
                    thumbnails_[page] = image;
                    if (thumbnails_.size() > 400) thumbnails_.erase(thumbnails_.begin());
                    if (showsGrid_) grid_->Refresh(false);
                    else updatePreviews();
                }
                startNext();
            });
        });
    }
}

void PageList::updatePreviews() {
    if (showsGrid_) {
        grid_->Refresh(false);
        return;
    }
    previews_->DestroyChildren();
    wxSizer *sizer = previews_->GetSizer();
    sizer->Clear();
    if (selected_ < 0 || selected_ >= int(rows_.size())) return;
    const int count = std::min<int>(int(rows_.size()), 5);
    const int first = std::min(std::max(0, selected_ - 2), int(rows_.size()) - count);
    sizer->AddStretchSpacer();
    for (int offset = 0; offset < count; ++offset) {
        const int row = first + offset, page = rows_[size_t(row)];
        auto *button = new wxButton(previews_, wxID_ANY, {}, wxDefaultPosition, FromDIP(wxSize(80, 63)), wxBORDER_NONE | wxBU_EXACTFIT);
        button->SetToolTip(album_->pages[size_t(page)].name);
        button->SetBackgroundColour(row == selected_ ? wxColour(255, 149, 0) : *wxBLACK);
        const wxImage image = thumbnail(page);
        if (image.IsOk()) {
            const double scale = std::min(76.0 / image.GetWidth(), 59.0 / image.GetHeight());
            button->SetBitmap(wxBitmap(image.Scale(std::max(1, int(image.GetWidth() * scale)), std::max(1, int(image.GetHeight() * scale)), wxIMAGE_QUALITY_HIGH)));
        } else {
            request(page);
        }
        button->Bind(wxEVT_BUTTON, [this, row](wxCommandEvent &) { selectRow(row); });
        sizer->Add(button, 0, wxALL, FromDIP(2));
    }
    sizer->AddStretchSpacer();
    previews_->Layout();
}
