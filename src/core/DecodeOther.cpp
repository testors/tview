#include "CodecFormats.h"
#include "Errors.h"

#include <wx/log.h>
#include <wx/mstream.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace CodecImpl {
namespace {

// ---- PNM (P1–P6). wxImage's handler lacks the bitmap variants and 16-bit samples.

struct PnmHeader {
    int type = 0; // 1–6
    uint32_t width = 0, height = 0, maxValue = 1;
    size_t data = 0;
};

bool isSpace(uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

struct PnmReader {
    const uint8_t *p;
    size_t n, pos;
    void skip() {
        while (pos < n) {
            if (p[pos] == '#') {
                while (pos < n && p[pos] != '\n' && p[pos] != '\r') ++pos;
            } else if (isSpace(p[pos])) {
                ++pos;
            } else {
                break;
            }
        }
    }
    bool number(uint32_t &value) {
        skip();
        if (pos >= n || p[pos] < '0' || p[pos] > '9') return false;
        uint64_t v = 0;
        while (pos < n && p[pos] >= '0' && p[pos] <= '9') {
            v = v * 10 + uint64_t(p[pos++] - '0');
            if (v > 0xFFFFFFFFu) return false;
        }
        value = uint32_t(v);
        return true;
    }
};

std::optional<PnmHeader> pnmParse(const Bytes &bytes) {
    const uint8_t *p = bytes.data();
    if (bytes.size() < 3 || p[0] != 'P' || p[1] < '1' || p[1] > '6' || !isSpace(p[2])) return std::nullopt;
    PnmHeader h;
    h.type = p[1] - '0';
    PnmReader reader{p, bytes.size(), 2};
    if (!reader.number(h.width) || !reader.number(h.height)) return std::nullopt;
    if (h.type != 1 && h.type != 4 && (!reader.number(h.maxValue) || h.maxValue == 0 || h.maxValue > 65535)) return std::nullopt;
    // One whitespace character separates the header from binary data.
    if (reader.pos >= bytes.size() || !isSpace(p[reader.pos])) return std::nullopt;
    h.data = reader.pos + 1;
    if (tooLarge(h.width, h.height)) return std::nullopt;
    // Headers written as text on Windows end in CR LF (wxImage's PNM handler does this). Like wxImage's
    // reader, the LF belongs to the header, unless without it the data would be one byte short.
    if (h.type >= 4 && p[reader.pos] == '\r' && h.data < bytes.size() && p[h.data] == '\n') {
        const uint64_t samples = uint64_t(h.width) * h.height * (h.type == 6 ? 3 : 1) * (h.maxValue > 255 ? 2 : 1);
        const uint64_t needed = h.type == 4 ? (uint64_t(h.width) + 7) / 8 * h.height : samples;
        if (bytes.size() - h.data - 1 >= needed) ++h.data;
    }
    return h;
}

// ---- Formats read by wxImage handlers

wxBitmapType wxTypeFor(const Bytes &bytes, Codec::Kind kind) {
    if (kind == Codec::Kind::Bmp) return wxBITMAP_TYPE_BMP;
    if (kind == Codec::Kind::Ico) return bytes.size() > 2 && bytes[2] == 2 ? wxBITMAP_TYPE_CUR : wxBITMAP_TYPE_ICO;
    if (bytes.size() > 2 && bytes[0] == 0x0A && bytes[2] == 1) return wxBITMAP_TYPE_PCX;
    if (bytes.startsWith("FORM", 4)) return wxBITMAP_TYPE_IFF;
    if (bytes.startsWith("/* XPM */", 9)) return wxBITMAP_TYPE_XPM;
    return wxBITMAP_TYPE_TGA;
}

const char *formatName(wxBitmapType type) {
    switch (type) {
    case wxBITMAP_TYPE_BMP: return "BMP";
    case wxBITMAP_TYPE_ICO: return "ICO";
    case wxBITMAP_TYPE_CUR: return "CUR";
    case wxBITMAP_TYPE_PCX: return "PCX";
    case wxBITMAP_TYPE_IFF: return "IFF";
    case wxBITMAP_TYPE_XPM: return "XPM";
    default: return "TGA";
    }
}

wxImage wxLoad(const Bytes &bytes, wxBitmapType type) {
    // Handlers are not all thread-safe (XPM looks colors up in wxTheColourDatabase); these formats are rare.
    static std::mutex serial;
    std::lock_guard<std::mutex> guard(serial);
    wxLogNull quiet; // handlers report failures through wxLog, which would show a dialog
    wxMemoryInputStream stream(bytes.data(), bytes.size());
    wxImage image;
    // Index -1 lets the icon handler pick its largest, deepest image.
    if (!image.LoadFile(stream, type, -1)) return wxImage();
    normalizeAlpha(image);
    return image;
}

// Sizes from the headers of the formats that can be large, so the limit holds before decoding.
bool headerSize(const Bytes &bytes, wxBitmapType type, int &width, int &height, bool &alpha) {
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    if (type == wxBITMAP_TYPE_BMP && n >= 30) {
        const uint32_t dib = Endian::le32(p + 14);
        if (dib == 12) {
            width = Endian::le16(p + 18);
            height = Endian::le16(p + 20);
            alpha = false;
        } else {
            width = int32_t(Endian::le32(p + 18));
            height = std::abs(int32_t(Endian::le32(p + 22))); // negative heights store rows top-down
            alpha = Endian::le16(p + 28) == 32;
        }
        return true;
    }
    if (type == wxBITMAP_TYPE_TGA && n >= 18) {
        width = Endian::le16(p + 12);
        height = Endian::le16(p + 14);
        alpha = (p[17] & 0x0F) != 0;
        return true;
    }
    if (type == wxBITMAP_TYPE_PCX && n >= 12) {
        width = int(Endian::le16(p + 8)) - Endian::le16(p + 4) + 1;
        height = int(Endian::le16(p + 10)) - Endian::le16(p + 6) + 1;
        alpha = false;
        return true;
    }
    return false;
}

} // namespace

std::optional<Codec::Header> pnmHeader(const Bytes &bytes) {
    const auto pnm = pnmParse(bytes);
    if (!pnm) return std::nullopt;
    Codec::Header h;
    h.width = int(pnm->width);
    h.height = int(pnm->height);
    h.format = "PNM";
    return h;
}

Picture pnmDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    const auto pnm = pnmParse(bytes);
    if (!pnm) {
        error = K("PNM 파일을 읽을 수 없습니다.");
        return out;
    }
    if (options.frame > 0) {
        error = missingFrame(options.frame);
        return out;
    }
    const size_t width = pnm->width, height = pnm->height, pixels = width * height;
    const int channels = pnm->type == 3 || pnm->type == 6 ? 3 : 1;
    const uint32_t max = pnm->maxValue;
    wxImage image(int(width), int(height), true);
    if (!image.IsOk()) {
        error = K("이미지 메모리를 확보할 수 없습니다.");
        return out;
    }
    uint8_t *dst = image.GetData();
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    auto scale = [max](uint32_t v) { return uint8_t((std::min(v, max) * 255 + max / 2) / max); };
    auto put = [&](size_t i, uint8_t v) {
        if (channels == 3) dst[i] = v;
        else dst[i * 3] = dst[i * 3 + 1] = dst[i * 3 + 2] = v;
    };
    const size_t samples = pixels * size_t(channels);
    bool complete = true;
    if (pnm->type == 4) {
        const size_t rowBytes = (width + 7) / 8;
        complete = pnm->data <= n && rowBytes * height <= n - pnm->data;
        for (size_t y = 0; y < height && complete; ++y)
            for (size_t x = 0; x < width; ++x)
                put(y * width + x, (p[pnm->data + y * rowBytes + x / 8] >> (7 - x % 8)) & 1 ? 0 : 255);
    } else if (pnm->type >= 5) {
        const size_t sampleBytes = max > 255 ? 2 : 1;
        complete = pnm->data <= n && samples * sampleBytes <= n - pnm->data;
        for (size_t i = 0; i < samples && complete; ++i) {
            const uint8_t *s = p + pnm->data + i * sampleBytes;
            put(i, scale(sampleBytes == 2 ? Endian::be16(s) : *s));
        }
    } else {
        PnmReader reader{p, n, pnm->data - 1};
        for (size_t i = 0; i < samples; ++i) {
            uint32_t v = 0;
            if (pnm->type == 1) {
                // Bits need no separators.
                reader.skip();
                if (reader.pos >= n || (p[reader.pos] != '0' && p[reader.pos] != '1')) {
                    complete = false;
                    break;
                }
                put(i, p[reader.pos++] == '1' ? 0 : 255);
                continue;
            }
            if (!reader.number(v)) {
                complete = false;
                break;
            }
            put(i, scale(v));
        }
    }
    if (!complete) {
        error = K("PNM 파일이 잘려 있습니다.");
        return out;
    }
    out.image = image;
    return out;
}

std::optional<Codec::Header> wxHeader(const Bytes &bytes, Codec::Kind kind) {
    const wxBitmapType type = wxTypeFor(bytes, kind);
    Codec::Header h;
    h.format = formatName(type);
    if (headerSize(bytes, type, h.width, h.height, h.hasAlpha))
        return tooLarge(uint64_t(std::max(0, h.width)), uint64_t(std::max(0, h.height))) ? std::nullopt : std::optional(h);
    // Icons, IFF and XPM are small; decoding is the simplest way to learn their size.
    const wxImage image = wxLoad(bytes, type);
    if (!image.IsOk()) return std::nullopt;
    h.width = image.GetWidth();
    h.height = image.GetHeight();
    h.hasAlpha = image.HasAlpha();
    return h;
}

Picture wxDecode(const Bytes &bytes, Codec::Kind kind, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    if (options.frame > 0) {
        error = missingFrame(options.frame);
        return out;
    }
    const wxBitmapType type = wxTypeFor(bytes, kind);
    int width = 0, height = 0;
    bool alpha = false;
    if (headerSize(bytes, type, width, height, alpha) && tooLarge(uint64_t(std::max(0, width)), uint64_t(std::max(0, height)))) {
        error = K("이미지가 너무 큽니다.");
        return out;
    }
    out.image = wxLoad(bytes, type);
    if (!out.image.IsOk()) error = K("이미지를 읽을 수 없습니다.");
    return out;
}

} // namespace CodecImpl
