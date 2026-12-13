#include "Gif.h"
#include "CodecFormats.h"
#include "Errors.h"

#include <algorithm>
#include <cstring>

namespace Gif {

size_t tableSize(uint8_t flags) { return flags & 0x80 ? size_t(3) << (1 + (flags & 7)) : 0; }

bool walk(const Bytes &bytes, const std::function<bool(const Block &)> &visit) {
    const size_t n = bytes.size();
    if (n < 13 || !(bytes.startsWith("GIF89a", 6) || bytes.startsWith("GIF87a", 6))) return false;
    const uint8_t *p = bytes.data();
    size_t pos = 13 + tableSize(p[10]);
    // Data sub-blocks end with a zero-length block.
    auto skipBlocks = [&] {
        while (pos < n) {
            const size_t size = p[pos++];
            if (size == 0) return true;
            pos += size;
        }
        return false;
    };
    while (pos < n) {
        Block block;
        block.start = pos;
        switch (p[pos]) {
        case 0x21:
            if (pos + 2 >= n) return false;
            block.kind = Block::Extension;
            block.label = p[pos + 1];
            if (!visit(block)) return false;
            pos += 2;
            if (!skipBlocks()) return false;
            break;
        case 0x2c:
            if (pos + 10 >= n) return false;
            block.kind = Block::Image;
            block.flags = pos + 9;
            block.table = pos + 10;
            block.tableSize = tableSize(p[block.flags]);
            if (block.table + block.tableSize >= n) return false;
            if (!visit(block)) return false;
            pos = block.table + block.tableSize + 1; // after the LZW minimum code size
            if (!skipBlocks()) return false;
            break;
        case 0x3b:
            return true;
        default:
            return false;
        }
    }
    return false;
}

Info scan(const Bytes &bytes) {
    Info info;
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    if (n < 13 || !(bytes.startsWith("GIF89a", 6) || bytes.startsWith("GIF87a", 6))) return info;
    info.width = Endian::le16(p + 6);
    info.height = Endian::le16(p + 8);
    if (p[10] & 0x80) {
        info.globalTable = 13;
        info.globalTableSize = std::min(tableSize(p[10]), n - 13);
    }
    Frame pending;
    walk(bytes, [&](const Block &block) {
        const size_t at = block.start;
        if (block.kind == Block::Image) {
            Frame frame = pending;
            frame.left = Endian::le16(p + at + 1);
            frame.top = Endian::le16(p + at + 3);
            frame.width = Endian::le16(p + at + 5);
            frame.height = Endian::le16(p + at + 7);
            frame.interlaced = p[block.flags] & 0x40;
            if (block.tableSize) {
                frame.table = block.table;
                frame.tableSize = block.tableSize;
            }
            frame.data = block.table + block.tableSize;
            if (frame.transparent >= 0) info.hasTransparency = true;
            info.frames.push_back(frame);
            pending = Frame();
        } else if (block.label == 0xF9 && at + 8 <= n && p[at + 2] == 4) {
            const uint8_t packed = p[at + 3];
            pending.disposal = (packed >> 2) & 7;
            pending.delay = Endian::le16(p + at + 4) / 100.0;
            pending.transparent = packed & 1 ? p[at + 6] : -1;
        } else if (block.label == 0xFF && at + 14 <= n && p[at + 2] == 11 && std::memcmp(p + at + 3, "NETSCAPE2.0", 11) == 0) {
            const size_t sub = at + 14;
            if (sub + 4 <= n && p[sub] >= 3 && p[sub + 1] == 1) info.loops = Endian::le16(p + sub + 2);
        }
        return true;
    });
    if (info.width == 0 || info.height == 0) {
        // Some encoders leave the logical screen empty; the frames tell its size.
        for (const Frame &frame : info.frames) {
            info.width = std::max(info.width, frame.left + frame.width);
            info.height = std::max(info.height, frame.top + frame.height);
        }
    }
    return info;
}

namespace {

// Writes decoded color indices to the canvas in the frame's row order, clipped to the canvas.
struct Emitter {
    uint8_t *canvas;
    int canvasWidth, canvasHeight;
    const Frame &frame;
    const uint8_t *palette;
    int entries;
    int col = 0, row = 0, pass = 0;
    bool done = false;

    void put(int index) {
        const int x = frame.left + col, y = frame.top + row;
        if (index != frame.transparent && index < entries && x < canvasWidth && y < canvasHeight) {
            uint8_t *d = canvas + (size_t(y) * canvasWidth + x) * 4;
            std::memcpy(d, palette + index * 3, 3);
            d[3] = 255;
        }
        if (++col == frame.width) {
            col = 0;
            nextRow();
        }
    }
    void nextRow() {
        if (!frame.interlaced) {
            done = ++row >= frame.height;
            return;
        }
        static const int start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
        row += step[pass];
        while (row >= frame.height) {
            if (++pass >= 4) {
                done = true;
                return;
            }
            row = start[pass];
        }
    }
};

// GIF's variable-length LZW. Stops at the end code, at invalid codes or when the data runs out.
void decompress(const uint8_t *data, size_t size, int minCode, Emitter &out) {
    const int clear = 1 << minCode, end = clear + 1;
    uint16_t prefix[4096];
    uint8_t suffix[4096], stack[4100];
    for (int i = 0; i < clear; ++i) suffix[i] = uint8_t(i);
    int codeSize = minCode + 1, next = end + 1, prev = -1;
    uint8_t first = 0;
    uint32_t bits = 0;
    int count = 0;
    size_t pos = 0;
    while (!out.done) {
        while (count < codeSize) {
            if (pos >= size) return;
            bits |= uint32_t(data[pos++]) << count;
            count += 8;
        }
        const int code = int(bits & ((1u << codeSize) - 1));
        bits >>= codeSize;
        count -= codeSize;
        if (code == clear) {
            codeSize = minCode + 1;
            next = end + 1;
            prev = -1;
            continue;
        }
        if (code == end) return;
        if (prev < 0) {
            if (code >= clear) return;
            out.put(code);
            first = uint8_t(code);
            prev = code;
            continue;
        }
        if (code > next || code >= 4096) return;
        int sp = 0, c = code;
        if (code == next) {
            stack[sp++] = first;
            c = prev;
        }
        while (c > end && sp < 4096) {
            stack[sp++] = suffix[c];
            c = prefix[c];
        }
        if (c >= clear) return;
        stack[sp++] = uint8_t(c);
        first = uint8_t(c);
        while (sp > 0 && !out.done) out.put(stack[--sp]);
        if (next < 4096) {
            prefix[next] = uint16_t(prev);
            suffix[next] = first;
            if (++next == 1 << codeSize && codeSize < 12) ++codeSize;
        }
        prev = code;
    }
}

} // namespace

Decoder::Decoder(const Bytes &bytes, Info info) : bytes_(bytes), info_(std::move(info)) {}

void Decoder::dispose(const Frame &frame) {
    if (frame.disposal == 2) {
        const int right = std::min(info_.width, frame.left + frame.width);
        const int bottom = std::min(info_.height, frame.top + frame.height);
        for (int y = frame.top; y < bottom; ++y)
            if (right > frame.left)
                std::memset(canvas_.data() + (size_t(y) * info_.width + frame.left) * 4, 0, size_t(right - frame.left) * 4);
    } else if (frame.disposal == 3 && saved_.size() == canvas_.size()) {
        canvas_.swap(saved_);
    }
}

bool Decoder::decodeInto(const Frame &frame) {
    const uint8_t *p = bytes_.data();
    const size_t n = bytes_.size();
    if (frame.data >= n || frame.width == 0 || frame.height == 0) return frame.data < n;
    const int minCode = p[frame.data];
    if (minCode < 1 || minCode > 11) return false;
    const uint8_t *palette = frame.tableSize ? p + frame.table : info_.globalTableSize ? p + info_.globalTable : nullptr;
    const int entries = int((frame.tableSize ? frame.tableSize : info_.globalTableSize) / 3);
    indices_.clear();
    size_t pos = frame.data + 1;
    while (pos < n) {
        const size_t size = p[pos++];
        if (size == 0) break;
        const size_t take = std::min(size, n - pos);
        indices_.insert(indices_.end(), p + pos, p + pos + take);
        pos += take;
    }
    Emitter out{canvas_.data(), info_.width, info_.height, frame, palette, palette ? entries : 0};
    decompress(indices_.data(), indices_.size(), minCode, out);
    return true;
}

const uint8_t *Decoder::frame(int index) {
    if (index < 0 || index >= int(info_.frames.size()) || info_.width <= 0 || info_.height <= 0) return nullptr;
    const size_t bytes = size_t(info_.width) * size_t(info_.height) * 4;
    if (canvas_.size() == bytes && index == next_ - 1) return canvas_.data();
    if (canvas_.size() != bytes || index < next_) {
        try {
            canvas_.assign(bytes, 0);
        } catch (const std::bad_alloc &) {
            canvas_.clear();
            return nullptr;
        }
        saved_.clear();
        next_ = 0;
    }
    while (next_ <= index) {
        if (next_ > 0) dispose(info_.frames[size_t(next_ - 1)]);
        const Frame &frame = info_.frames[size_t(next_)];
        if (frame.disposal == 3) saved_ = canvas_;
        if (!decodeInto(frame)) {
            canvas_.clear();
            return nullptr;
        }
        ++next_;
    }
    return canvas_.data();
}

} // namespace Gif

namespace CodecImpl {

std::optional<Codec::Header> gifHeader(const Bytes &bytes) {
    const Gif::Info info = Gif::scan(bytes);
    if (info.frames.empty() || tooLarge(uint64_t(info.width), uint64_t(info.height))) return std::nullopt;
    Codec::Header h;
    h.width = info.width;
    h.height = info.height;
    h.frames = int(info.frames.size());
    h.hasAlpha = info.hasTransparency;
    h.format = "GIF";
    return h;
}

Picture gifDecode(const Bytes &bytes, const Codec::DecodeOptions &options, wxString &error) {
    Picture out;
    Gif::Info info = Gif::scan(bytes);
    if (info.frames.empty()) {
        error = K("GIF 파일을 읽을 수 없습니다.");
        return out;
    }
    if (tooLarge(uint64_t(info.width), uint64_t(info.height))) {
        error = K("이미지가 너무 큽니다.");
        return out;
    }
    if (options.frame < 0 || options.frame >= int(info.frames.size())) {
        error = missingFrame(options.frame);
        return out;
    }
    Gif::Decoder decoder(bytes, std::move(info));
    const uint8_t *canvas = decoder.frame(options.frame);
    if (!canvas) {
        error = K("GIF 파일을 읽을 수 없습니다.");
        return out;
    }
    const int width = decoder.info().width, height = decoder.info().height;
    out.image = fromRgba(canvas, width, height, size_t(width) * 4);
    return out;
}

} // namespace CodecImpl
