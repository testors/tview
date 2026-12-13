#pragma once

#include <wx/image.h>
#include <cstddef>
#include <cstdint>
#include <memory>

// Embedded ICC profiles converted to sRGB (perceptual) with Little CMS. Builds without it convert nothing.
namespace ColorProfile {

// A conversion from one embedded profile to sRGB, reusable from several threads.
class Transform {
public:
    enum class Input { Rgb, Gray, Cmyk, InvertedCmyk };
    // Nothing when the profile is unreadable, does not match `input`, or (for RGB and gray) is sRGB-like.
    static std::shared_ptr<Transform> toSrgb(const uint8_t *icc, size_t size, Input input = Input::Rgb);
    ~Transform();
    Transform(const Transform &) = delete;
    Transform &operator=(const Transform &) = delete;

    Input input() const { return input_; }
    // RGB pixels in place. For a gray profile the red channel is taken as the gray value.
    void apply(wxImage &image) const;
    // `pixels` input samples (3, 1 or 4 bytes each) to RGB.
    void convert(const uint8_t *in, uint8_t *rgb, size_t pixels) const;

private:
    Transform() = default;
    void *handle_ = nullptr;
    Input input_ = Input::Rgb;
};

// Converts an RGB image in place when the profile calls for it, picking RGB or gray from the profile.
void convertToSrgb(wxImage &image, const uint8_t *icc, size_t size);

} // namespace ColorProfile
