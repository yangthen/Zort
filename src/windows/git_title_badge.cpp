#include "windows/git_title_badge.h"
#include "windows/workspace.h"

#include <commctrl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace zort {
namespace {

constexpr int badge_size = 16;
constexpr int badge_gap = 14;
constexpr unsigned animation_ms = 80;
constexpr unsigned spinner_steps = 8;

struct Point {
    float x;
    float y;
};

float distance_to_segment(Point p, Point from, Point to) {
    const auto dx = to.x - from.x, dy = to.y - from.y;
    const auto along = std::clamp(((p.x - from.x) * dx + (p.y - from.y) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return std::hypot(p.x - from.x - dx * along, p.y - from.y - dy * along);
}

LONG measure_caption(std::wstring_view title, UINT dpi) {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi)) return 0;
    const auto dc = CreateCompatibleDC(nullptr);
    if (!dc) return 0;
    SIZE size{};
    if (const auto font = CreateFontIndirectW(&metrics.lfCaptionFont)) {
        const auto previous = SelectObject(dc, font);
        GetTextExtentPoint32W(dc, title.data(), static_cast<int>(title.size()), &size);
        SelectObject(dc, previous);
        DeleteObject(font);
    }
    DeleteDC(dc);
    return size.cx;
}

bool draw_badge(HWND window, POINT position, LONG size, GitTitleState state, unsigned frame) {
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = size;
    bitmap.bmiHeader.biHeight = -size;
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    const auto dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    void* bits{};
    const auto surface = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!surface) { DeleteDC(dc); return false; }

    const auto color = state == GitTitleState::clean ? RGB(25, 122, 72)
                     : state == GitTitleState::dirty ? RGB(190, 42, 55) : RGB(96, 77, 160);
    const auto unit = static_cast<float>(badge_size) / static_cast<float>(size);
    const auto coverage = [unit](float distance, float radius) {
        return std::clamp(0.5f + (radius - distance) / unit, 0.0f, 1.0f);
    };
    constexpr std::array<Point, spinner_steps> dots{{
        {8, 2.5f}, {11.9f, 4.1f}, {13.5f, 8}, {11.9f, 11.9f},
        {8, 13.5f}, {4.1f, 11.9f}, {2.5f, 8}, {4.1f, 4.1f}
    }};
    auto* pixel = static_cast<std::uint32_t*>(bits);
    for (LONG y = 0; y < size; ++y) {
        for (LONG x = 0; x < size; ++x) {
            const Point sample{(static_cast<float>(x) + 0.5f) * unit, (static_cast<float>(y) + 0.5f) * unit};
            float opacity = 0;
            if (state == GitTitleState::syncing) {
                for (unsigned i = 0; i < dots.size(); ++i) {
                    const auto trail = static_cast<float>((frame + spinner_steps - i) % spinner_steps);
                    const auto distance = std::hypot(sample.x - dots[i].x, sample.y - dots[i].y);
                    opacity = std::max(opacity, coverage(distance, 1.22f) * (1.0f - trail * 0.112f));
                }
            } else if (state == GitTitleState::clean) {
                opacity = coverage(std::min(distance_to_segment(sample, {3.1f, 8.1f}, {6.4f, 11.4f}),
                                            distance_to_segment(sample, {6.4f, 11.4f}, {12.9f, 4.5f})), 1.05f);
            } else {
                opacity = coverage(std::min(distance_to_segment(sample, {4.35f, 4.35f}, {11.65f, 11.65f}),
                                            distance_to_segment(sample, {11.65f, 4.35f}, {4.35f, 11.65f})), 1.0f);
            }
            // A nearly transparent backing keeps the whole icon rectangle clickable.
            const auto alpha = std::max(1u, static_cast<std::uint32_t>(std::lround(opacity * 255.0f)));
            *pixel++ = (alpha << 24) | ((GetRValue(color) * alpha / 255) << 16) |
                        ((GetGValue(color) * alpha / 255) << 8) | (GetBValue(color) * alpha / 255);
        }
    }

    const auto previous = SelectObject(dc, surface);
    SIZE extent{size, size};
    POINT origin{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    const bool presented = UpdateLayeredWindow(window, nullptr, &position, &extent, dc, &origin, 0, &blend, ULW_ALPHA) != FALSE;
    SelectObject(dc, previous);
    DeleteObject(surface);
    DeleteDC(dc);
    return presented;
}

}  // namespace

LRESULT CALLBACK GitTitleBadge::badge_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                          UINT_PTR id, DWORD_PTR data) {
    auto& badge = *reinterpret_cast<GitTitleBadge*>(data);
    const auto owner = GetWindow(window, GW_OWNER);
    const bool clickable = badge.drawn_ == GitTitleState::clean || badge.drawn_ == GitTitleState::dirty;
    switch (message) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return clickable ? HTCLIENT : HTTRANSPARENT;
    case WM_SETCURSOR:
        if (clickable) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        break;
    case WM_MOUSEMOVE:
        if (clickable && !badge.hovering_) badge.track_hint(owner);
        break;
    case WM_LBUTTONDOWN:
        badge.pressed_ = clickable;
        return 0;
    case WM_LBUTTONUP:
        if (badge.pressed_ && clickable) {
            badge.hide_hint();
            PostMessageW(owner, WM_COMMAND, sync_git, 0);
        }
        return 0;
    case WM_MOUSELEAVE: badge.hide_hint(); break;
    case WM_NCDESTROY: RemoveWindowSubclass(window, badge_proc, id); break;
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

void GitTitleBadge::track_hint(HWND owner) {
    const auto dpi = GetDpiForWindow(owner);
    RECT bounds{};
    if (!dpi || !GetWindowRect(window_, &bounds)) return;
    TOOLINFOW tool{sizeof(tool)};
    tool.hwnd = window_;
    tool.uId = 1;
    if (!hint_) {
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
        if (!InitCommonControlsEx(&controls)) return;
        hint_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
                                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX | TTS_NOANIMATE | TTS_NOFADE,
                                0, 0, 0, 0, window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hint_) return;
        tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
        static wchar_t text[] = L"同步";
        tool.lpszText = text;
        if (!SendMessageW(hint_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool))) {
            DestroyWindow(hint_);
            hint_ = nullptr;
            return;
        }
    }
    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
    if (!TrackMouseEvent(&track)) return;
    hovering_ = true;
    SendMessageW(hint_, TTM_TRACKPOSITION, 0, MAKELPARAM(bounds.right + MulDiv(6, dpi, 96), bounds.top));
    SendMessageW(hint_, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
}

void GitTitleBadge::hide_hint() {
    if (hint_ && hovering_) {
        TOOLINFOW tool{sizeof(tool)};
        tool.hwnd = window_;
        tool.uId = 1;
        SendMessageW(hint_, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
    }
    hovering_ = false;
    pressed_ = false;
}

void GitTitleBadge::hide(HWND owner) {
    hide_hint();
    if (animating_) {
        KillTimer(owner, git_title_timer);
        animating_ = false;
    }
    if (window_ && IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
}

void GitTitleBadge::close(HWND owner) {
    hide(owner);
    if (hint_) {
        DestroyWindow(hint_);
        hint_ = nullptr;
    }
    if (window_) {
        DestroyWindow(window_);
        window_ = nullptr;
    }
}

void GitTitleBadge::update(HWND owner, std::wstring_view title, GitTitleState state) {
    if (state == GitTitleState::hidden || !IsWindowVisible(owner) || IsIconic(owner)) { hide(owner); return; }

    const auto dpi = GetDpiForWindow(owner);
    if (!dpi) { hide(owner); return; }
    TITLEBARINFOEX info{};
    info.cbSize = sizeof(info);
    SendMessageW(owner, WM_GETTITLEBARINFOEX, 0, reinterpret_cast<LPARAM>(&info));
    const auto& caption = info.rcTitleBar;
    if (measure_dpi_ != dpi || measured_title_ != title) {
        title_width_ = measure_caption(title, dpi);
        measure_dpi_ = dpi;
        measured_title_ = title;
    }
    const auto size = MulDiv(badge_size, dpi, 96);
    const POINT position{caption.left + title_width_ + MulDiv(badge_gap, dpi, 96),
                         caption.top + (caption.bottom - caption.top - size) / 2};
    auto right = caption.right;
    for (int button = 2; button <= CCHILDREN_TITLEBAR; ++button) {
        const auto& bounds = info.rgrect[button];
        if (bounds.right > bounds.left) right = std::min(right, bounds.left);
    }
    if (!title_width_ || caption.bottom - caption.top < size || position.x + size >= right) { hide(owner); return; }

    if (!window_) {
        // A small owned window lets DWM keep the original caption, including its native hit targets.
        window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            L"STATIC", nullptr, WS_POPUP, 0, 0, size, size, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window_) return;
        if (!SetWindowSubclass(window_, badge_proc, 1, reinterpret_cast<DWORD_PTR>(this))) {
            DestroyWindow(window_);
            window_ = nullptr;
            return;
        }
    }

    const auto frame = state == GitTitleState::syncing
        ? static_cast<unsigned>(GetTickCount64() / animation_ms % spinner_steps) : 0u;
    if (state != drawn_ || dpi != draw_dpi_ || frame != frame_) {
        if (state == GitTitleState::syncing) hide_hint();
        if (!draw_badge(window_, position, size, state, frame)) { hide(owner); return; }
        if (state != drawn_) {
            SetWindowTextW(window_, state == GitTitleState::syncing ? L"Git 正在同步"
                         : state == GitTitleState::clean ? L"Git 仓库干净" : L"Git 仓库有未提交内容或错误");
        }
        drawn_ = state;
        draw_dpi_ = dpi;
        frame_ = frame;
        position_ = position;
    }
    if (!IsWindowVisible(window_) || position.x != position_.x || position.y != position_.y) {
        hide_hint();
        SetWindowPos(window_, nullptr, position.x, position.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        position_ = position;
    }

    if (state == GitTitleState::syncing && !animating_) {
        animating_ = SetTimer(owner, git_title_timer, animation_ms, nullptr) != 0;
    } else if (state != GitTitleState::syncing && animating_) {
        KillTimer(owner, git_title_timer);
        animating_ = false;
    }
}

}  // namespace zort
