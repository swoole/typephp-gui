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

/* Window events delivered through webview_on_event(). */
enum {
    WEBVIEW_EVENT_CLOSE_REQUEST = 0, /* cb returns 0 to cancel, 1 to allow */
    WEBVIEW_EVENT_RESIZE = 1,
    WEBVIEW_EVENT_FOCUS = 2,
    WEBVIEW_EVENT_BLUR = 3,
};

typedef int (*webview_event_cb)(webview_t *w, int type,
                                const char *detail_json, void *userdata);
typedef void (*webview_dialog_cb)(webview_t *w, const char *result_json,
                                  void *userdata);
/* Returns 1 when handled; *out_bytes/*out_mime are malloc-allocated (caller frees). */
typedef int (*webview_asset_provider_t)(const char *path,
                                        unsigned char **out_bytes, size_t *out_len,
                                        char **out_mime, void *userdata);

/* Core window API */
webview_t *webview_create(int debug, void *native_window);
void webview_set_title(webview_t *w, const char *title);
void webview_set_size(webview_t *w, int width, int height, int resizable);
void webview_set_html(webview_t *w, const char *html);
void webview_bind(webview_t *w, const char *name, webview_handler_t handler, void *userdata);
void webview_eval(webview_t *w, const char *js);
void webview_run(webview_t *w);
void webview_quit(webview_t *w);
void webview_destroy(webview_t *w);

/* Async event channel (safe to call from any thread) */
void webview_emit(webview_t *w, const char *event, const char *payload_json);

/* Window events and controls */
void webview_on_event(webview_t *w, webview_event_cb cb, void *userdata);
void webview_close(webview_t *w, int force);
void webview_set_position(webview_t *w, int x, int y);
void webview_center(webview_t *w);
void webview_maximize(webview_t *w);
void webview_minimize(webview_t *w);
void webview_fullscreen(webview_t *w, int on);
void webview_focus(webview_t *w);

/* Native dialogs (async callback; results also pushed as dialog_result events) */
void webview_dialog_open(webview_t *w, const char *title, const char *default_dir,
                         const char *filters_json, int multiple,
                         webview_dialog_cb cb, void *userdata);
void webview_dialog_save(webview_t *w, const char *title, const char *default_path,
                         const char *filters_json,
                         webview_dialog_cb cb, void *userdata);
void webview_dialog_message(webview_t *w, const char *title, const char *message, int kind);
void webview_dialog_confirm(webview_t *w, const char *title, const char *message,
                            webview_dialog_cb cb, void *userdata);

/* Navigation, CSP and custom typephp:// asset protocol */
void webview_navigate(webview_t *w, const char *url);
void webview_set_csp(webview_t *w, const char *csp);
void webview_set_asset_provider(webview_t *w, webview_asset_provider_t provider,
                                void *userdata);

/* Shared helpers implemented in cpp/webview_bridge.cc */
const char *typephp_webview_get_csp(void);
const char *typephp_webview_mime_for(const char *path);
char *typephp_webview_inject_csp(const char *html, const char *csp);

#ifdef __cplusplus
}
#endif

/* Shared JSON IPC bridge used by GTK, WKWebView and WebView2 backends. */
#define TYPEPHP_WEBVIEW_BRIDGE_JS_IMPL(POST) \
    "(function(){" \
    "  if (window.typephp) return;" \
    "  var seq = 0, pending = {}, listeners = {};" \
    "  function settle(id, ok, value) {" \
    "    var p = pending[id]; if (!p) return;" \
    "    delete pending[id];" \
    "    if (p.timer) clearTimeout(p.timer);" \
    "    if (ok) p.resolve(value); else p.reject(value);" \
    "  }" \
    "  window.typephp = {" \
    "    invoke: function(cmd, payload, opts) {" \
    "      var id = ++seq, opt = opts || {};" \
    "      return new Promise(function(resolve, reject) {" \
    "        pending[id] = {resolve: resolve, reject: reject, timer: null};" \
    "        if (opt.timeout > 0) {" \
    "          pending[id].timer = setTimeout(function(){" \
    "            settle(id, false, new Error('IPC timeout: ' + cmd));" \
    "          }, opt.timeout);" \
    "        }" \
    "        if (opt.signal) {" \
    "          if (opt.signal.aborted) {" \
    "            settle(id, false, new Error('IPC aborted: ' + cmd)); return;" \
    "          }" \
    "          opt.signal.addEventListener('abort', function(){" \
    "            settle(id, false, new Error('IPC aborted: ' + cmd));" \
    "          }, {once: true});" \
    "        }" \
    "        try { " POST "(" \
    "          JSON.stringify({id: id, cmd: cmd, payload: payload || {}," \
    "                          origin: location.href}));" \
    "        } catch (e) { settle(id, false, e); }" \
    "      });" \
    "    }," \
    "    on: function(event, cb) {" \
    "      (listeners[event] = listeners[event] || []).push(cb);" \
    "      return function() { window.typephp.off(event, cb); };" \
    "    }," \
    "    off: function(event, cb) {" \
    "      var list = listeners[event]; if (!list) return;" \
    "      if (!cb) { delete listeners[event]; return; }" \
    "      for (var i = list.length - 1; i >= 0; i--) {" \
    "        if (list[i] === cb) list.splice(i, 1);" \
    "      }" \
    "    }," \
    "    _emit: function(event, payload) {" \
    "      var list = (listeners[event] || []).slice();" \
    "      for (var i = 0; i < list.length; i++) {" \
    "        try { list[i](payload); } catch (e) {}" \
    "      }" \
    "    }," \
    "    _resolve: function(msg) {" \
    "      if (msg.ok) settle(msg.id, true, msg.result);" \
    "      else settle(msg.id, false, new Error(msg.error || 'unknown error'));" \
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
