#pragma once

#include <wx/colour.h>
#include <wx/image.h>
#include <wx/string.h>
#include <cstdint>
#include <utility>
#include <vector>

// Test files built in code, so the suite needs no binary fixtures.
namespace Fixtures {

using Data = std::vector<uint8_t>;

wxImage solid(int width, int height, const wxColour &color, bool alpha = false);
Data png(int width, int height, const wxColour &color = *wxRED);
Data pngOf(const wxImage &image);
Data jpegOf(const wxImage &image, int quality = 95);
// Writes bytes to `folder/name` and returns the path.
wxString write(const wxString &folder, const wxString &name, const Data &bytes);
wxString writeImage(const wxString &folder, const wxString &name, int width, int height, const wxColour &color = *wxRED);
// A zip archive with the given entries (name, bytes).
void writeZip(const wxString &path, const std::vector<std::pair<wxString, Data>> &entries);
// A GIF of 1×1 frames, red and blue alternating, with delays in hundredths and a NETSCAPE loop count (-1: none).
Data gif(const std::vector<int> &delays, int loops);
// An animated PNG of solid frames with delays in hundredths of a second.
Data apng(const std::vector<wxColour> &colors, const std::vector<int> &delays, int width = 4, int height = 3);
// A PSD with an 8-bit RGBA composite of `pixels` (row-major 0xAARRGGBB); `exif` goes in resource 1058.
Data psd(int width, int height, const std::vector<uint32_t> &pixels, const Data &exif = {});
// The TIFF block of an EXIF segment with an orientation and optional GPS coordinates.
Data exifTiff(int orientation, double latitude = 0, double longitude = 0, bool gps = false);
// A JPEG whose top-left 4×4 corner is red on green, with an EXIF block.
Data jpegWithExif(int width, int height, int orientation, double latitude = 0, double longitude = 0, bool gps = false);
// Splices an EXIF APP1 segment into a JPEG.
Data withExif(const Data &jpeg, const Data &tiff);

} // namespace Fixtures
