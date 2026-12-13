#pragma once

#include <wx/string.h>
#include <string>
#include <vector>

// Child processes on Linux and macOS (gsettings, xdg-mime, dbus-send, open): run a program with
// a time limit and collect what it prints. Windows uses the Win32 API directly and has none of this.
namespace Subprocess {

struct Result {
    bool started = false;
    bool finished = false; // exited within the time limit
    int exitCode = -1;
    std::string output; // standard output as written by the program
    bool ok() const { return finished && exitCode == 0; }
    wxString text() const { return wxString::FromUTF8(output.c_str()); }
};

#ifndef __WINDOWS__
// Runs `argv` (the program is looked up in PATH) with no input and standard error discarded.
// A program still running after `timeoutMs` is killed.
Result run(const std::vector<wxString> &argv, int timeoutMs = 10000);
// Runs the commands side by side and waits for all of them; results in the same order.
std::vector<Result> runAll(const std::vector<std::vector<wxString>> &commands, int timeoutMs = 10000);
#endif

// Starts `argv` without waiting for it, in `workingDirectory` when given. False when it could not start.
bool startDetached(const std::vector<wxString> &argv, const wxString &workingDirectory = {});

} // namespace Subprocess
