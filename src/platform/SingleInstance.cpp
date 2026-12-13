#include "SingleInstance.h"
#include "core/Text.h"

#include <wx/filename.h>
#include <wx/timer.h>
#include <wx/utils.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>

#ifdef __WINDOWS__
#include <wx/msw/wrapwin.h>
#include <wx/msw/winundef.h>
#ifndef PIPE_REJECT_REMOTE_CLIENTS
#define PIPE_REJECT_REMOTE_CLIENTS 0x00000008
#endif
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

// The request on the wire: "TVI1", the payload length (32-bit little-endian), then the payload:
// one byte for batch, and per path its UTF-8 length and bytes. The primary answers "1".
namespace {
using Clock = std::chrono::steady_clock;
constexpr int lockWaitMs = 5000;
constexpr int receiveTimeoutMs = 3000;
constexpr uint32_t maxPayload = 16u << 20;

int remainingMs(Clock::time_point deadline) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return left < 0 ? 0 : int(left);
}

uint64_t fnv1a(const std::string &text) {
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return hash;
}

wxString defaultName() {
    // Pipe names are machine-wide on Windows and /tmp is shared on Linux, so the name tells users apart.
    std::string key = wxGetHomeDir().utf8_string();
#ifdef __WINDOWS__
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    key += "#" + std::to_string(session);
#else
    key += "#" + std::to_string(getuid());
#endif
    return wxString::Format("tview-%016llx", static_cast<unsigned long long>(fnv1a(key)));
}

// Paths from a command line are relative to the launching process's folder.
std::vector<wxString> absolute(const std::vector<wxString> &paths) {
    std::vector<wxString> out;
    for (const wxString &path : paths)
        if (!path.empty()) out.push_back(Text::cleanPath(path));
    return out;
}

void putLe32(std::string &out, uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) out += char((value >> shift) & 0xff);
}
uint32_t le32(const char *bytes) {
    uint32_t value = 0;
    for (int i = 3; i >= 0; --i) value = (value << 8) | uint8_t(bytes[i]);
    return value;
}

std::string encode(const std::vector<wxString> &paths, bool batch) {
    std::string payload(1, batch ? '\1' : '\0');
    for (const wxString &path : paths) {
        const std::string utf8 = path.utf8_string();
        putLe32(payload, uint32_t(utf8.size()));
        payload += utf8;
    }
    std::string message = "TVI1";
    putLe32(message, uint32_t(payload.size()));
    return message + payload;
}

bool decode(const std::string &payload, std::vector<wxString> &paths, bool &batch) {
    if (payload.empty()) return false;
    batch = payload[0] != 0;
    size_t pos = 1;
    while (pos < payload.size()) {
        if (payload.size() - pos < 4) return false;
        const uint32_t length = le32(payload.data() + pos);
        pos += 4;
        if (payload.size() - pos < length) return false;
        paths.push_back(wxString::FromUTF8(payload.data() + pos, length));
        pos += length;
    }
    return true;
}

// Reads a request with `read(buffer, size)` (all-or-nothing) and returns whether it was well formed.
template <typename Read> bool receive(Read read, std::vector<wxString> &paths, bool &batch) {
    char header[8];
    if (!read(header, sizeof header) || std::memcmp(header, "TVI1", 4) != 0) return false;
    const uint32_t length = le32(header + 4);
    if (length == 0 || length > maxPayload) return false;
    std::string payload(length, '\0');
    return read(&payload[0], length) && decode(payload, paths, batch);
}
} // namespace

#ifdef __WINDOWS__
// ---- Windows: a named pipe served by a thread with overlapped I/O, and a lock file opened without sharing.

namespace {
std::wstring pipeName(const wxString &name) { return (wxString("\\\\.\\pipe\\") + name).ToStdWstring(); }

// Waits for the overlapped operation that `started` (its BOOL result) began; false on failure, timeout or stop.
bool finish(HANDLE handle, OVERLAPPED &ov, BOOL started, HANDLE stop, DWORD timeoutMs, DWORD &transferred) {
    if (!started && GetLastError() != ERROR_IO_PENDING) return false;
    if (!started) {
        HANDLE handles[2] = {ov.hEvent, stop};
        const DWORD count = stop ? 2 : 1;
        if (WaitForMultipleObjects(count, handles, FALSE, timeoutMs) != WAIT_OBJECT_0) {
            CancelIo(handle);
            GetOverlappedResult(handle, &ov, &transferred, TRUE);
            return false;
        }
    }
    return GetOverlappedResult(handle, &ov, &transferred, FALSE) != 0;
}

bool readAll(HANDLE handle, OVERLAPPED &ov, HANDLE stop, char *buffer, DWORD size, DWORD timeoutMs) {
    for (DWORD done = 0; done < size;) {
        ResetEvent(ov.hEvent);
        DWORD count = 0;
        if (!finish(handle, ov, ReadFile(handle, buffer + done, size - done, nullptr, &ov), stop, timeoutMs, count) || count == 0)
            return false;
        done += count;
    }
    return true;
}

bool writeAll(HANDLE handle, OVERLAPPED &ov, HANDLE stop, const char *buffer, DWORD size, DWORD timeoutMs) {
    for (DWORD done = 0; done < size;) {
        ResetEvent(ov.hEvent);
        DWORD count = 0;
        if (!finish(handle, ov, WriteFile(handle, buffer + done, size - done, nullptr, &ov), stop, timeoutMs, count) || count == 0)
            return false;
        done += count;
    }
    return true;
}

HANDLE createPipe(const std::wstring &name) {
    // One instance: further clients wait for it with WaitNamedPipe. FIRST_PIPE_INSTANCE fails when
    // another process already serves the name.
    return CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr);
}

// Opens the client end; false when nobody serves the name or it stays busy past the deadline.
HANDLE connect(const std::wstring &name, Clock::time_point deadline) {
    for (;;) {
        HANDLE pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) return pipe;
        if (GetLastError() != ERROR_PIPE_BUSY) return INVALID_HANDLE_VALUE;
        const int left = remainingMs(deadline);
        if (left == 0) return INVALID_HANDLE_VALUE;
        if (!WaitNamedPipeW(name.c_str(), DWORD(left)) && GetLastError() != ERROR_SEM_TIMEOUT) Sleep(10);
    }
}

bool deliver(const wxString &name, const std::string &message, int timeoutMs) {
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    HANDLE pipe = connect(pipeName(name), deadline);
    if (pipe == INVALID_HANDLE_VALUE) return false;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    char reply = 0;
    const DWORD wait = DWORD(std::max(remainingMs(deadline), 100));
    const bool ok = ov.hEvent && writeAll(pipe, ov, nullptr, message.data(), DWORD(message.size()), wait) &&
                    readAll(pipe, ov, nullptr, &reply, 1, wait) && reply == '1';
    if (ov.hEvent) CloseHandle(ov.hEvent);
    CloseHandle(pipe);
    return ok;
}
} // namespace

struct SingleInstance::Server {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    HANDLE stop = nullptr;
    std::thread thread;

    ~Server() {
        if (thread.joinable()) {
            SetEvent(stop);
            thread.join();
        }
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        if (stop) CloseHandle(stop);
    }

    void run(SingleInstance *owner) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) return;
        while (WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) {
            ResetEvent(ov.hEvent);
            DWORD unused = 0;
            const BOOL connected = ConnectNamedPipe(pipe, &ov);
            if (!connected && GetLastError() == ERROR_PIPE_CONNECTED) {
                // The client connected between CreateNamedPipe and ConnectNamedPipe.
            } else if (!finish(pipe, ov, connected, stop, INFINITE, unused)) {
                DisconnectNamedPipe(pipe);
                continue;
            }
            std::vector<wxString> paths;
            bool batch = false;
            const auto read = [&](char *buffer, size_t size) {
                return readAll(pipe, ov, stop, buffer, DWORD(size), receiveTimeoutMs);
            };
            if (receive(read, paths, batch) && writeAll(pipe, ov, stop, "1", 1, receiveTimeoutMs)) {
                // Waits for the client to read the answer and close its end before the pipe is reset.
                char rest;
                readAll(pipe, ov, stop, &rest, 1, receiveTimeoutMs);
                owner->CallAfter([owner, paths, batch] { owner->submit(paths, batch); });
            }
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(ov.hEvent);
    }
};

wxString SingleInstance::endpoint() const { return wxString(pipeName(m_name).c_str()); }

bool SingleInstance::lock(int timeoutMs) {
    if (m_lock) return true;
    const std::wstring path = Text::joinPath(wxFileName::GetTempDir(), m_name + ".lock").ToStdWstring();
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        // No sharing: a second open fails while this one is held, and the file goes away with its process.
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            m_lock = file;
            return true;
        }
        const DWORD error = GetLastError();
        if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) || remainingMs(deadline) == 0) return false;
        Sleep(20);
    }
}

void SingleInstance::unlock() {
    if (m_lock) CloseHandle(m_lock);
    m_lock = nullptr;
}

bool SingleInstance::listen() {
    if (m_server) return true;
    lock(lockWaitMs);
    auto server = std::make_unique<Server>();
    server->pipe = createPipe(pipeName(m_name));
    server->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    unlock();
    if (server->pipe == INVALID_HANDLE_VALUE || !server->stop) return false;
    Server *raw = server.get();
    server->thread = std::thread([raw, this] { raw->run(this); });
    m_server = std::move(server);
    return true;
}

#else
// ---- Linux and macOS: a Unix domain socket served by a thread, and a lock file held with flock.

namespace {
wxString socketFolder() {
    // XDG_RUNTIME_DIR belongs to the user alone; macOS gives every user a temporary folder of their own.
    wxString runtime;
    if (wxGetEnv("XDG_RUNTIME_DIR", &runtime) && !runtime.empty() && wxFileName::DirExists(runtime)) return runtime;
    return wxFileName::GetTempDir();
}

std::string native(const wxString &path) {
    const wxCharBuffer buffer = path.fn_str();
    return buffer.data() && *buffer.data() ? std::string(buffer.data()) : path.utf8_string();
}

bool address(const wxString &path, sockaddr_un &addr) {
    const std::string bytes = native(path);
    std::memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (bytes.size() >= sizeof addr.sun_path) return false;
    std::memcpy(addr.sun_path, bytes.c_str(), bytes.size() + 1);
    return true;
}

int openSocket() {
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return fd;
}

void setTimeouts(int fd, int timeoutMs) {
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

bool sendAll(int fd, const char *data, size_t size) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    while (size > 0) {
        const ssize_t sent = send(fd, data, size, flags);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) return false;
        data += sent;
        size -= size_t(sent);
    }
    return true;
}

bool receiveAll(int fd, char *data, size_t size) {
    while (size > 0) {
        const ssize_t got = recv(fd, data, size, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        data += got;
        size -= size_t(got);
    }
    return true;
}

int connectTo(const wxString &path, int timeoutMs) {
    sockaddr_un addr;
    if (!address(path, addr)) return -1;
    const int fd = openSocket();
    if (fd < 0) return -1;
    setTimeouts(fd, timeoutMs);
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

bool deliver(const wxString &path, const std::string &message, int timeoutMs) {
    const int fd = connectTo(path, timeoutMs);
    if (fd < 0) return false;
    char reply = 0;
    const bool ok = sendAll(fd, message.data(), message.size()) && receiveAll(fd, &reply, 1) && reply == '1';
    close(fd);
    return ok;
}

bool alive(const wxString &path) {
    const int fd = connectTo(path, 300);
    if (fd < 0) return false;
    close(fd);
    return true;
}
} // namespace

struct SingleInstance::Server {
    int socket = -1;
    int wake[2] = {-1, -1};
    std::string path;
    std::thread thread;

    ~Server() {
        if (thread.joinable()) {
            const char c = 0;
            (void)!write(wake[1], &c, 1);
            thread.join();
        }
        // The file goes first: a process starting meanwhile then finds nothing rather than a dead socket.
        if (!path.empty()) unlink(path.c_str());
        if (socket >= 0) close(socket);
        for (int fd : wake)
            if (fd >= 0) close(fd);
    }

    void run(SingleInstance *owner) {
        for (;;) {
            pollfd fds[2] = {{socket, POLLIN, 0}, {wake[0], POLLIN, 0}};
            const int ready = poll(fds, 2, -1);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0 || fds[1].revents) return;
            if (!(fds[0].revents & POLLIN)) continue;
            const int client = accept(socket, nullptr, nullptr);
            if (client < 0) continue;
            fcntl(client, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
            const int on = 1;
            setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
            // A client that never finishes its request is dropped.
            setTimeouts(client, receiveTimeoutMs);
            std::vector<wxString> paths;
            bool batch = false;
            const auto read = [client](char *buffer, size_t size) { return receiveAll(client, buffer, size); };
            if (receive(read, paths, batch) && sendAll(client, "1", 1))
                owner->CallAfter([owner, paths, batch] { owner->submit(paths, batch); });
            close(client);
        }
    }
};

wxString SingleInstance::endpoint() const {
    const wxString path = Text::joinPath(socketFolder(), m_name);
    sockaddr_un addr;
    // A long $TMPDIR would not fit in sockaddr_un.
    return address(path, addr) ? path : "/tmp/" + m_name;
}

bool SingleInstance::lock(int timeoutMs) {
    if (m_lock >= 0) return true;
    const std::string path = native(endpoint() + ".lock");
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    // flock belongs to the open file, so even another thread of this process waits; it ends with the process.
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    while (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if ((errno != EWOULDBLOCK && errno != EINTR) || remainingMs(deadline) == 0) {
            close(fd);
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    m_lock = fd;
    return true;
}

void SingleInstance::unlock() {
    if (m_lock < 0) return;
    flock(m_lock, LOCK_UN);
    close(m_lock);
    m_lock = -1;
}

bool SingleInstance::listen() {
    if (m_server) return true;
    const bool locked = lock(lockWaitMs);
    const wxString path = endpoint();
    if (alive(path)) {
        unlock();
        return false;
    }
    auto server = std::make_unique<Server>();
    sockaddr_un addr;
    bool ok = address(path, addr) && (server->socket = openSocket()) >= 0 && pipe(server->wake) == 0;
    if (ok) {
        for (int fd : server->wake) fcntl(fd, F_SETFD, FD_CLOEXEC);
        int bound = bind(server->socket, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
        if (bound != 0 && errno == EADDRINUSE && locked) {
            // Nobody answers on it: a crashed instance left its socket file behind.
            unlink(addr.sun_path);
            bound = bind(server->socket, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
        }
        ok = bound == 0;
        if (ok) {
            server->path = addr.sun_path;
            chmod(addr.sun_path, 0600);
            ok = ::listen(server->socket, 16) == 0;
        }
    }
    unlock();
    if (!ok) return false;
    Server *raw = server.get();
    server->thread = std::thread([raw, this] { raw->run(this); });
    m_server = std::move(server);
    return true;
}
#endif

// ---- Shared

SingleInstance::SingleInstance(const wxString &name) : m_name(name.empty() ? defaultName() : name) {}

SingleInstance::~SingleInstance() {
    // Stops the server thread before the event handler, which then drops requests still queued.
    m_server.reset();
    unlock();
}

bool SingleInstance::forward(const std::vector<wxString> &paths, bool batch, int timeoutMs) {
    const std::string message = encode(absolute(paths), batch);
#ifdef __WINDOWS__
    // This process was started by the user, so it may pass the right to raise a window to the running one.
    AllowSetForegroundWindow(ASFW_ANY);
    const wxString target = m_name;
#else
    const wxString target = endpoint();
#endif
    // Several launches at once: the first to take the lock becomes the primary; the others keep trying
    // to deliver until it listens.
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(lockWaitMs);
    for (;;) {
        if (deliver(target, message, timeoutMs)) return true;
        if (lock(0)) {
            if (!deliver(target, message, timeoutMs)) return false;
            unlock();
            return true;
        }
        if (remainingMs(deadline) == 0) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

void SingleInstance::submit(const std::vector<wxString> &paths, bool batch) {
    const std::vector<wxString> list = absolute(paths);
    if (!batch) {
        if (onOpen) onOpen(list);
        return;
    }
    for (const wxString &path : list)
        if (std::none_of(m_pendingBatch.begin(), m_pendingBatch.end(), [&](const wxString &p) { return Text::samePath(p, path); }))
            m_pendingBatch.push_back(path);
    if (!m_batchTimer) {
        m_batchTimer = std::make_unique<wxTimer>(this);
        Bind(wxEVT_TIMER, [this](wxTimerEvent &) { flushBatch(); }, m_batchTimer->GetId());
    }
    m_batchTimer->StartOnce(batchMergeMs);
}

void SingleInstance::flushBatch() {
    std::vector<wxString> list;
    list.swap(m_pendingBatch);
    if (onBatch) onBatch(list);
}
