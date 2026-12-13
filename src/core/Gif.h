#pragma once

#include "Bytes.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

// GIF files: the block structure (shared with the transparent-palette cleanup), frame layout and timing,
// and a decoder that composites frames with their disposal methods.
namespace Gif {

struct Block {
    enum Kind { Extension, Image } kind = Extension;
    size_t start = 0;     // the introducer: 0x21 for an extension, 0x2C for an image
    uint8_t label = 0;    // extension label (0xF9 graphic control, 0xFF application, 0x01 plain text)
    size_t flags = 0;     // image: offset of the image descriptor's packed flags
    size_t table = 0;     // image: offset of the local color table, right after the descriptor
    size_t tableSize = 0; // image: bytes in the local color table, 0 when it uses the global one
};

// Bytes in a color table described by packed flags.
size_t tableSize(uint8_t flags);
// Visits extensions and images in file order. Returns true when the trailer is reached; false when
// the data is not a GIF, is malformed or truncated, or `visit` returns false.
bool walk(const Bytes &bytes, const std::function<bool(const Block &)> &visit);

struct Frame {
    int left = 0, top = 0, width = 0, height = 0;
    bool interlaced = false;
    size_t table = 0, tableSize = 0; // local color table, if any
    size_t data = 0;                 // the LZW minimum code size, then data sub-blocks
    int transparent = -1;            // transparent color index
    int disposal = 0;                // 2 clears to transparent, 3 restores the previous canvas
    double delay = 0;                // seconds as stored
};

struct Info {
    int width = 0, height = 0; // logical screen
    size_t globalTable = 0, globalTableSize = 0;
    int loops = 1; // NETSCAPE loop count: absent plays once, 0 forever
    std::vector<Frame> frames;
    bool hasTransparency = false;
};
// Layout and timing without decoding pixels. A truncated file keeps the frames before the damage.
Info scan(const Bytes &bytes);

// Composites frames onto a straight RGBA canvas (transparent at first); going back restarts.
class Decoder {
public:
    Decoder(const Bytes &bytes, Info info);
    const Info &info() const { return info_; }
    // The canvas after frame `index`, width × height × 4 bytes; null when the frame cannot be read.
    const uint8_t *frame(int index);

private:
    Bytes bytes_;
    Info info_;
    std::vector<uint8_t> canvas_, saved_, indices_;
    int next_ = 0;
    bool decodeInto(const Frame &frame);
    void dispose(const Frame &frame);
};

} // namespace Gif
