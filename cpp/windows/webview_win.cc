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
#include <wrl.h>
#include <WebView2.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::ClassicCom;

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

struct webview {
    HWND hwnd;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview2;
    ComPtr<IUnknown> messageHandler;
    ComPtr<IUnknown> scriptHandler;
    ComPtr<IUnknown> envHandler;
    ComPtr<IUnknown> controllerHandler;
    char *bind_name;
    webview_handler_t handler;
    void *userdata;
    bool ready;
    bool debug;
    std::string pending_html;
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
    explicit TypePHPMessageHandler(webview_t *w) : w_(w) {}

    HRESULT STDMETHODCALLTYPE Invoke(
        ICoreWebView2 *sender, ICoreWebView2WebMessageReceivedEventArgs *args) override {
        (void)sender;
        LPWSTR message = NULL;
        HRESULT hr = args->TryGetWebMessageAsString(&message);
        if (SUCCEEDED(hr) && message != NULL) {
            std::string json = typephp_wide_to_utf8(message);
            CoTaskMemFree(message);
            if (!json.empty() && w_ != NULL && w_->handler != NULL) {
                w_->handler(json.c_str(), w_->userdata);
            }
        }
        return S_OK;
    }
private:
    webview_t *w_;
};

class TypePHPDocumentReadyHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler> {
public:
    explicit TypePHPDocumentReadyHandler(webview_t *w) : w_(w) {}

    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, LPCWSTR scriptId) override {
        (void)scriptId;
        if (FAILED(result) || w_ == NULL || !w_->webview2) {
            return result;
        }
        w_->ready = true;
        if (!w_->pending_html.empty()) {
            std::wstring html = typephp_utf8_to_wide(w_->pending_html.c_str());
            w_->webview2->NavigateToString(html.c_str());
            w_->pending_html.clear();
        }
        return S_OK;
    }
private:
    webview_t *w_;
};

class TypePHPControllerHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
public:
    explicit TypePHPControllerHandler(webview_t *w) : w_(w) {}

    HRESULT STDMETHODCALLTYPE Invoke(
        HRESULT result, ICoreWebView2Controller *controller) override {
        if (FAILED(result) || controller == NULL) {
            fprintf(stderr, "WEBVIEW2_CONTROLLER_FAILED=0x%08lx\n", (unsigned long)result);
            return FAILED(result) ? result : E_FAIL;
        }
        w_->controller = controller;
        ComPtr<ICoreWebView2> webview2;
        HRESULT hr = controller->get_CoreWebView2(&webview2);
        if (FAILED(hr)) {
            return hr;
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
            return hr;
        }
        w_->messageHandler = mh;

        // Register the bridge before any HTML is loaded; the callback marks
        // readiness and flushes the HTML passed to webview_set_html().
        std::wstring js = typephp_utf8_to_wide(TYPEPHP_WEBVIEW_BRIDGE_JS);
        ComPtr<TypePHPDocumentReadyHandler> dh = Make<TypePHPDocumentReadyHandler>(w_);
        hr = webview2->AddScriptToExecuteOnDocumentCreated(js.c_str(), dh.Get());
        if (FAILED(hr)) {
            return hr;
        }
        w_->scriptHandler = dh;
        typephp_win_sync_bounds(w_);
        return S_OK;
    }
private:
    webview_t *w_;
};

class TypePHPEnvironmentHandler : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
public:
    explicit TypePHPEnvironmentHandler(webview_t *w) : w_(w) {}

    HRESULT STDMETHODCALLTYPE Invoke(
        HRESULT result, ICoreWebView2Environment *environment) override {
        if (FAILED(result) || environment == NULL) {
            fprintf(stderr, "WEBVIEW2_ENV_FAILED=0x%08lx\n", (unsigned long)result);
            return FAILED(result) ? result : E_FAIL;
        }
        w_->environment = environment;
        ComPtr<TypePHPControllerHandler> ch = Make<TypePHPControllerHandler>(w_);
        w_->controllerHandler = ch;
        return environment->CreateCoreWebView2Controller(w_->hwnd, ch.Get());
    }
private:
    webview_t *w_;
};

static LRESULT CALLBACK typephp_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    webview_t *w = reinterpret_cast<webview_t *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_SIZE) {
        typephp_win_sync_bounds(w);
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

webview_t *webview_create(int debug, void *native_window) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    static const wchar_t *kClass = L"TypePHPWebView2Window";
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
        : CreateWindowExW(0, kClass, L"TypePHP FlyEnv", style,
                          CW_USEDEFAULT, CW_USEDEFAULT,
                          rect.right - rect.left, rect.bottom - rect.top,
                          NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (hwnd == NULL) {
        return NULL;
    }
    webview_t *w = new (std::nothrow) webview_t();
    if (w == NULL) {
        DestroyWindow(hwnd);
        return NULL;
    }
    memset(w, 0, sizeof(webview_t));
    w->hwnd = hwnd;
    w->debug = debug != 0;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(w));

    // Keep the WebView2 profile in %LOCALAPPDATA% rather than next to the
    // executable, which may live in a read-only or shared directory.
    wchar_t userData[MAX_PATH * 2] = {0};
    wchar_t localAppData[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
        wchar_t base[MAX_PATH] = {0};
        swprintf_s(base, L"%ls\\TypePHP", localAppData);
        CreateDirectoryW(base, NULL);
        swprintf_s(userData, L"%ls\\FlyEnvWebView2", base);
        CreateDirectoryW(userData, NULL);
    }
    ComPtr<TypePHPEnvironmentHandler> eh = Make<TypePHPEnvironmentHandler>(w);
    w->envHandler = eh;
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        NULL, userData[0] != L'\0' ? userData : NULL, NULL, eh.Get());
    if (FAILED(hr)) {
        fprintf(stderr, "WEBVIEW2_INIT_FAILED=0x%08lx\n", (unsigned long)hr);
    }
    return w;
}

void webview_set_title(webview_t *w, const char *title) {
    if (w != NULL && w->hwnd != NULL) {
        std::wstring wide = typephp_utf8_to_wide(title);
        SetWindowTextW(w->hwnd, wide.c_str());
    }
}

void webview_set_size(webview_t *w, int width, int height, int resizable) {
    if (w == NULL || w->hwnd == NULL) {
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
    if (resizable) {
        style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    } else {
        style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }
    SetWindowLongPtrW(w->hwnd, GWL_STYLE, style);
    SetWindowPos(w->hwnd, NULL, 0, 0, width, height,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_FRAMECHANGED);
    typephp_win_sync_bounds(w);
}

void webview_set_html(webview_t *w, const char *html) {
    if (w == NULL || html == NULL) {
        return;
    }
    if (!w->ready || !w->webview2) {
        w->pending_html = html;
        return;
    }
    std::wstring wide = typephp_utf8_to_wide(html);
    w->webview2->NavigateToString(wide.c_str());
}

void webview_bind(webview_t *w, const char *name,
                  webview_handler_t handler, void *userdata) {
    if (w == NULL || name == NULL) {
        return;
    }
    free(w->bind_name);
    w->bind_name = _strdup(name);
    w->handler = handler;
    w->userdata = userdata;
}

void webview_eval(webview_t *w, const char *js) {
    if (w == NULL || js == NULL || !w->ready || !w->webview2) {
        return;
    }
    std::wstring wide = typephp_utf8_to_wide(js);
    w->webview2->ExecuteScript(wide.c_str(), nullptr);
}

void webview_run(webview_t *w) {
    if (w == NULL || w->hwnd == NULL) {
        return;
    }
    ShowWindow(w->hwnd, SW_SHOW);
    UpdateWindow(w->hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void webview_quit(webview_t *w) {
    (void)w;
    PostQuitMessage(0);
}

void webview_destroy(webview_t *w) {
    if (w == NULL) {
        return;
    }
    w->messageHandler.Reset();
    w->scriptHandler.Reset();
    w->webview2.Reset();
    w->controller.Reset();
    w->environment.Reset();
    w->envHandler.Reset();
    w->controllerHandler.Reset();
    if (w->hwnd != NULL) {
        SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(w->hwnd);
    }
    free(w->bind_name);
    delete w;
    CoUninitialize();
}
