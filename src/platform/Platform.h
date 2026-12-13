#pragma once

#include <wx/string.h>
#include <functional>
#include <set>
#include <vector>

class wxWindow;

// Desktop integration that differs between Windows, Linux and macOS. Shared code goes in Platform.cpp;
// system calls in Platform_win.cpp, Platform_linux.cpp and Platform_mac.mm.
namespace Platform {

// Shows `path` selected in the file manager; opens its folder when selecting is not possible.
void revealInFileManager(const wxString &path);
void openFolder(const wxString &path);
// "탐색기", "파일 관리자" or "Finder", for labels such as "%s에서 보기".
wxString fileManagerName();

// Moves `path` to the trash (Recycle Bin, freedesktop.org trash, macOS Trash) and returns where it
// went, so that undo can move it back. Throws TViewError.
wxString moveToTrash(const wxString &path);
// After a file was moved back out of the trash: removes the bookkeeping the trash keeps for it
// (Windows $I… file, Linux .trashinfo). Does nothing for paths outside the trash.
void forgetTrashed(const wxString &trashedPath);
bool isInTrash(const wxString &path);

// Makes `file` the desktop picture on every screen. Throws TViewError.
void setWallpaper(const wxString &file);
// Pictures the desktop shows now, for Wallpapers::prune.
std::set<wxString> currentWallpapers();

// Opens `file` with an external editor chosen by the user: an .exe on Windows, an executable or a
// .desktop file on Linux, an .app on macOS. Throws TViewError.
void openWithApplication(const wxString &application, const wxString &file);
// Where the "외부 편집기 선택" dialog starts, and its wildcard.
wxString applicationsFolder();
wxString applicationWildcard();

// macOS: the Finder service "TView로 일괄 처리" hands the selected images and folders to `handler`
// from the event loop. Elsewhere the context menu starts `tview --batch`; this does nothing.
void setBatchServiceHandler(std::function<void(const std::vector<wxString> &)> handler);

} // namespace Platform
