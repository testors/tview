#pragma once

#include "Bytes.h"

#include <wx/image.h>
#include <wx/string.h>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

class FrameSequence;
class ArchiveReader;
struct ArchiveCache;

struct Page {
    wxString name;          // file name, or the entry path inside an archive
    wxString file;          // absolute path of a local file; empty for archive entries
    int entry = -1;         // position of the entry in the archive; -1 for local files
    long long bytes = 0;
    long long modified = 0; // seconds since the epoch

    bool isLocal() const { return !file.empty(); }
    bool operator==(const Page &o) const {
        return name == o.name && file == o.file && entry == o.entry && bytes == o.bytes && modified == o.modified;
    }
    bool operator!=(const Page &o) const { return !(*this == o); }
    static Page local(const wxString &path);
};
struct PageHash {
    size_t operator()(const Page &page) const;
};

// How large to decode an image, as a longest-edge pixel limit.
struct DecodeSize {
    enum Kind { Original, Fitting, Scale, Thumbnail } kind = Original;
    double width = 0, height = 0; // Fitting bounds; height may be infinite
    double factor = 1;            // Scale
    int pixels = 0;               // Thumbnail

    static DecodeSize original() { return {}; }
    static DecodeSize fitting(double w, double h) { DecodeSize d; d.kind = Fitting; d.width = w; d.height = h; return d; }
    static DecodeSize scale(double f) { DecodeSize d; d.kind = Scale; d.factor = f; return d; }
    static DecodeSize thumbnail(int p) { DecodeSize d; d.kind = Thumbnail; d.pixels = p; return d; }

    // At most 32 megapixels, like the macOS app.
    int longestEdge(double width, double height) const;
};

struct Picture {
    wxImage image;              // orientation applied
    int width = 0, height = 0;  // full size after orientation
    int decodedLimit = 0;       // the longest edge it was decoded for
    wxString details;
    std::optional<double> latitude, longitude;
    std::shared_ptr<FrameSequence> animation;
    bool hasLayers = false;
    size_t cost() const { return image.IsOk() ? size_t(image.GetWidth()) * image.GetHeight() * 4 : 1; }
};

enum class PageOrder { name, modified, bytes, kind };
wxString pageOrderLabel(PageOrder order);
wxString pageOrderKey(PageOrder order);
PageOrder pageOrderFromKey(const wxString &key);

class Album;
using AlbumPtr = std::shared_ptr<Album>;

// The pages of a folder, an explicit selection of files, or an archive.
// Each Album reads an archive with its own reader; give work on another thread an independentReader().
class Album {
public:
    std::vector<Page> pages;
    wxString location; // the folder, or the archive file
    int start = 0;
    bool isArchive = false;
    // The pages are every image in the folder at `location`, not an explicit selection of files.
    bool isListing = false;

    ~Album();
    // Throws TViewError.
    static AlbumPtr open(const std::vector<wxString> &paths);

    AlbumPtr withPages(const std::vector<Page> &pages, int start) const;
    AlbumPtr independentReader() const;
    AlbumPtr arranged(PageOrder order, bool descending, bool grouped, const std::optional<Page> &focus) const;
    // The next or previous sibling folder or archive of `location`, or an empty string.
    wxString adjacent(int direction) const;

    // The original bytes: a mapped local file or the archive entry. Throws TViewError.
    Bytes originalData(int index);
    // Size after orientation from a local file's header. Archive entries give nothing.
    std::optional<std::pair<int, int>> headerSize(int index) const;
    // Throws TViewError.
    Picture load(int index, DecodeSize resolution = DecodeSize::original());
    // Writes the original bytes of a page into a new temporary folder and returns the file.
    wxString extractOriginal(int index);

private:
    Album() = default;
    std::shared_ptr<ArchiveCache> cache_;
    std::unique_ptr<ArchiveReader> reader_;
    std::mutex readerLock_;
};
