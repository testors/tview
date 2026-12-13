#include "WindowsRegistry.h"
#include "core/Errors.h"

#include <string>

#include <wx/msw/wrapwin.h>
#include <shlwapi.h>
#include <wx/msw/winundef.h>

namespace WindowsRegistry {
namespace {
[[noreturn]] void fail(const wxString &key) {
    throw TViewError(K("레지스트리에 기록할 수 없습니다: HKEY_CURRENT_USER\\") + key);
}
} // namespace

void write(const std::vector<Value> &values) {
    for (const Value &value : values) {
        const std::wstring path = value.key.ToStdWstring(), name = value.name.ToStdWstring(), data = value.data.ToStdWstring();
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
            fail(value.key);
        const wchar_t *valueName = name.empty() ? nullptr : name.c_str();
        LONG result;
        if (value.none) {
            result = RegSetValueExW(key, valueName, 0, REG_NONE, nullptr, 0);
        } else {
            const DWORD bytes = DWORD((data.size() + 1) * sizeof(wchar_t));
            result = RegSetValueExW(key, valueName, 0, REG_SZ, reinterpret_cast<const BYTE *>(data.c_str()), bytes);
        }
        RegCloseKey(key);
        if (result != ERROR_SUCCESS) fail(value.key);
    }
}

bool exists(const wxString &path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.ToStdWstring().c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    RegCloseKey(key);
    return true;
}

void remove(const wxString &path) {
    const DWORD result = SHDeleteKeyW(HKEY_CURRENT_USER, path.ToStdWstring().c_str());
    if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND && result != ERROR_PATH_NOT_FOUND)
        throw TViewError(K("레지스트리 항목을 지울 수 없습니다: HKEY_CURRENT_USER\\") + path);
}

} // namespace WindowsRegistry
