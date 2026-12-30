#pragma once

// AppKit handles application URLs and the system menu on the main thread.
std::string webview_startup_url() {
    @autoreleasepool {
        NSArray *args = [[NSProcessInfo processInfo] arguments];
        return args.count > 1 ? std::string([[args objectAtIndex:1] UTF8String]) : std::string();
    }
}

@interface TypePHPDropView : WKWebView
@property(nonatomic, assign) webview_t *dropOwner;
@end

@implementation TypePHPDropView
- (BOOL)hasFiles:(id<NSDraggingInfo>)sender {
    return self.dropOwner && [[sender draggingPasteboard] canReadObjectForClasses:@[[NSURL class]]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    return [self hasFiles:sender] ? NSDragOperationCopy : [super draggingEntered:sender];
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
    return [self hasFiles:sender] ? NSDragOperationCopy : [super draggingUpdated:sender];
}
- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender {
    return [self hasFiles:sender] || [super prepareForDragOperation:sender];
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    if (![self hasFiles:sender]) return [super performDragOperation:sender];
    NSArray *urls = [[sender draggingPasteboard] readObjectsForClasses:@[[NSURL class]]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    std::vector<std::string> paths;
    for (NSURL *url in urls) {
        if ([url isFileURL] && url.path) paths.emplace_back(url.path.UTF8String);
        if (paths.size() == 32) break;
    }
    webview_emit_paths(self.dropOwner, paths);
    return !paths.empty();
}
@end

int webview_file_drop(webview_t *w, int enabled) {
    if (!w) return 0;
    TypePHPDropView *view = (TypePHPDropView *)w->webview;
    view.dropOwner = enabled ? w : nullptr;
    if (enabled) [view registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    return 1;
}

int webview_app_menu(webview_t *w, const char *title, const char *json) {
    if (!w) return 0;
    NSMenu *bar = [NSApp mainMenu];
    if (w->appMenu) {
        [bar removeItem:w->appMenu];
        [w->appMenu release];
        w->appMenu = nil;
    }
    auto items = webview_parse_tray_menu(json);
    if (items.empty()) return 1;
    NSString *name = typephp_to_nsstring(title);
    NSMenu *group = [[NSMenu alloc] initWithTitle:name];
    w->appMenu = [[NSMenuItem alloc] initWithTitle:name action:nil keyEquivalent:@""];
    [w->appMenu setSubmenu:group];
    [bar addItem:w->appMenu];
    for (const auto &item : items) {
        NSMenuItem *entry = [group addItemWithTitle:typephp_to_nsstring(item.label.c_str())
                                             action:@selector(appAction:) keyEquivalent:@""];
        entry.representedObject = typephp_to_nsstring(item.id.c_str());
        entry.target = w->windowDelegate;
    }
    [group release];
    return 1;
}

static OSStatus hotkey_event(EventHandlerCallRef, EventRef event, void *data) {
    auto *w = static_cast<webview_t *>(data);
    EventHotKeyID id;
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID,
                          nullptr, sizeof(id), nullptr, &id) != noErr ||
        id.signature != 0x5450484b || id.id != 1) return eventNotHandledErr;
    webview_emit(w, "global_shortcut", "{}");
    return noErr;
}

int webview_shortcut(webview_t *w, char key) {
    if (!w || (key && (key < 'A' || key > 'Z'))) return 0;
    if (w->hotkey) UnregisterEventHotKey(w->hotkey);
    if (w->keyHandler) RemoveEventHandler(w->keyHandler);
    w->hotkey = nullptr;
    w->keyHandler = nullptr;
    if (!key) return 1;
    const UInt32 codes[] = {
        kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F,
        kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L,
        kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
        kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X,
        kVK_ANSI_Y, kVK_ANSI_Z
    };
    EventTypeSpec spec{kEventClassKeyboard, kEventHotKeyPressed};
    if (InstallEventHandler(GetApplicationEventTarget(), hotkey_event, 1, &spec, w, &w->keyHandler)
        != noErr) return 0;
    EventHotKeyID id{0x5450484b, 1};
    if (RegisterEventHotKey(codes[key - 'A'], controlKey | optionKey, id,
                            GetApplicationEventTarget(), 0, &w->hotkey) == noErr) return 1;
    webview_shortcut(w, 0);
    return 0;
}

void webview_monitors(webview_t *w, webview_monitor_cb cb, void *data) {
    if (!w || !cb) return;
    NSArray *screens = [NSScreen screens];
    NSScreen *primary = [screens firstObject];
    for (NSScreen *screen in screens) {
        NSRect area = screen.visibleFrame;
        webview_monitor_t info{int(area.origin.x), int(NSMaxY(primary.frame) - NSMaxY(area)),
                               int(area.size.width), int(area.size.height),
                               screen == primary, screen == w->window.screen};
        cb(&info, data);
    }
}

int webview_monitor_center(webview_t *w, int index) {
    NSArray *screens = [NSScreen screens];
    if (!w || index < 0 || (NSUInteger)index >= screens.count) return 0;
    NSRect area = [[screens objectAtIndex:index] visibleFrame];
    NSRect frame = [w->window frame];
    [w->window setFrameOrigin:NSMakePoint(MAX(NSMinX(area), NSMidX(area) - frame.size.width / 2),
                                           MAX(NSMinY(area), NSMidY(area) - frame.size.height / 2))];
    return 1;
}
