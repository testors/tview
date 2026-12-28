#include "Album.h"
#include "Codec.h"
#include "Errors.h"
#include "Formats.h"
#include "Frames.h"
#include "Psd.h"
#include "Text.h"

#include <wx/datetime.h>
#include <wx/dir.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <archive.h>
#include <archive_entry.h>
#include <algorithm>
#include <cmath>
#include <list>
#include <set>

// ---- Pages and sizes

Page Page::local(const wxString &path) {
    const wxFileName name(path);
    Page page;
    page.name = name.GetFullName();
    page.file = Text::cleanPath(path);
    const wxULongLong size = name.GetSize();
    page.bytes = size == wxInvalidSize ? 0 : (long long)size.GetValue();
    wxDateTime modified;
    if (name.GetTimes(nullptr, &modified, nullptr) && modified.IsValid()) page.modified = modified.GetTicks();
    return page;
}

size_t PageHash::operator()(const Page &page) const {
    const std::hash<std::wstring> text;
    size_t h = text(page.name.ToStdWstring());
    h = h * 31 + text(page.file.ToStdWstring());
    h = h * 31 + std::hash<long long>()(page.entry * 1000003LL + page.bytes);
    return h * 31 + std::hash<long long>()(page.modified);
}

int DecodeSize::longestEdge(double w, double h) const {
    w = std::max(1.0, w);
    h = std::max(1.0, h);
    const double edge = std::max(w, h);
    const double native = std::min(1.0, std::sqrt(32000000.0 / (w * h)));
    double f = native;
    switch (kind) {
    case Original: f = native; break;
    case Fitting: f = std::min(width / w, height / h); break;
    case Scale: f = factor; break;
    case Thumbnail: f = double(pixels) / edge; break;
    }
    const int full = int(edge * native);
    const double wanted = std::ceil(edge * std::min(native, f));
    return std::max(1, std::min(full, int(std::min(wanted, double(full)))));
}

wxString pageOrderLabel(PageOrder order) {
    switch (order) {
    case PageOrder::name: return K("파일 이름");
    case PageOrder::modified: return K("수정 날짜");
    case PageOrder::bytes: return K("파일 크기");
    case PageOrder::kind: return K("확장자");
    }
    return {};
}

wxString pageOrderKey(PageOrder order) {
    switch (order) {
    case PageOrder::name: return "name";
    case PageOrder::modified: return "modified";
    case PageOrder::bytes: return "bytes";
    case PageOrder::kind: return "kind";
    }
    return {};
}

PageOrder pageOrderFromKey(const wxString &key) {
    for (PageOrder order : {PageOrder::name, PageOrder::modified, PageOrder::bytes, PageOrder::kind})
        if (pageOrderKey(order) == key) return order;
    return PageOrder::name;
}

// ---- Archive reading

class ArchiveReader {
public:
    explicit ArchiveReader(const wxString &path) {
        handle_ = archive_read_new();
        if (!handle_) throw TViewError(K("압축 파일을 열 수 없습니다."));
        archive_read_support_filter_all(handle_);
        archive_read_support_format_zip(handle_);
        archive_read_support_format_7zip(handle_);
        archive_read_support_format_rar(handle_);
        archive_read_support_format_rar5(handle_);
        // AppleDouble metadata is irrelevant to images and may hide regular entries.
        archive_read_set_format_option(handle_, "zip", "mac-ext", nullptr);
#ifdef __WINDOWS__
        const int status = archive_read_open_filename_w(handle_, path.wc_str(), 65536);
#else
        const int status = archive_read_open_filename(handle_, path.fn_str(), 65536);
#endif
        if (status != ARCHIVE_OK) {
            const char *reason = archive_error_string(handle_);
            const wxString text = reason ? wxString(reason, wxConvLocal) : Text::lastComponent(path);
            archive_read_free(handle_);
            handle_ = nullptr;
            throw TViewError(K("압축 파일을 열 수 없습니다. ") + text);
        }
    }
    ~ArchiveReader() {
        if (handle_) archive_read_free(handle_);
    }
    ArchiveReader(const ArchiveReader &) = delete;
    ArchiveReader &operator=(const ArchiveReader &) = delete;

    struct Entry {
        wxString name;
        bool regular = false;
        long long size = 0;
        long long modified = 0;
    };

    std::optional<Entry> next() {
        archive_entry *entry = nullptr;
        const int status = archive_read_next_header(handle_, &entry);
        if (status == ARCHIVE_EOF) return std::nullopt;
        if ((status != ARCHIVE_OK && status != ARCHIVE_WARN) || !entry) fail();
        ++position_;
        current_ = entry;
        Entry out;
        out.name = entryName(entry);
        out.regular = archive_entry_filetype(entry) == AE_IFREG;
        out.size = archive_entry_size(entry);
        out.modified = (long long)archive_entry_mtime(entry);
        return out;
    }

    std::vector<uint8_t> contents(long long limit = 256LL * 1024 * 1024) {
        if (!current_) throw TViewError(K("압축 항목을 찾을 수 없습니다."));
        if (archive_entry_is_encrypted(current_) > 0) throw TViewError(K("암호가 걸린 이미지는 열 수 없습니다."));
        const wxString tooLarge = K("압축 안의 이미지가 너무 큽니다 (256 MB 초과).");
        const long long declared = archive_entry_size(current_);
        if (declared > limit) throw TViewError(tooLarge);
        std::vector<uint8_t> data;
        if (declared > 0) data.reserve(size_t(declared));
        uint8_t buffer[65536];
        for (;;) {
            const auto count = archive_read_data(handle_, buffer, sizeof buffer);
            if (count == 0) return data;
            if (count < 0) fail();
            if ((long long)data.size() > limit - count) throw TViewError(tooLarge);
            data.insert(data.end(), buffer, buffer + count);
        }
    }

    int position() const { return position_; }

private:
    [[noreturn]] void fail() {
        const char *reason = archive_error_string(handle_);
        throw TViewError(reason ? wxString(reason, wxConvLocal) : K("압축 데이터를 읽을 수 없습니다."));
    }

    // Names from macOS (and libarchive on macOS) use decomposed Hangul and accents; compose them so
    // names sort, compare and display the same everywhere.
    static wxString entryName(archive_entry *entry) {
        wxString name;
#ifdef __WINDOWS__
        // libarchive converts names without a UTF-8 flag from the OEM code page.
        if (const wchar_t *wide = archive_entry_pathname_w(entry)) name = wxString(wide);
#endif
        // Zip entries without a UTF-8 flag keep their original bytes, often CP949 from Korean Windows.
        if (name.empty())
            if (const char *raw = archive_entry_pathname(entry)) name = Text::decodeLegacyName(raw);
        if (name.empty())
            if (const char *utf8 = archive_entry_pathname_utf8(entry)) name = wxString::FromUTF8(utf8);
        return Text::composed(name);
    }

    archive *handle_ = nullptr;
    archive_entry *current_ = nullptr;
    int position_ = -1;
};

// Decoded archive entries shared by every Album made from the same archive: up to 32 MB and 128 entries.
struct ArchiveCache {
    std::mutex lock;
    std::set<int> entries;
    std::list<std::pair<int, Bytes>> recent; // most recent first
    size_t total = 0;
    static constexpr size_t limit = 32 * 1024 * 1024;

    explicit ArchiveCache(const std::vector<Page> &pages) {
        for (const Page &page : pages)
            if (page.entry >= 0) entries.insert(page.entry);
    }
    std::optional<Bytes> get(int entry) {
        std::lock_guard<std::mutex> guard(lock);
        for (auto it = recent.begin(); it != recent.end(); ++it)
            if (it->first == entry) {
                recent.splice(recent.begin(), recent, it);
                return it->second;
            }
        return std::nullopt;
    }
    bool contains(int entry) {
        std::lock_guard<std::mutex> guard(lock);
        return std::any_of(recent.begin(), recent.end(), [&](const auto &item) { return item.first == entry; });
    }
    void store(const Bytes &bytes, int entry) {
        std::lock_guard<std::mutex> guard(lock);
        if (bytes.size() > limit) return;
        recent.remove_if([&](const auto &item) {
            if (item.first != entry) return false;
            total -= item.second.size();
            return true;
        });
        recent.emplace_front(entry, bytes);
        total += bytes.size();
        while (total > limit || recent.size() > 128) {
            total -= recent.back().second.size();
            recent.pop_back();
        }
    }
};

// ---- Album

Album::~Album() = default;

static std::vector<Page> sortedPages(std::vector<Page> pages) {
    std::stable_sort(pages.begin(), pages.end(), [](const Page &a, const Page &b) { return Text::naturalLess(a.name, b.name); });
    return pages;
}

// Visible entries of a folder: dot files and Windows hidden files are skipped.
static std::vector<wxString> visibleChildren(const wxString &folder, int kinds) {
    std::vector<wxString> out;
    wxDir dir(folder);
    if (!dir.IsOpened()) return out;
    wxString name;
    for (bool more = dir.GetFirst(&name, wxEmptyString, kinds); more; more = dir.GetNext(&name))
        if (!name.StartsWith(".")) out.push_back(Text::joinPath(folder, name));
    return out;
}

AlbumPtr Album::open(const std::vector<wxString> &paths) {
    if (paths.empty()) throw TViewError(K("파일을 선택하세요."));
    const wxString url = Text::cleanPath(paths.front());
    const bool folderSelected = Formats::isFolder(url);
    if (paths.size() == 1 && !folderSelected && Formats::isArchiveExtension(Text::suffix(url))) {
        ArchiveReader reader(url);
        std::vector<Page> pages;
        while (auto entry = reader.next()) {
            if (!entry->regular || entry->name.empty()) continue;
            bool hidden = false;
            wxString rest = entry->name;
            while (!rest.empty()) {
                const wxString part = rest.BeforeFirst('/');
                rest = rest.AfterFirst('/');
                if ((part.StartsWith(".") && part != ".") || part == "__MACOSX") hidden = true;
            }
            if (hidden || !Formats::isImage(entry->name)) continue;
            Page page;
            page.name = entry->name;
            page.entry = reader.position();
            page.bytes = entry->size;
            page.modified = entry->modified;
            pages.push_back(page);
        }
        if (pages.empty()) throw TViewError(K("압축 파일 안에 볼 수 있는 이미지가 없습니다."));
        AlbumPtr album(new Album);
        album->pages = sortedPages(pages);
        album->location = url;
        album->cache_ = std::make_shared<ArchiveCache>(album->pages);
        album->isArchive = true;
        return album;
    }

    const wxString folder = folderSelected ? url : Text::parentFolder(url);
    std::vector<wxString> files;
    if (paths.size() > 1) {
        for (const wxString &path : paths) {
            if (!Formats::isImage(path) || Formats::isFolder(path)) throw TViewError(K("폴더나 압축 파일은 한 번에 하나씩 열어 주세요."));
            files.push_back(Text::cleanPath(path));
        }
    } else {
        if (!folderSelected && !Formats::isImage(url)) throw TViewError(K("지원하는 이미지나 압축 파일을 선택하세요."));
        files = visibleChildren(folder, wxDIR_FILES);
    }
    std::vector<Page> pages;
    for (const wxString &file : files)
        if (Formats::isImage(file) && !Formats::isFolder(file)) pages.push_back(Page::local(file));
    // A hidden image can still be opened explicitly.
    if (!folderSelected && std::none_of(pages.begin(), pages.end(), [&](const Page &p) { return Text::samePath(p.file, url); }))
        pages.push_back(Page::local(url));
    pages = sortedPages(pages);
    if (pages.empty()) throw TViewError(K("이 폴더에는 볼 수 있는 이미지가 없습니다."));
    AlbumPtr album(new Album);
    album->pages = pages;
    album->location = folder;
    const auto found = std::find_if(pages.begin(), pages.end(), [&](const Page &p) { return Text::samePath(p.file, url); });
    album->start = found == pages.end() ? 0 : int(found - pages.begin());
    album->isListing = paths.size() == 1;
    return album;
}

AlbumPtr Album::withPages(const std::vector<Page> &newPages, int newStart) const {
    AlbumPtr album(new Album);
    album->pages = newPages;
    album->location = location;
    album->start = newStart;
    album->cache_ = cache_;
    album->isArchive = cache_ != nullptr;
    album->isListing = isListing && !cache_;
    return album;
}

AlbumPtr Album::independentReader() const { return withPages(pages, start); }

AlbumPtr Album::arranged(PageOrder order, bool descending, bool grouped, const std::optional<Page> &focus) const {
    auto pathOf = [](const Page &p) { return p.isLocal() ? p.file : p.name; };
    auto stem = [&](const Page &p) { return Text::stemLower(pathOf(p)); };
    auto extension = [&](const Page &p) { return Text::suffix(pathOf(p)); };
    auto isJpeg = [&](const Page &p) {
        const wxString ext = extension(p);
        return ext == "jpg" || ext == "jpeg";
    };
    std::set<wxString> jpgStems;
    if (grouped)
        for (const Page &p : pages)
            if (isJpeg(p)) jpgStems.insert(stem(p));
    std::vector<Page> visible = pages;
    if (!jpgStems.empty())
        visible.erase(std::remove_if(visible.begin(), visible.end(), [&](const Page &p) {
            return jpgStems.count(stem(p)) && !isJpeg(p) && Formats::isRawOrDocument(extension(p));
        }), visible.end());
    std::stable_sort(visible.begin(), visible.end(), [&](const Page &left, const Page &right) {
        const Page &a = descending ? right : left;
        const Page &b = descending ? left : right;
        if (order == PageOrder::modified && a.modified != b.modified) return a.modified < b.modified;
        if (order == PageOrder::bytes && a.bytes != b.bytes) return a.bytes < b.bytes;
        if (order == PageOrder::kind && extension(a) != extension(b)) return extension(a) < extension(b);
        const int comparison = Text::naturalCompare(a.name, b.name);
        if (comparison != 0) return comparison < 0;
        if (a.file != b.file) return a.file < b.file;
        return a.entry < b.entry;
    });
    int index = 0;
    if (focus) {
        auto found = std::find(visible.begin(), visible.end(), *focus);
        if (found == visible.end())
            found = std::find_if(visible.begin(), visible.end(), [&](const Page &p) { return isJpeg(p) && stem(p) == stem(*focus); });
        if (found != visible.end()) index = int(found - visible.begin());
    }
    return withPages(visible, index);
}

wxString Album::adjacent(int direction) const {
    const wxString parent = Text::parentFolder(location);
    std::vector<wxString> items;
    for (const wxString &item : visibleChildren(parent, wxDIR_DIRS | wxDIR_FILES))
        if (Formats::isFolder(item) || Formats::isArchiveExtension(Text::suffix(item))) items.push_back(item);
    std::stable_sort(items.begin(), items.end(), [](const wxString &a, const wxString &b) {
        return Text::naturalLess(Text::lastComponent(a), Text::lastComponent(b));
    });
    for (size_t i = 0; i < items.size(); ++i) {
        if (!Text::samePath(Text::cleanPath(items[i]), Text::cleanPath(location))) continue;
        const long next = long(i) + direction;
        return next >= 0 && next < long(items.size()) ? Text::cleanPath(items[size_t(next)]) : wxString();
    }
    return {};
}

Bytes Album::originalData(int index) {
    const Page &page = pages.at(size_t(index));
    if (page.isLocal()) return Bytes::map(page.file);
    if (page.entry < 0 || !cache_) throw TViewError(K("압축 항목을 찾을 수 없습니다."));
    if (auto bytes = cache_->get(page.entry)) return *bytes;

    std::lock_guard<std::mutex> guard(readerLock_);
    const int target = page.entry;
    const bool rewinding = (reader_ ? reader_->position() : -1) >= target;
    try {
        if (!reader_ || rewinding) reader_ = std::make_unique<ArchiveReader>(location);
        // A solid archive decompresses every entry it passes, so keeping the images just before the
        // target costs only a copy. Reading backwards then does not start the archive again.
        const wxString ext = Text::suffix(location);
        const bool solid = ext == "7z" || ext == "cb7" || ext == "rar" || ext == "cbr";
        const int window = rewinding ? 16 : 2;
        while (reader_->position() < target) {
            auto entry = reader_->next();
            if (!entry) break;
            if (reader_->position() == target) {
                Bytes bytes(reader_->contents());
                cache_->store(bytes, target);
                return bytes;
            }
            const int distance = target - reader_->position();
            const long long nearbyLimit = (distance <= 2 ? 16LL : 2LL) * 1024 * 1024;
            const int previous = reader_->position();
            if (solid && distance <= window && cache_->entries.count(previous) && entry->size >= 1 && entry->size <= nearbyLimit &&
                !cache_->contains(previous)) {
                try {
                    cache_->store(Bytes(reader_->contents(nearbyLimit)), previous);
                } catch (const TViewError &) {
                }
            }
        }
    } catch (...) {
        reader_.reset();
        throw;
    }
    reader_.reset();
    throw TViewError(K("압축 파일이 변경되었습니다. 다시 열어 주세요."));
}

std::optional<std::pair<int, int>> Album::headerSize(int index) const {
    const Page &page = pages.at(size_t(index));
    if (!page.isLocal()) return std::nullopt;
    try {
        // Headers sit near the start; TIFF and RAW may need more, so map the whole file.
        const Bytes bytes = Bytes::map(page.file);
        if (auto header = Codec::header(bytes, page.name)) return std::make_pair(header->displayWidth, header->displayHeight);
    } catch (const TViewError &) {
    }
    return std::nullopt;
}

Picture Album::load(int index, DecodeSize resolution) {
    const wxString name = pages.at(size_t(index)).name;
    const Bytes bytes = originalData(index);
    const auto header = Codec::header(bytes, name);
    if (!header || header->displayWidth <= 0 || header->displayHeight <= 0) throw TViewError(K("이미지를 읽을 수 없습니다."));
    const double w = header->displayWidth, h = header->displayHeight;
    std::shared_ptr<FrameSequence> animation;
    if (resolution.kind != DecodeSize::Thumbnail && header->frames > 1 && header->kind != Codec::Kind::Tiff)
        animation = FrameSequence::create(bytes.detached(), DecodeSize::original().longestEdge(w, h));
    const int limit = (animation ? DecodeSize::original() : resolution).longestEdge(w, h);
    Codec::DecodeOptions options;
    options.longestEdge = limit;
    wxString error;
    const wxImage image = Codec::decode(bytes, options, &error, name);
    if (!image.IsOk()) throw TViewError(K("이미지를 표시할 수 없습니다."));
    const Codec::Metadata metadata = Codec::metadata(bytes, *header);
    Picture picture;
    picture.image = image;
    picture.width = header->displayWidth;
    picture.height = header->displayHeight;
    picture.decodedLimit = limit;
    picture.details = metadata.text;
    picture.latitude = metadata.latitude;
    picture.longitude = metadata.longitude;
    picture.animation = animation;
    picture.hasLayers = header->kind == Codec::Kind::Psd && Psd::hasLayers(bytes);
    return picture;
}

wxString Album::extractOriginal(int index) {
    wxLogNull quiet; // failures are reported as TViewError, not through wxLog
    const wxString name = Text::sanitizeFileName(Text::lastComponent(pages.at(size_t(index)).name));
    if (name.empty() || name == "." || name == "..") throw TViewError(K("압축 파일의 이름을 읽을 수 없습니다."));
    const Bytes data = originalData(index);
    wxString folder = wxFileName::CreateTempFileName(Text::joinPath(wxFileName::GetTempDir(), "TView-"));
    wxRemoveFile(folder);
    if (!wxFileName::Mkdir(folder)) throw TViewError(K("임시 폴더를 만들 수 없습니다."));
    const wxString path = Text::joinPath(folder, name);
    wxFile out;
    if (!out.Create(path, false) || out.Write(data.data(), data.size()) != data.size()) {
        out.Close();
        wxFileName::Rmdir(folder, wxPATH_RMDIR_RECURSIVE);
        throw TViewError(wxString::Format(K("‘%s’ 파일을 임시 폴더에 저장할 수 없습니다."), name));
    }
    return path;
}
