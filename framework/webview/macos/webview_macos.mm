/*
 * macOS WebView backend for TypePHP GUI applications.
 *
 * Uses WKWebView inside an AppKit NSWindow. Implements the C API declared in
 * framework/webview/webview.h.
 *
 * Build with project.macos.yml:
 *   tpc project.macos.yml --job 1
 */
#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>
#import <Carbon/Carbon.h>

#include "../webview.h"

#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>
#include <new>
#include <vector>

static void typephp_tray_log(const char *fmt, ...) {
    FILE *fp = fopen("/tmp/typephp-tray.log", "a");
    if (fp == NULL) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);
    fputc('\n', fp);
    fclose(fp);
}

/* Single-instance coordination: an flock elects the owner, and a distributed
 * notification wakes its main thread so a hidden window is presented again. */
static int g_single_lock_fd = -1;
static webview_t *g_single_webview = NULL;
static NSString *g_single_notification_name = nil;
static id g_single_observer = nil;

@class NSWindow, WKWebView, WKUserContentController;
@class NSStatusItem, NSMenu;
@class TypePHPMessageHandler, TypePHPWindowDelegate, TypePHPURLSchemeHandler, TypePHPTrayHandler;

struct webview {
    NSWindow *window;
    WKWebView *webview;
    WKUserContentController *contentController;
    TypePHPMessageHandler *messageHandler;
    TypePHPWindowDelegate *windowDelegate;
    TypePHPURLSchemeHandler *schemeHandler;
    char *bind_name;
    webview_handler_t handler;
    void *userdata;
    webview_event_cb event_cb;
    void *event_userdata;
    webview_dialog_cb dialog_cb;
    void *dialog_userdata;
    webview_asset_provider_t asset_provider;
    void *asset_userdata;
    int running;
    NSStatusItem *statusItem;
    NSMenu *trayMenu;
    NSMenuItem *appMenu;
    EventHotKeyRef hotkey;
    EventHandlerRef keyHandler;
    bool handlesLinks;
    TypePHPTrayHandler *trayHandler;
    webview_tray_cb tray_cb;
    void *tray_userdata;
    char *csp;
};

static void typephp_single_activate() {
    dispatch_async(dispatch_get_main_queue(), ^{
        webview_t *w = g_single_webview;
        if (w != nil && w->window != nil) {
            [w->window deminiaturize:nil];
            [w->window makeKeyAndOrderFront:nil];
            [NSApp activateIgnoringOtherApps:YES];
        }
    });
}

@interface TypePHPMessageHandler : NSObject <WKScriptMessageHandler>
{
@public
    webview_t *owner;
}
@end

@implementation TypePHPMessageHandler

- (void)userContentController:(WKUserContentController *)userContentController
      didReceiveScriptMessage:(WKScriptMessage *)message
{
    (void)userContentController;
    id body = message.body;
    NSString *text = [body isKindOfClass:[NSString class]]
        ? (NSString *)body
        : [body description];
    if (text == nil) {
        return;
    }
    const char *utf8 = [text UTF8String];
    if (utf8 == NULL) {
        return;
    }
    webview_t *w = owner;
    if (w != NULL && w->handler != NULL) {
        w->handler(utf8, w->userdata);
    }
}

@end

@interface TypePHPURLSchemeHandler : NSObject <WKURLSchemeHandler>
{
@public
    webview_t *owner;
}
@end

@implementation TypePHPURLSchemeHandler

- (void)webView:(WKWebView *)webView startURLSchemeTask:(id<WKURLSchemeTask>)task
{
    (void)webView;
    webview_t *w = owner;
    NSString *uri = task.request.URL.absoluteString;
    NSString *prefix = @"typephp://asset/";
    unsigned char *bytes = NULL;
    size_t len = 0;
    char *mime = NULL;
    NSString *rel = @"";
    if (uri != nil && [uri hasPrefix:prefix]) {
        rel = [uri substringFromIndex:prefix.length];
        NSRange q = [rel rangeOfString:@"?"];
        if (q.location != NSNotFound) rel = [rel substringToIndex:q.location];
        NSRange h = [rel rangeOfString:@"#"];
        if (h.location != NSNotFound) rel = [rel substringToIndex:h.location];
        rel = [rel stringByRemovingPercentEncoding];
    }
    const char *path = [rel UTF8String];
    BOOL handled = NO;
    if (w != NULL && w->asset_provider != NULL && path != NULL && path[0] != '\0') {
        handled = w->asset_provider(path, &bytes, &len, &mime, w->asset_userdata) ? YES : NO;
    }
    if (handled && bytes != NULL) {
        NSData *data = [NSData dataWithBytes:bytes length:len];
        free(bytes);
        const char *resolvedMime = mime != NULL ? mime : webview_mime_for(path);
        NSString *mimeStr = [[[NSString alloc] initWithUTF8String:resolvedMime] autorelease];
        free(mime);
        NSURLResponse *resp = [[NSURLResponse alloc] initWithURL:task.request.URL
                                                        MIMEType:mimeStr
                                           expectedContentLength:(NSInteger)len
                                                textEncodingName:nil];
        [task didReceiveResponse:resp];
        [task didReceiveData:data];
        [task didFinish];
        [resp release];
    } else {
        free(bytes);
        free(mime);
        NSError *err = [NSError errorWithDomain:NSURLErrorDomain
                                           code:NSURLErrorResourceUnavailable
                                       userInfo:nil];
        [task didFailWithError:err];
    }
}

- (void)webView:(WKWebView *)webView stopURLSchemeTask:(id<WKURLSchemeTask>)task
{
    (void)webView;
    (void)task;
}

@end

@interface TypePHPWindowDelegate : NSObject <NSWindowDelegate>
{
@public
    webview_t *owner;
}
@end

@implementation TypePHPWindowDelegate

- (void)appAction:(NSMenuItem *)sender {
    if (owner) webview_emit_menu(owner, [[sender representedObject] UTF8String]);
}

- (void)openLink:(NSAppleEventDescriptor *)event reply:(NSAppleEventDescriptor *)reply {
    (void)reply;
    NSString *url = [[event paramDescriptorForKeyword:keyDirectObject] stringValue];
    if (owner && url && webview_queue_link(url.UTF8String)) {
        webview_emit(owner, "deep_link_available", "{}");
    }
}

- (BOOL)windowShouldClose:(id)sender
{
    (void)sender;
    webview_t *w = owner;
    if (w != NULL && w->event_cb != NULL) {
        return w->event_cb(w, WEBVIEW_EVENT_CLOSE_REQUEST, "{}", w->event_userdata) ? YES : NO;
    }
    return YES;
}

- (void)windowWillClose:(NSNotification *)notification
{
    (void)notification;
    webview_t *w = owner;
    if (w != NULL && w->running) {
        webview_quit(w);
    }
}

- (void)windowDidResize:(NSNotification *)notification
{
    webview_t *w = owner;
    if (w == NULL || w->event_cb == NULL) return;
    (void)notification;
    NSRect rect = [w->window contentRectForFrameRect:[w->window frame]];
    char detail[128];
    snprintf(detail, sizeof(detail), "{\"width\":%d,\"height\":%d}",
             (int)rect.size.width, (int)rect.size.height);
    w->event_cb(w, WEBVIEW_EVENT_RESIZE, detail, w->event_userdata);
}

- (void)windowDidBecomeKey:(NSNotification *)notification
{
    (void)notification;
    webview_t *w = owner;
    if (w != NULL && w->event_cb != NULL) {
        w->event_cb(w, WEBVIEW_EVENT_FOCUS, "{}", w->event_userdata);
    }
}

- (void)windowDidResignKey:(NSNotification *)notification
{
    (void)notification;
    webview_t *w = owner;
    if (w != NULL && w->event_cb != NULL) {
        w->event_cb(w, WEBVIEW_EVENT_BLUR, "{}", w->event_userdata);
    }
}

@end

// The queue retains the delegate. Destruction clears its owner on the same
// queue, so a late block cannot target a freed or subsequently reused window.
static void typephp_dispatch_window(webview_t *w, dispatch_block_t action,
                                    dispatch_block_t canceled = nil)
{
    TypePHPWindowDelegate *delegate = w->windowDelegate;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (delegate->owner != NULL) action();
        else if (canceled != nil) canceled();
    });
}

static NSString *typephp_to_nsstring(const char *text)
{
    if (text == NULL) {
        return nil;
    }
    return [[[NSString alloc] initWithBytes:text
                                     length:strlen(text)
                                   encoding:NSUTF8StringEncoding] autorelease];
}

static NSString *typephp_json_escape(NSString *text)
{
    if (text == nil) return @"";
    NSMutableString *out = [NSMutableString stringWithCapacity:[text length]];
    for (NSUInteger i = 0; i < [text length]; i++) {
        unichar c = [text characterAtIndex:i];
        if (c == '"' || c == '\\') [out appendFormat:@"\\%C", c];
        else if (c < 0x20) [out appendFormat:@"\\u%04x", (unsigned int)c];
        else [out appendFormat:@"%C", c];
    }
    return out;
}

#include "interaction.h"

static void typephp_install_main_menu(void)
{
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSMenu *mainMenu = [[NSMenu alloc] initWithTitle:@"MainMenu"];
        NSMenuItem *appItem = [[NSMenuItem alloc] initWithTitle:typephp_to_nsstring(webview_app.name.c_str())
                                                        action:nil
                                                 keyEquivalent:@""];
        NSMenu *appMenu = [[NSMenu alloc] initWithTitle:typephp_to_nsstring(webview_app.name.c_str())];
        [appMenu addItemWithTitle:[@"Quit " stringByAppendingString:typephp_to_nsstring(webview_app.name.c_str())]
                           action:@selector(terminate:)
                    keyEquivalent:@"q"];
        [appItem setSubmenu:appMenu];
        [mainMenu addItem:appItem];
        [NSApp setMainMenu:mainMenu];
        [appMenu release];
        [appItem release];
        [mainMenu release];
    });
}

static void typephp_fire_tray_event(webview_t *w, const char *event)
{
    if (w == NULL || event == NULL) return;
    if (w->tray_cb != NULL) w->tray_cb(w, event, w->tray_userdata);
    else webview_emit(w, "tray_event", event);
}

@interface TypePHPTrayHandler : NSObject
{
@public
    webview_t *owner;
    NSMutableArray *menuIds;
    id localMonitor;
}
- (void)statusClick:(id)sender;
- (void)menuClick:(id)sender;
- (void)installRightClickMonitor;
- (void)uninstallRightClickMonitor;
@end

@implementation TypePHPTrayHandler

- (void)statusClick:(id)sender
{
    (void)sender;
    NSEvent *ev = [NSApp currentEvent];
    typephp_tray_log("STATUS_CLICK eventType=%ld", ev != nil ? (long)ev.type : -1L);
    /* NSStatusBarButton.action 只在左键抬起时触发，因此这里只处理恢复窗口。 */
    typephp_fire_tray_event(owner, "{\"event\":\"click\"}");
}

- (void)installRightClickMonitor
{
    if (localMonitor != nil) return;
    localMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskRightMouseDown
        handler:^NSEvent *(NSEvent *event) {
            webview_t *w = owner;
            if (w == NULL || w->statusItem == nil || w->trayMenu == nil) return event;
            NSButton *button = w->statusItem.button;
            if (button == nil || button.window == nil) return event;
            NSPoint pt = [NSEvent mouseLocation];
            BOOL hit = [event window] == button.window;
            typephp_tray_log("MONITOR_RIGHT_DOWN type=%ld pt=(%.0f,%.0f) eventWindow=%p buttonWindow=%p hit=%d",
                             (long)event.type, pt.x, pt.y,
                             (void *)[event window], (void *)button.window,
                             hit ? 1 : 0);
            /* 状态栏按钮窗口的 frame 由 WindowServer 虚拟化，不能做屏幕矩形命中测试；
               事件所属窗口等于 statusItem.button.window 即为状态栏图标右键。 */
            if (!hit) return event;
            typephp_dispatch_window(w, ^{
                if (w->statusItem == nil || w->trayMenu == nil) return;
                typephp_tray_log("POPUP_MENU");
                [w->trayMenu popUpMenuPositioningItem:nil
                                           atLocation:[NSEvent mouseLocation]
                                               inView:nil];
            });
            return nil;
        }];
}

- (void)uninstallRightClickMonitor
{
    if (localMonitor != nil) {
        [NSEvent removeMonitor:localMonitor];
        localMonitor = nil;
    }
}

- (void)menuClick:(id)sender
{
    NSMenuItem *item = (NSMenuItem *)sender;
    if (![item respondsToSelector:@selector(tag)] || menuIds == nil) return;
    NSInteger idx = [item tag];
    if (idx < 0 || idx >= (NSInteger)[menuIds count]) return;
    NSString *escaped = typephp_json_escape([menuIds objectAtIndex:(NSUInteger)idx]);
    NSString *json = [NSString stringWithFormat:@"{\"event\":\"menu\",\"id\":\"%@\"}", escaped];
    typephp_fire_tray_event(owner, [json UTF8String]);
}

@end

static NSStatusItem *typephp_tray_ensure(webview_t *w)
{
    if (w == NULL) return nil;
    if (w->statusItem == nil) {
        NSStatusBar *bar = [NSStatusBar systemStatusBar];
        w->statusItem = [[bar statusItemWithLength:NSSquareStatusItemLength] retain];
        [w->statusItem setLength:[bar thickness]];
        if (w->trayHandler == nil) {
            w->trayHandler = [[TypePHPTrayHandler alloc] init];
            w->trayHandler->owner = w;
            w->trayHandler->menuIds = [[NSMutableArray alloc] init];
        }
        [w->statusItem.button setTarget:w->trayHandler];
        [w->statusItem.button setAction:@selector(statusClick:)];
    }
    return w->statusItem;
}

static NSImage *typephp_tray_scaled_image(NSImage *source, CGFloat side)
{
    if (source == nil || side <= 0) return nil;
    NSImage *scaled = [[NSImage alloc] initWithSize:NSMakeSize(side, side)];
    [scaled lockFocus];
    [source drawInRect:NSMakeRect(0, 0, side, side)
              fromRect:NSZeroRect
             operation:NSCompositingOperationSourceOver
              fraction:1.0];
    [scaled unlockFocus];
    return scaled;
}

static webview_t *typephp_create_on_main(int debug, void *native_window)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    if (debug) {
        [[NSUserDefaults standardUserDefaults] setBool:YES forKey:@"WebKitDeveloperExtras"];
    }
    typephp_install_main_menu();

    webview_t *w = new (std::nothrow) webview_t{};
    if (w == NULL) {
        [pool drain];
        return NULL;
    }

    w->window = native_window != NULL
        ? [(NSWindow *)native_window retain]
        : [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1100, 720)
                                     styleMask:(NSWindowStyleMaskTitled
                                                | NSWindowStyleMaskClosable
                                                | NSWindowStyleMaskMiniaturizable
                                                | NSWindowStyleMaskResizable)
                                       backing:NSBackingStoreBuffered
                                         defer:NO];
    if (w->window == nil) {
        delete w;
        [pool drain];
        return NULL;
    }
    if (native_window == NULL) [w->window setReleasedWhenClosed:NO];
    [w->window setTitle:typephp_to_nsstring(webview_app.name.c_str())];

    w->windowDelegate = [[TypePHPWindowDelegate alloc] init];
    w->windowDelegate->owner = w;
    [w->window setDelegate:w->windowDelegate];

    WKUserContentController *uc = [[WKUserContentController alloc] init];
    w->contentController = [uc retain];

    WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
    config.userContentController = uc;
    [uc release];

    w->schemeHandler = [[TypePHPURLSchemeHandler alloc] init];
    w->schemeHandler->owner = w;
    [config setURLSchemeHandler:w->schemeHandler forURLScheme:@"typephp"];

    NSRect frame = [w->window contentRectForFrameRect:[w->window frame]];
    WKWebView *web = [[TypePHPDropView alloc] initWithFrame:frame configuration:config];
    [config release];
    if (web == nil) {
        [w->window setDelegate:nil];
        [w->windowDelegate release];
        [w->window release];
        [w->schemeHandler release];
        [w->contentController release];
        delete w;
        [pool drain];
        return NULL;
    }
    web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [w->window setContentView:web];
    w->webview = [web retain];
    [web release];

    w->messageHandler = [[TypePHPMessageHandler alloc] init];
    w->messageHandler->owner = w;
    /* Register the IPC handler before HTML loads so DOMContentLoaded cannot race it. */
    [uc addScriptMessageHandler:w->messageHandler name:@"typephp"];
    w->bind_name = strdup("typephp");

    [w->window center];
    [w->window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (!g_single_webview && webview_links_enabled()) {
        [[NSAppleEventManager sharedAppleEventManager] setEventHandler:w->windowDelegate
            andSelector:@selector(openLink:reply:) forEventClass:kInternetEventClass andEventID:kAEGetURL];
        w->handlesLinks = true;
    }
    if (!g_single_webview) g_single_webview = w;
    [pool drain];
    return w;
}

static void typephp_finish_dialog(webview_t *w, NSString *json,
                                  webview_dialog_cb cb, void *userdata)
{
    const char *utf8 = [json UTF8String];
    if (utf8 == NULL) return;
    if (cb != NULL) cb(w, utf8, userdata);
    else webview_emit(w, "dialog_result", utf8);
}

extern "C" {

webview_t *webview_create(int debug, void *native_window)
{
    if ([NSThread isMainThread]) {
        return typephp_create_on_main(debug, native_window);
    }
    __block webview_t *result = NULL;
    dispatch_sync(dispatch_get_main_queue(), ^{
        result = typephp_create_on_main(debug, native_window);
    });
    return result;
}

void webview_set_title(webview_t *w, const char *title)
{
    if (w == NULL) return;
    char *copy = title != NULL ? strdup(title) : NULL;
    if (copy == NULL) return;
    typephp_dispatch_window(w, ^{
        NSString *text = typephp_to_nsstring(copy);
        if (text != nil) [w->window setTitle:text];
        free(copy);
    }, ^{ free(copy); });
}

void webview_set_size(webview_t *w, int width, int height, int resizable)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        if (width > 0 && height > 0) {
            [w->window setContentSize:NSMakeSize((CGFloat)width, (CGFloat)height)];
        }
        NSWindowStyleMask style = [w->window styleMask];
        if (resizable) style |= NSWindowStyleMaskResizable;
        else style &= ~NSWindowStyleMaskResizable;
        [w->window setStyleMask:style];
    });
}

void webview_set_html(webview_t *w, const char *html)
{
    if (w == NULL || html == NULL) return;
    char *injected = webview_inject_csp(html, w->csp);
    if (injected == NULL) return;
    typephp_dispatch_window(w, ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSString *text = [[NSString alloc] initWithUTF8String:injected];
        if (text != nil) {
            [w->webview loadHTMLString:text baseURL:nil];
            [text release];
        }
        free(injected);
        [pool drain];
    }, ^{ free(injected); });
}

void webview_navigate(webview_t *w, const char *url)
{
    if (w == NULL || url == NULL) return;
    char *copy = strdup(url);
    if (copy == NULL) return;
    typephp_dispatch_window(w, ^{
        NSString *text = typephp_to_nsstring(copy);
        if (text != nil) {
            NSURLRequest *req = [NSURLRequest requestWithURL:[NSURL URLWithString:text]];
            if (req != nil) [w->webview loadRequest:req];
        }
        free(copy);
    }, ^{ free(copy); });
}

void webview_set_csp(webview_t *w, const char *csp)
{
    if (w == NULL) return;
    free(w->csp);
    w->csp = (csp != NULL && csp[0] != '\0') ? strdup(csp) : NULL;
}

void webview_set_init_script(webview_t *w, const char *js)
{
    if (w == NULL || js == NULL || js[0] == '\0') return;
    char *copy = strdup(js);
    if (copy == NULL) return;
    typephp_dispatch_window(w, ^{
        WKUserScript *script = [[WKUserScript alloc]
            initWithSource:typephp_to_nsstring(copy)
             injectionTime:WKUserScriptInjectionTimeAtDocumentStart
          forMainFrameOnly:NO];
        [w->contentController addUserScript:script];
        [script release];
        free(copy);
    }, ^{ free(copy); });
}

void webview_set_asset_provider(webview_t *w, webview_asset_provider_t provider,
                                void *userdata)
{
    if (w == NULL) return;
    w->asset_provider = provider;
    w->asset_userdata = userdata;
}

void webview_on_event(webview_t *w, webview_event_cb cb, void *userdata)
{
    if (w == NULL) return;
    w->event_cb = cb;
    w->event_userdata = userdata;
}

int webview_post_dispatch(webview_t *w)
{
    if (!w) return 0;
    typephp_dispatch_window(w, ^{
        if (w->event_cb) w->event_cb(w, WEBVIEW_EVENT_DISPATCH, "{}", w->event_userdata);
    });
    return 1;
}

void webview_close(webview_t *w, int force)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        if (force) [w->window close];
        else [w->window performClose:nil];
    });
}

void webview_set_position(webview_t *w, int x, int y)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        NSRect frame = [w->window frame];
        NSScreen *screen = [w->window screen] ?: [NSScreen mainScreen];
        /* x/y 与前端 screenX/screenY 一致：左上角原点、Y 向下。
           AppKit 以左下角为原点，且需限制在扣除菜单栏/Dock 的 visibleFrame 内。 */
        NSRect full = [screen frame];
        NSRect visible = [screen visibleFrame];
        CGFloat screenTop = full.origin.y + full.size.height;
        CGFloat visibleTop = visible.origin.y + visible.size.height;
        CGFloat minY = visible.origin.y;
        CGFloat maxY = visibleTop - frame.size.height;
        if (maxY < minY) maxY = minY;
        CGFloat minX = visible.origin.x;
        CGFloat maxX = visible.origin.x + visible.size.width - frame.size.width;
        if (maxX < minX) maxX = minX;

        CGFloat appkitX = (CGFloat)x;
        if (appkitX < minX) appkitX = minX;
        if (appkitX > maxX) appkitX = maxX;
        CGFloat appkitY = screenTop - (CGFloat)y - frame.size.height;
        if (appkitY < minY) appkitY = minY;
        if (appkitY > maxY) appkitY = maxY;

        frame.origin = NSMakePoint(appkitX, appkitY);
        [w->window setFrame:frame display:YES];
    });
}

void webview_center(webview_t *w)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{ [w->window center]; });
}

void webview_maximize(webview_t *w)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{ [w->window zoom:nil]; });
}

void webview_minimize(webview_t *w)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{ [w->window miniaturize:nil]; });
}

void webview_fullscreen(webview_t *w, int on)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        BOOL active = ([w->window styleMask] & NSWindowStyleMaskFullScreen) != 0;
        if ((on != 0) != active) [w->window toggleFullScreen:nil];
    });
}

void webview_focus(webview_t *w)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        [w->window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
    });
}

void webview_hide(webview_t *w)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        [w->window orderOut:nil];
    });
}

void webview_dialog_open(webview_t *w, const char *title, const char *default_dir,
                         const char *filters_json, int multiple,
                         webview_dialog_cb cb, void *userdata)
{
    if (w == NULL) return;
    (void)filters_json;
    NSString *panelTitle = typephp_to_nsstring(title != NULL ? title : "Select file");
    NSString *detail = typephp_to_nsstring(default_dir != NULL ? default_dir : "");
    TypePHPWindowDelegate *delegate = w->windowDelegate;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (delegate->owner == NULL) return;
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        [panel setTitle:panelTitle];
        if ([detail length] > 0) {
            [panel setDirectoryURL:[NSURL fileURLWithPath:detail]];
        }
        [panel setAllowsMultipleSelection:multiple ? YES : NO];
        [panel beginWithCompletionHandler:^(NSInteger result) {
            NSString *json = @"{\"canceled\":true,\"paths\":[]}";
            if (result == NSModalResponseOK) {
                NSMutableArray *quoted = [NSMutableArray array];
                for (NSURL *url in [panel URLs]) {
                    [quoted addObject:[NSString stringWithFormat:@"\"%@\"",
                        typephp_json_escape([url path])]];
                }
                NSString *paths = [quoted componentsJoinedByString:@","];
                json = [NSString stringWithFormat:@"{\"canceled\":false,\"paths\":[%@]}", paths];
            }
            if (delegate->owner != NULL) typephp_finish_dialog(delegate->owner, json, cb, userdata);
        }];
        [pool drain];
    });
}

void webview_dialog_select_dir(webview_t *w, const char *title,
                               const char *default_dir,
                               webview_dialog_cb cb, void *userdata)
{
    if (w == NULL) return;
    NSString *panelTitle = typephp_to_nsstring(title != NULL ? title : "Select folder");
    NSString *detail = typephp_to_nsstring(default_dir != NULL ? default_dir : "");
    TypePHPWindowDelegate *delegate = w->windowDelegate;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (delegate->owner == NULL) return;
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        [panel setTitle:panelTitle];
        if ([detail length] > 0) {
            [panel setDirectoryURL:[NSURL fileURLWithPath:detail]];
        }
        [panel setCanChooseDirectories:YES];
        [panel setCanChooseFiles:NO];
        [panel setAllowsMultipleSelection:NO];
        [panel beginWithCompletionHandler:^(NSInteger result) {
            NSString *json = @"{\"canceled\":true,\"paths\":[]}";
            if (result == NSModalResponseOK && [panel URL] != nil) {
                NSString *escaped = typephp_json_escape([[panel URL] path]);
                json = [NSString stringWithFormat:
                    @"{\"canceled\":false,\"paths\":[\"%@\"],\"path\":\"%@\"}",
                    escaped, escaped];
            }
            if (delegate->owner != NULL) typephp_finish_dialog(delegate->owner, json, cb, userdata);
        }];
        [pool drain];
    });
}

void webview_dialog_save(webview_t *w, const char *title, const char *default_path,
                         const char *filters_json,
                         webview_dialog_cb cb, void *userdata)
{
    if (w == NULL) return;
    (void)filters_json;
    NSString *panelTitle = typephp_to_nsstring(title != NULL ? title : "Save file");
    NSString *detail = typephp_to_nsstring(default_path != NULL ? default_path : "");
    TypePHPWindowDelegate *delegate = w->windowDelegate;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (delegate->owner == NULL) return;
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSSavePanel *panel = [NSSavePanel savePanel];
        [panel setTitle:panelTitle];
        if ([detail length] > 0) {
            NSString *path = detail;
            [panel setDirectoryURL:[NSURL fileURLWithPath:[path stringByDeletingLastPathComponent]]];
            [panel setNameFieldStringValue:[path lastPathComponent]];
        }
        [panel beginWithCompletionHandler:^(NSInteger result) {
            NSString *json = @"{\"canceled\":true,\"paths\":[]}";
            if (result == NSModalResponseOK && [panel URL] != nil) {
                NSString *escaped = typephp_json_escape([[panel URL] path]);
                json = [NSString stringWithFormat:
                    @"{\"canceled\":false,\"paths\":[\"%@\"],\"path\":\"%@\"}",
                    escaped, escaped];
            }
            if (delegate->owner != NULL) typephp_finish_dialog(delegate->owner, json, cb, userdata);
        }];
        [pool drain];
    });
}

static void typephp_alert_dialog(webview_t *w, const char *title, const char *message,
                                 int kind, int confirm,
                                 webview_dialog_cb cb, void *userdata)
{
    if (w == NULL) return;
    NSString *panelTitle = typephp_to_nsstring(title != NULL ? title : webview_app.name.c_str());
    NSString *detail = typephp_to_nsstring(message != NULL ? message : "");
    TypePHPWindowDelegate *delegate = w->windowDelegate;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (delegate->owner == NULL) return;
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSAlert *alert = [[NSAlert alloc] init];
        [alert setMessageText:panelTitle];
        [alert setInformativeText:detail];
        [alert setAlertStyle:(kind == 2 ? NSAlertStyleCritical : NSAlertStyleInformational)];
        [alert addButtonWithTitle:@"OK"];
        if (confirm) [alert addButtonWithTitle:@"Cancel"];
        [alert beginSheetModalForWindow:w->window completionHandler:^(NSModalResponse resp) {
            BOOL ok = !confirm || resp == NSAlertFirstButtonReturn;
            NSString *json = confirm
                ? [NSString stringWithFormat:@"{\"canceled\":%@,\"confirmed\":%@}",
                    ok ? @"false" : @"true", ok ? @"true" : @"false"]
                : @"{\"canceled\":false,\"confirmed\":true}";
            if (delegate->owner != NULL) typephp_finish_dialog(delegate->owner, json, cb, userdata);
        }];
        [alert release];
        [pool drain];
    });
}

void webview_dialog_message(webview_t *w, const char *title, const char *message, int kind)
{
    typephp_alert_dialog(w, title, message, kind, 0, NULL, NULL);
}

void webview_dialog_confirm(webview_t *w, const char *title, const char *message,
                            webview_dialog_cb cb, void *userdata)
{
    typephp_alert_dialog(w, title, message, 3, 1, cb, userdata);
}

void webview_tray_set_icon(webview_t *w, const unsigned char *icon_data, size_t icon_len)
{
    if (w == NULL || icon_data == NULL || icon_len == 0) return;
    NSData *data = [NSData dataWithBytes:icon_data length:icon_len];
    NSImage *image = [[NSImage alloc] initWithData:data];
    if (image == nil) return;
    typephp_dispatch_window(w, ^{
        NSStatusItem *item = typephp_tray_ensure(w);
        if (item != nil) {
            CGFloat side = MAX(14.0, [[NSStatusBar systemStatusBar] thickness] - 4.0);
            NSImage *scaled = typephp_tray_scaled_image(image, side);
            [item.button setImage:scaled];
            [item.button setToolTip:typephp_to_nsstring(webview_app.name.c_str())];
            [scaled release];
        }
        [image release];
    }, ^{ [image release]; });
}

void webview_tray_set_tooltip(webview_t *w, const char *tooltip)
{
    if (w == NULL) return;
    NSString *text = typephp_to_nsstring(tooltip != NULL ? tooltip : webview_app.name.c_str());
    if (text == nil) return;
    typephp_dispatch_window(w, ^{
        NSStatusItem *item = typephp_tray_ensure(w);
        if (item != nil) [item.button setToolTip:text];
    });
}

void webview_tray_set_menu(webview_t *w, const char *menu_json)
{
    if (w == NULL) return;
    std::vector<webview_menu_item> items = webview_parse_tray_menu(menu_json);
    std::vector<webview_menu_item> *copy = new std::vector<webview_menu_item>(items);
    typephp_dispatch_window(w, ^{
        NSStatusItem *item = typephp_tray_ensure(w);
        if (item == nil) { delete copy; return; }
        NSMenu *menu = [[NSMenu alloc] initWithTitle:typephp_to_nsstring(webview_app.name.c_str())];
        [w->trayHandler->menuIds removeAllObjects];
        for (size_t i = 0; i < copy->size(); ++i) {
            NSMenuItem *entry = [[NSMenuItem alloc]
                initWithTitle:typephp_to_nsstring((*copy)[i].label.c_str())
                       action:@selector(menuClick:)
                keyEquivalent:@""];
            [entry setTarget:w->trayHandler];
            [entry setTag:(NSInteger)i];
            [menu addItem:entry];
            [w->trayHandler->menuIds addObject:
                typephp_to_nsstring((*copy)[i].id.c_str())];
            [entry release];
        }
        [w->trayMenu release];
        w->trayMenu = menu;
        typephp_tray_log("SET_MENU count=%lu statusMenu=%d buttonMenu=%d",
                         (unsigned long)[menu numberOfItems],
                         [item menu] != nil ? 1 : 0,
                         [item.button menu] != nil ? 1 : 0);
        /* 不设置 statusItem.menu：否则左键也会弹菜单。左键由 button.action
           仅恢复窗口，右键由本地事件监听器命中状态栏图标时弹出菜单。 */
        [w->trayHandler installRightClickMonitor];
        delete copy;
    }, ^{ delete copy; });
}

static void typephp_tray_remove(webview_t *w)
{
    if (w == NULL) return;
    [w->trayHandler uninstallRightClickMonitor];
    if (w->statusItem != nil) {
        [[NSStatusBar systemStatusBar] removeStatusItem:w->statusItem];
        [w->statusItem release];
        w->statusItem = nil;
    }
}

void webview_tray_show(webview_t *w)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        typephp_tray_ensure(w);
    });
}

void webview_tray_hide(webview_t *w)
{
    if (w == NULL) return;
    typephp_dispatch_window(w, ^{
        typephp_tray_remove(w);
    });
}

void webview_on_tray_event(webview_t *w, webview_tray_cb cb, void *userdata)
{
    if (w == NULL) return;
    w->tray_cb = cb;
    w->tray_userdata = userdata;
}

int webview_clipboard_read(webview_t *w, char **out_text)
{
    (void)w;
    if (out_text == NULL) return 0;
    *out_text = NULL;
    NSString *text = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
    if (text == nil) return 0;
    const char *utf8 = [text UTF8String];
    if (utf8 == NULL) return 0;
    *out_text = strdup(utf8);
    return *out_text != NULL ? 1 : 0;
}

void webview_clipboard_write(webview_t *w, const char *text)
{
    (void)w;
    NSString *value = typephp_to_nsstring(text != NULL ? text : "");
    if (value == nil) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        [[NSPasteboard generalPasteboard] clearContents];
        [[NSPasteboard generalPasteboard] setString:value forType:NSPasteboardTypeString];
    });
}

void webview_notify(webview_t *w, const char *title, const char *message)
{
    (void)w;
    NSString *nsTitle = typephp_to_nsstring(
        title != NULL && title[0] != '\0' ? title : webview_app.name.c_str());
    NSString *nsMessage = typephp_to_nsstring(message != NULL ? message : "");
    if (nsTitle == nil || nsMessage == nil) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        NSUserNotification *note = [[NSUserNotification alloc] init];
        [note setTitle:nsTitle];
        [note setInformativeText:nsMessage];
        [note setSoundName:NSUserNotificationDefaultSoundName];
        [[NSUserNotificationCenter defaultUserNotificationCenter] deliverNotification:note];
        [note release];
#pragma clang diagnostic pop
        [pool drain];
    });
}

void webview_bind(webview_t *w, const char *name,
                  webview_handler_t handler, void *userdata)
{
    if (w == NULL || name == NULL) return;
    w->handler = handler;
    w->userdata = userdata;
    char *copy = strdup(name);
    if (copy == NULL) return;
    typephp_dispatch_window(w, ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        if (w->bind_name != NULL) {
            [w->contentController removeScriptMessageHandlerForName:
                typephp_to_nsstring(w->bind_name)];
            free(w->bind_name);
        }
        w->bind_name = copy;
        NSString *nsName = typephp_to_nsstring(copy);
        [w->contentController addScriptMessageHandler:w->messageHandler name:nsName];
        [pool drain];
    }, ^{ free(copy); });
}

void webview_eval(webview_t *w, const char *js)
{
    if (w == NULL || js == NULL) return;
    char *copy = strdup(js);
    if (copy == NULL) return;
    const bool debug = getenv("TYPEPHP_WEBVIEW_DEBUG") != NULL;
    WKWebView *view = [w->webview retain];
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSString *script = [[NSString alloc] initWithUTF8String:copy];
        if (script != nil) {
            [view evaluateJavaScript:script completionHandler:^(id result, NSError *error) {
                (void)result;
                if (error != NULL && debug) {
                    fprintf(stderr, "WEBVIEW_EVAL_ERROR=%s\n",
                            [[error localizedDescription] UTF8String]);
                }
            }];
            [script release];
        }
        free(copy);
        [view release];
        [pool drain];
    });
}

void webview_run(webview_t *w)
{
    if (w == NULL || ![NSThread isMainThread]) return;
    w->running = 1;
    [NSApp run];
    w->running = 0;
}

void webview_quit(webview_t *w)
{
    (void)w;
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSApp stop:nil];
        NSEvent *event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                           location:NSZeroPoint
                                      modifierFlags:0
                                          timestamp:0
                                       windowNumber:0
                                            context:nil
                                            subtype:0
                                              data1:0
                                              data2:0];
        [NSApp postEvent:event atStart:NO];
    });
}

void webview_destroy(webview_t *w)
{
    if (w == NULL) return;
    dispatch_block_t cleanup = ^{
        if (w->handlesLinks) {
            [[NSAppleEventManager sharedAppleEventManager] removeEventHandlerForEventClass:kInternetEventClass
                andEventID:kAEGetURL];
        }
        webview_shortcut(w, 0);
        webview_file_drop(w, 0);
        webview_app_menu(w, "", "[]");
        if (g_single_webview == w) g_single_webview = NULL;
        if (w->bind_name != NULL) {
            [w->contentController removeScriptMessageHandlerForName:
                typephp_to_nsstring(w->bind_name)];
            free(w->bind_name);
            w->bind_name = NULL;
        }
        w->messageHandler->owner = NULL;
        w->schemeHandler->owner = NULL;
        w->windowDelegate->owner = NULL;
        [w->window setDelegate:nil];
        [w->window setContentView:nil];
        [w->webview release];
        [w->window close];
        [w->window release];
        [w->contentController release];
        [w->messageHandler release];
        [w->windowDelegate release];
        [w->schemeHandler release];
        typephp_tray_remove(w);
        [w->trayMenu release];
        if (w->trayHandler != nil) {
            w->trayHandler->owner = NULL;
            [w->trayHandler->menuIds release];
            [w->trayHandler release];
        }
        free(w->csp);
        delete w;
    };
    if ([NSThread isMainThread]) cleanup();
    else dispatch_sync(dispatch_get_main_queue(), cleanup);
}

int webview_single_instance_acquire(const char *id)
{
    std::string safe = webview_single_id_sanitize(id);
    NSString *name = [NSString stringWithFormat:@"typephp-%s-activate-%s",
                      webview_app.instance_prefix.c_str(), safe.c_str()];
    const char *tmp = getenv("TMPDIR");
    std::string dir = (tmp != NULL && tmp[0] != '\0') ? std::string(tmp) : "/tmp";
    std::string lock_path = dir + "/" + webview_app.instance_prefix + "-" + safe + ".lock";
    // A background command may outlive the application and keep flock held.
    int fd = open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return 1; /* fail open if the temp directory is unusable */
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        [[NSDistributedNotificationCenter defaultCenter]
            postNotificationName:name object:nil userInfo:nil
               deliverImmediately:YES];
        return 0;
    }
    g_single_lock_fd = fd;
    g_single_notification_name = [name retain];
    g_single_observer = [[[NSDistributedNotificationCenter defaultCenter]
        addObserverForName:name object:nil queue:nil
        usingBlock:^(NSNotification *note) {
            (void)note;
            typephp_single_activate();
        }] retain];
    return 1;
}

void webview_single_instance_release()
{
    if (g_single_observer != nil) {
        [[NSDistributedNotificationCenter defaultCenter]
            removeObserver:g_single_observer];
        [g_single_observer release];
        g_single_observer = nil;
    }
    [g_single_notification_name release];
    g_single_notification_name = nil;
    if (g_single_lock_fd >= 0) {
        flock(g_single_lock_fd, LOCK_UN);
        close(g_single_lock_fd);
        g_single_lock_fd = -1;
    }
    g_single_webview = NULL;
}

} /* extern "C" */
