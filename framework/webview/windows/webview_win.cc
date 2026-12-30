/*
 * Win32 + WebView2 backend for TypePHP GUI applications.
 *
 * Uses the system Edge WebView2 Runtime through WebView2Loader.dll. The IPC
 * protocol and UI thread model match the Linux/WebKitGTK and macOS/WKWebView
 * backends: window.chrome.webview.postMessage -> C handler -> ExecuteScript.
 */
#include "../webview.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <wrl.h>
#include <WebView2.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <memory>
#include <new>
#include <vector>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::ClassicCom;

#define TYPEPHP_WM_EVAL (WM_APP + 1)
#define TYPEPHP_WM_TRAY (WM_APP + 2)
#define TYPEPHP_WM_DISPATCH (WM_APP + 3)
#define TYPEPHP_WM_TRAY_MENU 4100

static std::wstring typephp_utf8_to_wide(const char *s) {
    if (s == NULL || *s == '\0') {
        return L"";
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) {
        return L"";
    }
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &out[0], n);
    out.resize(static_cast<size_t>(n - 1));
    return out;
}

static std::string typephp_wide_to_utf8(LPCWSTR s) {
    if (s == NULL || *s == L'\0') {
        return "";
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (n <= 0) {
        return "";
    }
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, &out[0], n, NULL, NULL);
    out.resize(static_cast<size_t>(n - 1));
    return out;
}

static std::string typephp_json_escape(const std::string &text) {
    std::string out;
    for (unsigned char c : text) {
        if (c == '\\' || c == '"') out += '\\';
        if (c < 0x20) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

struct webview {
    // WebView2 can complete initialization after WM_CLOSE. All callbacks run
    // on this STA. Invalidate their shared owner before releasing COM objects.
    std::shared_ptr<webview_t *> owner = std::make_shared<webview_t *>(this);
    HWND hwnd;
    DWORD ui_thread;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview2;
    ComPtr<IUnknown> messageHandler;
    ComPtr<IUnknown> scriptHandler;
    ComPtr<IUnknown> envHandler;
    ComPtr<IUnknown> controllerHandler;
    ComPtr<IUnknown> resourceHandler;
    webview_event_cb event_cb;
    void *event_userdata;
    webview_dialog_cb dialog_cb;
    void *dialog_userdata;
    webview_asset_provider_t asset_provider;
    void *asset_userdata;
    char *bind_name;
    webview_handler_t handler;
    void *userdata;
    bool running = false;
    bool ready;
    bool debug;
    RECT savedRect;
    LONG_PTR savedStyle;
    bool savedBounds;
    std::string pending_html;
    NOTIFYICONDATAW trayData;
    bool trayAdded;
    HMENU trayMenu;
    HMENU appMenu = nullptr;
    bool hotkey = false;
    bool fileDrop = false;
    std::vector<webview_menu_item> appItems;
    std::vector<webview_menu_item> menuItems;
    webview_tray_cb tray_cb;
    void *tray_userdata;
    char *csp;
    std::vector<std::string> init_scripts;
};

static void typephp_win_sync_bounds(webview_t *w) {
    if (w == NULL || w->hwnd == NULL || !w->controller) {
        return;
    }
    RECT rc;
    if (GetClientRect(w->hwnd, &rc)) {
        w->controller->put_Bounds(rc);
    }
}

class TypePHPMessageHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2WebMessageReceivedEventHandler> {
public:
    explicit TypePHPMessageHandler(webview_t *w) : owner_(w->owner) {}

    HRESULT STDMETHODCALLTYPE Invoke(
        ICoreWebView2 *sender, ICoreWebView2WebMessageReceivedEventArgs *args) override {
        webview_t *w_ = *owner_;
        if (!w_) return S_OK;
        (void)sender;
        LPWSTR message = NULL;
        HRESULT hr = args->TryGetWebMessageAsString(&message);
        if (SUCCEEDED(hr) && message != NULL) {
            std::string json = typephp_wide_to_utf8(message);
            CoTaskMemFree(message);
            if (!json.empty() && w_->handler != NULL) {
                w_->handler(json.c_str(), w_->userdata);
            }
        }
        return S_OK;
    }
private:
    std::shared_ptr<webview_t *> owner_;
};

// Keep destruction outside WebView2 callbacks. A failed asynchronous setup
// must also unwind the event loop and release its controller and handlers.
static HRESULT typephp_win_init_failed(webview_t *w, HRESULT hr) {
    if (w->running) webview_quit(w);
    else PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
    return FAILED(hr) ? hr : E_FAIL;
}

class TypePHPDocumentReadyHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler> {
public:
    explicit TypePHPDocumentReadyHandler(webview_t *w) : owner_(w->owner) {}

    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, LPCWSTR scriptId) override {
        webview_t *w_ = *owner_;
        if (!w_) return S_OK;
        (void)scriptId;
        if (FAILED(result) || !w_->webview2) {
            return typephp_win_init_failed(w_, result);
        }
        w_->ready = true;
        if (!w_->pending_html.empty()) {
            std::wstring html = typephp_utf8_to_wide(w_->pending_html.c_str());
            HRESULT hr = w_->webview2->NavigateToString(html.c_str());
            if (FAILED(hr)) return typephp_win_init_failed(w_, hr);
            w_->pending_html.clear();
        }
        return S_OK;
    }
private:
    std::shared_ptr<webview_t *> owner_;
};

class TypePHPWebResourceHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2WebResourceRequestedEventHandler> {
public:
    explicit TypePHPWebResourceHandler(webview_t *w) : owner_(w->owner) {}

    HRESULT STDMETHODCALLTYPE Invoke(
        ICoreWebView2 *sender, ICoreWebView2WebResourceRequestedEventArgs *args) override {
        webview_t *w_ = *owner_;
        if (!w_) return S_OK;
        (void)sender;
        if (w_->asset_provider == NULL || args == NULL) {
            return S_OK;
        }
        ComPtr<ICoreWebView2WebResourceRequest> request;
        if (FAILED(args->get_Request(&request)) || !request) return S_OK;
        LPWSTR uri = NULL;
        if (FAILED(request->get_Uri(&uri)) || uri == NULL) return S_OK;
        std::string full = typephp_wide_to_utf8(uri);
        CoTaskMemFree(uri);
        const std::string prefix = "typephp://asset/";
        if (full.compare(0, prefix.size(), prefix) != 0) {
            return S_OK;
        }
        std::string path = full.substr(prefix.size());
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
        ComPtr<ICoreWebView2WebResourceResponse> response;
        if (w_->asset_provider(path.c_str(), &bytes, &len, &mime, w_->asset_userdata)
            && bytes != NULL && w_->environment) {
            HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, len > 0 ? len : 1);
            if (hg != NULL) {
                void *dest = GlobalLock(hg);
                if (dest != NULL) {
                    if (len > 0) memcpy(dest, bytes, len);
                    GlobalUnlock(hg);
                    ComPtr<IStream> stream;
                    if (SUCCEEDED(CreateStreamOnHGlobal(hg, TRUE, &stream))) {
                        std::wstring headers = L"Content-Type: "
                            + typephp_utf8_to_wide(
                                mime != NULL ? mime : webview_mime_for(path.c_str()))
                            + L"\r\n";
                        if (SUCCEEDED(w_->environment->CreateWebResourceResponse(
                                stream.Get(), 200, L"OK", headers.c_str(), &response))) {
                            args->put_Response(response.Get());
                        }
                    }
                } else {
                    GlobalFree(hg);
                }
            }
        } else {
            if (w_->environment && SUCCEEDED(w_->environment->CreateWebResourceResponse(
                    NULL, 404, L"Not Found", L"", &response))) {
                args->put_Response(response.Get());
            }
        }
        free(bytes);
        free(mime);
        return S_OK;
    }
private:
    std::shared_ptr<webview_t *> owner_;
};

class TypePHPControllerHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
public:
    explicit TypePHPControllerHandler(webview_t *w) : owner_(w->owner) {}

    HRESULT STDMETHODCALLTYPE Invoke(
        HRESULT result, ICoreWebView2Controller *controller) override {
        webview_t *w_ = *owner_;
        if (!w_) return S_OK;
        if (FAILED(result) || controller == NULL) {
            fprintf(stderr, "WEBVIEW2_CONTROLLER_FAILED=0x%08lx\n", (unsigned long)result);
            return typephp_win_init_failed(w_, result);
        }
        w_->controller = controller;
        ComPtr<ICoreWebView2> webview2;
        HRESULT hr = controller->get_CoreWebView2(&webview2);
        if (FAILED(hr)) {
            return typephp_win_init_failed(w_, hr);
        }
        w_->webview2 = webview2;

        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(webview2->get_Settings(&settings)) && w_->debug) {
            settings->put_AreDevToolsEnabled(TRUE);
        }

        ComPtr<TypePHPMessageHandler> mh = Make<TypePHPMessageHandler>(w_);
        EventRegistrationToken token;
        hr = webview2->add_WebMessageReceived(mh.Get(), &token);
        if (FAILED(hr)) {
            return typephp_win_init_failed(w_, hr);
        }
        w_->messageHandler = mh;

        /* Serve typephp://asset/... directly from embedded resources. */
        hr = webview2->AddWebResourceRequestedFilter(
            L"typephp://*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        if (SUCCEEDED(hr)) {
            ComPtr<TypePHPWebResourceHandler> rh = Make<TypePHPWebResourceHandler>(w_);
            EventRegistrationToken rtoken;
            hr = webview2->add_WebResourceRequested(rh.Get(), &rtoken);
            if (SUCCEEDED(hr)) w_->resourceHandler = rh;
        }

        // Register host init scripts before any HTML is loaded. Readiness is
        // signalled by the completion handler of the last real script: WebView2
        // requires waiting for that handler before the injected script is ready
        // to run, and an empty placeholder script provides no such guarantee.
        ComPtr<TypePHPDocumentReadyHandler> dh = Make<TypePHPDocumentReadyHandler>(w_);
        if (w_->init_scripts.empty()) {
            hr = webview2->AddScriptToExecuteOnDocumentCreated(
                L"window.__typephp_win_ready=1;", dh.Get());
            if (FAILED(hr)) return typephp_win_init_failed(w_, hr);
        } else {
            for (size_t i = 0; i < w_->init_scripts.size(); ++i) {
                std::wstring script = typephp_utf8_to_wide(w_->init_scripts[i].c_str());
                ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler *done =
                    (i + 1 == w_->init_scripts.size()) ? dh.Get() : nullptr;
                hr = webview2->AddScriptToExecuteOnDocumentCreated(script.c_str(), done);
                if (FAILED(hr)) return typephp_win_init_failed(w_, hr);
            }
        }
        w_->scriptHandler = dh;
        typephp_win_sync_bounds(w_);
        return S_OK;
    }
private:
    std::shared_ptr<webview_t *> owner_;
};

class TypePHPEnvironmentHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
public:
    explicit TypePHPEnvironmentHandler(webview_t *w) : owner_(w->owner) {}

    HRESULT STDMETHODCALLTYPE Invoke(
        HRESULT result, ICoreWebView2Environment *environment) override {
        webview_t *w_ = *owner_;
        if (!w_) return S_OK;
        if (FAILED(result) || environment == NULL) {
            fprintf(stderr, "WEBVIEW2_ENV_FAILED=0x%08lx\n", (unsigned long)result);
            return typephp_win_init_failed(w_, result);
        }
        w_->environment = environment;
        ComPtr<TypePHPControllerHandler> ch = Make<TypePHPControllerHandler>(w_);
        w_->controllerHandler = ch;
        HRESULT hr = environment->CreateCoreWebView2Controller(w_->hwnd, ch.Get());
        return FAILED(hr) ? typephp_win_init_failed(w_, hr) : hr;
    }
private:
    std::shared_ptr<webview_t *> owner_;
};

static void typephp_win_eval_now(webview_t *w, const char *js) {
    if (w == NULL || !w->ready || !w->webview2 || js == NULL) return;
    std::wstring wide = typephp_utf8_to_wide(js);
    w->webview2->ExecuteScript(wide.c_str(), nullptr);
}

static void typephp_finish_dialog(webview_t *w, const char *json,
                                  webview_dialog_cb cb, void *userdata) {
    if (json == NULL) return;
    if (cb != NULL) cb(w, json, userdata);
    else webview_emit(w, "dialog_result", json);
}

static std::wstring typephp_filter_from_json(const char *filters_json) {
    /* Extract wildcard patterns such as *.png from [["Images","*.png;*.jpg"]]. */
    std::string patterns;
    if (filters_json != NULL) {
        const char *p = filters_json;
        while ((p = strstr(p, "\"")) != NULL) {
            const char *end = strchr(p + 1, '"');
            if (end == NULL) break;
            std::string item(p + 1, end - p - 1);
            if (item.find('*') != std::string::npos) {
                if (!patterns.empty()) patterns += ';';
                patterns += item;
            }
            p = end + 1;
        }
    }
    if (patterns.empty()) patterns = "*.*";
    std::wstring wide = typephp_utf8_to_wide(patterns.c_str());
    std::wstring filter = L"Files";
    filter += L'\0';
    filter += wide;
    filter += L'\0';
    filter += L'\0';
    return filter;
}

static void typephp_fire_tray_event(webview_t *w, const std::string &event_json) {
    if (w == NULL) return;
    if (w->tray_cb != NULL) w->tray_cb(w, event_json.c_str(), w->tray_userdata);
    else webview_emit(w, "tray_event", event_json.c_str());
}

/* Build an HICON directly from the in-memory .ico resource (no disk write). */
static HICON typephp_icon_from_ico_bytes(const unsigned char *data, size_t len) {
    if (data == NULL || len < 22) return NULL;
    uint16_t count = static_cast<uint16_t>(data[4] | (data[5] << 8));
    uint16_t bestWidth = 0;
    int best = -1;
    for (uint16_t i = 0; i < count && 6 + (size_t)i * 16 + 16 <= len; ++i) {
        const unsigned char *e = data + 6 + (size_t)i * 16;
        uint16_t width = e[0] == 0 ? 256 : e[0];
        uint32_t bytes = static_cast<uint32_t>(e[8] | (e[9] << 8)
            | (e[10] << 16) | (e[11] << 24));
        uint32_t off = static_cast<uint32_t>(e[12] | (e[13] << 8)
            | (e[14] << 16) | (e[15] << 24));
        if (bytes > 0 && (size_t)off + bytes <= len && width >= bestWidth) {
            bestWidth = width;
            best = i;
        }
    }
    if (best < 0) return NULL;
    const unsigned char *e = data + 6 + (size_t)best * 16;
    uint32_t bytes = static_cast<uint32_t>(e[8] | (e[9] << 8)
        | (e[10] << 16) | (e[11] << 24));
    uint32_t off = static_cast<uint32_t>(e[12] | (e[13] << 8)
        | (e[14] << 16) | (e[15] << 24));
    std::vector<unsigned char> aligned(bytes + 4, 0);
    memcpy(aligned.data(), data + off, bytes);
    return CreateIconFromResourceEx(aligned.data(), bytes, TRUE, 0x00030000,
                                    0, 0, LR_DEFAULTCOLOR);
}

#include "interaction.h"

static LRESULT CALLBACK typephp_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    webview_t *w = reinterpret_cast<webview_t *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (w && msg == WM_COMMAND && !lp && LOWORD(wp) >= app_menu_base) {
        size_t index = LOWORD(wp) - app_menu_base;
        if (index < w->appItems.size()) {
            webview_emit_menu(w, w->appItems[index].id);
            return 0;
        }
    }
    if (w && msg == WM_HOTKEY && wp == app_hotkey && w->hotkey) {
        webview_emit(w, "global_shortcut", "{}");
        return 0;
    }
    if (w && msg == WM_DROPFILES) {
        receive_files(w, reinterpret_cast<HDROP>(wp));
        return 0;
    }
    if (msg == TYPEPHP_WM_TRAY && w != NULL) {
        UINT ev = LOWORD(lp);
        if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
            if (w->trayMenu != NULL) {
                SetForegroundWindow(hwnd);
                POINT pt;
                if (GetCursorPos(&pt)) {
                    UINT choice = TrackPopupMenuEx(w->trayMenu,
                        TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, hwnd, NULL);
                    if (choice >= TYPEPHP_WM_TRAY_MENU
                        && choice < TYPEPHP_WM_TRAY_MENU + w->menuItems.size()) {
                        const webview_menu_item &item =
                            w->menuItems[choice - TYPEPHP_WM_TRAY_MENU];
                        typephp_fire_tray_event(w,
                            std::string("{\"event\":\"menu\",\"id\":\"")
                            + typephp_json_escape(item.id) + "\"}");
                    }
                }
                PostMessageW(hwnd, WM_NULL, 0, 0);
            } else {
                typephp_fire_tray_event(w, "{\"event\":\"right_click\"}");
            }
            return 0;
        }
        if (ev == WM_LBUTTONDBLCLK) {
            typephp_fire_tray_event(w, "{\"event\":\"double_click\"}");
            return 0;
        }
        if (ev == WM_LBUTTONUP) {
            typephp_fire_tray_event(w, "{\"event\":\"click\"}");
            return 0;
        }
        return 0;
    }
    if (msg == TYPEPHP_WM_DISPATCH) {
        if (w && w->event_cb) w->event_cb(w, WEBVIEW_EVENT_DISPATCH, "{}", w->event_userdata);
        return 0;
    }
    if (msg == TYPEPHP_WM_EVAL && w != NULL) {
        std::string *js = reinterpret_cast<std::string *>(lp);
        if (js != NULL) {
            typephp_win_eval_now(w, js->c_str());
            delete js;
        }
        return 0;
    }
    if (msg == WM_SIZE) {
        typephp_win_sync_bounds(w);
        if (w != NULL && w->event_cb != NULL) {
            char detail[128];
            snprintf(detail, sizeof(detail), "{\"width\":%d,\"height\":%d}",
                     static_cast<int>(LOWORD(lp)), static_cast<int>(HIWORD(lp)));
            w->event_cb(w, WEBVIEW_EVENT_RESIZE, detail, w->event_userdata);
        }
        return 0;
    }
    if (msg == WM_ACTIVATE && w != NULL && w->event_cb != NULL) {
        int type = LOWORD(wp) != WA_INACTIVE
            ? WEBVIEW_EVENT_FOCUS : WEBVIEW_EVENT_BLUR;
        w->event_cb(w, type, "{}", w->event_userdata);
        return 0;
    }
    if (msg == WM_CLOSE) {
        if (w != NULL && w->event_cb != NULL) {
            if (!w->event_cb(w, WEBVIEW_EVENT_CLOSE_REQUEST, "{}", w->event_userdata)) {
                return 0;
            }
        }
        // Only the window passed to webview_run owns the thread's message loop.
        if (w && w->running) PostQuitMessage(0);
        else ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    if (msg == WM_DESTROY) {
        if (w && w->running) PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

webview_t *webview_create(int debug, void *native_window) {
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return NULL;
    const auto className = typephp_utf8_to_wide(webview_app.window_class.c_str());
    const wchar_t *kClass = className.c_str();
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = typephp_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rect = {0, 0, 1180, 760};
    AdjustWindowRect(&rect, style, FALSE);
    HWND hwnd = native_window != NULL ? static_cast<HWND>(native_window)
        : CreateWindowExW(0, kClass, typephp_utf8_to_wide(webview_app.name.c_str()).c_str(), style,
                          CW_USEDEFAULT, CW_USEDEFAULT,
                          rect.right - rect.left, rect.bottom - rect.top,
                          NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (hwnd == NULL) {
        CoUninitialize();
        return NULL;
    }
    webview_t *w = new (std::nothrow) webview_t();
    if (w == NULL) {
        if (!native_window) DestroyWindow(hwnd);
        CoUninitialize();
        return NULL;
    }
    w->hwnd = hwnd;
    w->ui_thread = GetCurrentThreadId();
    w->debug = debug != 0;
    memset(&w->trayData, 0, sizeof(w->trayData));
    w->trayData.cbSize = sizeof(NOTIFYICONDATAW);
    w->trayData.hWnd = hwnd;
    w->trayData.uID = 1;
    w->trayData.uFlags = NIF_MESSAGE;
    w->trayData.uCallbackMessage = TYPEPHP_WM_TRAY;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(w));

    // WebView2 launches its browser process in the active console session
    // under the logged-in desktop user's token. When this host runs in a
    // different session/user (SSH, elevated console, service), the host's
    // %LOCALAPPDATA% is not writable by that browser process and WebView2
    // fails with "Unable to create user data directory". In that case let
    // WebView2 choose its default profile next to the executable.
    DWORD hostSession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &hostSession);
    DWORD consoleSession = WTSGetActiveConsoleSessionId();
    bool interactiveHost = consoleSession != 0xFFFFFFFF
        && hostSession == consoleSession;
    wchar_t userData[MAX_PATH * 2] = {0};
    if (interactiveHost) {
        wchar_t localAppData[MAX_PATH] = {0};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
            wchar_t base[MAX_PATH] = {0};
            swprintf_s(base, L"%ls\\TypePHP", localAppData);
            CreateDirectoryW(base, NULL);
            swprintf_s(userData, L"%ls\\%ls", base, typephp_utf8_to_wide(webview_app.profile.c_str()).c_str());
            CreateDirectoryW(userData, NULL);
        }
    }
    ComPtr<TypePHPEnvironmentHandler> eh = Make<TypePHPEnvironmentHandler>(w);
    w->envHandler = eh;
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        NULL, interactiveHost && userData[0] != L'\0' ? userData : NULL,
        NULL, eh.Get());
    if (FAILED(hr)) {
        fprintf(stderr, "WEBVIEW2_INIT_FAILED=0x%08lx\n", (unsigned long)hr);
        webview_destroy(w);
        return NULL;
    }
    return w;
}

void webview_set_title(webview_t *w, const char *title) {
    if (w != NULL && w->hwnd != NULL && title != NULL) {
        std::wstring wide = typephp_utf8_to_wide(title);
        SetWindowTextW(w->hwnd, wide.c_str());
    }
}

void webview_set_size(webview_t *w, int width, int height, int resizable) {
    if (w == NULL || w->hwnd == NULL) return;
    LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
    if (resizable) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    else style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    SetWindowLongPtrW(w->hwnd, GWL_STYLE, style);
    SetWindowPos(w->hwnd, NULL, 0, 0, width, height,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_FRAMECHANGED);
    typephp_win_sync_bounds(w);
}

void webview_set_html(webview_t *w, const char *html) {
    if (w == NULL || html == NULL) return;
    char *injected = webview_inject_csp(html, w->csp);
    if (injected == NULL) return;
    if (!w->ready || !w->webview2) {
        w->pending_html = injected;
    } else {
        std::wstring wide = typephp_utf8_to_wide(injected);
        w->webview2->NavigateToString(wide.c_str());
    }
    free(injected);
}

void webview_navigate(webview_t *w, const char *url) {
    if (w == NULL || url == NULL || !w->ready || !w->webview2) return;
    std::wstring wide = typephp_utf8_to_wide(url);
    w->webview2->Navigate(wide.c_str());
}

void webview_set_csp(webview_t *w, const char *csp) {
    if (w == NULL) return;
    free(w->csp);
    w->csp = (csp != NULL && csp[0] != '\0') ? _strdup(csp) : NULL;
}

void webview_set_init_script(webview_t *w, const char *js) {
    if (w == NULL || js == NULL || js[0] == '\0') return;
    w->init_scripts.push_back(std::string(js));
    if (w->ready && w->webview2) {
        std::wstring script = typephp_utf8_to_wide(js);
        w->webview2->AddScriptToExecuteOnDocumentCreated(script.c_str(), nullptr);
    }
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
    return w && PostMessageW(w->hwnd, TYPEPHP_WM_DISPATCH, 0, 0);
}

void webview_close(webview_t *w, int force) {
    if (w == NULL || w->hwnd == NULL) return;
    if (force && w->running) webview_quit(w);
    else if (force) webview_hide(w);
    else PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
}

void webview_set_position(webview_t *w, int x, int y) {
    if (w != NULL && w->hwnd != NULL) {
        SetWindowPos(w->hwnd, NULL, x, y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER);
    }
}

void webview_center(webview_t *w) {
    if (w == NULL || w->hwnd == NULL) return;
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    HMONITOR monitor = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(monitor, &mi)) {
        RECT rc;
        GetWindowRect(w->hwnd, &rc);
        int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - (rc.right - rc.left)) / 2;
        int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - (rc.bottom - rc.top)) / 2;
        SetWindowPos(w->hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
}

void webview_maximize(webview_t *w) {
    if (w != NULL && w->hwnd != NULL) ShowWindow(w->hwnd, SW_MAXIMIZE);
}

void webview_minimize(webview_t *w) {
    if (w != NULL && w->hwnd != NULL) ShowWindow(w->hwnd, SW_MINIMIZE);
}

void webview_fullscreen(webview_t *w, int on) {
    if (w == NULL || w->hwnd == NULL) return;
    if (on) {
        if (!w->savedBounds) {
            GetWindowRect(w->hwnd, &w->savedRect);
            w->savedStyle = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
            w->savedBounds = true;
        }
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongPtrW(w->hwnd, GWL_STYLE,
                          (w->savedStyle & ~(WS_CAPTION | WS_THICKFRAME)) | WS_POPUP);
        SetWindowPos(w->hwnd, HWND_TOPMOST,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else if (w->savedBounds) {
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, w->savedStyle);
        SetWindowPos(w->hwnd, HWND_NOTOPMOST,
                     w->savedRect.left, w->savedRect.top,
                     w->savedRect.right - w->savedRect.left,
                     w->savedRect.bottom - w->savedRect.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        w->savedBounds = false;
    }
    typephp_win_sync_bounds(w);
}

void webview_focus(webview_t *w) {
    if (w != NULL && w->hwnd != NULL) {
        ShowWindow(w->hwnd, SW_RESTORE);
        SetForegroundWindow(w->hwnd);
    }
}

void webview_hide(webview_t *w) {
    if (w != NULL && w->hwnd != NULL) {
        ShowWindow(w->hwnd, SW_HIDE);
    }
}

void webview_dialog_open(webview_t *w, const char *title, const char *default_dir,
                         const char *filters_json, int multiple,
                         webview_dialog_cb cb, void *userdata) {
    if (w == NULL || w->hwnd == NULL) return;
    wchar_t file[MAX_PATH * 8] = {0};
    std::wstring filter = typephp_filter_from_json(filters_json);
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = w->hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 8;
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST
        | (multiple ? OFN_ALLOWMULTISELECT : 0);
    std::wstring dir = typephp_utf8_to_wide(default_dir);
    if (default_dir != NULL && default_dir[0] != '\0') {
        ofn.lpstrInitialDir = dir.c_str();
    }
    BOOL ok = GetOpenFileNameW(&ofn);
    std::string json = "{\"canceled\":true,\"paths\":[]}";
    if (ok) {
        std::string paths;
        std::wstring first;
        const wchar_t *p = file;
        if (multiple && p[wcslen(p) + 1] != L'\0') {
            /* Directory followed by NUL-separated file names. */
            std::wstring dir = p;
            p += wcslen(p) + 1;
            while (*p != L'\0') {
                std::wstring full = dir + L"\\" + p;
                std::string escaped = typephp_json_escape(typephp_wide_to_utf8(full.c_str()));
                if (first.empty()) first = full;
                if (!paths.empty()) paths += ',';
                paths += '"' + escaped + '"';
                p += wcslen(p) + 1;
            }
        } else {
            first = p;
            paths = '"' + typephp_json_escape(typephp_wide_to_utf8(p)) + '"';
        }
        json = "{\"canceled\":false,\"paths\":[" + paths + "]";
        if (!multiple) {
            json += ",\"path\":\"" + typephp_json_escape(typephp_wide_to_utf8(first.c_str())) + "\"";
        }
        json += '}';
    }
    (void)title;
    typephp_finish_dialog(w, json.c_str(), cb, userdata);
}

void webview_dialog_select_dir(webview_t *w, const char *title,
                               const char *default_dir,
                               webview_dialog_cb cb, void *userdata) {
    if (w == NULL || w->hwnd == NULL) return;
    IFileDialog *dialog = NULL;
    IShellItem *item = NULL;
    PWSTR selected = NULL;
    std::string json = "{\"canceled\":true,\"paths\":[]}";
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, NULL,
                                   CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        if (title != NULL && title[0] != '\0') {
            std::wstring t = typephp_utf8_to_wide(title);
            dialog->SetTitle(t.c_str());
        }
        if (default_dir != NULL && default_dir[0] != '\0') {
            std::wstring dir = typephp_utf8_to_wide(default_dir);
            IShellItem *start = NULL;
            if (SUCCEEDED(SHCreateItemFromParsingName(dir.c_str(), NULL,
                                                      IID_PPV_ARGS(&start)))) {
                dialog->SetFolder(start);
                start->Release();
            }
        }
        if (SUCCEEDED(dialog->Show(w->hwnd)) && SUCCEEDED(dialog->GetResult(&item))) {
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &selected))) {
                std::string escaped = typephp_json_escape(typephp_wide_to_utf8(selected));
                json = "{\"canceled\":false,\"paths\":[\"" + escaped
                    + "\"],\"path\":\"" + escaped + "\"}";
            }
        }
    }
    if (selected != NULL) CoTaskMemFree(selected);
    if (item != NULL) item->Release();
    if (dialog != NULL) dialog->Release();
    typephp_finish_dialog(w, json.c_str(), cb, userdata);
}

void webview_dialog_save(webview_t *w, const char *title, const char *default_path,
                         const char *filters_json,
                         webview_dialog_cb cb, void *userdata) {
    if (w == NULL || w->hwnd == NULL) return;
    wchar_t file[MAX_PATH * 4] = {0};
    if (default_path != NULL && default_path[0] != '\0') {
        std::wstring def = typephp_utf8_to_wide(default_path);
        wcsncpy_s(file, MAX_PATH * 4, def.c_str(), _TRUNCATE);
    }
    std::wstring filter = typephp_filter_from_json(filters_json);
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = w->hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 4;
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
    BOOL ok = GetSaveFileNameW(&ofn);
    std::string json = "{\"canceled\":true,\"paths\":[]}";
    if (ok) {
        std::string escaped = typephp_json_escape(typephp_wide_to_utf8(file));
        json = "{\"canceled\":false,\"paths\":[\"" + escaped + "\"],\"path\":\""
            + escaped + "\"}";
    }
    (void)title;
    typephp_finish_dialog(w, json.c_str(), cb, userdata);
}

void webview_dialog_message(webview_t *w, const char *title, const char *message, int kind) {
    if (w == NULL || w->hwnd == NULL) return;
    UINT type = MB_OK | MB_ICONINFORMATION;
    if (kind == 1) type = MB_OK | MB_ICONWARNING;
    else if (kind == 2) type = MB_OK | MB_ICONERROR;
    MessageBoxW(w->hwnd, typephp_utf8_to_wide(message).c_str(),
                typephp_utf8_to_wide(title != NULL ? title : webview_app.name.c_str()).c_str(), type);
    webview_emit(w, "dialog_result", "{\"canceled\":false,\"confirmed\":true}");
}

void webview_dialog_confirm(webview_t *w, const char *title, const char *message,
                            webview_dialog_cb cb, void *userdata) {
    if (w == NULL || w->hwnd == NULL) return;
    int result = MessageBoxW(w->hwnd, typephp_utf8_to_wide(message).c_str(),
                             typephp_utf8_to_wide(title != NULL ? title : webview_app.name.c_str()).c_str(),
                             MB_OKCANCEL | MB_ICONQUESTION);
    bool ok = result == IDOK;
    std::string json = std::string("{\"canceled\":") + (ok ? "false" : "true")
        + ",\"confirmed\":" + (ok ? "true" : "false") + "}";
    typephp_finish_dialog(w, json.c_str(), cb, userdata);
}

void webview_tray_set_icon(webview_t *w, const unsigned char *icon_data, size_t icon_len) {
    if (w == NULL) return;
    HICON icon = typephp_icon_from_ico_bytes(icon_data, icon_len);
    if (icon == NULL) return;
    if (w->trayData.hIcon != NULL) DestroyIcon(w->trayData.hIcon);
    w->trayData.hIcon = icon;
    if (w->trayAdded) {
        NOTIFYICONDATAW update = w->trayData;
        update.uFlags = NIF_ICON;
        Shell_NotifyIconW(NIM_MODIFY, &update);
    }
}

void webview_tray_set_tooltip(webview_t *w, const char *tooltip) {
    if (w == NULL) return;
    std::wstring tip = typephp_utf8_to_wide(
        tooltip != NULL && tooltip[0] != '\0' ? tooltip : webview_app.name.c_str());
    wcsncpy_s(w->trayData.szTip, tip.c_str(), _TRUNCATE);
    if (w->trayAdded) {
        NOTIFYICONDATAW update = w->trayData;
        update.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &update);
    }
}

void webview_tray_set_menu(webview_t *w, const char *menu_json) {
    if (w == NULL) return;
    if (w->trayMenu != NULL) {
        DestroyMenu(w->trayMenu);
        w->trayMenu = NULL;
    }
    w->menuItems = webview_parse_tray_menu(menu_json);
    if (w->menuItems.empty()) return;
    HMENU menu = CreatePopupMenu();
    if (menu == NULL) return;
    for (size_t i = 0; i < w->menuItems.size(); ++i) {
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(TYPEPHP_WM_TRAY_MENU + i),
                    typephp_utf8_to_wide(w->menuItems[i].label.c_str()).c_str());
    }
    w->trayMenu = menu;
}

void webview_tray_show(webview_t *w) {
    if (w == NULL) return;
    if (w->trayData.szTip[0] == L'\0') {
        wcsncpy_s(w->trayData.szTip, typephp_utf8_to_wide(webview_app.name.c_str()).c_str(), _TRUNCATE);
    }
    w->trayData.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    Shell_NotifyIconW(w->trayAdded ? NIM_MODIFY : NIM_ADD, &w->trayData);
    w->trayAdded = true;
}

void webview_tray_hide(webview_t *w) {
    if (w == NULL || !w->trayAdded) return;
    Shell_NotifyIconW(NIM_DELETE, &w->trayData);
    w->trayAdded = false;
}

void webview_on_tray_event(webview_t *w, webview_tray_cb cb, void *userdata) {
    if (w == NULL) return;
    w->tray_cb = cb;
    w->tray_userdata = userdata;
}

int webview_clipboard_read(webview_t *w, char **out_text) {
    if (out_text == NULL) return 0;
    *out_text = NULL;
    if (!OpenClipboard(w != NULL ? w->hwnd : NULL)) return 0;
    HGLOBAL hg = GetClipboardData(CF_UNICODETEXT);
    if (hg == NULL) {
        CloseClipboard();
        return 0;
    }
    LPWSTR wide = static_cast<LPWSTR>(GlobalLock(hg));
    if (wide == NULL) {
        CloseClipboard();
        return 0;
    }
    std::string utf8 = typephp_wide_to_utf8(wide);
    GlobalUnlock(hg);
    CloseClipboard();
    *out_text = _strdup(utf8.c_str());
    return *out_text != NULL ? 1 : 0;
}

void webview_clipboard_write(webview_t *w, const char *text) {
    std::wstring wide = typephp_utf8_to_wide(text != NULL ? text : "");
    if (!OpenClipboard(w != NULL ? w->hwnd : NULL)) return;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
    if (hg != NULL) {
        LPWSTR dest = static_cast<LPWSTR>(GlobalLock(hg));
        if (dest != NULL) {
            memcpy(dest, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(hg);
            if (SetClipboardData(CF_UNICODETEXT, hg) == NULL) {
                GlobalFree(hg);
            }
        } else {
            GlobalFree(hg);
        }
    }
    CloseClipboard();
}

void webview_notify(webview_t *w, const char *title, const char *message) {
    if (w == NULL) return;
    if (!w->trayAdded) webview_tray_show(w);
    NOTIFYICONDATAW info = w->trayData;
    std::wstring nsTitle = typephp_utf8_to_wide(
        title != NULL && title[0] != '\0' ? title : webview_app.name.c_str());
    std::wstring nsMessage = typephp_utf8_to_wide(message != NULL ? message : "");
    wcsncpy_s(info.szInfoTitle, nsTitle.c_str(), _TRUNCATE);
    wcsncpy_s(info.szInfo, nsMessage.c_str(), _TRUNCATE);
    info.uFlags = NIF_INFO;
    info.dwInfoFlags = NIIF_INFO;
    info.uTimeout = 5000;
    Shell_NotifyIconW(NIM_MODIFY, &info);
}

void webview_bind(webview_t *w, const char *name,
                  webview_handler_t handler, void *userdata) {
    if (w == NULL || name == NULL) return;
    free(w->bind_name);
    w->bind_name = _strdup(name);
    w->handler = handler;
    w->userdata = userdata;
}

void webview_eval(webview_t *w, const char *js) {
    if (w == NULL || js == NULL || w->hwnd == NULL) return;
    if (GetCurrentThreadId() == GetWindowThreadProcessId(w->hwnd, NULL)) {
        typephp_win_eval_now(w, js);
        return;
    }
    std::string *copy = new (std::nothrow) std::string(js);
    if (copy == NULL) return;
    if (!PostMessageW(w->hwnd, TYPEPHP_WM_EVAL, 0, reinterpret_cast<LPARAM>(copy))) {
        delete copy;
    }
}

void webview_run(webview_t *w) {
    if (w == NULL || w->hwnd == NULL) return;
    w->running = true;
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    w->running = false;
}

void webview_quit(webview_t *w) {
    if (w && w->ui_thread != GetCurrentThreadId()) {
        PostThreadMessageW(w->ui_thread, WM_QUIT, 0, 0);
    } else {
        PostQuitMessage(0);
    }
}

void webview_destroy(webview_t *w) {
    if (w == NULL) return;
    webview_shortcut(w, 0);
    if (w->fileDrop) DragAcceptFiles(w->hwnd, FALSE);
    *w->owner = nullptr;
    if (w->trayAdded) {
        Shell_NotifyIconW(NIM_DELETE, &w->trayData);
        w->trayAdded = false;
    }
    if (w->trayData.hIcon != NULL) {
        DestroyIcon(w->trayData.hIcon);
        w->trayData.hIcon = NULL;
    }
    if (w->trayMenu != NULL) {
        DestroyMenu(w->trayMenu);
        w->trayMenu = NULL;
    }
    if (w->controller) w->controller->Close();
    w->resourceHandler.Reset();
    w->messageHandler.Reset();
    w->scriptHandler.Reset();
    w->webview2.Reset();
    w->controller.Reset();
    w->environment.Reset();
    w->envHandler.Reset();
    w->controllerHandler.Reset();
    if (w->hwnd != NULL) {
        MSG pending;
        while (PeekMessageW(&pending, w->hwnd, TYPEPHP_WM_EVAL, TYPEPHP_WM_EVAL, PM_REMOVE)) {
            if (pending.message == TYPEPHP_WM_EVAL) delete reinterpret_cast<std::string *>(pending.lParam);
        }
        SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(w->hwnd);
    }
    free(w->bind_name);
    free(w->csp);
    delete w;
    CoUninitialize();
}

/* A session-local named mutex elects the single owner. A second launch
 * restores and foregrounds the existing window instead of opening another. */
static HANDLE g_single_mutex = NULL;

int webview_single_instance_acquire(const char *id)
{
    std::string safe = webview_single_id_sanitize(id);
    std::wstring name = L"Local\\"
        + typephp_utf8_to_wide((webview_app.instance_prefix + "-" + safe).c_str());
    HANDLE mutex = CreateMutexW(NULL, TRUE, name.c_str());
    if (mutex == NULL) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        DWORD wait = WaitForSingleObject(mutex, 0);
        if (wait == WAIT_ABANDONED) {
            /* Previous owner terminated without releasing the mutex. */
            g_single_mutex = mutex;
            return 1;
        }
        CloseHandle(mutex);
        HWND existing = FindWindowW(typephp_utf8_to_wide(webview_app.window_class.c_str()).c_str(), NULL);
        if (existing != NULL) {
            if (!IsWindowVisible(existing)) ShowWindow(existing, SW_SHOW);
            ShowWindow(existing, SW_RESTORE);
            BringWindowToTop(existing);
            SetForegroundWindow(existing);
        }
        return 0;
    }
    g_single_mutex = mutex;
    return 1;
}

void webview_single_instance_release()
{
    if (g_single_mutex != NULL) {
        CloseHandle(g_single_mutex);
        g_single_mutex = NULL;
    }
}
