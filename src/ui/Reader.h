#pragma once

#include "Overlay.h"
#include "Playback.h"
#include "ReaderModel.h"
#include "core/Album.h"
#include "core/Effects.h"
#include "core/TaskQueue.h"

#include <wx/graphics.h>
#include <wx/timer.h>
#include <wx/window.h>
#include <chrono>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>

// The page canvas: draws the pages ReaderModel lays out plus the Overlay controls, decodes what is
// visible (and what comes next) on a background thread at screen resolution, and handles the mouse.
class Reader : public wxWindow {
public:
    explicit Reader(wxWindow *parent);
    ~Reader() override;

    ReaderModel &model() { return model_; }
    const ReaderModel &model() const { return model_; }
    Overlay &overlay() { return overlay_; }
    Playback &playback() { return playback_; }

    // Runs `change` on the model, then decodes what became visible and repaints.
    void change(const std::function<void(ReaderModel &)> &change);

    std::function<void()> onChange;
    std::function<void()> onDoubleClick;
    std::function<void()> onFrameChange;
    std::function<void(const wxPoint &)> contextMenu;
    std::function<void(const std::vector<wxString> &)> onDrop;
    std::function<wxString()> dragFile;
    std::function<Overlay::State()> overlayState; // filled in by the window for the overlay

    const AlbumPtr &album() const { return album_; }
    // With `preserving`, pages unchanged in `next` keep their decoded pictures and sizes, and the
    // view keeps its zoom and position when the same file stays selected.
    void setAlbum(const AlbumPtr &next, bool preserving = false);
    const ImageEffects &effects() const { return effects_; }
    void setEffects(const ImageEffects &effects);
    // Behind transparent pixels: 0 the view's dark background, 1 white, 2 a gray checkerboard.
    // A view starts with the checkerboard unless the preference turns it off.
    static bool checkerboardPreferred();
    int backgroundStyle() const { return backgroundStyle_; }
    void setBackgroundStyle(int style);
    void setBusy(bool busy);
    bool busy() const { return busy_; }
    const Picture *currentPicture() const;
    const std::map<int, wxString> &failures() const { return failures_; }
    // The current page at full resolution: the decoded picture if it already is, else a decode.
    void loadOriginalPicture(std::function<void(std::optional<Picture>, wxString)> completion);
    // The current frame with effects, rotation and flips applied.
    wxImage processedImage(const Picture &picture) const;
    // The visible pages as drawn, cropped to the view.
    wxImage viewImage();
    // Applies the autoplay preference to every visible animation.
    void applyAutoplay(bool enabled);
    void relayoutOverlay();
    // For tests: whether decoding and header reading are idle.
    bool isIdle() const;

private:
    struct Drawn {
        const void *key = nullptr;
        int width = 0, height = 0;
        wxGraphicsBitmap bitmap;
    };
    struct Request {
        int page;
        DecodeSize resolution;
    };

    void afterChange();
    void readHeaders();
    void requestVisible();
    void syncAnimations(const std::vector<int> &visible);
    void pump();
    void clearFilters();
    const Picture *pictureFor(int page) const;
    void remember(int page, const Picture &picture);
    wxImage displayImage(const wxImage &source, int page);
    void drawPages(wxGraphicsContext &gc, bool capturing);
    double backing() const;
    int inset() const { return overlay_.topInset(); }
    bool swipePage(double dx, double dy, bool precise);

    void onPaint(wxPaintEvent &);
    void onSize(wxSizeEvent &);
    void onMouse(wxMouseEvent &);
    void onWheel(wxMouseEvent &);
    void onZoomGesture(wxZoomGestureEvent &);

    ReaderModel model_;
    Overlay overlay_;
    Playback playback_;
    std::map<int, std::unique_ptr<Playback>> otherPlayers_;
    ImageEffects effects_;
    int backgroundStyle_ = 0;
    AlbumPtr album_;

    // Decoded pictures: the visible ones, and a 160 MB cache of recent ones.
    std::map<int, Picture> visiblePictures_;
    std::list<std::pair<int, Picture>> cache_;
    size_t cacheCost_ = 0;
    std::map<int, wxString> failures_;
    std::optional<int> activeLoad_;
    std::vector<Request> pending_;

    std::map<int, std::pair<const void *, wxImage>> rendered_; // effects results by source image
    std::map<int, CancelToken> filtering_;
    std::map<int, Drawn> drawn_;   // bitmaps for the renderer, by page
    std::map<int, Drawn> reduced_; // smooth downscales for strong zoom-out
    bool capturing_ = false;
    bool busy_ = false;
    wxTimer spinner_;

    // Mouse state.
    bool dragging_ = false, overlayDrag_ = false, fileDragStarted_ = false, movingWindow_ = false;
    wxPoint moveStart_, windowStart_;
    wxPoint pressPoint_, lastDrag_;
    double wheelSum_ = 0, swipeSum_ = 0;
    std::chrono::steady_clock::time_point lastWheel_, lastSwipe_;
    double gestureStartZoom_ = 1;

    // Background work; declared last so it stops before the state its jobs post back to.
    CancelToken headerCancel_;
    TaskQueue filterQueue_{1};
    TaskQueue headerQueue_{1};
    TaskQueue decodeQueue_{1};
};
