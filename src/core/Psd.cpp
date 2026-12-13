#include "Psd.h"
#include "CodecFormats.h"
#include "Errors.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Psd {
namespace {

enum Mode { Bitmap = 0, Gray = 1, Indexed = 2, Rgb = 3, Cmyk = 4, Multichannel = 7, Duotone = 8, Lab = 9 };

constexpr uint64_t kMaxPixels = 500000000;

bool unpackBits(const uint8_t *src, uint64_t length, uint8_t *dst, uint64_t wanted) {
    uint64_t in = 0, out = 0;
    while (out < wanted && in < length) {
        const int header = int8_t(src[in++]);
        if (header >= 0) {
            const uint64_t run = uint64_t(header) + 1;
            if (in + run > length || out + run > wanted) return false;
            std::memcpy(dst + out, src + in, size_t(run));
            in += run;
            out += run;
        } else if (header != -128) {
            const uint64_t run = uint64_t(1 - header);
            if (in >= length || out + run > wanted) return false;
            std::memset(dst + out, src[in++], size_t(run));
            out += run;
        }
    }
    return out == wanted;
}

} // namespace

std::optional<Sections> sections(const Bytes &bytes) {
    const uint8_t *p = bytes.data();
    const uint64_t n = bytes.size();
    if (n < 30 || !bytes.startsWith("8BPS", 4)) return std::nullopt;
    const int version = Endian::be16(p + 4);
    if (version != 1 && version != 2) return std::nullopt;
    Sections s;
    s.psb = version == 2;
    uint64_t pos = 26;
    s.colorModeSize = Endian::be32(p + pos);
    s.colorMode = pos + 4;
    pos = s.colorMode + s.colorModeSize;
    if (pos > n || n - pos < 4) return std::nullopt;
    s.resources = pos + 4;
    s.resourcesEnd = s.resources + Endian::be32(p + pos);
    pos = s.resourcesEnd;
    const uint64_t lengthSize = s.psb ? 8 : 4;
    if (pos > n || n - pos < lengthSize) return std::nullopt;
    const uint64_t layers = s.psb ? Endian::be64(p + pos) : Endian::be32(p + pos);
    if (layers > n) return std::nullopt;
    s.layers = pos + lengthSize;
    s.layersEnd = s.layers + layers;
    // The merged image starts with its compression method.
    if (s.layersEnd > n || n - s.layersEnd < 2) return std::nullopt;
    s.imageData = s.layersEnd;
    return s;
}

std::optional<std::vector<Resource>> resources(const Bytes &bytes, const Sections &sections) {
    const uint8_t *p = bytes.data();
    std::vector<Resource> out;
    uint64_t pos = sections.resources;
    const uint64_t end = std::min<uint64_t>(sections.resourcesEnd, bytes.size());
    while (pos < end) {
        if (end - pos < 7) return std::nullopt;
        Resource r;
        r.start = pos;
        r.signature.assign(reinterpret_cast<const char *>(p + pos), 4);
        r.id = Endian::be16(p + pos + 4);
        const uint64_t nameSize = 1 + uint64_t(p[pos + 6]);
        pos += 6 + nameSize + nameSize % 2;
        if (pos > end || end - pos < 4) return std::nullopt;
        r.size = Endian::be32(p + pos);
        r.data = pos + 4;
        pos = r.data + r.size + r.size % 2;
        if (pos > end) return std::nullopt;
        r.end = pos;
        out.push_back(r);
    }
    return out;
}

Bytes iccProfile(const Bytes &bytes) {
    const auto layout = sections(bytes);
    const auto blocks = layout ? resources(bytes, *layout) : std::nullopt;
    if (!blocks) return {};
    for (const Resource &r : *blocks)
        if (r.signature == "8BIM" && r.id == 1039) return bytes.slice(size_t(r.data), size_t(r.size));
    return {};
}

std::optional<Info> probe(const Bytes &bytes) {
    if (bytes.size() < 26 || !bytes.startsWith("8BPS", 4)) return std::nullopt;
    const uint8_t *p = bytes.data();
    const int version = Endian::be16(p + 4);
    if (version != 1 && version != 2) return std::nullopt;
    Info info;
    info.psb = version == 2;
    info.channels = Endian::be16(p + 12);
    const uint32_t height = Endian::be32(p + 14), width = Endian::be32(p + 18);
    if (width == 0 || height == 0 || width > 300000 || height > 300000) return std::nullopt;
    info.width = int(width);
    info.height = int(height);
    info.depth = Endian::be16(p + 22);
    info.mode = Endian::be16(p + 24);
    const int base = info.mode == Rgb ? 3 : info.mode == Cmyk ? 4 : 1;
    info.hasAlpha = (info.mode == Rgb || info.mode == Cmyk || info.mode == Gray) && info.channels > base;
    return info;
}

std::vector<uint8_t> read(const Bytes &bytes, Info &out, wxString *error) {
    auto fail = [&](const char *message) {
        if (error) *error = K(message);
        return std::vector<uint8_t>();
    };
    const auto info = probe(bytes);
    if (!info) return fail("PSD 헤더를 읽을 수 없습니다.");
    out = *info;
    const uint8_t *p = bytes.data();
    const uint64_t n = bytes.size();
    const uint64_t width = uint64_t(info->width), height = uint64_t(info->height);
    if (width * height > kMaxPixels) return fail("PSD 이미지가 너무 큽니다.");
    const int depth = info->depth;
    if (depth != 1 && depth != 8 && depth != 16 && depth != 32) return fail("지원하지 않는 PSD 비트 깊이입니다.");
    const int mode = info->mode;
    if (mode == Lab) return fail("Lab 색상 모드의 PSD는 표시할 수 없습니다.");

    const auto layout = sections(bytes);
    if (!layout) return fail("PSD 구조를 읽을 수 없습니다.");
    const bool psb = layout->psb;
    const int compression = Endian::be16(p + layout->imageData);
    const uint64_t pos = layout->imageData + 2;

    const uint64_t rowBytes = depth == 1 ? (width + 7) / 8 : width * uint64_t(depth / 8);
    const int base = mode == Rgb ? 3 : mode == Cmyk ? 4 : 1;
    const int wanted = std::min(info->channels, base + (info->hasAlpha ? 1 : 0));
    if (wanted < base) return fail("PSD 채널 수가 맞지 않습니다.");
    const uint64_t planeBytes = rowBytes * height;
    std::vector<const uint8_t *> planes(size_t(wanted), nullptr);
    std::vector<std::vector<uint8_t>> unpacked;

    if (compression == 0) {
        for (int c = 0; c < wanted; ++c) {
            const uint64_t start = pos + planeBytes * uint64_t(c);
            if (start > n || planeBytes > n - start) return fail("PSD 합성 이미지가 잘려 있습니다.");
            planes[size_t(c)] = p + start;
        }
    } else if (compression == 1) {
        const uint64_t countSize = psb ? 4 : 2;
        const uint64_t rows = uint64_t(info->channels) * height;
        if (pos > n || rows * countSize > n - pos) return fail("PSD 합성 이미지가 잘려 있습니다.");
        uint64_t data = pos + rows * countSize;
        unpacked.resize(size_t(wanted));
        for (int c = 0; c < wanted; ++c) {
            std::vector<uint8_t> &plane = unpacked[size_t(c)];
            try {
                plane.resize(size_t(planeBytes));
            } catch (const std::bad_alloc &) {
                return fail("PSD 이미지 메모리를 확보할 수 없습니다.");
            }
            for (uint64_t y = 0; y < height; ++y) {
                const uint64_t row = uint64_t(c) * height + y;
                const uint64_t length = psb ? Endian::be32(p + pos + row * 4) : Endian::be16(p + pos + row * 2);
                if (data > n || length > n - data || !unpackBits(p + data, length, plane.data() + y * rowBytes, rowBytes))
                    return fail("PSD 합성 이미지의 압축을 풀 수 없습니다.");
                data += length;
            }
            planes[size_t(c)] = plane.data();
        }
    } else {
        return fail("ZIP으로 압축된 PSD 합성 이미지는 지원하지 않습니다.");
    }

    auto sample = [&](int c, uint64_t x, uint64_t y) -> int {
        const uint8_t *row = planes[size_t(c)] + y * rowBytes;
        switch (depth) {
        case 1: return (row[x / 8] >> (7 - x % 8)) & 1 ? 0 : 255; // 1 is black
        case 8: return row[x];
        case 16: return (Endian::be16(row + x * 2) + 128) / 257;
        default: {
            const uint32_t bits = Endian::be32(row + x * 4);
            float f;
            std::memcpy(&f, &bits, 4);
            const double v = std::pow(std::clamp(double(f), 0.0, 1.0), 1 / 2.2);
            return int(std::lround(v * 255));
        }
        }
    };

    const bool alpha = info->hasAlpha && wanted > base;
    const uint64_t colorLength = layout->colorModeSize;
    const uint8_t *palette = (mode == Indexed && colorLength >= 768 && layout->colorMode + 768 <= n) ? p + layout->colorMode : nullptr;
    std::vector<uint8_t> rgba;
    try {
        rgba.resize(size_t(width * height * 4));
    } catch (const std::bad_alloc &) {
        return fail("PSD 이미지 메모리를 확보할 수 없습니다.");
    }
    uint8_t *dst = rgba.data();
    for (uint64_t y = 0; y < height; ++y) {
        for (uint64_t x = 0; x < width; ++x, dst += 4) {
            int r, g, b;
            if (mode == Rgb) {
                r = sample(0, x, y); g = sample(1, x, y); b = sample(2, x, y);
            } else if (mode == Cmyk) {
                // Photoshop stores CMYK inverted: 255 is no ink.
                const int k = sample(3, x, y);
                r = sample(0, x, y) * k / 255; g = sample(1, x, y) * k / 255; b = sample(2, x, y) * k / 255;
            } else if (mode == Indexed && palette) {
                const int i = sample(0, x, y);
                r = palette[i]; g = palette[256 + i]; b = palette[512 + i];
            } else {
                r = g = b = sample(0, x, y);
            }
            int a = 255;
            if (alpha) {
                a = sample(base, x, y);
                // The composite is matted against white; recover the color.
                if (a > 0 && a < 255) {
                    auto unmatte = [a](int c) { return std::clamp((c * 255 - 255 * (255 - a)) / a, 0, 255); };
                    r = unmatte(r); g = unmatte(g); b = unmatte(b);
                }
            }
            dst[0] = uint8_t(r); dst[1] = uint8_t(g); dst[2] = uint8_t(b); dst[3] = uint8_t(a);
        }
    }
    return rgba;
}

} // namespace Psd

namespace CodecImpl {

std::optional<Codec::Header> psdHeader(const Bytes &bytes) {
    const auto info = Psd::probe(bytes);
    if (!info || tooLarge(uint64_t(info->width), uint64_t(info->height))) return std::nullopt;
    Codec::Header h;
    h.width = info->width;
    h.height = info->height;
    h.hasAlpha = info->hasAlpha;
    h.format = info->psb ? "PSB" : "PSD";
    return h;
}

Picture psdDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    if (options.frame > 0) {
        error = missingFrame(options.frame);
        return out;
    }
    Psd::Info info;
    const std::vector<uint8_t> rgba = Psd::read(bytes, info, &error);
    if (rgba.empty()) return out;
    out.image = fromRgba(rgba.data(), info.width, info.height, size_t(info.width) * 4);
    const Bytes icc = Psd::iccProfile(bytes);
    out.icc.assign(icc.data(), icc.data() + icc.size());
    return out;
}

} // namespace CodecImpl
