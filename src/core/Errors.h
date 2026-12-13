#pragma once

#include <wx/string.h>
#include <stdexcept>

// A user-facing failure. `message` is shown as is, in Korean.
struct TViewError : std::runtime_error {
    wxString message;
    explicit TViewError(const wxString &text) : std::runtime_error(text.utf8_string()), message(text) {}
};

// Thrown by long-running work after its cancel flag is set.
struct CancelledError {};

// Thrown by a writer given to FileOps::writeToAvailable when its target name is taken.
struct FileExistsError {};

// Korean text in sources: wxString from UTF-8 regardless of the compiler's execution charset.
inline wxString K(const char *utf8) { return wxString::FromUTF8(utf8); }
