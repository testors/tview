// Cocoa first: its generic headers name a type parameter K, like the K() of core/Errors.h.
#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "FileAssociations.h"
#include "core/Errors.h"

namespace FileAssociations {
namespace {
NSString *ns(const wxString &text) { return [NSString stringWithUTF8String:text.utf8_str()] ?: @""; }
wxString wx(NSString *text) { return text ? wxString::FromUTF8(text.UTF8String) : wxString(); }

NSURL *appURL() { return NSBundle.mainBundle.bundleURL; }

// macOS associates content types: the types of a row's extensions, which Finder uses for its files.
NSArray<UTType *> *contentTypes(const AssociationFormat &format) {
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    for (const wxString &ext : format.extensions) {
        UTType *type = [UTType typeWithFilenameExtension:ns(ext)];
        if (type && !type.dynamic && ![types containsObject:type]) [types addObject:type];
    }
    return types;
}

bool isTView(NSURL *app) {
    if (!app) return false;
    if ([app.URLByStandardizingPath isEqual:appURL().URLByStandardizingPath]) return true;
    NSString *identifier = NSBundle.mainBundle.bundleIdentifier;
    return identifier && [[NSBundle bundleWithURL:app].bundleIdentifier isEqualToString:identifier];
}

wxString displayName(NSURL *app) { return wx([NSFileManager.defaultManager displayNameAtPath:app.path]); }

std::vector<CurrentApp> query(const std::vector<AssociationFormat> &formats) {
    std::vector<CurrentApp> apps;
    @autoreleasepool {
        NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
        for (const AssociationFormat &format : formats) {
            NSArray<UTType *> *types = contentTypes(format);
            CurrentApp current;
            current.isTView = types.count > 0;
            for (UTType *type in types) {
                NSURL *app = [workspace URLForApplicationToOpenContentType:type];
                if (current.name.empty() && app) current.name = displayName(app);
                if (isTView(app)) continue;
                // A row is TView's only when all of its types are; show the app that has the others.
                current = {app ? displayName(app) : wxString(), false};
                break;
            }
            apps.push_back(current);
        }
    }
    return apps;
}

void associate(const AssociationFormat &format) {
    if (![appURL().pathExtension.lowercaseString isEqualToString:@"app"])
        throw TViewError(K("파일 연결은 TView.app을 실행한 뒤 설정할 수 있습니다."));
    wxString failure;
    @autoreleasepool {
        NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
        NSArray<UTType *> *types = contentTypes(format);
        if (types.count == 0) failure = wxString::Format(K("macOS가 %s 형식을 알지 못합니다."), format.label());
        // Launch Services must know this copy of the app before it can become a default.
        LSRegisterURL((__bridge CFURLRef)appURL(), true);
        for (UTType *type in types) {
            if (isTView([workspace URLForApplicationToOpenContentType:type])) continue;
            // macOS may ask the user to confirm. The run loop turns meanwhile, without handling input in TView.
            __block BOOL done = NO;
            __block NSString *error = nil;
            [workspace setDefaultApplicationAtURL:appURL()
                                toOpenContentType:type
                                completionHandler:^(NSError *result) {
                                  NSString *text = result ? [result.localizedDescription copy] : nil;
                                  dispatch_async(dispatch_get_main_queue(), ^{
                                    error = text;
                                    done = YES;
                                  });
                                }];
            while (!done) [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
            if (error) {
                failure = wx(error);
                break;
            }
        }
    }
    if (!failure.empty()) throw TViewError(failure);
}
} // namespace

Backend systemBackend() { return {query, associate, {}}; }

} // namespace FileAssociations
