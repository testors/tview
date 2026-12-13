#include "Fixtures.h"
#include "Test.h"
#include "batch/BatchConversion.h"
#include "batch/GifWriter.h"
#include "batch/TiffWriter.h"
#include "core/Bytes.h"
#include "core/Codec.h"
#include "core/Frames.h"
#include "ui/BatchWindow.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dir.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <thread>
#include <tiffio.h>
#ifndef __WINDOWS__
#include <unistd.h>
#endif

namespace {

using Fixtures::Data;

wxString folder(const wxString &name) {
    const wxString path = Test::tempDir() + wxFileName::GetPathSeparator() + name;
    wxFileName::Mkdir(path, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    return path;
}

wxString file(const wxString &name) { return Test::tempDir() + wxFileName::GetPathSeparator() + name; }
wxString in(const wxString &dir, const wxString &name) { return dir + wxFileName::GetPathSeparator() + name; }

Data readAll(const wxString &path) {
    wxFile f;
    if (!wxFileName::FileExists(path) || !f.Open(path)) return {};
    Data bytes(size_t(f.Length()));
    if (!bytes.empty() && f.Read(bytes.data(), bytes.size()) != ssize_t(bytes.size())) return {};
    return bytes;
}

void writeAll(const wxString &path, const Data &bytes) { Fixtures::write(wxFileName(path).GetPath(), wxFileName(path).GetFullName(), bytes); }

wxImage decode(const wxString &path, int frame = 0) {
    Codec::DecodeOptions options;
    options.frame = frame;
    return Codec::decode(Bytes(readAll(path)), options);
}

std::vector<wxString> entries(const wxString &dir) {
    std::vector<wxString> names;
    wxDir d(dir);
    wxString name;
    for (bool more = d.GetFirst(&name, wxEmptyString, wxDIR_FILES | wxDIR_DIRS | wxDIR_HIDDEN); more; more = d.GetNext(&name))
        names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<wxString> names(const std::vector<wxString> &paths) {
    std::vector<wxString> out;
    for (const wxString &path : paths) out.push_back(wxFileName(path).GetFullName());
    return out;
}

wxString joined(const std::vector<wxString> &lines) {
    wxString text;
    for (const wxString &line : lines) text += line + "\n";
    return text;
}

void writeGif(const wxString &path, const std::vector<wxImage> &frames, std::optional<int> loops) {
    GifWriter gif(frames.size() > 1, loops);
    for (size_t i = 0; i < frames.size(); ++i) gif.add(frames[i], 0.12 + double(i) * 0.1);
    writeAll(path, gif.finish());
}

wxImage noise(int width, int height, unsigned seed) {
    std::mt19937 random(seed);
    wxImage image(width, height);
    uint8_t *rgb = image.GetData();
    for (size_t i = 0; i < size_t(width) * size_t(height) * 3; ++i) rgb[i] = uint8_t(random());
    return image;
}

// The NETSCAPE2.0 loop count of a GIF, -1 without one.
int gifLoops(const Data &bytes) {
    static const char tag[] = "NETSCAPE2.0";
    const auto at = std::search(bytes.begin(), bytes.end(), tag, tag + 11);
    if (at == bytes.end() || bytes.end() - at < 16) return -1;
    return Endian::le16(&*(at + 13));
}

struct TiffPage {
    int width = 0, height = 0, samples = 0, bits = 0, extra = -1, compression = 0, predictor = 0;
    Data pixels; // interleaved samples, row after row
};

// Pages read back with libtiff, which also checks the LZW streams.
std::vector<TiffPage> readTiff(const wxString &path) {
    TIFFSetWarningHandler(nullptr);
    TIFFSetErrorHandler(nullptr);
#ifdef __WINDOWS__
    TIFF *tiff = TIFFOpenW(path.wc_str(), "r");
#else
    TIFF *tiff = TIFFOpen(path.fn_str(), "r");
#endif
    std::vector<TiffPage> pages;
    if (!tiff) return pages;
    do {
        TiffPage page;
        uint32_t w = 0, h = 0;
        uint16_t bits = 0, samples = 0, compression = 0, predictor = 0, extraCount = 0;
        uint16_t *extra = nullptr;
        TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &w);
        TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &h);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_COMPRESSION, &compression);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_PREDICTOR, &predictor);
        if (TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &extraCount, &extra) && extraCount > 0) page.extra = extra[0];
        page.width = int(w);
        page.height = int(h);
        page.bits = bits;
        page.samples = samples;
        page.compression = compression;
        page.predictor = predictor;
        const tmsize_t line = TIFFScanlineSize(tiff);
        page.pixels.resize(size_t(line) * h);
        for (uint32_t y = 0; y < h; ++y) {
            if (TIFFReadScanline(tiff, page.pixels.data() + size_t(line) * y, y, 0) < 0) {
                page.pixels.clear();
                break;
            }
        }
        pages.push_back(std::move(page));
    } while (TIFFReadDirectory(tiff));
    TIFFClose(tiff);
    return pages;
}

} // namespace

TEST(Batch, foldersDeduplicateSkipOutputsAndKeepOriginalsOnCollision) {
    const wxString a = folder("originals"), sub = folder("originals/sub"), out = folder("originals/result");
    const wxString one = Fixtures::write(a, "same.png", Fixtures::png(40, 20, *wxWHITE));
    const wxString two = Fixtures::write(sub, "same.png", Fixtures::png(40, 20, *wxBLACK));
    (void)two;
    const Data before = readAll(one);
    const wxString existing = Fixtures::write(out, "same.jpg", Data{'k', 'e', 'e', 'p'});
    Fixtures::write(a, "bad.png", Data{'c', 'o', 'r', 'r', 'u', 'p', 't'});

    BatchOptions options;
    options.resize = BatchOptions::Resize::width;
    options.pixels = 13;
    options.rotation = BatchOptions::Rotation::right;
    options.grayscale = true;
    const BatchReport result = BatchConversion::run({a, one, sub}, out, options);
    CHECK_EQ(result.written, 2);
    REQUIRE(result.errors.size() == 1);
    CHECK(result.errors.front().Contains("bad.png"));
    CHECK(readAll(existing) == (Data{'k', 'e', 'e', 'p'}));
    CHECK(readAll(one) == before);
    for (const char *name : {"same (2).jpg", "same (3).jpg"}) {
        const Data bytes = readAll(in(out, name));
        CHECK_EQ(Codec::sniff(Bytes(bytes)), Codec::Kind::Jpeg);
        CHECK(decode(in(out, name)).GetSize() == wxSize(13, 26));
    }
    std::vector<wxString> errors;
    std::vector<wxString> direct = names(BatchConversion::inputs({a}, out, false, errors));
    std::sort(direct.begin(), direct.end());
    CHECK(direct == (std::vector<wxString>{"bad.png", "same.png"}));
}

TEST(Batch, foldersSkipHiddenItemsAndLinks) {
    const wxString a = folder("album"), hidden = folder("album/.hidden");
    Fixtures::writeImage(a, "b 10.png", 4, 4);
    Fixtures::writeImage(a, "b 9.png", 4, 4);
    Fixtures::writeImage(a, ".dot.png", 4, 4);
    Fixtures::writeImage(hidden, "inside.png", 4, 4);
#ifndef __WINDOWS__
    const wxString outside = folder("outside");
    Fixtures::writeImage(outside, "linked.png", 4, 4);
    REQUIRE(symlink(outside.fn_str(), in(a, "link").fn_str()) == 0);
#endif
    std::vector<wxString> errors;
    const std::vector<wxString> found = names(BatchConversion::inputs({a}, folder("out"), true, errors));
    CHECK(found == (std::vector<wxString>{"b 9.png", "b 10.png"}));
    CHECK(errors.empty());

    // Missing and unsupported selections are reported.
    const wxString text = Fixtures::write(Test::tempDir(), "notes.txt", Data{'x'});
    BatchConversion::inputs({file("missing.png"), text}, folder("out"), true, errors);
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].Contains(K("파일을 찾을 수 없습니다.")));
    CHECK(errors[1].Contains(K("지원하지 않는 파일 형식입니다.")));
}

TEST(Batch, outputSizeFollowsRotationAndLimits) {
    BatchOptions options;
    CHECK(options.outputSize(wxSize(40, 20)) == wxSize(40, 20));
    options.rotation = BatchOptions::Rotation::left;
    options.resize = BatchOptions::Resize::height;
    options.pixels = 80;
    CHECK(options.outputSize(wxSize(40, 20)) == wxSize(20, 40)); // shrink only
    options.shrinkOnly = false;
    CHECK(options.outputSize(wxSize(40, 20)) == wxSize(40, 80));
    options.pixels = 200000;
    CHECK_THROWS(options.outputSize(wxSize(40, 20)));
    options.pixels = 0;
    CHECK_THROWS(options.outputSize(wxSize(40, 20)));
}

TEST(Batch, gifKeepsFramesTimingsAndLoopCount) {
    const wxString src = file("sequence.gif"), out = folder("output");
    writeGif(src, {Fixtures::solid(40, 20, *wxWHITE), Fixtures::solid(40, 20, *wxBLACK)}, 3);
    BatchOptions options;
    options.format = BatchFormat::Gif;
    options.resize = BatchOptions::Resize::longest;
    options.pixels = 16;
    const BatchReport result = BatchConversion::run({src}, out, options);
    REQUIRE(result.written == 1);
    const Data bytes = readAll(in(out, "sequence.gif"));
    CHECK_EQ(gifLoops(bytes), 3);
    const std::shared_ptr<FrameSequence> frames = FrameSequence::create(Bytes(bytes), 0);
    REQUIRE(frames);
    REQUIRE(frames->count() == 2);
    for (int i = 0; i < 2; ++i) {
        CHECK(std::fabs(frames->delay(i) - (0.12 + i * 0.1)) <= 0.011);
        const wxImage frame = frames->fullFrame(i);
        CHECK(frame.GetSize() == wxSize(16, 8));
        CHECK(std::abs(int(frame.GetRed(3, 3)) - (i == 0 ? 255 : 0)) <= 13);
    }
    options.format = BatchFormat::Png;
    const BatchReport still = BatchConversion::run({src}, out, options);
    CHECK_EQ(still.written, 1);
    CHECK_EQ(Codec::imageCount(Bytes(readAll(in(out, "sequence.png")))), 1);

    // A GIF without a loop count keeps playing once.
    writeAll(file("once.gif"), Fixtures::gif({5, 7}, -1));
    options.format = BatchFormat::Gif;
    REQUIRE(BatchConversion::run({file("once.gif")}, out, options).written == 1);
    CHECK_EQ(gifLoops(readAll(in(out, "once.gif"))), -1);
}

TEST(Batch, gifWriterKeepsExactColorsAndTransparency) {
    // 255 distinct colors in random order exercise the LZW table resets; alpha 0 must stay transparent.
    wxImage image(64, 64);
    image.InitAlpha();
    std::mt19937 random(7);
    std::uniform_int_distribution<int> value(0, 254);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const int v = value(random);
            if (x < 2) {
                image.SetRGB(x, y, 9, 9, 9);
                image.SetAlpha(x, y, 0);
            } else {
                image.SetRGB(x, y, uint8_t(v), uint8_t(255 - v), uint8_t((v * 7) & 255));
                image.SetAlpha(x, y, 255);
            }
        }
    const wxString path = file("exact.gif");
    writeGif(path, {image}, std::nullopt);
    const wxImage decoded = decode(path);
    REQUIRE(decoded.GetSize() == image.GetSize());
    REQUIRE(decoded.HasAlpha());
    int mismatches = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            if (x < 2) mismatches += decoded.GetAlpha(x, y) != 0;
            else
                mismatches += decoded.GetAlpha(x, y) != 255 || decoded.GetRed(x, y) != image.GetRed(x, y) ||
                              decoded.GetGreen(x, y) != image.GetGreen(x, y) || decoded.GetBlue(x, y) != image.GetBlue(x, y);
        }
    CHECK_EQ(mismatches, 0);

    // A photo-like frame is quantized to at most 256 colors.
    const wxString photo = file("noise.gif");
    writeGif(photo, {noise(200, 150, 3), noise(200, 150, 4)}, 0);
    const Data bytes = readAll(photo);
    CHECK_EQ(Codec::imageCount(Bytes(bytes)), 2);
    CHECK(decode(photo).GetSize() == wxSize(200, 150));
    CHECK_EQ(gifLoops(bytes), 0);
}

TEST(Batch, tiffKeepsFramesAsPagesAndStraightAlpha) {
    const wxString out = folder("out");
    const wxString gif = file("pages.gif");
    writeGif(gif, {Fixtures::solid(8, 4, *wxWHITE), Fixtures::solid(8, 4, *wxBLACK)}, 0);
    BatchOptions options;
    options.format = BatchFormat::Tiff;
    BatchReport report = BatchConversion::run({gif}, out, options);
    REQUIRE(report.written == 1);
    std::vector<TiffPage> pages = readTiff(in(out, "pages.tiff"));
    REQUIRE(pages.size() == 2);
    for (int i = 0; i < 2; ++i) {
        CHECK(wxSize(pages[i].width, pages[i].height) == wxSize(8, 4));
        CHECK_EQ(pages[i].bits, 8);
        CHECK_EQ(pages[i].compression, COMPRESSION_LZW);
        CHECK_EQ(pages[i].predictor, PREDICTOR_HORIZONTAL);
        REQUIRE(!pages[i].pixels.empty());
        CHECK_EQ(int(pages[i].pixels[0]), i == 0 ? 255 : 0);
    }

    // Straight alpha: the hidden color of a transparent pixel is cleared, the rest kept exactly.
    wxImage rgba(3, 1);
    rgba.InitAlpha();
    const uint8_t colors[3][4] = {{255, 7, 35, 0}, {201, 5, 36, 1}, {80, 17, 33, 255}};
    for (int x = 0; x < 3; ++x) {
        rgba.SetRGB(x, 0, colors[x][0], colors[x][1], colors[x][2]);
        rgba.SetAlpha(x, 0, colors[x][3]);
    }
    Fixtures::write(Test::tempDir(), "rgba.png", Fixtures::pngOf(rgba));
    options.clearTransparentRGB = true;
    report = BatchConversion::run({file("rgba.png")}, out, options);
    REQUIRE(report.written == 1);
    pages = readTiff(in(out, "rgba.tiff"));
    REQUIRE(pages.size() == 1);
    CHECK_EQ(pages[0].bits, 8);
    CHECK_EQ(pages[0].samples, 4);
    CHECK_EQ(pages[0].extra, int(EXTRASAMPLE_UNASSALPHA));
    REQUIRE(pages[0].pixels.size() == 12);
    for (int x = 0; x < 3; ++x)
        for (int c = 0; c < 4; ++c) CHECK_EQ(int(pages[0].pixels[size_t(4 * x + c)]), x == 0 && c < 3 ? 0 : int(colors[x][c]));

    // Noise exercises the LZW table resets of every strip.
    const wxImage rgb = noise(300, 300, 11);
    Fixtures::write(Test::tempDir(), "noise.png", Fixtures::pngOf(rgb));
    options.clearTransparentRGB = false;
    report = BatchConversion::run({file("noise.png")}, out, options);
    REQUIRE(report.written == 1);
    pages = readTiff(in(out, "noise.tiff"));
    REQUIRE(pages.size() == 1);
    CHECK_EQ(pages[0].samples, 3);
    CHECK(pages[0].pixels == Data(rgb.GetData(), rgb.GetData() + 300 * 300 * 3));
    const wxImage back = decode(in(out, "noise.tiff"));
    CHECK(back.IsOk() && std::memcmp(back.GetData(), rgb.GetData(), 300 * 300 * 3) == 0);
}

TEST(Batch, orientationUpscaleEffectsAndSameDirectory) {
    const wxString input = file("photo.jpg");
    // EXIF orientation 6 (rotate clockwise) and a GPS position: the image is shown 20×40.
    const Data jpeg = Fixtures::withExif(Fixtures::jpegOf(Fixtures::solid(40, 20, wxColour(230, 51, 51))),
                                         Fixtures::exifTiff(6, 37.5, 127.0, true));
    writeAll(input, jpeg);
    const std::optional<Codec::Header> header = Codec::header(Bytes(jpeg));
    REQUIRE(header);
    CHECK(wxSize(header->displayWidth, header->displayHeight) == wxSize(20, 40));

    BatchOptions options;
    options.resize = BatchOptions::Resize::height;
    options.pixels = 80;
    options.shrinkOnly = false;
    options.grayscale = true;
    const BatchReport result = BatchConversion::run({input}, Test::tempDir(), options);
    REQUIRE(result.written == 1);
    const Data written = readAll(file("photo (2).jpg"));
    const wxImage image = decode(file("photo (2).jpg"));
    REQUIRE(image.IsOk());
    CHECK(image.GetSize() == wxSize(40, 80));
    CHECK(std::abs(int(image.GetRed(8, 8)) - int(image.GetGreen(8, 8))) <= 7);
    CHECK(readAll(input) == jpeg);
    // Plain conversions do not copy EXIF or GPS.
    static const char exif[] = "Exif\0\0";
    CHECK(std::search(written.begin(), written.end(), exif, exif + 6) == written.end());
}

TEST(Batch, jpegFlattensTransparencyOnWhite) {
    wxImage clear = Fixtures::solid(8, 8, wxColour(10, 200, 30), true);
    std::memset(clear.GetAlpha(), 0, 64);
    Fixtures::write(Test::tempDir(), "clear.png", Fixtures::pngOf(clear));
    const wxString out = folder("out");
    REQUIRE(BatchConversion::run({file("clear.png")}, out, BatchOptions()).written == 1);
    const wxImage image = decode(in(out, "clear.jpg"));
    REQUIRE(image.IsOk());
    CHECK(!image.HasAlpha());
    CHECK(image.GetRed(4, 4) >= 250 && image.GetGreen(4, 4) >= 250 && image.GetBlue(4, 4) >= 250);
}

TEST(Batch, cancelKeepsCompletedFilesAndCleansStaging) {
    const wxString out = folder("out");
    const std::vector<wxString> files = {Fixtures::writeImage(Test::tempDir(), "a.png", 40, 20, *wxWHITE),
                                         Fixtures::writeImage(Test::tempDir(), "b.png", 40, 20, *wxWHITE)};
    std::atomic<bool> cancel{false};
    const BatchReport result = BatchConversion::run(
        files, out, BatchOptions(), [&](int index, int, const wxString &) { if (index == 1) cancel = true; }, &cancel);
    CHECK(result.cancelled);
    CHECK_EQ(result.written, 1);
    CHECK(entries(out) == (std::vector<wxString>{"a.jpg"}));
}

TEST(Batch, availableFormatsAndMixedOriginalFormats) {
    const wxString src = Fixtures::writeImage(Test::tempDir(), "input.png", 128, 96, *wxWHITE);
    const wxString out = folder("out");
    REQUIRE(BatchFormat::isAvailable(BatchFormat::Jpeg));
    for (const BatchFormat format : BatchFormat::available()) {
        BatchOptions options;
        options.format = format;
        const BatchReport result = BatchConversion::run({src}, out, options);
        if (result.written != 1) Test::fail(__FILE__, __LINE__, (format.name() + ": " + joined(result.errors)).utf8_string());
        const Data bytes = readAll(in(out, "input." + format.fileExtension()));
        const Codec::Kind expected[] = {Codec::Kind::Jpeg, Codec::Kind::Png, Codec::Kind::Heif,
                                        Codec::Kind::Tiff, Codec::Kind::Gif, Codec::Kind::Heif};
        CHECK_EQ(Codec::sniff(Bytes(bytes)), expected[int(format)]);
        if (format == BatchFormat::Avif || format == BatchFormat::Heic) {
            CHECK_EQ(Codec::isAvif(Bytes(bytes)), format == BatchFormat::Avif);
            CHECK(decode(in(out, "input." + format.fileExtension())).GetSize() == wxSize(128, 96));
        }
    }
    BatchOptions options;
    options.format = std::nullopt;
    options.resize = BatchOptions::Resize::longest;
    options.pixels = 16;
    const wxString resized = folder("resized");
    const BatchReport mixed = BatchConversion::run({src, in(out, "input.jpg")}, resized, options);
    if (mixed.written != 2) Test::fail(__FILE__, __LINE__, joined(mixed.errors).utf8_string());
    for (const char *ext : {"png", "jpg"}) CHECK_EQ(decode(in(resized, wxString("input.") + ext)).GetWidth(), 16);
}

TEST(Batch, concurrentExportsNeverReplaceAnotherResult) {
    const wxString input = Fixtures::writeImage(Test::tempDir(), "same.png", 40, 20, *wxBLACK);
    const wxString out = folder("out");
    std::vector<std::thread> runs;
    std::atomic<int> written{0};
    for (int i = 0; i < 12; ++i)
        runs.emplace_back([&] { written += BatchConversion::run({input}, out, BatchOptions()).written; });
    for (std::thread &run : runs) run.join();
    CHECK_EQ(written.load(), 12);
    CHECK_EQ(entries(out).size(), size_t(12));
}

TEST(Batch, windowRunsInBackgroundAndReportsResults) {
    const wxString source = folder("source"), out = folder("out");
    Fixtures::writeImage(source, "a.png", 30, 20);
    Fixtures::writeImage(source, "b.png", 30, 20);
    Fixtures::write(source, "broken.png", Data{'n', 'o'});
    bool closed = false;
    auto *window = new BatchWindow({source});
    window->onClosed = [&] { closed = true; };
    auto *format = wxDynamicCast(window->FindWindow("format"), wxChoice);
    auto *resize = wxDynamicCast(window->FindWindow("resize"), wxChoice);
    auto *pixels = wxDynamicCast(window->FindWindow("pixels"), wxTextCtrl);
    auto *status = wxDynamicCast(window->FindWindow("status"), wxStaticText);
    auto *errors = wxDynamicCast(window->FindWindow("errors"), wxButton);
    auto *reveal = wxDynamicCast(window->FindWindow("reveal"), wxButton);
    REQUIRE(format && resize && pixels && status && errors && reveal);
    CHECK_EQ(format->GetStringSelection(), wxString("JPEG"));
    CHECK(!pixels->IsEnabled());
    CHECK(!errors->IsShown() && !reveal->IsShown());

    // A size is needed once a resize mode is chosen.
    resize->SetSelection(1);
    wxCommandEvent choose(wxEVT_CHOICE, resize->GetId());
    choose.SetEventObject(resize);
    choose.SetInt(1);
    resize->GetEventHandler()->ProcessEvent(choose);
    CHECK(pixels->IsEnabled());
    pixels->ChangeValue("0");
    window->runInto(out);
    CHECK(!window->isRunning());
    CHECK_EQ(status->GetLabel(), K("크기를 1픽셀 이상으로 입력하세요."));

    pixels->ChangeValue("10");
    window->runInto(out);
    CHECK(window->isRunning());
    CHECK(!format->IsEnabled());
    REQUIRE(Test::waitFor([&] { return !window->isRunning(); }, 20000));
    CHECK_EQ(status->GetLabel(), K("2개 저장 · 오류 1개"));
    CHECK(errors->IsShown() && reveal->IsShown());
    CHECK(format->IsEnabled());
    CHECK(entries(out) == (std::vector<wxString>{"a.jpg", "b.jpg"}));
    CHECK_EQ(decode(in(out, "a.jpg")).GetWidth(), 10);

    // stop() while idle answers at once; Destroy() reports the close.
    bool stopped = false;
    window->stop([&] { stopped = true; });
    CHECK(stopped);
    window->Destroy();
    CHECK(Test::waitFor([&] { return closed; }));
}

TEST(Batch, windowStopCancelsAndRemovesStaging) {
    const wxString source = folder("many"), out = folder("out");
    for (int i = 0; i < 40; ++i) Fixtures::write(source, wxString::Format("n%02d.png", i), Fixtures::pngOf(noise(300, 300, unsigned(i))));
    bool closed = false;
    auto *window = new BatchWindow({source});
    window->onClosed = [&] { closed = true; };
    window->runInto(out);
    REQUIRE(window->isRunning());
    bool stopped = false;
    window->stop([&] { stopped = true; });
    REQUIRE(Test::waitFor([&] { return stopped; }, 20000));
    CHECK(!window->isRunning());
    for (const wxString &name : entries(out)) CHECK(!name.StartsWith(".TView-"));
    auto *status = wxDynamicCast(window->FindWindow("status"), wxStaticText);
    REQUIRE(status);
    CHECK(status->GetLabel().StartsWith(K("중단됨 · ")) || status->GetLabel().Contains(K("개 저장 · 오류")));
    window->Destroy();
    CHECK(Test::waitFor([&] { return closed; }));
}
