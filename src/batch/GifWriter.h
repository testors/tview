#pragma once

#include <wx/image.h>
#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

// Writes GIF89a frames as they come. Each frame gets its own palette (exact when it has few enough
// colors, otherwise from ExoQuant), alpha 0 becomes the transparent index, and every frame of an
// animation replaces the whole previous one.
class GifWriter {
public:
    // `loops` is the NETSCAPE2.0 loop count (0 repeats forever); nothing omits it.
    GifWriter(bool animated, std::optional<int> loops);
    // `delay` in seconds; used by animations. Throws TViewError or CancelledError.
    void add(const wxImage &image, double delay, const std::atomic<bool> *cancel = nullptr);
    // The finished file: the trailer and the screen size that holds every frame. Throws TViewError.
    std::vector<uint8_t> finish();

private:
    std::vector<uint8_t> out_;
    bool animated_;
    int width_ = 0, height_ = 0;
    int frames_ = 0;
};
