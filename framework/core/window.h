#pragma once
#include "../webview/webview.h"

// Implemented by the chosen host. Plugin bindings only borrow the target
// for the current UI-thread call. Unknown or closing windows return nullptr.
webview_t *desktop_window(const char *label);
