#include "GifWriter.h"
#include "BatchOptions.h"
#include "Lzw.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <unordered_map>

#include "exoquant.h"

namespace {

void putLe16(std::vector<uint8_t> &out, int value) {
    out.push_back(uint8_t(value & 0xff));
    out.push_back(uint8_t((value >> 8) & 0xff));
}

void put(std::vector<uint8_t> &out, const char *bytes, size_t count) { out.insert(out.end(), bytes, bytes + count); }

uint32_t rgbAt(const uint8_t *rgb, size_t i) { return uint32_t(rgb[3 * i]) << 16 | uint32_t(rgb[3 * i + 1]) << 8 | rgb[3 * i + 2]; }

// Up to `budget` colors for the visible pixels of a frame with more distinct colors than that.
// ExoQuant's work grows quickly with the colors it is fed, so it gets the average color of each
// 5-bit cube, weighted by the cube's pixel count.
std::vector<uint32_t> quantize(const uint8_t *rgb, const uint8_t *alpha, size_t count, int budget,
                               std::vector<uint8_t> &indices, const std::atomic<bool> *cancel) {
    std::unique_ptr<exq_data, void (*)(exq_data *)> quantizer(exq_init(), exq_free);
    if (!quantizer) throw std::bad_alloc();
    exq_no_transparency(quantizer.get());
    constexpr size_t cubes = size_t(1) << 15;
    std::vector<uint64_t> red(cubes), green(cubes), blue(cubes), pixels(cubes);
    uint64_t visible = 0;
    for (size_t i = 0; i < count; ++i) {
        if (alpha && alpha[i] == 0) continue;
        const uint8_t *p = rgb + 3 * i;
        const size_t cube = size_t(p[0] >> 3) << 10 | size_t(p[1] >> 3) << 5 | size_t(p[2] >> 3);
        red[cube] += p[0];
        green[cube] += p[1];
        blue[cube] += p[2];
        ++pixels[cube];
        ++visible;
    }
    Batch::checkCancel(cancel);
    // Feeding a color again raises its weight; a bounded number of feeds keeps large frames quick.
    const double scale = std::min(1.0, 262144.0 / double(std::max<uint64_t>(visible, 1)));
    for (size_t cube = 0; cube < cubes; ++cube) {
        const uint64_t n = pixels[cube];
        if (n == 0) continue;
        unsigned char pixel[4] = {uint8_t(red[cube] / n), uint8_t(green[cube] / n), uint8_t(blue[cube] / n), 255};
        for (uint64_t i = 0, weight = std::max<uint64_t>(1, uint64_t(std::llround(double(n) * scale))); i < weight; ++i)
            exq_feed(quantizer.get(), pixel, 1);
    }
    if (quantizer->outOfMemory) throw std::bad_alloc();
    exq_quantize(quantizer.get(), budget);
    const int colors = std::max(1, quantizer->numColors);
    unsigned char table[256][4] = {};
    exq_get_palette(quantizer.get(), table[0], colors);
    std::vector<uint32_t> palette;
    for (int i = 0; i < colors; ++i) palette.push_back(uint32_t(table[i][0]) << 16 | uint32_t(table[i][1]) << 8 | table[i][2]);

    // Each cell of 6 bits per channel is matched once.
    std::vector<int16_t> cache(size_t(1) << 18, -1);
    for (size_t i = 0; i < count; ++i) {
        if (i % 65536 == 0) Batch::checkCancel(cancel);
        if (alpha && alpha[i] == 0) continue;
        const uint8_t *p = rgb + 3 * i;
        const size_t key = size_t(p[0] >> 2) << 12 | size_t(p[1] >> 2) << 6 | size_t(p[2] >> 2);
        if (cache[key] < 0) {
            unsigned char pixel[4] = {p[0], p[1], p[2], 255}, index = 0;
            exq_map_image(quantizer.get(), 1, pixel, &index);
            cache[key] = index;
        }
        indices[i] = uint8_t(cache[key]);
    }
    return palette;
}

} // namespace

GifWriter::GifWriter(bool animated, std::optional<int> loops) : animated_(animated) {
    put(out_, "GIF89a", 6);
    putLe16(out_, 0); // screen size, written by finish()
    putLe16(out_, 0);
    out_.push_back(0x70); // no global color table, 8-bit color resolution
    out_.push_back(0);
    out_.push_back(0);
    if (animated && loops) {
        put(out_, "\x21\xff\x0bNETSCAPE2.0\x03\x01", 16);
        putLe16(out_, std::clamp(*loops, 0, 65535));
        out_.push_back(0);
    }
}

void GifWriter::add(const wxImage &image, double delay, const std::atomic<bool> *cancel) {
    wxImage source = image;
    if (source.HasMask() && !source.HasAlpha()) source.InitAlpha();
    const int w = source.GetWidth(), h = source.GetHeight();
    if (!source.IsOk() || w <= 0 || h <= 0 || w > 65535 || h > 65535)
        throw TViewError(K("GIF는 가로·세로 65535픽셀까지 저장할 수 있습니다."));
    const uint8_t *rgb = source.GetData();
    const uint8_t *alpha = source.HasAlpha() ? source.GetAlpha() : nullptr;
    const size_t count = size_t(w) * size_t(h);

    // Exact colors first; a frame with too many falls back to the quantizer.
    bool transparent = false;
    std::unordered_map<uint32_t, int> exact;
    std::vector<uint32_t> order;
    uint32_t previous = 0;
    for (size_t i = 0; i < count; ++i) {
        if (alpha && alpha[i] == 0) {
            transparent = true;
            continue;
        }
        const uint32_t color = rgbAt(rgb, i);
        if (order.size() <= 256 && (color != previous || order.empty())) {
            previous = color;
            if (exact.emplace(color, int(order.size())).second) order.push_back(color);
        }
    }
    Batch::checkCancel(cancel);
    // Animations always keep a transparent index: frames are cleared to it before the next one is drawn.
    const bool clears = animated_ || transparent;
    const size_t budget = clears ? 255 : 256;
    std::vector<uint8_t> indices(count);
    std::vector<uint32_t> palette;
    if (order.size() <= budget) {
        palette = order;
        uint32_t last = 0;
        int lastIndex = -1;
        for (size_t i = 0; i < count; ++i) {
            if (alpha && alpha[i] == 0) continue;
            const uint32_t color = rgbAt(rgb, i);
            if (color != last || lastIndex < 0) {
                last = color;
                lastIndex = exact[color];
            }
            indices[i] = uint8_t(lastIndex);
        }
    } else {
        palette = quantize(rgb, alpha, count, int(budget), indices, cancel);
    }
    const int transparentIndex = clears ? int(palette.size()) : -1;
    if (clears) {
        palette.push_back(0);
        if (alpha)
            for (size_t i = 0; i < count; ++i)
                if (alpha[i] == 0) indices[i] = uint8_t(transparentIndex);
    }
    Batch::checkCancel(cancel);

    int bits = 1;
    while ((size_t(1) << bits) < palette.size()) ++bits;
    std::vector<uint8_t> &block = out_;
    if (clears) {
        const int disposal = animated_ ? 2 : 0; // restore to background (transparent)
        put(block, "\x21\xf9\x04", 3);
        block.push_back(uint8_t(disposal << 2 | 1));
        putLe16(block, animated_ ? std::clamp(int(std::lround(delay * 100)), 0, 65535) : 0);
        block.push_back(uint8_t(transparentIndex));
        block.push_back(0);
    }
    block.push_back(0x2c);
    putLe16(block, 0);
    putLe16(block, 0);
    putLe16(block, w);
    putLe16(block, h);
    block.push_back(uint8_t(0x80 | (bits - 1))); // local color table
    for (int i = 0; i < 1 << bits; ++i) {
        const uint32_t color = size_t(i) < palette.size() ? palette[size_t(i)] : 0;
        block.push_back(uint8_t(color >> 16));
        block.push_back(uint8_t(color >> 8));
        block.push_back(uint8_t(color));
    }
    const int minCodeSize = std::max(2, bits);
    block.push_back(uint8_t(minCodeSize));
    const std::vector<uint8_t> data = Lzw::gif(indices.data(), indices.size(), minCodeSize);
    for (size_t pos = 0; pos < data.size(); pos += 255) {
        const size_t size = std::min<size_t>(255, data.size() - pos);
        block.push_back(uint8_t(size));
        block.insert(block.end(), data.begin() + std::ptrdiff_t(pos), data.begin() + std::ptrdiff_t(pos + size));
    }
    block.push_back(0);
    width_ = std::max(width_, w);
    height_ = std::max(height_, h);
    ++frames_;
}

std::vector<uint8_t> GifWriter::finish() {
    if (frames_ == 0) throw TViewError(K("GIF 파일을 저장할 수 없습니다."));
    out_.push_back(0x3b);
    out_[6] = uint8_t(width_ & 0xff);
    out_[7] = uint8_t(width_ >> 8);
    out_[8] = uint8_t(height_ & 0xff);
    out_[9] = uint8_t(height_ >> 8);
    frames_ = 0;
    return std::move(out_);
}
