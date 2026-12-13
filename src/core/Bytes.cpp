#include "Bytes.h"
#include "Errors.h"
#include "Text.h"

#include <wx/file.h>
#include <cstring>

#ifdef __WINDOWS__
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

Bytes::Bytes(std::vector<uint8_t> data) {
    auto owned = std::make_shared<std::vector<uint8_t>>(std::move(data));
    data_ = owned->data();
    size_ = owned->size();
    owner_ = owned;
}

namespace {
[[noreturn]] void unreadable(const wxString &path) {
    throw TViewError(wxString::Format(K("‘%s’ 파일을 읽을 수 없습니다."), Text::lastComponent(path)));
}

#ifdef __WINDOWS__
struct Mapping {
    HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
    const void *view = nullptr;
    ~Mapping() {
        if (view) UnmapViewOfFile(view);
        if (map) CloseHandle(map);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
};
#else
struct Mapping {
    void *view = MAP_FAILED;
    size_t size = 0;
    ~Mapping() {
        if (view != MAP_FAILED) munmap(view, size);
    }
};
#endif
} // namespace

Bytes Bytes::map(const wxString &path) {
    Bytes out;
#ifdef __WINDOWS__
    auto mapping = std::make_shared<Mapping>();
    mapping->file = CreateFileW(path.wc_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (mapping->file == INVALID_HANDLE_VALUE) unreadable(path);
    LARGE_INTEGER size;
    if (!GetFileSizeEx(mapping->file, &size)) unreadable(path);
    if (size.QuadPart == 0) return out;
    mapping->map = CreateFileMappingW(mapping->file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping->map) unreadable(path);
    mapping->view = MapViewOfFile(mapping->map, FILE_MAP_READ, 0, 0, 0);
    if (!mapping->view) unreadable(path);
    out.data_ = static_cast<const uint8_t *>(mapping->view);
    out.size_ = size_t(size.QuadPart);
    out.owner_ = mapping;
#else
    const int fd = ::open(path.fn_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) unreadable(path);
    struct stat info {};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        ::close(fd);
        unreadable(path);
    }
    if (info.st_size == 0) {
        ::close(fd);
        return out;
    }
    auto mapping = std::make_shared<Mapping>();
    mapping->size = size_t(info.st_size);
    mapping->view = mmap(nullptr, mapping->size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (mapping->view == MAP_FAILED) unreadable(path);
    out.data_ = static_cast<const uint8_t *>(mapping->view);
    out.size_ = mapping->size;
    out.owner_ = mapping;
#endif
    return out;
}

Bytes Bytes::head(const wxString &path, size_t limit) {
    wxFile file;
    if (!wxFile::Exists(path) || !file.Open(path)) unreadable(path);
    const wxFileOffset length = file.Length();
    std::vector<uint8_t> data(size_t(std::min<wxFileOffset>(length < 0 ? 0 : length, wxFileOffset(limit))));
    if (!data.empty() && file.Read(data.data(), data.size()) != ssize_t(data.size())) unreadable(path);
    return Bytes(std::move(data));
}

bool Bytes::startsWith(const char *prefix, size_t length) const {
    return size_ >= length && std::memcmp(data_, prefix, length) == 0;
}

Bytes Bytes::slice(size_t offset, size_t length) const {
    Bytes out;
    if (offset > size_) return out;
    out.data_ = data_ + offset;
    out.size_ = std::min(length, size_ - offset);
    out.owner_ = owner_;
    return out;
}

Bytes Bytes::detached() const { return Bytes(vector()); }
