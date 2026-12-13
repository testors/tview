#include "FileOps.h"
#include "Album.h"
#include "Errors.h"
#include "Text.h"
#include "platform/Platform.h"

#include <wx/datetime.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/log.h>

#if defined(__WINDOWS__)
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#endif

namespace FileOps {
namespace {

wxString name(const wxString &path) { return Text::lastComponent(path); }

[[noreturn]] void failMove(const wxString &from, const wxString &reason) {
    throw TViewError((wxString::Format(K("‘%s’ 파일을 옮길 수 없습니다. "), name(from)) + reason).Trim());
}

#ifdef __WINDOWS__
wxString systemReason(DWORD code) {
    wchar_t *buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                   reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    wxString text = buffer ? wxString(buffer) : wxString::Format("%lu", (unsigned long)code);
    LocalFree(buffer);
    return text.Trim();
}
#else
wxString systemReason(int code) { return wxString(std::strerror(code), wxConvLocal); }
#endif

bool exists(const wxString &path) { return wxFileName::Exists(path, wxFILE_EXISTS_ANY | wxFILE_EXISTS_NO_FOLLOW); }

// The same file under a name that differs only in case, on a case-insensitive volume. The paths are
// cleaned first: on Windows the same path may be written with '/' or '\'.
bool sameFile(const wxString &a, const wxString &b) {
    if (Text::cleanPath(a).CmpNoCase(Text::cleanPath(b)) != 0 || !exists(a) || !exists(b)) return false;
#ifdef __WINDOWS__
    return true;
#else
    struct stat x {}, y {};
    return stat(a.fn_str(), &x) == 0 && stat(b.fn_str(), &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
#endif
}

} // namespace

wxString requireFile(const Page &page) {
    if (!page.isLocal()) throw TViewError(K("압축 파일 안에서는 원본을 변경할 수 없습니다. 보관함으로 복사할 수 있습니다."));
    if (!wxFileName::FileExists(page.file)) throw TViewError(K("이미지 파일을 찾을 수 없습니다."));
    return page.file;
}

wxString rename(const Page &page, const wxString &newName) {
    wxLogNull quiet; // failures are reported as TViewError, not through wxLog
    const wxString source = requireFile(page);
    bool valid = !newName.empty() && newName != "." && newName != ".." && newName.Find('/') == wxNOT_FOUND && newName.Find(wxUniChar(0)) == wxNOT_FOUND;
#ifdef __WINDOWS__
    valid = valid && Text::sanitizeFileName(newName) == newName;
#endif
    if (!valid) throw TViewError(K("파일 이름을 확인하세요."));
    if (name(source) == newName) return source;
    const wxString target = Text::joinPath(Text::parentFolder(source), newName);
    if (sameFile(source, target)) {
        if (!wxRenameFile(source, target, true)) failMove(source, {});
        return target;
    }
    try {
        exclusiveMove(source, target);
    } catch (const FileExistsError &) {
        throw TViewError(wxString::Format(K("‘%s’ 이름의 파일이 이미 있습니다."), newName));
    }
    return target;
}

wxString remove(const Page &page, bool permanently) {
    wxLogNull quiet; // failures are reported as TViewError, not through wxLog
    const wxString source = requireFile(page);
    if (permanently) {
        if (!wxRemoveFile(source)) throw TViewError(wxString::Format(K("‘%s’ 파일을 삭제할 수 없습니다."), page.name));
        return {};
    }
    return Platform::moveToTrash(source);
}

wxString transfer(const wxString &file, const wxString &folder, bool move) {
    const wxString target = Text::joinPath(folder, name(file));
    if (Text::samePath(Text::cleanPath(target), Text::cleanPath(file))) throw TViewError(K("이미 같은 폴더에 있는 파일입니다."));
    return writeToAvailable(target, [&](const wxString &next) {
        if (move) exclusiveMove(file, next);
        else exclusiveCopy(file, next);
    });
}

wxString writeToAvailable(const wxString &target, const std::function<void(const wxString &)> &write) {
    const wxFileName info(target);
    wxString stem = info.GetName(), extension = info.GetExt();
    if (stem.empty()) {
        stem = info.GetFullName();
        extension.clear();
    }
    wxString next = target;
    for (int number = 2; number < 100000; ++number) {
        try {
            write(next);
            return next;
        } catch (const FileExistsError &) {
            next = Text::joinPath(info.GetPath(), stem + wxString::Format(" (%d)", number) + (extension.empty() ? wxString() : "." + extension));
        }
    }
    throw TViewError(K("사용할 수 있는 파일 이름을 찾지 못했습니다."));
}

void exclusiveWrite(const wxString &to, const void *data, size_t size) {
    wxLogNull quiet; // failures are reported as TViewError, not through wxLog
    wxFile out;
    // Create(…, overwrite=false) opens with O_EXCL / CREATE_NEW.
    if (!out.Create(to, false)) {
        if (exists(to)) throw FileExistsError{};
        throw TViewError(wxString::Format(K("‘%s’ 파일을 만들 수 없습니다."), name(to)));
    }
    if (size > 0 && out.Write(data, size) != size) {
        out.Close();
        wxRemoveFile(to);
        throw TViewError(wxString::Format(K("‘%s’ 파일을 저장할 수 없습니다."), name(to)));
    }
}

void exclusiveCopy(const wxString &from, const wxString &to) {
    wxLogNull quiet; // failures are reported as TViewError, not through wxLog
    wxFile in(from);
    if (!in.IsOpened()) throw TViewError(wxString::Format(K("‘%s’ 파일을 읽을 수 없습니다."), name(from)));
    wxFile out;
    if (!out.Create(to, false)) {
        if (exists(to)) throw FileExistsError{};
        throw TViewError(wxString::Format(K("‘%s’ 파일을 만들 수 없습니다."), name(to)));
    }
    std::vector<char> buffer(1 << 20);
    for (;;) {
        const ssize_t count = in.Read(buffer.data(), buffer.size());
        if (count == 0) break;
        if (count < 0 || out.Write(buffer.data(), size_t(count)) != size_t(count)) {
            out.Close();
            wxRemoveFile(to);
            throw TViewError(wxString::Format(K("‘%s’ 파일을 저장할 수 없습니다."), name(to)));
        }
    }
    out.Close();
    wxDateTime access, modified, created;
    if (wxFileName(from).GetTimes(&access, &modified, &created)) wxFileName(to).SetTimes(&access, &modified, nullptr);
#ifndef __WINDOWS__
    struct stat mode {};
    if (stat(from.fn_str(), &mode) == 0) chmod(to.fn_str(), mode.st_mode & 07777);
#endif
}

void exclusiveMove(const wxString &from, const wxString &to) {
    wxLogNull quiet; // failures are reported as TViewError, not through wxLog
#if defined(__WINDOWS__)
    if (MoveFileExW(from.wc_str(), to.wc_str(), MOVEFILE_COPY_ALLOWED)) return;
    const DWORD code = GetLastError();
    if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS) throw FileExistsError{};
    failMove(from, systemReason(code));
#else
    const wxScopedCharBuffer source = from.fn_str(), target = to.fn_str();
    int code = 0;
#if defined(__linux__) && defined(SYS_renameat2)
    if (syscall(SYS_renameat2, AT_FDCWD, source.data(), AT_FDCWD, target.data(), 1 /* RENAME_NOREPLACE */) == 0) return;
    code = errno;
#elif defined(__APPLE__)
    if (renamex_np(source.data(), target.data(), RENAME_EXCL) == 0) return;
    code = errno;
#else
    code = EINVAL;
#endif
    if (code == EEXIST) throw FileExistsError{};
    if (code == EXDEV) {
        exclusiveCopy(from, to);
        if (!wxRemoveFile(from)) {
            wxRemoveFile(to);
            failMove(from, K("원본을 지울 수 없습니다."));
        }
        return;
    }
    if (code == EINVAL || code == ENOSYS || code == ENOTSUP) {
        // File systems without an exclusive rename: a hard link fails when the name is taken.
        if (::link(source.data(), target.data()) == 0) {
            ::unlink(source.data());
            return;
        }
        if (errno == EEXIST || exists(to)) throw FileExistsError{};
        if (::rename(source.data(), target.data()) == 0) return;
        code = errno;
    }
    failMove(from, systemReason(code));
#endif
}

void moveBack(const wxString &from, const wxString &to) {
    wxLogNull quiet; // failures are reported as TViewError, not through wxLog
    // Undoing a case-only rename: on case-insensitive file systems both names are the same file.
    if (sameFile(from, to)) {
        if (!wxRenameFile(from, to, true)) failMove(from, {});
        return;
    }
    const wxString blocked = wxString::Format(K("‘%s’ 이름의 파일이 이미 있어 되돌릴 수 없습니다."), name(to));
    if (exists(to)) throw TViewError(blocked);
    const bool trashed = Platform::isInTrash(from);
    try {
        exclusiveMove(from, to);
    } catch (const FileExistsError &) {
        throw TViewError(blocked);
    }
    if (trashed) Platform::forgetTrashed(from);
}

} // namespace FileOps
