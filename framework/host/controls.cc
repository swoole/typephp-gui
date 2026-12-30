#include <phpx.h>
#include "../core/window.h"

using namespace php;

void php_webview_close(Int force) {
    if (auto *view = desktop_window("main")) {
        webview_close(view, static_cast<int>(force));
    }
}

void php_webview_hide() {
    if (auto *view = desktop_window("main")) {
        webview_hide(view);
    }
}

void php_webview_quit() {
    if (auto *view = desktop_window("main")) {
        webview_quit(view);
    }
}

void php_webview_navigate(String url) {
    if (auto *view = desktop_window("main")) {
        webview_navigate(view, url.data());
    }
}

void php_webview_focus() {
    if (auto *view = desktop_window("main")) {
        webview_focus(view);
    }
}

void php_webview_tray_set_icon(String icon_data) {
    if (auto *view = desktop_window("main")) {
        webview_tray_set_icon(view,
            reinterpret_cast<const unsigned char *>(icon_data.data()),
            icon_data.length());
    }
}

void php_webview_tray_set_tooltip(String tooltip) {
    if (auto *view = desktop_window("main")) {
        webview_tray_set_tooltip(view, tooltip.data());
    }
}

void php_webview_tray_set_menu(String items_json) {
    if (auto *view = desktop_window("main")) {
        webview_tray_set_menu(view, items_json.data());
    }
}

void php_webview_tray_show() {
    if (auto *view = desktop_window("main")) {
        webview_tray_show(view);
    }
}

void php_webview_tray_hide() {
    if (auto *view = desktop_window("main")) {
        webview_tray_hide(view);
    }
}
