#include "CodecFormats.h"
#include "Errors.h"

#include <wx/log.h>
#include <tiffio.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

// libtiff 4.5 added per-file error handlers; before that, errors go to the global handlers.
#if TIFFLIB_VERSION > 20220520
#define TVIEW_TIFF_OPEN_OPTIONS 1
#endif

namespace CodecImpl {
namespace {

struct Memory {
    const uint8_t *data;
    uint64_t size;
    uint64_t pos = 0;
};

tmsize_t readProc(thandle_t handle, void *buffer, tmsize_t size) {
    auto *m = static_cast<Memory *>(handle);
    if (size <= 0 || m->pos >= m->size) return 0;
    const uint64_t count = std::min<uint64_t>(uint64_t(size), m->size - m->pos);
    std::memcpy(buffer, m->data + m->pos, size_t(count));
    m->pos += count;
    return tmsize_t(count);
}
tmsize_t writeProc(thandle_t, void *, tmsize_t) { return 0; }
toff_t seekProc(thandle_t handle, toff_t offset, int whence) {
    auto *m = static_cast<Memory *>(handle);
    // Unsigned wraparound gives negative offsets for SEEK_CUR and SEEK_END.
    const uint64_t base = whence == SEEK_CUR ? m->pos : whence == SEEK_END ? m->size : 0;
    m->pos = base + offset;
    return m->pos;
}
int closeProc(thandle_t) { return 0; }
toff_t sizeProc(thandle_t handle) { return static_cast<Memory *>(handle)->size; }
int mapProc(thandle_t handle, void **base, toff_t *size) {
    auto *m = static_cast<Memory *>(handle);
    *base = const_cast<uint8_t *>(m->data);
    *size = m->size;
    return 1;
}
void unmapProc(thandle_t, void *, toff_t) {}

#ifdef TVIEW_TIFF_OPEN_OPTIONS
int quiet(TIFF *, void *, const char *, const char *, va_list) { return 1; }
#endif

struct Tiff {
    Memory memory;
    TIFF *tif = nullptr;
#ifndef TVIEW_TIFF_OPEN_OPTIONS
    wxLogNull noLog; // the wx TIFF handler's global error handler would log
#endif
    explicit Tiff(const Bytes &bytes) : memory{bytes.data(), bytes.size()} {
        if (bytes.size() < 8) return;
#ifdef TVIEW_TIFF_OPEN_OPTIONS
        TIFFOpenOptions *options = TIFFOpenOptionsAlloc();
        TIFFOpenOptionsSetErrorHandlerExtR(options, quiet, nullptr);
        TIFFOpenOptionsSetWarningHandlerExtR(options, quiet, nullptr);
        tif = TIFFClientOpenExt("memory", "r", &memory, readProc, writeProc, seekProc, closeProc, sizeProc, mapProc,
                                unmapProc, options);
        TIFFOpenOptionsFree(options);
#else
        tif = TIFFClientOpen("memory", "r", &memory, readProc, writeProc, seekProc, closeProc, sizeProc, mapProc, unmapProc);
#endif
    }
    ~Tiff() {
        if (tif) TIFFClose(tif);
    }
    Tiff(const Tiff &) = delete;
    Tiff &operator=(const Tiff &) = delete;
};

int orientationOf(TIFF *tif) {
    uint16_t orientation = ORIENTATION_TOPLEFT;
    TIFFGetFieldDefaulted(tif, TIFFTAG_ORIENTATION, &orientation);
    return orientation >= 1 && orientation <= 8 ? orientation : 1;
}

enum class Direct { NotApplicable, Done, Failed };

// 8-bit RGB or RGBA with contiguous samples, read as stored. libtiff's RGBA reader premultiplies
// unassociated alpha to 8 bits, which shifts half-transparent colors; this keeps them exact.
Direct readRgb8(TIFF *tif, uint32_t width, uint32_t height, wxImage &image) {
    uint16_t photometric = 0, bits = 0, samples = 0, planar = PLANARCONFIG_CONTIG;
    TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bits);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samples);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planar);
    if (photometric != PHOTOMETRIC_RGB || bits != 8 || planar != PLANARCONFIG_CONTIG || (samples != 3 && samples != 4))
        return Direct::NotApplicable;
    uint16_t extra = 0;
    uint16_t *types = nullptr;
    TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &extra, &types);
    bool associated = false;
    if (samples == 4) {
        if (extra == 0) associated = true; // libtiff reads a fourth sample without ExtraSamples as associated alpha
        else if (extra == 1 && types && types[0] == EXTRASAMPLE_UNASSALPHA) associated = false;
        else if (extra == 1 && types && types[0] == EXTRASAMPLE_ASSOCALPHA) associated = true;
        else return Direct::NotApplicable;
    } else if (extra != 0) {
        return Direct::NotApplicable;
    }
    if (!image.Create(int(width), int(height), false)) return Direct::Failed;
    std::vector<uint8_t> alpha(samples == 4 ? size_t(width) * height : 0);
    uint8_t *rgb = image.GetData();
    auto store = [&](const uint8_t *src, uint32_t x, uint32_t y, uint32_t count) {
        uint8_t *dst = rgb + (size_t(y) * width + x) * 3;
        if (samples == 3) {
            std::memcpy(dst, src, size_t(count) * 3);
            return;
        }
        uint8_t *a = alpha.data() + size_t(y) * width + x;
        for (uint32_t i = 0; i < count; ++i, src += 4, dst += 3) {
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            a[i] = src[3];
        }
    };
    if (TIFFIsTiled(tif)) {
        uint32_t tileWidth = 0, tileHeight = 0;
        TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tileWidth);
        TIFFGetField(tif, TIFFTAG_TILELENGTH, &tileHeight);
        const tmsize_t tileSize = TIFFTileSize(tif);
        if (tileWidth == 0 || tileHeight == 0 || tileSize < tmsize_t(uint64_t(tileWidth) * tileHeight * samples))
            return Direct::NotApplicable;
        std::vector<uint8_t> tile(static_cast<size_t>(tileSize));
        for (uint32_t y0 = 0; y0 < height; y0 += tileHeight)
            for (uint32_t x0 = 0; x0 < width; x0 += tileWidth) {
                if (TIFFReadEncodedTile(tif, TIFFComputeTile(tif, x0, y0, 0, 0), tile.data(), tileSize) < 0) return Direct::Failed;
                const uint32_t rows = std::min(tileHeight, height - y0), columns = std::min(tileWidth, width - x0);
                for (uint32_t r = 0; r < rows; ++r) store(tile.data() + size_t(r) * tileWidth * samples, x0, y0 + r, columns);
            }
    } else {
        const tmsize_t lineSize = TIFFScanlineSize(tif);
        if (lineSize < tmsize_t(uint64_t(width) * samples)) return Direct::NotApplicable;
        std::vector<uint8_t> line(static_cast<size_t>(lineSize));
        for (uint32_t y = 0; y < height; ++y) {
            if (TIFFReadScanline(tif, line.data(), y, 0) < 0) return Direct::Failed;
            store(line.data(), 0, y, width);
        }
    }
    if (std::any_of(alpha.begin(), alpha.end(), [](uint8_t a) { return a != 255; })) {
        image.InitAlpha();
        uint8_t *a = image.GetAlpha();
        std::memcpy(a, alpha.data(), alpha.size());
        if (associated)
            for (size_t i = 0; i < alpha.size(); ++i)
                if (a[i] > 0 && a[i] < 255)
                    for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = uint8_t(std::min(255, (rgb[i * 3 + c] * 255 + a[i] / 2) / a[i]));
    }
    return Direct::Done;
}

} // namespace

int tiffPageCount(const Bytes &bytes) {
    Tiff t(bytes);
    return t.tif ? std::max(1, int(TIFFNumberOfDirectories(t.tif))) : 1;
}

std::optional<Codec::Header> tiffHeader(const Bytes &bytes) {
    Tiff t(bytes);
    if (!t.tif) return std::nullopt;
    uint32_t width = 0, height = 0;
    TIFFGetField(t.tif, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(t.tif, TIFFTAG_IMAGELENGTH, &height);
    if (tooLarge(width, height)) return std::nullopt;
    Codec::Header h;
    h.width = int(width);
    h.height = int(height);
    uint16_t extra = 0;
    uint16_t *types = nullptr;
    h.hasAlpha = TIFFGetField(t.tif, TIFFTAG_EXTRASAMPLES, &extra, &types) && extra > 0;
    h.orientation = orientationOf(t.tif);
    h.frames = std::max(1, int(TIFFNumberOfDirectories(t.tif)));
    h.format = "TIFF";
    return h;
}

Picture tiffDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    Tiff t(bytes);
    if (!t.tif) {
        error = K("TIFF 파일을 읽을 수 없습니다.");
        return out;
    }
    if (options.frame > 0 && !TIFFSetDirectory(t.tif, tdir_t(options.frame))) {
        error = missingFrame(options.frame);
        return out;
    }
    uint32_t width = 0, height = 0;
    TIFFGetField(t.tif, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(t.tif, TIFFTAG_IMAGELENGTH, &height);
    if (tooLarge(width, height)) {
        error = K("이미지가 너무 큽니다.");
        return out;
    }
    // Pixels are read in stored order; orientation is applied later, like EXIF.
    out.orientation = orientationOf(t.tif);
    uint16_t photometric = 0;
    TIFFGetField(t.tif, TIFFTAG_PHOTOMETRIC, &photometric);
    uint32_t iccSize = 0;
    void *icc = nullptr;
    if (photometric != PHOTOMETRIC_SEPARATED && TIFFGetField(t.tif, TIFFTAG_ICCPROFILE, &iccSize, &icc) && icc && iccSize)
        out.icc.assign(static_cast<const uint8_t *>(icc), static_cast<const uint8_t *>(icc) + iccSize);

    wxImage image;
    const Direct direct = readRgb8(t.tif, width, height, image);
    if (direct == Direct::Done) {
        out.image = image;
        return out;
    }
    // Everything else goes through libtiff's RGBA reader, which tolerates damaged strips. After a failed
    // direct read the file is opened again, so no half-read strip state carries over.
    std::unique_ptr<Tiff> reopened;
    TIFF *tif = t.tif;
    if (direct == Direct::Failed) {
        reopened = std::make_unique<Tiff>(bytes);
        tif = reopened->tif;
        if (!tif || (options.frame > 0 && !TIFFSetDirectory(tif, tdir_t(options.frame)))) {
            error = K("TIFF 파일을 읽을 수 없습니다.");
            return out;
        }
    }
    char message[1024] = {};
    TIFFRGBAImage reader;
    if (!TIFFRGBAImageOK(tif, message) || !TIFFRGBAImageBegin(&reader, tif, 0, message)) {
        error = K("지원하지 않는 TIFF 형식입니다.");
        return out;
    }
    // Asking for the file's own orientation keeps the stored layout.
    reader.req_orientation = uint16_t(out.orientation);
    std::vector<uint32_t> raster;
    int ok = 0;
    try {
        raster.resize(size_t(width) * height);
        ok = TIFFRGBAImageGet(&reader, raster.data(), width, height);
    } catch (const std::bad_alloc &) {
    }
    // libtiff premultiplies unassociated RGB alpha, but passes gray with unassociated alpha through.
    const bool premultiplied = reader.alpha == EXTRASAMPLE_ASSOCALPHA ||
                               (reader.alpha == EXTRASAMPLE_UNASSALPHA && reader.photometric != PHOTOMETRIC_MINISBLACK &&
                                reader.photometric != PHOTOMETRIC_MINISWHITE);
    const bool alpha = reader.alpha != 0;
    TIFFRGBAImageEnd(&reader);
    if (!ok) {
        error = raster.empty() ? K("이미지 메모리를 확보할 수 없습니다.") : K("TIFF 파일을 읽을 수 없습니다.");
        return out;
    }
    if (!image.Create(int(width), int(height), false)) {
        error = K("이미지 메모리를 확보할 수 없습니다.");
        return out;
    }
    uint8_t *rgb = image.GetData();
    bool opaque = true;
    for (size_t i = 0, n = raster.size(); i < n; ++i) {
        const uint32_t pixel = raster[i];
        rgb[i * 3] = uint8_t(TIFFGetR(pixel));
        rgb[i * 3 + 1] = uint8_t(TIFFGetG(pixel));
        rgb[i * 3 + 2] = uint8_t(TIFFGetB(pixel));
        opaque = opaque && TIFFGetA(pixel) == 255;
    }
    if (alpha && !opaque) {
        image.InitAlpha();
        uint8_t *a = image.GetAlpha();
        for (size_t i = 0, n = raster.size(); i < n; ++i) {
            a[i] = uint8_t(TIFFGetA(raster[i]));
            if (premultiplied && a[i] > 0 && a[i] < 255)
                for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = uint8_t(std::min(255, (rgb[i * 3 + c] * 255 + a[i] / 2) / a[i]));
        }
    }
    out.image = image;
    return out;
}

} // namespace CodecImpl
