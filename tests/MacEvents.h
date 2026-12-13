#pragma once

class wxWindow;

// macOS only: key presses delivered through AppKit's own dispatch ([NSApp sendEvent:]), where ⌘
// keys are first matched against the menu bar, which makes AppKit fill its menus.
namespace MacEvents {
// Makes the window key; false when AppKit refuses (no window server session).
bool makeKey(wxWindow *window);
// Virtual key codes from Carbon's Events.h.
constexpr unsigned short keyZero = 0x1D, keyEqual = 0x18, keyA = 0x00, keyW = 0x0D, keyZ = 0x06;
void pressCommand(wxWindow *window, const char *characters, unsigned short keyCode);
// Calls each menu bar menu's delegate twice in a row, as AppKit does while matching a ⌘ key.
void fillMenusLikeAppKit();
} // namespace MacEvents
