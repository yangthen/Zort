#include "windows/editor_window.h"
#include "windows/window_session.h"

#include <imm.h>
#include <windowsx.h>
#include <wrl/implements.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

namespace zort {
namespace {

constexpr float row_height = 38.0f;
constexpr float document_padding_top = 10.0f;
constexpr float page_margin = 76.0f;
constexpr float sidebar_minimum_window_width = 620.0f;
constexpr float language_popup_gap = 8.0f;
constexpr float code_first_row_extra = 4.0f;
constexpr UINT_PTR blink_timer = 1;
constexpr UINT_PTR repair_timer = 2;
constexpr UINT_PTR wheel_scroll_timer = 5;
constexpr float wheel_scroll_duration_ms = 145.0f;
#ifdef ZORT_WINUI
constexpr UINT_PTR link_hover_timer = 3;
#endif

constexpr D2D1_COLOR_F paper{editor_paper_rgb[0] / 255.0f, editor_paper_rgb[1] / 255.0f,
                            editor_paper_rgb[2] / 255.0f, 1};
constexpr D2D1_COLOR_F ink{0.107f, 0.133f, 0.168f, 1};
constexpr float code_gray = 247.0f / 255.0f;
constexpr float code_corner_radius = 8.0f;
constexpr D2D1_COLOR_F code_paper{code_gray, code_gray, code_gray, 1};
constexpr D2D1_COLOR_F inline_code_paper{0.917f, 0.908f, 0.957f, 1};
constexpr D2D1_COLOR_F select_paper{0.785f, 0.862f, 0.947f, 1};
constexpr D2D1_COLOR_F caret_ink{0.065f, 0.320f, 0.450f, 1};

bool control() { return (GetKeyState(VK_CONTROL) & 0x8000) != 0; }
bool shift() { return (GetKeyState(VK_SHIFT) & 0x8000) != 0; }
bool is_fence(RowKind kind) { return kind == RowKind::fence_open || kind == RowKind::fence_close; }

float clamp_sidebar_width(float desired, float window_width) {
    return std::clamp(desired, 174.0f, std::min(window_width / 2.0f, window_width - 400.0f));
}

UINT32 narrow(std::size_t value) { return static_cast<UINT32>(value); }

class ImageBox final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDWriteInlineObject> {
public:
    ImageBox(float width, float height) : width_(width), height_(height) {}

    HRESULT STDMETHODCALLTYPE Draw(void*, IDWriteTextRenderer*, FLOAT, FLOAT, BOOL, BOOL, IUnknown*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* metrics) override {
        *metrics = {width_, height_, height_, FALSE};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* metrics) override {
        *metrics = {};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before, DWRITE_BREAK_CONDITION* after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    float width_;
    float height_;
};

std::vector<D2D1_RECT_F> measure_inline_code(IDWriteTextLayout* layout, std::span<const Run> runs) {
    std::vector<D2D1_RECT_F> bounds;
    if (!layout) return bounds;
    const auto append = [&bounds](const DWRITE_HIT_TEST_METRICS& hit) {
        if (hit.width > 0.0f && hit.height > 0.0f) {
            bounds.push_back(D2D1::RectF(hit.left - 2.0f, hit.top - 1.0f,
                                         hit.left + hit.width + 2.0f, hit.top + hit.height + 1.0f));
        }
    };
    for (std::size_t index = 0; index < runs.size();) {
        const auto& first = runs[index++];
        if (!(first.style & monospace)) continue;
        auto end = first.start + first.length;
        while (index < runs.size() && (runs[index].style & monospace) && runs[index].start == end) {
            end += runs[index++].length;
        }
        const auto start = narrow(first.start);
        const auto length = narrow(end - first.start);
        DWRITE_HIT_TEST_METRICS hits[4]{};
        UINT32 count{};
        if (SUCCEEDED(layout->HitTestTextRange(start, length, 0, 0, hits, narrow(std::size(hits)), &count))) {
            for (UINT32 i = 0; i < count; ++i) append(hits[i]);
        } else if (count > std::size(hits)) {
            std::vector<DWRITE_HIT_TEST_METRICS> regions(count);
            if (SUCCEEDED(layout->HitTestTextRange(start, length, 0, 0, regions.data(), count, &count))) {
                for (UINT32 i = 0; i < count; ++i) append(regions[i]);
            }
        }
    }
    return bounds;
}

void paint_inline_code(const Canvas& canvas, std::span<const D2D1_RECT_F> bounds, float x, float y) {
    if (bounds.empty()) return;
    const auto context = canvas.context();
    const auto brush = canvas.brush(inline_code_paper);
    for (const auto& rect : bounds) {
        const auto placed = D2D1::RectF(x + rect.left, y + rect.top, x + rect.right, y + rect.bottom);
        context->FillRoundedRectangle(D2D1::RoundedRect(placed, 4.0f, 4.0f), brush);
    }
}

int scroll_int(std::size_t value) {
    return static_cast<int>(std::min(value, static_cast<std::size_t>(std::numeric_limits<int>::max())));
}

std::size_t move_rows(std::size_t row, int delta, std::size_t max) {
    if (delta < 0) {
        const auto count = static_cast<std::size_t>(-delta);
        return row > count ? row - count : 0;
    }
    return row + std::min(max - row, static_cast<std::size_t>(delta));
}

void create_menu(HWND window) {
    const auto menu = CreateMenu();
    const auto file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, new_file, L"新建(&N)\tCtrl+N");
    AppendMenuW(file, MF_STRING, open_file, L"打开(&O)…\tCtrl+O");
    AppendMenuW(file, MF_STRING, open_folder, L"打开文件夹…\tCtrl+Shift+O");
    AppendMenuW(file, MF_STRING, refresh_folder, L"刷新工作区");
    AppendMenuW(file, MF_STRING, cleanup_images, L"清理无效图片");
    AppendMenuW(file, MF_STRING, save_file, L"保存(&S)\tCtrl+S");
    AppendMenuW(file, MF_STRING, save_as, L"另存为(&A)…\tCtrl+Shift+S");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, exit_app, L"退出(&X)");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"文件(&F)");

    const auto view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, toggle_view, L"Markdown 源码\tCtrl+Shift+M");
    AppendMenuW(view, MF_STRING, toggle_sidebar, L"显示或隐藏工作区\tCtrl+\\");
    const auto themes = CreatePopupMenu();
    AppendMenuW(themes, MF_STRING | MF_CHECKED, theme_native, L"原生");
    AppendMenuW(themes, MF_STRING, theme_white_jade, L"白玉");
    AppendMenuW(view, MF_POPUP, reinterpret_cast<UINT_PTR>(themes), L"主题");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"视图(&V)");
    SetMenu(window, menu);
}

}  // namespace

bool EditorWindow::initialize() {
    if (!canvas_.initialize()) return false;
    const auto factory = canvas_.text_factory();
    if (FAILED(factory->CreateTextFormat(paragraph_font_family, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                          paragraph_font_sizes[0], L"zh-CN", &normal_)) ||
        FAILED(factory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"zh-CN", &mono_)) ||
        FAILED(factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"zh-CN", &note_)) ||
        FAILED(factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"zh-CN", &chrome_font_)) ||
        FAILED(factory->CreateTextFormat(L"Segoe MDL2 Assets", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"en-US", &icon_font_))) return false;
    normal_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    mono_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    mono_->SetIncrementalTabStop(32.0f);
    note_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    chrome_font_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    icon_font_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    scale_ = static_cast<float>(GetDpiForWindow(window_)) / 96.0f;
    if (scale_ <= 0.0f) scale_ = 1.0f;
    tracing_ = GetEnvironmentVariableW(L"ZORT_TRACE", nullptr, 0) != 0;
    trace_presents_ = GetEnvironmentVariableW(L"ZORT_TRACE_PRESENTS", nullptr, 0) != 0;
    find_message_ = RegisterWindowMessageW(find_message_name);
#ifdef ZORT_WINUI
    winui_shell_ = WinUiShell::create(window_);
#endif
    if (using_winui_shell()) {
        SetWindowLongPtrW(window_, GWL_STYLE, GetWindowLongPtrW(window_, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_VSCROLL));
        SetWindowPos(window_, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else {
        create_menu(window_);
    }
    if (!initialize_workspace()) return false;
    set_theme(read_editor_theme());
    resize_workspace();
    saved_state_ = document_.state();
    update_title();
    return true;
}

bool EditorWindow::using_winui_shell() const {
#ifdef ZORT_WINUI
    return static_cast<bool>(winui_shell_);
#else
    return false;
#endif
}

float EditorWindow::body_top() const {
#ifdef ZORT_WINUI
    if (winui_shell_) return winui_menu_height + toolbar_height;
#endif
    return toolbar_height;
}

float EditorWindow::first_row_y() const { return body_top() + document_padding_top; }

float EditorWindow::scrolled_row_y() const { return first_row_y() - top_offset_; }

bool EditorWindow::pre_translate(MSG& message) {
    if (language_row_ && message.hwnd == language_field_) {
        if (message.message == WM_KEYDOWN && (message.wParam == VK_RETURN || message.wParam == VK_ESCAPE)) {
            const auto context = ImmGetContext(language_field_);
            const bool composing = context && ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0) > 0;
            if (context) ImmReleaseContext(language_field_, context);
            if (!composing) {
                close_language_field(message.wParam == VK_RETURN, true);
                return true;
            }
        }
        return false;
    }
#ifdef ZORT_WINUI
    if (winui_shell_ && winui_shell_->pre_translate(message)) return true;
#endif
    return find_window_ && GetAncestor(message.hwnd, GA_ROOT) == find_window_ &&
           IsDialogMessageW(find_window_, &message);
}

LRESULT EditorWindow::dispatch(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    window_ = window;
    if (find_message_ && message == find_message_) {
        const auto* state = reinterpret_cast<const FINDREPLACEW*>(lparam);
        if (state && (state->Flags & FR_DIALOGTERM)) find_window_ = nullptr;
        else if (state && (state->Flags & FR_FINDNEXT)) find_next();
        return 0;
    }
    switch (message) {
    case WM_CREATE: return initialize() ? 0 : -1;
    case WM_COMMAND:
        if (language_field_ && reinterpret_cast<HWND>(lparam) == language_field_) {
            if (HIWORD(wparam) == EN_KILLFOCUS) close_language_field(true);
        } else {
            command(LOWORD(wparam));
        }
        return 0;
    case image_ready_message:
        if (images_.collect() && !source_) {
            close_link_form(true);
            update_scroll();
            refresh();
        }
        return 0;
    case git_ready_message: process_git_results(); return 0;
#ifdef ZORT_WINUI
    case winui_command_message:
        if (wparam == winui_accept_link) { accept_link_form(); return 0; }
        if (wparam == winui_cancel_link) { close_link_form(true); return 0; }
        if (wparam == winui_apply_language || wparam == winui_cancel_language || wparam == winui_blur_language) {
            close_language_field(wparam != winui_cancel_language, wparam != winui_blur_language);
            return 0;
        }
        if (winui_shell_ && GetActiveWindow() == window_) {
            const auto focus = GetFocus();
            if (wparam || (!winui_shell_->link_has_focus() && !winui_shell_->language_has_focus() &&
                (!focus || winui_shell_->owns_window(focus)))) SetFocus(window_);
        }
        if (wparam) command(static_cast<UINT>(wparam));
        return 0;
    case winui_file_message:
        if (winui_shell_) {
            const auto chosen = winui_shell_->take_file();
            if (!chosen.empty() && !workspace_name_equal(chosen.native(), path_.native()) &&
                (!maybe_save() || !load(chosen))) sync_workspace();
            if (GetActiveWindow() == window_) SetFocus(window_);
        }
        return 0;
    case winui_workspace_item_message:
        if (winui_shell_) {
            auto [command, target] = winui_shell_->take_workspace_item_command();
            workspace_item_command(command, std::move(target));
        }
        return 0;
    case winui_scroll_message:
        if (wheel_scroll_ || top_offset_ > 0.0f || static_cast<std::size_t>(wparam) != top_) {
            close_language_field(true, language_has_focus());
            scroll_to(static_cast<std::size_t>(wparam));
        }
        return 0;
    case winui_sidebar_resize_message:
        resize_sidebar(static_cast<float>(lparam) / scale_);
        return 0;
#endif
    case WM_NOTIFY: return lparam ? tree_notify(reinterpret_cast<NMHDR*>(lparam)) : 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_WINDOWPOSCHANGED: {
        const auto result = DefWindowProcW(window_, message, wparam, lparam);
        refresh_git_badge();
        return result;
    }
    case WM_SIZE:
        close_language_field(true, language_has_focus());
        if (wparam == SIZE_MAXIMIZED) last_maximized_ = true;
        else if (wparam == SIZE_RESTORED) last_maximized_ = false;
        resize_workspace();
        scroll_to(top_);
        refresh();
        return 0;
    case WM_DPICHANGED: {
        scale_ = static_cast<float>(HIWORD(wparam)) / 96.0f;
        const auto* bounds = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(window_, nullptr, bounds->left, bounds->top, bounds->right - bounds->left,
                     bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
        resize_workspace();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        const auto size = reinterpret_cast<MINMAXINFO*>(lparam);
        const auto dpi = GetDpiForWindow(window_);
        size->ptMinTrackSize = {MulDiv(minimum_window_width, dpi ? dpi : 96, 96),
                                MulDiv(minimum_window_height, dpi ? dpi : 96, 96)};
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE) {
#ifdef ZORT_WINUI
            if (winui_shell_ && winui_shell_->language_owns_window(reinterpret_cast<HWND>(lparam))) break;
#endif
            close_language_field(true);
            close_panel();
            close_link_form();
        } else if (!displaying_git_notice_) {
            refresh_git_status(true);
        }
        break;
    case WM_SETFOCUS: {
        focused_ = true;
        caret_visible_ = true;
        const auto interval = GetCaretBlinkTime();
        if (interval && interval != INFINITE) SetTimer(window_, blink_timer, interval, nullptr);
        refresh();
        return 0;
    }
    case WM_KILLFOCUS:
        focused_ = false;
        high_surrogate_ = 0;
        KillTimer(window_, blink_timer);
        end_composition();
        refresh();
        return 0;
    case WM_TIMER:
        if (wparam == git_title_timer) { refresh_git_badge(); return 0; }
        if (wparam == wheel_scroll_timer) { tick_wheel_scroll(Clock::now()); return 0; }
#ifdef ZORT_WINUI
        if (wparam == link_hover_timer) { check_link_hover(); return 0; }
#endif
        if (wparam == blink_timer) caret_visible_ = !caret_visible_;
        if (wparam == repair_timer) KillTimer(window_, repair_timer);
        refresh();
        return 0;
#ifdef ZORT_WINUI
    case WM_SYSKEYDOWN:
        if (winui_shell_ && (wparam == 'F' || wparam == 'V') && (lparam & (1L << 29))) {
            winui_shell_->show_menu(wparam == 'V');
            return 0;
        }
        break;
#endif
    case WM_KEYDOWN:
        stop_wheel_scroll();
        close_link_form();
        pressed_link_.reset();
#ifdef ZORT_WINUI
        if (winui_shell_ && wparam == VK_F6) {
            winui_shell_->focus();
            return 0;
        }
#endif
        if (wparam != VK_RETURN) suppress_popup_return_ = false;
        if (panel_key(wparam)) return 0;
        if (key_down(wparam)) return 0;
        break;
    case WM_CHAR: character(static_cast<wchar_t>(wparam)); return 0;
    case WM_LBUTTONDOWN: {
        stop_wheel_scroll();
        const float x = static_cast<float>(GET_X_LPARAM(lparam)) / scale_;
        const float y = static_cast<float>(GET_Y_LPARAM(lparam)) / scale_;
        const auto bounds = area();
        if (!using_winui_shell() && bounds.sidebar && x >= bounds.sidebar - sidebar_grip_width && x < bounds.sidebar) {
            sidebar_drag_offset_ = bounds.sidebar - x;
            SetCapture(window_);
            return 0;
        }
        if (language_popup_at(x, y) && open_language_field()) return 0;
        if (language_has_focus()) close_language_field(true);
        SetFocus(window_);
        close_link_form();
        if (chrome_click(x, y)) return 0;
        if (y < bounds.bottom) {
            if (!shift() && !control()) {
                if (const auto link = link_at(x, y, bounds)) {
                    pressed_link_ = Position{link->row, link->pair.open};
                    link_press_point_ = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                }
            }
            const auto pos = point(x, y);
            const auto& row = layout(pos.row);
            const auto start = row_x(row, bounds);
            if (!source_ && row.projection.paragraph.kind == ParagraphKind::task && y >= visible_row_y(pos.row) &&
                y < visible_row_y(pos.row) + row_height &&
                x >= start - 25 && x < start - 5) {
                toggle_task(pos.row);
                return 0;
            }
            move(pos, shift());
            SetCapture(window_);
            dragging_ = true;
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        const POINT point_px{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        const float x = static_cast<float>(point_px.x) / scale_, y = static_cast<float>(point_px.y) / scale_;
        if (sidebar_drag_offset_) {
            resize_sidebar(x + *sidebar_drag_offset_);
            return 0;
        }
        if (dragging_ && (wparam & MK_LBUTTON)) {
            if (pressed_link_) {
                const auto dpi = GetDpiForWindow(window_);
                if (std::abs(point_px.x - link_press_point_.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
                    std::abs(point_px.y - link_press_point_.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi)) return 0;
                pressed_link_.reset();
            }
            if (y < body_top()) scroll_to(top_ > 0 ? top_ - 1 : 0);
            if (y >= area().bottom) scroll_to(top_ + 1);
            move(point(x, y), true);
        } else {
            if (chrome_hover(x, y)) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
                TrackMouseEvent(&track);
            }
#ifdef ZORT_WINUI
            if (!(wparam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) hover_link(x, y);
#endif
        }
        return 0;
    }
    case WM_MOUSELEAVE: if (hovered_) { hovered_ = 0; refresh(); } return 0;
    case WM_SETCURSOR: {
        if (LOWORD(lparam) != HTCLIENT) break;
        if (language_field_ && reinterpret_cast<HWND>(wparam) == language_field_) return FALSE;
#ifdef ZORT_WINUI
        if (winui_shell_ && winui_shell_->owns_window(reinterpret_cast<HWND>(wparam))) return FALSE;
#endif
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(window_, &cursor);
        const auto bounds = area();
        const float x = static_cast<float>(cursor.x) / scale_, y = static_cast<float>(cursor.y) / scale_;
        if (sidebar_drag_offset_ || (!using_winui_shell() && bounds.sidebar &&
            x >= bounds.sidebar - sidebar_grip_width && x < bounds.sidebar)) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return TRUE;
        }
        const auto panel = panel_bounds(bounds);
        const bool in_panel = panel_open_ && x >= panel.left && x < panel.right && y >= panel.top && y < panel.bottom;
        const bool in_chrome = in_panel || x < bounds.sidebar || x >= bounds.width || y < body_top() || y >= bounds.bottom;
        const auto clickable = !in_panel && (sidebar_control(bounds, x, y) ||
            (!dragging_ && !language_popup_at(x, y) && link_at(x, y, bounds)));
        const auto cursor_id = clickable ? IDC_HAND : in_chrome ? IDC_ARROW : IDC_IBEAM;
        SetCursor(LoadCursorW(nullptr, cursor_id));
        return TRUE;
    }
    case WM_LBUTTONUP:
        if (sidebar_drag_offset_) {
            resize_sidebar(static_cast<float>(GET_X_LPARAM(lparam)) / scale_ + *sidebar_drag_offset_);
            ReleaseCapture();
            return 0;
        }
        if (sidebar_pressed_) {
            const float x = static_cast<float>(GET_X_LPARAM(lparam)) / scale_;
            const float y = static_cast<float>(GET_Y_LPARAM(lparam)) / scale_;
            const auto pressed = sidebar_pressed_;
            sidebar_pressed_ = 0;
            ReleaseCapture();
            chrome_hover(x, y);
            refresh();
            if (sidebar_control(area(), x, y) == pressed) command(pressed);
            return 0;
        }
        if (const auto pressed = std::exchange(pressed_link_, {})) {
            const float x = static_cast<float>(GET_X_LPARAM(lparam)) / scale_;
            const float y = static_cast<float>(GET_Y_LPARAM(lparam)) / scale_;
            const auto target = link_at(x, y, area());
            ReleaseCapture();
            if (target && Position{target->row, target->pair.open} == *pressed) open_hyperlink(*target);
        } else if (dragging_) ReleaseCapture();
        dragging_ = false;
        return 0;
    case WM_CAPTURECHANGED:
        sidebar_drag_offset_.reset();
        dragging_ = false;
        pressed_link_.reset();
        if (sidebar_pressed_) {
            sidebar_pressed_ = 0;
            refresh();
        }
        return 0;
    case WM_MOUSEWHEEL: {
        if (panel_open_) return 0;
        close_link_form(true);
        close_language_field(true, language_has_focus());
        const auto delta = GET_WHEEL_DELTA_WPARAM(wparam);
        if (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) {
            stop_wheel_scroll();
            horizontal_wheel_ += delta;
            const int step = horizontal_wheel_ / WHEEL_DELTA;
            horizontal_wheel_ %= WHEEL_DELTA;
            if (step == 0) return 0;
            horizontal_ = std::max(0.0f, horizontal_ - static_cast<float>(step) * 64.0f);
            refresh();
        } else {
            UINT lines{};
            if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
            const auto per_step = lines == WHEEL_PAGESCROLL ? std::max(0.0f, area().bottom - first_row_y())
                                                          : static_cast<float>(lines) * row_height;
            animate_wheel_scroll(-static_cast<float>(delta) * per_step / WHEEL_DELTA);
        }
        return 0;
    }
    case WM_VSCROLL:
        close_language_field(true, language_has_focus());
        scroll_window(LOWORD(wparam));
        return 0;
    case WM_IME_SETCONTEXT:
        return DefWindowProcW(window_, message, wparam, lparam & ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW));
    case WM_IME_STARTCOMPOSITION: start_composition(); return 0;
    case WM_IME_COMPOSITION: read_composition(lparam); return 0;
    case WM_IME_ENDCOMPOSITION: end_composition(); return 0;
    case WM_CLOSE:
        close_link_form(true);
        close_language_field(true);
        if (maybe_save(true)) close_window();
        return 0;
    case WM_DESTROY:
        git_badge_.close(window_);
        language_row_.reset();
        if (language_field_) DestroyWindow(std::exchange(language_field_, nullptr));
        if (language_font_) DeleteObject(std::exchange(language_font_, nullptr));
        images_.stop();
        if (tree_) {
            TreeView_DeleteAllItems(tree_);
            TreeView_SetImageList(tree_, nullptr, TVSIL_NORMAL);
        }
        if (tree_icons_) ImageList_Destroy(tree_icons_);
        if (tree_font_) DeleteObject(tree_font_);
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(window_, message, wparam, lparam);
}

EditorWindow::Area EditorWindow::area() const {
    RECT size{};
    GetClientRect(window_, &size);
    const float client_width = static_cast<float>(size.right) / scale_;
#ifdef ZORT_WINUI
    if (winui_shell_) size.right = std::max(0L, size.right - static_cast<LONG>(winui_scroll_width * scale_ + .5f));
#endif
    const float width = static_cast<float>(size.right) / scale_;
    const float bottom = static_cast<float>(size.bottom) / scale_;
    const float sidebar = sidebar_open_ && width >= sidebar_minimum_window_width
        ? clamp_sidebar_width(sidebar_width_.value_or(std::min(width * .205f, 238.0f)), width) : 0;
    const float left = sidebar + page_margin;
    // The WinUI scrollbar occupies part of the right page margin.
    return {width, bottom, left, std::max(left, client_width - page_margin), sidebar,
            static_cast<UINT>(size.right), static_cast<UINT>(size.bottom)};
}

void EditorWindow::resize_sidebar(float width) {
    const auto bounds = area();
    if (!bounds.sidebar) return;
    const auto next = clamp_sidebar_width(width, bounds.width);
    if (std::lround(next * scale_) == std::lround(bounds.sidebar * scale_)) return;
    close_link_form(true);
    close_language_field(true, language_has_focus());
    sidebar_width_ = next;
    resize_workspace();
    update_scroll();
    refresh();
}

float EditorWindow::text_x(const Area& bounds) const { return bounds.left - horizontal_; }

float EditorWindow::row_advance(std::size_t row, bool request_images) {
    if (!source_) {
        const auto& line = document_.line(row);
        const auto kind = line.block.kind;
        if (kind == RowKind::fence_close) return 0.0f;
        if (kind == RowKind::fence_open && row + 1 < document_.size() &&
            document_.line(row + 1).block.kind == RowKind::code) return 0.0f;
        if (kind == RowKind::table_rule) return 4.0f;
        if (kind == RowKind::code && first_code_row(row)) return row_height + code_first_row_extra;
        if (kind == RowKind::prose && line.text.find("![") != std::string::npos) {
            return layout(row, request_images).height;
        }
    }
    return row_height;
}

float EditorWindow::visible_row_y(std::size_t row) {
    auto y = scrolled_row_y();
    for (auto index = top_; index < row; ++index) y += row_advance(index);
    return y;
}

Position EditorWindow::visual_position(Position position) const {
    if (!source_) {
        const auto kind = document_.line(position.row).block.kind;
        if (kind == RowKind::fence_close && position.row > 0) {
            --position.row;
            position.byte = document_.line(position.row).text.size();
        } else if (kind == RowKind::fence_open && position.row + 1 < document_.size()) {
            const auto& next = document_.line(position.row + 1);
            if (next.block.kind == RowKind::code) return {position.row + 1, next.block.content_begin};
        }
    }
    return position;
}

bool EditorWindow::first_code_row(std::size_t index) const {
    return index > 0 && document_.line(index - 1).block.kind == RowKind::fence_open;
}

float EditorWindow::row_text_top(const Layout& row, std::size_t index) const {
    if (row.projection.kind == RowKind::code && first_code_row(index)) return 7.0f + code_first_row_extra;
    if (row.projection.heading == 1) return 0.0f;
    if (row.projection.heading == 2) return 2.0f;
    if (row.projection.heading == 3) return 4.0f;
    return 7.0f;
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> EditorWindow::make_layout(const Projection& projection,
                                                                  std::wstring_view text) const {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> result;
    const auto format = source_ || projection.kind == RowKind::code ? mono_.Get() : normal_.Get();
    if (text.size() > std::numeric_limits<UINT32>::max() ||
        FAILED(canvas_.text_factory()->CreateTextLayout(text.empty() ? L"" : text.data(), narrow(text.size()),
                                                        format, 10000000.0f, row_height, &result))) return {};
    if (projection.heading && !text.empty()) {
        const DWRITE_TEXT_RANGE range{0, narrow(text.size())};
        result->SetFontSize(paragraph_font_sizes[projection.heading], range);
        result->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
    }
    for (const auto& run : projection.runs) {
        if (run.start + run.length > text.size()) continue;
        const DWRITE_TEXT_RANGE range{narrow(run.start), narrow(run.length)};
        if (run.style & bold) result->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
        if (run.style & italic) result->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
        if (run.style & monospace) result->SetFontFamilyName(L"Consolas", range);
        if (run.style & (underline | hyperlink)) result->SetUnderline(TRUE, range);
        if (run.style & strike) result->SetStrikethrough(TRUE, range);
    }
    if (projection.columns) result->SetIncrementalTabStop(138.0f);
    return result;
}

EditorWindow::Layout& EditorWindow::layout(std::size_t row, bool request_images) {
    const auto& line = document_.line(row);
    auto& item = cache_[row];
    const bool header = !source_ && line.block.kind == RowKind::prose && row + 1 < document_.size() &&
                        document_.line(row + 1).block.kind == RowKind::table_rule && is_pipe_row(line.text);
    bool rebuild = item.stamp != line.stamp || item.table_header != header;
    if (rebuild) {
        item.stamp = line.stamp;
        item.table_header = header;
        item.projection = project(line, source_, header);
        item.images_requested = false;
    }
    if (!item.projection.images.empty()) {
        const auto bounds = area();
        const auto width = std::clamp(bounds.right - bounds.left - 2.0f, 1.0f, 960.0f);
        const auto height = std::clamp(bounds.bottom - first_row_y() - row_height, 1.0f, 740.0f);
        rebuild = rebuild || width != item.image_width || height != item.image_height ||
                  item.image_revision != images_.revision() || (request_images && !item.images_requested);
        item.image_width = width;
        item.image_height = height;
        item.image_revision = images_.revision();
    }
    if (rebuild) {
        item.text = make_layout(item.projection, item.projection.text);
        if (header && item.text) item.text->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {0, narrow(item.projection.text.size())});
        item.height = row_height;
        item.pictures.clear();
        if (item.text && !item.projection.images.empty()) {
            const auto base = path_.empty() ? workspace_ : path_.parent_path();
            item.images_requested = request_images;
            for (const auto& image : item.projection.images) {
                const auto target = std::string_view(line.text).substr(image.target_begin, image.target_end - image.target_begin);
                auto asset = images_.get(local_image_path(target, base), window_, request_images);
                if (!asset || !image.length) continue;
                const auto width = static_cast<float>(asset->width);
                const auto height = static_cast<float>(asset->height);
                const auto scale = std::min({1.0f, item.image_width / width, item.image_height / height});
                const DWRITE_TEXT_RANGE range{narrow(image.start), narrow(image.length)};
                auto box = Microsoft::WRL::Make<ImageBox>(width * scale, height * scale);
                if (box && SUCCEEDED(item.text->SetInlineObject(box.Get(), range))) {
                    item.pictures.push_back({std::move(asset), std::move(box), range, width * scale, height * scale});
                }
            }
            if (!item.pictures.empty()) {
                item.text->SetMaxHeight(item.image_height + row_height);
                DWRITE_TEXT_METRICS metrics{};
                if (SUCCEEDED(item.text->GetMetrics(&metrics))) {
                    item.height = std::max(row_height, row_text_top(item, row) + metrics.height + 7.0f);
                }
            }
        }
        item.inline_code_bounds = measure_inline_code(item.text.Get(), item.projection.runs);
        item.clusters.clear();
        item.code_state = 0;
    }
    return item;
}

EditorWindow::CaretPoint EditorWindow::text_caret(IDWriteTextLayout* layout, std::size_t at, std::size_t length) const {
    if (!layout || !length) return {0.0f, 2.0f, 22.0f};
    float x{};
    float y{};
    DWRITE_HIT_TEST_METRICS hit{};
    const bool after = at >= length;
    if (FAILED(layout->HitTestTextPosition(narrow(after ? length - 1 : at), after, &x, &y, &hit))) {
        return {0.0f, 2.0f, 22.0f};
    }
    return {x, y, hit.height};
}

void EditorWindow::paint() {
    PAINTSTRUCT ps{};
    BeginPaint(window_, &ps);
    if (!using_winui_shell()) {
        draw_sidebar(ps.hdc, area());
        paint_document();
    }
    EndPaint(window_, &ps);
}

void EditorWindow::paint_document() {
    const auto bounds = area();
    bool submitted = false;
    const auto start_x = static_cast<UINT>(bounds.sidebar * scale_ + .5f);
    const auto winui = using_winui_shell();
    const auto start_y = winui ? static_cast<UINT>(body_top() * scale_ + .5f) : 0U;
    const auto canvas_width = bounds.width_px > start_x ? bounds.width_px - start_x : 0;
    const auto canvas_height = bounds.height_px > start_y ? bounds.height_px - start_y : 0;
    if (render_host_ && canvas_.begin(render_host_, canvas_width, canvas_height, scale_ * 96.0f)) {
        const auto context = canvas_.context();
        context->SetTransform(D2D1::Matrix3x2F::Translation(-static_cast<float>(start_x) / scale_,
                                                           -static_cast<float>(start_y) / scale_));
        context->Clear(theme_ == EditorTheme::white_jade ? D2D1::ColorF(D2D1::ColorF::White) : paper);
        context->PushAxisAlignedClip(D2D1::RectF(bounds.sidebar, first_row_y(), bounds.width, bounds.bottom),
                                     D2D1_ANTIALIAS_MODE_ALIASED);
        const auto caret = visual_position(selection_.caret);
        auto y = scrolled_row_y();
        auto row = top_;
        for (; row < document_.size() && y < bounds.bottom; ++row) {
            const auto height = row_advance(row, true);
            if (height > 0.0f) draw_row(row, y, height, bounds, caret);
            y += height;
        }
        const bool language_drawn = draw_language_popup(bounds, caret, row);
        context->PopAxisAlignedClip();
        if (!winui) draw_chrome(bounds);
        submitted = canvas_.present();
#ifdef ZORT_WINUI
        if (winui_shell_) {
            const auto active = cache_.find(caret.row);
            winui_shell_->set_paragraph(active == cache_.end() ? 0 : active->second.projection.heading);
        }
#endif
        trim_cache(row);
        if (!language_drawn) close_language_field(true, language_has_focus() && GetActiveWindow() == window_);
    }

    if (submitted) {
        if (trace_presents_) OutputDebugStringA("Zort: document frame submitted\n");
        retry_device_ = false;
        if (opened_at_) trace(L"first editable frame submitted", *opened_at_);
        if (edited_at_) trace(L"text edit frame submitted", *edited_at_);
        opened_at_.reset();
        edited_at_.reset();
    } else if (canvas_width && canvas_height) {
        if (!retry_device_) {
            retry_device_ = true;
            SetTimer(window_, repair_timer, 250, nullptr);
        }
    }
}

void EditorWindow::draw_code_background(std::size_t index, float y, float height, const Area& bounds,
                                        bool continues_above) {
    auto end = index + 1;
    auto bottom = y + height;
    while (bottom < bounds.bottom && end < document_.size() && document_.line(end).block.kind == RowKind::code) {
        bottom += row_height;
        ++end;
    }
    const bool continues_below = end < document_.size() && document_.line(end).block.kind == RowKind::code;
    auto rect = D2D1::RectF(bounds.left, y, bounds.right, bottom);
    const auto radius = std::min(code_corner_radius, (rect.right - rect.left) / 2.0f);
    const auto context = canvas_.context();
    if (continues_above) {
        context->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
        rect.top -= radius;
    }
    if (continues_below) rect.bottom += radius;
    context->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), canvas_.brush(code_paper));
    if (continues_above) context->PopAxisAlignedClip();
}

void EditorWindow::draw_row(std::size_t index, float y, float height, const Area& bounds, Position caret_position) {
    auto& row = layout(index);
    const auto kind = row.projection.kind;
    const auto context = canvas_.context();
    const auto x = row_x(row, bounds);
    const auto text_y = y + row_text_top(row, index);
    if (kind == RowKind::table_rule) { draw_block(row, bounds, y, x); return; }
    if (kind == RowKind::code || kind == RowKind::fence_open) {
        const bool continues_above = kind == RowKind::code && index > 0 &&
                                     document_.line(index - 1).block.kind == RowKind::code;
        if (!continues_above || index == top_) draw_code_background(index, y, height, bounds, continues_above);
    }

    const auto padding = kind == RowKind::code ? std::min(code_padding, (bounds.right - bounds.left) / 2) : 0.0f;
    context->PushAxisAlignedClip(D2D1::RectF(bounds.left + padding, y, bounds.right - padding, y + height),
                                 D2D1_ANTIALIAS_MODE_ALIASED);
    draw_block(row, bounds, y, x);
    const bool active_composition = selection_.caret.row == index && composing_ && !is_fence(kind);
    if (!active_composition) {
        draw_pictures(row.text.Get(), row.pictures, x, text_y);
        paint_inline_code(canvas_, row.inline_code_bounds, x, text_y);
    }
    if (!selection_.empty() && !composing_) draw_selection(row, index, x, text_y, bounds);
    if (active_composition) {
        draw_composition(row, x, text_y);
    } else {
        if (row.text && !row.projection.text.empty()) {
            if (kind == RowKind::code) draw_code_text(row, index, x, text_y);
            else draw_styled_text(row, x, text_y);
        }
        if (focused_ && caret_position.row == index && (caret_visible_ || composing_)) {
            const auto at = row.projection.display_offset(caret_position.byte);
            const auto caret = text_caret(row.text.Get(), at, row.projection.text.size());
            const auto caret_x = x + caret.x;
            context->FillRectangle(D2D1::RectF(caret_x, text_y + caret.y, caret_x + 1.5f,
                                                text_y + caret.y + caret.height), canvas_.brush(caret_ink));
            position_ime(caret_x, text_y + caret.y, caret.height);
        }
    }
    context->PopAxisAlignedClip();
}

void EditorWindow::draw_pictures(IDWriteTextLayout* text, std::span<const InlinePicture> pictures, float x, float y) {
    if (!text || pictures.empty()) return;
    DWRITE_LINE_METRICS line{};
    UINT32 count{};
    if (FAILED(text->GetLineMetrics(&line, 1, &count)) || count != 1) return;
    for (const auto& image : pictures) {
        float left{}, top{};
        DWRITE_HIT_TEST_METRICS hit{};
        if (FAILED(text->HitTestTextPosition(image.range.startPosition, FALSE, &left, &top, &hit))) continue;
        const auto bottom = y + line.baseline;
        const auto rect = D2D1::RectF(x + hit.left, bottom - image.height, x + hit.left + image.width, bottom);
        if (auto* bitmap = image.asset->bitmap(canvas_)) {
            canvas_.context()->DrawBitmap(bitmap, rect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }
}

void EditorWindow::draw_selection(const Layout& row, std::size_t index, float x, float y, const Area& bounds) {
    const auto first = selection_.begin();
    const auto last = selection_.end();
    if (index < first.row || index > last.row) return;
    const auto begin = index == first.row ? row.projection.display_offset(first.byte) : 0;
    const auto end = index == last.row ? row.projection.display_offset(last.byte) : row.projection.text.size();
    auto selection_color = select_paper;
    if (!row.pictures.empty()) selection_color.a = 0.55f;
    const auto brush = canvas_.brush(selection_color);
    const auto context = canvas_.context();
    if (row.text && begin < end) {
        DWRITE_HIT_TEST_METRICS one{};
        UINT32 count{};
        const auto hr = row.text->HitTestTextRange(narrow(begin), narrow(end - begin), x, y, &one, 1, &count);
        if (SUCCEEDED(hr) && count == 1) {
            context->FillRectangle(D2D1::RectF(one.left, one.top, one.left + one.width, one.top + one.height), brush);
        } else if (count > 1) {
            std::vector<DWRITE_HIT_TEST_METRICS> regions(count);
            if (SUCCEEDED(row.text->HitTestTextRange(narrow(begin), narrow(end - begin), x, y,
                                                      regions.data(), count, &count))) {
                for (const auto& rect : regions) {
                    context->FillRectangle(D2D1::RectF(rect.left, rect.top, rect.left + rect.width, rect.top + rect.height), brush);
                }
            }
        }
    }
    if (index < last.row) {
        const auto edge = text_caret(row.text.Get(), end, row.projection.text.size());
        const auto start = std::max(bounds.left, x + edge.x);
        context->FillRectangle(D2D1::RectF(start, y + edge.y, start + 7.0f, y + edge.y + edge.height), brush);
    }
}

void EditorWindow::draw_composition(const Layout& row, float x, float y) {
    const auto& projection = row.projection;
    auto text = projection.text;
    const auto start = selection_.begin();
    const auto finish = selection_.end();
    const bool same_row = start.row == finish.row;
    const auto source_begin = same_row ? start.byte : selection_.caret.byte;
    const auto source_end = same_row ? finish.byte : source_begin;
    const auto from = projection.display_offset(source_begin);
    const auto to = projection.display_offset(source_end);
    text.replace(from, to - from, composition_);

    Projection format;
    format.kind = projection.kind;
    format.heading = projection.heading;
    format.columns = projection.columns;
    const auto copy_runs = [&](std::size_t begin, std::size_t end, std::size_t destination) {
        for (const auto& run : projection.runs) {
            const auto first = std::max(begin, run.start);
            const auto last = std::min(end, run.start + run.length);
            if (first < last) format.runs.push_back({destination + first - begin, last - first, run.style});
        }
    };
    copy_runs(0, from, 0);
    if (!composition_.empty()) {
        unsigned style = 0;
        for (const auto& pair : projection.pairs) {
            if (pair.begin <= source_begin && source_end <= pair.end) style |= pair.style;
        }
        if (style) format.runs.push_back({from, composition_.size(), style});
    }
    copy_runs(to, projection.text.size(), from + composition_.size());
    auto temp = make_layout(format, text);
    if (!temp) return;
    std::vector<InlinePicture> pictures;
    if (!row.pictures.empty()) {
        temp->SetMaxHeight(row.image_height + row_height);
        for (auto picture : row.pictures) {
            const auto first = static_cast<std::size_t>(picture.range.startPosition);
            const auto last = first + picture.range.length;
            if (from < last && first < to) continue;
            if (first >= to) picture.range.startPosition = narrow(from + composition_.size() + first - to);
            if (SUCCEEDED(temp->SetInlineObject(picture.box.Get(), picture.range))) pictures.push_back(std::move(picture));
        }
    }
    if (!composition_.empty()) temp->SetUnderline(TRUE, DWRITE_TEXT_RANGE{narrow(from), narrow(composition_.size())});
    const auto context = canvas_.context();
    draw_pictures(temp.Get(), pictures, x, y);
    paint_inline_code(canvas_, measure_inline_code(temp.Get(), format.runs), x, y);
    context->DrawTextLayout(D2D1::Point2F(x, y), temp.Get(), canvas_.brush(ink), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    const auto caret = text_caret(temp.Get(), from + composition_cursor_, text.size());
    context->FillRectangle(D2D1::RectF(x + caret.x, y + caret.y, x + caret.x + 1.5f,
                                        y + caret.y + caret.height), canvas_.brush(caret_ink));
    position_ime(x + caret.x, y + caret.y, caret.height);
}

void EditorWindow::trim_cache(std::size_t visible_end) {
    const auto begin = top_ > 12 ? top_ - 12 : 0;
    const auto end = visible_end + 12;
    std::erase_if(cache_, [begin, end](const auto& item) { return item.first < begin || item.first >= end; });
}

bool EditorWindow::language_has_focus() const {
#ifdef ZORT_WINUI
    if (winui_shell_) return winui_shell_->language_has_focus();
#endif
    return language_field_ && GetFocus() == language_field_;
}

bool EditorWindow::draw_language_popup(const Area& bounds, Position caret, std::size_t visible_end) {
    const auto kind = document_.line(caret.row).block.kind;
    const bool editing_language = language_has_focus();
    if (source_ || panel_open_ || wheel_scroll_ || ((!focused_ || GetActiveWindow() != window_) && !editing_language) ||
        (kind != RowKind::code && kind != RowKind::fence_open) || caret.row < top_ || caret.row >= visible_end
#ifdef ZORT_WINUI
        || link_form_
#endif
    ) {
        return false;
    }

    auto end = caret.row + 1;
    while (end < visible_end && document_.line(end).block.kind == RowKind::code) ++end;
    const auto y = visible_row_y(end) + language_popup_gap;
    const auto left = std::max(bounds.left, bounds.right - language_popup_width);
    if ((end < document_.size() && document_.line(end).block.kind == RowKind::code) ||
        y + language_popup_height > bounds.bottom || bounds.right - left < 48.0f) {
        return false;
    }

    auto opening = caret.row;
    if (language_row_ && language_revision_ == document_.state() &&
        caret.row >= *language_row_ && caret.row < language_block_end_) {
        opening = *language_row_;
    } else {
        while (opening > 0 && document_.line(opening).block.kind == RowKind::code) --opening;
    }
    const auto& fence = document_.line(opening);
    if (fence.block.kind != RowKind::fence_open) return false;
    if (language_row_ != opening || language_stamp_ != fence.stamp) {
        language_label_ = to_utf16(fence_language(fence));
    }
    language_row_ = opening;
    language_stamp_ = fence.stamp;
    language_revision_ = document_.state();
    language_block_end_ = end;
    language_popup_ = D2D1::RectF(left, y, bounds.right, y + language_popup_height);

    // The idle field is part of the document frame. Open a WinUI editor only on click.
    const auto context = canvas_.context();
    const auto shape = D2D1::RoundedRect(language_popup_, 4, 4);
    context->FillRoundedRectangle(shape, canvas_.brush(D2D1::ColorF(D2D1::ColorF::White)));
    context->DrawRoundedRectangle(shape, canvas_.brush(D2D1::ColorF(0xdcdfe5)));
    const auto label = language_label_.empty() ? std::wstring_view(L"设置语言") : std::wstring_view(language_label_);
    const auto color = language_label_.empty() ? D2D1::ColorF(0x686c75) : ink;
    const auto text_bounds = D2D1::RectF(left + 9, y + 7, bounds.right - 9, language_popup_.bottom);
    context->DrawText(label.data(), narrow(label.size()), chrome_font_.Get(), text_bounds, canvas_.brush(color),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
    return true;
}

bool EditorWindow::language_popup_at(float x, float y) const {
    return language_row_ && language_revision_ == document_.state() &&
        x >= language_popup_.left && x < language_popup_.right &&
        y >= language_popup_.top && y < language_popup_.bottom;
}

bool EditorWindow::open_language_field() {
    if (language_has_focus()) return true;
    close_link_form();
    const auto& box = language_popup_;
#ifdef ZORT_WINUI
    if (winui_shell_) return winui_shell_->open_language(box.left, box.top, box.right - box.left, language_label_);
#endif
    const auto px = [this](float unit) { return static_cast<LONG>(unit * scale_ + 0.5f); };
    if (!language_field_) {
        language_field_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                                          0, 0, 0, 0, window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!language_field_) return false;
        SendMessageW(language_field_, EM_SETLIMITTEXT, 128, 0);
        SendMessageW(language_field_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"设置语言"));
        SendMessageW(language_field_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    }
    if (const int height = px(14); height != language_font_height_) {
        if (const auto font = CreateFontW(-height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI")) {
            SendMessageW(language_field_, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            if (const auto previous = std::exchange(language_font_, font)) DeleteObject(previous);
            language_font_height_ = height;
        }
    }
    SetWindowTextW(language_field_, language_label_.c_str());
    const RECT field{px(box.left + 9), px(box.top + 7), px(box.right - 9), px(box.bottom - 5)};
    SetWindowPos(language_field_, HWND_TOP, field.left, field.top, field.right - field.left,
                 field.bottom - field.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetFocus(language_field_);
    SendMessageW(language_field_, EM_SETSEL, 0, -1);
    return true;
}

void EditorWindow::close_language_field(bool apply, bool focus_editor) {
    const auto row = std::exchange(language_row_, {});
    if (!row) return;
    language_popup_ = {};
    std::wstring value;
#ifdef ZORT_WINUI
    if (winui_shell_) {
        if (!winui_shell_->language_open()) return;
        if (apply) value = winui_shell_->language_value();
        winui_shell_->hide_language();
    } else
#endif
    {
        if (!language_field_ || !IsWindowVisible(language_field_)) return;
        if (apply) {
            value.resize(static_cast<std::size_t>(GetWindowTextLengthW(language_field_)) + 1);
            value.resize(static_cast<std::size_t>(GetWindowTextW(language_field_, value.data(), static_cast<int>(value.size()))));
        }
        ShowWindow(language_field_, SW_HIDE);
    }
    if (focus_editor) SetFocus(window_);
    if (apply && *row < document_.size() && document_.line(*row).stamp == language_stamp_) {
        auto edit = fence_language_edit(document_, *row, to_utf8(value));
        if (edit) {
            const auto update = [&](Position at) {
                if (at.row == *row && at.byte >= edit->end.byte) {
                    at.byte = at.byte - (edit->end.byte - edit->begin.byte) + edit->text.size();
                }
                return at;
            };
            edit->selection = Selection{update(selection_.anchor), update(selection_.caret)};
        }
        perform_edit(edit);
    }
    refresh();
}

std::pair<std::size_t, float> EditorWindow::row_at(float y, const Area& bounds) {
    const auto first = first_row_y();
    const auto last = std::max(first, bounds.bottom - 1.0f);
    const auto target = std::clamp(y, first, last);
    auto top = scrolled_row_y();
    auto row = top_;
    while (row + 1 < document_.size()) {
        const auto height = row_advance(row);
        if (target < top + height) break;
        top += height;
        ++row;
    }
    return {row, top};
}

std::optional<EditorWindow::LinkHit> EditorWindow::link_at(float x, float y, const Area& bounds) {
    if (source_ || panel_open_ || x < bounds.left || x >= bounds.right ||
        y < first_row_y() || y >= bounds.bottom) return {};
    const auto [index, top] = row_at(y, bounds);
    const auto& line = document_.line(index);
    if (line.block.kind != RowKind::prose || line.text.find('[') == line.text.npos) return {};
    auto& row = layout(index);
    if (!row.text || row.projection.pairs.empty() || y >= top + row.height) return {};

    const auto text_x = row_x(row, bounds);
    const auto text_y = top + row_text_top(row, index);
    BOOL trailing{}, inside{};
    DWRITE_HIT_TEST_METRICS hit{};
    if (FAILED(row.text->HitTestPoint(x - text_x, y - text_y, &trailing, &inside, &hit)) || !inside) return {};
    if (const auto* pair = row.projection.link_at(hit.textPosition)) {
        return LinkHit{index, *pair, {std::max(bounds.left, text_x + hit.left), top + row.height}};
    }
    return {};
}

void EditorWindow::close_link_form(bool restore_focus) {
#ifdef ZORT_WINUI
    if (link_form_) {
        link_form_.reset();
        KillTimer(window_, link_hover_timer);
        const bool focused = restore_focus && winui_shell_->link_has_focus();
        winui_shell_->hide_link();
        if (focused && GetActiveWindow() == window_) SetFocus(window_);
    }
#else
    (void)restore_focus;
#endif
}

#ifdef ZORT_WINUI
void EditorWindow::hover_link(float x, float y) {
    if (!winui_shell_ || wheel_scroll_ || language_has_focus() || GetActiveWindow() != window_ ||
        (link_form_ && (!link_form_->hovering || winui_shell_->link_has_focus()))) return;
    const auto link = link_at(x, y, area());
    if (!link) return;
    if (link_form_ && link_form_->range.begin() == Position{link->row, link->pair.open}) return;
    if (show_link_form(link, false)) SetTimer(window_, link_hover_timer, 80, nullptr);
}

void EditorWindow::check_link_hover() {
    if (!link_form_ || !link_form_->hovering || winui_shell_->link_has_focus()) return;
    POINT pointer{};
    GetCursorPos(&pointer);
    ScreenToClient(window_, &pointer);
    const bool in_form = winui_shell_->link_contains(pointer);
    const auto target = in_form ? std::nullopt :
        link_at(static_cast<float>(pointer.x) / scale_, static_cast<float>(pointer.y) / scale_, area());
    if (in_form || (target && link_form_->range.begin() == Position{target->row, target->pair.open})) {
        link_form_->pointer_left.reset();
        return;
    }
    const auto now = Clock::now();
    auto& left = link_form_->pointer_left;
    if (!left) left = now;
    else if (now - *left >= std::chrono::milliseconds(200)) close_link_form();
}
#endif

Position EditorWindow::point(float x, float y) {
    return point_in_row(row_at(y, area()).first, x);
}

Position EditorWindow::point_in_row(std::size_t index, float x) {
    if (!source_ && (document_.line(index).block.kind == RowKind::fence_close ||
                     document_.line(index).block.kind == RowKind::table_rule) && index > 0) --index;
    auto& row = layout(index);
    std::size_t at = 0;
    if (row.text && !row.projection.text.empty()) {
        BOOL trailing{}, inside{};
        DWRITE_HIT_TEST_METRICS hit{};
        const float offset = x - row_x(row, area());
        if (SUCCEEDED(row.text->HitTestPoint(offset, row_height / 2.0f, &trailing, &inside, &hit))) {
            at = static_cast<std::size_t>(hit.textPosition) + (trailing ? hit.length : 0);
        }
    }
    return {index, row.projection.source_offset(at, at < row.projection.text.size())};
}

Position EditorWindow::adjacent(Position point, bool forward) {
    point = visual_position(point);
    auto& row = layout(point.row);
    const auto& view = row.projection;
    const auto at = narrow(view.display_offset(point.byte));
    if (forward ? at < view.text.size() : at > 0) {
        if (row.clusters.empty()) {
            row.clusters.push_back(0);
            UINT32 count{};
            if (row.text) row.text->GetClusterMetrics(nullptr, 0, &count);
            std::vector<DWRITE_CLUSTER_METRICS> metrics(count);
            if (count && SUCCEEDED(row.text->GetClusterMetrics(metrics.data(), count, &count))) {
                for (const auto& cluster : metrics) row.clusters.push_back(row.clusters.back() + cluster.length);
            } else {
                for (std::size_t i = 1; i <= view.text.size(); ++i) {
                    if (i == view.text.size() || view.text[i] < 0xdc00 || view.text[i] > 0xdfff) {
                        row.clusters.push_back(narrow(i));
                    }
                }
            }
        }
        const auto it = forward ? std::upper_bound(row.clusters.begin(), row.clusters.end(), at)
                                : std::lower_bound(row.clusters.begin(), row.clusters.end(), at);
        const auto target = forward ? (it == row.clusters.end() ? view.text.size() : *it)
                                    : (it == row.clusters.begin() ? 0 : *std::prev(it));
        return {point.row, view.source_offset(target, !forward)};
    }

    auto next = point.row;
    while (forward ? next < document_.size() - 1 : next > 0) {
        next = forward ? next + 1 : next - 1;
        if (source_ || (row_advance(next) > 0 && document_.line(next).block.kind != RowKind::table_rule)) {
            const auto& neighbor = layout(next).projection;
            return {next, neighbor.source_offset(forward ? 0 : neighbor.text.size(), forward)};
        }
    }
    return point;
}

void EditorWindow::move(Position point, bool extend) {
    if (composing_) end_composition();
    selection_.caret = point;
    if (!extend) selection_.anchor = point;
    vertical_x_.reset();
    ensure_visible();
    caret_visible_ = true;
    refresh();
}

void EditorWindow::vertical(int amount, bool extend) {
    const auto caret = visual_position(selection_.caret);
    const auto target = move_rows(caret.row, amount, document_.size() - 1);
    if (target == caret.row) return;
    if (!vertical_x_) {
        const auto& row = layout(caret.row);
        const auto at = row.projection.display_offset(caret.byte);
        vertical_x_ = row_x(row, area()) - text_x(area()) + text_caret(row.text.Get(), at, row.projection.text.size()).x;
    }
    const auto wanted = *vertical_x_;
    auto row = target;
    if (!source_) {
        const int step = amount < 0 ? -1 : 1;
        while ((row_advance(row) == 0 || document_.line(row).block.kind == RowKind::table_rule) &&
               row != caret.row) {
            const auto next = move_rows(row, step, document_.size() - 1);
            if (next == row) break;
            row = next;
        }
    }
    move(point_in_row(row, text_x(area()) + wanted), extend);
    vertical_x_ = wanted;
}

std::size_t EditorWindow::page_rows() {
    auto remaining = area().bottom - scrolled_row_y();
    auto row = top_;
    for (; row < document_.size(); ++row) {
        const auto height = row_advance(row);
        if (remaining < height) break;
        remaining -= height;
    }
    return std::max<std::size_t>(1, row - top_);
}

std::size_t EditorWindow::page_start(std::size_t last) {
    auto remaining = area().bottom - first_row_y() - row_advance(last);
    if (!source_ && last + 1 == document_.size()) {
        const auto kind = document_.line(last).block.kind;
        if (is_fence(kind) || kind == RowKind::code) {
            remaining -= language_popup_height + language_popup_gap;
        } else if (last > 0 && document_.line(last).text.empty() &&
                   document_.line(last - 1).block.kind == RowKind::fence_close) {
            remaining -= std::max(0.0f, language_popup_height + language_popup_gap - row_advance(last));
        }
    }
    while (last > 0) {
        const auto height = row_advance(last - 1);
        if (remaining < height) break;
        remaining -= height;
        --last;
    }
    return last;
}

void EditorWindow::ensure_visible() {
    const auto target = visual_position(selection_.caret);
    if (target.row < top_) scroll_to(target.row);
    else if (target.row - top_ >= page_rows()) scroll_to(page_start(target.row));

    const auto& row = layout(target.row);
    const auto offset = row.projection.display_offset(target.byte);
    const auto caret = text_caret(row.text.Get(), offset, row.projection.text.size());
    if (target.row == top_ && top_offset_ > row_text_top(row, target.row) + caret.y) scroll_to(target.row);
    const auto bounds = area();
    const auto right_padding = row.projection.kind == RowKind::code ? code_padding : 0.0f;
    const auto width = std::max(1.0f, bounds.right - bounds.left - right_padding);
    const auto position = caret.x + row_x(row, bounds) - text_x(bounds);
    if (position < horizontal_) horizontal_ = std::max(0.0f, position - 12.0f);
    if (position > horizontal_ + width) horizontal_ = position - width + 12.0f;
}

void EditorWindow::update_scroll() {
    scroll_limit_ = page_start(document_.size() - 1);
    const auto page = document_.size() - scroll_limit_;
    top_ = std::min(top_, scroll_limit_);
    if (top_ == scroll_limit_) top_offset_ = 0.0f;
    else if (top_offset_ > 0.0f) top_offset_ = std::min(top_offset_, row_advance(top_));
#ifdef ZORT_WINUI
    if (winui_shell_) {
        const auto partial = top_offset_ > 0.0f ? top_offset_ / row_advance(top_) : 0.0f;
        winui_shell_->set_scroll(static_cast<double>(top_) + partial, document_.size(), page);
        return;
    }
#endif
    SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS, 0, scroll_int(document_.size() - 1),
                    static_cast<UINT>(page), scroll_int(top_), 0};
    SetScrollInfo(window_, SB_VERT, &info, TRUE);
}

void EditorWindow::scroll_to(std::size_t row) {
    stop_wheel_scroll();
    close_link_form(true);
    top_ = row;
    top_offset_ = 0.0f;
    update_scroll();
    refresh();
}

void EditorWindow::scroll_by_pixels(float distance) {
    const auto previous = top_;
    while (distance > 0.0f && top_ < scroll_limit_) {
        const auto remaining = row_advance(top_) - top_offset_;
        if (distance < remaining) {
            top_offset_ += distance;
            break;
        }
        distance -= remaining;
        ++top_;
        top_offset_ = 0.0f;
    }
    while (distance < 0.0f) {
        if (-distance <= top_offset_ || top_ == 0) {
            top_offset_ = std::max(0.0f, top_offset_ + distance);
            break;
        }
        distance += top_offset_;
        --top_;
        top_offset_ = row_advance(top_);
    }

#ifdef ZORT_WINUI
    if (winui_shell_) {
        const auto partial = top_offset_ > 0.0f ? top_offset_ / row_advance(top_) : 0.0f;
        winui_shell_->set_scroll_position(static_cast<double>(top_) + partial);
        return;
    }
#endif
    if (top_ != previous) {
        SCROLLINFO info{sizeof(SCROLLINFO), SIF_POS};
        info.nPos = scroll_int(top_);
        SetScrollInfo(window_, SB_VERT, &info, TRUE);
    }
}

void EditorWindow::animate_wheel_scroll(float distance) {
    if (distance == 0.0f) return;
    const auto now = Clock::now();
    if (wheel_scroll_) {
        tick_wheel_scroll(now);
        if (wheel_scroll_ && std::signbit(wheel_scroll_->distance) == std::signbit(distance)) {
            distance += wheel_scroll_->distance - wheel_scroll_->applied;
        }
    }
    if ((distance > 0.0f && top_ == scroll_limit_) ||
        (distance < 0.0f && top_ == 0 && top_offset_ == 0.0f)) return;

    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    if (!animate || (!wheel_scroll_ && !SetTimer(window_, wheel_scroll_timer, 10, nullptr))) {
        stop_wheel_scroll();
        scroll_by_pixels(distance);
        refresh();
        return;
    }
    wheel_scroll_ = WheelScroll{now, distance};
}

void EditorWindow::tick_wheel_scroll(Clock::time_point now) {
    if (!wheel_scroll_) return;
    auto& motion = *wheel_scroll_;
    const auto elapsed = std::chrono::duration<float, std::milli>(now - motion.started).count();
    const auto remaining = 1.0f - std::clamp(elapsed / wheel_scroll_duration_ms, 0.0f, 1.0f);
    const auto position = motion.distance * (1.0f - remaining * remaining * remaining);
    scroll_by_pixels(position - motion.applied);
    motion.applied = position;
    if (remaining == 0.0f || (motion.distance > 0.0f && top_ == scroll_limit_) ||
        (motion.distance < 0.0f && top_ == 0 && top_offset_ == 0.0f)) stop_wheel_scroll();
    refresh();
}

void EditorWindow::stop_wheel_scroll() {
    if (!wheel_scroll_) return;
    KillTimer(window_, wheel_scroll_timer);
    wheel_scroll_.reset();
}

void EditorWindow::scroll_window(UINT command_id) {
    switch (command_id) {
    case SB_LINEUP: scroll_to(top_ > 0 ? top_ - 1 : 0); break;
    case SB_LINEDOWN: scroll_to(top_ + 1); break;
    case SB_PAGEUP: scroll_to(move_rows(top_, -scroll_int(page_rows()), document_.size() - 1)); break;
    case SB_PAGEDOWN: scroll_to(top_ + page_rows()); break;
    case SB_TOP: scroll_to(0); break;
    case SB_BOTTOM: scroll_to(document_.size() - 1); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_TRACKPOS;
        if (GetScrollInfo(window_, SB_VERT, &info)) scroll_to(static_cast<std::size_t>(info.nTrackPos));
        break;
    }
    default: break;
    }
}

void EditorWindow::refresh() {
    if (const auto target = using_winui_shell() ? render_host_ : window_) InvalidateRect(target, nullptr, FALSE);
}

void EditorWindow::update_title() {
    auto title = path_.empty() ? std::wstring(L"未命名") : path_.filename().wstring();
    if (document_.state() != saved_state_) title += L" *";
    title += L" — Zort";
    const auto state = git_.syncing(git_root_) ? GitTitleState::syncing :
        !git_clean_ ? GitTitleState::hidden : (*git_clean_ ? GitTitleState::clean : GitTitleState::dirty);
    const auto changed = state != git_title_state_ || title != title_;
    git_title_state_ = state;
    if (title != title_) {
        title_ = std::move(title);
        SetWindowTextW(window_, title_.c_str());
    }
    if (changed) refresh_git_badge();
}

void EditorWindow::refresh_git_badge() {
    git_badge_.update(window_, title_, git_title_state_);
}

void EditorWindow::set_theme(EditorTheme theme) {
    if (theme_ == theme) return;
    theme_ = theme;
#ifdef ZORT_WINUI
    if (winui_shell_) winui_shell_->set_theme(theme);
    else
#endif
    if (const auto menu = GetMenu(window_)) {
        const auto themes = GetSubMenu(GetSubMenu(menu, 1), 2);
        CheckMenuRadioItem(themes, theme_native, theme_white_jade,
                           theme == EditorTheme::white_jade ? theme_white_jade : theme_native, MF_BYCOMMAND);
    }
    refresh();
}

void EditorWindow::reset_view() {
    stop_wheel_scroll();
    close_language_field(false);
    close_link_form(true);
    top_ = 0;
    top_offset_ = 0.0f;
    horizontal_ = 0.0f;
    vertical_x_.reset();
    cache_.clear();
    selection_ = {};
    end_composition();
    const auto& row = layout(0).projection;
    const auto first = visual_position({0, row.source_offset(0, true)});
    selection_ = {first, first};
    update_title();
    update_scroll();
    refresh();
}

void EditorWindow::replace(Position begin, Position end, std::string_view text, std::optional<Selection> result) {
    if (!result && text.empty() && begin.row == end.row && begin < end && !source_) {
        const auto expanded = layout(begin.row).projection.expand_deletion(begin.byte, end.byte);
        begin.byte = expanded.first;
        end.byte = expanded.second;
    }
    const auto start = Clock::now();
    const auto before = document_.state();
    if (const auto after = document_.replace(selection_, begin, end, text, result)) {
        if (language_row_ && language_revision_ == before && begin.row == end.row &&
            begin.row > *language_row_ && begin.row < language_block_end_ &&
            text.find_first_of("\r\n") == text.npos && document_.line(begin.row).block.kind == RowKind::code) {
            language_revision_ = document_.state();
        }
        selection_ = *after;
        if (!edited_at_) edited_at_ = start;
        vertical_x_.reset();
        scroll_to(top_);
        ensure_visible();
        caret_visible_ = true;
        update_title();
        refresh();
    }
}

void EditorWindow::insert(std::string_view text) {
    if (text.empty()) return;
    auto begin = selection_.begin();
    auto end = selection_.end();
    if (!source_ && begin == end) {
        begin = end = visual_position(begin);
        const auto kind = document_.line(begin.row).block.kind;
        if (kind == RowKind::fence_open) {
            begin.byte = end.byte = document_.line(begin.row).text.size();
            std::string with_line(document_.newline());
            if (text != document_.newline()) with_line.append(text);
            replace(begin, end, with_line);
            return;
        }
        const auto& view = layout(begin.row).projection;
        const auto display = view.display_offset(begin.byte);
        const auto left = view.source_offset(display, false);
        const auto right = view.source_offset(display, true);
        if (begin.byte != left && begin.byte != right) {
            begin.byte = end.byte = display == view.text.size() ? left : right;
        }
    }
    replace(begin, end, text);
}

void EditorWindow::erase(bool forward) {
    if (!selection_.empty()) {
        replace(selection_.begin(), selection_.end(), {});
        return;
    }
    const auto here = visual_position(selection_.caret);
    if (!source_ && !forward) {
        if (const auto edit = empty_code_block_backspace(document_, visual_position(here))) {
            perform_edit(edit);
            return;
        }
    }
    if (!source_ && is_fence(document_.line(here.row).block.kind)) return;
    const auto next = adjacent(here, forward);
    if (next == here) return;
    auto begin = forward ? here : next;
    auto end = forward ? next : here;
    if (begin.row == end.row) {
        const auto& row = layout(here.row).projection;
        begin.byte = row.source_offset(row.display_offset(begin.byte), true);
        end.byte = row.source_offset(row.display_offset(end.byte), false);
        if (row.columns && document_.text(begin, end).find('|') != std::string::npos) { move(next, false); return; }
    } else if (!source_) {
        // Leave a fence intact when a single keystroke reaches a code-block boundary.
        if (end.row - begin.row > 1 || document_.line(begin.row).block.kind != document_.line(end.row).block.kind) return;
        const auto& row = layout(begin.row).projection;
        if (row.columns || layout(end.row).projection.columns) return;
        if (row.heading && begin.byte < document_.line(begin.row).text.size()) return;
    }
    replace(begin, end, {});
}

void EditorWindow::undo(bool redo) {
    const auto after = redo ? document_.redo() : document_.undo();
    if (!after) return;
    selection_ = *after;
    vertical_x_.reset();
    scroll_to(top_);
    ensure_visible();
    caret_visible_ = true;
    update_title();
    refresh();
}

void EditorWindow::clipboard_copy(bool cut) {
    if (selection_.empty()) return;
    const auto begin = selection_.begin();
    const auto end = selection_.end();
    const auto text = to_utf16(document_.text(begin, end));
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    auto block = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!block) return;
    if (auto* data = GlobalLock(block)) {
        std::memcpy(data, text.c_str(), bytes);
        GlobalUnlock(block);
    } else {
        GlobalFree(block);
        return;
    }
    bool copied = false;
    if (OpenClipboard(window_)) {
        copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block);
        CloseClipboard();
    }
    if (!copied) GlobalFree(block);
    if (cut && copied) replace(begin, end, {});
}

void EditorWindow::clipboard_paste() {
    if (!OpenClipboard(window_)) return;
    const auto images = read_clipboard_images();
    std::string text;
    if (auto block = images.empty() ? GetClipboardData(CF_UNICODETEXT) : nullptr) {
        if (auto* data = static_cast<const wchar_t*>(GlobalLock(block))) {
            const auto count = GlobalSize(block) / sizeof(wchar_t);
            const auto* end = std::find(data, data + count, L'\0');
            text = to_utf8(std::wstring_view(data, static_cast<std::size_t>(end - data)));
            GlobalUnlock(block);
        }
    }
    CloseClipboard();
    if (!images.empty()) insert_images(images);
    else if (!text.empty()) insert(text);
}

void EditorWindow::open_initial_document(const WindowSession& session, const std::filesystem::path& requested_file) {
    std::error_code error;
    if (!session.workspace.empty() && std::filesystem::is_directory(session.workspace, error)) {
        set_workspace(session.workspace);
    }
    if (!requested_file.empty()) load(requested_file);
    else if (!session.file.empty()) load(session.file, FileOpen::session_restore);
    ready_for_git_ = true;
    git_root_ = git_repository(workspace_);
    git_.restore(window_, git_root_);
    pull_workspace(true);
}

void EditorWindow::pull_workspace(bool startup) {
    if (!ready_for_git_ || git_root_.empty() || !pull_repository_.empty() || (!startup && git_.syncing(git_root_))) return;
    const auto repository = git_repository(workspace_);
    if (!workspace_name_equal(git_root_.native(), repository.native())) {
        refresh_git_status(true);
        return;
    }
    pull_repository_ = repository;
    git_.pull(window_, pull_repository_);
    update_title();
}

void EditorWindow::process_git_results() {
    if (displaying_git_notice_) return;
    displaying_git_notice_ = true;
    for (auto results = git_.take_results(); !results.empty(); results = git_.take_results()) {
        for (const auto& result : results) {
            const bool pulled = result.operation == GitWorkspace::Operation::pull;
            if (workspace_name_equal(git_root_.native(), result.repository.native())) {
                git_clean_ = result.clean;
                update_title();
            }
            if (pulled) {
                if (workspace_name_equal(pull_repository_.native(), result.repository.native())) pull_repository_.clear();
                update_title();
                if (result.error.empty()) {
                    const auto current_repo = git_repository(workspace_);
                    if (workspace_name_equal(current_repo.native(), result.repository.native())) {
                        set_workspace(workspace_);
                        sync_workspace(false);
                    }
                    if (!composing_ && !language_has_focus() && document_.state() == saved_state_ &&
                        workspace_relative(result.repository, path_) && file_stamp_ != zort::file_stamp(path_)) {
                        load(path_, FileOpen::session_restore);
                    }
                }
            }
            if (result.error.empty() && !result.other_staged) continue;

            std::wstring notice;
            if (!result.error.empty()) {
                switch (result.operation) {
                case GitWorkspace::Operation::pull: notice = L"Git 拉取失败。"; break;
                case GitWorkspace::Operation::commit: notice = L"Git 提交或状态检查失败。"; break;
                case GitWorkspace::Operation::cleanup: notice = L"清理无效图片的 Git 提交失败。"; break;
                case GitWorkspace::Operation::push: notice = L"Git 推送失败，本地提交已保留。"; break;
                case GitWorkspace::Operation::status: notice = L"Git 状态检查失败。"; break;
                }
                notice += L"\n请手动修复仓库的 Git 冲突或配置后重试。\n\n";
            }
            if (result.other_staged) {
                notice += L"仓库还有其他暂存文件，请手动处理这些暂存内容。\n\n";
            }
            notice += L"仓库：" + result.repository.native();
            if (!result.error.empty()) notice += L"\n\n" + result.error;
            const auto now = Clock::now();
            if (notice != last_git_notice_ || now - last_git_notice_at_ >= std::chrono::seconds(5)) {
                last_git_notice_ = notice;
                MessageBoxW(window_, notice.c_str(), L"Zort · Git", MB_OK | MB_ICONWARNING);
                last_git_notice_at_ = Clock::now();
            }
            if (!result.notice.empty()) DeleteFileW(result.notice.c_str());
        }
    }
    displaying_git_notice_ = false;
}

void EditorWindow::refresh_git_status(bool force) {
    if (!ready_for_git_) return;
    auto repository = git_repository(workspace_);
    if (!workspace_name_equal(git_root_.native(), repository.native())) {
        git_root_ = std::move(repository);
        git_.restore(window_, git_root_);
        git_clean_.reset();
        update_title();
        force = true;
    }
    if (force && !git_root_.empty() && !workspace_name_equal(git_root_.native(), pull_repository_.native())) {
        git_.status(window_, git_root_);
    }
}

void EditorWindow::close_window() {
    git_.finish_in_background();
    save_window_session(window_, workspace_, path_, last_maximized_);
#ifdef ZORT_WINUI
    if (winui_shell_) winui_shell_->close();
#endif
    DestroyWindow(window_);
}

bool EditorWindow::load(const std::filesystem::path& path, FileOpen mode) {
    const auto start = Clock::now();
    const auto file = read_file(path);
    if (!file) {
        if (mode == FileOpen::explicit_request) {
            MessageBoxW(window_, L"无法读取文件。请检查文件权限，或确认文件未在读取时被替换。", L"Zort", MB_OK | MB_ICONERROR);
        }
        return false;
    }
    if (!document_.reset(file->bytes)) {
        if (mode == FileOpen::explicit_request) {
            MessageBoxW(window_, L"请选择有效的 UTF-8 文本文件。", L"Zort", MB_OK | MB_ICONERROR);
        }
        return false;
    }
    std::error_code ec;
    path_ = std::filesystem::absolute(path, ec).lexically_normal();
    if (ec) path_ = path;
    file_stamp_ = file->stamp;
    saved_state_ = document_.state();
    opened_at_ = start;
    edited_at_.reset();
    reset_view();
    sync_workspace(mode == FileOpen::explicit_request || workspace_.empty());
    return true;
}

bool EditorWindow::save(bool as) {
    auto path = path_;
    if (as || path.empty()) {
        const auto name = path_.empty() ? (workspace_ / L"未命名.md").wstring() : path_.wstring();
        path = choose_file(window_, true, name);
        if (path.empty()) return false;
    }
    std::error_code path_error;
    const auto absolute = std::filesystem::absolute(path, path_error).lexically_normal();
    if (!pull_repository_.empty() && !path_error && workspace_relative(pull_repository_, absolute)) {
        MessageBoxW(window_, L"此仓库正在拉取 Git 更新，请在拉取完成后保存。", L"Zort · Git", MB_OK | MB_ICONINFORMATION);
        return false;
    }
    const auto expected = !as && !path_.empty() ? file_stamp_ : zort::file_stamp(path);
    const auto original = document_.bytes();
    std::vector<std::filesystem::path> copies;
    auto adjusted_selection = selection_;
    std::string relocated;
    std::string_view bytes = original;
    if (!path_error && (path_.empty() || path_ != absolute) && original.find(".assets") != original.npos) {
        relocated = original;
        if (!prepare_image_links(absolute, relocated, copies, adjusted_selection)) {
            for (const auto& copy : copies) DeleteFileW(copy.c_str());
            MessageBoxW(window_, L"无法为新位置保存图片。当前编辑仍保留，请检查图片和目标目录权限。",
                        L"Zort", MB_OK | MB_ICONERROR);
            return false;
        }
        bytes = relocated;
    }
    const auto result = write_file(path, bytes, expected);
    if (result != SaveResult::saved) {
        for (const auto& copy : copies) DeleteFileW(copy.c_str());
    }
    if (result == SaveResult::changed) {
        const auto choice = MessageBoxW(window_, L"磁盘上的文件已更改。是否将当前编辑另存为其他文件？",
                                        L"Zort", MB_YESNO | MB_ICONWARNING);
        return choice == IDYES && save(true);
    }
    if (result != SaveResult::saved) {
        MessageBoxW(window_, L"保存失败。当前编辑仍保留，请检查目标目录权限或另存为。", L"Zort", MB_OK | MB_ICONERROR);
        return false;
    }
    const bool changed_path = path_ != path;
    path_ = path_error ? path : absolute;
    if (bytes != original) {
        if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
        if (const auto updated = document_.replace(selection_, {0, 0}, document_.end(), bytes, adjusted_selection)) {
            selection_ = *updated;
            vertical_x_.reset();
        }
    }
    file_stamp_ = zort::file_stamp(path);
    saved_state_ = document_.state();
    update_title();
    if (changed_path) {
        cache_.clear();
        if (!workspace_.empty()) set_workspace(workspace_);
        sync_workspace();
        refresh();
    }
    if (!path_error && workspace_relative(workspace_, absolute)) {
        const auto repository = git_repository(workspace_);
        if (const auto relative = workspace_relative(repository, absolute)) {
            const auto assets = workspace_relative(repository, workspace_ / image_assets_folder);
            if (!git_.saved(window_, repository, *relative, assets.value_or(std::filesystem::path{}))) {
                MessageBoxW(window_, L"文档已保存。无法记录 Git 待同步任务，请检查 .git/zort-sync 的写入权限。",
                            L"Zort · Git", MB_OK | MB_ICONWARNING);
            }
            update_title();
        }
    }
    return true;
}

bool EditorWindow::maybe_save(bool exiting) {
    if (document_.state() == saved_state_) return true;
    if (exiting && workspace_relative(pull_repository_, path_)) {
        const auto choice = MessageBoxW(window_, L"Git 正在拉取原文件所在的仓库。是否将当前修改另存为后关闭？",
                                        L"Zort", MB_YESNOCANCEL | MB_ICONQUESTION);
        return choice == IDNO || (choice == IDYES && save(true));
    }
    const auto choice = MessageBoxW(window_, L"是否保存当前修改？", L"Zort", MB_YESNOCANCEL | MB_ICONQUESTION);
    return choice == IDNO || (choice == IDYES && save(false));
}

void EditorWindow::toggle_source() {
    stop_wheel_scroll();
    top_offset_ = 0.0f;
    source_ = !source_;
    cache_.clear();
    horizontal_ = 0.0f;
    vertical_x_.reset();
    if (auto view = GetSubMenu(GetMenu(window_), 1)) {
        CheckMenuItem(view, toggle_view, MF_BYCOMMAND | (source_ ? MF_CHECKED : MF_UNCHECKED));
    }
#ifdef ZORT_WINUI
    if (winui_shell_) winui_shell_->set_view(source_, sidebar_open_);
#endif
    update_scroll();
    ensure_visible();
    refresh();
}

void EditorWindow::command(UINT id) {
    close_language_field(true, language_has_focus());
    if (id != insert_link) close_link_form(true);
    switch (id) {
    case new_file:
        if (maybe_save()) {
            document_.reset({});
            path_.clear();
            file_stamp_.reset();
            saved_state_ = document_.state();
            opened_at_.reset();
            edited_at_.reset();
            reset_view();
            sync_workspace();
        }
        break;
    case open_file: {
        const auto path = choose_file(window_, false);
        if (!path.empty() && maybe_save()) load(path);
        break;
    }
    case save_file: save(false); break;
    case save_as: save(true); break;
    case exit_app: SendMessageW(window_, WM_CLOSE, 0, 0); break;
    case undo_edit: undo(false); break;
    case redo_edit: undo(true); break;
    case cut_text: clipboard_copy(true); break;
    case copy_text: clipboard_copy(false); break;
    case paste_text: clipboard_paste(); break;
    case all_text:
        selection_.anchor = {};
        move(document_.end(), true);
        break;
    case toggle_view: toggle_source(); break;
    default: workspace_command(id); break;
    }
}

bool EditorWindow::key_down(WPARAM key) {
    const bool ctrl = control();
    const bool extend = shift();
    if (composing_ && !ctrl) return false;
    if (ctrl) {
        switch (key) {
        case 'N': command(new_file); return true;
        case 'O': command(extend ? open_folder : open_file); return true;
        case 'S': command(extend ? save_as : save_file); return true;
        case 'Z': command(extend ? redo_edit : undo_edit); return true;
        case 'Y': command(redo_edit); return true;
        case 'X': command(cut_text); return true;
        case 'C': command(copy_text); return true;
        case 'V': command(paste_text); return true;
        case 'A': command(all_text); return true;
        case 'F': command(find_text); return true;
        case 'B': command(bold_text); return true;
        case 'I': command(extend ? insert_panel : italic_text); return true;
        case 'U': command(underline_text); return true;
        case 'K': command(insert_link); return true;
        case VK_OEM_5: command(toggle_sidebar); return true;
        case 'M':
            if (extend) command(toggle_view);
            return extend;
        default: break;
        }
    }
    switch (key) {
    case VK_F3: find_next(); return true;
    case VK_LEFT:
    case VK_RIGHT: {
        const bool forward = key == VK_RIGHT;
        if (extend || selection_.empty()) move(adjacent(selection_.caret, forward), extend);
        else move(forward ? selection_.end() : selection_.begin(), false);
        return true;
    }
    case VK_UP: vertical(-1, extend); return true;
    case VK_DOWN: vertical(1, extend); return true;
    case VK_PRIOR: vertical(-scroll_int(page_rows()), extend); return true;
    case VK_NEXT: vertical(scroll_int(page_rows()), extend); return true;
    case VK_HOME:
    case VK_END: {
        const bool end = key == VK_END;
        const auto index = ctrl ? (end ? document_.size() - 1 : 0) : selection_.caret.row;
        const auto& row = layout(index).projection;
        const Position next{index, row.source_offset(end ? row.text.size() : 0, !end)};
        move(extend ? next : visual_position(next), extend);
        return true;
    }
    case VK_BACK: erase(false); return true;
    case VK_DELETE: erase(true); return true;
    default: return false;
    }
}

void EditorWindow::character(wchar_t ch) {
    if (ch == L'\r' && suppress_popup_return_) { suppress_popup_return_ = false; return; }
    if (panel_open_) return;
    if (composing_ || (control() && !(GetKeyState(VK_MENU) & 0x8000))) return;
    if (ch == L'\r') {
        if (!source_ && selection_.empty()) {
            const auto here = selection_.caret;
            const auto& line = document_.line(here.row);
            const auto prefix = scan_paragraph(line.text);
            if (line.block.kind == RowKind::prose && (prefix.kind == ParagraphKind::bullet ||
                prefix.kind == ParagraphKind::ordered || prefix.kind == ParagraphKind::task || prefix.kind == ParagraphKind::quote)) {
                if (prefix.content == line.text.size()) {
                    replace({here.row, 0}, {here.row, line.text.size()}, {});
                } else {
                    std::string next(document_.newline());
                    next.append(prefix.indent, ' ');
                    if (prefix.kind == ParagraphKind::ordered) next += std::to_string(prefix.number + 1) + ". ";
                    else if (prefix.kind == ParagraphKind::task) next += "- [ ] ";
                    else if (prefix.kind == ParagraphKind::quote) next += "> ";
                    else next += "- ";
                    insert(next);
                }
                return;
            }
        }
        insert(document_.newline());
    } else if (ch == L'\t') {
        const auto here = selection_.caret;
        const auto& view = layout(here.row).projection;
        if (!source_ && view.kind == RowKind::table) {
            const auto& text = document_.line(here.row).text;
            if (shift()) {
                const auto at = text.rfind('|', here.byte > 1 ? here.byte - 2 : 0);
                if (at != text.npos) move({here.row, at + 1}, false);
            } else {
                const auto at = text.find('|', here.byte);
                if (at != text.npos && at + 1 < text.size()) move({here.row, at + 1}, false);
                else if (const auto next = adjacent({here.row, text.size() - 1}, true); next.row != here.row) move(next, false);
            }
            return;
        }
        insert("\t");
    } else if (ch >= 0xd800 && ch <= 0xdbff) {
        high_surrogate_ = ch;
    } else if (ch >= 0xdc00 && ch <= 0xdfff) {
        if (high_surrogate_) {
            const wchar_t pair[]{high_surrogate_, ch};
            insert(to_utf8(std::wstring_view(pair, 2)));
        }
        high_surrogate_ = 0;
    } else if (ch >= L' ' && ch != 0x7f) {
        high_surrogate_ = 0;
        insert(to_utf8(std::wstring_view(&ch, 1)));
    }
}

void EditorWindow::start_composition() {
    if (selection_.empty()) selection_.anchor = selection_.caret = visual_position(selection_.caret);
    composing_ = true;
    composition_.clear();
    composition_cursor_ = 0;
    caret_visible_ = true;
    ensure_visible();
    refresh();
}

void EditorWindow::read_composition(LPARAM changes) {
    const auto context = ImmGetContext(window_);
    if (!context) return;
    const auto read_string = [context](DWORD index) {
        const auto size = ImmGetCompositionStringW(context, index, nullptr, 0);
        if (size <= 0) return std::wstring{};
        std::wstring text(static_cast<std::size_t>(size) / sizeof(wchar_t), L'\0');
        const auto received = ImmGetCompositionStringW(context, index, text.data(), static_cast<DWORD>(size));
        if (received <= 0) return std::wstring{};
        text.resize(static_cast<std::size_t>(received) / sizeof(wchar_t));
        return text;
    };

    std::wstring committed;
    if (changes & GCS_RESULTSTR) committed = read_string(GCS_RESULTSTR);
    if (changes & GCS_COMPSTR) composition_ = read_string(GCS_COMPSTR);
    if (changes & (GCS_COMPSTR | GCS_CURSORPOS)) {
        const auto at = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
        composition_cursor_ = at > 0 ? std::min(static_cast<std::size_t>(at), composition_.size()) : 0;
    }
    ImmReleaseContext(window_, context);

    if (!committed.empty()) insert(to_utf8(committed));
    if (changes == 0 || ((changes & GCS_RESULTSTR) && !(changes & GCS_COMPSTR))) end_composition();
    else if (changes & GCS_COMPSTR) composing_ = true;
    refresh();
}

void EditorWindow::end_composition() {
    if (!composing_) return;
    composing_ = false;
    composition_.clear();
    composition_cursor_ = 0;
    refresh();
}

void EditorWindow::position_ime(float x, float y, float height) const {
    if (!composing_) return;
    if (const auto context = ImmGetContext(window_)) {
        CANDIDATEFORM form{};
        form.dwStyle = CFS_EXCLUDE;
        form.ptCurrentPos = {static_cast<LONG>(x * scale_), static_cast<LONG>((y + height) * scale_)};
        form.rcArea = {form.ptCurrentPos.x, static_cast<LONG>(y * scale_), form.ptCurrentPos.x + 2, form.ptCurrentPos.y};
        ImmSetCandidateWindow(context, &form);
        ImmReleaseContext(window_, context);
    }
}

void EditorWindow::trace(std::wstring_view event, Clock::time_point start) const {
    if (!tracing_) return;
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
    const auto line = std::wstring(L"Zort  ") + std::wstring(event) + L"  " + std::to_wstring(elapsed) + L" us\n";
    OutputDebugStringW(line.c_str());
}

}  // namespace zort
