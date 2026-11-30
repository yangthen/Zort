#include "editor/code_highlighting.h"
#include "editor/code_languages.h"
#include "editor/markup_highlighting.h"

#include <algorithm>
#include <cstring>
#include <memory>

#include "ILexer.h"
#include "Scintilla.h"
#include "LexerModule.h"

namespace zort {
namespace {

constexpr std::size_t max_block_bytes = 128 * 1024;
constexpr std::size_t max_block_lines = 2048;
constexpr std::size_t cached_blocks = 8;

class LexerDocument final : public Scintilla::IDocument {
public:
    LexerDocument(const std::string& text, const std::vector<std::size_t>& offsets)
        : text_(text), offsets_(offsets), styles(text.size(), '\0'), states_(offsets.size()) {}

    int SCI_METHOD Version() const override { return Scintilla::dvRelease4; }
    void SCI_METHOD SetErrorStatus(int status) override { failed = status != 0; }
    Sci_Position SCI_METHOD Length() const override { return static_cast<Sci_Position>(text_.size()); }
    void SCI_METHOD GetCharRange(char* buffer, Sci_Position position, Sci_Position length) const override {
        std::memcpy(buffer, text_.data() + position, static_cast<std::size_t>(length));
    }
    char SCI_METHOD StyleAt(Sci_Position position) const override {
        return position >= 0 && position < Length() ? styles[position] : 0;
    }
    Sci_Position SCI_METHOD LineFromPosition(Sci_Position position) const override {
        if (position < 0) return 0;
        return std::upper_bound(offsets_.begin(), offsets_.end(), static_cast<std::size_t>(position))
            - offsets_.begin() - 1;
    }
    Sci_Position SCI_METHOD LineStart(Sci_Position line) const override {
        if (line < 0) return 0;
        return static_cast<std::size_t>(line) < offsets_.size()
            ? static_cast<Sci_Position>(offsets_[line]) : Length();
    }
    Sci_Position SCI_METHOD LineEnd(Sci_Position line) const override {
        const auto end = LineStart(line + 1);
        return end > LineStart(line) && text_[end - 1] == '\n' ? end - 1 : end;
    }
    int SCI_METHOD GetLevel(Sci_Position) const override { return SC_FOLDLEVELBASE; }
    int SCI_METHOD SetLevel(Sci_Position, int) override { return SC_FOLDLEVELBASE; }
    int SCI_METHOD GetLineState(Sci_Position line) const override {
        return static_cast<std::size_t>(line) < states_.size() ? states_[line] : 0;
    }
    int SCI_METHOD SetLineState(Sci_Position line, int state) override {
        const auto previous = GetLineState(line);
        if (static_cast<std::size_t>(line) < states_.size()) states_[line] = state;
        return previous;
    }
    void SCI_METHOD StartStyling(Sci_Position position) override { styled_ = position; }
    bool SCI_METHOD SetStyleFor(Sci_Position length, char style) override {
        if (length < 0 || styled_ < 0 || length > Length() - styled_) return false;
        std::fill_n(styles.begin() + styled_, length, style);
        styled_ += length;
        return true;
    }
    bool SCI_METHOD SetStyles(Sci_Position length, const char* values) override {
        if (length < 0 || styled_ < 0 || length > Length() - styled_) return false;
        std::copy_n(values, length, styles.begin() + styled_);
        styled_ += length;
        return true;
    }
    void SCI_METHOD DecorationSetCurrentIndicator(int) override {}
    void SCI_METHOD DecorationFillRange(Sci_Position, int, Sci_Position) override {}
    void SCI_METHOD ChangeLexerState(Sci_Position, Sci_Position) override {}
    int SCI_METHOD CodePage() const override { return SC_CP_UTF8; }
    bool SCI_METHOD IsDBCSLeadByte(char) const override { return false; }
    const char* SCI_METHOD BufferPointer() override { return text_.c_str(); }
    int SCI_METHOD GetLineIndentation(Sci_Position line) override {
        int indentation = 0;
        for (auto pos = LineStart(line); pos < Length(); ++pos) {
            if (text_[pos] == ' ') ++indentation;
            else if (text_[pos] == '\t') indentation += 4 - indentation % 4;
            else break;
        }
        return indentation;
    }
    Sci_Position SCI_METHOD GetRelativePosition(Sci_Position position, Sci_Position offset) const override {
        if (position < 0 || position > Length()) return -1;
        for (; offset > 0 && position < Length(); --offset) {
            position += static_cast<Sci_Position>(read_utf8(text_, position).width);
        }
        for (; offset < 0 && position > 0; ++offset) {
            do { --position; } while (position > 0 && (static_cast<unsigned char>(text_[position]) & 0xc0) == 0x80);
        }
        return offset == 0 ? position : -1;
    }
    int SCI_METHOD GetCharacterAndWidth(Sci_Position position, Sci_Position* width) const override {
        const auto scalar = position >= 0 ? read_utf8(text_, position) : Scalar{};
        if (width) *width = static_cast<Sci_Position>(std::max<std::size_t>(1, scalar.width));
        return static_cast<int>(scalar.value);
    }

private:
    const std::string& text_;
    const std::vector<std::size_t>& offsets_;

public:
    std::vector<char> styles;
    bool failed{};

private:
    std::vector<int> states_;
    Sci_Position styled_{};
};

bool code_trivia(char ch, CodeColor color) {
    return color == CodeColor::comment || ch == ' ' || ch == '\t' || ch == '\n' || ch == '\f' || ch == '\v';
}

bool identifier_byte(unsigned char ch) {
    return ch >= 0x80 || ch == '_' || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
           (ch >= '0' && ch <= '9');
}

bool declaration_keyword(std::string_view word) {
    return word == "class" || word == "enum" || word == "interface" || word == "protocol" ||
           word == "record" || word == "struct" || word == "trait" || word == "type" ||
           word == "typealias" || word == "union";
}

void highlight_names(const CodeLanguage& language, std::string_view text,
                     std::span<const char> styles, std::span<CodeColor> colors) {
    const bool js = language.family == CFamily::javascript;
    const auto style_at = [&](std::size_t at) { return static_cast<int>(language.style_id(styles[at])); };
    const auto is_operator = [&](std::size_t at, char ch) {
        return at < text.size() && text[at] == ch && style_at(at) == language.punctuation;
    };
    auto previous = text.size();
    bool type_next = false;
    for (std::size_t start = 0; start < text.size();) {
        if (code_trivia(text[start], colors[start])) {
            ++start;
            continue;
        }
        const auto style = style_at(start);
        const auto current = colors[start];
        const bool identifier = style == language.identifier &&
                                (!language.check_identifier_bytes || identifier_byte(text[start]));
        if (!identifier && current != CodeColor::keyword && !(js && current == CodeColor::builtin)) {
            previous = start++;
            type_next = false;
            continue;
        }

        auto end = start + 1;
        while (end < text.size() && style_at(end) == style &&
               (!language.check_identifier_bytes || identifier_byte(text[end]))) ++end;
        if (!identifier && !js) {
            type_next = declaration_keyword(text.substr(start, end - start));
            previous = end - 1;
            start = end;
            continue;
        }
        auto next = end;
        while (next < text.size() && code_trivia(text[next], colors[next])) ++next;
        const bool dot = is_operator(previous, '.') && (previous == 0 || !is_operator(previous - 1, '.'));
        const bool pointer = (language.family == CFamily::cpp || language.check_identifier_bytes) &&
                             is_operator(previous, '>') &&
                             previous != 0 && is_operator(previous - 1, '-');
        const bool key = js && is_operator(next, ':') && (is_operator(previous, '{') || is_operator(previous, ','));
        const bool call = is_operator(next, '(') ||
                          (js && is_operator(next, '?') && is_operator(next + 1, '.') && is_operator(next + 2, '('));

        auto color = current;
        if (key) color = CodeColor::property;
        else if (dot || pointer) color = call ? CodeColor::function : CodeColor::property;
        else if (identifier) color = type_next ? CodeColor::builtin : call ? CodeColor::function : CodeColor::variable;
        std::fill_n(colors.data() + start, end - start, color);
        type_next = color == CodeColor::keyword && declaration_keyword(text.substr(start, end - start));
        previous = end - 1;
        start = end;
    }
}

bool lex_code(const CodeLanguage& language, const std::string& text,
              const std::vector<std::size_t>& offsets, std::span<CodeColor> colors) {
    const auto release = [](Scintilla::ILexer5* lexer) { lexer->Release(); };
    const std::unique_ptr<Scintilla::ILexer5, decltype(release)> lexer(language.module.Create(), release);
    if (!lexer) return false;
    language.configure(*lexer);

    LexerDocument input(text, offsets);
    lexer->Lex(0, input.Length(), 0, &input);
    if (input.failed) return false;
    std::transform(input.styles.begin(), input.styles.end(), colors.begin(),
                   [&language](unsigned char style) { return language.color(language.style_id(style)); });
    if (language.identifier >= 0) highlight_names(language, text, input.styles, colors);
    if (language.css != CssDialect::none) highlight_css_values(language.css, text, input.styles, colors);
    return true;
}

void lex_embedded(Markup mode, std::string_view text, std::span<CodeColor> colors) {
    std::string code;
    std::vector<std::size_t> offsets;
    for (const auto& region : highlight_markup(mode, text, colors)) {
        const auto* language = find_code_language(region.language);
        if (!language) continue;
        const auto length = region.end - region.begin;
        code.assign(text.substr(region.begin, length));
        offsets.clear();
        offsets.push_back(0);
        for (auto lf = code.find('\n'); lf != std::string::npos; lf = code.find('\n', lf + 1)) {
            offsets.push_back(lf + 1);
        }
        lex_code(*language, code, offsets, colors.subspan(region.begin, length));
    }
}

}  // namespace

std::span<const CodeColor> CodeHighlighting::colors(const Document& document, std::size_t row) {
    if (document_ != &document || state_ != document.state()) {
        document_ = &document;
        state_ = document.state();
        blocks_.clear();
    }
    if (row >= document.size() || document.line(row).block.kind != RowKind::code) return {};
    const auto found = std::find_if(blocks_.begin(), blocks_.end(), [row](const Block& block) {
        return row >= block.first && row < block.end;
    });
    if (found != blocks_.end()) {
        blocks_.splice(blocks_.begin(), blocks_, found);
    } else {
        blocks_.push_front(highlight(document, row));
        if (blocks_.size() > cached_blocks) blocks_.pop_back();
    }
    const auto& block = blocks_.front();
    if (block.colors.empty()) return {};
    const auto line = row - block.first;
    const auto begin = block.offsets[line];
    return std::span(block.colors).subspan(begin, block.offsets[line + 1] - begin - 1);
}

CodeHighlighting::Block CodeHighlighting::highlight(const Document& document, std::size_t row) {
    Block block;
    block.first = row;
    while (block.first > 0 && row - block.first < max_block_lines &&
           document.line(block.first - 1).block.kind == RowKind::code) --block.first;

    block.end = row + 1;
    while (block.end < document.size() && block.end - row <= max_block_lines &&
           document.line(block.end).block.kind == RowKind::code) ++block.end;
    if (block.end - block.first > max_block_lines || block.first == 0) return block;

    const auto& opening = document.line(block.first - 1);
    if (opening.block.kind != RowKind::fence_open) return block;
    const auto* lang = find_code_language(std::string_view(opening.text).substr(opening.block.content_begin));
    if (!lang) return block;

    std::string text;
    block.offsets.reserve(block.end - block.first + 1);
    for (auto line = block.first; line < block.end; ++line) {
        const auto& code = document.line(line);
        const auto content = std::string_view(code.text).substr(code.block.content_begin);
        if (content.size() >= max_block_bytes - text.size()) return block;
        block.offsets.push_back(text.size());
        text.append(content);
        text.push_back('\n');
    }
    block.offsets.push_back(text.size());

    block.colors.resize(text.size());
    if (!lex_code(*lang, text, block.offsets, block.colors)) {
        block.colors.clear();
    } else if (lang->markup != Markup::none) {
        lex_embedded(lang->markup, text, block.colors);
    }
    return block;
}

}  // namespace zort
