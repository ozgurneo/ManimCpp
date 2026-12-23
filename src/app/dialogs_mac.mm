// The macOS half of dialogs.cpp: what needs Cocoa (Objective-C++), so it is compiled on macOS only (CMakeLists.txt,
// if(APPLE)). dialogs.cpp calls these from its `__APPLE__` branches; nothing else includes or calls this file.
#import <Cocoa/Cocoa.h>
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <string>

namespace mc {

// ---------------------------------------------------------------- the "choose a folder" dialog
// The system's open panel, for folders only, starting in `start`. "" when it was cancelled.
std::string mac_pick_folder(const std::string& start) {
    @autoreleasepool {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.title = @"Open folder";
        panel.prompt = @"Open";
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.allowsMultipleSelection = NO;
        panel.canCreateDirectories = YES;
        if (!start.empty()) panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:start.c_str()] isDirectory:YES];
        std::string out;
        if ([panel runModal] == NSModalResponseOK && panel.URL) out = panel.URL.fileSystemRepresentation;
        [[NSApp mainWindow] makeKeyWindow];  // the keyboard goes back to the editor
        return out;
    }
}

// ---------------------------------------------------------------- the menu bar as the title bar
// The window keeps its title bar as far as the system is concerned (the three round buttons, the rounded corners, the
// shadow, full screen), but the bar is transparent, has no title, and the content reaches under it: the editor draws its
// menu bar there, to the right of the buttons. With that the title bar no longer takes mouse clicks (they go to the
// content, so the menus work) and no longer moves the window: a click on the empty part of the menu bar is caught here
// and handed to the system as "move the window", a double click there does what a double click on a title bar does.
static NSWindow* bar_window = nil;
static id bar_monitor = nil;
static int bar_h = 0, bar_x0 = 0, bar_x1 = 0;  // points, from the window's upper left corner (ImGui's coordinates)

static bool bar_on(NSWindow* w) {
    NSWindowStyleMask m = w.styleMask;
    return (m & NSWindowStyleMaskTitled) && (m & NSWindowStyleMaskFullSizeContentView) && !(m & NSWindowStyleMaskFullScreen);
}

static void bar_apply(NSWindow* w) {
    w.styleMask |= NSWindowStyleMaskFullSizeContentView;
    w.titlebarAppearsTransparent = YES;
    w.titleVisibility = NSWindowTitleHidden;
}

bool mac_own_titlebar(GLFWwindow* window) {
    NSWindow* w = window ? glfwGetCocoaWindow(window) : nil;
    if (!w || bar_window) return false;
    bar_window = w;
    bar_apply(w);
    bar_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown handler:^NSEvent*(NSEvent* e) {
        NSWindow* win = bar_window;
        if (!win || e.window != win || !bar_on(win) || bar_h <= 0) return e;
        NSPoint p = e.locationInWindow;  // from the lower left corner
        double x = p.x, y = win.contentView.frame.size.height - p.y;
        if (y < 0 || y >= bar_h || x < bar_x0 || x >= bar_x1) return e;
        if (e.clickCount >= 2) {  // System Settings > Desktop & Dock > "Double-click a window's title bar to"
            NSString* action = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleActionOnDoubleClick"];
            if ([action isEqualToString:@"Minimize"]) [win performMiniaturize:nil];
            else if (![action isEqualToString:@"None"]) [win performZoom:nil];
        } else {
            [win performWindowDragWithEvent:e];
        }
        return nil;  // not a click for the editor
    }];
    return true;
}

// GLFW builds the window's style from scratch when the frame is taken away and given back (the mini player, full
// screen), which loses the "content under the title bar" part.
void mac_titlebar_restore(GLFWwindow* window) {
    NSWindow* w = window ? glfwGetCocoaWindow(window) : nil;
    if (!w || w != bar_window) return;
    if ((w.styleMask & NSWindowStyleMaskTitled) && !(w.styleMask & NSWindowStyleMaskFullSizeContentView)) bar_apply(w);
}

void mac_titlebar_layout(int height, int x0, int x1) { bar_h = height; bar_x0 = x0; bar_x1 = x1; }

// The width at the left of the bar that belongs to the system's close / minimize / zoom buttons (points). 0 while they
// are not there (the system's own full screen, a window without a frame).
int mac_titlebar_left(GLFWwindow* window) {
    NSWindow* w = window ? glfwGetCocoaWindow(window) : nil;
    if (!w || w != bar_window || !bar_on(w)) return 0;
    NSButton* zoom = [w standardWindowButton:NSWindowZoomButton];
    if (!zoom || zoom.hidden) return 0;
    return (int)(NSMaxX([zoom convertRect:zoom.bounds toView:nil]) + 10);
}

// ---------------------------------------------------------------- the application menu
// The menu bar at the top of the screen: what GLFW builds by default (GLFW_COCOA_MENUBAR), without its Services menu.
// GLFW's costs about 70 ms of the start (at the first poll of events); this one costs 7. Quit goes to GLFW's application
// delegate, which asks the window to close, exactly as with GLFW's menu.
void mac_app_menu() {
    // With GLFW's menu bar switched off, GLFW also leaves out the line that makes a program that is not an application
    // bundle (build/manimcpp started from a terminal) a regular application. Without it macOS never makes it the active
    // application: no Dock icon, no menu, and no key that is typed reaches its windows.
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSString* name = @"ManimCpp";
    NSMenu* bar = [[NSMenu alloc] init];
    NSMenu* app = [[NSMenu alloc] init];
    [bar addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = app;
    [app addItemWithTitle:[@"Hide " stringByAppendingString:name] action:@selector(hide:) keyEquivalent:@"h"];
    [app addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"].keyEquivalentModifierMask =
        NSEventModifierFlagOption | NSEventModifierFlagCommand;
    [app addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [app addItem:[NSMenuItem separatorItem]];
    [app addItemWithTitle:[@"Quit " stringByAppendingString:name] action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenu* win = [[NSMenu alloc] initWithTitle:@"Window"];
    [bar addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = win;
    [win addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [win addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [win addItem:[NSMenuItem separatorItem]];
    [win addItemWithTitle:@"Bring All to Front" action:@selector(arrangeInFront:) keyEquivalent:@""];
    [win addItem:[NSMenuItem separatorItem]];
    [win addItemWithTitle:@"Enter Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"f"].keyEquivalentModifierMask =
        NSEventModifierFlagControl | NSEventModifierFlagCommand;
    NSApp.windowsMenu = win;
    NSApp.mainMenu = bar;
}

}  // namespace mc
