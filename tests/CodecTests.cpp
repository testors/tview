#include "Fixtures.h"
#include "Test.h"
#include "core/Bytes.h"
#include "core/Codec.h"
#include "core/CodecFormats.h"
#include "core/Effects.h"
#include "core/Exif.h"
#include "core/Formats.h"
#include "core/Frames.h"
#include "core/Gif.h"
#include "core/Psd.h"

#include <wx/filename.h>
#include <wx/mstream.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <zlib.h>

extern "C" {
#include <jpeglib.h>
}
#include <tiffio.h>
#include <webp/encode.h>

#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include <lodepng.h>
}

#ifdef TVIEW_HAVE_LCMS
#include <lcms2.h>
#endif
#ifdef TVIEW_HAVE_LIBHEIF
#include <libheif/heif.h>
#endif

using Fixtures::Data;
using namespace Endian;

namespace {

Bytes bytesOf(const Data &data) { return Bytes(data); }

struct Rgba {
    int r, g, b, a;
};
Rgba pixel(const wxImage &image, int x, int y) {
    return {image.GetRed(x, y), image.GetGreen(x, y), image.GetBlue(x, y), image.HasAlpha() ? image.GetAlpha(x, y) : 255};
}
bool near(int a, int b, int tolerance) { return std::abs(a - b) <= tolerance; }
bool near(const Rgba &p, int r, int g, int b, int a = 255, int tolerance = 2) {
    return near(p.r, r, tolerance) && near(p.g, g, tolerance) && near(p.b, b, tolerance) && near(p.a, a, tolerance);
}

void append(Data &out, const void *data, size_t length) {
    const auto *p = static_cast<const uint8_t *>(data);
    out.insert(out.end(), p, p + length);
}
void putLe24(Data &out, uint32_t v) {
    out.push_back(uint8_t(v));
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v >> 16));
}

// ---- PNG chunks

void pngChunk(Data &out, const char *type, const Data &data) {
    putBe32(out, uint32_t(data.size()));
    const size_t start = out.size();
    append(out, type, 4);
    append(out, data.data(), data.size());
    putBe32(out, uint32_t(crc32(0, out.data() + start, uInt(data.size() + 4))));
}

// The IDAT payload of a PNG.
Data idatOf(const Data &png) {
    Data out;
    size_t pos = 8;
    while (pos + 12 <= png.size()) {
        const uint32_t length = be32(png.data() + pos);
        if (std::memcmp(png.data() + pos + 4, "IDAT", 4) == 0) append(out, png.data() + pos + 8, length);
        pos += 12 + length;
    }
    return out;
}

// Inserts a chunk right before IEND.
Data withChunk(const Data &png, const char *type, const Data &data) {
    Data out(png.begin(), png.end() - 12);
    pngChunk(out, type, data);
    out.insert(out.end(), png.end() - 12, png.end());
    return out;
}

struct ApngFrame {
    wxImage image; // RGBA frame of its own size
    int x = 0, y = 0;
    int dispose = 0, blend = 0;
    int delay = 10; // hundredths
};

Data apngOf(int width, int height, const std::vector<ApngFrame> &frames) {
    const Data first = Fixtures::pngOf(Fixtures::solid(width, height, *wxBLACK, true));
    Data out(first.begin(), first.begin() + 8);
    Data ihdr(first.begin() + 16, first.begin() + 29);
    ihdr[8] = 8;
    ihdr[9] = 6; // RGBA, so every frame shares the color type
    pngChunk(out, "IHDR", ihdr);
    Data control;
    putBe32(control, uint32_t(frames.size()));
    putBe32(control, 0);
    pngChunk(out, "acTL", control);
    uint32_t sequence = 0;
    for (size_t i = 0; i < frames.size(); ++i) {
        const ApngFrame &f = frames[i];
        wxImage rgba = f.image;
        if (!rgba.HasAlpha()) rgba.InitAlpha();
        Data fc;
        putBe32(fc, sequence++);
        putBe32(fc, uint32_t(rgba.GetWidth()));
        putBe32(fc, uint32_t(rgba.GetHeight()));
        putBe32(fc, uint32_t(f.x));
        putBe32(fc, uint32_t(f.y));
        putBe16(fc, uint16_t(f.delay));
        putBe16(fc, 100);
        fc.push_back(uint8_t(f.dispose));
        fc.push_back(uint8_t(f.blend));
        pngChunk(out, "fcTL", fc);
        const Data data = idatOf(Fixtures::pngOf(rgba));
        if (i == 0) {
            pngChunk(out, "IDAT", data);
        } else {
            Data fd;
            putBe32(fd, sequence++);
            append(fd, data.data(), data.size());
            pngChunk(out, "fdAT", fd);
        }
    }
    pngChunk(out, "IEND", {});
    return out;
}

// ---- GIF with 8-bit codes: a clear code every 126 literals keeps the code size fixed.

struct GifFrame {
    int left, top, width, height;
    std::vector<uint8_t> indices; // in stored order (interlaced rows already reordered)
    int disposal = 0, transparent = -1, delay = 10;
    bool interlaced = false;
};

Data gifOf(int width, int height, const std::vector<GifFrame> &frames, int loops) {
    Data out;
    append(out, "GIF89a", 6);
    putLe16(out, uint16_t(width));
    putLe16(out, uint16_t(height));
    append(out, "\x81\x00\x00", 3); // global table of 4 colors
    append(out, "\xff\x00\x00\x00\x00\xff\x00\xff\x00\x00\x00\x00", 12); // red, blue, green, black
    if (loops >= 0) {
        append(out, "\x21\xff\x0bNETSCAPE2.0\x03\x01", 16);
        putLe16(out, uint16_t(loops));
        out.push_back(0);
    }
    for (const GifFrame &f : frames) {
        append(out, "\x21\xf9\x04", 3);
        out.push_back(uint8_t((f.disposal << 2) | (f.transparent >= 0 ? 1 : 0)));
        putLe16(out, uint16_t(f.delay));
        out.push_back(uint8_t(f.transparent >= 0 ? f.transparent : 0));
        out.push_back(0);
        out.push_back(0x2c);
        putLe16(out, uint16_t(f.left));
        putLe16(out, uint16_t(f.top));
        putLe16(out, uint16_t(f.width));
        putLe16(out, uint16_t(f.height));
        out.push_back(f.interlaced ? 0x40 : 0);
        out.push_back(7); // minimum code size: 8-bit codes, clear 128, end 129
        Data codes;
        for (size_t i = 0; i < f.indices.size(); ++i) {
            if (i % 126 == 0) codes.push_back(128);
            codes.push_back(f.indices[i]);
        }
        codes.push_back(129);
        for (size_t i = 0; i < codes.size(); i += 255) {
            const size_t size = std::min<size_t>(255, codes.size() - i);
            out.push_back(uint8_t(size));
            append(out, codes.data() + i, size);
        }
        out.push_back(0);
    }
    out.push_back(0x3b);
    return out;
}

// ---- WebP

Data webpLossless(const wxImage &image) {
    const int w = image.GetWidth(), h = image.GetHeight();
    std::vector<uint8_t> rgba(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t *p = rgba.data() + (size_t(y) * w + x) * 4;
            p[0] = image.GetRed(x, y);
            p[1] = image.GetGreen(x, y);
            p[2] = image.GetBlue(x, y);
            p[3] = image.HasAlpha() ? image.GetAlpha(x, y) : 255;
        }
    uint8_t *output = nullptr;
    const size_t size = WebPEncodeLosslessRGBA(rgba.data(), w, h, w * 4, &output);
    Data out(output, output + size);
    WebPFree(output);
    return out;
}

// An animated WebP container around lossless frames of the canvas size.
Data animatedWebp(const std::vector<wxImage> &frames, const std::vector<int> &durations, int loops) {
    const int w = frames.at(0).GetWidth(), h = frames.at(0).GetHeight();
    Data out;
    append(out, "RIFF\0\0\0\0WEBPVP8X", 16);
    putLe32(out, 10);
    out.push_back(0x12); // animation and alpha
    append(out, "\0\0\0", 3);
    putLe24(out, uint32_t(w - 1));
    putLe24(out, uint32_t(h - 1));
    append(out, "ANIM", 4);
    putLe32(out, 6);
    putLe32(out, 0xffffffff);
    putLe16(out, uint16_t(loops));
    for (size_t i = 0; i < frames.size(); ++i) {
        const Data still = webpLossless(frames[i]);
        Data payload;
        putLe24(payload, 0);
        putLe24(payload, 0);
        putLe24(payload, uint32_t(w - 1));
        putLe24(payload, uint32_t(h - 1));
        putLe24(payload, uint32_t(durations[i]));
        payload.push_back(0x02); // no blending, no disposal
        append(payload, still.data() + 12, still.size() - 12);
        append(out, "ANMF", 4);
        putLe32(out, uint32_t(payload.size()));
        append(out, payload.data(), payload.size());
        if (payload.size() % 2) out.push_back(0);
    }
    const uint32_t riff = uint32_t(out.size() - 8);
    out[4] = uint8_t(riff);
    out[5] = uint8_t(riff >> 8);
    out[6] = uint8_t(riff >> 16);
    out[7] = uint8_t(riff >> 24);
    return out;
}

// ---- JPEG

Data cmykJpeg(int width, int height, const uint8_t cmyk[4]) {
    jpeg_compress_struct info;
    jpeg_error_mgr error;
    info.err = jpeg_std_error(&error);
    jpeg_create_compress(&info);
    unsigned char *buffer = nullptr;
    unsigned long size = 0;
    jpeg_mem_dest(&info, &buffer, &size);
    info.image_width = JDIMENSION(width);
    info.image_height = JDIMENSION(height);
    info.input_components = 4;
    info.in_color_space = JCS_CMYK;
    jpeg_set_defaults(&info);
    jpeg_set_quality(&info, 95, TRUE);
    jpeg_start_compress(&info, TRUE);
    std::vector<uint8_t> row(size_t(width) * 4);
    for (int x = 0; x < width; ++x) std::memcpy(row.data() + x * 4, cmyk, 4);
    while (info.next_scanline < info.image_height) {
        JSAMPROW r = row.data();
        jpeg_write_scanlines(&info, &r, 1);
    }
    jpeg_finish_compress(&info);
    Data out(buffer, buffer + size);
    jpeg_destroy_compress(&info);
    std::free(buffer);
    return out;
}

#ifdef TVIEW_HAVE_LCMS
Data withIcc(const Data &jpeg, const Data &icc) {
    Data app2 = {0xff, 0xe2};
    putBe16(app2, uint16_t(icc.size() + 16));
    append(app2, "ICC_PROFILE\0\x01\x01", 14);
    append(app2, icc.data(), icc.size());
    Data out(jpeg.begin(), jpeg.begin() + 2);
    append(out, app2.data(), app2.size());
    out.insert(out.end(), jpeg.begin() + 2, jpeg.end());
    return out;
}

Data pngWithIcc(const wxImage &image, const Data &icc) {
    const unsigned w = unsigned(image.GetWidth()), h = unsigned(image.GetHeight());
    LodePNGState state;
    lodepng_state_init(&state);
    state.info_raw.colortype = LCT_RGB;
    state.info_png.color.colortype = LCT_RGB;
    state.encoder.auto_convert = 0;
    lodepng_set_icc(&state.info_png, "test", icc.data(), unsigned(icc.size()));
    unsigned char *png = nullptr;
    size_t size = 0;
    lodepng_encode(&png, &size, image.GetData(), w, h, &state);
    Data out(png, png + size);
    std::free(png);
    lodepng_state_cleanup(&state);
    return out;
}
#endif

wxImage gradient(int width, int height) {
    wxImage image(width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) image.SetRGB(x, y, uint8_t(x * 255 / std::max(1, width - 1)), uint8_t(y * 255 / std::max(1, height - 1)), 90);
    return image;
}

Data fileBytes(const wxString &path) { return Bytes::map(path).vector(); }

} // namespace

// ---- EXIF, orientation and metadata

TEST(Codec, exifOrientationAndCoordinates) {
    const Bytes jpeg = bytesOf(Fixtures::jpegWithExif(40, 20, 6, 37.5665, -126.978, true));
    const auto header = Codec::header(jpeg);
    REQUIRE(header);
    CHECK_EQ(header->kind, Codec::Kind::Jpeg);
    CHECK_EQ(header->width, 40);
    CHECK_EQ(header->height, 20);
    CHECK_EQ(header->displayWidth, 20);
    CHECK_EQ(header->displayHeight, 40);
    CHECK_EQ(header->orientation, 6);
    Codec::DecodeOptions options;
    wxString error;
    const wxImage image = Codec::decode(jpeg, options, &error);
    REQUIRE(image.IsOk());
    CHECK_EQ(image.GetWidth(), 20);
    CHECK_EQ(image.GetHeight(), 40);
    // Orientation 6 turns the top-left corner to the top-right.
    CHECK(pixel(image, 18, 1).r > 200 && pixel(image, 18, 1).g < 80);
    CHECK(!image.HasAlpha());
    const auto metadata = Codec::metadata(jpeg, *header);
    CHECK(metadata.text.Contains(wxString::FromUTF8("TIFF · Orientation  6")));
    CHECK(metadata.text.Contains("Orientation  6\n"));
    REQUIRE(metadata.latitude && metadata.longitude);
    CHECK(std::abs(*metadata.latitude - 37.5665) < 1e-3);
    CHECK(std::abs(*metadata.longitude + 126.978) < 1e-3);
    CHECK(metadata.text.Contains(wxString::FromUTF8("GPS · Latitude  37.566")));
    // Scaled decoding keeps the orientation.
    options.longestEdge = 20;
    const wxImage scaled = Codec::decode(jpeg, options);
    CHECK_EQ(scaled.GetWidth(), 10);
    CHECK_EQ(scaled.GetHeight(), 20);
    // Without orientation the stored layout comes back.
    options.longestEdge = 0;
    options.applyOrientation = false;
    CHECK_EQ(Codec::decode(jpeg, options).GetWidth(), 40);
}

TEST(Codec, orientationTransformsEveryCase) {
    // A 3×2 image whose pixels are told apart by red (x) and green (y).
    wxImage source(3, 2);
    source.InitAlpha();
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 3; ++x) {
            source.SetRGB(x, y, uint8_t(x * 100), uint8_t(y * 100), 7);
            source.SetAlpha(x, y, uint8_t(10 + x + 3 * y));
        }
    // Where stored pixel (x, y) lands in a W×H image: mirror and flip, then a quarter turn clockwise.
    auto expected = [](int o, int x, int y, int w, int h, int &dx, int &dy) {
        switch (o) {
        case 1: dx = x; dy = y; break;
        case 2: dx = w - 1 - x; dy = y; break;
        case 3: dx = w - 1 - x; dy = h - 1 - y; break;
        case 4: dx = x; dy = h - 1 - y; break;
        case 5: dx = y; dy = x; break;
        case 6: dx = h - 1 - y; dy = x; break;
        case 7: dx = h - 1 - y; dy = w - 1 - x; break;
        case 8: dx = y; dy = w - 1 - x; break;
        }
    };
    for (int o = 1; o <= 8; ++o) {
        wxImage image = source.Copy();
        Codec::applyOrientation(image, o);
        CHECK_EQ(image.GetWidth(), Codec::swapsAxes(o) ? 2 : 3);
        CHECK_EQ(image.GetHeight(), Codec::swapsAxes(o) ? 3 : 2);
        REQUIRE(image.HasAlpha());
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 3; ++x) {
                int dx = 0, dy = 0;
                expected(o, x, y, 3, 2, dx, dy);
                CHECK_EQ(int(image.GetRed(dx, dy)), x * 100);
                CHECK_EQ(int(image.GetGreen(dx, dy)), y * 100);
                CHECK_EQ(int(image.GetAlpha(dx, dy)), 10 + x + 3 * y);
            }
    }
}

TEST(Codec, metadataTextFormat) {
    wxImage image = Fixtures::solid(3, 2, wxColour(10, 20, 30, 128), true);
    Data png = withChunk(Fixtures::pngOf(image), "tEXt", [] {
        Data d;
        append(d, "Title\0Hello   world", 19);
        return d;
    }());
    const Bytes bytes = bytesOf(png);
    const auto header = Codec::header(bytes);
    REQUIRE(header);
    const wxString text = Codec::metadata(bytes, *header).text;
    CHECK_EQ(text, wxString::FromUTF8("Format  PNG\nHasAlpha  1\nPixelHeight  2\nPixelWidth  3\nPNG · Title  Hello world"));

    // A JPEG comment.
    Data jpeg = Fixtures::jpegOf(Fixtures::solid(4, 4, *wxBLUE));
    Data comment = {0xff, 0xfe};
    putBe16(comment, 2 + 5);
    append(comment, "Hi KR", 5);
    jpeg.insert(jpeg.begin() + 2, comment.begin(), comment.end());
    const Bytes jpegBytes = bytesOf(jpeg);
    const auto jpegHeader = Codec::header(jpegBytes);
    REQUIRE(jpegHeader);
    CHECK(Codec::metadata(jpegBytes, *jpegHeader).text.Contains(wxString::FromUTF8("JPEG · Comment  Hi KR")));
}

// ---- JPEG

TEST(Codec, jpegDctScaledDecode) {
    const Bytes jpeg = bytesOf(Fixtures::jpegOf(gradient(800, 600), 90));
    wxString error;
    Codec::DecodeOptions options;
    // 1/8 scale is exactly 100 pixels; 150 needs 2/8; 500 needs 5/8.
    const std::pair<int, int> cases[] = {{100, 100}, {150, 200}, {500, 500}, {790, 800}, {2000, 800}};
    for (const auto &c : cases) {
        options.longestEdge = c.first;
        const CodecImpl::Picture picture = CodecImpl::jpegDecode(jpeg, options, error);
        REQUIRE(picture.image.IsOk());
        CHECK_EQ(picture.image.GetWidth(), c.second);
        CHECK_EQ(picture.image.GetHeight(), c.second * 3 / 4);
    }
    options.longestEdge = 150;
    const wxImage scaled = Codec::decode(jpeg, options, &error);
    CHECK_EQ(scaled.GetWidth(), 150);
    CHECK_EQ(scaled.GetHeight(), 113);
    // The scaled picture still looks like the original.
    CHECK(near(pixel(scaled, 0, 0), 0, 0, 90, 255, 12));
    CHECK(near(pixel(scaled, 149, 112), 255, 255, 90, 255, 12));
    options.longestEdge = 0;
    CHECK_EQ(Codec::decode(jpeg, options).GetWidth(), 800);
}

TEST(Codec, cmykJpegIsConverted) {
    // Adobe-style inverted CMYK: 255 is no ink, so this is full magenta and yellow on no black: red.
    const uint8_t red[4] = {255, 0, 0, 255};
    const Bytes jpeg = bytesOf(cmykJpeg(16, 8, red));
    const auto header = Codec::header(jpeg);
    REQUIRE(header);
    CHECK_EQ(header->width, 16);
    wxString error;
    const wxImage image = Codec::decode(jpeg, Codec::DecodeOptions(), &error);
    REQUIRE(image.IsOk());
    CHECK(near(pixel(image, 8, 4), 255, 0, 0, 255, 6));
    const uint8_t gray[4] = {128, 128, 128, 255};
    const wxImage half = Codec::decode(bytesOf(cmykJpeg(8, 8, gray)), Codec::DecodeOptions(), &error);
    REQUIRE(half.IsOk());
    CHECK(near(pixel(half, 4, 4), 128, 128, 128, 255, 6));
}

TEST(Codec, grayJpegExpandsToRgb) {
    wxImage gray = Fixtures::solid(10, 10, wxColour(77, 77, 77));
    const Data data = Fixtures::jpegOf(gray.ConvertToGreyscale());
    const wxImage image = Codec::decode(bytesOf(data), Codec::DecodeOptions());
    REQUIRE(image.IsOk());
    const Rgba p = pixel(image, 5, 5);
    CHECK(near(p.r, p.g, 0) && near(p.g, p.b, 0) && near(p.r, 77, 4));
}

// ---- Animations

TEST(Codec, animationsReportFramesAndTiming) {
    const Bytes gif = bytesOf(Fixtures::gif({5, 0, 20}, 3));
    const Gif::Info timing = Gif::scan(gif);
    CHECK_EQ(timing.frames.size(), size_t(3));
    CHECK_EQ(timing.loops, 3);
    CHECK_EQ(Codec::imageCount(gif), 3);
    const auto gifHeader = Codec::header(gif);
    REQUIRE(gifHeader);
    CHECK_EQ(gifHeader->frames, 3);
    auto sequence = FrameSequence::create(gif.detached(), 0);
    REQUIRE(sequence);
    CHECK_EQ(sequence->count(), 3);
    CHECK_EQ(sequence->loops(), 3);
    CHECK_EQ(sequence->delay(0), 0.05);
    CHECK_EQ(sequence->delay(1), 0.1); // too short delays become 0.1 s
    CHECK_EQ(sequence->delay(2), 0.2);
    const wxImage third = sequence->frame(2);
    REQUIRE(third.IsOk());
    CHECK(near(pixel(third, 0, 0), 255, 0, 0)); // frames alternate red and blue
    CHECK(near(pixel(sequence->frame(1), 0, 0), 0, 0, 255));
    CHECK(near(pixel(sequence->frame(0), 0, 0), 255, 0, 0)); // going back restarts
    CHECK_EQ(Gif::scan(bytesOf(Fixtures::gif({5, 5}, -1))).loops, 1);
    CHECK_EQ(Gif::scan(bytesOf(Fixtures::gif({5, 5}, 0))).loops, 0);
    CHECK(!FrameSequence::create(bytesOf(Fixtures::gif({5}, 0)), 0));

    const Bytes apng = bytesOf(Fixtures::apng({*wxRED, *wxBLUE}, {10, 30}));
    const auto header = Codec::header(apng);
    REQUIRE(header);
    CHECK_EQ(header->frames, 2);
    CHECK_EQ(Codec::imageCount(apng), 2);
    auto frames = FrameSequence::create(apng, 0);
    REQUIRE(frames);
    CHECK_EQ(frames->count(), 2);
    CHECK_EQ(frames->loops(), 0);
    CHECK_EQ(frames->delay(1), 0.3);
    CHECK(near(pixel(frames->frame(1), 1, 1), 0, 0, 255));
    CHECK(near(pixel(frames->frame(0), 1, 1), 255, 0, 0));
    Codec::DecodeOptions second;
    second.frame = 1;
    CHECK(near(pixel(Codec::decode(apng, second), 1, 1), 0, 0, 255));
    CHECK(!FrameSequence::create(bytesOf(Fixtures::png(2, 2)), 0));
    CHECK_EQ(Codec::imageCount(bytesOf(Fixtures::png(2, 2))), 1);
}

TEST(Codec, gifCompositesWithDisposalAndTransparency) {
    std::vector<GifFrame> frames;
    frames.push_back({0, 0, 3, 3, std::vector<uint8_t>(9, 0), 1, -1, 10});        // red, kept
    frames.push_back({1, 1, 2, 2, std::vector<uint8_t>(4, 1), 2, -1, 20});        // blue, then cleared
    frames.push_back({0, 0, 2, 1, {3, 2}, 3, 3, 30});                             // see-through, green; restored after
    frames.push_back({2, 2, 1, 1, {2}, 0, -1, 40});                               // green corner
    frames.push_back({0, 0, 3, 3, {0, 0, 0, 2, 2, 2, 1, 1, 1}, 0, -1, 50, true}); // interlaced rows 0, 2, 1
    const Bytes gif = bytesOf(gifOf(3, 3, frames, 0));
    const auto header = Codec::header(gif);
    REQUIRE(header);
    CHECK_EQ(header->frames, 5);
    CHECK(header->hasAlpha);
    auto sequence = FrameSequence::create(gif, 0);
    REQUIRE(sequence);
    CHECK_EQ(sequence->loops(), 0);
    CHECK_EQ(sequence->delay(3), 0.4);

    const wxImage f0 = sequence->frame(0);
    REQUIRE(f0.IsOk());
    CHECK(!f0.HasAlpha()); // fully opaque frames have no alpha plane
    CHECK(near(pixel(f0, 2, 2), 255, 0, 0));
    const wxImage f1 = sequence->frame(1);
    CHECK(near(pixel(f1, 1, 1), 0, 0, 255));
    CHECK(near(pixel(f1, 0, 0), 255, 0, 0));
    const wxImage f2 = sequence->frame(2);
    REQUIRE(f2.HasAlpha());
    CHECK(near(pixel(f2, 0, 0), 255, 0, 0)); // the transparent index leaves red showing
    CHECK(near(pixel(f2, 1, 0), 0, 255, 0));
    CHECK_EQ(pixel(f2, 1, 1).a, 0); // cleared by frame 1's disposal
    CHECK_EQ(pixel(f2, 2, 2).a, 0);
    const wxImage f3 = sequence->frame(3);
    CHECK(near(pixel(f3, 1, 0), 255, 0, 0)); // frame 2 restored what was there
    CHECK_EQ(pixel(f3, 1, 1).a, 0);
    CHECK(near(pixel(f3, 2, 2), 0, 255, 0));
    const wxImage f4 = sequence->fullFrame(4);
    CHECK(near(pixel(f4, 1, 0), 255, 0, 0));
    CHECK(near(pixel(f4, 1, 1), 0, 0, 255));
    CHECK(near(pixel(f4, 1, 2), 0, 255, 0));

    // A still decode composites up to the requested frame.
    Codec::DecodeOptions options;
    options.frame = 3;
    CHECK(near(pixel(Codec::decode(gif, options), 2, 2), 0, 255, 0));
    options.frame = 9;
    wxString error;
    CHECK(!Codec::decode(gif, options, &error).IsOk());
    CHECK(!error.empty());
}

TEST(Codec, apngBlendsAndDisposes) {
    std::vector<ApngFrame> frames(3);
    frames[0].image = Fixtures::solid(4, 3, *wxRED, true);
    frames[1].image = Fixtures::solid(2, 2, wxColour(0, 0, 255, 128), true);
    frames[1].x = frames[1].y = 1;
    frames[1].blend = 1;   // over
    frames[1].dispose = 1; // clear afterwards
    frames[2].image = Fixtures::solid(1, 1, *wxGREEN, true);
    const Bytes apng = bytesOf(apngOf(4, 3, frames));
    auto sequence = FrameSequence::create(apng, 0);
    REQUIRE(sequence);
    CHECK_EQ(sequence->count(), 3);
    const wxImage f1 = sequence->frame(1);
    REQUIRE(f1.IsOk());
    CHECK(near(pixel(f1, 1, 1), 127, 0, 128, 255, 2));
    CHECK(near(pixel(f1, 0, 0), 255, 0, 0));
    const wxImage f2 = sequence->frame(2);
    CHECK(near(pixel(f2, 0, 0), 0, 255, 0));
    CHECK_EQ(pixel(f2, 1, 1).a, 0);
    CHECK(near(pixel(f2, 3, 0), 255, 0, 0));
    CHECK(near(pixel(sequence->frame(0), 1, 1), 255, 0, 0)); // going back restarts
}

// ---- WebP

TEST(Codec, webpStillAndAnimated) {
    wxImage still = Fixtures::solid(40, 20, wxColour(200, 40, 10));
    const Bytes webp = bytesOf(webpLossless(still));
    const auto header = Codec::header(webp);
    REQUIRE(header);
    CHECK_EQ(header->kind, Codec::Kind::Webp);
    CHECK_EQ(header->width, 40);
    CHECK_EQ(header->frames, 1);
    CHECK(!FrameSequence::create(webp, 0));
    wxString error;
    const wxImage image = Codec::decode(webp, Codec::DecodeOptions(), &error);
    REQUIRE(image.IsOk());
    CHECK(near(pixel(image, 5, 5), 200, 40, 10, 255, 0));
    CHECK(!image.HasAlpha());
    Codec::DecodeOptions scaled;
    scaled.longestEdge = 10;
    const wxImage small = Codec::decode(webp, scaled, &error);
    CHECK_EQ(small.GetWidth(), 10);
    CHECK_EQ(small.GetHeight(), 5);

    // Alpha survives.
    const wxImage translucent = Codec::decode(bytesOf(webpLossless(Fixtures::solid(4, 4, wxColour(0, 0, 255, 100), true))),
                                              Codec::DecodeOptions(), &error);
    REQUIRE(translucent.IsOk() && translucent.HasAlpha());
    CHECK(near(pixel(translucent, 1, 1), 0, 0, 255, 100, 0));

    const Bytes animated = bytesOf(animatedWebp({Fixtures::solid(6, 4, *wxRED), Fixtures::solid(6, 4, *wxBLUE),
                                                 Fixtures::solid(6, 4, wxColour(0, 255, 0, 128), true)},
                                                {50, 5, 200}, 2));
    const auto animatedHeader = Codec::header(animated);
    REQUIRE(animatedHeader);
    CHECK_EQ(animatedHeader->frames, 3);
    CHECK_EQ(animatedHeader->width, 6);
    CHECK_EQ(Codec::imageCount(animated), 3);
    auto sequence = FrameSequence::create(animated.detached(), 3);
    REQUIRE(sequence);
    CHECK_EQ(sequence->count(), 3);
    CHECK_EQ(sequence->loops(), 2);
    CHECK_EQ(sequence->delay(0), 0.05);
    CHECK_EQ(sequence->delay(1), 0.1);
    CHECK_EQ(sequence->delay(2), 0.2);
    const wxImage last = sequence->fullFrame(2);
    REQUIRE(last.IsOk());
    CHECK(near(pixel(last, 2, 2), 0, 255, 0, 128, 1));
    const wxImage scaledFrame = sequence->frame(1);
    CHECK_EQ(scaledFrame.GetWidth(), 3);
    CHECK(near(pixel(scaledFrame, 1, 1), 0, 0, 255));
    CHECK(near(pixel(sequence->frame(0), 1, 1), 255, 0, 0));
    Codec::DecodeOptions second;
    second.frame = 1;
    CHECK(near(pixel(Codec::decode(animated, second, &error), 3, 3), 0, 0, 255));
}

// ---- TIFF

TEST(Codec, multiPageTiff) {
    const wxString path = Test::tempDir() + wxFileName::GetPathSeparator() + "pages.tif";
#ifdef __WINDOWS__
    TIFF *tif = TIFFOpenW(path.wc_str(), "w");
#else
    TIFF *tif = TIFFOpen(path.fn_str(), "w");
#endif
    REQUIRE(tif);
    auto page = [&](int width, int height, int samples, const uint8_t *color, int orientation, uint16_t compression) {
        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, uint32_t(width));
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, uint32_t(height));
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, uint16_t(8));
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, uint16_t(samples));
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, uint16_t(PHOTOMETRIC_RGB));
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, uint16_t(PLANARCONFIG_CONTIG));
        TIFFSetField(tif, TIFFTAG_COMPRESSION, compression);
        TIFFSetField(tif, TIFFTAG_ORIENTATION, uint16_t(orientation));
        TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, uint32_t(height));
        if (samples == 4) {
            const uint16_t extra = EXTRASAMPLE_UNASSALPHA;
            TIFFSetField(tif, TIFFTAG_EXTRASAMPLES, uint16_t(1), &extra);
        }
        std::vector<uint8_t> row(size_t(width) * samples);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) std::memcpy(row.data() + x * samples, color, size_t(samples));
            if (y == 0) row[0] = row[1] = row[2] = 255; // a white first pixel marks the stored top-left
            TIFFWriteScanline(tif, row.data(), uint32_t(y), 0);
        }
        TIFFWriteDirectory(tif);
    };
    const uint8_t red[3] = {255, 0, 0}, blue[4] = {0, 0, 255, 128};
    page(6, 4, 3, red, 6, COMPRESSION_LZW);
    page(3, 2, 4, blue, 1, COMPRESSION_NONE);
    TIFFClose(tif);

    const Bytes bytes = bytesOf(fileBytes(path));
    const auto header = Codec::header(bytes);
    REQUIRE(header);
    CHECK_EQ(header->kind, Codec::Kind::Tiff);
    CHECK_EQ(header->frames, 2);
    CHECK_EQ(header->orientation, 6);
    CHECK_EQ(header->displayWidth, 4);
    CHECK_EQ(header->displayHeight, 6);
    CHECK_EQ(Codec::imageCount(bytes), 2);
    wxString error;
    const wxImage first = Codec::decode(bytes, Codec::DecodeOptions(), &error);
    REQUIRE(first.IsOk());
    CHECK_EQ(first.GetWidth(), 4);
    CHECK_EQ(first.GetHeight(), 6);
    CHECK(near(pixel(first, 3, 0), 255, 255, 255)); // stored top-left, turned clockwise
    CHECK(near(pixel(first, 0, 5), 255, 0, 0));
    CHECK(!first.HasAlpha());
    Codec::DecodeOptions options;
    options.frame = 1;
    const wxImage second = Codec::decode(bytes, options, &error);
    REQUIRE(second.IsOk());
    CHECK_EQ(second.GetWidth(), 3);
    REQUIRE(second.HasAlpha());
    CHECK(near(pixel(second, 2, 1), 0, 0, 255, 128, 1)); // unassociated alpha comes back unpremultiplied
    options.frame = 2;
    CHECK(!Codec::decode(bytes, options, &error).IsOk());
    CHECK(error.Contains("3"));
}

TEST(Codec, rgbaTiffRoundTripsExactly) {
    // Half-transparent colors with unassociated alpha come back unchanged, from strips and from tiles.
    const int width = 20, height = 18; // tiles of 16 leave partial tiles on both edges
    std::vector<uint8_t> pixels(size_t(width) * height * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            uint8_t *p = pixels.data() + (size_t(y) * width + x) * 4;
            p[0] = 202;
            p[1] = uint8_t(17 + x * 11);
            p[2] = uint8_t(250 - y * 13);
            p[3] = uint8_t((x + y) % 4 == 0 ? 255 : (x + y) % 4 == 1 ? 0 : 107 + x + y);
        }
    auto write = [&](const wxString &name, bool tiled, int extraType, uint16_t orientation) {
        const wxString path = Test::tempDir() + wxFileName::GetPathSeparator() + name;
#ifdef __WINDOWS__
        TIFF *tif = TIFFOpenW(path.wc_str(), "w");
#else
        TIFF *tif = TIFFOpen(path.fn_str(), "w");
#endif
        if (!tif) return Data();
        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, uint32_t(width));
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, uint32_t(height));
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, uint16_t(8));
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, uint16_t(4));
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, uint16_t(PHOTOMETRIC_RGB));
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, uint16_t(PLANARCONFIG_CONTIG));
        TIFFSetField(tif, TIFFTAG_COMPRESSION, uint16_t(COMPRESSION_LZW));
        TIFFSetField(tif, TIFFTAG_ORIENTATION, orientation);
        if (extraType >= 0) {
            const uint16_t extra = uint16_t(extraType);
            TIFFSetField(tif, TIFFTAG_EXTRASAMPLES, uint16_t(1), &extra);
        }
        if (tiled) {
            TIFFSetField(tif, TIFFTAG_TILEWIDTH, uint32_t(16));
            TIFFSetField(tif, TIFFTAG_TILELENGTH, uint32_t(16));
            std::vector<uint8_t> tile(16 * 16 * 4);
            for (int y0 = 0; y0 < height; y0 += 16)
                for (int x0 = 0; x0 < width; x0 += 16) {
                    std::fill(tile.begin(), tile.end(), uint8_t(0));
                    for (int y = y0; y < std::min(height, y0 + 16); ++y)
                        for (int x = x0; x < std::min(width, x0 + 16); ++x)
                            std::memcpy(tile.data() + (size_t(y - y0) * 16 + size_t(x - x0)) * 4,
                                        pixels.data() + (size_t(y) * width + x) * 4, 4);
                    TIFFWriteEncodedTile(tif, TIFFComputeTile(tif, uint32_t(x0), uint32_t(y0), 0, 0), tile.data(),
                                         tmsize_t(tile.size()));
                }
        } else {
            TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, uint32_t(5));
            for (int y = 0; y < height; ++y) TIFFWriteScanline(tif, pixels.data() + size_t(y) * width * 4, uint32_t(y), 0);
        }
        TIFFClose(tif);
        return fileBytes(path);
    };
    for (bool tiled : {false, true}) {
        const Data file = write(tiled ? "tiles.tif" : "strips.tif", tiled, EXTRASAMPLE_UNASSALPHA, ORIENTATION_TOPLEFT);
        REQUIRE(!file.empty());
        wxString error;
        const wxImage image = Codec::decode(bytesOf(file), Codec::DecodeOptions(), &error);
        REQUIRE(image.IsOk());
        REQUIRE(image.HasAlpha());
        CHECK_EQ(image.GetWidth(), width);
        int mismatches = 0;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const uint8_t *p = pixels.data() + (size_t(y) * width + x) * 4;
                const Rgba q = pixel(image, x, y);
                if (q.a != p[3] || (p[3] > 0 && (q.r != p[0] || q.g != p[1] || q.b != p[2]))) ++mismatches;
            }
        CHECK_EQ(mismatches, 0);
    }

    // Orientation still applies on this path: turned clockwise, the stored top-left lands top-right.
    const wxImage turned = Codec::decode(bytesOf(write("turned.tif", false, EXTRASAMPLE_UNASSALPHA, ORIENTATION_RIGHTTOP)),
                                         Codec::DecodeOptions());
    REQUIRE(turned.IsOk());
    CHECK_EQ(turned.GetWidth(), height);
    CHECK(near(pixel(turned, height - 1, 0), 202, 17, 250, 255, 0));

    // Associated alpha is unpremultiplied; a fourth sample without ExtraSamples counts as associated, as libtiff reads it.
    for (int extraType : {int(EXTRASAMPLE_ASSOCALPHA), -1}) {
        for (size_t i = 0; i < pixels.size(); i += 4)
            for (int c = 0; c < 3; ++c) pixels[i + size_t(c)] = uint8_t((pixels[i + size_t(c)] * pixels[i + 3] + 127) / 255);
        const wxImage associated = Codec::decode(bytesOf(write("associated.tif", false, extraType, ORIENTATION_TOPLEFT)),
                                                 Codec::DecodeOptions());
        REQUIRE(associated.IsOk() && associated.HasAlpha());
        const Rgba q = pixel(associated, 1, 1); // alpha 109
        CHECK_EQ(q.a, 109);
        CHECK(near(q.r, 202, 2) && near(q.g, 28, 2) && near(q.b, 237, 2));
        // Restore straight colors for the next round.
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                uint8_t *p = pixels.data() + (size_t(y) * width + x) * 4;
                p[0] = 202;
                p[1] = uint8_t(17 + x * 11);
                p[2] = uint8_t(250 - y * 13);
            }
    }
}

// ---- PSD

TEST(Codec, psdCompositeIsReadAndUnmatted) {
    const Bytes bytes = bytesOf(Fixtures::psd(2, 1, {0xFFFF0000, 0x80FF8080}));
    const auto header = Codec::header(bytes);
    REQUIRE(header);
    CHECK_EQ(header->kind, Codec::Kind::Psd);
    CHECK_EQ(header->displayWidth, 2);
    CHECK_EQ(header->displayHeight, 1);
    CHECK(header->hasAlpha);
    const wxImage image = Codec::decode(bytes, Codec::DecodeOptions());
    REQUIRE(image.IsOk() && image.HasAlpha());
    CHECK(near(pixel(image, 0, 0), 255, 0, 0, 255, 0));
    // Half-transparent red matted on white is (255,128,128); the reader recovers pure red.
    const Rgba half = pixel(image, 1, 0);
    CHECK_EQ(half.a, 128);
    CHECK(half.r > 250 && half.g < 5 && half.b < 5);

    // EXIF in image resource 1058, found through the same section layout.
    const Bytes tiff = Exif::findBlock(bytesOf(Fixtures::jpegWithExif(4, 4, 6, 35.0, 139.0, true)));
    REQUIRE(!tiff.empty());
    const Bytes withExif = bytesOf(Fixtures::psd(2, 1, {0xFFFF0000, 0xFF0000FF}, tiff.vector()));
    CHECK(near(pixel(Codec::decode(withExif, Codec::DecodeOptions()), 1, 0), 0, 0, 255, 255, 0));
    const auto withHeader = Codec::header(withExif);
    REQUIRE(withHeader);
    CHECK_EQ(withHeader->orientation, 1); // PSD orientation is not applied
    const auto metadata = Codec::metadata(withExif, *withHeader);
    CHECK(metadata.text.Contains(wxString::FromUTF8("TIFF · Orientation  6")));
    CHECK(metadata.latitude && std::abs(*metadata.latitude - 35.0) < 1e-3);
}

// ---- Other formats

TEST(Codec, wxHandlerAndPnmFormats) {
    const wxImage source = gradient(7, 5);
    auto saved = [&](wxBitmapType type) {
        wxMemoryOutputStream out;
        source.SaveFile(out, type);
        Data bytes(out.GetSize());
        out.CopyTo(bytes.data(), bytes.size());
        return bytes;
    };
    struct Case {
        wxBitmapType type;
        const char *name;
        Codec::Kind kind;
        const char *format;
    };
    const Case cases[] = {{wxBITMAP_TYPE_BMP, "a.bmp", Codec::Kind::Bmp, "BMP"},
                          {wxBITMAP_TYPE_PCX, "a.pcx", Codec::Kind::Other, "PCX"},
                          {wxBITMAP_TYPE_TGA, "a.tga", Codec::Kind::Other, "TGA"},
                          {wxBITMAP_TYPE_XPM, "a.xpm", Codec::Kind::Other, "XPM"},
                          {wxBITMAP_TYPE_PNM, "a.ppm", Codec::Kind::Other, "PNM"}};
    for (const Case &c : cases) {
        const Bytes bytes = bytesOf(saved(c.type));
        REQUIRE(!bytes.empty());
        CHECK_EQ(Codec::sniff(bytes, c.name), c.kind);
        const auto header = Codec::header(bytes, c.name);
        REQUIRE(header);
        CHECK_EQ(header->width, 7);
        CHECK_EQ(header->height, 5);
        CHECK_EQ(header->format, wxString(c.format));
        wxString error;
        const wxImage image = Codec::decode(bytes, Codec::DecodeOptions(), &error, c.name);
        REQUIRE(image.IsOk());
        CHECK_EQ(image.GetWidth(), 7);
        // XPM quantizes colors; the others keep them.
        const Rgba corner = pixel(image, 6, 4);
        if (!near(corner, source.GetRed(6, 4), source.GetGreen(6, 4), 90, 255, c.type == wxBITMAP_TYPE_XPM ? 40 : 1))
            Test::fail(__FILE__, __LINE__, wxString::Format("%s pixel (6, 4) is %d,%d,%d,%d, not %d,%d,90,255", c.format, corner.r, corner.g,
                                                            corner.b, corner.a, source.GetRed(6, 4), source.GetGreen(6, 4)).utf8_string());
    }

    // Icons: the largest image is picked.
    wxImage icon = Fixtures::solid(16, 16, wxColour(0, 128, 0, 200), true);
    wxMemoryOutputStream out;
    icon.SaveFile(out, wxBITMAP_TYPE_ICO);
    Data ico(out.GetSize());
    out.CopyTo(ico.data(), ico.size());
    const Bytes icoBytes = bytesOf(ico);
    CHECK_EQ(Codec::sniff(icoBytes), Codec::Kind::Ico);
    const wxImage decodedIcon = Codec::decode(icoBytes, Codec::DecodeOptions());
    REQUIRE(decodedIcon.IsOk());
    CHECK_EQ(decodedIcon.GetWidth(), 16);

    // PNM variants wxImage lacks: bitmaps and 16-bit samples.
    auto pnm = [](const char *text) { return bytesOf(Data(text, text + std::strlen(text))); };
    const wxImage p1 = Codec::decode(pnm("P1\n# bits\n3 2\n1 0 1\n010\n"), Codec::DecodeOptions());
    REQUIRE(p1.IsOk());
    CHECK(near(pixel(p1, 0, 0), 0, 0, 0) && near(pixel(p1, 1, 0), 255, 255, 255) && near(pixel(p1, 1, 1), 0, 0, 0));
    const wxImage p2 = Codec::decode(pnm("P2 2 1 10 0 10\n"), Codec::DecodeOptions());
    REQUIRE(p2.IsOk());
    CHECK(near(pixel(p2, 1, 0), 255, 255, 255));
    Data p4 = {'P', '4', '\n', '9', ' ', '1', '\n', 0x80, 0x80};
    const wxImage bits = Codec::decode(bytesOf(p4), Codec::DecodeOptions());
    REQUIRE(bits.IsOk());
    CHECK(near(pixel(bits, 0, 0), 0, 0, 0) && near(pixel(bits, 1, 0), 255, 255, 255) && near(pixel(bits, 8, 0), 0, 0, 0));
    Data p5 = {'P', '5', ' ', '1', ' ', '1', ' ', '6', '5', '5', '3', '5', '\n', 0x80, 0x00};
    const wxImage deep = Codec::decode(bytesOf(p5), Codec::DecodeOptions());
    REQUIRE(deep.IsOk());
    CHECK(near(pixel(deep, 0, 0), 128, 128, 128, 255, 1));
    // A CR LF header (as wxImage writes on Windows), and a CR alone before data that starts with LF.
    for (const Data &rgb : {Data{'P', '6', '\r', '\n', '1', ' ', '1', '\r', '\n', '2', '5', '5', '\r', '\n', 10, 20, 30},
                            Data{'P', '6', '\r', '1', ' ', '1', '\r', '2', '5', '5', '\r', 10, 20, 30}}) {
        const wxImage image = Codec::decode(bytesOf(rgb), Codec::DecodeOptions());
        REQUIRE(image.IsOk());
        CHECK(near(pixel(image, 0, 0), 10, 20, 30, 255, 0));
    }
    wxString error;
    CHECK(!Codec::decode(pnm("P6 4 4 255\nabc"), Codec::DecodeOptions(), &error).IsOk());
    CHECK(!error.empty());
}

// ---- Color profiles

#ifdef TVIEW_HAVE_LCMS
namespace {
Data savedProfile(cmsHPROFILE profile) {
    cmsUInt32Number size = 0;
    cmsSaveProfileToMem(profile, nullptr, &size);
    Data out(size);
    cmsSaveProfileToMem(profile, out.data(), &size);
    cmsCloseProfile(profile);
    return out;
}

Data displayP3() {
    const cmsCIExyY white = {0.3127, 0.3290, 1.0};
    const cmsCIExyYTRIPLE primaries = {{0.680, 0.320, 1.0}, {0.265, 0.690, 1.0}, {0.150, 0.060, 1.0}};
    const cmsFloat64Number parameters[5] = {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045};
    cmsToneCurve *curve = cmsBuildParametricToneCurve(nullptr, 4, parameters);
    cmsToneCurve *curves[3] = {curve, curve, curve};
    const Data out = savedProfile(cmsCreateRGBProfile(&white, &primaries, curves));
    cmsFreeToneCurve(curve);
    return out;
}

// What Little CMS makes of a Display P3 color in sRGB.
Rgba p3ToSrgb(uint8_t r, uint8_t g, uint8_t b) {
    const Data p3 = displayP3();
    cmsHPROFILE source = cmsOpenProfileFromMem(p3.data(), cmsUInt32Number(p3.size())), srgb = cmsCreate_sRGBProfile();
    cmsHTRANSFORM transform = cmsCreateTransform(source, TYPE_RGB_8, srgb, TYPE_RGB_8, INTENT_PERCEPTUAL, 0);
    const uint8_t in[3] = {r, g, b};
    uint8_t out[3] = {};
    cmsDoTransform(transform, in, out, 1);
    cmsDeleteTransform(transform);
    cmsCloseProfile(source);
    cmsCloseProfile(srgb);
    return {out[0], out[1], out[2], 255};
}
} // namespace
#endif

TEST(Codec, embeddedProfilesConvertToSrgb) {
#ifndef TVIEW_HAVE_LCMS
    SKIP("built without Little CMS");
#else
    const Rgba expected = p3ToSrgb(40, 200, 60);
    CHECK(std::abs(expected.r - 40) + std::abs(expected.g - 200) > 20); // the conversion must show
    const wxImage source = Fixtures::solid(8, 8, wxColour(40, 200, 60));

    const Bytes png = bytesOf(pngWithIcc(source, displayP3()));
    const wxImage converted = Codec::decode(png, Codec::DecodeOptions());
    REQUIRE(converted.IsOk());
    CHECK(near(pixel(converted, 3, 3), expected.r, expected.g, expected.b, 255, 1));

    // An sRGB profile changes nothing.
    const Bytes srgbPng = bytesOf(pngWithIcc(source, savedProfile(cmsCreate_sRGBProfile())));
    CHECK(near(pixel(Codec::decode(srgbPng, Codec::DecodeOptions()), 3, 3), 40, 200, 60, 255, 0));

    // JPEG keeps its profile in APP2; compare against the same file without it.
    const Data plain = Fixtures::jpegOf(source, 100);
    const Rgba unconverted = pixel(Codec::decode(bytesOf(plain), Codec::DecodeOptions()), 3, 3);
    const Rgba expectedJpeg = p3ToSrgb(uint8_t(unconverted.r), uint8_t(unconverted.g), uint8_t(unconverted.b));
    const wxImage jpeg = Codec::decode(bytesOf(withIcc(plain, displayP3())), Codec::DecodeOptions());
    CHECK(near(pixel(jpeg, 3, 3), expectedJpeg.r, expectedJpeg.g, expectedJpeg.b, 255, 1));

    // Animation frames are converted too.
    std::vector<ApngFrame> frames(2);
    frames[0].image = source;
    frames[1].image = source;
    Data apng = apngOf(8, 8, frames);
    const Data profile = displayP3();
    Data iccp;
    append(iccp, "P3\0\0", 4);
    uLongf compressedSize = compressBound(uLong(profile.size()));
    Data compressed(compressedSize);
    compress(compressed.data(), &compressedSize, profile.data(), uLong(profile.size()));
    append(iccp, compressed.data(), compressedSize);
    Data withProfile(apng.begin(), apng.begin() + 33);
    pngChunk(withProfile, "iCCP", iccp);
    withProfile.insert(withProfile.end(), apng.begin() + 33, apng.end());
    auto sequence = FrameSequence::create(bytesOf(withProfile), 0);
    REQUIRE(sequence);
    CHECK(near(pixel(sequence->frame(1), 2, 2), expected.r, expected.g, expected.b, 255, 1));
#endif
}

// ---- HEIF and RAW

TEST(Codec, heifAndAvifWhenEncodersExist) {
#ifndef TVIEW_HAVE_LIBHEIF
    SKIP("built without libheif");
#else
#if LIBHEIF_HAVE_VERSION(1, 13, 0)
    heif_init(nullptr);
#endif
    int tested = 0;
    for (const heif_compression_format format : {heif_compression_HEVC, heif_compression_AV1}) {
        if (!heif_have_encoder_for_format(format)) continue;
        heif_context *context = heif_context_alloc();
        heif_encoder *encoder = nullptr;
        REQUIRE(heif_context_get_encoder_for_format(context, format, &encoder).code == heif_error_Ok);
        heif_encoder_set_lossy_quality(encoder, 95);
        heif_image *image = nullptr;
        heif_image_create(64, 48, heif_colorspace_RGB, heif_chroma_interleaved_RGB, &image);
        heif_image_add_plane(image, heif_channel_interleaved, 64, 48, 8);
        int stride = 0;
        uint8_t *plane = heif_image_get_plane(image, heif_channel_interleaved, &stride);
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x) {
                uint8_t *p = plane + y * stride + x * 3;
                p[0] = 200;
                p[1] = 60;
                p[2] = 30;
            }
        heif_image_handle *handle = nullptr;
        REQUIRE(heif_context_encode_image(context, image, encoder, nullptr, &handle).code == heif_error_Ok);
        Data file;
        heif_writer writer{};
        writer.writer_api_version = 1;
        writer.write = [](heif_context *, const void *data, size_t size, void *user) {
            append(*static_cast<Data *>(user), data, size);
            return heif_error{heif_error_Ok, heif_suberror_Unspecified, "ok"};
        };
        heif_context_write(context, &writer, &file);
        heif_image_handle_release(handle);
        heif_image_release(image);
        heif_encoder_release(encoder);
        heif_context_free(context);

        const Bytes bytes = bytesOf(file);
        CHECK_EQ(Codec::sniff(bytes), Codec::Kind::Heif);
        CHECK_EQ(Codec::isAvif(bytes), format == heif_compression_AV1);
        const auto header = Codec::header(bytes);
        REQUIRE(header);
        CHECK_EQ(header->width, 64);
        CHECK_EQ(header->height, 48);
        CHECK_EQ(header->format, wxString(format == heif_compression_AV1 ? "AVIF" : "HEIF"));
        wxString error;
        const wxImage decoded = Codec::decode(bytes, Codec::DecodeOptions(), &error);
        REQUIRE(decoded.IsOk());
        CHECK(near(pixel(decoded, 30, 20), 200, 60, 30, 255, 12));
        Codec::DecodeOptions scaled;
        scaled.longestEdge = 32;
        CHECK_EQ(Codec::decode(bytes, scaled).GetWidth(), 32);
        ++tested;
    }
#if LIBHEIF_HAVE_VERSION(1, 13, 0)
    heif_deinit();
#endif
    if (tested == 0) SKIP("libheif has no HEVC or AV1 encoder");
#endif
}

TEST(Codec, rawNeedsItsName) {
    // TIFF-based RAW files are told apart by name only.
    const Bytes tiffLike = bytesOf(Data{'I', 'I', '*', 0, 8, 0, 0, 0, 0, 0});
#ifdef TVIEW_HAVE_LIBRAW
    CHECK_EQ(Codec::sniff(tiffLike, "IMG_0001.CR2"), Codec::Kind::Raw);
    CHECK(!Codec::header(tiffLike, "IMG_0001.CR2"));
    wxString error;
    CHECK(!Codec::decode(tiffLike, Codec::DecodeOptions(), &error, "x.nef").IsOk());
    CHECK(!error.empty());
#endif
    CHECK_EQ(Codec::sniff(tiffLike), Codec::Kind::Tiff);
    // A JPEG mislabeled as RAW is still a JPEG.
    CHECK_EQ(Codec::sniff(bytesOf(Fixtures::jpegOf(Fixtures::solid(2, 2, *wxRED))), "x.cr2"), Codec::Kind::Jpeg);
}

TEST(Codec, rawDngPreviewAndProcessing) {
#ifndef TVIEW_HAVE_LIBRAW
    SKIP("built without LibRaw");
#else
    // A linear DNG: a green 16×12 preview in IFD0, the raw data (red on the left) in a SubIFD, turned clockwise.
    const wxString path = Test::tempDir() + wxFileName::GetPathSeparator() + "shot.dng";
#ifdef __WINDOWS__
    TIFF *tif = TIFFOpenW(path.wc_str(), "w");
#else
    TIFF *tif = TIFFOpen(path.fn_str(), "w");
#endif
    REQUIRE(tif);
    auto layout = [&](uint32_t subfile, int width, int height, int bits, uint16_t photometric) {
        TIFFSetField(tif, TIFFTAG_SUBFILETYPE, subfile);
        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, uint32_t(width));
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, uint32_t(height));
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, uint16_t(bits));
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, uint16_t(3));
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, photometric);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, uint16_t(PLANARCONFIG_CONTIG));
        TIFFSetField(tif, TIFFTAG_COMPRESSION, uint16_t(COMPRESSION_NONE));
        TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, uint32_t(height));
    };
    layout(1, 16, 12, 8, PHOTOMETRIC_RGB);
    TIFFSetField(tif, TIFFTAG_ORIENTATION, uint16_t(6));
    TIFFSetField(tif, TIFFTAG_MAKE, "TView");
    TIFFSetField(tif, TIFFTAG_MODEL, "Test");
    const uint8_t version[4] = {1, 4, 0, 0};
    TIFFSetField(tif, TIFFTAG_DNGVERSION, version);
    TIFFSetField(tif, TIFFTAG_DNGBACKWARDVERSION, version);
    TIFFSetField(tif, TIFFTAG_UNIQUECAMERAMODEL, "TView Test");
    const float matrix[9] = {3.2406f, -1.5372f, -0.4986f, -0.9689f, 1.8758f, 0.0415f, 0.0557f, -0.2040f, 1.0570f};
    TIFFSetField(tif, TIFFTAG_COLORMATRIX1, 9, matrix);
    TIFFSetField(tif, TIFFTAG_CALIBRATIONILLUMINANT1, uint16_t(21));
    const float neutral[3] = {1, 1, 1};
    TIFFSetField(tif, TIFFTAG_ASSHOTNEUTRAL, 3, neutral);
    uint64_t subIfd[1] = {0};
    TIFFSetField(tif, TIFFTAG_SUBIFD, uint16_t(1), subIfd);
    std::vector<uint8_t> previewRow(16 * 3);
    for (int x = 0; x < 16; ++x) previewRow[size_t(x) * 3 + 1] = 200;
    for (int y = 0; y < 12; ++y) TIFFWriteScanline(tif, previewRow.data(), uint32_t(y), 0);
    TIFFWriteDirectory(tif);
    layout(0, 64, 48, 16, uint16_t(34892)); // linear raw
    std::vector<uint16_t> rawRow(64 * 3);
    for (int x = 0; x < 64; ++x) {
        rawRow[size_t(x) * 3] = x < 32 ? 40000 : 4000;
        rawRow[size_t(x) * 3 + 1] = 8000;
        rawRow[size_t(x) * 3 + 2] = 4000;
    }
    for (int y = 0; y < 48; ++y) TIFFWriteScanline(tif, rawRow.data(), uint32_t(y), 0);
    TIFFWriteDirectory(tif);
    TIFFClose(tif);

    const Bytes bytes = bytesOf(fileBytes(path));
    CHECK_EQ(Codec::sniff(bytes, path), Codec::Kind::Raw);
    const auto header = Codec::header(bytes, path);
    REQUIRE(header);
    CHECK_EQ(header->format, wxString("RAW"));
    CHECK_EQ(header->width, 64);
    CHECK_EQ(header->height, 48);
    CHECK_EQ(header->orientation, 6);
    CHECK_EQ(header->displayWidth, 48);
    const auto metadata = Codec::metadata(bytes, *header);
    CHECK(metadata.text.Contains(wxString::FromUTF8("TIFF · Make  TView")));
    wxString error;
    // Small enough for the preview.
    Codec::DecodeOptions options;
    options.longestEdge = 16;
    const wxImage preview = Codec::decode(bytes, options, &error, path);
    REQUIRE(preview.IsOk());
    CHECK_EQ(preview.GetWidth(), 12);
    CHECK_EQ(preview.GetHeight(), 16);
    CHECK(near(pixel(preview, 6, 8), 0, 200, 0, 255, 2));
    // Larger than the preview: demosaiced and turned, red on top.
    options.longestEdge = 30;
    const wxImage processed = Codec::decode(bytes, options, &error, path);
    REQUIRE(processed.IsOk());
    CHECK_EQ(processed.GetWidth(), 23);
    CHECK_EQ(processed.GetHeight(), 30);
    const wxImage full = Codec::decode(bytes, Codec::DecodeOptions(), &error, path);
    REQUIRE(full.IsOk());
    CHECK_EQ(full.GetWidth(), 48);
    CHECK_EQ(full.GetHeight(), 64);
    const Rgba top = pixel(full, 24, 8), bottom = pixel(full, 24, 56);
    CHECK(top.r > top.g + 60 && top.r > top.b + 60);
    CHECK(bottom.r < top.r - 60);
#endif
}

// ---- Scaling, effects, limits, threads

TEST(Codec, resizedAveragesAreas) {
    wxImage halves(4, 2);
    halves.SetRGB(wxRect(0, 0, 2, 2), 0, 0, 0);
    halves.SetRGB(wxRect(2, 0, 2, 2), 255, 255, 255);
    const wxImage two = Codec::resized(halves, 2, 1);
    CHECK(near(pixel(two, 0, 0), 0, 0, 0, 255, 0) && near(pixel(two, 1, 0), 255, 255, 255, 255, 0));

    wxImage stripe(3, 1);
    stripe.SetRGB(wxRect(0, 0, 3, 1), 0, 0, 0);
    stripe.SetRGB(1, 0, 255, 255, 255);
    const wxImage thirds = Codec::resized(stripe, 2, 1);
    CHECK(near(pixel(thirds, 0, 0), 85, 85, 85, 255, 1) && near(pixel(thirds, 1, 0), 85, 85, 85, 255, 1));

    // Transparent pixels do not darken the color they are averaged with.
    wxImage edge(2, 1);
    edge.InitAlpha();
    edge.SetRGB(0, 0, 255, 0, 0);
    edge.SetAlpha(0, 0, 255);
    edge.SetRGB(1, 0, 0, 0, 0);
    edge.SetAlpha(1, 0, 0);
    const wxImage merged = Codec::resized(edge, 1, 1);
    REQUIRE(merged.HasAlpha());
    CHECK(near(pixel(merged, 0, 0), 255, 0, 0, 128, 1));

    int w = 4000, h = 3000;
    Codec::scaledToLongestEdge(w, h, 1000);
    CHECK_EQ(w, 1000);
    CHECK_EQ(h, 750);
    Codec::scaledToLongestEdge(w, h, 2000);
    CHECK_EQ(w, 1000); // never enlarged
}

TEST(Codec, effectsMath) {
    ImageEffects effects;
    CHECK(!effects.requiresProcessing());
    wxImage image = Fixtures::solid(3, 3, wxColour(10, 20, 30, 77), true);
    effects.negative = true;
    wxImage out = effects.apply(image);
    CHECK(near(pixel(out, 1, 1), 245, 235, 225, 77, 0));
    effects = ImageEffects();
    effects.gray = true;
    CHECK(near(pixel(effects.apply(Fixtures::solid(1, 1, *wxRED)), 0, 0), 54, 54, 54, 255, 0));
    effects = ImageEffects();
    effects.sepia = true;
    CHECK(near(pixel(effects.apply(Fixtures::solid(1, 1, *wxWHITE)), 0, 0), 255, 255, 239, 255, 0));
    effects = ImageEffects();
    effects.gamma = 2.0;
    CHECK(near(pixel(effects.apply(Fixtures::solid(1, 1, wxColour(128, 128, 128))), 0, 0), 64, 64, 64, 255, 0));
    effects = ImageEffects();
    effects.filter = ImageEffects::Filter::sharpen;
    CHECK(near(pixel(effects.apply(Fixtures::solid(5, 5, wxColour(100, 100, 100))), 2, 2), 100, 100, 100, 255, 0));
    wxImage spot = Fixtures::solid(5, 5, wxColour(100, 100, 100));
    spot.SetRGB(2, 2, 150, 150, 150);
    CHECK(pixel(effects.apply(spot), 2, 2).r > 150);
    CHECK(pixel(effects.apply(spot), 1, 1).r < 100);
    const wxImage gray = ImageEffects::grayscale(Fixtures::solid(2, 2, wxColour(0, 255, 0, 40), true));
    CHECK(near(pixel(gray, 1, 1), 182, 182, 182, 40, 0));
}

TEST(Codec, refusesHugeAndBrokenFiles) {
    // A PNG claiming 30000 × 30000 pixels.
    Data png = Fixtures::png(2, 2);
    for (int i = 0; i < 2; ++i) {
        png[16 + i * 4] = 0;
        png[17 + i * 4] = 0;
        png[18 + i * 4] = 0x75;
        png[19 + i * 4] = 0x30;
    }
    const uint32_t crc = uint32_t(crc32(0, png.data() + 12, 17));
    png[29] = uint8_t(crc >> 24);
    png[30] = uint8_t(crc >> 16);
    png[31] = uint8_t(crc >> 8);
    png[32] = uint8_t(crc);
    const Bytes huge = bytesOf(png);
    CHECK(!Codec::header(huge));
    wxString error;
    CHECK(!Codec::decode(huge, Codec::DecodeOptions(), &error).IsOk());
    CHECK_EQ(error, wxString::FromUTF8("이미지가 너무 큽니다."));

    // A JPEG whose frame header claims 60000 × 60000.
    Data jpeg = Fixtures::jpegOf(Fixtures::solid(8, 8, *wxRED));
    for (size_t i = 2; i + 9 < jpeg.size(); ++i)
        if (jpeg[i] == 0xFF && jpeg[i + 1] == 0xC0) {
            jpeg[i + 5] = jpeg[i + 7] = 0xEA;
            jpeg[i + 6] = jpeg[i + 8] = 0x60;
            break;
        }
    CHECK(!Codec::decode(bytesOf(jpeg), Codec::DecodeOptions(), &error).IsOk());
    CHECK_EQ(error, wxString::FromUTF8("이미지가 너무 큽니다."));

    // Garbage, empty and truncated files fail cleanly.
    Data garbage(4096);
    for (size_t i = 0; i < garbage.size(); ++i) garbage[i] = uint8_t(i * 7919 + 13);
    CHECK(!Codec::decode(bytesOf(garbage), Codec::DecodeOptions(), &error).IsOk());
    CHECK_EQ(error, wxString::FromUTF8("지원하지 않는 이미지 형식입니다."));
    CHECK(!Codec::header(bytesOf(garbage)));
    CHECK(!Codec::decode(Bytes(), Codec::DecodeOptions(), &error).IsOk());
    const Data sources[] = {Fixtures::png(64, 64, *wxBLUE), Fixtures::jpegOf(gradient(64, 64)), Fixtures::gif({5, 5}, 0),
                            webpLossless(gradient(64, 64)), Fixtures::psd(2, 1, {0xFFFF0000, 0xFF00FF00}),
                            Fixtures::apng({*wxRED, *wxBLUE}, {10, 10})};
    for (const Data &whole : sources)
        for (size_t cut : {size_t(3), size_t(20), whole.size() / 2, whole.size() - 1}) {
            const Bytes truncated = bytesOf(Data(whole.begin(), whole.begin() + long(std::min(cut, whole.size()))));
            (void)Codec::header(truncated);
            (void)Codec::decode(truncated, Codec::DecodeOptions(), &error);
            (void)Codec::imageCount(truncated);
            (void)FrameSequence::create(truncated, 0);
        }
    // Corrupt GIF codes stop decoding without reading past the data.
    Data gif = Fixtures::gif({5, 5}, 0);
    for (size_t i = 40; i < gif.size() - 1; ++i) gif[i] ^= 0x5A;
    (void)Codec::decode(bytesOf(gif), Codec::DecodeOptions(), &error);
}

TEST(Codec, decodesConcurrently) {
    const std::vector<Data> files = {Fixtures::jpegWithExif(300, 200, 6), Fixtures::png(120, 80, *wxGREEN),
                                     Fixtures::gif({5, 5, 5}, 0), webpLossless(gradient(90, 60)),
                                     Fixtures::psd(2, 1, {0xFFFF0000, 0xFF00FF00}),
                                     Fixtures::apng({*wxRED, *wxBLUE}, {10, 10}, 30, 20)};
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < 30; ++i) {
                const Bytes bytes = bytesOf(files[size_t(t + i) % files.size()]);
                Codec::DecodeOptions options;
                options.longestEdge = i % 3 == 0 ? 0 : 50;
                wxString error;
                const auto header = Codec::header(bytes);
                const wxImage image = Codec::decode(bytes, options, &error);
                if (!header || !image.IsOk()) ++failures;
                else (void)Codec::metadata(bytes, *header);
            }
        });
    for (std::thread &thread : threads) thread.join();
    CHECK_EQ(failures.load(), 0);
}

TEST(Codec, extensionsAndSniffing) {
    const auto &list = Codec::extensions();
    for (const char *ext : {"jpg", "jpeg", "png", "apng", "gif", "webp", "tif", "tiff", "psd", "psb", "bmp", "ico", "tga", "pbm", "xpm"})
        CHECK(std::find(list.begin(), list.end(), wxString(ext)) != list.end());
#ifdef TVIEW_HAVE_LIBHEIF
    CHECK(std::find(list.begin(), list.end(), wxString("heic")) != list.end());
    CHECK(std::find(list.begin(), list.end(), wxString("avif")) != list.end());
#endif
#ifdef TVIEW_HAVE_LIBRAW
    CHECK(std::find(list.begin(), list.end(), wxString("cr3")) != list.end());
    CHECK(Formats::isImage("/photos/IMG_1.CR3"));
#endif
    for (const wxString &ext : list) CHECK_EQ(ext, ext.Lower());
    CHECK(Formats::isImage("a/b/Picture.JPG"));
    CHECK_EQ(Codec::sniff(bytesOf(Fixtures::png(1, 1))), Codec::Kind::Png);
    CHECK_EQ(Codec::sniff(bytesOf(Fixtures::gif({1}, -1))), Codec::Kind::Gif);
    CHECK_EQ(Codec::sniff(bytesOf(webpLossless(Fixtures::solid(1, 1, *wxRED)))), Codec::Kind::Webp);
    CHECK_EQ(Codec::sniff(bytesOf(Fixtures::psd(1, 1, {0xFF000000}))), Codec::Kind::Psd);
    const Data heic = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'h', 'e', 'i', 'c', 0, 0, 0, 0, 'm', 'i', 'f', '1', 'h', 'e', 'i', 'c'};
    CHECK_EQ(Codec::sniff(bytesOf(heic)), Codec::Kind::Heif);
    CHECK(!Codec::isAvif(bytesOf(heic)));
    const Data avif = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'm', 'i', 'f', '1', 0, 0, 0, 0, 'm', 'i', 'f', '1', 'a', 'v', 'i', 'f'};
    CHECK(Codec::isAvif(bytesOf(avif)));
}

TEST(Codec, corruptedFilesFailSafely) {
    // Deterministic byte flips over small files of every format; decoding must not crash or read out of bounds.
    std::vector<Data> files = {Fixtures::png(9, 7, *wxBLUE), Fixtures::jpegWithExif(16, 8, 6, 10, 20, true),
                               Fixtures::gif({5, 5, 5}, 0), webpLossless(gradient(12, 9)),
                               Fixtures::psd(3, 2, {0xFFFF0000, 0x80FF8080, 0xFF00FF00, 0xFF0000FF, 0x00FFFFFF, 0xFFFFFFFF}),
                               Fixtures::apng({*wxRED, *wxBLUE, *wxGREEN}, {10, 10, 10}, 5, 4),
                               animatedWebp({Fixtures::solid(4, 4, *wxRED), Fixtures::solid(4, 4, *wxBLUE)}, {10, 10}, 0)};
    std::vector<GifFrame> frames;
    frames.push_back({0, 0, 3, 3, {0, 0, 0, 2, 2, 2, 1, 1, 1}, 2, 1, 10, true});
    frames.push_back({1, 1, 2, 2, {3, 2, 1, 0}, 3, 3, 10});
    files.push_back(gifOf(3, 3, frames, 1));
    wxMemoryOutputStream bmp;
    gradient(5, 3).SaveFile(bmp, wxBITMAP_TYPE_BMP);
    Data bmpData(bmp.GetSize());
    bmp.CopyTo(bmpData.data(), bmpData.size());
    files.push_back(bmpData);
    uint32_t seed = 12345;
    auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    for (const Data &original : files) {
        for (int round = 0; round < 60; ++round) {
            Data data = original;
            const int flips = 1 + int(next() % 4);
            for (int i = 0; i < flips; ++i) data[next() % data.size()] = uint8_t(next());
            const Bytes bytes = bytesOf(data);
            wxString error;
            Codec::DecodeOptions options;
            options.longestEdge = round % 2 ? 0 : 3;
            options.frame = round % 5 == 4 ? 1 : 0;
            (void)Codec::decode(bytes, options, &error);
            if (const auto header = Codec::header(bytes)) (void)Codec::metadata(bytes, *header);
            if (auto sequence = FrameSequence::create(bytes, 4))
                for (int f = 0; f < sequence->count(); ++f) (void)sequence->frame(f);
        }
    }
    CHECK(true);
}
