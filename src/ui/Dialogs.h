#pragma once

#include <wx/string.h>

class wxWindow;

// A message with an OK button that does not block: commands that report errors keep running,
// like the macOS app's sheets.
void showMessage(wxWindow *parent, const wxString &message);
// Asks for a new file name with the part before the extension selected; empty when cancelled.
wxString askFileName(wxWindow *parent, const wxString &current);
