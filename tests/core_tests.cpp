#include "editor/commands.h"

#include <cstdlib>
#include <iostream>

using namespace zort;

namespace {

void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << message << '\n';
    std::exit(1);
}

void round_trip_and_edit() {
    Document doc;
    const std::string original = "\xef\xbb\xbf### 小程序\r\n段落  \n\r尾行";
    require(doc.reset(original), "UTF-8 fixture should open");
    require(doc.bytes() == original && doc.newline() == "\r\n", "BOM and mixed line endings must round trip");
    const auto first = project(doc.line(0), false);
    require(first.heading == 3 && first.text == L"小程序", "Heading syntax must stay hidden");
    require(first.source_offset(0, true) == 4, "Heading caret must be after the source prefix");
    const Selection old{{0, 4}, {0, 4}};
    const auto start = doc.state();
    const auto inserted = doc.replace(old, old.begin(), old.end(), "微信");
    require(inserted.has_value() && doc.line(0).text == "### 微信小程序", "Visual edit must preserve the source prefix");
    require(doc.scanned_lines() == 2, "Ordinary edit must stop at the next equivalent fence state");
    require(doc.undo().has_value() && doc.state() == start && doc.bytes() == original, "Undo must restore exact bytes");
    require(doc.redo().has_value() && doc.line(0).text == "### 微信小程序", "Redo must restore the edit");
    require(!doc.reset("\xc0\xaf") && doc.line(0).text == "### 微信小程序", "Invalid UTF-8 must preserve current document");
    require(!doc.replace(old, {0, 5}, {0, 5}, "x"), "Edits cannot split UTF-8 scalars");
}

void style_and_caret() {
    Document doc;
    require(doc.reset("a **粗体😊** b `x*y` c \\#\n### 标题 ###  \n# ###"), "Projection fixture should open");
    const auto row = project(doc.line(0), false);
    require(row.text == to_utf16("a 粗体😊 b x*y c #"), "Bold, code and escaped punctuation must project correctly");
    require(row.runs.size() == 2 && row.runs[0].style == bold && row.runs[0].length == 4 &&
            row.runs[1].style == monospace, "UTF-16 style spans must include the full emoji and literal code");
    const auto begin = row.source_offset(2, true);
    const auto end = row.source_offset(6, false);
    const auto [from, to] = row.expand_deletion(begin, end);
    require(doc.line(0).text.substr(from, to - from) == "**粗体😊**", "Deleting a whole formatted span must consume its delimiters");
    require(row.display_offset(begin) == 2 && row.display_offset(end) == 6, "Source and display boundaries must round trip");
    require(project(doc.line(1), false).text == L"标题" && project(doc.line(2), false).text.empty(),
            "Optional heading closers must stay hidden");
    require(project(doc.line(1), true).text == L"### 标题 ###  ", "Explicit source mode must show markers");
    require(to_utf8(row.text) == "a 粗体😊 b x*y c #", "Supplementary Unicode characters must round trip");
}

void fences_and_convergence() {
    Document doc;
    require(doc.reset("in\n  ````js\n  **x**\n```\n  ````\nafter\n"), "Code fixture should open");
    require(project(doc.line(1), false).text.empty() && doc.line(1).block.kind == RowKind::fence_open,
            "Opening delimiter and language are absent from editable text");
    require(project(doc.line(2), false).text == L"**x**" && doc.line(2).block.kind == RowKind::code,
            "Code text must be literal with fence indentation stripped");
    require(doc.line(3).block.kind == RowKind::code && doc.line(4).block.kind == RowKind::fence_close,
            "Shorter delimiters remain code content");
    const Selection prior{{1, 2}, {1, 2}};
    require(doc.replace(prior, {1, 0}, {2, 0}, "").has_value(), "Deleting a fence must succeed");
    Document full;
    require(full.reset(doc.bytes()), "Edited content must open afresh");
    require(doc.size() == full.size(), "Incremental and full scans must have the same line count");
    for (std::size_t row = 0; row < doc.size(); ++row) {
        require(doc.line(row).block == full.line(row).block, "Incremental fence scan must agree with a full scan");
    }
    require(doc.undo().has_value() && doc.line(4).block.kind == RowKind::fence_close,
            "Undo reconstructs the previous fence state");
    require(doc.redo().has_value() && doc.bytes() == full.bytes(), "Redo restores line boundaries and endings");
}

void code_span_escaping() {
    Document doc;
    require(doc.reset("`x\\``\n``x\\``\n\\``x`"), "Escaped backtick fixture should open");
    require(project(doc.line(0), false).runs.empty(), "A double backtick run cannot close a single-backtick span");
    require(project(doc.line(1), false).text == L"x\\", "Backslash inside code cannot escape its closing delimiter");
    require(project(doc.line(2), false).text == L"`x", "An escaped backtick can precede a real code opener");
}

void large_block_edit() {
    Document doc;
    std::string source = "```js\n";
    for (int i = 0; i < 100000; ++i) source += "console.log('hello');\n";
    source += "```\n";
    require(doc.reset(source), "Large fenced block should be indexed");
    const auto untouched = doc.line(90000).stamp;
    const Selection target{{50000, 4}, {50000, 4}};
    require(doc.replace(target, target.caret, target.caret, "_").has_value(), "Middle of a large block must be editable");
    require(doc.scanned_lines() == 2 && doc.line(90000).stamp == untouched,
            "Editing a code line should preserve faraway cached layout keys");
}

void workspace_editing() {
    Document doc;
    const std::string fixture = "初稿\r\n复核";
    require(doc.reset(fixture), "Workspace fixture opens");
    const Selection all{{0, 0}, doc.end()};
    const auto tasks = paragraph_edit(doc, all, ParagraphKind::task);
    require(tasks.has_value(), "Can turn selected paragraphs into tasks");
    require(doc.replace(all, tasks->begin, tasks->end, tasks->text, tasks->selection).has_value(), "Task edit applies");
    require(doc.bytes() == "- [ ] 初稿\r\n- [ ] 复核", "Task edit preserves line endings");
    const auto task = project(doc.line(0), false);
    require(task.text == L"初稿" && task.paragraph.kind == ParagraphKind::task && !task.paragraph.checked,
            "Task syntax is projected away");
    const auto back = doc.undo();
    require(back && back->anchor == all.anchor && back->caret == all.caret && doc.bytes() == fixture,
            "Undo restores the original selection and bytes");
    const auto redone = doc.redo();
    require(redone && tasks->selection && redone->anchor == tasks->selection->anchor &&
            redone->caret == tasks->selection->caret, "Redo restores the toolbar selection");

    require(doc.reset("<u><mark>**界面**</mark></u> [A\\]B](<a%20b>) ~~完成~~"), "Inline fixture opens");
    const auto styled = project(doc.line(0), false);
    require(styled.text == L"界面 A]B 完成" && styled.runs.size() == 3, "Formatting and link delimiters stay hidden");
    require((styled.runs[0].style & (bold | highlight | underline)) == (bold | highlight | underline) &&
            styled.runs[1].style == hyperlink && styled.runs[2].style == strike, "Nested styles survive projection");
    const Selection chosen{{0, styled.source_offset(0, true)}, {0, styled.source_offset(2, false)}};
    const auto unbold = style_edit(doc, chosen, bold);
    require(unbold && unbold->text == "界面", "Toolbar toggle removes the selected style markers");

    require(doc.reset("| 标题 | 进度 |\n| --- | --- |\n| 已完成 | 当前 |\n结束"), "Table fixture opens");
    const auto head = project(doc.line(0), false, true);
    require(head.columns == 2 && head.text.find(L'\t') != head.text.npos, "Table columns have visual stops");
    require(project(doc.line(1), false).text.empty() && doc.line(1).block.kind == RowKind::table_rule &&
            doc.line(2).block.kind == RowKind::table && doc.line(3).block.kind == RowKind::prose,
            "Table separators stay hidden and the table stops at prose");

    require(doc.reset("## 标题\n后记"), "Block fixture opens");
    const Selection at_heading{{0, 3}, {0, 3}};
    const auto rule = block_edit(doc, at_heading, "---\n", 4);
    require(doc.replace(at_heading, rule.begin, rule.end, rule.text, rule.selection).has_value(), "Block edit applies");
    require(doc.bytes() == "## 标题\n\n---\n\n后记", "Inserting a block preserves the heading and following paragraph");
}

}  // namespace

int main() {
    round_trip_and_edit();
    style_and_caret();
    fences_and_convergence();
    code_span_escaping();
    large_block_edit();
    workspace_editing();
}
