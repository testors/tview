#pragma once

#include "Bytes.h"
#include "TaskQueue.h"

#include <wx/gdicmn.h>
#include <wx/image.h>
#include <wx/string.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Reads Photoshop PSD and PSB documents: merged composites, layer metadata and recompositing.
namespace Psd {

constexpr uint32_t fourCC(const char (&s)[5]) {
    return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 | uint32_t(uint8_t(s[3]));
}

namespace Blend {
constexpr uint32_t passThrough = fourCC("pass");
constexpr uint32_t normal = fourCC("norm");
constexpr uint32_t dissolve = fourCC("diss");
constexpr uint32_t darken = fourCC("dark");
constexpr uint32_t multiply = fourCC("mul ");
constexpr uint32_t colorBurn = fourCC("idiv");
constexpr uint32_t linearBurn = fourCC("lbrn");
constexpr uint32_t darkerColor = fourCC("dkCl");
constexpr uint32_t lighten = fourCC("lite");
constexpr uint32_t screen = fourCC("scrn");
constexpr uint32_t colorDodge = fourCC("div ");
constexpr uint32_t linearDodge = fourCC("lddg");
constexpr uint32_t lighterColor = fourCC("lgCl");
constexpr uint32_t overlay = fourCC("over");
constexpr uint32_t softLight = fourCC("sLit");
constexpr uint32_t hardLight = fourCC("hLit");
constexpr uint32_t vividLight = fourCC("vLit");
constexpr uint32_t linearLight = fourCC("lLit");
constexpr uint32_t pinLight = fourCC("pLit");
constexpr uint32_t hardMix = fourCC("hMix");
constexpr uint32_t difference = fourCC("diff");
constexpr uint32_t exclusion = fourCC("smud");
constexpr uint32_t subtract = fourCC("fsub");
constexpr uint32_t divide = fourCC("fdiv");
constexpr uint32_t hue = fourCC("hue ");
constexpr uint32_t saturation = fourCC("sat ");
constexpr uint32_t color = fourCC("colr");
constexpr uint32_t luminosity = fourCC("lum ");
} // namespace Blend

// Korean Photoshop display name for a blend mode FourCC.
wxString blendModeName(uint32_t blend);

struct Info {
    int width = 0, height = 0;
    int channels = 0;
    int depth = 0;
    int mode = 0;
    bool psb = false;
    bool hasAlpha = false;
};
std::optional<Info> probe(const Bytes &bytes);

// Where the sections of a PSD or PSB file are. Every offset lies within the file.
struct Sections {
    bool psb = false;
    uint64_t colorMode = 0, colorModeSize = 0; // color mode data (the palette of indexed images)
    uint64_t resources = 0, resourcesEnd = 0;  // image resource blocks, after the section's length field
    uint64_t layers = 0, layersEnd = 0;        // layer and mask information, after its length field
    uint64_t imageData = 0;                    // the merged image: compression, then pixel data
};
std::optional<Sections> sections(const Bytes &bytes);

// One image resource block: its signature ("8BIM" for Photoshop's own), id and payload.
struct Resource {
    std::string signature;
    int id = 0;
    uint64_t start = 0, end = 0; // the whole block, padding included
    uint64_t data = 0, size = 0; // the payload
};
// The blocks of the image resource section; nothing when a block runs past the section.
std::optional<std::vector<Resource>> resources(const Bytes &bytes, const Sections &sections);
// The embedded ICC profile (resource 1039), empty when there is none.
Bytes iccProfile(const Bytes &bytes);
// Whether Photoshop saved a real merged composite (resource 1057; true when absent).
bool hasRealMergedData(const Bytes &bytes);
// Quick check (no pixel decoding) for whether the document has any layers.
bool hasLayers(const Bytes &bytes);

// The composite as straight 8-bit RGBA rows (alpha 255 without an alpha channel), unmatted from white.
// Empty on failure with `error` set.
std::vector<uint8_t> read(const Bytes &bytes, Info &info, wxString *error = nullptr);

// ---- Layers and recompositing

struct ChannelSlice {
    int16_t id = 0;      // 0=R/Gray/C, 1=G/M, 2=B/Y, 3=K, -1=Alpha, -2=UserMask, -3=RealUserMask
    uint64_t offset = 0; // byte offset in the file where the 2-byte compression + payload begins
    uint64_t length = 0; // total byte length of the channel data
};

struct Mask {
    wxRect bounds;
    uint8_t defaultColor = 255; // 0 or 255 outside `bounds`
    uint8_t density = 255;      // 0..255 from mask parameters
    bool disabled = false;
    bool invert = false;
    bool fromOtherData = false; // bit 3: Photoshop pre-rendered vector/other mask into channel -2
    bool hasRealMask = false;   // channel -3 is present (channel -2 is combined user + vector)
    bool hasFeather = false;    // live mask feather > 0
};

struct SolidColor {
    uint8_t r = 0, g = 0, b = 0;
};

struct Layer {
    enum class Kind { pixel, group, adjustment, fill };

    wxString name;
    int parent = -1; // index of enclosing group in Document::layers, or -1
    int depth = 0;
    Kind kind = Kind::pixel;
    wxRect bounds;
    uint32_t blend = Blend::normal;
    uint8_t opacity = 255;
    uint8_t fill = 255;
    bool hidden = false;
    bool clipped = false;
    bool initiallyOpen = true;
    bool blendClippedAsGroup = true;

    // Non-reproducible feature indicators.
    bool effects = false;
    bool blendIf = false;
    bool knockout = false;
    bool unrenderedVectorMask = false;
    wxString detail;

    std::optional<Mask> mask;
    std::optional<SolidColor> solidFill;
    std::vector<ChannelSlice> channels;

    bool hasUnsupported(int docMode, int docDepth) const;
    wxString unsupportedReason(int docMode, int docDepth) const;
};

struct Document {
    Info info;
    std::vector<uint8_t> icc;
    std::vector<uint8_t> palette;
    std::vector<Layer> layers; // UI order: top-to-bottom
    bool hasRealMergedData = true;

    std::vector<bool> defaultVisibility() const;
    std::vector<bool> effectiveVisibility(const std::vector<bool> &visible) const;
    // Hierarchical path keys ("Group/Layer") for cross-file visibility sync.
    std::vector<wxString> pathKeys() const;
};

// Parses document header, ICC profile and layer records without decompressing pixels.
std::optional<Document> parse(const Bytes &bytes);

// Decoded, document-cropped, scaled layer pixels & masks cached across visibility toggles.
class LayerCache {
public:
    explicit LayerCache(size_t memoryLimit = 128u * 1024 * 1024);
    ~LayerCache();
    LayerCache(const LayerCache &) = delete;
    LayerCache &operator=(const LayerCache &) = delete;

    void clear();
    size_t memoryUsage() const;
    bool hasAllNeeded(const Document &doc, const std::vector<bool> &visible, int longestEdge) const;

    struct Impl;
    Impl *impl() const { return impl_.get(); }

private:
    std::unique_ptr<Impl> impl_;
};

struct Composite {
    wxImage image;
    std::vector<wxString> ignored; // summary items shown in the "근사치" tooltip
    bool cancelled = false;
};

// Composites the document with `visible` at `longestEdge` (0 = full resolution).
// `bytes` may be empty when `cache` already holds every needed layer at the target size.
Composite compose(const Bytes &bytes, const Document &doc, const std::vector<bool> &visible, int longestEdge,
                  LayerCache *cache = nullptr, const CancelToken &cancel = nullptr);

} // namespace Psd
