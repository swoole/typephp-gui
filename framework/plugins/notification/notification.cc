#include <phpx.h>
#include "../../core/window.h"

using namespace php;

void php_webview_notify(String window, String title, String message) {
    auto *view = desktop_window(window.data());
    if (view != NULL) {
        webview_notify(view, title.data(), message.data());
    }
}
