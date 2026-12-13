#include "CodecFormats.h"

#ifdef TVIEW_HAVE_LIBRAW

#include "Errors.h"

#include <libraw/libraw.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace CodecImpl {
namespace {

// LibRaw's flip: 3 is a half turn, 5 a quarter turn counterclockwise, 6 clockwise.
int orientationFromFlip(int flip) {
    switch (flip) {
    case 3: return 3;
    case 5: return 8;
    case 6: return 6;
    default: return 1;
    }
}

// One LibRaw object per call keeps decoding thread-safe; it is large, so it lives on the heap.
std::unique_ptr<LibRaw> openRaw(const Bytes &bytes) {
    auto raw = std::make_unique<LibRaw>(LIBRAW_OPIONS_NO_DATAERR_CALLBACK);
    if (raw->open_buffer(bytes.data(), bytes.size()) != LIBRAW_SUCCESS) return nullptr;
    return raw;
}

// The embedded preview when it has at least `edge` pixels on its longer side and the raw image's shape.
Picture preview(LibRaw &raw, int edge, int longestEdge) {
    const libraw_thumbnail_t &thumb = raw.imgdata.thumbnail;
    if (thumb.twidth && thumb.theight && std::max(thumb.twidth, thumb.theight) < edge) return {};
    if (raw.unpack_thumb() != LIBRAW_SUCCESS || !thumb.thumb || thumb.tlength == 0) return {};
    const double rawAspect = double(raw.imgdata.sizes.width) / std::max<int>(1, raw.imgdata.sizes.height);
    auto sameShape = [&](int w, int h) { return std::fabs(double(w) / std::max(1, h) - rawAspect) < 0.05 * rawAspect; };
    if (thumb.tformat == LIBRAW_THUMBNAIL_JPEG) {
        const Bytes jpeg(std::vector<uint8_t>(thumb.thumb, thumb.thumb + thumb.tlength));
        const auto header = jpegHeader(jpeg);
        if (!header || std::max(header->width, header->height) < edge || !sameShape(header->width, header->height)) return {};
        Codec::DecodeOptions options;
        options.longestEdge = longestEdge;
        wxString ignored;
        Picture picture = jpegDecode(jpeg, options, ignored);
        picture.orientation = 1; // the raw file's flip applies instead
        return picture;
    }
    if (thumb.tformat == LIBRAW_THUMBNAIL_BITMAP && thumb.tcolors == 3 &&
        size_t(thumb.tlength) >= size_t(thumb.twidth) * thumb.theight * 3 && std::max(thumb.twidth, thumb.theight) >= edge &&
        sameShape(thumb.twidth, thumb.theight)) {
        Picture picture;
        picture.image = wxImage(thumb.twidth, thumb.theight, false);
        if (picture.image.IsOk()) std::memcpy(picture.image.GetData(), thumb.thumb, size_t(thumb.twidth) * thumb.theight * 3);
        return picture;
    }
    return {};
}

} // namespace

std::optional<Codec::Header> rawHeader(const Bytes &bytes) {
    auto raw = openRaw(bytes);
    if (!raw) return std::nullopt;
    const int flip = raw->imgdata.sizes.flip;
    // Sizes as processing would give them, unrotated; the flip becomes the orientation.
    raw->imgdata.params.user_flip = 0;
    if (raw->adjust_sizes_info_only() != LIBRAW_SUCCESS) return std::nullopt;
    Codec::Header h;
    h.width = raw->imgdata.sizes.width;
    h.height = raw->imgdata.sizes.height;
    if (tooLarge(uint64_t(std::max(0, h.width)), uint64_t(std::max(0, h.height)))) return std::nullopt;
    h.orientation = orientationFromFlip(flip);
    h.format = "RAW";
    return h;
}

std::optional<RawInfo> rawInfo(const Bytes &bytes) {
    auto raw = openRaw(bytes);
    if (!raw) return std::nullopt;
    RawInfo info;
    info.make = wxString::FromUTF8(raw->imgdata.idata.make);
    info.model = wxString::FromUTF8(raw->imgdata.idata.model);
    info.lens = wxString::FromUTF8(raw->imgdata.lens.Lens);
    info.iso = raw->imgdata.other.iso_speed;
    info.shutter = raw->imgdata.other.shutter;
    info.aperture = raw->imgdata.other.aperture;
    info.focalLength = raw->imgdata.other.focal_len;
    info.timestamp = (long long)raw->imgdata.other.timestamp;
    return info;
}

Picture rawDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    auto raw = openRaw(bytes);
    if (!raw) {
        error = K("RAW 파일을 읽을 수 없습니다.");
        return out;
    }
    if (options.frame > 0) {
        error = missingFrame(options.frame);
        return out;
    }
    const int width = raw->imgdata.sizes.width, height = raw->imgdata.sizes.height;
    if (width <= 0 || height <= 0 || tooLarge(uint64_t(width), uint64_t(height))) {
        error = K("이미지가 너무 큽니다.");
        return out;
    }
    const int orientation = orientationFromFlip(raw->imgdata.sizes.flip);
    const int rawEdge = std::max(width, height);
    const int edge = options.longestEdge > 0 ? std::min(options.longestEdge, rawEdge) : rawEdge;
    // The camera's own JPEG is far faster than demosaicing when it is large enough.
    out = preview(*raw, edge, options.longestEdge);
    out.orientation = orientation;
    if (out.image.IsOk()) return out;

    libraw_output_params_t &params = raw->imgdata.params;
    params.user_flip = 0;
    params.use_camera_wb = 1;
    params.output_color = 1; // sRGB
    params.output_bps = 8;
    params.half_size = options.longestEdge > 0 && rawEdge / 2 >= options.longestEdge;
    int status = raw->unpack();
    if (status == LIBRAW_SUCCESS) status = raw->dcraw_process();
    libraw_processed_image_t *processed = status == LIBRAW_SUCCESS ? raw->dcraw_make_mem_image(&status) : nullptr;
    if (processed && processed->type == LIBRAW_IMAGE_BITMAP && processed->bits == 8 &&
        (processed->colors == 3 || processed->colors == 1)) {
        const int w = processed->width, h = processed->height;
        wxImage image(w, h, false);
        if (image.IsOk()) {
            uint8_t *dst = image.GetData();
            const size_t pixels = size_t(w) * h;
            if (processed->colors == 3) std::memcpy(dst, processed->data, pixels * 3);
            else
                for (size_t i = 0; i < pixels; ++i) dst[i * 3] = dst[i * 3 + 1] = dst[i * 3 + 2] = processed->data[i];
            out.image = image;
        }
    }
    if (processed) LibRaw::dcraw_clear_mem(processed);
    if (!out.image.IsOk()) error = K("RAW 파일을 읽을 수 없습니다.");
    return out;
}

} // namespace CodecImpl

#endif
