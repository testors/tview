#include "Platform.h"
#include "Subprocess.h"
#include "core/Errors.h"
#include "core/Text.h"

#include <wx/filename.h>
#include <wx/utils.h>
#include <string>

#include <wx/msw/wrapwin.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wx/msw/winundef.h>

#ifndef FOFX_RECYCLEONDELETE
#define FOFX_RECYCLEONDELETE 0x00080000
#endif
#ifndef FOFX_EARLYFAILURE
#define FOFX_EARLYFAILURE 0x00100000
#endif

namespace Platform {
namespace {

// Spelled out so that MSVC and MinGW link without depending on which GUIDs their uuid libraries carry.
const GUID clsidFileOperation = {0x3ad05575, 0x8857, 0x4850, {0x92, 0x77, 0x11, 0xb8, 0x5b, 0xdb, 0x8e, 0x09}};
const GUID iidFileOperation = {0x947aab5f, 0x0a5c, 0x4c13, {0xb4, 0xd6, 0x4b, 0xf7, 0x83, 0x6f, 0xc9, 0xf8}};
const GUID iidProgressSink = {0x04b0f1a7, 0x9490, 0x44bc, {0x96, 0xe1, 0x42, 0x96, 0xa3, 0x12, 0x52, 0xe2}};
const GUID iidShellItem = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
const GUID iidUnknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

// Shell calls need COM on the calling thread; wxWidgets has usually set it up already.
struct ComScope {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComScope() {
        if (SUCCEEDED(result)) CoUninitialize();
    }
};

template <typename T> struct ComPtr {
    T *p = nullptr;
    ~ComPtr() {
        if (p) p->Release();
    }
    T *operator->() const { return p; }
    void **out() { return reinterpret_cast<void **>(&p); }
};

std::wstring wide(const wxString &path) { return Text::cleanPath(path).ToStdWstring(); }

// Learns where the Recycle Bin put the file: PostDeleteItem hands over the new item ($R…).
class TrashSink : public IFileOperationProgressSink {
public:
    std::wstring recycled;
    HRESULT result = S_OK;

    STDMETHODIMP QueryInterface(REFIID riid, void **object) override {
        if (IsEqualIID(riid, iidUnknown) || IsEqualIID(riid, iidProgressSink)) {
            *object = static_cast<IFileOperationProgressSink *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    // Lives on the stack of moveToTrash, which outlasts the operation.
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP StartOperations() override { return S_OK; }
    STDMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    STDMETHODIMP PreRenameItem(DWORD, IShellItem *, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostRenameItem(DWORD, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHODIMP PreMoveItem(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostMoveItem(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHODIMP PreCopyItem(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostCopyItem(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHODIMP PreDeleteItem(DWORD, IShellItem *) override { return S_OK; }
    STDMETHODIMP PostDeleteItem(DWORD, IShellItem *, HRESULT deleted, IShellItem *created) override {
        result = deleted;
        PWSTR path = nullptr;
        if (created && SUCCEEDED(created->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            recycled = path;
            CoTaskMemFree(path);
        }
        return S_OK;
    }
    STDMETHODIMP PreNewItem(DWORD, IShellItem *, LPCWSTR) override { return S_OK; }
    STDMETHODIMP PostNewItem(DWORD, IShellItem *, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    STDMETHODIMP ResetTimer() override { return S_OK; }
    STDMETHODIMP PauseTimer() override { return S_OK; }
    STDMETHODIMP ResumeTimer() override { return S_OK; }
};

wxString environment(const char *name) {
    wxString value;
    return wxGetEnv(name, &value) ? value : wxString();
}

} // namespace

void revealInFileManager(const wxString &path) {
    ComScope com;
    const std::wstring native = wide(path);
    PIDLIST_ABSOLUTE item = nullptr;
    if (SUCCEEDED(SHParseDisplayName(native.c_str(), nullptr, &item, 0, nullptr))) {
        // With no child items, the folder of `item` opens with `item` selected.
        const HRESULT shown = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        ILFree(item);
        if (SUCCEEDED(shown)) return;
    }
    openFolder(Text::parentFolder(path));
}

wxString fileManagerName() { return K("탐색기"); }

wxString moveToTrash(const wxString &path) {
    const wxString name = Text::lastComponent(Text::cleanPath(path));
    const wxString failure = wxString::Format(K("‘%s’ 파일을 휴지통으로 옮길 수 없습니다."), name);
    ComScope com;
    ComPtr<IFileOperation> operation;
    ComPtr<IShellItem> item;
    if (FAILED(CoCreateInstance(clsidFileOperation, nullptr, CLSCTX_ALL, iidFileOperation, operation.out())))
        throw TViewError(failure);
    if (FAILED(SHCreateItemFromParsingName(wide(path).c_str(), nullptr, iidShellItem, item.out())))
        throw TViewError(wxString::Format(K("‘%s’ 파일을 찾을 수 없습니다."), name));
    // Recycles without asking, but warns when the file is too large for the Recycle Bin and would be destroyed.
    const DWORD flags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING |
                        FOFX_RECYCLEONDELETE | FOFX_EARLYFAILURE;
    TrashSink sink;
    if (FAILED(operation->SetOperationFlags(flags)) || FAILED(operation->DeleteItem(item.p, &sink))) throw TViewError(failure);
    const HRESULT performed = operation->PerformOperations();
    BOOL aborted = FALSE;
    operation->GetAnyOperationsAborted(&aborted);
    if (FAILED(performed) || FAILED(sink.result) || aborted) throw TViewError(failure);
    // Empty when the file was destroyed instead (the user agreed to the warning, or the Recycle Bin is off).
    return sink.recycled.empty() ? wxString() : wxString(sink.recycled.c_str());
}

void forgetTrashed(const wxString &trashedPath) {
    if (!isInTrash(trashedPath)) return;
    // $R… holds the file and $I… its original name and deletion date.
    const wxFileName file(Text::cleanPath(trashedPath));
    const wxString name = file.GetFullName();
    if (name.length() < 3 || name.Left(2).Upper() != "$R") return;
    const wxString info = Text::joinPath(file.GetPath(), "$I" + name.Mid(2));
    if (wxFileName::FileExists(info)) wxRemoveFile(info);
}

bool isInTrash(const wxString &path) {
    const wxFileName name(Text::cleanPath(path));
    for (const wxString &dir : name.GetDirs())
        if (dir.Lower() == "$recycle.bin") return true;
    return false;
}

void setWallpaper(const wxString &file) {
    // Every monitor shows the picture.
    std::wstring native = wide(file);
    if (!SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, &native[0], SPIF_UPDATEINIFILE | SPIF_SENDCHANGE))
        throw TViewError(K("바탕 화면을 설정할 수 없습니다."));
}

std::set<wxString> currentWallpapers() {
    wchar_t buffer[4096] = {};
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, UINT(sizeof(buffer) / sizeof(buffer[0])), buffer, 0) || !buffer[0]) return {};
    return {Text::cleanPath(wxString(buffer))};
}

void openWithApplication(const wxString &application, const wxString &file) {
    const wxString name = Text::lastComponent(application);
    if (!wxFileName::FileExists(application)) throw TViewError(wxString::Format(K("‘%s’ 앱을 찾을 수 없습니다."), name));
    if (!Subprocess::startDetached({Text::cleanPath(application), Text::cleanPath(file)}, Text::parentFolder(application)))
        throw TViewError(wxString::Format(K("‘%s’ 앱을 실행할 수 없습니다."), name));
}

wxString applicationsFolder() {
    wxString folder = environment("ProgramW6432");
    if (folder.empty()) folder = environment("ProgramFiles");
    return folder.empty() ? wxString("C:\\Program Files") : folder;
}

wxString applicationWildcard() { return K("프로그램 (*.exe)|*.exe"); }

void setBatchServiceHandler(std::function<void(const std::vector<wxString> &)>) {}

} // namespace Platform
