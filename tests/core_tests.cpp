#include "editor/code_highlighting.h"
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

void strikethrough_editing() {
    Document doc;
    const std::string phrase = "获取network面板信息";
    require(doc.reset("~~" + phrase + "~~"), "Standalone strikethrough opens");
    const auto standalone = project(doc.line(0), false);
    require(standalone.text == to_utf16(phrase) && standalone.runs.size() == 1 && standalone.runs[0].style == strike,
            "A mixed Chinese and ASCII span gets a strikethrough");

    const std::string prefix = "network性能监听，";
    const std::string suffix = "并记录";
    require(doc.reset(prefix + phrase + suffix), "Mixed-text toolbar example opens");
    const Selection selection{{0, prefix.size()}, {0, prefix.size() + phrase.size()}};
    const auto edit = style_edit(doc, selection, strike);
    require(edit && doc.replace(selection, edit->begin, edit->end, edit->text, edit->selection),
            "Toolbar applies strikethrough to a selection next to other text");
    const auto view = project(doc.line(0), false);
    require(view.text == to_utf16(prefix + phrase + suffix) && view.runs.size() == 1 &&
            view.runs[0].style == strike && view.runs[0].start == to_utf16(prefix).size() &&
            view.runs[0].length == to_utf16(phrase).size(),
            "Only the selected words get a visible strikethrough and the tildes stay hidden");
    require(project(doc.line(0), true).text == to_utf16(prefix + "~~" + phrase + "~~" + suffix),
            "Source mode preserves the saved Markdown");
    const auto toggle = style_edit(doc, *edit->selection, strike);
    require(toggle && toggle->text == phrase, "Toolbar finds the same span when toggling the strikethrough off");

    require(doc.reset("说明，~~（废弃）~~。\n前~~旧版~~后\n~~　空格~~\n`~~字面~~`\n\\~~字面~~"),
            "Punctuation and literal fixtures open");
    require(project(doc.line(0), false).text == L"说明，（废弃）。", "Full-width punctuation allows paired tildes");
    require(project(doc.line(1), false).text == L"前旧版后", "Matching tildes work between Chinese characters");
    require(project(doc.line(2), false).runs.empty(), "A full-width internal leading space prevents a match");
    const auto code = project(doc.line(3), false);
    const auto escaped = project(doc.line(4), false);
    require(code.text == L"~~字面~~" && code.runs.size() == 1 && code.runs[0].style == monospace &&
            escaped.text == L"~~字面~~" && escaped.runs.empty(),
            "Inline code and escaped tildes stay literal");
}

void text_color_palette_editing() {
    Document doc;
    for (const auto& color : text_colors) {
        if (color.style == text_default) continue;
        require(doc.reset("前文本后"), "Palette fixture opens");
        const Selection selected{{0, 3}, {0, 9}};
        const auto edit = style_edit(doc, selected, color.style);
        require(edit && doc.replace(selected, edit->begin, edit->end, edit->text, edit->selection),
                "Each swatch applies a distinct saved color");
        Document reopened;
        require(reopened.reset(doc.bytes()), "Color markup reopens");
        const auto view = project(reopened.line(0), false);
        require(view.text == L"前文本后" && view.runs.size() == 1 && view.runs[0].start == 1 &&
                view.runs[0].length == 2 && view.runs[0].style == color.style,
                "The selected text keeps its color after reopening");
        require(!style_edit(doc, *edit->selection, color.style), "Picking the existing color leaves it applied");
        const auto reset = style_edit(doc, *edit->selection, text_default);
        require(reset && doc.replace(*edit->selection, reset->begin, reset->end, reset->text, reset->selection) &&
                doc.bytes() == "前文本后", "The default swatch removes the original color wrapper");
    }
    require(doc.reset("a<span style=\"color:#b42342\">bc</span>d"), "Existing red prose opens");
    const auto before = project(doc.line(0), false);
    const Selection selection{{0, before.source_offset(2, true)}, {0, before.source_offset(4, false)}};
    const auto edit = style_edit(doc, selection, text_purple);
    require(edit && doc.replace(selection, edit->begin, edit->end, edit->text, edit->selection),
            "The swatch can replace part of an existing color");
    const auto view = project(doc.line(0), false);
    require(view.text == L"abcd" && view.runs.size() == 2 &&
            view.runs[0].start == 1 && view.runs[0].length == 1 && view.runs[0].style == text_red &&
            view.runs[1].start == 2 && view.runs[1].length == 2 && view.runs[1].style == text_purple,
            "Only the selected part is recolored across an existing color boundary");
}

void image_projection() {
    Document doc;
    require(doc.reset("前![book_theme](<素材/图片%20%281%29.png>)后\n![](icon.svg)\n`![raw](img.png)`"),
            "Image fixtures open");
    const auto view = project(doc.line(0), false);
    require(view.text == L"前book_theme后" && view.images.size() == 1 &&
            view.images[0].start == 1 && view.images[0].length == 10,
            "A picture keeps its visible range and fallback label");
    const auto& image = view.images.front();
    require(doc.line(0).text.substr(image.target_begin, image.target_end - image.target_begin) ==
            "<素材/图片%20%281%29.png>", "Image metadata keeps the exact encoded path");
    const auto empty = project(doc.line(1), false);
    require(empty.images.size() == 1 && empty.images[0].length == 1 && empty.text.size() == 1 &&
            empty.source_offset(0, true) == 0 && empty.source_offset(1, false) == doc.line(1).text.size(),
            "A missing alt label still has a selectable picture position");
    require(project(doc.line(0), true).images.empty() && project(doc.line(2), false).images.empty(),
            "Source mode and code spans keep literal image syntax");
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

void remove_empty_code_block() {
    Document doc;
    require(doc.reset("前文\r\n```js\r\nx\r\n```\r\n后文\n"), "Fenced edit fixture opens");
    require(!empty_code_block_backspace(doc, {2, 0}), "A nonempty code line must protect its fence");
    const Selection previous{{2, 1}, {2, 1}};
    const auto cleared = doc.replace(previous, {2, 0}, {2, 1}, {});
    require(cleared && cleared->caret == Position{2, 0}, "Deleting the last character leaves an empty code line");
    const auto edit = empty_code_block_backspace(doc, cleared->caret);
    require(edit && edit->begin == Position{1, 0} && edit->end == Position{4, 0},
            "A second backspace removes both code fences");
    const auto removed = doc.replace(*cleared, edit->begin, edit->end, edit->text);
    require(removed && removed->caret == Position{1, 0} && doc.bytes() == "前文\r\n后文\n",
            "Removing a code block preserves surrounding prose and mixed line endings");
    const auto restored = doc.undo();
    require(restored && restored->caret == cleared->caret && doc.bytes() == "前文\r\n```js\r\n\r\n```\r\n后文\n",
            "Undo restores the empty block and caret as a single edit");
    require(doc.redo().has_value() && doc.bytes() == "前文\r\n后文\n", "Redo removes the empty block again");

    require(doc.reset("~~~\n~~~"), "Empty block with no body opens");
    const Selection header{{0, 3}, {0, 3}};
    const auto bodyless = empty_code_block_backspace(doc, header.caret);
    require(bodyless && doc.replace(header, bodyless->begin, bodyless->end, bodyless->text) &&
            doc.bytes().empty() && doc.size() == 1, "Removing the only block leaves an editable empty document");
    require(doc.reset("  ~~~py\n  "), "Unclosed indented empty block opens");
    const auto unclosed = empty_code_block_backspace(doc, doc.end());
    require(unclosed && unclosed->end == doc.end(), "An empty unclosed block can be removed through EOF");
    require(doc.reset("```\nkeep\n\n```"), "Nonempty block with a blank tail opens");
    require(!empty_code_block_backspace(doc, {2, 0}), "A blank tail must protect remaining code");
    require(doc.reset("```\n\n\n```"), "Multiple blank code lines open");
    require(!empty_code_block_backspace(doc, {1, 0}) && !empty_code_block_backspace(doc, {2, 0}),
            "Whole-block removal waits until the last empty code line");
}

void fence_language_editing() {
    Document doc;
    CodeHighlighting highlighting;
    const std::string original = "  ````js title=\"旧标题\"\r\n  public string name;\r\n  ````\r\n";
    require(doc.reset(original) && fence_language(doc.line(0)) == "js", "A code fence exposes its language label");
    require(highlighting.colors(doc, 1).front() == CodeColor::variable, "The JavaScript profile colors the original block");
    const Selection caret{{1, 2}, {1, 2}};
    const auto edit = fence_language_edit(doc, 0, "  c# ");
    require(edit && doc.replace(caret, edit->begin, edit->end, edit->text, caret),
            "Updating a language is a normal document edit");
    require(doc.bytes() == "  ````c# title=\"旧标题\"\r\n  public string name;\r\n  ````\r\n" &&
            fence_language(doc.line(0)) == "c#", "The fence and its additional options survive an edit");
    require(highlighting.colors(doc, 1).front() == CodeColor::keyword, "Editing a language refreshes existing code colors");
    require(doc.undo().has_value() && doc.bytes() == original, "Undo restores the original language and source");
    require(!fence_language_edit(doc, 0, "bad label") && !fence_language_edit(doc, 0, "`unsafe") &&
            !fence_language_edit(doc, 1, "go"), "Only one safe label on an opening fence is accepted");

    require(doc.reset("~~~\nvalue\n~~~"), "An unlabelled fence opens");
    const auto add = fence_language_edit(doc, 0, "py");
    require(add && doc.replace({}, add->begin, add->end, add->text) && doc.bytes() == "~~~py\nvalue\n~~~",
            "A language can be added to an unlabelled fence");
    const auto clear = fence_language_edit(doc, 0, {});
    require(clear && doc.replace({}, clear->begin, clear->end, clear->text) && doc.bytes() == "~~~\nvalue\n~~~" &&
            highlighting.colors(doc, 1).empty(), "Clearing the language restores plain code");
    require(doc.reset("``` {#example}\nvalue\n```") && fence_language(doc.line(0)).empty(),
            "Options alone do not count as a language");
    const auto with_options = fence_language_edit(doc, 0, "rust");
    require(with_options && doc.replace({}, with_options->begin, with_options->end, with_options->text) &&
            doc.bytes() == "``` rust {#example}\nvalue\n```", "A language is inserted before existing options");
}

void fenced_code_highlighting() {
    Document doc;
    CodeHighlighting highlighting;
    require(doc.reset("  ```JS title\r\n  const text = `中文`; // note\r\n"
                      "  /* comment\r\n  function answer() { return 42; }\r\n  */\r\n  ```\r\n"
                      "```c#\npublic string v = @\"中文\";\nfunction answer\n#region Sample\n```\n"
                      "```unknown\nconst value = 42;\n```"), "Highlight fixture should open");
    const auto js = highlighting.colors(doc, 1);
    const auto code = std::string_view(doc.line(1).text).substr(2);
    require(js.size() == code.size() && js.front() == CodeColor::keyword, "JS honors alias and fence indentation");
    const auto unicode = code.find("中文");
    require(js[unicode] == CodeColor::literal && js[unicode + 5] == CodeColor::literal &&
            js[code.find("//")] == CodeColor::comment, "Template strings and comments cover their UTF-8 bytes");
    require(highlighting.colors(doc, 3).front() == CodeColor::comment,
            "Multiline comment state reaches lines after the opening comment");

    const auto cs = highlighting.colors(doc, 7);
    require(cs.size() == doc.line(7).text.size() && cs.front() == CodeColor::keyword &&
            cs[doc.line(7).text.find('@')] == CodeColor::literal, "C# keywords and verbatim strings are recognized");
    require(highlighting.colors(doc, 8).front() == CodeColor::variable &&
            highlighting.colors(doc, 9).front() == CodeColor::directive, "C# uses its own syntax rules");
    require(highlighting.colors(doc, 12).empty(), "An unknown fence language stays plain");

    const Selection before{{2, 2}, {2, 2}};
    require(doc.replace(before, {2, 2}, {2, 4}, "//").has_value(), "Comment edit must succeed");
    const auto changed = highlighting.colors(doc, 3);
    const auto digits = doc.line(3).text.find("42") - 2;
    require(changed.front() == CodeColor::keyword && changed[digits] == CodeColor::number,
            "Editing an earlier line must invalidate colors of later code lines");
    require(doc.undo().has_value() && highlighting.colors(doc, 3).front() == CodeColor::comment,
            "Undo must restore multiline coloring");

    require(doc.reset("```js\n" + std::string(130 * 1024, 'a') + "\nreturn 42;\n```"),
            "Oversized code fixture should open");
    require(highlighting.colors(doc, 2).empty(), "Oversized code blocks stay plain");
}

void javascript_name_highlighting() {
    Document doc;
    CodeHighlighting highlighting;
    require(doc.reset("```js\n"
                      "const observer = new PerformanceObserver((list) => list.getEntries());\n"
                      "function 处理(entry) { return entry?.get?.() ?? entry.initiatorType; }\n"
                      "observer.observe({ entryTypes: ['getEntries()'], ...options });\n"
                      "console.log /* getEntries() */ ('ok');\n"
                      "const choice = ready ? yes : no;\n"
                      "```\n"
                      "```cs\npublic void Run() { WriteLine(123); }\n```"), "Name fixture should open");
    const auto matches = [&](std::size_t row, std::string_view token, CodeColor color) {
        const auto pos = doc.line(row).text.find(token);
        const auto colors = highlighting.colors(doc, row);
        for (std::size_t byte = 0; byte < token.size(); ++byte) {
            if (pos == std::string_view::npos || pos + byte >= colors.size() || colors[pos + byte] != color) return false;
        }
        return true;
    };
    require(matches(1, "observer", CodeColor::variable) && matches(1, "list", CodeColor::variable) &&
            matches(1, "PerformanceObserver", CodeColor::builtin) &&
            matches(1, "getEntries", CodeColor::function), "JS variables, APIs and calls get distinct colors");
    require(matches(2, "处理", CodeColor::function) && matches(2, "get", CodeColor::function) &&
            matches(2, "initiatorType", CodeColor::property), "JS handles UTF-8 names and optional chaining");
    require(matches(3, "entryTypes", CodeColor::property) && matches(3, "options", CodeColor::variable) &&
            matches(3, "getEntries()", CodeColor::literal), "Object keys, spread and strings retain their styles");
    require(matches(4, "console", CodeColor::builtin) && matches(4, "log", CodeColor::function) &&
            matches(4, "getEntries()", CodeColor::comment), "Call lookahead skips comments without recoloring them");
    require(matches(5, "yes", CodeColor::variable), "The ternary colon does not turn its operand into a property");
    require(matches(8, "Run", CodeColor::function) && matches(8, "WriteLine", CodeColor::function),
            "C# declarations and calls are highlighted");
}

void language_highlighting_profiles() {
    using enum CodeColor;
    struct Example {
        std::string_view language;
        std::string_view text;
        std::string_view token;
        CodeColor color;
    };
    constexpr Example examples[]{
        {"TS example", "interface User { name: string }", "interface", keyword},
        {"ts", "interface User { name: string }", "User", builtin},
        {"ts", "interface User { name: string }", "name", property},
        {"c", "int twice(int n) { return n + n; }", "twice", function},
        {"c", "int new = 0;", "new", variable},
        {"c++", "auto value = node->count;", "count", property},
        {"java", "class Sample { void run() {} }", "run", function},
        {"java", "class Sample { void run() {} }", "Sample", builtin},
        {"golang", "func render(value string) string { return `text` }", "`text`", literal},
        {"kt", "fun render(value: String) = value.length", "String", builtin},
        {"kt", "fun render(value: String) = value.length", "length", property},
        {"swift", "func total(_ x: Int) -> Int { x + 2 }", "total", function},
        {"py", "def render(value): return value.strip()", "render", function},
        {"py", "def render(value): return value.strip()", "strip", function},
        {"python", "class Report: pass", "Report", builtin},
        {"rs", "fn twice(n: i32) -> i32 { n + n }", "i32", builtin},
        {"rust", "fn main() { println!(\"yes\"); }", "println!", function},
        {"rb", "def twice(value)", "twice", function},
        {"lua", "local function twice(value)", "value", variable},
        {"dart", "String render(String value) => value.trim();", "render", function},
        {"r", "data <- read.csv(\"input.csv\")", "read.csv", builtin},
        {"php", "function render($value) { return $value; }", "$value", variable},
        {"php", "function render($value) { return $value; }", "render", function},
        {"html", "<div class=\"demo\">Hello</div>", "class", property},
        {"html", "<script>const n = 1;</script>", "const", keyword},
        {"html", "<script>const n = getValue();</script>", "getValue", function},
        {"html", "<style>.panel { padding: 8px; }</style>", "8px", number},
        {"html", "<script type=\"application/json\">{\"count\": 1}</script>", "count", property},
        {"xml", "<project id=\"demo\" />", "id", property},
        {"css", ".demo { color: red; }", "color", property},
        {"css", ".demo { color: red; }", "demo", function},
        {"css", ".demo { margin: -0.5rem; width: calc(50% - 1px); }", "-0.5rem", number},
        {"css", ".demo { margin: -0.5rem; width: calc(50% - 1px); }", "calc", function},
        {"css", ".demo { --accent: #4a6; color: var(--accent); }", "--accent", variable},
        {"css", ".demo { --accent: #4a6; color: var(--accent); }", "#4a6", builtin},
        {"scss", "$accent: #467; .demo { color: $accent; }", "$accent", variable},
        {"less", "@accent: #467; .demo { color: @accent; }", "@accent", variable},
        {"sql", "SELECT COUNT(id) FROM records", "SELECT", keyword},
        {"sql", "SELECT COUNT(id) FROM records", "COUNT", builtin},
        {"sh", "echo $HOME", "$HOME", variable},
        {"ps1", "Write-Host $message", "Write-Host", function},
        {"ps1", "Write-Host $message", "$message", variable},
        {"json", "{\"answer\": 42}", "answer", property},
        {"jsonc", "// comment", "comment", comment},
        {"yml", "enabled: true", "enabled", property},
        {"toml", "enabled = true", "true", keyword},
    };
    Document doc;
    CodeHighlighting highlighting;
    for (const auto& example : examples) {
        std::string source = "```";
        source.append(example.language).append("\n").append(example.text).append("\n```");
        require(doc.reset(source), "Language sample must open");
        const auto pos = example.text.find(example.token);
        const auto colors = highlighting.colors(doc, 1);
        if (pos == std::string_view::npos || colors.size() != example.text.size()) {
            std::cerr << example.language << " has no color data for " << example.text << '\n';
            require(false, "Language profile must highlight the whole code line");
        }
        for (std::size_t i = 0; i < example.token.size(); ++i) {
            if (colors[pos + i] == example.color) continue;
            std::cerr << example.language << " has unexpected color for " << example.token << '\n';
            require(false, "Language sample must use its intended token color");
        }
    }
}

void vue_code_highlighting() {
    Document doc;
    CodeHighlighting highlighting;
    require(doc.reset(R"vue(```Vue
<template>
  <!-- {{ ignored }} <style>.comment { color: red; }</style> -->
  <UserCard v-if="ready" :title="user.name" @click="select(user)">
    {{ formatUser(user, { fallback: '}}' }) }}
  </UserCard>
</template>
<script setup lang = "ts" data-caption="x > y">
interface User { name: string }
const select = (user: User) => console.log(user)
</script>
<style scoped>
.card:hover { --space: 8px; padding: var(--space); color: #4A6; }
</style>
<style lang=less>
@accent: #467;
</style>
```)vue"), "Vue fixture should open");
    const auto matches = [&](std::size_t row, std::string_view token, CodeColor color) {
        const auto pos = doc.line(row).text.find(token);
        const auto colors = highlighting.colors(doc, row);
        if (pos == std::string_view::npos || pos + token.size() > colors.size()) return false;
        for (const auto byte : colors.subspan(pos, token.size())) {
            if (byte != color) return false;
        }
        return true;
    };
    using enum CodeColor;
    require(matches(2, "ignored", comment) && matches(2, ".comment", comment),
            "Vue ignores expressions and style tags in HTML comments");
    require(matches(3, "UserCard", builtin) && matches(3, "v-if", directive) && matches(3, ":title", directive) &&
            matches(3, "@click", directive) && matches(3, "ready", variable) && matches(3, "name", property) &&
            matches(3, "select", function), "Vue distinguishes components, directives and attribute expressions");
    require(matches(4, "{{", directive) && matches(4, "formatUser", function) && matches(4, "'}}'", literal),
            "Vue interpolation preserves nested expressions and braces inside strings");
    require(matches(8, "interface", keyword) && matches(8, "User", builtin) && matches(9, "console", builtin),
            "Vue selects the TypeScript profile for script setup");
    require(matches(12, "card", function) && matches(12, "padding", property) && matches(12, "8px", number) &&
            matches(15, "@accent", variable), "Vue picks styles for CSS and Less regions independently");
}

void large_block_edit() {
    Document doc;
    std::string source = "```js\n";
    for (int i = 0; i < 100000; ++i) source += "console.log('hello');\n";
    source += "```\n";
    require(doc.reset(source), "Large fenced block should be indexed");
    CodeHighlighting highlighting;
    require(highlighting.colors(doc, 50000).empty(), "A very long fenced block can scroll without full lexing");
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
    const auto link = styled.link_at(4);
    require(link && styled.link_at(3) == link && styled.link_at(5) == link && !styled.link_at(6) &&
            !styled.link_at(2) && !project(doc.line(0), true).link_at(4),
            "Only the rendered link label is clickable");
    const auto target = scan_link_destination(" <https://example.test/a%20b?q=1> \"Title\"");
    require(target.address == "https://example.test/a%20b?q=1" && target.suffix == " \"Title\"" &&
            scan_link_destination(R"(https://example.test/\(a\) 'Title')").address == R"(https://example.test/\(a\))",
            "Link editing separates the address from its title");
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
    strikethrough_editing();
    text_color_palette_editing();
    image_projection();
    fences_and_convergence();
    remove_empty_code_block();
    fence_language_editing();
    code_span_escaping();
    fenced_code_highlighting();
    javascript_name_highlighting();
    language_highlighting_profiles();
    vue_code_highlighting();
    large_block_edit();
    workspace_editing();
}
