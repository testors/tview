#pragma once

#include "core/Album.h"

#include <wx/string.h>
#include <map>
#include <optional>
#include <vector>

enum class ViewMode { original = 0, fit = 9, width = 8, spread = 7, manga = 6, webtoon = 5 };
inline bool isPaired(ViewMode m) { return m == ViewMode::spread || m == ViewMode::manga; }
wxString shortName(ViewMode mode);

struct Point {
    double x = 0, y = 0;
    bool operator==(const Point &o) const { return x == o.x && y == o.y; }
    bool operator!=(const Point &o) const { return !(*this == o); }
};
struct Rect {
    double x = 0, y = 0, width = 0, height = 0;
    double right() const { return x + width; }
    double bottom() const { return y + height; }
    Rect united(const Rect &o) const;
    Rect intersected(const Rect &o) const;
    bool intersects(const Rect &o) const { return x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom(); }
    Rect translated(double dx, double dy) const { return {x + dx, y + dy, width, height}; }
};

// Where pages go and what to decode: one page, a two-page spread or a webtoon strip, in
// device-independent units of the view. The canvas size is `canvas()`, the view's top-left on it
// `origin()`. `backing` is device pixels per unit, and zoom 1 shows one image pixel per device pixel.
// No windows here, so tests drive it directly; the Reader window calls it and repaints.
class ReaderModel {
public:
    struct Frame {
        int page;
        Rect rect;
    };

    ReaderModel();

    // A new album of `count` pages at `start`. With `samePage`, zoom and position stay; `sizes` are
    // page sizes already known (after orientation).
    void reset(int count, int start, bool archive, const std::map<int, std::pair<double, double>> &sizes, bool samePage);
    void setView(double width, double height, double backing);
    double viewWidth() const { return viewWidth_; }
    double viewHeight() const { return viewHeight_; }
    double backing() const { return backing_; }

    int count() const { return count_; }
    int index() const { return index_; }
    ViewMode mode() const { return mode_; }
    bool stretch() const { return stretch_; }
    bool cover() const { return cover_; }
    double zoom() const { return zoom_; }
    bool zoomLocked() const { return zoomLocked_; }
    int turns() const { return turns_; }
    const std::vector<Frame> &frames() const { return frames_; }
    std::pair<double, double> canvas() const { return {canvasWidth_, canvasHeight_}; }
    Point origin() const { return origin_; }
    Point freeOffset() const { return freeOffset_; }
    wxString displayMode() const;
    wxString pageLabel() const;
    // Pages on screen: both pages of a spread, or the current page of a webtoon.
    std::vector<int> presented() const;
    // Frames that intersect the view.
    std::vector<int> visiblePages() const;
    // Pages worth decoding ahead: the next spread, a screen and a half of webtoon, the previous pages.
    std::vector<int> nearbyPages(const std::vector<int> &visible) const;
    DecodeSize decodeSize(int page, bool visible) const;
    // Size at 100% in view units: the current page or spread.
    std::optional<std::pair<double, double>> naturalDisplaySize() const;
    // Whether the presented pages have their real sizes and the spread is decided, so that
    // `naturalDisplaySize` stops changing as pages load.
    bool presentedSizesKnown() const;

    // Page sizes (after orientation) and decode failures decide spreads and the webtoon strip.
    bool knowsSize(int page) const { return dimensions_.count(page) > 0; }
    std::pair<double, double> sizeOf(int page) const; // with rotation applied
    // Returns true when the layout changed.
    bool setSize(int page, double width, double height);
    void setFailed(int page);
    bool failed(int page) const { return failures_.count(page) > 0; }
    const std::map<int, std::pair<double, double>> &knownSizes() const { return dimensions_; }

    void selectMode(ViewMode next);
    void toggleSpread();
    void toggleCover();
    void toggleStretch();
    // `anchor` is a point in view coordinates that stays in place, such as the pointer.
    void setZoom(std::optional<double> value, std::optional<Point> anchor = std::nullopt);
    void zoomBy(int sign, bool fine = false, std::optional<Point> anchor = std::nullopt);
    void rotate(int delta);
    void setRotation(int value);
    void go(int position);
    void step(int direction, bool single = false);
    void random(int direction, int choice); // `choice` in [0, count - 2], from the caller's random source
    void toggleZoomLock();
    void scrollTo(double x, double y);
    void offsetImage(double x, double y);
    void pan(double x, double y);
    void arrow(int x, int y, bool longStep = false);
    // Re-lays out after a size change; `jump` puts the view at the start of the page.
    void reflow(bool jump = false);
    // Forward turns in a two-page view wait until the sizes that decide the spread are known.
    void resolveDeferredSteps();

private:
    bool portrait(int page) const;
    bool pairs(int page) const;
    bool sizeKnown(int page) const;
    bool spreadDecided(int page) const;
    void jump(int position);
    void advanceSpread();
    void moveClip(Point origin);
    Point constrained(Point origin) const;
    void scrolled();
    int frameIndex(double y) const;

    int count_ = 0;
    bool archive_ = false;
    int index_ = 0;
    ViewMode mode_;
    ViewMode lastPaired_ = ViewMode::spread;
    bool stretch_, cover_;
    double zoom_ = 1;
    std::optional<double> manualZoom_;
    bool zoomLocked_ = false;
    std::vector<int> previousSpreads_;
    int turns_ = 0;
    std::vector<Frame> frames_;
    double canvasWidth_ = 0, canvasHeight_ = 0;
    double viewWidth_ = 0, viewHeight_ = 0, backing_ = 1;
    Point origin_, freeOffset_;
    std::optional<Point> zoomAnchor_; // canvas coordinates kept under the pointer while zooming
    int deferredSteps_ = 0;
    std::vector<int> randomTrail_;
    int randomPosition_ = 0;
    bool layingOut_ = false;
    std::map<int, std::pair<double, double>> dimensions_;
    std::map<int, bool> failures_;
};
