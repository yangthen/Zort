#pragma once

#include <windows.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace zort {

enum class EditorTheme;

inline constexpr UINT winui_command_message = WM_APP + 1;
inline constexpr UINT winui_file_message = WM_APP + 2;
inline constexpr UINT winui_scroll_message = WM_APP + 3;
inline constexpr UINT winui_sidebar_resize_message = WM_APP + 5;
inline constexpr UINT winui_workspace_item_message = WM_APP + 7;
inline constexpr UINT winui_find_next = 1000;
inline constexpr UINT winui_accept_link = 1001;
inline constexpr UINT winui_cancel_link = 1002;
inline constexpr UINT winui_apply_language = 1003;
inline constexpr UINT winui_cancel_language = 1004;
inline constexpr UINT winui_blur_language = 1005;
inline constexpr float winui_menu_height = 34.0f;
inline constexpr float winui_scroll_width = 16.0f;

class WinUiShell {
public:
    static std::unique_ptr<WinUiShell> create(HWND owner);
    ~WinUiShell();

    void resize(RECT client, LONG sidebar, LONG scroll_left, LONG body_top);
    void set_workspace(const std::filesystem::path& path);
    void select_file(const std::filesystem::path& relative);
    std::filesystem::path take_file();
    std::pair<UINT, std::filesystem::path> take_workspace_item_command();
    void set_scroll(double position, std::size_t total, std::size_t page);
    void set_scroll_position(double position);
    void set_view(bool source, bool workspace_visible);
    void set_theme(EditorTheme theme);
    void set_paragraph(unsigned level);
    void toggle_insert();
    void show_text_colors();
    void show_find(std::wstring_view query);
    bool show_link(POINT anchor, RECT editor, std::wstring_view text, std::wstring_view address, bool focus);
    void hide_link();
    bool link_contains(POINT point) const;
    bool link_has_focus() const;
    bool open_language(float x, float y, float width, std::wstring_view value);
    void hide_language();
    bool language_open() const;
    bool language_has_focus() const;
    bool language_owns_window(HWND window) const;
    std::wstring language_value() const;
    void show_menu(bool view);
    std::wstring find_query() const;
    std::wstring link_text() const;
    std::wstring link_target() const;
    void focus();
    bool owns_window(HWND window) const;
    bool pre_translate(const MSG& message) const;
    void close();

private:
    struct State;
    explicit WinUiShell(HWND owner);
    std::unique_ptr<State> state_;
};

}  // namespace zort
