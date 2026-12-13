#include "BatchConversion.h"
#include "BatchFiles.h"
#include "GifTransparency.h"
#include "GifWriter.h"
#include "HeifEncoder.h"
#include "JpegWriter.h"
#include "PngOptimization.h"
#include "PngWriter.h"
#include "PsdMetadata.h"
#include "TiffWriter.h"
#include "TransparentPixels.h"
#include "core/Codec.h"
#include "core/Effects.h"
#include "core/FileOps.h"
#include "core/Formats.h"
#include "core/Frames.h"
#include "core/Gif.h"
#include "core/Text.h"

#include <wx/dir.h>
#include <wx/filefn.h>
#include <wx/log.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <random>
#include <set>

#ifdef __WINDOWS__
#include <wx/msw/wrapwin.h>
#else
#include <sys/stat.h>
#endif

namespace BatchConversion {
namespace {

namespace fs = std::filesystem;

wxString line(const wxString &path, const wxString &message) { return path + K(" — ") + message; }

fs::path fsPath(const wxString &path) {
#ifdef __WINDOWS__
    return fs::path(path.ToStdWstring());
#else
    return fs::path(std::string(path.fn_str()));
#endif
}

wxString fromFs(const fs::path &path) {
#ifdef __WINDOWS__
    return wxString(path.wstring());
#else
    return wxString(path.native().c_str(), *wxConvFileName);
#endif
}

wxString resolved(const wxString &path) {
    std::error_code error;
    const fs::path canonical = fs::canonical(fsPath(path), error);
    return error || canonical.empty() ? Text::cleanPath(path) : fromFs(canonical);
}

wxString identity(const wxString &path) { return Text::pathKey(resolved(path)); }

// Symbolic links, and junctions on Windows.
bool isLink(const wxString &path) {
#ifdef __WINDOWS__
    const DWORD attributes = ::GetFileAttributesW(path.wc_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat info;
    return lstat(path.fn_str(), &info) == 0 && S_ISLNK(info.st_mode);
#endif
}

wxString hex(uint64_t value, int digits) {
    static const char symbols[] = "0123456789ABCDEF";
    wxString text;
    for (int i = digits - 1; i >= 0; --i) text += symbols[(value >> (4 * i)) & 15];
    return text;
}

// A random (version 4) UUID, uppercase like the macOS app's staging folders.
wxString uuid() {
    std::random_device device;
    std::mt19937_64 random((uint64_t(device()) << 32 | device()) ^
                           uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()));
    const uint64_t high = (random() & ~uint64_t(0xf000)) | 0x4000;
    const uint64_t low = (random() & ~(uint64_t(3) << 62)) | uint64_t(2) << 62;
    return hex(high >> 32, 8) + "-" + hex(high >> 16, 4) + "-" + hex(high, 4) + "-" + hex(low >> 48, 4) + "-" + hex(low, 12);
}

// Removes a staging folder when it goes out of scope.
struct Staging {
    wxString path;
    ~Staging() {
        std::error_code error;
        fs::remove_all(fsPath(path), error);
    }
};

void makeFolder(const wxString &path, const wxString &output) {
    std::error_code error;
    if (!fs::create_directory(fsPath(path), error))
        throw TViewError(K("‘") + output + K("’ 폴더에 저장할 수 없습니다."));
}

std::optional<BatchFormat> nativeFormat(const Codec::Header &header, const Bytes &bytes) {
    std::optional<BatchFormat> format;
    switch (header.kind) {
    case Codec::Kind::Jpeg: format = BatchFormat::Jpeg; break;
    case Codec::Kind::Png: format = BatchFormat::Png; break;
    case Codec::Kind::Gif: format = BatchFormat::Gif; break;
    case Codec::Kind::Tiff: format = BatchFormat::Tiff; break;
    case Codec::Kind::Heif: format = Codec::isAvif(bytes) ? BatchFormat::Avif : BatchFormat::Heic; break;
    default: return std::nullopt;
    }
    return BatchFormat::isAvailable(*format) ? format : std::nullopt;
}

// Frame delays as stored (seconds) and the loop count of an animation.
struct Timing {
    std::vector<double> delays;
    std::optional<int> loops;
};

Timing gifTiming(const Bytes &bytes) {
    Timing timing;
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    double pending = 0;
    Gif::walk(bytes, [&](const Gif::Block &block) {
        const size_t at = block.start;
        if (block.kind == Gif::Block::Image) {
            timing.delays.push_back(pending);
            pending = 0;
        } else if (block.label == 0xf9 && at + 8 <= n && p[at + 2] == 4) {
            pending = Endian::le16(p + at + 4) / 100.0;
        } else if (block.label == 0xff && at + 14 <= n && p[at + 2] == 11 && std::memcmp(p + at + 3, "NETSCAPE2.0", 11) == 0) {
            // Without this block the file plays once.
            const size_t sub = at + 14;
            if (sub + 4 <= n && p[sub] >= 3 && p[sub + 1] == 1) timing.loops = Endian::le16(p + sub + 2);
        }
        return true;
    });
    return timing;
}

Timing webpTiming(const Bytes &bytes) {
    Timing timing;
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    if (n < 12 || std::memcmp(p, "RIFF", 4) != 0 || std::memcmp(p + 8, "WEBP", 4) != 0) return timing;
    size_t pos = 12;
    while (pos + 8 <= n) {
        const size_t length = Endian::le32(p + pos + 4);
        if (length > n - pos - 8) break;
        const uint8_t *data = p + pos + 8;
        if (std::memcmp(p + pos, "ANIM", 4) == 0 && length >= 6) timing.loops = Endian::le16(data + 4);
        else if (std::memcmp(p + pos, "ANMF", 4) == 0 && length >= 16) timing.delays.push_back(Endian::le24(data + 12) / 1000.0);
        pos += 8 + length + (length & 1);
    }
    return timing;
}

Timing apngTiming(const Bytes &bytes) {
    Timing timing;
    const uint8_t *p = bytes.data();
    const size_t n = bytes.size();
    size_t pos = 8;
    while (pos + 12 <= n) {
        const size_t length = Endian::be32(p + pos);
        if (length > n - pos - 12) break;
        const uint8_t *data = p + pos + 8;
        if (std::memcmp(p + pos + 4, "acTL", 4) == 0 && length >= 8) {
            timing.loops = int(std::min<uint32_t>(Endian::be32(data + 4), 65535));
        } else if (std::memcmp(p + pos + 4, "fcTL", 4) == 0 && length >= 26) {
            const unsigned numerator = Endian::be16(data + 20), denominator = Endian::be16(data + 22);
            timing.delays.push_back(numerator / double(denominator == 0 ? 100 : denominator));
        } else if (std::memcmp(p + pos + 4, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + length;
    }
    return timing;
}

wxImage scaled(const wxImage &image, wxSize size) {
    if (image.GetWidth() >= size.x && image.GetHeight() >= size.y) return Codec::resized(image, size.x, size.y);
    return image.Scale(size.x, size.y, wxIMAGE_QUALITY_BICUBIC);
}

void encode(const Bytes &bytes, const Codec::Header &header, const wxString &file, BatchFormat format,
            const BatchOptions &options, const wxString &nameHint, const std::atomic<bool> *cancel) {
    // GIF keeps animation frames and TIFF keeps pages; other formats get the first image.
    std::shared_ptr<FrameSequence> sequence;
    Timing timing;
    int count = 1;
    if ((format == BatchFormat::Gif || format == BatchFormat::Tiff) && header.frames > 1) {
        if (header.kind == Codec::Kind::Gif || header.kind == Codec::Kind::Webp || header.kind == Codec::Kind::Png) {
            sequence = FrameSequence::create(bytes, 0);
            if (!sequence) throw TViewError(K("애니메이션 프레임을 읽을 수 없습니다."));
            count = sequence->count();
            timing = header.kind == Codec::Kind::Gif ? gifTiming(bytes) : header.kind == Codec::Kind::Webp ? webpTiming(bytes) : apngTiming(bytes);
        } else {
            count = header.frames;
        }
    }

    std::unique_ptr<GifWriter> gif;
    std::unique_ptr<TiffWriter> tiff;
    if (format == BatchFormat::Gif) gif = std::make_unique<GifWriter>(count > 1, timing.loops);
    else if (format == BatchFormat::Tiff) tiff = std::make_unique<TiffWriter>();
    std::vector<uint8_t> data;

    for (int i = 0; i < count; ++i) {
        Batch::checkCancel(cancel);
        wxImage image;
        wxSize target;
        if (sequence) {
            image = sequence->fullFrame(i);
        } else {
            Codec::DecodeOptions decode;
            decode.frame = i;
            if (i == 0) {
                // Large images are decoded near the output size. The header has the size after orientation.
                target = options.outputSize(wxSize(header.displayWidth, header.displayHeight));
                const int edge = std::max(target.x, target.y);
                if (edge < std::max(header.displayWidth, header.displayHeight)) decode.longestEdge = edge;
            }
            image = Codec::decode(bytes, decode, nullptr, nameHint);
        }
        if (!image.IsOk()) throw TViewError(wxString::Format(K("%d번째 이미지를 디코딩할 수 없습니다."), i + 1));
        if (target.x <= 0) target = options.outputSize(image.GetSize());
        const wxSize drawn = options.swapsAxes() ? wxSize(target.y, target.x) : target;
        if (image.GetSize() != drawn) image = scaled(image, drawn);
        switch (options.rotation) {
        case BatchOptions::Rotation::right: image = image.Rotate90(true); break;
        case BatchOptions::Rotation::left: image = image.Rotate90(false); break;
        case BatchOptions::Rotation::half: image = image.Rotate180(); break;
        case BatchOptions::Rotation::none: break;
        }
        if (options.grayscale) image = ImageEffects::grayscale(image);
        if (options.clearTransparentRGB && (format == BatchFormat::Tiff || format == BatchFormat::Heic || format == BatchFormat::Avif))
            image = TransparentPixels::clear(image, cancel);

        if (gif) gif->add(image, size_t(i) < timing.delays.size() ? timing.delays[size_t(i)] : 0.1, cancel);
        else if (tiff) tiff->add(image, cancel);
        else if (format == BatchFormat::Heic || format == BatchFormat::Avif) data = HeifEncoder::encode(image, format, options.quality);
        else if (format == BatchFormat::Jpeg) data = JpegWriter::encode(image, options.quality);
        else data = PngWriter::encode(image);
    }
    Batch::checkCancel(cancel);
    if (gif) data = gif->finish();
    if (tiff) data = tiff->finish();
    BatchFiles::write(file, data, false);
}

// Makes the result for one input inside `stage` and returns its path.
wxString process(const wxString &input, const wxString &stage, const BatchOptions &options, const std::atomic<bool> *cancel) {
    const wxString name = Text::lastComponent(input);
    const int dot = name.Find('.', true);
    const wxString base = Text::joinPath(stage, dot > 0 ? name.Left(size_t(dot)) : name);
    const wxString extension = dot > 0 ? name.Mid(size_t(dot) + 1) : wxString();
    auto named = [&](const wxString &ext) { return ext.empty() ? base : base + "." + ext; };

    if (!options.format && extension.Lower() == "psd") {
        if (options.hasPixelEdits())
            throw TViewError(K("레이어를 유지하는 PSD는 메타데이터만 정리할 수 있습니다. 크기·색상을 변경하려면 출력 형식을 선택하세요."));
        const wxString temp = named("psd");
        if (options.stripPSDMetadata) PsdMetadata::strip(input, temp, cancel);
        else FileOps::exclusiveCopy(input, temp);
        return temp;
    }
    const Bytes bytes = Bytes::map(input);
    const std::optional<Codec::Header> header = Codec::header(bytes, input);
    if (!header) throw TViewError(K("이미지를 읽을 수 없습니다."));
    const std::optional<BatchFormat> native = nativeFormat(*header, bytes);
    const std::optional<BatchFormat> format = options.format ? options.format : native;
    const wxString temp = named(format ? format->fileExtension() : extension);

    if (format == BatchFormat::Png && options.optimizesPNG()) {
        if (native == BatchFormat::Png && !options.hasPixelEdits()) {
            PngOptimization::write(input, temp, options.clearTransparentRGB, options.quantizePNG, cancel);
        } else {
            if (native == BatchFormat::Png && header->frames > 1)
                throw TViewError(K("애니메이션 PNG는 프레임 보존을 위해 최적화에서 제외합니다."));
            encode(bytes, *header, temp, BatchFormat::Png, options, input, cancel);
            PngOptimization::write(temp, temp, options.clearTransparentRGB, options.quantizePNG, cancel);
        }
        return temp;
    }
    if (format == BatchFormat::Gif && options.clearTransparentRGB) {
        if (native == BatchFormat::Gif && !options.hasPixelEdits()) {
            GifTransparency::write(input, temp, cancel);
        } else {
            encode(bytes, *header, temp, BatchFormat::Gif, options, input, cancel);
            GifTransparency::write(temp, temp, cancel);
        }
        return temp;
    }
    if (!options.format && options.hasOptimization() && !options.hasPixelEdits()) {
        // Nothing to apply to this file: it is copied as is.
        if (!options.clearTransparentRGB || native == BatchFormat::Jpeg || (header->frames == 1 && !header->hasAlpha)) {
            FileOps::exclusiveCopy(input, temp);
            return temp;
        }
    }
    if (!options.format && options.clearTransparentRGB && header->frames > 1 && native != BatchFormat::Tiff)
        throw TViewError(K("이 원본 형식의 여러 프레임을 유지하며 투명 픽셀을 정리할 수 없습니다."));
    if (!format) throw TViewError(K("이 원본 형식으로는 저장할 수 없습니다. 출력 형식을 선택하세요."));
    encode(bytes, *header, temp, *format, options, input, cancel);
    return temp;
}

wxString describe(const std::exception &error) {
    const wxString text = wxString::FromUTF8(error.what());
    return text.empty() ? wxString(error.what()) : text;
}

} // namespace

std::vector<wxString> inputs(const std::vector<wxString> &selection, const wxString &output, bool recursive,
                             std::vector<wxString> &errors, const std::atomic<bool> *cancel) {
    wxLogNull quiet; // failures are reported in `errors`
    const wxString destination = resolved(output);
    std::vector<wxString> files;
    std::set<wxString> seen;
    auto add = [&](const wxString &file) {
        if (seen.insert(identity(file)).second) files.push_back(file);
    };
    for (const wxString &path : selection) {
        Batch::checkCancel(cancel);
        const wxString clean = Text::cleanPath(path);
        const wxString item = resolved(clean);
        if (!wxFileExists(item) && !wxDirExists(item)) {
            errors.push_back(line(clean, K("파일을 찾을 수 없습니다.")));
            continue;
        }
        if (!wxDirExists(item)) {
            if (Formats::isImage(clean)) add(clean);
            else errors.push_back(line(clean, K("지원하지 않는 파일 형식입니다.")));
            continue;
        }
        std::vector<wxString> pending{item};
        while (!pending.empty()) {
            const wxString folder = pending.back();
            pending.pop_back();
            wxDir dir;
            if (!dir.Open(folder)) {
                errors.push_back(line(folder, K("폴더를 읽을 수 없습니다.")));
                continue;
            }
            // Without wxDIR_HIDDEN, hidden files and folders are left out. On Windows that only means the
            // hidden attribute, so dot names are skipped here as well, like the viewer does.
            wxString name;
            for (bool more = dir.GetFirst(&name, wxEmptyString, wxDIR_FILES | wxDIR_DIRS); more; more = dir.GetNext(&name)) {
                Batch::checkCancel(cancel);
                if (name.StartsWith(".")) continue;
                const wxString child = Text::joinPath(folder, name);
                // Links inside folders are not followed, so a scan never loops or leaves the selection.
                if (isLink(child)) continue;
                if (wxDirExists(child)) {
                    if (recursive && !Text::samePath(resolved(child), destination)) pending.push_back(child);
                } else if (Formats::isImage(name)) {
                    add(child);
                }
            }
        }
    }
    std::sort(files.begin(), files.end(), Text::naturalLess);
    return files;
}

BatchReport run(const std::vector<wxString> &selection, const wxString &output, const BatchOptions &options,
                const Progress &progress, const std::atomic<bool> *cancel) {
    wxLogNull quiet; // failures are reported in the result, not in message boxes
    BatchReport report;
    try {
        const std::vector<wxString> files = inputs(selection, output, options.includeSubfolders, report.errors, cancel);
        if (files.empty()) return report;
        Staging stage;
        const wxString stagePath = Text::joinPath(output, ".TView-" + uuid());
        makeFolder(stagePath, output);
        stage.path = stagePath;
        for (size_t i = 0; i < files.size(); ++i) {
            Batch::checkCancel(cancel);
            if (progress) progress(int(i), int(files.size()), Text::lastComponent(files[i]));
            try {
                const wxString itemStage = Text::joinPath(stagePath, wxString::Format("%d", int(i)));
                makeFolder(itemStage, output);
                const Staging removeItem{itemStage};
                const wxString temp = process(files[i], itemStage, options, cancel);
                Batch::checkCancel(cancel);
                FileOps::writeToAvailable(Text::joinPath(output, Text::lastComponent(temp)),
                                          [&](const wxString &target) { FileOps::exclusiveMove(temp, target); });
                ++report.written;
            } catch (const TViewError &error) {
                report.errors.push_back(line(files[i], error.message));
            } catch (const std::bad_alloc &) {
                report.errors.push_back(line(files[i], K("메모리가 부족합니다.")));
            } catch (const FileExistsError &) {
                report.errors.push_back(line(files[i], K("같은 이름의 파일이 이미 있습니다.")));
            } catch (const std::exception &error) {
                report.errors.push_back(line(files[i], describe(error)));
            }
        }
    } catch (const CancelledError &) {
        report.cancelled = true;
    } catch (const TViewError &error) {
        report.errors.push_back(error.message);
    } catch (const std::exception &error) {
        report.errors.push_back(describe(error));
    }
    return report;
}

} // namespace BatchConversion
