#include "windows/editor_window.h"
#include "windows/resources/resource.h"
#include "windows/window_session.h"

#include <shellapi.h>
#include <objbase.h>

namespace {

constexpr wchar_t window_class[] = L"Zort.Editor";

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* editor = reinterpret_cast<zort::EditorWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return editor ? editor->dispatch(window, message, wparam, lparam) : DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    struct ComApartment {
        HRESULT status{CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)};
        ~ComApartment() { if (SUCCEEDED(status)) CoUninitialize(); }
    } apartment;

    const UINT dpi = GetDpiForSystem();
    const auto load_icon = [instance, dpi](int width, int height) {
        return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_ZORT), IMAGE_ICON,
                                             GetSystemMetricsForDpi(width, dpi), GetSystemMetricsForDpi(height, dpi),
                                             LR_SHARED));
    };
    WNDCLASSEXW wnd{};
    wnd.cbSize = sizeof(wnd);
    wnd.hInstance = instance;
    wnd.lpszClassName = window_class;
    wnd.lpfnWndProc = window_proc;
    wnd.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wnd.hIcon = load_icon(SM_CXICON, SM_CYICON);
    wnd.hIconSm = load_icon(SM_CXSMICON, SM_CYSMICON);
    if (!RegisterClassExW(&wnd)) return 1;

    const auto session = zort::read_window_session();
    zort::EditorWindow editor;
    const auto window = CreateWindowExW(0, window_class, L"Zort", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN,
                                        CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(zort::default_window_width, dpi, 96),
                                        MulDiv(zort::default_window_height, dpi, 96),
                                        nullptr, nullptr, instance, &editor);
    if (!window) return 1;

    if (session) zort::restore_window_size(window, *session);
    std::filesystem::path requested_file;
    int argc = 0;
    if (auto* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        if (argc == 2) requested_file = argv[1];
        LocalFree(argv);
    }

    editor.open_initial_document(session.value_or(zort::WindowSession{}), requested_file);

    const bool restore_maximized = session && session->maximized &&
                                   (show == SW_SHOWNORMAL || show == SW_SHOW || show == SW_SHOWDEFAULT);
    ShowWindow(window, restore_maximized ? SW_SHOWMAXIMIZED : show);
    if (restore_maximized && IsWindowVisible(window) && !IsZoomed(window) && !IsIconic(window)) {
        ShowWindow(window, SW_SHOWMAXIMIZED);
    }
    UpdateWindow(window);
    MSG msg{};
    BOOL status;
    while ((status = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (editor.pre_translate(msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return status == -1 ? 1 : static_cast<int>(msg.wParam);
}
