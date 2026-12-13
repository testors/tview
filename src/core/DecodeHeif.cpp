#include "CodecFormats.h"

#ifdef TVIEW_HAVE_LIBHEIF

#include "Errors.h"

#include <libheif/heif.h>

#include <algorithm>
#include <cstring>

namespace CodecImpl {
namespace {

struct Heif {
    heif_context *context = nullptr;
    heif_image_handle *handle = nullptr;
    explicit Heif(const Bytes &bytes) {
#if LIBHEIF_HAVE_VERSION(1, 13, 0)
        static const bool initialized = [] {
            heif_init(nullptr);
            return true;
        }();
        (void)initialized;
#endif
        context = heif_context_alloc();
        if (!context) return;
        if (heif_context_read_from_memory_without_copy(context, bytes.data(), bytes.size(), nullptr).code != heif_error_Ok) return;
        if (heif_context_get_primary_image_handle(context, &handle).code != heif_error_Ok) handle = nullptr;
    }
    ~Heif() {
        if (handle) heif_image_handle_release(handle);
        if (context) heif_context_free(context);
    }
    Heif(const Heif &) = delete;
    Heif &operator=(const Heif &) = delete;
};

// The smallest thumbnail with a longest edge of at least `edge`; the caller releases it.
heif_image_handle *thumbnailFor(heif_image_handle *handle, int edge) {
    const int count = heif_image_handle_get_number_of_thumbnails(handle);
    if (count <= 0) return nullptr;
    std::vector<heif_item_id> ids(static_cast<size_t>(count));
    heif_image_handle_get_list_of_thumbnail_IDs(handle, ids.data(), count);
    heif_image_handle *best = nullptr;
    int bestEdge = 0;
    for (heif_item_id id : ids) {
        heif_image_handle *thumbnail = nullptr;
        if (heif_image_handle_get_thumbnail(handle, id, &thumbnail).code != heif_error_Ok || !thumbnail) continue;
        const int longest = std::max(heif_image_handle_get_width(thumbnail), heif_image_handle_get_height(thumbnail));
        if (longest >= edge && (!best || longest < bestEdge)) {
            if (best) heif_image_handle_release(best);
            best = thumbnail;
            bestEdge = longest;
        } else {
            heif_image_handle_release(thumbnail);
        }
    }
    return best;
}

} // namespace

std::optional<Codec::Header> heifHeader(const Bytes &bytes) {
    Heif heif(bytes);
    if (!heif.handle) return std::nullopt;
    Codec::Header h;
    // libheif reports the size after the file's rotation and mirroring, which it applies itself.
    h.width = heif_image_handle_get_width(heif.handle);
    h.height = heif_image_handle_get_height(heif.handle);
    if (h.width <= 0 || h.height <= 0 || tooLarge(uint64_t(h.width), uint64_t(h.height))) return std::nullopt;
    h.hasAlpha = heif_image_handle_has_alpha_channel(heif.handle);
    h.format = Codec::isAvif(bytes) ? "AVIF" : "HEIF";
    return h;
}

std::vector<uint8_t> heifExif(const Bytes &bytes) {
    Heif heif(bytes);
    if (!heif.handle) return {};
    heif_item_id id;
    if (heif_image_handle_get_list_of_metadata_block_IDs(heif.handle, "Exif", &id, 1) < 1) return {};
    std::vector<uint8_t> block(heif_image_handle_get_metadata_size(heif.handle, id));
    if (block.size() < 4 || heif_image_handle_get_metadata(heif.handle, id, block.data()).code != heif_error_Ok) return {};
    // A 4-byte offset to the TIFF header comes first.
    const uint32_t offset = Endian::be32(block.data());
    if (offset > block.size() - 4) return {};
    return std::vector<uint8_t>(block.begin() + 4 + offset, block.end());
}

Picture heifDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    Heif heif(bytes);
    if (!heif.handle) {
        error = K("HEIF 파일을 읽을 수 없습니다.");
        return out;
    }
    if (options.frame > 0) {
        error = missingFrame(options.frame);
        return out;
    }
    const int width = heif_image_handle_get_width(heif.handle), height = heif_image_handle_get_height(heif.handle);
    if (width <= 0 || height <= 0 || tooLarge(uint64_t(width), uint64_t(height))) {
        error = K("이미지가 너무 큽니다.");
        return out;
    }
    heif_image_handle *thumbnail = options.longestEdge > 0 ? thumbnailFor(heif.handle, options.longestEdge) : nullptr;
    heif_image_handle *source = thumbnail ? thumbnail : heif.handle;
    const bool alpha = heif_image_handle_has_alpha_channel(source);
    heif_image *image = nullptr;
    const heif_error status = heif_decode_image(source, &image, heif_colorspace_RGB,
                                                alpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB, nullptr);
    if (status.code != heif_error_Ok || !image) {
        error = K("HEIF 파일을 읽을 수 없습니다.");
    } else {
#if LIBHEIF_HAVE_VERSION(1, 20, 0)
        size_t stride = 0;
        const uint8_t *plane = heif_image_get_plane_readonly2(image, heif_channel_interleaved, &stride);
#else
        int signedStride = 0;
        const uint8_t *plane = heif_image_get_plane_readonly(image, heif_channel_interleaved, &signedStride);
        const size_t stride = size_t(std::max(0, signedStride));
#endif
        const int w = heif_image_get_width(image, heif_channel_interleaved);
        const int h = heif_image_get_height(image, heif_channel_interleaved);
        const size_t pixelBytes = alpha ? 4 : 3;
        if (plane && w > 0 && h > 0 && stride >= size_t(w) * pixelBytes) {
            if (alpha) {
                out.image = fromRgba(plane, w, h, stride);
            } else {
                out.image = wxImage(w, h, false);
                if (out.image.IsOk())
                    for (int y = 0; y < h; ++y) std::memcpy(out.image.GetData() + size_t(y) * w * 3, plane + size_t(y) * stride, size_t(w) * 3);
            }
        }
        heif_image_release(image);
        if (!out.image.IsOk()) error = K("HEIF 파일을 읽을 수 없습니다.");
    }
    if (thumbnail) heif_image_handle_release(thumbnail);
    if (!out.image.IsOk()) return out;
    const heif_color_profile_type type = heif_image_handle_get_color_profile_type(heif.handle);
    if (type == heif_color_profile_type_prof || type == heif_color_profile_type_rICC) {
        out.icc.resize(heif_image_handle_get_raw_color_profile_size(heif.handle));
        if (out.icc.empty() || heif_image_handle_get_raw_color_profile(heif.handle, out.icc.data()).code != heif_error_Ok)
            out.icc.clear();
    }
    return out;
}

} // namespace CodecImpl

#endif
