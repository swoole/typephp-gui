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
#include <string.h>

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
typedef void (*webview_tray_cb)(webview_t *w, const char *event, void *userdata);
/* Returns 1 when handled; out_bytes/out_mime are malloc-allocated (caller frees). */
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

/* System tray, clipboard and native notifications.
 * icon_data holds raw PNG (Linux/macOS) or ICO (Windows) bytes from the
 * embedded archive; no temporary icon file is required on disk.
 * menu_json is [{"id":"show","label":"Show Window"}, ...].
 * Tray clicks and menu activations arrive via webview_on_tray_event() as JSON:
 *   {"event":"click"} / {"event":"right_click"} / {"event":"menu","id":"..."}
 */
void webview_tray_set_icon(webview_t *w, const unsigned char *icon_data, size_t icon_len);
void webview_tray_set_tooltip(webview_t *w, const char *tooltip);
void webview_tray_set_menu(webview_t *w, const char *menu_json);
void webview_tray_show(webview_t *w);
void webview_tray_hide(webview_t *w);
void webview_on_tray_event(webview_t *w, webview_tray_cb cb, void *userdata);
/* Returns 1 and malloc-allocated UTF-8 text in *out_text (caller frees), 0 on empty/error. */
int webview_clipboard_read(webview_t *w, char **out_text);
void webview_clipboard_write(webview_t *w, const char *text);
void webview_notify(webview_t *w, const char *title, const char *message);

/* Shared helpers implemented in cpp/webview_bridge.cc */
const char *typephp_webview_get_csp(void);
const char *typephp_webview_mime_for(const char *path);
char *typephp_webview_inject_csp(const char *html, const char *csp);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <string>
#include <vector>

struct webview_menu_item {
    std::string id;
    std::string label;
};

/* Minimal parser for [{"id":"...","label":"..."}, ...] used by all tray backends. */
static inline std::vector<webview_menu_item> typephp_parse_tray_menu(const char *json) {
    std::vector<webview_menu_item> items;
    if (json == NULL) return items;
    const char *p = json;
    while ((p = strchr(p, '{')) != NULL) {
        p++;
        const char *end = strchr(p, '}');
        if (end == NULL) break;
        std::string block(p, end - p);
        p = end + 1;
        webview_menu_item item;
        size_t at = 0;
        while (at < block.size()) {
            size_t q1 = block.find('"', at);
            if (q1 == std::string::npos) break;
            size_t q2 = block.find('"', q1 + 1);
            while (q2 != std::string::npos && block[q2 - 1] == '\\') {
                q2 = block.find('"', q2 + 1);
            }
            if (q2 == std::string::npos) break;
            std::string key = block.substr(q1 + 1, q2 - q1 - 1);
            size_t colon = block.find(':', q2 + 1);
            if (colon == std::string::npos) { at = q2 + 1; continue; }
            size_t c = block.find('"', colon + 1);
            size_t c2 = block.find('"', c + 1);
            while (c2 != std::string::npos && block[c2 - 1] == '\\') {
                c2 = block.find('"', c2 + 1);
            }
            if (c2 == std::string::npos) break;
            std::string value = block.substr(c + 1, c2 - c - 1);
            if (key == "id") item.id = value;
            else if (key == "label") item.label = value;
            at = c2 + 1;
        }
        if (!item.id.empty() || !item.label.empty()) {
            if (item.id.empty()) item.id = item.label;
            if (item.label.empty()) item.label = item.id;
            items.push_back(item);
            if (items.size() >= 16) break;
        }
    }
    return items;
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
