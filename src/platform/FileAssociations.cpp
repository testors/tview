#include "FileAssociations.h"
#include "DesktopEntry.h"
#include "core/Errors.h"
#include "core/Formats.h"

#include <algorithm>
#include <map>
#include <utility>

namespace {
// Extensions and the MIME types of the freedesktop.org shared-mime-info database, which Linux file
// managers associate by. Windows and macOS associate extensions and their own content types, but rows
// are the same everywhere. Types without a database entry keep their extension apart.
const std::pair<const char *, const char *> types[] = {
    {"jpg", "image/jpeg"},
    {"jpeg", "image/jpeg"},
    {"jpe", "image/jpeg"},
    {"jfif", "image/jpeg"},
    {"png", "image/png"},
    {"apng", "image/apng"},
    {"gif", "image/gif"},
    {"webp", "image/webp"},
    {"heic", "image/heif"},
    {"heif", "image/heif"},
    {"hif", "image/heif"},
    {"avif", "image/avif"},
    {"tif", "image/tiff"},
    {"tiff", "image/tiff"},
    {"bmp", "image/bmp"},
    {"dib", "image/bmp"},
    {"ico", "image/vnd.microsoft.icon"},
    {"cur", "image/x-win-bitmap"},
    {"tga", "image/x-tga"},
    {"icb", "image/x-tga"},
    {"vda", "image/x-tga"},
    {"vst", "image/x-tga"},
    {"psd", "image/vnd.adobe.photoshop"},
    {"psb", "image/vnd.adobe.photoshop"},
    {"pbm", "image/x-portable-bitmap"},
    {"pgm", "image/x-portable-graymap"},
    {"ppm", "image/x-portable-pixmap"},
    {"pnm", "image/x-portable-anymap"},
    {"pcx", "image/vnd.zbrush.pcx"},
    {"iff", "image/x-ilbm"},
    {"ilbm", "image/x-ilbm"},
    {"lbm", "image/x-ilbm"},
    {"jxl", "image/jxl"},
    {"jp2", "image/jp2"},
    {"qoi", "image/qoi"},
    {"exr", "image/x-exr"},
    {"svg", "image/svg+xml"},
    {"xpm", "image/x-xpixmap"},
    {"xbm", "image/x-xbitmap"},
    // Camera RAW
    {"dng", "image/x-adobe-dng"},
    {"cr2", "image/x-canon-cr2"},
    {"cr3", "image/x-canon-cr3"},
    {"crw", "image/x-canon-crw"},
    {"nef", "image/x-nikon-nef"},
    {"nrw", "image/x-nikon-nrw"},
    {"arw", "image/x-sony-arw"},
    {"sr2", "image/x-sony-sr2"},
    {"srf", "image/x-sony-srf"},
    {"orf", "image/x-olympus-orf"},
    {"raf", "image/x-fuji-raf"},
    {"rw2", "image/x-panasonic-rw2"},
    {"raw", "image/x-panasonic-rw"},
    {"pef", "image/x-pentax-pef"},
    {"x3f", "image/x-sigma-x3f"},
    {"kdc", "image/x-kodak-kdc"},
    {"dcr", "image/x-kodak-dcr"},
    {"k25", "image/x-kodak-k25"},
    {"mrw", "image/x-minolta-mrw"},
    {"srw", "image/x-samsung-srw"},
    {"erf", "image/x-epson-erf"},
    {"3fr", "image/x-hasselblad-3fr"},
    {"fff", "image/x-hasselblad-fff"},
    {"iiq", "image/x-phaseone-iiq"},
    {"mef", "image/x-mamiya-mef"},
    {"mos", "image/x-leaf-mos"},
    {"rwl", "image/x-leica-rwl"},
    {"ari", "image/x-arri-ari"},
    {"bay", "image/x-casio-bay"},
    // Archives: comic book archives get rows of their own.
    {"zip", "application/zip"},
    {"cbz", "application/vnd.comicbook+zip"},
    {"7z", "application/x-7z-compressed"},
    {"cb7", "application/x-cb7"},
    {"rar", "application/vnd.rar"},
    {"cbr", "application/vnd.comicbook-rar"},
};

// Older names that file managers and other desktops still use, from shared-mime-info's aliases.
const std::pair<const char *, std::vector<const char *>> aliases[] = {
    {"image/jpeg", {"image/pjpeg"}},
    {"image/apng", {"image/vnd.mozilla.apng"}},
    {"image/heif", {"image/heic", "image/heic-sequence", "image/heif-sequence"}},
    {"image/avif", {"image/avif-sequence"}},
    {"image/bmp", {"image/x-bmp", "image/x-ms-bmp"}},
    {"image/vnd.microsoft.icon", {"image/x-icon", "image/x-ico", "image/ico", "image/icon", "application/ico", "text/ico"}},
    {"image/x-tga", {"image/x-targa", "image/targa", "image/tga", "image/x-icb", "application/x-tga", "application/x-targa", "application/tga"}},
    {"image/vnd.adobe.photoshop",
     {"image/x-psd", "image/psd", "image/photoshop", "image/x-photoshop", "application/photoshop", "application/x-photoshop"}},
    {"image/vnd.zbrush.pcx", {"image/x-pcx"}},
    {"image/x-ilbm", {"image/x-iff"}},
    {"application/zip", {"application/x-zip", "application/x-zip-compressed"}},
    {"application/vnd.comicbook+zip", {"application/x-cbz"}},
    {"application/vnd.rar", {"application/x-rar", "application/x-rar-compressed"}},
    {"application/vnd.comicbook-rar", {"application/x-cbr"}},
};

bool contains(const std::vector<wxString> &list, const wxString &value) { return std::find(list.begin(), list.end(), value) != list.end(); }
} // namespace

wxString AssociationFormat::label() const {
    wxString out;
    for (const wxString &ext : extensions) out += (out.empty() ? "." : ", .") + ext;
    return out;
}

AssociationFormat::Group AssociationFormat::group() const {
    static const std::vector<wxString> plain = {"zip", "rar", "7z"};
    if (std::any_of(extensions.begin(), extensions.end(), [](const wxString &ext) { return contains(plain, ext); })) return Group::Archive;
    if (std::any_of(extensions.begin(), extensions.end(), [](const wxString &ext) { return Formats::isArchiveExtension(ext); }))
        return Group::Comic;
    return Group::Image;
}

wxString AssociationFormat::title(Group group) {
    switch (group) {
    case Group::Image: return K("이미지");
    case Group::Comic: return K("만화 압축 파일");
    case Group::Archive: return K("일반 압축 파일");
    }
    return {};
}

namespace FileAssociations {

wxString mimeType(const wxString &extension) {
    const wxString ext = extension.Lower();
    for (const auto &entry : types)
        if (ext == entry.first) return entry.second;
    return {};
}

std::vector<AssociationFormat> catalog(const std::vector<wxString> &imageExtensions) {
    std::vector<wxString> candidates;
    for (const wxString &ext : imageExtensions)
        if (!Formats::isArchiveExtension(ext) && !contains(candidates, ext.Lower())) candidates.push_back(ext.Lower());
    for (const wxString &ext : Formats::archiveExtensions())
        if (!contains(candidates, ext)) candidates.push_back(ext);
    std::map<wxString, std::vector<wxString>> byType;
    for (const wxString &ext : candidates) {
        const wxString type = mimeType(ext);
        if (!type.empty()) byType[type].push_back(ext);
    }
    std::vector<AssociationFormat> formats;
    for (auto &entry : byType) {
        std::sort(entry.second.begin(), entry.second.end());
        formats.push_back({entry.first, entry.second});
    }
    static const std::vector<wxString> common = {"image/jpeg", "image/png", "image/gif",  "image/webp",
                                                 "image/heif", "image/avif", "image/tiff", "image/bmp"};
    const auto rank = [](const AssociationFormat &format) {
        const auto it = std::find(common.begin(), common.end(), format.mimeType);
        return int(it - common.begin());
    };
    std::sort(formats.begin(), formats.end(), [&](const AssociationFormat &a, const AssociationFormat &b) {
        const int ra = rank(a), rb = rank(b);
        return ra == rb ? a.label() < b.label() : ra < rb;
    });
    return formats;
}

std::vector<AssociationFormat> supported() { return catalog(Formats::imageExtensions()); }

wxString windowsProgId(const AssociationFormat &format) {
    return format.group() == AssociationFormat::Group::Image ? "TView.Image" : "TView.Archive";
}

std::vector<WindowsRegistry::Value> windowsValues(const wxString &exe, const std::vector<AssociationFormat> &formats) {
    using WindowsRegistry::command;
    using WindowsRegistry::icon;
    wxString exeName = exe.AfterLast('\\').AfterLast('/');
    const wxString classes = "Software\\Classes\\";
    const wxString app = classes + "Applications\\" + exeName;
    const wxString capabilities = app + "\\Capabilities";
    const wxString open = command(exe, "\"%1\"");
    std::vector<WindowsRegistry::Value> values;
    const std::pair<wxString, wxString> progIds[] = {{"TView.Image", K("TView 이미지")}, {"TView.Archive", K("TView 압축 파일")}};
    for (const auto &[progId, description] : progIds) {
        values.push_back({classes + progId, {}, description});
        values.push_back({classes + progId + "\\DefaultIcon", {}, icon(exe)});
        values.push_back({classes + progId + "\\shell\\open\\command", {}, open});
    }
    values.push_back({app, "FriendlyAppName", "TView"});
    values.push_back({app + "\\DefaultIcon", {}, icon(exe)});
    values.push_back({app + "\\shell\\open\\command", {}, open});
    values.push_back({capabilities, "ApplicationName", "TView"});
    values.push_back({capabilities, "ApplicationDescription", K("이미지와 만화 압축 파일 뷰어")});
    values.push_back({"Software\\RegisteredApplications", "TView", capabilities});
    for (const AssociationFormat &format : formats) {
        const wxString progId = windowsProgId(format);
        for (const wxString &ext : format.extensions) {
            const wxString dotted = "." + ext;
            values.push_back({classes + dotted + "\\OpenWithProgids", progId, {}, true});
            values.push_back({app + "\\SupportedTypes", dotted, {}});
            values.push_back({capabilities + "\\FileAssociations", dotted, progId});
        }
    }
    return values;
}

std::vector<wxString> linuxMimeTypes(const std::vector<AssociationFormat> &formats) {
    std::vector<wxString> out;
    const auto add = [&](const wxString &type) {
        if (!contains(out, type)) out.push_back(type);
    };
    for (const AssociationFormat &format : formats) {
        add(format.mimeType);
        for (const auto &entry : aliases)
            if (format.mimeType == entry.first)
                for (const char *alias : entry.second) add(alias);
    }
    return out;
}

wxString linuxDesktopEntry(const wxString &binary, const std::vector<wxString> &mimeTypes) {
    wxString types;
    for (const wxString &type : mimeTypes) types += type + ";";
    return "[Desktop Entry]\n"
           "Type=Application\n"
           "Name=TView\n"
           "GenericName=Image Viewer\n" +
           K("GenericName[ko]=이미지 뷰어\n") +
           "Comment=Image and comic archive viewer\n" +
           K("Comment[ko]=이미지와 만화 압축 파일 뷰어\n") +
           "Exec=" + DesktopEntry::quoteArgument(binary) + " %F\n"
           "Icon=tview\n"
           "Terminal=false\n"
           "Categories=Graphics;Viewer;\n"
           "MimeType=" + types + "\n";
}

} // namespace FileAssociations
