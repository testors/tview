#include "TransparentPixels.h"
#include "BatchOptions.h"

namespace TransparentPixels {

wxImage clear(const wxImage &image, const std::atomic<bool> *cancel) {
    if (!image.IsOk() || (!image.HasAlpha() && !image.HasMask())) return image;
    wxImage out = image.Copy();
    if (!out.HasAlpha()) out.InitAlpha();
    const size_t count = size_t(out.GetWidth()) * size_t(out.GetHeight());
    uint8_t *rgb = out.GetData();
    const uint8_t *alpha = out.GetAlpha();
    for (size_t i = 0; i < count; ++i) {
        if (i % 65536 == 0) Batch::checkCancel(cancel);
        if (alpha[i] == 0) rgb[3 * i] = rgb[3 * i + 1] = rgb[3 * i + 2] = 0;
    }
    return out;
}

} // namespace TransparentPixels
