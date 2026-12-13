#include "Effects.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {
// Rec. 709 luma, as Core Image's saturation control uses.
constexpr double kR = 0.2126, kG = 0.7152, kB = 0.0722;

uint8_t clampByte(double v) { return uint8_t(std::clamp(int(std::lround(v)), 0, 255)); }
} // namespace

wxImage ImageEffects::apply(const wxImage &source) const {
    if (!requiresProcessing() || !source.IsOk()) return source;
    wxImage image = source.Copy();
    const int width = image.GetWidth(), height = image.GetHeight();
    const size_t pixels = size_t(width) * height;
    uint8_t *rgb = image.GetData();
    const uint8_t *alpha = image.HasAlpha() ? image.GetAlpha() : nullptr;

    std::array<uint8_t, 256> curve{};
    if (gamma != 1.0)
        for (int i = 0; i < 256; ++i) curve[size_t(i)] = clampByte(std::pow(i / 255.0, gamma) * 255);
    if (negative || gray || sepia || gamma != 1.0) {
        for (size_t i = 0; i < pixels; ++i) {
            uint8_t *p = rgb + i * 3;
            double r = p[0], g = p[1], b = p[2];
            if (negative) {
                r = 255 - r;
                g = 255 - g;
                b = 255 - b;
            }
            if (gray) r = g = b = kR * r + kG * g + kB * b;
            if (sepia) {
                const double nr = 0.393 * r + 0.769 * g + 0.189 * b;
                const double ng = 0.349 * r + 0.686 * g + 0.168 * b;
                const double nb = 0.272 * r + 0.534 * g + 0.131 * b;
                r = std::min(255.0, nr);
                g = std::min(255.0, ng);
                b = std::min(255.0, nb);
            }
            if (gamma != 1.0) {
                p[0] = curve[clampByte(r)];
                p[1] = curve[clampByte(g)];
                p[2] = curve[clampByte(b)];
            } else {
                p[0] = clampByte(r);
                p[1] = clampByte(g);
                p[2] = clampByte(b);
            }
        }
    }
    if (filter == Filter::sharpen && width > 2 && height > 2) {
        // Unsharp mask on a 3×3 neighborhood, close to Core Image's luminance sharpening at 0.6.
        // With alpha the mean is taken over premultiplied color, so transparent neighbors add nothing.
        const double amount = 0.6;
        std::vector<float> base(pixels * 3);
        for (size_t i = 0; i < pixels; ++i) {
            const float a = alpha ? alpha[i] / 255.0f : 1.0f;
            for (int c = 0; c < 3; ++c) base[i * 3 + size_t(c)] = rgb[i * 3 + size_t(c)] * a;
        }
        for (int y = 1; y < height - 1; ++y) {
            for (int x = 1; x < width - 1; ++x) {
                const size_t i = size_t(y) * width + x;
                const float a = alpha ? alpha[i] / 255.0f : 1.0f;
                if (a <= 0) continue;
                for (int c = 0; c < 3; ++c) {
                    double sum = 0;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) sum += base[((size_t(y + dy) * width) + size_t(x + dx)) * 3 + size_t(c)];
                    const double center = base[i * 3 + size_t(c)];
                    const double sharpened = std::clamp(center + amount * (center - sum / 9.0), 0.0, 255.0 * a);
                    rgb[i * 3 + size_t(c)] = clampByte(sharpened / a);
                }
            }
        }
    }
    return image;
}

wxImage ImageEffects::grayscale(const wxImage &source) {
    if (!source.IsOk()) return source;
    wxImage image = source.Copy();
    uint8_t *rgb = image.GetData();
    const size_t pixels = size_t(image.GetWidth()) * image.GetHeight();
    for (size_t i = 0; i < pixels; ++i) {
        uint8_t *p = rgb + i * 3;
        p[0] = p[1] = p[2] = clampByte(kR * p[0] + kG * p[1] + kB * p[2]);
    }
    return image;
}
