#include "GifTransparency.h"
#include "BatchFiles.h"
#include "BatchOptions.h"
#include "core/Gif.h"
#include "core/Text.h"

#include <optional>

namespace GifTransparency {

void write(const wxString &input, const wxString &output, const std::atomic<bool> *cancel) {
    Bytes data;
    try {
        data = Bytes(BatchFiles::read(input));
    } catch (const TViewError &) {
        throw TViewError(K("GIF 파일을 읽을 수 없습니다."));
    }
    const wxString invalid = K("GIF 색상표 또는 프레임 구조를 읽을 수 없습니다.");
    const size_t count = data.size();
    if (count < 13) throw TViewError(invalid);
    const uint8_t *p = data.data();
    const uint8_t globalFlags = p[10];
    const size_t globalSize = Gif::tableSize(globalFlags);
    size_t copied = 0;
    std::vector<uint8_t> result;
    auto append = [&](size_t from, size_t to) { result.insert(result.end(), p + from, p + to); };
    std::optional<uint8_t> transparent;
    const bool complete = Gif::walk(data, [&](const Gif::Block &block) {
        Batch::checkCancel(cancel);
        if (block.kind == Gif::Block::Extension) {
            if (block.label == 0xf9) {
                if (block.start + 8 > count || p[block.start + 2] != 4) return false;
                transparent = p[block.start + 3] & 1 ? std::optional<uint8_t>(p[block.start + 6]) : std::nullopt;
            } else if (block.label == 0x01) {
                transparent.reset(); // Plain-text rendering consumes the GCE.
            }
            return true;
        }
        const size_t flags = block.flags, local = block.tableSize;
        if (transparent) {
            const size_t start = local == 0 ? 13 : block.table, size = local == 0 ? globalSize : local;
            const size_t rgb = start + 3 * size_t(*transparent);
            if (rgb + 3 > start + size) return false;
            if (p[rgb] || p[rgb + 1] || p[rgb + 2]) {
                if (local == 0) {
                    // Give the frame its own copy of the global table with the hidden color cleared.
                    append(copied, flags);
                    result.push_back(uint8_t((p[flags] & 0x78) | 0x80 | (globalFlags & 7)));
                    append(start, rgb);
                } else {
                    append(copied, rgb);
                }
                result.insert(result.end(), 3, 0);
                if (local == 0) {
                    append(rgb + 3, start + size);
                    copied = block.table;
                } else {
                    copied = rgb + 3;
                }
            }
        }
        transparent.reset();
        return true;
    });
    if (!complete) throw TViewError(invalid);
    if (copied != 0) append(copied, count);
    const bool same = Text::samePath(Text::cleanPath(input), Text::cleanPath(output));
    if (copied == 0 && same) return;
    BatchFiles::write(output, copied == 0 ? data.vector() : result, same);
}

} // namespace GifTransparency
