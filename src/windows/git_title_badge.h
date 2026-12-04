#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace zort {

inline constexpr UINT_PTR git_title_timer = 4;

enum class GitTitleState { hidden, clean, dirty, syncing };

class GitTitleBadge {
public:
    void update(HWND owner, std::wstring_view title, GitTitleState state);
    void close(HWND owner);

private:
    static LRESULT CALLBACK badge_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                       UINT_PTR id, DWORD_PTR data);
    void hide(HWND owner);
    void track_hint(HWND owner);
    void hide_hint();

    HWND window_{};
    HWND hint_{};
    std::wstring measured_title_;
    UINT measure_dpi_{};
    LONG title_width_{};
    UINT draw_dpi_{};
    GitTitleState drawn_{};
    unsigned frame_{};
    POINT position_{};
    bool animating_{};
    bool hovering_{};
    bool pressed_{};
};

}  // namespace zort
