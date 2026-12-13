#pragma once

#include <wx/string.h>
#include <string>

// Text handling of the freedesktop.org trash specification, used by Platform_linux.cpp. Plain string
// work, so that tests check it on every system.
//   <trash>/files/<name>            the trashed file
//   <trash>/info/<name>.trashinfo   where it came from and when
// <trash> is $XDG_DATA_HOME/Trash, $topdir/.Trash/$uid or $topdir/.Trash-$uid.
namespace FreedesktopTrash {

// Percent-encodes the bytes of a path for the Path key; '/' and unreserved characters stay.
std::string encodePath(const std::string &path);
std::string decodePath(const std::string &encoded);
// The .trashinfo file for `originalPath` (absolute for the home trash, relative to the top directory
// for others) deleted at `deletionDate` ("2024-05-01T12:30:00", local time).
std::string infoText(const std::string &originalPath, const std::string &deletionDate);
// True for <trash>/files/<name> of any of the three trash locations.
bool isTrashedPath(const wxString &path);
// <trash>/info/<name>.trashinfo for a trashed path; empty for other paths.
wxString infoPathFor(const wxString &trashedPath);
// The name to try at attempt `attempt` (0, 1, …) for `name`: "a.jpg", "a.2.jpg", "a.3.jpg", ….
wxString candidateName(const wxString &name, int attempt);

} // namespace FreedesktopTrash
