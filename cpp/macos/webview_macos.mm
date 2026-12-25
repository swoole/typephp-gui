/*
 * macOS WebView backend for TypePHP GUI applications.
 *
 * Uses WKWebView inside an AppKit NSWindow. Implements the C API declared in
 * cpp/webview.h so cpp/webview_bridge.cc builds unchanged on macOS.
 *
 * Build with project.macos.yml:
 *   tpc project.macos.yml --job 1
 */
#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>

#include "../webview.h"

#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

@class NSWindow, WKWebView, WKUserContentController;
@class TypePHPMessageHandler, TypePHPWindowDelegate, TypePHPURLSchemeHandler;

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
};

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
        NSString *mimeStr = mime != NULL
            ? [[[NSString alloc] initWithUTF8String:mime] autorelease]
            : @"application/octet-stream";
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
    if (w != NULL) {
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

static void typephp_install_main_menu(void)
{
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSMenu *mainMenu = [[NSMenu alloc] initWithTitle:@"MainMenu"];
        NSMenuItem *appItem = [[NSMenuItem alloc] initWithTitle:@"TypePHP FlyEnv"
                                                        action:nil
                                                 keyEquivalent:@""];
        NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"TypePHP FlyEnv"];
        [appMenu addItemWithTitle:@"Quit TypePHP FlyEnv"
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

static webview_t *typephp_create_on_main(int debug, void *native_window)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    if (debug) {
        [[NSUserDefaults standardUserDefaults] setBool:YES forKey:@"WebKitDeveloperExtras"];
    }
    typephp_install_main_menu();

    webview_t *w = (webview_t *)calloc(1, sizeof(webview_t));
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
        free(w);
        [pool drain];
        return NULL;
    }
    [w->window setTitle:@"TypePHP FlyEnv"];

    w->windowDelegate = [[TypePHPWindowDelegate alloc] init];
    w->windowDelegate->owner = w;
    [w->window setDelegate:w->windowDelegate];

    WKUserContentController *uc = [[WKUserContentController alloc] init];
    WKUserScript *bridge = [[WKUserScript alloc]
        initWithSource:typephp_to_nsstring(TYPEPHP_WEBVIEW_BRIDGE_JS)
         injectionTime:WKUserScriptInjectionTimeAtDocumentStart
      forMainFrameOnly:NO];
    [uc addUserScript:bridge];
    [bridge release];
    w->contentController = [uc retain];

    WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
    config.userContentController = uc;
    [uc release];

    w->schemeHandler = [[TypePHPURLSchemeHandler alloc] init];
    w->schemeHandler->owner = w;
    [config setURLSchemeHandler:w->schemeHandler forURLScheme:@"typephp"];

    NSRect frame = [w->window contentRectForFrameRect:[w->window frame]];
    WKWebView *web = [[WKWebView alloc] initWithFrame:frame configuration:config];
    [config release];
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
    dispatch_async(dispatch_get_main_queue(), ^{
        NSString *text = typephp_to_nsstring(copy);
        if (text != nil) [w->window setTitle:text];
        free(copy);
    });
}

void webview_set_size(webview_t *w, int width, int height, int resizable)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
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
    char *injected = typephp_webview_inject_csp(html, typephp_webview_get_csp());
    if (injected == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSString *text = [[NSString alloc] initWithUTF8String:injected];
        if (text != nil) {
            [w->webview loadHTMLString:text baseURL:nil];
            [text release];
        }
        free(injected);
        [pool drain];
    });
}

void webview_navigate(webview_t *w, const char *url)
{
    if (w == NULL || url == NULL) return;
    char *copy = strdup(url);
    if (copy == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSString *text = typephp_to_nsstring(copy);
        if (text != nil) {
            NSURLRequest *req = [NSURLRequest requestWithURL:[NSURL URLWithString:text]];
            if (req != nil) [w->webview loadRequest:req];
        }
        free(copy);
    });
}

void webview_set_csp(webview_t *w, const char *csp)
{
    (void)w;
    (void)csp;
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

void webview_close(webview_t *w, int force)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (force) [w->window close];
        else [w->window performClose:nil];
    });
}

void webview_set_position(webview_t *w, int x, int y)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSRect frame = [w->window frame];
        frame.origin = NSMakePoint((CGFloat)x, (CGFloat)y);
        [w->window setFrame:frame display:YES];
    });
}

void webview_center(webview_t *w)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{ [w->window center]; });
}

void webview_maximize(webview_t *w)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{ [w->window zoom:nil]; });
}

void webview_minimize(webview_t *w)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{ [w->window miniaturize:nil]; });
}

void webview_fullscreen(webview_t *w, int on)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        BOOL active = ([w->window styleMask] & NSWindowStyleMaskFullScreen) != 0;
        if ((on != 0) != active) [w->window toggleFullScreen:nil];
    });
}

void webview_focus(webview_t *w)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        [w->window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
    });
}

void webview_dialog_open(webview_t *w, const char *title, const char *default_dir,
                         const char *filters_json, int multiple,
                         webview_dialog_cb cb, void *userdata)
{
    if (w == NULL) return;
    (void)filters_json;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        [panel setTitle:typephp_to_nsstring(title != NULL ? title : "Select file")];
        if (default_dir != NULL && default_dir[0] != '\0') {
            [panel setDirectoryURL:[NSURL fileURLWithPath:typephp_to_nsstring(default_dir)]];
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
            typephp_finish_dialog(w, json, cb, userdata);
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
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSSavePanel *panel = [NSSavePanel savePanel];
        [panel setTitle:typephp_to_nsstring(title != NULL ? title : "Save file")];
        if (default_path != NULL && default_path[0] != '\0') {
            NSString *path = typephp_to_nsstring(default_path);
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
            typephp_finish_dialog(w, json, cb, userdata);
        }];
        [pool drain];
    });
}

static void typephp_alert_dialog(webview_t *w, const char *title, const char *message,
                                 int kind, int confirm,
                                 webview_dialog_cb cb, void *userdata)
{
    if (w == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSAlert *alert = [[NSAlert alloc] init];
        [alert setMessageText:typephp_to_nsstring(title != NULL ? title : "TypePHP FlyEnv")];
        [alert setInformativeText:typephp_to_nsstring(message != NULL ? message : "")];
        [alert setAlertStyle:(kind == 2 ? NSAlertStyleCritical : NSAlertStyleInformational)];
        [alert addButtonWithTitle:@"OK"];
        if (confirm) [alert addButtonWithTitle:@"Cancel"];
        [alert beginSheetModalForWindow:w->window completionHandler:^(NSModalResponse resp) {
            BOOL ok = !confirm || resp == NSAlertFirstButtonReturn;
            NSString *json = confirm
                ? [NSString stringWithFormat:@"{\"canceled\":%@,\"confirmed\":%@}",
                    ok ? @"false" : @"true", ok ? @"true" : @"false"]
                : @"{\"canceled\":false,\"confirmed\":true}";
            typephp_finish_dialog(w, json, cb, userdata);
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

void webview_bind(webview_t *w, const char *name,
                  webview_handler_t handler, void *userdata)
{
    if (w == NULL || name == NULL) return;
    w->handler = handler;
    w->userdata = userdata;
    char *copy = strdup(name);
    if (copy == NULL) return;
    dispatch_async(dispatch_get_main_queue(), ^{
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
    });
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
        if (w->bind_name != NULL) {
            [w->contentController removeScriptMessageHandlerForName:
                typephp_to_nsstring(w->bind_name)];
            free(w->bind_name);
            w->bind_name = NULL;
        }
        [w->window setDelegate:nil];
        [w->window setContentView:nil];
        [w->webview release];
        [w->window close];
        [w->window release];
        [w->contentController release];
        [w->messageHandler release];
        [w->windowDelegate release];
        [w->schemeHandler release];
        free(w);
    };
    if ([NSThread isMainThread]) cleanup();
    else dispatch_sync(dispatch_get_main_queue(), cleanup);
}

} /* extern "C" */
