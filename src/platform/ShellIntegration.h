#pragma once

#include "WindowsRegistry.h"

#include <wx/string.h>
#include <vector>

// The file manager context menu command "TView로 일괄 처리", like the Finder service on macOS.
// It starts `tview --batch <selected items>`. On macOS the service is declared in Info.plist and
// handled through Platform::setBatchServiceHandler, so supported() is false there.
namespace ShellIntegration {

bool supported();
bool isInstalled();
void install();   // throws TViewError
void uninstall(); // throws TViewError
// A checkbox label for the preferences: where the command appears.
wxString description();

// "TView로 일괄 처리"
wxString title();

// Built by shared code so that tests check them on every system.
struct File {
    wxString path;
    wxString content;
    bool executable = false;
};
// Dolphin service menu, Nautilus script and Nemo action below `dataHome` (~/.local/share).
std::vector<File> linuxFiles(const wxString &binary, const wxString &dataHome);
// Explorer verbs for images and folders.
std::vector<WindowsRegistry::Value> windowsValues(const wxString &exe);
std::vector<wxString> windowsKeys();

} // namespace ShellIntegration
