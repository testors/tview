#include "Codec.h"
#include "CodecFormats.h"
#include "Exif.h"

#include <wx/datetime.h>

#include <algorithm>
#include <cstring>
#include <map>

namespace Codec {
namespace {

// Runs of whitespace become one space, with none at either end.
wxString simplified(const wxString &text) {
    wxString out;
    bool space = false;
    for (wxUniChar c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') {
            space = !out.empty();
            continue;
        }
        if (space) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

wxString utf8OrLatin1(const uint8_t *data, size_t length) {
    const wxString text = wxString::FromUTF8(reinterpret_cast<const char *>(data), length);
    return text.empty() && length ? wxString(reinterpret_cast<const char *>(data), wxConvISO8859_1, length) : text;
}

// COM segments before the image data.
std::vector<wxString> jpegComments(const Bytes &bytes) {
    std::vector<wxString> out;
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    size_t pos = 2;
    while (pos + 4 <= n && p[pos] == 0xFF) {
        const uint8_t marker = p[pos + 1];
        if (marker == 0xFF) {
            ++pos;
            continue;
        }
        if (marker == 0xD9 || marker == 0xDA) break;
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            pos += 2;
            continue;
        }
        const size_t length = Endian::be16(p + pos + 2);
        if (length < 2 || length > n - pos - 2) break;
        if (marker == 0xFE) out.push_back(utf8OrLatin1(p + pos + 4, length - 2));
        pos += 2 + length;
    }
    return out;
}

} // namespace

Metadata metadata(const Bytes &bytes, const Header &header) {
    std::vector<wxString> top;
    top.push_back(wxString::Format("PixelWidth  %d", header.width));
    top.push_back(wxString::Format("PixelHeight  %d", header.height));
    if (header.orientation != 1) top.push_back(wxString::Format("Orientation  %d", header.orientation));
    top.push_back(wxString::Format("HasAlpha  %d", header.hasAlpha ? 1 : 0));
    if (header.frames > 1) top.push_back(wxString::Format("FrameCount  %d", header.frames));
    if (!header.format.empty()) top.push_back("Format  " + header.format.Upper());
    std::sort(top.begin(), top.end());

    std::map<wxString, std::vector<wxString>> groups;
    auto add = [&](const wxString &group, const wxString &key, const wxString &value) {
        const wxString text = simplified(value);
        if (!key.empty() && !text.empty() && text.length() < 2000) groups[group].push_back(key + "  " + text);
    };
    Exif::Info exif;
    try {
#ifdef TVIEW_HAVE_LIBHEIF
        if (header.kind == Kind::Heif) exif = Exif::parseTiff(Bytes(CodecImpl::heifExif(bytes)));
        else
#endif
            exif = Exif::read(bytes);
        for (const Exif::Field &field : exif.fields) add(field.group, field.key, field.value);
#ifdef TVIEW_HAVE_LIBRAW
        // CR3, RAF and other RAW containers keep EXIF where this reader does not look; LibRaw knows the basics.
        if (header.kind == Kind::Raw && exif.fields.empty())
            if (const auto raw = CodecImpl::rawInfo(bytes)) {
                add("TIFF", "Make", raw->make);
                add("TIFF", "Model", raw->model);
                if (raw->timestamp > 0) add("TIFF", "DateTime", wxDateTime(time_t(raw->timestamp)).Format("%Y:%m:%d %H:%M:%S"));
                if (raw->iso > 0) add("Exif", "ISOSpeedRatings", wxString::FromCDouble(raw->iso));
                if (raw->shutter > 0) add("Exif", "ExposureTime", wxString::FromCDouble(raw->shutter));
                if (raw->aperture > 0) add("Exif", "FNumber", wxString::FromCDouble(raw->aperture));
                if (raw->focalLength > 0) add("Exif", "FocalLength", wxString::FromCDouble(raw->focalLength));
                add("Exif", "LensModel", raw->lens);
            }
#endif
        if (header.kind == Kind::Png)
            for (const auto &entry : CodecImpl::pngText(bytes)) add("PNG", entry.first, entry.second);
        if (header.kind == Kind::Jpeg)
            for (const wxString &comment : jpegComments(bytes)) add("JPEG", "Comment", comment);
    } catch (const std::exception &) {
    }

    wxString text;
    for (const wxString &line : top) text += (text.empty() ? "" : "\n") + line;
    for (auto &group : groups) {
        std::sort(group.second.begin(), group.second.end());
        for (const wxString &entry : group.second) text += "\n" + group.first + wxString::FromUTF8(" · ") + entry;
    }
    Metadata out;
    out.text = text;
    out.latitude = exif.latitude;
    out.longitude = exif.longitude;
    return out;
}

} // namespace Codec
