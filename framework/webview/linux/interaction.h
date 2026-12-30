#pragma once
#include <gdk/gdkx.h>
#include <fstream>

std::string webview_startup_url() {
    std::ifstream args("/proc/self/cmdline", std::ios::binary);
    std::string executable, url;
    std::getline(args, executable, '\0');
    std::getline(args, url, '\0');
    return url;
}

int webview_app_menu(webview_t *w, const char *title, const char *json) {
    if (!w) return 0;
    if (w->app_menu) {
        gtk_widget_destroy(w->app_menu);
        w->app_menu = nullptr;
    }
    auto items = webview_parse_tray_menu(json);
    if (items.empty()) return 1;
    auto *bar = gtk_menu_bar_new();
    auto *group = gtk_menu_item_new_with_label(title);
    auto *popup = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(group), popup);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), group);
    for (const auto &item : items) {
        auto *entry = gtk_menu_item_new_with_label(item.label.c_str());
        g_object_set_data_full(G_OBJECT(entry), "action-id", g_strdup(item.id.c_str()), g_free);
        g_signal_connect(entry, "activate", G_CALLBACK(+[](GtkMenuItem *sender, gpointer data) {
            auto *id = static_cast<const char *>(g_object_get_data(G_OBJECT(sender), "action-id"));
            webview_emit_menu(static_cast<webview_t *>(data), id);
        }), w);
        gtk_menu_shell_append(GTK_MENU_SHELL(popup), entry);
    }
    gtk_box_pack_start(GTK_BOX(w->layout), bar, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(w->layout), bar, 0);
    gtk_widget_show_all(bar);
    w->app_menu = bar;
    return 1;
}

static GdkAtom file_target() { return gdk_atom_intern_static_string("text/uri-list"); }

static gboolean file_drag_motion(GtkWidget *, GdkDragContext *drag, gint, gint, guint time, gpointer) {
    if (!g_list_find(gdk_drag_context_list_targets(drag), file_target())) return FALSE;
    gdk_drag_status(drag, GDK_ACTION_COPY, time);
    return TRUE;
}

static gboolean file_drag_drop(GtkWidget *widget, GdkDragContext *drag, gint, gint, guint time, gpointer) {
    if (!g_list_find(gdk_drag_context_list_targets(drag), file_target())) return FALSE;
    gtk_drag_get_data(widget, drag, file_target(), time);
    return TRUE;
}

static std::vector<std::string> local_paths(const char *const *uris) {
    std::vector<std::string> paths;
    for (size_t i = 0; uris && uris[i] && paths.size() < 32; ++i) {
        gchar *host = nullptr;
        gchar *path = g_filename_from_uri(uris[i], &host, nullptr);
        if (path && (!host || !*host || g_ascii_strcasecmp(host, "localhost") == 0) &&
            g_utf8_validate(path, -1, nullptr)) paths.emplace_back(path);
        g_free(host);
        g_free(path);
    }
    return paths;
}

static void file_drag_received(GtkWidget *widget, GdkDragContext *drag, gint, gint,
                               GtkSelectionData *selection, guint, guint time, gpointer data) {
    if (gtk_selection_data_get_target(selection) != file_target()) return;
    g_signal_stop_emission_by_name(widget, "drag-data-received");
    auto **uris = gtk_selection_data_get_uris(selection);
    auto paths = local_paths(uris);
    g_strfreev(uris);
    gtk_drag_finish(drag, !paths.empty(), FALSE, time);
    webview_emit_paths(static_cast<webview_t *>(data), paths);
}

int webview_file_drop(webview_t *w, int enabled) {
    if (!w) return 0;
    g_signal_handlers_disconnect_by_data(w->webview, w);
    if (enabled) {
        g_signal_connect(w->webview, "drag-motion", G_CALLBACK(file_drag_motion), w);
        g_signal_connect(w->webview, "drag-drop", G_CALLBACK(file_drag_drop), w);
        g_signal_connect(w->webview, "drag-data-received", G_CALLBACK(file_drag_received), w);
    }
    return 1;
}

static GdkFilterReturn shortcut_filter(GdkXEvent *raw, GdkEvent *, gpointer data) {
    auto *w = static_cast<webview_t *>(data);
    auto *event = static_cast<XEvent *>(raw);
    if (event->type != KeyPress || event->xkey.keycode != w->hotkey ||
        (event->xkey.state & ~(LockMask | Mod2Mask)) != (ControlMask | Mod1Mask)) return GDK_FILTER_CONTINUE;
    webview_emit(w, "global_shortcut", "{}");
    return GDK_FILTER_REMOVE;
}

int webview_shortcut(webview_t *w, char key) {
    if (!w || (key && (key < 'A' || key > 'Z'))) return 0;
    auto *display = gtk_widget_get_display(w->window);
    if (!GDK_IS_X11_DISPLAY(display)) return key == 0;
    auto *x = GDK_DISPLAY_XDISPLAY(display);
    Window root = DefaultRootWindow(x);
    const unsigned locks[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
    if (w->hotkey) {
        gdk_window_remove_filter(nullptr, shortcut_filter, w);
        for (auto lock : locks) XUngrabKey(x, w->hotkey, ControlMask | Mod1Mask | lock, root);
        w->hotkey = 0;
        XFlush(x);
    }
    if (!key) return 1;
    auto code = XKeysymToKeycode(x, key);
    if (!code) return 0;
    gdk_x11_display_error_trap_push(display);
    for (auto lock : locks)
        XGrabKey(x, code, ControlMask | Mod1Mask | lock, root, False, GrabModeAsync, GrabModeAsync);
    if (gdk_x11_display_error_trap_pop(display)) {
        for (auto lock : locks) XUngrabKey(x, code, ControlMask | Mod1Mask | lock, root);
        XFlush(x);
        return 0;
    }
    w->hotkey = code;
    gdk_window_add_filter(nullptr, shortcut_filter, w);
    return 1;
}

void webview_monitors(webview_t *w, webview_monitor_cb cb, void *data) {
    if (!w || !cb) return;
    auto *display = gtk_widget_get_display(w->window);
    auto *native = gtk_widget_get_window(w->window);
    auto *current = native ? gdk_display_get_monitor_at_window(display, native) : nullptr;
    for (int i = 0; i < gdk_display_get_n_monitors(display); ++i) {
        auto *monitor = gdk_display_get_monitor(display, i);
        GdkRectangle area;
        gdk_monitor_get_workarea(monitor, &area);
        webview_monitor_t info{area.x, area.y, area.width, area.height,
                               gdk_monitor_is_primary(monitor), monitor == current};
        cb(&info, data);
    }
}

int webview_monitor_center(webview_t *w, int index) {
    if (!w || index < 0) return 0;
    auto *display = gtk_widget_get_display(w->window);
    if (!GDK_IS_X11_DISPLAY(display) || index >= gdk_display_get_n_monitors(display)) return 0;
    GdkRectangle area;
    gdk_monitor_get_workarea(gdk_display_get_monitor(display, index), &area);
    int width, height;
    gtk_window_get_size(GTK_WINDOW(w->window), &width, &height);
    webview_set_position(w, area.x + MAX(0, (area.width - width) / 2),
                            area.y + MAX(0, (area.height - height) / 2));
    return 1;
}
