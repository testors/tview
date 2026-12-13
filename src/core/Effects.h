#pragma once

#include <wx/image.h>

// Viewer image processing in the macOS app's order: negative, gray, sepia, gamma, sharpen.
// Flip, mirror and the filter choice are applied while drawing.
struct ImageEffects {
    enum class Filter { nearest, smooth, sharpen };
    Filter filter = Filter::smooth;
    bool negative = false, gray = false, sepia = false, flip = false, mirror = false;
    double gamma = 1.0;

    bool requiresProcessing() const { return negative || gray || sepia || gamma != 1.0 || filter == Filter::sharpen; }
    // A processed copy, or `image` itself when nothing changes pixels. Alpha is kept.
    wxImage apply(const wxImage &image) const;
    bool operator==(const ImageEffects &o) const {
        return filter == o.filter && negative == o.negative && gray == o.gray && sepia == o.sepia && flip == o.flip &&
               mirror == o.mirror && gamma == o.gamma;
    }
    bool operator!=(const ImageEffects &o) const { return !(*this == o); }

    // Rec. 709 luminance gray with alpha kept, as used by batch grayscale conversion.
    static wxImage grayscale(const wxImage &image);
};
