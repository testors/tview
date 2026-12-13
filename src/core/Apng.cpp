#include "Apng.h"
#include "CodecFormats.h"

#include <algorithm>
#include <cstring>

namespace {

const char signature[] = "\x89PNG\r\n\x1a\n";

// A chunk with a zero CRC: the frame decoder ignores CRCs, which the file's own chunks already passed.
void appendChunk(std::vector<uint8_t> &out, const char *type, const uint8_t *data, size_t length) {
    Endian::putBe32(out, uint32_t(length));
    out.insert(out.end(), type, type + 4);
    if (length) out.insert(out.end(), data, data + length);
    Endian::putBe32(out, 0);
}

bool isType(const uint8_t *type, const char *name) { return std::memcmp(type, name, 4) == 0; }

} // namespace

int ApngDecoder::declaredFrames(const Bytes &bytes) {
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    if (!bytes.startsWith(signature, 8)) return 0;
    size_t pos = 8;
    for (int guard = 0; guard < 100000 && pos + 12 <= n; ++guard) {
        const uint64_t length = Endian::be32(p + pos);
        if (length > n - pos - 12) return 0;
        if (isType(p + pos + 4, "acTL")) return length >= 8 ? int(std::min<uint32_t>(Endian::be32(p + pos + 8), 1u << 20)) : 0;
        if (isType(p + pos + 4, "IDAT")) return 0;
        pos += 12 + size_t(length);
    }
    return 0;
}

std::unique_ptr<ApngDecoder> ApngDecoder::open(const Bytes &bytes) {
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    if (!bytes.startsWith(signature, 8)) return nullptr;
    std::unique_ptr<ApngDecoder> d(new ApngDecoder);
    d->bytes_ = bytes;
    bool sawControl = false, sawData = false;
    size_t pos = 8;
    for (int guard = 0; guard < 1000000 && pos + 12 <= n; ++guard) {
        const uint64_t length = Endian::be32(p + pos);
        if (length > n - pos - 12) break;
        const uint8_t *type = p + pos + 4;
        const uint8_t *data = p + pos + 8;
        if (isType(type, "IHDR") && length == 13) {
            d->ihdr_.assign(data, data + 13);
            d->width_ = int(std::min<uint32_t>(Endian::be32(data), 1u << 30));
            d->height_ = int(std::min<uint32_t>(Endian::be32(data + 4), 1u << 30));
        } else if (isType(type, "acTL") && length >= 8) {
            sawControl = true;
            d->plays_ = int(std::min<uint32_t>(Endian::be32(data + 4), 1u << 30));
        } else if (isType(type, "fcTL") && length >= 26) {
            Frame frame;
            frame.width = int(std::min<uint32_t>(Endian::be32(data + 4), 1u << 30));
            frame.height = int(std::min<uint32_t>(Endian::be32(data + 8), 1u << 30));
            frame.x = int(std::min<uint32_t>(Endian::be32(data + 12), 1u << 30));
            frame.y = int(std::min<uint32_t>(Endian::be32(data + 16), 1u << 30));
            const int num = Endian::be16(data + 20), den = Endian::be16(data + 22) == 0 ? 100 : Endian::be16(data + 22);
            frame.delay = double(num) / den;
            frame.dispose = data[24];
            frame.blend = data[25];
            d->frames_.push_back(frame);
        } else if (isType(type, "IDAT")) {
            sawData = true;
            // An IDAT without a preceding fcTL is a default image outside the animation.
            if (!d->frames_.empty()) d->frames_.back().data.push_back({pos + 8, size_t(length)});
        } else if (isType(type, "fdAT") && length > 4) {
            if (!d->frames_.empty()) d->frames_.back().data.push_back({pos + 12, size_t(length - 4)});
        } else if (!sawData && (isType(type, "PLTE") || isType(type, "tRNS") || isType(type, "gAMA") || isType(type, "cHRM") ||
                                isType(type, "sRGB") || isType(type, "sBIT"))) {
            d->preamble_.insert(d->preamble_.end(), p + pos, p + pos + 12 + length);
        } else if (isType(type, "IEND")) {
            break;
        }
        pos += 12 + size_t(length);
    }
    const int canvasWidth = d->width_, canvasHeight = d->height_;
    d->frames_.erase(std::remove_if(d->frames_.begin(), d->frames_.end(),
                                    [&](const Frame &f) {
                                        return f.data.empty() || f.width <= 0 || f.height <= 0 || f.x > canvasWidth - f.width ||
                                               f.y > canvasHeight - f.height;
                                    }),
                     d->frames_.end());
    if (!sawControl || d->ihdr_.empty() || d->frames_.empty() || CodecImpl::tooLarge(uint64_t(canvasWidth), uint64_t(canvasHeight)))
        return nullptr;
    // A first frame cannot restore a previous one.
    if (d->frames_.front().dispose == 2) d->frames_.front().dispose = 1;
    return d;
}

double ApngDecoder::delay(int index) const {
    if (index < 0 || index >= count()) return 0.1;
    return frames_[size_t(index)].delay;
}

bool ApngDecoder::decodeFrame(const Frame &frame, std::vector<uint8_t> &rgba) const {
    std::vector<uint8_t> png(signature, signature + 8);
    std::vector<uint8_t> header = ihdr_;
    header[0] = uint8_t(frame.width >> 24); header[1] = uint8_t(frame.width >> 16);
    header[2] = uint8_t(frame.width >> 8); header[3] = uint8_t(frame.width);
    header[4] = uint8_t(frame.height >> 24); header[5] = uint8_t(frame.height >> 16);
    header[6] = uint8_t(frame.height >> 8); header[7] = uint8_t(frame.height);
    appendChunk(png, "IHDR", header.data(), header.size());
    png.insert(png.end(), preamble_.begin(), preamble_.end());
    for (const auto &range : frame.data) appendChunk(png, "IDAT", bytes_.data() + range.first, range.second);
    appendChunk(png, "IEND", nullptr, 0);
    unsigned width = 0, height = 0;
    rgba = CodecImpl::pngRgba(png.data(), png.size(), width, height, true);
    return !rgba.empty() && int(width) == frame.width && int(height) == frame.height;
}

const uint8_t *ApngDecoder::frame(int index) {
    if (frames_.empty()) return nullptr;
    index = std::clamp(index, 0, count() - 1);
    const size_t stride = size_t(width_) * 4;
    if (!canvas_.empty() && index == next_ - 1) return canvas_.data();
    if (canvas_.empty() || index < next_) {
        try {
            canvas_.assign(stride * size_t(height_), 0);
        } catch (const std::bad_alloc &) {
            canvas_.clear();
            return nullptr;
        }
        next_ = 0;
        previous_ = -1;
    }
    std::vector<uint8_t> pixels;
    while (next_ <= index) {
        if (previous_ >= 0) {
            const Frame &last = frames_[size_t(previous_)];
            for (int y = 0; y < last.height; ++y) {
                uint8_t *row = canvas_.data() + size_t(last.y + y) * stride + size_t(last.x) * 4;
                if (last.dispose == 1) std::memset(row, 0, size_t(last.width) * 4);
                else if (last.dispose == 2 && !backup_.empty())
                    std::memcpy(row, backup_.data() + size_t(y) * last.width * 4, size_t(last.width) * 4);
            }
        }
        const Frame &frame = frames_[size_t(next_)];
        if (frame.dispose == 2) {
            backup_.resize(size_t(frame.width) * frame.height * 4);
            for (int y = 0; y < frame.height; ++y)
                std::memcpy(backup_.data() + size_t(y) * frame.width * 4,
                            canvas_.data() + size_t(frame.y + y) * stride + size_t(frame.x) * 4, size_t(frame.width) * 4);
        }
        if (decodeFrame(frame, pixels)) {
            for (int y = 0; y < frame.height; ++y) {
                const uint8_t *src = pixels.data() + size_t(y) * frame.width * 4;
                uint8_t *dst = canvas_.data() + size_t(frame.y + y) * stride + size_t(frame.x) * 4;
                if (frame.blend == 0) {
                    std::memcpy(dst, src, size_t(frame.width) * 4);
                    continue;
                }
                // Source over, on straight alpha.
                for (int x = 0; x < frame.width; ++x, src += 4, dst += 4) {
                    const int sa = src[3];
                    if (sa == 255) {
                        std::memcpy(dst, src, 4);
                    } else if (sa > 0) {
                        const int da = dst[3];
                        const int outA = sa * 255 + da * (255 - sa); // alpha × 255
                        for (int c = 0; c < 3; ++c)
                            dst[c] = uint8_t((src[c] * sa * 255 + dst[c] * da * (255 - sa) + outA / 2) / outA);
                        dst[3] = uint8_t((outA + 127) / 255);
                    }
                }
            }
        } else if (next_ == index) {
            canvas_.clear(); // start over next time
            return nullptr;
        }
        previous_ = next_;
        ++next_;
    }
    return canvas_.data();
}
