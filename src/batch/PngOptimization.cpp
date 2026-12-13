#include "PngOptimization.h"
#include "BatchFiles.h"
#include "BatchOptions.h"
#include "core/Text.h"

#include <cstdlib>
#include <memory>

// lodepng's C++ wrapper is not compiled into the C library.
#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include "CPNG.h"
}

namespace PngOptimization {

void write(const wxString &input, const wxString &output, bool clearTransparentRGB, bool quantize, const std::atomic<bool> *cancel) {
    // Read everything first: `output` may replace `input`.
    std::vector<uint8_t> source;
    try {
        source = BatchFiles::read(input);
    } catch (const TViewError &) {
        throw TViewError(K("PNG 파일을 읽을 수 없습니다."));
    }
    uint8_t *bytes = nullptr;
    size_t count = 0;
    const unsigned error = tv_optimize_png(source.data(), source.size(), clearTransparentRGB, quantize, &bytes, &count);
    const std::unique_ptr<uint8_t, void (*)(void *)> owned(bytes, std::free);
    if (error) throw TViewError(K("PNG 최적화 — ") + wxString::FromUTF8(tv_png_error(error)));
    Batch::checkCancel(cancel);
    const bool same = Text::samePath(Text::cleanPath(input), Text::cleanPath(output));
    // A null result means the original is already the best candidate.
    if (!bytes && same) return;
    BatchFiles::write(output, bytes ? std::vector<uint8_t>(bytes, bytes + count) : source, same);
}

} // namespace PngOptimization
