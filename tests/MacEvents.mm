#include "MacEvents.h"
#include "Test.h"

#include <wx/window.h>

#import <AppKit/AppKit.h>

namespace MacEvents {

bool makeKey(wxWindow *window) {
    NSWindow *ns = (NSWindow *)window->MacGetTopLevelWindowRef();
    [ns makeKeyAndOrderFront:nil];
    Test::waitFor([] { return false; }, 100);
    return ns.isKeyWindow;
}

void pressCommand(wxWindow *window, const char *characters, unsigned short keyCode) {
    NSWindow *ns = (NSWindow *)window->MacGetTopLevelWindowRef();
    NSString *text = [NSString stringWithUTF8String:characters];
    for (NSEventType type : {NSEventTypeKeyDown, NSEventTypeKeyUp}) {
        NSEvent *event = [NSEvent keyEventWithType:type
                                          location:NSZeroPoint
                                     modifierFlags:NSEventModifierFlagCommand
                                         timestamp:NSProcessInfo.processInfo.systemUptime
                                      windowNumber:ns.windowNumber
                                           context:nil
                                        characters:text
                       charactersIgnoringModifiers:text
                                         isARepeat:NO
                                           keyCode:keyCode];
        [NSApp sendEvent:event];
    }
    Test::waitFor([] { return false; }, 50);
}

void fillMenusLikeAppKit() {
    // During a key equivalent search AppKit asks each menu's delegate to fill it, and the
    // window-tab updater asks again from inside that search.
    for (NSMenuItem *item in NSApp.mainMenu.itemArray) {
        NSMenu *menu = item.submenu;
        if (![menu.delegate respondsToSelector:@selector(menuNeedsUpdate:)]) continue;
        [menu.delegate menuNeedsUpdate:menu];
        [menu.delegate menuNeedsUpdate:menu];
    }
}

} // namespace MacEvents
