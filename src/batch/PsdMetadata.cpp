#include "PsdMetadata.h"
#include "BatchOptions.h"
#include "core/Bytes.h"
#include "core/Psd.h"

#include <wx/file.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <set>
#include <utility>
#include <vector>

namespace PsdMetadata {
namespace {

// Adobe Photoshop File Formats Specification, Image Resource IDs.
bool isDescriptive(int id) {
    static const std::set<int> ids = {1001, 1002, 1008, 1009, 1011, 1021, 1028, 1030, 1033, 1034, 1035, 1036, 1040,
                                      1051, 1052, 1054, 1058, 1059, 1060, 1061, 1062, 1071, 1082, 1083, 1084, 1085,
                                      1086, 1087, 8000, 10000};
    return ids.count(id) != 0;
}

std::vector<uint8_t> be32(int64_t value) {
    std::vector<uint8_t> out;
    Endian::putBe32(out, uint32_t(value));
    return out;
}

struct Edit {
    int64_t start, end;
    std::vector<uint8_t> bytes;
};

using Range = std::pair<int64_t, int64_t>;

// Length fields are patched in place while ranges of private metadata are omitted.
// All offsets refer to the input file, including when 16/32-bit layer records live in tagged blocks.
class LayerMetadata {
public:
    LayerMetadata(const Bytes &data, const std::atomic<bool> *cancel) : data_(data), cancel_(cancel) {}
    std::vector<Edit> edits;

    int64_t scan(int64_t start, int64_t end) {
        if (start >= end) return 0;
        const int64_t size = number(start, 4, end), mask = start + 4 + size;
        if (mask > end) throw TViewError(K("PSD 레이어 구간이 잘려 있습니다."));
        int64_t removed = records(start + 4, mask);
        if (removed != 0) patch(start, size - removed);
        if (mask + 4 <= end) {
            const int64_t tags = mask + 4 + number(mask, 4, end);
            if (tags > end) throw TViewError(K("PSD 마스크 구간이 잘려 있습니다."));
            removed += blocks(tags, end, true);
        }
        return removed;
    }

private:
    const Bytes &data_;
    const std::atomic<bool> *cancel_;

    int64_t number(int64_t pos, int bytes, int64_t end) const {
        if (pos < 0 || pos > end - bytes || pos + bytes > int64_t(data_.size()))
            throw TViewError(K("PSD 레이어 메타데이터의 길이를 읽을 수 없습니다."));
        int64_t value = 0;
        for (int i = 0; i < bytes; ++i) value = value << 8 | data_[size_t(pos + i)];
        return value;
    }
    bool tagIs(int64_t pos, const char *tag) const {
        return pos >= 0 && pos + 4 <= int64_t(data_.size()) && std::memcmp(data_.data() + pos, tag, 4) == 0;
    }
    void patch(int64_t offset, int64_t value) { edits.push_back({offset, offset + 4, be32(value)}); }

    int64_t records(int64_t start, int64_t end) {
        if (start == end) return 0;
        const int count = std::abs(int(int16_t(uint16_t(number(start, 2, end)))));
        int64_t pos = start + 2, removed = 0;
        for (int i = 0; i < count; ++i) {
            Batch::checkCancel(cancel_);
            const int64_t channels = number(pos + 16, 2, end);
            const int64_t length = pos + 30 + channels * 6;
            const int64_t extraSize = number(length, 4, end);
            const int64_t extraEnd = length + 4 + extraSize;
            if (extraEnd > end) throw TViewError(K("PSD 레이어 레코드가 잘려 있습니다."));
            if (extraSize > 0) {
                const int64_t blend = length + 8 + number(length + 4, 4, extraEnd);
                const int64_t name = blend + 4 + number(blend, 4, extraEnd);
                const int64_t nameSize = 1 + number(name, 1, extraEnd);
                const int64_t tags = name + (nameSize + 3) / 4 * 4;
                const int64_t cut = blocks(tags, extraEnd, false);
                if (cut != 0) {
                    patch(length, extraSize - cut);
                    removed += cut;
                }
            }
            pos = extraEnd;
        }
        return removed;
    }

    int64_t blocks(int64_t start, int64_t end, bool document) {
        int64_t pos = start, removed = 0;
        while (pos + 12 <= end && (tagIs(pos, "8BIM") || tagIs(pos, "8B64"))) {
            const int64_t size = number(pos + 8, 4, end), body = pos + 12;
            const int64_t next = body + (document ? (size + 3) / 4 * 4 : size);
            if (next > end) break; // Preserve unfamiliar trailing extensions verbatim.
            const int64_t key = pos + 4;
            if (tagIs(key, "Anno")) {
                edits.push_back({pos, next, {}});
                removed += next - pos;
            } else if (tagIs(key, "shmd")) {
                const int64_t cut = metadata(body, body + size);
                if (cut > 0) {
                    patch(pos + 8, size - cut);
                    removed += cut;
                }
            } else if (document && (tagIs(key, "Layr") || tagIs(key, "Lr16") || tagIs(key, "Lr32"))) {
                const int64_t cut = records(body, body + size);
                if (cut > 0) {
                    patch(pos + 8, size - cut);
                    removed += cut;
                }
            }
            pos = next;
        }
        return removed;
    }

    int64_t metadata(int64_t start, int64_t end) {
        const int64_t count = number(start, 4, end);
        std::vector<Range> privateItems;
        int64_t pos = start + 4;
        for (int64_t i = 0; i < count; ++i) {
            const int64_t length = number(pos + 12, 4, end), body = pos + 16, next = body + length;
            if (next > end) throw TViewError(K("PSD 개별 메타데이터 항목이 잘려 있습니다."));
            const int64_t key = pos + 4;
            if (tagIs(pos, "8BIM") && (tagIs(key, "exif") || tagIs(key, "Exif") || tagIs(key, "XMP ") ||
                                       (tagIs(key, "cust") && isTimestamp(body, next))))
                privateItems.push_back({pos, next});
            pos = next;
        }
        if (privateItems.empty()) return 0;
        patch(start, count - int64_t(privateItems.size()));
        int64_t total = 0;
        for (const Range &item : privateItems) total += item.second - item.first;
        // Keep enclosing block alignment unchanged. shmd is length- and count-delimited.
        for (size_t i = 0; i < privateItems.size(); ++i)
            edits.push_back({privateItems[i].first, privateItems[i].second,
                             std::vector<uint8_t>(i == privateItems.size() - 1 ? size_t(total % 4) : 0, 0)});
        return total - total % 4;
    }

    bool isTimestamp(int64_t start, int64_t end) const {
        // Only a single-property Photoshop metadata descriptor is disposable.
        // Custom descriptors can also hold editor or plug-in state.
        static const char signature[] = "\0\0\0\x10\0\0\0\x01\0\0\0\0\0\x08"
                                        "metadata"
                                        "\0\0\0\x01\0\0\0\x09"
                                        "layerTimedoub";
        constexpr int64_t size = sizeof signature - 1;
        const int64_t length = end - start;
        return length >= size + 8 && length <= size + 11 && end <= int64_t(data_.size()) &&
               std::memcmp(data_.data() + start, signature, size_t(size)) == 0;
    }
};

} // namespace

void strip(const wxString &input, const wxString &output, const std::atomic<bool> *cancel) {
    const Bytes data = Bytes::map(input);
    const int64_t count = int64_t(data.size());
    const wxString invalid = K("PSD 메타데이터 구간의 길이나 구조를 읽을 수 없습니다.");
    if (count < 6 || !data.startsWith("8BPS", 4) || data[4] != 0 || data[5] != 1)
        throw TViewError(K("일반 PSD 파일만 메타데이터를 정리할 수 있습니다."));
    const auto layout = Psd::sections(data);
    const auto blocks = layout ? Psd::resources(data, *layout) : std::nullopt;
    if (!blocks) throw TViewError(invalid);
    const int64_t resources = int64_t(layout->resources) - 4; // the section's length field
    std::vector<Range> keep;
    for (const Psd::Resource &block : *blocks) {
        Batch::checkCancel(cancel);
        if (block.signature != "8BIM" || !isDescriptive(block.id)) keep.push_back({int64_t(block.start), int64_t(block.end)});
    }
    const int64_t layerStart = int64_t(layout->layers);
    const int64_t layerEnd = int64_t(layout->layersEnd);
    LayerMetadata layers(data, cancel);
    const int64_t removed = layers.scan(layerStart, layerEnd);

    // Streamed, since documents can be large; the exclusive create never replaces a file.
    wxFile file;
    if (!file.Create(output, false)) throw TViewError(K("PSD 결과 파일을 만들 수 없습니다."));
    auto put = [&](const std::vector<uint8_t> &chunk) {
        if (!chunk.empty() && file.Write(chunk.data(), chunk.size()) != chunk.size())
            throw TViewError(K("PSD 결과 파일을 저장할 수 없습니다."));
    };
    auto copy = [&](int64_t from, int64_t to) {
        while (from < to) {
            Batch::checkCancel(cancel);
            const int64_t next = std::min<int64_t>(from + 4 * 1024 * 1024, to);
            if (file.Write(data.data() + from, size_t(next - from)) != size_t(next - from))
                throw TViewError(K("PSD 결과 파일을 저장할 수 없습니다."));
            from = next;
        }
    };
    copy(0, resources);
    int64_t kept = 0;
    for (const Range &range : keep) kept += range.second - range.first;
    put(be32(kept));
    for (const Range &range : keep) copy(range.first, range.second);
    put(be32(layerEnd - layerStart - removed));
    std::vector<Edit> edits = layers.edits;
    std::stable_sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return a.start < b.start; });
    int64_t pos = layerStart;
    for (const Edit &edit : edits) {
        copy(pos, edit.start);
        put(edit.bytes);
        pos = edit.end;
    }
    copy(pos, count);
    if (!file.Close()) throw TViewError(K("PSD 결과 파일을 저장할 수 없습니다."));
}

} // namespace PsdMetadata
