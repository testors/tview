#include "Codec.h"
#include "Apng.h"
#include "CodecFormats.h"
#include "ColorProfile.h"
#include "Errors.h"
#include "Formats.h"
#include "Gif.h"
#include "Text.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace CodecImpl {

wxImage fromRgba(const uint8_t *rgba, int width, int height, size_t stride) {
    wxImage image(width, height, false);
    if (!image.IsOk()) return image;
    uint8_t *rgb = image.GetData();
    bool opaque = true;
    for (int y = 0; y < height; ++y) {
        const uint8_t *src = rgba + size_t(y) * stride;
        uint8_t *dst = rgb + size_t(y) * width * 3;
        for (int x = 0; x < width; ++x, src += 4, dst += 3) {
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            opaque = opaque && src[3] == 255;
        }
    }
    if (!opaque) {
        image.InitAlpha();
        uint8_t *alpha = image.GetAlpha();
        for (int y = 0; y < height; ++y) {
            const uint8_t *src = rgba + size_t(y) * stride + 3;
            uint8_t *dst = alpha + size_t(y) * width;
            for (int x = 0; x < width; ++x, src += 4) dst[x] = *src;
        }
    }
    return image;
}

void normalizeAlpha(wxImage &image) {
    if (!image.IsOk()) return;
    if (image.HasMask() && !image.HasAlpha()) image.InitAlpha(); // turns the mask into alpha
    if (!image.HasAlpha()) return;
    const uint8_t *alpha = image.GetAlpha();
    const size_t count = size_t(image.GetWidth()) * image.GetHeight();
    if (std::all_of(alpha, alpha + count, [](uint8_t a) { return a == 255; })) image.ClearAlpha();
}

wxString missingFrame(int frame) { return wxString::Format(K("%d번째 이미지를 찾을 수 없습니다."), frame + 1); }

} // namespace CodecImpl

namespace Codec {

using namespace CodecImpl;

Kind sniff(const Bytes &bytes, const wxString &nameHint) {
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) return Kind::Jpeg;
    if (bytes.startsWith("\x89PNG\r\n\x1a\n", 8)) return Kind::Png;
    if (bytes.startsWith("GIF87a", 6) || bytes.startsWith("GIF89a", 6)) return Kind::Gif;
    if (n >= 12 && std::memcmp(p, "RIFF", 4) == 0 && std::memcmp(p + 8, "WEBP", 4) == 0) return Kind::Webp;
    if (bytes.startsWith("8BPS", 4)) return Kind::Psd;
    if (bytes.startsWith("BM", 2) && n >= 26) return Kind::Bmp;
#ifdef TVIEW_HAVE_LIBRAW
    // TIFF-based RAW files look like TIFF; others have their own signatures. The name tells.
    if (!nameHint.empty() && Formats::isRawExtension(Text::suffix(nameHint))) return Kind::Raw;
#endif
    if (bytes.startsWith("II*\0", 4) || bytes.startsWith("MM\0*", 4) || bytes.startsWith("II+\0", 4) ||
        bytes.startsWith("MM\0+", 4))
        return Kind::Tiff;
    if (n >= 12 && std::memcmp(p + 4, "ftyp", 4) == 0) {
        static const char *const brands[] = {"heic", "heix", "hevc", "hevx", "heim", "heis", "mif1", "msf1", "avif", "avis"};
        for (const char *brand : brands)
            if (std::memcmp(p + 8, brand, 4) == 0) return Kind::Heif;
    }
    if (n >= 6 && p[0] == 0 && p[1] == 0 && (p[2] == 1 || p[2] == 2) && p[3] == 0 && Endian::le16(p + 4) > 0) return Kind::Ico;
    if (n >= 3 && p[0] == 'P' && p[1] >= '1' && p[1] <= '6' && (p[2] == ' ' || p[2] == '\t' || p[2] == '\r' || p[2] == '\n'))
        return Kind::Other; // PNM
    if (n >= 128 && p[0] == 0x0A && p[1] <= 5 && p[2] == 1) return Kind::Other; // PCX
    if (n >= 12 && std::memcmp(p, "FORM", 4) == 0 && (std::memcmp(p + 8, "ILBM", 4) == 0 || std::memcmp(p + 8, "PBM ", 4) == 0))
        return Kind::Other;
    if (bytes.startsWith("/* XPM */", 9)) return Kind::Other;
    // TGA has no signature at the start: its name, or the version 2 footer.
    if (n >= 18 && (Text::suffix(nameHint) == "tga" ||
                    (n >= 44 && std::memcmp(p + n - 18, "TRUEVISION-XFILE.\0", 18) == 0)))
        return Kind::Other;
    return Kind::Unknown;
}

bool isAvif(const Bytes &bytes) {
    if (bytes.size() < 12 || std::memcmp(bytes.data() + 4, "ftyp", 4) != 0) return false;
    const size_t size = std::min<size_t>(Endian::be32(bytes.data()), bytes.size());
    for (size_t pos = 8; pos + 4 <= size; pos += 4) {
        if (pos == 12) continue; // minor version
        if (std::memcmp(bytes.data() + pos, "avif", 4) == 0 || std::memcmp(bytes.data() + pos, "avis", 4) == 0) return true;
    }
    return false;
}

const std::vector<wxString> &extensions() {
    static const std::vector<wxString> list = [] {
        std::vector<wxString> out = {"jpg", "jpeg", "jpe", "jfif", "png", "apng", "gif", "webp", "tif", "tiff", "psd", "psb",
                                     "bmp", "dib", "ico", "cur", "tga", "pnm", "pbm", "pgm", "ppm", "pcx", "iff", "xpm"};
#ifdef TVIEW_HAVE_LIBHEIF
        for (const char *ext : {"heic", "heif", "hif", "avif"}) out.push_back(ext);
#endif
#ifdef TVIEW_HAVE_LIBRAW
        out.insert(out.end(), Formats::rawExtensions().begin(), Formats::rawExtensions().end());
#endif
        return out;
    }();
    return list;
}

static bool isPnm(const Bytes &bytes) { return bytes.size() >= 2 && bytes[0] == 'P' && bytes[1] >= '1' && bytes[1] <= '6'; }

std::optional<Header> header(const Bytes &bytes, const wxString &nameHint) {
    const Kind kind = sniff(bytes, nameHint);
    std::optional<Header> h;
    try {
        switch (kind) {
        case Kind::Jpeg: h = jpegHeader(bytes); break;
        case Kind::Png: h = pngHeader(bytes); break;
        case Kind::Gif: h = gifHeader(bytes); break;
        case Kind::Webp: h = webpHeader(bytes); break;
        case Kind::Tiff: h = tiffHeader(bytes); break;
        case Kind::Psd: h = psdHeader(bytes); break;
#ifdef TVIEW_HAVE_LIBHEIF
        case Kind::Heif: h = heifHeader(bytes); break;
#endif
#ifdef TVIEW_HAVE_LIBRAW
        case Kind::Raw: h = rawHeader(bytes); break;
#endif
        case Kind::Bmp:
        case Kind::Ico:
        case Kind::Other: h = isPnm(bytes) ? pnmHeader(bytes) : wxHeader(bytes, kind); break;
        default: break;
        }
    } catch (const std::exception &) {
        return std::nullopt;
    }
    if (!h || h->width <= 0 || h->height <= 0) return std::nullopt;
    h->kind = kind;
    if (h->orientation < 1 || h->orientation > 8) h->orientation = 1;
    h->displayWidth = swapsAxes(h->orientation) ? h->height : h->width;
    h->displayHeight = swapsAxes(h->orientation) ? h->width : h->height;
    return h;
}

wxImage decode(const Bytes &bytes, const DecodeOptions &options, wxString *error, const wxString &nameHint) {
    wxString message;
    Picture picture;
    const Kind kind = sniff(bytes, nameHint);
    try {
        switch (kind) {
        case Kind::Jpeg: picture = jpegDecode(bytes, options, message); break;
        case Kind::Png: picture = pngDecode(bytes, options, message); break;
        case Kind::Gif: picture = gifDecode(bytes, options, message); break;
        case Kind::Webp: picture = webpDecode(bytes, options, message); break;
        case Kind::Tiff: picture = tiffDecode(bytes, options, message); break;
        case Kind::Psd: picture = psdDecode(bytes, options, message); break;
#ifdef TVIEW_HAVE_LIBHEIF
        case Kind::Heif: picture = heifDecode(bytes, options, message); break;
#endif
#ifdef TVIEW_HAVE_LIBRAW
        case Kind::Raw: picture = rawDecode(bytes, options, message); break;
#endif
        case Kind::Bmp:
        case Kind::Ico:
        case Kind::Other:
            picture = isPnm(bytes) ? pnmDecode(bytes, options, message) : wxDecode(bytes, kind, options, message);
            break;
        default: message = bytes.empty() ? K("빈 파일입니다.") : K("지원하지 않는 이미지 형식입니다."); break;
        }
    } catch (const std::bad_alloc &) {
        picture = Picture();
        message = K("이미지 메모리를 확보할 수 없습니다.");
    }
    wxImage image = picture.image;
    if (!image.IsOk()) {
        if (error) *error = message.empty() ? K("이미지를 읽을 수 없습니다.") : message;
        return wxImage();
    }
    if (options.longestEdge > 0) {
        int width = image.GetWidth(), height = image.GetHeight();
        scaledToLongestEdge(width, height, options.longestEdge);
        if (width != image.GetWidth() || height != image.GetHeight()) image = resized(image, width, height);
    }
    if (!picture.icc.empty()) ColorProfile::convertToSrgb(image, picture.icc.data(), picture.icc.size());
    if (options.applyOrientation) applyOrientation(image, picture.orientation);
    return image;
}

int imageCount(const Bytes &bytes, const wxString &nameHint) {
    try {
        switch (sniff(bytes, nameHint)) {
        case Kind::Png: {
            if (ApngDecoder::declaredFrames(bytes) <= 1) return 1;
            const auto apng = ApngDecoder::open(bytes);
            return apng ? std::max(1, apng->count()) : 1;
        }
        case Kind::Gif: return std::max(1, int(Gif::scan(bytes).frames.size()));
        case Kind::Webp: {
            const auto h = webpHeader(bytes);
            return h ? std::max(1, h->frames) : 1;
        }
        case Kind::Tiff: return tiffPageCount(bytes);
        default: return 1;
        }
    } catch (const std::exception &) {
        return 1;
    }
}

void applyOrientation(wxImage &image, int orientation) {
    if (orientation <= 1 || orientation > 8 || !image.IsOk()) return;
    const int w = image.GetWidth(), h = image.GetHeight();
    const bool swap = swapsAxes(orientation);
    const int outWidth = swap ? h : w, outHeight = swap ? w : h;
    wxImage out(outWidth, outHeight, false);
    if (!out.IsOk()) return;
    const bool alpha = image.HasAlpha();
    if (alpha) out.InitAlpha();
    // Where source pixel (0, y) lands and how far each step along x moves, in destination pixels.
    // Mirror and flip first, then a quarter turn clockwise.
    const ptrdiff_t ow = outWidth;
    ptrdiff_t step = 1;
    auto start = [&](ptrdiff_t y) -> ptrdiff_t {
        switch (orientation) {
        case 2: return y * ow + (w - 1);
        case 3: return (h - 1 - y) * ow + (w - 1);
        case 4: return (h - 1 - y) * ow;
        case 5: return y;
        case 6: return h - 1 - y;
        case 7: return ptrdiff_t(w - 1) * ow + (h - 1 - y);
        default: return ptrdiff_t(w - 1) * ow + y; // 8
        }
    };
    switch (orientation) {
    case 2: case 3: step = -1; break;
    case 4: step = 1; break;
    case 5: case 6: step = ow; break;
    default: step = -ow; break; // 7, 8
    }
    const uint8_t *src = image.GetData();
    uint8_t *dst = out.GetData();
    const uint8_t *srcAlpha = alpha ? image.GetAlpha() : nullptr;
    uint8_t *dstAlpha = alpha ? out.GetAlpha() : nullptr;
    for (ptrdiff_t y = 0; y < h; ++y) {
        ptrdiff_t at = start(y);
        const uint8_t *row = src + y * w * 3;
        for (ptrdiff_t x = 0; x < w; ++x, at += step) std::memcpy(dst + at * 3, row + x * 3, 3);
        if (alpha) {
            at = start(y);
            const uint8_t *alphaRow = srcAlpha + y * w;
            for (ptrdiff_t x = 0; x < w; ++x, at += step) dstAlpha[at] = alphaRow[x];
        }
    }
    image = out;
}

void scaledToLongestEdge(int &width, int &height, int longestEdge) {
    const int edge = std::max(width, height);
    if (longestEdge <= 0 || edge <= longestEdge) return;
    const double scale = double(longestEdge) / edge;
    width = std::max(1, int(std::lround(width * scale)));
    height = std::max(1, int(std::lround(height * scale)));
}

namespace {

// For each destination pixel, the source pixels it covers and how much of each.
struct AreaWeights {
    std::vector<int> first, count;
    std::vector<float> weights; // `count` entries per destination pixel, starting at offset[i]
    std::vector<size_t> offset;
};

AreaWeights areaWeights(int source, int target) {
    AreaWeights out;
    out.first.resize(size_t(target));
    out.count.resize(size_t(target));
    out.offset.resize(size_t(target));
    const double scale = double(source) / target;
    for (int i = 0; i < target; ++i) {
        const double begin = i * scale, end = std::min<double>(source, (i + 1) * scale);
        const int first = int(begin), last = std::min(source, int(std::ceil(end)));
        out.first[size_t(i)] = first;
        out.offset[size_t(i)] = out.weights.size();
        for (int j = first; j < last; ++j) {
            const double overlap = std::min<double>(j + 1, end) - std::max<double>(j, begin);
            if (overlap > 0) out.weights.push_back(float(overlap / scale));
            else out.weights.push_back(0);
        }
        out.count[size_t(i)] = last - first;
    }
    return out;
}

} // namespace

wxImage resized(const wxImage &image, int width, int height) {
    if (!image.IsOk() || width <= 0 || height <= 0) return wxImage();
    const int sw = image.GetWidth(), sh = image.GetHeight();
    if (width == sw && height == sh) return image.Copy();
    if (width > sw || height > sh) return image.Scale(width, height, wxIMAGE_QUALITY_BICUBIC);

    // Box filter over exact pixel areas, separable: rows are summed into `columns`, then columns into pixels.
    // With alpha, colors are weighted by alpha so transparent pixels do not darken edges.
    const bool alpha = image.HasAlpha();
    const int channels = alpha ? 4 : 3;
    const AreaWeights across = areaWeights(sw, width), down = areaWeights(sh, height);
    wxImage out(width, height, false);
    if (!out.IsOk()) return out;
    if (alpha) out.InitAlpha();
    const uint8_t *src = image.GetData(), *srcAlpha = alpha ? image.GetAlpha() : nullptr;
    uint8_t *dst = out.GetData(), *dstAlpha = alpha ? out.GetAlpha() : nullptr;
    std::vector<float> columns(size_t(sw) * channels);
    for (int y = 0; y < height; ++y) {
        std::fill(columns.begin(), columns.end(), 0.0f);
        const size_t yOffset = down.offset[size_t(y)];
        for (int k = 0; k < down.count[size_t(y)]; ++k) {
            const float weight = down.weights[yOffset + size_t(k)];
            if (weight <= 0) continue;
            const int sy = down.first[size_t(y)] + k;
            const uint8_t *row = src + size_t(sy) * sw * 3;
            float *column = columns.data();
            if (alpha) {
                const uint8_t *alphaRow = srcAlpha + size_t(sy) * sw;
                for (int x = 0; x < sw; ++x, column += 4) {
                    const float a = alphaRow[x] * weight;
                    column[0] += row[x * 3] * a;
                    column[1] += row[x * 3 + 1] * a;
                    column[2] += row[x * 3 + 2] * a;
                    column[3] += a;
                }
            } else {
                for (int x = 0; x < sw * 3; ++x) column[x] += row[x] * weight;
            }
        }
        uint8_t *line = dst + size_t(y) * width * 3;
        for (int x = 0; x < width; ++x) {
            float sum[4] = {0, 0, 0, 0};
            const size_t xOffset = across.offset[size_t(x)];
            for (int k = 0; k < across.count[size_t(x)]; ++k) {
                const float weight = across.weights[xOffset + size_t(k)];
                const float *column = columns.data() + size_t(across.first[size_t(x)] + k) * channels;
                for (int c = 0; c < channels; ++c) sum[c] += column[c] * weight;
            }
            if (alpha) {
                const float a = sum[3];
                for (int c = 0; c < 3; ++c) line[x * 3 + c] = a > 0 ? uint8_t(std::clamp(sum[c] / a + 0.5f, 0.0f, 255.0f)) : 0;
                dstAlpha[size_t(y) * width + x] = uint8_t(std::clamp(a + 0.5f, 0.0f, 255.0f));
            } else {
                for (int c = 0; c < 3; ++c) line[x * 3 + c] = uint8_t(std::clamp(sum[c] + 0.5f, 0.0f, 255.0f));
            }
        }
    }
    return out;
}

} // namespace Codec
