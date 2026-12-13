#include "Frames.h"
#include "Apng.h"
#include "Codec.h"
#include "CodecFormats.h"
#include "ColorProfile.h"
#include "Gif.h"

#include <webp/demux.h>

#include <algorithm>

namespace {

std::shared_ptr<ColorProfile::Transform> profileFor(const std::vector<uint8_t> &icc) {
    if (icc.size() < 132) return nullptr;
    const bool gray = std::equal(icc.begin() + 16, icc.begin() + 20, "GRAY");
    return ColorProfile::Transform::toSrgb(icc.data(), icc.size(), gray ? ColorProfile::Transform::Input::Gray
                                                                          : ColorProfile::Transform::Input::Rgb);
}

class GifSequence : public FrameSequence {
public:
    GifSequence(const Bytes &bytes, Gif::Info info, int longestEdge) : decoder_(bytes, std::move(info)) {
        const Gif::Info &layout = decoder_.info();
        count_ = int(layout.frames.size());
        loops_ = layout.loops;
        longestEdge_ = longestEdge;
        for (const Gif::Frame &frame : layout.frames) delays_.push_back(frame.delay);
    }

protected:
    wxImage decodeFrame(int index) override {
        const uint8_t *canvas = decoder_.frame(index);
        if (!canvas) return wxImage();
        const int width = decoder_.info().width;
        return CodecImpl::fromRgba(canvas, width, decoder_.info().height, size_t(width) * 4);
    }

private:
    Gif::Decoder decoder_;
};

class ApngSequence : public FrameSequence {
public:
    ApngSequence(std::unique_ptr<ApngDecoder> apng, const Bytes &bytes, int longestEdge) : apng_(std::move(apng)) {
        count_ = apng_->count();
        loops_ = apng_->plays();
        longestEdge_ = longestEdge;
        for (int i = 0; i < count_; ++i) delays_.push_back(apng_->delay(i));
        profile_ = profileFor(CodecImpl::pngIccProfile(bytes));
    }

protected:
    wxImage decodeFrame(int index) override {
        const uint8_t *canvas = apng_->frame(index);
        if (!canvas) return wxImage();
        wxImage image = CodecImpl::fromRgba(canvas, apng_->width(), apng_->height(), size_t(apng_->width()) * 4);
        if (profile_ && image.IsOk()) profile_->apply(image);
        return image;
    }

private:
    std::unique_ptr<ApngDecoder> apng_;
    std::shared_ptr<ColorProfile::Transform> profile_;
};

// libwebp composites; its decoder reads the bytes in place, so the sequence keeps them.
class WebpSequence : public FrameSequence {
public:
    static std::shared_ptr<WebpSequence> open(const Bytes &bytes, int longestEdge) {
        std::shared_ptr<WebpSequence> s(new WebpSequence);
        s->bytes_ = bytes;
        WebPAnimDecoderOptions options;
        if (!WebPAnimDecoderOptionsInit(&options)) return nullptr;
        options.color_mode = MODE_RGBA;
        options.use_threads = 0;
        const WebPData data{s->bytes_.data(), s->bytes_.size()};
        s->decoder_ = WebPAnimDecoderNew(&data, &options);
        WebPAnimInfo info;
        if (!s->decoder_ || !WebPAnimDecoderGetInfo(s->decoder_, &info) || info.frame_count <= 1 ||
            CodecImpl::tooLarge(info.canvas_width, info.canvas_height))
            return nullptr;
        s->width_ = int(info.canvas_width);
        s->height_ = int(info.canvas_height);
        s->count_ = int(info.frame_count);
        s->loops_ = int(info.loop_count);
        s->longestEdge_ = longestEdge;
        if (WebPDemuxer *demux = WebPDemux(&data)) {
            WebPIterator frame;
            if (WebPDemuxGetFrame(demux, 1, &frame)) {
                do s->delays_.push_back(frame.duration / 1000.0);
                while (WebPDemuxNextFrame(&frame));
                WebPDemuxReleaseIterator(&frame);
            }
            WebPDemuxDelete(demux);
        }
        s->profile_ = profileFor(CodecImpl::webpIccProfile(bytes));
        return s;
    }
    ~WebpSequence() override {
        if (decoder_) WebPAnimDecoderDelete(decoder_);
    }

protected:
    wxImage decodeFrame(int index) override {
        if (index < 0 || index >= count_) return wxImage();
        if (index != next_ - 1 || !canvas_) {
            if (index < next_) {
                WebPAnimDecoderReset(decoder_);
                next_ = 0;
            }
            while (next_ <= index) {
                int timestamp = 0;
                if (!WebPAnimDecoderGetNext(decoder_, &canvas_, &timestamp)) {
                    WebPAnimDecoderReset(decoder_);
                    next_ = 0;
                    canvas_ = nullptr;
                    return wxImage();
                }
                ++next_;
            }
        }
        wxImage image = CodecImpl::fromRgba(canvas_, width_, height_, size_t(width_) * 4);
        if (profile_ && image.IsOk()) profile_->apply(image);
        return image;
    }

private:
    WebpSequence() = default;
    Bytes bytes_;
    WebPAnimDecoder *decoder_ = nullptr;
    uint8_t *canvas_ = nullptr; // owned by the decoder, valid until its next call
    int width_ = 0, height_ = 0;
    int next_ = 0;
    std::shared_ptr<ColorProfile::Transform> profile_;
};

} // namespace

std::shared_ptr<FrameSequence> FrameSequence::create(const Bytes &bytes, int longestEdge) {
    try {
        switch (Codec::sniff(bytes)) {
        case Codec::Kind::Png: {
            if (ApngDecoder::declaredFrames(bytes) <= 1) return nullptr;
            auto apng = ApngDecoder::open(bytes);
            if (!apng || apng->count() <= 1) return nullptr;
            return std::make_shared<ApngSequence>(std::move(apng), bytes, longestEdge);
        }
        case Codec::Kind::Gif: {
            Gif::Info info = Gif::scan(bytes);
            if (info.frames.size() <= 1 || CodecImpl::tooLarge(uint64_t(info.width), uint64_t(info.height))) return nullptr;
            return std::make_shared<GifSequence>(bytes, std::move(info), longestEdge);
        }
        case Codec::Kind::Webp: return WebpSequence::open(bytes, longestEdge);
        default: return nullptr;
        }
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
}

double FrameSequence::delay(int index) const {
    const double interval = index >= 0 && index < int(delays_.size()) ? delays_[size_t(index)] : 0.1;
    return interval < 0.011 ? 0.1 : interval;
}

wxImage FrameSequence::frame(int index) {
    std::lock_guard<std::mutex> guard(lock_);
    if (index < 0 || index >= count_) return wxImage();
    wxImage image = decodeFrame(index);
    if (image.IsOk() && longestEdge_ > 0) {
        int width = image.GetWidth(), height = image.GetHeight();
        Codec::scaledToLongestEdge(width, height, longestEdge_);
        if (width != image.GetWidth() || height != image.GetHeight()) image = Codec::resized(image, width, height);
    }
    return image;
}

wxImage FrameSequence::fullFrame(int index) {
    std::lock_guard<std::mutex> guard(lock_);
    if (index < 0 || index >= count_) return wxImage();
    return decodeFrame(index);
}
