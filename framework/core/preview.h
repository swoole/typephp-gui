#pragma once

#include "../webview/webview.h"
#include "../webview/webview_ipc.h"

#ifdef TYPEPHP_DESKTOP_DEV
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#endif

// Each live window tracks its own revision, including newly reopened children.
// Release builds have no file watcher, debug transport or script override.
class DesktopPreview {
#ifdef TYPEPHP_DESKTOP_DEV
    std::filesystem::path directory;
    std::string revision;
    bool pending = false;

    std::string read(const char *file) const {
        std::ifstream stream(directory / file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    }
#endif

public:
    static bool enabled() {
#ifdef TYPEPHP_DESKTOP_DEV
        return std::getenv("TYPEPHP_DESKTOP_SESSION") != nullptr;
#else
        return false;
#endif
    }

    void install(webview_t *view, const char *label) {
#ifdef TYPEPHP_DESKTOP_DEV
        if (enabled()) {
            directory = std::filesystem::u8path(std::getenv("TYPEPHP_DESKTOP_SESSION"));
            revision = read("revision");
            // Window labels have already passed the host's ASCII validation.
            std::string js = std::string(TYPEPHP_BRIDGE_JS) + "\n(" + read("panel.js") + ")('" + label + "');";
            webview_set_init_script(view, js.c_str());
            return;
        }
#endif
        webview_set_init_script(view, TYPEPHP_BRIDGE_JS);
    }

    bool poll(webview_t *view, const char *message) {
#ifdef TYPEPHP_DESKTOP_DEV
        if (directory.empty() || strcmp(message, "typephp:dev:poll") != 0) return false;
        const auto latest = read("revision");
        if (!pending && !latest.empty() && latest != revision && webview_post_dispatch(view)) {
            pending = true;
            revision = latest;
        }
        return true;
#else
        return false;
#endif
    }

    // The platform delivers this event after returning from the message callback.
    void dispatch(webview_t *view, const char *label) {
#ifdef TYPEPHP_DESKTOP_DEV
        if (!pending) return;
        pending = false;
        auto page = php::call(php::getFunction(php::String("desktop_page")), {php::String(label)});
        auto text = page.toString();
        if (text.length() > 0) webview_set_html(view, text.data());
#endif
    }
};
