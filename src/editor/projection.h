#pragma once

#include "document/document.h"

#include <array>

namespace zort {

enum Style : unsigned {
    bold = 1, italic = 2, monospace = 4, underline = 8, strike = 16, highlight = 32,
    text_red = 64, text_blue = 128, text_green = 256, hyperlink = 512, image_label = 1024,
    text_orange = 1 << 11, text_cyan = 1 << 12, text_gray = 1 << 13, text_pink = 1 << 14,
    text_amber = 1 << 15, text_lime = 1 << 16, text_indigo = 1 << 17, text_purple = 1 << 18, text_default = 1 << 19
};

struct TextColor {
    unsigned style;
    const wchar_t* label;
    std::string_view css;

    unsigned rgb() const {
        if (style == text_default) return 0x20273c;
        unsigned value = 0;
        for (const auto ch : css.substr(1)) {
            value = value * 16 + static_cast<unsigned>(ch >= 'a' ? ch - 'a' + 10 : ch - '0');
        }
        return value;
    }
};

inline constexpr std::array text_colors{
    TextColor{text_default, L"默认文字颜色", "initial"},
    TextColor{text_red, L"红色", "#b42342"}, TextColor{text_orange, L"橙色", "#b35200"},
    TextColor{text_green, L"绿色", "#217353"}, TextColor{text_blue, L"蓝色", "#2463ab"},
    TextColor{text_cyan, L"青色", "#00798d"}, TextColor{text_gray, L"灰色", "#646c7c"},
    TextColor{text_pink, L"粉色", "#b62e70"}, TextColor{text_amber, L"金色", "#946400"},
    TextColor{text_lime, L"橄榄绿", "#547700"}, TextColor{text_indigo, L"靛蓝", "#354db7"},
    TextColor{text_purple, L"紫色", "#7835b8"},
};
inline constexpr unsigned text_color_mask = [] {
    unsigned mask = 0;
    for (const auto& color : text_colors) mask |= color.style;
    return mask;
}();
inline constexpr std::string_view text_color_open = "<span style=\"color:";
inline constexpr std::string_view text_color_open_end = "\">";
inline constexpr std::string_view text_color_close = "</span>";

enum class TextAlignment { left, center, right };

struct AlignedText {
    TextAlignment alignment{};
    std::size_t begin{};
    std::size_t end{};
};

AlignedText scan_alignment(std::string_view text);

struct Run {
    std::size_t start{};
    std::size_t length{};
    unsigned style{};
};

struct Edge {
    std::size_t left{};
    std::size_t right{};
};

struct DelimiterPair {
    std::size_t open{};
    std::size_t begin{};
    std::size_t end{};
    std::size_t close{};
    unsigned style{};
};

struct ImageReference {
    std::size_t start{};
    std::size_t length{};
    std::size_t target_begin{};
    std::size_t target_end{};
};

struct LinkDestination {
    std::string_view address;
    std::string_view suffix;
};

LinkDestination scan_link_destination(std::string_view text);

struct Projection {
    std::wstring text;
    std::vector<Run> runs;
    std::vector<Edge> edges;
    std::vector<DelimiterPair> pairs;
    std::vector<ImageReference> images;
    RowKind kind{};
    unsigned heading{};
    Paragraph paragraph;
    TextAlignment alignment{};
    unsigned columns{};

    std::size_t display_offset(std::size_t source) const;
    std::size_t source_offset(std::size_t display, bool right) const;
    const DelimiterPair* link_at(std::size_t display) const;
    std::pair<std::size_t, std::size_t> expand_deletion(std::size_t begin, std::size_t end) const;
};

Projection project(const SourceLine& line, bool source_mode, bool table_header = false);

}  // namespace zort
