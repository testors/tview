#pragma once

#include <wx/image.h>
#include <atomic>
#include <cstdint>
#include <vector>

// Writes a multi-page TIFF as pages come: 8-bit RGB, or RGBA with unassociated alpha (ExtraSamples = 2),
// LZW with horizontal differencing.
class TiffWriter {
public:
    TiffWriter();
    // Throws TViewError or CancelledError.
    void add(const wxImage &image, const std::atomic<bool> *cancel = nullptr);
    // The finished file. Throws TViewError when no page was added.
    std::vector<uint8_t> finish();

private:
    std::vector<uint8_t> out_;
    size_t link_ = 4; // where the offset of the next page goes
    int pages_ = 0;
    uint32_t position();
};
