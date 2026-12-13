#include "Apng.h"
#include "CodecFormats.h"
#include "Errors.h"
#include "Exif.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <zlib.h>

#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include <lodepng.h>
}

namespace CodecImpl {
namespace {

const char signature[] = "\x89PNG\r\n\x1a\n";

// Calls `visit(type, data, length)` for each chunk until it returns false or IEND.
template <typename Visit> void eachChunk(const Bytes &bytes, Visit visit) {
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    if (!bytes.startsWith(signature, 8)) return;
    size_t pos = 8;
    for (int guard = 0; guard < 1000000 && pos + 12 <= n; ++guard) {
        const uint64_t length = Endian::be32(p + pos);
        if (length > n - pos - 12) return;
        const char *type = reinterpret_cast<const char *>(p + pos + 4);
        if (std::memcmp(type, "IEND", 4) == 0 || !visit(type, p + pos + 8, size_t(length))) return;
        pos += 12 + size_t(length);
    }
}

std::vector<uint8_t> inflateBounded(const uint8_t *data, size_t size, size_t limit) {
    z_stream z{};
    if (inflateInit(&z) != Z_OK) return {};
    std::vector<uint8_t> out(std::min<size_t>(size * 4 + 1024, limit));
    z.next_in = const_cast<Bytef *>(data);
    z.avail_in = uInt(std::min<size_t>(size, 1u << 30));
    int status = Z_OK;
    size_t produced = 0;
    while (status == Z_OK) {
        if (produced == out.size()) {
            if (out.size() >= limit) break;
            out.resize(std::min(out.size() * 2, limit));
        }
        z.next_out = out.data() + produced;
        z.avail_out = uInt(out.size() - produced);
        status = inflate(&z, Z_NO_FLUSH);
        produced = out.size() - z.avail_out;
    }
    inflateEnd(&z);
    if (status != Z_STREAM_END) return {};
    out.resize(produced);
    return out;
}

struct State {
    LodePNGState state;
    State() { lodepng_state_init(&state); }
    ~State() { lodepng_state_cleanup(&state); }
    State(const State &) = delete;
    State &operator=(const State &) = delete;
};

} // namespace

std::vector<uint8_t> pngIccProfile(const Bytes &bytes) {
    std::vector<uint8_t> icc;
    eachChunk(bytes, [&](const char *type, const uint8_t *data, size_t length) {
        if (std::memcmp(type, "IDAT", 4) == 0) return false;
        if (std::memcmp(type, "iCCP", 4) != 0) return true;
        // Profile name, NUL, compression method, then the zlib stream.
        const uint8_t *nul = static_cast<const uint8_t *>(std::memchr(data, 0, std::min<size_t>(length, 80)));
        if (nul && size_t(nul - data) + 2 < length) {
            const size_t start = size_t(nul - data) + 2;
            icc = inflateBounded(data + start, length - start, 64u << 20);
        }
        return false;
    });
    return icc;
}

std::vector<std::pair<wxString, wxString>> pngText(const Bytes &bytes) {
    std::vector<std::pair<wxString, wxString>> out;
    eachChunk(bytes, [&](const char *type, const uint8_t *data, size_t length) {
        const bool text = std::memcmp(type, "tEXt", 4) == 0, compressed = std::memcmp(type, "zTXt", 4) == 0;
        const bool international = std::memcmp(type, "iTXt", 4) == 0;
        if (!text && !compressed && !international) return true;
        const uint8_t *nul = static_cast<const uint8_t *>(std::memchr(data, 0, std::min<size_t>(length, 80)));
        if (!nul) return true;
        const wxString key(reinterpret_cast<const char *>(data), wxConvISO8859_1, size_t(nul - data));
        size_t pos = size_t(nul - data) + 1;
        if (text) {
            out.push_back({key, wxString(reinterpret_cast<const char *>(data + pos), wxConvISO8859_1, length - pos)});
        } else if (compressed) {
            if (pos + 1 > length) return true;
            const std::vector<uint8_t> value = inflateBounded(data + pos + 1, length - pos - 1, 1u << 20);
            out.push_back({key, wxString(reinterpret_cast<const char *>(value.data()), wxConvISO8859_1, value.size())});
        } else {
            // Compression flag and method, language tag, translated keyword, then UTF-8 text.
            if (pos + 2 > length) return true;
            const bool deflated = data[pos] == 1;
            pos += 2;
            for (int skip = 0; skip < 2; ++skip) {
                const uint8_t *end = static_cast<const uint8_t *>(std::memchr(data + pos, 0, length - pos));
                if (!end) return true;
                pos = size_t(end - data) + 1;
            }
            std::vector<uint8_t> value(data + pos, data + length);
            if (deflated) value = inflateBounded(data + pos, length - pos, 1u << 20);
            out.push_back({key, wxString::FromUTF8(reinterpret_cast<const char *>(value.data()), value.size())});
        }
        return true;
    });
    return out;
}

std::vector<uint8_t> pngRgba(const uint8_t *data, size_t size, unsigned &width, unsigned &height, bool ignoreCrc) {
    State s;
    s.state.info_raw.colortype = LCT_RGBA;
    s.state.info_raw.bitdepth = 8;
    s.state.decoder.ignore_crc = ignoreCrc;
    s.state.decoder.read_text_chunks = 0;
    s.state.decoder.remember_unknown_chunks = 0;
    if (lodepng_inspect(&width, &height, &s.state, data, size) || tooLarge(width, height)) return {};
    unsigned char *pixels = nullptr;
    const unsigned status = lodepng_decode(&pixels, &width, &height, &s.state, data, size);
    std::vector<uint8_t> out;
    if (!status && pixels) out.assign(pixels, pixels + size_t(width) * height * 4);
    std::free(pixels);
    return out;
}

std::optional<Codec::Header> pngHeader(const Bytes &bytes) {
    const uint8_t *p = bytes.data();
    if (bytes.size() < 33 || !bytes.startsWith(signature, 8) || std::memcmp(p + 12, "IHDR", 4) != 0) return std::nullopt;
    Codec::Header h;
    const uint32_t width = Endian::be32(p + 16), height = Endian::be32(p + 20);
    if (tooLarge(width, height)) return std::nullopt;
    h.width = int(width);
    h.height = int(height);
    const int colorType = p[25];
    h.hasAlpha = colorType == 4 || colorType == 6;
    eachChunk(bytes, [&](const char *type, const uint8_t *, size_t) {
        if (std::memcmp(type, "tRNS", 4) == 0) h.hasAlpha = true;
        return std::memcmp(type, "IDAT", 4) != 0;
    });
    if (ApngDecoder::declaredFrames(bytes) > 1)
        if (const auto apng = ApngDecoder::open(bytes)) h.frames = std::max(1, apng->count());
    h.format = "PNG";
    h.orientation = Exif::read(bytes).orientation;
    return h;
}

Picture pngDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    if (options.frame > 0) {
        auto apng = ApngDecoder::open(bytes);
        const uint8_t *canvas = apng && options.frame < apng->count() ? apng->frame(options.frame) : nullptr;
        if (!canvas) {
            error = apng && options.frame < apng->count() ? K("애니메이션 PNG 프레임을 읽을 수 없습니다.") : missingFrame(options.frame);
            return out;
        }
        out.image = fromRgba(canvas, apng->width(), apng->height(), size_t(apng->width()) * 4);
        out.icc = pngIccProfile(bytes);
        return out;
    }
    State s;
    unsigned width = 0, height = 0;
    if (lodepng_inspect(&width, &height, &s.state, bytes.data(), bytes.size())) {
        error = K("PNG 파일을 읽을 수 없습니다.");
        return out;
    }
    if (tooLarge(width, height)) {
        error = K("이미지가 너무 큽니다.");
        return out;
    }
    const bool alpha = lodepng_can_have_alpha(&s.state.info_png.color);
    s.state.info_raw.colortype = alpha ? LCT_RGBA : LCT_RGB;
    s.state.info_raw.bitdepth = 8;
    s.state.decoder.read_text_chunks = 0;
    s.state.decoder.remember_unknown_chunks = 0;
    unsigned char *pixels = nullptr;
    const unsigned status = lodepng_decode(&pixels, &width, &height, &s.state, bytes.data(), bytes.size());
    if (status || !pixels) {
        std::free(pixels);
        error = K("PNG 파일을 읽을 수 없습니다.");
        return out;
    }
    if (alpha) {
        out.image = fromRgba(pixels, int(width), int(height), size_t(width) * 4);
    } else {
        out.image = wxImage(int(width), int(height), false);
        if (out.image.IsOk()) std::memcpy(out.image.GetData(), pixels, size_t(width) * height * 3);
    }
    std::free(pixels);
    if (!out.image.IsOk()) {
        error = K("이미지 메모리를 확보할 수 없습니다.");
        return out;
    }
    if (s.state.info_png.iccp_defined && s.state.info_png.iccp_profile)
        out.icc.assign(s.state.info_png.iccp_profile, s.state.info_png.iccp_profile + s.state.info_png.iccp_profile_size);
    out.orientation = Exif::read(bytes).orientation;
    return out;
}

} // namespace CodecImpl
