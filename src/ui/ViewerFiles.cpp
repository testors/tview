#include "Dialogs.h"
#include "Reader.h"
#include "ViewerFrame.h"
#include "core/Errors.h"
#include "core/FileOps.h"
#include "core/Formats.h"
#include "core/Housekeeping.h"
#include "core/Store.h"
#include "core/Text.h"
#include "platform/Platform.h"

#include <wx/app.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/fswatcher.h>
#include <wx/msgdlg.h>
#include <wx/print.h>
#include <wx/utils.h>
#include <set>
#include <thread>
#include <unordered_set>

namespace {
// Clipboard writes that finish later land only if nothing newer was asked for meanwhile.
int clipboardRequest = 0;

void setClipboard(wxDataObject *data) {
    if (wxTheClipboard->Open()) {
        wxTheClipboard->SetData(data);
        wxTheClipboard->Flush(); // keep it after TView quits
        wxTheClipboard->Close();
    } else {
        delete data;
    }
}

void copyFileToClipboard(const wxString &file) {
    auto *data = new wxDataObjectComposite;
    auto *files = new wxFileDataObject;
    files->AddFile(file);
    data->Add(files, true);
#ifdef __WXGTK__
    // GNOME Files and other GTK file managers paste copied files from this target.
    auto *gnome = new wxCustomDataObject(wxDataFormat("x-special/gnome-copied-files"));
    const wxScopedCharBuffer uri = ("copy\n" + wxFileName::FileNameToURL(wxFileName(file))).utf8_str();
    gnome->SetData(uri.length(), uri.data());
    data->Add(gnome);
#endif
    setClipboard(data);
}

class ImagePrintout : public wxPrintout {
public:
    explicit ImagePrintout(const wxImage &image) : wxPrintout("TView"), image_(image) {}
    bool OnPrintPage(int) override {
        wxDC *dc = GetDC();
        if (!dc) return false;
        // Fit the picture into the page, centered; the device scale keeps its full resolution.
        FitThisSizeToPage(image_.GetSize());
        const wxRect area = GetLogicalPageRect();
        dc->DrawBitmap(wxBitmap(image_), area.x + (area.width - image_.GetWidth()) / 2, area.y + (area.height - image_.GetHeight()) / 2);
        return true;
    }
    bool HasPage(int page) override { return page == 1; }
    void GetPageInfo(int *minPage, int *maxPage, int *from, int *to) override { *minPage = *maxPage = *from = *to = 1; }

private:
    wxImage image_;
};

#ifdef __WXOSX__
// Percent-encodes UTF-8 for a URL query value.
wxString queryValue(const wxString &text) {
    wxString out;
    for (const unsigned char c : std::string(text.utf8_str())) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += wxUniChar(c);
        else out += wxString::Format("%%%02X", unsigned(c));
    }
    return out;
}
#endif

wxPageSetupDialogData &pageSetup() {
    static wxPageSetupDialogData data;
    return data;
}
} // namespace

/// Without `preserving`, the view starts fresh as for a newly opened file.
void ViewerFrame::arrange(const std::optional<Page> &focus, bool preserving) {
    if (!catalog_ || catalog_->pages.empty()) {
        reader_->setAlbum(nullptr);
        return;
    }
    std::optional<Page> target = focus;
    if (!target) target = selectedPage();
    if (!target) target = catalog_->pages[size_t(catalog_->start)];
    reader_->setAlbum(catalog_->arranged(order_, descending_, grouped_, target), preserving);
}

// Keeps explicit multi-file selections after a rename, move or deletion.
void ViewerFrame::changedFile(const Page &page, const wxString &replacement) {
    if (!catalog_) return;
    const auto found = std::find(catalog_->pages.begin(), catalog_->pages.end(), page);
    if (found == catalog_->pages.end()) return;
    const size_t i = size_t(found - catalog_->pages.begin());
    const std::vector<Page> oldOrder = reader_->album() ? reader_->album()->pages : std::vector<Page>();
    const int at = reader_->model().index();
    std::optional<Page> neighbor;
    if (at + 1 < int(oldOrder.size())) neighbor = oldOrder[size_t(at + 1)];
    else if (at > 0 && at - 1 < int(oldOrder.size())) neighbor = oldOrder[size_t(at - 1)];
    std::vector<Page> pages = catalog_->pages;
    pages.erase(pages.begin() + long(i));
    std::optional<Page> updated;
    if (!replacement.empty() && Formats::isImage(replacement)) {
        updated = Page::local(replacement);
        pages.insert(pages.begin() + long(i), *updated);
    }
    setCatalog(pages.empty() ? nullptr : catalog_->withPages(pages, 0));
    arrange(updated ? updated : neighbor);
}

void ViewerFrame::registerReturn(const UndoEntry &entry) {
    undo_.push_back(entry);
    redo_.clear();
}

void ViewerFrame::undo() {
    if (undo_.empty()) return;
    const UndoEntry entry = undo_.back();
    undo_.pop_back();
    try {
        FileOps::moveBack(entry.moved, entry.original);
        fileReturned(entry.original, entry.moved);
        redo_.push_back({entry.trash, entry.original, entry.moved, entry.name});
    } catch (const TViewError &e) {
        alert(e.message);
    }
}

void ViewerFrame::redo() {
    if (redo_.empty()) return;
    const UndoEntry entry = redo_.back();
    redo_.pop_back();
    try {
        // Trash again rather than moving into the trash folder by hand.
        const wxString now = entry.trash ? Platform::moveToTrash(entry.moved) : entry.original;
        if (!entry.trash) FileOps::moveBack(entry.moved, entry.original);
        fileReturned(now, entry.moved);
        undo_.push_back({entry.trash, now, entry.moved, entry.name});
    } catch (const TViewError &e) {
        alert(e.message);
    }
}

void ViewerFrame::fileReturned(const wxString &file, const wxString &previous) {
    if (!catalog_) return;
    const bool belongs = Text::samePath(Text::parentFolder(file), Text::cleanPath(catalog_->location));
    for (const Page &page : catalog_->pages) {
        if (page.isLocal() && Text::samePath(page.file, Text::cleanPath(previous))) {
            changedFile(page, belongs ? file : wxString());
            return;
        }
    }
    if (belongs && Formats::isImage(file)) {
        for (const Page &page : catalog_->pages)
            if (Text::samePath(page.file, Text::cleanPath(file))) return;
        const Page page = Page::local(file);
        std::vector<Page> pages = catalog_->pages;
        pages.push_back(page);
        setCatalog(catalog_->withPages(pages, 0));
        arrange(page);
    }
}

wxString ViewerFrame::originalFile(bool forEditing) {
    const AlbumPtr &album = reader_->album();
    const auto page = selectedPage();
    if (!album || !page) throw TViewError(K("이미지를 먼저 여세요."));
    if (page->isLocal()) return page->file;
    if (!forEditing && exported_.count(page->entry) && wxFileName::FileExists(exported_[page->entry])) return exported_[page->entry];
    const wxString file = album->independentReader()->extractOriginal(reader_->model().index());
    if (!forEditing) exported_[page->entry] = file;
    return file;
}

void ViewerFrame::copyOriginalFile(std::function<void(const wxString &)> completion) {
    const AlbumPtr &album = reader_->album();
    const auto page = selectedPage();
    if (!album || !page) return;
    if (page->isLocal()) {
        completion(page->file);
        return;
    }
    const int entry = page->entry;
    if (exported_.count(entry) && wxFileName::FileExists(exported_[entry])) {
        completion(exported_[entry]);
        return;
    }
    AlbumPtr source = album->independentReader();
    const int index = reader_->model().index();
    const AlbumPtr catalog = catalog_;
    std::thread([this, alive = alive_, source, index, entry, catalog, completion] {
        wxString file, error;
        try {
            file = source->extractOriginal(index);
        } catch (const TViewError &e) {
            error = e.message;
        }
        wxTheApp->CallAfter([this, alive, file, error, entry, catalog, completion] {
            if (!error.empty()) {
                if (*alive) alert(error);
                return;
            }
            if (*alive && catalog_ == catalog) exported_[entry] = file;
            completion(file);
        });
    }).detach();
}

void ViewerFrame::doFile(Action action) {
    const auto selected = selectedPage();
    if (!selected) return;
    const Page page = *selected;
    switch (action) {
    case Action::copyExif:
        if (const Picture *picture = reader_->currentPicture()) setClipboard(new wxTextDataObject(picture->details));
        break;
    case Action::copyPath:
        setClipboard(new wxTextDataObject(page.isLocal() ? page.file : reader_->album()->location + wxFileName::GetPathSeparator() + page.name));
        break;
    case Action::copyView: {
        const wxImage image = reader_->viewImage();
        if (image.IsOk()) setClipboard(new wxBitmapDataObject(wxBitmap(image)));
        break;
    }
    case Action::copy:
    case Action::copyFile: {
        const int ticket = ++clipboardRequest;
        if (action == Action::copyFile) {
            copyOriginalFile([ticket](const wxString &file) {
                if (clipboardRequest == ticket) copyFileToClipboard(file);
            });
        } else {
            reader_->loadOriginalPicture([this, alive = alive_, ticket](std::optional<Picture> picture, wxString error) {
                if (!picture) {
                    if (*alive) alert(error);
                    return;
                }
                if (clipboardRequest == ticket) setClipboard(new wxBitmapDataObject(wxBitmap(picture->image)));
            });
        }
        break;
    }
    case Action::rename: rename(page); break;
    case Action::trash: {
        const wxString original = FileOps::requireFile(page);
        const wxString trashed = FileOps::remove(page, false);
        changedFile(page, {});
        if (!trashed.empty()) registerReturn({true, trashed, original, Shortcuts::label(Action::trash)});
        break;
    }
    case Action::deleteFile: confirmDelete(page); break;
    case Action::gps: {
        const Picture *picture = reader_->currentPicture();
        if (!picture || !picture->latitude || !picture->longitude) throw TViewError(K("이 이미지에는 GPS 좌표가 없습니다."));
        const double lat = *picture->latitude, lon = *picture->longitude;
#ifdef __WXOSX__
        // Opens the Maps app.
        wxLaunchDefaultBrowser(wxString::Format("https://maps.apple.com/?ll=%.6f,%.6f&q=", lat, lon) + queryValue(page.name));
#else
        wxLaunchDefaultBrowser(wxString::Format("https://www.openstreetmap.org/?mlat=%.6f&mlon=%.6f#map=16/%.6f/%.6f", lat, lon, lat, lon));
#endif
        break;
    }
    case Action::editor: {
        const wxString editor = Store::string("editorApp");
        if (editor.empty() || !wxFileName::Exists(editor)) {
            chooseEditor(true);
            return;
        }
        Platform::openWithApplication(editor, originalFile(true));
        break;
    }
    case Action::printImage: printImage(page); break;
    case Action::wallpaper: {
        if (reader_->layersModified()) {
            reader_->loadOriginalPicture([this, alive = alive_, page](std::optional<Picture> picture, wxString error) {
                if (!*alive || selectedPage() != page) return;
                if (!picture) {
                    alert(error);
                    return;
                }
                try {
                    const wxImage image = reader_->processedImage(*picture);
                    const wxString folder = wxFileName::CreateTempFileName(Text::joinPath(wxFileName::GetTempDir(), "TView-"));
                    wxRemoveFile(folder);
                    if (!wxFileName::Mkdir(folder)) throw TViewError(K("임시 폴더를 만들 수 없습니다."));
                    const wxString tempPng = Text::joinPath(folder, Text::sanitizeFileName(wxFileName(page.name).GetName() + ".png"));
                    if (!image.SaveFile(tempPng, wxBITMAP_TYPE_PNG)) {
                        wxFileName::Rmdir(folder, wxPATH_RMDIR_RECURSIVE);
                        throw TViewError(K("바탕 화면 이미지를 저장할 수 없습니다."));
                    }
                    const wxString stored = Wallpapers::store(tempPng);
                    wxFileName::Rmdir(folder, wxPATH_RMDIR_RECURSIVE);
                    Platform::setWallpaper(stored);
                    Wallpapers::prune({}, 10, Platform::currentWallpapers());
                } catch (const TViewError &e) {
                    alert(e.message);
                }
            });
            break;
        }
        wxString file = originalFile();
        // An image from an archive needs a lasting copy. The same image reuses its copy.
        if (!page.isLocal()) file = Wallpapers::store(file);
        Platform::setWallpaper(file);
        if (!page.isLocal()) Wallpapers::prune({}, 10, Platform::currentWallpapers());
        break;
    }
    case Action::shelfCopy:
    case Action::shelfMove: transfer(0, action == Action::shelfMove); break;
    default: break;
    }
}

void ViewerFrame::rename(const Page &page) {
    const wxString source = FileOps::requireFile(page);
    const wxString name = askFileName(this, Text::lastComponent(source));
    if (name.empty() || selectedPage() != page) return;
    const wxString renamed = FileOps::rename(page, name);
    changedFile(page, renamed);
    if (!Text::samePath(renamed, source)) registerReturn({false, renamed, source, K("이름 변경")});
}

void ViewerFrame::confirmDelete(const Page &page) {
    FileOps::requireFile(page);
    wxMessageDialog dialog(this, wxString::Format(K("‘%s’ 파일을 영구 삭제할까요?"), page.name), "TView", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
    dialog.SetExtendedMessage(K("휴지통을 거치지 않고 삭제합니다."));
    dialog.SetYesNoLabels(K("영구 삭제"), K("취소"));
    if (dialog.ShowModal() != wxID_YES || selectedPage() != page) return;
    FileOps::remove(page, true);
    changedFile(page, {});
}

void ViewerFrame::printImage(const Page &page) {
    reader_->loadOriginalPicture([this, alive = alive_, page](std::optional<Picture> picture, wxString error) {
        if (!*alive || selectedPage() != page) return;
        if (!picture) {
            alert(error);
            return;
        }
        wxPrintDialogData data(pageSetup().GetPrintData());
        wxPrinter printer(&data);
        ImagePrintout printout(reader_->processedImage(*picture));
        if (printer.Print(this, &printout, true)) pageSetup().SetPrintData(printer.GetPrintDialogData().GetPrintData());
    });
}

void ViewerFrame::chooseEditor(bool openAfter) {
    wxFileDialog dialog(this, K("외부 편집기 선택"), Platform::applicationsFolder(), {}, Platform::applicationWildcard(), wxFD_OPEN);
    if (dialog.ShowModal() != wxID_OK) return;
    Store::setString("editorApp", dialog.GetPath());
    if (openAfter) perform(Action::editor);
}

void ViewerFrame::chooseShelf(int slot, std::function<void()> completion) {
    wxDirDialog dialog(this, wxString::Format(K("사진 보관함 %d 폴더 선택"), slot + 1), shelf(slot));
    if (dialog.ShowModal() != wxID_OK) return;
    Store::setString(wxString::Format("shelf-%d", slot), dialog.GetPath());
    if (completion) completion();
}

void ViewerFrame::transfer(int slot, bool move) {
    const auto selected = selectedPage();
    if (!selected) return;
    const Page page = *selected;
    const wxString folder = shelf(slot);
    if (folder.empty()) {
        chooseShelf(slot, [this, page, slot, move] {
            if (selectedPage() == page) transfer(slot, move);
        });
        return;
    }
    try {
        const bool moveOriginal = move && page.isLocal();
        const wxString file = moveOriginal ? FileOps::requireFile(page) : originalFile();
        const wxString moved = FileOps::transfer(file, folder, moveOriginal);
        if (moveOriginal) {
            changedFile(page, {});
            registerReturn({false, moved, file, K("보관함으로 이동")});
        }
    } catch (const TViewError &e) {
        alert(e.message);
    }
}

// A folder opened in the viewer follows changes made by other apps: new downloads and screenshots
// appear, removed images disappear, and an image saved again by an editor shows its new pixels.
void ViewerFrame::watchCatalogFolder() {
    const wxString target = catalog_ && catalog_->isListing ? Text::cleanPath(catalog_->location) : wxString();
    if (target == watchedFolder_) return;
    stopWatchingFolder();
    if (target.empty()) return;
    if (!watcher_) {
        watcher_ = std::make_unique<wxFileSystemWatcher>();
        watcher_->SetOwner(this);
        Bind(wxEVT_FSWATCHER, &ViewerFrame::onFolderChange, this);
    }
    wxFileName folder;
    folder.AssignDir(target);
    if (watcher_->Add(folder, wxFSW_EVENT_CREATE | wxFSW_EVENT_DELETE | wxFSW_EVENT_RENAME | wxFSW_EVENT_MODIFY)) watchedFolder_ = target;
}

void ViewerFrame::stopWatchingFolder() {
    rescanTimer_.Stop();
    if (watcher_) watcher_->RemoveAll();
    watchedFolder_.clear();
}

void ViewerFrame::onFolderChange(wxFileSystemWatcherEvent &event) {
    if (watchedFolder_.empty()) return;
    // The folder itself moved or was deleted; its listing can no longer be refreshed.
    if (!wxFileName::DirExists(watchedFolder_)) {
        stopWatchingFolder();
        return;
    }
    (void)event;
    // Copying many files sends a burst of events; read the folder once it settles.
    rescanTimer_.StartOnce(300);
}

void ViewerFrame::rescanFolder() {
    if (!catalog_ || !catalog_->isListing) return;
    const auto current = selectedPage();
    const std::vector<Page> order = reader_->album() ? reader_->album()->pages : std::vector<Page>();
    const int position = reader_->model().index();
    // Opening the current file keeps it listed even if it is hidden.
    const wxString entry = current && current->isLocal() && wxFileName::FileExists(current->file) ? current->file : catalog_->location;
    const AlbumPtr catalog = catalog_;
    std::thread([this, alive = alive_, entry, catalog, current, order, position] {
        AlbumPtr fresh;
        try {
            fresh = Album::open({entry});
        } catch (const TViewError &) {
        }
        wxTheApp->CallAfter([this, alive, fresh, catalog, current, order, position] {
            if (!*alive || catalog_ != catalog) return;
            if (!fresh) {
                // Every image was removed.
                if (wxFileName::DirExists(catalog->location)) {
                    setCatalog(nullptr);
                    reader_->setAlbum(nullptr);
                }
                return;
            }
            std::unordered_set<Page, PageHash> before(catalog->pages.begin(), catalog->pages.end());
            std::unordered_set<Page, PageHash> after(fresh->pages.begin(), fresh->pages.end());
            if (before == after) return;
            std::map<wxString, Page> byFile;
            for (const Page &page : fresh->pages)
                if (page.isLocal()) byFile.emplace(Text::pathKey(page.file), page);
            auto match = [&](const Page &page) -> std::optional<Page> {
                const auto found = page.isLocal() ? byFile.find(Text::pathKey(page.file)) : byFile.end();
                if (found != byFile.end()) return found->second;
                return std::nullopt;
            };
            // Stay on the current file, or move to its nearest neighbor that still exists.
            std::optional<Page> focus = current ? match(*current) : std::nullopt;
            for (int i = position + 1; !focus && i < int(order.size()); ++i) focus = match(order[size_t(i)]);
            for (int i = std::min(position, int(order.size())) - 1; !focus && i >= 0; --i) focus = match(order[size_t(i)]);
            setCatalog(fresh);
            arrange(focus);
        });
    }).detach();
}
