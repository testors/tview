#include "Subprocess.h"

#include <wx/utils.h>
#include <string>

#ifndef __WINDOWS__
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char **environ;
#endif
#endif

namespace Subprocess {

bool startDetached(const std::vector<wxString> &argv, const wxString &workingDirectory) {
    if (argv.empty()) return false;
    // wxExecute reaps the child when it exits, so no zombie is left behind.
    std::vector<std::wstring> storage;
    for (const wxString &arg : argv) storage.push_back(arg.ToStdWstring());
    std::vector<const wchar_t *> pointers;
    for (const std::wstring &arg : storage) pointers.push_back(arg.c_str());
    pointers.push_back(nullptr);
    wxExecuteEnv env;
    wxGetEnvMap(&env.env);
    env.cwd = workingDirectory;
    return wxExecute(pointers.data(), wxEXEC_ASYNC, nullptr, workingDirectory.empty() ? nullptr : &env) > 0;
}

#ifndef __WINDOWS__
namespace {

char **environment() {
#ifdef __APPLE__
    return *_NSGetEnviron();
#else
    return environ;
#endif
}

std::string native(const wxString &text) {
#ifdef __APPLE__
    return text.utf8_string();
#else
    const wxCharBuffer buffer = text.fn_str();
    return buffer.data() && (*buffer.data() || text.empty()) ? std::string(buffer.data()) : text.utf8_string();
#endif
}

struct Child {
    pid_t pid = -1;
    int fd = -1;
    bool exited = false;
    Result result;
};

void spawn(const std::vector<wxString> &argv, Child &child) {
    if (argv.empty()) return;
    int fds[2];
    if (pipe(fds) != 0) return;
    // Neither end leaks into other children started meanwhile; dup2 makes the child's own copy.
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    std::vector<std::string> args;
    for (const wxString &arg : argv) args.push_back(native(arg));
    std::vector<char *> pointers;
    for (std::string &arg : args) pointers.push_back(&arg[0]);
    pointers.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    // The child starts with default signal handling, whatever wxWidgets installed here.
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    sigset_t defaults, none;
    sigemptyset(&none);
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    sigaddset(&defaults, SIGCHLD);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    posix_spawnattr_setsigmask(&attributes, &none);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
    pid_t pid = -1;
    const int error = posix_spawnp(&pid, pointers[0], &actions, &attributes, pointers.data(), environment());
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (error != 0) {
        close(fds[0]);
        return;
    }
    fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
    child.pid = pid;
    child.fd = fds[0];
    child.result.started = true;
}

void reap(Child &child, bool block) {
    if (child.pid < 0 || child.exited) return;
    int status = 0;
    pid_t done;
    do {
        done = waitpid(child.pid, &status, block ? 0 : WNOHANG);
    } while (done < 0 && errno == EINTR);
    if (done == child.pid) {
        child.exited = true;
        if (WIFEXITED(status)) child.result.exitCode = WEXITSTATUS(status);
    } else if (done < 0) {
        child.exited = true; // reaped elsewhere; the exit code is lost
    }
}

} // namespace

std::vector<Result> runAll(const std::vector<std::vector<wxString>> &commands, int timeoutMs) {
    std::vector<Child> children(commands.size());
    for (size_t i = 0; i < commands.size(); ++i) spawn(commands[i], children[i]);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const auto remaining = [&] {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        return int(left < 0 ? 0 : left);
    };
    // Output first: a program blocks when its pipe is full, so it is read until every pipe closes.
    for (;;) {
        std::vector<pollfd> polled;
        std::vector<Child *> owners;
        for (Child &child : children)
            if (child.fd >= 0) {
                polled.push_back({child.fd, POLLIN, 0});
                owners.push_back(&child);
            }
        if (polled.empty()) break;
        const int wait = remaining();
        if (wait == 0) break;
        const int ready = poll(polled.data(), nfds_t(polled.size()), wait);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        for (size_t i = 0; i < polled.size(); ++i) {
            if (!polled[i].revents) continue;
            Child &child = *owners[i];
            char buffer[4096];
            const ssize_t count = read(child.fd, buffer, sizeof buffer);
            if (count > 0) {
                child.result.output.append(buffer, size_t(count));
            } else if (count == 0 || (errno != EAGAIN && errno != EINTR)) {
                close(child.fd);
                child.fd = -1;
            }
        }
    }
    for (Child &child : children) {
        if (child.pid < 0) continue;
        while (!child.exited) {
            reap(child, false);
            if (child.exited || remaining() == 0) break;
            usleep(2000);
        }
        if (!child.exited) {
            kill(child.pid, SIGKILL);
            reap(child, true);
            child.result.exitCode = -1;
        } else {
            child.result.finished = true;
        }
        if (child.fd >= 0) close(child.fd);
    }
    std::vector<Result> results;
    for (Child &child : children) results.push_back(std::move(child.result));
    return results;
}

Result run(const std::vector<wxString> &argv, int timeoutMs) { return runAll({argv}, timeoutMs).front(); }
#endif

} // namespace Subprocess
