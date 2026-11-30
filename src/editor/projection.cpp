#include "editor/projection.h"

#include <algorithm>
#include <array>
#include <unordered_map>
#include <utility>

#include "CharacterCategory.h"

namespace zort {
namespace {

enum class InlineBoundary { text, space, punctuation };

InlineBoundary inline_boundary(std::string_view text, std::size_t at) {
    const auto byte = static_cast<unsigned char>(text[at]);
    if (byte < 0x80) {
        if (byte == ' ' || byte == '\t' || byte == '\f') return InlineBoundary::space;
        return ascii_punctuation(text[at]) ? InlineBoundary::punctuation : InlineBoundary::text;
    }
    const auto category = Lexilla::CategoriseCharacter(static_cast<int>(read_utf8(text, at).value));
    if (category == Lexilla::ccZs) return InlineBoundary::space;
    if (category >= Lexilla::ccPc && category <= Lexilla::ccSo) return InlineBoundary::punctuation;
    return InlineBoundary::text;
}

InlineBoundary before_delimiter(std::string_view text, std::size_t begin, std::size_t at) {
    if (at == begin) return InlineBoundary::space;
    --at;
    while (at > begin && (static_cast<unsigned char>(text[at]) & 0xc0) == 0x80) --at;
    return inline_boundary(text, at);
}

struct Token {
    std::size_t start;
    std::size_t end;
    std::size_t next_code;
    char marker;
    bool escaped;
    bool whole_run;
};

std::vector<Token> tokenize(std::string_view text, std::size_t begin, std::size_t end) {
    std::vector<Token> tokens;
    bool escaped = false;
    for (auto at = begin; at < end;) {
        const char ch = text[at];
        if (ch != '*' && ch != '_' && ch != '`' && ch != '~') {
            escaped = ch == '\\' && !escaped;
            ++at;
            continue;
        }
        auto stop = at + 1;
        while (stop < end && text[stop] == ch) ++stop;
        if (escaped && stop > at + 1) {
            if (ch == '`') tokens.push_back({at, stop, text.npos, ch, true, true});
            tokens.push_back({at + 1, stop, text.npos, ch, false, false});
        } else {
            tokens.push_back({at, stop, text.npos, ch, escaped, true});
        }
        escaped = false;
        at = stop;
    }
    std::unordered_map<std::size_t, std::size_t> next_code;
    for (std::size_t i = tokens.size(); i-- > 0;) {
        auto& token = tokens[i];
        if (token.marker != '`') continue;
        const auto length = token.end - token.start;
        if (const auto next = next_code.find(length); next != next_code.end()) token.next_code = next->second;
        // Inside an already open code span, a backslash leaves the entire closing run intact.
        if (token.whole_run) next_code[length] = i;
    }
    return tokens;
}

std::vector<DelimiterPair> inline_pairs(std::string_view text, std::size_t begin, std::size_t end) {
    const auto tokens = tokenize(text, begin, end);
    std::vector<DelimiterPair> result;
    std::vector<Token> open;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        if (token.escaped) continue;
        if (token.marker == '`') {
            if (token.next_code != text.npos) {
                const auto& close = tokens[token.next_code];
                auto content_begin = token.end;
                auto content_end = close.start;
                if (content_end - content_begin >= 2 && text[content_begin] == ' ' &&
                    text[content_end - 1] == ' ' &&
                    text.substr(content_begin, content_end - content_begin).find_first_not_of(' ') != text.npos) {
                    ++content_begin;
                    --content_end;
                }
                result.push_back({token.start, content_begin, content_end, close.end, monospace});
                i = token.next_code;
                if (i + 1 < tokens.size() && tokens[i + 1].start < close.end) ++i;
            }
            continue;
        }

        const auto length = token.end - token.start;
        if (length > 3 || (token.marker == '~' && length != 2)) continue;
        const auto before = before_delimiter(text, begin, token.start);
        const auto after = token.end == end ? InlineBoundary::space : inline_boundary(text, token.end);
        const bool left = after != InlineBoundary::space &&
                          (after != InlineBoundary::punctuation || before != InlineBoundary::text);
        const bool right = before != InlineBoundary::space &&
                           (before != InlineBoundary::punctuation || after != InlineBoundary::text);
        const bool can_open = left && (token.marker != '_' || !right || before == InlineBoundary::punctuation);
        const bool can_close = right && (token.marker != '_' || !left || after == InlineBoundary::punctuation);
        if (can_close && !open.empty() && open.back().marker == token.marker &&
            open.back().end - open.back().start == length && open.back().end < token.start) {
            const auto start = open.back();
            const unsigned style = token.marker == '~' ? strike : (length == 1 ? italic : (length == 2 ? bold : bold | italic));
            result.push_back({start.start, start.end, token.start, token.end, style});
            open.pop_back();
        } else if (can_open) {
            open.push_back(token);
        }
    }
    return result;
}

struct InlineTag {
    std::string_view open;
    std::string_view close;
    unsigned style;
};

constexpr std::array tags{
    InlineTag{"<u>", "</u>", underline}, InlineTag{"<mark>", "</mark>", highlight},
};

void extra_pairs(std::string_view text, std::size_t begin, std::size_t end, std::vector<DelimiterPair>& pairs) {
    if (text.find_first_of("<[", begin) >= end) return;
    std::vector<DelimiterPair> code;
    for (const auto& pair : pairs) if (pair.style == monospace) code.push_back(pair);
    std::vector<DelimiterPair> extras;
    struct OpenTag {
        std::size_t start;
        std::size_t content;
        std::string_view close;
        unsigned style;
    };
    std::vector<OpenTag> open;
    std::size_t next_code = 0;
    bool escaped = false;
    for (auto at = begin; at < end; ++at) {
        while (next_code < code.size() && code[next_code].open < at) ++next_code;
        if (next_code < code.size() && code[next_code].open == at) {
            at = code[next_code++].close - 1;
            escaped = false;
            continue;
        }
        if (std::exchange(escaped, false)) continue;
        if (text[at] == '\\') { escaped = true; continue; }
        if (text[at] == '<') {
            const auto tail = text.substr(at, end - at);
            if (!open.empty() && tail.starts_with(open.back().close)) {
                const auto tag = open.back();
                open.pop_back();
                const auto close = at + tag.close.size();
                extras.push_back({tag.start, tag.content, at, close, tag.style});
                at = close - 1;
                continue;
            }
            if (tail.starts_with(text_color_open)) {
                const auto value = tail.substr(text_color_open.size());
                const auto color = std::ranges::find_if(text_colors, [value](const TextColor& entry) {
                    return value.starts_with(entry.css) && value.substr(entry.css.size()).starts_with(text_color_open_end);
                });
                if (color != text_colors.end()) {
                    const auto content = at + text_color_open.size() + color->css.size() + text_color_open_end.size();
                    open.push_back({at, content, text_color_close, color->style});
                    at = content - 1;
                    continue;
                }
            }
            for (const auto& tag : tags) {
                if (tail.starts_with(tag.open)) {
                    open.push_back({at, at + tag.open.size(), tag.close, tag.style});
                    at += tag.open.size() - 1;
                    break;
                }
            }
        }
        const bool image = text[at] == '!' && at + 1 < end && text[at + 1] == '[';
        if (text[at] != '[' && !image) continue;
        const auto label = at + (image ? 2 : 1);
        auto bracket = label;
        for (; bracket < end && text[bracket] != '[' && text[bracket] != ']'; ++bracket) {
            if (text[bracket] == '\\' && bracket + 1 < end) ++bracket;
        }
        if (bracket >= end || text[bracket] != ']' || (!image && bracket == label) ||
            bracket + 1 >= end || text[bracket + 1] != '(') continue;
        auto close = bracket + 2;
        unsigned depth = 1;
        for (; close < end; ++close) {
            if (text[close] == '\\' && close + 1 < end) { ++close; continue; }
            if (text[close] == '(') ++depth;
            if (text[close] == ')' && --depth == 0) break;
        }
        if (close == end) { at = bracket; continue; }
        extras.push_back({at, label, bracket, close + 1, image ? image_label : hyperlink});
        at = close;
        while (next_code < code.size() && code[next_code].open <= at) ++next_code;
    }
    // Ignore a base delimiter in an attribute or link target. Nested label styles survive.
    std::vector<std::pair<std::size_t, std::size_t>> hidden;
    for (const auto& pair : extras) {
        hidden.emplace_back(pair.open, pair.begin);
        hidden.emplace_back(pair.end, pair.close);
    }
    std::sort(hidden.begin(), hidden.end());
    const auto overlaps = [&hidden](std::size_t first, std::size_t last) {
        const auto it = std::lower_bound(hidden.begin(), hidden.end(), first,
            [](const auto& mark, std::size_t at) { return mark.first < at; });
        return (it != hidden.end() && it->first < last) || (it != hidden.begin() && std::prev(it)->second > first);
    };
    std::erase_if(pairs, [&](const auto& pair) { return overlaps(pair.open, pair.begin) || overlaps(pair.end, pair.close); });
    pairs.insert(pairs.end(), extras.begin(), extras.end());
}

void append_scalar(Projection& result, char32_t cp, std::size_t from, std::size_t to) {
    result.edges.back().right = from;
    if (cp < 0x10000) {
        result.text.push_back(static_cast<wchar_t>(cp));
    } else {
        result.text.push_back(static_cast<wchar_t>(0xd800 + ((cp - 0x10000) >> 10)));
        result.edges.push_back({from, to});
        result.text.push_back(static_cast<wchar_t>(0xdc00 + ((cp - 0x10000) & 0x3ff)));
    }
    result.edges.push_back({to, to});
}

struct Mark {
    std::size_t start;
    std::size_t end;
    unsigned style;
    int direction;
};

}  // namespace

AlignedText scan_alignment(std::string_view text) {
    constexpr std::string_view center = "<div align=\"center\">", right = "<div align=\"right\">", close = "</div>";
    if (text.ends_with(close)) {
        if (text.starts_with(center)) return {TextAlignment::center, center.size(), text.size() - close.size()};
        if (text.starts_with(right)) return {TextAlignment::right, right.size(), text.size() - close.size()};
    }
    return {TextAlignment::left, 0, text.size()};
}

std::size_t Projection::display_offset(std::size_t source) const {
    const auto edge = std::lower_bound(edges.begin(), edges.end(), source,
                                      [](const Edge& edge, std::size_t byte) { return edge.right < byte; });
    if (edge == edges.end()) return text.size();
    // Do not return the position between the two UTF-16 units of a scalar.
    auto index = static_cast<std::size_t>(edge - edges.begin());
    if (index < text.size() && text[index] >= 0xdc00 && text[index] <= 0xdfff) ++index;
    return index;
}

std::size_t Projection::source_offset(std::size_t display, bool right) const {
    const auto& edge = edges[std::min(display, text.size())];
    return right ? edge.right : edge.left;
}

const DelimiterPair* Projection::link_at(std::size_t display) const {
    if (display >= text.size()) return nullptr;
    const auto source = source_offset(display, true);
    const auto it = std::ranges::find_if(pairs, [&](const auto& pair) {
        return pair.style == hyperlink && source >= pair.begin && source < pair.end;
    });
    return it == pairs.end() ? nullptr : &*it;
}

LinkDestination scan_link_destination(std::string_view text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == text.npos) return {};
    text.remove_prefix(first);
    const bool angled = text.front() == '<';
    const std::size_t begin = angled ? 1 : 0;
    auto end = begin;
    for (; end < text.size(); ++end) {
        const auto ch = text[end];
        if (ch == '\\' && end + 1 < text.size() && ascii_punctuation(text[end + 1])) {
            ++end;
        } else if (angled ? ch == '>' : (ch == ' ' || ch == '\t')) {
            break;
        }
    }
    if (angled && end == text.size()) return {};
    return {text.substr(begin, end - begin), text.substr(end + begin)};
}

std::pair<std::size_t, std::size_t> Projection::expand_deletion(std::size_t begin, std::size_t end) const {
    for (const auto& pair : pairs) {
        if (begin <= pair.begin && end >= pair.end) {
            begin = std::min(begin, pair.open);
            end = std::max(end, pair.close);
        }
    }
    return {begin, end};
}

Projection project(const SourceLine& line, bool source_mode, bool table_header) {
    const std::string_view text = line.text;
    Projection result;
    result.kind = source_mode ? RowKind::prose : (table_header ? RowKind::table : line.block.kind);
    Heading heading{0, 0, text.size()};
    if (result.kind == RowKind::fence_open || result.kind == RowKind::fence_close) {
        const auto caret = result.kind == RowKind::fence_open ? text.size() : 0;
        result.edges.push_back({caret, caret});
        return result;
    }
    if (result.kind == RowKind::table || result.kind == RowKind::table_rule) {
        result.columns = 1;
        result.edges.push_back({1, 1});
        for (auto at = std::size_t{1}; at + 1 < text.size();) {
            const auto start = at;
            const auto scalar = read_utf8(text, at);
            at += scalar.width;
            if (scalar.value == '|') ++result.columns;
            if (result.kind == RowKind::table) {
                append_scalar(result, scalar.value == '|' ? '\t' : scalar.value, start, at);
            }
        }
        if (result.kind == RowKind::table_rule) result.edges.front() = {text.size(), text.size()};
        return result;
    }
    if (result.kind == RowKind::code) {
        heading.begin = line.block.content_begin;
    } else if (!source_mode) {
        const auto alignment = scan_alignment(text);
        result.alignment = alignment.alignment;
        const auto content = text.substr(alignment.begin, alignment.end - alignment.begin);
        result.paragraph = scan_paragraph(content);
        const auto from = result.paragraph.content;
        heading = scan_heading(content.substr(from));
        heading.begin += alignment.begin + from;
        heading.end += alignment.begin + from;
        result.pairs = inline_pairs(text, heading.begin, heading.end);
        extra_pairs(text, heading.begin, heading.end, result.pairs);
    }
    result.heading = heading.level;
    result.edges.push_back({heading.begin, heading.begin});
    result.text.reserve(heading.end - heading.begin);
    result.edges.reserve(heading.end - heading.begin + 1);

    std::vector<Mark> marks;
    for (const auto& pair : result.pairs) {
        marks.push_back({pair.open, pair.begin, pair.style, 1});
        marks.push_back({pair.end, pair.close, pair.style, -1});
    }
    std::sort(marks.begin(), marks.end(), [](const Mark& left, const Mark& right) { return left.start < right.start; });
    auto mark = marks.begin();
    int style_counts[11]{};
    unsigned style = 0;
    std::vector<unsigned> active_colors;
    std::size_t image_open = 0;
    for (auto at = heading.begin; at < heading.end;) {
        if (mark != marks.end() && at == mark->start) {
            if (mark->style == image_label) {
                if (mark->direction > 0) {
                    image_open = mark->start;
                    result.images.push_back({result.text.size()});
                } else {
                    auto& image = result.images.back();
                    if (image.start == result.text.size()) {
                        append_scalar(result, U'▧', image_open, mark->end);
                        result.runs.push_back({image.start, 1, style});
                    }
                    image.length = result.text.size() - image.start;
                    image.target_begin = mark->start + 2;
                    image.target_end = mark->end - 1;
                }
            }
            if (mark->style & text_color_mask) {
                if (mark->direction > 0) active_colors.push_back(mark->style);
                else if (!active_colors.empty()) active_colors.pop_back();
                style = (style & ~text_color_mask) | (active_colors.empty() ? 0u : active_colors.back());
            } else {
                for (unsigned bit = 0; bit < std::size(style_counts); ++bit) {
                    const auto flag = 1u << bit;
                    if (!(mark->style & flag)) continue;
                    style_counts[bit] += mark->direction;
                    if (style_counts[bit] > 0) style |= flag;
                    else style &= ~flag;
                }
            }
            at = mark->end;
            ++mark;
            continue;
        }
        const auto start = at;
        if (!source_mode && result.kind == RowKind::prose && style_counts[2] == 0 &&
            text[at] == '\\' && at + 1 < heading.end && ascii_punctuation(text[at + 1])) ++at;
        const auto scalar = read_utf8(text, at);
        const auto display = result.text.size();
        at += scalar.width;
        append_scalar(result, scalar.value, start, at);
        if (style != 0) {
            if (!result.runs.empty() && result.runs.back().style == style &&
                result.runs.back().start + result.runs.back().length == display) {
                result.runs.back().length += result.text.size() - display;
            } else {
                result.runs.push_back({display, result.text.size() - display, style});
            }
        }
    }
    result.edges.back().right = heading.end;
    return result;
}

}  // namespace zort
