#include "Psd.h"
#include "CodecFormats.h"
#include "Errors.h"
#include "PsdInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <zlib.h>

namespace Psd {
namespace Internal {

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

bool inflateBytes(const uint8_t *src, uint64_t length, uint8_t *dst, uint64_t wanted) {
    if (wanted == 0) return true;
    if (!src || length == 0) return false;
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) return false;
    uint64_t inPos = 0, outPos = 0;
    constexpr uint64_t kChunk = uint64_t(std::numeric_limits<uInt>::max());
    int status = Z_OK;
    while (status == Z_OK) {
        if (zs.avail_in == 0 && inPos < length) {
            const uInt chunk = uInt(std::min<uint64_t>(length - inPos, kChunk));
            zs.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(src + inPos));
            zs.avail_in = chunk;
            inPos += chunk;
        }
        if (zs.avail_out == 0 && outPos < wanted) {
            const uInt chunk = uInt(std::min<uint64_t>(wanted - outPos, kChunk));
            zs.next_out = reinterpret_cast<Bytef *>(dst + outPos);
            zs.avail_out = chunk;
            outPos += chunk;
        }
        status = inflate(&zs, Z_NO_FLUSH);
        if (status == Z_STREAM_END) break;
        if (status != Z_OK) {
            inflateEnd(&zs);
            return false;
        }
        if (zs.avail_out == 0 && outPos == wanted) {
            // Drain any trailing checksum bytes if present, or accept complete output.
            uint8_t sink[16];
            zs.next_out = sink;
            zs.avail_out = sizeof sink;
            const int tail = inflate(&zs, Z_SYNC_FLUSH);
            const bool done = (tail == Z_STREAM_END || tail == Z_OK || tail == Z_BUF_ERROR) && zs.avail_out == sizeof sink;
            inflateEnd(&zs);
            return done;
        }
        if (zs.avail_in == 0 && inPos == length) break;
    }
    const uint64_t produced = outPos - zs.avail_out;
    inflateEnd(&zs);
    return status == Z_STREAM_END && produced == wanted;
}

void unpredictRow(uint8_t *row, uint64_t width, int depth, std::vector<uint8_t> &scratch) {
    if (width <= 1) return;
    if (depth == 8) {
        uint8_t acc = row[0];
        for (uint64_t x = 1; x < width; ++x) {
            acc = uint8_t(acc + row[x]);
            row[x] = acc;
        }
    } else if (depth == 16) {
        uint16_t acc = Endian::be16(row);
        for (uint64_t x = 1; x < width; ++x) {
            acc = uint16_t(acc + Endian::be16(row + x * 2));
            row[x * 2] = uint8_t(acc >> 8);
            row[x * 2 + 1] = uint8_t(acc & 0xFF);
        }
    } else if (depth == 32) {
        const uint64_t rowBytes = width * 4;
        uint8_t acc = row[0];
        for (uint64_t i = 1; i < rowBytes; ++i) {
            acc = uint8_t(acc + row[i]);
            row[i] = acc;
        }
        scratch.resize(size_t(rowBytes));
        for (uint64_t x = 0; x < width; ++x) {
            scratch[size_t(x * 4 + 0)] = row[x];
            scratch[size_t(x * 4 + 1)] = row[width + x];
            scratch[size_t(x * 4 + 2)] = row[width * 2 + x];
            scratch[size_t(x * 4 + 3)] = row[width * 3 + x];
        }
        std::memcpy(row, scratch.data(), size_t(rowBytes));
    }
}

bool decompressChannel(const uint8_t *src, uint64_t length, uint64_t width, uint64_t height, int depth, bool psb,
                       std::vector<uint8_t> &out) {
    out.clear();
    if (width == 0 || height == 0) return true;
    if (width > 300000 || height > 300000 || width * height > kMaxPixels) return false;
    if (!src || length < 2) return false;
    const uint64_t rowBytes = depth == 1 ? (width + 7) / 8 : width * uint64_t(depth / 8);
    if (rowBytes == 0 || height > kMaxPixels * 16 / rowBytes) return false;
    const uint64_t totalBytes = rowBytes * height;
    const int compression = Endian::be16(src);
    const uint8_t *payload = src + 2;
    const uint64_t payloadLen = length - 2;
    try {
        out.resize(size_t(totalBytes));
    } catch (const std::bad_alloc &) {
        return false;
    }
    if (compression == 0) {
        if (payloadLen < totalBytes) return false;
        std::memcpy(out.data(), payload, size_t(totalBytes));
        return true;
    }
    if (compression == 1) {
        const uint64_t countSize = psb ? 4 : 2;
        if (height > payloadLen / countSize) return false;
        uint64_t pos = height * countSize;
        for (uint64_t y = 0; y < height; ++y) {
            const uint64_t rowLen = psb ? Endian::be32(payload + y * 4) : Endian::be16(payload + y * 2);
            if (pos > payloadLen || rowLen > payloadLen - pos || !unpackBits(payload + pos, rowLen, out.data() + y * rowBytes, rowBytes))
                return false;
            pos += rowLen;
        }
        return true;
    }
    if (compression == 2 || compression == 3) {
        if (!inflateBytes(payload, payloadLen, out.data(), totalBytes)) return false;
        if (compression == 3) {
            if (depth != 8 && depth != 16 && depth != 32) return false;
            std::vector<uint8_t> scratch;
            for (uint64_t y = 0; y < height; ++y) unpredictRow(out.data() + y * rowBytes, width, depth, scratch);
        }
        return true;
    }
    return false;
}

uint8_t sampleToByte(const uint8_t *row, uint64_t x, int depth, bool linear32) {
    switch (depth) {
    case 1: return (row[x / 8] >> (7 - x % 8)) & 1 ? 0 : 255; // 1 is black
    case 8: return row[x];
    case 16: return uint8_t((Endian::be16(row + x * 2) + 128) / 257);
    default: {
        const uint32_t bits = Endian::be32(row + x * 4);
        float f;
        std::memcpy(&f, &bits, 4);
        if (!std::isfinite(f)) f = 0.0f;
        const double clamped = std::clamp(double(f), 0.0, 1.0);
        const double v = linear32 ? clamped : std::pow(clamped, 1.0 / 2.2);
        return uint8_t(std::clamp<long>(std::lround(v * 255.0), 0, 255));
    }
    }
}

void targetSize(const Info &info, int longestEdge, int &outW, int &outH) {
    outW = info.width;
    outH = info.height;
    if (longestEdge > 0) Codec::scaledToLongestEdge(outW, outH, longestEdge);
}

} // namespace Internal

using namespace Internal;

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

bool hasRealMergedData(const Bytes &bytes) {
    const auto layout = sections(bytes);
    const auto blocks = layout ? resources(bytes, *layout) : std::nullopt;
    if (!blocks) return true;
    for (const Resource &r : *blocks)
        if (r.signature == "8BIM" && r.id == 1057 && r.size >= 5) return bytes[size_t(r.data + 4)] != 0;
    return true;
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
    std::vector<uint8_t> zipBuffer;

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
    } else if (compression == 2 || compression == 3) {
        if (compression == 3 && depth != 8 && depth != 16 && depth != 32) return fail("PSD 합성 이미지의 압축을 풀 수 없습니다.");
        const uint64_t needed = planeBytes * uint64_t(wanted);
        try {
            zipBuffer.resize(size_t(needed));
        } catch (const std::bad_alloc &) {
            return fail("PSD 이미지 메모리를 확보할 수 없습니다.");
        }
        if (pos > n || !inflateBytes(p + pos, n - pos, zipBuffer.data(), needed))
            return fail("PSD 합성 이미지의 압축을 풀 수 없습니다.");
        if (compression == 3) {
            std::vector<uint8_t> scratch;
            for (int c = 0; c < wanted; ++c)
                for (uint64_t y = 0; y < height; ++y)
                    unpredictRow(zipBuffer.data() + uint64_t(c) * planeBytes + y * rowBytes, width, depth, scratch);
        }
        for (int c = 0; c < wanted; ++c) planes[size_t(c)] = zipBuffer.data() + uint64_t(c) * planeBytes;
    } else {
        return fail("지원하지 않는 PSD 압축 방식입니다.");
    }

    auto sample = [&](int c, uint64_t x, uint64_t y) -> int {
        return sampleToByte(planes[size_t(c)] + y * rowBytes, x, depth, false);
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
    // When Photoshop saved the file without "Maximize Compatibility", synthesize from layers.
    if (!Psd::hasRealMergedData(bytes)) {
        if (const auto doc = Psd::parse(bytes); doc && !doc->layers.empty()) {
            const Psd::Composite comp = Psd::compose(bytes, *doc, doc->defaultVisibility(), options.longestEdge);
            if (comp.image.IsOk()) {
                out.image = comp.image;
                return out; // ICC already converted by Psd::compose
            }
        }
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
