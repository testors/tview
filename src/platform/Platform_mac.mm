// Cocoa first: its generic headers name a type parameter K, like the K() of core/Errors.h.
#import <AppKit/AppKit.h>

#include "Platform.h"
#include "MacService.h"
#include "Subprocess.h"
#include "core/Errors.h"
#include "core/Text.h"

#include <wx/app.h>
#include <wx/filename.h>
#include <algorithm>

namespace {
std::function<void(const std::vector<wxString> &)> &batchHandler() {
    static std::function<void(const std::vector<wxString> &)> handler;
    return handler;
}

NSString *ns(const wxString &text) { return [NSString stringWithUTF8String:text.utf8_str()] ?: @""; }
wxString wx(NSString *text) { return text ? wxString::FromUTF8(text.UTF8String) : wxString(); }
NSURL *fileURL(const wxString &path) { return [NSURL fileURLWithPath:ns(Text::cleanPath(path))]; }

void addUnique(std::vector<wxString> &paths, const wxString &path) {
    if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
}
} // namespace

// Receives the NSServices message declared in packaging/macos/Info.plist.in ("batchProcessFiles").
@interface TViewBatchService : NSObject
- (void)batchProcessFiles:(NSPasteboard *)pasteboard userData:(NSString *)userData error:(NSString **)error;
@end

@implementation TViewBatchService
- (void)batchProcessFiles:(NSPasteboard *)pasteboard userData:(NSString *)userData error:(NSString **)error {
    (void)userData;
    std::vector<wxString> paths;
    NSArray<NSURL *> *urls = [pasteboard readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    for (NSURL *url in urls) addUnique(paths, Text::cleanPath(wx(url.path)));
    // Some senders still put only file names on the pasteboard.
    id names = [pasteboard propertyListForType:@"NSFilenamesPboardType"];
    if ([names isKindOfClass:NSArray.class]) {
        for (id name in (NSArray *)names)
            if ([name isKindOfClass:NSString.class] && [(NSString *)name isAbsolutePath]) addUnique(paths, Text::cleanPath(wx(name)));
    }
    if (paths.empty()) {
        if (error) *error = ns(K("처리할 이미지 파일이나 폴더를 선택하세요."));
        return;
    }
    // After the service call returns, so that Finder is not kept waiting for the batch window.
    const auto deliver = [paths] {
        if (batchHandler()) batchHandler()(paths);
    };
    if (wxTheApp) {
        wxTheApp->CallAfter(deliver);
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
          deliver();
        });
    }
}
@end

namespace {
TViewBatchService *service = nil;
}

namespace MacService {

bool installed() { return service != nil && NSApp.servicesProvider == service; }

wxString send(const std::vector<wxString> &paths) {
    wxString result;
    @autoreleasepool {
        NSPasteboard *pasteboard = [NSPasteboard pasteboardWithUniqueName];
        [pasteboard clearContents];
        NSMutableArray<NSURL *> *urls = [NSMutableArray array];
        for (const wxString &path : paths) [urls addObject:fileURL(path)];
        if (urls.count) [pasteboard writeObjects:urls];
        NSString *error = nil;
        [(TViewBatchService *)NSApp.servicesProvider batchProcessFiles:pasteboard userData:nil error:&error];
        result = wx(error);
        [pasteboard releaseGlobally];
    }
    return result;
}

} // namespace MacService

namespace Platform {

void revealInFileManager(const wxString &path) {
    @autoreleasepool {
        [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[fileURL(path)]];
    }
}

wxString fileManagerName() { return "Finder"; }

wxString moveToTrash(const wxString &path) {
    wxString failure, result;
    @autoreleasepool {
        NSURL *resulting = nil;
        NSError *error = nil;
        if ([NSFileManager.defaultManager trashItemAtURL:fileURL(path) resultingItemURL:&resulting error:&error])
            result = resulting ? Text::cleanPath(wx(resulting.path)) : wxString();
        else
            failure = error ? wx(error.localizedDescription) : K("휴지통으로 옮길 수 없습니다.");
    }
    // Thrown outside the pool, which C++ unwinding would not drain.
    if (!failure.empty()) throw TViewError(failure);
    return result;
}

// The Trash keeps no record of its own next to the file.
void forgetTrashed(const wxString &) {}

bool isInTrash(const wxString &path) {
    // ~/.Trash on the startup disk, /Volumes/<disk>/.Trashes/<uid> elsewhere.
    wxFileName name(Text::cleanPath(path));
    for (const wxString &dir : name.GetDirs())
        if (dir == ".Trash" || dir == ".Trashes") return true;
    return false;
}

void setWallpaper(const wxString &file) {
    wxString failure;
    @autoreleasepool {
        NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
        NSURL *url = fileURL(file);
        NSArray<NSScreen *> *screens = NSScreen.screens;
        if (screens.count == 0) failure = K("바탕 화면을 설정할 수 없습니다.");
        for (NSScreen *screen in screens) {
            // Keeps each display's scaling and fill color.
            NSDictionary *options = [workspace desktopImageOptionsForScreen:screen] ?: @{};
            NSError *error = nil;
            if (![workspace setDesktopImageURL:url forScreen:screen options:options error:&error]) {
                failure = error ? wx(error.localizedDescription) : K("바탕 화면을 설정할 수 없습니다.");
                break;
            }
        }
    }
    if (!failure.empty()) throw TViewError(failure);
}

std::set<wxString> currentWallpapers() {
    std::set<wxString> paths;
    @autoreleasepool {
        for (NSScreen *screen in NSScreen.screens) {
            NSURL *url = [NSWorkspace.sharedWorkspace desktopImageURLForScreen:screen];
            if (url.isFileURL) paths.insert(Text::cleanPath(wx(url.URLByStandardizingPath.path)));
        }
    }
    return paths;
}

void openWithApplication(const wxString &application, const wxString &file) {
    const wxString name = Text::lastComponent(application);
    if (!wxFileName::Exists(application)) throw TViewError(wxString::Format(K("‘%s’ 앱을 찾을 수 없습니다."), name));
    // `open` reports a failure to launch through its exit code; NSWorkspace only tells asynchronously.
    if (!Subprocess::run({"/usr/bin/open", "-a", application, file}).ok())
        throw TViewError(wxString::Format(K("‘%s’ 앱으로 열 수 없습니다."), name));
}

wxString applicationsFolder() { return "/Applications"; }

wxString applicationWildcard() { return K("응용 프로그램 (*.app)|*.app"); }

void setBatchServiceHandler(std::function<void(const std::vector<wxString> &)> handler) {
    batchHandler() = std::move(handler);
    if (service) return;
    @autoreleasepool {
        service = [TViewBatchService new];
        // AppKit keeps no strong reference; `service` lives as long as the app.
        [NSApplication sharedApplication].servicesProvider = service;
        // Picks up the NSServices entry of a bundle that was just built or moved. Only a bundle has one.
        if ([NSBundle.mainBundle.bundleURL.pathExtension.lowercaseString isEqualToString:@"app"]) NSUpdateDynamicServices();
    }
}

} // namespace Platform
