#pragma once

#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace zort {

inline constexpr UINT winui_command_message = WM_APP + 1;
inline constexpr UINT winui_file_message = WM_APP + 2;
inline constexpr UINT winui_scroll_message = WM_APP + 3;
inline constexpr UINT winui_find_next = 1000;
inline constexpr UINT winui_insert_link = 1001;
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
    void set_scroll(std::size_t top, std::size_t total, std::size_t page);
    void set_view(bool source, bool workspace_visible);
    void set_paragraph(unsigned level);
    void toggle_insert();
    void show_find(std::wstring_view query);
    void show_link();
    void show_menu(bool view);
    std::wstring find_query() const;
    std::wstring link_target() const;
    void focus();
    bool owns_focus(HWND window) const;
    bool pre_translate(const MSG& message) const;
    void close();

private:
    struct State;
    explicit WinUiShell(HWND owner);
    std::unique_ptr<State> state_;
};

}  // namespace zort
