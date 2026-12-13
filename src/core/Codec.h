#pragma once

#include "Bytes.h"

#include <wx/image.h>
#include <wx/string.h>
#include <optional>
#include <string>
#include <vector>

// Image decoding shared by the viewer and batch processing. Every decoder produces an 8-bit
// RGB wxImage, with an alpha channel when the picture has transparency, in sRGB.
//
// Formats: JPEG (libjpeg-turbo, DCT-scaled when a smaller size is asked for), PNG and animated PNG
// (LodePNG), GIF (frames composited), WebP and animated WebP (libwebp), TIFF with pages (libtiff),
// PSD/PSB composite, BMP/ICO/TGA/PNM/PCX/IFF (wxImage handlers), HEIC/AVIF (libheif) and camera RAW
// (LibRaw) when the build has them. EXIF orientation is applied; embedded ICC profiles are converted
// to sRGB when built with Little CMS.
namespace Codec {

enum class Kind { Unknown, Jpeg, Png, Gif, Webp, Tiff, Psd, Heif, Bmp, Ico, Raw, Other };
// The format from the first bytes; Raw needs the file name's suffix (`nameHint`) to tell.
Kind sniff(const Bytes &bytes, const wxString &nameHint = {});
// A HEIF container whose major or a compatible brand names AVIF rather than HEIC.
bool isAvif(const Bytes &bytes);
// Lowercased file name extensions this build can decode.
const std::vector<wxString> &extensions();

struct Header {
    int width = 0, height = 0;               // as encoded
    int displayWidth = 0, displayHeight = 0; // after orientation
    int orientation = 1;                     // EXIF 1–8
    int frames = 1;                          // animation frames or TIFF pages
    Kind kind = Kind::Unknown;
    wxString format;                         // "JPEG", "PNG", "PSD", …
    bool hasAlpha = false;
};
// Reads only what the header needs. Nothing when the bytes are not a decodable image.
std::optional<Header> header(const Bytes &bytes, const wxString &nameHint = {});

struct DecodeOptions {
    int longestEdge = 0;           // 0 keeps the full size; otherwise at most this many pixels
    bool applyOrientation = true;
    int frame = 0;                 // a TIFF page, or a still frame of an animation (composited)
};
// A null image on failure, with `error` set to a message.
wxImage decode(const Bytes &bytes, const DecodeOptions &options, wxString *error = nullptr,
               const wxString &nameHint = {});
// Images in the file: animation frames or TIFF pages; 1 for stills.
int imageCount(const Bytes &bytes, const wxString &nameHint = {});

struct Metadata {
    // Lines like the macOS app's info panel: "PixelWidth  4000", "Exif · ExposureTime  0.008".
    wxString text;
    std::optional<double> latitude, longitude;
};
Metadata metadata(const Bytes &bytes, const Header &header);

// EXIF orientation 1–8 applied in place: mirror and flip, then a quarter turn clockwise.
void applyOrientation(wxImage &image, int orientation);
inline bool swapsAxes(int orientation) { return orientation >= 5 && orientation <= 8; }
// Width and height scaled so that the longer edge is at most `longestEdge` (unchanged if smaller).
void scaledToLongestEdge(int &width, int &height, int longestEdge);
// High-quality downscale (box/area filter); keeps alpha.
wxImage resized(const wxImage &image, int width, int height);

} // namespace Codec
