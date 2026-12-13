#pragma once

#include <wx/string.h>
#include <vector>

namespace Formats {

// zip, cbz, 7z, cb7, rar, cbr
const std::vector<wxString> &archiveExtensions();
// Every lowercased extension this build decodes (Codec::extensions()).
const std::vector<wxString> &imageExtensions();

bool isArchiveExtension(const wxString &extension);
bool isArchive(const wxString &path); // an archive file, not a folder named like one
bool isImage(const wxString &path);   // by extension
bool isFolder(const wxString &path);
// Camera RAW and layered documents that hide behind a JPEG of the same name when grouping.
bool isRawOrDocument(const wxString &extension);
// Camera RAW extensions, decoded when LibRaw is available.
const std::vector<wxString> &rawExtensions();
bool isRawExtension(const wxString &extension);

// File dialog wildcard: images and archives, images, archives, all files.
wxString dialogWildcard();

} // namespace Formats
