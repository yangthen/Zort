#include "markdown/syntax.h"

namespace zort {
namespace {

bool space(char ch) { return ch == ' ' || ch == '\t'; }

std::size_t skip_space(std::string_view line, std::size_t at) {
    while (at < line.size() && space(line[at])) ++at;
    return at;
}

std::size_t leading_spaces(std::string_view line) {
    const auto first = line.find_first_not_of(' ');
    return first == line.npos ? line.size() : first;
}

}  // namespace

bool is_pipe_row(std::string_view line) {
    return line.size() >= 3 && line.front() == '|' && line.back() == '|' &&
           line.find('|', 1) < line.size() - 1;
}

bool table_rule(std::string_view line) {
    if (!is_pipe_row(line)) return false;
    std::size_t begin = 1;
    for (std::size_t end = line.find('|', begin); end != line.npos; end = line.find('|', begin)) {
        auto first = skip_space(line, begin);
        if (first < end && line[first] == ':') ++first;
        auto at = first;
        while (at < end && line[at] == '-') ++at;
        if (at - first < 3) return false;
        if (at < end && line[at] == ':') ++at;
        if (skip_space(line, at) != end) return false;
        begin = end + 1;
    }
    return true;
}

BlockLine scan_block_line(std::string_view line, Fence incoming) {
    const auto indent = leading_spaces(line);
    if (indent <= 3 && indent < line.size()) {
        const char marker = line[indent];
        if (marker == '`' || marker == '~') {
            auto end = indent + 1;
            while (end < line.size() && line[end] == marker) ++end;
            const auto length = end - indent;
            const auto info = skip_space(line, end);
            if (incoming.marker == marker && length >= incoming.length && info == line.size()) {
                return {RowKind::fence_close, {}, line.size()};
            }
            if (!incoming.marker && length >= 3 &&
                (marker != '`' || line.find('`', info) == line.npos)) {
                return {RowKind::fence_open, {marker, length, indent}, info};
            }
        }
    }
    if (incoming.marker) return {RowKind::code, incoming, indent < incoming.indent ? indent : incoming.indent};
    if (table_rule(line)) return {RowKind::table_rule, {0, 0, 0, true}, 0};
    if (incoming.table && is_pipe_row(line)) return {RowKind::table, incoming, 0};
    return {};
}

Paragraph scan_paragraph(std::string_view line) {
    const auto indent = leading_spaces(line);
    if (indent == line.size()) return {};
    const auto marker = line[indent];
    if (marker == '>') {
        const auto begin = skip_space(line, indent + 1);
        constexpr std::string_view note = "[!NOTE]";
        const auto end = begin + note.size();
        if (line.substr(begin).starts_with(note) && (end == line.size() || space(line[end]))) {
            return {ParagraphKind::callout, indent, skip_space(line, end)};
        }
        return {ParagraphKind::quote, indent, begin};
    }
    if (marker == '-' || marker == '*' || marker == '_') {
        unsigned count = 0;
        bool uniform = true;
        for (auto at = indent; at < line.size(); ++at) {
            if (line[at] == marker) ++count;
            else if (!space(line[at])) { uniform = false; break; }
        }
        if (indent < 4 && uniform && count >= 3) return {ParagraphKind::rule, indent, line.size()};
    }
    if ((marker == '-' || marker == '*' || marker == '+') && indent + 1 < line.size() && space(line[indent + 1])) {
        const auto begin = skip_space(line, indent + 1);
        if (begin + 3 < line.size() && line[begin] == '[' && line[begin + 2] == ']' && space(line[begin + 3]) &&
            (line[begin + 1] == ' ' || line[begin + 1] == 'x' || line[begin + 1] == 'X')) {
            return {ParagraphKind::task, indent, skip_space(line, begin + 3), 0, line[begin + 1] != ' '};
        }
        return {ParagraphKind::bullet, indent, begin};
    }
    auto end = indent;
    unsigned number = 0;
    while (end < line.size() && end - indent < 9 && line[end] >= '0' && line[end] <= '9') {
        number = number * 10 + static_cast<unsigned>(line[end++] - '0');
    }
    if (end > indent && end + 1 < line.size() && (line[end] == '.' || line[end] == ')') && space(line[end + 1])) {
        return {ParagraphKind::ordered, indent, skip_space(line, end + 1), number};
    }
    return {};
}

Heading scan_heading(std::string_view line) {
    const auto indent = leading_spaces(line);
    if (indent > 3) return {0, 0, line.size()};
    auto at = indent;
    while (at < line.size() && line[at] == '#') ++at;
    const auto level = at - indent;
    if (level == 0 || level > 6 || (at < line.size() && !space(line[at]))) {
        return {0, 0, line.size()};
    }

    const auto begin = skip_space(line, at);
    auto end = line.size();
    while (end > begin && space(line[end - 1])) --end;
    auto closing = end;
    while (closing > begin && line[closing - 1] == '#') --closing;
    if (closing < end && closing > at && space(line[closing - 1])) {
        end = closing;
        while (end > begin && space(line[end - 1])) --end;
    }
    return {static_cast<unsigned>(level), begin, end};
}

bool ascii_punctuation(char ch) {
    return (ch >= '!' && ch <= '/') || (ch >= ':' && ch <= '@') ||
           (ch >= '[' && ch <= '`') || (ch >= '{' && ch <= '~');
}

}  // namespace zort
