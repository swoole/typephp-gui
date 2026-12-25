/*
 * Single-file C webview binding for TypePHP GUI applications.
 *
 * Uses the operating system's WebView rather than bundling CEF/Chromium:
 *   - Linux: WebKitGTK 4.1 (GTK3), implemented in cpp/linux/webview_linux.cc
 *   - macOS: WKWebView (AppKit), implemented in cpp/macos/webview_macos.mm
 *   - Windows: WebView2 (Win32), implemented in cpp/windows/webview_win.cc
 *
 * API is intentionally compatible with the zserge/webview C interface so the
 * backend can be swapped without changing TypePHP/C++ calling code.
 */
#ifndef TYPEPHP_WEBVIEW_H
#define TYPEPHP_WEBVIEW_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*webview_handler_t)(const char *request_json, void *userdata);
typedef struct webview webview_t;

webview_t *webview_create(int debug, void *native_window);
void webview_set_title(webview_t *w, const char *title);
void webview_set_size(webview_t *w, int width, int height, int resizable);
void webview_set_html(webview_t *w, const char *html);
void webview_bind(webview_t *w, const char *name, webview_handler_t handler, void *userdata);
void webview_eval(webview_t *w, const char *js);
void webview_run(webview_t *w);
void webview_quit(webview_t *w);
void webview_destroy(webview_t *w);

#ifdef __cplusplus
}
#endif

/* Shared JSON IPC bridge used by GTK, WKWebView and WebView2 backends. */
#define TYPEPHP_WEBVIEW_BRIDGE_JS_IMPL(POST) \
    "(function(){" \
    "  if (window.typephp) return;" \
    "  var seq = 0, pending = {};" \
    "  window.typephp = {" \
    "    invoke: function(cmd, payload) {" \
    "      var id = ++seq;" \
    "      return new Promise(function(resolve, reject) {" \
    "        pending[id] = {resolve: resolve, reject: reject};" \
    "        " POST "(" \
    "          JSON.stringify({id: id, cmd: cmd, payload: payload || {}}));" \
    "      });" \
    "    }," \
    "    _resolve: function(msg) {" \
    "      var p = pending[msg.id];" \
    "      if (!p) return;" \
    "      delete pending[msg.id];" \
    "      if (msg.ok) p.resolve(msg.result);" \
    "      else p.reject(new Error(msg.error || 'unknown error'));" \
    "    }" \
    "  };" \
    "})();"

#if defined(_WIN32)
static const char *TYPEPHP_WEBVIEW_BRIDGE_JS =
    TYPEPHP_WEBVIEW_BRIDGE_JS_IMPL("window.chrome.webview.postMessage");
#else
static const char *TYPEPHP_WEBVIEW_BRIDGE_JS =
    TYPEPHP_WEBVIEW_BRIDGE_JS_IMPL("window.webkit.messageHandlers.typephp.postMessage");
#endif

#if defined(__linux__)
/* Implemented in cpp/linux/webview_linux.cc (GTK3 + WebKitGTK 4.1). */
struct webview;
#elif defined(__APPLE__)
/* Implemented in cpp/macos/webview_macos.mm (Objective-C++). */
struct webview;
#elif defined(_WIN32)
/* Implemented in cpp/windows/webview_win.cc (Win32 + WebView2). */
struct webview;
#else
#error "Unsupported webview platform: use Linux/WebKitGTK, macOS/WKWebView or Windows/WebView2"
#endif

#endif /* TYPEPHP_WEBVIEW_H */
