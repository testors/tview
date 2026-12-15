#pragma once

#include "Overlay.h"
#include "core/Album.h"
#include "core/Shortcuts.h"

#include <wx/frame.h>
#include <wx/fswatcher.h>
#include <wx/timer.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>

class Reader;
class wxMenu;

// Menu items with callbacks: build a wxMenu, show it, and run the chosen item's callback.
class MenuModel {
public:
    explicit MenuModel(wxMenu *menu) : menu_(menu) {}
    wxMenu *menu() const { return menu_; }
    // `hint` is shown next to the label when it can be shown there.
    void add(const wxString &label, std::function<void()> run, const wxString &hint = {}, bool checked = false, bool enabled = true);
    MenuModel submenu(const wxString &title, bool enabled = true);
    void separator();
    // Runs the callback of a selected item id; false when the id is not this menu's.
    bool run(int id) const;
    std::shared_ptr<std::map<int, std::function<void()>>> callbacks() const { return callbacks_; }

private:
    MenuModel(wxMenu *menu, std::shared_ptr<std::map<int, std::function<void()>>> callbacks) : menu_(menu), callbacks_(std::move(callbacks)) {}
    wxMenu *menu_;
    std::shared_ptr<std::map<int, std::function<void()>>> callbacks_ = std::make_shared<std::map<int, std::function<void()>>>();
};

// A viewer window: the page canvas, its commands, menus, dialogs and file operations.
class ViewerFrame : public wxFrame {
public:
    ViewerFrame();
    ~ViewerFrame() override;

    Reader *reader() const { return reader_; }
    const AlbumPtr &catalog() const { return catalog_; }
    std::optional<Page> selectedPage() const;

    void open(const std::vector<wxString> &paths, const wxString &at = {});
    bool isOpening() const;
    void perform(Action action);
    // Handles a key press; false when it is not a viewer shortcut.
    bool key(const wxString &chord, bool repeat);
    // Shows a message without blocking (a sheet on macOS).
    void alert(const wxString &message);
    // Builds the menu of a group (strip, context menu and the macOS menu bar use the same menus).
    void buildMenu(MenuGroup group, MenuModel &menu);
    void buildContextMenu(MenuModel &menu);
    // Fills one menu of the macOS menu bar: 파일, 이동, 보기, 도구 or 도움말.
    void populateMenuBar(MenuModel &menu, const wxString &name);

    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void undo();
    void redo();
    // Rereads the watched folder now instead of after the settling delay.
    void rescanFolder();
    wxString shelf(int slot) const;
    int slideSeconds() const { return slideSeconds_; }

    std::function<void()> createWindow;
    std::function<void()> chooseBatch;
    std::function<void()> onClosed;

private:
    struct UndoEntry {
        bool trash = false; // undo restores from the trash; redo trashes again
        wxString moved;     // where the file is now
        wxString original;  // where undo puts it back
        wxString name;
    };

    void setCatalog(const AlbumPtr &catalog);
    void refresh();
    void choose(bool folder);
    void selectPage();
    void saveBookmark();
    void resume(const wxString &path, const wxString &name);
    void slideshow(int seconds);
    void popup(MenuGroup group, const wxRect &anchor);
    void showContextMenu(const wxPoint &point);
    void toggleFullScreen();
    void help();
    void about();
    void preferences();
    void gamma();
    void fitWindowToImage();
    // With the preference on, fits the window to each newly shown image once its size is known.
    void followImageSize();
    static bool windowFollowsImage();
    void setBorderHidden(bool hidden);
    void setFloating(bool floating);
    Overlay::State overlayState();

    // Menus
    void addAction(MenuModel &menu, Action action, bool checked = false, bool enabled = true);
    void submenu(MenuModel &menu, const wxString &title, const std::vector<Action> &actions);
    void sortingMenu(MenuModel &menu);
    void shelfMenu(MenuModel &menu);
    void recentMenu(MenuModel &menu);
    void undoItems(MenuModel &menu);

    // Files
    void arrange(const std::optional<Page> &focus = std::nullopt, bool preserving = true);
    void changedFile(const Page &page, const wxString &replacement);
    void registerReturn(const UndoEntry &entry);
    void fileReturned(const wxString &file, const wxString &previous);
    wxString originalFile(bool forEditing = false);
    void copyOriginalFile(std::function<void(const wxString &)> completion);
    void doFile(Action action);
    void rename(const Page &page);
    void confirmDelete(const Page &page);
    void printImage(const Page &page);
    void chooseEditor(bool openAfter);
    void chooseShelf(int slot, std::function<void()> completion = {});
    void transfer(int slot, bool move);
    void watchCatalogFolder();
    void stopWatchingFolder();
    void onFolderChange(wxFileSystemWatcherEvent &event);

    void saveGeometry();
    void restoreGeometry();

    Reader *reader_;
    AlbumPtr catalog_;
    std::map<int, wxString> exported_; // archive entry → extracted file
    PageOrder order_;
    bool descending_, grouped_;
    int request_ = 0;
    bool opening_ = false;
    wxTimer slideTimer_;
    int slideSeconds_ = 0;
    wxString savedPosition_;
    std::vector<UndoEntry> undo_, redo_;
    std::unique_ptr<wxFileSystemWatcher> watcher_;
    wxString watchedFolder_;
    wxTimer rescanTimer_;
    bool wasMaximized_ = false, floating_ = false;
    // The pages and rotation the window was last fitted to; a resize by hand lasts until they change.
    std::vector<Page> fittedPages_;
    int fittedTurns_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true); // for callbacks that outlive the window
};
