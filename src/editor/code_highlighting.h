#pragma once

#include "document/document.h"

#include <list>
#include <span>

namespace zort {

enum class CodeColor : unsigned char {
    plain, keyword, literal, number, comment, directive, function, variable, property, builtin, count
};

class CodeHighlighting {
public:
    // The result is indexed by byte within the displayed code line, excluding fence indentation.
    std::span<const CodeColor> colors(const Document& document, std::size_t row);

private:
    struct Block {
        std::size_t first{};
        std::size_t end{};
        std::vector<std::size_t> offsets;
        std::vector<CodeColor> colors;
    };

    static Block highlight(const Document& document, std::size_t row);

    const Document* document_{};
    std::uint64_t state_{};
    std::list<Block> blocks_;
};

}  // namespace zort
