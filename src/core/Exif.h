#pragma once

#include "Bytes.h"

#include <wx/string.h>
#include <optional>
#include <vector>

// A small EXIF reader: the TIFF/EXIF/GPS directories of JPEG, PNG, WebP, TIFF and PSD files.
// Every offset is checked against the buffer; malformed data ends the walk instead of failing.
namespace Exif {

struct Field {
    wxString group; // "TIFF", "Exif" or "GPS"
    wxString key;
    wxString value;
};

struct Info {
    int orientation = 1;
    std::vector<Field> fields;
    std::optional<double> latitude, longitude;
};

// `tiff` starts with a TIFF header ("II*\0" or "MM\0*").
Info parseTiff(const Bytes &tiff);
// The EXIF block of a whole file: JPEG APP1, PNG eXIf, WebP EXIF, PSD resource 1058, or a TIFF file itself.
Bytes findBlock(const Bytes &file);
Info read(const Bytes &file);

} // namespace Exif
