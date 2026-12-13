#include "Housekeeping.h"
#include "Bytes.h"
#include "Errors.h"
#include "FileOps.h"
#include "Text.h"

#include <wx/dir.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/stdpaths.h>
#include <algorithm>
#include <array>
#include <vector>

namespace {
wxDateTime modified(const wxString &path) {
    wxDateTime time;
    wxFileName(path).GetTimes(nullptr, &time, nullptr);
    return time;
}

std::vector<wxString> children(const wxString &folder, int kinds, const wxString &pattern = {}) {
    std::vector<wxString> out;
    wxDir dir(folder);
    if (!dir.IsOpened()) return out;
    wxString name;
    for (bool more = dir.GetFirst(&name, pattern, kinds | wxDIR_HIDDEN); more; more = dir.GetNext(&name))
        out.push_back(Text::joinPath(folder, name));
    return out;
}

// SHA-256 of a byte range, for content-addressed wallpaper copies.
class Sha256 {
public:
    static std::string hex12(const uint8_t *data, size_t size) {
        Sha256 h;
        h.update(data, size);
        const auto digest = h.finish();
        static const char *digits = "0123456789abcdef";
        std::string out;
        for (int i = 0; i < 12; ++i) {
            out += digits[digest[size_t(i)] >> 4];
            out += digits[digest[size_t(i)] & 15];
        }
        return out;
    }

private:
    uint32_t state_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block_[64];
    size_t used_ = 0;
    uint64_t length_ = 0;

    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void compress(const uint8_t *chunk) {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
            0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
            0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
            0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
            0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
            0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) w[i] = Endian::be32(chunk + 4 * i);
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3], e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
        state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
    }
    void update(const uint8_t *data, size_t size) {
        length_ += size;
        while (size > 0) {
            const size_t take = std::min(size, 64 - used_);
            std::copy(data, data + take, block_ + used_);
            used_ += take;
            data += take;
            size -= take;
            if (used_ == 64) {
                compress(block_);
                used_ = 0;
            }
        }
    }
    std::array<uint8_t, 32> finish() {
        const uint64_t bits = length_ * 8;
        const uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (used_ != 56) update(&zero, 1);
        uint8_t tail[8];
        for (int i = 0; i < 8; ++i) tail[i] = uint8_t(bits >> (56 - 8 * i));
        update(tail, 8);
        std::array<uint8_t, 32> out{};
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j) out[size_t(4 * i + j)] = uint8_t(state_[i] >> (24 - 8 * j));
        return out;
    }
};
} // namespace

namespace TemporaryFiles {

void purge(const wxString &folder, long ageSeconds, const wxDateTime &now) {
    wxLogNull quiet; // best effort; nothing to tell the user
    const wxString root = folder.empty() ? wxFileName::GetTempDir() : folder;
    for (const wxString &item : children(root, wxDIR_DIRS, "TView-*")) {
        if (wxFileName(item).IsDirReadable() == false) continue;
        wxDateTime latest = modified(item);
        for (const wxString &child : children(item, wxDIR_FILES | wxDIR_DIRS)) {
            const wxDateTime time = modified(child);
            if (time.IsValid() && (!latest.IsValid() || time > latest)) latest = time;
        }
        if (latest.IsValid() && (now - latest).GetSeconds().ToLong() > ageSeconds) wxFileName::Rmdir(item, wxPATH_RMDIR_RECURSIVE);
    }
}

} // namespace TemporaryFiles

namespace Wallpapers {

wxString folder() { return Text::joinPath(wxStandardPaths::Get().GetUserDataDir(), "Wallpapers"); }

static void touch(const wxString &path) {
    const wxDateTime now = wxDateTime::Now();
    wxFileName(path).SetTimes(&now, &now, nullptr);
}

wxString store(const wxString &file, const wxString &rootPath) {
    wxLogNull quiet; // best effort; nothing to tell the user
    const wxString root = rootPath.empty() ? folder() : rootPath;
    const Bytes bytes = Bytes::map(file);
    const wxString digest = Sha256::hex12(bytes.data(), bytes.size());
    const wxString target = Text::joinPath(Text::joinPath(root, digest), Text::sanitizeFileName(Text::lastComponent(file)));
    if (wxFileName::FileExists(target)) {
        touch(target);
        return target;
    }
    if (!wxFileName::Mkdir(Text::parentFolder(target), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL))
        throw TViewError(K("바탕 화면 이미지 폴더를 만들 수 없습니다."));
    try {
        FileOps::exclusiveWrite(target, bytes.data(), bytes.size());
    } catch (const FileExistsError &) {
    }
    touch(target);
    return target;
}

void prune(const wxString &rootPath, int keep, const std::set<wxString> &inUse) {
    wxLogNull quiet; // best effort; nothing to tell the user
    const wxString root = rootPath.empty() ? folder() : rootPath;
    std::vector<std::pair<wxDateTime, wxString>> folders;
    for (const wxString &item : children(root, wxDIR_DIRS)) {
        // store() refreshes the copy's own time when it is set again, so the copy decides recency.
        wxDateTime latest;
        for (const wxString &child : children(item, wxDIR_FILES)) {
            const wxDateTime time = modified(child);
            if (time.IsValid() && (!latest.IsValid() || time > latest)) latest = time;
        }
        if (!latest.IsValid()) latest = modified(item);
        folders.push_back({latest, Text::cleanPath(item)});
    }
    std::sort(folders.begin(), folders.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (size_t i = size_t(std::max(0, keep)); i < folders.size(); ++i) {
        const wxString prefix = Text::pathKey(folders[i].second + wxFileName::GetPathSeparator());
        const bool used = std::any_of(inUse.begin(), inUse.end(), [&](const wxString &path) {
            return Text::pathKey(Text::cleanPath(path)).StartsWith(prefix);
        });
        if (!used) wxFileName::Rmdir(folders[i].second, wxPATH_RMDIR_RECURSIVE);
    }
}

} // namespace Wallpapers
