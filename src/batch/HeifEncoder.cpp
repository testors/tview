#include "HeifEncoder.h"

#ifdef TVIEW_HAVE_LIBHEIF
#include <libheif/heif.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#endif

namespace HeifEncoder {

#ifdef TVIEW_HAVE_LIBHEIF
namespace {

heif_compression_format compression(BatchFormat format) {
    return format == BatchFormat::Avif ? heif_compression_AV1 : heif_compression_HEVC;
}

void initialize() {
#if LIBHEIF_HAVE_VERSION(1, 13, 0)
    // Loads the encoder plug-ins. libheif counts calls, so the decoder's own call is harmless.
    static const bool initialized = [] {
        heif_init(nullptr);
        return true;
    }();
    (void)initialized;
#endif
}

void check(const heif_error &error, BatchFormat format) {
    if (error.code != heif_error_Ok)
        throw TViewError((format.name() + K(" 파일을 저장할 수 없습니다. ") + wxString::FromUTF8(error.message)).Trim());
}

heif_error writeData(heif_context *, const void *data, size_t size, void *userdata) {
    auto *out = static_cast<std::vector<uint8_t> *>(userdata);
    const auto *bytes = static_cast<const uint8_t *>(data);
    out->insert(out->end(), bytes, bytes + size);
    return {heif_error_Ok, heif_suberror_Unspecified, "Success"};
}

} // namespace

bool canEncode(BatchFormat format) {
    initialize();
    return heif_have_encoder_for_format(compression(format)) != 0;
}

std::vector<uint8_t> encode(const wxImage &image, BatchFormat format, double quality) {
    initialize();
    wxImage source = image;
    if (source.HasMask() && !source.HasAlpha()) source.InitAlpha();
    const int w = source.IsOk() ? source.GetWidth() : 0, h = source.IsOk() ? source.GetHeight() : 0;
    if (w <= 0 || h <= 0) throw TViewError(K("이미지 크기를 읽을 수 없습니다."));
    const bool alpha = source.HasAlpha();

    std::unique_ptr<heif_context, void (*)(heif_context *)> context(heif_context_alloc(), heif_context_free);
    if (!context) throw TViewError(format.name() + K(" 인코더를 열 수 없습니다."));
    heif_encoder *encoderHandle = nullptr;
    check(heif_context_get_encoder_for_format(context.get(), compression(format), &encoderHandle), format);
    std::unique_ptr<heif_encoder, void (*)(heif_encoder *)> encoder(encoderHandle, heif_encoder_release);
    check(heif_encoder_set_lossy_quality(encoder.get(), std::clamp(int(std::lround(quality * 100)), 0, 100)), format);

    heif_image *imageHandle = nullptr;
    check(heif_image_create(w, h, heif_colorspace_RGB, alpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB,
                            &imageHandle),
          format);
    std::unique_ptr<heif_image, void (*)(const heif_image *)> output(imageHandle, heif_image_release);
    check(heif_image_add_plane(output.get(), heif_channel_interleaved, w, h, 8), format);
#if LIBHEIF_HAVE_VERSION(1, 20, 0)
    size_t stride = 0;
    uint8_t *plane = heif_image_get_plane2(output.get(), heif_channel_interleaved, &stride);
#else
    int stride = 0;
    uint8_t *plane = heif_image_get_plane(output.get(), heif_channel_interleaved, &stride);
#endif
    if (!plane) throw TViewError(format.name() + K(" 인코더를 열 수 없습니다."));
    const uint8_t *rgb = source.GetData();
    const uint8_t *a = alpha ? source.GetAlpha() : nullptr;
    for (int y = 0; y < h; ++y) {
        uint8_t *row = plane + size_t(y) * size_t(stride);
        const size_t first = size_t(y) * size_t(w);
        if (!a) {
            std::memcpy(row, rgb + 3 * first, size_t(w) * 3);
            continue;
        }
        for (int x = 0; x < w; ++x) {
            std::memcpy(row + 4 * size_t(x), rgb + 3 * (first + size_t(x)), 3);
            row[4 * size_t(x) + 3] = a[first + size_t(x)];
        }
    }

    std::unique_ptr<heif_encoding_options, void (*)(heif_encoding_options *)> options(heif_encoding_options_alloc(),
                                                                                     heif_encoding_options_free);
    heif_image_handle *handle = nullptr;
    check(heif_context_encode_image(context.get(), output.get(), encoder.get(), options.get(), &handle), format);
    if (handle) heif_image_handle_release(handle);

    std::vector<uint8_t> result;
    heif_writer writer = {};
    writer.writer_api_version = 1;
    writer.write = writeData;
    check(heif_context_write(context.get(), &writer, &result), format);
    return result;
}

#else

bool canEncode(BatchFormat) { return false; }

std::vector<uint8_t> encode(const wxImage &, BatchFormat format, double) {
    throw TViewError(K("이 컴퓨터에서는 ") + format.name() + K(" 파일을 저장할 수 없습니다."));
}

#endif

} // namespace HeifEncoder
