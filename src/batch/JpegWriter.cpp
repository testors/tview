#include "JpegWriter.h"
#include "core/Errors.h"

#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <jpeglib.h>

namespace JpegWriter {
namespace {

struct ErrorManager {
    jpeg_error_mgr base;
    std::jmp_buf jump;
    char message[JMSG_LENGTH_MAX];
};

void onError(j_common_ptr info) {
    auto *manager = reinterpret_cast<ErrorManager *>(info->err);
    manager->base.format_message(info, manager->message);
    std::longjmp(manager->jump, 1);
}

void onMessage(j_common_ptr) {}

// Only plain C data lives in this frame, so the longjmp out of libjpeg skips no destructors.
bool compress(const uint8_t *rgb, int width, int height, int quality, unsigned char **out, unsigned long *size,
              char *message) {
    jpeg_compress_struct info;
    ErrorManager errors;
    std::memset(&info, 0, sizeof info);
    info.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = onError;
    errors.base.output_message = onMessage;
    errors.message[0] = 0;
    if (setjmp(errors.jump)) {
        std::strncpy(message, errors.message, JMSG_LENGTH_MAX);
        jpeg_destroy_compress(&info);
        return false;
    }
    jpeg_create_compress(&info);
    jpeg_mem_dest(&info, out, size);
    info.image_width = JDIMENSION(width);
    info.image_height = JDIMENSION(height);
    info.input_components = 3;
    info.in_color_space = JCS_RGB;
    jpeg_set_defaults(&info);
    jpeg_set_quality(&info, quality, TRUE);
    info.optimize_coding = TRUE;
    jpeg_start_compress(&info, TRUE);
    while (info.next_scanline < info.image_height) {
        JSAMPROW row = const_cast<JSAMPROW>(rgb + size_t(info.next_scanline) * size_t(width) * 3);
        jpeg_write_scanlines(&info, &row, 1);
    }
    jpeg_finish_compress(&info);
    jpeg_destroy_compress(&info);
    return true;
}

} // namespace

std::vector<uint8_t> encode(const wxImage &image, double quality) {
    wxImage source = image;
    if (source.HasMask() && !source.HasAlpha()) source.InitAlpha();
    const int w = source.IsOk() ? source.GetWidth() : 0, h = source.IsOk() ? source.GetHeight() : 0;
    if (w <= 0 || h <= 0) throw TViewError(K("이미지 크기를 읽을 수 없습니다."));
    const uint8_t *rgb = source.GetData();
    std::vector<uint8_t> composited;
    if (source.HasAlpha()) {
        const uint8_t *alpha = source.GetAlpha();
        const size_t count = size_t(w) * size_t(h);
        composited.resize(count * 3);
        for (size_t i = 0; i < count; ++i) {
            const unsigned a = alpha[i];
            for (int c = 0; c < 3; ++c)
                composited[3 * i + size_t(c)] = uint8_t((rgb[3 * i + size_t(c)] * a + 255 * (255 - a) + 127) / 255);
        }
        rgb = composited.data();
    }
    unsigned char *bytes = nullptr;
    unsigned long size = 0;
    char message[JMSG_LENGTH_MAX] = {};
    const bool ok = compress(rgb, w, h, std::clamp(int(std::lround(quality * 100)), 1, 100), &bytes, &size, message);
    std::vector<uint8_t> result;
    if (ok && bytes) result.assign(bytes, bytes + size);
    std::free(bytes);
    if (!ok || result.empty())
        throw TViewError((K("JPEG 파일을 저장할 수 없습니다. ") + wxString::FromUTF8(message)).Trim());
    return result;
}

} // namespace JpegWriter
