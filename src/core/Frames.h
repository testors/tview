#pragma once

#include "Bytes.h"

#include <wx/image.h>
#include <memory>
#include <mutex>
#include <vector>

// The frames of an animated GIF, WebP or PNG, composited (dispose and blend applied).
// Frames decode in order; going back restarts from the first. Thread-safe.
class FrameSequence {
public:
    // Nothing when the bytes are not an animation with more than one frame. `bytes` should own
    // its data (Bytes::detached) because the sequence keeps it for as long as it plays.
    static std::shared_ptr<FrameSequence> create(const Bytes &bytes, int longestEdge);
    virtual ~FrameSequence() = default;

    int count() const { return count_; }
    // Times the animation plays; 0 plays forever. Files without a loop count play once.
    int loops() const { return loops_; }
    // Seconds to show a frame. Delays under 0.011 s become 0.1 s, like browsers and the macOS app.
    double delay(int index) const;
    // The frame scaled to the longest edge given at creation; a null image on failure.
    wxImage frame(int index);
    // The frame at full size, for batch processing.
    wxImage fullFrame(int index);

protected:
    FrameSequence() = default;
    virtual wxImage decodeFrame(int index) = 0; // called with the lock held, in any order
    int count_ = 0;
    int loops_ = 1;
    int longestEdge_ = 0;
    std::vector<double> delays_; // seconds as stored
    std::mutex lock_;
};
