/*
 * Linux/WebKitGTK 4.1 (GTK3) backend for TypePHP GUI applications.
 *
 * Uses the system WebKitGTK rather than bundling CEF/Chromium. Implements the
 * C API declared in framework/webview/webview.h.
 *
 * Build with project.linux.yml:
 *   tpc project.linux.yml --job 1
 */
#include "../webview.h"

#include <gtk/gtk.h>
#include <gtk/deprecated/gtkstatusicon.h>
#include <webkit2/webkit2.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <new>
#include <vector>

struct webview {
    GtkWidget *window;
    GtkWidget *layout;
    GtkWidget *app_menu;
    unsigned hotkey;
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
    GtkStatusIcon *tray_icon;
    GtkWidget *tray_menu;
    webview_tray_cb tray_cb;
    void *tray_userdata;
    char *csp;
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

static GtkWidget *typephp_loop_window = NULL;

/* Single-instance coordination: an flock in a user-private runtime directory
 * elects the owner, and a Unix socket delivers activation requests to its
 * GTK main loop so a hidden/minimized window can be presented again. */
struct SingleInstanceState {
    int lock_fd = -1;
    int listen_fd = -1;
    guint watch_id = 0;
    std::string socket_path;
};
static SingleInstanceState g_single;
static webview_t *g_single_webview = NULL;

static std::string typephp_single_runtime_dir() {
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (xdg != NULL && xdg[0] != '\0' && access(xdg, W_OK | X_OK) == 0) {
        return std::string(xdg);
    }
    const char *home = getenv("HOME");
    if (home != NULL && home[0] != '\0') {
        std::string dir = std::string(home) + "/.typephp";
        if (mkdir(dir.c_str(), 0700) == 0 || errno == EEXIST) {
            return dir;
        }
    }
    return "/tmp";
}

static void typephp_single_present() {
    webview_t *w = g_single_webview;
    if (w == NULL || w->window == NULL) return;
    gtk_window_deiconify(GTK_WINDOW(w->window));
    gtk_widget_show(w->window);
    gtk_window_present(GTK_WINDOW(w->window));
}

static gboolean typephp_single_accept(GIOChannel *source, GIOCondition cond,
                                      gpointer data) {
    (void)source;
    (void)cond;
    (void)data;
    int client = accept4(g_single.listen_fd, NULL, NULL, SOCK_CLOEXEC);
    if (client >= 0) close(client);
    typephp_single_present();
    return TRUE;
}

int webview_single_instance_acquire(const char *id) {
    std::string safe = webview_single_id_sanitize(id);
    std::string base = typephp_single_runtime_dir() + "/" + webview_app.instance_prefix + "-" + safe;
    std::string lock_path = base + ".lock";
    // A background command may outlive the application and keep flock held.
    int fd = open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return 1; /* fail open if the runtime directory is unusable */
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        std::string sock_path = base + ".sock";
        int client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (client >= 0 && sock_path.size() < sizeof(sockaddr_un::sun_path)) {
            struct sockaddr_un addr;
            memset(&addr, 0, sizeof(addr));
            addr.sun_family = AF_UNIX;
            strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);
            if (connect(client, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
                char ping = 1;
                ssize_t ignored = send(client, &ping, 1, MSG_NOSIGNAL);
                (void)ignored;
            }
        }
        if (client >= 0) close(client);
        return 0;
    }
    g_single.lock_fd = fd;
    std::string sock_path = base + ".sock";
    unlink(sock_path.c_str());
    int listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd >= 0 && sock_path.size() < sizeof(sockaddr_un::sun_path)) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0
            && listen(listen_fd, 8) == 0) {
            GIOChannel *channel = g_io_channel_unix_new(listen_fd);
            g_single.watch_id = g_io_add_watch(channel, G_IO_IN,
                                               typephp_single_accept, NULL);
            g_io_channel_unref(channel);
            g_single.listen_fd = listen_fd;
            g_single.socket_path = sock_path;
        } else {
            close(listen_fd);
        }
    } else if (listen_fd >= 0) {
        close(listen_fd);
    }
    return 1;
}

void webview_single_instance_release() {
    if (g_single.watch_id != 0) {
        g_source_remove(g_single.watch_id);
        g_single.watch_id = 0;
    }
    if (g_single.listen_fd >= 0) {
        close(g_single.listen_fd);
        g_single.listen_fd = -1;
    }
    if (!g_single.socket_path.empty()) {
        unlink(g_single.socket_path.c_str());
        g_single.socket_path.clear();
    }
    if (g_single.lock_fd >= 0) {
        flock(g_single.lock_fd, LOCK_UN);
        close(g_single.lock_fd);
        g_single.lock_fd = -1;
    }
    g_single_webview = NULL;
}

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
    (void)data;
    if (widget == typephp_loop_window) {
        gtk_main_quit();
    }
}

static void typephp_uri_scheme_cb(WebKitURISchemeRequest *request, gpointer data) {
    (void)data;
    WebKitWebView *view = webkit_uri_scheme_request_get_web_view(request);
    webview_t *w = view ? static_cast<webview_t *>(g_object_get_data(G_OBJECT(view), "webview-owner")) : NULL;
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
    webkit_uri_scheme_response_set_content_type(resp, mime != NULL ? mime : webview_mime_for(path.c_str()));
    webkit_uri_scheme_request_finish_with_response(request, resp);
    g_object_unref(resp);
    g_object_unref(stream);
    free(mime);
}

// The shared context outlives a window. Resolve the owner from each request.
static void typephp_register_scheme() {
    WebKitWebContext *context = webkit_web_context_get_default();
    if (!g_object_get_data(G_OBJECT(context), "typephp-scheme")) {
        webkit_web_context_register_uri_scheme(context, "typephp", typephp_uri_scheme_cb, NULL, NULL);
        g_object_set_data(G_OBJECT(context), "typephp-scheme", GINT_TO_POINTER(1));
    }
}

webview_t *webview_create(int debug, void *native_window) {
    if (!gtk_init_check(NULL, NULL)) {
        return NULL;
    }
    webview_t *w = new (std::nothrow) webview_t{};
    if (w == NULL) {
        return NULL;
    }
    w->window = native_window != NULL
        ? GTK_WIDGET(native_window)
        : gtk_window_new(GTK_WINDOW_TOPLEVEL);
    // Keep both objects alive until the worker has stopped, even after WM close.
    g_object_ref(w->window);
    gtk_window_set_default_size(GTK_WINDOW(w->window), 1100, 720);
    g_signal_connect(G_OBJECT(w->window), "destroy", G_CALLBACK(typephp_on_destroy), NULL);
    g_signal_connect(G_OBJECT(w->window), "delete-event", G_CALLBACK(typephp_on_delete_event), w);
    g_signal_connect(G_OBJECT(w->window), "configure-event", G_CALLBACK(typephp_on_configure_event), w);
    g_signal_connect(G_OBJECT(w->window), "focus-in-event", G_CALLBACK(typephp_on_focus_in), w);
    g_signal_connect(G_OBJECT(w->window), "focus-out-event", G_CALLBACK(typephp_on_focus_out), w);

    typephp_register_scheme();
    w->webview = WEBKIT_WEB_VIEW(webkit_web_view_new());
    g_object_ref_sink(w->webview);
    g_object_set_data(G_OBJECT(w->webview), "webview-owner", w);
    WebKitSettings *settings = webkit_web_view_get_settings(w->webview);
    if (debug) {
        webkit_settings_set_enable_developer_extras(settings, TRUE);
    }
    w->layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(w->window), w->layout);
    gtk_box_pack_end(GTK_BOX(w->layout), GTK_WIDGET(w->webview), TRUE, TRUE, 0);
    if (!g_single_webview) g_single_webview = w;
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
    char *injected = webview_inject_csp(html, w->csp);
    webkit_web_view_load_html(w->webview, injected, NULL);
    free(injected);
}

void webview_set_init_script(webview_t *w, const char *js) {
    if (w == NULL || js == NULL || js[0] == '\0') return;
    if (w->webview != NULL) {
        WebKitUserContentManager *ucm =
            webkit_web_view_get_user_content_manager(w->webview);
        WebKitUserScript *script = webkit_user_script_new(js,
            WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
            NULL, NULL);
        webkit_user_content_manager_add_script(ucm, script);
        webkit_user_script_unref(script);
    }
}

void webview_navigate(webview_t *w, const char *url) {
    if (w != NULL && url != NULL) {
        webkit_web_view_load_uri(w->webview, url);
    }
}

void webview_set_csp(webview_t *w, const char *csp) {
    if (w == NULL) return;
    free(w->csp);
    w->csp = (csp != NULL && csp[0] != '\0') ? strdup(csp) : NULL;
}

void webview_set_asset_provider(webview_t *w, webview_asset_provider_t provider,
                                void *userdata) {
    if (w == NULL) return;
    w->asset_provider = provider;
    w->asset_userdata = userdata;
}

void webview_on_event(webview_t *w, webview_event_cb cb, void *userdata) {
    if (w == NULL) return;
    w->event_cb = cb;
    w->event_userdata = userdata;
}

int webview_post_dispatch(webview_t *w) {
    if (!w) return 0;
    return g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, [](gpointer view) -> gboolean {
        auto *target = static_cast<webview_t *>(g_object_get_data(G_OBJECT(view), "webview-owner"));
        if (target && target->event_cb) {
            target->event_cb(target, WEBVIEW_EVENT_DISPATCH, "{}", target->event_userdata);
        }
        return G_SOURCE_REMOVE;
    }, g_object_ref(w->webview), g_object_unref) != 0;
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
    if (w != NULL) {
        gtk_widget_show_all(w->window);
        gtk_window_present(GTK_WINDOW(w->window));
    }
}

void webview_hide(webview_t *w) {
    if (w != NULL) gtk_widget_hide(GTK_WIDGET(w->window));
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

void webview_dialog_select_dir(webview_t *w, const char *title,
                               const char *default_dir,
                               webview_dialog_cb cb, void *userdata) {
    typephp_finish_file_dialog(w, title, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
                               default_dir, NULL, 0, cb, userdata);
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
    gtk_window_set_title(GTK_WINDOW(dialog), title != NULL ? title : webview_app.name.c_str());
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

static void typephp_fire_tray_event(webview_t *w, const std::string &event_json) {
    if (w == NULL) return;
    if (w->tray_cb != NULL) w->tray_cb(w, event_json.c_str(), w->tray_userdata);
    else webview_emit(w, "tray_event", event_json.c_str());
}

struct TypePHPTrayMenuItem {
    webview_t *w;
    std::string id;
};

static void typephp_tray_menu_activate(GtkMenuItem *item, gpointer data) {
    (void)item;
    TypePHPTrayMenuItem *ref = static_cast<TypePHPTrayMenuItem *>(data);
    if (ref == NULL) return;
    std::string json = "{\"event\":\"menu\",\"id\":\""
        + typephp_json_escape(ref->id.c_str()) + "\"}";
    typephp_fire_tray_event(ref->w, json);
    delete ref;
}

static gboolean typephp_tray_button_press(GtkStatusIcon *icon,
                                          GdkEventButton *event, gpointer data) {
    (void)icon;
    webview_t *w = static_cast<webview_t *>(data);
    if (w == NULL || event == NULL) return FALSE;
    if (event->button == 3) {
        if (w->tray_menu != NULL) {
            gtk_menu_popup_at_pointer(GTK_MENU(w->tray_menu), (GdkEvent *)event);
        } else {
            typephp_fire_tray_event(w, "{\"event\":\"right_click\"}");
        }
        return TRUE;
    }
    if (event->button == 1) {
        typephp_fire_tray_event(w, event->type == GDK_2BUTTON_PRESS
            ? "{\"event\":\"double_click\"}" : "{\"event\":\"click\"}");
        return TRUE;
    }
    return FALSE;
}

static GtkStatusIcon *typephp_tray_ensure(webview_t *w) {
    if (w == NULL) return NULL;
    if (w->tray_icon == NULL) {
        w->tray_icon = gtk_status_icon_new();
        if (w->tray_icon != NULL) {
            g_signal_connect(G_OBJECT(w->tray_icon), "button-press-event",
                             G_CALLBACK(typephp_tray_button_press), w);
        }
    }
    return w->tray_icon;
}

void webview_tray_set_icon(webview_t *w, const unsigned char *icon_data, size_t icon_len) {
    GtkStatusIcon *icon = typephp_tray_ensure(w);
    if (icon == NULL || icon_data == NULL || icon_len < 8) return;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
    GError *err = NULL;
    if (gdk_pixbuf_loader_write(loader, icon_data, icon_len, &err) && err == NULL) {
        gdk_pixbuf_loader_close(loader, &err);
        GdkPixbuf *pixbuf = gdk_pixbuf_loader_get_pixbuf(loader);
        if (pixbuf != NULL && err == NULL) {
            gtk_status_icon_set_from_pixbuf(icon, pixbuf);
        }
    }
    if (err != NULL) g_error_free(err);
    g_object_unref(loader);
}

void webview_tray_set_tooltip(webview_t *w, const char *tooltip) {
    GtkStatusIcon *icon = typephp_tray_ensure(w);
    if (icon != NULL) {
        gtk_status_icon_set_tooltip_text(icon, tooltip != NULL ? tooltip : webview_app.name.c_str());
    }
}

void webview_tray_set_menu(webview_t *w, const char *menu_json) {
    if (w == NULL) return;
    if (w->tray_menu != NULL) {
        gtk_widget_destroy(w->tray_menu);
        w->tray_menu = NULL;
    }
    std::vector<webview_menu_item> items = webview_parse_tray_menu(menu_json);
    if (items.empty()) return;
    GtkWidget *menu = gtk_menu_new();
    for (size_t i = 0; i < items.size(); ++i) {
        GtkWidget *entry = gtk_menu_item_new_with_label(items[i].label.c_str());
        TypePHPTrayMenuItem *ref = new TypePHPTrayMenuItem();
        ref->w = w;
        ref->id = items[i].id;
        g_signal_connect(G_OBJECT(entry), "activate",
                         G_CALLBACK(typephp_tray_menu_activate), ref);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), entry);
        gtk_widget_show(entry);
    }
    w->tray_menu = menu;
}

void webview_tray_show(webview_t *w) {
    GtkStatusIcon *icon = typephp_tray_ensure(w);
    if (icon != NULL) gtk_status_icon_set_visible(icon, TRUE);
}

void webview_tray_hide(webview_t *w) {
    if (w != NULL && w->tray_icon != NULL) {
        gtk_status_icon_set_visible(w->tray_icon, FALSE);
    }
}

void webview_on_tray_event(webview_t *w, webview_tray_cb cb, void *userdata) {
    if (w == NULL) return;
    w->tray_cb = cb;
    w->tray_userdata = userdata;
}

int webview_clipboard_read(webview_t *w, char **out_text) {
    (void)w;
    if (out_text == NULL) return 0;
    *out_text = NULL;
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (clipboard == NULL) return 0;
    gchar *text = gtk_clipboard_wait_for_text(clipboard);
    if (text == NULL) return 0;
    *out_text = strdup(text);
    g_free(text);
    return *out_text != NULL ? 1 : 0;
}

void webview_clipboard_write(webview_t *w, const char *text) {
    (void)w;
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (clipboard != NULL) {
        gtk_clipboard_set_text(clipboard, text != NULL ? text : "", -1);
    }
}

void webview_notify(webview_t *w, const char *title, const char *message) {
    (void)w;
    char *argv[6];
    argv[0] = strdup("notify-send");
    argv[1] = strdup("--app-name");
    argv[2] = strdup(webview_app.name.c_str());
    argv[3] = strdup(title != NULL && title[0] != '\0' ? title : webview_app.name.c_str());
    argv[4] = strdup(message != NULL ? message : "");
    argv[5] = NULL;
    GError *err = NULL;
    if (argv[0] != NULL && argv[1] != NULL && argv[2] != NULL
        && argv[3] != NULL && argv[4] != NULL) {
        g_spawn_async(NULL, argv, NULL,
            static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH
                | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
            NULL, NULL, NULL, &err);
        if (err != NULL) g_error_free(err);
    }
    for (int i = 0; i < 5; ++i) free(argv[i]);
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
    auto *value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(source), result, &err);
    if (value) g_object_unref(value);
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
    if (g_object_get_data(G_OBJECT(task->view), "webview-owner")) {
        webkit_web_view_evaluate_javascript(
            task->view, task->js, -1, NULL, NULL, NULL,
            task->debug ? typephp_eval_finish : NULL, NULL);
    }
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
    typephp_loop_window = w->window;
    gtk_main();
    typephp_loop_window = NULL;
}

void webview_quit(webview_t *w) {
    (void)w;
    g_idle_add(typephp_idle_quit, NULL);
}

#include "interaction.h"

void webview_destroy(webview_t *w) {
    if (w != NULL) {
        webview_shortcut(w, 0);
        webview_file_drop(w, 0);
        if (g_single_webview == w) g_single_webview = NULL;
        if (w->tray_menu != NULL) gtk_widget_destroy(w->tray_menu);
        if (w->tray_icon != NULL) {
            gtk_status_icon_set_visible(w->tray_icon, FALSE);
            g_object_unref(w->tray_icon);
        }
        g_signal_handlers_disconnect_by_data(w->window, w);
        g_object_set_data(G_OBJECT(w->webview), "webview-owner", NULL);
        WebKitUserContentManager *ucm = webkit_web_view_get_user_content_manager(w->webview);
        if (ucm) g_signal_handlers_disconnect_by_data(ucm, w);
        gtk_widget_destroy(w->window);
        g_object_unref(w->webview);
        g_object_unref(w->window);
        free(w->bind_name);
        free(w->csp);
        delete w;
    }
}
