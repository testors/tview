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
#include <climits>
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
    overlay_.toggleLayer = [this](int layer, bool alt) { toggleLayer(layer, alt); };
    overlay_.setLayerVisible = [this](int layer, bool visible) { setLayerVisible(layer, visible); };
    overlay_.toggleLayerGroup = [this](int layer) { toggleLayerGroup(layer); };
    overlay_.resetLayers = [this] { resetLayers(); };
    overlay_.toggleLayerSync = [this] { toggleLayerSync(); };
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
    if (layerCancel_) *layerCancel_ = true;
    for (auto &entry : filtering_) *entry.second = true;
    decodeQueue_.shutdown();
    headerQueue_.shutdown();
    filterQueue_.shutdown();
    layerQueue_.shutdown();
}

double Reader::backing() const { return GetContentScaleFactor(); }

bool Reader::isIdle() const {
    return !activeLoad_ && pending_.empty() && !layerState_.loading && !layerState_.composing && headerQueue_.idle() &&
           decodeQueue_.idle() && layerQueue_.idle();
}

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
    if (!samePage) {
        playback_.select(nullptr);
        clearLayerState();
    } else if (layerState_.doc && next && next->start < int(next->pages.size()) && layerState_.identity == next->pages[size_t(next->start)]) {
        layerState_.album = next;
        layerState_.page = next->start;
    } else {
        clearLayerState();
    }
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
    syncLayers();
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
            syncLayers();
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
    if (model_.mode() != ViewMode::webtoon && layersModified() && layerState_.doc) {
        const auto doc = layerState_.doc;
        const int fullLimit = DecodeSize::original().longestEdge(doc->info.width, doc->info.height);
        if (layerState_.compositedImage.IsOk() && layerState_.compositedLimit >= fullLimit) {
            Picture result = *picture;
            result.image = layerState_.compositedImage;
            result.decodedLimit = layerState_.compositedLimit;
            completion(result, {});
            return;
        }
        AlbumPtr source = album_->independentReader();
        const int page = model_.index();
        const std::vector<bool> visible = layerState_.visible;
        Picture base = *picture;
        std::thread([source, page, doc, visible, fullLimit, base, completion] {
            std::optional<Picture> result;
            wxString error;
            try {
                const Bytes bytes = source->originalData(page);
                const Psd::Composite comp = Psd::compose(bytes, *doc, visible, fullLimit);
                if (comp.image.IsOk()) {
                    Picture pic = base;
                    pic.image = comp.image;
                    pic.decodedLimit = fullLimit;
                    result = std::move(pic);
                } else {
                    error = K("PSD 레이어를 합성할 수 없습니다.");
                }
            } catch (const TViewError &e) {
                error = e.message;
            }
            wxTheApp->CallAfter([completion, result, error] { completion(result, error); });
        }).detach();
        return;
    }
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

// ---- PSD layers

bool Reader::hasLayers() const {
    if (!album_ || model_.mode() == ViewMode::webtoon) return false;
    if (layerState_.album == album_ && layerState_.page == model_.index() && layerState_.doc && !layerState_.doc->layers.empty()) return true;
    const Picture *picture = currentPicture();
    return picture && picture->hasLayers;
}

bool Reader::layersModified() const {
    return layerState_.doc && !layerState_.visible.empty() && layerState_.visible != layerState_.doc->defaultVisibility();
}

void Reader::clearLayerState() {
    if (layerCancel_) *layerCancel_ = true;
    layerCancel_.reset();
    layerQueue_.clear();
    const int oldPage = layerState_.page;
    const bool hadComposite = layerState_.compositedImage.IsOk();
    layerState_ = LayerState{};
    if (hadComposite && oldPage >= 0) {
        drawn_.erase(oldPage);
        reduced_.erase(oldPage);
        rendered_.erase(oldPage);
    }
}

void Reader::syncLayers() {
    if (!album_ || model_.mode() == ViewMode::webtoon || model_.index() >= int(album_->pages.size())) {
        if (layerState_.doc || layerState_.loading || layerState_.composing) clearLayerState();
        return;
    }
    const int page = model_.index();
    const Page &identity = album_->pages[size_t(page)];
    if (layerState_.album != album_ || layerState_.page != page || layerState_.identity != identity) {
        clearLayerState();
    }
    if (!hasLayers()) return;
    if (!layerState_.doc && !layerState_.loading) {
        if (overlay_.showLayers || (layerSync_ && !syncOverrides_.empty())) ensureLayersLoaded();
        return;
    }
    if (layerState_.doc && layersModified() && !layerState_.composing) {
        const int wanted = model_.decodeSize(page, true).longestEdge(layerState_.doc->info.width, layerState_.doc->info.height);
        if (!layerState_.compositedImage.IsOk() || wanted > layerState_.compositedLimit) requestComposite();
    }
}

void Reader::ensureLayersLoaded() {
    if (!album_ || model_.mode() == ViewMode::webtoon || model_.index() >= int(album_->pages.size())) return;
    const int page = model_.index();
    const Page &identity = album_->pages[size_t(page)];
    if (layerState_.album == album_ && layerState_.page == page && layerState_.identity == identity && (layerState_.doc || layerState_.loading))
        return;
    if (!hasLayers()) return;
    clearLayerState();
    layerState_.album = album_;
    layerState_.page = page;
    layerState_.identity = identity;
    layerState_.loading = true;
    CancelToken cancel = makeToken();
    layerCancel_ = cancel;
    AlbumPtr origin = album_;
    AlbumPtr reader = album_->independentReader();
    layerQueue_.post([this, origin, reader, page, identity, cancel] {
        if (*cancel) return;
        std::shared_ptr<const Psd::Document> doc;
        try {
            const Bytes bytes = reader->originalData(page);
            if (*cancel) return;
            if (auto parsed = Psd::parse(bytes); parsed && !parsed->layers.empty())
                doc = std::make_shared<Psd::Document>(std::move(*parsed));
        } catch (const TViewError &) {
        }
        CallAfter([this, origin, page, identity, cancel, doc] {
            if (layerCancel_ != cancel || album_ != origin || model_.index() != page || model_.mode() == ViewMode::webtoon ||
                page >= int(album_->pages.size()) || album_->pages[size_t(page)] != identity)
                return;
            layerState_.loading = false;
            if (!doc) {
                Refresh(false);
                return;
            }
            layerState_.doc = doc;
            layerState_.cache = std::make_shared<Psd::LayerCache>();
            layerState_.visible = doc->defaultVisibility();
            layerState_.groupOpen.resize(doc->layers.size(), true);
            for (size_t i = 0; i < doc->layers.size(); ++i) layerState_.groupOpen[i] = doc->layers[i].initiallyOpen;
            overlay_.resetLayerScroll();

            if (layerSync_ && !syncOverrides_.empty()) {
                const auto keys = doc->pathKeys();
                for (size_t i = 0; i < keys.size(); ++i) {
                    const auto it = syncOverrides_.find(keys[i]);
                    if (it != syncOverrides_.end()) layerState_.visible[i] = it->second;
                }
            }
            const int pendingStep = layerState_.pendingSoloStep;
            layerState_.pendingSoloStep = 0;
            if (pendingStep != 0) {
                stepSoloLayer(pendingStep);
                return;
            }
            if (layersModified()) requestComposite();
            else {
                Refresh(false);
                if (onChange) onChange();
            }
        });
    });
}

void Reader::requestComposite() {
    if (!album_ || !layerState_.doc || model_.mode() == ViewMode::webtoon) return;
    const int page = model_.index();
    if (!layersModified()) {
        if (layerCancel_) *layerCancel_ = true;
        layerCancel_.reset();
        layerState_.compositedImage = wxImage();
        layerState_.compositedLimit = 0;
        layerState_.ignored.clear();
        layerState_.composing = false;
        drawn_.erase(page);
        reduced_.erase(page);
        rendered_.erase(page);
        Refresh(false);
        if (onChange) onChange();
        return;
    }
    if (layerCancel_) *layerCancel_ = true;
    CancelToken cancel = makeToken();
    layerCancel_ = cancel;
    const auto doc = layerState_.doc;
    const auto cache = layerState_.cache;
    const std::vector<bool> visible = layerState_.visible;
    const int wanted = model_.decodeSize(page, true).longestEdge(doc->info.width, doc->info.height);
    layerState_.composing = true;
    AlbumPtr origin = album_;
    AlbumPtr reader = album_->independentReader();
    layerQueue_.post([this, origin, reader, page, doc, cache, visible, wanted, cancel] {
        if (*cancel) return;
        Bytes bytes;
        if (!cache || !cache->hasAllNeeded(*doc, visible, wanted)) {
            try {
                bytes = reader->originalData(page);
            } catch (const TViewError &) {
                CallAfter([this, cancel] {
                    if (layerCancel_ == cancel) {
                        layerState_.composing = false;
                        Refresh(false);
                    }
                });
                return;
            }
        }
        if (*cancel) return;
        Psd::Composite comp = Psd::compose(bytes, *doc, visible, wanted, cache.get(), cancel);
        if (comp.cancelled || *cancel) return;
        CallAfter([this, origin, page, wanted, cancel, comp = std::move(comp)] {
            if (layerCancel_ != cancel || album_ != origin || model_.index() != page || model_.mode() == ViewMode::webtoon) return;
            layerState_.composing = false;
            if (comp.image.IsOk()) {
                layerState_.compositedImage = comp.image;
                layerState_.compositedLimit = wanted;
                layerState_.ignored = comp.ignored;
                drawn_.erase(page);
                reduced_.erase(page);
                rendered_.erase(page);
            }
            Refresh(false);
            if (onChange) onChange();
        });
    });
    Refresh(false);
}

void Reader::applySoloTarget(int target) {
    if (!layerState_.doc || target < 0 || size_t(target) >= layerState_.doc->layers.size()) return;
    const auto &layers = layerState_.doc->layers;
    std::fill(layerState_.visible.begin(), layerState_.visible.end(), false);
    auto enableChain = [&](int idx) {
        for (int p = idx; p >= 0 && size_t(p) < layers.size(); p = layers[size_t(p)].parent) layerState_.visible[size_t(p)] = true;
    };
    enableChain(target);
    // If soloing a clipped layer, keep its clipping base visible so the clipped layer is not masked to zero.
    if (layers[size_t(target)].clipped) {
        const int parent = layers[size_t(target)].parent;
        for (int b = target + 1; b < int(layers.size()); ++b) {
            if (layers[size_t(b)].parent != parent) continue;
            if (!layers[size_t(b)].clipped) {
                enableChain(b);
                break;
            }
        }
    }
    // If soloing a group, enable its descendants (preferring ones that were on before soloing).
    if (layers[size_t(target)].kind == Psd::Layer::Kind::group) {
        auto isDescendant = [&](int idx) {
            for (int p = layers[size_t(idx)].parent; p >= 0; p = layers[size_t(p)].parent)
                if (p == target) return true;
            return false;
        };
        bool anyRestored = false;
        if (layerState_.preSolo && layerState_.preSolo->size() == layers.size()) {
            for (size_t i = size_t(target) + 1; i < layers.size(); ++i)
                if (isDescendant(int(i)) && (*layerState_.preSolo)[i]) {
                    layerState_.visible[i] = true;
                    anyRestored = true;
                }
        }
        if (!anyRestored) {
            for (size_t i = size_t(target) + 1; i < layers.size(); ++i)
                if (isDescendant(int(i))) layerState_.visible[i] = true;
        }
    }
}

void Reader::toggleLayer(int index, bool solo) {
    if (!layerState_.doc || index < 0 || size_t(index) >= layerState_.doc->layers.size()) return;
    if (!solo) {
        setLayerVisible(index, !layerState_.visible[size_t(index)]);
        return;
    }
    if (layerState_.preSolo && layerState_.soloLayer == index && !layerState_.soloFromStep) {
        layerState_.visible = *layerState_.preSolo;
        layerState_.preSolo.reset();
        layerState_.soloLayer = -1;
    } else {
        if (!layerState_.preSolo) layerState_.preSolo = layerState_.visible;
        layerState_.soloLayer = index;
        layerState_.soloFromStep = false;
        applySoloTarget(index);
    }
    if (layerSync_) {
        const auto keys = layerState_.doc->pathKeys();
        const auto def = layerState_.doc->defaultVisibility();
        syncOverrides_.clear();
        for (size_t i = 0; i < keys.size(); ++i)
            if (layerState_.visible[i] != def[i]) syncOverrides_[keys[i]] = layerState_.visible[i];
    }
    requestComposite();
}

void Reader::setLayerVisible(int index, bool visible) {
    if (!layerState_.doc || index < 0 || size_t(index) >= layerState_.doc->layers.size()) return;
    if (layerState_.visible[size_t(index)] == visible) return;
    layerState_.preSolo.reset();
    layerState_.soloLayer = -1;
    layerState_.soloFromStep = false;
    layerState_.visible[size_t(index)] = visible;
    if (layerSync_) {
        const auto keys = layerState_.doc->pathKeys();
        syncOverrides_[keys[size_t(index)]] = visible;
    }
    requestComposite();
}

void Reader::toggleLayerGroup(int index) {
    if (!layerState_.doc || index < 0 || size_t(index) >= layerState_.groupOpen.size()) return;
    layerState_.groupOpen[size_t(index)] = !layerState_.groupOpen[size_t(index)];
    Refresh(false);
}

void Reader::stepSoloLayer(int direction) {
    if (!hasLayers()) return;
    if (!layerState_.doc) {
        layerState_.pendingSoloStep = direction;
        ensureLayersLoaded();
        return;
    }
    const auto &layers = layerState_.doc->layers;
    std::vector<int> steppable;
    for (size_t i = 0; i < layers.size(); ++i) {
        const auto &l = layers[i];
        if (l.kind == Psd::Layer::Kind::pixel || (l.kind == Psd::Layer::Kind::fill && l.solidFill)) steppable.push_back(int(i));
    }
    if (steppable.empty()) {
        for (size_t i = 0; i < layers.size(); ++i) steppable.push_back(int(i));
    }
    if (steppable.empty()) return;

    int pos = -1;
    if (layerState_.soloFromStep && layerState_.soloLayer >= 0) {
        const auto it = std::find(steppable.begin(), steppable.end(), layerState_.soloLayer);
        if (it != steppable.end()) pos = int(it - steppable.begin());
    }
    int nextPos = 0;
    if (direction == INT_MAX) {
        nextPos = int(steppable.size()) - 1;
    } else if (direction > 0) {
        nextPos = std::min(int(steppable.size()) - 1, pos + 1);
    } else {
        if (pos <= 0) {
            resetLayers();
            return;
        }
        nextPos = pos - 1;
    }
    layerState_.preSolo.reset();
    layerState_.soloLayer = steppable[size_t(nextPos)];
    layerState_.soloFromStep = true;
    applySoloTarget(layerState_.soloLayer);
    requestComposite();
}

void Reader::resetLayers() {
    if (layerSync_) syncOverrides_.clear();
    if (!layerState_.doc) return;
    layerState_.visible = layerState_.doc->defaultVisibility();
    layerState_.preSolo.reset();
    layerState_.soloLayer = -1;
    layerState_.soloFromStep = false;
    requestComposite();
}

void Reader::toggleLayerSync() {
    layerSync_ = !layerSync_;
    syncOverrides_.clear();
    if (layerSync_ && layerState_.doc && layersModified()) {
        const auto keys = layerState_.doc->pathKeys();
        const auto def = layerState_.doc->defaultVisibility();
        for (size_t i = 0; i < keys.size(); ++i)
            if (layerState_.visible[i] != def[i]) syncOverrides_[keys[i]] = layerState_.visible[i];
    }
    Refresh(false);
    if (onChange) onChange();
}

void Reader::fillLayerOverlayState(Overlay::State &state) const {
    state.hasLayers = hasLayers();
    state.layerSync = layerSync_;
    if (!state.hasLayers || !layerState_.doc) return;

    const auto &doc = *layerState_.doc;
    const auto &layers = doc.layers;
    const auto eff = doc.effectiveVisibility(layerState_.visible);
    state.layersTotal = int(layers.size());
    state.layersVisible = int(std::count(eff.begin(), eff.end(), true));
    state.layersModified = layersModified();
    state.layersComposing = layerState_.composing;
    state.layersApproximate = state.layersModified && !layerState_.ignored.empty();
    wxString approxTip;
    for (const wxString &item : layerState_.ignored) approxTip += (approxTip.empty() ? wxString() : wxString(", ")) + item;
    state.layersApproxTip = approxTip;

    state.layerRows.clear();
    state.layerRows.reserve(layers.size());
    for (size_t i = 0; i < layers.size(); ++i) {
        // Hide rows inside collapsed ancestor groups.
        bool hiddenByFold = false;
        for (int p = layers[i].parent; p >= 0 && size_t(p) < layerState_.groupOpen.size(); p = layers[size_t(p)].parent) {
            if (!layerState_.groupOpen[size_t(p)]) {
                hiddenByFold = true;
                break;
            }
        }
        if (hiddenByFold) continue;

        const Psd::Layer &l = layers[i];
        Overlay::LayerRow row;
        row.index = int(i);
        row.depth = l.depth;
        row.name = l.name;
        row.isGroup = l.kind == Psd::Layer::Kind::group;
        row.open = i < layerState_.groupOpen.size() ? layerState_.groupOpen[i] : true;
        row.visible = i < layerState_.visible.size() ? layerState_.visible[i] : !l.hidden;
        row.effectiveVisible = eff[i];
        row.clipped = l.clipped;
        row.effects = l.effects;
        row.unsupported = l.hasUnsupported(doc.info.mode, doc.info.depth);
        row.isAdjustment = l.kind == Psd::Layer::Kind::adjustment;

        const bool nonDefaultBlend = row.isGroup ? (l.blend != Psd::Blend::passThrough) : (l.blend != Psd::Blend::normal);
        wxString meta;
        if (nonDefaultBlend) meta = Psd::blendModeName(l.blend);
        if (l.opacity < 255 || l.fill < 255) {
            const int pct = int(std::lround((l.opacity / 255.0) * (l.fill / 255.0) * 100.0));
            meta += (meta.empty() ? wxString() : wxString(" ")) + wxString::Format("%d%%", pct);
        }
        row.meta = meta;

        wxString tip = l.name.empty() ? K("(이름 없음)") : l.name;
        if (!meta.empty()) tip += wxString::FromUTF8("  ·  ") + meta;
        if (l.mask && !l.mask->disabled) tip += wxString::FromUTF8("  ·  ") + K("마스크");
        const wxString reason = l.unsupportedReason(doc.info.mode, doc.info.depth);
        if (!reason.empty()) tip += "\n" + K("재현 제외: ") + reason;
        row.tip = tip;
        state.layerRows.push_back(std::move(row));
    }
}

wxString Reader::layerInfoLine() const {
    if (!hasLayers() || !layerState_.doc) return {};
    const auto &layers = layerState_.doc->layers;
    const auto eff = layerState_.doc->effectiveVisibility(layerState_.visible);
    const int vis = int(std::count(eff.begin(), eff.end(), true));
    if (!layersModified()) return wxString::Format("Layers  %d", int(layers.size()));
    wxString line = wxString::Format(K("Layers  %d / %d (수정됨%s)"), vis, int(layers.size()),
                                     !layerState_.ignored.empty() ? K(" · 근사치") : wxString());
    if (layerState_.soloLayer >= 0 && size_t(layerState_.soloLayer) < layers.size())
        line += "\n" + K("Layer  ") + layers[size_t(layerState_.soloLayer)].name;
    return line;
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
            bool animated = false;
            if (frame.page == index && model_.mode() != ViewMode::webtoon && layersModified() && layerState_.compositedImage.IsOk()) {
                source = layerState_.compositedImage;
            } else {
                if (frame.page == index) source = playback_.image();
                else if (const auto player = otherPlayers_.find(frame.page); player != otherPlayers_.end()) source = player->second->image();
                animated = source.IsOk();
            }
            const bool still = !animated;
            if (!source.IsOk()) source = picture->image;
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
        if (overlay_.mouseDown(point, event.AltDown())) {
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
