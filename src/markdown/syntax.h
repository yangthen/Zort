#pragma once

#include <cstddef>
#include <string_view>

namespace zort {

enum class RowKind { prose, code, fence_open, fence_close, table, table_rule };

struct Fence {
    char marker{};
    std::size_t length{};
    std::size_t indent{};
    bool table{};
    bool operator==(const Fence&) const = default;
};

struct BlockLine {
    RowKind kind{};
    Fence next{};
    std::size_t content_begin{};
    bool operator==(const BlockLine&) const = default;
};

struct Heading {
    unsigned level{};
    std::size_t begin{};
    std::size_t end{};
};

enum class ParagraphKind { text, bullet, ordered, task, quote, rule, callout };

struct Paragraph {
    ParagraphKind kind{};
    std::size_t indent{};
    std::size_t content{};
    unsigned number{};
    bool checked{};
};

BlockLine scan_block_line(std::string_view line, Fence incoming);
Heading scan_heading(std::string_view line);
Paragraph scan_paragraph(std::string_view line);
bool is_pipe_row(std::string_view line);
bool ascii_punctuation(char ch);

}  // namespace zort
