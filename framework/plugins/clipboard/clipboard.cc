#include <phpx.h>
#include "../../core/window.h"

using namespace php;

String php_webview_clipboard_read(String window) {
    auto *view = desktop_window(window.data());
    char *text = NULL;
    if (view == NULL || !webview_clipboard_read(view, &text) || text == NULL) {
        return String("");
    }
    String result(text);
    free(text);
    return result;
}

void php_webview_clipboard_write(String window, String text) {
    auto *view = desktop_window(window.data());
    if (view != NULL) {
        webview_clipboard_write(view, text.data());
    }
}
