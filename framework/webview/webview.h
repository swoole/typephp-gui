/*
 * Reusable cross-platform WebView C ABI for TypePHP GUI applications.
 *
 * Uses the operating system's WebView rather than bundling CEF/Chromium:
 *   - Linux: WebKitGTK 4.1 (GTK3), implemented in framework/webview/linux/webview_linux.cc
 *   - macOS: WKWebView (AppKit), implemented in framework/webview/macos/webview_macos.mm
 *   - Windows: WebView2 (Win32), implemented in framework/webview/windows/webview_win.cc
 *
 * This is the base library layer: it owns window lifecycle, native dialogs,
 * tray/clipboard/notifications, CSP injection and custom resource providers.
 * It has no knowledge of the application's JSON IPC protocol, asset scope or PHP
 * bindings; the host application supplies those through webview_bind(),
 * webview_set_init_script() and webview_set_asset_provider().
 *
 * API is intentionally compatible with the zserge/webview C interface so the
 * backend can be swapped without changing calling code.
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
    WEBVIEW_EVENT_DISPATCH = 4, /* scheduled by webview_post_dispatch */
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
void webview_set_init_script(webview_t *w, const char *js);
void webview_eval(webview_t *w, const char *js);
void webview_run(webview_t *w);
void webview_quit(webview_t *w);
void webview_destroy(webview_t *w);

/* Async event channel (safe to call from any thread) */
void webview_emit(webview_t *w, const char *event, const char *payload_json);

/* Window events and controls */
void webview_on_event(webview_t *w, webview_event_cb cb, void *userdata);
/* UI thread only. Defer work until the native callback has returned.
 * Destroying the target cancels delivery. Returns 0 on scheduling failure. */
int webview_post_dispatch(webview_t *w);
void webview_close(webview_t *w, int force);
void webview_set_position(webview_t *w, int x, int y);
void webview_center(webview_t *w);
void webview_maximize(webview_t *w);
void webview_minimize(webview_t *w);
void webview_fullscreen(webview_t *w, int on);
void webview_focus(webview_t *w);
void webview_hide(webview_t *w);

/* Native desktop interaction. UI thread only. Indexes are per enumeration.
 * A menu action emits menu_item {id}, a hotkey emits global_shortcut {},
 * a local file drop emits file_drop {paths}. Zero means unsupported/failure. */
int webview_app_menu(webview_t *w, const char *title, const char *items_json);
int webview_file_drop(webview_t *w, int enabled);
int webview_shortcut(webview_t *w, char key); /* Ctrl+Alt+A..Z, zero unregisters */
typedef struct {
    int x, y, width, height; /* work area in platform window coordinates */
    int primary, current;
} webview_monitor_t;
typedef void (*webview_monitor_cb)(const webview_monitor_t *monitor, void *userdata);
void webview_monitors(webview_t *w, webview_monitor_cb cb, void *userdata);
int webview_monitor_center(webview_t *w, int index);
/* Prepare before opening the main window. Returned URL is malloc-owned. */
void webview_prepare_links(const char *scheme);
char *webview_take_link(webview_t *w);

/* Native dialogs (async callback; results also pushed as dialog_result events) */
void webview_dialog_open(webview_t *w, const char *title, const char *default_dir,
                         const char *filters_json, int multiple,
                         webview_dialog_cb cb, void *userdata);
/* Select a single existing directory (filesystem directory picker). */
void webview_dialog_select_dir(webview_t *w, const char *title,
                               const char *default_dir,
                               webview_dialog_cb cb, void *userdata);
void webview_dialog_save(webview_t *w, const char *title, const char *default_path,
                         const char *filters_json,
                         webview_dialog_cb cb, void *userdata);
void webview_dialog_message(webview_t *w, const char *title, const char *message, int kind);
void webview_dialog_confirm(webview_t *w, const char *title, const char *message,
                            webview_dialog_cb cb, void *userdata);

/* Navigation, CSP and custom scheme resource provider */
void webview_navigate(webview_t *w, const char *url);
void webview_set_csp(webview_t *w, const char *csp);
void webview_set_asset_provider(webview_t *w, webview_asset_provider_t provider,
                                void *userdata);

/* System tray, clipboard and native notifications.
 * icon_data holds raw PNG (Linux/macOS) or ICO (Windows) bytes supplied by the
 * host; menu_json is [{"id":"show","label":"Show Window"}, ...].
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

/* Single-instance coordination.
 * acquire() returns 1 when this process owns the instance and should create
 * the window; it returns 0 when another instance is already running (after
 * activating that instance's window). Call release() before exiting once
 * ownership was acquired. The id is sanitized to [A-Za-z0-9._-]. */
int webview_single_instance_acquire(const char *id);
void webview_single_instance_release(void);

/* Shared library helpers implemented in framework/webview/webview_common.cc */
const char *webview_mime_for(const char *path);
char *webview_inject_csp(const char *html, const char *csp);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <cstdint>
#include <string>
#include <string.h>
#include <vector>

// Set by the host before opening the first window. The application owns
// branding and any instance identifiers retained for upgrade compatibility.
struct webview_application {
    std::string name = "TypePHP";
    std::string profile = "TypePHPWebView";
    std::string instance_prefix = "typephp";
    std::string window_class = "TypePHPWebView2Window";
};
inline webview_application webview_app;

void webview_emit_paths(webview_t *w, const std::vector<std::string> &paths);
void webview_emit_menu(webview_t *w, const std::string &id);
bool webview_queue_link(const std::string &url);
bool webview_links_enabled();

struct webview_menu_item {
    std::string id;
    std::string label;
};

static inline std::string webview_single_id_sanitize(const char *id) {
    std::string out;
    if (id == NULL) return "default";
    for (const char *p = id; *p != '\0' && out.size() < 48; ++p) {
        char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            out.push_back(c);
        }
    }
    return out.empty() ? std::string("default") : out;
}

static inline int webview_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline bool webview_parse_hex4(const std::string &s, size_t at, uint32_t &out) {
    if (at + 4 > s.size()) return false;
    uint32_t code = 0;
    for (size_t i = 0; i < 4; ++i) {
        int digit = webview_hex_digit(s[at + i]);
        if (digit < 0) return false;
        code = (code << 4) | static_cast<uint32_t>(digit);
    }
    out = code;
    return true;
}

static inline void webview_append_utf8(std::string &out, uint32_t cp) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/* Decode JSON string escapes (including \uXXXX and surrogate pairs) into UTF-8. */
static inline std::string webview_json_unescape(const std::string &raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != '\\' || i + 1 >= raw.size()) {
            out.push_back(raw[i]);
            continue;
        }
        char next = raw[++i];
        switch (next) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            uint32_t cp = 0;
            if (!webview_parse_hex4(raw, i + 1, cp)) {
                out.append("\\u");
                break;
            }
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < raw.size()
                && raw[i + 1] == '\\' && raw[i + 2] == 'u') {
                uint32_t low = 0;
                if (webview_parse_hex4(raw, i + 3, low) && low >= 0xDC00 && low <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    i += 6;
                }
            }
            webview_append_utf8(out, cp);
            break;
        }
        default:
            out.push_back('\\');
            out.push_back(next);
            break;
        }
    }
    return out;
}

/* Menu input is an array of flat string maps. Only consume delimiters
 * outside strings, including when a label ends with an escaped backslash. */
static inline bool webview_menu_string(const char *&p, std::string &out) {
    if (*p != '"') return false;
    const char *start = ++p;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) ++p;
        ++p;
    }
    if (!*p) return false;
    out = webview_json_unescape(std::string(start, p - start));
    ++p;
    return true;
}

static inline std::vector<webview_menu_item> webview_parse_tray_menu(const char *json) {
    std::vector<webview_menu_item> items;
    if (!json) return items;
    const char *p = json;
    auto skip = [&]() { p += strspn(p, " \r\t\n"); };
    skip();
    if (*p++ != '[') return {};
    skip();
    while (*p == '{') {
        ++p;
        skip();
        webview_menu_item item;
        while (*p == '"') {
            std::string key, value;
            if (!webview_menu_string(p, key)) return {};
            skip();
            if (*p++ != ':') return {};
            skip();
            if (!webview_menu_string(p, value)) return {};
            if (key == "id") item.id = value;
            if (key == "label") item.label = value;
            skip();
            if (*p != ',') break;
            ++p;
            skip();
        }
        if (*p++ != '}') return {};
        skip();
        if (*p == ',') {
            ++p;
            skip();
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

#if defined(__linux__)
/* Implemented in framework/webview/linux/webview_linux.cc (GTK3 + WebKitGTK 4.1). */
struct webview;
#elif defined(__APPLE__)
/* Implemented in framework/webview/macos/webview_macos.mm (Objective-C++). */
struct webview;
#elif defined(_WIN32)
/* Implemented in framework/webview/windows/webview_win.cc (Win32 + WebView2). */
struct webview;
#else
#error "Unsupported webview platform: use Linux/WebKitGTK, macOS/WKWebView or Windows/WebView2"
#endif

#endif /* TYPEPHP_WEBVIEW_H */
