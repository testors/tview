#include "Reader.h"
#include "core/Codec.h"
#include "core/Errors.h"
#include "core/Frames.h"
#include "core/Store.h"

#include <wx/app.h>
#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/rawbmp.h>
#include <algorithm>
#include <cmath>
#include <random>

namespace {
const wxColour background(32, 32, 32);
constexpr size_t cacheLimit = 160u * 1024 * 1024;

class FileDrop : public wxFileDropTarget {
public:
    explicit FileDrop(Reader *reader) : reader_(reader) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString &files) override {
        if (!reader_->onDrop || files.empty()) return false;
        std::vector<wxString> paths(files.begin(), files.end());
        // Let the drag finish before opening, which may show dialogs.
        reader_->CallAfter([reader = reader_, paths] { if (reader->onDrop) reader->onDrop(paths); });
        return true;
    }

private:
    Reader *reader_;
};
} // namespace

Reader::Reader(wxWindow *parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(background);
    backgroundStyle_ = checkerboardPreferred() ? 2 : 0;
    SetDropTarget(new FileDrop(this));
    EnableTouchEvents(wxTOUCH_ZOOM_GESTURE);
    playback_.changed = [this] {
        Refresh(false);
        if (onFrameChange) onFrameChange();
    };
    overlay_.refresh = [this] { Refresh(false); };
    // Without a frame, dragging the bars moves the window.
    overlay_.startMove = [this] {
        movingWindow_ = true;
        moveStart_ = wxGetMousePosition();
        windowStart_ = wxGetTopLevelParent(this)->GetPosition();
    };
    overlay_.state = [this] { return overlayState ? overlayState() : Overlay::State(); };
    spinner_.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) { Refresh(false); }, spinner_.GetId());
    Bind(wxEVT_PAINT, &Reader::onPaint, this);
    Bind(wxEVT_SIZE, &Reader::onSize, this);
    Bind(wxEVT_DPI_CHANGED, [this](wxDPIChangedEvent &event) {
        relayoutOverlay();
        event.Skip();
    });
    for (auto type : {wxEVT_LEFT_DOWN, wxEVT_LEFT_UP, wxEVT_MOTION, wxEVT_LEFT_DCLICK, wxEVT_LEAVE_WINDOW})
        Bind(type, &Reader::onMouse, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent &) { dragging_ = overlayDrag_ = false; });
    Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent &event) {
        const wxPoint point = event.GetPosition() == wxDefaultPosition ? wxPoint(GetClientSize().x / 2, GetClientSize().y / 2)
                                                                       : ScreenToClient(event.GetPosition());
        if (contextMenu) contextMenu(point);
    });
    Bind(wxEVT_MOUSEWHEEL, &Reader::onWheel, this);
    Bind(wxEVT_GESTURE_ZOOM, &Reader::onZoomGesture, this);
}

Reader::~Reader() {
    // Jobs post back to this window; stop them before the state they refer to goes away.
    if (headerCancel_) *headerCancel_ = true;
    for (auto &entry : filtering_) *entry.second = true;
    decodeQueue_.shutdown();
    headerQueue_.shutdown();
    filterQueue_.shutdown();
}

double Reader::backing() const { return GetContentScaleFactor(); }

bool Reader::isIdle() const { return !activeLoad_ && pending_.empty() && headerQueue_.idle() && decodeQueue_.idle(); }

void Reader::setBusy(bool busy) {
    busy_ = busy;
    if (busy) spinner_.Start(60);
    else spinner_.Stop();
    Refresh(false);
}

void Reader::relayoutOverlay() {
    const wxSize size = GetClientSize();
    overlay_.layout(size, [this](int v) { return FromDIP(v); });
    model_.setView(size.x, std::max(1, size.y - inset()), backing());
    afterChange();
}

void Reader::change(const std::function<void(ReaderModel &)> &fn) {
    fn(model_);
    afterChange();
}

void Reader::afterChange() {
    requestVisible();
    Refresh(false);
    if (onChange) onChange();
}

void Reader::setEffects(const ImageEffects &effects) {
    effects_ = effects;
    clearFilters();
    Refresh(false);
}

bool Reader::checkerboardPreferred() { return Store::flag("checkerboard", true); }

void Reader::setBackgroundStyle(int style) {
    backgroundStyle_ = style;
    Refresh(false);
}

const Picture *Reader::pictureFor(int page) const {
    const auto visible = visiblePictures_.find(page);
    if (visible != visiblePictures_.end()) return &visible->second;
    for (const auto &entry : cache_)
        if (entry.first == page) return &entry.second;
    return nullptr;
}

const Picture *Reader::currentPicture() const { return pictureFor(model_.index()); }

void Reader::remember(int page, const Picture &picture) {
    for (auto it = cache_.begin(); it != cache_.end(); ++it)
        if (it->first == page) {
            cacheCost_ -= it->second.cost();
            cache_.erase(it);
            break;
        }
    cache_.emplace_front(page, picture);
    cacheCost_ += picture.cost();
    while (cacheCost_ > cacheLimit && cache_.size() > 1) {
        cacheCost_ -= cache_.back().second.cost();
        cache_.pop_back();
    }
}

// ---- Albums

void Reader::setAlbum(const AlbumPtr &next, bool preserving) {
    std::map<int, Picture> carriedPictures;
    std::map<int, std::pair<double, double>> carriedSizes;
    bool samePage = false;
    if (preserving && album_ && next && model_.index() < int(album_->pages.size())) {
        std::unordered_map<Page, int, PageHash> positions;
        for (size_t j = 0; j < next->pages.size(); ++j) positions.emplace(next->pages[j], int(j));
        for (size_t i = 0; i < album_->pages.size(); ++i) {
            const auto found = positions.find(album_->pages[i]);
            if (found == positions.end()) continue;
            if (model_.knowsSize(int(i))) carriedSizes[found->second] = model_.knownSizes().at(int(i));
            if (const Picture *picture = pictureFor(int(i))) carriedPictures[found->second] = *picture;
        }
        const Page &before = album_->pages[size_t(model_.index())], &after = next->pages[size_t(next->start)];
        samePage = before.file == after.file && before.entry == after.entry && before.name == after.name;
    }
    if (!samePage) playback_.select(nullptr);
    otherPlayers_.clear();
    clearFilters();
    drawn_.clear();
    if (headerCancel_) *headerCancel_ = true;
    headerQueue_.clear();
    album_ = next;
    activeLoad_.reset();
    pending_.clear();
    visiblePictures_.clear();
    failures_.clear();
    cache_.clear();
    cacheCost_ = 0;
    for (const auto &entry : carriedPictures) remember(entry.first, entry.second);
    model_.reset(next ? int(next->pages.size()) : 0, next ? next->start : 0, next && next->isArchive, carriedSizes, samePage);
    readHeaders();
    afterChange();
}

// Page sizes decide two-page spreads and the webtoon strip before any page is decoded.
// Local files only: their headers are cheap to read, unlike entries of an archive.
void Reader::readHeaders() {
    if (!album_ || album_->isArchive) return;
    std::vector<int> missing;
    for (int i = 0; i < model_.count(); ++i)
        if (!model_.knowsSize(i)) missing.push_back(i);
    if (missing.empty()) return;
    const int center = model_.index();
    std::stable_sort(missing.begin(), missing.end(), [center](int a, int b) { return std::abs(a - center) < std::abs(b - center); });
    CancelToken cancel = makeToken();
    headerCancel_ = cancel;
    AlbumPtr album = album_;
    headerQueue_.post([this, album, missing, cancel] {
        std::map<int, std::pair<int, int>> found;
        size_t batch = 8;
        for (size_t n = 0; n < missing.size(); ++n) {
            if (*cancel) return;
            if (auto size = album->headerSize(missing[n])) found[missing[n]] = *size;
            if (found.size() >= batch || n == missing.size() - 1) {
                CallAfter([this, sizes = found, album] {
                    if (album_ != album) return;
                    bool changed = false;
                    for (const auto &entry : sizes)
                        if (!model_.knowsSize(entry.first)) changed = model_.setSize(entry.first, entry.second.first, entry.second.second) || changed;
                    if (changed) afterChange();
                });
                found.clear();
                batch = 256;
            }
        }
    });
}

// ---- Decoding

void Reader::requestVisible() {
    const std::vector<int> visible = model_.visiblePages();
    if (visible.empty()) return;
    auto isVisible = [&](int page) { return std::find(visible.begin(), visible.end(), page) != visible.end(); };
    std::vector<int> wanted = visible;
    for (int page : model_.nearbyPages(visible)) wanted.push_back(page);
    for (auto it = visiblePictures_.begin(); it != visiblePictures_.end();) it = isVisible(it->first) ? std::next(it) : visiblePictures_.erase(it);
    for (int page : visible)
        if (!visiblePictures_.count(page))
            for (const auto &entry : cache_)
                if (entry.first == page) visiblePictures_[page] = entry.second;
    for (auto *map : {&drawn_, &reduced_})
        for (auto it = map->begin(); it != map->end();) it = isVisible(it->first) ? std::next(it) : map->erase(it);
    for (auto it = rendered_.begin(); it != rendered_.end();) it = isVisible(it->first) ? std::next(it) : rendered_.erase(it);
    for (auto it = filtering_.begin(); it != filtering_.end();) {
        if (isVisible(it->first)) {
            ++it;
        } else {
            *it->second = true;
            it = filtering_.erase(it);
        }
    }
    syncAnimations(visible);
    pending_.clear();
    for (int page : wanted) pending_.push_back({page, model_.decodeSize(page, isVisible(page))});
    pump();
}

void Reader::syncAnimations(const std::vector<int> &visible) {
    const Picture *current = currentPicture();
    playback_.select(current ? current->animation : nullptr);
    const int index = model_.index();
    for (auto it = otherPlayers_.begin(); it != otherPlayers_.end();)
        it = (it->first == index || std::find(visible.begin(), visible.end(), it->first) == visible.end()) ? otherPlayers_.erase(it) : std::next(it);
    for (int page : visible) {
        if (page == index) continue;
        const auto found = visiblePictures_.find(page);
        if (found == visiblePictures_.end() || !found->second.animation) continue;
        auto &player = otherPlayers_[page];
        if (!player) {
            player = std::make_unique<Playback>();
            player->changed = [this] { Refresh(false); };
        }
        player->select(found->second.animation);
    }
}

void Reader::applyAutoplay(bool enabled) {
    std::vector<Playback *> players{&playback_};
    for (auto &entry : otherPlayers_) players.push_back(entry.second.get());
    for (Playback *player : players)
        if (player->count() > 1 && player->playing() != enabled) player->toggle();
}

void Reader::pump() {
    if (activeLoad_ || !album_) return;
    // Recheck the cache here: the view may have changed during the previous decode.
    while (!pending_.empty()) {
        const Request &next = pending_.front();
        if (!failures_.count(next.page)) {
            const Picture *picture = pictureFor(next.page);
            if (!picture) break;
            if (picture->decodedLimit < next.resolution.longestEdge(picture->width, picture->height)) break;
        }
        pending_.erase(pending_.begin());
    }
    if (pending_.empty()) return;
    const Request request = pending_.front();
    pending_.erase(pending_.begin());
    activeLoad_ = request.page;
    AlbumPtr album = album_;
    decodeQueue_.post([this, album, request] {
        std::optional<Picture> picture;
        wxString error;
        try {
            picture = album->load(request.page, request.resolution);
        } catch (const TViewError &e) {
            error = e.message;
        } catch (const std::exception &) {
            error = K("이미지를 표시할 수 없습니다.");
        }
        CallAfter([this, album, page = request.page, picture, error] {
            if (album_ != album) return;
            activeLoad_.reset();
            if (picture) {
                remember(page, *picture);
                const std::vector<int> visible = model_.visiblePages();
                if (std::find(visible.begin(), visible.end(), page) != visible.end()) visiblePictures_[page] = *picture;
                drawn_.erase(page);
                reduced_.erase(page);
                if (model_.setSize(page, picture->width, picture->height)) {
                    afterChange();
                    return;
                }
            } else {
                failures_[page] = error;
                model_.setFailed(page);
            }
            syncAnimations(model_.visiblePages());
            Refresh(false);
            if (onChange) onChange();
            pump();
        });
    });
}

void Reader::clearFilters() {
    for (auto &entry : filtering_) *entry.second = true;
    filtering_.clear();
    filterQueue_.clear();
    rendered_.clear();
    reduced_.clear();
}

void Reader::loadOriginalPicture(std::function<void(std::optional<Picture>, wxString)> completion) {
    const Picture *picture = currentPicture();
    if (!album_ || !picture) return;
    if (picture->decodedLimit >= DecodeSize::original().longestEdge(picture->width, picture->height)) {
        completion(*picture, {});
        return;
    }
    AlbumPtr source = album_->independentReader();
    const int page = model_.index();
    std::thread([source, page, completion] {
        std::optional<Picture> result;
        wxString error;
        try {
            result = source->load(page);
        } catch (const TViewError &e) {
            error = e.message;
        }
        wxTheApp->CallAfter([completion, result, error] { completion(result, error); });
    }).detach();
}

wxImage Reader::processedImage(const Picture &picture) const {
    const wxImage frame = playback_.image().IsOk() ? playback_.image() : picture.image;
    wxImage image = effects_.apply(frame);
    for (int i = 0; i < model_.turns(); ++i) image = image.Rotate90(true);
    if (effects_.mirror) image = image.Mirror(true);
    if (effects_.flip) image = image.Mirror(false);
    return image;
}

// ---- Drawing

wxImage Reader::displayImage(const wxImage &source, int page) {
    if (!effects_.requiresProcessing()) return source;
    const void *key = source.GetData();
    const auto found = rendered_.find(page);
    if (found != rendered_.end() && found->second.first == key) return found->second.second;
    if (capturing_) return effects_.apply(source);
    if (!filtering_.count(page)) {
        CancelToken cancel = makeToken();
        filtering_[page] = cancel;
        const ImageEffects options = effects_;
        filterQueue_.post([this, source, options, page, cancel, key] {
            if (*cancel) return;
            const wxImage result = options.apply(source);
            CallAfter([this, page, cancel, key, result] {
                const auto job = filtering_.find(page);
                if (job == filtering_.end() || job->second != cancel) return;
                filtering_.erase(job);
                rendered_[page] = {key, result};
                drawn_.erase(page);
                Refresh(false);
            });
        });
    }
    return found != rendered_.end() ? found->second.second : wxImage();
}

static wxGraphicsBitmap bitmapFor(wxGraphicsContext &gc, const wxImage &image) { return gc.CreateBitmapFromImage(image); }

void Reader::drawPages(wxGraphicsContext &gc, bool capturing) {
    std::vector<ReaderModel::Frame> list;
    if (model_.mode() == ViewMode::webtoon) {
        for (int page : model_.visiblePages()) list.push_back(model_.frames()[size_t(page)]);
    } else {
        list = model_.frames();
    }
    const Point origin = model_.origin(), offset = model_.freeOffset();
    const double top = capturing ? 0 : inset();
    const Rect view{0, top, double(GetClientSize().x), double(GetClientSize().y) - top};
    const int index = model_.index(), turns = model_.turns();
    for (const ReaderModel::Frame &frame : list) {
        const Rect rect = frame.rect.translated(offset.x - origin.x, offset.y - origin.y + top);
        if (!capturing && !rect.intersects(view)) continue;
        if (const Picture *picture = pictureFor(frame.page)) {
            wxImage source;
            if (frame.page == index) source = playback_.image();
            else if (const auto player = otherPlayers_.find(frame.page); player != otherPlayers_.end()) source = player->second->image();
            const bool still = !source.IsOk();
            if (still) source = picture->image;
            const wxImage displayed = displayImage(source, frame.page);
            if (!displayed.IsOk()) continue;
            gc.PushState();
            if (backgroundStyle_ == 1) {
                gc.SetBrush(*wxWHITE_BRUSH);
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.DrawRectangle(rect.x, rect.y, rect.width, rect.height);
            } else if (backgroundStyle_ == 2 && displayed.HasAlpha()) {
                // A checkerboard behind transparent pixels, fixed to the page. Only the cells in view
                // are drawn, in one path: a zoomed-in page would otherwise have many thousands.
                const Rect area = capturing ? rect : rect.intersected(view);
                const double cell = FromDIP(10);
                // Its own state for the clip: ResetClip() after PushState() fails on macOS.
                gc.PushState();
                gc.Clip(area.x, area.y, area.width, area.height);
                gc.SetPen(*wxTRANSPARENT_PEN);
                gc.SetBrush(wxBrush(wxColour(204, 204, 204)));
                gc.DrawRectangle(area.x, area.y, area.width, area.height);
                wxGraphicsPath dark = gc.CreatePath();
                const int firstRow = int((area.y - rect.y) / cell), firstColumn = int((area.x - rect.x) / cell);
                for (int row = firstRow; rect.y + row * cell < area.bottom(); ++row)
                    for (int column = firstColumn + (firstColumn + row) % 2; rect.x + column * cell < area.right(); column += 2)
                        dark.AddRectangle(rect.x + column * cell, rect.y + row * cell, cell, cell);
                gc.SetBrush(wxBrush(wxColour(153, 153, 153)));
                gc.FillPath(dark);
                gc.PopState();
            }
            gc.Translate(rect.x + rect.width / 2, rect.y + rect.height / 2);
            gc.Rotate(turns * M_PI / 2);
            gc.Scale(effects_.mirror ? -1 : 1, effects_.flip ? -1 : 1);
            const double w = turns % 2 == 0 ? rect.width : rect.height;
            const double h = turns % 2 == 0 ? rect.height : rect.width;
            const bool smooth = effects_.filter != ImageEffects::Filter::nearest;
            gc.SetInterpolationQuality(smooth ? wxINTERPOLATION_BEST : wxINTERPOLATION_NONE);
            // Strong reductions sample from an area-averaged copy instead of skipping pixels.
            const int targetW = std::max(1, int(std::lround(w * backing()))), targetH = std::max(1, int(std::lround(h * backing())));
            wxImage drawImage = displayed;
            auto &cache = (smooth && still && !capturing && targetW * 3 < displayed.GetWidth() * 2) ? reduced_ : drawn_;
            Drawn &entry = cache[frame.page];
            const void *key = displayed.GetData();
            const bool reduce = &cache == &reduced_;
            if (entry.key != key || (reduce && (entry.width != targetW || entry.height != targetH)) || entry.bitmap.IsNull()) {
                if (reduce) drawImage = Codec::resized(displayed, targetW, targetH);
                entry.key = key;
                entry.width = reduce ? targetW : displayed.GetWidth();
                entry.height = reduce ? targetH : displayed.GetHeight();
                entry.bitmap = bitmapFor(gc, drawImage);
            }
            gc.DrawBitmap(entry.bitmap, -w / 2, -h / 2, w, h);
            gc.PopState();
        } else if (const auto failure = failures_.find(frame.page); failure != failures_.end()) {
            wxFont font = GetFont();
            font.SetPixelSize(wxSize(0, FromDIP(13)));
            gc.SetFont(font, wxColour(192, 192, 192));
            const Rect box = rect.intersected(view);
            double tw, th;
            gc.GetTextExtent(failure->second, &tw, &th);
            gc.DrawText(failure->second, std::max(box.x + FromDIP(12), box.x + (box.width - tw) / 2), box.y + box.height / 2 - th / 2);
        }
    }
}

void Reader::onPaint(wxPaintEvent &) {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(background));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (!gc) return;
    gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
    drawPages(*gc, false);
    // Thin scroll indicators instead of scroll bars, which would change the view size.
    const auto canvas = model_.canvas();
    const double vw = model_.viewWidth(), vh = model_.viewHeight(), top = inset();
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(wxColour(255, 255, 255, 70)));
    if (canvas.second > vh + 1) {
        const double length = std::max(24.0, vh * vh / canvas.second);
        const double y = top + model_.origin().y / (canvas.second - vh) * (vh - length);
        gc->DrawRoundedRectangle(vw - FromDIP(6), y, FromDIP(4), length, FromDIP(2));
    }
    if (canvas.first > vw + 1) {
        const double length = std::max(24.0, vw * vw / canvas.first);
        const double x = model_.origin().x / (canvas.first - vw) * (vw - length);
        gc->DrawRoundedRectangle(x, top + vh - FromDIP(6), length, FromDIP(4), FromDIP(2));
    }
    Overlay::State state = overlayState ? overlayState() : Overlay::State();
    state.busy = busy_;
    overlay_.paint(*gc, state);
}

wxImage Reader::viewImage() {
    if (!currentPicture()) return {};
    Rect area;
    bool any = false;
    std::vector<ReaderModel::Frame> list;
    if (model_.mode() == ViewMode::webtoon) {
        for (int page : model_.visiblePages()) list.push_back(model_.frames()[size_t(page)]);
    } else {
        list = model_.frames();
    }
    for (const auto &f : list) {
        area = any ? area.united(f.rect) : f.rect;
        any = true;
    }
    const Point origin = model_.origin(), offset = model_.freeOffset();
    const Rect visible = area.translated(offset.x, offset.y).intersected({origin.x, origin.y, model_.viewWidth(), model_.viewHeight()});
    if (visible.width < 1 || visible.height < 1) return {};
    const double scale = backing();
    wxImage image(int(std::ceil(visible.width * scale)), int(std::ceil(visible.height * scale)));
    image.SetRGB(wxRect(0, 0, image.GetWidth(), image.GetHeight()), background.Red(), background.Green(), background.Blue());
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(image));
    if (!gc) return {};
    gc->Scale(scale, scale);
    gc->Translate(-(visible.x - origin.x), -(visible.y - origin.y));
    capturing_ = true;
    drawPages(*gc, true);
    capturing_ = false;
    gc.reset(); // writes the drawing back into `image`
    return image;
}

// ---- Input

void Reader::onSize(wxSizeEvent &event) {
    relayoutOverlay();
    event.Skip();
}

void Reader::onMouse(wxMouseEvent &event) {
    const wxPoint point = event.GetPosition();
    if (event.Leaving()) {
        overlay_.mouseLeft();
        return;
    }
    if (event.LeftDClick()) {
        if (!overlay_.covers(point) && onDoubleClick) onDoubleClick();
        return;
    }
    if (event.LeftDown()) {
        SetFocus();
        if (overlay_.mouseDown(point)) {
            overlayDrag_ = true;
            if (!HasCapture()) CaptureMouse();
            return;
        }
        pressPoint_ = lastDrag_ = point;
        dragging_ = true;
        fileDragStarted_ = false;
        if (!HasCapture()) CaptureMouse();
        return;
    }
    if (event.LeftUp()) {
        if (HasCapture()) ReleaseMouse();
        if (overlayDrag_) {
            overlayDrag_ = false;
            if (!movingWindow_) overlay_.mouseUp(point);
        }
        dragging_ = movingWindow_ = false;
        return;
    }
    if (!event.Dragging() || !event.LeftIsDown()) {
        const bool over = overlay_.mouseMove(point, false);
        const wxString tip = over ? overlay_.tooltip(point) : wxString();
        if (GetToolTipText() != tip) SetToolTip(tip.empty() ? wxString() : tip);
        return;
    }
    if (movingWindow_) {
        wxGetTopLevelParent(this)->Move(windowStart_ + (wxGetMousePosition() - moveStart_));
        return;
    }
    if (overlayDrag_) {
        overlay_.mouseMove(point, true);
        return;
    }
    if (!dragging_) return;
    const wxPoint delta = point - lastDrag_;
    lastDrag_ = point;
#ifdef __WXOSX__
    const bool fileDrag = event.RawControlDown() && !event.ShiftDown();
#else
    const bool fileDrag = event.ControlDown() && !event.ShiftDown();
#endif
    if (fileDrag) {
        // Ctrl+drag hands the original file to another app.
        const wxPoint moved = point - pressPoint_;
        if (fileDragStarted_ || std::abs(moved.x) + std::abs(moved.y) < FromDIP(5)) return;
        fileDragStarted_ = true;
        const wxString file = dragFile ? dragFile() : wxString();
        if (file.empty()) return;
        if (HasCapture()) ReleaseMouse();
        dragging_ = false;
        wxFileDataObject data;
        data.AddFile(file);
        wxDropSource source(data, this);
        source.DoDragDrop(wxDrag_CopyOnly);
        return;
    }
    change([&](ReaderModel &m) {
        if (event.AltDown()) m.offsetImage(delta.x, delta.y);
        else m.pan(-delta.x, -delta.y);
    });
}

// A mostly horizontal swipe turns one page when the image does not scroll sideways.
// Content moving left shows the next page; manga reads the other way.
bool Reader::swipePage(double dx, double dy, bool precise) {
    if (!(std::abs(dx) > std::abs(dy)) || model_.canvas().first > model_.viewWidth() + 1) return false;
    const auto now = std::chrono::steady_clock::now();
    if (now - lastSwipe_ > std::chrono::milliseconds(300)) swipeSum_ = 0;
    lastSwipe_ = now;
    swipeSum_ += dx;
    if (std::abs(swipeSum_) < (precise ? 40 : 1)) return true;
    const bool forward = swipeSum_ < 0;
    // A trackpad gesture turns once until it pauses; each notch of a tilting wheel turns again.
    swipeSum_ = precise ? -1e9 * (forward ? 1 : -1) : 0;
    const int direction = (forward ? 1 : -1) * (model_.mode() == ViewMode::manga ? -1 : 1);
    change([&](ReaderModel &m) {
        if (m.mode() == ViewMode::webtoon) m.step(direction, true);
        else m.step(direction);
    });
    return true;
}

void Reader::onWheel(wxMouseEvent &event) {
    const wxPoint point = event.GetPosition();
    const int delta = std::max(1, event.GetWheelDelta());
    // Trackpads report fine-grained deltas (macOS reports a delta of 1).
    const bool precise = delta == 1 || std::abs(event.GetWheelRotation()) % delta != 0;
    const double lines = double(event.GetWheelRotation()) / delta;
    const double pixels = precise && delta == 1 ? event.GetWheelRotation() : lines * std::max(1, event.GetLinesPerAction()) * FromDIP(20);
    const bool horizontal = event.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL;
    if (overlay_.wheel(point, horizontal ? 0 : lines)) return;
#ifdef __WXOSX__
    const bool zoomKey = event.RawControlDown() || event.ShiftDown() || event.CmdDown();
#else
    const bool zoomKey = event.ControlDown() || event.ShiftDown() || event.MetaDown();
#endif
    if (zoomKey) {
        // Some systems turn Shift+wheel into a horizontal scroll.
        if (lines != 0) change([&](ReaderModel &m) { m.zoomBy(lines > 0 ? 1 : -1, event.ShiftDown(), Point{double(point.x), double(point.y - inset())}); });
        return;
    }
    // wxWidgets reports a positive horizontal rotation for scrolling right (content moving left).
    if (horizontal && swipePage(-pixels, 0, precise)) return;
    const auto canvas = model_.canvas();
    if (model_.mode() == ViewMode::webtoon || canvas.second > model_.viewHeight() + 1 || canvas.first > model_.viewWidth() + 1) {
        change([&](ReaderModel &m) {
            if (horizontal) m.pan(pixels, 0);
            else m.pan(0, -pixels);
        });
        return;
    }
    if (horizontal) return;
    const auto now = std::chrono::steady_clock::now();
    if (now - lastWheel_ > std::chrono::milliseconds(300)) wheelSum_ = 0;
    lastWheel_ = now;
    wheelSum_ += precise ? pixels : lines;
    if (std::abs(wheelSum_) >= (precise ? 35 : 1)) {
        const int direction = wheelSum_ < 0 ? 1 : -1;
        wheelSum_ = 0;
        change([&](ReaderModel &m) { m.step(direction); });
    }
}

void Reader::onZoomGesture(wxZoomGestureEvent &event) {
    if (event.IsGestureStart()) gestureStartZoom_ = model_.zoom();
    const wxPoint point = event.GetPosition();
    change([&](ReaderModel &m) { m.setZoom(gestureStartZoom_ * event.GetZoomFactor(), Point{double(point.x), double(point.y - inset())}); });
}
