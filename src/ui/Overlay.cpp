#include "Overlay.h"
#include "core/Errors.h"
#include "core/Store.h"

#include <wx/brush.h>
#include <wx/font.h>
#include <wx/graphics.h>
#include <wx/pen.h>
#include <wx/settings.h>
#include <wx/time.h>
#include <algorithm>
#include <cmath>

wxString menuGroupTitle(MenuGroup group) {
    switch (group) {
    case MenuGroup::file: return K("파일");
    case MenuGroup::bookmarks: return K("북마크");
    case MenuGroup::zoom: return K("확대/축소");
    case MenuGroup::image: return K("이미지");
    case MenuGroup::slideshow: return K("슬라이드 쇼");
    case MenuGroup::shelf: return K("사진 보관함");
    case MenuGroup::group: return K("그룹");
    case MenuGroup::sort: return K("정렬");
    }
    return {};
}

const std::vector<MenuGroup> &allMenuGroups() {
    static const std::vector<MenuGroup> groups = {MenuGroup::file, MenuGroup::bookmarks, MenuGroup::zoom, MenuGroup::image,
                                                  MenuGroup::slideshow, MenuGroup::shelf, MenuGroup::group, MenuGroup::sort};
    return groups;
}

// ---- Glyphs on a 16×16 design grid, so icons stay sharp at any scale.

namespace {
using Glyph = void (*)(wxGraphicsContext &, const wxRect2DDouble &, const wxColour &);

wxPoint2DDouble at(const wxRect2DDouble &r, double x, double y) { return {r.m_x + x * r.m_width / 16, r.m_y + y * r.m_height / 16}; }

void stroke(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c, double weight = 1.6) {
    gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(c).Width(weight * r.m_width / 16).Cap(wxCAP_ROUND).Join(wxJOIN_ROUND)));
    gc.SetBrush(*wxTRANSPARENT_BRUSH);
}

void line(wxGraphicsContext &gc, const wxRect2DDouble &r, double x1, double y1, double x2, double y2) {
    const auto a = at(r, x1, y1), b = at(r, x2, y2);
    gc.StrokeLine(a.m_x, a.m_y, b.m_x, b.m_y);
}

void polyline(wxGraphicsContext &gc, const wxRect2DDouble &r, std::initializer_list<std::pair<double, double>> points, bool close = false, bool fill = false) {
    wxGraphicsPath path = gc.CreatePath();
    bool first = true;
    for (const auto &p : points) {
        const auto q = at(r, p.first, p.second);
        if (first) path.MoveToPoint(q);
        else path.AddLineToPoint(q);
        first = false;
    }
    if (close) path.CloseSubpath();
    if (fill) gc.FillPath(path);
    else gc.StrokePath(path);
}

void folder(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c);
    polyline(gc, r, {{1.5, 4}, {6, 4}, {7.5, 5.5}, {14.5, 5.5}, {14.5, 13}, {1.5, 13}}, true);
}
void listGlyph(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c);
    for (double y : {4.0, 8.0, 12.0}) {
        line(gc, r, 2.4, y, 2.6, y);
        line(gc, r, 5.5, y, 14, y);
    }
}
void minus(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 1.8);
    line(gc, r, 3, 8, 13, 8);
}
void plus(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 1.8);
    line(gc, r, 3, 8, 13, 8);
    line(gc, r, 8, 3, 8, 13);
}
void magnifier(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c);
    const auto a = at(r, 2.5, 2.5), b = at(r, 11, 11);
    gc.DrawEllipse(a.m_x, a.m_y, b.m_x - a.m_x, b.m_y - a.m_y);
    line(gc, r, 10.2, 10.2, 14, 14);
}
void rotateRight(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c);
    wxGraphicsPath path = gc.CreatePath();
    const auto center = at(r, 8, 8);
    path.AddArc(center.m_x, center.m_y, 5.5 * r.m_width / 16, -M_PI * 0.45, M_PI * 1.15, true);
    gc.StrokePath(path);
    polyline(gc, r, {{9.6, 0.9}, {12.3, 3.1}, {9.2, 4.9}});
}
void chevronLeft(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 1.9);
    polyline(gc, r, {{10.5, 2.5}, {5, 8}, {10.5, 13.5}});
}
void chevronRight(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 1.9);
    polyline(gc, r, {{5.5, 2.5}, {11, 8}, {5.5, 13.5}});
}
void pinShape(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c, bool on) {
    stroke(gc, r, c, 1.4);
    if (on) gc.SetBrush(wxBrush(c));
    wxGraphicsPath head = gc.CreatePath();
    bool first = true;
    for (const auto &p : std::initializer_list<std::pair<double, double>>{{5, 1.5}, {11, 1.5}, {10, 3}, {10.5, 7.5}, {12.5, 9.5}, {3.5, 9.5}, {5.5, 7.5}, {6, 3}}) {
        if (first) head.MoveToPoint(at(r, p.first, p.second));
        else head.AddLineToPoint(at(r, p.first, p.second));
        first = false;
    }
    head.CloseSubpath();
    gc.DrawPath(head);
    line(gc, r, 8, 9.5, 8, 14.5);
    if (!on) {
        stroke(gc, r, c, 1.5);
        line(gc, r, 2, 2, 14, 14);
    }
}
void pinOn(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) { pinShape(gc, r, c, true); }
void pinOff(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) { pinShape(gc, r, c, false); }
void backwardEnd(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 1.8);
    line(gc, r, 3.5, 3.5, 3.5, 12.5);
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(wxBrush(c));
    polyline(gc, r, {{13, 3}, {13, 13}, {5.5, 8}}, true, true);
}
void forwardEnd(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 1.8);
    line(gc, r, 12.5, 3.5, 12.5, 12.5);
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(wxBrush(c));
    polyline(gc, r, {{3, 3}, {3, 13}, {10.5, 8}}, true, true);
}
void playGlyph(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(wxBrush(c));
    polyline(gc, r, {{4, 2.5}, {4, 13.5}, {13, 8}}, true, true);
}
void pauseGlyph(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(wxBrush(c));
    for (double x : {3.5, 9.5}) {
        const auto a = at(r, x, 2.5), b = at(r, x + 3, 13.5);
        gc.DrawRoundedRectangle(a.m_x, a.m_y, b.m_x - a.m_x, b.m_y - a.m_y, 0.6 * r.m_width / 16);
    }
}
void info(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 1.3);
    const auto a = at(r, 1.5, 1.5), b = at(r, 14.5, 14.5);
    gc.DrawEllipse(a.m_x, a.m_y, b.m_x - a.m_x, b.m_y - a.m_y);
    stroke(gc, r, c, 1.6);
    line(gc, r, 8, 7, 8, 11.5);
    line(gc, r, 8, 4.5, 8, 4.7);
}
void photos(wxGraphicsContext &gc, const wxRect2DDouble &r, const wxColour &c) {
    stroke(gc, r, c, 0.55);
    gc.PushState();
    const auto center = at(r, 8, 8);
    gc.Translate(center.m_x, center.m_y);
    gc.Rotate(-8 * M_PI / 180);
    gc.Translate(-center.m_x, -center.m_y);
    auto a = at(r, 3.2, 1.8), b = at(r, 15.2, 11);
    gc.DrawRoundedRectangle(a.m_x, a.m_y, b.m_x - a.m_x, b.m_y - a.m_y, r.m_width / 40);
    gc.PopState();
    a = at(r, 0.8, 4.5);
    b = at(r, 12.8, 14);
    gc.SetBrush(wxBrush(wxColour(32, 32, 32)));
    gc.DrawRoundedRectangle(a.m_x, a.m_y, b.m_x - a.m_x, b.m_y - a.m_y, r.m_width / 40);
    gc.SetBrush(*wxTRANSPARENT_BRUSH);
    a = at(r, 8.6, 6);
    b = at(r, 10.6, 8);
    gc.DrawEllipse(a.m_x, a.m_y, b.m_x - a.m_x, b.m_y - a.m_y);
    polyline(gc, r, {{1.4, 12.6}, {5, 8.6}, {8, 11.4}, {9.6, 10}, {12.4, 12.8}});
}

Glyph glyphFor(Action action) {
    switch (action) {
    case Action::open: return folder;
    case Action::list: return listGlyph;
    case Action::zoomOut: return minus;
    case Action::reset: return magnifier;
    case Action::zoomIn: return plus;
    case Action::rotateRight: return rotateRight;
    case Action::prev: return chevronLeft;
    case Action::next: return chevronRight;
    case Action::animPrev: return backwardEnd;
    case Action::animNext: return forwardEnd;
    default: return nullptr;
    }
}

wxColour grayAlpha(double level, double alpha) { return wxColour(int(level * 255 + 0.5), int(level * 255 + 0.5), int(level * 255 + 0.5), int(alpha * 255 + 0.5)); }

wxFont uiFont(int pixels, wxFontWeight weight = wxFONTWEIGHT_NORMAL, bool mono = false) {
    wxFont font = mono ? wxFont(wxFontInfo().Family(wxFONTFAMILY_TELETYPE)) : wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT);
    font.SetPixelSize(wxSize(0, pixels));
    font.SetWeight(weight);
    return font;
}

void roundedRect(wxGraphicsContext &gc, const wxRect &rect, double radius, const wxColour &fill, const wxColour &border = wxNullColour) {
    if (border.IsOk()) gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(border).Width(0.75)));
    else gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(wxBrush(fill));
    if (radius > 0) gc.DrawRoundedRectangle(rect.x + 0.5, rect.y + 0.5, rect.width - 1, rect.height - 1, radius);
    else gc.DrawRectangle(rect.x, rect.y, rect.width, rect.height);
}
} // namespace

// ---- Overlay

Overlay::Overlay() : topPinned(Store::flag("topPinned", true)), barPinned(Store::flag("barPinned", true)) {
    dip_ = [](int v) { return v; };
}

int Overlay::topInset() const { return topPinned ? dip_(29) : 0; }

void Overlay::layout(const wxSize &size, const std::function<int(int)> &dip) {
    size_ = size;
    dip_ = dip;
    const int w = size.x, h = size.y;
    controls_.clear();
    auto add = [&](Kind kind, int id, const wxRect &rect, const wxString &label, const wxString &tip = {}) {
        Control c;
        c.kind = kind;
        c.id = id;
        c.rect = rect;
        c.label = label;
        c.tip = tip.empty() ? label : tip;
        controls_.push_back(c);
        return controls_.size() - 1;
    };
    const int toolbarH = dip(29);
    strip_ = wxRect(0, 0, w, toolbarH);
    const bool stripShown = topPinned || atTop_;
    const bool compact = w < dip(650);
    add(Kind::menu, int(MenuGroup::file), wxRect(dip(7), dip(2), dip(46), dip(25)), menuGroupTitle(MenuGroup::file));
    if (w >= dip(330)) add(Kind::info, 0, wxRect(dip(55), dip(2), dip(64), dip(25)), "EXIF", K("이미지 정보 (Tab)"));
    int right = w - dip(7);
    if (w >= dip(260)) add(Kind::topPin, 0, wxRect(right - dip(27), dip(2), dip(27), dip(25)), {}, Shortcuts::label(Action::top));
    right -= dip(31);
    const std::vector<std::pair<MenuGroup, int>> order = {{MenuGroup::shelf, 79}, {MenuGroup::slideshow, 78}, {MenuGroup::image, 54},
                                                         {MenuGroup::zoom, 72}, {MenuGroup::group, 43}, {MenuGroup::bookmarks, 58}, {MenuGroup::sort, 43}};
    for (const auto &item : order) {
        const int width = dip(item.second);
        if (!compact || item.first == MenuGroup::image) {
            wxRect rect(right - width, dip(2), width, dip(25));
            if (compact) rect.x = w - dip(w >= dip(260) ? 96 : 64);
            add(Kind::menu, int(item.first), rect, menuGroupTitle(item.first));
        }
        right -= width + dip(1);
    }
    for (Control &c : controls_) c.visible = stripShown;

    // The control bar.
    const int bw = std::min(dip(680), w - dip(20));
    bar_ = wxRect((w - bw) / 2, h - dip(58), bw, dip(44));
    const bool barShown = barPinned || atBottom_;
    const bool compactBar = bw < dip(445);
    int x = dip(9);
    const std::vector<Action> barActions = {Action::open, Action::list, Action::zoomOut, Action::reset, Action::zoomIn, Action::rotateRight, Action::prev, Action::next};
    for (Action a : barActions) {
        wxRect rect(bar_.x + x, bar_.y + dip(7), dip(30), dip(30));
        if (compactBar) {
            if (a == Action::open) rect.x = bar_.x + dip(8);
            else if (a == Action::prev) rect.x = bar_.x + bw - dip(72);
            else if (a == Action::next) rect.x = bar_.x + bw - dip(38);
        }
        const size_t i = add(Kind::barButton, int(a), rect, Shortcuts::label(a), Shortcuts::label(a) + "  " + Shortcuts::hint(a));
        controls_[i].visible = barShown && (!compactBar || a == Action::prev || a == Action::next || a == Action::open);
        x += dip(33);
        if (a == Action::list || a == Action::zoomIn || a == Action::rotateRight) x += dip(4);
    }
    const size_t pin = add(Kind::barButton, int(Action::bar), wxRect(bar_.x + bw - dip(39), bar_.y + dip(7), dip(30), dip(30)),
                           Shortcuts::label(Action::bar), Shortcuts::label(Action::bar) + "  " + Shortcuts::hint(Action::bar));
    controls_[pin].visible = barShown && !compactBar;
    const int labelWidth = dip(64);
    const size_t slider = add(Kind::slider, 0, wxRect(bar_.x + x + dip(3), bar_.y + dip(11), std::max(dip(32), bw - dip(51) - labelWidth - x), dip(21)), K("이미지 위치"));
    controls_[slider].visible = barShown && !compactBar;

    // Animation controls above the bar.
    const int frameWidth = std::min(w - dip(12), dip(210));
    frameBar_ = wxRect((w - frameWidth) / 2, h - dip(98), frameWidth, dip(34));
    int i = 0;
    for (Action a : {Action::animPrev, Action::animPlay, Action::animNext}) {
        const size_t c = add(Kind::playback, int(a), wxRect(frameBar_.x + dip(5) + dip(32) * i++, frameBar_.y + dip(3), dip(29), dip(28)),
                             Shortcuts::label(a), Shortcuts::label(a) + "   " + [&] {
                                 wxString keys;
                                 for (const wxString &k : Shortcuts::displayKeys(a)) keys += (keys.empty() ? "" : " / ") + k;
                                 return keys;
                             }());
        controls_[c].visible = false; // decided while painting, when the frame count is known
    }

    const int overlayY = stripShown ? toolbarH + dip(10) : dip(10);
    infoPanel_ = wxRect(dip(12), overlayY, int(std::min(w * 0.52, double(dip(455)))), std::max(dip(40), std::min(h - dip(100), dip(265))));
    zoomBox_ = wxRect(w - dip(234), overlayY, dip(222), dip(36));
    const size_t zoom = add(Kind::zoomSlider, 0, wxRect(zoomBox_.x + dip(8), zoomBox_.y + dip(8), dip(148), dip(21)), K("확대율"));
    controls_[zoom].visible = showZoom;
    openArea_ = wxRect((w - dip(380)) / 2, (h - dip(188)) / 2 - dip(3), dip(380), dip(188));
    add(Kind::openFile, 0, wxRect(openArea_.x + dip(133), openArea_.y + dip(152), dip(114), dip(32)), K("파일 열기…"));
}

void Overlay::trackEdges(const wxPoint &point) {
    const bool inside = point.x >= 0 && point.y >= 0 && point.x < size_.x && point.y < size_.y;
    const bool top = inside && point.y < dip_(64);
    const bool bottom = inside && size_.y - point.y < dip_(78);
    if (top == atTop_ && bottom == atBottom_) return;
    atTop_ = top;
    atBottom_ = bottom;
    layout(size_, dip_);
    if (refresh) refresh();
}

Overlay::Control *Overlay::at(const wxPoint &point) {
    for (Control &c : controls_)
        if (c.visible && c.rect.Contains(point)) return &c;
    return nullptr;
}
const Overlay::Control *Overlay::at(const wxPoint &point) const {
    for (const Control &c : controls_)
        if (c.visible && c.rect.Contains(point)) return &c;
    return nullptr;
}

bool Overlay::covers(const wxPoint &point) const {
    if (at(point)) return true;
    if ((topPinned || atTop_) && strip_.Contains(point)) return true;
    if ((barPinned || atBottom_) && bar_.Contains(point)) return true;
    if (showInfo && last_.count > 0 && infoPanel_.Contains(point)) return true;
    if (showZoom && zoomBox_.Contains(point)) return true;
    return false;
}

wxString Overlay::tooltip(const wxPoint &point) const {
    const Control *c = at(point);
    return c ? c->tip : wxString();
}

wxRect Overlay::menuAnchor(MenuGroup group) const {
    for (const Control &c : controls_)
        if (c.kind == Kind::menu && c.id == int(group)) return c.rect;
    for (const Control &c : controls_)
        if (c.kind == Kind::menu && c.id == int(MenuGroup::file)) return c.rect;
    return wxRect(0, 0, 1, dip_(29));
}

void Overlay::popupGroup(MenuGroup group) {
    if (!topPinned && !atTop_) {
        atTop_ = true;
        layout(size_, dip_);
        if (refresh) refresh();
    }
    if (showMenu) showMenu(group, menuAnchor(group));
}

void Overlay::slide(const Control &control, const wxPoint &point) {
    const double fraction = std::clamp(double(point.x - control.rect.x) / std::max(1, control.rect.width), 0.0, 1.0);
    if (control.kind == Kind::slider) {
        if (goTo && last_.count > 1) goTo(int(std::lround(fraction * (last_.count - 1))));
    } else if (setZoom) {
        setZoom(std::pow(2.0, -6.65 + fraction * (5 + 6.65)));
    }
}

bool Overlay::mouseDown(const wxPoint &point) {
    Control *c = at(point);
    if (!c) {
        if (borderHidden && (((topPinned || atTop_) && strip_.Contains(point)) || ((barPinned || atBottom_) && bar_.Contains(point)))) {
            if (startMove) startMove();
            return true;
        }
        return covers(point);
    }
    if (!c->enabled) return true;
    pressed_ = int(c - controls_.data());
    if (c->kind == Kind::slider || c->kind == Kind::zoomSlider) slide(*c, point);
    if (refresh) refresh();
    return true;
}

bool Overlay::mouseUp(const wxPoint &point) {
    if (pressed_ < 0) return covers(point);
    const Control pressed = controls_[size_t(pressed_)];
    pressed_ = -1;
    if (refresh) refresh();
    if (!pressed.rect.Contains(point) || pressed.kind == Kind::slider || pressed.kind == Kind::zoomSlider) return true;
    switch (pressed.kind) {
    case Kind::menu:
        if (showMenu) showMenu(MenuGroup(pressed.id), pressed.rect);
        break;
    case Kind::info:
        if (perform) perform(Action::info);
        break;
    case Kind::topPin:
        if (perform) perform(Action::top);
        break;
    case Kind::openFile:
        if (perform) perform(Action::open);
        break;
    default:
        if (perform) perform(Action(pressed.id));
        break;
    }
    return true;
}

bool Overlay::mouseMove(const wxPoint &point, bool dragging) {
    trackEdges(point);
    if (dragging && pressed_ >= 0) {
        const Control &c = controls_[size_t(pressed_)];
        if (c.kind == Kind::slider || c.kind == Kind::zoomSlider) slide(c, point);
        return true;
    }
    Control *c = at(point);
    const int hovered = c ? int(c - controls_.data()) : -1;
    if (hovered != hovered_) {
        hovered_ = hovered;
        if (refresh) refresh();
    }
    return c != nullptr;
}

bool Overlay::wheel(const wxPoint &point, double lines) {
    if (!(showInfo && last_.count > 0 && infoPanel_.Contains(point))) return false;
    infoScroll_ = std::max(0, infoScroll_ - int(lines * 3));
    if (refresh) refresh();
    return true;
}

void Overlay::mouseLeft() {
    hovered_ = -1;
    trackEdges(wxPoint(-1, -1));
}

void Overlay::drawButton(wxGraphicsContext &gc, const Control &c, bool toolbar) {
    const size_t index = size_t(&c - controls_.data());
    const bool hover = int(index) == hovered_, pressed = int(index) == pressed_;
    const double alpha = c.enabled ? 1.0 : 0.42;
    if (toolbar) {
        if (hover || pressed) roundedRect(gc, c.rect, dip_(4), grayAlpha(0.12, pressed ? 0.3 : 0.18));
    } else {
        roundedRect(gc, c.rect, std::min(dip_(14), c.rect.height / 2), wxColour(255, 255, 255, int(255 * (pressed ? 0.3 : hover ? 0.22 : 0.10))));
    }
    const wxColour color = toolbar ? grayAlpha(0.17, alpha) : wxColour(255, 255, 255, int(255 * alpha));
    Glyph glyph = nullptr;
    if (c.kind == Kind::barButton) glyph = c.id == int(Action::bar) ? (barPinned ? pinOn : pinOff) : glyphFor(Action(c.id));
    if (c.kind == Kind::playback) glyph = c.id == int(Action::animPlay) ? (last_.playing ? pauseGlyph : playGlyph) : glyphFor(Action(c.id));
    if (c.kind == Kind::topPin) glyph = topPinned ? pinOn : pinOff;
    if (c.kind == Kind::info) glyph = info;
    const double size = toolbar ? dip_(13) : dip_(15);
    double textLeft = 0;
    if (glyph) {
        wxRect2DDouble g;
        if (toolbar && !c.label.empty()) {
            g = wxRect2DDouble(c.rect.x + dip_(8), c.rect.y + (c.rect.height - size) / 2, size, size);
            textLeft = g.GetRight() + dip_(4);
        } else {
            g = wxRect2DDouble(c.rect.x + (c.rect.width - size) / 2, c.rect.y + (c.rect.height - size) / 2, size, size);
        }
        glyph(gc, g, color);
    }
    if (toolbar && !c.label.empty()) {
        gc.SetFont(uiFont(dip_(12), wxFONTWEIGHT_MEDIUM), color);
        double tw, th;
        gc.GetTextExtent(c.label, &tw, &th);
        const double tx = textLeft > 0 ? textLeft : c.rect.x + (c.rect.width - tw) / 2;
        gc.DrawText(c.label, tx, c.rect.y + (c.rect.height - th) / 2);
    }
}

void Overlay::drawSlider(wxGraphicsContext &gc, const wxRect &track, double fraction, bool enabled) {
    const double y = track.y + track.height / 2.0;
    gc.SetPen(*wxTRANSPARENT_PEN);
    gc.SetBrush(wxBrush(wxColour(255, 255, 255, 60)));
    gc.DrawRoundedRectangle(track.x, y - dip_(2), track.width, dip_(4), dip_(2));
    gc.SetBrush(wxBrush(wxColour(255, 255, 255, enabled ? 170 : 70)));
    gc.DrawRoundedRectangle(track.x, y - dip_(2), track.width * fraction, dip_(4), dip_(2));
    gc.SetBrush(wxBrush(wxColour(255, 255, 255, enabled ? 255 : 90)));
    const double knob = dip_(12);
    gc.DrawEllipse(track.x + track.width * fraction - knob / 2, y - knob / 2, knob, knob);
}

void Overlay::paint(wxGraphicsContext &gc, const State &s) {
    last_ = s;
    const bool loaded = s.count > 0;
    for (Control &c : controls_) {
        if (c.kind == Kind::barButton) {
            const Action a = Action(c.id);
            c.enabled = a == Action::open || a == Action::bar ? true : a == Action::prev ? s.canPrev : a == Action::next ? s.canNext : loaded;
        } else if (c.kind == Kind::playback) {
            const Action a = Action(c.id);
            c.visible = s.frames > 1 && (barPinned || atBottom_) && size_.y >= dip_(190);
            c.enabled = a == Action::animPrev ? s.frame > 0 : a == Action::animNext ? s.frame + 1 < s.frames : true;
            if (a == Action::animPlay) c.tip = (s.playing ? K("일시정지") : K("재생")) + "   Space";
        } else if (c.kind == Kind::slider) {
            c.enabled = s.count > 1;
        } else if (c.kind == Kind::info) {
            c.visible = loaded && (topPinned || atTop_);
        } else if (c.kind == Kind::openFile) {
            c.visible = !loaded && !s.busy;
        } else if (c.kind == Kind::zoomSlider) {
            c.visible = showZoom;
        }
    }

    // Empty state.
    if (!loaded && !s.busy) {
        photos(gc, wxRect2DDouble(openArea_.x + dip_(143), openArea_.y, dip_(94), dip_(94)), grayAlpha(0.58, 1));
        gc.SetFont(uiFont(dip_(19), wxFONTWEIGHT_SEMIBOLD), *wxWHITE);
        double tw, th;
        const wxString title = K("이미지 열기");
        gc.GetTextExtent(title, &tw, &th);
        gc.DrawText(title, openArea_.x + (openArea_.width - tw) / 2, openArea_.y + dip_(97));
        gc.SetFont(uiFont(dip_(12)), grayAlpha(0.7, 1));
        const wxString hint = K("이미지, 폴더 또는 압축 파일을 여기에 놓으세요");
        gc.GetTextExtent(hint, &tw, &th);
        gc.DrawText(hint, openArea_.x + (openArea_.width - tw) / 2, openArea_.y + dip_(126));
        for (const Control &c : controls_)
            if (c.kind == Kind::openFile) {
                const bool hover = &c == (hovered_ >= 0 ? &controls_[size_t(hovered_)] : nullptr);
                roundedRect(gc, c.rect, dip_(6), wxColour(255, 255, 255, hover ? 235 : 215));
                gc.SetFont(uiFont(dip_(13)), grayAlpha(0.1, 1));
                gc.GetTextExtent(c.label, &tw, &th);
                gc.DrawText(c.label, c.rect.x + (c.rect.width - tw) / 2, c.rect.y + (c.rect.height - th) / 2);
            }
    }
    if (s.busy) {
        const double angle = std::fmod(wxGetLocalTimeMillis().ToDouble() / 1000 * 2 * M_PI, 2 * M_PI);
        gc.SetPen(gc.CreatePen(wxGraphicsPenInfo(wxColour(230, 230, 230)).Width(dip_(2) + 0.2).Cap(wxCAP_ROUND)));
        gc.SetBrush(*wxTRANSPARENT_BRUSH);
        wxGraphicsPath arc = gc.CreatePath();
        arc.AddArc(size_.x / 2.0, size_.y / 2.0, dip_(9), angle, angle + M_PI * 1.5, true);
        gc.StrokePath(arc);
    }

    // Image information.
    const bool stripShown = topPinned || atTop_;
    if (showInfo && loaded) {
        roundedRect(gc, infoPanel_, 0, wxColour(20, 20, 20, 220));
        gc.Clip(infoPanel_.x, infoPanel_.y, infoPanel_.width, infoPanel_.height);
        gc.SetFont(uiFont(dip_(12), wxFONTWEIGHT_NORMAL, true), *wxWHITE);
        double y = infoPanel_.y + dip_(5) - infoScroll_ * dip_(16);
        wxString rest = s.info;
        while (!rest.empty() && y < infoPanel_.GetBottom()) {
            const wxString lineText = rest.BeforeFirst('\n');
            rest = rest.AfterFirst('\n');
            if (y + dip_(16) > infoPanel_.y) gc.DrawText(lineText, infoPanel_.x + dip_(8), y);
            y += dip_(16);
        }
        gc.ResetClip();
    }

    // The zoom box.
    if (showZoom) {
        roundedRect(gc, zoomBox_, dip_(8), grayAlpha(0.12, 0.94));
        for (const Control &c : controls_)
            if (c.kind == Kind::zoomSlider) drawSlider(gc, c.rect, std::clamp((std::log2(std::max(0.01, s.zoom)) + 6.65) / 11.65, 0.0, 1.0), true);
        gc.SetFont(uiFont(dip_(12)), *wxWHITE);
        gc.DrawText(wxString::Format("%d%%", int(std::lround(s.zoom * 100))), zoomBox_.x + dip_(165), zoomBox_.y + dip_(10));
    }

    // The menu strip.
    if (stripShown) {
        gc.SetPen(*wxTRANSPARENT_PEN);
        gc.SetBrush(wxBrush(grayAlpha(0.89, 1)));
        gc.DrawRectangle(strip_.x, strip_.y, strip_.width, strip_.height);
        for (const Control &c : controls_)
            if (c.visible && (c.kind == Kind::menu || c.kind == Kind::info || c.kind == Kind::topPin)) drawButton(gc, c, true);
    }

    // The control bar and animation controls.
    const bool barShown = barPinned || atBottom_;
    if (barShown) {
        if (s.frames > 1 && size_.y >= dip_(190)) {
            roundedRect(gc, frameBar_, dip_(16), grayAlpha(0.16, 0.95));
            for (const Control &c : controls_)
                if (c.kind == Kind::playback && c.visible) drawButton(gc, c, false);
            gc.SetFont(uiFont(dip_(11), wxFONTWEIGHT_MEDIUM), *wxWHITE);
            const wxString text = wxString::Format(K("프레임 %d / %d"), s.frame + 1, s.frames);
            double tw, th;
            gc.GetTextExtent(text, &tw, &th);
            const double left = frameBar_.x + dip_(102), width = frameBar_.width - dip_(110);
            gc.DrawText(text, left + std::max(0.0, (width - tw) / 2), frameBar_.y + (frameBar_.height - th) / 2);
        }
        roundedRect(gc, bar_, dip_(22), grayAlpha(0.19, 0.95), wxColour(255, 255, 255, 33));
        for (const Control &c : controls_) {
            if (!c.visible) continue;
            if (c.kind == Kind::barButton) drawButton(gc, c, false);
            if (c.kind == Kind::slider) drawSlider(gc, c.rect, s.count > 1 ? double(s.index) / (s.count - 1) : 0, c.enabled);
        }
        if (bar_.width >= dip_(155)) {
            gc.SetFont(uiFont(dip_(11), wxFONTWEIGHT_MEDIUM), grayAlpha(0.88, 1));
            double tw, th;
            gc.GetTextExtent(s.pageLabel, &tw, &th);
            const bool compactBar = bar_.width < dip_(445);
            const double right = compactBar ? bar_.x + bar_.width / 2.0 + tw / 2 : bar_.GetRight() - dip_(45);
            gc.DrawText(s.pageLabel, right - tw, bar_.y + (bar_.height - th) / 2);
        }
    }

    // Status line: mini title in full screen and animation status.
    if (!s.status.empty()) {
        gc.SetFont(uiFont(dip_(12)), *wxWHITE);
        double tw, th;
        gc.GetTextExtent(s.status, &tw, &th);
        const int y = size_.y - (barShown ? (s.frames > 1 ? dip_(128) : dip_(89)) : dip_(32));
        statusBox_ = wxRect(dip_(12), y, std::min(size_.x - dip_(24), int(tw) + dip_(14)), dip_(22));
        roundedRect(gc, statusBox_, 0, grayAlpha(0.09, 0.8));
        gc.DrawText(s.status, statusBox_.x + dip_(7), statusBox_.y + (statusBox_.height - th) / 2);
    }
}
