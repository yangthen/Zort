#pragma once

#include "document/document.h"

namespace zort {

enum Style : unsigned {
    bold = 1, italic = 2, monospace = 4, underline = 8, strike = 16, highlight = 32,
    text_red = 64, text_blue = 128, text_green = 256, hyperlink = 512, image_label = 1024
};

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

struct Projection {
    std::wstring text;
    std::vector<Run> runs;
    std::vector<Edge> edges;
    std::vector<DelimiterPair> pairs;
    RowKind kind{};
    unsigned heading{};
    Paragraph paragraph;
    TextAlignment alignment{};
    unsigned columns{};

    std::size_t display_offset(std::size_t source) const;
    std::size_t source_offset(std::size_t display, bool right) const;
    std::pair<std::size_t, std::size_t> expand_deletion(std::size_t begin, std::size_t end) const;
};

Projection project(const SourceLine& line, bool source_mode, bool table_header = false);

}  // namespace zort
