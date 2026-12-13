#include "Text.h"

#include <wx/filename.h>
#include <wx/strconv.h>

#if defined(__WXOSX__) || defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#elif defined(__WINDOWS__)
#include <windows.h>
#endif

namespace Text {

// Digit runs padded to a common width compare by value under a plain comparison while keeping
// their place among punctuation and letters.
static wxString sortKey(const wxString &text) {
    constexpr size_t width = 32;
    wxString key;
    key.reserve(text.length() + 16);
    for (size_t i = 0; i < text.length();) {
        const wxUniChar c = text[i];
        if (!(c >= '0' && c <= '9')) {
            key += wxString(c).Lower();
            ++i;
            continue;
        }
        size_t end = i;
        while (end < text.length() && text[end] >= '0' && text[end] <= '9') ++end;
        size_t start = i;
        while (start < end - 1 && text[start] == '0') ++start;
        const wxString digits = text.Mid(start, end - start);
        if (digits.length() < width) key += wxString('0', width - digits.length());
        key += digits;
        i = end;
    }
    return key;
}

int naturalCompare(const wxString &a, const wxString &b) {
    const int result = sortKey(a).compare(sortKey(b));
    if (result != 0) return result < 0 ? -1 : 1;
    const int fallback = a.compare(b);
    return fallback < 0 ? -1 : (fallback > 0 ? 1 : 0);
}

wxString lastComponent(const wxString &path) {
    const int slash = path.Find('/', true), backslash = path.Find('\\', true);
    const int cut = std::max(slash, backslash);
    return cut == wxNOT_FOUND ? path : path.Mid(size_t(cut) + 1);
}

wxString suffix(const wxString &path) {
    const wxString name = lastComponent(path);
    const int dot = name.Find('.', true);
    if (dot <= 0 || size_t(dot) == name.length() - 1) return {};
    return name.Mid(size_t(dot) + 1).Lower();
}

wxString stemLower(const wxString &path) {
    const wxString name = lastComponent(path);
    const int dot = name.Find('.', true);
    const wxString folder = path.Left(path.length() - name.length());
    return (folder + (dot > 0 ? name.Left(size_t(dot)) : name)).Lower();
}

wxString cleanPath(const wxString &path) {
    if (path.empty()) return {};
    wxFileName name(path);
    if (wxFileName::DirExists(path)) name.AssignDir(path);
    name.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE | wxPATH_NORM_TILDE);
    wxString full = name.GetFullPath();
    // Folders without a trailing separator, so that paths compare equal however they were written.
    while (full.length() > 1 && wxFileName::IsPathSeparator(full.Last()) && !(full.length() == 3 && full[1] == ':')) full.RemoveLast();
    return full;
}

wxString parentFolder(const wxString &path) { return wxFileName(cleanPath(path)).GetPath(); }

wxString joinPath(const wxString &folder, const wxString &name) {
    if (folder.empty()) return name;
    if (wxFileName::IsPathSeparator(folder.Last())) return folder + name;
    return folder + wxFileName::GetPathSeparator() + name;
}

wxString pathKey(const wxString &path) {
#ifdef __WINDOWS__
    return path.Lower();
#else
    return path;
#endif
}

wxString sanitizeFileName(const wxString &name) {
    wxString out;
#ifdef __WINDOWS__
    for (wxUniChar c : name) out += (c < 32 || wxString("<>:\"/\\|?*").Find(c) != wxNOT_FOUND) ? wxUniChar('_') : c;
    while (!out.empty() && (out.Last() == '.' || out.Last() == ' ')) out.RemoveLast();
    static const char *reserved[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "LPT1", "LPT2", "LPT3"};
    const wxString stem = out.BeforeFirst('.').Upper();
    for (const char *word : reserved)
        if (stem == word) out.Prepend("_");
#else
    for (wxUniChar c : name) out += (c == '/' || c == 0) ? wxUniChar('_') : c;
#endif
    return out;
}

wxString decodeLegacyName(const std::string &raw) {
    const wxString utf8 = wxString::FromUTF8(raw.data(), raw.size());
    if (!utf8.empty() || raw.empty()) return utf8;
    for (wxFontEncoding encoding : {wxFONTENCODING_CP949, wxFONTENCODING_CP932}) {
        wxCSConv converter(encoding);
        if (!converter.IsOk()) continue;
        const wxString decoded(raw.data(), converter, raw.size());
        if (!decoded.empty()) return decoded;
    }
    return wxString::From8BitData(raw.data(), raw.size());
}

wxString composed(const wxString &text) {
    if (text.empty()) return text;
#if defined(__APPLE__)
    const wxScopedCharBuffer utf8 = text.utf8_str();
    CFStringRef source = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8 *>(utf8.data()), CFIndex(utf8.length()), kCFStringEncodingUTF8, false);
    if (!source) return text;
    CFMutableStringRef copy = CFStringCreateMutableCopy(nullptr, 0, source);
    CFRelease(source);
    CFStringNormalize(copy, kCFStringNormalizationFormC);
    const CFIndex length = CFStringGetLength(copy);
    CFIndex bytes = 0;
    CFStringGetBytes(copy, CFRangeMake(0, length), kCFStringEncodingUTF8, 0, false, nullptr, 0, &bytes);
    std::string out(size_t(bytes), '\0');
    CFStringGetBytes(copy, CFRangeMake(0, length), kCFStringEncodingUTF8, 0, false, reinterpret_cast<UInt8 *>(out.data()), bytes, nullptr);
    CFRelease(copy);
    return wxString::FromUTF8(out.data(), out.size());
#elif defined(__WINDOWS__)
    const std::wstring source = text.ToStdWstring();
    int size = NormalizeString(NormalizationC, source.c_str(), int(source.size()), nullptr, 0);
    if (size <= 0) return text;
    std::wstring out(size_t(size), L'\0');
    size = NormalizeString(NormalizationC, source.c_str(), int(source.size()), out.data(), size);
    if (size <= 0) return text;
    out.resize(size_t(size));
    return wxString(out);
#else
    // Hangul syllables are composed algorithmically (Unicode 3.12); other marks stay as they are.
    constexpr int SBase = 0xAC00, LBase = 0x1100, VBase = 0x1161, TBase = 0x11A7, LCount = 19, VCount = 21, TCount = 28;
    wxString out;
    for (size_t i = 0; i < text.length(); ++i) {
        const int c = int(text[i].GetValue());
        const int next = i + 1 < text.length() ? int(text[i + 1].GetValue()) : 0;
        if (c >= LBase && c < LBase + LCount && next >= VBase && next < VBase + VCount) {
            int syllable = SBase + ((c - LBase) * VCount + (next - VBase)) * TCount;
            ++i;
            const int tail = i + 1 < text.length() ? int(text[i + 1].GetValue()) : 0;
            if (tail > TBase && tail < TBase + TCount) {
                syllable += tail - TBase;
                ++i;
            }
            out += wxUniChar(syllable);
        } else {
            out += wxUniChar(c);
        }
    }
    return out;
#endif
}

wxString displayChord(const wxString &chord) {
#ifdef __WXOSX__
    return chord;
#else
    if (chord.Contains(wxString::FromUTF8("⌘"))) return {};
    wxString text = chord;
    text.Replace(wxString::FromUTF8("⌥"), "Alt");
    if (text.StartsWith("Num")) text = wxString::FromUTF8("키패드 ") + text.Mid(3);
    return text;
#endif
}

} // namespace Text
