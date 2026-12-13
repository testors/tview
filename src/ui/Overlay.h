#pragma once

#include "core/Shortcuts.h"

#include <wx/gdicmn.h>
#include <wx/string.h>
#include <functional>
#include <vector>

class wxGraphicsContext;

enum class MenuGroup { file, bookmarks, zoom, image, slideshow, shelf, group, sort };
wxString menuGroupTitle(MenuGroup group);
const std::vector<MenuGroup> &allMenuGroups();

// The viewer's controls drawn over the pages: the menu strip at the top, the control bar at the
// bottom, animation controls, image information, the zoom slider, a status line and the empty state.
// Drawn into the canvas (translucent over the picture on every system) and hit-tested by the canvas.
class Overlay {
public:
    // What the controls show, gathered by the canvas before painting.
    struct State {
        int count = 0, index = 0;
        wxString pageLabel;
        bool canPrev = false, canNext = false;
        double zoom = 1;
        int frames = 0, frame = 0;
        bool playing = false;
        wxString info;          // image information panel
        wxString status;        // mini title and animation status
        bool busy = false;
    };

    std::function<void(Action)> perform;
    std::function<void(MenuGroup, wxRect anchor)> showMenu;
    std::function<void(int page)> goTo;
    std::function<void(double zoom)> setZoom;
    std::function<State()> state;
    std::function<void()> refresh;     // repaint the canvas
    std::function<void()> startMove;   // move the frameless window

    bool topPinned, barPinned;
    bool showInfo = false, showZoom = false, showAnimation = false, showMini = false, borderHidden = false;

    Overlay();
    // Lays out for a view of `size` window units; `dip` converts design units (FromDIP).
    void layout(const wxSize &size, const std::function<int(int)> &dip);
    // Height the strip takes from the page area when pinned.
    int topInset() const;
    void paint(wxGraphicsContext &gc, const State &state);
    // Mouse handling; each returns true when the overlay used the event.
    bool mouseDown(const wxPoint &point);
    bool mouseUp(const wxPoint &point);
    bool mouseMove(const wxPoint &point, bool dragging);
    bool wheel(const wxPoint &point, double lines);
    void mouseLeft();
    // The tooltip for the control under `point`, or an empty string.
    wxString tooltip(const wxPoint &point) const;
    // Whether `point` is over a visible control (so clicks there do not pan the picture).
    bool covers(const wxPoint &point) const;
    void popupGroup(MenuGroup group); // shows the strip when hidden, then the group's menu
    wxRect menuAnchor(MenuGroup group) const;

private:
    enum class Kind { menu, info, topPin, barButton, playback, openFile, slider, zoomSlider };
    struct Control {
        Kind kind;
        int id = 0;           // MenuGroup or Action
        wxRect rect;
        bool visible = true;
        bool enabled = true;
        wxString label, tip;
    };
    Control *at(const wxPoint &point);
    const Control *at(const wxPoint &point) const;
    void drawButton(wxGraphicsContext &gc, const Control &control, bool toolbar);
    void drawSlider(wxGraphicsContext &gc, const wxRect &track, double fraction, bool enabled);
    void slide(const Control &control, const wxPoint &point);
    void trackEdges(const wxPoint &point);

    std::vector<Control> controls_;
    wxSize size_;
    std::function<int(int)> dip_;
    wxRect strip_, bar_, frameBar_, infoPanel_, zoomBox_, statusBox_, openArea_;
    bool atTop_ = false, atBottom_ = false;
    int hovered_ = -1, pressed_ = -1;
    int infoScroll_ = 0;
    State last_;
};
