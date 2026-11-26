#pragma once

#include "markdown/syntax.h"

#include <compare>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace zort {

struct Position {
    std::size_t row{};
    std::size_t byte{};
    auto operator<=>(const Position&) const = default;
};

struct Selection {
    Position anchor;
    Position caret;
    bool empty() const { return anchor == caret; }
    Position begin() const { return anchor < caret ? anchor : caret; }
    Position end() const { return anchor < caret ? caret : anchor; }
};

enum class Ending { none, lf, crlf, cr };

struct SourceLine {
    std::string text;
    Ending ending{};
    BlockLine block;
    std::uint64_t stamp{};
};

class Document {
public:
    Document();
    bool reset(std::string_view bytes);
    std::string bytes() const;
    std::string text(Position begin, Position end) const;
    std::size_t size() const { return lines_.size(); }
    const SourceLine& line(std::size_t row) const { return lines_[row]; }
    std::string_view newline() const;
    Position end() const { return {lines_.size() - 1, lines_.back().text.size()}; }
    std::uint64_t state() const { return state_; }
    std::size_t scanned_lines() const { return scanned_lines_; }

    std::optional<Selection> replace(Selection before, Position begin, Position end,
                                     std::string_view insert, std::optional<Selection> result = {});
    std::optional<Selection> undo();
    std::optional<Selection> redo();

private:
    struct Change {
        Position start;
        Position removed_end;
        Position inserted_end;
        std::string removed;
        std::string inserted;
        Selection before;
        Selection after;
        std::uint64_t previous_state{};
        std::uint64_t next_state{};
    };

    Position apply(Position begin, Position end, std::string_view insert);
    void scan(std::size_t begin, std::size_t changed_end);
    bool valid_position(Position pos) const;

    std::vector<SourceLine> lines_;
    std::deque<Change> undo_;
    std::vector<Change> redo_;
    std::size_t history_bytes_{};
    std::size_t scanned_lines_{};
    std::uint64_t stamp_{};
    std::uint64_t state_{};
    std::uint64_t next_state_{};
    Ending default_ending_{Ending::lf};
    bool bom_{};
};

struct Scalar {
    char32_t value{};
    std::size_t width{};
};

Scalar read_utf8(std::string_view text, std::size_t at);
std::wstring to_utf16(std::string_view text);
std::string to_utf8(std::wstring_view text);

}  // namespace zort
