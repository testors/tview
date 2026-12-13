#pragma once

#include "core/Album.h"
#include "core/TaskQueue.h"

#include <wx/dialog.h>
#include <map>
#include <memory>
#include <set>
#include <vector>

class wxListCtrl;
class wxSearchCtrl;
class wxToggleButton;
class wxPanel;
class ThumbnailGrid;

// A keyboard-navigable page picker shown as a list or a thumbnail grid. Row numbers refer to the
// reading order; thumbnails load only for what is shown.
class PageList : public wxDialog {
public:
    PageList(wxWindow *parent, const AlbumPtr &album, int selected);
    ~PageList() override;

    // The chosen page after ShowModal returned wxID_OK, or -1.
    int chosenPage() const { return chosen_; }
    bool showsGrid() const { return showsGrid_; }
    void setGrid(bool enabled);
    void filter(const wxString &term);
    int selectedRow() const { return selected_; }
    void selectRow(int row);
    const std::vector<int> &rows() const { return rows_; }
    // Pages whose thumbnails were requested, for tests.
    const std::set<int> &requestedThumbnails() const { return requested_; }

    wxImage thumbnail(int page) const;
    void request(int page);
    void accept();

private:
    friend class ThumbnailGrid;
    void startNext();
    bool wanted(int page) const;
    void updatePreviews();

    AlbumPtr album_, source_;
    std::vector<int> rows_;
    int selected_ = -1;
    int chosen_ = -1;
    bool showsGrid_;
    wxSearchCtrl *search_;
    wxToggleButton *listButton_, *gridButton_;
    wxPanel *previews_;
    wxListCtrl *list_;
    ThumbnailGrid *grid_;
    std::map<int, wxImage> thumbnails_;
    std::vector<int> queue_;
    std::set<int> running_, requested_;
    int generation_ = 0;
    std::unique_ptr<TaskQueue> pool_;
};
