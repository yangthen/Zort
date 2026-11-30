#pragma once

#include "editor/projection.h"

namespace zort {

struct TextEdit {
    Position begin;
    Position end;
    std::string text;
    std::optional<Selection> selection;
};

std::optional<TextEdit> style_edit(const Document&, Selection, unsigned style);
std::optional<TextEdit> paragraph_edit(const Document&, Selection, ParagraphKind, unsigned heading = 0);
std::optional<TextEdit> alignment_edit(const Document&, Selection, TextAlignment);
std::optional<TextEdit> indent_edit(const Document&, Selection, bool indent);
std::optional<TextEdit> empty_code_block_backspace(const Document&, Position caret);
std::string_view fence_language(const SourceLine&);
std::optional<TextEdit> fence_language_edit(const Document&, std::size_t row, std::string_view language);
TextEdit block_edit(const Document&, Selection, std::string_view body, std::size_t caret_offset);
Position position_after(Position start, std::string_view text);

}  // namespace zort
