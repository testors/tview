#include "PngWriter.h"
#include "core/Errors.h"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <zlib.h>

// lodepng's C++ wrapper is not compiled into the C library.
#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include "lodepng.h"
}

namespace PngWriter {
namespace {

// zlib is much faster than LodePNG's own deflate at a similar size.
unsigned deflate(unsigned char **out, size_t *length, const unsigned char *in, size_t size, const LodePNGCompressSettings *) {
    uLongf bound = compressBound(uLong(size));
    *out = static_cast<unsigned char *>(std::malloc(bound));
    if (!*out) return 83;
    if (compress2(*out, &bound, in, uLong(size), Z_DEFAULT_COMPRESSION) != Z_OK) return 111;
    *length = bound;
    return 0;
}

} // namespace

std::vector<uint8_t> encode(const wxImage &image) {
    wxImage source = image;
    if (source.HasMask() && !source.HasAlpha()) source.InitAlpha();
    const int w = source.IsOk() ? source.GetWidth() : 0, h = source.IsOk() ? source.GetHeight() : 0;
    if (w <= 0 || h <= 0) throw TViewError(K("이미지 크기를 읽을 수 없습니다."));
    const bool alpha = source.HasAlpha();
    const uint8_t *rgb = source.GetData();
    std::vector<uint8_t> rgba;
    if (alpha) {
        const uint8_t *a = source.GetAlpha();
        const size_t count = size_t(w) * size_t(h);
        rgba.resize(count * 4);
        for (size_t i = 0; i < count; ++i) {
            std::memcpy(&rgba[4 * i], rgb + 3 * i, 3);
            rgba[4 * i + 3] = a[i];
        }
    }

    LodePNGState state;
    lodepng_state_init(&state);
    state.info_raw.colortype = alpha ? LCT_RGBA : LCT_RGB;
    state.info_raw.bitdepth = 8;
    state.encoder.zlibsettings.custom_zlib = deflate;
    unsigned char *bytes = nullptr;
    size_t size = 0;
    const unsigned error = lodepng_encode(&bytes, &size, alpha ? rgba.data() : rgb, unsigned(w), unsigned(h), &state);
    lodepng_state_cleanup(&state);
    const std::unique_ptr<unsigned char, void (*)(void *)> owned(bytes, std::free);
    if (error) throw TViewError(K("PNG 파일을 저장할 수 없습니다. ") + wxString::FromUTF8(lodepng_error_text(error)));
    return std::vector<uint8_t>(bytes, bytes + size);
}

} // namespace PngWriter
