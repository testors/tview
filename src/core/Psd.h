#pragma once

#include "Bytes.h"

#include <wx/string.h>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Reads the merged (composite) image of a Photoshop PSD or PSB document.
namespace Psd {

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

// The composite as straight 8-bit RGBA rows (alpha 255 without an alpha channel), unmatted from white.
// Empty on failure with `error` set.
std::vector<uint8_t> read(const Bytes &bytes, Info &info, wxString *error = nullptr);

} // namespace Psd
