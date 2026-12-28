#include "Shortcuts.h"
#include "Text.h"

#include <wx/event.h>
#include <wx/defs.h>

namespace Shortcuts {
namespace {

struct Entry {
    Action action;
    const char *label;
    std::vector<wxString> keys;
};

std::vector<wxString> keys(std::initializer_list<const char *> items) {
    std::vector<wxString> out;
    for (const char *item : items) out.push_back(wxString::FromUTF8(item));
    return out;
}

const std::vector<Entry> &table() {
    static const std::vector<Entry> entries = {
        {Action::open, "파일 열기…", keys({"Ctrl+O", "⌘+O"})},
        {Action::folder, "폴더 열기…", keys({"F"})},
        {Action::close, "파일 닫기", keys({"F4"})},
        {Action::quit, "종료", keys({"X", "Esc", "Ctrl+W"})},
        {Action::reveal, "파일 관리자에서 보기", keys({"Ctrl+Enter"})},
        {Action::newWindow, "새 창 열기", keys({"Ctrl+N", "⌘+N"})},
        {Action::copy, "이미지 복사", keys({"Ctrl+C", "⌘+C"})},
        {Action::list, "이미지 선택…", keys({"Enter"})},
        {Action::next, "다음 페이지", keys({"⌘+→", "PgDn", "Num."})},
        {Action::prev, "이전 페이지", keys({"⌘+←", "PgUp", "Backspace", "Num0"})},
        {Action::first, "첫 이미지", keys({"⌘+↑", "Home", "Ctrl+Home"})},
        {Action::last, "마지막 이미지", keys({"⌘+↓", "End", "Ctrl+End"})},
        {Action::nextTen, "10장 앞으로", keys({"⌥+Shift+→", "Ctrl+PgDn"})},
        {Action::prevTen, "10장 뒤로", keys({"⌥+Shift+←", "Ctrl+PgUp"})},
        {Action::nextFile, "다음 이미지 (한 장)", keys({"Shift+→", "Shift+PgDn"})},
        {Action::prevFile, "이전 이미지 (한 장)", keys({"Shift+←", "Shift+PgUp"})},
        {Action::nextAlbum, "다음 폴더 또는 압축 파일", keys({"]"})},
        {Action::prevAlbum, "이전 폴더 또는 압축 파일", keys({"["})},
        {Action::left, "왼쪽", keys({"←"})},
        {Action::right, "오른쪽", keys({"→"})},
        {Action::up, "위", keys({"↑"})},
        {Action::down, "아래", keys({"↓"})},
        {Action::space, "아래로 넘기기", keys({"Space"})},
        {Action::original, "원본 크기 (100%)", keys({"0"})},
        {Action::fit, "창 맞춤", keys({"9", "1"})},
        {Action::width, "폭 맞춤", keys({"8"})},
        {Action::spread, "스마트 두 장 보기 (좌 → 우)", keys({"7"})},
        {Action::manga, "스마트 두 장 보기 (우 → 좌)", keys({"6"})},
        {Action::webtoon, "웹툰 보기", keys({"5"})},
        {Action::pair, "두 장 보기 전환", keys({"2"})},
        {Action::cover, "첫 장을 표지로 보기", keys({"Shift+S"})},
        {Action::stretch, "작은 그림도 꽉 차게 보기", keys({"Z"})},
        {Action::zoomIn, "확대", keys({"=", "+", "Ctrl+=", "Ctrl++", "⌘+=", "⌘++", "Ctrl+Shift+="})},
        {Action::zoomOut, "축소", keys({"-", "Ctrl+-", "⌘+-"})},
        {Action::fineIn, "1% 확대", keys({"Shift+=", "Shift++"})},
        {Action::fineOut, "1% 축소", keys({"Shift+-"})},
        {Action::actual, "확대율 100%", keys({"Shift+8", "*"})},
        {Action::reset, "확대·축소 해제", keys({"⌥+0"})},
        {Action::rotateLeft, "왼쪽으로 회전", keys({"Ctrl+L", "⌘+L"})},
        {Action::rotateRight, "오른쪽으로 회전", keys({"Ctrl+R", "⌘+R"})},
        {Action::fullscreen, "전체 화면", keys({"Ctrl+⌘+F", "⌥+Enter", "F11"})},
        {Action::maximize, "창 최대화", keys({"M"})},
        {Action::floating, "항상 위에 표시", keys({"Ctrl+A"})},
        {Action::info, "이미지 정보 (EXIF)", keys({"Tab"})},
        {Action::bar, "컨트롤 바 고정", keys({"Shift+`"})},
        {Action::top, "메뉴 막대 고정", keys({"`"})},
        {Action::zoomMenu, "줌 컨트롤 표시", keys({"/"})},
        {Action::fileMenu, "파일 메뉴", keys({"⌥+F"})},
        {Action::imageMenu, "이미지 메뉴", keys({"⌥+I"})},
        {Action::bookmarkMenu, "북마크 메뉴", keys({"⌥+B"})},
        {Action::slideMenu, "슬라이드 쇼 메뉴", keys({"⌥+W"})},
        {Action::bookmark, "북마크 추가", keys({"B"})},
        {Action::recentBookmark, "최근 북마크 열기", keys({"Ctrl+B"})},
        {Action::stop, "슬라이드 쇼 중지", keys({"Ctrl+0"})},
        {Action::shortcuts, "단축키 안내", keys({"⌘+/", "Ctrl+/"})},
        {Action::about, "TView에 관하여", keys({"F1"})},
        {Action::animNext, "다음 프레임", keys({".", "⌥+]", "⌥+PgDn"})},
        {Action::animPrev, "이전 프레임", keys({",", "⌥+[", "⌥+PgUp"})},
        {Action::animFirst, "첫 프레임", keys({"Shift+,", "⌥+Home"})},
        {Action::animLast, "마지막 프레임", keys({"Shift+.", "⌥+End"})},
        {Action::animPlay, "애니메이션 재생·정지", keys({"⌥+Space", "⌥+Pause"})},
        {Action::animInfo, "애니메이션 정보", keys({"⌥+A"})},
        {Action::randomNext, "무작위 다음 페이지", keys({"⌥+⌘+→", "Ctrl+⌥+PgDn"})},
        {Action::randomPrev, "무작위 이전 페이지", keys({"⌥+⌘+←", "Ctrl+⌥+PgUp"})},
        {Action::copyExif, "EXIF 정보 복사", keys({"Ctrl+Shift+C"})},
        {Action::copyPath, "경로 복사", keys({"Ctrl+⌥+Shift+C"})},
        {Action::copyView, "보이는 이미지 복사", keys({"Ctrl+⌥+C"})},
        {Action::copyFile, "파일 복사", keys({"⌥+C"})},
        {Action::trash, "휴지통으로 이동", keys({"⌘+Backspace", "Del"})},
        {Action::deleteFile, "영구 삭제…", keys({"Shift+Del"})},
        {Action::gps, "지도에서 위치 보기", keys({"Ctrl+Shift+G"})},
        {Action::editor, "외부 편집기로 열기", keys({"Ctrl+E"})},
        {Action::printImage, "인쇄…", keys({"Ctrl+P", "⌘+P"})},
        {Action::wallpaper, "바탕 화면으로 설정", keys({"Ctrl+⌥+W"})},
        {Action::rename, "이름 변경…", keys({"⌘+Enter", "F2"})},
        {Action::shelfCopy, "첫 보관함으로 복사", keys({"Insert", "⌥+1", "⌘+Shift+C"})},
        {Action::shelfMove, "첫 보관함으로 이동", keys({"Ctrl+Insert", "Ctrl+⌥+1", "⌘+Shift+M"})},
        {Action::shelfMenu, "사진 보관함 메뉴", keys({"⌥+P"})},
        {Action::frame, "창 테두리 전환", keys({"Shift+F5"})},
        {Action::mini, "전체 화면 미니 타이틀", keys({"Shift+Tab"})},
        {Action::fitWindow, "이미지에 창 맞추기", keys({"Ctrl+*", "Ctrl+Shift+8"})},
        {Action::groupMenu, "그룹 메뉴", keys({"⌥+G"})},
        {Action::sortMenu, "정렬 메뉴", keys({"⌥+S"})},
        {Action::preferences, "환경 설정…", keys({"⌘+,", "F5"})},
        {Action::center, "가운데로 이동", keys({"Num5"})},
        {Action::upperLeft, "왼쪽 위로 이동", keys({"Num7"})},
        {Action::upperRight, "오른쪽 위로 이동", keys({"Num9"})},
        {Action::lowerLeft, "왼쪽 아래로 이동", keys({"Num1"})},
        {Action::lowerRight, "오른쪽 아래로 이동", keys({"Num3"})},
        {Action::nearest, "필터 끄기", keys({"U"})},
        {Action::smooth, "부드럽게", keys({"I"})},
        {Action::sharpen, "부드럽게·선명하게", keys({"S"})},
        {Action::negative, "색 반전", keys({"Ctrl+I"})},
        {Action::gamma, "감마 보정…", keys({"Ctrl+G"})},
        {Action::flip, "상하 뒤집기", keys({"Ctrl+F"})},
        {Action::mirror, "좌우 뒤집기", keys({"Ctrl+M"})},
        {Action::transparency, "투명 배경 변경", keys({"⌥+T"})},
        {Action::gray, "흑백", keys({"Ctrl+Y"})},
        {Action::sepia, "세피아", keys({"Ctrl+Shift+S"})},
        {Action::rotateZero, "회전 초기화", keys({"⌥+↑"})},
        {Action::rotate90Left, "왼쪽 90°", keys({"⌥+←"})},
        {Action::rotate90Right, "오른쪽 90°", keys({"⌥+→"})},
        {Action::rotate180, "180° 회전", keys({"⌥+↓"})},
        {Action::zoomLock, "확대율 고정", keys({"Ctrl+K"})},
        {Action::layerPanel, "레이어 패널", keys({"L"})},
    };
    return entries;
}

// The table follows the enum order.
const Entry &entry(Action action) { return table()[size_t(action)]; }

} // namespace

const std::vector<Action> &allActions() {
    static const std::vector<Action> actions = [] {
        std::vector<Action> out;
        for (const Entry &e : table()) out.push_back(e.action);
        return out;
    }();
    return actions;
}

wxString label(Action action) { return wxString::FromUTF8(entry(action).label); }
const std::vector<wxString> &keys(Action action) { return entry(action).keys; }

std::vector<wxString> displayKeys(Action action) {
    std::vector<wxString> out;
    for (const wxString &key : keys(action)) {
        const wxString text = Text::displayChord(key);
        if (!text.empty()) out.push_back(text);
    }
    return out;
}

wxString hint(Action action) {
    const std::vector<wxString> shown = displayKeys(action);
    return shown.empty() ? wxString() : shown.front();
}

const Action *binding(const wxString &chord) {
    static const std::unordered_map<std::wstring, Action> map = [] {
        std::unordered_map<std::wstring, Action> out;
        for (const Entry &e : table())
            for (const wxString &key : e.keys) out.emplace(key.ToStdWstring(), e.action);
        return out;
    }();
    const auto found = map.find(chord.ToStdWstring());
    return found == map.end() ? nullptr : &found->second;
}

namespace {

// Shifted symbols on a US keyboard, written as the key they sit on.
wxChar shiftedBase(wxChar c) {
    static const char *from = "!@#$%^&*()_+{}|:\"<>?~", *to = "1234567890-=[]\\;',./`";
    for (int i = 0; from[i]; ++i)
        if (c == wxChar(from[i])) return wxChar(to[i]);
    return c;
}

// Physical key positions, for layouts and input methods that produce no ASCII key.
wxString physicalKey(unsigned rawCode, unsigned rawFlags) {
#if defined(__WXMSW__)
    (void)rawFlags;
    if ((rawCode >= '0' && rawCode <= '9') || (rawCode >= 'A' && rawCode <= 'Z')) return wxString(wxChar(rawCode));
    switch (rawCode) {
    case 0xBA: return ";";
    case 0xBB: return "=";
    case 0xBC: return ",";
    case 0xBD: return "-";
    case 0xBE: return ".";
    case 0xBF: return "/";
    case 0xC0: return "`";
    case 0xDB: return "[";
    case 0xDC: return "\\";
    case 0xDD: return "]";
    case 0xDE: return "'";
    default: return {};
    }
#elif defined(__WXOSX__)
    (void)rawFlags;
    // macOS virtual key codes (ANSI layout).
    static const char *codes[] = {"A", "S", "D", "F", "H", "G", "Z", "X", "C", "V", nullptr, "B", "Q", "W", "E", "R",
                                  "Y", "T", "1", "2", "3", "4", "6", "5", "=", "9", "7", "-", "8", "0", "]", "O",
                                  "U", "[", "I", "P", nullptr, "L", "J", "'", "K", ";", "\\", ",", "/", "N", "M", ".",
                                  nullptr, nullptr, "`"};
    if (rawCode < sizeof(codes) / sizeof(codes[0]) && codes[rawCode]) return codes[rawCode];
    return {};
#else
    (void)rawCode;
    // XKB key codes are Linux evdev codes plus 8.
    static const char *rows[] = {nullptr, nullptr, "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", nullptr, nullptr,
                                 "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "[", "]", nullptr, nullptr,
                                 "A", "S", "D", "F", "G", "H", "J", "K", "L", ";", "'", "`", nullptr, "\\",
                                 "Z", "X", "C", "V", "B", "N", "M", ",", ".", "/"};
    if (rawFlags < 8) return {};
    const unsigned code = rawFlags - 8;
    if (code < sizeof(rows) / sizeof(rows[0]) && rows[code]) return rows[code];
    return {};
#endif
}

} // namespace

wxString chord(const Keys &k) {
    wxString name;
    switch (k.keyCode) {
    case WXK_RETURN: case WXK_NUMPAD_ENTER: name = "Enter"; break;
    case WXK_TAB: case WXK_NUMPAD_TAB: name = "Tab"; break;
    case WXK_SPACE: case WXK_NUMPAD_SPACE: name = "Space"; break;
    case WXK_BACK: name = "Backspace"; break;
    case WXK_ESCAPE: name = "Esc"; break;
    case WXK_HOME: case WXK_NUMPAD_HOME: name = "Home"; break;
    case WXK_END: case WXK_NUMPAD_END: name = "End"; break;
    case WXK_PAGEUP: case WXK_NUMPAD_PAGEUP: name = "PgUp"; break;
    case WXK_PAGEDOWN: case WXK_NUMPAD_PAGEDOWN: name = "PgDn"; break;
    case WXK_LEFT: case WXK_NUMPAD_LEFT: name = wxString::FromUTF8("←"); break;
    case WXK_RIGHT: case WXK_NUMPAD_RIGHT: name = wxString::FromUTF8("→"); break;
    case WXK_UP: case WXK_NUMPAD_UP: name = wxString::FromUTF8("↑"); break;
    case WXK_DOWN: case WXK_NUMPAD_DOWN: name = wxString::FromUTF8("↓"); break;
    case WXK_INSERT: case WXK_NUMPAD_INSERT: name = "Insert"; break;
    case WXK_DELETE: case WXK_NUMPAD_DELETE: name = "Del"; break;
    case WXK_PAUSE: name = "Pause"; break;
    // The numeric keypad, as in the macOS app: 1 3 5 7 9 0 . move; 2 4 6 8 act like digits.
    case WXK_NUMPAD_DECIMAL: case WXK_NUMPAD_SEPARATOR: name = "Num."; break;
    case WXK_NUMPAD_MULTIPLY: name = "*"; break;
    case WXK_NUMPAD_ADD: name = "+"; break;
    case WXK_NUMPAD_SUBTRACT: name = "-"; break;
    case WXK_NUMPAD_DIVIDE: name = "/"; break;
    case WXK_NUMPAD_EQUAL: name = "="; break;
    default: break;
    }
    if (name.empty() && k.keyCode >= WXK_F1 && k.keyCode <= WXK_F24) name = wxString::Format("F%d", k.keyCode - WXK_F1 + 1);
    if (name.empty() && k.keyCode >= WXK_NUMPAD0 && k.keyCode <= WXK_NUMPAD9) {
        const int digit = k.keyCode - WXK_NUMPAD0;
        name = (digit % 2 == 1 || digit == 0) ? wxString::Format("Num%d", digit) : wxString::Format("%d", digit);
    }
    if (name.empty()) {
        int code = k.keyCode;
        if (code >= 'a' && code <= 'z') code -= 32;
        if (code >= 'A' && code <= 'Z') {
            name = wxString(wxChar(code));
        } else if (code > 32 && code < 127) {
            name = wxString(k.shift ? shiftedBase(wxChar(code)) : wxChar(code));
        } else {
            name = physicalKey(k.rawCode, k.rawFlags);
        }
    }
    if (name.empty()) return {};
    wxString out;
    if (k.ctrl) out += "Ctrl+";
    if (k.alt) out += wxString::FromUTF8("⌥+");
    if (k.cmd) out += wxString::FromUTF8("⌘+");
    if (k.shift) out += "Shift+";
    return out + name;
}

wxString chord(const wxKeyEvent &event) {
    Keys k;
    k.keyCode = event.GetKeyCode();
    k.unicode = event.GetUnicodeKey();
#ifdef __WXOSX__
    k.ctrl = event.RawControlDown();
    k.cmd = event.CmdDown();
#else
    k.ctrl = event.ControlDown();
    k.cmd = event.MetaDown();
#endif
    k.alt = event.AltDown();
    k.shift = event.ShiftDown();
    k.rawCode = event.GetRawKeyCode();
    k.rawFlags = event.GetRawKeyFlags();
    return chord(k);
}

} // namespace Shortcuts
