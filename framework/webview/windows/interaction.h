#pragma once

std::string webview_startup_url() {
    int argc = 0;
    auto **args = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!args) return {};
    std::string url = argc > 1 ? typephp_wide_to_utf8(args[1]) : "";
    LocalFree(args);
    return url;
}

static constexpr UINT app_menu_base = 6200;
static constexpr int app_hotkey = 6300;

int webview_app_menu(webview_t *w, const char *title, const char *json) {
    if (!w) return 0;
    auto items = webview_parse_tray_menu(json);
    HMENU bar = nullptr;
    if (!items.empty()) {
        bar = CreateMenu();
        HMENU popup = CreatePopupMenu();
        if (!bar || !popup || !AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(popup),
                                           typephp_utf8_to_wide(title).c_str())) {
            if (popup) DestroyMenu(popup);
            if (bar) DestroyMenu(bar);
            return 0;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            if (!AppendMenuW(popup, MF_STRING, app_menu_base + i,
                             typephp_utf8_to_wide(items[i].label.c_str()).c_str())) {
                DestroyMenu(bar);
                return 0;
            }
        }
    }
    if (!SetMenu(w->hwnd, bar)) {
        if (bar) DestroyMenu(bar);
        return 0;
    }
    if (w->appMenu) DestroyMenu(w->appMenu);
    w->appMenu = bar;
    w->appItems = std::move(items);
    DrawMenuBar(w->hwnd);
    typephp_win_sync_bounds(w);
    return 1;
}

int webview_shortcut(webview_t *w, char key) {
    if (!w || (key && (key < 'A' || key > 'Z'))) return 0;
    if (w->hotkey) UnregisterHotKey(w->hwnd, app_hotkey);
    w->hotkey = key && RegisterHotKey(w->hwnd, app_hotkey, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, key);
    return !key || w->hotkey;
}

int webview_file_drop(webview_t *w, int enabled) {
    if (!w || !w->controller) return 0;
    if (w->fileDrop == (enabled != 0)) return 1;
#ifdef __ICoreWebView2Controller4_INTERFACE_DEFINED__
    ComPtr<ICoreWebView2Controller4> controller;
    if (FAILED(w->controller.As(&controller)) ||
        FAILED(controller->put_AllowExternalDrop(!enabled))) return 0;
#else
    return 0;
#endif
    w->fileDrop = enabled != 0;
    DragAcceptFiles(w->hwnd, w->fileDrop);
    return 1;
}

static void receive_files(webview_t *w, HDROP drop) {
    std::vector<std::string> paths;
    UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
    for (UINT i = 0; i < count && i < 32; ++i) {
        UINT size = DragQueryFileW(drop, i, nullptr, 0);
        if (!size || size > 8192) continue;
        std::vector<wchar_t> path(size + 1);
        if (DragQueryFileW(drop, i, path.data(), size + 1))
            paths.push_back(typephp_wide_to_utf8(path.data()));
    }
    DragFinish(drop);
    if (w->fileDrop) webview_emit_paths(w, paths);
}

static BOOL CALLBACK collect_monitors(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    reinterpret_cast<std::vector<HMONITOR> *>(data)->push_back(monitor);
    return TRUE;
}

static std::vector<HMONITOR> windows_monitors() {
    std::vector<HMONITOR> monitors;
    EnumDisplayMonitors(nullptr, nullptr, collect_monitors, reinterpret_cast<LPARAM>(&monitors));
    return monitors;
}

void webview_monitors(webview_t *w, webview_monitor_cb cb, void *data) {
    if (!w || !cb) return;
    auto current = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
    for (auto monitor : windows_monitors()) {
        MONITORINFO info{sizeof(MONITORINFO)};
        if (!GetMonitorInfoW(monitor, &info)) return;
        auto r = info.rcWork;
        webview_monitor_t result{int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top),
                                 bool(info.dwFlags & MONITORINFOF_PRIMARY), monitor == current};
        cb(&result, data);
    }
}

int webview_monitor_center(webview_t *w, int index) {
    auto monitors = windows_monitors();
    if (!w || index < 0 || static_cast<size_t>(index) >= monitors.size()) return 0;
    MONITORINFO info{sizeof(MONITORINFO)};
    RECT frame;
    if (!GetMonitorInfoW(monitors[index], &info) || !GetWindowRect(w->hwnd, &frame)) return 0;
    auto r = info.rcWork;
    auto dx = (r.right - r.left) - (frame.right - frame.left);
    auto dy = (r.bottom - r.top) - (frame.bottom - frame.top);
    return SetWindowPos(w->hwnd, nullptr, r.left + (dx > 0 ? dx / 2 : 0),
                        r.top + (dy > 0 ? dy / 2 : 0), 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
}
