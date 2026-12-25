/*
 * Linux/WebKitGTK 4.1 (GTK3) backend for TypePHP GUI applications.
 *
 * Uses the system WebKitGTK rather than bundling CEF/Chromium. Implements the
 * C API declared in cpp/webview.h so cpp/webview_bridge.cc builds unchanged.
 *
 * Build with project.linux.yml:
 *   tpc project.linux.yml --job 1
 */
#include "../webview.h"

#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

struct webview {
    GtkWidget *window;
    WebKitWebView *webview;
    char *bind_name;
    webview_handler_t handler;
    void *userdata;
    webview_event_cb event_cb;
    void *event_userdata;
    webview_dialog_cb dialog_cb;
    void *dialog_userdata;
    webview_asset_provider_t asset_provider;
    void *asset_userdata;
    int scheme_registered;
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

static gboolean typephp_on_delete_event(GtkWidget *widget, GdkEvent *event,
                                        gpointer data) {
    (void)widget;
    (void)event;
    webview_t *w = (webview_t *)data;
    if (w != NULL && w->event_cb != NULL) {
        if (!w->event_cb(w, WEBVIEW_EVENT_CLOSE_REQUEST, "{}", w->event_userdata)) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean typephp_on_configure_event(GtkWidget *widget,
                                           GdkEventConfigure *event,
                                           gpointer data) {
    webview_t *w = (webview_t *)data;
    if (w != NULL && w->event_cb != NULL) {
        char detail[128];
        snprintf(detail, sizeof(detail), "{\"width\":%d,\"height\":%d}",
                 event->width, event->height);
        w->event_cb(w, WEBVIEW_EVENT_RESIZE, detail, w->event_userdata);
    }
    (void)widget;
    return FALSE;
}

static gboolean typephp_on_focus_in(GtkWidget *widget, GdkEventFocus *event,
                                    gpointer data) {
    (void)widget;
    (void)event;
    webview_t *w = (webview_t *)data;
    if (w != NULL && w->event_cb != NULL) {
        w->event_cb(w, WEBVIEW_EVENT_FOCUS, "{}", w->event_userdata);
    }
    return FALSE;
}

static gboolean typephp_on_focus_out(GtkWidget *widget, GdkEventFocus *event,
                                     gpointer data) {
    (void)widget;
    (void)event;
    webview_t *w = (webview_t *)data;
    if (w != NULL && w->event_cb != NULL) {
        w->event_cb(w, WEBVIEW_EVENT_BLUR, "{}", w->event_userdata);
    }
    return FALSE;
}

static void typephp_on_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    if (typephp_main_active) {
        gtk_main_quit();
    }
}

static void typephp_uri_scheme_cb(WebKitURISchemeRequest *request, gpointer data) {
    webview_t *w = (webview_t *)data;
    const gchar *uri = webkit_uri_scheme_request_get_uri(request);
    const char *prefix = "typephp://asset/";
    if (w == NULL || w->asset_provider == NULL || uri == NULL
        || strncmp(uri, prefix, strlen(prefix)) != 0) {
        WebKitURISchemeResponse *resp = webkit_uri_scheme_response_new(NULL, 0);
        webkit_uri_scheme_response_set_status(resp, 404, "Not Found");
        webkit_uri_scheme_request_finish_with_response(request, resp);
        g_object_unref(resp);
        return;
    }
    std::string path(uri + strlen(prefix));
    /* Strip query/fragment and decode the common %20 escape. */
    size_t cut = path.find_first_of("?#");
    if (cut != std::string::npos) path.resize(cut);
    for (size_t i = 0; i + 2 < path.size(); ++i) {
        if (path[i] == '%' && path[i + 1] == '2' && path[i + 2] == '0') {
            path.replace(i, 3, " ");
        }
    }
    unsigned char *bytes = NULL;
    size_t len = 0;
    char *mime = NULL;
    if (!w->asset_provider(path.c_str(), &bytes, &len, &mime, w->asset_userdata)
        || bytes == NULL) {
        WebKitURISchemeResponse *resp = webkit_uri_scheme_response_new(NULL, 0);
        webkit_uri_scheme_response_set_status(resp, 404, "Not Found");
        webkit_uri_scheme_request_finish_with_response(request, resp);
        g_object_unref(resp);
        return;
    }
    unsigned char *owned = static_cast<unsigned char *>(g_malloc(len > 0 ? len : 1));
    if (len > 0) memcpy(owned, bytes, len);
    free(bytes);
    GInputStream *stream = g_memory_input_stream_new_from_data(owned, (gssize)len, g_free);
    WebKitURISchemeResponse *resp = webkit_uri_scheme_response_new(stream, (gssize)len);
    webkit_uri_scheme_response_set_status(resp, 200, "OK");
    webkit_uri_scheme_response_set_content_type(resp, mime != NULL ? mime : "application/octet-stream");
    webkit_uri_scheme_request_finish_with_response(request, resp);
    g_object_unref(resp);
    g_object_unref(stream);
    free(mime);
}

static void typephp_register_scheme(webview_t *w) {
    if (w == NULL || w->scheme_registered) return;
    WebKitWebContext *context = webkit_web_context_get_default();
    webkit_web_context_register_uri_scheme(context, "typephp", typephp_uri_scheme_cb, w, NULL);
    w->scheme_registered = 1;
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
    g_signal_connect(G_OBJECT(w->window), "delete-event", G_CALLBACK(typephp_on_delete_event), w);
    g_signal_connect(G_OBJECT(w->window), "configure-event", G_CALLBACK(typephp_on_configure_event), w);
    g_signal_connect(G_OBJECT(w->window), "focus-in-event", G_CALLBACK(typephp_on_focus_in), w);
    g_signal_connect(G_OBJECT(w->window), "focus-out-event", G_CALLBACK(typephp_on_focus_out), w);

    typephp_register_scheme(w);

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
    if (w == NULL || html == NULL) return;
    char *injected = typephp_webview_inject_csp(html, typephp_webview_get_csp());
    webkit_web_view_load_html(w->webview, injected, NULL);
    free(injected);
}

void webview_navigate(webview_t *w, const char *url) {
    if (w != NULL && url != NULL) {
        webkit_web_view_load_uri(w->webview, url);
    }
}

void webview_set_csp(webview_t *w, const char *csp) {
    (void)w;
    (void)csp;
    /* CSP is read from the shared bridge state by webview_set_html(). */
}

void webview_set_asset_provider(webview_t *w, webview_asset_provider_t provider,
                                void *userdata) {
    if (w == NULL) return;
    w->asset_provider = provider;
    w->asset_userdata = userdata;
    typephp_register_scheme(w);
}

void webview_on_event(webview_t *w, webview_event_cb cb, void *userdata) {
    if (w == NULL) return;
    w->event_cb = cb;
    w->event_userdata = userdata;
}

void webview_close(webview_t *w, int force) {
    if (w == NULL) return;
    if (force) {
        gtk_widget_destroy(w->window);
    } else {
        gtk_window_close(GTK_WINDOW(w->window));
    }
}

void webview_set_position(webview_t *w, int x, int y) {
    if (w != NULL) gtk_window_move(GTK_WINDOW(w->window), x, y);
}

void webview_center(webview_t *w) {
    if (w != NULL) {
        gtk_window_set_position(GTK_WINDOW(w->window), GTK_WIN_POS_CENTER);
    }
}

void webview_maximize(webview_t *w) {
    if (w != NULL) gtk_window_maximize(GTK_WINDOW(w->window));
}

void webview_minimize(webview_t *w) {
    if (w != NULL) gtk_window_iconify(GTK_WINDOW(w->window));
}

void webview_fullscreen(webview_t *w, int on) {
    if (w != NULL) {
        if (on) gtk_window_fullscreen(GTK_WINDOW(w->window));
        else gtk_window_unfullscreen(GTK_WINDOW(w->window));
    }
}

void webview_focus(webview_t *w) {
    if (w != NULL) gtk_window_present(GTK_WINDOW(w->window));
}

static std::string typephp_json_escape(const char *text) {
    std::string out;
    if (text == NULL) return out;
    for (const char *p = text; *p != '\0'; ++p) {
        if (*p == '\\' || *p == '"') out += '\\';
        if ((unsigned char)*p < 0x20) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)*p);
            out += buf;
        } else {
            out += *p;
        }
    }
    return out;
}

static void typephp_add_filters(GtkFileChooser *chooser, const char *filters_json) {
    if (filters_json == NULL || filters_json[0] == '\0') return;
    /* Parse [["Name","*.ext;*.ext2"], ...] without requiring a JSON library. */
    const char *p = strchr(filters_json, '[');
    if (p == NULL) return;
    p++;
    while ((p = strchr(p, '[')) != NULL) {
        p++;
        const char *nameStart = strchr(p, '"');
        if (nameStart == NULL) return;
        const char *nameEnd = strchr(nameStart + 1, '"');
        if (nameEnd == NULL) return;
        const char *patStart = strchr(nameEnd + 1, '"');
        if (patStart == NULL) return;
        const char *patEnd = strchr(patStart + 1, '"');
        if (patEnd == NULL) return;
        std::string name(nameStart + 1, nameEnd - nameStart - 1);
        std::string patterns(patStart + 1, patEnd - patStart - 1);
        GtkFileFilter *filter = gtk_file_filter_new();
        gtk_file_filter_set_name(filter, name.c_str());
        size_t start = 0;
        while (start <= patterns.size()) {
            size_t sep = patterns.find(';', start);
            std::string pat = patterns.substr(start,
                sep == std::string::npos ? std::string::npos : sep - start);
            if (!pat.empty()) {
                gtk_file_filter_add_pattern(filter, pat.c_str());
            }
            if (sep == std::string::npos) break;
            start = sep + 1;
        }
        gtk_file_chooser_add_filter(chooser, filter);
        p = patEnd + 1;
        if (strchr(p, ']') == NULL) break;
        p = strchr(p, ']') + 1;
    }
}

static void typephp_finish_file_dialog(webview_t *w, const char *title,
                                       GtkFileChooserAction action,
                                       const char *default_path,
                                       const char *filters_json, int multiple,
                                       webview_dialog_cb cb, void *userdata) {
    if (w == NULL) return;
    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        title != NULL ? title : "Select file", GTK_WINDOW(w->window), action,
        "_Cancel", GTK_RESPONSE_CANCEL,
        action == GTK_FILE_CHOOSER_ACTION_SAVE ? "_Save" : "_Open",
        GTK_RESPONSE_ACCEPT, NULL);
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
    if (default_path != NULL && default_path[0] != '\0') {
        if (action == GTK_FILE_CHOOSER_ACTION_SAVE) {
            gtk_file_chooser_set_current_name(chooser, default_path);
        } else {
            gtk_file_chooser_set_current_folder(chooser, default_path);
        }
    }
    gtk_file_chooser_set_select_multiple(chooser, multiple ? TRUE : FALSE);
    typephp_add_filters(chooser, filters_json);
    gint response = gtk_dialog_run(GTK_DIALOG(dialog));
    std::string json = "{\"canceled\":true,\"paths\":[]}";
    if (response == GTK_RESPONSE_ACCEPT) {
        std::string paths;
        std::string first;
        if (multiple) {
            GSList *list = gtk_file_chooser_get_filenames(chooser);
            for (GSList *item = list; item != NULL; item = item->next) {
                const char *itemPath = (const char *)item->data;
                if (first.empty() && itemPath != NULL) first = itemPath;
                if (!paths.empty()) paths += ',';
                paths += '"' + typephp_json_escape(itemPath) + '"';
                g_free(item->data);
            }
            g_slist_free(list);
        } else {
            gchar *file = gtk_file_chooser_get_filename(chooser);
            if (file != NULL) {
                first = file;
                paths = '"' + typephp_json_escape(file) + '"';
                g_free(file);
            }
        }
        json = "{\"canceled\":false,\"paths\":[" + paths + "]";
        if (!multiple) {
            json += ",\"path\":";
            json += first.empty() ? "null" : '"' + typephp_json_escape(first.c_str()) + '"';
        }
        json += '}';
    }
    gtk_widget_destroy(dialog);
    if (cb != NULL) cb(w, json.c_str(), userdata);
    else webview_emit(w, "dialog_result", json.c_str());
}

void webview_dialog_open(webview_t *w, const char *title, const char *default_dir,
                         const char *filters_json, int multiple,
                         webview_dialog_cb cb, void *userdata) {
    typephp_finish_file_dialog(w, title, GTK_FILE_CHOOSER_ACTION_OPEN,
                               default_dir, filters_json, multiple, cb, userdata);
}

void webview_dialog_save(webview_t *w, const char *title, const char *default_path,
                         const char *filters_json,
                         webview_dialog_cb cb, void *userdata) {
    typephp_finish_file_dialog(w, title, GTK_FILE_CHOOSER_ACTION_SAVE,
                               default_path, filters_json, 0, cb, userdata);
}

static void typephp_message_dialog(webview_t *w, const char *title,
                                   const char *message, int kind, int confirm,
                                   webview_dialog_cb cb, void *userdata) {
    if (w == NULL) return;
    GtkMessageType type = GTK_MESSAGE_INFO;
    if (kind == 1) type = GTK_MESSAGE_WARNING;
    else if (kind == 2) type = GTK_MESSAGE_ERROR;
    else if (kind == 3) type = GTK_MESSAGE_QUESTION;
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(w->window), GTK_DIALOG_MODAL, type,
        confirm ? GTK_BUTTONS_OK_CANCEL : GTK_BUTTONS_OK,
        "%s", message != NULL ? message : "");
    gtk_window_set_title(GTK_WINDOW(dialog), title != NULL ? title : "TypePHP FlyEnv");
    gint response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    bool ok = confirm ? (response == GTK_RESPONSE_OK || response == GTK_RESPONSE_YES) : true;
    std::string json = confirm
        ? (std::string("{\"canceled\":") + (ok ? "false" : "true")
            + ",\"confirmed\":" + (ok ? "true" : "false") + "}")
        : std::string("{\"canceled\":false,\"confirmed\":true}");
    if (cb != NULL) cb(w, json.c_str(), userdata);
    else webview_emit(w, "dialog_result", json.c_str());
}

void webview_dialog_message(webview_t *w, const char *title, const char *message, int kind) {
    typephp_message_dialog(w, title, message, kind, 0, NULL, NULL);
}

void webview_dialog_confirm(webview_t *w, const char *title, const char *message,
                            webview_dialog_cb cb, void *userdata) {
    typephp_message_dialog(w, title, message, 3, 1, cb, userdata);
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

struct TypePHPIdleEval {
    WebKitWebView *view;
    char *js;
    int debug;
};

static gboolean typephp_eval_idle(gpointer data) {
    TypePHPIdleEval *task = static_cast<TypePHPIdleEval *>(data);
    webkit_web_view_evaluate_javascript(
        task->view, task->js, -1, NULL, NULL, NULL,
        task->debug ? typephp_eval_finish : NULL, NULL);
    free(task->js);
    g_object_unref(task->view);
    free(task);
    return FALSE;
}

void webview_eval(webview_t *w, const char *js) {
    if (w == NULL || js == NULL) return;
    TypePHPIdleEval *task = static_cast<TypePHPIdleEval *>(calloc(1, sizeof(TypePHPIdleEval)));
    if (task == NULL) return;
    task->view = WEBKIT_WEB_VIEW(g_object_ref(w->webview));
    task->js = strdup(js);
    task->debug = getenv("TYPEPHP_WEBVIEW_DEBUG") != NULL ? 1 : 0;
    g_idle_add(typephp_eval_idle, task);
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
