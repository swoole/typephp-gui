/*
 * Platform-independent helpers of the reusable WebView base library.
 * No application or PHP dependencies; linked into all three platform builds.
 */
#include "webview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

extern "C" {

const char *webview_mime_for(const char *path) {
    if (path == NULL) return "application/octet-stream";
    std::string p(path);
    size_t dot = p.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = p.substr(dot);
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "application/javascript; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".woff2") return "font/woff2";
    if (ext == ".txt" || ext == ".log") return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

char *webview_inject_csp(const char *html, const char *csp) {
    if (html == NULL) return NULL;
    if (csp == NULL || csp[0] == '\0') return strdup(html);
    std::string escaped;
    for (const char *p = csp; *p != '\0'; ++p) {
        if (*p == '"') escaped += "&quot;";
        else if (*p == '&') escaped += "&amp;";
        else escaped += *p;
    }
    std::string meta = "<meta http-equiv=\"Content-Security-Policy\" content=\"";
    meta += escaped;
    meta += "\">";
    std::string doc(html);
    size_t pos = doc.find("<head");
    size_t insert = std::string::npos;
    if (pos != std::string::npos) {
        size_t end = doc.find('>', pos);
        if (end != std::string::npos) insert = end + 1;
    }
    if (insert == std::string::npos) {
        pos = doc.find("<html");
        if (pos != std::string::npos) {
            size_t end = doc.find('>', pos);
            if (end != std::string::npos) insert = end + 1;
        }
    }
    if (insert == std::string::npos) insert = 0;
    doc.insert(insert, meta);
    return strdup(doc.c_str());
}

void webview_emit(webview_t *w, const char *event, const char *payload_json) {
    if (w == NULL || event == NULL) return;
    /* Emit a generic DOM CustomEvent; the host decides how to route it. */
    std::string name;
    for (const char *p = event; *p != '\0'; ++p) {
        if (*p == '\\' || *p == '"') name += '\\';
        else if ((unsigned char)*p < 0x20) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)*p);
            name += buf;
            continue;
        }
        name += *p;
    }
    std::string js = "window.dispatchEvent(new CustomEvent(\"webview:event\",{detail:{event:\"";
    js += name;
    js += "\",payload:";
    js += (payload_json != NULL ? payload_json : "null");
    js += "}}));";
    webview_eval(w, js.c_str());
}

} /* extern "C" */

static std::string quoted_text(const std::string &text) {
    std::string json = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
            json += buf;
        } else {
            if (c == '"' || c == '\\') json += '\\';
            json += c;
        }
    }
    return json + '"';
}

void webview_emit_paths(webview_t *w, const std::vector<std::string> &paths) {
    std::string json;
    size_t count = 0;
    for (const auto &path : paths) {
        if (path.empty() || path.size() > 8192) continue;
        if (!json.empty()) json += ',';
        json += quoted_text(path);
        if (++count == 32) break;
    }
    if (!json.empty()) webview_emit(w, "file_drop", ("{\"paths\":[" + json + "]}").c_str());
}

void webview_emit_menu(webview_t *w, const std::string &id) {
    webview_emit(w, "menu_item", ("{\"id\":" + quoted_text(id) + "}").c_str());
}

// Only explicitly requested application URLs are queued. They are opaque data,
// never passed to the WebView navigation or to a command dispatcher.
static std::string link_prefix;
static std::vector<std::string> pending_links;
bool webview_links_enabled() { return !link_prefix.empty(); }

bool webview_queue_link(const std::string &url) {
    if (!webview_links_enabled() || pending_links.size() >= 16 || url.size() > 2048 ||
        url.size() <= link_prefix.size() || url.compare(0, link_prefix.size(), link_prefix) != 0) return false;
    for (unsigned char c : url) if (c <= 32 || c >= 127 || c == '\\') return false;
    pending_links.push_back(url);
    return true;
}

std::string webview_startup_url();

void webview_prepare_links(const char *scheme) {
    pending_links.clear();
    link_prefix.clear();
    if (!scheme || !*scheme) return;
    link_prefix = std::string(scheme) + "://";
    webview_queue_link(webview_startup_url());
}

char *webview_take_link(webview_t *w) {
    if (!w || pending_links.empty()) return nullptr;
    char *url = strdup(pending_links.front().c_str());
    pending_links.erase(pending_links.begin());
    return url;
}
