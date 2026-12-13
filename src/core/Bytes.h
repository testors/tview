#pragma once

#include <wx/string.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// A read-only view of a file's bytes (memory-mapped) or of bytes in memory. Copies share the data.
// Keep mappings short-lived on Windows, where a mapped file cannot be deleted or renamed.
class Bytes {
public:
    Bytes() = default;
    explicit Bytes(std::vector<uint8_t> data);
    // Maps `path`; throws TViewError when the file cannot be read. An empty file gives empty bytes.
    static Bytes map(const wxString &path);
    // The first `limit` bytes of a file, read without mapping; throws TViewError.
    static Bytes head(const wxString &path, size_t limit);

    const uint8_t *data() const { return data_; }
    size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    uint8_t operator[](size_t i) const { return data_[i]; }
    bool startsWith(const char *prefix, size_t length) const;
    Bytes slice(size_t offset, size_t length) const;
    // An owning copy in memory, safe to keep after the file changes.
    Bytes detached() const;
    std::vector<uint8_t> vector() const { return std::vector<uint8_t>(data_, data_ + size_); }

private:
    const uint8_t *data_ = nullptr;
    size_t size_ = 0;
    std::shared_ptr<const void> owner_;
};

// Big- and little-endian reads from unaligned bytes.
namespace Endian {
inline uint16_t be16(const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); }
inline uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
inline uint64_t be64(const uint8_t *p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }
inline uint16_t le16(const uint8_t *p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t le24(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16; }
inline uint32_t le32(const uint8_t *p) { return le24(p) | uint32_t(p[3]) << 24; }
inline void putBe16(std::vector<uint8_t> &out, uint16_t v) { out.push_back(uint8_t(v >> 8)); out.push_back(uint8_t(v)); }
inline void putBe32(std::vector<uint8_t> &out, uint32_t v) { putBe16(out, uint16_t(v >> 16)); putBe16(out, uint16_t(v)); }
inline void putLe16(std::vector<uint8_t> &out, uint16_t v) { out.push_back(uint8_t(v)); out.push_back(uint8_t(v >> 8)); }
inline void putLe32(std::vector<uint8_t> &out, uint32_t v) { putLe16(out, uint16_t(v)); putLe16(out, uint16_t(v >> 16)); }
} // namespace Endian
