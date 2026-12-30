#include <phpx.h>
#include "../../core/window.h"

using namespace php;

void php_webview_dialog_open(String window, String title, String default_dir,
                             String filters_json, Int multiple) {
    auto *view = desktop_window(window.data());
    if (view != NULL) {
        webview_dialog_open(view, title.data(), default_dir.data(),
                            filters_json.data(), static_cast<int>(multiple),
                            nullptr, NULL);
    }
}

void php_webview_dialog_select_dir(String window, String title, String default_dir) {
    auto *view = desktop_window(window.data());
    if (view != NULL) {
        webview_dialog_select_dir(view, title.data(), default_dir.data(),
                                  nullptr, NULL);
    }
}

void php_webview_dialog_save(String window, String title, String default_path,
                             String filters_json) {
    auto *view = desktop_window(window.data());
    if (view != NULL) {
        webview_dialog_save(view, title.data(), default_path.data(),
                            filters_json.data(), nullptr, NULL);
    }
}

void php_webview_dialog_message(String window, String title, String message, Int kind) {
    auto *view = desktop_window(window.data());
    if (view != NULL) {
        webview_dialog_message(view, title.data(), message.data(),
                               static_cast<int>(kind));
    }
}

void php_webview_dialog_confirm(String window, String title, String message) {
    auto *view = desktop_window(window.data());
    if (view != NULL) {
        webview_dialog_confirm(view, title.data(), message.data(),
                               nullptr, NULL);
    }
}
