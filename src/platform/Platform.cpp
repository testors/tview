#include "Platform.h"

#include <wx/filename.h>
#include <wx/utils.h>

// The parts of Platform.h that work the same everywhere; the rest is in Platform_win.cpp,
// Platform_linux.cpp and Platform_mac.mm.
namespace Platform {

// Explorer, the desktop's file manager (xdg-open) or Finder.
void openFolder(const wxString &path) { wxLaunchDefaultApplication(path); }

} // namespace Platform
