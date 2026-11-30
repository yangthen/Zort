#include "editor/code_languages.h"

#include <initializer_list>

#include "ILexer.h"
#include "SciLexer.h"
#include "LexerModule.h"

extern const Lexilla::LexerModule lmBash, lmCPP, lmCss, lmDart, lmHTML, lmJSON, lmLua, lmPHPSCRIPT,
    lmPowerShell, lmPython, lmR, lmRuby, lmRust, lmSQL, lmTOML, lmXML, lmYAML;

namespace zort {
namespace {

using enum CodeColor;

struct StyleGroup {
    CodeColor color;
    std::initializer_list<int> styles;
};

constexpr LexerColors palette(std::initializer_list<StyleGroup> groups) {
    LexerColors colors{};
    for (const auto& group : groups) {
        for (const auto style : group.styles) colors[style] = group.color;
    }
    return colors;
}

constexpr auto cpp_colors = palette({
    {keyword, {SCE_C_WORD}}, {builtin, {SCE_C_WORD2, SCE_C_GLOBALCLASS}},
    {literal, {SCE_C_STRING, SCE_C_CHARACTER, SCE_C_STRINGEOL, SCE_C_VERBATIM, SCE_C_REGEX, SCE_C_STRINGRAW,
               SCE_C_TRIPLEVERBATIM, SCE_C_HASHQUOTEDSTRING, SCE_C_ESCAPESEQUENCE}},
    {number, {SCE_C_NUMBER}}, {directive, {SCE_C_PREPROCESSOR}},
    {comment, {SCE_C_COMMENT, SCE_C_COMMENTLINE, SCE_C_COMMENTDOC, SCE_C_COMMENTLINEDOC, SCE_C_COMMENTDOCKEYWORD,
               SCE_C_COMMENTDOCKEYWORDERROR, SCE_C_PREPROCESSORCOMMENT, SCE_C_PREPROCESSORCOMMENTDOC}},
});
constexpr auto python_colors = palette({
    {keyword, {SCE_P_WORD}}, {builtin, {SCE_P_CLASSNAME, SCE_P_WORD2}}, {function, {SCE_P_DEFNAME}},
    {directive, {SCE_P_DECORATOR}}, {property, {SCE_P_ATTRIBUTE}}, {number, {SCE_P_NUMBER}},
    {literal, {SCE_P_STRING, SCE_P_CHARACTER, SCE_P_TRIPLE, SCE_P_TRIPLEDOUBLE, SCE_P_STRINGEOL,
               SCE_P_FSTRING, SCE_P_FCHARACTER, SCE_P_FTRIPLE, SCE_P_FTRIPLEDOUBLE}},
    {comment, {SCE_P_COMMENTLINE, SCE_P_COMMENTBLOCK}},
});
constexpr auto rust_colors = palette({
    {keyword, {SCE_RUST_WORD}}, {builtin, {SCE_RUST_WORD2}}, {function, {SCE_RUST_MACRO}},
    {variable, {SCE_RUST_LIFETIME}}, {number, {SCE_RUST_NUMBER}},
    {literal, {SCE_RUST_STRING, SCE_RUST_STRINGR, SCE_RUST_CHARACTER, SCE_RUST_BYTESTRING,
               SCE_RUST_BYTESTRINGR, SCE_RUST_BYTECHARACTER, SCE_RUST_CSTRING, SCE_RUST_CSTRINGR}},
    {comment, {SCE_RUST_COMMENTBLOCK, SCE_RUST_COMMENTLINE, SCE_RUST_COMMENTBLOCKDOC, SCE_RUST_COMMENTLINEDOC}},
});
constexpr auto ruby_colors = palette({
    {keyword, {SCE_RB_WORD}}, {builtin, {SCE_RB_CLASSNAME, SCE_RB_MODULE_NAME, SCE_RB_STDIN, SCE_RB_STDOUT, SCE_RB_STDERR}},
    {function, {SCE_RB_DEFNAME}}, {variable, {SCE_RB_GLOBAL, SCE_RB_INSTANCE_VAR, SCE_RB_CLASS_VAR}},
    {number, {SCE_RB_NUMBER}}, {comment, {SCE_RB_COMMENTLINE, SCE_RB_POD, SCE_RB_DATASECTION}},
    {literal, {SCE_RB_STRING, SCE_RB_CHARACTER, SCE_RB_REGEX, SCE_RB_SYMBOL, SCE_RB_BACKTICKS, SCE_RB_HERE_DELIM,
               SCE_RB_HERE_Q, SCE_RB_HERE_QQ, SCE_RB_HERE_QX, SCE_RB_STRING_Q, SCE_RB_STRING_QQ, SCE_RB_STRING_QX,
               SCE_RB_STRING_QR, SCE_RB_STRING_QW, SCE_RB_STRING_W, SCE_RB_STRING_I, SCE_RB_STRING_QI, SCE_RB_STRING_QS}},
});
constexpr auto lua_colors = palette({
    {keyword, {SCE_LUA_WORD}}, {builtin, {SCE_LUA_WORD2, SCE_LUA_WORD3, SCE_LUA_WORD4}}, {number, {SCE_LUA_NUMBER}},
    {comment, {SCE_LUA_COMMENT, SCE_LUA_COMMENTLINE, SCE_LUA_COMMENTDOC}},
    {literal, {SCE_LUA_STRING, SCE_LUA_CHARACTER, SCE_LUA_LITERALSTRING, SCE_LUA_STRINGEOL}},
    {directive, {SCE_LUA_LABEL, SCE_LUA_PREPROCESSOR}},
});
constexpr auto dart_colors = palette({
    {keyword, {SCE_DART_KW_PRIMARY, SCE_DART_KW_SECONDARY, SCE_DART_KW_TERTIARY}},
    {builtin, {SCE_DART_KW_TYPE}}, {variable, {SCE_DART_IDENTIFIER_STRING}},
    {property, {SCE_DART_KEY}}, {directive, {SCE_DART_METADATA}}, {number, {SCE_DART_NUMBER}},
    {literal, {SCE_DART_STRING_SQ, SCE_DART_STRING_DQ, SCE_DART_TRIPLE_STRING_SQ, SCE_DART_TRIPLE_STRING_DQ,
               SCE_DART_RAWSTRING_SQ, SCE_DART_RAWSTRING_DQ, SCE_DART_TRIPLE_RAWSTRING_SQ, SCE_DART_TRIPLE_RAWSTRING_DQ,
               SCE_DART_ESCAPECHAR, SCE_DART_STRINGEOL}},
    {comment, {SCE_DART_COMMENTLINE, SCE_DART_COMMENTLINEDOC, SCE_DART_COMMENTBLOCK, SCE_DART_COMMENTBLOCKDOC}},
});
constexpr auto r_colors = palette({
    {keyword, {SCE_R_KWORD}}, {builtin, {SCE_R_BASEKWORD, SCE_R_OTHERKWORD}},
    {literal, {SCE_R_STRING, SCE_R_STRING2, SCE_R_RAWSTRING, SCE_R_RAWSTRING2, SCE_R_ESCAPESEQUENCE}},
    {comment, {SCE_R_COMMENT}}, {number, {SCE_R_NUMBER}},
});
constexpr auto html_colors = palette({
    {keyword, {SCE_H_TAG, SCE_H_TAGEND, SCE_H_SCRIPT, SCE_HJ_KEYWORD, SCE_HPHP_WORD}},
    {builtin, {SCE_H_TAGUNKNOWN}},
    {property, {SCE_H_ATTRIBUTE, SCE_H_ATTRIBUTEUNKNOWN}},
    {literal, {SCE_H_DOUBLESTRING, SCE_H_SINGLESTRING, SCE_H_VALUE, SCE_H_ENTITY, SCE_H_SGML_DOUBLESTRING,
               SCE_H_SGML_SIMPLESTRING, SCE_HJ_DOUBLESTRING, SCE_HJ_SINGLESTRING, SCE_HJ_STRINGEOL, SCE_HJ_REGEX,
               SCE_HJ_TEMPLATELITERAL, SCE_HPHP_HSTRING, SCE_HPHP_SIMPLESTRING}},
    {number, {SCE_H_NUMBER, SCE_HJ_NUMBER, SCE_HPHP_NUMBER}},
    {comment, {SCE_H_COMMENT, SCE_H_XCCOMMENT, SCE_H_SGML_COMMENT, SCE_H_SGML_1ST_PARAM_COMMENT, SCE_HJ_COMMENT,
               SCE_HJ_COMMENTLINE, SCE_HJ_COMMENTDOC, SCE_HPHP_COMMENT, SCE_HPHP_COMMENTLINE}},
    {directive, {SCE_H_XMLSTART, SCE_H_XMLEND, SCE_H_SGML_COMMAND, SCE_H_QUESTION}},
    {variable, {SCE_HPHP_VARIABLE, SCE_HPHP_COMPLEX_VARIABLE, SCE_HPHP_HSTRING_VARIABLE}},
});
constexpr auto css_colors = palette({
    {keyword, {SCE_CSS_TAG}}, {function, {SCE_CSS_CLASS}},
    {builtin, {SCE_CSS_ID, SCE_CSS_PSEUDOCLASS, SCE_CSS_UNKNOWN_PSEUDOCLASS, SCE_CSS_PSEUDOELEMENT, SCE_CSS_EXTENDED_PSEUDOCLASS,
               SCE_CSS_EXTENDED_PSEUDOELEMENT}},
    {property, {SCE_CSS_IDENTIFIER, SCE_CSS_UNKNOWN_IDENTIFIER, SCE_CSS_IDENTIFIER2, SCE_CSS_IDENTIFIER3,
                SCE_CSS_EXTENDED_IDENTIFIER, SCE_CSS_ATTRIBUTE}},
    {literal, {SCE_CSS_VALUE, SCE_CSS_DOUBLESTRING, SCE_CSS_SINGLESTRING}},
    {comment, {SCE_CSS_COMMENT}}, {variable, {SCE_CSS_VARIABLE}},
    {directive, {SCE_CSS_DIRECTIVE, SCE_CSS_GROUP_RULE, SCE_CSS_IMPORTANT}},
});
constexpr auto sql_colors = palette({
    {keyword, {SCE_SQL_WORD}}, {builtin, {SCE_SQL_WORD2}}, {property, {SCE_SQL_QUOTEDIDENTIFIER}},
    {literal, {SCE_SQL_STRING, SCE_SQL_CHARACTER, SCE_SQL_QOPERATOR}}, {number, {SCE_SQL_NUMBER}},
    {comment, {SCE_SQL_COMMENT, SCE_SQL_COMMENTLINE, SCE_SQL_COMMENTDOC, SCE_SQL_COMMENTLINEDOC,
               SCE_SQL_COMMENTDOCKEYWORD, SCE_SQL_COMMENTDOCKEYWORDERROR, SCE_SQL_SQLPLUS_COMMENT}},
});
constexpr auto shell_colors = palette({
    {keyword, {SCE_SH_WORD}}, {number, {SCE_SH_NUMBER}}, {comment, {SCE_SH_COMMENTLINE}},
    {literal, {SCE_SH_STRING, SCE_SH_CHARACTER, SCE_SH_BACKTICKS, SCE_SH_HERE_DELIM, SCE_SH_HERE_Q}},
    {variable, {SCE_SH_SCALAR, SCE_SH_PARAM}},
});
constexpr auto ps_colors = palette({
    {keyword, {SCE_POWERSHELL_KEYWORD}}, {function, {SCE_POWERSHELL_CMDLET, SCE_POWERSHELL_ALIAS, SCE_POWERSHELL_FUNCTION}},
    {number, {SCE_POWERSHELL_NUMBER}}, {variable, {SCE_POWERSHELL_VARIABLE}},
    {literal, {SCE_POWERSHELL_STRING, SCE_POWERSHELL_CHARACTER, SCE_POWERSHELL_HERE_STRING, SCE_POWERSHELL_HERE_CHARACTER}},
    {comment, {SCE_POWERSHELL_COMMENT, SCE_POWERSHELL_COMMENTSTREAM, SCE_POWERSHELL_COMMENTDOCKEYWORD}},
});
constexpr auto json_colors = palette({
    {keyword, {SCE_JSON_KEYWORD, SCE_JSON_LDKEYWORD}}, {property, {SCE_JSON_PROPERTYNAME}},
    {literal, {SCE_JSON_STRING, SCE_JSON_STRINGEOL, SCE_JSON_ESCAPESEQUENCE, SCE_JSON_URI, SCE_JSON_COMPACTIRI}},
    {number, {SCE_JSON_NUMBER}}, {comment, {SCE_JSON_LINECOMMENT, SCE_JSON_BLOCKCOMMENT}},
});
constexpr auto yaml_colors = palette({
    {keyword, {SCE_YAML_KEYWORD}}, {property, {SCE_YAML_IDENTIFIER}}, {directive, {SCE_YAML_REFERENCE, SCE_YAML_DOCUMENT}},
    {literal, {SCE_YAML_TEXT}}, {number, {SCE_YAML_NUMBER}}, {comment, {SCE_YAML_COMMENT}},
});
constexpr auto toml_colors = palette({
    {keyword, {SCE_TOML_KEYWORD}}, {property, {SCE_TOML_IDENTIFIER, SCE_TOML_KEY}}, {directive, {SCE_TOML_TABLE}},
    {literal, {SCE_TOML_STRING_SQ, SCE_TOML_STRING_DQ, SCE_TOML_TRIPLE_STRING_SQ, SCE_TOML_TRIPLE_STRING_DQ,
               SCE_TOML_ESCAPECHAR, SCE_TOML_DATETIME, SCE_TOML_STRINGEOL}},
    {number, {SCE_TOML_NUMBER}}, {comment, {SCE_TOML_COMMENT}},
});

#define ZORT_JS_WORDS "async await break case catch class const continue debugger default delete do else export extends " \
    "false finally for from function get if import in instanceof let new null of return set static super " \
    "switch this throw true try typeof undefined var void while with yield"
constexpr auto js_keywords = ZORT_JS_WORDS;
constexpr auto ts_keywords = ZORT_JS_WORDS
    " abstract any as asserts bigint boolean constructor declare enum implements infer interface is keyof module namespace "
    "never number object override private protected public readonly require satisfies string symbol type unique unknown";
#undef ZORT_JS_WORDS

constexpr auto js_builtins =
    "Array ArrayBuffer BigInt Boolean Date Error EvalError Float32Array Float64Array Function Int8Array "
    "Int16Array Int32Array Intl JSON Map Math Number Object Promise Proxy RangeError ReferenceError "
    "Reflect RegExp Set String Symbol SyntaxError TypeError Uint8Array Uint8ClampedArray Uint16Array "
    "Uint32Array WeakMap WeakSet WebAssembly decodeURI decodeURIComponent encodeURI encodeURIComponent "
    "eval globalThis isFinite isNaN parseFloat parseInt AbortController Blob CustomEvent DOMParser Document Element "
    "Event EventTarget File FormData Headers IntersectionObserver MutationObserver Node PerformanceObserver Request "
    "ResizeObserver Response TextDecoder TextEncoder URL URLSearchParams WebSocket Worker XMLHttpRequest "
    "cancelAnimationFrame clearInterval clearTimeout console crypto document fetch history localStorage location "
    "navigator performance queueMicrotask requestAnimationFrame sessionStorage setInterval setTimeout window";
constexpr auto cs_keywords =
    "abstract as base bool break byte case catch char checked class const continue decimal default delegate do double "
    "else enum event explicit extern false finally fixed float for foreach goto if implicit in int interface internal "
    "is lock long namespace new null object operator out override params private protected public readonly ref return "
    "sbyte sealed short sizeof stackalloc static string struct switch this throw true try typeof uint ulong unchecked "
    "unsafe ushort using virtual void volatile while add alias and ascending async await by descending dynamic equals "
    "file from get global group init into join let managed nameof nint not notnull nuint on or orderby partial record "
    "remove required scoped select set unmanaged value var when where with yield";
constexpr auto cpp_keywords =
    "_Alignas _Alignof _Atomic _Bool _Complex _Generic _Imaginary _Noreturn _Static_assert _Thread_local "
    "alignas alignof asm auto bool break case catch char char8_t char16_t char32_t class co_await co_return co_yield "
    "concept const consteval constexpr constinit const_cast continue decltype default delete do double dynamic_cast "
    "else enum explicit export extern false final float for friend goto if inline int long module import mutable namespace "
    "new noexcept nullptr operator override private protected public register reinterpret_cast requires restrict return "
    "short signed sizeof static static_assert static_cast struct switch template this thread_local throw true try "
    "typedef typeid typename typeof union unsigned using virtual void volatile wchar_t while";
constexpr auto c_keywords =
    "_Alignas _Alignof _Atomic _Bool _Complex _Generic _Imaginary _Noreturn _Static_assert _Thread_local "
    "alignas alignof auto bool break case char const constexpr continue default do double else enum extern false "
    "float for goto if inline int long nullptr register restrict return short signed sizeof static static_assert struct "
    "switch thread_local true typedef typeof typeof_unqual union unsigned void volatile while";
constexpr auto java_keywords =
    "abstract assert boolean break byte case catch char class const continue default do double else enum extends final "
    "finally float for goto if implements import instanceof int interface long native new non-sealed null package permits "
    "private protected public record return sealed short static strictfp super switch synchronized this throw throws "
    "transient true false try var void volatile while yield module requires exports opens uses provides";
constexpr auto go_keywords =
    "break case chan const continue default defer else fallthrough for func go goto if import interface map package range "
    "return select struct switch type var";
constexpr auto kotlin_keywords =
    "abstract actual annotation as break by case catch class companion const constructor continue crossinline data "
    "delegate do dynamic else enum expect external false final finally for fun get if import in infix init inline inner "
    "interface internal is lateinit noinline null object open operator out override package private protected public "
    "reified return sealed set super suspend tailrec this throw true try typealias val var vararg when where while";
constexpr auto swift_keywords =
    "actor any as associatedtype async await break case catch class continue convenience default defer deinit didSet do "
    "else enum extension fallthrough false fileprivate final for func get guard if import in init inout internal is lazy "
    "let mutating nil nonisolated nonmutating open operator override package private protocol public repeat required "
    "rethrows return self Self set some static struct subscript super switch throw throws true try typealias var weak "
    "where while willSet";
constexpr auto python_keywords =
    "False None True and as assert async await break case class continue def del elif else except finally for from "
    "global if import in is lambda match nonlocal not or pass raise return try while with yield";
constexpr auto rust_keywords =
    "as async await break const continue crate dyn else enum extern false fn for gen if impl in let loop match mod move "
    "mut pub ref return self Self static struct super trait true type unsafe use where while";
constexpr auto sql_keywords =
    "add all alter and any as asc begin between by case check collate column commit constraint create cross database "
    "default delete desc distinct drop else end except exists explain false fetch filter for foreign from full grant group "
    "having in index inner insert intersect into is join key lateral left like limit natural not null offset on or order "
    "outer over partition primary recursive references returning revoke right rollback row rows schema select set table "
    "then transaction trigger true truncate union unique update using values view when where window with";
constexpr auto php_keywords =
    "__halt_compiler abstract and array as break callable case catch class clone const continue declare default die do "
    "echo else elseif empty enddeclare endfor endforeach endif endswitch endwhile enum eval exit extends false final "
    "finally fn for foreach function global goto if implements include include_once instanceof insteadof interface isset "
    "list match namespace new null or print private protected public readonly require require_once return static switch "
    "throw trait true try unset use var while xor yield";

constexpr auto html_words =
    "a article aside body button canvas code div em footer form h1 h2 h3 head header html img input label li link "
    "main meta nav ol option p pre script section select slot span strong style table tbody td template textarea th "
    "thead title tr ul alt aria-label charset class content disabled for href id lang module name rel role scoped "
    "setup src style type value";
constexpr std::array<const char*, 6> markup_words{
    html_words, js_keywords, nullptr, nullptr, php_keywords, "doctype element entity attlist"
};
constexpr std::array<const char*, 6> css_words{
    "align-items animation background border box-shadow color display flex font font-family font-size gap grid height "
    "justify-content margin opacity padding position text-align transform transition width",
    "active checked disabled first-child focus focus-visible hover nth-child root"
};

constexpr CodeLanguage languages[]{
    {"js javascript mjs cjs", lmCPP, cpp_colors, {js_keywords, js_builtins}, SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::javascript},
    {"ts typescript mts cts", lmCPP, cpp_colors, {ts_keywords, js_builtins}, SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::javascript},
    {"cs csharp c# c-sharp", lmCPP, cpp_colors, {cs_keywords,
     "Array Console DateTime Dictionary Exception Func IEnumerable IList List Math Span String StringBuilder Task ValueTask"},
     SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::csharp},
    {"c", lmCPP, cpp_colors, {c_keywords, "FILE NULL free int64_t malloc printf size_t uint64_t"},
     SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::cpp},
    {"h cpp c++ cc cxx hpp hxx", lmCPP, cpp_colors, {cpp_keywords,
     "FILE NULL cout cerr cin free int64_t malloc optional printf size_t std string uint64_t unique_ptr vector"},
     SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::cpp},
    {"java", lmCPP, cpp_colors, {java_keywords,
     "ArrayList Arrays BigDecimal Boolean Class Collection Double Exception Integer List Long Map Math Object Optional "
     "Set String StringBuilder System Throwable"}, SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::java},
    {"go golang", lmCPP, cpp_colors, {go_keywords,
     "any append bool byte cap clear close comparable complex complex64 complex128 copy delete error false float32 "
     "float64 imag int int8 int16 int32 int64 iota len make max min new nil panic print println real recover rune "
     "string true uint uint8 uint16 uint32 uint64 uintptr"}, SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::go},
    {"kt kotlin kts", lmCPP, cpp_colors, {kotlin_keywords,
     "Any Array Boolean Byte Char Double Float Int List Long Map Nothing Pair Set Short String Unit println"},
     SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::kotlin},
    {"swift", lmCPP, cpp_colors, {swift_keywords,
     "Any AnyObject Array Bool Character Date Dictionary Double Float Int Result Set String URL UInt Void print"},
     SCE_C_IDENTIFIER, SCE_C_OPERATOR, CFamily::swift},
    {"py python python3 py3", lmPython, python_colors, {python_keywords,
     "abs all any bool bytes dict enumerate float int isinstance len list map max min object open print range repr "
     "reversed set sorted str sum super tuple type zip"}, SCE_P_IDENTIFIER, SCE_P_OPERATOR},
    {"rs rust", lmRust, rust_colors, {rust_keywords,
     "bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize Box Option Result String Vec"},
     SCE_RUST_IDENTIFIER, SCE_RUST_OPERATOR},
    {"rb ruby", lmRuby, ruby_colors,
     {"BEGIN END alias and begin break case class def defined? do else elsif end ensure false for if in module next nil "
      "not or redo rescue retry return self super then true undef unless until when while yield"},
     SCE_RB_IDENTIFIER, SCE_RB_OPERATOR},
    {"lua", lmLua, lua_colors,
     {"and break do else elseif end false for function goto if in local nil not or repeat return then true until while",
      "assert collectgarbage dofile error getmetatable ipairs load next pairs pcall print rawequal rawget rawlen rawset "
      "require select setmetatable tonumber tostring type xpcall",
      "coroutine debug io math os package string table utf8"}, SCE_LUA_IDENTIFIER, SCE_LUA_OPERATOR},
    {"dart", lmDart, dart_colors,
     {"assert break case catch class const continue default do else enum extends false final finally for if in is new "
      "null rethrow return super switch this throw true try var void while with",
      "abstract as covariant deferred dynamic export extension external factory Function get implements import interface "
      "late library mixin operator part required set static typedef",
      "async await base hide of on sealed show sync when yield",
      "bool double Future int Iterable List Map num Object Set Stream String"}, SCE_DART_IDENTIFIER, SCE_DART_OPERATOR},
    {"r rscript", lmR, r_colors,
     {"NA NA_character_ NA_integer_ NA_real_ NULL NaN Inf TRUE FALSE if else repeat while function for in next break",
      "c data.frame library list matrix mean median nrow paste plot print read.csv seq set.seed sum summary"},
     SCE_R_IDENTIFIER, SCE_R_OPERATOR},
    {"html htm", lmHTML, html_colors, markup_words, -1, -1, CFamily::none, false, Markup::html},
    {"vue", lmHTML, html_colors, markup_words, -1, -1, CFamily::none, false, Markup::vue},
    {"xml svg xhtml", lmXML, html_colors, {nullptr, js_keywords, nullptr, nullptr, nullptr, "doctype element entity attlist"}},
    {"php", lmPHPSCRIPT, html_colors, {nullptr, nullptr, nullptr, nullptr, php_keywords},
     SCE_HPHP_DEFAULT, SCE_HPHP_OPERATOR, CFamily::none, true},
    {"css", lmCss, css_colors, css_words, -1, -1, CFamily::none, false, Markup::none, CssDialect::css},
    {"scss", lmCss, css_colors, css_words, -1, -1, CFamily::none, false, Markup::none, CssDialect::scss},
    {"less", lmCss, css_colors, css_words, -1, -1, CFamily::none, false, Markup::none, CssDialect::less},
    {"sql", lmSQL, sql_colors, {sql_keywords,
     "avg bigint boolean char coalesce count date decimal int integer lower max min numeric round sum text time timestamp "
     "upper varchar"}, SCE_SQL_IDENTIFIER, SCE_SQL_OPERATOR},
    {"bash sh shell zsh", lmBash, shell_colors,
     {"case do done elif else esac fi for function if in select then time until while break cd continue echo eval exec "
      "exit export local printf read readonly return set shift source test trap unset wait"}},
    {"powershell ps ps1 pwsh", lmPowerShell, ps_colors,
     {"begin break catch class continue data default do else elseif end enum exit filter finally for foreach from function "
      "if in param process return switch throw trap try until using var while workflow",
      "foreach-object get-childitem get-content get-item get-location get-process get-service import-module invoke-command "
      "new-item out-file select-object set-content set-location sort-object start-process test-path where-object "
      "write-error write-host write-output"}},
    {"json jsonc", lmJSON, json_colors, {"false null true"}},
    {"yaml yml", lmYAML, yaml_colors, {"false False FALSE null Null NULL true True TRUE ~"}},
    {"toml", lmTOML, toml_colors, {"true false inf nan +inf -inf +nan -nan"}},
};

}  // namespace

void CodeLanguage::configure(Scintilla::ILexer5& lexer) const {
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words[i]) lexer.WordListSet(static_cast<int>(i), words[i]);
    }
    if (&module == &lmJSON) lexer.PropertySet("lexer.json.allow.comments", "1");
    if (css == CssDialect::scss) lexer.PropertySet("lexer.css.scss.language", "1");
    if (css == CssDialect::less) lexer.PropertySet("lexer.css.less.language", "1");
    if (family == CFamily::none) return;
    const bool js = family == CFamily::javascript;
    lexer.PropertySet("lexer.cpp.enable.preprocessor", family == CFamily::cpp || family == CFamily::csharp ? "1" : "0");
    lexer.PropertySet("lexer.cpp.track.preprocessor", "0");
    lexer.PropertySet("lexer.cpp.update.preprocessor", "0");
    lexer.PropertySet("lexer.cpp.allow.dollars",
                      js || family == CFamily::java || family == CFamily::kotlin || family == CFamily::swift ? "1" : "0");
    lexer.PropertySet("lexer.cpp.allow.hashes", js ? "1" : "0");
    lexer.PropertySet("lexer.cpp.backquoted.strings", js ? "2" : family == CFamily::go ? "1" : "0");
    const bool triple_quotes = family == CFamily::csharp || family == CFamily::java ||
                               family == CFamily::kotlin || family == CFamily::swift;
    lexer.PropertySet("lexer.cpp.triplequoted.strings", triple_quotes ? "1" : "0");
}

const CodeLanguage* find_code_language(std::string_view info) {
    info = info.substr(0, info.find_first_of(" \t"));
    std::array<char, 16> lowered{};
    if (info.empty() || info.size() > lowered.size()) return nullptr;
    for (std::size_t i = 0; i < info.size(); ++i) {
        const auto ch = info[i];
        lowered[i] = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
    }
    const std::string_view name(lowered.data(), info.size());
    for (const auto& language : languages) {
        auto aliases = language.aliases;
        while (!aliases.empty()) {
            const auto space = aliases.find(' ');
            if (aliases.substr(0, space) == name) return &language;
            if (space == std::string_view::npos) break;
            aliases.remove_prefix(space + 1);
        }
    }
    return nullptr;
}

}  // namespace zort
