// UI-thread host for embedded documents. PHP decides which commands to expose.
#include <phpx.h>
#include "../core/preview.h"
#include "../core/window.h"
#include <atomic>
#include <chrono>
#include <map>
#include <thread>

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

// Settings are consumed by the next run and reset between runs.
struct Options {
    std::string assets, cleanup, events, csp;
    bool single = false;
    bool selftest = false;
    bool positioned = false;
    bool maximized = false;
    int x = 0, y = 0, width = 620, height = 460;
};
thread_local Options pending;

// Only the main view is shared with workers. The PHP shutdown callback
// joins them before disposal. Window lookup stays UI-thread-only.
std::atomic<webview_t *> main_view{nullptr};

struct Desktop {
    Options options;
    bool passed = false;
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
    if (active->options.selftest && source.view == active->root &&
        (!strcmp(request, "selftest:pass") || !strcmp(request, "selftest:fail"))) {
        active->passed = !strcmp(request, "selftest:pass");
        webview_quit(active->root);
        return;
    }
    if (getenv("TYPEPHP_WEBVIEW_DEBUG")) printf("IPC_REQUEST=%s\n", request);
    auto result = php::call(php::getFunction(php::String(active->dispatcher.c_str())),
                            {php::String(source.label.c_str()), php::String(request)});
    auto text = result.toString();
    if (active->options.selftest) printf("IPC_RESPONSE=%s\n", text.data());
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

int on_event(webview_t *view, int type, const char *detail, void *context) {
    auto &window = *static_cast<Window *>(context);
    if (view == active->root && type != WEBVIEW_EVENT_DISPATCH && window.state == State::Open &&
        !active->options.events.empty()) {
        const char *name = type == WEBVIEW_EVENT_RESIZE ? "resize" :
                           type == WEBVIEW_EVENT_FOCUS ? "focus" :
                           type == WEBVIEW_EVENT_BLUR ? "blur" : "close_requested";
        auto payload = std::string("{\"type\":\"") + name + "\",\"detail\":" + (detail ? detail : "{}") + "}";
        auto result = php::call(php::getFunction(php::String(active->options.events.c_str())),
                                {php::String(payload.c_str())});
        if (type == WEBVIEW_EVENT_CLOSE_REQUEST && !result.toInt()) return 0;
    }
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

static void typephp_on_tray_event(webview_t *w, const char *event_json,
                                  void *userdata) {
    (void)userdata;
    if (event_json == NULL) return;
    webview_emit(w, "tray_event", event_json);
}

static int typephp_asset_provider(const char *path, unsigned char **out_bytes,
                                  size_t *out_len, char **out_mime, void *userdata) {
    (void)userdata;
    if (path == NULL || out_bytes == NULL || out_len == NULL || out_mime == NULL) {
        return 0;
    }
    auto data = php::call(php::getFunction(php::String(active->options.assets.c_str())),
                        {php::String(path)});
    auto bytes = data.toString();
    size_t len = bytes.length();
    if (len == 0) {
        return 0;
    }
    unsigned char *copy = static_cast<unsigned char *>(malloc(len));
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, bytes.data(), len);
    *out_bytes = copy;
    *out_len = len;
    *out_mime = strdup(webview_mime_for(path));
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
    if (label == "main") {
        active->root = view;
        main_view.store(view);
    }
    webview_set_title(view, title);
    const auto &options = active->options;
    if (view == active->root) {
        webview_set_size(view, options.width, options.height, 1);
        if (options.positioned) webview_set_position(view, options.x, options.y);
        if (options.maximized) webview_maximize(view);
        if (!options.assets.empty()) webview_set_asset_provider(view, typephp_asset_provider, nullptr);
        webview_on_tray_event(view, typephp_on_tray_event, nullptr);
    } else {
        webview_set_size(view, 620, 460, 1);
    }
    webview_on_event(view, on_event, &window);
    webview_bind(view, TYPEPHP_IPC_HANDLER, on_message, &window);
    window.preview.install(view, label.c_str());
    const char *test_csp = options.selftest ? getenv("TYPEPHP_WEBVIEW_CSP") : nullptr;
    const char *policy = "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'";
    if (view == active->root && !options.csp.empty()) policy = options.csp.c_str();
    webview_set_csp(view, test_csp && *test_csp ? test_csp : policy);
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
    app.options = std::move(pending);
    pending = Options{};
    bool single = app.options.single && !app.options.selftest;
    if (single && !webview_single_instance_acquire(id.c_str())) {
        puts("SINGLE_INSTANCE=existing");
        return 2;
    }
    app.dispatcher.assign(dispatcher.data(), dispatcher.length());
    active = &app;
    if (!open_window("main", title.data(), html.data())) {
        active = nullptr;
        if (single) webview_single_instance_release();
        return 1;
    }
    // The test document might fail before installing any JS handler.
    std::atomic<bool> finished{false};
    std::thread watchdog;
    if (app.options.selftest) {
        watchdog = std::thread([&finished, view = app.root]() {
            for (int i = 0; i < 800; ++i) {
                if (finished.load()) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            webview_quit(view);
        });
    }
    webview_run(app.root);
    finished.store(true);
    if (watchdog.joinable()) watchdog.join();
    if (!app.options.cleanup.empty()) {
        php::call(php::getFunction(php::String(app.options.cleanup.c_str())), {});
    }
    main_view.store(nullptr);
    for (auto &entry : app.windows) {
        if (entry.second.view != app.root) dispose(entry.second);
    }
    dispose(app.windows.at("main"));
    active = nullptr;
    if (single) webview_single_instance_release();
    return app.options.selftest && !app.passed ? 1 : 0;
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

void php_desktop_configure(php::String assets, php::String cleanup, php::Int single, php::Int selftest) {
    pending.assets.assign(assets.data(), assets.length());
    pending.cleanup.assign(cleanup.data(), cleanup.length());
    pending.single = single != 0;
    pending.selftest = selftest != 0;
}

void php_webview_emit(php::String event, php::String payload_json) {
    webview_emit(main_view.load(), event.data(), payload_json.data());
}

void php_webview_on_event(php::String handler) {
    auto &options = active ? active->options : pending;
    options.events.assign(handler.data(), handler.length());
}

void php_webview_set_csp(php::String csp) {
    auto &options = active ? active->options : pending;
    options.csp.assign(csp.data(), csp.length());
    if (active && active->root) webview_set_csp(active->root, options.csp.c_str());
}

void php_webview_set_initial_geometry(php::Int x, php::Int y, php::Int width, php::Int height,
                                      php::Int maximized) {
    pending.positioned = x != -32000 && y != -32000;
    pending.maximized = maximized != 0;
    pending.x = static_cast<int>(x);
    pending.y = static_cast<int>(y);
    pending.width = static_cast<int>(width);
    pending.height = static_cast<int>(height);
}
