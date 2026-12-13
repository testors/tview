#pragma once

#include "WindowsRegistry.h"

#include <wx/string.h>
#include <functional>
#include <vector>

// A file type that TView can be set to open. Extensions sharing a MIME type form one row.
struct AssociationFormat {
    enum class Group { Image, Comic, Archive };

    wxString mimeType;
    std::vector<wxString> extensions; // lowercased, without dots, sorted

    wxString label() const; // ".jpeg, .jpg"
    Group group() const;
    static wxString title(Group group); // "이미지", "만화 압축 파일", "일반 압축 파일"
    bool operator==(const AssociationFormat &other) const { return mimeType == other.mimeType && extensions == other.extensions; }
};

namespace FileAssociations {

// The formats TView opens (Formats::imageExtensions and the archives): common image formats first,
// then the others by label.
std::vector<AssociationFormat> supported();
// The same for a given list of image extensions; extensions without a known MIME type are left out.
std::vector<AssociationFormat> catalog(const std::vector<wxString> &imageExtensions);
// The freedesktop.org MIME type TView files `extension` under; empty when it has none.
wxString mimeType(const wxString &extension);

struct CurrentApp {
    wxString name; // empty when nothing opens the format
    bool isTView = false;
};

// The system side of the association settings, replaceable in tests.
struct Backend {
    // The applications that open `formats` now, in the same order.
    std::function<std::vector<CurrentApp>(const std::vector<AssociationFormat> &)> current;
    // Makes TView open `format`; on Windows, offers TView for it. Throws TViewError.
    std::function<void(const AssociationFormat &)> associate;
    // Set where only the user can change defaults (Windows): called once `associate` succeeded for
    // every selected format, opens the system settings and returns the status text to show.
    std::function<wxString(int count)> finish;
};
Backend systemBackend();

// Registry values that offer TView for `formats` in Explorer and Default Apps.
std::vector<WindowsRegistry::Value> windowsValues(const wxString &exe, const std::vector<AssociationFormat> &formats);
// The ProgID that opens `format`: TView.Image or TView.Archive.
wxString windowsProgId(const AssociationFormat &format);
// MIME types for `formats` with the aliases Linux systems know them by.
std::vector<wxString> linuxMimeTypes(const std::vector<AssociationFormat> &formats);
// TView's desktop entry when no system-wide one is installed.
wxString linuxDesktopEntry(const wxString &binary, const std::vector<wxString> &mimeTypes);

} // namespace FileAssociations
