#include "Fixtures.h"
#include "core/Bytes.h"

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/mstream.h>
#include <archive.h>
#include <archive_entry.h>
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
