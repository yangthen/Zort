#pragma once

#include <windows.h>

#include <filesystem>
#include <optional>

namespace zort {

enum class EditorTheme;

inline constexpr int default_window_width = 1180;
inline constexpr int default_window_height = 790;
inline constexpr int minimum_window_width = 530;
inline constexpr int minimum_window_height = 490;

struct WindowSession {
    std::filesystem::path workspace;
    std::filesystem::path file;
    int width{default_window_width};
    int height{default_window_height};
    bool maximized{};
};

std::optional<WindowSession> read_window_session();
EditorTheme read_editor_theme();
void save_editor_theme(EditorTheme theme);
void save_window_session(HWND window, const std::filesystem::path& workspace, const std::filesystem::path& file,
                         bool maximized_before_minimize);
void restore_window_size(HWND window, const WindowSession& session);

}  // namespace zort
