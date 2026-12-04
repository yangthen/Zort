#include "windows/window_session.h"
#include "windows/workspace.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace zort {
namespace {

constexpr wchar_t settings_key[] = L"Software\\Zort";
constexpr wchar_t session_value[] = L"WindowSessionV1";
constexpr wchar_t theme_value[] = L"EditorTheme";
constexpr DWORD max_session_bytes = 256 * 1024;
constexpr int max_size_dip = 32768;

}  // namespace

EditorTheme read_editor_theme() {
    DWORD value{}, size = sizeof(value);
    const auto status = RegGetValueW(HKEY_CURRENT_USER, settings_key, theme_value, RRF_RT_REG_DWORD,
                                     nullptr, &value, &size);
    return status == ERROR_SUCCESS && value == 1 ? EditorTheme::white_jade : EditorTheme::native;
}

void save_editor_theme(EditorTheme theme) {
    const DWORD value = theme == EditorTheme::white_jade ? 1 : 0;
    HKEY key{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, settings_key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS) return;
    RegSetValueExW(key, theme_value, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
}

std::optional<WindowSession> read_window_session() {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, settings_key, session_value, RRF_RT_REG_SZ,
                     nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t) || bytes > max_session_bytes || bytes % sizeof(wchar_t) != 0) return {};

    std::wstring data(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, settings_key, session_value, RRF_RT_REG_SZ,
                     nullptr, data.data(), &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t) || bytes % sizeof(wchar_t) != 0) return {};
    data.resize(bytes / sizeof(wchar_t) - 1);
    if (data.find(L'\0') != std::wstring::npos) return {};

    WindowSession session;
    int maximized = 0;
    std::wstring workspace;
    std::wstring file;
    std::wistringstream input(std::move(data));
    if (!(input >> session.width >> session.height >> maximized >> std::quoted(workspace) >> std::quoted(file)) ||
        !(input >> std::ws).eof() || (maximized != 0 && maximized != 1) ||
        session.width <= 0 || session.height <= 0 || session.width > max_size_dip || session.height > max_size_dip) {
        return {};
    }

    session.workspace = std::move(workspace);
    session.file = std::move(file);
    if (!session.workspace.is_absolute()) session.workspace.clear();
    if (!session.file.is_absolute()) session.file.clear();
    session.maximized = maximized != 0;
    return session;
}

void save_window_session(HWND window, const std::filesystem::path& workspace, const std::filesystem::path& file,
                         bool maximized_before_minimize) {
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    const auto dpi = GetDpiForWindow(window);
    if (!dpi || !GetWindowPlacement(window, &placement)) return;
    auto normal = placement.rcNormalPosition;
    if (placement.showCmd == SW_SHOWNORMAL) {
        RECT bounds{};
        if (GetWindowRect(window, &bounds)) normal = bounds;
    }
    const auto width = MulDiv(normal.right - normal.left, 96, dpi);
    const auto height = MulDiv(normal.bottom - normal.top, 96, dpi);
    if (width <= 0 || height <= 0 || width > max_size_dip || height > max_size_dip) return;
    const bool maximized = placement.showCmd == SW_SHOWMAXIMIZED ||
                           (placement.showCmd == SW_SHOWMINIMIZED && maximized_before_minimize);

    std::wostringstream output;
    output << width << L' ' << height << L' ' << static_cast<int>(maximized) << L'\n'
           << std::quoted(workspace.native()) << L'\n'
           << std::quoted(file.native());
    const auto data = std::move(output).str();
    const auto bytes = (data.size() + 1) * sizeof(wchar_t);
    if (bytes > max_session_bytes) return;
    RegSetKeyValueW(HKEY_CURRENT_USER, settings_key, session_value, REG_SZ,
                    data.c_str(), static_cast<DWORD>(bytes));
}

void restore_window_size(HWND window, const WindowSession& session) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT bounds{};
    const auto dpi = GetDpiForWindow(window);
    if (!dpi || !GetWindowRect(window, &bounds) ||
        !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;

    const auto& work = monitor.rcWork;
    const LONG width = std::min<LONG>(work.right - work.left,
                                    MulDiv(std::max(session.width, minimum_window_width), dpi, 96));
    const LONG height = std::min<LONG>(work.bottom - work.top,
                                     MulDiv(std::max(session.height, minimum_window_height), dpi, 96));
    const auto x = std::clamp(bounds.left, work.left, work.right - width);
    const auto y = std::clamp(bounds.top, work.top, work.bottom - height);
    if (x == bounds.left && y == bounds.top && width == bounds.right - bounds.left &&
        height == bounds.bottom - bounds.top) return;
    SetWindowPos(window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

}  // namespace zort
