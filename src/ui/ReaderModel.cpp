#include "ReaderModel.h"
#include "core/Errors.h"
#include "core/Store.h"

#include <algorithm>
#include <cmath>
#include <limits>

wxString shortName(ViewMode mode) {
    switch (mode) {
    case ViewMode::original: return K("원본 크기");
    case ViewMode::fit: return K("창 맞춤");
    case ViewMode::width: return K("폭 맞춤");
    case ViewMode::spread: return K("두 장 · 왼쪽부터");
    case ViewMode::manga: return K("두 장 · 오른쪽부터");
    case ViewMode::webtoon: return K("웹툰");
    }
    return {};
}

Rect Rect::united(const Rect &o) const {
    const double left = std::min(x, o.x), top = std::min(y, o.y);
    return {left, top, std::max(right(), o.right()) - left, std::max(bottom(), o.bottom()) - top};
}

Rect Rect::intersected(const Rect &o) const {
    const double left = std::max(x, o.x), top = std::max(y, o.y);
    const double w = std::min(right(), o.right()) - left, h = std::min(bottom(), o.bottom()) - top;
    if (w <= 0 || h <= 0) return {};
    return {left, top, w, h};
}

static ViewMode savedMode() {
    const long raw = Store::number("viewMode", 9);
    for (ViewMode m : {ViewMode::original, ViewMode::fit, ViewMode::width, ViewMode::spread, ViewMode::manga, ViewMode::webtoon})
        if (long(m) == raw) return m;
    return ViewMode::fit;
}

ReaderModel::ReaderModel()
    : mode_(savedMode()), stretch_(Store::flag("stretch", false)), cover_(Store::flag("cover", false)) {
    if (isPaired(mode_)) lastPaired_ = mode_;
}

void ReaderModel::reset(int count, int start, bool archive, const std::map<int, std::pair<double, double>> &sizes, bool samePage) {
    previousSpreads_.clear();
    randomTrail_.clear();
    deferredSteps_ = 0;
    if (!samePage) freeOffset_ = {};
    count_ = count;
    archive_ = archive;
    dimensions_ = sizes;
    failures_.clear();
    index_ = count > 0 ? std::clamp(start, 0, count - 1) : 0;
    if (!samePage) {
        turns_ = 0;
        manualZoom_ = zoomLocked_ ? std::optional<double>(zoom_) : std::nullopt;
    }
    reflow(!samePage);
}

void ReaderModel::setView(double width, double height, double backing) {
    if (width == viewWidth_ && height == viewHeight_ && backing == backing_) return;
    viewWidth_ = width;
    viewHeight_ = height;
    backing_ = backing > 0 ? backing : 1;
    reflow();
}

wxString ReaderModel::displayMode() const {
    return !manualZoom_ || isPaired(mode_) || mode_ == ViewMode::webtoon ? shortName(mode_) : K("사용자 확대");
}

std::vector<int> ReaderModel::presented() const {
    if (mode_ == ViewMode::webtoon) return {index_};
    std::vector<int> pages;
    for (const Frame &f : frames_) pages.push_back(f.page);
    std::sort(pages.begin(), pages.end());
    return pages;
}

wxString ReaderModel::pageLabel() const {
    if (count_ == 0) return wxString::FromUTF8("—");
    if (presented().size() == 2) return wxString::Format(wxString::FromUTF8("%d–%d / %d"), index_ + 1, index_ + 2, count_);
    return wxString::Format("%d / %d", index_ + 1, count_);
}

std::pair<double, double> ReaderModel::sizeOf(int page) const {
    const auto found = dimensions_.find(page);
    const std::pair<double, double> s = found != dimensions_.end() ? found->second : std::make_pair(800.0, 1100.0);
    return turns_ % 2 == 0 ? s : std::make_pair(s.second, s.first);
}

bool ReaderModel::setSize(int page, double width, double height) {
    const auto found = dimensions_.find(page);
    if (found != dimensions_.end() && found->second == std::make_pair(width, height)) return false;
    dimensions_[page] = {width, height};
    reflow();
    resolveDeferredSteps();
    return true;
}

void ReaderModel::setFailed(int page) {
    failures_[page] = true;
    resolveDeferredSteps();
}

// ---- Modes and zoom

void ReaderModel::selectMode(ViewMode next) {
    previousSpreads_.clear();
    deferredSteps_ = 0;
    freeOffset_ = {};
    mode_ = next;
    if (isPaired(next)) lastPaired_ = next;
    Store::setNumber("viewMode", long(next));
    manualZoom_.reset();
    turns_ = 0;
    reflow(true);
}

void ReaderModel::toggleSpread() {
    if (isPaired(mode_)) {
        lastPaired_ = mode_;
        selectMode(ViewMode::fit);
    } else {
        selectMode(lastPaired_);
    }
}

void ReaderModel::toggleCover() {
    previousSpreads_.clear();
    deferredSteps_ = 0;
    cover_ = !cover_;
    Store::setFlag("cover", cover_);
    reflow(true);
}

void ReaderModel::toggleStretch() {
    stretch_ = !stretch_;
    Store::setFlag("stretch", stretch_);
    manualZoom_.reset();
    reflow();
}

void ReaderModel::setZoom(std::optional<double> value, std::optional<Point> anchor) {
    manualZoom_ = value ? std::optional<double>(std::clamp(*value, 0.01, 32.0)) : std::nullopt;
    if (anchor) zoomAnchor_ = Point{anchor->x + origin_.x, anchor->y + origin_.y};
    reflow();
    zoomAnchor_.reset();
}

void ReaderModel::zoomBy(int sign, bool fine, std::optional<Point> anchor) {
    setZoom(fine ? zoom_ + 0.01 * sign : zoom_ * (sign > 0 ? 1.25 : 0.8), anchor);
}

void ReaderModel::rotate(int delta) { setRotation(turns_ + delta); }

void ReaderModel::setRotation(int value) {
    if (mode_ == ViewMode::webtoon) selectMode(ViewMode::fit);
    turns_ = (value % 4 + 4) % 4;
    reflow();
}

void ReaderModel::toggleZoomLock() {
    zoomLocked_ = !zoomLocked_;
    if (zoomLocked_) manualZoom_ = zoom_;
}

// ---- Navigation

void ReaderModel::go(int position) {
    if (count_ == 0) return;
    deferredSteps_ = 0;
    previousSpreads_.clear();
    jump(std::clamp(position, 0, count_ - 1));
}

void ReaderModel::jump(int position) {
    manualZoom_ = zoomLocked_ ? std::optional<double>(zoom_) : std::nullopt;
    freeOffset_ = {};
    index_ = position;
    turns_ = 0;
    reflow(true);
}

bool ReaderModel::portrait(int page) const {
    const auto found = dimensions_.find(page);
    return found != dimensions_.end() && found->second.first < found->second.second;
}

bool ReaderModel::pairs(int page) const {
    return page >= 0 && page + 1 < count_ && !(cover_ && page == 0) && portrait(page) && portrait(page + 1);
}

bool ReaderModel::sizeKnown(int page) const { return dimensions_.count(page) || failures_.count(page); }

bool ReaderModel::spreadDecided(int page) const {
    if (!isPaired(mode_) || page + 1 >= count_ || (cover_ && page == 0)) return true;
    return sizeKnown(page) && (!portrait(page) || sizeKnown(page + 1));
}

void ReaderModel::step(int direction, bool single) {
    if (isPaired(mode_) && !single && direction > 0) {
        // Turning before the next page's size is known would advance by one page and shift every
        // later pair. Queue the turn instead; the load that decides the spread performs it.
        if (deferredSteps_ != 0 || !spreadDecided(index_)) {
            ++deferredSteps_;
            return;
        }
        advanceSpread();
        return;
    }
    deferredSteps_ = 0;
    int stride = 1;
    if (isPaired(mode_) && !single) {
        if (!previousSpreads_.empty()) {
            const int previous = previousSpreads_.back();
            previousSpreads_.pop_back();
            jump(previous);
            return;
        }
        if (pairs(index_ - 2)) stride = 2;
    }
    const int next = index_ + direction * stride;
    if (next < 0 || next >= count_) return;
    if (isPaired(mode_) && !single) jump(next);
    else go(next);
}

void ReaderModel::advanceSpread() {
    const int next = index_ + int(presented().size());
    if (next >= count_) return;
    previousSpreads_.push_back(index_);
    jump(next);
}

void ReaderModel::resolveDeferredSteps() {
    while (deferredSteps_ > 0 && spreadDecided(index_)) {
        --deferredSteps_;
        const int before = index_;
        advanceSpread();
        if (index_ == before) deferredSteps_ = 0;
    }
}

void ReaderModel::random(int direction, int choice) {
    if (count_ <= 1) return;
    if (randomTrail_.empty() || randomTrail_[size_t(randomPosition_)] != index_) {
        randomTrail_ = {index_};
        randomPosition_ = 0;
    }
    const int next = randomPosition_ + direction;
    if (next >= 0 && next < int(randomTrail_.size())) {
        randomPosition_ = next;
    } else {
        const int page = choice >= index_ ? choice + 1 : choice;
        if (direction > 0) {
            randomTrail_.push_back(page);
            ++randomPosition_;
        } else {
            randomTrail_.insert(randomTrail_.begin(), page);
            randomPosition_ = 0;
        }
    }
    go(randomTrail_[size_t(randomPosition_)]);
}

void ReaderModel::scrollTo(double x, double y) {
    moveClip({x * std::max(0.0, canvasWidth_ - viewWidth_), y * std::max(0.0, canvasHeight_ - viewHeight_)});
}

void ReaderModel::offsetImage(double x, double y) {
    if (mode_ == ViewMode::webtoon) {
        pan(-x, -y);
        return;
    }
    freeOffset_.x += x;
    freeOffset_.y += y;
}

void ReaderModel::pan(double x, double y) { moveClip({origin_.x + x, origin_.y + y}); }

void ReaderModel::arrow(int x, int y, bool longStep) {
    if (mode_ == ViewMode::webtoon && x != 0) {
        step(x, true);
        return;
    }
    const Point before = origin_;
    const double distance = longStep ? std::max(48.0, viewHeight_ * 0.85) : 64.0;
    pan(x * distance, y * distance);
    if (before == origin_ && mode_ != ViewMode::webtoon) step(x == 0 ? y : (mode_ == ViewMode::manga ? -x : x));
}

std::optional<std::pair<double, double>> ReaderModel::naturalDisplaySize() const {
    if (frames_.empty()) return std::nullopt;
    if (mode_ == ViewMode::webtoon) {
        const auto s = sizeOf(index_);
        return std::make_pair(s.first / backing_, s.second / backing_);
    }
    Rect all = frames_.front().rect;
    for (const Frame &f : frames_) all = all.united(f.rect);
    return std::make_pair(all.width / zoom_, all.height / zoom_);
}

bool ReaderModel::presentedSizesKnown() const {
    if (frames_.empty() || !spreadDecided(index_)) return false;
    for (int page : presented())
        if (!knowsSize(page)) return false;
    return true;
}

// ---- Layout

void ReaderModel::reflow(bool jump) {
    if (layingOut_) return;
    layingOut_ = true;
    const double vw = viewWidth_, vh = viewHeight_;
    const Rect old{origin_.x, origin_.y, vw, vh};
    std::optional<Rect> anchor;
    if (mode_ == ViewMode::webtoon && size_t(index_) < frames_.size() && frames_[size_t(index_)].page == index_) anchor = frames_[size_t(index_)].rect;
    const double fraction = anchor ? (old.y - anchor->y) / std::max(1.0, anchor->height) : 0;
    const double oldWidth = canvasWidth_, oldHeight = canvasHeight_;
    Rect oldUnion;
    bool hadUnion = false;
    for (const Frame &f : frames_) {
        oldUnion = hadUnion ? oldUnion.united(f.rect) : f.rect;
        hadUnion = true;
    }
    frames_.clear();
    double cw = vw, ch = vh;
    if (count_ > 0 && vw > 0 && vh > 0) {
        if (mode_ == ViewMode::webtoon) {
            std::vector<double> widths(static_cast<size_t>(count_), 0.0);
            for (int i = 0; i < count_; ++i) {
                const double natural = sizeOf(i).first / backing_;
                widths[size_t(i)] = manualZoom_ ? natural * *manualZoom_ : (stretch_ ? vw : std::min(natural, vw));
            }
            cw = std::max(vw, *std::max_element(widths.begin(), widths.end()));
            double y = 0;
            for (int i = 0; i < count_; ++i) {
                const auto s = sizeOf(i);
                const double h = std::max(1.0, widths[size_t(i)] * s.second / s.first);
                frames_.push_back({i, {(cw - widths[size_t(i)]) / 2, y, widths[size_t(i)], h}});
                y += h;
            }
            ch = std::max(vh, y);
            zoom_ = widths[size_t(index_)] * backing_ / sizeOf(index_).first;
        } else {
            std::vector<int> pages = isPaired(mode_) && pairs(index_) ? std::vector<int>{index_, index_ + 1} : std::vector<int>{index_};
            if (mode_ == ViewMode::manga) std::reverse(pages.begin(), pages.end());
            double height = 1;
            for (int p : pages) height = std::max(height, sizeOf(p).second);
            std::vector<double> widths;
            double width = 0;
            for (int p : pages) {
                widths.push_back(sizeOf(p).first * height / sizeOf(p).second);
                width += widths.back();
            }
            const double fitWidth = vw * backing_ / width;
            double fit = mode_ == ViewMode::width ? fitWidth : std::min(fitWidth, vh * backing_ / height);
            // Width-fit always fills the available width, including on high-DPI displays.
            if (mode_ != ViewMode::width && !stretch_) fit = std::min(1.0, fit);
            zoom_ = manualZoom_.value_or(mode_ == ViewMode::original ? 1.0 : fit);
            const double scale = zoom_ / backing_;
            cw = std::max(vw, width * scale);
            ch = std::max(vh, height * scale);
            double x = (cw - width * scale) / 2;
            for (size_t i = 0; i < pages.size(); ++i) {
                frames_.push_back({pages[i], {x, (ch - height * scale) / 2, widths[i] * scale, height * scale}});
                x += widths[i] * scale;
            }
        }
    }
    canvasWidth_ = cw;
    canvasHeight_ = ch;
    Point origin = origin_;
    if (mode_ == ViewMode::webtoon && size_t(index_) < frames_.size()) {
        const Rect rect = frames_[size_t(index_)].rect;
        origin.y = rect.y + (jump ? 0 : fraction * rect.height);
    } else if (jump) {
        origin = {std::max(0.0, (cw - vw) / 2), 0};
    } else if (zoomAnchor_ && hadUnion && !frames_.empty()) {
        // Keep the same image pixel under the pointer.
        Rect all = frames_.front().rect;
        for (const Frame &f : frames_) all = all.united(f.rect);
        const Point point = *zoomAnchor_;
        const double fx = (point.x - freeOffset_.x - oldUnion.x) / std::max(1.0, oldUnion.width);
        const double fy = (point.y - freeOffset_.y - oldUnion.y) / std::max(1.0, oldUnion.height);
        origin.x = all.x + fx * all.width + freeOffset_.x - (point.x - old.x);
        origin.y = all.y + fy * all.height + freeOffset_.y - (point.y - old.y);
    } else if (oldWidth != cw || oldHeight != ch) {
        origin.x = (old.x + vw / 2) / std::max(1.0, oldWidth) * cw - vw / 2;
        origin.y = mode_ == ViewMode::width && old.y <= 0.5 ? 0 : (old.y + vh / 2) / std::max(1.0, oldHeight) * ch - vh / 2;
    }
    origin_ = constrained(origin);
    layingOut_ = false;
}

Point ReaderModel::constrained(Point o) const {
    return {std::clamp(o.x, 0.0, std::max(0.0, canvasWidth_ - viewWidth_)), std::clamp(o.y, 0.0, std::max(0.0, canvasHeight_ - viewHeight_))};
}

void ReaderModel::moveClip(Point origin) {
    const Point next = constrained(origin);
    if (next == origin_) return;
    origin_ = next;
    scrolled();
}

// Frames in a webtoon form a contiguous, vertically ordered strip.
int ReaderModel::frameIndex(double y) const {
    int low = 0, high = int(frames_.size());
    while (low < high) {
        const int mid = (low + high) / 2;
        if (frames_[size_t(mid)].rect.bottom() <= y) low = mid + 1;
        else high = mid;
    }
    return std::min(low, std::max(0, int(frames_.size()) - 1));
}

std::vector<int> ReaderModel::visiblePages() const {
    std::vector<int> pages;
    if (frames_.empty()) return pages;
    if (mode_ != ViewMode::webtoon) {
        for (const Frame &f : frames_) pages.push_back(f.page);
        return pages;
    }
    for (int i = frameIndex(origin_.y); i <= frameIndex(origin_.y + viewHeight_); ++i) pages.push_back(i);
    return pages;
}

void ReaderModel::scrolled() {
    if (layingOut_ || mode_ != ViewMode::webtoon || frames_.empty()) return;
    index_ = frameIndex(origin_.y + 0.5);
    zoom_ = frames_[size_t(index_)].rect.width * backing_ / sizeOf(index_).first;
}

std::vector<int> ReaderModel::nearbyPages(const std::vector<int> &visible) const {
    if (visible.empty()) return {};
    const int first = *std::min_element(visible.begin(), visible.end());
    const int last = *std::max_element(visible.begin(), visible.end());
    std::vector<int> nearby;
    if (mode_ == ViewMode::webtoon) {
        // Pages within a screen and a half below, so that scrolling does not reach blank pages.
        const int ahead = frameIndex(origin_.y + viewHeight_ + viewHeight_ * 1.5);
        for (int p = last + 1; p <= std::max(last + 1, ahead); ++p) nearby.push_back(p);
        nearby.push_back(first - 1);
    } else if (isPaired(mode_)) {
        // Both pages of the next spread, so that its pairing is known before the turn.
        nearby = {last + 1, last + 2, first - 1, first - 2};
    } else {
        nearby = {last + 1, first - 1, first - 2};
    }
    std::vector<int> out;
    for (int p : nearby)
        if (p >= 0 && p < count_ && std::find(visible.begin(), visible.end(), p) == visible.end()) out.push_back(p);
    return out;
}

DecodeSize ReaderModel::decodeSize(int page, bool visible) const {
    double vw = viewWidth_ * backing_, vh = viewHeight_ * backing_;
    if (visible) {
        const auto known = dimensions_.find(page);
        if (known != dimensions_.end()) {
            std::optional<Rect> rect;
            if (mode_ == ViewMode::webtoon) {
                if (size_t(page) < frames_.size()) rect = frames_[size_t(page)].rect;
            } else {
                for (const Frame &f : frames_)
                    if (f.page == page) rect = f.rect;
            }
            if (rect) {
                const double edge = std::max(known->second.first, known->second.second);
                return DecodeSize::scale(std::max(rect->width, rect->height) * backing_ / edge);
            }
        }
        if (manualZoom_) return DecodeSize::scale(*manualZoom_);
        if (mode_ == ViewMode::original) return DecodeSize::original();
        if (mode_ == ViewMode::width || mode_ == ViewMode::webtoon) vh = std::numeric_limits<double>::infinity();
        if (turns_ % 2 != 0) std::swap(vw, vh);
    }
    return DecodeSize::fitting(vw, vh);
}
