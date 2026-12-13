#pragma once

#include "platform/FileAssociations.h"

#include <wx/dialog.h>
#include <functional>
#include <vector>

class wxButton;
class wxCheckBox;
class wxScrolledWindow;
class wxStaticText;

// A dialog modal to its parent's window that does not block the code showing it: a sheet on macOS,
// elsewhere a dialog that disables the parent window until it closes.
class WindowModalDialog : public wxDialog {
public:
    using wxDialog::wxDialog;
    // Shows the dialog. When it closes it destroys itself, then calls `closed` with the button id
    // (wxID_CANCEL for the close box and Escape).
    void open(std::function<void(int id)> closed = {});
    // Ends a dialog shown with open(); hides one shown with Show().
    void close(int id);
    bool isOpen() const { return m_open; }

private:
    void finished(int id);

    std::function<void(int)> m_closed;
    wxWindow *m_disabled = nullptr;
    bool m_open = false;
    bool m_sheet = false;
};

// Chooses the formats TView opens from the file manager, like the macOS app's association pane.
class FileAssociationDialog : public WindowModalDialog {
public:
    explicit FileAssociationDialog(wxWindow *parent, std::vector<AssociationFormat> formats = FileAssociations::supported(),
                                   FileAssociations::Backend backend = FileAssociations::systemBackend());
    // Shows the dialog modal to `parent`'s window and returns at once; it is destroyed when closed.
    static void present(wxWindow *parent);

    // As the 닫기 button: ignored while formats are being connected.
    void requestClose();
    wxString statusText() const;
    wxScrolledWindow *list() const { return m_list; }

private:
    struct Row {
        size_t format;
        wxCheckBox *box;
        wxStaticText *app;
        bool connected = false;
    };

    void refresh();
    void selectionChanged();
    std::vector<Row *> selectableImages();
    void toggleImages();
    void apply();
    void step();
    void associateNext();
    void endRun(const wxString &status);
    void setStatus(const wxString &text);
    bool opensWithTView(const AssociationFormat &format) const;

    std::vector<AssociationFormat> m_formats;
    FileAssociations::Backend m_backend;
    std::vector<Row> m_rows;
    wxScrolledWindow *m_list = nullptr;
    wxStaticText *m_status = nullptr;
    wxString m_statusText; // as set, before wrapping
    wxButton *m_apply = nullptr;
    wxButton *m_close = nullptr;
    wxButton *m_selectImages = nullptr;
    bool m_applying = false;
    // Windows: the user picks defaults in the system settings, so the list refreshes on return.
    bool m_awaitingSettings = false;
    std::vector<size_t> m_queue;
    size_t m_next = 0;
    int m_count = 0;
};

namespace FirstRun {
// Asks once whether to choose the formats TView opens (Store flag "didOfferFileAssociations"), modal to
// `window` but without blocking; "파일 형식 선택…" then presents the FileAssociationDialog.
void offerFileAssociations(wxWindow *window);
} // namespace FirstRun
