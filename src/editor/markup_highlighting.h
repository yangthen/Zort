#pragma once

#include "editor/code_languages.h"

namespace zort {

struct EmbeddedCode {
    std::size_t begin;
    std::size_t end;
    std::string_view language;
};

std::vector<EmbeddedCode> highlight_markup(Markup mode, std::string_view text, std::span<CodeColor> colors);
void highlight_css_values(CssDialect dialect, std::string_view text, std::span<const char> styles,
                          std::span<CodeColor> colors);

}  // namespace zort
