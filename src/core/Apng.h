#pragma once

#include "Bytes.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// Animated PNG frames, composited with each frame's dispose and blend operations on a straight RGBA canvas.
class ApngDecoder {
public:
    // Nothing when the PNG has no animation control chunk or no frames.
    static std::unique_ptr<ApngDecoder> open(const Bytes &bytes);
    // Frames declared by the animation control chunk; 0 for a still PNG.
    static int declaredFrames(const Bytes &bytes);

    int count() const { return int(frames_.size()); }
    int plays() const { return plays_; }
    double delay(int index) const;
    int width() const { return width_; }
    int height() const { return height_; }
    // The canvas after compositing frame `index` (width × height × 4 bytes); restarts when going back.
    // Null when the frame cannot be decoded.
    const uint8_t *frame(int index);

private:
    struct Frame {
        int x = 0, y = 0, width = 0, height = 0;
        double delay = 0.1;
        int dispose = 0;
        int blend = 0;
        std::vector<std::pair<size_t, size_t>> data; // payload ranges of IDAT or fdAT (without sequence numbers)
    };
    Bytes bytes_;
    std::vector<uint8_t> ihdr_;
    std::vector<uint8_t> preamble_; // PLTE, tRNS and color chunks copied into every frame
    std::vector<Frame> frames_;
    int width_ = 0, height_ = 0;
    int plays_ = 0;

    std::vector<uint8_t> canvas_, backup_;
    int next_ = 0;
    int previous_ = -1;

    bool decodeFrame(const Frame &frame, std::vector<uint8_t> &rgba) const;
};
