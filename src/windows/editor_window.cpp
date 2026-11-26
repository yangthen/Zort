#include "windows/editor_window.h"

#include <imm.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace zort {
namespace {

constexpr float row_height = 38.0f;
constexpr float document_padding_top = 27.0f;
constexpr float inset = 14.0f;
constexpr UINT_PTR blink_timer = 1;
constexpr UINT_PTR repair_timer = 2;

constexpr D2D1_COLOR_F paper{0.997f, 0.996f, 0.990f, 1};
constexpr D2D1_COLOR_F ink{0.107f, 0.133f, 0.168f, 1};
constexpr D2D1_COLOR_F muted{0.310f, 0.355f, 0.390f, 1};
constexpr D2D1_COLOR_F code_paper{0.940f, 0.949f, 0.952f, 1};
constexpr D2D1_COLOR_F select_paper{0.785f, 0.862f, 0.947f, 1};
constexpr D2D1_COLOR_F caret_ink{0.065f, 0.320f, 0.450f, 1};

bool control() { return (GetKeyState(VK_CONTROL) & 0x8000) != 0; }
bool shift() { return (GetKeyState(VK_SHIFT) & 0x8000) != 0; }
bool is_fence(RowKind kind) { return kind == RowKind::fence_open || kind == RowKind::fence_close; }

UINT32 narrow(std::size_t value) { return static_cast<UINT32>(value); }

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
    AppendMenuW(file, MF_STRING, save_file, L"保存(&S)\tCtrl+S");
    AppendMenuW(file, MF_STRING, save_as, L"另存为(&A)…\tCtrl+Shift+S");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, exit_app, L"退出(&X)");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"文件(&F)");

    const auto view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, toggle_view, L"Markdown 源码\tCtrl+Shift+M");
    AppendMenuW(view, MF_STRING, toggle_sidebar, L"显示或隐藏工作区\tCtrl+\\");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"视图(&V)");
    SetMenu(window, menu);
}

}  // namespace

bool EditorWindow::initialize() {
    if (!canvas_.initialize()) return false;
    const auto factory = canvas_.text_factory();
    if (FAILED(factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, 17.0f, L"zh-CN", &normal_)) ||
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

bool EditorWindow::pre_translate(MSG& message) {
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
    case WM_COMMAND: command(LOWORD(wparam)); return 0;
#ifdef ZORT_WINUI
    case winui_command_message:
        if (winui_shell_ && GetActiveWindow() == window_) {
            const auto focus = GetFocus();
            if (wparam || !focus || winui_shell_->owns_focus(focus)) SetFocus(window_);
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
    case winui_scroll_message:
        if (static_cast<std::size_t>(wparam) != top_) scroll_to(static_cast<std::size_t>(wparam));
        return 0;
#endif
    case WM_NOTIFY: return lparam ? tree_notify(reinterpret_cast<NMHDR*>(lparam)) : 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_SIZE:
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
        size->ptMinTrackSize = {MulDiv(530, dpi ? dpi : 96, 96), MulDiv(490, dpi ? dpi : 96, 96)};
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE) close_panel();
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
        SetFocus(window_);
        const float x = static_cast<float>(GET_X_LPARAM(lparam)) / scale_;
        const float y = static_cast<float>(GET_Y_LPARAM(lparam)) / scale_;
        if (chrome_click(x, y)) return 0;
        const auto bounds = area();
        if (y < bounds.bottom) {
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
    case WM_MOUSEMOVE:
        if (dragging_ && (wparam & MK_LBUTTON)) {
            const float y = static_cast<float>(GET_Y_LPARAM(lparam)) / scale_;
            if (y < body_top()) scroll_to(top_ > 0 ? top_ - 1 : 0);
            if (y >= area().bottom) scroll_to(top_ + 1);
            move(point(static_cast<float>(GET_X_LPARAM(lparam)) / scale_, y), true);
        } else if (chrome_hover(static_cast<float>(GET_X_LPARAM(lparam)) / scale_,
                                static_cast<float>(GET_Y_LPARAM(lparam)) / scale_)) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
            TrackMouseEvent(&track);
        }
        return 0;
    case WM_MOUSELEAVE: if (hovered_) { hovered_ = 0; refresh(); } return 0;
    case WM_SETCURSOR: {
        if (LOWORD(lparam) != HTCLIENT) break;
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(window_, &cursor);
        const auto bounds = area();
        const float x = static_cast<float>(cursor.x) / scale_, y = static_cast<float>(cursor.y) / scale_;
        const auto panel = panel_bounds(bounds);
        const bool in_panel = panel_open_ && x >= panel.left && x < panel.right && y >= panel.top && y < panel.bottom;
        const bool in_chrome = in_panel || x < bounds.sidebar || x >= bounds.width || y < body_top() || y >= bounds.bottom;
        const auto cursor_id = !in_panel && sidebar_control(bounds, x, y) ? IDC_HAND
            : in_chrome ? IDC_ARROW : IDC_IBEAM;
        SetCursor(LoadCursorW(nullptr, cursor_id));
        return TRUE;
    }
    case WM_LBUTTONUP:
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
        if (dragging_) ReleaseCapture();
        dragging_ = false;
        return 0;
    case WM_CAPTURECHANGED:
        dragging_ = false;
        if (sidebar_pressed_) {
            sidebar_pressed_ = 0;
            refresh();
        }
        return 0;
    case WM_MOUSEWHEEL: {
        if (panel_open_) return 0;
        wheel_ += GET_WHEEL_DELTA_WPARAM(wparam);
        const int step = wheel_ / WHEEL_DELTA;
        wheel_ %= WHEEL_DELTA;
        if (step == 0) return 0;
        if (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) {
            horizontal_ = std::max(0.0f, horizontal_ - static_cast<float>(step) * 64.0f);
            refresh();
        } else {
            UINT lines{};
            if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
            const auto per_step = lines == WHEEL_PAGESCROLL ? page_rows() : lines;
            scroll_to(move_rows(top_, -step * scroll_int(per_step), document_.size() - 1));
        }
        return 0;
    }
    case WM_VSCROLL: scroll_window(LOWORD(wparam)); return 0;
    case WM_IME_SETCONTEXT:
        return DefWindowProcW(window_, message, wparam, lparam & ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW));
    case WM_IME_STARTCOMPOSITION: start_composition(); return 0;
    case WM_IME_COMPOSITION: read_composition(lparam); return 0;
    case WM_IME_ENDCOMPOSITION: end_composition(); return 0;
    case WM_CLOSE:
        if (maybe_save()) {
#ifdef ZORT_WINUI
            if (winui_shell_) winui_shell_->close();
#endif
            DestroyWindow(window_);
        }
        return 0;
    case WM_DESTROY:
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
#ifdef ZORT_WINUI
    if (winui_shell_) size.right = std::max(0L, size.right - static_cast<LONG>(winui_scroll_width * scale_ + .5f));
#endif
    const float width = static_cast<float>(size.right) / scale_;
    const float bottom = static_cast<float>(size.bottom) / scale_;
    const float sidebar = sidebar_open_ && width >= 620 ? std::clamp(width * .205f, 174.0f, 238.0f) : 0;
    const float margin = std::max(24.0f, (width - sidebar - 1110.0f) / 2.0f);
    return {width, bottom, sidebar + margin, width - margin, sidebar,
            static_cast<UINT>(size.right), static_cast<UINT>(size.bottom)};
}

float EditorWindow::text_x(const Area& bounds) const { return bounds.left + inset - horizontal_; }

float EditorWindow::row_advance(std::size_t row) const {
    return !source_ && document_.line(row).block.kind == RowKind::table_rule ? 4.0f : row_height;
}

float EditorWindow::visible_row_y(std::size_t row) const {
    auto y = first_row_y();
    for (auto index = top_; index < row; ++index) y += row_advance(index);
    return y;
}

float EditorWindow::row_text_top(const Layout& row) const {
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
        constexpr float heading_sizes[]{0.0f, 29.0f, 25.0f, 22.0f, 19.0f, 17.0f, 16.0f};
        const DWRITE_TEXT_RANGE range{0, narrow(text.size())};
        result->SetFontSize(heading_sizes[projection.heading], range);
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

EditorWindow::Layout& EditorWindow::layout(std::size_t row) {
    const auto& line = document_.line(row);
    auto& item = cache_[row];
    const bool header = !source_ && line.block.kind == RowKind::prose && row + 1 < document_.size() &&
                        document_.line(row + 1).block.kind == RowKind::table_rule && is_pipe_row(line.text);
    if (item.stamp != line.stamp || item.table_header != header) {
        item.stamp = line.stamp;
        item.table_header = header;
        item.projection = project(line, source_, header);
        item.text = make_layout(item.projection, item.projection.text);
        if (header && item.text) item.text->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {0, narrow(item.projection.text.size())});
        item.clusters.clear();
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
        context->Clear(paper);
        context->PushAxisAlignedClip(D2D1::RectF(bounds.sidebar, body_top(), bounds.width, bounds.bottom), D2D1_ANTIALIAS_MODE_ALIASED);
        auto y = first_row_y();
        auto row = top_;
        for (; row < document_.size() && y < bounds.bottom; ++row) {
            draw_row(row, y, bounds);
            y += row_advance(row);
        }
        context->PopAxisAlignedClip();
        if (!winui) draw_chrome(bounds);
        submitted = canvas_.present();
#ifdef ZORT_WINUI
        if (winui_shell_) {
            const auto caret = cache_.find(selection_.caret.row);
            winui_shell_->set_paragraph(caret == cache_.end() ? 0 : caret->second.projection.heading);
        }
#endif
        trim_cache(row);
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

void EditorWindow::draw_row(std::size_t index, float y, const Area& bounds) {
    auto& row = layout(index);
    const auto kind = row.projection.kind;
    const auto context = canvas_.context();
    auto x = row_x(row, bounds);
    const auto text_y = y + row_text_top(row);
    if (kind == RowKind::table_rule) { draw_block(row, bounds, y, x); return; }
    if (kind == RowKind::code || is_fence(kind)) {
        context->FillRectangle(D2D1::RectF(bounds.left, y, bounds.right, y + row_height), canvas_.brush(code_paper));
        if (kind == RowKind::fence_open) {
            const auto& line = document_.line(index);
            auto info = std::string_view(line.text).substr(line.block.content_begin);
            info = info.substr(0, info.find_first_of(" \t"));
            info = info.substr(0, std::min<std::size_t>(info.size(), 128));
            const auto label = info.empty() ? std::wstring(L"代码") : to_utf16(info);
            context->DrawText(label.data(), narrow(label.size()), note_.Get(),
                              D2D1::RectF(bounds.left + inset, y + 11.0f, bounds.right - inset, y + row_height),
                              canvas_.brush(muted), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            x = bounds.left + inset;
        }
    }

    context->PushAxisAlignedClip(D2D1::RectF(bounds.left, y, bounds.right, y + row_height), D2D1_ANTIALIAS_MODE_ALIASED);
    draw_block(row, bounds, y, x);
    if (!selection_.empty() && !composing_) draw_selection(row, index, x, text_y, bounds);
    const auto brush = canvas_.brush(ink);
    if (selection_.caret.row == index && composing_ && !is_fence(kind)) {
        draw_composition(row, x, text_y, brush);
    } else {
        if (row.text && !row.projection.text.empty()) {
            draw_styled_text(row, x, text_y);
        }
        if (focused_ && selection_.caret.row == index && (caret_visible_ || composing_)) {
            const auto at = row.projection.display_offset(selection_.caret.byte);
            const auto caret = text_caret(row.text.Get(), at, row.projection.text.size());
            const auto caret_x = kind == RowKind::fence_open ? bounds.left + inset - 6.0f : x + caret.x;
            context->FillRectangle(D2D1::RectF(caret_x, text_y + caret.y, caret_x + 1.5f,
                                                text_y + caret.y + caret.height), canvas_.brush(caret_ink));
            position_ime(caret_x, text_y + caret.y, caret.height);
        }
    }
    context->PopAxisAlignedClip();
}

void EditorWindow::draw_selection(const Layout& row, std::size_t index, float x, float y, const Area& bounds) {
    const auto first = selection_.begin();
    const auto last = selection_.end();
    if (index < first.row || index > last.row) return;
    const auto begin = index == first.row ? row.projection.display_offset(first.byte) : 0;
    const auto end = index == last.row ? row.projection.display_offset(last.byte) : row.projection.text.size();
    const auto brush = canvas_.brush(select_paper);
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

void EditorWindow::draw_composition(Layout& row, float x, float y, ID2D1SolidColorBrush* brush) {
    auto text = row.projection.text;
    const auto start = selection_.begin();
    const auto finish = selection_.end();
    const auto at = row.projection.display_offset(selection_.caret.byte);
    const auto from = start.row == finish.row ? row.projection.display_offset(start.byte) : at;
    const auto to = start.row == finish.row ? row.projection.display_offset(finish.byte) : at;
    text.replace(from, to - from, composition_);
    auto temp = make_layout(row.projection, text);
    if (!temp) return;
    if (!composition_.empty()) temp->SetUnderline(TRUE, DWRITE_TEXT_RANGE{narrow(from), narrow(composition_.size())});
    const auto context = canvas_.context();
    context->DrawTextLayout(D2D1::Point2F(x, y), temp.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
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

Position EditorWindow::point(float x, float y) {
    const auto bounds = area();
    const auto first = first_row_y();
    const auto last = std::max(first, bounds.bottom - 1.0f);
    auto remaining = std::clamp(y, first, last) - first;
    auto row = top_;
    while (row + 1 < document_.size() && remaining >= row_advance(row)) remaining -= row_advance(row++);
    return point_in_row(row, x);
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
        if (source_ || (!is_fence(document_.line(next).block.kind) && document_.line(next).block.kind != RowKind::table_rule)) {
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
    const auto target = move_rows(selection_.caret.row, amount, document_.size() - 1);
    if (target == selection_.caret.row) return;
    if (!vertical_x_) {
        const auto& row = layout(selection_.caret.row);
        const auto at = row.projection.display_offset(selection_.caret.byte);
        vertical_x_ = row_x(row, area()) - text_x(area()) + text_caret(row.text.Get(), at, row.projection.text.size()).x;
    }
    const auto wanted = *vertical_x_;
    auto row = target;
    if (!source_) {
        const int step = amount < 0 ? -1 : 1;
        while ((is_fence(document_.line(row).block.kind) || document_.line(row).block.kind == RowKind::table_rule) &&
               row != selection_.caret.row) {
            const auto next = move_rows(row, step, document_.size() - 1);
            if (next == row) break;
            row = next;
        }
    }
    move(point_in_row(row, text_x(area()) + wanted), extend);
    vertical_x_ = wanted;
}

std::size_t EditorWindow::page_rows() const {
    const auto height = std::max(0.0f, area().bottom - first_row_y());
    return std::max<std::size_t>(1, static_cast<std::size_t>(height / row_height));
}

void EditorWindow::ensure_visible() {
    const auto caret_row = selection_.caret.row;
    const auto page = page_rows();
    if (caret_row < top_) scroll_to(caret_row);
    if (caret_row >= top_ + page) scroll_to(caret_row - page + 1);

    const auto& row = layout(caret_row);
    const auto offset = row.projection.display_offset(selection_.caret.byte);
    const auto caret = text_caret(row.text.Get(), offset, row.projection.text.size());
    const auto bounds = area();
    const auto width = std::max(1.0f, bounds.right - bounds.left - inset * 2.0f);
    const auto position = caret.x + row_x(row, bounds) - text_x(bounds);
    if (position < horizontal_) horizontal_ = std::max(0.0f, position - 12.0f);
    if (position > horizontal_ + width) horizontal_ = position - width + 12.0f;
}

void EditorWindow::update_scroll() {
#ifdef ZORT_WINUI
    if (winui_shell_) {
        winui_shell_->set_scroll(top_, document_.size(), page_rows());
        return;
    }
#endif
    SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS, 0, scroll_int(document_.size() - 1),
                    static_cast<UINT>(page_rows()), scroll_int(top_), 0};
    SetScrollInfo(window_, SB_VERT, &info, TRUE);
}

void EditorWindow::scroll_to(std::size_t row) {
    const auto page = page_rows();
    top_ = std::min(row, document_.size() > page ? document_.size() - page : 0);
    update_scroll();
    refresh();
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
    if (title != title_) {
        title_ = std::move(title);
        SetWindowTextW(window_, title_.c_str());
    }
}

void EditorWindow::reset_view() {
    top_ = 0;
    horizontal_ = 0.0f;
    vertical_x_.reset();
    cache_.clear();
    selection_ = {};
    end_composition();
    const auto& row = layout(0).projection;
    selection_ = {{0, row.source_offset(0, true)}, {0, row.source_offset(0, true)}};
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
    if (const auto after = document_.replace(selection_, begin, end, text, result)) {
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
        auto kind = document_.line(begin.row).block.kind;
        if (kind == RowKind::fence_close && begin.row > 0) {
            const auto previous = begin.row - 1;
            begin = end = {previous, document_.line(previous).text.size()};
            kind = document_.line(previous).block.kind;
        }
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
    const auto here = selection_.caret;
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
    std::string text;
    if (auto block = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* data = static_cast<const wchar_t*>(GlobalLock(block))) {
            const auto count = GlobalSize(block) / sizeof(wchar_t);
            const auto* end = std::find(data, data + count, L'\0');
            text = to_utf8(std::wstring_view(data, static_cast<std::size_t>(end - data)));
            GlobalUnlock(block);
        }
    }
    CloseClipboard();
    if (!text.empty()) insert(text);
}

bool EditorWindow::load(const std::filesystem::path& path) {
    const auto start = Clock::now();
    const auto file = read_file(path);
    if (!file) {
        MessageBoxW(window_, L"无法读取文件。请检查文件权限，或确认文件未在读取时被替换。", L"Zort", MB_OK | MB_ICONERROR);
        return false;
    }
    if (!document_.reset(file->bytes)) {
        MessageBoxW(window_, L"请选择有效的 UTF-8 文本文件。", L"Zort", MB_OK | MB_ICONERROR);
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
    sync_workspace();
    return true;
}

bool EditorWindow::save(bool as) {
    auto path = path_;
    if (as || path.empty()) {
        const auto name = path_.empty() ? (workspace_ / L"未命名.md").wstring() : path_.wstring();
        path = choose_file(window_, true, name);
        if (path.empty()) return false;
    }
    const auto expected = !as && !path_.empty() ? file_stamp_ : zort::file_stamp(path);
    const auto result = write_file(path, document_.bytes(), expected);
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
    path_ = path;
    file_stamp_ = zort::file_stamp(path);
    saved_state_ = document_.state();
    update_title();
    if (changed_path) {
        if (!workspace_.empty()) set_workspace(workspace_);
        sync_workspace();
    }
    return true;
}

bool EditorWindow::maybe_save() {
    if (document_.state() == saved_state_) return true;
    const auto choice = MessageBoxW(window_, L"是否保存当前修改？", L"Zort", MB_YESNOCANCEL | MB_ICONQUESTION);
    return choice == IDNO || (choice == IDYES && save(false));
}

void EditorWindow::toggle_source() {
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
    ensure_visible();
    refresh();
}

void EditorWindow::command(UINT id) {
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
        move({index, row.source_offset(end ? row.text.size() : 0, !end)}, extend);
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
