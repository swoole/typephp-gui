/*
 * Single-file C webview binding for TypePHP GUI applications.
 *
 * Uses the operating system's WebView rather than bundling CEF/Chromium:
 *   - Linux: WebKitGTK 4.1 (GTK3), implemented here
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

#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <stdlib.h>
#include <string.h>

struct webview {
    GtkWidget *window;
    WebKitWebView *webview;
    char *bind_name;
    webview_handler_t handler;
    void *userdata;
};

static void typephp_webview_on_message(WebKitUserContentManager *ucm,
                                       WebKitJavascriptResult *result,
                                       gpointer data) {
    (void)ucm;
    webview_t *w = (webview_t *)data;
    if (w == NULL || w->handler == NULL) {
        return;
    }
    JSCValue *value = webkit_javascript_result_get_js_value(result);
    gchar *message = jsc_value_to_string(value);
    if (message != NULL) {
        w->handler(message, w->userdata);
        g_free(message);
    }
}

static int typephp_main_active = 0;

static void typephp_on_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    if (typephp_main_active) {
        gtk_main_quit();
    }
}

webview_t *webview_create(int debug, void *native_window) {
    if (!gtk_init_check(NULL, NULL)) {
        return NULL;
    }
    webview_t *w = (webview_t *)calloc(1, sizeof(webview_t));
    if (w == NULL) {
        return NULL;
    }
    w->window = native_window != NULL
        ? GTK_WIDGET(native_window)
        : gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(w->window), 1100, 720);
    g_signal_connect(G_OBJECT(w->window), "destroy", G_CALLBACK(typephp_on_destroy), NULL);

    (void)webkit_web_context_get_default();

    w->webview = WEBKIT_WEB_VIEW(webkit_web_view_new());
    WebKitSettings *settings = webkit_web_view_get_settings(w->webview);
    if (debug) {
        webkit_settings_set_enable_developer_extras(settings, TRUE);
    }
    WebKitUserContentManager *ucm = webkit_web_view_get_user_content_manager(w->webview);
    webkit_user_content_manager_add_script(
        ucm, webkit_user_script_new(TYPEPHP_WEBVIEW_BRIDGE_JS,
                                    WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                                    WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
                                    NULL, NULL));
    gtk_container_add(GTK_CONTAINER(w->window), GTK_WIDGET(w->webview));
    return w;
}

void webview_set_title(webview_t *w, const char *title) {
    if (w != NULL) {
        gtk_window_set_title(GTK_WINDOW(w->window), title);
    }
}

void webview_set_size(webview_t *w, int width, int height, int resizable) {
    if (w != NULL) {
        gtk_window_set_default_size(GTK_WINDOW(w->window), width, height);
        gtk_window_set_resizable(GTK_WINDOW(w->window), resizable ? TRUE : FALSE);
    }
}

void webview_set_html(webview_t *w, const char *html) {
    if (w != NULL) {
        webkit_web_view_load_html(w->webview, html, NULL);
    }
}

void webview_bind(webview_t *w, const char *name,
                  webview_handler_t handler, void *userdata) {
    if (w == NULL || name == NULL) {
        return;
    }
    free(w->bind_name);
    w->bind_name = strdup(name);
    w->handler = handler;
    w->userdata = userdata;

    WebKitUserContentManager *ucm = webkit_web_view_get_user_content_manager(w->webview);
    webkit_user_content_manager_register_script_message_handler(ucm, name);
    gchar *signal = g_strdup_printf("script-message-received::%s", name);
    g_signal_connect(ucm, signal, G_CALLBACK(typephp_webview_on_message), w);
    g_free(signal);
}

static void typephp_eval_finish(GObject *source, GAsyncResult *result, gpointer data) {
    (void)data;
    GError *err = NULL;
    webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(source), result, &err);
    if (err != NULL) {
        g_printerr("WEBVIEW_EVAL_ERROR=%s\n", err->message);
        g_error_free(err);
    }
}

void webview_eval(webview_t *w, const char *js) {
    if (w != NULL) {
        GAsyncReadyCallback cb = getenv("TYPEPHP_WEBVIEW_DEBUG") != NULL
            ? typephp_eval_finish : NULL;
        webkit_web_view_evaluate_javascript(w->webview, js, -1, NULL, NULL, NULL, cb, NULL);
    }
}

static gboolean typephp_idle_quit(gpointer data) {
    (void)data;
    gtk_main_quit();
    return FALSE;
}

void webview_run(webview_t *w) {
    if (w == NULL) {
        return;
    }
    gtk_widget_show_all(w->window);
    typephp_main_active = 1;
    gtk_main();
    typephp_main_active = 0;
}

void webview_quit(webview_t *w) {
    (void)w;
    g_idle_add(typephp_idle_quit, NULL);
}

void webview_destroy(webview_t *w) {
    if (w != NULL) {
        gtk_widget_destroy(w->window);
        free(w->bind_name);
        free(w);
    }
}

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
