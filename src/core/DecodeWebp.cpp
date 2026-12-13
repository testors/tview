#include "CodecFormats.h"
#include "Errors.h"
#include "Exif.h"

#include <webp/decode.h>
#include <webp/demux.h>

#include <algorithm>

namespace CodecImpl {

std::optional<Codec::Header> webpHeader(const Bytes &bytes) {
    WebPBitstreamFeatures features;
    if (WebPGetFeatures(bytes.data(), bytes.size(), &features) != VP8_STATUS_OK) return std::nullopt;
    Codec::Header h;
    h.width = features.width;
    h.height = features.height;
    h.hasAlpha = features.has_alpha;
    if (features.has_animation) {
        const WebPData data{bytes.data(), bytes.size()};
        if (WebPDemuxer *demux = WebPDemux(&data)) {
            h.width = int(WebPDemuxGetI(demux, WEBP_FF_CANVAS_WIDTH));
            h.height = int(WebPDemuxGetI(demux, WEBP_FF_CANVAS_HEIGHT));
            h.frames = std::max(1, int(WebPDemuxGetI(demux, WEBP_FF_FRAME_COUNT)));
            WebPDemuxDelete(demux);
        }
    }
    if (tooLarge(uint64_t(h.width), uint64_t(h.height))) return std::nullopt;
    h.format = "WebP";
    h.orientation = Exif::read(bytes).orientation;
    return h;
}

std::vector<uint8_t> webpIccProfile(const Bytes &bytes) {
    std::vector<uint8_t> icc;
    const WebPData data{bytes.data(), bytes.size()};
    WebPDemuxer *demux = WebPDemux(&data);
    if (!demux) return icc;
    WebPChunkIterator chunk;
    if ((WebPDemuxGetI(demux, WEBP_FF_FORMAT_FLAGS) & ICCP_FLAG) && WebPDemuxGetChunk(demux, "ICCP", 1, &chunk)) {
        icc.assign(chunk.chunk.bytes, chunk.chunk.bytes + chunk.chunk.size);
        WebPDemuxReleaseChunkIterator(&chunk);
    }
    WebPDemuxDelete(demux);
    return icc;
}

namespace {

// A composited frame of an animation; libwebp blends and disposes.
Picture animationFrame(const Bytes &bytes, int frame, wxString &error) {
    Picture out;
    WebPAnimDecoderOptions options;
    if (!WebPAnimDecoderOptionsInit(&options)) return out;
    options.color_mode = MODE_RGBA;
    options.use_threads = 0;
    const WebPData data{bytes.data(), bytes.size()};
    WebPAnimDecoder *decoder = WebPAnimDecoderNew(&data, &options);
    if (!decoder) {
        error = K("WebP 파일을 읽을 수 없습니다.");
        return out;
    }
    WebPAnimInfo info;
    uint8_t *canvas = nullptr;
    int timestamp = 0;
    if (!WebPAnimDecoderGetInfo(decoder, &info) || tooLarge(info.canvas_width, info.canvas_height)) {
        error = K("이미지가 너무 큽니다.");
    } else if (frame < 0 || uint32_t(frame) >= info.frame_count) {
        error = missingFrame(frame);
    } else {
        for (int i = 0; i <= frame; ++i)
            if (!WebPAnimDecoderGetNext(decoder, &canvas, &timestamp)) {
                canvas = nullptr;
                break;
            }
        if (canvas) out.image = fromRgba(canvas, int(info.canvas_width), int(info.canvas_height), size_t(info.canvas_width) * 4);
        else error = K("WebP 파일을 읽을 수 없습니다.");
    }
    WebPAnimDecoderDelete(decoder);
    return out;
}

} // namespace

Picture webpDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config) || WebPGetFeatures(bytes.data(), bytes.size(), &config.input) != VP8_STATUS_OK) {
        error = K("WebP 파일을 읽을 수 없습니다.");
        return out;
    }
    if (config.input.has_animation) {
        out = animationFrame(bytes, options.frame, error);
    } else {
        if (options.frame > 0) {
            error = missingFrame(options.frame);
            return out;
        }
        const int width = config.input.width, height = config.input.height;
        if (tooLarge(uint64_t(width), uint64_t(height))) {
            error = K("이미지가 너무 큽니다.");
            return out;
        }
        // libwebp scales while decoding, which is much faster than scaling afterwards.
        int outWidth = width, outHeight = height;
        if (options.longestEdge > 0) Codec::scaledToLongestEdge(outWidth, outHeight, options.longestEdge);
        if (outWidth != width || outHeight != height) {
            config.options.use_scaling = 1;
            config.options.scaled_width = outWidth;
            config.options.scaled_height = outHeight;
        }
        const bool alpha = config.input.has_alpha;
        wxImage image(outWidth, outHeight, false);
        std::vector<uint8_t> rgba;
        if (!image.IsOk()) {
            error = K("이미지 메모리를 확보할 수 없습니다.");
            return out;
        }
        config.output.colorspace = alpha ? MODE_RGBA : MODE_RGB;
        config.output.is_external_memory = 1;
        if (alpha) {
            rgba.resize(size_t(outWidth) * outHeight * 4);
            config.output.u.RGBA.rgba = rgba.data();
            config.output.u.RGBA.stride = outWidth * 4;
            config.output.u.RGBA.size = rgba.size();
        } else {
            config.output.u.RGBA.rgba = image.GetData();
            config.output.u.RGBA.stride = outWidth * 3;
            config.output.u.RGBA.size = size_t(outWidth) * outHeight * 3;
        }
        const VP8StatusCode status = WebPDecode(bytes.data(), bytes.size(), &config);
        WebPFreeDecBuffer(&config.output);
        if (status != VP8_STATUS_OK) {
            error = K("WebP 파일을 읽을 수 없습니다.");
            return out;
        }
        out.image = alpha ? fromRgba(rgba.data(), outWidth, outHeight, size_t(outWidth) * 4) : image;
    }
    if (!out.image.IsOk()) return out;
    out.icc = webpIccProfile(bytes);
    if (options.frame == 0) out.orientation = Exif::read(bytes).orientation;
    return out;
}

} // namespace CodecImpl
