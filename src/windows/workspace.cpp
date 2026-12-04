#include "windows/editor_window.h"
#include "windows/workspace_items.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <memory>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace zort {
namespace {

constexpr D2D1_COLOR_F rail{0.946f, 0.951f, 0.979f, 1};
constexpr D2D1_COLOR_F surface{0.993f, 0.992f, 1.0f, 1};
constexpr D2D1_COLOR_F border{0.867f, 0.875f, 0.925f, 1};
constexpr D2D1_COLOR_F active{0.901f, 0.891f, 0.976f, 1};
constexpr D2D1_COLOR_F accent{0.34f, 0.26f, 0.65f, 1};
constexpr D2D1_COLOR_F ink{0.127f, 0.152f, 0.236f, 1};
constexpr D2D1_COLOR_F quiet{0.37f, 0.41f, 0.54f, 1};

bool contains(const D2D1_RECT_F& box, float x, float y) {
    return box.left <= x && x < box.right && box.top <= y && y < box.bottom;
}

D2D1_RECT_F folder_button(float sidebar) {
    return {12, sidebar_open_folder_top, sidebar - 12, sidebar_open_folder_top + 36};
}

D2D1_RECT_F new_note_button(float bottom) {
    return {9, bottom - sidebar_footer + 5, 42, bottom - 5};
}

struct Entry {
    std::filesystem::path path;
    bool directory{};
    bool loaded{};
};

constexpr wchar_t render_host_class[] = L"Zort.RenderHost";

Entry* entry(HWND tree, HTREEITEM item) {
    TVITEMW value{};
    value.mask = TVIF_PARAM;
    value.hItem = item;
    return item && TreeView_GetItem(tree, &value) ? reinterpret_cast<Entry*>(value.lParam) : nullptr;
}

HTREEITEM add_entry(HWND tree, HTREEITEM parent, const std::filesystem::path& path, bool directory) {
    auto data = std::make_unique<Entry>(Entry{path, directory});
    auto name = path.filename().wstring();
    if (name.empty()) name = path.wstring();
    TVINSERTSTRUCTW insert{};
    insert.hParent = parent;
    insert.hInsertAfter = TVI_LAST;
    insert.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    insert.item.pszText = name.data();
    insert.item.lParam = reinterpret_cast<LPARAM>(data.get());
    insert.item.cChildren = directory ? 1 : 0;
    insert.item.iImage = insert.item.iSelectedImage = directory ? 0 : 1;
    const auto item = TreeView_InsertItem(tree, &insert);
    if (item) data.release();
    return item;
}

}  // namespace

bool workspace_name_equal(std::wstring_view a, std::wstring_view b) {
    if (a.empty() || b.empty()) return a == b;
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::optional<std::filesystem::path> workspace_relative(const std::filesystem::path& root,
                                                        const std::filesystem::path& file) {
    if (root.empty() || file.empty()) return {};
    auto part = file.begin();
    for (const auto& folder : root) {
        if (part == file.end() || !workspace_name_equal(folder.native(), part->native())) return {};
        ++part;
    }
    if (part == file.end()) return {};
    std::filesystem::path relative;
    for (; part != file.end(); ++part) relative /= *part;
    return relative;
}

std::vector<EditorWindow::Control> EditorWindow::toolbar(const Area& a) const {
    std::vector<Control> buttons;
    buttons.reserve(toolbar_items.size() + 4);
    const auto add = [&buttons](float x, float width, const ChromeItem& item) {
        buttons.push_back({D2D1::RectF(x, 9, x + width, 45), item.command, item.label, item.glyph});
    };
    constexpr ChromeItem insert{insert_panel, L"插入", L"\ue710", 76};
    constexpr ChromeItem sidebar_toggle{toggle_sidebar, L"工作区", L"\ue8b7"};
    constexpr ChromeItem more{more_tools, L"更多工具", L"\ue712", 30};
    constexpr float gap = 2;
    const auto insert_left = a.width - 13 - insert.width;
    const auto tools_right = insert_left - 6;
    const auto toggle_width = a.sidebar == 0 ? sidebar_toggle.width + gap : 0.0f;
    const auto available = tools_right - a.sidebar - 12 - toggle_width;

    float used = 0;
    for (const auto& item : toolbar_items) used += item.width + gap;
    const bool overflow = used > available;
    auto shown = toolbar_items.size();
    if (overflow) {
        const auto limit = available - more.width - gap;
        while (shown && (used > limit || !toolbar_items[shown - 1].command)) {
            used -= toolbar_items[--shown].width + gap;
        }
    }

    auto x = tools_right - used - toggle_width - (overflow ? more.width + gap : 0.0f);
    if (toggle_width > 0) {
        add(x, sidebar_toggle.width, sidebar_toggle);
        x += toggle_width;
    }
    for (std::size_t i = 0; i < shown; ++i) {
        const auto& item = toolbar_items[i];
        add(x, item.width, item);
        x += item.width + gap;
    }
    if (overflow) add(x, more.width, more);
    add(insert_left, insert.width, insert);
    return buttons;
}

D2D1_RECT_F EditorWindow::panel_bounds(const Area& a) const {
    const auto right = a.width - 13;
    const auto bottom = std::min(484.0f, a.bottom - 5.0f);
    return D2D1::RectF(right - 258, toolbar_height - 4, right, bottom);
}

std::vector<EditorWindow::Control> EditorWindow::panel_controls(const Area& a) const {
    const auto bounds = panel_bounds(a);
    std::vector<Control> items;
    items.reserve(block_items.size() + insert_items.size());
    for (std::size_t i = 0; i < block_items.size(); ++i) {
        const auto& item = block_items[i];
        const float x = bounds.left + 14 + static_cast<float>(i % 5) * 46;
        const float y = bounds.top + 12 + static_cast<float>(i / 5) * 36;
        items.push_back({D2D1::RectF(x, y, x + 43, y + 32), item.command, item.label, item.glyph});
    }
    const float h = std::min(37.0f, (bounds.bottom - bounds.top - 121) / static_cast<float>(insert_items.size()));
    for (std::size_t i = 0; i < insert_items.size(); ++i) {
        const auto& item = insert_items[i];
        const auto y = bounds.top + 111 + static_cast<float>(i) * h;
        items.push_back({D2D1::RectF(bounds.left + 10, y, bounds.right - 10, y + h - 1), item.command, item.label, item.glyph});
    }
    return items;
}

void EditorWindow::draw_chrome(const Area& a) {
    const auto ctx = canvas_.context();
    const auto box = [](float left, float top, float right, float bottom) { return D2D1::RectF(left, top, right, bottom); };
    const auto label = [&](std::wstring_view str, D2D1_RECT_F r, IDWriteTextFormat* font, D2D1_COLOR_F color) {
        ctx->DrawText(str.data(), static_cast<UINT32>(str.size()), font, r, canvas_.brush(color),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };
    const auto rounded = [&](D2D1_RECT_F r, float radius, D2D1_COLOR_F color) {
        ctx->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), canvas_.brush(color));
    };
    const auto graphic = [&](UINT id, float x, float y, D2D1_COLOR_F color) {
        const auto paint = canvas_.brush(color);
        const auto stroke = [&](float l, float t, float r, float b) { ctx->DrawLine({x + l, y + t}, {x + r, y + b}, paint, 1.25f); };
        switch (id) {
        case ordered_list:
            stroke(1, 1, 3, 1); stroke(3, 1, 3, 6); stroke(1, 6, 5, 6);
            stroke(1, 9, 4, 9); stroke(4, 9, 4, 11); stroke(4, 11, 1, 14); stroke(1, 14, 5, 14);
            stroke(8, 3, 16, 3); stroke(8, 8, 16, 8); stroke(8, 13, 16, 13); return true;
        case indent_list: case outdent_list: {
            const float start = id == indent_list ? 1.0f : 6.0f, end = id == indent_list ? 6.0f : 1.0f;
            stroke(0, 2, 16, 2); stroke(0, 14, 16, 14);
            stroke(9, 6, 16, 6); stroke(9, 10, 16, 10);
            stroke(start, 8, end, 8); stroke(end, 8, 3.5f, 5.5f); stroke(end, 8, 3.5f, 10.5f);
            return true;
        }
        case strike_text:
            label(L"S", box(x + 3, y - 4, x + 16, y + 20), chrome_font_.Get(), color);
            stroke(0, 8, 16, 8); return true;
        case highlight_text:
            stroke(3, 10, 11, 2); stroke(11, 2, 15, 6); stroke(15, 6, 7, 13); stroke(7, 13, 3, 10);
            ctx->FillRectangle(box(x + 1, y + 14, x + 16, y + 16), canvas_.brush({1, .79f, .28f, 1}));
            return true;
        case choose_table:
            ctx->DrawRectangle(box(x + 1, y + 1, x + 15, y + 14), paint, 1.3f);
            stroke(1, 5, 15, 5); stroke(6, 5, 6, 14); stroke(10, 5, 10, 14); return true;
        case insert_rule:
            stroke(1, 8, 15, 8); return true;
        case insert_quote:
            label(L"❝", box(x, y - 3, x + 17, y + 18), chrome_font_.Get(), color); return true;
        default: return false;
        }
    };
    ctx->FillRectangle(box(a.sidebar, 0, a.width, toolbar_height), canvas_.brush(surface));
    ctx->DrawLine({a.sidebar, toolbar_height}, {a.width, toolbar_height}, canvas_.brush(border));
    for (const auto& item : toolbar(a)) {
        const auto& r = item.bounds;
        if (!item.command) {
            ctx->DrawLine({r.left + 4, 15}, {r.left + 4, 39}, canvas_.brush(border));
            continue;
        }
        const bool insert = item.command == insert_panel;
        if (hovered_ == item.command || insert) rounded(r, 8, hovered_ == item.command || panel_open_ ? active : rail);
        if (item.command == choose_paragraph) {
            const auto row = cache_.find(selection_.caret.row);
            const auto level = row == cache_.end() ? 0 : row->second.projection.heading;
            const std::wstring name = level ? L"标题 " + std::to_wstring(level) : L"正文";
            label(name, box(r.left + 9, 17, r.right - 20, r.bottom), chrome_font_.Get(), ink);
            label(L"\ue70d", box(r.right - 18, 19, r.right - 2, r.bottom), icon_font_.Get(), quiet);
            continue;
        }
        const auto x = insert ? r.left + 10 : (r.left + r.right) / 2 - 8;
        if (!graphic(item.command, x, 19, ink)) label(item.icon, box(x, 18, r.right, r.bottom), icon_font_.Get(), insert ? accent : ink);
        if (item.command == choose_color) {
            ctx->FillRectangle(box(x + 1, 34, x + 15, 36), canvas_.brush({.706f, .137f, .26f, 1}));
        }
        if (insert) label(L"插入", box(r.left + 31, 17, r.right, r.bottom), chrome_font_.Get(), accent);
    }
    if (!panel_open_) return;
    const auto panel = panel_bounds(a);
    rounded(box(panel.left + 2, panel.top + 4, panel.right + 3, panel.bottom + 4), 11, border);
    rounded(panel, 11, surface);
    ctx->DrawRoundedRectangle(D2D1::RoundedRect(panel, 11, 11), canvas_.brush(border));
    ctx->DrawLine({panel.left + 15, panel.top + 88}, {panel.right - 15, panel.top + 88}, canvas_.brush(border));
    label(L"插入内容", box(panel.left + 20, panel.top + 93, panel.right - 16, panel.top + 114), note_.Get(), quiet);
    const auto items = panel_controls(a);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        const auto& r = item.bounds;
        if (i == panel_focus_) rounded(r, 7, active);
        if (i < block_items.size()) {
            const auto is_text = i < 7;
            if (!graphic(item.command, r.left + 13, r.top + 8, ink)) {
                label(item.icon, box(r.left + (i == 0 ? 16.0f : 11.0f), r.top + 5.0f, r.right, r.bottom),
                      is_text ? chrome_font_.Get() : icon_font_.Get(), ink);
            }
        } else {
            const auto y = (r.top + r.bottom) / 2 - 10;
            rounded(box(r.left + 6, y - 2, r.left + 31, y + 22), 6, rail);
            if (!graphic(item.command, r.left + 10, y + 3, accent)) {
                label(item.icon, box(r.left + 10, y + 2, r.left + 31, r.bottom), icon_font_.Get(), accent);
            }
            label(item.label, box(r.left + 44, y, r.right - 24, r.bottom), chrome_font_.Get(), ink);
            if (item.command == choose_table || item.command == choose_date || item.command == choose_emoji) {
                label(L"\ue76c", box(r.right - 22, y + 2, r.right - 2, r.bottom), icon_font_.Get(), quiet);
            }
        }
    }
}

void EditorWindow::draw_sidebar(HDC dc, const Area& a) {
    if (!a.sidebar) return;
    const auto px = [this](float value) { return static_cast<LONG>(value * scale_ + .5f); };
    const auto fill = [&](float l, float t, float r, float b, COLORREF tone) {
        const auto brush = CreateSolidBrush(tone);
        const RECT rect{px(l), px(t), px(r), px(b)};
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    };
    const auto old_font = tree_font_ ? SelectObject(dc, tree_font_) : nullptr;
    const auto old_mode = SetBkMode(dc, TRANSPARENT);
    const auto label = [&](float x, float y, std::wstring_view value, COLORREF color) {
        SetTextColor(dc, color);
        TextOutW(dc, px(x), px(y), value.data(), static_cast<int>(value.size()));
    };
    const auto height = static_cast<float>(a.height_px) / scale_;
    const auto footer = a.bottom - sidebar_footer;
    const auto draw_button = [&](const D2D1_RECT_F& bounds, UINT id, COLORREF normal) {
        const bool hovered = hovered_ == id;
        const auto color = !hovered ? normal
            : sidebar_pressed_ == id ? RGB(209, 199, 245) : RGB(222, 214, 249);
        fill(bounds.left, bounds.top, bounds.right, bounds.bottom, color);
    };
    fill(0, 0, a.sidebar, height, RGB(241, 243, 250));
    fill(a.sidebar - 1, 0, a.sidebar, height, RGB(222, 224, 237));
    fill(13, footer, a.sidebar - 13, footer + 1, RGB(222, 224, 237));
    if (workspace_.empty()) {
        const auto button = folder_button(a.sidebar);
        draw_button(button, open_folder, RGB(230, 226, 249));
        label(button.left + 12, button.top + 9, L"打开文件夹", RGB(87, 66, 166));
    }
    const auto button = new_note_button(a.bottom);
    if (hovered_ == new_file) draw_button(button, new_file, RGB(241, 243, 250));
    label(button.left + 8, button.top + 6, L"＋", RGB(87, 66, 166));
    if (old_font) SelectObject(dc, old_font);
    SetBkMode(dc, old_mode);
}

float EditorWindow::row_x(const Layout& row, const Area& a) const {
    auto x = text_x(a);
    if (row.projection.kind == RowKind::code || row.projection.kind == RowKind::fence_open) x += code_padding;
    if (row.projection.paragraph.kind != ParagraphKind::text && row.projection.paragraph.kind != ParagraphKind::rule) {
        x += 27.0f + static_cast<float>(std::min<std::size_t>(row.projection.paragraph.indent, 24)) * 7;
    }
    if (row.projection.paragraph.kind == ParagraphKind::callout) x += 28;
    if (row.projection.alignment != TextAlignment::left && row.text) {
        DWRITE_TEXT_METRICS metrics{};
        if (SUCCEEDED(row.text->GetMetrics(&metrics))) {
            const auto free = std::max(0.0f, a.right - a.left - metrics.width);
            x += row.projection.alignment == TextAlignment::center ? free / 2 : free;
        }
    }
    return x;
}

void EditorWindow::draw_block(const Layout& row, const Area& a, float y, float x) {
    const auto ctx = canvas_.context();
    if (row.projection.columns) {
        const float start = std::max(a.left, x - 8);
        const float right = std::min(a.right, x - 8 + static_cast<float>(row.projection.columns) * 138);
        if (right <= start) return;
        const float bottom = y + (row.projection.kind == RowKind::table_rule ? 4 : 38);
        ctx->FillRectangle(D2D1::RectF(start, y, right, bottom), canvas_.brush(row.table_header ? rail : surface));
        ctx->DrawLine({start, y}, {right, y}, canvas_.brush(border));
        ctx->DrawLine({right, y}, {right, bottom}, canvas_.brush(border));
        for (float at = x - 8; at < right; at += 138) {
            if (at >= start) ctx->DrawLine({at, y}, {at, bottom}, canvas_.brush(border));
        }
        ctx->DrawLine({start, bottom - 1}, {right, bottom - 1}, canvas_.brush(border));
        return;
    }
    const auto kind = row.projection.paragraph.kind;
    if (kind == ParagraphKind::text) return;
    if (kind == ParagraphKind::rule) {
        ctx->DrawLine({a.left, y + 19}, {a.right, y + 19}, canvas_.brush(border), 1.5f);
        return;
    }
    if (kind == ParagraphKind::callout) {
        const auto r = D2D1::RectF(std::max(a.left, x - 54), y + 4, a.right - 12, y + 35);
        if (r.right <= r.left) return;
        ctx->FillRoundedRectangle(D2D1::RoundedRect(r, 5, 5), canvas_.brush(rail));
        constexpr std::wstring_view label = L"提示";
        ctx->DrawText(label.data(), static_cast<UINT32>(label.size()), note_.Get(),
                      D2D1::RectF(x - 43, y + 10, x - 9, y + 35), canvas_.brush(accent), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        return;
    }
    if (kind == ParagraphKind::quote) {
        ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - 20, y + 6, x - 17, y + 32), 1.5f, 1.5f),
                                  canvas_.brush(accent));
        return;
    }
    if (kind == ParagraphKind::task) {
        const auto check = D2D1::RoundedRect(D2D1::RectF(x - 23, y + 12, x - 9, y + 26), 3, 3);
        if (row.projection.paragraph.checked) {
            ctx->FillRoundedRectangle(check, canvas_.brush(accent));
            ctx->DrawLine({x - 20, y + 19}, {x - 17, y + 22}, canvas_.brush(surface), 1.3f);
            ctx->DrawLine({x - 17, y + 22}, {x - 12, y + 16}, canvas_.brush(surface), 1.3f);
        } else ctx->DrawRoundedRectangle(check, canvas_.brush(accent), 1.2f);
        return;
    }
    if (kind == ParagraphKind::bullet) {
        ctx->FillEllipse(D2D1::Ellipse({x - 15, y + 19}, 2.6f, 2.6f), canvas_.brush(accent));
    } else {
        const auto number = std::to_wstring(row.projection.paragraph.number) + L".";
        ctx->DrawText(number.data(), static_cast<UINT32>(number.size()), note_.Get(),
                      D2D1::RectF(x - 26, y + 10, x - 3, y + 36), canvas_.brush(quiet), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void EditorWindow::draw_code_text(Layout& row, std::size_t index, float x, float y) {
    const auto ctx = canvas_.context();
    const auto device = canvas_.device_generation();
    const auto state = document_.state();
    if (device != code_device_) {
        code_brushes_ = {};
        code_device_ = device;
    }
    if (row.code_state != state || row.code_device != device) {
        row.text->SetDrawingEffect(nullptr, {0, static_cast<UINT32>(row.projection.text.size())});
        // GitHub Light colors from https://github.com/highlightjs/highlight.js/blob/main/src/styles/github.css
        constexpr UINT32 palette[]{
            0xD73A49, // Keyword
            0x032F62, // String, character and regular expression
            0x005CC5, // Number
            0x6A737D, // Comment
            0x005CC5, // Directive
            0x6F42C1, // Function or method
            0x005CC5, // Variable or parameter
            0x22863A, // Property or object key, using the theme's tag green
            0xE36209, // Built-in or web API
        };
        static_assert(std::size(palette) == static_cast<std::size_t>(CodeColor::count) - 1);
        const auto& line = document_.line(index);
        const auto colors = highlighting_.colors(document_, index);
        for (std::size_t start = 0; start < colors.size();) {
            const auto color = colors[start];
            auto end = start + 1;
            while (end < colors.size() && colors[end] == color) ++end;
            if (color != CodeColor::plain) {
                const auto i = static_cast<std::size_t>(color) - 1;
                auto& brush = code_brushes_[i];
                if (!brush) ctx->CreateSolidColorBrush(D2D1::ColorF(palette[i]), brush.GetAddressOf());
                const auto first = row.projection.display_offset(line.block.content_begin + start);
                const auto last = row.projection.display_offset(line.block.content_begin + end);
                if (brush && first < last) {
                    row.text->SetDrawingEffect(brush.Get(),
                                              {static_cast<UINT32>(first), static_cast<UINT32>(last - first)});
                }
            }
            start = end;
        }
        row.code_state = state;
        row.code_device = device;
    }
    ctx->DrawTextLayout({x, y}, row.text.Get(), canvas_.brush(D2D1::ColorF(0x24292e)),
                        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void EditorWindow::draw_styled_text(const Layout& row, float x, float y) {
    const auto ctx = canvas_.context();
    std::array<Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>, text_colors.size() + 1> brushes;
    constexpr unsigned effects = text_color_mask | hyperlink | image_label;
    for (const auto& run : row.projection.runs) {
        const DWRITE_TEXT_RANGE range{static_cast<UINT32>(run.start), static_cast<UINT32>(run.length)};
        if (run.style & highlight) {
            DWRITE_HIT_TEST_METRICS regions[8]{};
            UINT32 count{};
            if (SUCCEEDED(row.text->HitTestTextRange(range.startPosition, range.length, x, y, regions, 8, &count))) {
                const auto paint = canvas_.brush({1.0f, .88f, .48f, .66f});
                for (UINT32 i = 0; i < count; ++i) {
                    const auto& m = regions[i];
                    ctx->FillRectangle(D2D1::RectF(m.left, m.top + 2, m.left + m.width, m.top + m.height - 1), paint);
                }
            }
        }
        if (!(run.style & effects)) continue;
        const auto color = std::ranges::find(text_colors, run.style & text_color_mask, &TextColor::style);
        const auto index = static_cast<std::size_t>(color - text_colors.begin());
        if (!brushes[index]) {
            const auto paint = color == text_colors.end() ? accent
                : color->style == text_default ? ink : D2D1::ColorF(color->rgb());
            ctx->CreateSolidColorBrush(paint, &brushes[index]);
        }
        row.text->SetDrawingEffect(brushes[index].Get(), range);
    }
    ctx->DrawTextLayout({x, y}, row.text.Get(), canvas_.brush(ink), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    for (const auto& run : row.projection.runs) if (run.style & effects) {
        row.text->SetDrawingEffect(nullptr, {static_cast<UINT32>(run.start), static_cast<UINT32>(run.length)});
    }
}

void EditorWindow::close_panel() {
    if (!panel_open_) return;
    panel_open_ = false;
    refresh();
}

UINT EditorWindow::sidebar_control(const Area& a, float x, float y) const {
    if (x < 0 || x >= a.sidebar) return 0;
    if (workspace_.empty() && contains(folder_button(a.sidebar), x, y)) return open_folder;
    if (contains(new_note_button(a.bottom), x, y)) return new_file;
    return 0;
}

bool EditorWindow::chrome_click(float x, float y) {
    const auto a = area();
    if (using_winui_shell()) return x < a.sidebar || x >= a.width || y < body_top();
    if (panel_open_) {
        for (const auto& c : panel_controls(a)) if (contains(c.bounds, x, y)) {
            close_panel();
            control_command(c.command, c.bounds.right, c.bounds.top);
            return true;
        }
        if (contains(panel_bounds(a), x, y)) return true;
        if (!(y < toolbar_height && x > a.width - 90)) close_panel();
    }
    if (x < a.sidebar) {
        if (const auto id = sidebar_control(a, x, y)) {
            SetCapture(window_);
            sidebar_pressed_ = id;
            chrome_hover(x, y);
            refresh();
        }
        return true;
    }
    if (y < toolbar_height) {
        for (const auto& c : toolbar(a)) if (c.command && contains(c.bounds, x, y)) {
            control_command(c.command, c.bounds.left, c.bounds.bottom + 3);
            break;
        }
        return true;
    }
    return false;
}

bool EditorWindow::chrome_hover(float x, float y) {
    if (using_winui_shell()) return false;
    const auto a = area();
    UINT next = 0;
    if (panel_open_) {
        const auto items = panel_controls(a);
        for (std::size_t i = 0; i < items.size(); ++i) if (contains(items[i].bounds, x, y)) {
            if (panel_focus_ != i) { panel_focus_ = i; refresh(); }
            next = items[i].command;
            break;
        }
    }
    if (!next && y < toolbar_height && x >= a.sidebar) {
        for (const auto& c : toolbar(a)) if (contains(c.bounds, x, y)) next = c.command;
    }
    if (const auto id = sidebar_control(a, x, y)) next = id;
    if (hovered_ != next) { hovered_ = next; refresh(); }
    return next != 0;
}

bool EditorWindow::panel_key(WPARAM key) {
    if (!panel_open_) return false;
    const auto items = panel_controls(area());
    switch (key) {
    case VK_ESCAPE: close_panel(); return true;
    case VK_RETURN: {
        const auto c = items[panel_focus_];
        suppress_popup_return_ = true;
        close_panel();
        control_command(c.command, c.bounds.right, c.bounds.top);
        return true;
    }
    case VK_LEFT: if (panel_focus_) --panel_focus_; break;
    case VK_RIGHT: panel_focus_ = std::min(panel_focus_ + 1, items.size() - 1); break;
    case VK_TAB:
        panel_focus_ = GetKeyState(VK_SHIFT) < 0 ? (panel_focus_ + items.size() - 1) % items.size()
                                                : (panel_focus_ + 1) % items.size();
        break;
    case VK_UP: panel_focus_ = panel_focus_ >= 10 ? panel_focus_ - 1 : (panel_focus_ >= 5 ? panel_focus_ - 5 : 0); break;
    case VK_DOWN:
        panel_focus_ = panel_focus_ < 5 ? panel_focus_ + 5 :
            (panel_focus_ < 10 ? 10 : std::min(panel_focus_ + 1, items.size() - 1));
        break;
    default: return false;
    }
    refresh();
    return true;
}

void EditorWindow::control_command(UINT id, float x, float y) {
    switch (id) {
    case choose_paragraph: case choose_color: case choose_alignment: case more_tools:
    case choose_table: case choose_date: case choose_emoji: show_command_menu(id, x, y); break;
    default: command(id); break;
    }
}

LRESULT CALLBACK EditorWindow::render_host_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        BeginPaint(window, &ps);
        auto* editor = reinterpret_cast<EditorWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (editor && editor->using_winui_shell()) editor->paint_document();
        EndPaint(window, &ps);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

bool EditorWindow::initialize_workspace() {
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW host{};
    host.hInstance = instance;
    host.lpszClassName = render_host_class;
    host.lpfnWndProc = render_host_proc;
    if (!RegisterClassW(&host) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    render_host_ = CreateWindowExW(0, render_host_class, nullptr, WS_CHILD | WS_VISIBLE | WS_DISABLED | WS_CLIPSIBLINGS,
                                  0, 0, 0, 0, window_, nullptr, instance, this);
    if (!render_host_) return false;
    if (using_winui_shell()) return true;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_TREEVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return false;
    tree_ = CreateWindowExW(0, WC_TREEVIEWW, L"工作区文件", WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS | TVS_HASBUTTONS |
                            TVS_FULLROWSELECT | TVS_SHOWSELALWAYS | TVS_TRACKSELECT | TVS_NOHSCROLL,
                            0, 0, 0, 0, window_, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!tree_) return false;
    TreeView_SetBkColor(tree_, RGB(241, 243, 250));
    TreeView_SetTextColor(tree_, RGB(33, 40, 62));
    TreeView_SetExtendedStyle(tree_, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
    return true;
}

void EditorWindow::resize_workspace() {
    const auto a = area();
    const auto px = [this](float dip) { return static_cast<int>(dip * scale_ + .5f); };
    const auto left = px(a.sidebar);
    const auto right = static_cast<LONG>(a.width_px);
    const LONG top = using_winui_shell() ? px(body_top()) : 0;
    const auto bottom = static_cast<LONG>(a.height_px);
    if (render_host_) SetWindowPos(render_host_, nullptr, left, top, std::max(0L, right - left),
                                   std::max(0L, bottom - top), SWP_NOZORDER | SWP_NOACTIVATE);
#ifdef ZORT_WINUI
    if (winui_shell_) {
        RECT client{};
        GetClientRect(window_, &client);
        winui_shell_->resize(client, left, right, top);
        winui_shell_->set_view(source_, sidebar_open_);
    }
#endif
    if (!tree_) return;
    const auto wanted = px(16);
    int old_width = 0, old_height = 0;
    if (tree_icons_) ImageList_GetIconSize(tree_icons_, &old_width, &old_height);
    if (wanted != old_width || !tree_font_) {
        const auto font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                      DEFAULT_PITCH, L"Segoe UI");
        if (font) {
            SendMessageW(tree_, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            if (tree_font_) DeleteObject(tree_font_);
            tree_font_ = font;
        }
        const auto icons = ImageList_Create(wanted, wanted, ILC_COLOR32 | ILC_MASK, 2, 0);
        if (icons) {
            for (const auto id : {SIID_FOLDER, SIID_DOCNOASSOC}) {
                SHSTOCKICONINFO icon{sizeof(icon)};
                if (SUCCEEDED(SHGetStockIconInfo(id, SHGSI_ICON | SHGSI_SMALLICON, &icon))) {
                    ImageList_AddIcon(icons, icon.hIcon);
                    DestroyIcon(icon.hIcon);
                }
            }
            TreeView_SetImageList(tree_, icons, TVSIL_NORMAL);
            if (tree_icons_) ImageList_Destroy(tree_icons_);
            tree_icons_ = icons;
        }
    }
    TreeView_SetItemHeight(tree_, px(36));
    TreeView_SetIndent(tree_, px(12));
    if (!a.sidebar || workspace_.empty()) { ShowWindow(tree_, SW_HIDE); return; }
    MoveWindow(tree_, px(4), px(6), px(a.sidebar - 12),
               px(std::max(0.0f, a.bottom - sidebar_footer - 10)), TRUE);
    ShowWindow(tree_, SW_SHOWNA);
}

std::vector<WorkspaceEntry> workspace_entries(const std::filesystem::path& path) {
    std::vector<WorkspaceEntry> entries;
    std::error_code ec;
    std::filesystem::directory_iterator next(path, std::filesystem::directory_options::skip_permission_denied, ec), end;
    for (; !ec && next != end; next.increment(ec)) {
        const auto target = next->path();
        const auto attr = GetFileAttributesW(target.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
        const bool directory = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (directory && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if ((directory && !target.filename().wstring().starts_with(L'.')) ||
            (!directory && (workspace_name_equal(target.extension().native(), L".md") ||
                            workspace_name_equal(target.extension().native(), L".markdown")))) {
            entries.push_back({target, directory});
        }
    }
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        if (left.directory != right.directory) return left.directory;
        const auto a = left.path.filename().wstring(), b = right.path.filename().wstring();
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    return entries;
}

void EditorWindow::fill_tree(HTREEITEM parent, const std::filesystem::path& path) {
    const auto entries = workspace_entries(path);
    for (const auto& node : entries) add_entry(tree_, parent, node.path, node.directory);
    if (entries.empty()) {
        TVITEMW update{};
        update.mask = TVIF_CHILDREN;
        update.hItem = parent;
        TreeView_SetItem(tree_, &update);
    }
}

LRESULT EditorWindow::tree_notify(NMHDR* event) {
    if (event->hwndFrom != tree_) return 0;
    if (event->code == TVN_DELETEITEMW) {
        delete reinterpret_cast<Entry*>(reinterpret_cast<NMTREEVIEWW*>(event)->itemOld.lParam);
    } else if (event->code == NM_RCLICK) {
        const auto position = GetMessagePos();
        const POINT screen{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
        TVHITTESTINFO hit{screen};
        ScreenToClient(tree_, &hit.pt);
        TreeView_HitTest(tree_, &hit);
        const auto* selected = entry(tree_, hit.hItem);
        if (!selected) return 0;
        const auto target = selected->path;
        const auto menu = CreatePopupMenu();
        if (!menu) return 0;
        for (const auto& item : workspace_item_menu) AppendMenuW(menu, MF_STRING, item.command, item.label);
        const auto command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                               screen.x, screen.y, window_, nullptr);
        DestroyMenu(menu);
        if (command) workspace_item_command(static_cast<UINT>(command), target);
        return TRUE;
    } else if (event->code == NM_CLICK) {
        const auto position = GetMessagePos();
        TVHITTESTINFO hit{{GET_X_LPARAM(position), GET_Y_LPARAM(position)}};
        ScreenToClient(tree_, &hit.pt);
        TreeView_HitTest(tree_, &hit);
        const auto* selected = entry(tree_, hit.hItem);
        if (selected && selected->directory && !(hit.flags & TVHT_ONITEMBUTTON)) {
            if (TreeView_Expand(tree_, hit.hItem, TVE_TOGGLE)) return TRUE;
        }
    } else if (event->code == TVN_ITEMEXPANDINGW) {
        const auto* change = reinterpret_cast<NMTREEVIEWW*>(event);
        auto* node = reinterpret_cast<Entry*>(change->itemNew.lParam);
        if (change->action == TVE_EXPAND && node && node->directory && !node->loaded) {
            node->loaded = true;
            fill_tree(change->itemNew.hItem, node->path);
        }
    } else if (event->code == TVN_SELCHANGEDW && !tree_sync_) {
        const auto* change = reinterpret_cast<NMTREEVIEWW*>(event);
        const auto* node = reinterpret_cast<const Entry*>(change->itemNew.lParam);
        if (node && !node->directory && !workspace_name_equal(node->path.native(), path_.native())) {
            const auto chosen = node->path;
            close_panel();
            if (!maybe_save() || !load(chosen)) sync_workspace();
            else if (change->action == TVC_BYMOUSE) SetFocus(window_);
        }
    }
    return 0;
}

void EditorWindow::set_workspace(std::filesystem::path root) {
    workspace_ = std::move(root);
    refresh_git_status();
#ifdef ZORT_WINUI
    if (winui_shell_) {
        winui_shell_->set_workspace(workspace_);
        return;
    }
#endif
    if (!tree_) return;
    tree_sync_ = true;
    TreeView_DeleteAllItems(tree_);
    if (!workspace_.empty()) {
        const auto result = add_entry(tree_, TVI_ROOT, workspace_, true);
        if (result) TreeView_Expand(tree_, result, TVE_EXPAND);
    }
    tree_sync_ = false;
    resize_workspace();
    refresh();
}

void EditorWindow::sync_workspace(bool use_file_folder) {
    std::optional<std::filesystem::path> relative;
    if (!path_.empty()) {
        relative = workspace_relative(workspace_, path_);
        if (!relative && use_file_folder) {
            set_workspace(path_.parent_path());
            relative = workspace_relative(workspace_, path_);
        }
    }
#ifdef ZORT_WINUI
    if (winui_shell_) {
        winui_shell_->select_file(relative.value_or(std::filesystem::path{}));
        return;
    }
#endif
    if (!tree_) return;
    if (!relative) {
        tree_sync_ = true;
        TreeView_SelectItem(tree_, nullptr);
        tree_sync_ = false;
        return;
    }
    auto node = TreeView_GetRoot(tree_);
    tree_sync_ = true;
    for (const auto& part : *relative) {
        if (!node) break;
        TreeView_Expand(tree_, node, TVE_EXPAND);
        node = TreeView_GetChild(tree_, node);
        for (; node; node = TreeView_GetNextSibling(tree_, node)) {
            const auto* data = entry(tree_, node);
            if (data && workspace_name_equal(data->path.filename().native(), part.native())) break;
        }
    }
    TreeView_SelectItem(tree_, node);
    tree_sync_ = false;
}

}  // namespace zort
