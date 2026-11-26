#include "editor/commands.h"

#include <algorithm>

namespace zort {
namespace {

struct Delimiters { std::string_view open; std::string_view close; };

Delimiters delimiters(unsigned style) {
    switch (style) {
    case bold: return {"**", "**"};
    case italic: return {"*", "*"};
    case underline: return {"<u>", "</u>"};
    case strike: return {"~~", "~~"};
    case monospace: return {"`", "`"};
    case highlight: return {"<mark>", "</mark>"};
    case text_red: return {"<span style=\"color:#b42342\">", "</span>"};
    case text_blue: return {"<span style=\"color:#2463ab\">", "</span>"};
    case text_green: return {"<span style=\"color:#217353\">", "</span>"};
    default: return {};
    }
}

bool space(char ch) { return ch == ' ' || ch == '\t'; }

template<class Transform>
std::optional<TextEdit> transform_rows(const Document& doc, Selection selection, Transform transform) {
    const auto first = selection.begin().row;
    auto last = selection.end().row;
    if (first < last && selection.end().byte == 0) --last;
    std::string changed;
    std::size_t first_body = 0;
    std::size_t last_end = 0;
    for (auto row = first; row <= last; ++row) {
        const auto& current = doc.line(row);
        auto out = current.block.kind == RowKind::prose ? transform(std::string_view(current.text), row - first)
                                                       : std::pair(current.text, std::size_t{0});
        if (row == first) first_body = out.second;
        last_end = out.first.size();
        changed += out.first;
        if (row != last) changed += doc.text({row, current.text.size()}, {row + 1, 0});
    }
    const Position start{first, 0}, end{last, doc.line(last).text.size()};
    if (doc.text(start, end) == changed) return {};
    const Position body{first, first_body};
    const Selection after{body, selection.empty() ? body : Position{last, last_end}};
    return TextEdit{start, end, std::move(changed), after};
}

std::string prefix(ParagraphKind kind, unsigned heading, std::size_t index, bool checked) {
    if (heading) return std::string(heading, '#') + ' ';
    switch (kind) {
    case ParagraphKind::bullet: return "- ";
    case ParagraphKind::ordered: return std::to_string(index + 1) + ". ";
    case ParagraphKind::task: return checked ? "- [x] " : "- [ ] ";
    case ParagraphKind::quote: return "> ";
    default: return {};
    }
}

}  // namespace

Position position_after(Position start, std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' || text[i] == '\n') {
            if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            ++start.row;
            start.byte = 0;
        } else {
            ++start.byte;
        }
    }
    return start;
}

std::optional<TextEdit> style_edit(const Document& doc, Selection selection, unsigned style) {
    auto first = selection.begin();
    auto last = selection.end();
    if (first.row != last.row || doc.line(first.row).block.kind != RowKind::prose) return {};
    const auto marks = delimiters(style);
    if (marks.open.empty()) return {};
    const auto& row = doc.line(first.row);
    if (is_pipe_row(row.text)) return {};
    const auto view = project(row, false);
    for (const auto& pair : view.pairs) {
        const bool contains_caret = selection.empty() && pair.begin <= first.byte && first.byte <= pair.end;
        const bool selects_pair = pair.open <= first.byte && first.byte <= pair.begin &&
                                  pair.end <= last.byte && last.byte <= pair.close;
        constexpr unsigned colors = text_red | text_blue | text_green;
        const bool replacing_color = (style & colors) && (pair.style & colors);
        if ((pair.style != style && !replacing_color) || (!contains_caret && !selects_pair)) continue;
        const auto body = row.text.substr(pair.begin, pair.end - pair.begin);
        const auto start = pair.open + (pair.style == style ? 0 : marks.open.size());
        const Selection after{{first.row, start}, {first.row, start + body.size()}};
        const auto changed = pair.style == style ? body : std::string(marks.open) + body + std::string(marks.close);
        return TextEdit{{first.row, pair.open}, {first.row, pair.close}, changed, after};
    }
    first.byte = view.source_offset(view.display_offset(first.byte), true);
    last.byte = selection.empty() ? first.byte : view.source_offset(view.display_offset(last.byte), false);
    if (first.byte > last.byte) return {};
    while (first.byte < last.byte && space(row.text[first.byte])) ++first.byte;
    while (last.byte > first.byte && space(row.text[last.byte - 1])) --last.byte;
    auto body = selection.empty() ? std::string("文本") : doc.text(first, last);
    if (body.empty()) return {};
    auto open = std::string(marks.open);
    auto close = std::string(marks.close);
    if (style == monospace && body.find('`') != body.npos) {
        std::size_t longest = 0, run = 0;
        for (const auto c : body) {
            run = c == '`' ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        open = std::string(longest + 1, '`') + ' ';
        close = ' ' + std::string(longest + 1, '`');
    }
    const Position begin{first.row, first.byte + open.size()};
    return TextEdit{first, last, open + body + close, Selection{begin, {begin.row, begin.byte + body.size()}}};
}

std::optional<TextEdit> paragraph_edit(const Document& doc, Selection selection, ParagraphKind kind, unsigned heading) {
    if (heading > 6) return {};
    return transform_rows(doc, selection, [kind, heading](std::string_view raw, std::size_t index) {
        if (is_pipe_row(raw)) return std::pair(std::string(raw), std::size_t{0});
        const auto alignment = scan_alignment(raw);
        const auto line = raw.substr(alignment.begin, alignment.end - alignment.begin);
        const auto old = scan_paragraph(line);
        const auto syntax = scan_heading(line.substr(old.content));
        const auto body = line.substr(old.content + syntax.begin, syntax.end - syntax.begin);
        const auto keep_indent = kind == old.kind && (kind == ParagraphKind::bullet || kind == ParagraphKind::ordered || kind == ParagraphKind::task);
        auto start = std::string(keep_indent ? old.indent : 0, ' ') + prefix(kind, heading, index, old.checked);
        const auto caret = alignment.begin + start.size();
        start.append(body);
        return std::pair(std::string(raw.substr(0, alignment.begin)) + start + std::string(raw.substr(alignment.end)), caret);
    });
}

std::optional<TextEdit> alignment_edit(const Document& doc, Selection selection, TextAlignment alignment) {
    return transform_rows(doc, selection, [alignment](std::string_view raw, std::size_t) {
        const auto current = scan_alignment(raw);
        const auto body = raw.substr(current.begin, current.end - current.begin);
        if (body.empty() || is_pipe_row(body)) return std::pair(std::string(raw), std::size_t{0});
        if (alignment == TextAlignment::left) return std::pair(std::string(body), std::size_t{0});
        const auto open = std::string(alignment == TextAlignment::center ? "<div align=\"center\">" : "<div align=\"right\">");
        return std::pair(open + std::string(body) + "</div>", open.size());
    });
}

std::optional<TextEdit> indent_edit(const Document& doc, Selection selection, bool indent) {
    return transform_rows(doc, selection, [indent](std::string_view line, std::size_t) {
        const auto old = scan_paragraph(line);
        if (old.kind != ParagraphKind::bullet && old.kind != ParagraphKind::ordered && old.kind != ParagraphKind::task) {
            return std::pair(std::string(line), std::size_t{0});
        }
        if (indent) return std::pair("  " + std::string(line), old.content + 2);
        const auto remove = std::min<std::size_t>(2, old.indent);
        return std::pair(std::string(line.substr(remove)), old.content - remove);
    });
}

TextEdit block_edit(const Document& doc, Selection selection, std::string_view body, std::size_t caret_offset) {
    auto begin = selection.begin(), end = selection.end();
    const auto newline = doc.newline();
    std::string inserted;
    if (selection.empty()) {
        auto row = begin.row;
        if (doc.line(row).block.next.marker) {
            while (row + 1 < doc.size() && doc.line(row).block.next.marker) ++row;
        } else {
            while (row + 1 < doc.size()) {
                const auto next = doc.line(row + 1).block.kind;
                if (next != RowKind::table && (next != RowKind::table_rule || !is_pipe_row(doc.line(row).text))) break;
                ++row;
            }
        }
        begin = end = {row, doc.line(row).text.size()};
        const auto active = doc.line(row).block.next;
        if (active.marker) {
            inserted = newline;
            inserted.append(active.indent, ' ');
            inserted.append(active.length, active.marker);
        }
    }
    if (begin.byte || !inserted.empty()) {
        inserted.append(newline);
        inserted.append(newline);
    }
    const auto offset = inserted.size() + caret_offset;
    inserted.append(body);
    if (end.byte < doc.line(end.row).text.size()) {
        inserted.append(newline);
        inserted.append(newline);
    }
    const auto caret = position_after(begin, std::string_view(inserted).substr(0, offset));
    return {begin, end, std::move(inserted), Selection{caret, caret}};
}

}  // namespace zort
