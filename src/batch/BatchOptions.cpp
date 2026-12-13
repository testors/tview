#include "BatchOptions.h"
#include "HeifEncoder.h"

#include <algorithm>
#include <cmath>

const std::vector<BatchFormat> &BatchFormat::all() {
    static const std::vector<BatchFormat> list = {Jpeg, Png, Heic, Tiff, Gif, Avif};
    return list;
}

const std::vector<BatchFormat> &BatchFormat::available() {
    static const std::vector<BatchFormat> list = [] {
        std::vector<BatchFormat> result;
        for (const BatchFormat format : all()) {
            // JPEG, PNG, TIFF and GIF have encoders in every build; HEIC and AVIF need libheif plug-ins.
            if ((format != Heic && format != Avif) || HeifEncoder::canEncode(format)) result.push_back(format);
        }
        return result;
    }();
    return list;
}

bool BatchFormat::isAvailable(BatchFormat format) {
    const auto &list = available();
    return std::find_if(list.begin(), list.end(), [&](BatchFormat f) { return f == format; }) != list.end();
}

wxString BatchFormat::name() const {
    switch (value_) {
    case Jpeg: return "JPEG";
    case Png: return "PNG";
    case Heic: return "HEIC";
    case Tiff: return "TIFF";
    case Gif: return "GIF";
    case Avif: return "AVIF";
    }
    return {};
}

wxString BatchFormat::fileExtension() const { return value_ == Jpeg ? wxString("jpg") : name().Lower(); }

std::vector<wxString> BatchOptions::resizeLabels() {
    return {K("원본 크기"), K("긴 변"), K("가로"), K("세로")};
}

std::vector<wxString> BatchOptions::rotationLabels() {
    return {K("회전 안 함"), K("오른쪽 90°"), K("왼쪽 90°"), K("180°")};
}

wxSize BatchOptions::outputSize(wxSize size) const {
    const double w = swapsAxes() ? size.GetHeight() : size.GetWidth(), h = swapsAxes() ? size.GetWidth() : size.GetHeight();
    if (w <= 0 || h <= 0) throw TViewError(K("이미지 크기를 읽을 수 없습니다."));
    if (resize == Resize::original) return wxSize(int(w), int(h));
    if (pixels <= 0) throw TViewError(K("크기를 1픽셀 이상으로 입력하세요."));
    const double edge = resize == Resize::width ? w : resize == Resize::height ? h : std::max(w, h);
    const double scale = shrinkOnly ? std::min(1.0, pixels / edge) : pixels / edge;
    const double ow = std::max(1.0, std::round(w * scale)), oh = std::max(1.0, std::round(h * scale));
    // Bound enlarged bitmap allocations, including extreme aspect ratios.
    if (scale > 1 && ow * oh > 100'000'000)
        throw TViewError(K("확대 결과가 1억 픽셀을 넘습니다. 더 작은 크기를 선택하세요."));
    return wxSize(int(ow), int(oh));
}
