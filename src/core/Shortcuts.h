#pragma once

#include <wx/string.h>
#include <unordered_map>
#include <vector>

class wxKeyEvent;

// Viewer commands, in the macOS app's order and with its names and keys.
enum class Action {
    open, folder, close, quit, reveal, newWindow, copy, list, next, prev,
    first, last, nextTen, prevTen, nextFile, prevFile, nextAlbum, prevAlbum,
    left, right, up, down, space, original, fit, width, spread, manga, webtoon,
    pair, cover, stretch, zoomIn, zoomOut, fineIn, fineOut, actual, reset,
    rotateLeft, rotateRight, fullscreen, maximize, floating, info, bar, top, zoomMenu, fileMenu,
    imageMenu, bookmarkMenu, slideMenu, bookmark, recentBookmark, stop, shortcuts, about,
    animNext, animPrev, animFirst, animLast, animPlay, animInfo, randomNext, randomPrev,
    copyExif, copyPath, copyView, copyFile, trash, deleteFile, gps, editor, printImage, wallpaper,
    rename, shelfCopy, shelfMove, shelfMenu, frame, mini, fitWindow, groupMenu, sortMenu, preferences,
    center, upperLeft, upperRight, lowerLeft, lowerRight, nearest, smooth, sharpen, negative, gamma,
    flip, mirror, transparency, gray, sepia, rotateZero, rotate90Left, rotate90Right, rotate180, zoomLock, layerPanel
};

namespace Shortcuts {

const std::vector<Action> &allActions();
wxString label(Action action);
// Every chord bound to the action, including the ⌘ variants (Command on macOS, the Windows key elsewhere).
const std::vector<wxString> &keys(Action action);
// Chords as shown on this system (Text::displayChord).
std::vector<wxString> displayKeys(Action action);
// The first chord to show next to a menu item, or an empty string.
wxString hint(Action action);
// The action bound to a chord, or nullptr.
const Action *binding(const wxString &chord);

// The chord for a key press, written like the table: "Ctrl+O", "Shift+←", "⌥+F", "Num5".
// Printable keys use their unshifted US position, so Shift+8 is "Shift+8" on every layout.
wxString chord(const wxKeyEvent &event);
struct Keys {
    int keyCode = 0;         // wxKeyEvent::GetKeyCode()
    wxChar unicode = 0;      // wxKeyEvent::GetUnicodeKey()
    bool ctrl = false;       // the Control key (RawControlDown on macOS)
    bool alt = false;        // Alt / Option
    bool cmd = false;        // Command on macOS, the Windows key elsewhere
    bool shift = false;
    unsigned rawCode = 0;    // GetRawKeyCode(): Windows virtual key, macOS key code
    unsigned rawFlags = 0;   // GetRawKeyFlags(): X11/Wayland hardware key code on Linux
};
wxString chord(const Keys &keys);

} // namespace Shortcuts
