#include "Test.h"
#include "core/Errors.h"

#include <wx/app.h>
#include <wx/apptrait.h>
#include <wx/evtloop.h>
#include <memory>
#include <wx/config.h>
#include <wx/dir.h>
#include <wx/fileconf.h>
#include <wx/filename.h>
#include <wx/image.h>
#include <wx/utils.h>
#include <chrono>
#include <cstdio>
#include <thread>

namespace Test {

std::vector<Case> &registry() {
    static std::vector<Case> cases;
    return cases;
}

static int failures = 0;
static wxString scratch;

void fail(const char *file, int line, const std::string &message) {
    ++failures;
    std::fprintf(stderr, "   %s:%d: %s\n", file, line, message.c_str());
}

wxString tempDir() {
    if (scratch.empty()) {
        scratch = wxFileName::CreateTempFileName("tview-test");
        wxRemoveFile(scratch);
        wxFileName::Mkdir(scratch, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    }
    return scratch;
}

bool waitFor(const std::function<bool()> &done, int timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        if (wxTheApp) {
            wxTheApp->ProcessPendingEvents();
            wxTheApp->Yield(true);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

} // namespace Test

// A GUI app without a main window, so tests can create windows; on Linux it needs a display (Xvfb).
class TestApp : public wxApp {
public:
    bool OnInit() override { return true; }
};

int main(int argc, char **argv) {
    wxApp::SetInstance(new TestApp);
    if (!wxEntryStart(argc, argv) || !wxTheApp->CallOnInit()) {
        std::fprintf(stderr, "Cannot start wxWidgets (no display?)\n");
        return 2;
    }
    wxInitAllImageHandlers();
    // Settings go to a throwaway file instead of the user's.
    const wxString settingsDir = wxFileName::CreateTempFileName("tview-settings");
    wxRemoveFile(settingsDir);
    wxFileName::Mkdir(settingsDir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    delete wxConfigBase::Set(new wxFileConfig("TViewTests", "", settingsDir + "/settings.ini", "", wxCONFIG_USE_LOCAL_FILE));

    // Tests run inside an active event loop, as the app's code does; wxFileSystemWatcher needs one.
    std::unique_ptr<wxEventLoopBase> loop(wxTheApp->GetTraits()->CreateEventLoop());
    wxEventLoopBase::SetActive(loop.get());

    const wxString only = argc > 1 ? wxString::FromUTF8(argv[1]) : wxString();
    int passed = 0, failed = 0, skipped = 0;
    for (const Test::Case &test : Test::registry()) {
        const wxString suite = wxString::FromUTF8(test.suite), full = suite + "." + wxString::FromUTF8(test.name);
        if (!only.empty() && only != suite && only != full) continue;
        const int before = Test::failures;
        try {
            test.run();
        } catch (const Test::Failure &) {
        } catch (const Test::Skip &skip) {
            ++skipped;
            std::printf("SKIP   %s (%s)\n", full.utf8_string().c_str(), skip.reason.c_str());
            continue;
        } catch (const TViewError &error) {
            Test::fail(test.suite, 0, "TViewError: " + error.message.utf8_string());
        } catch (const std::exception &error) {
            Test::fail(test.suite, 0, std::string("exception: ") + error.what());
        } catch (...) {
            Test::fail(test.suite, 0, "unknown exception");
        }
        if (!Test::scratch.empty()) {
            wxFileName::Rmdir(Test::scratch, wxPATH_RMDIR_RECURSIVE);
            Test::scratch.clear();
        }
        if (Test::failures == before) {
            ++passed;
            std::printf("PASS   %s\n", full.utf8_string().c_str());
        } else {
            ++failed;
            std::printf("FAIL!  %s\n", full.utf8_string().c_str());
        }
        std::fflush(stdout);
    }
    std::printf("Totals: %d passed, %d failed, %d skipped\n", passed, failed, skipped);
    wxFileName::Rmdir(settingsDir, wxPATH_RMDIR_RECURSIVE);
    wxEventLoopBase::SetActive(nullptr);
    loop.reset();
    wxEntryCleanup();
    return failed == 0 ? 0 : 1;
}
