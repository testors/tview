#include "Fixtures.h"
#include "Test.h"
#include "batch/BatchConversion.h"
#include "batch/TiffWriter.h"
#include "batch/TransparentPixels.h"
#include "core/Bytes.h"
#include "core/Codec.h"
#include "ui/BatchWindow.h"

#include <wx/base64.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <tiffio.h>

#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include "lodepng.h"
}

namespace {

using Fixtures::Data;

Data png(const Data &pixels, unsigned width, unsigned height, unsigned depth = 8) {
    unsigned char *bytes = nullptr;
    size_t size = 0;
    LodePNGState state;
    lodepng_state_init(&state);
    state.encoder.auto_convert = 0;
    state.info_raw.bitdepth = depth;
    state.info_png.color.bitdepth = depth;
    state.info_png.gama_defined = 1;
    state.info_png.gama_gamma = 45455;
    const unsigned error = lodepng_encode(&bytes, &size, pixels.data(), width, height, &state);
    lodepng_state_cleanup(&state);
    const Data out = error ? Data() : Data(bytes, bytes + size);
    std::free(bytes);
    return out;
}

Data rgba(const Data &data, unsigned depth = 8) {
    unsigned char *bytes = nullptr;
    unsigned w = 0, h = 0;
    const unsigned error = lodepng_decode_memory(&bytes, &w, &h, data.data(), data.size(), LCT_RGBA, depth);
    Data out;
    if (!error) out.assign(bytes, bytes + size_t(w) * h * 4 * (depth / 8));
    std::free(bytes);
    return out;
}

Data readAll(const wxString &path) {
    wxFile f;
    if (!wxFileName::FileExists(path) || !f.Open(path)) return {};
    Data bytes(size_t(f.Length()));
    if (!bytes.empty() && f.Read(bytes.data(), bytes.size()) != ssize_t(bytes.size())) return {};
    return bytes;
}

Data base64(const char *text) {
    const wxMemoryBuffer buffer = wxBase64Decode(text);
    const auto *bytes = static_cast<const uint8_t *>(buffer.GetData());
    return Data(bytes, bytes + buffer.GetDataLen());
}

bool contains(const Data &data, const char *text) {
    const size_t n = std::strlen(text);
    return std::search(data.begin(), data.end(), text, text + n) != data.end();
}

void append(Data &out, const Data &more) { out.insert(out.end(), more.begin(), more.end()); }
Data bytes(const char *text, size_t n) { return Data(text, text + n); }
Data text(const char *value) { return bytes(value, std::strlen(value)); }

Data be(int64_t n, int count = 4) {
    Data out;
    for (int i = count - 1; i >= 0; --i) out.push_back(uint8_t((n >> (i * 8)) & 0xff));
    return out;
}

Data operator+(Data a, const Data &b) {
    append(a, b);
    return a;
}

Data resource(int id, const Data &contents) {
    return text("8BIM") + be(id, 2) + bytes("\x01\x41", 2) + be(int64_t(contents.size())) + contents + Data(contents.size() % 2, 0);
}

Data layeredPSD(const Data &resources, bool notes) {
    const Data color = bytes("\xeb\x54\x03", 3);
    Data header = text("8BPS") + be(1, 2) + Data(6, 0);
    header = header + be(3, 2) + be(1) + be(1) + be(8, 2) + be(3, 2) + be(0);
    Data record = be(0) + be(0) + be(1) + be(1) + be(3, 2);
    for (int i = 0; i < 3; ++i) record = record + be(i, 2) + be(3);
    record = record + text("8BIMnorm") + bytes("\xff\0\0\0", 4);
    const Data editingData = text("8BIMcmls") + be(0) + be(4) + bytes("\x01\x02\x03\x04", 4);
    const Data descriptor = be(16) + be(1) + Data(2, 0) + be(8) + text("metadata") + be(1) + be(9) + text("layerTimedoub") + Data(9, 0);
    const Data timestamp = text("8BIMcust") + be(0) + be(int64_t(descriptor.size())) + descriptor;
    const Data items = be(notes ? 2 : 1) + editingData + (notes ? timestamp : Data());
    const Data tagged = text("8BIMshmd") + be(int64_t(items.size())) + items;
    const Data extra = be(0) + be(0) + Data(1, 3) + text("Ink") + tagged;
    record = record + be(int64_t(extra.size())) + extra;
    Data info = be(1, 2) + record;
    for (uint8_t pixel : color) info = info + Data(2, 0) + Data(1, pixel);
    if (info.size() % 2) info.push_back(0);
    Data layers = be(int64_t(info.size())) + info + be(0);
    if (notes) layers = layers + text("8BIMAnno") + be(12) + text("private note");
    return header + be(int64_t(resources.size())) + resources + be(int64_t(layers.size())) + layers + Data(2, 0) + color;
}

struct Folders {
    wxString root = Test::tempDir(), output;
    Folders() {
        output = root + wxFileName::GetPathSeparator() + "out";
        wxFileName::Mkdir(output, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    }
    wxString file(const wxString &name) const { return root + wxFileName::GetPathSeparator() + name; }
    wxString result(const wxString &name) const { return output + wxFileName::GetPathSeparator() + name; }
    wxString write(const wxString &name, const Data &data) const { return Fixtures::write(root, name, data); }
    BatchReport optimize(const std::vector<wxString> &files, const std::function<void(BatchOptions &)> &configure) const {
        BatchOptions options;
        options.format = std::nullopt;
        configure(options);
        return BatchConversion::run(files, output, options);
    }
};

std::string joined(const BatchReport &report) {
    std::string text;
    for (const wxString &line : report.errors) text += line.utf8_string() + "\n";
    return text;
}

#define CHECK_WRITTEN(report, count)                                                          \
    do {                                                                                      \
        if ((report).written != (count)) Test::fail(__FILE__, __LINE__, "written: " + joined(report)); \
    } while (0)

// Pages as 8-bit RGBA, read back with libtiff.
std::vector<Data> tiffPages(const wxString &path, int &width) {
    TIFFSetWarningHandler(nullptr);
    TIFFSetErrorHandler(nullptr);
#ifdef __WINDOWS__
    TIFF *tiff = TIFFOpenW(path.wc_str(), "r");
#else
    TIFF *tiff = TIFFOpen(path.fn_str(), "r");
#endif
    std::vector<Data> pages;
    if (!tiff) return pages;
    do {
        uint32_t w = 0, h = 0;
        uint16_t samples = 0;
        TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &w);
        TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &h);
        TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
        width = int(w);
        const tmsize_t line = TIFFScanlineSize(tiff);
        Data page(size_t(line) * h);
        for (uint32_t y = 0; y < h; ++y)
            if (TIFFReadScanline(tiff, page.data() + size_t(line) * y, y, 0) < 0) page.clear();
        if (samples != 4) page.clear();
        pages.push_back(page);
    } while (TIFFReadDirectory(tiff));
    TIFFClose(tiff);
    return pages;
}

template <typename T> T *named(wxWindow *window, const char *name) { return wxDynamicCast(window->FindWindow(name), T); }

void click(wxCheckBox *box) {
    box->SetValue(!box->GetValue());
    wxCommandEvent event(wxEVT_CHECKBOX, box->GetId());
    event.SetEventObject(box);
    event.SetInt(box->GetValue());
    box->GetEventHandler()->ProcessEvent(event);
}

void choose(wxChoice *choice, int index) {
    choice->SetSelection(index);
    wxCommandEvent event(wxEVT_CHOICE, choice->GetId());
    event.SetEventObject(choice);
    event.SetInt(index);
    choice->GetEventHandler()->ProcessEvent(event);
}

} // namespace

TEST(Optimization, cleanOnlyChangesFullyTransparentPixelsAt8And16Bits) {
    const Folders f;
    for (const unsigned depth : {8u, 16u}) {
        const Data samples = depth == 8 ? Data{171, 5, 71, 0, 249, 1, 36, 1, 255, 11, 67, 255}
                                        : Data{255, 1, 0, 7, 35, 4, 0, 0, 201, 11, 5, 3, 36, 7, 0, 1, 80, 17, 0, 5, 33, 8, 255, 255};
        const Data original = png(samples, 3, 1, depth);
        const wxString input = f.write(wxString::Format("test%u.png", depth), original);
        const BatchReport report = f.optimize({input}, [](BatchOptions &o) { o.clearTransparentRGB = true; });
        CHECK_WRITTEN(report, 1);
        const Data encoded = readAll(f.result(wxFileName(input).GetFullName()));
        Data expected = samples;
        for (unsigned i = 0; i < 3 * depth / 8; ++i) expected[i] = 0;
        CHECK(rgba(encoded, depth) == expected);
        CHECK(contains(encoded, "gAMA"));
        CHECK(readAll(input) == original);
    }
}

TEST(Optimization, lossyPNGReducesBytesAndPaletteWhilePreservingAlphaEndpoints) {
    const Folders f;
    Data pixels;
    uint32_t seed = 42;
    for (int y = 0; y < 160; ++y)
        for (int x = 0; x < 256; ++x) {
            seed = seed * 1664525u + 1013904223u;
            const uint8_t alphas[4] = {0, 100, 255, 255};
            pixels.insert(pixels.end(), {uint8_t(x), uint8_t(y), uint8_t(seed >> 24), alphas[x % 4]});
        }
    const Data original = png(pixels, 256, 160);
    const wxString input = f.write("palette.png", original);
    const BatchReport report = f.optimize({input}, [](BatchOptions &o) {
        o.quantizePNG = true;
        o.clearTransparentRGB = true;
    });
    CHECK_WRITTEN(report, 1);
    const Data out = readAll(f.result("palette.png"));
    REQUIRE(out.size() > 26);
    CHECK(out.size() < original.size() * 3 / 4);
    CHECK_EQ(int(out[25]), 3); // indexed PNG
    const Data decoded = rgba(out);
    REQUIRE(decoded.size() == pixels.size());
    int64_t error = 0, count = 0;
    int alphaMismatches = 0, hiddenColors = 0;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        alphaMismatches += decoded[i + 3] != pixels[i + 3];
        if (pixels[i + 3] == 0) {
            hiddenColors += decoded[i] != 0 || decoded[i + 1] != 0 || decoded[i + 2] != 0;
        } else {
            for (int c = 0; c < 3; ++c) error += std::abs(int(pixels[i + size_t(c)]) - int(decoded[i + size_t(c)]));
            count += 3;
        }
    }
    CHECK_EQ(alphaMismatches, 0);
    CHECK_EQ(hiddenColors, 0);
    CHECK(double(error) / double(count) < 18);
}

TEST(Optimization, quantizeOnlyKeepsSmallerOriginalAndDoesNotTouchOtherFiles) {
    const Folders f;
    const Data tiny = base64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABAQAAAAA3bvkkAAAACklEQVR42mNgAAAAAgAB5Sfe/AAAAABJRU5ErkJggg==");
    const Data jpeg = Fixtures::jpegOf(Fixtures::solid(1, 1, wxColour(73, 101, 2)));
    const wxString input = f.write("tiny.png", tiny), other = f.write("other.jpg", jpeg);
    const BatchReport report = f.optimize({input, other}, [](BatchOptions &o) { o.quantizePNG = true; });
    CHECK_WRITTEN(report, 2);
    CHECK(readAll(f.result("other.jpg")) == jpeg);
    CHECK(readAll(f.result("tiny.png")) == tiny);
}

TEST(Optimization, nativeGIFClearsOnlyTransparentFramePalette) {
    const Folders f;
    // Two frames share a global red/white table. Index 0 is transparent only in frame one.
    const Data header = text("GIF89a") + bytes("\x01\0\x01\0\x80\0\0\xe6\x09\x08\xff\xff\xff", 13);
    const Data frame = bytes("\x2c\0\0\0\0\x01\0\x01\0\0\x02\x02\x44\x01\0", 15);
    const Data data = header + bytes("\x21\xf9\x04\x01\x0a\0\0\0", 8) + frame + frame + bytes("\x3b", 1);
    const wxString input = f.write("two.gif", data);
    const BatchReport report = f.optimize({input}, [](BatchOptions &o) { o.clearTransparentRGB = true; });
    CHECK_WRITTEN(report, 1);
    const Data out = readAll(f.result("two.gif"));
    REQUIRE(out.size() > 40);
    CHECK(Data(out.begin() + 13, out.begin() + 16) == bytes("\xe6\x09\x08", 3));
    CHECK(Data(out.begin() + 37, out.begin() + 40) == Data(3, 0));
    CHECK_EQ(Codec::imageCount(Bytes(out)), 2);
    CHECK(readAll(input) == data);
}

TEST(Optimization, layeredPSDAndPNGCanBeOptimizedTogether) {
    const Folders f;
    const Data preserved = resource(1039, text("an ICC profile stays")) + resource(4002, bytes("\x07\x20\x0b", 3));
    Data metadata;
    for (int id : {1008, 1028, 1036, 1058, 1059, 1060, 1086}) append(metadata, resource(id, text("private information")));
    const Data original = layeredPSD(metadata + preserved, true);
    const wxString input = f.write("editable.psd", original);
    const wxString pngInput = f.write("icon.png", png({255, 88, 1, 0}, 1, 1));
    const BatchReport report = f.optimize({input, pngInput}, [](BatchOptions &o) {
        o.stripPSDMetadata = true;
        o.clearTransparentRGB = true;
        o.quantizePNG = true;
    });
    CHECK_WRITTEN(report, 2);
    const Data cleaned = readAll(f.result("editable.psd"));
    CHECK(cleaned == layeredPSD(preserved, false));
    CHECK(readAll(input) == original);
    CHECK(Codec::decode(Bytes(cleaned), {}).IsOk());
    CHECK(rgba(readAll(f.result("icon.png"))) == (Data{0, 0, 0, 0}));

    const wxString invalid = f.write("truncated.psd", Data(original.begin(), original.begin() + 35));
    const BatchReport failed = f.optimize({invalid}, [](BatchOptions &o) { o.stripPSDMetadata = true; });
    CHECK_EQ(failed.errors.size(), size_t(1));
    CHECK(!wxFileName::FileExists(f.result("truncated.psd")));

    // Layered PSDs keep their layers only without pixel edits.
    const BatchReport edited = f.optimize({input}, [](BatchOptions &o) {
        o.stripPSDMetadata = true;
        o.grayscale = true;
    });
    REQUIRE(edited.errors.size() == 1);
    CHECK(edited.errors.front().Contains(K("레이어를 유지하는 PSD")));
}

TEST(Optimization, straightAlphaTIFFAndPNGOutputAfterResize) {
    const Folders f;
    wxImage image(3, 1);
    image.InitAlpha();
    const uint8_t pixels[12] = {66, 77, 88, 0, 202, 65, 251, 107, 12, 13, 14, 255};
    for (int x = 0; x < 3; ++x) {
        image.SetRGB(x, 0, pixels[4 * x], pixels[4 * x + 1], pixels[4 * x + 2]);
        image.SetAlpha(x, 0, pixels[4 * x + 3]);
    }
    const wxImage cleaned = TransparentPixels::clear(image);
    CHECK(cleaned.HasAlpha());
    CHECK(cleaned.GetRed(0, 0) == 0 && cleaned.GetGreen(0, 0) == 0 && cleaned.GetBlue(0, 0) == 0 && cleaned.GetAlpha(0, 0) == 0);
    CHECK(cleaned.GetRed(1, 0) == 202 && cleaned.GetAlpha(1, 0) == 107 && cleaned.GetBlue(2, 0) == 14);
    CHECK_EQ(int(image.GetRed(0, 0)), 66); // the original is untouched

    TiffWriter writer;
    writer.add(image);
    writer.add(image);
    const wxString input = f.write("rgba.tiff", writer.finish());
    const BatchReport report = f.optimize({input}, [](BatchOptions &o) { o.clearTransparentRGB = true; });
    CHECK_WRITTEN(report, 1);
    int width = 0;
    const std::vector<Data> pages = tiffPages(f.result("rgba.tiff"), width);
    REQUIRE(pages.size() == 2);
    for (const Data &page : pages) {
        REQUIRE(page.size() == 12);
        CHECK(Data(page.begin(), page.begin() + 4) == Data(4, 0));
        // Translucent colors survive exactly: 8-bit RGBA TIFFs are read without a premultiplied round trip.
        CHECK(Data(page.begin() + 4, page.end()) == Data(pixels + 4, pixels + 12));
    }
    const BatchReport converted = f.optimize({input}, [](BatchOptions &o) {
        o.format = BatchFormat::Png;
        o.resize = BatchOptions::Resize::width;
        o.pixels = 2;
        o.quantizePNG = true;
        o.clearTransparentRGB = true;
    });
    CHECK_WRITTEN(converted, 1);
    const std::optional<Codec::Header> header = Codec::header(Bytes(readAll(f.result("rgba.png"))));
    REQUIRE(header);
    CHECK_EQ(header->width, 2);
}

TEST(Optimization, optimizationCheckboxesSelectOriginalFormatAndRespectExplicitFormat) {
    auto *window = new BatchWindow({Test::tempDir()});
    auto *format = named<wxChoice>(window, "format");
    auto *clean = named<wxCheckBox>(window, "clearRGB");
    auto *lossy = named<wxCheckBox>(window, "quantize");
    auto *strip = named<wxCheckBox>(window, "stripPSD");
    REQUIRE(format && clean && lossy && strip);
    CHECK_EQ(format->GetStringSelection(), wxString("JPEG"));
    CHECK(clean->GetToolTipText().Contains(K("숨은 색")));
    click(clean);
    click(lossy);
    click(strip);
    CHECK_EQ(format->GetStringSelection(), K("원본 형식 유지"));
    CHECK(clean->GetValue() && lossy->GetValue() && strip->GetValue());
    choose(format, format->FindString("PNG"));
    CHECK(!strip->IsEnabled());
    CHECK(!strip->GetValue());
    CHECK(lossy->GetValue());
    CHECK(clean->GetValue());
    choose(format, format->FindString("JPEG"));
    CHECK(!clean->IsEnabled() && !clean->GetValue());
    CHECK(!lossy->IsEnabled() && !lossy->GetValue());
    window->Destroy();
    Test::waitFor([] { return false; }, 50);
}

TEST(Optimization, indexedTransparencyAndAnimatedPNGInOneBatch) {
    const Folders f;
    const Data indexed = base64(
        "iVBORw0KGgoAAAANSUhEUgAAAAMAAAABAgMAAABmjvwnAAAACVBMVEXeiBRGU3oXey1+pAD2AAAAA3RSTlMAAf/ObxoSAAAACklEQVR4nGOQAAAAGgAZLYj0NgAAAABJRU5ErkJggg==");
    const Data animation = base64(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAACGFjVEwAAAACAAAAAh2D8lwAAAAaZmNUTAAAAAAAAAABAAAAAQAAAAAAAAAAAAEACgAAWn8w0AAAAA1JREFUeJxjSGHiZAAAAa0AcEODnoQAAAAaZmNUTAAAAAEAAAABAAAAAQAAAAAAAAAAAAEACgAAwQzaBAAAABFmZEFUAAAAAnicY+BxYP4PAAH6AU8rvgXgAAAAAElFTkSuQmCC");
    const wxString still = f.write("palette.png", indexed), animated = f.write("animated.png", animation);
    const BatchReport report = f.optimize({animated, still}, [](BatchOptions &o) { o.clearTransparentRGB = true; });
    CHECK_EQ(report.written, 1);
    REQUIRE(report.errors.size() == 1);
    CHECK(report.errors.front().Contains(K("애니메이션 PNG")));
    CHECK(readAll(animated) == animation);
    CHECK(!wxFileName::FileExists(f.result("animated.png")));
    CHECK(rgba(readAll(f.result("palette.png"))) == (Data{0, 0, 0, 0, 70, 83, 122, 1, 23, 123, 45, 255}));
}
