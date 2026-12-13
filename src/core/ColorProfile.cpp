#include "ColorProfile.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#ifdef TVIEW_HAVE_LCMS
#include <lcms2.h>
#endif

namespace ColorProfile {

#ifdef TVIEW_HAVE_LCMS
namespace {

double srgbToLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

bool curveLikeSrgb(cmsHPROFILE profile, cmsTagSignature tag) {
    const auto *curve = static_cast<const cmsToneCurve *>(cmsReadTag(profile, tag));
    if (!curve) return false;
    for (double v = 0.05; v < 1; v += 0.1)
        if (std::fabs(cmsEvalToneCurveFloat(curve, cmsFloat32Number(v)) - srgbToLinear(v)) > 0.01) return false;
    return true;
}

// Colorants and curves of sRGB (primaries adapted to D50, as ICC profiles store them).
bool rgbLikeSrgb(cmsHPROFILE profile) {
    static const double reference[3][3] = {{0.4361, 0.2225, 0.0139}, {0.3851, 0.7169, 0.0971}, {0.1431, 0.0606, 0.7141}};
    const cmsTagSignature colorants[3] = {cmsSigRedColorantTag, cmsSigGreenColorantTag, cmsSigBlueColorantTag};
    const cmsTagSignature curves[3] = {cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag};
    for (int i = 0; i < 3; ++i) {
        const auto *xyz = static_cast<const cmsCIEXYZ *>(cmsReadTag(profile, colorants[i]));
        if (!xyz) {
            // A table-based profile: trust its name.
            char name[256] = {};
            cmsGetProfileInfoASCII(profile, cmsInfoDescription, "en", "US", name, sizeof name);
            return std::strstr(name, "sRGB") != nullptr;
        }
        if (std::fabs(xyz->X - reference[i][0]) > 0.003 || std::fabs(xyz->Y - reference[i][1]) > 0.003 ||
            std::fabs(xyz->Z - reference[i][2]) > 0.003)
            return false;
        if (!curveLikeSrgb(profile, curves[i])) return false;
    }
    return true;
}

} // namespace

std::shared_ptr<Transform> Transform::toSrgb(const uint8_t *icc, size_t size, Input input) {
    if (!icc || size < 132) return nullptr;
    cmsHPROFILE source = cmsOpenProfileFromMem(icc, cmsUInt32Number(size));
    if (!source) return nullptr;
    const cmsColorSpaceSignature space = cmsGetColorSpace(source);
    bool usable = false;
    cmsUInt32Number format = TYPE_RGB_8;
    switch (input) {
    case Input::Rgb:
        usable = space == cmsSigRgbData && !rgbLikeSrgb(source);
        break;
    case Input::Gray:
        usable = space == cmsSigGrayData && !curveLikeSrgb(source, cmsSigGrayTRCTag);
        format = TYPE_GRAY_8;
        break;
    case Input::Cmyk:
    case Input::InvertedCmyk:
        usable = space == cmsSigCmykData;
        format = input == Input::Cmyk ? TYPE_CMYK_8 : TYPE_CMYK_8_REV;
        break;
    }
    if (!usable) {
        cmsCloseProfile(source);
        return nullptr;
    }
    cmsHPROFILE srgb = cmsCreate_sRGBProfile();
    cmsHTRANSFORM handle = srgb ? cmsCreateTransform(source, format, srgb, TYPE_RGB_8, INTENT_PERCEPTUAL, cmsFLAGS_NOCACHE) : nullptr;
    if (srgb) cmsCloseProfile(srgb);
    cmsCloseProfile(source);
    if (!handle) return nullptr;
    std::shared_ptr<Transform> out(new Transform);
    out->handle_ = handle;
    out->input_ = input;
    return out;
}

Transform::~Transform() {
    if (handle_) cmsDeleteTransform(static_cast<cmsHTRANSFORM>(handle_));
}

void Transform::convert(const uint8_t *in, uint8_t *rgb, size_t pixels) const {
    // In chunks, since lcms counts pixels in 32 bits.
    const size_t step = size_t(1) << 24, bytesIn = input_ == Input::Rgb ? 3 : input_ == Input::Gray ? 1 : 4;
    for (size_t done = 0; done < pixels; done += step) {
        const size_t count = std::min(step, pixels - done);
        cmsDoTransform(static_cast<cmsHTRANSFORM>(handle_), in + done * bytesIn, rgb + done * 3, cmsUInt32Number(count));
    }
}

void Transform::apply(wxImage &image) const {
    if (!image.IsOk() || (input_ != Input::Rgb && input_ != Input::Gray)) return;
    uint8_t *data = image.GetData();
    const size_t width = size_t(image.GetWidth()), height = size_t(image.GetHeight());
    if (input_ == Input::Rgb) {
        convert(data, data, width * height);
        return;
    }
    std::vector<uint8_t> gray(width);
    for (size_t y = 0; y < height; ++y) {
        uint8_t *row = data + y * width * 3;
        for (size_t x = 0; x < width; ++x) gray[x] = row[x * 3];
        convert(gray.data(), row, width);
    }
}

void convertToSrgb(wxImage &image, const uint8_t *icc, size_t size) {
    if (!icc || size < 132 || !image.IsOk()) return;
    // The color space sits at byte 16 of the profile header.
    const Transform::Input input = std::memcmp(icc + 16, "GRAY", 4) == 0 ? Transform::Input::Gray : Transform::Input::Rgb;
    if (const auto transform = Transform::toSrgb(icc, size, input)) transform->apply(image);
}

#else

std::shared_ptr<Transform> Transform::toSrgb(const uint8_t *, size_t, Input) { return nullptr; }
Transform::~Transform() { (void)handle_; }
void Transform::convert(const uint8_t *, uint8_t *, size_t) const {}
void Transform::apply(wxImage &) const {}
void convertToSrgb(wxImage &, const uint8_t *, size_t) {}

#endif

} // namespace ColorProfile
