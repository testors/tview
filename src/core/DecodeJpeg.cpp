#include "CodecFormats.h"
#include "ColorProfile.h"
#include "Errors.h"
#include "Exif.h"

#include <algorithm>
#include <climits>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <map>

extern "C" {
#include <jpeglib.h>
}

namespace CodecImpl {
namespace {

struct ErrorManager {
    jpeg_error_mgr base;
    jmp_buf jump;
};

void onError(j_common_ptr info) { longjmp(reinterpret_cast<ErrorManager *>(info->err)->jump, 1); }
void onMessage(j_common_ptr, int) {} // corrupt-data warnings: decode what is there

struct Jpeg {
    jpeg_decompress_struct info{};
    ErrorManager error{};
    bool created = false;
    ~Jpeg() {
        if (created) jpeg_destroy_decompress(&info);
    }
};

// Every step that calls into libjpeg arms its own setjmp and keeps only trivially destructible locals,
// so the longjmp of an error never skips a C++ destructor.
bool readHeader(Jpeg &j, const Bytes &bytes, bool saveIcc) {
    if (bytes.size() > ULONG_MAX) return false;
    j.info.err = jpeg_std_error(&j.error.base);
    j.error.base.error_exit = onError;
    j.error.base.emit_message = onMessage;
    if (setjmp(j.error.jump)) return false;
    jpeg_create_decompress(&j.info);
    j.created = true;
    jpeg_mem_src(&j.info, const_cast<unsigned char *>(bytes.data()), static_cast<unsigned long>(bytes.size()));
    if (saveIcc) jpeg_save_markers(&j.info, JPEG_APP0 + 2, 0xFFFF);
    return jpeg_read_header(&j.info, TRUE) == JPEG_HEADER_OK;
}

// libjpeg picks the smallest scale it supports that is at least scale_num/scale_denom.
bool start(Jpeg &j, unsigned scale, J_COLOR_SPACE space) {
    if (setjmp(j.error.jump)) return false;
    j.info.scale_num = scale;
    j.info.scale_denom = 8;
    j.info.out_color_space = space;
    return jpeg_start_decompress(&j.info);
}

enum class Rows { Rgb, Gray, Cmyk };

bool readRows(Jpeg &j, uint8_t *pixels, size_t stride, Rows rows, uint8_t *cmykRow, bool inverted,
              const ColorProfile::Transform *cmykProfile) {
    if (setjmp(j.error.jump)) return false;
    const size_t width = j.info.output_width;
    while (j.info.output_scanline < j.info.output_height) {
        uint8_t *row = pixels + size_t(j.info.output_scanline) * stride;
        JSAMPROW target = rows == Rows::Cmyk ? cmykRow : row;
        if (jpeg_read_scanlines(&j.info, &target, 1) != 1) return false;
        if (rows == Rows::Gray) {
            for (size_t x = width; x-- > 0;) row[x * 3] = row[x * 3 + 1] = row[x * 3 + 2] = row[x];
        } else if (rows == Rows::Cmyk) {
            if (cmykProfile) {
                cmykProfile->convert(cmykRow, row, width);
                continue;
            }
            // Adobe writes CMYK inverted (255 is no ink); others write it plainly.
            for (size_t x = 0; x < width; ++x) {
                const uint8_t *s = cmykRow + x * 4;
                const int c = inverted ? s[0] : 255 - s[0], m = inverted ? s[1] : 255 - s[1];
                const int y = inverted ? s[2] : 255 - s[2], k = inverted ? s[3] : 255 - s[3];
                row[x * 3] = uint8_t(c * k / 255);
                row[x * 3 + 1] = uint8_t(m * k / 255);
                row[x * 3 + 2] = uint8_t(y * k / 255);
            }
        }
    }
    return true;
}

// The ICC profile, split over APP2 markers with sequence numbers.
std::vector<uint8_t> iccFromMarkers(const jpeg_decompress_struct &info) {
    std::map<int, std::pair<const uint8_t *, size_t>> parts;
    for (jpeg_saved_marker_ptr m = info.marker_list; m; m = m->next)
        if (m->marker == JPEG_APP0 + 2 && m->data_length > 14 && std::memcmp(m->data, "ICC_PROFILE\0", 12) == 0)
            parts[m->data[12]] = {m->data + 14, size_t(m->data_length) - 14};
    std::vector<uint8_t> icc;
    for (const auto &part : parts) icc.insert(icc.end(), part.second.first, part.second.first + part.second.second);
    return icc;
}

} // namespace

std::optional<Codec::Header> jpegHeader(const Bytes &bytes) {
    Jpeg j;
    if (!readHeader(j, bytes, false)) return std::nullopt;
    Codec::Header h;
    h.width = int(j.info.image_width);
    h.height = int(j.info.image_height);
    if (tooLarge(uint64_t(h.width), uint64_t(h.height))) return std::nullopt;
    h.format = "JPEG";
    h.orientation = Exif::read(bytes).orientation;
    return h;
}

Picture jpegDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    if (options.frame > 0) {
        error = missingFrame(options.frame);
        return out;
    }
    Jpeg j;
    if (!readHeader(j, bytes, true)) {
        error = K("JPEG 파일을 읽을 수 없습니다.");
        return out;
    }
    const uint64_t width = j.info.image_width, height = j.info.image_height;
    if (tooLarge(width, height)) {
        error = K("이미지가 너무 큽니다.");
        return out;
    }
    const bool cmyk = j.info.jpeg_color_space == JCS_CMYK || j.info.jpeg_color_space == JCS_YCCK;
    const bool gray = j.info.jpeg_color_space == JCS_GRAYSCALE;
    const bool inverted = j.info.saw_Adobe_marker;
    out.icc = iccFromMarkers(j.info);
    unsigned scale = 8;
    if (options.longestEdge > 0) {
        const uint64_t edge = std::max(width, height);
        for (unsigned m = 1; m < 8; ++m)
            if ((edge * m + 7) / 8 >= uint64_t(options.longestEdge)) {
                scale = m;
                break;
            }
    }
    if (!start(j, scale, cmyk ? JCS_CMYK : gray ? JCS_GRAYSCALE : JCS_RGB)) {
        error = K("JPEG 파일을 읽을 수 없습니다.");
        return out;
    }
    const int outWidth = int(j.info.output_width), outHeight = int(j.info.output_height);
    wxImage image(outWidth, outHeight, false);
    if (!image.IsOk()) {
        error = K("이미지 메모리를 확보할 수 없습니다.");
        return out;
    }
    std::shared_ptr<ColorProfile::Transform> cmykProfile;
    std::vector<uint8_t> cmykRow;
    if (cmyk) {
        using Input = ColorProfile::Transform::Input;
        cmykProfile = ColorProfile::Transform::toSrgb(out.icc.data(), out.icc.size(), inverted ? Input::InvertedCmyk : Input::Cmyk);
        cmykRow.resize(size_t(outWidth) * 4);
        out.icc.clear(); // a CMYK profile applies here or not at all
    }
    const Rows rows = cmyk ? Rows::Cmyk : gray ? Rows::Gray : Rows::Rgb;
    if (!readRows(j, image.GetData(), size_t(outWidth) * 3, rows, cmykRow.data(), inverted, cmykProfile.get())) {
        error = K("JPEG 파일을 읽을 수 없습니다.");
        return out;
    }
    out.image = image;
    out.orientation = Exif::read(bytes).orientation;
    return out;
}

} // namespace CodecImpl
