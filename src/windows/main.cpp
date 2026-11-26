#include "windows/editor_window.h"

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

    WNDCLASSW wnd{};
    wnd.hInstance = instance;
    wnd.lpszClassName = window_class;
    wnd.lpfnWndProc = window_proc;
    wnd.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wnd.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    if (!RegisterClassW(&wnd)) return 1;

    zort::EditorWindow editor;
    const UINT dpi = GetDpiForSystem();
    const auto window = CreateWindowExW(0, window_class, L"Zort", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN,
                                        CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1180, dpi, 96), MulDiv(790, dpi, 96),
                                        nullptr, nullptr, instance, &editor);
    if (!window) return 1;

    int argc = 0;
    if (auto* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        if (argc == 2) editor.load(argv[1]);
        LocalFree(argv);
    }

    ShowWindow(window, show);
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
