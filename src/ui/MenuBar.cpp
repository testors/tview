#include "MenuBar.h"
#include "ViewerFrame.h"
#include "core/Errors.h"

#include <wx/dialog.h>
#include <wx/menu.h>
#include <wx/toplevel.h>
#include <map>
#include <memory>
#include <vector>

namespace MenuBar {

namespace {
struct State {
    std::function<ViewerFrame *(bool)> viewer;
    // Callbacks of each top menu's current items, and when each menu was last filled.
    std::vector<std::map<int, std::function<void()>>> callbacks;
    std::vector<unsigned long> filled;
    unsigned long fills = 0;
    bool filling = false;
};

// Items that stay while a menu is rebuilt: wx moves About and Preferences into the application
// menu, and 창 닫기 keeps ⌘W working before AppKit has filled 파일.
bool keeps(const wxMenuItem *item) {
    return item->GetId() == wxID_ABOUT || item->GetId() == wxID_PREFERENCES || item->GetId() == wxID_CLOSE;
}

// The window in front, which ⌘W closes: a dialog, the batch window or a viewer.
wxTopLevelWindow *frontWindow() {
    for (wxWindow *window : wxTopLevelWindows) {
        auto *top = wxDynamicCast(window, wxTopLevelWindow);
        if (top && top->IsShown() && top->IsActive()) return top;
    }
    return nullptr;
}

// Viewer commands are off while a dialog or another window is in front.
bool viewerInFront(ViewerFrame *viewer) {
#ifdef __WXOSX__
    if (wxDialog::OSXHasModalDialogsOpen()) return false;
#endif
    wxTopLevelWindow *front = frontWindow();
    return !front || front == viewer;
}

void disableAll(wxMenu *menu) {
    for (wxMenuItem *item : menu->GetMenuItems()) {
        if (keeps(item) || item->IsSeparator()) continue;
        if (item->GetSubMenu()) disableAll(item->GetSubMenu());
        item->Enable(false);
    }
}

#ifdef __WXOSX__
// Korean names for the items of the application menu that wx builds.
void nameApplicationMenu(wxMenuBar *bar) {
    wxMenu *apple = bar->OSXGetAppleMenu();
    if (!apple) return;
    const std::pair<int, const char *> names[] = {{wxID_OSX_HIDE, "TView 가리기"}, {wxID_OSX_HIDEOTHERS, "기타 가리기"},
                                                  {wxID_OSX_SHOWALL, "모두 보기"},    {wxID_OSX_SERVICES, "서비스"},
                                                  {wxID_EXIT, "TView 종료"}};
    for (const auto &name : names)
        if (wxMenuItem *item = apple->FindItem(name.first)) {
            const wxString accel = item->GetItemLabel().AfterFirst('\t');
            item->SetItemLabel(K(name.second) + (accel.empty() ? wxString() : "\t" + accel));
        }
}
#endif
} // namespace

wxMenuBar *create(std::function<ViewerFrame *(bool create)> viewer) {
    auto *bar = new wxMenuBar;
    for (const char *name : {"파일", "편집", "이동", "보기", "도구", "도움말"}) bar->Append(new wxMenu, K(name));
    wxMenu *file = bar->GetMenu(0);
    file->Append(wxID_CLOSE, K("창 닫기") + "\tCtrl+W");
    // Standard ids: wx gives them the native actions, so text fields (also in system file dialogs)
    // handle them; with the viewer in front the keys reach the viewer's own shortcuts.
    wxMenu *edit = bar->GetMenu(1);
    edit->Append(wxID_UNDO, K("실행 취소") + "\tCtrl+Z");
    edit->Append(wxID_REDO, K("다시 실행") + "\tCtrl+Shift+Z");
    edit->AppendSeparator();
    edit->Append(wxID_CUT, K("오려두기") + "\tCtrl+X");
    edit->Append(wxID_COPY, K("복사") + "\tCtrl+C");
    edit->Append(wxID_PASTE, K("붙여넣기") + "\tCtrl+V");
    edit->Append(wxID_SELECTALL, K("전체 선택") + "\tCtrl+A");
    wxMenu *help = bar->GetMenu(bar->GetMenuCount() - 1);
    help->Append(wxID_ABOUT, K("TView 정보"));
    help->Append(wxID_PREFERENCES, K("환경 설정…") + "\tCtrl+,");
#ifdef __WXOSX__
    nameApplicationMenu(bar);
#endif

    auto state = std::make_shared<State>();
    state->viewer = std::move(viewer);
    state->callbacks.resize(bar->GetMenuCount());
    state->filled.resize(bar->GetMenuCount());

    bar->Bind(wxEVT_MENU_OPEN, [bar, file, edit, state](wxMenuEvent &event) {
        event.Skip();
        // AppKit may ask again from inside an update (for example while it collects window tab items).
        if (state->filling) return;
        wxMenu *menu = event.GetMenu();
        if (menu == edit) return;
        for (size_t i = 0; i < bar->GetMenuCount(); ++i) {
            if (bar->GetMenu(i) != menu) continue;
            state->filling = true;
            // Collect first: destroying an item removes it from the list being walked.
            std::vector<wxMenuItem *> stale;
            wxMenuItem *close = nullptr;
            for (wxMenuItem *item : menu->GetMenuItems()) {
                if (!keeps(item)) stale.push_back(item);
                if (item->GetId() == wxID_CLOSE) close = item;
            }
            for (wxMenuItem *item : stale) menu->Destroy(item);
            state->callbacks[i].clear();
            if (ViewerFrame *active = state->viewer(false)) {
                MenuModel model(menu);
                active->populateMenuBar(model, bar->GetMenuLabelText(i));
                state->callbacks[i] = *model.callbacks();
                if (!viewerInFront(active)) disableAll(menu);
            }
            if (menu == file && close) {
                // 창 닫기 goes last, after the viewer's items.
                menu->Remove(close);
                if (menu->GetMenuItemCount() > 0) menu->AppendSeparator();
                menu->Append(close);
            }
            state->filled[i] = ++state->fills;
            state->filling = false;
            return;
        }
    });

    bar->Bind(wxEVT_MENU, [bar, state](wxCommandEvent &event) {
        const int id = event.GetId();
        if (id == wxID_ABOUT || id == wxID_PREFERENCES) {
            if (ViewerFrame *active = state->viewer(true)) active->perform(id == wxID_ABOUT ? Action::about : Action::preferences);
            return;
        }
        // 편집 items reach here only when no text field took them: with the viewer in front they
        // act as the same ⌘ keys do there (⌘Z undoes a file operation, ⌘C copies the image).
        static const std::map<int, const char *> editKeys = {{wxID_UNDO, "⌘+Z"}, {wxID_REDO, "⌘+Shift+Z"}, {wxID_CUT, "⌘+X"},
                                                             {wxID_COPY, "⌘+C"},  {wxID_PASTE, "⌘+V"},      {wxID_SELECTALL, "⌘+A"}};
        if (const auto edit = editKeys.find(id); edit != editKeys.end()) {
            ViewerFrame *active = state->viewer(false);
            if (active && viewerInFront(active)) active->key(wxString::FromUTF8(edit->second), false);
            return;
        }
        if (id == wxID_CLOSE) {
            wxTopLevelWindow *front = frontWindow();
            if (!front) front = state->viewer(false);
            if (front) front->Close();
            return;
        }
        // The chosen item belongs to a menu that holds it now; if ids repeat after wrapping
        // around, the most recently filled menu is the one on screen.
        std::function<void()> run;
        unsigned long newest = 0;
        for (size_t i = 0; i < state->callbacks.size(); ++i) {
            const auto found = state->callbacks[i].find(id);
            if (found == state->callbacks[i].end() || !bar->GetMenu(i)->FindItem(id) || state->filled[i] < newest) continue;
            run = found->second;
            newest = state->filled[i];
        }
        if (!run) {
            event.Skip();
            return;
        }
        run(); // a copy: the callback may rebuild the menus
    });
    return bar;
}

} // namespace MenuBar
