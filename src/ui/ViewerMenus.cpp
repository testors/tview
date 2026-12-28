#include "Reader.h"
#include "ViewerFrame.h"
#include "core/Errors.h"
#include "core/Store.h"
#include "core/Text.h"
#include "platform/Platform.h"

#include <wx/filename.h>
#include <wx/menu.h>

void ViewerFrame::addAction(MenuModel &menu, Action action, bool checked, bool enabled) {
    wxString label = Shortcuts::label(action);
    if (action == Action::reveal) label = Platform::fileManagerName() + K("에서 보기");
    menu.add(label, [this, action] { perform(action); }, Shortcuts::hint(action), checked, enabled);
}

void ViewerFrame::submenu(MenuModel &menu, const wxString &title, const std::vector<Action> &actions) {
    MenuModel sub = menu.submenu(title);
    const auto page = selectedPage();
    const ImageEffects &effects = reader_->effects();
    for (Action action : actions) {
        bool enabled;
        switch (action) {
        case Action::trash: case Action::deleteFile: case Action::rename: enabled = page && page->isLocal(); break;
        case Action::animPlay: case Action::animPrev: case Action::animNext: case Action::animFirst: case Action::animLast:
            enabled = reader_->playback().count() > 1;
            break;
        default: enabled = page.has_value(); break;
        }
        bool checked = false;
        switch (action) {
        case Action::nearest: checked = effects.filter == ImageEffects::Filter::nearest; break;
        case Action::smooth: checked = effects.filter == ImageEffects::Filter::smooth; break;
        case Action::sharpen: checked = effects.filter == ImageEffects::Filter::sharpen; break;
        case Action::flip: checked = effects.flip; break;
        case Action::mirror: checked = effects.mirror; break;
        case Action::negative: checked = effects.negative; break;
        case Action::gray: checked = effects.gray; break;
        case Action::sepia: checked = effects.sepia; break;
        default: break;
        }
        if (action == Action::animPlay) {
            sub.add(reader_->playback().playing() ? K("일시정지") : K("재생"), [this] { perform(Action::animPlay); }, "Space", false, enabled);
        } else {
            addAction(sub, action, checked, enabled);
        }
    }
}

void ViewerFrame::sortingMenu(MenuModel &menu) {
    for (PageOrder choice : {PageOrder::name, PageOrder::modified, PageOrder::bytes, PageOrder::kind})
        menu.add(pageOrderLabel(choice), [this, choice] {
            order_ = choice;
            Store::setString("pageOrder", pageOrderKey(choice));
            arrange();
        }, {}, order_ == choice);
    menu.separator();
    menu.add(K("내림차순"), [this] {
        descending_ = !descending_;
        Store::setFlag("sortDescending", descending_);
        arrange();
    }, {}, descending_);
}

wxString ViewerFrame::shelf(int slot) const { return Store::string(wxString::Format("shelf-%d", slot)); }

void ViewerFrame::shelfMenu(MenuModel &menu) {
    const bool selected = selectedPage().has_value();
    for (int i = 0; i < 4; ++i) {
        const wxString folder = shelf(i);
        MenuModel sub = menu.submenu(wxString::Format(K("보관함 %d · %s"), i + 1, folder.empty() ? K("폴더 지정") : Text::lastComponent(folder)));
        for (bool move : {false, true}) {
            const wxString hint = i == 0 ? (move ? wxString("Ctrl+Insert") : wxString("Insert")) : wxString();
            sub.add(move ? K("이동") : K("복사"), [this, i, move] { transfer(i, move); }, hint, false, selected);
        }
        sub.separator();
        sub.add(K("폴더 지정…"), [this, i] { chooseShelf(i); });
        if (!folder.empty()) sub.add(Platform::fileManagerName() + K("에서 열기"), [folder] { Platform::openFolder(folder); });
    }
}

void ViewerFrame::recentMenu(MenuModel &menu) {
    const std::vector<wxString> paths = RecentItems::all();
    MenuModel sub = menu.submenu(K("최근 항목"), !paths.empty());
    for (const wxString &path : paths) {
        const wxString name = Text::lastComponent(path);
        // Tell apart items of the same name from different folders.
        const auto same = std::count_if(paths.begin(), paths.end(), [&](const wxString &p) { return Text::lastComponent(p) == name; });
        const wxString label = same > 1 ? name + wxString::FromUTF8(" — ") + Text::lastComponent(Text::parentFolder(path)) : name;
        sub.add(label, [this, path] { open({path}); });
    }
    if (!paths.empty()) {
        sub.separator();
        sub.add(K("목록 지우기"), [] { RecentItems::clear(); });
    }
}

void ViewerFrame::undoItems(MenuModel &menu) {
    menu.add(undo_.empty() ? K("실행 취소") : wxString::Format(K("‘%s’ 실행 취소"), undo_.back().name), [this] { undo(); }, "Ctrl+Z", false, !undo_.empty());
    menu.add(redo_.empty() ? K("다시 실행") : wxString::Format(K("‘%s’ 다시 실행"), redo_.back().name), [this] { redo(); }, "Ctrl+Shift+Z", false,
             !redo_.empty());
}

void ViewerFrame::buildMenu(MenuGroup group, MenuModel &menu) {
    const bool loaded = reader_->model().count() > 0;
    const ReaderModel &model = reader_->model();
    Overlay &overlay = reader_->overlay();
    switch (group) {
    case MenuGroup::file:
        for (Action a : {Action::open, Action::folder, Action::newWindow}) addAction(menu, a);
        recentMenu(menu);
        menu.separator();
        for (Action a : {Action::list, Action::reveal, Action::copy, Action::close}) addAction(menu, a, false, loaded);
        menu.separator();
        submenu(menu, K("파일 작업"), {Action::rename, Action::trash, Action::deleteFile, Action::copyFile, Action::copyView, Action::copyPath,
                                     Action::copyExif, Action::editor, Action::gps, Action::printImage, Action::wallpaper});
        undoItems(menu);
        menu.separator();
        menu.add(K("일괄 처리…"), [this] { if (chooseBatch) chooseBatch(); });
        addAction(menu, Action::preferences);
        addAction(menu, Action::shortcuts);
        addAction(menu, Action::about);
        addAction(menu, Action::quit);
        break;
    case MenuGroup::bookmarks: {
        const auto saved = Bookmarks::all();
        addAction(menu, Action::bookmark, false, loaded);
        addAction(menu, Action::recentBookmark, false, !saved.empty());
        if (!saved.empty()) menu.separator();
        for (const Store::Entry &entry : saved) menu.add(entry.name, [this, entry] { resume(entry.path, entry.name); });
        break;
    }
    case MenuGroup::zoom:
        for (Action a : {Action::zoomIn, Action::zoomOut, Action::actual, Action::reset}) addAction(menu, a, false, loaded);
        addAction(menu, Action::zoomLock, model.zoomLocked());
        addAction(menu, Action::fitWindow, false, loaded);
        addAction(menu, Action::zoomMenu, overlay.showZoom);
        break;
    case MenuGroup::sort: sortingMenu(menu); break;
    case MenuGroup::shelf: shelfMenu(menu); break;
    case MenuGroup::group:
        menu.add(K("이름이 같은 RAW·JPG 묶기"), [this] {
            grouped_ = !grouped_;
            Store::setFlag("grouped", grouped_);
            arrange();
        }, {}, grouped_);
        break;
    case MenuGroup::image: {
        const std::vector<std::pair<Action, ViewMode>> modes = {{Action::original, ViewMode::original}, {Action::fit, ViewMode::fit},
                                                                {Action::width, ViewMode::width}, {Action::spread, ViewMode::spread},
                                                                {Action::manga, ViewMode::manga}, {Action::webtoon, ViewMode::webtoon}};
        for (const auto &m : modes) addAction(menu, m.first, model.mode() == m.second);
        menu.separator();
        addAction(menu, Action::stretch, model.stretch());
        addAction(menu, Action::cover, model.cover());
        menu.separator();
        for (Action a : {Action::rotateLeft, Action::rotateRight, Action::info}) addAction(menu, a, a == Action::info && overlay.showInfo, loaded);
        submenu(menu, K("이미지 처리"), {Action::nearest, Action::smooth, Action::sharpen, Action::negative, Action::gamma, Action::flip, Action::mirror,
                                       Action::transparency, Action::gray, Action::sepia, Action::rotateZero, Action::rotate90Left, Action::rotate90Right,
                                       Action::rotate180});
        submenu(menu, K("애니메이션"), {Action::animPlay, Action::animPrev, Action::animNext, Action::animFirst, Action::animLast, Action::animInfo});
        {
            const bool hasLayers = reader_->hasLayers();
            MenuModel layers = menu.submenu(K("레이어"), hasLayers || reader_->layerSync());
            addAction(layers, Action::layerPanel, overlay.showLayers, hasLayers);
            layers.separator();
            layers.add(K("이전 레이어 단독 보기"), [this] { reader_->stepSoloLayer(-1); }, Shortcuts::hint(Action::animPrev), false, hasLayers);
            layers.add(K("다음 레이어 단독 보기"), [this] { reader_->stepSoloLayer(1); }, Shortcuts::hint(Action::animNext), false, hasLayers);
            layers.add(K("원래대로 (합성 이미지)"), [this] { reader_->resetLayers(); }, Shortcuts::hint(Action::animFirst), false,
                       reader_->layersModified());
            layers.separator();
            layers.add(K("다른 파일에도 적용"), [this] { reader_->toggleLayerSync(); }, {}, reader_->layerSync(),
                       hasLayers || reader_->layerSync());
        }
        addAction(menu, Action::frame, overlay.borderHidden);
        addAction(menu, Action::mini, overlay.showMini);
        addAction(menu, Action::fullscreen, IsFullScreen());
        addAction(menu, Action::maximize, IsMaximized());
        addAction(menu, Action::floating, floating_);
        break;
    }
    case MenuGroup::slideshow:
        addAction(menu, Action::stop, false, slideSeconds_ > 0);
        menu.separator();
        for (int n = 1; n <= 9; ++n)
            menu.add(wxString::Format(K("%d초 간격"), n), [this, n] { slideshow(n); }, wxString::Format("Ctrl+%d", n), slideSeconds_ == n, model.count() > 1);
        break;
    }
}

void ViewerFrame::buildContextMenu(MenuModel &menu) {
    for (MenuGroup group : allMenuGroups()) {
        MenuModel sub = menu.submenu(menuGroupTitle(group));
        buildMenu(group, sub);
    }
    MenuModel moves = menu.submenu(K("이동"));
    const bool loaded = reader_->model().count() > 0;
    for (Action a : {Action::first, Action::last, Action::prev, Action::next, Action::prevFile, Action::nextFile, Action::prevTen, Action::nextTen,
                     Action::randomPrev, Action::randomNext, Action::prevAlbum, Action::nextAlbum})
        addAction(moves, a, false, loaded);
    submenu(moves, K("스크롤 위치"), {Action::center, Action::upperLeft, Action::upperRight, Action::lowerLeft, Action::lowerRight});
    menu.separator();
    addAction(menu, Action::list);
    addAction(menu, Action::fullscreen, IsFullScreen());
}

void ViewerFrame::populateMenuBar(MenuModel &menu, const wxString &name) {
    if (name == K("파일")) {
        buildMenu(MenuGroup::file, menu);
    } else if (name == K("보기")) {
        buildMenu(MenuGroup::image, menu);
        menu.separator();
        buildMenu(MenuGroup::zoom, menu);
        addAction(menu, Action::top, reader_->overlay().topPinned);
        addAction(menu, Action::bar, reader_->overlay().barPinned);
    } else if (name == K("이동")) {
        for (Action a : {Action::first, Action::last, Action::prev, Action::next, Action::prevFile, Action::nextFile, Action::prevTen, Action::nextTen,
                         Action::randomPrev, Action::randomNext, Action::prevAlbum, Action::nextAlbum, Action::list})
            addAction(menu, a, false, reader_->model().count() > 0);
        submenu(menu, K("스크롤 위치"), {Action::center, Action::upperLeft, Action::upperRight, Action::lowerLeft, Action::lowerRight});
    } else if (name == K("도구")) {
        const std::vector<std::pair<Action, MenuGroup>> tools = {{Action::sortMenu, MenuGroup::sort}, {Action::groupMenu, MenuGroup::group},
                                                                 {Action::shelfMenu, MenuGroup::shelf}, {Action::slideMenu, MenuGroup::slideshow},
                                                                 {Action::bookmarkMenu, MenuGroup::bookmarks}};
        for (const auto &tool : tools) {
            MenuModel sub = menu.submenu(menuGroupTitle(tool.second));
            buildMenu(tool.second, sub);
        }
    } else {
        addAction(menu, Action::shortcuts);
    }
}
