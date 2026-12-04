// app.py: native window hosting the HTML UI in WebView2, with a
// window.pywebview.api bridge so the UI runs unchanged.
#include "backend.hpp"

#include <dwmapi.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl.h>

#include "WebView2.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "WebView2LoaderStatic.lib")

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT WM_APP_REPLY = WM_APP + 1;
constexpr UINT WM_APP_PICK_FOLDER = WM_APP + 2;
const wchar_t* const HOST = L"https://ghosthunter.app/";

HWND g_hwnd = nullptr;
ComPtr<ICoreWebView2Environment> g_env;
ComPtr<ICoreWebView2Controller> g_controller;
ComPtr<ICoreWebView2> g_webview;
Backend* g_backend = nullptr;

struct PickRequest {
    std::wstring title;
    std::wstring initial_dir;
    std::optional<std::string> result;
};

std::wstring bridge_script() {
    std::string names = "[";
    for (auto& n : Backend::method_names()) names += (names.size() > 1 ? ",\"" : "\"") + n + "\"";
    names += "]";
    std::string js = R"JS(
(() => {
  if (window.pywebview) return;
  const pending = new Map();
  let nextId = 1;
  window.chrome.webview.addEventListener('message', ev => {
    const msg = ev.data;
    const entry = pending.get(msg.id);
    if (!entry) return;
    pending.delete(msg.id);
    if (msg.ok) entry.resolve(msg.result); else entry.reject(new Error(msg.error));
  });
  const api = {};
  for (const name of __NAMES__) {
    api[name] = (...args) => new Promise((resolve, reject) => {
      const id = nextId++;
      pending.set(id, { resolve, reject });
      window.chrome.webview.postMessage({ id, method: name, args });
    });
  }
  window.pywebview = { api, platform: 'native' };
  const ready = () => {
    const style = document.createElement('style');
    style.textContent = '*{-webkit-user-select:none;user-select:none}input,textarea,[contenteditable]{-webkit-user-select:text;user-select:text}';
    (document.head || document.documentElement).appendChild(style);
    document.dispatchEvent(new Event('pywebviewready'));
    window.dispatchEvent(new Event('pywebviewready'));
  };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', ready, { once: true });
  else ready();
})();
)JS";
    return util::widen(util::replace_all(js, "__NAMES__", names));
}

// Map a request path to an embedded RCDATA resource.
std::optional<std::pair<std::wstring, const wchar_t*>> resource_for_path(std::wstring path) {
    size_t q = path.find_first_of(L"?#");
    if (q != std::wstring::npos) path.resize(q);
    if (path.empty() || path == L"/" || path == L"/index.html") return std::make_pair(std::wstring(L"UI_HTML"), L"text/html; charset=utf-8");
    const std::wstring prefix = L"/fonts/";
    if (path.rfind(prefix, 0) == 0 && path.size() > prefix.size() + 4 && path.substr(path.size() - 4) == L".ttf") {
        std::wstring stem = path.substr(prefix.size(), path.size() - prefix.size() - 4);
        std::wstring name = L"FONT_";
        for (wchar_t c : stem) {
            if (c == L'-') name += L'_';
            else if (iswalnum(c)) name += static_cast<wchar_t>(towupper(c));
            else return std::nullopt;
        }
        return std::make_pair(name, L"font/ttf");
    }
    return std::nullopt;
}

void serve_resource(ICoreWebView2WebResourceRequestedEventArgs* args) {
    ComPtr<ICoreWebView2WebResourceRequest> request;
    if (FAILED(args->get_Request(&request))) return;
    LPWSTR uri_raw = nullptr;
    request->get_Uri(&uri_raw);
    std::wstring uri = uri_raw ? uri_raw : L"";
    CoTaskMemFree(uri_raw);
    std::wstring host = HOST;
    std::wstring path = uri.size() >= host.size() - 1 ? uri.substr(host.size() - 1) : L"/";

    ComPtr<ICoreWebView2WebResourceResponse> response;
    auto res = resource_for_path(path);
    std::string data = res ? config::resource_bytes(res->first.c_str()) : std::string();
    if (!res || data.empty()) {
        g_env->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
    } else {
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())));
        std::wstring headers = L"Content-Type: " + std::wstring(res->second) + L"\r\nCache-Control: no-cache";
        g_env->CreateWebResourceResponse(stream.Get(), 200, L"OK", headers.c_str(), &response);
    }
    args->put_Response(response.Get());
}

void handle_message(const std::wstring& json_text) {
    // Each call runs on its own thread, like pywebview's js_api threads.
    std::thread([json_text]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Value reply(Object{});
        try {
            Value msg = json::parse(util::narrow(json_text));
            reply.set("id", msg.get("id"));
            try {
                Value args = msg.get("args").is_array() ? msg.get("args") : Value(Array{});
                Value result = g_backend->call(msg.get("method").str(), args);
                reply.set("ok", true);
                reply.set("result", result);
            } catch (const std::exception& e) {
                reply.set("ok", false);
                reply.set("error", e.what());
            }
        } catch (...) {
            CoUninitialize();
            return;
        }
        auto* payload = new std::wstring(util::widen(reply.dump()));
        if (!PostMessageW(g_hwnd, WM_APP_REPLY, 0, reinterpret_cast<LPARAM>(payload))) delete payload;
        CoUninitialize();
    }).detach();
}

std::optional<std::string> show_folder_dialog(const PickRequest& req) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return std::nullopt;
    FILEOPENDIALOGOPTIONS opts = 0;
    dialog->GetOptions(&opts);
    dialog->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(req.title.c_str());
    ComPtr<IShellItem> folder;
    if (!req.initial_dir.empty() && SUCCEEDED(SHCreateItemFromParsingName(req.initial_dir.c_str(), nullptr, IID_PPV_ARGS(&folder))))
        dialog->SetFolder(folder.Get());
    if (FAILED(dialog->Show(g_hwnd))) return std::nullopt;
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item))) return std::nullopt;
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return std::nullopt;
    std::string out = util::narrow(path);
    CoTaskMemFree(path);
    return out;
}

bool is_internal_uri(const std::wstring& uri) {
    return uri.rfind(HOST, 0) == 0 || uri.rfind(L"about:", 0) == 0 || uri.rfind(L"data:", 0) == 0;
}

void fail_and_quit(const wchar_t* what, HRESULT hr) {
    wchar_t buf[512];
    swprintf_s(buf, L"%s (0x%08X).\n\nMicrosoft Edge WebView2 Runtime is required.\nhttps://developer.microsoft.com/microsoft-edge/webview2/", what,
               static_cast<unsigned>(hr));
    MessageBoxW(g_hwnd, buf, util::widen(config::APP_TITLE).c_str(), MB_ICONERROR);
    PostQuitMessage(1);
}

void create_webview() {
    std::string data = util::path_join(util::getenv_str("LOCALAPPDATA"), "GhostHunterPro", "WebView2");
    util::make_dirs(data);
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, util::widen(data).c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
            if (FAILED(result) || !env) {
                fail_and_quit(L"Could not start WebView2", result);
                return S_OK;
            }
            g_env = env;
            env->CreateCoreWebView2Controller(
                g_hwnd, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                    if (FAILED(result) || !controller) {
                        fail_and_quit(L"Could not create the WebView2 control", result);
                        return S_OK;
                    }
                    g_controller = controller;
                    g_controller->get_CoreWebView2(&g_webview);

                    ComPtr<ICoreWebView2Controller2> c2;
                    if (SUCCEEDED(g_controller.As(&c2))) c2->put_DefaultBackgroundColor({255, 0, 0, 0});

                    ComPtr<ICoreWebView2Settings> settings;
                    g_webview->get_Settings(&settings);
                    settings->put_AreDefaultContextMenusEnabled(FALSE);
                    settings->put_AreDevToolsEnabled(FALSE);
                    settings->put_IsStatusBarEnabled(FALSE);
                    settings->put_IsZoomControlEnabled(FALSE);
                    ComPtr<ICoreWebView2Settings3> s3;
                    if (SUCCEEDED(settings.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);

                    RECT bounds;
                    GetClientRect(g_hwnd, &bounds);
                    g_controller->put_Bounds(bounds);

                    g_webview->AddScriptToExecuteOnDocumentCreated(bridge_script().c_str(), nullptr);

                    std::wstring filter = std::wstring(HOST) + L"*";
                    g_webview->AddWebResourceRequestedFilter(filter.c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
                    g_webview->add_WebResourceRequested(
                        Callback<ICoreWebView2WebResourceRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                            serve_resource(args);
                            return S_OK;
                        }).Get(),
                        nullptr);

                    g_webview->add_WebMessageReceived(
                        Callback<ICoreWebView2WebMessageReceivedEventHandler>([](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                            LPWSTR json_raw = nullptr;
                            if (SUCCEEDED(args->get_WebMessageAsJson(&json_raw)) && json_raw) {
                                handle_message(json_raw);
                                CoTaskMemFree(json_raw);
                            }
                            return S_OK;
                        }).Get(),
                        nullptr);

                    // Links never open inside the app window: hand them to the default browser.
                    g_webview->add_NewWindowRequested(
                        Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                            LPWSTR uri = nullptr;
                            if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                                std::wstring u = uri;
                                CoTaskMemFree(uri);
                                if (u.rfind(L"http://", 0) == 0 || u.rfind(L"https://", 0) == 0) fileops::shell_open(util::narrow(u));
                            }
                            args->put_Handled(TRUE);
                            return S_OK;
                        }).Get(),
                        nullptr);
                    g_webview->add_NavigationStarting(
                        Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                            LPWSTR uri = nullptr;
                            if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                                std::wstring u = uri;
                                CoTaskMemFree(uri);
                                if (!is_internal_uri(u)) {
                                    args->put_Cancel(TRUE);
                                    if (u.rfind(L"http://", 0) == 0 || u.rfind(L"https://", 0) == 0) fileops::shell_open(util::narrow(u));
                                }
                            }
                            return S_OK;
                        }).Get(),
                        nullptr);

                    g_webview->Navigate((std::wstring(HOST) + L"index.html").c_str());
                    return S_OK;
                }).Get());
            return S_OK;
        }).Get());
    if (FAILED(hr)) fail_and_quit(L"Could not start WebView2", hr);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        if (g_controller) {
            RECT bounds;
            GetClientRect(hwnd, &bounds);
            g_controller->put_Bounds(bounds);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        UINT dpi = GetDpiForWindow(hwnd);
        if (!dpi) dpi = 96;
        info->ptMinTrackSize.x = MulDiv(980, dpi, 96);
        info->ptMinTrackSize.y = MulDiv(720, dpi, 96);
        return 0;
    }
    case WM_MOVE:
    case WM_MOVING:
        if (g_controller) g_controller->NotifyParentWindowPositionChanged();
        break;
    case WM_APP_REPLY: {
        std::unique_ptr<std::wstring> payload(reinterpret_cast<std::wstring*>(lp));
        if (g_webview) g_webview->PostWebMessageAsJson(payload->c_str());
        return 0;
    }
    case WM_APP_PICK_FOLDER: {
        auto* req = reinterpret_cast<PickRequest*>(wp);
        req->result = show_folder_dialog(*req);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;

    static Backend backend;
    g_backend = &backend;

    // Headless mode for checking results: --api-call <method> <args.json> <out.json>
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc == 5 && std::wstring(argv[1]) == L"--api-call") {
        Value out(Object{});
        try {
            Value args = json::parse(util::read_file(util::narrow(argv[3])).value_or("[]"));
            auto start = std::chrono::steady_clock::now();
            out.set("result", backend.call(util::narrow(argv[2]), args));
            out.set("ms", static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
        } catch (const std::exception& e) {
            out.set("error", e.what());
        }
        util::write_file(util::narrow(argv[4]), out.dump(2));
        ExitProcess(0);
    }
    if (argv) LocalFree(argv);

    fileops::pick_folder = [](const std::string& title, const std::string& initial_dir) -> std::optional<std::string> {
        PickRequest req{util::widen(title), util::widen(initial_dir), std::nullopt};
        SendMessageW(g_hwnd, WM_APP_PICK_FOLDER, reinterpret_cast<WPARAM>(&req), 0);
        return req.result;
    };

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = L"GhostHunterProWindow";
    RegisterClassExW(&wc);

    UINT dpi = GetDpiForSystem();
    int width = MulDiv(1280, dpi, 96), height = MulDiv(900, dpi, 96);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    width = std::min<int>(width, work.right - work.left);
    height = std::min<int>(height, work.bottom - work.top);
    int x = work.left + (work.right - work.left - width) / 2;
    int y = work.top + (work.bottom - work.top - height) / 2;

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, util::widen(config::APP_TITLE).c_str(), WS_OVERLAPPEDWINDOW, x, y, width, height, nullptr, nullptr,
                             instance, nullptr);
    if (!g_hwnd) return 1;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    create_webview();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_webview.Reset();
    g_controller.Reset();
    g_env.Reset();
    CoUninitialize();
    // Worker threads may still be running a scan; exit without unwinding them.
    ExitProcess(static_cast<UINT>(msg.wParam));
}
