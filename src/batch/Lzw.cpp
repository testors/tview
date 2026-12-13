#include "Lzw.h"

#include <algorithm>

namespace Lzw {
namespace {

// String table keyed by (prefix code, next byte): open addressing with double hashing, as in compress(1).
class Table {
public:
    Table(int size, int shift) : keys_(size_t(size), -1), codes_(size_t(size)), size_(size), shift_(shift) {}
    void clear() { std::fill(keys_.begin(), keys_.end(), -1); }
    // The code of prefix + byte, or the free slot to insert it into.
    bool find(int prefix, int byte, int &slot, int &code) const {
        const int32_t key = int32_t(byte) << 12 | prefix;
        int i = (byte << shift_) ^ prefix;
        const int step = i == 0 ? 1 : size_ - i;
        while (keys_[size_t(i)] != -1) {
            if (keys_[size_t(i)] == key) {
                code = codes_[size_t(i)];
                return true;
            }
            if ((i -= step) < 0) i += size_;
        }
        slot = i;
        return false;
    }
    void insert(int slot, int prefix, int byte, int code) {
        keys_[size_t(slot)] = int32_t(byte) << 12 | prefix;
        codes_[size_t(slot)] = uint16_t(code);
    }

private:
    std::vector<int32_t> keys_;
    std::vector<uint16_t> codes_;
    int size_, shift_;
};

struct LsbFirst {
    std::vector<uint8_t> out;
    uint32_t bits = 0;
    int count = 0;
    void put(int code, int width) {
        bits |= uint32_t(code) << count;
        count += width;
        for (; count >= 8; count -= 8, bits >>= 8) out.push_back(uint8_t(bits & 0xff));
    }
    void flush() {
        if (count > 0) out.push_back(uint8_t(bits & 0xff));
    }
};

struct MsbFirst {
    std::vector<uint8_t> out;
    uint32_t bits = 0;
    int count = 0;
    void put(int code, int width) {
        bits = bits << width | uint32_t(code);
        count += width;
        for (; count >= 8; count -= 8) out.push_back(uint8_t((bits >> (count - 8)) & 0xff));
        bits &= (1u << count) - 1;
    }
    void flush() {
        if (count > 0) out.push_back(uint8_t((bits << (8 - count)) & 0xff));
    }
};

} // namespace

std::vector<uint8_t> gif(const uint8_t *data, size_t count, int minCodeSize) {
    const int clear = 1 << minCodeSize, end = clear + 1;
    int width = minCodeSize + 1, next = clear + 2;
    Table table(5003, 4);
    LsbFirst out;
    out.out.reserve(std::min<size_t>(count / 2 + 16, size_t(1) << 26));
    out.put(clear, width);
    if (count > 0) {
        int prefix = data[0];
        for (size_t i = 1; i < count; ++i) {
            const int byte = data[i];
            int slot = 0, code = 0;
            if (table.find(prefix, byte, slot, code)) {
                prefix = code;
                continue;
            }
            out.put(prefix, width);
            table.insert(slot, prefix, byte, next++);
            if (next == 4096) {
                out.put(clear, width);
                table.clear();
                width = minCodeSize + 1;
                next = clear + 2;
            } else if (next > 1 << width) {
                ++width;
            }
            prefix = byte;
        }
        out.put(prefix, width);
        // Decoders add a table entry for the last code too, and may read the end code one bit wider.
        if (next == 1 << width && width < 12) ++width;
    }
    out.put(end, width);
    out.flush();
    return std::move(out.out);
}

std::vector<uint8_t> tiff(const uint8_t *data, size_t count) {
    constexpr int clear = 256, end = 257, first = 258, full = 4094;
    int width = 9, maxCode = 511, next = first;
    Table table(9001, 5);
    MsbFirst out;
    out.out.reserve(std::min<size_t>(count / 2 + 16, size_t(1) << 26));
    out.put(clear, width);
    if (count > 0) {
        int prefix = data[0];
        for (size_t i = 1; i < count; ++i) {
            const int byte = data[i];
            int slot = 0, code = 0;
            if (table.find(prefix, byte, slot, code)) {
                prefix = code;
                continue;
            }
            out.put(prefix, width);
            table.insert(slot, prefix, byte, next++);
            prefix = byte;
            // TIFF widens codes one entry earlier than GIF ("early change").
            if (next == full) {
                table.clear();
                out.put(clear, width);
                width = 9;
                maxCode = 511;
                next = first;
            } else if (next > maxCode) {
                maxCode = (1 << ++width) - 1;
            }
        }
        out.put(prefix, width);
        if (++next == full) {
            out.put(clear, width);
            width = 9;
        } else if (next > maxCode) {
            ++width;
        }
    }
    out.put(end, width);
    out.flush();
    return std::move(out.out);
}

} // namespace Lzw
