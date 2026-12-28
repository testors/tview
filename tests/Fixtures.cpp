#include "Fixtures.h"
#include "core/Bytes.h"

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/mstream.h>
#include <archive.h>
#include <archive_entry.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <zlib.h>

namespace Fixtures {
using namespace Endian;

wxImage solid(int width, int height, const wxColour &color, bool alpha) {
    wxImage image(width, height);
    image.SetRGB(wxRect(0, 0, width, height), color.Red(), color.Green(), color.Blue());
    if (alpha) {
        image.InitAlpha();
        std::memset(image.GetAlpha(), color.Alpha(), size_t(width) * height);
    }
    return image;
}

static Data save(const wxImage &image, wxBitmapType type) {
    wxMemoryOutputStream out;
    image.SaveFile(out, type);
    Data bytes(out.GetSize());
    out.CopyTo(bytes.data(), bytes.size());
    return bytes;
}

Data pngOf(const wxImage &image) { return save(image, wxBITMAP_TYPE_PNG); }
Data png(int width, int height, const wxColour &color) { return pngOf(solid(width, height, color, color.Alpha() != 255)); }

Data jpegOf(const wxImage &image, int quality) {
    wxImage copy = image;
    copy.SetOption(wxIMAGE_OPTION_QUALITY, quality);
    return save(copy, wxBITMAP_TYPE_JPEG);
}

wxString write(const wxString &folder, const wxString &name, const Data &bytes) {
    const wxString path = folder + wxFileName::GetPathSeparator() + name;
    wxFile file(path, wxFile::write);
    if (!bytes.empty()) file.Write(bytes.data(), bytes.size());
    return path;
}

wxString writeImage(const wxString &folder, const wxString &name, int width, int height, const wxColour &color) {
    return write(folder, name, png(width, height, color));
}

void writeZip(const wxString &path, const std::vector<std::pair<wxString, Data>> &entries) {
    archive *a = archive_write_new();
    archive_write_set_format_zip(a);
#ifdef __WINDOWS__
    // UTF-8 names with the UTF-8 flag. Otherwise libarchive on Windows converts names to the OEM code
    // page and drops entries it cannot convert, such as Hangul on an English system. Elsewhere the
    // option would convert through the locale, which fails in the C locale; without it the UTF-8
    // bytes are written as they are.
    archive_write_set_format_option(a, "zip", "hdrcharset", "UTF-8");
    archive_write_open_filename_w(a, path.wc_str());
#else
    archive_write_open_filename(a, path.fn_str());
#endif
    for (const auto &entry : entries) {
        archive_entry *e = archive_entry_new();
        archive_entry_set_pathname_utf8(e, entry.first.utf8_str());
        archive_entry_set_size(e, la_int64_t(entry.second.size()));
        archive_entry_set_filetype(e, AE_IFREG);
        archive_entry_set_perm(e, 0644);
        archive_entry_set_mtime(e, 1700000000, 0);
        archive_write_header(a, e);
        archive_write_data(a, entry.second.data(), entry.second.size());
        archive_entry_free(e);
    }
    archive_write_close(a);
    archive_write_free(a);
}

static void append(Data &out, const char *text, size_t length) { out.insert(out.end(), text, text + length); }
static void append(Data &out, const Data &more) { out.insert(out.end(), more.begin(), more.end()); }

Data gif(const std::vector<int> &delays, int loops) {
    Data out;
    append(out, "GIF89a", 6);
    putLe16(out, 1);
    putLe16(out, 1);
    append(out, "\x80\x00\x00", 3);                 // global table of 2 colors
    append(out, "\xff\x00\x00\x00\x00\xff", 6);     // red, blue
    if (loops >= 0) {
        append(out, "\x21\xff\x0bNETSCAPE2.0\x03\x01", 16);
        putLe16(out, uint16_t(loops));
        out.push_back(0);
    }
    for (size_t i = 0; i < delays.size(); ++i) {
        append(out, "\x21\xf9\x04\x00", 4);
        putLe16(out, uint16_t(delays[i]));
        append(out, "\x00\x00", 2);
        out.push_back(0x2c);
        putLe16(out, 0);
        putLe16(out, 0);
        putLe16(out, 1);
        putLe16(out, 1);
        out.push_back(0);
        // One pixel of color index i % 2: LZW codes clear, index, end at 3 bits.
        append(out, i % 2 == 0 ? "\x02\x02\x44\x01\x00" : "\x02\x02\x4c\x01\x00", 5);
    }
    out.push_back(0x3b);
    return out;
}

static void chunk(Data &out, const char *type, const Data &data) {
    putBe32(out, uint32_t(data.size()));
    const size_t start = out.size();
    append(out, type, 4);
    append(out, data);
    putBe32(out, uint32_t(crc32(0, out.data() + start, uInt(data.size() + 4))));
}

static Data idat(const Data &png) {
    Data data;
    size_t pos = 8;
    while (pos + 12 <= png.size()) {
        const uint32_t length = be32(png.data() + pos);
        if (std::memcmp(png.data() + pos + 4, "IDAT", 4) == 0) data.insert(data.end(), png.begin() + long(pos + 8), png.begin() + long(pos + 8 + length));
        pos += 12 + length;
    }
    return data;
}

Data apng(const std::vector<wxColour> &colors, const std::vector<int> &delays, int width, int height) {
    const Data first = png(width, height, colors.at(0));
    Data out(first.begin(), first.begin() + 8);
    out.insert(out.end(), first.begin() + 8, first.begin() + 33); // IHDR
    Data control;
    putBe32(control, uint32_t(colors.size()));
    putBe32(control, 0);
    chunk(out, "acTL", control);
    uint32_t sequence = 0;
    for (size_t i = 0; i < colors.size(); ++i) {
        Data fc;
        putBe32(fc, sequence++);
        putBe32(fc, uint32_t(width));
        putBe32(fc, uint32_t(height));
        putBe32(fc, 0);
        putBe32(fc, 0);
        putBe16(fc, uint16_t(i < delays.size() ? delays[i] : 10));
        putBe16(fc, 100);
        fc.push_back(0);
        fc.push_back(0);
        chunk(out, "fcTL", fc);
        const Data data = idat(png(width, height, colors[i]));
        if (i == 0) {
            chunk(out, "IDAT", data);
        } else {
            Data fd;
            putBe32(fd, sequence++);
            append(fd, data);
            chunk(out, "fdAT", fd);
        }
    }
    chunk(out, "IEND", {});
    return out;
}

Data psd(int width, int height, const std::vector<uint32_t> &pixels, const Data &exif) {
    Data out;
    append(out, "8BPS", 4);
    putBe16(out, 1);
    out.insert(out.end(), 6, 0);
    putBe16(out, 4);
    putBe32(out, uint32_t(height));
    putBe32(out, uint32_t(width));
    putBe16(out, 8);
    putBe16(out, 3);
    putBe32(out, 0); // color mode data
    Data resources;
    if (!exif.empty()) {
        append(resources, "8BIM", 4);
        putBe16(resources, 1058);
        resources.push_back(0);
        resources.push_back(0); // empty name, padded to even
        putBe32(resources, uint32_t(exif.size()));
        append(resources, exif);
        if (exif.size() % 2) resources.push_back(0);
    }
    putBe32(out, uint32_t(resources.size()));
    append(out, resources);
    putBe32(out, 0); // layers
    putBe16(out, 0); // raw composite
    for (int shift : {16, 8, 0, 24})
        for (uint32_t pixel : pixels) out.push_back(uint8_t(pixel >> shift));
    return out;
}

namespace {

void putBe64(Data &out, uint64_t v) {
    putBe32(out, uint32_t(v >> 32));
    putBe32(out, uint32_t(v));
}

void putBeDouble(Data &out, double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, 8);
    putBe64(out, bits);
}

void putUnicode(Data &out, const wxString &text) {
    std::vector<uint16_t> units;
    for (wxUniChar c : text) {
        const uint32_t cp = c.GetValue();
        if (cp <= 0xFFFFu) {
            units.push_back(uint16_t(cp));
        } else {
            const uint32_t u = cp - 0x10000u;
            units.push_back(uint16_t(0xD800u | (u >> 10)));
            units.push_back(uint16_t(0xDC00u | (u & 0x3FFu)));
        }
    }
    putBe32(out, uint32_t(units.size()));
    for (uint16_t u : units) putBe16(out, u);
}

void putDescKey(Data &out, const char *key) {
    const size_t n = std::strlen(key);
    if (n == 4) {
        putBe32(out, 0);
        append(out, key, 4);
    } else {
        putBe32(out, uint32_t(n));
        append(out, key, n);
    }
}

void putTag(Data &out, const char *key, const Data &payload, bool psb, bool pad4) {
    append(out, "8BIM", 4);
    append(out, key, 4);
    const bool longKey = psb && (std::memcmp(key, "Lr16", 4) == 0 || std::memcmp(key, "Lr32", 4) == 0 || std::memcmp(key, "Layr", 4) == 0);
    if (longKey) putBe64(out, uint64_t(payload.size()));
    else putBe32(out, uint32_t(payload.size()));
    append(out, payload);
    const size_t align = pad4 ? 4 : 2;
    while (out.size() % align != 0) out.push_back(0);
}

Data packBitsRow(const uint8_t *row, size_t len) {
    Data out;
    size_t i = 0;
    while (i < len) {
        size_t run = 1;
        while (i + run < len && run < 128 && row[i + run] == row[i]) ++run;
        if (run >= 3) {
            out.push_back(uint8_t(int8_t(1 - int(run))));
            out.push_back(row[i]);
            i += run;
        } else {
            size_t lit = 1;
            while (i + lit < len && lit < 128) {
                if (i + lit + 2 < len && row[i + lit] == row[i + lit + 1] && row[i + lit] == row[i + lit + 2]) break;
                ++lit;
            }
            out.push_back(uint8_t(lit - 1));
            out.insert(out.end(), row + i, row + i + lit);
            i += lit;
        }
    }
    return out;
}

Data deflateBytes(const uint8_t *data, size_t len) {
    uLongf bound = compressBound(uLong(len));
    Data out(bound);
    if (compress2(out.data(), &bound, data, uLong(len), Z_DEFAULT_COMPRESSION) != Z_OK) return {};
    out.resize(bound);
    return out;
}

Data encodeSamples(const std::vector<uint8_t> &values, int depth, bool linear32) {
    Data out;
    if (depth == 8) return values;
    if (depth == 16) {
        out.reserve(values.size() * 2);
        for (uint8_t v : values) putBe16(out, uint16_t(v) * 257u);
        return out;
    }
    out.reserve(values.size() * 4);
    for (uint8_t v : values) {
        const float f = linear32 ? float(v) / 255.0f : float(std::pow(double(v) / 255.0, 2.2));
        uint32_t bits = 0;
        std::memcpy(&bits, &f, 4);
        putBe32(out, bits);
    }
    return out;
}

void predictRow(uint8_t *row, size_t width, int depth) {
    if (width <= 1) return;
    if (depth == 8) {
        for (size_t x = width - 1; x > 0; --x) row[x] = uint8_t(row[x] - row[x - 1]);
    } else if (depth == 16) {
        for (size_t x = width - 1; x > 0; --x) {
            const uint16_t cur = be16(row + x * 2);
            const uint16_t prev = be16(row + (x - 1) * 2);
            const uint16_t diff = uint16_t(cur - prev);
            row[x * 2] = uint8_t(diff >> 8);
            row[x * 2 + 1] = uint8_t(diff & 0xFF);
        }
    } else if (depth == 32) {
        const size_t rowBytes = width * 4;
        Data interleaved(rowBytes);
        for (size_t x = 0; x < width; ++x) {
            interleaved[x] = row[x * 4 + 0];
            interleaved[width + x] = row[x * 4 + 1];
            interleaved[width * 2 + x] = row[x * 4 + 2];
            interleaved[width * 3 + x] = row[x * 4 + 3];
        }
        for (size_t i = rowBytes - 1; i > 0; --i) interleaved[i] = uint8_t(interleaved[i] - interleaved[i - 1]);
        std::memcpy(row, interleaved.data(), rowBytes);
    }
}

Data compressChannelPlane(const Data &raw, size_t width, size_t height, int depth, int compression, bool psb) {
    Data out;
    putBe16(out, uint16_t(compression));
    if (width == 0 || height == 0) return out;
    const size_t rowBytes = width * size_t(depth / 8);
    if (compression == 0) {
        append(out, raw);
        return out;
    }
    if (compression == 1) {
        std::vector<Data> rows(height);
        for (size_t y = 0; y < height; ++y) rows[y] = packBitsRow(raw.data() + y * rowBytes, rowBytes);
        for (const Data &r : rows) {
            if (psb) putBe32(out, uint32_t(r.size()));
            else putBe16(out, uint16_t(r.size()));
        }
        for (const Data &r : rows) append(out, r);
        return out;
    }
    Data buf = raw;
    if (compression == 3)
        for (size_t y = 0; y < height; ++y) predictRow(buf.data() + y * rowBytes, width, depth);
    append(out, deflateBytes(buf.data(), buf.size()));
    return out;
}

Data solidColorDescriptor(const wxColour &c) {
    Data d;
    putBe32(d, 16); // descriptor version
    putUnicode(d, "");
    putDescKey(d, "null");
    putBe32(d, 1); // 1 item: Clr
    putDescKey(d, "Clr ");
    append(d, "Objc", 4);
    putUnicode(d, "");
    putDescKey(d, "RGBC");
    putBe32(d, 3);
    putDescKey(d, "Rd  "); append(d, "doub", 4); putBeDouble(d, double(c.Red()));
    putDescKey(d, "Grn "); append(d, "doub", 4); putBeDouble(d, double(c.Green()));
    putDescKey(d, "Bl  "); append(d, "doub", 4); putBeDouble(d, double(c.Blue()));
    return d;
}

Data effectsDescriptor(bool enabled) {
    Data d;
    putBe32(d, 0);  // objectEffectsVersion
    putBe32(d, 16); // descriptorVersion
    putUnicode(d, "");
    putDescKey(d, "null");
    putBe32(d, 2); // masterFXSwitch + DrSh
    putDescKey(d, "masterFXSwitch");
    append(d, "bool", 4);
    d.push_back(enabled ? 1 : 0);
    putDescKey(d, "DrSh");
    append(d, "Objc", 4);
    putUnicode(d, "");
    putDescKey(d, "DrSh");
    putBe32(d, 1);
    putDescKey(d, "enab");
    append(d, "bool", 4);
    d.push_back(enabled ? 1 : 0);
    return d;
}

} // namespace

Data layeredPsd(const PsdDocSpec &spec) {
    const int baseChannels = spec.mode == 3 ? 3 : spec.mode == 4 ? 4 : 1;
    const int docChannels = baseChannels + 1; // with alpha in merged image
    Data out;
    append(out, "8BPS", 4);
    putBe16(out, spec.psb ? 2 : 1);
    out.insert(out.end(), 6, 0);
    putBe16(out, uint16_t(docChannels));
    putBe32(out, uint32_t(spec.height));
    putBe32(out, uint32_t(spec.width));
    putBe16(out, uint16_t(spec.depth));
    putBe16(out, uint16_t(spec.mode));
    putBe32(out, 0); // color mode data

    // Image resources (resource 1057 when hasRealMergedData is false).
    Data resources;
    if (!spec.hasRealMergedData) {
        Data ver;
        putBe32(ver, 1);
        ver.push_back(0); // hasRealMergedData = false
        putUnicode(ver, "TView");
        putUnicode(ver, "TView");
        putBe32(ver, 1);
        append(resources, "8BIM", 4);
        putBe16(resources, 1057);
        resources.push_back(0);
        resources.push_back(0);
        putBe32(resources, uint32_t(ver.size()));
        append(resources, ver);
        if (ver.size() % 2) resources.push_back(0);
    }
    putBe32(out, uint32_t(resources.size()));
    append(out, resources);

    // Build Layer Info block.
    Data layerInfo;
    putBe16(layerInfo, uint16_t(spec.layers.size()));
    std::vector<Data> allChannelBlobs;

    for (const PsdLayerSpec &l : spec.layers) {
        const size_t lw = size_t(std::max(0, l.bounds.width));
        const size_t lh = size_t(std::max(0, l.bounds.height));
        const size_t pixCount = lw * lh;
        struct Ch { int16_t id; Data blob; };
        std::vector<Ch> channels;
        auto addColorPlane = [&](int16_t id, const std::vector<uint8_t> &vals, bool linear32) {
            const Data raw = encodeSamples(vals, spec.depth, linear32);
            channels.push_back({id, compressChannelPlane(raw, lw, lh, spec.depth, l.compression, spec.psb)});
        };
        if (l.hasAlphaChannel) {
            std::vector<uint8_t> alpha(pixCount, 255);
            for (size_t i = 0; i < std::min(pixCount, l.pixels.size()); ++i) alpha[i] = uint8_t(l.pixels[i] >> 24);
            addColorPlane(-1, alpha, true);
        }
        for (int c = 0; c < baseChannels; ++c) {
            std::vector<uint8_t> vals(pixCount, 0);
            for (size_t i = 0; i < std::min(pixCount, l.pixels.size()); ++i) {
                const uint32_t px = l.pixels[i];
                const uint8_t r = uint8_t(px >> 16), g = uint8_t(px >> 8), b = uint8_t(px);
                if (spec.mode == 3) vals[i] = c == 0 ? r : c == 1 ? g : b;
                else if (spec.mode == 4) vals[i] = c == 0 ? r : c == 1 ? g : c == 2 ? b : 255; // inverted CMYK with K=255 (no black)
                else vals[i] = r;
            }
            addColorPlane(int16_t(c), vals, false);
        }
        if (l.maskBounds) {
            const size_t mw = size_t(std::max(0, l.maskBounds->width));
            const size_t mh = size_t(std::max(0, l.maskBounds->height));
            std::vector<uint8_t> mv(mw * mh, l.maskDefault);
            for (size_t i = 0; i < std::min(mv.size(), l.maskPixels.size()); ++i) mv[i] = l.maskPixels[i];
            const Data raw = encodeSamples(mv, spec.depth, true);
            channels.push_back({-2, compressChannelPlane(raw, mw, mh, spec.depth, l.compression, spec.psb)});
        }

        // Layer record header.
        putBe32(layerInfo, uint32_t(l.bounds.y));
        putBe32(layerInfo, uint32_t(l.bounds.x));
        putBe32(layerInfo, uint32_t(l.bounds.y + l.bounds.height));
        putBe32(layerInfo, uint32_t(l.bounds.x + l.bounds.width));
        putBe16(layerInfo, uint16_t(channels.size()));
        for (const Ch &ch : channels) {
            putBe16(layerInfo, uint16_t(ch.id));
            if (spec.psb) putBe64(layerInfo, uint64_t(ch.blob.size()));
            else putBe32(layerInfo, uint32_t(ch.blob.size()));
            allChannelBlobs.push_back(ch.blob);
        }
        append(layerInfo, "8BIM", 4);
        const uint32_t recordBlend = l.sectionType == 1 || l.sectionType == 2 ? 0x6E6F726Du : l.blend;
        putBe32(layerInfo, recordBlend);
        layerInfo.push_back(l.opacity);
        layerInfo.push_back(l.clipped ? 1 : 0);
        layerInfo.push_back(l.hidden ? 0x02 : 0x00);
        layerInfo.push_back(0); // filler

        // Extra data.
        Data extra;
        // 1. Mask data.
        if (l.maskBounds) {
            Data md;
            putBe32(md, uint32_t(l.maskBounds->y));
            putBe32(md, uint32_t(l.maskBounds->x));
            putBe32(md, uint32_t(l.maskBounds->y + l.maskBounds->height));
            putBe32(md, uint32_t(l.maskBounds->x + l.maskBounds->width));
            md.push_back(l.maskDefault);
            const bool hasParams = l.maskDensity < 255 || l.maskFeather > 0.0;
            md.push_back(uint8_t(l.maskFlags | (hasParams ? 0x10 : 0x00)));
            if (hasParams) {
                uint8_t pflags = 0;
                if (l.maskDensity < 255) pflags |= 0x01;
                if (l.maskFeather > 0.0) pflags |= 0x02;
                md.push_back(pflags);
                if (l.maskDensity < 255) md.push_back(l.maskDensity);
                if (l.maskFeather > 0.0) putBeDouble(md, l.maskFeather);
                while (md.size() < 20 || md.size() % 2 != 0) md.push_back(0);
            } else {
                md.push_back(0);
                md.push_back(0);
            }
            putBe32(extra, uint32_t(md.size()));
            append(extra, md);
        } else {
            putBe32(extra, 0);
        }
        // 2. Blending ranges.
        if (l.blendIf) {
            putBe32(extra, 8);
            putBe32(extra, 0x2020FFFFu);
            putBe32(extra, 0x0000FFFFu);
        } else {
            putBe32(extra, 8);
            putBe32(extra, 0x0000FFFFu);
            putBe32(extra, 0x0000FFFFu);
        }
        // 3. Legacy Pascal name (ASCII fallback, padded to 4).
        const wxScopedCharBuffer asciiBuf = l.name.ToAscii();
        const std::string ascii = asciiBuf.data() ? std::string(asciiBuf.data(), asciiBuf.length()) : std::string();
        const uint8_t nlen = uint8_t(std::min<size_t>(ascii.size(), 255));
        extra.push_back(nlen);
        append(extra, ascii.data(), nlen);
        const size_t pad = (4 - ((1 + size_t(nlen)) % 4)) % 4;
        for (size_t p = 0; p < pad; ++p) extra.push_back(0);

        // 4. Tagged blocks.
        if (!l.name.empty()) {
            Data luni;
            putUnicode(luni, l.name);
            putTag(extra, "luni", luni, spec.psb, false);
        }
        if (l.sectionType != 0) {
            Data lsct;
            putBe32(lsct, uint32_t(l.sectionType));
            if (l.sectionType == 1 || l.sectionType == 2) {
                append(lsct, "8BIM", 4);
                putBe32(lsct, l.blend);
            }
            putTag(extra, "lsct", lsct, spec.psb, false);
        }
        if (l.fill < 255) putTag(extra, "iOpa", Data{l.fill, 0, 0, 0}, spec.psb, false);
        if (l.knockout) putTag(extra, "knko", Data{1, 0, 0, 0}, spec.psb, false);
        if (l.effects) putTag(extra, "lfx2", effectsDescriptor(true), spec.psb, false);
        else if (l.effectsDisabled) putTag(extra, "lfx2", effectsDescriptor(false), spec.psb, false);
        if (l.vectorMask) {
            Data vmsk;
            putBe32(vmsk, 3);
            putBe32(vmsk, 0); // enabled
            putTag(extra, "vmsk", vmsk, spec.psb, false);
        }
        if (l.solidFill) putTag(extra, "SoCo", solidColorDescriptor(*l.solidFill), spec.psb, false);
        if (l.gradientFill) putTag(extra, "GdFl", Data(16, 0), spec.psb, false);
        if (l.adjustmentKey != 0) {
            char key[5] = {char((l.adjustmentKey >> 24) & 0xFF), char((l.adjustmentKey >> 16) & 0xFF),
                           char((l.adjustmentKey >> 8) & 0xFF), char(l.adjustmentKey & 0xFF), 0};
            putTag(extra, key, Data(16, 0), spec.psb, false);
        }

        putBe32(layerInfo, uint32_t(extra.size()));
        append(layerInfo, extra);
    }

    for (const Data &blob : allChannelBlobs) append(layerInfo, blob);
    if (layerInfo.size() % 2 != 0) layerInfo.push_back(0);

    // Layer and Mask Information section.
    Data layerSection;
    if (spec.storeInLrBlock) {
        if (spec.psb) putBe64(layerSection, 0);
        else putBe32(layerSection, 0);
        putBe32(layerSection, 0); // global layer mask info
        const char *tag = spec.depth == 32 ? "Lr32" : "Lr16";
        putTag(layerSection, tag, layerInfo, spec.psb, true);
    } else {
        if (spec.psb) putBe64(layerSection, uint64_t(layerInfo.size()));
        else putBe32(layerSection, uint32_t(layerInfo.size()));
        append(layerSection, layerInfo);
        putBe32(layerSection, 0); // global layer mask info
    }

    if (spec.psb) putBe64(out, uint64_t(layerSection.size()));
    else putBe32(out, uint32_t(layerSection.size()));
    append(out, layerSection);

    // Merged composite image data.
    const size_t total = size_t(spec.width) * size_t(spec.height);
    std::vector<uint32_t> merged = spec.mergedPixels;
    if (merged.size() < total) merged.resize(total, 0xFFFFFFFFu);
    std::vector<Data> mergedPlanes(static_cast<size_t>(docChannels));
    for (int c = 0; c < docChannels; ++c) {
        std::vector<uint8_t> vals(total, 255);
        const bool isAlpha = c == baseChannels;
        for (size_t i = 0; i < total; ++i) {
            const uint32_t px = merged[i];
            if (isAlpha) vals[i] = uint8_t(px >> 24);
            else if (spec.mode == 3) vals[i] = uint8_t(px >> (c == 0 ? 16 : c == 1 ? 8 : 0));
            else if (spec.mode == 4) vals[i] = c == 3 ? 255 : uint8_t(px >> (c == 0 ? 16 : c == 1 ? 8 : 0));
            else vals[i] = uint8_t(px >> 16);
        }
        mergedPlanes[size_t(c)] = encodeSamples(vals, spec.depth, false);
    }
    putBe16(out, uint16_t(spec.mergedCompression));
    const size_t rowBytes = size_t(spec.width) * size_t(spec.depth / 8);
    if (spec.mergedCompression == 0) {
        for (const Data &pl : mergedPlanes) append(out, pl);
    } else if (spec.mergedCompression == 1) {
        std::vector<Data> rows;
        for (const Data &pl : mergedPlanes)
            for (int y = 0; y < spec.height; ++y) rows.push_back(packBitsRow(pl.data() + size_t(y) * rowBytes, rowBytes));
        for (const Data &r : rows) {
            if (spec.psb) putBe32(out, uint32_t(r.size()));
            else putBe16(out, uint16_t(r.size()));
        }
        for (const Data &r : rows) append(out, r);
    } else {
        Data all;
        for (Data pl : mergedPlanes) {
            if (spec.mergedCompression == 3)
                for (int y = 0; y < spec.height; ++y) predictRow(pl.data() + size_t(y) * rowBytes, size_t(spec.width), spec.depth);
            append(all, pl);
        }
        append(out, deflateBytes(all.data(), all.size()));
    }
    return out;
}

Data exifTiff(int orientation, double latitude, double longitude, bool gps) {
    Data tiff;
    append(tiff, "II*\0", 4);
    putLe32(tiff, 8);
    const int entries = gps ? 2 : 1;
    putLe16(tiff, uint16_t(entries));
    putLe16(tiff, 0x0112); putLe16(tiff, 3); putLe32(tiff, 1); putLe16(tiff, uint16_t(orientation)); putLe16(tiff, 0);
    const uint32_t gpsOffset = 8 + 2 + entries * 12 + 4;
    if (gps) { putLe16(tiff, 0x8825); putLe16(tiff, 4); putLe32(tiff, 1); putLe32(tiff, gpsOffset); }
    putLe32(tiff, 0);
    if (gps) {
        const uint32_t rationals = gpsOffset + 2 + 4 * 12 + 4;
        putLe16(tiff, 4);
        putLe16(tiff, 1); putLe16(tiff, 2); putLe32(tiff, 2); append(tiff, latitude < 0 ? "S\0\0\0" : "N\0\0\0", 4);
        putLe16(tiff, 2); putLe16(tiff, 5); putLe32(tiff, 3); putLe32(tiff, rationals);
        putLe16(tiff, 3); putLe16(tiff, 2); putLe32(tiff, 2); append(tiff, longitude < 0 ? "W\0\0\0" : "E\0\0\0", 4);
        putLe16(tiff, 4); putLe16(tiff, 5); putLe32(tiff, 3); putLe32(tiff, rationals + 24);
        putLe32(tiff, 0);
        for (double value : {std::fabs(latitude), std::fabs(longitude)}) {
            const double degrees = std::floor(value), minutes = std::floor((value - degrees) * 60);
            const double seconds = ((value - degrees) * 60 - minutes) * 60;
            putLe32(tiff, uint32_t(degrees)); putLe32(tiff, 1);
            putLe32(tiff, uint32_t(minutes)); putLe32(tiff, 1);
            putLe32(tiff, uint32_t(std::lround(seconds * 1000))); putLe32(tiff, 1000);
        }
    }
    return tiff;
}

Data withExif(const Data &jpeg, const Data &tiff) {
    Data app1 = {0xff, 0xe1};
    putBe16(app1, uint16_t(tiff.size() + 8));
    append(app1, "Exif\0\0", 6);
    append(app1, tiff);
    Data out(jpeg.begin(), jpeg.begin() + 2);
    append(out, app1);
    out.insert(out.end(), jpeg.begin() + 2, jpeg.end());
    return out;
}

Data jpegWithExif(int width, int height, int orientation, double latitude, double longitude, bool gps) {
    wxImage image = solid(width, height, *wxGREEN);
    image.SetRGB(wxRect(0, 0, std::min(4, width), std::min(4, height)), 255, 0, 0);
    return withExif(jpegOf(image), exifTiff(orientation, latitude, longitude, gps));
}

} // namespace Fixtures
