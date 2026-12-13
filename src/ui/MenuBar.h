#pragma once

#include <functional>

class wxMenuBar;
class ViewerFrame;

// The macOS menu bar, filled from the active viewer. AppKit asks a menu to fill itself whenever
// it opens and also whenever it matches a key press against menu shortcuts, so every menu is
// rebuilt often, sometimes while AppKit is already updating another one.
namespace MenuBar {
// `viewer(create)` gives the active viewer or nullptr; with `create`, it makes one when none is open.
wxMenuBar *create(std::function<ViewerFrame *(bool create)> viewer);
} // namespace MenuBar
