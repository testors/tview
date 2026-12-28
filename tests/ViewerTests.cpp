#include "Fixtures.h"
#include "MacEvents.h"
#include "Test.h"
#include "core/Album.h"
#include "core/Errors.h"
#include "core/Store.h"
#include "core/Text.h"
#include "ui/MenuBar.h"
#include "ui/PageList.h"
#include "ui/Reader.h"
#include "ui/ViewerFrame.h"

#include <wx/filename.h>
#include <wx/frame.h>
#include <wx/textctrl.h>
#include <wx/dialog.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/weakref.h>
#include <cmath>

using namespace Fixtures;

namespace {
wxString path(const wxString &folder, const wxString &name) { return Text::joinPath(folder, name); }
bool exists(const wxString &file) { return wxFileName::FileExists(file); }

void resetViewSettings() {
    Store::setNumber("viewMode", 9);
    Store::setFlag("cover", false);
    Store::setFlag("stretch", false);
    Store::setFlag("fitWindowToImage", false);
}

// A reader in a small window, like the viewer's.
struct ReaderWindow {
    wxFrame *frame;
    Reader *reader;
    ReaderWindow() {
        resetViewSettings();
        frame = new wxFrame(nullptr, wxID_ANY, "test");
        reader = new Reader(frame);
        auto *sizer = new wxBoxSizer(wxVERTICAL);
        sizer->Add(reader, 1, wxEXPAND);
        frame->SetSizer(sizer);
        frame->SetClientSize(800, 600);
        frame->Show();
        frame->Layout();
        Test::waitFor([&] { return reader->model().viewWidth() > 100; }, 2000);
    }
    ~ReaderWindow() { frame->Destroy(); }
    ReaderModel &model() const { return reader->model(); }
    void mode(ViewMode m) const { reader->change([m](ReaderModel &model) { model.selectMode(m); }); }
    void step(int d) const { reader->change([d](ReaderModel &model) { model.step(d); }); }
    void go(int i) const { reader->change([i](ReaderModel &model) { model.go(i); }); }
    bool idle() const { return Test::waitFor([&] { return reader->isIdle(); }); }
    wxString shown() const {
        wxString out;
        for (int page : model().presented()) out += (out.empty() ? "" : ",") + wxString::Format("%d", page);
        return out;
    }
};

// A viewer window closed at the end of the test unless the test closed it.
struct Viewer {
    wxWeakRef<ViewerFrame> frame;
    Viewer() {
        resetViewSettings();
        frame = new ViewerFrame;
        frame->Show();
    }
    ~Viewer() {
        if (frame) frame->Destroy();
        Test::waitFor([&] { return !frame; }, 2000);
    }
    ViewerFrame *operator->() const { return frame.get(); }
    int count() const { return frame->reader()->model().count(); }
    int index() const { return frame->reader()->model().index(); }
    wxString selected() const {
        const auto page = frame->selectedPage();
        return page ? page->name : wxString();
    }
};

// The items of a menu and its submenus, with their labels.
void collect(wxMenu *menu, std::vector<wxMenuItem *> &items) {
    for (wxMenuItem *item : menu->GetMenuItems()) {
        items.push_back(item);
        if (item->GetSubMenu()) collect(item->GetSubMenu(), items);
    }
}
} // namespace

TEST(Viewer, smartSpreadsPairPortraitPages) {
    const wxString dir = Test::tempDir();
    // Portrait pages pair up; the landscape page 4 stands alone.
    for (int i = 1; i <= 7; ++i) writeImage(dir, wxString::Format("%d.png", i), i == 4 ? 120 : 60, i == 4 ? 60 : 100);
    ReaderWindow view;
    view.mode(ViewMode::spread);
    view.reader->setAlbum(Album::open({dir}));
    REQUIRE(view.idle());
    CHECK_EQ(view.shown(), wxString("0,1"));
    view.step(1);
    CHECK(view.idle());
    CHECK_EQ(view.shown(), wxString("2"));
    view.step(1);
    CHECK_EQ(view.shown(), wxString("3"));
    view.step(1);
    CHECK(view.idle());
    CHECK_EQ(view.shown(), wxString("4,5"));
    // Going back retraces the same spreads, including the unpaired portrait page.
    view.step(-1);
    CHECK_EQ(view.shown(), wxString("3"));
    view.step(-1);
    CHECK_EQ(view.shown(), wxString("2"));
    view.step(-1);
    CHECK_EQ(view.shown(), wxString("0,1"));
    // A cover page stands alone and shifts the pairs.
    view.reader->change([](ReaderModel &m) { m.toggleCover(); });
    CHECK(view.idle());
    CHECK_EQ(view.shown(), wxString("0"));
    view.step(1);
    CHECK_EQ(view.shown(), wxString("1,2"));
    CHECK_EQ(view.model().pageLabel(), K("2–3 / 7"));
    view.reader->change([](ReaderModel &m) { m.toggleCover(); });
    // Manga order shows the same pairs.
    view.go(0);
    view.mode(ViewMode::manga);
    CHECK(view.idle());
    CHECK_EQ(view.shown(), wxString("0,1"));
    CHECK_EQ(view.model().frames().size(), size_t(2));
    // Right to left: the first page is on the right.
    if (view.model().frames().size() == 2) {
        const auto &frames = view.model().frames();
        const Rect first = frames[0].page == 0 ? frames[0].rect : frames[1].rect;
        const Rect second = frames[0].page == 0 ? frames[1].rect : frames[0].rect;
        CHECK(first.x > second.x);
    }
    resetViewSettings();
}

TEST(Viewer, quickTurnsInArchivesKeepPairs) {
    const wxString dir = Test::tempDir();
    std::vector<std::pair<wxString, Data>> entries;
    for (int i = 1; i <= 8; ++i) entries.push_back({wxString::Format("%d.png", i), png(60, 100)});
    writeZip(path(dir, "book.zip"), entries);
    ReaderWindow view;
    view.mode(ViewMode::spread);
    view.reader->setAlbum(Album::open({path(dir, "book.zip")}));
    // Archive page sizes are unknown until decoded; turns wait instead of breaking pairs.
    view.step(1);
    view.step(1);
    CHECK(view.idle());
    CHECK(Test::waitFor([&] { return view.shown() == "4,5"; }));
    resetViewSettings();
}

TEST(Viewer, webtoonScrollsThroughTheStrip) {
    const wxString dir = Test::tempDir();
    for (int i = 1; i <= 5; ++i) writeImage(dir, wxString::Format("%d.png", i), 400, 900);
    ReaderWindow view;
    view.reader->setAlbum(Album::open({dir}));
    view.mode(ViewMode::webtoon);
    REQUIRE(view.idle());
    CHECK_EQ(view.model().frames().size(), size_t(5));
    CHECK_EQ(view.model().index(), 0);
    view.reader->change([](ReaderModel &m) { m.arrow(0, 1, true); });
    view.reader->change([](ReaderModel &m) { m.arrow(0, 1, true); });
    CHECK(view.model().index() >= 1);
    view.go(3);
    CHECK_EQ(view.model().index(), 3);
    REQUIRE(view.model().frames().size() == 5);
    CHECK(std::abs(view.model().origin().y - view.model().frames()[3].rect.y) < 1);
    // Rotating leaves the webtoon strip.
    view.reader->change([](ReaderModel &m) { m.rotate(1); });
    CHECK(view.model().mode() == ViewMode::fit);
    resetViewSettings();
}

TEST(Viewer, fitWidthAndZoomKeepThePointedPixel) {
    const wxString dir = Test::tempDir();
    writeImage(dir, "small.png", 200, 100);
    writeImage(dir, "tall.png", 400, 3000);
    ReaderWindow view;
    view.reader->setAlbum(Album::open({path(dir, "small.png")}));
    REQUIRE(view.idle());
    // Fit never enlarges small images unless asked.
    const double backing = view.model().backing();
    CHECK(std::abs(view.model().zoom() - 1.0) < 1e-6);
    view.mode(ViewMode::width);
    // Zoom counts device pixels per image pixel.
    CHECK(view.model().zoom() > 3.5 * backing);
    view.mode(ViewMode::fit);
    view.go(1);
    CHECK(view.idle());
    CHECK(view.model().zoom() < 0.25 * backing);
    view.mode(ViewMode::width);
    CHECK(view.model().canvas().second > 600);
    CHECK(std::abs(view.model().origin().y) < 1e-6);

    view.mode(ViewMode::fit);
    view.go(0);
    CHECK(view.idle());
    // A point a quarter across and halfway down the image; 8 view units per pixel overflows the view both ways.
    REQUIRE(!view.model().frames().empty());
    const Rect before = view.model().frames().front().rect;
    const Point pointer{before.x - view.model().origin().x + before.width / 4, before.y - view.model().origin().y + before.height / 2};
    const double fx = (pointer.x + view.model().origin().x - before.x) / before.width;
    const double fy = (pointer.y + view.model().origin().y - before.y) / before.height;
    view.reader->change([&](ReaderModel &m) { m.setZoom(8.0 * backing, pointer); });
    const Rect after = view.model().frames().front().rect;
    CHECK(std::abs((pointer.x + view.model().origin().x - after.x) / after.width - fx) < 0.01);
    CHECK(std::abs((pointer.y + view.model().origin().y - after.y) / after.height - fy) < 0.01);
    CHECK_EQ(view.model().displayMode(), K("사용자 확대"));
    resetViewSettings();
}

TEST(Viewer, transparencyShowsTheCheckerboardUnlessTurnedOff) {
    const wxString dir = Test::tempDir();
    write(dir, "clear.png", pngOf(solid(200, 200, wxColour(255, 0, 0, 0), true)));
    // Exact pixels of each color in the view as drawn.
    const auto count = [](const wxImage &image, unsigned char level) {
        int n = 0;
        const unsigned char *rgb = image.GetData();
        for (int i = 0; i < image.GetWidth() * image.GetHeight(); ++i, rgb += 3) n += rgb[0] == level && rgb[1] == level && rgb[2] == level;
        return n;
    };
    {
        Store::setFlag("checkerboard", true);
        ReaderWindow view;
        CHECK_EQ(view.reader->backgroundStyle(), 2);
        view.reader->setAlbum(Album::open({dir}));
        REQUIRE(view.idle());
        const wxImage image = view.reader->viewImage();
        REQUIRE(image.IsOk());
        CHECK(count(image, 204) > 0);
        CHECK(count(image, 153) > 0);
        CHECK_EQ(count(image, 32), 0);
        // ⌥T still changes it for this view: the dark view background shows through.
        view.reader->setBackgroundStyle(0);
        const wxImage plain = view.reader->viewImage();
        CHECK_EQ(count(plain, 32), plain.GetWidth() * plain.GetHeight());
    }
    Store::setFlag("checkerboard", false);
    {
        ReaderWindow view;
        CHECK_EQ(view.reader->backgroundStyle(), 0);
    }
    Store::setFlag("checkerboard", true);
}

TEST(Viewer, escapeAndXCloseOnlyTheirWindow) {
    Viewer first, second;
    bool firstClosed = false, secondClosed = false;
    first->onClosed = [&] { firstClosed = true; };
    second->onClosed = [&] { secondClosed = true; };
    CHECK(second->key("Esc", false));
    CHECK(Test::waitFor([&] { return !second.frame; }));
    CHECK(secondClosed);
    CHECK(first.frame && !firstClosed);
    CHECK(first->key("X", false));
    CHECK(Test::waitFor([&] { return !first.frame; }));
    CHECK(firstClosed);
}

TEST(Viewer, openingContinuesFromTheLastPage) {
    const wxString dir = Test::tempDir();
    for (int i = 1; i <= 4; ++i) writeImage(dir, wxString::Format("%d.png", i), 10, 10);
    Viewer viewer;
    viewer->open({dir});
    REQUIRE(Test::waitFor([&] { return viewer.count() == 4; }));
    viewer->reader()->change([](ReaderModel &m) { m.go(2); });
    viewer->perform(Action::close);
    CHECK_EQ(viewer.count(), 0);
    viewer->open({dir});
    REQUIRE(Test::waitFor([&] { return viewer.count() == 4; }));
    CHECK_EQ(viewer.index(), 2);
    // An image picked directly opens as picked.
    viewer->open({path(dir, "1.png")});
    CHECK(Test::waitFor([&] { return !viewer->isOpening() && viewer.index() == 0; }));
    CHECK(viewer->GetTitle().Contains("1.png"));
}

TEST(Viewer, windowFollowsEachImageWhenTheOptionIsOn) {
    const wxString dir = Test::tempDir();
    writeImage(dir, "1.png", 320, 240);
    writeImage(dir, "2.png", 300, 360);
    Viewer viewer;
    Store::setFlag("fitWindowToImage", true);
    Reader *reader = viewer->reader();
    // The client area becomes the image at 100% plus the pinned top bar.
    const auto fitted = [&](int width, int height) {
        const double backing = reader->GetContentScaleFactor();
        const wxSize expected(int(std::ceil(width / backing)), int(std::ceil(height / backing)) + reader->overlay().topInset());
        return Test::waitFor([&] { return reader->isIdle() && viewer->GetClientSize() == expected; });
    };
    const auto settle = [] { Test::waitFor([] { return false; }, 300); };
    viewer->open({dir});
    CHECK(fitted(320, 240));
    viewer->perform(Action::next);
    CHECK(fitted(300, 360));
    // A size set by hand lasts until the image changes, through zooming and layout.
    viewer->SetClientSize(500, 400);
    REQUIRE(Test::waitFor([&] { return viewer->GetClientSize() == wxSize(500, 400); }));
    viewer->perform(Action::zoomIn);
    settle();
    CHECK(viewer->GetClientSize() == wxSize(500, 400));
    viewer->perform(Action::prev);
    CHECK(fitted(320, 240));
    // Off, the window keeps its size.
    Store::setFlag("fitWindowToImage", false);
    viewer->SetClientSize(500, 400);
    REQUIRE(Test::waitFor([&] { return viewer->GetClientSize() == wxSize(500, 400); }));
    viewer->perform(Action::next);
    REQUIRE(Test::waitFor([&] { return viewer.index() == 1 && reader->isIdle(); }));
    settle();
    CHECK(viewer->GetClientSize() == wxSize(500, 400));
}

TEST(Viewer, undoReturnsTrashedAndMovedFiles) {
    const wxString dir = Test::tempDir() + "/images", shelf = Test::tempDir() + "/shelf";
    wxFileName::Mkdir(dir);
    wxFileName::Mkdir(shelf);
    for (int i = 1; i <= 3; ++i) writeImage(dir, wxString::Format("%d.png", i), 10, 10);
    Store::setString("shelf-0", shelf);
    Viewer viewer;
    viewer->open({path(dir, "2.png")});
    REQUIRE(Test::waitFor([&] { return viewer.count() == 3; }));
    viewer->perform(Action::shelfMove);
    CHECK(exists(path(shelf, "2.png")));
    CHECK_EQ(viewer.count(), 2);
    CHECK_EQ(viewer.selected(), wxString("3.png"));
    viewer->undo();
    CHECK(exists(path(dir, "2.png")));
    CHECK_EQ(viewer.count(), 3);
    CHECK_EQ(viewer.selected(), wxString("2.png"));
    viewer->redo();
    CHECK(!exists(path(dir, "2.png")));
    viewer->undo();
    CHECK(exists(path(dir, "2.png")));
    Store::setString("shelf-0", {});

    // Renaming is undone the same way.
    viewer->open({path(dir, "1.png")});
    REQUIRE(Test::waitFor([&] { return !viewer->isOpening() && viewer.selected() == "1.png"; }));

    viewer->perform(Action::trash);
    if (exists(path(dir, "1.png"))) SKIP("No trash on this system");
    CHECK_EQ(viewer.count(), 2);
    CHECK(viewer->canUndo());
    viewer->undo();
    CHECK(exists(path(dir, "1.png")));
    CHECK_EQ(viewer.count(), 3);
    CHECK(viewer->canRedo());
}

TEST(Viewer, openFolderFollowsChanges) {
    const wxString dir = Test::tempDir();
    for (int i = 1; i <= 3; ++i) writeImage(dir, wxString::Format("%d.png", i), 10, 10);
    Viewer viewer;
    viewer->open({path(dir, "2.png")});
    REQUIRE(Test::waitFor([&] { return viewer.count() == 3; }));
    writeImage(dir, "4.png", 10, 10);
    wxRemoveFile(path(dir, "1.png"));
    viewer->rescanFolder();
    CHECK(Test::waitFor([&] { return viewer.count() == 3 && viewer->catalog()->pages.back().name == "4.png"; }));
    CHECK_EQ(viewer.selected(), wxString("2.png"));
    wxRemoveFile(path(dir, "2.png"));
    viewer->rescanFolder();
    // The view moves to the nearest neighbor that still exists.
    CHECK(Test::waitFor([&] { return viewer.selected() == "3.png"; }));
    // The folder watcher notices a new file on its own.
    writeImage(dir, "5.png", 10, 10);
    CHECK(Test::waitFor([&] { return viewer.count() == 3; }, 8000));
}

TEST(Viewer, pageListFiltersAndLoadsVisibleThumbnails) {
    const wxString dir = Test::tempDir();
    for (int i = 1; i <= 60; ++i) writeImage(dir, wxString::Format("p%d.png", i), 20, 20);
    const AlbumPtr album = Album::open({dir});
    Store::setFlag("pageListGrid", false);
    auto *list = new PageList(nullptr, album, 10);
    list->Show();
    CHECK_EQ(list->selectedRow(), 10);
    list->filter("p1");
    CHECK_EQ(list->rows().size(), size_t(11)); // p1, p10–p19
    list->filter({});
    list->setGrid(true);
    list->Update();
    list->Refresh();
    CHECK(Test::waitFor([&] { return !list->requestedThumbnails().empty(); }));
    // Only a screenful of thumbnails is requested.
    CHECK(list->requestedThumbnails().size() < 60);
    CHECK(Test::waitFor([&] { return list->thumbnail(list->rows()[0]).IsOk(); }));
    CHECK(Store::flag("pageListGrid", false));
    Store::setFlag("pageListGrid", false);
    list->Destroy();
}

TEST(Viewer, animationKeysPauseStepAndResume) {
    const wxString file = write(Test::tempDir(), "a.gif", gif({5, 5, 5, 5}, 0));
    Viewer viewer;
    viewer->open({file});
    Playback &player = viewer->reader()->playback();
    REQUIRE(Test::waitFor([&] { return player.count() == 4; }));
    CHECK(player.playing());
    viewer->key("Space", false);
    CHECK(!player.playing());
    viewer->perform(Action::animFirst);
    CHECK(Test::waitFor([&] { return player.index() == 0 && player.image().IsOk(); }));
    viewer->key(".", false);
    CHECK(Test::waitFor([&] { return player.index() == 1; }));
    viewer->key(",", false);
    CHECK(Test::waitFor([&] { return player.index() == 0; }));
    viewer->key("Space", false);
    CHECK(player.playing());
    CHECK(Test::waitFor([&] { return player.index() >= 2; }));
}

TEST(Viewer, menusMarkTheCurrentModeAndRunCommands) {
    Viewer viewer;
    viewer->reader()->change([](ReaderModel &m) { m.selectMode(ViewMode::width); });
    wxMenu menu;
    MenuModel model(&menu);
    viewer->buildMenu(MenuGroup::image, model);
    std::vector<wxMenuItem *> items;
    collect(&menu, items);
    bool found = false;
    for (wxMenuItem *item : items) {
        if (!item->GetItemLabel().StartsWith(Shortcuts::label(Action::width))) continue;
        found = true;
        CHECK(item->IsChecked());
#ifndef __WXOSX__
        CHECK(item->GetItemLabel().EndsWith("\t8"));
#endif
    }
    CHECK(found);
    for (wxMenuItem *item : items)
        if (item->GetItemLabel().StartsWith(Shortcuts::label(Action::webtoon))) model.run(item->GetId());
    CHECK(viewer->reader()->model().mode() == ViewMode::webtoon);
    // Slideshow intervals come from Ctrl+1 … 9; without pages there is nothing to show.
    CHECK(viewer->key("Ctrl+3", false));
    // The context menu holds every group.
    wxMenu context;
    MenuModel contextModel(&context);
    viewer->buildContextMenu(contextModel);
    CHECK(context.GetMenuItemCount() >= 9);
    resetViewSettings();
}

TEST(Viewer, menuBarRefillsRepeatedlyAndRunsTheShownItems) {
    const wxString dir = Test::tempDir();
    for (int i = 1; i <= 3; ++i) writeImage(dir, wxString::Format("%d.png", i), 10, 10);
    Viewer viewer;
    viewer->open({dir});
    REQUIRE(Test::waitFor([&] { return viewer.count() == 3; }));
    wxMenuBar *bar = MenuBar::create([&](bool) { return viewer.frame.get(); });
    auto fill = [&](size_t i) {
        wxMenuEvent event(wxEVT_MENU_OPEN, 0, bar->GetMenu(i));
        bar->HandleWindowEvent(event);
    };
    // AppKit fills every menu for each ⌘ key press, sometimes twice in a row from inside its own update.
    for (int round = 0; round < 3; ++round)
        for (size_t i = 0; i < bar->GetMenuCount(); ++i) {
            fill(i);
            fill(i);
        }
    wxMenu *view = bar->GetMenu(size_t(bar->FindMenu(K("보기"))));
    std::vector<wxMenuItem *> items;
    collect(view, items);
    CHECK(items.size() > 10);
    CHECK(bar->GetMenu(bar->GetMenuCount() - 1)->FindItem(wxID_ABOUT));
    CHECK(bar->GetMenu(bar->GetMenuCount() - 1)->FindItem(wxID_PREFERENCES));
    // 창 닫기 stays last in 파일 however often it is refilled; 편집 keeps its standard items.
    wxMenu *file = bar->GetMenu(0);
    CHECK_EQ(file->FindItemByPosition(file->GetMenuItemCount() - 1)->GetId(), int(wxID_CLOSE));
    CHECK(bar->GetMenu(1)->FindItem(wxID_PASTE) && bar->GetMenu(1)->FindItem(wxID_UNDO));
    // An item of the open menu still runs after other menus were filled.
    fill(0);
    fill(1);
    int webtoon = wxID_NONE;
    for (wxMenuItem *item : items)
        if (item->GetItemLabel().StartsWith(Shortcuts::label(Action::webtoon))) webtoon = item->GetId();
    REQUIRE(webtoon != wxID_NONE);
    wxCommandEvent choose(wxEVT_MENU, webtoon);
    bar->HandleWindowEvent(choose);
    CHECK(viewer->reader()->model().mode() == ViewMode::webtoon);
    // 창 닫기 closes the window in front, or the viewer.
    wxCommandEvent close(wxEVT_MENU, wxID_CLOSE);
    bar->HandleWindowEvent(close);
    CHECK(Test::waitFor([&] { return !viewer.frame; }));
    delete bar;
    resetViewSettings();
}

#ifdef __WXOSX__
// The crash of 2.0.0: ⌘0 with an image open. AppKit fills the menu bar's menus to match the key,
// one of them twice from inside its own update, and refilling destroyed items while walking them.
TEST(Viewer, commandKeysPassTheMacMenuBar) {
    const wxString dir = Test::tempDir();
    for (int i = 1; i <= 3; ++i) writeImage(dir, wxString::Format("%d.png", i), 400, 300);
    Viewer viewer;
    viewer->open({path(dir, "2.png")});
    REQUIRE(Test::waitFor([&] { return viewer.count() == 3 && viewer->reader()->isIdle(); }));
    wxMenuBar *bar = MenuBar::create([&](bool) { return viewer.frame.get(); });
    wxMenuBar::MacSetCommonMenuBar(bar);
    bar->MacInstallMenuBar();
    const bool key = MacEvents::makeKey(viewer.frame);
    viewer->reader()->SetFocus();

    // AppKit's own menu delegate path, twice per menu as in the crash; menus fill from the viewer.
    for (int i = 0; i < 3; ++i) MacEvents::fillMenusLikeAppKit();
    CHECK(bar->GetMenu(0)->GetMenuItemCount() > 5);
    CHECK(bar->GetMenu(bar->GetMenuCount() - 1)->FindItem(wxID_PREFERENCES));
    // ⌘0 is not a TView shortcut (0 alone is 100%): it passes and changes nothing.
    const double zoom = viewer->reader()->model().zoom();
    for (int i = 0; i < 3; ++i) MacEvents::pressCommand(viewer.frame, "0", MacEvents::keyZero);
    REQUIRE(viewer.frame);
    CHECK_EQ(viewer->reader()->model().zoom(), zoom);
    if (!key) {
        wxMenuBar::MacSetCommonMenuBar(nullptr);
        delete bar;
        SKIP("the window cannot become key here");
    }
    // A real ⌘ shortcut still reaches the viewer after the menus were filled: ⌘= zooms in.
    MacEvents::pressCommand(viewer.frame, "=", MacEvents::keyEqual);
    CHECK(viewer->reader()->model().zoom() > zoom);

    // ⌘Z matches 편집 > 실행 취소, which only text fields take; with the viewer in front it undoes there.
    const wxString shelf = Test::tempDir() + "/shelf";
    wxFileName::Mkdir(shelf);
    Store::setString("shelf-0", shelf);
    viewer->perform(Action::shelfMove);
    Store::setString("shelf-0", {});
    REQUIRE(exists(path(shelf, "2.png")));
    MacEvents::pressCommand(viewer.frame, "z", MacEvents::keyZ);
    CHECK(exists(path(dir, "2.png")) && !exists(path(shelf, "2.png")));

    // In a text field the 편집 items act on the text: ⌘A selects all of it.
    auto *dialog = new wxDialog(viewer.frame, wxID_ANY, "test");
    auto *field = new wxTextCtrl(dialog, wxID_ANY, "kitten.png");
    dialog->Show();
    MacEvents::makeKey(dialog);
    field->SetFocus();
    field->SetSelection(0, 0);
    MacEvents::pressCommand(dialog, "a", MacEvents::keyA);
    CHECK_EQ(field->GetStringSelection(), wxString("kitten.png"));
    // ⌘W closes the window in front: first the dialog, then the viewer.
    wxWeakRef<wxDialog> open(dialog);
    MacEvents::pressCommand(dialog, "w", MacEvents::keyW);
    CHECK(Test::waitFor([&] { return !open || !open->IsShown(); }));
    if (open) open->Destroy();
    MacEvents::makeKey(viewer.frame);
    MacEvents::pressCommand(viewer.frame, "w", MacEvents::keyW);
    CHECK(Test::waitFor([&] { return !viewer.frame; }));
    wxMenuBar::MacSetCommonMenuBar(nullptr);
    delete bar;
    resetViewSettings();
}
#endif

TEST(Viewer, psdLayersToggleSoloSyncAndRecomposite) {
    auto argb = [](uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
        return uint32_t(a) << 24 | uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b);
    };
    auto solidLayer = [](const wxString &name, int w, int h, uint32_t color) {
        PsdLayerSpec l;
        l.name = name;
        l.bounds = wxRect(0, 0, w, h);
        l.pixels.assign(size_t(w) * size_t(h), color);
        return l;
    };
    auto centerColor = [](const wxImage &img) {
        const int x = img.GetWidth() / 2, y = img.GetHeight() / 2;
        return wxColour(img.GetRed(x, y), img.GetGreen(x, y), img.GetBlue(x, y));
    };

    const wxString dir = Test::tempDir();

    // 1.psd: saved composite is GREEN; layers are (top-to-bottom): Adjustment(curv), Dialogue(RED), Art(BLUE).
    PsdDocSpec doc1;
    doc1.width = 40;
    doc1.height = 40;
    doc1.mergedPixels.assign(40 * 40, argb(255, 0, 255, 0));
    PsdLayerSpec adj;
    adj.name = K("색조 보정");
    adj.adjustmentKey = Psd::fourCC("curv");
    doc1.layers = {solidLayer(K("원화"), 40, 40, argb(255, 0, 0, 255)),
                   solidLayer(K("대사"), 40, 40, argb(255, 255, 0, 0)),
                   adj};
    write(dir, "1.psd", layeredPsd(doc1));

    // 2.psd: saved composite is YELLOW; layers are (top-to-bottom): Dialogue(RED), Art(CYAN).
    PsdDocSpec doc2;
    doc2.width = 40;
    doc2.height = 40;
    doc2.mergedPixels.assign(40 * 40, argb(255, 255, 255, 0));
    doc2.layers = {solidLayer(K("원화"), 40, 40, argb(255, 0, 255, 255)),
                   solidLayer(K("대사"), 40, 40, argb(255, 255, 0, 0))};
    write(dir, "2.psd", layeredPsd(doc2));

    Viewer viewer;
    Reader *reader = viewer->reader();
    viewer->open({path(dir, "1.psd")});
    REQUIRE(Test::waitFor([&] { return viewer.count() == 2 && reader->isIdle() && reader->currentPicture() != nullptr; }));

    // Lazy loading: file state uses saved composite (GREEN) and does not parse layers yet.
    CHECK(reader->hasLayers());
    CHECK(!reader->layerDocument());
    CHECK(!reader->layersModified());
    const wxImage initialView = reader->viewImage();
    REQUIRE(initialView.IsOk());
    CHECK_EQ(centerColor(initialView), wxColour(0, 255, 0));

    // Press L -> opens layer panel and parses layers; still shows saved composite until modified.
    CHECK(viewer->key("L", false));
    CHECK(reader->overlay().showLayers);
    REQUIRE(Test::waitFor([&] { return reader->layerDocument() != nullptr && reader->isIdle(); }));
    CHECK_EQ(reader->layerDocument()->layers.size(), size_t(3));
    CHECK(!reader->layersModified());
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(0, 255, 0));

    // Toggle off Dialogue (index 1) -> recomposites BLUE, and reports approximation due to visible adjustment layer!
    reader->toggleLayer(1, false);
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    CHECK(reader->layersModified());
    CHECK(!reader->layersIgnored().empty());
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(0, 0, 255));

    // Full-resolution load (used by copy / print / wallpaper) also returns the recomposited BLUE image.
    bool gotOriginal = false;
    wxColour originalCenter;
    reader->loadOriginalPicture([&](std::optional<Picture> pic, wxString) {
        if (pic && pic->image.IsOk()) originalCenter = centerColor(pic->image);
        gotOriginal = true;
    });
    REQUIRE(Test::waitFor([&] { return gotOriginal; }));
    CHECK_EQ(originalCenter, wxColour(0, 0, 255));

    // Turn off the adjustment layer (index 0) -> approximation clears!
    reader->toggleLayer(0, false);
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    CHECK(reader->layersIgnored().empty());

    // Alt+click solo Dialogue (index 1) -> shows RED; Alt+click again restores previous (BLUE).
    reader->toggleLayer(1, true);
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(255, 0, 0));
    reader->toggleLayer(1, true);
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(0, 0, 255));

    // Reset with Shift+, -> returns to saved composite (GREEN).
    CHECK(viewer->key("Shift+,", false));
    REQUIRE(Test::waitFor([&] { return reader->isIdle() && !reader->layersModified(); }));
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(0, 255, 0));

    // Keyboard solo stepping with . and , (skips adjustment layer).
    CHECK(viewer->key(".", false));
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(255, 0, 0)); // Dialogue
    CHECK(viewer->key(".", false));
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(0, 0, 255)); // Art
    CHECK(viewer->key(",", false));
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(255, 0, 0)); // Dialogue
    CHECK(viewer->key(",", false));
    REQUIRE(Test::waitFor([&] { return reader->isIdle() && !reader->layersModified(); }));
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(0, 255, 0)); // back to saved composite

    // Cross-file sync: turn off Dialogue, enable sync, step to 2.psd -> Dialogue turns off there too (CYAN)!
    reader->setLayerVisible(1, false);
    REQUIRE(Test::waitFor([&] { return reader->isIdle(); }));
    reader->toggleLayerSync();
    CHECK(reader->layerSync());
    viewer->perform(Action::next);
    REQUIRE(Test::waitFor([&] { return viewer.index() == 1 && reader->layerDocument() != nullptr && reader->isIdle(); }));
    CHECK(reader->layersModified());
    CHECK_EQ(centerColor(reader->viewImage()), wxColour(0, 255, 255));

    // Image menu includes the "레이어" submenu.
    wxMenu menu;
    MenuModel model(&menu);
    viewer->buildMenu(MenuGroup::image, model);
    std::vector<wxMenuItem *> items;
    collect(&menu, items);
    bool hasLayerSubmenu = false;
    for (wxMenuItem *item : items)
        if (item->GetItemLabelText() == K("레이어")) hasLayerSubmenu = true;
    CHECK(hasLayerSubmenu);

    // Webtoon mode disables layer panel.
    viewer->perform(Action::webtoon);
    CHECK(!reader->hasLayers());
    viewer->perform(Action::fit);
    REQUIRE(Test::waitFor([&] { return reader->isIdle() && reader->hasLayers(); }));
    resetViewSettings();
}

TEST(Viewer, overlayLayerPanelHandlesClicksDragFoldAndChipReset) {
    Overlay overlay;
    overlay.showLayers = true;
    int toggledIdx = -1;
    bool toggledAlt = false;
    std::vector<std::pair<int, bool>> painted;
    int foldedIdx = -1;
    int resets = 0, syncToggles = 0;

    Overlay::State st;
    st.count = 1;
    st.hasLayers = true;
    st.layersModified = true;
    st.layersApproximate = true;
    st.layersApproxTip = K("레이어 효과 1개");
    st.layersTotal = 3;
    st.layersVisible = 2;
    st.layerRows = {
        {0, 0, K("캐릭터"), {}, K("캐릭터"), true, true, true, true, false, false, false, false},
        {1, 1, K("선화"), K("곱하기 60%"), K("선화"), false, true, true, true, true, true, false, false},
        {2, 1, K("배경"), {}, K("배경"), false, true, false, false, false, false, true, true},
    };
    overlay.state = [&] { return st; };
    overlay.toggleLayer = [&](int i, bool alt) { toggledIdx = i; toggledAlt = alt; };
    overlay.setLayerVisible = [&](int i, bool v) { painted.emplace_back(i, v); };
    overlay.toggleLayerGroup = [&](int i) { foldedIdx = i; };
    overlay.resetLayers = [&] { ++resets; };
    overlay.toggleLayerSync = [&] { ++syncToggles; };

    overlay.layout(wxSize(900, 600), [](int v) { return v; });
    wxImage canvas(900, 600);
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(canvas));
    REQUIRE(gc != nullptr);
    overlay.paint(*gc, st);

    // Panel sits on the right: panelW = 292, panelX = 900 - 292 - 12 = 596, panelTop = 39, headerH = 30, rowH = 26.
    const int panelX = 596, listY = 39 + 30;
    CHECK(overlay.covers(wxPoint(panelX + 10, listY + 10)));
    // Eye drag from row 0 (visible -> false) down through row 1.
    CHECK(overlay.mouseDown(wxPoint(panelX + 12, listY + 13), false));
    CHECK(overlay.mouseMove(wxPoint(panelX + 12, listY + 26 + 13), true));
    CHECK(overlay.mouseUp(wxPoint(panelX + 12, listY + 26 + 13)));
    REQUIRE(painted.size() == size_t(2));
    CHECK_EQ(painted[0].first, 0);
    CHECK_EQ(painted[0].second, false);
    CHECK_EQ(painted[1].first, 1);
    CHECK_EQ(painted[1].second, false);

    // Alt+click eye on row 1 -> solo.
    CHECK(overlay.mouseDown(wxPoint(panelX + 12, listY + 26 + 13), true));
    CHECK(overlay.mouseUp(wxPoint(panelX + 12, listY + 26 + 13)));
    CHECK_EQ(toggledIdx, 1);
    CHECK(toggledAlt);

    // Disclosure triangle on row 0 (group at depth 0: x = panelX + 28).
    CHECK(overlay.mouseDown(wxPoint(panelX + 34, listY + 13), false));
    CHECK(overlay.mouseUp(wxPoint(panelX + 34, listY + 13)));
    CHECK_EQ(foldedIdx, 0);

    // Header sync button (rightmost in panel header) and reset button (to its left).
    const int syncX = panelX + 292 - 28 + 10;
    const int resetX = panelX + 292 - 28 - 58 + 20;
    CHECK(overlay.mouseDown(wxPoint(syncX, 39 + 14), false));
    CHECK(overlay.mouseUp(wxPoint(syncX, 39 + 14)));
    CHECK_EQ(syncToggles, 1);

    CHECK(overlay.mouseDown(wxPoint(resetX, 39 + 14), false));
    CHECK(overlay.mouseUp(wxPoint(resetX, 39 + 14)));
    CHECK_EQ(resets, 1);

    // Status chip tooltip contains "무시됨: 레이어 효과 1개".
    const wxString chipTip = overlay.tooltip(wxPoint(410, 600 - 98 + 17));
    CHECK(chipTip.Contains(K("무시됨:")));
    CHECK(chipTip.Contains(K("레이어 효과 1개")));
}
