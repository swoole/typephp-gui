#include <phpx.h>
#include "../../core/window.h"

php::Int php_desktop_native_menu(php::String label, php::String title, php::String items) {
    return webview_app_menu(desktop_window(label.data()), title.data(), items.data());
}

php::Int php_desktop_native_drop(php::String label, php::Int enabled) {
    return webview_file_drop(desktop_window(label.data()), enabled);
}

php::Int php_desktop_native_shortcut(php::String label, php::String key) {
    return webview_shortcut(desktop_window(label.data()), key.length() ? key.data()[0] : 0);
}

php::String php_desktop_native_monitors(php::String label) {
    std::string json = "[";
    webview_monitors(desktop_window(label.data()), [](const webview_monitor_t *m, void *data) {
        auto &out = *static_cast<std::string *>(data);
        if (out.size() > 1) out += ',';
        char item[192];
        snprintf(item, sizeof(item),
                 "{\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,\"primary\":%s,\"current\":%s}",
                 m->x, m->y, m->width, m->height, m->primary ? "true" : "false",
                 m->current ? "true" : "false");
        out += item;
    }, &json);
    json += ']';
    return php::String(json.c_str());
}

php::Int php_desktop_native_center(php::String label, php::Int index) {
    return webview_monitor_center(desktop_window(label.data()), static_cast<int>(index));
}

void php_desktop_native_protocol(php::String scheme) {
    webview_prepare_links(scheme.data());
}

php::String php_desktop_native_link(php::String label) {
    auto *url = webview_take_link(desktop_window(label.data()));
    php::String result(url ? url : "");
    free(url);
    return result;
}
