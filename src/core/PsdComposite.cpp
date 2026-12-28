#include "CodecFormats.h"
#include "ColorProfile.h"
#include "Errors.h"
#include "Psd.h"
#include "PsdInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <map>
#include <mutex>

namespace Psd {

namespace {

using namespace Internal;

bool cancelled(const CancelToken &cancel) { return cancel && cancel->load(std::memory_order_relaxed); }

const ChannelSlice *findChannel(const Layer &layer, int16_t id) {
    for (const ChannelSlice &ch : layer.channels)
        if (ch.id == id) return &ch;
    return nullptr;
}

bool layerNeedsPixelDecode(const Layer &layer, int docW, int docH) {
    if (layer.kind != Layer::Kind::pixel) return false;
    const wxRect crop = layer.bounds.Intersect(wxRect(0, 0, docW, docH));
    return crop.width > 0 && crop.height > 0;
}

bool layerNeedsMaskDecode(const Layer &layer, int docW, int docH) {
    if (!layer.mask || layer.mask->disabled) return false;
    if (!findChannel(layer, -2)) return false;
    const wxRect crop = layer.mask->bounds.Intersect(wxRect(0, 0, docW, docH));
    return crop.width > 0 && crop.height > 0;
}

uint8_t applyMaskParams(uint8_t raw, const Mask &mask) {
    uint8_t v = mask.invert ? uint8_t(255 - raw) : raw;
    if (mask.density < 255) v = uint8_t((int(v) * mask.density + 255 * (255 - mask.density) + 127) / 255);
    return v;
}

// Decoded, document-cropped, scaled pixels and mask for one layer.
struct DecodedLayer {
    wxRect pixelRect;
    std::vector<uint8_t> rgba; // straight 8-bit RGBA covering `pixelRect`
    bool hasMask = false;
    wxRect maskRect;
    std::vector<uint8_t> maskData; // 8-bit effective mask covering `maskRect`
    uint8_t maskDefault = 255;     // effective mask outside `maskRect`

    size_t cost() const { return rgba.size() + maskData.size() + 64; }
};

struct CacheKey {
    int layer = 0;
    int width = 0;
    int height = 0;
    bool operator<(const CacheKey &o) const {
        if (layer != o.layer) return layer < o.layer;
        if (width != o.width) return width < o.width;
        return height < o.height;
    }
};

// Exact document-space area weights for mapping a document sub-rect `[cropStart, cropEnd)` onto
// destination pixels `[dstStart, dstEnd)` of a target canvas of length `outLen`.
struct SubAxisWeights {
    int dstStart = 0, dstLen = 0;
    std::vector<int> first, count; // indices relative to `cropStart`
    std::vector<size_t> offset;
    std::vector<float> weights; // normalized by `scale = docLen / outLen`
    std::vector<float> covered; // total weight inside `[cropStart, cropEnd)` per dst pixel
};

SubAxisWeights subAxisWeights(int cropStart, int cropLen, int docLen, int outLen) {
    SubAxisWeights out;
    if (cropLen <= 0 || docLen <= 0 || outLen <= 0) return out;
    const int cropEnd = cropStart + cropLen;
    const int d0 = std::clamp(int(std::floor(double(cropStart) * outLen / docLen)), 0, outLen);
    const int d1 = std::clamp(int(std::ceil(double(cropEnd) * outLen / docLen)), d0, outLen);
    out.dstStart = d0;
    out.dstLen = d1 - d0;
    if (out.dstLen <= 0) return out;
    out.first.resize(size_t(out.dstLen));
    out.count.resize(size_t(out.dstLen));
    out.offset.resize(size_t(out.dstLen));
    out.covered.resize(size_t(out.dstLen), 0.0f);
    const double scale = double(docLen) / outLen;
    for (int i = 0; i < out.dstLen; ++i) {
        const double begin = (d0 + i) * scale;
        const double end = (d0 + i + 1) * scale;
        const int s0 = std::max(cropStart, int(std::floor(begin)));
        const int s1 = std::min(cropEnd, int(std::ceil(end)));
        out.first[size_t(i)] = s0 - cropStart;
        out.offset[size_t(i)] = out.weights.size();
        float total = 0.0f;
        for (int s = s0; s < s1; ++s) {
            const double overlap = std::min<double>(s + 1, end) - std::max<double>(s, begin);
            const float w = overlap > 0.0 ? float(overlap / scale) : 0.0f;
            out.weights.push_back(w);
            total += w;
        }
        out.count[size_t(i)] = std::max(0, s1 - s0);
        out.covered[size_t(i)] = std::min(1.0f, total);
    }
    return out;
}

void scaleRgbaRegion(const uint8_t *src, int cropX, int cropY, int cropW, int cropH, int docW, int docH, int outW, int outH,
                     wxRect &dstRect, std::vector<uint8_t> &dst) {
    if (cropW <= 0 || cropH <= 0) {
        dstRect = wxRect();
        dst.clear();
        return;
    }
    if (outW == docW && outH == docH) {
        dstRect = wxRect(cropX, cropY, cropW, cropH);
        dst.assign(src, src + size_t(cropW) * cropH * 4);
        return;
    }
    const SubAxisWeights ax = subAxisWeights(cropX, cropW, docW, outW);
    const SubAxisWeights ay = subAxisWeights(cropY, cropH, docH, outH);
    dstRect = wxRect(ax.dstStart, ay.dstStart, ax.dstLen, ay.dstLen);
    if (ax.dstLen <= 0 || ay.dstLen <= 0) {
        dst.clear();
        return;
    }
    dst.resize(size_t(ax.dstLen) * ay.dstLen * 4);
    std::vector<float> cols(size_t(cropW) * 4);
    for (int y = 0; y < ay.dstLen; ++y) {
        std::fill(cols.begin(), cols.end(), 0.0f);
        const size_t yOff = ay.offset[size_t(y)];
        for (int k = 0; k < ay.count[size_t(y)]; ++k) {
            const float wy = ay.weights[yOff + size_t(k)];
            if (wy <= 0.0f) continue;
            const int sy = ay.first[size_t(y)] + k;
            const uint8_t *row = src + size_t(sy) * cropW * 4;
            float *c = cols.data();
            for (int x = 0; x < cropW; ++x, row += 4, c += 4) {
                const float a = row[3] * wy;
                c[0] += row[0] * a;
                c[1] += row[1] * a;
                c[2] += row[2] * a;
                c[3] += a;
            }
        }
        uint8_t *outRow = dst.data() + size_t(y) * ax.dstLen * 4;
        for (int x = 0; x < ax.dstLen; ++x, outRow += 4) {
            float sum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            const size_t xOff = ax.offset[size_t(x)];
            for (int k = 0; k < ax.count[size_t(x)]; ++k) {
                const float wx = ax.weights[xOff + size_t(k)];
                const float *c = cols.data() + size_t(ax.first[size_t(x)] + k) * 4;
                for (int i = 0; i < 4; ++i) sum[i] += c[i] * wx;
            }
            const float a = sum[3];
            if (a > 1e-4f) {
                outRow[0] = uint8_t(std::clamp(sum[0] / a + 0.5f, 0.0f, 255.0f));
                outRow[1] = uint8_t(std::clamp(sum[1] / a + 0.5f, 0.0f, 255.0f));
                outRow[2] = uint8_t(std::clamp(sum[2] / a + 0.5f, 0.0f, 255.0f));
                outRow[3] = uint8_t(std::clamp(a + 0.5f, 0.0f, 255.0f));
            } else {
                outRow[0] = outRow[1] = outRow[2] = outRow[3] = 0;
            }
        }
    }
}

void scaleMaskRegion(const uint8_t *src, int cropX, int cropY, int cropW, int cropH, uint8_t outside, int docW, int docH, int outW,
                     int outH, wxRect &dstRect, std::vector<uint8_t> &dst) {
    if (cropW <= 0 || cropH <= 0) {
        dstRect = wxRect();
        dst.clear();
        return;
    }
    if (outW == docW && outH == docH) {
        dstRect = wxRect(cropX, cropY, cropW, cropH);
        dst.assign(src, src + size_t(cropW) * cropH);
        return;
    }
    const SubAxisWeights ax = subAxisWeights(cropX, cropW, docW, outW);
    const SubAxisWeights ay = subAxisWeights(cropY, cropH, docH, outH);
    dstRect = wxRect(ax.dstStart, ay.dstStart, ax.dstLen, ay.dstLen);
    if (ax.dstLen <= 0 || ay.dstLen <= 0) {
        dst.clear();
        return;
    }
    dst.resize(size_t(ax.dstLen) * ay.dstLen);
    std::vector<float> cols(static_cast<size_t>(cropW));
    for (int y = 0; y < ay.dstLen; ++y) {
        std::fill(cols.begin(), cols.end(), 0.0f);
        const size_t yOff = ay.offset[size_t(y)];
        const float yOutside = (1.0f - ay.covered[size_t(y)]) * outside;
        for (int k = 0; k < ay.count[size_t(y)]; ++k) {
            const float wy = ay.weights[yOff + size_t(k)];
            if (wy <= 0.0f) continue;
            const uint8_t *row = src + size_t(ay.first[size_t(y)] + k) * cropW;
            for (int x = 0; x < cropW; ++x) cols[size_t(x)] += row[x] * wy;
        }
        uint8_t *outRow = dst.data() + size_t(y) * ax.dstLen;
        for (int x = 0; x < ax.dstLen; ++x) {
            float sum = 0.0f;
            const size_t xOff = ax.offset[size_t(x)];
            for (int k = 0; k < ax.count[size_t(x)]; ++k) sum += (cols[size_t(ax.first[size_t(x)] + k)] + yOutside) * ax.weights[xOff + size_t(k)];
            sum += (1.0f - ax.covered[size_t(x)]) * outside;
            outRow[x] = uint8_t(std::clamp(sum + 0.5f, 0.0f, 255.0f));
        }
    }
}

std::shared_ptr<const DecodedLayer> decodeLayer(const Bytes &bytes, const Document &doc, int index, int outW, int outH,
                                                const CancelToken &cancel) {
    auto out = std::make_shared<DecodedLayer>();
    const Layer &layer = doc.layers[size_t(index)];
    const int docW = doc.info.width, docH = doc.info.height;
    const int depth = doc.info.depth, mode = doc.info.mode;
    const bool psb = doc.info.psb;
    const uint8_t *file = bytes.data();
    const uint64_t fileSize = bytes.size();

    auto readSlice = [&](const ChannelSlice *ch, uint64_t w, uint64_t h, std::vector<uint8_t> &plane) -> bool {
        if (!ch || !file || ch->offset > fileSize || ch->length > fileSize - ch->offset) return false;
        return decompressChannel(file + ch->offset, ch->length, w, h, depth, psb, plane);
    };

    // Decode raster mask (channel -2) if active.
    if (layer.mask && !layer.mask->disabled) {
        const Mask &m = *layer.mask;
        out->hasMask = true;
        out->maskDefault = applyMaskParams(m.defaultColor, m);
        const ChannelSlice *ch = findChannel(layer, -2);
        const wxRect crop = m.bounds.Intersect(wxRect(0, 0, docW, docH));
        if (ch && crop.width > 0 && crop.height > 0 && !cancelled(cancel)) {
            std::vector<uint8_t> rawMask;
            if (readSlice(ch, uint64_t(m.bounds.width), uint64_t(m.bounds.height), rawMask)) {
                const uint64_t rowBytes = depth == 1 ? (uint64_t(m.bounds.width) + 7) / 8 : uint64_t(m.bounds.width) * uint64_t(depth / 8);
                std::vector<uint8_t> cropped(size_t(crop.width) * crop.height);
                const int offX = crop.x - m.bounds.x;
                const int offY = crop.y - m.bounds.y;
                for (int y = 0; y < crop.height; ++y) {
                    const uint8_t *srcRow = rawMask.data() + uint64_t(offY + y) * rowBytes;
                    uint8_t *dstRow = cropped.data() + size_t(y) * crop.width;
                    for (int x = 0; x < crop.width; ++x) dstRow[x] = applyMaskParams(sampleToByte(srcRow, uint64_t(offX + x), depth, true), m);
                }
                scaleMaskRegion(cropped.data(), crop.x, crop.y, crop.width, crop.height, out->maskDefault, docW, docH, outW, outH,
                                out->maskRect, out->maskData);
            }
        }
        if (out->maskRect.IsEmpty() && out->maskDefault == 255) out->hasMask = false;
    }

    if (cancelled(cancel)) return nullptr;

    // Decode pixel channels for pixel layers.
    if (layerNeedsPixelDecode(layer, docW, docH)) {
        const uint64_t lw = uint64_t(layer.bounds.width), lh = uint64_t(layer.bounds.height);
        const uint64_t rowBytes = depth == 1 ? (lw + 7) / 8 : lw * uint64_t(depth / 8);
        const int colorCount = mode == Rgb ? 3 : mode == Cmyk ? 4 : 1;
        std::vector<std::vector<uint8_t>> planes(static_cast<size_t>(colorCount));
        bool ok = true;
        for (int c = 0; c < colorCount; ++c) {
            if (cancelled(cancel)) return nullptr;
            if (!readSlice(findChannel(layer, int16_t(c)), lw, lh, planes[size_t(c)])) {
                ok = false;
                break;
            }
        }
        std::vector<uint8_t> alphaPlane;
        bool hasAlpha = false;
        if (ok && !cancelled(cancel)) {
            if (const ChannelSlice *aCh = findChannel(layer, -1)) hasAlpha = readSlice(aCh, lw, lh, alphaPlane);
        }
        if (cancelled(cancel)) return nullptr;
        if (ok) {
            const wxRect crop = layer.bounds.Intersect(wxRect(0, 0, docW, docH));
            std::vector<uint8_t> cropped(size_t(crop.width) * crop.height * 4);
            const int offX = crop.x - layer.bounds.x;
            const int offY = crop.y - layer.bounds.y;
            const uint8_t *palette = (mode == Indexed && doc.palette.size() >= 768) ? doc.palette.data() : nullptr;
            for (int y = 0; y < crop.height; ++y) {
                const uint64_t sy = uint64_t(offY + y);
                uint8_t *dstRow = cropped.data() + size_t(y) * crop.width * 4;
                const uint8_t *aRow = hasAlpha ? alphaPlane.data() + sy * rowBytes : nullptr;
                for (int x = 0; x < crop.width; ++x, dstRow += 4) {
                    const uint64_t sx = uint64_t(offX + x);
                    uint8_t r = 0, g = 0, b = 0;
                    if (mode == Rgb) {
                        r = sampleToByte(planes[0].data() + sy * rowBytes, sx, depth, false);
                        g = sampleToByte(planes[1].data() + sy * rowBytes, sx, depth, false);
                        b = sampleToByte(planes[2].data() + sy * rowBytes, sx, depth, false);
                    } else if (mode == Cmyk) {
                        const int k = sampleToByte(planes[3].data() + sy * rowBytes, sx, depth, false);
                        r = uint8_t(sampleToByte(planes[0].data() + sy * rowBytes, sx, depth, false) * k / 255);
                        g = uint8_t(sampleToByte(planes[1].data() + sy * rowBytes, sx, depth, false) * k / 255);
                        b = uint8_t(sampleToByte(planes[2].data() + sy * rowBytes, sx, depth, false) * k / 255);
                    } else if (mode == Indexed && palette) {
                        const int idx = sampleToByte(planes[0].data() + sy * rowBytes, sx, depth, false);
                        r = palette[idx];
                        g = palette[256 + idx];
                        b = palette[512 + idx];
                    } else {
                        r = g = b = sampleToByte(planes[0].data() + sy * rowBytes, sx, depth, false);
                    }
                    const uint8_t a = aRow ? sampleToByte(aRow, sx, depth, true) : 255;
                    dstRow[0] = r;
                    dstRow[1] = g;
                    dstRow[2] = b;
                    dstRow[3] = a;
                }
            }
            scaleRgbaRegion(cropped.data(), crop.x, crop.y, crop.width, crop.height, docW, docH, outW, outH, out->pixelRect, out->rgba);
        }
    }
    return out;
}

// ---- Blend modes (W3C Compositing & Blending Level 1 / Adobe Photoshop specification)

inline float lum(float r, float g, float b) { return 0.3f * r + 0.59f * g + 0.11f * b; }
inline float sat(float r, float g, float b) { return std::max({r, g, b}) - std::min({r, g, b}); }

inline void clipColor(float &r, float &g, float &b) {
    const float l = lum(r, g, b);
    const float n = std::min({r, g, b});
    const float x = std::max({r, g, b});
    if (n < 0.0f && l > n) {
        const float s = l / (l - n);
        r = l + (r - l) * s;
        g = l + (g - l) * s;
        b = l + (b - l) * s;
    }
    if (x > 1.0f && x > l) {
        const float s = (1.0f - l) / (x - l);
        r = l + (r - l) * s;
        g = l + (g - l) * s;
        b = l + (b - l) * s;
    }
}

inline void setLum(float &r, float &g, float &b, float l) {
    const float d = l - lum(r, g, b);
    r += d;
    g += d;
    b += d;
    clipColor(r, g, b);
}

inline void setSat(float &r, float &g, float &b, float s) {
    float *c[3] = {&r, &g, &b};
    if (*c[0] > *c[1]) std::swap(c[0], c[1]);
    if (*c[1] > *c[2]) std::swap(c[1], c[2]);
    if (*c[0] > *c[1]) std::swap(c[0], c[1]);
    if (*c[2] > *c[0]) {
        *c[1] = ((*c[1] - *c[0]) * s) / (*c[2] - *c[0]);
        *c[2] = s;
    } else {
        *c[1] = 0.0f;
        *c[2] = 0.0f;
    }
    *c[0] = 0.0f;
}

inline float colorBurnChannel(float b, float s) {
    if (b >= 1.0f) return 1.0f;
    if (s <= 0.0f) return 0.0f;
    return 1.0f - std::min(1.0f, (1.0f - b) / s);
}

inline float colorDodgeChannel(float b, float s) {
    if (b <= 0.0f) return 0.0f;
    if (s >= 1.0f) return 1.0f;
    return std::min(1.0f, b / (1.0f - s));
}

inline float softLightChannel(float b, float s) {
    if (s <= 0.5f) return b - (1.0f - 2.0f * s) * b * (1.0f - b);
    const float d = b <= 0.25f ? ((16.0f * b - 12.0f) * b + 4.0f) * b : std::sqrt(b);
    return b + (2.0f * s - 1.0f) * (d - b);
}

inline float blendChannel(uint32_t blend, float b, float s) {
    switch (blend) {
    case Blend::darken: return std::min(b, s);
    case Blend::multiply: return b * s;
    case Blend::colorBurn: return colorBurnChannel(b, s);
    case Blend::linearBurn: return std::max(0.0f, b + s - 1.0f);
    case Blend::lighten: return std::max(b, s);
    case Blend::screen: return b + s - b * s;
    case Blend::colorDodge: return colorDodgeChannel(b, s);
    case Blend::linearDodge: return std::min(1.0f, b + s);
    case Blend::overlay: return b < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - b) * (1.0f - s);
    case Blend::softLight: return softLightChannel(b, s);
    case Blend::hardLight: return s < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - b) * (1.0f - s);
    case Blend::vividLight: return s <= 0.5f ? colorBurnChannel(b, 2.0f * s) : colorDodgeChannel(b, 2.0f * s - 1.0f);
    case Blend::linearLight: return std::clamp(b + 2.0f * s - 1.0f, 0.0f, 1.0f);
    case Blend::pinLight: return s < 0.5f ? std::min(b, 2.0f * s) : std::max(b, 2.0f * s - 1.0f);
    case Blend::hardMix: return (b + s >= 1.0f) ? 1.0f : 0.0f;
    case Blend::difference: return std::fabs(b - s);
    case Blend::exclusion: return b + s - 2.0f * b * s;
    case Blend::subtract: return std::max(0.0f, b - s);
    case Blend::divide: return b <= 0.0f ? 0.0f : (s <= 0.0f ? 1.0f : std::min(1.0f, b / s));
    default: return s;
    }
}

inline void blendRgb(uint32_t blend, float br, float bg, float bb, float sr, float sg, float sb, float &cr, float &cg, float &cb) {
    switch (blend) {
    case Blend::darkerColor:
        if (lum(sr, sg, sb) < lum(br, bg, bb)) { cr = sr; cg = sg; cb = sb; }
        else { cr = br; cg = bg; cb = bb; }
        return;
    case Blend::lighterColor:
        if (lum(sr, sg, sb) > lum(br, bg, bb)) { cr = sr; cg = sg; cb = sb; }
        else { cr = br; cg = bg; cb = bb; }
        return;
    case Blend::hue:
        cr = sr; cg = sg; cb = sb;
        setSat(cr, cg, cb, sat(br, bg, bb));
        setLum(cr, cg, cb, lum(br, bg, bb));
        return;
    case Blend::saturation:
        cr = br; cg = bg; cb = bb;
        setSat(cr, cg, cb, sat(sr, sg, sb));
        setLum(cr, cg, cb, lum(br, bg, bb));
        return;
    case Blend::color:
        cr = sr; cg = sg; cb = sb;
        setLum(cr, cg, cb, lum(br, bg, bb));
        return;
    case Blend::luminosity:
        cr = br; cg = bg; cb = bb;
        setLum(cr, cg, cb, lum(sr, sg, sb));
        return;
    default:
        cr = blendChannel(blend, br, sr);
        cg = blendChannel(blend, bg, sg);
        cb = blendChannel(blend, bb, sb);
        return;
    }
}

inline float dissolveThreshold(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + seed * 1274126177u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xFFFFFFu) / float(0x1000000u);
}

// Premultiplied float RGBA canvas.
struct Buffer {
    int width = 0, height = 0;
    std::vector<float> data;

    Buffer(int w, int h) : width(w), height(h), data(size_t(w) * h * 4, 0.0f) {}
    float *at(int x, int y) { return data.data() + (size_t(y) * width + size_t(x)) * 4; }
    const float *at(int x, int y) const { return data.data() + (size_t(y) * width + size_t(x)) * 4; }
};

inline void blendOverPixel(float *dst, float sr, float sg, float sb, float sa, uint32_t blend, bool clipped, int x, int y, uint32_t seed) {
    if (sa <= 0.0f) return;
    const float da = dst[3];
    if (clipped) {
        if (da <= 1e-6f) return;
        if (blend == Blend::normal) {
            const float inv = 1.0f - sa;
            const float sw = sa * da;
            dst[0] = dst[0] * inv + sr * sw;
            dst[1] = dst[1] * inv + sg * sw;
            dst[2] = dst[2] * inv + sb * sw;
            return;
        }
        if (blend == Blend::dissolve) {
            if (dissolveThreshold(x, y, seed) < sa) {
                dst[0] = sr * da;
                dst[1] = sg * da;
                dst[2] = sb * da;
            }
            return;
        }
        const float invDa = 1.0f / da;
        const float br = std::clamp(dst[0] * invDa, 0.0f, 1.0f);
        const float bg = std::clamp(dst[1] * invDa, 0.0f, 1.0f);
        const float bb = std::clamp(dst[2] * invDa, 0.0f, 1.0f);
        float cr, cg, cb;
        blendRgb(blend, br, bg, bb, sr, sg, sb, cr, cg, cb);
        const float inv = 1.0f - sa;
        const float sw = sa * da;
        dst[0] = dst[0] * inv + cr * sw;
        dst[1] = dst[1] * inv + cg * sw;
        dst[2] = dst[2] * inv + cb * sw;
        return;
    }

    if (blend == Blend::normal) {
        const float inv = 1.0f - sa;
        dst[0] = sr * sa + dst[0] * inv;
        dst[1] = sg * sa + dst[1] * inv;
        dst[2] = sb * sa + dst[2] * inv;
        dst[3] = sa + da * inv;
        return;
    }
    if (blend == Blend::dissolve) {
        if (dissolveThreshold(x, y, seed) < sa) {
            dst[0] = sr;
            dst[1] = sg;
            dst[2] = sb;
            dst[3] = 1.0f;
        }
        return;
    }
    if (da <= 1e-6f) {
        dst[0] = sr * sa;
        dst[1] = sg * sa;
        dst[2] = sb * sa;
        dst[3] = sa;
        return;
    }
    const float invDa = 1.0f / da;
    const float br = std::clamp(dst[0] * invDa, 0.0f, 1.0f);
    const float bg = std::clamp(dst[1] * invDa, 0.0f, 1.0f);
    const float bb = std::clamp(dst[2] * invDa, 0.0f, 1.0f);
    float cr, cg, cb;
    blendRgb(blend, br, bg, bb, sr, sg, sb, cr, cg, cb);
    const float outA = sa + da * (1.0f - sa);
    const float sw = sa * (1.0f - da);
    const float bw = 1.0f - sa;
    const float mw = sa * da;
    dst[0] = sw * sr + bw * dst[0] + mw * cr;
    dst[1] = sw * sg + bw * dst[1] + mw * cg;
    dst[2] = sw * sb + bw * dst[2] + mw * cb;
    dst[3] = outA;
}

inline float maskFactor(const DecodedLayer *decoded, int x, int y) {
    if (!decoded || !decoded->hasMask) return 1.0f;
    const wxRect &r = decoded->maskRect;
    if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height)
        return decoded->maskData[size_t(y - r.y) * r.width + size_t(x - r.x)] * (1.0f / 255.0f);
    return decoded->maskDefault * (1.0f / 255.0f);
}

struct IgnoredCounts {
    int effects = 0;
    int adjustments = 0;
    int fills = 0;
    int vectorMasks = 0;
    int feathers = 0;
    int blendIf = 0;
    int knockout = 0;
    int dissolve = 0;
    int modeBlend = 0;

    void note(const Layer &layer, int docMode, int docDepth) {
        if (layer.effects) ++effects;
        if (layer.kind == Layer::Kind::adjustment) ++adjustments;
        if (layer.kind == Layer::Kind::fill && !layer.solidFill) ++fills;
        if (layer.unrenderedVectorMask) ++vectorMasks;
        if (layer.mask && !layer.mask->disabled && layer.mask->hasFeather) ++feathers;
        if (layer.blendIf) ++blendIf;
        if (layer.knockout) ++knockout;
        if (layer.blend == Blend::dissolve) ++dissolve;
        const bool nonNormal = (layer.kind == Layer::Kind::group) ? (layer.blend != Blend::passThrough && layer.blend != Blend::normal)
                                                                  : (layer.blend != Blend::normal);
        if (nonNormal && (docMode == Cmyk || docDepth == 32)) ++modeBlend;
    }

    std::vector<wxString> summary(int docMode) const {
        std::vector<wxString> out;
        auto add = [&](int n, const char *label) {
            if (n > 0) out.push_back(wxString::Format(K("%s %d개"), K(label), n));
        };
        add(effects, "레이어 효과");
        add(adjustments, "조정 레이어");
        add(fills, "칠 레이어");
        add(vectorMasks, "벡터 마스크");
        add(feathers, "마스크 페더");
        add(blendIf, "혼합 조건");
        add(knockout, "녹아웃");
        add(dissolve, "디졸브 블렌드");
        if (modeBlend > 0) add(modeBlend, docMode == Cmyk ? "CMYK 블렌드" : "32비트 블렌드");
        return out;
    }
};

} // namespace

// ---- LayerCache

struct LayerCache::Impl {
    mutable std::mutex mutex;
    size_t limit = 0;
    size_t total = 0;
    using List = std::list<std::pair<CacheKey, std::shared_ptr<const DecodedLayer>>>;
    List lru;
    std::map<CacheKey, List::iterator> index;

    explicit Impl(size_t memoryLimit) : limit(memoryLimit) {}

    std::shared_ptr<const DecodedLayer> find(const CacheKey &key) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = index.find(key);
        if (it == index.end()) return nullptr;
        lru.splice(lru.begin(), lru, it->second);
        return it->second->second;
    }

    bool contains(const CacheKey &key) const {
        std::lock_guard<std::mutex> lock(mutex);
        return index.count(key) != 0;
    }

    void put(const CacheKey &key, std::shared_ptr<const DecodedLayer> value) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto existing = index.find(key);
        if (existing != index.end()) {
            total -= existing->second->second->cost();
            lru.erase(existing->second);
            index.erase(existing);
        }
        const size_t cost = value->cost();
        if (cost > limit) return;
        lru.emplace_front(key, std::move(value));
        index[key] = lru.begin();
        total += cost;
        while (total > limit && lru.size() > 1) {
            const auto &back = lru.back();
            total -= back.second->cost();
            index.erase(back.first);
            lru.pop_back();
        }
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex);
        lru.clear();
        index.clear();
        total = 0;
    }
};

LayerCache::LayerCache(size_t memoryLimit) : impl_(std::make_unique<Impl>(memoryLimit)) {}
LayerCache::~LayerCache() = default;
void LayerCache::clear() { impl_->clear(); }
size_t LayerCache::memoryUsage() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->total;
}

namespace {

// Builds bottom-to-top child lists: index 0 is root (parent == -1), index `i + 1` is children of group `i`.
std::vector<std::vector<int>> buildChildren(const Document &doc) {
    std::vector<std::vector<int>> children(doc.layers.size() + 1);
    for (int i = int(doc.layers.size()) - 1; i >= 0; --i) {
        const int p = doc.layers[size_t(i)].parent;
        const size_t slot = (p >= 0 && p < i) ? size_t(p + 1) : 0;
        children[slot].push_back(i);
    }
    return children;
}

void collectNeededLayers(const Document &doc, const std::vector<std::vector<int>> &children, const std::vector<bool> &visible,
                         size_t slot, std::vector<int> &needed) {
    const auto &list = children[slot];
    for (size_t i = 0; i < list.size();) {
        const int base = list[i];
        size_t end = i + 1;
        while (end < list.size() && doc.layers[size_t(list[end])].clipped) ++end;
        const bool baseVisible = size_t(base) < visible.size() && visible[size_t(base)];
        if (baseVisible) {
            for (size_t k = i; k < end; ++k) {
                const int idx = list[k];
                if (size_t(idx) >= visible.size() || !visible[size_t(idx)]) continue;
                const Layer &l = doc.layers[size_t(idx)];
                if (layerNeedsPixelDecode(l, doc.info.width, doc.info.height) || layerNeedsMaskDecode(l, doc.info.width, doc.info.height))
                    needed.push_back(idx);
                if (l.kind == Layer::Kind::group) collectNeededLayers(doc, children, visible, size_t(idx + 1), needed);
            }
        }
        i = end;
    }
}

class Compositor {
public:
    Compositor(const Bytes &bytes, const Document &doc, const std::vector<bool> &visible, int outW, int outH, LayerCache *cache,
               const CancelToken &cancel)
        : bytes_(bytes), doc_(doc), visible_(visible), children_(buildChildren(doc)), outW_(outW), outH_(outH), cache_(cache),
          cancel_(cancel) {}

    bool run(Buffer &canvas) { return composeSiblings(0, canvas, false); }
    const IgnoredCounts &ignored() const { return ignored_; }

private:
    std::shared_ptr<const DecodedLayer> getDecoded(int index) {
        const Layer &l = doc_.layers[size_t(index)];
        const bool needsPixels = layerNeedsPixelDecode(l, doc_.info.width, doc_.info.height);
        const bool needsMask = layerNeedsMaskDecode(l, doc_.info.width, doc_.info.height);
        if (!needsPixels && !needsMask && (!l.mask || l.mask->disabled)) return nullptr;
        const CacheKey key{index, outW_, outH_};
        if (cache_) {
            if (auto found = cache_->impl()->find(key)) return found;
        }
        auto decoded = decodeLayer(bytes_, doc_, index, outW_, outH_, cancel_);
        if (!decoded) return nullptr;
        if (cache_) cache_->impl()->put(key, decoded);
        return decoded;
    }

    bool compositeBuffer(const Buffer &src, Buffer &dst, uint32_t blend, float opacity, const DecodedLayer *maskHolder, bool clipped,
                         uint32_t seed) {
        if (opacity <= 0.0f) return true;
        wxRect area(0, 0, outW_, outH_);
        if (maskHolder && maskHolder->hasMask && maskHolder->maskDefault == 0) area = area.Intersect(maskHolder->maskRect);
        if (area.width <= 0 || area.height <= 0) return true;
        for (int y = area.y; y < area.y + area.height; ++y) {
            if ((y & 63) == 0 && cancelled(cancel_)) return false;
            for (int x = area.x; x < area.x + area.width; ++x) {
                const float *s = src.at(x, y);
                const float saRaw = s[3];
                if (saRaw <= 1e-6f) continue;
                const float m = maskFactor(maskHolder, x, y);
                const float sa = saRaw * opacity * m;
                if (sa <= 0.0f) continue;
                const float inv = 1.0f / saRaw;
                const float sr = std::clamp(s[0] * inv, 0.0f, 1.0f);
                const float sg = std::clamp(s[1] * inv, 0.0f, 1.0f);
                const float sb = std::clamp(s[2] * inv, 0.0f, 1.0f);
                blendOverPixel(dst.at(x, y), sr, sg, sb, sa, blend, clipped, x, y, seed);
            }
        }
        return true;
    }

    bool compositeSingle(int index, Buffer &dst, uint32_t blendOverride, bool useBlendOverride, bool clipped) {
        if (cancelled(cancel_)) return false;
        const Layer &l = doc_.layers[size_t(index)];
        ignored_.note(l, doc_.info.mode, doc_.info.depth);

        const uint32_t blend = useBlendOverride ? blendOverride : l.blend;
        const float opacity = (l.opacity * (1.0f / 255.0f)) * (l.fill * (1.0f / 255.0f));
        if (opacity <= 0.0f) return true;

        if (l.kind == Layer::Kind::group) {
            const auto decoded = getDecoded(index);
            if (cancelled(cancel_)) return false;
            const bool hasMask = decoded && decoded->hasMask;
            const bool passThrough = !useBlendOverride && l.blend == Blend::passThrough && !clipped;
            if (passThrough) {
                if (opacity >= 1.0f - 1e-5f && !hasMask) return composeSiblings(size_t(index + 1), dst, false);
                Buffer temp = dst;
                if (!composeSiblings(size_t(index + 1), temp, false)) return false;
                for (int y = 0; y < outH_; ++y) {
                    if ((y & 63) == 0 && cancelled(cancel_)) return false;
                    for (int x = 0; x < outW_; ++x) {
                        const float g = opacity * maskFactor(decoded.get(), x, y);
                        if (g <= 0.0f) continue;
                        float *d = dst.at(x, y);
                        const float *t = temp.at(x, y);
                        const float inv = 1.0f - g;
                        d[0] = d[0] * inv + t[0] * g;
                        d[1] = d[1] * inv + t[1] * g;
                        d[2] = d[2] * inv + t[2] * g;
                        d[3] = d[3] * inv + t[3] * g;
                    }
                }
                return true;
            }
            if (l.blend == Blend::passThrough && clipped) {
                // Clipped pass-through group blends its children clipped onto the same base.
                if (opacity >= 1.0f - 1e-5f && !hasMask) return composeSiblings(size_t(index + 1), dst, true);
                Buffer temp = dst;
                if (!composeSiblings(size_t(index + 1), temp, true)) return false;
                for (int y = 0; y < outH_; ++y) {
                    if ((y & 63) == 0 && cancelled(cancel_)) return false;
                    for (int x = 0; x < outW_; ++x) {
                        const float g = opacity * maskFactor(decoded.get(), x, y);
                        if (g <= 0.0f) continue;
                        float *d = dst.at(x, y);
                        const float *t = temp.at(x, y);
                        const float inv = 1.0f - g;
                        d[0] = d[0] * inv + t[0] * g;
                        d[1] = d[1] * inv + t[1] * g;
                        d[2] = d[2] * inv + t[2] * g;
                    }
                }
                return true;
            }
            // Isolated group.
            Buffer groupBuf(outW_, outH_);
            if (!composeSiblings(size_t(index + 1), groupBuf, false)) return false;
            const uint32_t groupBlend = useBlendOverride ? blendOverride : (l.blend == Blend::passThrough ? Blend::normal : l.blend);
            return compositeBuffer(groupBuf, dst, groupBlend, opacity, decoded.get(), clipped, uint32_t(index + 1));
        }

        if (l.kind == Layer::Kind::adjustment) return true;

        if (l.kind == Layer::Kind::fill) {
            if (!l.solidFill) return true;
            const auto decoded = getDecoded(index);
            if (cancelled(cancel_)) return false;
            const float sr = l.solidFill->r * (1.0f / 255.0f);
            const float sg = l.solidFill->g * (1.0f / 255.0f);
            const float sb = l.solidFill->b * (1.0f / 255.0f);
            wxRect area(0, 0, outW_, outH_);
            if (decoded && decoded->hasMask && decoded->maskDefault == 0) area = area.Intersect(decoded->maskRect);
            for (int y = area.y; y < area.y + area.height; ++y) {
                if ((y & 63) == 0 && cancelled(cancel_)) return false;
                for (int x = area.x; x < area.x + area.width; ++x) {
                    const float sa = opacity * maskFactor(decoded.get(), x, y);
                    if (sa > 0.0f) blendOverPixel(dst.at(x, y), sr, sg, sb, sa, blend, clipped, x, y, uint32_t(index + 1));
                }
            }
            return true;
        }

        // Pixel layer.
        const auto decoded = getDecoded(index);
        if (cancelled(cancel_)) return false;
        if (!decoded || decoded->pixelRect.IsEmpty() || decoded->rgba.empty()) return true;
        wxRect area = decoded->pixelRect;
        if (decoded->hasMask && decoded->maskDefault == 0) area = area.Intersect(decoded->maskRect);
        if (area.width <= 0 || area.height <= 0) return true;
        const int px0 = decoded->pixelRect.x, py0 = decoded->pixelRect.y, pw = decoded->pixelRect.width;
        for (int y = area.y; y < area.y + area.height; ++y) {
            if ((y & 63) == 0 && cancelled(cancel_)) return false;
            const uint8_t *row = decoded->rgba.data() + (size_t(y - py0) * pw + size_t(area.x - px0)) * 4;
            for (int x = area.x; x < area.x + area.width; ++x, row += 4) {
                if (row[3] == 0) continue;
                const float sa = row[3] * (1.0f / 255.0f) * opacity * maskFactor(decoded.get(), x, y);
                if (sa <= 0.0f) continue;
                blendOverPixel(dst.at(x, y), row[0] * (1.0f / 255.0f), row[1] * (1.0f / 255.0f), row[2] * (1.0f / 255.0f), sa, blend,
                               clipped, x, y, uint32_t(index + 1));
            }
        }
        return true;
    }

    bool composeSiblings(size_t slot, Buffer &dst, bool clippedContext) {
        const auto &list = children_[slot];
        for (size_t i = 0; i < list.size();) {
            if (cancelled(cancel_)) return false;
            const int base = list[i];
            size_t end = i + 1;
            while (end < list.size() && doc_.layers[size_t(list[end])].clipped) ++end;

            const bool baseVisible = size_t(base) < visible_.size() && visible_[size_t(base)];
            if (!baseVisible) {
                i = end;
                continue;
            }
            bool anyClippedVisible = false;
            for (size_t k = i + 1; k < end; ++k)
                if (size_t(list[k]) < visible_.size() && visible_[size_t(list[k])]) anyClippedVisible = true;

            if (!anyClippedVisible) {
                if (!compositeSingle(base, dst, Blend::normal, false, clippedContext)) return false;
            } else {
                const Layer &baseLayer = doc_.layers[size_t(base)];
                Buffer clipBuf(outW_, outH_);
                if (!compositeSingle(base, clipBuf, Blend::normal, true, false)) return false;
                for (size_t k = i + 1; k < end; ++k) {
                    const int clippedIdx = list[k];
                    if (size_t(clippedIdx) >= visible_.size() || !visible_[size_t(clippedIdx)]) continue;
                    if (!compositeSingle(clippedIdx, clipBuf, Blend::normal, false, true)) return false;
                }
                const uint32_t baseBlend = baseLayer.blend == Blend::passThrough ? Blend::normal : baseLayer.blend;
                if (!compositeBuffer(clipBuf, dst, baseBlend, 1.0f, nullptr, clippedContext, uint32_t(base + 1))) return false;
            }
            i = end;
        }
        return true;
    }

    const Bytes &bytes_;
    const Document &doc_;
    const std::vector<bool> &visible_;
    std::vector<std::vector<int>> children_;
    int outW_ = 0, outH_ = 0;
    LayerCache *cache_ = nullptr;
    CancelToken cancel_;
    IgnoredCounts ignored_;
};

} // namespace

bool LayerCache::hasAllNeeded(const Document &doc, const std::vector<bool> &visible, int longestEdge) const {
    int outW = 0, outH = 0;
    targetSize(doc.info, longestEdge, outW, outH);
    if (outW <= 0 || outH <= 0) return true;
    const auto children = buildChildren(doc);
    std::vector<int> needed;
    collectNeededLayers(doc, children, visible, 0, needed);
    for (int idx : needed)
        if (!impl_->contains(CacheKey{idx, outW, outH})) return false;
    return true;
}

Composite compose(const Bytes &bytes, const Document &doc, const std::vector<bool> &visible, int longestEdge, LayerCache *cache,
                  const CancelToken &cancel) {
    Composite result;
    if (doc.info.width <= 0 || doc.info.height <= 0 || uint64_t(doc.info.width) * uint64_t(doc.info.height) > kMaxPixels) return result;
    int outW = 0, outH = 0;
    targetSize(doc.info, longestEdge, outW, outH);
    if (outW <= 0 || outH <= 0) return result;

    Buffer canvas(outW, outH);
    Compositor compositor(bytes, doc, visible, outW, outH, cache, cancel);
    if (!compositor.run(canvas)) {
        result.cancelled = true;
        return result;
    }

    // Unpremultiply float canvas into straight 8-bit RGBA, then into wxImage.
    std::vector<uint8_t> rgba(size_t(outW) * outH * 4);
    const float *src = canvas.data.data();
    uint8_t *dst = rgba.data();
    const size_t pixels = size_t(outW) * outH;
    for (size_t i = 0; i < pixels; ++i, src += 4, dst += 4) {
        const float a = std::clamp(src[3], 0.0f, 1.0f);
        if (a <= 1e-6f) {
            dst[0] = dst[1] = dst[2] = dst[3] = 0;
        } else {
            const float inv = 1.0f / a;
            dst[0] = uint8_t(std::clamp(src[0] * inv * 255.0f + 0.5f, 0.0f, 255.0f));
            dst[1] = uint8_t(std::clamp(src[1] * inv * 255.0f + 0.5f, 0.0f, 255.0f));
            dst[2] = uint8_t(std::clamp(src[2] * inv * 255.0f + 0.5f, 0.0f, 255.0f));
            dst[3] = uint8_t(std::clamp(a * 255.0f + 0.5f, 0.0f, 255.0f));
        }
    }
    result.image = CodecImpl::fromRgba(rgba.data(), outW, outH, size_t(outW) * 4);
    if (!doc.icc.empty() && result.image.IsOk()) ColorProfile::convertToSrgb(result.image, doc.icc.data(), doc.icc.size());
    result.ignored = compositor.ignored().summary(doc.info.mode);
    return result;
}

} // namespace Psd
