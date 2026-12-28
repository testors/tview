#include "ViewerFrame.h"
#include "Dialogs.h"
#include "PageList.h"
#include "Reader.h"
#include "core/Errors.h"
#include "core/Formats.h"
#include "core/Store.h"
#include "core/Text.h"
#include "platform/Platform.h"

#include <wx/app.h>
#include <wx/display.h>
#include <wx/filedlg.h>
#include <wx/dirdlg.h>
#include <wx/fswatcher.h>
#include <wx/log.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/tokenzr.h>
#include <climits>
#include <random>
#include <thread>

// ---- MenuModel

static bool shownAsAccelerator(const wxString &hint) {
#ifdef __WXOSX__
    // macOS menus show only real key equivalents; viewer keys work through the window anyway.
    (void)hint;
    return false;
#else
    // Keys wx cannot parse (arrows, keypad) or the toolkit cannot show (Tab in GTK) are written
    // after the label instead. The menus are popups, so this changes only how the key is shown.
#ifdef __WXGTK__
    if (hint.EndsWith("Tab")) return false;
#endif
    wxLogNull quiet;
    std::unique_ptr<wxAcceleratorEntry> entry(wxAcceleratorEntry::Create("\t" + hint));
    return entry && entry->IsOk();
#endif
}

void MenuModel::add(const wxString &label, std::function<void()> run, const wxString &hint, bool checked, bool enabled) {
    // Menus are rebuilt each time they open; ids cycle through a range clear of wx's standard ids
    // (which macOS moves into the application menu), so none are reserved and leaked.
    static int next = 0;
    const int id = 20000 + (next++ % 10000);
    wxString text = label;
    if (!hint.empty()) text += shownAsAccelerator(hint) ? "\t" + hint : "    (" + hint + ")";
    wxMenuItem *item = checked ? menu_->AppendCheckItem(id, text) : menu_->Append(id, text);
    if (checked) item->Check(true);
    item->Enable(enabled);
    (*callbacks_)[id] = std::move(run);
}

MenuModel MenuModel::submenu(const wxString &title, bool enabled) {
    auto *sub = new wxMenu;
    wxMenuItem *item = menu_->AppendSubMenu(sub, title);
    item->Enable(enabled);
    return MenuModel(sub, callbacks_);
}

void MenuModel::separator() {
    if (menu_->GetMenuItemCount() > 0) menu_->AppendSeparator();
}

bool MenuModel::run(int id) const {
    const auto found = callbacks_->find(id);
    if (found == callbacks_->end()) return false;
    // Copy: the callback may rebuild menus.
    const std::function<void()> call = found->second;
    if (call) call();
    return true;
}

// ---- Window

ViewerFrame::ViewerFrame() : wxFrame(nullptr, wxID_ANY, "TView", wxDefaultPosition, wxSize(960, 604)) {
    SetMinSize(FromDIP(wxSize(150, 96)));
    order_ = pageOrderFromKey(Store::string("pageOrder"));
    descending_ = Store::flag("sortDescending", false);
    grouped_ = Store::flag("grouped", false);
    reader_ = new Reader(this);
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(reader_, 1, wxEXPAND);
    SetSizer(sizer);
    restoreGeometry();

    Overlay &overlay = reader_->overlay();
    overlay.perform = [this](Action action) { perform(action); };
    overlay.showMenu = [this](MenuGroup group, const wxRect &anchor) { popup(group, anchor); };
    overlay.goTo = [this](int page) { reader_->change([page](ReaderModel &m) { m.go(page); }); };
    overlay.setZoom = [this](double zoom) { reader_->change([zoom](ReaderModel &m) { m.setZoom(zoom); }); };
    reader_->overlayState = [this] { return overlayState(); };
    reader_->onChange = [this] { refresh(); };
    reader_->onFrameChange = [this] { reader_->Refresh(false); };
    reader_->onDoubleClick = [this] { perform(Action::fullscreen); };
    reader_->onDrop = [this](const std::vector<wxString> &paths) { open(paths); };
    reader_->contextMenu = [this](const wxPoint &point) { showContextMenu(point); };
    reader_->dragFile = [this]() -> wxString {
        try {
            return originalFile();
        } catch (const TViewError &e) {
            alert(e.message);
            return {};
        }
    };

    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent &event) {
        if (!key(Shortcuts::chord(event), event.IsAutoRepeat())) event.Skip();
    });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent &event) {
        ++request_;
        slideshow(0);
        saveGeometry();
        stopWatchingFolder();
        *alive_ = false;
        if (onClosed) onClosed();
        event.Skip(); // destroys the window
    });
    slideTimer_.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        const std::vector<int> shown = reader_->model().presented();
        if ((shown.empty() ? 0 : shown.back()) + 1 >= reader_->model().count()) slideshow(0);
        else reader_->change([](ReaderModel &m) { m.step(1); });
    }, slideTimer_.GetId());
    rescanTimer_.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) { rescanFolder(); }, rescanTimer_.GetId());
    Bind(wxEVT_FULLSCREEN, [this](wxFullScreenEvent &event) {
        reader_->Refresh(false);
        event.Skip();
    });
}

ViewerFrame::~ViewerFrame() { *alive_ = false; }

std::optional<Page> ViewerFrame::selectedPage() const {
    const AlbumPtr &album = reader_->album();
    if (!album || reader_->model().index() >= int(album->pages.size())) return std::nullopt;
    return album->pages[size_t(reader_->model().index())];
}

bool ViewerFrame::isOpening() const { return opening_; }

void ViewerFrame::saveGeometry() {
    if (IsFullScreen()) return;
    const wxRect rect = GetRect();
    Store::setString("windowGeometry", wxString::Format("%d,%d,%d,%d,%d", rect.x, rect.y, rect.width, rect.height, IsMaximized() ? 1 : 0));
}

void ViewerFrame::restoreGeometry() {
    wxStringTokenizer parts(Store::string("windowGeometry"), ",");
    long values[5] = {0, 0, 0, 0, 0};
    int n = 0;
    while (parts.HasMoreTokens() && n < 5) parts.GetNextToken().ToLong(&values[n++]);
    const wxRect rect{int(values[0]), int(values[1]), int(values[2]), int(values[3])};
    if (n == 5 && rect.width >= 150 && rect.height >= 96 && wxDisplay::GetFromPoint(rect.GetPosition() + rect.GetSize() / 2) != wxNOT_FOUND) {
        SetSize(rect);
        if (values[4]) Maximize();
    } else {
        SetSize(FromDIP(wxSize(960, 604)));
        Centre();
    }
}

void ViewerFrame::setCatalog(const AlbumPtr &catalog) {
    catalog_ = catalog;
    watchCatalogFolder();
}

void ViewerFrame::open(const std::vector<wxString> &paths, const wxString &at) {
    if (paths.empty()) return;
    if (paths.size() == 1 && !wxFileName::Exists(paths.front())) {
        alert(wxString::Format(K("‘%s’ 항목을 찾을 수 없습니다."), Text::lastComponent(paths.front())));
        return;
    }
    const int ticket = ++request_;
    slideshow(0);
    opening_ = true;
    reader_->setBusy(true);
    const wxString resume = at.empty() ? ReadingPositions::page(paths) : at;
    std::thread([this, alive = alive_, paths, ticket, resume] {
        AlbumPtr album;
        wxString error;
        try {
            album = Album::open(paths);
        } catch (const TViewError &e) {
            error = e.message;
        } catch (const std::exception &e) {
            error = wxString::FromUTF8(e.what());
        }
        wxTheApp->CallAfter([this, alive, paths, ticket, resume, album, error] {
            if (!*alive || request_ != ticket) return;
            opening_ = false;
            reader_->setBusy(false);
            if (!album) {
                alert(error);
                return;
            }
            if (paths.size() == 1) RecentItems::note(paths.front());
            setCatalog(album);
            exported_.clear();
            std::optional<Page> focus;
            if (!resume.empty())
                for (const Page &page : album->pages)
                    if (page.name == resume) {
                        focus = page;
                        break;
                    }
            arrange(focus ? focus : std::optional<Page>(album->pages[size_t(album->start)]), false);
        });
    }).detach();
}

void ViewerFrame::refresh() {
    const AlbumPtr &album = reader_->album();
    const ReaderModel &model = reader_->model();
    if (album && model.index() < int(album->pages.size())) {
        const Page &page = album->pages[size_t(model.index())];
        const wxString title = wxString::Format(wxString::FromUTF8("%s  [%s] — %s %d%% — TView"), page.name, model.pageLabel(),
                                                model.displayMode(), int(std::lround(model.zoom() * 100)));
        if (GetTitle() != title) SetTitle(title);
        const wxString position = album->location + "\n" + page.name;
        if (position != savedPosition_) {
            savedPosition_ = position;
            ReadingPositions::save(page, *album);
        }
    } else if (GetTitle() != "TView") {
        SetTitle("TView");
    }
    followImageSize();
}

bool ViewerFrame::windowFollowsImage() { return Store::flag("fitWindowToImage", false); }

// BandiView's "이미지 크기에 맞춰 창 크기 조절". A webtoon strip has no single image to fit, and a
// maximized or full-screen window keeps its size.
void ViewerFrame::followImageSize() {
    const AlbumPtr &album = reader_->album();
    const ReaderModel &model = reader_->model();
    if (!album) {
        fittedPages_.clear();
        return;
    }
    if (model.mode() == ViewMode::webtoon || !model.presentedSizesKnown()) return;
    std::vector<Page> shown;
    for (int page : model.presented()) {
        if (page >= int(album->pages.size())) return;
        shown.push_back(album->pages[size_t(page)]);
    }
    if (shown == fittedPages_ && model.turns() == fittedTurns_) return;
    // Recorded before resizing: the resize lays out again and comes back here.
    fittedPages_ = std::move(shown);
    fittedTurns_ = model.turns();
    if (windowFollowsImage() && !IsFullScreen() && !IsMaximized() && !IsIconized()) fitWindowToImage();
}

Overlay::State ViewerFrame::overlayState() {
    Overlay::State s;
    const ReaderModel &model = reader_->model();
    s.count = model.count();
    s.index = model.index();
    s.pageLabel = model.pageLabel();
    s.canPrev = model.index() > 0;
    const std::vector<int> shown = model.presented();
    s.canNext = (shown.empty() ? model.index() : shown.back()) + 1 < model.count();
    s.zoom = model.zoom();
    Playback &player = reader_->playback();
    s.frames = player.count();
    s.frame = player.index();
    s.playing = player.playing();
    Overlay &overlay = reader_->overlay();
    if (overlay.showInfo && reader_->album() && model.count() > 0) {
        const Picture *picture = reader_->currentPicture();
        s.info = reader_->album()->pages[size_t(model.index())].name + "\n" + (picture ? picture->details : wxString());
        const wxString layerLine = reader_->layerInfoLine();
        if (!layerLine.empty()) s.info += "\n" + layerLine;
    }
    reader_->fillLayerOverlayState(s);
    wxString status;
    if (overlay.showMini && IsFullScreen() && reader_->album() && model.count() > 0)
        status = reader_->album()->pages[size_t(model.index())].name + "  " + model.pageLabel();
    if (overlay.showAnimation && model.count() > 0) {
        const wxString animation = player.count() > 1
                                       ? wxString::Format(K("프레임 %d / %d   %s"), player.index() + 1, player.count(), player.playing() ? K("재생") : K("정지"))
                                       : K("정지 이미지");
        status += (status.empty() ? wxString() : wxString::FromUTF8("    ·    ")) + animation;
    }
    s.status = status;
    return s;
}

void ViewerFrame::alert(const wxString &message) { showMessage(this, message); }

void ViewerFrame::choose(bool folder) {
    if (folder) {
        wxDirDialog dialog(this, K("폴더 열기"));
        if (dialog.ShowModal() == wxID_OK) open({dialog.GetPath()});
        return;
    }
    wxFileDialog dialog(this, K("이미지 또는 압축 파일 열기"), {}, {}, Formats::dialogWildcard(), wxFD_OPEN | wxFD_FILE_MUST_EXIST | wxFD_MULTIPLE);
    if (dialog.ShowModal() != wxID_OK) return;
    wxArrayString paths;
    dialog.GetPaths(paths);
    if (!paths.empty()) open(std::vector<wxString>(paths.begin(), paths.end()));
}

void ViewerFrame::selectPage() {
    const AlbumPtr &album = reader_->album();
    if (!album) {
        choose(false);
        return;
    }
    PageList dialog(this, album, reader_->model().index());
    if (dialog.ShowModal() == wxID_OK && dialog.chosenPage() >= 0) {
        const int page = dialog.chosenPage();
        reader_->change([page](ReaderModel &m) { m.go(page); });
    }
}

void ViewerFrame::saveBookmark() {
    const auto page = selectedPage();
    if (!page) return;
    Bookmarks::add({page->isLocal() ? page->file : reader_->album()->location, page->name});
}

void ViewerFrame::resume(const wxString &path, const wxString &name) {
    if (!path.empty()) open({path}, name);
}

void ViewerFrame::slideshow(int seconds) {
    slideTimer_.Stop();
    slideSeconds_ = seconds;
    if (seconds <= 0 || reader_->model().count() <= 1) {
        slideSeconds_ = 0;
        return;
    }
    slideTimer_.Start(seconds * 1000);
}

bool ViewerFrame::key(const wxString &chord, bool repeat) {
    if (chord.empty()) return false;
    if (chord.StartsWith("Ctrl+") && chord.length() == 6 && chord.Last() >= '1' && chord.Last() <= '9') {
        slideshow(int(chord.Last().GetValue() - '0'));
        return true;
    }
    if (chord == "Ctrl+Z" || chord == wxString::FromUTF8("⌘+Z")) {
        if (!repeat) undo();
        return true;
    }
    if (chord == "Ctrl+Shift+Z" || chord == wxString::FromUTF8("⌘+Shift+Z")) {
        if (!repeat) redo();
        return true;
    }
    const Action *bound = Shortcuts::binding(chord);
    if (!bound) return false;
    const Action action = *bound;
    if (chord == "Esc" && IsFullScreen()) {
        toggleFullScreen();
        return true;
    }
    if (chord == "Space" && reader_->playback().count() > 1) {
        if (!repeat) reader_->playback().toggle();
        return true;
    }
    // A held key must not repeat a file operation or close the next window as well.
    if (repeat && (action == Action::trash || action == Action::deleteFile || action == Action::shelfMove || action == Action::shelfCopy ||
                   action == Action::quit))
        return true;
    if (reader_->model().mode() == ViewMode::webtoon && (chord == "PgDn" || chord == "PgUp")) {
        const int direction = chord == "PgDn" ? 1 : -1;
        reader_->change([direction](ReaderModel &m) { m.arrow(0, direction, true); });
    } else {
        perform(action);
    }
    return true;
}

void ViewerFrame::toggleFullScreen() {
    if (IsFullScreen()) {
        ShowFullScreen(false);
        if (wasMaximized_) Maximize();
    } else {
        wasMaximized_ = IsMaximized();
        ShowFullScreen(true, wxFULLSCREEN_ALL);
    }
    reader_->relayoutOverlay();
}

void ViewerFrame::setBorderHidden(bool hidden) {
    reader_->overlay().borderHidden = hidden;
    long style = GetWindowStyleFlag();
    if (hidden) style = (style & ~(wxCAPTION | wxRESIZE_BORDER | wxSYSTEM_MENU | wxCLOSE_BOX | wxMINIMIZE_BOX | wxMAXIMIZE_BOX)) | wxBORDER_NONE;
    else style = (style & ~wxBORDER_NONE) | wxDEFAULT_FRAME_STYLE;
    SetWindowStyleFlag(style);
    Refresh();
}

void ViewerFrame::setFloating(bool floating) {
    floating_ = floating;
    long style = GetWindowStyleFlag();
    SetWindowStyleFlag(floating ? style | wxSTAY_ON_TOP : style & ~wxSTAY_ON_TOP);
}

void ViewerFrame::fitWindowToImage() {
    const auto natural = reader_->model().naturalDisplaySize();
    if (!natural || IsFullScreen()) return;
    if (IsMaximized()) Maximize(false);
    const int displayIndex = wxDisplay::GetFromWindow(this);
    const wxRect screen = wxDisplay(displayIndex == wxNOT_FOUND ? 0u : unsigned(displayIndex)).GetClientArea();
    const wxSize decoration = GetSize() - GetClientSize();
    // Layout arithmetic can leave 320.0000001 for a 320-pixel image; that still needs 320.
    const auto whole = [](double v) { return int(std::ceil(v - 0.001)); };
    wxSize content(whole(natural->first), whole(natural->second) + reader_->overlay().topInset());
    content.IncTo(GetMinClientSize());
    content.DecTo(screen.GetSize() - decoration);
    wxRect target(GetPosition(), content + decoration);
    target.x = std::clamp(target.x, screen.x, std::max(screen.x, screen.GetRight() - target.width));
    target.y = std::clamp(target.y, screen.y, std::max(screen.y, screen.GetBottom() - target.height));
    SetSize(target);
}

void ViewerFrame::perform(Action action) {
    Reader *view = reader_;
    auto change = [view](const std::function<void(ReaderModel &)> &fn) { view->change(fn); };
    auto effects = [view](const std::function<void(ImageEffects &)> &fn) {
        ImageEffects e = view->effects();
        fn(e);
        view->setEffects(e);
    };
    Overlay &overlay = view->overlay();
    switch (action) {
    case Action::open: choose(false); break;
    case Action::folder: choose(true); break;
    case Action::close:
        ++request_;
        opening_ = false;
        view->setBusy(false);
        slideshow(0);
        setCatalog(nullptr);
        exported_.clear();
        view->setAlbum(nullptr);
        break;
    // Like closing BandiView: this window only. Closing the last window quits TView.
    case Action::quit: Close(); break;
    case Action::newWindow: if (createWindow) createWindow(); break;
    case Action::list: selectPage(); break;
    case Action::next: change([](ReaderModel &m) { m.step(1); }); break;
    case Action::prev: change([](ReaderModel &m) { m.step(-1); }); break;
    case Action::nextFile: change([](ReaderModel &m) { m.step(1, true); }); break;
    case Action::prevFile: change([](ReaderModel &m) { m.step(-1, true); }); break;
    case Action::nextTen: change([](ReaderModel &m) { m.go(m.index() + 10); }); break;
    case Action::prevTen: change([](ReaderModel &m) { m.go(m.index() - 10); }); break;
    case Action::first: change([](ReaderModel &m) { m.go(0); }); break;
    case Action::last: change([](ReaderModel &m) { m.go(m.count() - 1); }); break;
    case Action::nextAlbum:
    case Action::prevAlbum:
        if (view->album()) {
            const wxString next = view->album()->adjacent(action == Action::nextAlbum ? 1 : -1);
            if (!next.empty()) open({next});
        }
        break;
    case Action::left: change([](ReaderModel &m) { m.arrow(-1, 0); }); break;
    case Action::right: change([](ReaderModel &m) { m.arrow(1, 0); }); break;
    case Action::up: change([](ReaderModel &m) { m.arrow(0, -1); }); break;
    case Action::down: change([](ReaderModel &m) { m.arrow(0, 1); }); break;
    case Action::space: change([](ReaderModel &m) { m.arrow(0, 1, m.mode() == ViewMode::webtoon); }); break;
    case Action::original: change([](ReaderModel &m) { m.selectMode(ViewMode::original); }); break;
    case Action::fit: change([](ReaderModel &m) { m.selectMode(ViewMode::fit); }); break;
    case Action::width: change([](ReaderModel &m) { m.selectMode(ViewMode::width); }); break;
    case Action::spread: change([](ReaderModel &m) { m.selectMode(ViewMode::spread); }); break;
    case Action::manga: change([](ReaderModel &m) { m.selectMode(ViewMode::manga); }); break;
    case Action::webtoon: change([](ReaderModel &m) { m.selectMode(ViewMode::webtoon); }); break;
    case Action::pair: change([](ReaderModel &m) { m.toggleSpread(); }); break;
    case Action::stretch: change([](ReaderModel &m) { m.toggleStretch(); }); break;
    case Action::cover: change([](ReaderModel &m) { m.toggleCover(); }); break;
    case Action::zoomIn: change([](ReaderModel &m) { m.zoomBy(1); }); break;
    case Action::zoomOut: change([](ReaderModel &m) { m.zoomBy(-1); }); break;
    case Action::fineIn: change([](ReaderModel &m) { m.zoomBy(1, true); }); break;
    case Action::fineOut: change([](ReaderModel &m) { m.zoomBy(-1, true); }); break;
    case Action::actual: change([](ReaderModel &m) { m.setZoom(1.0); }); break;
    case Action::reset: change([](ReaderModel &m) { m.setZoom(std::nullopt); }); break;
    case Action::rotateLeft: change([](ReaderModel &m) { m.rotate(-1); }); break;
    case Action::rotateRight: change([](ReaderModel &m) { m.rotate(1); }); break;
    case Action::fullscreen: toggleFullScreen(); break;
    case Action::maximize:
        if (!IsFullScreen()) Maximize(!IsMaximized());
        break;
    case Action::floating: setFloating(!floating_); break;
    case Action::info: overlay.showInfo = !overlay.showInfo; view->Refresh(false); break;
    case Action::top:
        overlay.topPinned = !overlay.topPinned;
        Store::setFlag("topPinned", overlay.topPinned);
        view->relayoutOverlay();
        break;
    case Action::bar:
        overlay.barPinned = !overlay.barPinned;
        Store::setFlag("barPinned", overlay.barPinned);
        view->relayoutOverlay();
        break;
    case Action::zoomMenu: overlay.showZoom = !overlay.showZoom; view->relayoutOverlay(); break;
    case Action::layerPanel:
        overlay.showLayers = !overlay.showLayers;
        if (overlay.showLayers) view->ensureLayersLoaded();
        view->relayoutOverlay();
        break;
    case Action::animNext:
        if (view->playback().count() > 1) view->playback().seek(view->playback().index() + 1);
        else if (view->hasLayers()) view->stepSoloLayer(1);
        break;
    case Action::animPrev:
        if (view->playback().count() > 1) view->playback().seek(view->playback().index() - 1);
        else if (view->hasLayers()) view->stepSoloLayer(-1);
        break;
    case Action::animFirst:
        if (view->playback().count() > 1) view->playback().seek(0);
        else if (view->hasLayers()) view->resetLayers();
        break;
    case Action::animLast:
        if (view->playback().count() > 1) view->playback().seek(view->playback().count() - 1);
        else if (view->hasLayers()) view->stepSoloLayer(INT_MAX);
        break;
    case Action::animPlay: view->playback().toggle(); break;
    case Action::animInfo: overlay.showAnimation = !overlay.showAnimation; view->Refresh(false); break;
    case Action::randomNext:
    case Action::randomPrev: {
        static std::mt19937 random(std::random_device{}());
        const int count = view->model().count();
        if (count <= 1) break;
        const int choice = std::uniform_int_distribution<int>(0, count - 2)(random);
        const int direction = action == Action::randomNext ? 1 : -1;
        change([direction, choice](ReaderModel &m) { m.random(direction, choice); });
        break;
    }
    case Action::copy: case Action::copyExif: case Action::copyPath: case Action::copyView: case Action::copyFile:
    case Action::trash: case Action::deleteFile: case Action::gps: case Action::editor: case Action::printImage:
    case Action::wallpaper: case Action::rename: case Action::shelfCopy: case Action::shelfMove:
        try {
            doFile(action);
        } catch (const TViewError &e) {
            alert(e.message);
        }
        break;
    case Action::frame:
        if (!IsFullScreen()) setBorderHidden(!overlay.borderHidden);
        break;
    case Action::mini: overlay.showMini = !overlay.showMini; view->Refresh(false); break;
    case Action::fitWindow: fitWindowToImage(); break;
    case Action::groupMenu: overlay.popupGroup(MenuGroup::group); break;
    case Action::sortMenu: overlay.popupGroup(MenuGroup::sort); break;
    case Action::shelfMenu: overlay.popupGroup(MenuGroup::shelf); break;
    case Action::fileMenu: overlay.popupGroup(MenuGroup::file); break;
    case Action::imageMenu: overlay.popupGroup(MenuGroup::image); break;
    case Action::bookmarkMenu: overlay.popupGroup(MenuGroup::bookmarks); break;
    case Action::slideMenu: overlay.popupGroup(MenuGroup::slideshow); break;
    case Action::preferences: preferences(); break;
    case Action::center: change([](ReaderModel &m) { m.scrollTo(0.5, 0.5); }); break;
    case Action::upperLeft: change([](ReaderModel &m) { m.scrollTo(0, 0); }); break;
    case Action::upperRight: change([](ReaderModel &m) { m.scrollTo(1, 0); }); break;
    case Action::lowerLeft: change([](ReaderModel &m) { m.scrollTo(0, 1); }); break;
    case Action::lowerRight: change([](ReaderModel &m) { m.scrollTo(1, 1); }); break;
    case Action::nearest: effects([](ImageEffects &e) { e.filter = ImageEffects::Filter::nearest; }); break;
    case Action::smooth: effects([](ImageEffects &e) { e.filter = ImageEffects::Filter::smooth; }); break;
    case Action::sharpen: effects([](ImageEffects &e) { e.filter = ImageEffects::Filter::sharpen; }); break;
    case Action::negative: effects([](ImageEffects &e) { e.negative = !e.negative; }); break;
    case Action::gray: effects([](ImageEffects &e) { e.gray = !e.gray; }); break;
    case Action::sepia: effects([](ImageEffects &e) { e.sepia = !e.sepia; }); break;
    case Action::flip: effects([](ImageEffects &e) { e.flip = !e.flip; }); break;
    case Action::mirror: effects([](ImageEffects &e) { e.mirror = !e.mirror; }); break;
    case Action::gamma: gamma(); break;
    case Action::transparency: view->setBackgroundStyle((view->backgroundStyle() + 1) % 3); break;
    case Action::rotateZero: change([](ReaderModel &m) { m.setRotation(0); }); break;
    case Action::rotate90Left: change([](ReaderModel &m) { m.setRotation(3); }); break;
    case Action::rotate90Right: change([](ReaderModel &m) { m.setRotation(1); }); break;
    case Action::rotate180: change([](ReaderModel &m) { m.setRotation(2); }); break;
    case Action::zoomLock: change([](ReaderModel &m) { m.toggleZoomLock(); }); break;
    case Action::bookmark: saveBookmark(); break;
    case Action::recentBookmark: {
        const auto saved = Bookmarks::all();
        if (!saved.empty()) resume(saved.front().path, saved.front().name);
        break;
    }
    case Action::stop: slideshow(0); break;
    case Action::reveal:
        if (const auto page = selectedPage()) Platform::revealInFileManager(page->isLocal() ? page->file : view->album()->location);
        break;
    case Action::shortcuts: help(); break;
    case Action::about: about(); break;
    }
}

void ViewerFrame::popup(MenuGroup group, const wxRect &anchor) {
    wxMenu menu;
    MenuModel model(&menu);
    buildMenu(group, model);
    const int id = reader_->GetPopupMenuSelectionFromUser(menu, wxPoint(anchor.x, anchor.GetBottom() + 1));
    if (id != wxID_NONE) model.run(id);
}

void ViewerFrame::showContextMenu(const wxPoint &point) {
    wxMenu menu;
    MenuModel model(&menu);
    buildContextMenu(model);
    const int id = reader_->GetPopupMenuSelectionFromUser(menu, point);
    if (id != wxID_NONE) model.run(id);
}
