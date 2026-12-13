#pragma once

#include "core/Errors.h"

#include <wx/gdicmn.h>
#include <wx/string.h>
#include <atomic>
#include <optional>
#include <vector>

// Output encodings of batch processing, in the macOS app's order.
class BatchFormat {
public:
    enum Value { Jpeg, Png, Heic, Tiff, Gif, Avif };
    constexpr BatchFormat(Value value) : value_(value) {}
    constexpr operator Value() const { return value_; }

    static const std::vector<BatchFormat> &all();
    // The formats this build can encode on this computer.
    static const std::vector<BatchFormat> &available();
    static bool isAvailable(BatchFormat format);
    wxString name() const;          // "JPEG"
    wxString fileExtension() const; // "jpg"
    bool isLossy() const { return value_ == Jpeg || value_ == Heic || value_ == Avif; }

private:
    Value value_;
};

struct BatchOptions {
    enum class Resize { original, longest, width, height };
    enum class Rotation { none, right, left, half };
    static std::vector<wxString> resizeLabels();
    static std::vector<wxString> rotationLabels();

    // Empty keeps the input encoding when it is available as an output format.
    std::optional<BatchFormat> format = BatchFormat::Jpeg;
    Resize resize = Resize::original;
    int pixels = 1920;
    bool shrinkOnly = true;
    Rotation rotation = Rotation::none;
    bool grayscale = false;
    double quality = 0.85;
    bool includeSubfolders = true;

    bool stripPSDMetadata = false;
    bool clearTransparentRGB = false;
    bool quantizePNG = false;

    bool swapsAxes() const { return rotation == Rotation::right || rotation == Rotation::left; }
    bool hasPixelEdits() const { return resize != Resize::original || rotation != Rotation::none || grayscale; }
    bool optimizesPNG() const { return clearTransparentRGB || quantizePNG; }
    bool hasOptimization() const { return stripPSDMetadata || optimizesPNG(); }

    // The size after rotation and resizing of an image of `size` (orientation applied). Throws TViewError.
    wxSize outputSize(wxSize size) const;
};

struct BatchReport {
    int written = 0;
    std::vector<wxString> errors; // "<path> — <message>"
    bool cancelled = false;
};

namespace Batch {
// A batch stops at the next check after its flag is set from another thread.
inline void checkCancel(const std::atomic<bool> *cancel) {
    if (cancel && cancel->load(std::memory_order_relaxed)) throw CancelledError{};
}
} // namespace Batch
