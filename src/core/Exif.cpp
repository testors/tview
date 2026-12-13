#include "Exif.h"
#include "Psd.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <locale>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>

namespace Exif {
namespace {

enum Group { TiffGroup, ExifGroup, GpsGroup };

const char *tagName(Group group, uint16_t tag) {
    static const std::unordered_map<uint16_t, const char *> tiff = {
        {0x0100, "ImageWidth"}, {0x0101, "ImageLength"}, {0x0102, "BitsPerSample"}, {0x0103, "Compression"},
        {0x0106, "PhotometricInterpretation"}, {0x010D, "DocumentName"}, {0x010E, "ImageDescription"},
        {0x010F, "Make"}, {0x0110, "Model"}, {0x0112, "Orientation"}, {0x0115, "SamplesPerPixel"},
        {0x011A, "XResolution"}, {0x011B, "YResolution"}, {0x0128, "ResolutionUnit"}, {0x0131, "Software"},
        {0x0132, "DateTime"}, {0x013B, "Artist"}, {0x013C, "HostComputer"}, {0x013E, "WhitePoint"},
        {0x013F, "PrimaryChromaticities"}, {0x0142, "TileWidth"}, {0x0143, "TileLength"},
        {0x0213, "YCbCrPositioning"}, {0x8298, "Copyright"}};
    static const std::unordered_map<uint16_t, const char *> exif = {
        {0x829A, "ExposureTime"}, {0x829D, "FNumber"}, {0x8822, "ExposureProgram"}, {0x8824, "SpectralSensitivity"},
        {0x8827, "ISOSpeedRatings"}, {0x8830, "SensitivityType"}, {0x8832, "RecommendedExposureIndex"},
        {0x9000, "ExifVersion"}, {0x9003, "DateTimeOriginal"}, {0x9004, "DateTimeDigitized"},
        {0x9010, "OffsetTime"}, {0x9011, "OffsetTimeOriginal"}, {0x9012, "OffsetTimeDigitized"},
        {0x9101, "ComponentsConfiguration"}, {0x9102, "CompressedBitsPerPixel"}, {0x9201, "ShutterSpeedValue"},
        {0x9202, "ApertureValue"}, {0x9203, "BrightnessValue"}, {0x9204, "ExposureBiasValue"},
        {0x9205, "MaxApertureValue"}, {0x9206, "SubjectDistance"}, {0x9207, "MeteringMode"},
        {0x9208, "LightSource"}, {0x9209, "Flash"}, {0x920A, "FocalLength"}, {0x9214, "SubjectArea"},
        {0x9286, "UserComment"}, {0x9290, "SubsecTime"}, {0x9291, "SubsecTimeOriginal"},
        {0x9292, "SubsecTimeDigitized"}, {0xA000, "FlashPixVersion"}, {0xA001, "ColorSpace"},
        {0xA002, "PixelXDimension"}, {0xA003, "PixelYDimension"}, {0xA20E, "FocalPlaneXResolution"},
        {0xA20F, "FocalPlaneYResolution"}, {0xA210, "FocalPlaneResolutionUnit"}, {0xA215, "ExposureIndex"},
        {0xA217, "SensingMethod"}, {0xA300, "FileSource"}, {0xA301, "SceneType"}, {0xA401, "CustomRendered"},
        {0xA402, "ExposureMode"}, {0xA403, "WhiteBalance"}, {0xA404, "DigitalZoomRatio"},
        {0xA405, "FocalLenIn35mmFilm"}, {0xA406, "SceneCaptureType"}, {0xA407, "GainControl"},
        {0xA408, "Contrast"}, {0xA409, "Saturation"}, {0xA40A, "Sharpness"}, {0xA40C, "SubjectDistRange"},
        {0xA420, "ImageUniqueID"}, {0xA430, "CameraOwnerName"}, {0xA431, "BodySerialNumber"},
        {0xA432, "LensSpecification"}, {0xA433, "LensMake"}, {0xA434, "LensModel"}, {0xA435, "LensSerialNumber"}};
    static const std::unordered_map<uint16_t, const char *> gps = {
        {0x00, "GPSVersion"}, {0x01, "LatitudeRef"}, {0x02, "Latitude"}, {0x03, "LongitudeRef"},
        {0x04, "Longitude"}, {0x05, "AltitudeRef"}, {0x06, "Altitude"}, {0x07, "TimeStamp"},
        {0x08, "Satellites"}, {0x09, "Status"}, {0x0A, "MeasureMode"}, {0x0B, "DOP"}, {0x0C, "SpeedRef"},
        {0x0D, "Speed"}, {0x0E, "TrackRef"}, {0x0F, "Track"}, {0x10, "ImgDirectionRef"}, {0x11, "ImgDirection"},
        {0x12, "MapDatum"}, {0x17, "DestBearingRef"}, {0x18, "DestBearing"}, {0x1B, "ProcessingMethod"},
        {0x1D, "DateStamp"}, {0x1F, "HPositioningError"}};
    const auto &table = group == TiffGroup ? tiff : group == ExifGroup ? exif : gps;
    const auto it = table.find(tag);
    return it == table.end() ? nullptr : it->second;
}

const char *groupName(Group group) {
    switch (group) {
    case TiffGroup: return "TIFF";
    case ExifGroup: return "Exif";
    case GpsGroup: return "GPS";
    }
    return "";
}

int typeSize(uint16_t type) {
    switch (type) {
    case 1: case 2: case 6: case 7: return 1;
    case 3: case 8: return 2;
    case 4: case 9: case 11: case 13: return 4;
    case 5: case 10: case 12: return 8;
    default: return 0;
    }
}

// Numbers in the C locale, whatever the app's locale: integers plainly, others with 8 significant digits.
wxString numberText(double v) {
    if (std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 1e15) return wxString::FromUTF8(std::to_string(std::llround(v)));
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(8);
    out << v;
    return wxString::FromUTF8(out.str());
}

wxString joinList(const std::vector<wxString> &parts) {
    if (parts.size() == 1) return parts.front();
    wxString out = "(";
    for (size_t i = 0; i < parts.size(); ++i) out += (i ? ", " : "") + parts[i];
    return out + ")";
}

struct Walker {
    const uint8_t *data = nullptr;
    size_t size = 0;
    bool little = true;
    Info info;
    std::set<uint32_t> visited;
    std::optional<double> lat, lon;
    wxString latRef, lonRef;

    bool fits(uint64_t offset, uint64_t length) const { return offset <= size && length <= size - offset; }
    uint16_t u16(uint64_t o) const { return little ? Endian::le16(data + o) : Endian::be16(data + o); }
    uint32_t u32(uint64_t o) const { return little ? Endian::le32(data + o) : Endian::be32(data + o); }

    std::optional<double> number(uint16_t type, uint64_t at) const {
        switch (type) {
        case 1: case 7: return double(data[at]);
        case 6: return double(int8_t(data[at]));
        case 3: return double(u16(at));
        case 8: return double(int16_t(u16(at)));
        case 4: case 13: return double(u32(at));
        case 9: return double(int32_t(u32(at)));
        case 5: {
            const uint32_t den = u32(at + 4);
            if (den == 0) return std::nullopt;
            return double(u32(at)) / den;
        }
        case 10: {
            const int32_t den = int32_t(u32(at + 4));
            if (den == 0) return std::nullopt;
            return double(int32_t(u32(at))) / den;
        }
        case 11: {
            const uint32_t bits = u32(at);
            float f;
            std::memcpy(&f, &bits, 4);
            return double(f);
        }
        case 12: {
            const uint64_t bits = little ? uint64_t(u32(at)) | uint64_t(u32(at + 4)) << 32 : uint64_t(u32(at)) << 32 | u32(at + 4);
            double d;
            std::memcpy(&d, &bits, 8);
            return d;
        }
        default: return std::nullopt;
        }
    }

    // Decimal degrees from degrees, minutes and seconds.
    std::optional<double> degrees(uint16_t type, uint64_t at, uint32_t count) const {
        if ((type != 5 && type != 10) || count < 1) return std::nullopt;
        double total = 0, unit = 1;
        for (uint32_t i = 0; i < std::min<uint32_t>(count, 3); ++i) {
            const auto part = number(type, at + i * 8);
            if (!part) return std::nullopt;
            total += *part / unit;
            unit *= 60;
        }
        return total;
    }

    void walk(uint32_t offset, Group group, int depth) {
        if (depth > 3 || visited.count(offset) || !fits(offset, 2)) return;
        visited.insert(offset);
        const uint16_t count = u16(offset);
        if (count > 1024 || !fits(uint64_t(offset) + 2, uint64_t(count) * 12)) return;
        for (uint16_t i = 0; i < count; ++i) {
            const uint64_t entry = uint64_t(offset) + 2 + uint64_t(i) * 12;
            const uint16_t tag = u16(entry), type = u16(entry + 2);
            const uint32_t n = u32(entry + 4);
            const int unit = typeSize(type);
            if (unit == 0 || n == 0 || n > 1u << 24) continue;
            const uint64_t length = uint64_t(unit) * n;
            const uint64_t at = length <= 4 ? entry + 8 : uint64_t(u32(entry + 8));
            if (!fits(at, length)) continue;
            if (group == TiffGroup && (tag == 0x8769 || tag == 0x8825) && (type == 4 || type == 13)) {
                walk(u32(at), tag == 0x8769 ? ExifGroup : GpsGroup, depth + 1);
                continue;
            }
            if (group == TiffGroup && tag == 0x0112 && type == 3) {
                const int value = u16(at);
                if (value >= 1 && value <= 8) info.orientation = value;
            }
            const char *name = tagName(group, tag);
            if (!name) continue;
            wxString value;
            if (group == GpsGroup && (tag == 0x02 || tag == 0x04)) {
                const auto v = degrees(type, at, n);
                if (!v) continue;
                (tag == 0x02 ? lat : lon) = v;
                value = wxString::FromCDouble(*v, 6);
            } else if (group == GpsGroup && tag == 0x07 && type == 5 && n == 3) {
                const auto h = number(type, at), m = number(type, at + 8), s = number(type, at + 16);
                if (!h || !m || !s) continue;
                const wxString seconds = wxString::FromCDouble(*s, 2);
                value = wxString::Format("%02d:%02d:", int(*h), int(*m)) + (*s < 10 ? "0" : "") + seconds;
            } else if (type == 2) {
                const char *text = reinterpret_cast<const char *>(data + at);
                const size_t end = std::find(text, text + length, '\0') - text;
                value = wxString::FromUTF8(text, end);
                if (value.empty() && end > 0) value = wxString(text, wxConvISO8859_1, end);
                value.Trim(true).Trim(false);
                if (group == GpsGroup && tag == 0x01) latRef = value;
                if (group == GpsGroup && tag == 0x03) lonRef = value;
            } else if (tag == 0x9286) {
                // UserComment: an 8-byte character code, then text.
                if (length <= 8 || std::memcmp(data + at, "ASCII\0\0\0", 8) != 0) continue;
                const char *text = reinterpret_cast<const char *>(data + at + 8);
                const size_t end = std::find(text, text + (length - 8), '\0') - text;
                value = wxString(text, wxConvISO8859_1, end);
                value.Trim(true).Trim(false);
            } else if (type == 7) {
                if (length > 8) continue; // binary data, which the macOS app leaves out too
                bool printable = true;
                for (uint64_t k = 0; k < length; ++k) printable = printable && data[at + k] >= 0x20 && data[at + k] < 0x7f;
                if (printable && (tag == 0x9000 || tag == 0xA000)) {
                    value = wxString(reinterpret_cast<const char *>(data + at), wxConvISO8859_1, size_t(length));
                } else {
                    std::vector<wxString> parts;
                    for (uint64_t k = 0; k < length; ++k) parts.push_back(wxString::Format("%d", data[at + k]));
                    value = joinList(parts);
                }
            } else {
                std::vector<wxString> parts;
                for (uint32_t k = 0; k < std::min<uint32_t>(n, 16); ++k) {
                    const auto v = number(type, at + uint64_t(k) * unit);
                    parts.push_back(v ? numberText(*v) : wxString("?"));
                }
                if (n > 16) parts.push_back(wxString::FromUTF8("…"));
                value = joinList(parts);
            }
            if (value.empty()) continue;
            info.fields.push_back({groupName(group), name, value});
        }
    }
};

Bytes stripPrefix(const Bytes &block) {
    return block.startsWith("Exif\0\0", 6) ? block.slice(6, block.size() - 6) : block;
}

} // namespace

Info parseTiff(const Bytes &tiff) {
    if (tiff.size() < 8) return {};
    Walker w;
    w.data = tiff.data();
    w.size = tiff.size();
    if (tiff.startsWith("II*\0", 4)) w.little = true;
    else if (tiff.startsWith("MM\0*", 4)) w.little = false;
    else return {};
    w.walk(w.u32(4), TiffGroup, 0);
    if (w.lat && w.lon && std::fabs(*w.lat) <= 90 && std::fabs(*w.lon) <= 180) {
        w.info.latitude = w.latRef.StartsWith("S") ? -std::fabs(*w.lat) : *w.lat;
        w.info.longitude = w.lonRef.StartsWith("W") ? -std::fabs(*w.lon) : *w.lon;
    }
    return w.info;
}

Bytes findBlock(const Bytes &file) {
    const uint8_t *p = file.data();
    const size_t n = file.size();
    if (file.startsWith("II*\0", 4) || file.startsWith("MM\0*", 4)) return file;
    if (n >= 4 && p[0] == 0xFF && p[1] == 0xD8) {
        size_t pos = 2;
        while (pos + 4 <= n) {
            if (p[pos] != 0xFF) return {};
            const uint8_t marker = p[pos + 1];
            if (marker == 0xFF) { ++pos; continue; }
            if (marker == 0xD9 || marker == 0xDA) return {};
            if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) { pos += 2; continue; }
            const size_t length = Endian::be16(p + pos + 2);
            if (length < 2 || length > n - pos - 2) return {};
            if (marker == 0xE1 && length >= 8 && std::memcmp(p + pos + 4, "Exif\0\0", 6) == 0)
                return file.slice(pos + 10, length - 8);
            pos += 2 + length;
        }
        return {};
    }
    if (file.startsWith("\x89PNG\r\n\x1a\n", 8)) {
        size_t pos = 8;
        for (int guard = 0; guard < 100000 && pos + 12 <= n; ++guard) {
            const uint64_t length = Endian::be32(p + pos);
            if (length > n - pos - 12) return {};
            if (std::memcmp(p + pos + 4, "eXIf", 4) == 0) return stripPrefix(file.slice(pos + 8, size_t(length)));
            if (std::memcmp(p + pos + 4, "IEND", 4) == 0) return {};
            pos += 12 + size_t(length);
        }
        return {};
    }
    if (n >= 12 && std::memcmp(p, "RIFF", 4) == 0 && std::memcmp(p + 8, "WEBP", 4) == 0) {
        size_t pos = 12;
        for (int guard = 0; guard < 100000 && pos + 8 <= n; ++guard) {
            const uint64_t length = Endian::le32(p + pos + 4);
            if (length > n - pos - 8) return {};
            if (std::memcmp(p + pos, "EXIF", 4) == 0) return stripPrefix(file.slice(pos + 8, size_t(length)));
            pos += 8 + size_t(length) + (length & 1);
        }
        return {};
    }
    if (file.startsWith("8BPS", 4)) {
        // Photoshop keeps EXIF in image resource 1058.
        const auto layout = Psd::sections(file);
        const auto blocks = layout ? Psd::resources(file, *layout) : std::nullopt;
        if (!blocks) return {};
        for (const Psd::Resource &r : *blocks)
            if (r.signature == "8BIM" && r.id == 1058) return stripPrefix(file.slice(size_t(r.data), size_t(r.size)));
    }
    return {};
}

Info read(const Bytes &file) {
    const Bytes block = findBlock(file);
    if (block.empty()) return {};
    return parseTiff(block);
}

} // namespace Exif
