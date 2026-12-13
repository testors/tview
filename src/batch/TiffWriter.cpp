#include "TiffWriter.h"
#include "BatchOptions.h"
#include "Lzw.h"
#include "core/Bytes.h"

#include <algorithm>
#include <cstring>

namespace {

enum Type : uint16_t { Short = 3, Long = 4, Rational = 5 };

struct Entry {
    uint16_t tag;
    uint16_t type;
    uint32_t count;
    std::vector<uint8_t> value; // little-endian bytes; stored before the directory when longer than 4
};

Entry shorts(uint16_t tag, const std::vector<uint16_t> &values) {
    std::vector<uint8_t> bytes;
    for (uint16_t v : values) Endian::putLe16(bytes, v);
    return {tag, Short, uint32_t(values.size()), bytes};
}

Entry longs(uint16_t tag, const std::vector<uint32_t> &values) {
    std::vector<uint8_t> bytes;
    for (uint32_t v : values) Endian::putLe32(bytes, v);
    return {tag, Long, uint32_t(values.size()), bytes};
}

} // namespace

TiffWriter::TiffWriter() {
    out_ = {'I', 'I', 42, 0};
    Endian::putLe32(out_, 0);
}

uint32_t TiffWriter::position() {
    if (out_.size() > size_t(0xfffffff0u)) throw TViewError(K("TIFF 파일은 4GB를 넘을 수 없습니다."));
    return uint32_t(out_.size());
}

void TiffWriter::add(const wxImage &image, const std::atomic<bool> *cancel) {
    wxImage source = image;
    if (source.HasMask() && !source.HasAlpha()) source.InitAlpha();
    const int w = source.IsOk() ? source.GetWidth() : 0, h = source.IsOk() ? source.GetHeight() : 0;
    if (w <= 0 || h <= 0) throw TViewError(K("이미지 크기를 읽을 수 없습니다."));
    const uint8_t *rgb = source.GetData();
    const uint8_t *alpha = source.HasAlpha() ? source.GetAlpha() : nullptr;
    const int samples = alpha ? 4 : 3;
    const size_t rowBytes = size_t(w) * size_t(samples);
    const int rowsPerStrip = int(std::clamp<size_t>(65536 / rowBytes, 1, size_t(h)));

    std::vector<uint32_t> offsets, counts;
    std::vector<uint8_t> strip;
    for (int top = 0; top < h; top += rowsPerStrip) {
        Batch::checkCancel(cancel);
        const int rows = std::min(rowsPerStrip, h - top);
        strip.resize(rowBytes * size_t(rows));
        for (int r = 0; r < rows; ++r) {
            uint8_t *out = strip.data() + size_t(r) * rowBytes;
            const size_t first = size_t(top + r) * size_t(w);
            if (alpha) {
                for (int x = 0; x < w; ++x) {
                    std::memcpy(out + 4 * size_t(x), rgb + 3 * (first + size_t(x)), 3);
                    out[4 * size_t(x) + 3] = alpha[first + size_t(x)];
                }
            } else {
                std::memcpy(out, rgb + 3 * first, rowBytes);
            }
            // Horizontal differencing (predictor 2), from the right so each sample uses its original neighbor.
            for (size_t i = rowBytes - 1; i >= size_t(samples); --i) out[i] = uint8_t(out[i] - out[i - size_t(samples)]);
        }
        const std::vector<uint8_t> packed = Lzw::tiff(strip.data(), strip.size());
        offsets.push_back(position());
        counts.push_back(uint32_t(packed.size()));
        out_.insert(out_.end(), packed.begin(), packed.end());
    }

    std::vector<uint8_t> dpi;
    Endian::putLe32(dpi, 72);
    Endian::putLe32(dpi, 1);
    std::vector<Entry> entries = {
        longs(256, {uint32_t(w)}),
        longs(257, {uint32_t(h)}),
        shorts(258, std::vector<uint16_t>(size_t(samples), 8)),
        shorts(259, {5}), // LZW
        shorts(262, {2}), // RGB
        longs(273, offsets),
        shorts(277, {uint16_t(samples)}),
        longs(278, {uint32_t(rowsPerStrip)}),
        longs(279, counts),
        {282, Rational, 1, dpi},
        {283, Rational, 1, dpi},
        shorts(284, {1}), // interleaved samples
        shorts(296, {2}), // inches
        shorts(317, {2}), // horizontal differencing
    };
    if (alpha) entries.push_back(shorts(338, {2})); // unassociated alpha

    std::vector<uint32_t> places(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].value.size() <= 4) continue;
        if (position() % 2) out_.push_back(0);
        places[i] = position();
        out_.insert(out_.end(), entries[i].value.begin(), entries[i].value.end());
    }
    if (position() % 2) out_.push_back(0);
    const uint32_t directory = position();
    Endian::putLe16(out_, uint16_t(entries.size()));
    for (size_t i = 0; i < entries.size(); ++i) {
        const Entry &e = entries[i];
        Endian::putLe16(out_, e.tag);
        Endian::putLe16(out_, e.type);
        Endian::putLe32(out_, e.count);
        if (e.value.size() <= 4) {
            out_.insert(out_.end(), e.value.begin(), e.value.end());
            out_.insert(out_.end(), 4 - e.value.size(), 0);
        } else {
            Endian::putLe32(out_, places[i]);
        }
    }
    Endian::putLe32(out_, 0);
    position();

    for (int i = 0; i < 4; ++i) out_[link_ + size_t(i)] = uint8_t(directory >> (8 * i));
    link_ = size_t(directory) + 2 + 12 * entries.size();
    ++pages_;
}

std::vector<uint8_t> TiffWriter::finish() {
    if (pages_ == 0) throw TViewError(K("TIFF 파일을 저장할 수 없습니다."));
    pages_ = 0;
    return std::move(out_);
}
