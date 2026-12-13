#pragma once

// Internal to the codec: the per-format readers behind Codec.cpp and Frames.cpp.

#include "Codec.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace CodecImpl {

constexpr uint64_t kMaxPixels = 500000000;
inline bool tooLarge(uint64_t width, uint64_t height) { return width == 0 || height == 0 || width * height > kMaxPixels; }

// A decoded picture before scaling, color conversion and orientation.
struct Picture {
    wxImage image;
    std::vector<uint8_t> icc; // embedded profile, converted to sRGB afterwards
    int orientation = 1;      // EXIF orientation still to apply
};

// Straight RGBA rows to an RGB wxImage, with an alpha plane only when some pixel is not opaque.
wxImage fromRgba(const uint8_t *rgba, int width, int height, size_t stride);
// Drops an alpha plane that is opaque everywhere, and turns a mask into alpha.
void normalizeAlpha(wxImage &image);
// The frame index as a message ("N번째 이미지를 찾을 수 없습니다.").
wxString missingFrame(int frame);

// Every reader's header fills width, height, frames, hasAlpha, format and orientation. Decoders honor
// options.frame and may return a picture larger than options.longestEdge (the caller scales it down).
std::optional<Codec::Header> jpegHeader(const Bytes &bytes);
Picture jpegDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);

std::optional<Codec::Header> pngHeader(const Bytes &bytes);
Picture pngDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);
std::vector<uint8_t> pngIccProfile(const Bytes &bytes);
// tEXt, zTXt and iTXt entries as (keyword, text).
std::vector<std::pair<wxString, wxString>> pngText(const Bytes &bytes);
// Straight RGBA 8-bit pixels of a PNG; empty on failure.
std::vector<uint8_t> pngRgba(const uint8_t *data, size_t size, unsigned &width, unsigned &height, bool ignoreCrc);

std::optional<Codec::Header> gifHeader(const Bytes &bytes);
Picture gifDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);

std::optional<Codec::Header> webpHeader(const Bytes &bytes);
Picture webpDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);
std::vector<uint8_t> webpIccProfile(const Bytes &bytes);

std::optional<Codec::Header> tiffHeader(const Bytes &bytes);
Picture tiffDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);
int tiffPageCount(const Bytes &bytes);

std::optional<Codec::Header> psdHeader(const Bytes &bytes);
Picture psdDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);

#ifdef TVIEW_HAVE_LIBHEIF
std::optional<Codec::Header> heifHeader(const Bytes &bytes);
Picture heifDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);
std::vector<uint8_t> heifExif(const Bytes &bytes);
#endif

#ifdef TVIEW_HAVE_LIBRAW
std::optional<Codec::Header> rawHeader(const Bytes &bytes);
Picture rawDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);
// Camera fields LibRaw reads from files whose EXIF this codec cannot parse (CR3, RAF, …).
struct RawInfo {
    wxString make, model, lens;
    double iso = 0, shutter = 0, aperture = 0, focalLength = 0;
    long long timestamp = 0;
};
std::optional<RawInfo> rawInfo(const Bytes &bytes);
#endif

// PNM (P1–P6) and the formats wxImage handlers read: BMP, ICO, CUR, TGA, PCX, IFF, XPM.
std::optional<Codec::Header> pnmHeader(const Bytes &bytes);
Picture pnmDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error);
std::optional<Codec::Header> wxHeader(const Bytes &bytes, Codec::Kind kind);
Picture wxDecode(const Bytes &bytes, Codec::Kind kind, const Codec::DecodeOptions &options, wxString &error);

} // namespace CodecImpl
