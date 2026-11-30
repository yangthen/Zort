#pragma once

#include "editor/code_highlighting.h"

#include <array>
#include <string_view>

namespace Lexilla { class LexerModule; }
namespace Scintilla { class ILexer5; }

namespace zort {

enum class CFamily { none, javascript, csharp, cpp, java, go, kotlin, swift };
enum class Markup { none, html, vue };
enum class CssDialect { none, css, scss, less };

using LexerColors = std::array<CodeColor, 128>;

struct CodeLanguage {
    std::string_view aliases;
    const Lexilla::LexerModule& module;
    const LexerColors& colors;
    std::array<const char*, 6> words{};
    int identifier{-1};
    int punctuation{-1};
    CFamily family{};
    bool check_identifier_bytes{};
    Markup markup{};
    CssDialect css{};

    unsigned style_id(unsigned char style) const {
        return family == CFamily::none ? style : style & 0x3f;
    }
    CodeColor color(unsigned style) const {
        return style < colors.size() ? colors[style] : CodeColor::plain;
    }
    void configure(Scintilla::ILexer5& lexer) const;
};

const CodeLanguage* find_code_language(std::string_view info);

}  // namespace zort
