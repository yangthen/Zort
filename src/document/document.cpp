#include "document/document.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace zort {
namespace {

constexpr std::size_t history_budget = 32 * 1024 * 1024;

bool continuation(char ch) { return (static_cast<unsigned char>(ch) & 0xc0) == 0x80; }

bool valid_utf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto scalar = read_utf8(text, i);
        if (scalar.width == 0 || scalar.value == 0) return false;
        i += scalar.width;
    }
    return true;
}

std::string_view ending_text(Ending ending) {
    switch (ending) {
    case Ending::lf: return "\n";
    case Ending::crlf: return "\r\n";
    case Ending::cr: return "\r";
    default: return {};
    }
}

std::vector<SourceLine> split_lines(std::string_view bytes) {
    std::vector<SourceLine> lines;
    std::size_t begin = 0;
    for (auto end = bytes.find_first_of("\r\n"); end != bytes.npos;
         end = bytes.find_first_of("\r\n", begin)) {
        const bool crlf = bytes[end] == '\r' && end + 1 < bytes.size() && bytes[end + 1] == '\n';
        const Ending ending = crlf ? Ending::crlf : (bytes[end] == '\r' ? Ending::cr : Ending::lf);
        lines.push_back({std::string(bytes.substr(begin, end - begin)), ending, {}, 0});
        begin = end + (crlf ? 2 : 1);
    }
    lines.push_back({std::string(bytes.substr(begin)), Ending::none, {}, 0});
    return lines;
}

void append_utf8(std::string& result, char32_t cp) {
    if (cp < 0x80) {
        result.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        result.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        result.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        result.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        result.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        result.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        result.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}

}  // namespace

Scalar read_utf8(std::string_view text, std::size_t at) {
    if (at >= text.size()) return {};
    const auto first = static_cast<unsigned char>(text[at]);
    if (first < 0x80) return {first, 1};
    std::size_t width;
    char32_t value;
    char32_t minimum;
    if (first >= 0xc2 && first <= 0xdf) {
        width = 2;
        value = first & 0x1f;
        minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
        width = 3;
        value = first & 0x0f;
        minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
        width = 4;
        value = first & 0x07;
        minimum = 0x10000;
    } else {
        return {};
    }
    if (width > text.size() - at) return {};
    for (std::size_t i = 1; i < width; ++i) {
        if (!continuation(text[at + i])) return {};
        value = (value << 6) | (static_cast<unsigned char>(text[at + i]) & 0x3f);
    }
    if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return {};
    return {value, width};
}

std::wstring to_utf16(std::string_view text) {
    std::wstring result;
    result.reserve(text.size());
    for (std::size_t at = 0; at < text.size();) {
        const auto [cp, width] = read_utf8(text, at);
        if (!width) {
            result.push_back(L'\ufffd');
            ++at;
            continue;
        }
        if (cp < 0x10000) {
            result.push_back(static_cast<wchar_t>(cp));
        } else {
            result.push_back(static_cast<wchar_t>(0xd800 + ((cp - 0x10000) >> 10)));
            result.push_back(static_cast<wchar_t>(0xdc00 + ((cp - 0x10000) & 0x3ff)));
        }
        at += width;
    }
    return result;
}

std::string to_utf8(std::wstring_view text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        auto cp = static_cast<char32_t>(text[i]);
        if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < text.size()) {
            const auto low = static_cast<char32_t>(text[i + 1]);
            if (low >= 0xdc00 && low <= 0xdfff) {
                cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                ++i;
            }
        }
        if ((cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) cp = 0xfffd;
        append_utf8(result, cp);
    }
    return result;
}

Document::Document() { reset({}); }

bool Document::reset(std::string_view bytes) {
    const bool bom = bytes.starts_with("\xef\xbb\xbf");
    if (bom) bytes.remove_prefix(3);
    if (!valid_utf8(bytes)) return false;
    auto next = split_lines(bytes);
    const auto first_ending = next.front().ending;
    default_ending_ = first_ending == Ending::none ? Ending::lf : first_ending;
    bom_ = bom;
    lines_ = std::move(next);
    scan(0, lines_.size());
    undo_.clear();
    redo_.clear();
    history_bytes_ = 0;
    state_ = ++next_state_;
    return true;
}

std::string Document::bytes() const {
    std::string result = bom_ ? "\xef\xbb\xbf" : "";
    for (const auto& line : lines_) {
        result.append(line.text);
        result.append(ending_text(line.ending));
    }
    return result;
}

std::string Document::text(Position begin, Position end) const {
    if (begin.row == end.row) return lines_[begin.row].text.substr(begin.byte, end.byte - begin.byte);
    std::string result;
    for (std::size_t row = begin.row; row < end.row; ++row) {
        result.append(std::string_view(lines_[row].text).substr(row == begin.row ? begin.byte : 0));
        result.append(ending_text(lines_[row].ending));
    }
    result.append(lines_[end.row].text, 0, end.byte);
    return result;
}

std::string_view Document::newline() const { return ending_text(default_ending_); }

bool Document::valid_position(Position pos) const {
    if (pos.row >= lines_.size()) return false;
    const auto& text = lines_[pos.row].text;
    return pos.byte <= text.size() && (pos.byte == text.size() || !continuation(text[pos.byte]));
}

Position Document::apply(Position begin, Position end, std::string_view insert) {
    auto inserted = split_lines(insert);
    const auto last = begin.row + inserted.size() - 1;
    const auto at = inserted.back().text.size() + (last == begin.row ? begin.byte : 0);
    inserted.front().text.insert(0, lines_[begin.row].text, 0, begin.byte);
    inserted.back().text.append(lines_[end.row].text, end.byte);
    inserted.back().ending = lines_[end.row].ending;
    const auto first = lines_.begin() + static_cast<std::ptrdiff_t>(begin.row);
    if (begin.row == end.row && inserted.size() == 1) {
        *first = std::move(inserted.front());
    } else {
        const auto after = lines_.begin() + static_cast<std::ptrdiff_t>(end.row + 1);
        const auto where = lines_.erase(first, after);
        lines_.insert(where, std::make_move_iterator(inserted.begin()), std::make_move_iterator(inserted.end()));
    }
    scan(begin.row, last + 1);
    return {last, at};
}

void Document::scan(std::size_t begin, std::size_t changed_end) {
    Fence incoming = begin == 0 ? Fence{} : lines_[begin - 1].block.next;
    scanned_lines_ = 0;
    for (auto row = begin; row < lines_.size(); ++row) {
        auto& line = lines_[row];
        const auto block = scan_block_line(line.text, incoming);
        ++scanned_lines_;
        if (row >= changed_end && line.block == block) break;
        line.block = block;
        line.stamp = ++stamp_;
        incoming = block.next;
    }
}

std::optional<Selection> Document::replace(Selection before, Position begin, Position end,
                                           std::string_view insert, std::optional<Selection> result) {
    if (end < begin || !valid_position(begin) || !valid_position(end) || !valid_utf8(insert)) return {};
    auto removed = text(begin, end);
    if (removed == insert) return {};
    Change change;
    change.start = begin;
    change.removed_end = end;
    change.removed = std::move(removed);
    change.inserted = insert;
    change.before = before;
    change.previous_state = state_;
    change.next_state = ++next_state_;
    change.inserted_end = apply(begin, end, insert);
    change.after = {change.inserted_end, change.inserted_end};
    if (result && valid_position(result->anchor) && valid_position(result->caret)) change.after = *result;
    state_ = change.next_state;
    redo_.clear();
    history_bytes_ += change.removed.size() + change.inserted.size() + sizeof(Change);
    const auto selection = change.after;
    undo_.push_back(std::move(change));
    while (history_bytes_ > history_budget && undo_.size() > 1) {
        history_bytes_ -= undo_.front().removed.size() + undo_.front().inserted.size() + sizeof(Change);
        undo_.pop_front();
    }
    return selection;
}

std::optional<Selection> Document::undo() {
    if (undo_.empty()) return {};
    auto change = std::move(undo_.back());
    undo_.pop_back();
    history_bytes_ -= change.removed.size() + change.inserted.size() + sizeof(Change);
    apply(change.start, change.inserted_end, change.removed);
    state_ = change.previous_state;
    const auto selection = change.before;
    redo_.push_back(std::move(change));
    return selection;
}

std::optional<Selection> Document::redo() {
    if (redo_.empty()) return {};
    auto change = std::move(redo_.back());
    redo_.pop_back();
    apply(change.start, change.removed_end, change.inserted);
    state_ = change.next_state;
    const auto selection = change.after;
    history_bytes_ += change.removed.size() + change.inserted.size() + sizeof(Change);
    undo_.push_back(std::move(change));
    return selection;
}

}  // namespace zort
