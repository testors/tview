#pragma once

#include <wx/string.h>
#include <functional>

struct Page;

// File changes made from the viewer and by batch processing. Writes never replace an existing file.
namespace FileOps {

// The local file of a page; archive entries cannot be changed in place. Throws TViewError.
wxString requireFile(const Page &page);
// Renames a page's file within its folder and returns the new path. Throws TViewError.
wxString rename(const Page &page, const wxString &name);
// Moves a page's file to the trash and returns its path there (empty when the system does not say),
// or deletes it permanently and returns an empty string. Throws TViewError.
wxString remove(const Page &page, bool permanently);
// Copies or moves `file` into `folder`, numbering the name when it is taken. Returns the new path.
wxString transfer(const wxString &file, const wxString &folder, bool move);

// Calls `write` with `target`, then "name (2).ext", "name (3).ext", … while it throws FileExistsError.
wxString writeToAvailable(const wxString &target, const std::function<void(const wxString &)> &write);
// Moves without replacing: throws FileExistsError when `to` exists, TViewError on other failures.
// Moves across volumes by copying.
void exclusiveMove(const wxString &from, const wxString &to);
// Copies without replacing, keeping the modification time. Same errors as exclusiveMove.
void exclusiveCopy(const wxString &from, const wxString &to);
// Writes `size` bytes to a new file; FileExistsError when `to` exists.
void exclusiveWrite(const wxString &to, const void *data, size_t size);

// Undo of a rename, a move or a trash: moves `from` back to `to` and clears the trash record when
// `from` is in the trash. Throws TViewError when `to` is taken.
void moveBack(const wxString &from, const wxString &to);

} // namespace FileOps
