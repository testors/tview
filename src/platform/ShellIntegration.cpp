#include "ShellIntegration.h"
#include "DesktopEntry.h"
#include "core/Errors.h"

namespace ShellIntegration {
namespace {
wxString shellQuote(const wxString &text) {
    wxString quoted = text;
    quoted.Replace("'", "'\\''");
    return "'" + quoted + "'";
}
} // namespace

wxString title() { return K("TView로 일괄 처리"); }

std::vector<File> linuxFiles(const wxString &binary, const wxString &dataHome) {
    const wxString exec = DesktopEntry::quoteArgument(binary) + " --batch %F";
    const wxString types = "image/*;inode/directory;";
    const wxString dolphin = "[Desktop Entry]\n"
                             "Type=Service\n"
                             "MimeType=" + types + "\n"
                             "Actions=tviewBatch;\n"
                             "\n"
                             "[Desktop Action tviewBatch]\n"
                             "Name=" + title() + "\n"
                             "Icon=tview\n"
                             "Exec=" + exec + "\n";
    // Nautilus runs scripts in the folder shown, with the selected items as arguments.
    const wxString nautilus = "#!/bin/sh\nexec " + shellQuote(binary) + " --batch \"$@\"\n";
    const wxString nemo = "[Nemo Action]\n"
                          "Name=" + title() + "\n" +
                          K("Comment=선택한 이미지와 폴더를 TView로 일괄 처리합니다.\n") +
                          "Exec=" + exec + "\n"
                          "Icon-Name=tview\n"
                          "Selection=notnone\n"
                          "Mimetypes=" + types + "\n"
                          "Quote=double\n";
    return {{dataHome + "/kio/servicemenus/tview-batch.desktop", dolphin, true},
            {dataHome + "/nautilus/scripts/" + title(), nautilus, true},
            {dataHome + "/nemo/actions/tview-batch.nemo_action", nemo, false}};
}

std::vector<wxString> windowsKeys() {
    return {"Software\\Classes\\SystemFileAssociations\\image\\shell\\TViewBatch", "Software\\Classes\\Directory\\shell\\TViewBatch"};
}

std::vector<WindowsRegistry::Value> windowsValues(const wxString &exe) {
    std::vector<WindowsRegistry::Value> values;
    for (const wxString &key : windowsKeys()) {
        values.push_back({key, {}, title()});
        values.push_back({key, "MUIVerb", title()});
        values.push_back({key, "Icon", WindowsRegistry::icon(exe)});
        // One command for any number of selected items; Explorer still starts a process per item,
        // and the running instance merges them (SingleInstance).
        values.push_back({key, "MultiSelectModel", "Player"});
        values.push_back({key + "\\command", {}, WindowsRegistry::command(exe, "--batch \"%1\"")});
    }
    return values;
}

} // namespace ShellIntegration
