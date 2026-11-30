#include "editor/markup_highlighting.h"

#include <algorithm>

#include "SciLexer.h"

namespace zort {
namespace {

bool space(char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f'; }
bool digit(char ch) { return ch >= '0' && ch <= '9'; }

char lower(char ch) {
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

bool ascii_equal(std::string_view first, std::string_view second) {
    return std::ranges::equal(first, second, [](char a, char b) { return lower(a) == lower(b); });
}

bool name_char(char ch) {
    const auto ascii = lower(ch);
    return (ascii >= 'a' && ascii <= 'z') || digit(ch) || ch == '-' || ch == '_' ||
           static_cast<unsigned char>(ch) >= 0x80;
}

void color_range(std::span<CodeColor> colors, std::size_t begin, std::size_t end, CodeColor color) {
    std::ranges::fill(colors.subspan(begin, end - begin), color);
}

struct Tag {
    std::string_view lang;
    std::string_view type;
    std::size_t end{};
    bool self_closing{};
};

bool directive(std::string_view name) {
    return name.starts_with("v-") || name.starts_with(':') || name.starts_with('@') || name.starts_with('#');
}

// Preserve the first-pass styles when an unusually large snippet exceeds the embedded lexing budget.
constexpr std::size_t max_inline_expressions = 64;
constexpr std::size_t max_inline_bytes = 4096;
constexpr std::size_t max_embedded_blocks = 64;

void vue_expression(std::vector<EmbeddedCode>& embedded, std::span<CodeColor> colors,
                    std::size_t begin, std::size_t end, std::size_t& expressions) {
    color_range(colors, begin, end, CodeColor::variable);
    if (end == begin || end - begin > max_inline_bytes || expressions == max_inline_expressions) return;
    embedded.push_back({begin, end, "js"});
    ++expressions;
}

Tag read_tag(std::string_view text, std::size_t pos, bool vue, std::span<CodeColor> colors,
             std::vector<EmbeddedCode>& embedded, std::size_t& expressions) {
    Tag tag;
    while (pos < text.size()) {
        if (space(text[pos])) {
            ++pos;
            continue;
        }
        if (text[pos] == '>') {
            tag.end = pos + 1;
            return tag;
        }
        if (text.substr(pos).starts_with("/>")) {
            tag.end = pos + 2;
            tag.self_closing = true;
            return tag;
        }
        const auto attr_begin = pos;
        while (pos < text.size() && !space(text[pos]) &&
               std::string_view{"<>/='\""}.find(text[pos]) == std::string_view::npos) ++pos;
        if (pos == attr_begin) {
            if (text[pos] == '<') break;
            ++pos;
            continue;
        }
        const auto attribute = text.substr(attr_begin, pos - attr_begin);
        const bool is_directive = vue && directive(attribute);
        if (is_directive) color_range(colors, attr_begin, pos, CodeColor::directive);
        while (pos < text.size() && space(text[pos])) ++pos;
        if (pos == text.size() || text[pos] != '=') continue;
        ++pos;
        while (pos < text.size() && space(text[pos])) ++pos;
        if (pos == text.size()) break;

        const auto quote = text[pos] == '\'' || text[pos] == '"' ? text[pos++] : '\0';
        const auto value_begin = pos;
        if (quote) {
            while (pos < text.size() && text[pos] != quote) ++pos;
        } else {
            while (pos < text.size() && !space(text[pos]) && text[pos] != '>' && text[pos] != '<') ++pos;
        }
        const auto value = text.substr(value_begin, pos - value_begin);
        if (is_directive) vue_expression(embedded, colors, value_begin, pos, expressions);
        if (ascii_equal(attribute, "lang")) tag.lang = value;
        if (ascii_equal(attribute, "type")) tag.type = value;
        if (quote && pos < text.size()) ++pos;
    }
    tag.end = pos;
    return tag;
}

std::size_t raw_block_end(std::string_view text, std::size_t pos, std::string_view name) {
    for (auto open = text.find("</", pos); open != std::string_view::npos; open = text.find("</", open + 2)) {
        const auto name_at = open + 2;
        const auto after = name_at + name.size();
        if (after < text.size() && (space(text[after]) || text[after] == '>') &&
            ascii_equal(text.substr(name_at, name.size()), name)) return open;
    }
    return text.size();
}

std::string_view embedded_language(bool script, const Tag& tag) {
    if (!tag.lang.empty()) {
        if (script && (ascii_equal(tag.lang, "ts") || ascii_equal(tag.lang, "typescript"))) return "ts";
        if (script && (ascii_equal(tag.lang, "js") || ascii_equal(tag.lang, "javascript"))) return "js";
        if (!script && ascii_equal(tag.lang, "scss")) return "scss";
        if (!script && ascii_equal(tag.lang, "less")) return "less";
        if (!script && ascii_equal(tag.lang, "css")) return "css";
        return {};
    }
    if (!script) return tag.type.empty() || ascii_equal(tag.type, "text/css") ? "css" : "";
    if (ascii_equal(tag.type, "application/json") || ascii_equal(tag.type, "application/ld+json") ||
        ascii_equal(tag.type, "importmap") || ascii_equal(tag.type, "speculationrules")) return "json";
    if (tag.type.empty() || ascii_equal(tag.type, "module") || ascii_equal(tag.type, "text/javascript") ||
        ascii_equal(tag.type, "application/javascript") || ascii_equal(tag.type, "text/ecmascript") ||
        ascii_equal(tag.type, "application/ecmascript")) return "js";
    return {};
}

std::size_t interpolation_end(std::string_view text, std::size_t pos) {
    std::size_t depth = 0;
    char quote = '\0';
    for (; pos < text.size(); ++pos) {
        const auto ch = text[pos];
        if (quote) {
            if (ch == quote) quote = '\0';
            else if (ch == '\\' && pos + 1 < text.size()) ++pos;
        } else if (ch == '\'' || ch == '"' || ch == '`') {
            quote = ch;
        } else if (ch == '{') {
            ++depth;
        } else if (ch == '}') {
            if (depth) --depth;
            else if (text.substr(pos).starts_with("}}")) return pos;
        } else if (text.substr(pos).starts_with("//")) {
            const auto end = text.find('\n', pos + 2);
            if (end == std::string_view::npos) break;
            pos = end;
        } else if (text.substr(pos).starts_with("/*")) {
            const auto end = text.find("*/", pos + 2);
            if (end == std::string_view::npos) break;
            pos = end + 1;
        }
    }
    return std::string_view::npos;
}

bool css_property_style(int style) {
    return style == SCE_CSS_IDENTIFIER || style == SCE_CSS_UNKNOWN_IDENTIFIER ||
           style == SCE_CSS_IDENTIFIER2 || style == SCE_CSS_IDENTIFIER3 || style == SCE_CSS_EXTENDED_IDENTIFIER;
}

bool css_value_char(char ch) { return name_char(ch) || ch == '.' || ch == '%'; }

bool hex_color(std::string_view text) {
    const auto size = text.size();
    return (size == 3 || size == 4 || size == 6 || size == 8) &&
        std::ranges::all_of(text, [](char ch) { return digit(ch) || (lower(ch) >= 'a' && lower(ch) <= 'f'); });
}

}  // namespace

std::vector<EmbeddedCode> highlight_markup(Markup mode, std::string_view text, std::span<CodeColor> colors) {
    std::vector<EmbeddedCode> embedded;
    const bool vue = mode == Markup::vue;
    std::size_t expressions = 0;
    std::size_t blocks = 0;
    bool interpolate = vue;
    for (std::size_t pos = 0; pos < text.size();) {
        if (interpolate && colors[pos] == CodeColor::plain && text.substr(pos).starts_with("{{")) {
            const auto end = interpolation_end(text, pos + 2);
            if (end != std::string_view::npos) {
                color_range(colors, pos, pos + 2, CodeColor::directive);
                vue_expression(embedded, colors, pos + 2, end, expressions);
                color_range(colors, end, end + 2, CodeColor::directive);
                pos = end + 2;
                continue;
            }
            interpolate = false;
        }
        if (text[pos] != '<' || (colors[pos] != CodeColor::keyword && colors[pos] != CodeColor::builtin)) {
            ++pos;
            continue;
        }
        auto name_begin = pos + 1;
        const bool closing = name_begin < text.size() && text[name_begin] == '/';
        if (closing) ++name_begin;
        auto name_end = name_begin;
        while (name_end < text.size() && (name_char(text[name_end]) || text[name_end] == ':' || text[name_end] == '.')) {
            ++name_end;
        }
        if (name_end == name_begin) {
            ++pos;
            continue;
        }
        const auto name = text.substr(name_begin, name_end - name_begin);
        const auto tag = read_tag(text, name_end, vue && !closing, colors, embedded, expressions);
        pos = tag.end;
        if (closing || tag.self_closing || text[pos - 1] != '>') continue;
        const bool script = ascii_equal(name, "script");
        if (!script && !ascii_equal(name, "style")) continue;
        const auto end = raw_block_end(text, pos, name);
        const auto language = embedded_language(script, tag);
        if (!language.empty() && end > pos && blocks < max_embedded_blocks) {
            embedded.push_back({pos, end, language});
            ++blocks;
        }
        pos = end;
    }
    return embedded;
}

void highlight_css_values(CssDialect dialect, std::string_view text, std::span<const char> styles,
                          std::span<CodeColor> colors) {
    for (std::size_t start = 0; start < text.size();) {
        if (dialect == CssDialect::less && text[start] == '@' &&
            (styles[start] == SCE_CSS_DIRECTIVE || styles[start] == SCE_CSS_OPERATOR)) {
            auto end = start + 1;
            while (end < text.size() && name_char(text[end])) ++end;
            auto colon = end;
            while (colon < text.size() && space(text[colon])) ++colon;
            if (end > start + 1 && colon < text.size() && text[colon] == ':') {
                color_range(colors, start, end, CodeColor::variable);
                start = end;
                continue;
            }
        }
        if (css_property_style(styles[start]) && text.substr(start).starts_with("--")) {
            auto end = start + 2;
            while (end < text.size() && css_property_style(styles[end]) && name_char(text[end])) ++end;
            color_range(colors, start, end, CodeColor::variable);
            start = end;
            continue;
        }
        const auto first = text[start];
        if (styles[start] != SCE_CSS_VALUE || (!css_value_char(first) && first != '+' && first != '#')) {
            ++start;
            continue;
        }
        auto end = start + 1;
        while (end < text.size() && styles[end] == SCE_CSS_VALUE && css_value_char(text[end])) ++end;
        const auto token = text.substr(start, end - start);
        auto measurement = token;
        if (measurement.starts_with('+') || measurement.starts_with('-')) measurement.remove_prefix(1);
        if (measurement.starts_with('.')) measurement.remove_prefix(1);
        if (!measurement.empty() && digit(measurement.front())) {
            color_range(colors, start, end, CodeColor::number);
        } else if (token.starts_with('#') && hex_color(token.substr(1))) {
            color_range(colors, start, end, CodeColor::builtin);
        } else if (token.starts_with("--")) {
            color_range(colors, start, end, CodeColor::variable);
        } else if (name_char(first) && end < text.size() && text[end] == '(') {
            color_range(colors, start, end, CodeColor::function);
        }
        start = end;
    }
}

}  // namespace zort
