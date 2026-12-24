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
@class TypePHPMessageHandler, TypePHPWindowDelegate;

struct webview {
    NSWindow *window;
    WKWebView *webview;
    WKUserContentController *contentController;
    TypePHPMessageHandler *messageHandler;
    TypePHPWindowDelegate *windowDelegate;
    char *bind_name;
    webview_handler_t handler;
    void *userdata;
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
    if (w == NULL) {
        return;
    }
    char *copy = title != NULL ? strdup(title) : NULL;
    if (copy == NULL) {
        return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        NSString *text = typephp_to_nsstring(copy);
        if (text != nil) {
            [w->window setTitle:text];
        }
        free(copy);
    });
}

void webview_set_size(webview_t *w, int width, int height, int resizable)
{
    if (w == NULL) {
        return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        if (width > 0 && height > 0) {
            [w->window setContentSize:NSMakeSize((CGFloat)width, (CGFloat)height)];
        }
        NSWindowStyleMask style = [w->window styleMask];
        if (resizable) {
            style |= NSWindowStyleMaskResizable;
        } else {
            style &= ~NSWindowStyleMaskResizable;
        }
        [w->window setStyleMask:style];
    });
}

void webview_set_html(webview_t *w, const char *html)
{
    if (w == NULL || html == NULL) {
        return;
    }
    char *copy = strdup(html);
    if (copy == NULL) {
        return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSString *text = [[NSString alloc] initWithBytes:copy
                                                 length:strlen(copy)
                                               encoding:NSUTF8StringEncoding];
        if (text != nil) {
            [w->webview loadHTMLString:text baseURL:nil];
            [text release];
        }
        free(copy);
        [pool drain];
    });
}

void webview_bind(webview_t *w, const char *name,
                  webview_handler_t handler, void *userdata)
{
    if (w == NULL || name == NULL) {
        return;
    }
    w->handler = handler;
    w->userdata = userdata;
    char *copy = strdup(name);
    if (copy == NULL) {
        return;
    }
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
    if (w == NULL || js == NULL) {
        return;
    }
    char *copy = strdup(js);
    if (copy == NULL) {
        return;
    }
    const bool debug = getenv("TYPEPHP_WEBVIEW_DEBUG") != NULL;
    WKWebView *view = [w->webview retain];
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
        NSString *script = [[NSString alloc] initWithBytes:copy
                                                   length:strlen(copy)
                                                 encoding:NSUTF8StringEncoding];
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
    if (w == NULL || ![NSThread isMainThread]) {
        return;
    }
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
    if (w == NULL) {
        return;
    }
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
        free(w);
    };
    if ([NSThread isMainThread]) {
        cleanup();
    } else {
        dispatch_sync(dispatch_get_main_queue(), cleanup);
    }
}

} /* extern "C" */
