// UI-thread host for embedded documents. PHP decides which commands to expose.
#include <phpx.h>
#include "../core/preview.h"
#include "../core/window.h"
#include <map>

namespace {
enum class State { Open, CloseRequested, Closing };

struct Window {
    std::string label;
    webview_t *view;
    // A programmatic close may be posted by the platform before its close
    // callback runs. Stop routing immediately, but dispose only after that callback.
    State state = State::Open;
    DesktopPreview preview;
};

struct Desktop {
    std::string dispatcher;
    // Node addresses are stable while other windows open and close.
    std::map<std::string, Window> windows;
    webview_t *root = nullptr;
};
thread_local Desktop *active = nullptr;

Window *lookup(const char *label) {
    if (!active) return nullptr;
    auto it = active->windows.find(label);
    if (it == active->windows.end() || it->second.state != State::Open) return nullptr;
    return &it->second;
}

void on_message(const char *request, void *context) {
    auto &source = *static_cast<Window *>(context);
    if (source.state != State::Open || !active || !request) return;
    if (source.preview.poll(source.view, request)) return;
    auto result = php::call(php::getFunction(php::String(active->dispatcher.c_str())),
                            {php::String(source.label.c_str()), php::String(request)});
    auto text = result.toString();
    std::string js = "window.typephp._resolve(";
    js.append(text.data(), text.length());
    js += ");";
    if (source.state == State::Open) webview_eval(source.view, js.c_str());
}

void dispose(Window &window) {
    window.state = State::Closing;
    webview_on_event(window.view, nullptr, nullptr);
    webview_destroy(window.view);
}

int on_event(webview_t *view, int type, const char *, void *context) {
    auto &window = *static_cast<Window *>(context);
    if (type == WEBVIEW_EVENT_CLOSE_REQUEST) {
        if (window.state == State::Closing) return 0;
        // Never free a window on the stack of its own native callback.
        if (view == active->root) {
            window.state = State::Closing;
            webview_quit(view);
        } else {
            window.state = webview_post_dispatch(active->root) ? State::Closing : State::Open;
        }
        return 0;
    }
    if (type == WEBVIEW_EVENT_DISPATCH && window.state == State::Open) {
        window.preview.dispatch(view, window.label.c_str());
    }
    if (type == WEBVIEW_EVENT_DISPATCH && view == active->root) {
        auto &windows = active->windows;
        for (auto it = windows.begin(); it != windows.end();) {
            if (it->second.state != State::Closing || it->second.view == view) {
                ++it;
                continue;
            }
            std::string payload = "{\"label\":\"" + it->first + "\"}";
            dispose(it->second);
            it = windows.erase(it);
            webview_emit(view, "window_closed", payload.c_str());
        }
    }
    return 1;
}

int open_window(const std::string &label, const char *title, const char *html) {
    if (label.empty() || label.size() > 64 ||
        label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")
            != std::string::npos) return 0;
    auto &windows = active->windows;
    auto it = windows.find(label);
    if (it != windows.end()) {
        if (it->second.state != State::Open) return 0;
        webview_focus(it->second.view);
        return 1;
    }
    auto *view = webview_create(DesktopPreview::enabled(), nullptr);
    if (!view) return 0;
    auto &window = windows.emplace(label, Window{label, view}).first->second;
    if (label == "main") active->root = view;
    webview_set_title(view, title);
    webview_set_size(view, 620, 460, 1);
    webview_on_event(view, on_event, &window);
    webview_bind(view, TYPEPHP_IPC_HANDLER, on_message, &window);
    window.preview.install(view, label.c_str());
    webview_set_csp(view, "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'");
    webview_set_html(view, html);
    if (view != active->root) webview_focus(view);
    return 1;
}
} // namespace

webview_t *desktop_window(const char *label) {
    auto *window = lookup(label);
    return window ? window->view : nullptr;
}

php::Int php_desktop_run(php::String appId, php::String title, php::String html,
                         php::String dispatcher) {
    std::string id(appId.data(), appId.length());
    if (active || id == "." || id == ".." || id != webview_single_id_sanitize(id.c_str())) return 1;
    webview_app.name = title.data();
    webview_app.profile = id;
    webview_app.window_class = "TypePHPWebView2Window-" + id;
    Desktop app;
    app.dispatcher.assign(dispatcher.data(), dispatcher.length());
    active = &app;
    if (!open_window("main", title.data(), html.data())) {
        active = nullptr;
        return 1;
    }
    webview_run(app.root);
    for (auto &entry : app.windows) {
        if (entry.second.view != app.root) dispose(entry.second);
    }
    dispose(app.windows.at("main"));
    active = nullptr;
    return 0;
}

php::Int php_desktop_open(php::String label, php::String title, php::String html) {
    std::string key(label.data(), label.length());
    if (!active || key == "main") return 0;
    return open_window(key, title.data(), html.data());
}

php::Int php_desktop_close(php::String label) {
    auto *target = lookup(label.data());
    if (!target) return 0;
    target->state = State::CloseRequested;
    webview_close(target->view, 0);
    return 1;
}

php::Int php_desktop_emit(php::String label, php::String event, php::String payload_json) {
    auto *target = lookup(label.data());
    if (!target) return 0;
    webview_emit(target->view, event.data(), payload_json.data());
    return 1;
}
