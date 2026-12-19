#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wrl.h>
#include <WebView2.h>

#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <string>
#include <vector>


namespace {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kWindowClass[] = L"VMSoundDesktopWindow";
constexpr wchar_t kAppTitle[] = L"VM SOUND";
constexpr int kMinimumWidth = 1024;
constexpr int kMinimumHeight = 640;
constexpr UINT kSmokeFinishedMessage = WM_APP + 17;
constexpr UINT_PTR kSmokeTimer = 17;

HWND g_window = nullptr;
ComPtr<ICoreWebView2Controller> g_controller;
ComPtr<ICoreWebView2> g_webview;
EventRegistrationToken g_message_token{};
EventRegistrationToken g_navigation_token{};
std::filesystem::path g_ui_directory;
bool g_smoke_test = false;
int g_smoke_exit_code = 0;

void show_error(const wchar_t* title, HRESULT error) {
    wchar_t message[256]{};
    swprintf_s(message, L"Falha ao iniciar a interface do VM SOUND.\nCódigo: 0x%08X",
               static_cast<unsigned int>(error));
    if (g_smoke_test && IsWindow(g_window)) {
        g_smoke_exit_code = 1;
        PostMessageW(g_window, kSmokeFinishedMessage, 0, 0);
        return;
    }
    MessageBoxW(g_window, message, title, MB_OK | MB_ICONERROR);
}

std::filesystem::path executable_directory() {
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                             static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= static_cast<DWORD>(buffer.size())) return {};
    return std::filesystem::path(buffer.data()).parent_path();
}

std::filesystem::path webview_user_data_directory() {
    PWSTR local_app_data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE,
                                    nullptr, &local_app_data))) {
        return {};
    }
    std::filesystem::path result(local_app_data);
    CoTaskMemFree(local_app_data);
    result /= L"TZXOmniCore";
    result /= L"VM SOUND";
    result /= L"WebView2";
    std::error_code error;
    std::filesystem::create_directories(result, error);
    return error ? std::filesystem::path{} : result;
}

void resize_webview() {
    if (!g_controller || !g_window) return;
    RECT bounds{};
    GetClientRect(g_window, &bounds);
    g_controller->put_Bounds(bounds);
}

void initialize_webview(HWND window) {
    const auto user_data = webview_user_data_directory();
    if (user_data.empty()) {
        show_error(kAppTitle, E_ACCESSDENIED);
        return;
    }

    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, user_data.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [window](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                if (FAILED(result) || environment == nullptr) {
                    show_error(kAppTitle, FAILED(result) ? result : E_FAIL);
                    return FAILED(result) ? result : E_FAIL;
                }

                return environment->CreateCoreWebView2Controller(
                    window,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [window](HRESULT controller_result,
                                 ICoreWebView2Controller* controller) -> HRESULT {
                            if (FAILED(controller_result) || controller == nullptr) {
                                show_error(kAppTitle,
                                           FAILED(controller_result) ? controller_result : E_FAIL);
                                return FAILED(controller_result) ? controller_result : E_FAIL;
                            }

                            g_controller = controller;
                            const HRESULT get_view = controller->get_CoreWebView2(&g_webview);
                            if (FAILED(get_view) || !g_webview) {
                                show_error(kAppTitle, FAILED(get_view) ? get_view : E_FAIL);
                                return FAILED(get_view) ? get_view : E_FAIL;
                            }

                            ComPtr<ICoreWebView2Settings> settings;
                            if (SUCCEEDED(g_webview->get_Settings(&settings)) && settings) {
                                settings->put_AreDefaultContextMenusEnabled(TRUE);
                                settings->put_AreDevToolsEnabled(FALSE);
                                settings->put_IsStatusBarEnabled(FALSE);
                                settings->put_IsZoomControlEnabled(FALSE);
                            }

                            resize_webview();

                            const HRESULT message_handler = g_webview->add_WebMessageReceived(
                                Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                    [window](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                        LPWSTR message = nullptr;
                                        if (SUCCEEDED(args->TryGetWebMessageAsString(&message)) && message != nullptr) {
                                            const bool begin_drag = wcscmp(message, L"vmsound:drag") == 0;
                                            CoTaskMemFree(message);
                                            if (begin_drag) {
                                                ReleaseCapture();
                                                SendMessageW(window, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                                            }
                                        }
                                        return S_OK;
                                    }).Get(),
                                &g_message_token);
                            if (FAILED(message_handler)) return message_handler;

                            const HRESULT navigation_handler = g_webview->add_NavigationCompleted(
                                Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                    [window](ICoreWebView2* webview, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                                        BOOL navigation_succeeded = FALSE;
                                        if (FAILED(args->get_IsSuccess(&navigation_succeeded)) || !navigation_succeeded) {
                                            if (g_smoke_test) {
                                                g_smoke_exit_code = 1;
                                                PostMessageW(window, kSmokeFinishedMessage, 0, 0);
                                            }
                                            return S_OK;
                                        }

                                        static constexpr wchar_t integration_script[] = LR"JS(
                                            (() => {
                                                const bar = document.getElementById('titlebar');
                                                if (bar && !bar.dataset.nativeDragBound) {
                                                    bar.dataset.nativeDragBound = '1';
                                                    bar.addEventListener('mousedown', event => {
                                                        if (event.button === 0 && !event.target.closest('button')) {
                                                            window.chrome.webview.postMessage('vmsound:drag');
                                                        }
                                                    });
                                                }
                                                return !!(
                                                    bar &&
                                                    document.getElementById('btnInsp') &&
                                                    document.getElementById('app') &&
                                                    document.getElementById('main') &&
                                                    document.styleSheets.length > 0 &&
                                                    window.__vm &&
                                                    typeof window.__vm.play === 'function'
                                                );
                                            })();
                                        )JS";
                                        const HRESULT script_result = webview->ExecuteScript(
                                            integration_script,
                                            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                                                [window](HRESULT error, LPCWSTR result) -> HRESULT {
                                                    if (g_smoke_test) {
                                                        const bool loaded = SUCCEEDED(error) && result != nullptr &&
                                                            wcscmp(result, L"true") == 0;
                                                        g_smoke_exit_code = loaded ? 0 : 1;
                                                        PostMessageW(window, kSmokeFinishedMessage, 0, 0);
                                                    }
                                                    return S_OK;
                                                }).Get());
                                        if (FAILED(script_result) && g_smoke_test) {
                                            g_smoke_exit_code = 1;
                                            PostMessageW(window, kSmokeFinishedMessage, 0, 0);
                                        }
                                        return script_result;
                                    }).Get(),
                                &g_navigation_token);
                            if (FAILED(navigation_handler)) return navigation_handler;

                            std::error_code error;
                            const auto index = g_ui_directory / L"index.html";
                            if (!std::filesystem::is_regular_file(index, error) || error) {
                                show_error(kAppTitle, HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
                                return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
                            }

                            std::vector<wchar_t> uri(32768);
                            DWORD uri_length = static_cast<DWORD>(uri.size());
                            if (UrlCreateFromPathW(index.c_str(), uri.data(), &uri_length, 0) != S_OK) {
                                show_error(kAppTitle, E_FAIL);
                                return E_FAIL;
                            }
                            return g_webview->Navigate(uri.data());
                        }).Get());
            }).Get());

    if (FAILED(hr)) show_error(kAppTitle, hr);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_SIZE:
        resize_webview();
        return 0;
    case WM_NCLBUTTONDBLCLK:
        return 0; // Prevent the title drag region from becoming a maximize gesture.
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        limits->ptMinTrackSize.x = kMinimumWidth;
        limits->ptMinTrackSize.y = kMinimumHeight;
        return 0;
    }
    case kSmokeFinishedMessage:
        if (g_smoke_test) {
            KillTimer(window, kSmokeTimer);
            DestroyWindow(window);
            return 0;
        }
        return 0;
    case WM_TIMER:
        if (g_smoke_test && wparam == kSmokeTimer) {
            g_smoke_exit_code = 1;
            DestroyWindow(window);
            return 0;
        }
        break;
    case WM_DESTROY:
        if (g_controller) {
            g_controller->Close();
            g_controller.Reset();
            g_webview.Reset();
        }
        PostQuitMessage(g_smoke_test ? g_smoke_exit_code : 0);
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_command) {
    int argument_count = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    if (arguments != nullptr) {
        for (int i = 1; i < argument_count; ++i) {
            if (wcscmp(arguments[i], L"--smoke-test") == 0) g_smoke_test = true;
        }
        LocalFree(arguments);
    }

    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com_result)) {
        MessageBoxW(nullptr, L"Não foi possível inicializar o COM para a interface.",
                    kAppTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    const auto base = executable_directory();
    g_ui_directory = base / L"ui";

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.hInstance = instance;
    window_class.lpfnWndProc = window_proc;
    window_class.lpszClassName = kWindowClass;
    window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassExW(&window_class)) {
        CoUninitialize();
        return 1;
    }

    // Frameless native host: no duplicate minimize/maximize/close controls.
    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    RECT bounds{0, 0, 1440, 900};
    const HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitor_info{sizeof(monitor_info)};
    if (GetMonitorInfoW(monitor, &monitor_info)) {
        const int width = std::min(1440, static_cast<int>(monitor_info.rcWork.right - monitor_info.rcWork.left));
        const int height = std::min(900, static_cast<int>(monitor_info.rcWork.bottom - monitor_info.rcWork.top));
        bounds.right = width;
        bounds.bottom = height;
    }
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    const int x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;

    g_window = CreateWindowExW(0, kWindowClass, kAppTitle, style,
        x, y, width, height, nullptr, nullptr, instance, nullptr);
    if (!g_window) {
        CoUninitialize();
        return 1;
    }

    ShowWindow(g_window, g_smoke_test ? SW_SHOW : show_command);
    UpdateWindow(g_window);
    if (g_smoke_test) SetTimer(g_window, kSmokeTimer, 20000, nullptr);
    initialize_webview(g_window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    g_webview.Reset();
    g_controller.Reset();
    CoUninitialize();
    return static_cast<int>(message.wParam);
}
