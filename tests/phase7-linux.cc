// Compile this test with webview_common.cc. The GTK backend is included here
// to exercise its event handlers without sending keystrokes to other applications.
#include "../framework/webview/linux/webview_linux.cc"
#include <cassert>

static bool passed;
static GtkWidget *first_child(GtkWidget *parent) {
    auto *items = gtk_container_get_children(GTK_CONTAINER(parent));
    assert(items);
    auto *child = GTK_WIDGET(items->data);
    g_list_free(items);
    return child;
}

static void ready(const char *message, void *data) {
    auto *w = static_cast<webview_t *>(data);
    if (!strcmp(message, "done")) {
        passed = true;
        webview_quit(w);
        return;
    }
    assert(!strcmp(message, "ready"));
    const char *menu = R"([{"id":"send","label":"测试 } \" \\"}])";
    assert(webview_app_menu(w, "Test", menu));
    auto *group = first_child(w->app_menu);
    auto *entry = first_child(gtk_menu_item_get_submenu(GTK_MENU_ITEM(group)));
    assert(!strcmp(gtk_menu_item_get_label(GTK_MENU_ITEM(entry)), "测试 } \" \\"));
    gtk_menu_item_activate(GTK_MENU_ITEM(entry));
    assert(webview_app_menu(w, "", "[]") && !w->app_menu);

    const char *files[] = {"https://example.org/foo", "file://remote/path", "file:///tmp/a%20%22b",
                           "file:///tmp/%E4%B8%AD", nullptr};
    auto paths = local_paths(files);
    assert(paths.size() == 2 && paths[1] == "/tmp/中");
    assert(webview_file_drop(w, 1) && webview_file_drop(w, 1));
    webview_emit_paths(w, paths);
    assert(webview_file_drop(w, 0));

    assert(!webview_monitor_center(w, -1));
    assert(webview_monitor_center(w, 0));
    assert(webview_shortcut(w, 'L'));
    XEvent event{};
    event.type = KeyPress;
    event.xkey.keycode = w->hotkey;
    assert(shortcut_filter(&event, nullptr, w) == GDK_FILTER_CONTINUE);
    event.xkey.state = ControlMask | Mod1Mask | LockMask;
    assert(shortcut_filter(&event, nullptr, w) == GDK_FILTER_REMOVE);
    assert(webview_shortcut(w, 0) && !w->hotkey);
}

int main() {
    char runtime[] = "/tmp/typephp-gui-XXXXXX";
    assert(mkdtemp(runtime));
    const char *previous = getenv("XDG_RUNTIME_DIR");
    const bool had_runtime = previous != nullptr;
    const std::string original = previous ? previous : "";
    assert(setenv("XDG_RUNTIME_DIR", runtime, 1) == 0);
    assert(webview_single_instance_acquire("test-cloexec"));
    for (int fd : {g_single.lock_fd, g_single.listen_fd}) {
        const int flags = fcntl(fd, F_GETFD);
        assert(flags != -1 && (flags & FD_CLOEXEC));
    }
    webview_single_instance_release();
    if (had_runtime) setenv("XDG_RUNTIME_DIR", original.c_str(), 1);
    else unsetenv("XDG_RUNTIME_DIR");
    assert(unlink((std::string(runtime) + "/typephp-test-cloexec.lock").c_str()) == 0);
    assert(rmdir(runtime) == 0);

    webview_prepare_links("test-app");
    assert(!webview_queue_link("other://open"));
    assert(!webview_queue_link("test-app://open\n"));
    assert(!webview_queue_link("test-app://" + std::string(2048, 'x')));
    assert(webview_queue_link("test-app://open"));
    auto *w = webview_create(0, nullptr);
    assert(w);
    auto *url = webview_take_link(w);
    assert(url && !strcmp(url, "test-app://open"));
    free(url);
    assert(!webview_take_link(w));
    webview_bind(w, "verify", ready, w);
    webview_set_html(w, R"(<html><head><meta charset="utf-8"></head><body><script>
        const received = new Set();
        window.addEventListener('webview:event', ({detail: {event, payload}}) => {
            if (event === 'menu_item' && payload.id === 'send') received.add(event);
            if (event === 'file_drop' && payload.paths.join('|') === '/tmp/a "b|/tmp/中') received.add(event);
            if (event === 'global_shortcut') received.add(event);
            if (received.size === 3) window.webkit.messageHandlers.verify.postMessage('done');
        });
        window.webkit.messageHandlers.verify.postMessage('ready');
    </script></body></html>)");
    webview_run(w);
    webview_destroy(w);
    assert(passed);
    puts("NATIVE_INTERACTION_SELFTEST=PASS");
}
