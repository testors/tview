#pragma once

#include <wx/event.h>
#include <wx/string.h>
#include <functional>
#include <memory>
#include <vector>

class wxTimer;

// Windows and Linux start a new process for every double click or context menu command. The first
// process listens on a per-user endpoint (a Unix domain socket, a named pipe on Windows); later ones
// hand their paths over and exit.
//
//   SingleInstance instance;
//   if (instance.forward(paths, batch)) return false;   // another TView took them
//   instance.onOpen = [](const std::vector<wxString> &paths) { … };
//   instance.onBatch = [](const std::vector<wxString> &paths) { … };
//   instance.listen();
//   instance.submit(paths, batch);                      // this process's own command line
//
// Callbacks run on the main thread from the event loop.
class SingleInstance : public wxEvtHandler {
public:
    // An empty name means the per-user default; tests pass unique names.
    explicit SingleInstance(const wxString &name = {});
    ~SingleInstance() override;
    SingleInstance(const SingleInstance &) = delete;
    SingleInstance &operator=(const SingleInstance &) = delete;

    // Sends the request to a running instance. True when it took the request; this process should then
    // exit. When false, this process holds the startup lock until listen(), so that launches at the same
    // time wait for it and then deliver to it instead of becoming primaries themselves.
    bool forward(const std::vector<wxString> &paths, bool batch, int timeoutMs = 1500);
    // Becomes the primary instance. False when another instance already listens. Replaces an endpoint
    // left behind by a crashed instance.
    bool listen();
    // Handles this process's own request exactly like a forwarded one, so that its batch merges with the
    // files Explorer hands to the processes it starts at the same time.
    void submit(const std::vector<wxString> &paths, bool batch);

    // Empty paths when TView was started again without files: show a window then.
    std::function<void(const std::vector<wxString> &)> onOpen;
    std::function<void(const std::vector<wxString> &)> onBatch;

    wxString name() const { return m_name; }
    // The socket file (Unix) or pipe name (Windows) the primary listens on.
    wxString endpoint() const;
    // Requests for batch processing that arrive within this many milliseconds form one list.
    static constexpr int batchMergeMs = 400;

    struct Server;

private:
    bool lock(int timeoutMs);
    void unlock();
    void flushBatch();

    wxString m_name;
#ifdef __WINDOWS__
    void *m_lock = nullptr; // HANDLE
#else
    int m_lock = -1;
#endif
    std::unique_ptr<Server> m_server;
    std::vector<wxString> m_pendingBatch;
    std::unique_ptr<wxTimer> m_batchTimer;
};
