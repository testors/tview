#include "Formats.h"
#include "Codec.h"
#include "Errors.h"
#include "Text.h"

#include <wx/filedlg.h>
#include <wx/filename.h>
#include <algorithm>

namespace Formats {

const std::vector<wxString> &archiveExtensions() {
    static const std::vector<wxString> list = {"zip", "cbz", "7z", "cb7", "rar", "cbr"};
    return list;
}

const std::vector<wxString> &imageExtensions() { return Codec::extensions(); }

static bool contains(const std::vector<wxString> &list, const wxString &value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

bool isArchiveExtension(const wxString &extension) { return contains(archiveExtensions(), extension.Lower()); }
bool isArchive(const wxString &path) { return isArchiveExtension(Text::suffix(path)) && !isFolder(path); }
bool isImage(const wxString &path) { return contains(imageExtensions(), Text::suffix(path)); }
bool isFolder(const wxString &path) { return wxFileName::DirExists(path); }

const std::vector<wxString> &rawExtensions() {
    static const std::vector<wxString> raw = {"3fr", "ari", "arw", "bay", "cr2", "cr3", "crw", "dcr", "dng", "erf", "fff",
                                              "iiq", "k25", "kdc", "mef", "mos", "mrw", "nef", "nrw", "orf", "pef", "raf",
                                              "raw", "rw2", "rwl", "sr2", "srf", "srw", "x3f"};
    return raw;
}

bool isRawExtension(const wxString &extension) { return contains(rawExtensions(), extension.Lower()); }

bool isRawOrDocument(const wxString &extension) {
    const wxString ext = extension.Lower();
    return ext == "psd" || ext == "psb" || ext == "clip" || isRawExtension(ext);
}

wxString dialogWildcard() {
    std::vector<wxString> images = imageExtensions(), archives = archiveExtensions();
    std::sort(images.begin(), images.end());
    wxString imagePattern, archivePattern;
    for (const wxString &ext : images) imagePattern += (imagePattern.empty() ? "" : ";") + wxString("*.") + ext;
    for (const wxString &ext : archives) archivePattern += (archivePattern.empty() ? "" : ";") + wxString("*.") + ext;
    return K("이미지 및 압축 파일|") + imagePattern + ";" + archivePattern + K("|이미지|") + imagePattern + K("|압축 파일|") +
           archivePattern + K("|모든 파일|") + wxFileSelectorDefaultWildcardStr;
}

} // namespace Formats
