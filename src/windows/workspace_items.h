#pragma once

#include "windows/workspace.h"

#include <array>

namespace zort {

struct ChromeItem {
    UINT command;
    const wchar_t* label;
    const wchar_t* glyph;
    float width{32};
};

inline constexpr std::array workspace_item_menu{
    ChromeItem{rename_workspace_item, L"重命名", L""},
    ChromeItem{delete_workspace_item, L"删除", L""},
    ChromeItem{reveal_workspace_item, L"打开文件位置", L""}
};

inline constexpr std::array toolbar_items{
    ChromeItem{undo_edit, L"撤销", L"\ue7a7"}, ChromeItem{redo_edit, L"重做", L"\ue7a6"},
    ChromeItem{0, L"", L"", 9}, ChromeItem{choose_paragraph, L"段落样式", L"", 78},
    ChromeItem{bold_text, L"粗体", L"\ue8dd"}, ChromeItem{italic_text, L"斜体", L"\ue8db"},
    ChromeItem{underline_text, L"下划线", L"\ue8dc"}, ChromeItem{strike_text, L"删除线", L"\ue8d5"},
    ChromeItem{choose_color, L"文字颜色", L"\ue8d3"}, ChromeItem{highlight_text, L"高亮", L"\ue7e6"},
    ChromeItem{inline_code, L"行内代码", L"\ue943"}, ChromeItem{0, L"", L"", 9},
    ChromeItem{bullet_list, L"无序列表", L"\ue8fd"}, ChromeItem{ordered_list, L"有序列表", L"\uea1c"},
    ChromeItem{task_list, L"任务列表", L"\ue73a"}, ChromeItem{choose_alignment, L"对齐方式", L"\ue8e4"},
    ChromeItem{outdent_list, L"减少列表缩进", L"\ue8e7"}, ChromeItem{indent_list, L"增加列表缩进", L"\ue8e8"}
};

inline constexpr std::array block_items{
    ChromeItem{body_text, L"正文", L"T"}, ChromeItem{heading_1, L"标题 1", L"H1"}, ChromeItem{heading_2, L"标题 2", L"H2"},
    ChromeItem{heading_3, L"标题 3", L"H3"}, ChromeItem{heading_4, L"标题 4", L"H4"}, ChromeItem{heading_5, L"标题 5", L"H5"},
    ChromeItem{heading_6, L"标题 6", L"H6"}, ChromeItem{bullet_list, L"无序列表", L"\ue8fd"},
    ChromeItem{ordered_list, L"有序列表", L"\uea1c"}, ChromeItem{task_list, L"任务列表", L"\ue73a"}
};

inline constexpr std::array insert_items{
    ChromeItem{insert_image, L"本地图片", L"\ueb9f"}, ChromeItem{choose_table, L"表格", L"\ued86"},
    ChromeItem{insert_note_link, L"笔记链接", L"\ue8a5"}, ChromeItem{insert_callout, L"高亮块", L"\ue946"},
    ChromeItem{insert_code, L"代码块", L"\ue943"}, ChromeItem{insert_quote, L"引用", L"\ue8a1"},
    ChromeItem{choose_date, L"日期", L"\ue787"}, ChromeItem{choose_emoji, L"表情符号", L"\ue899"},
    ChromeItem{insert_link, L"超链接", L"\ue71b"}, ChromeItem{insert_rule, L"分隔线", L"\ue9bc"}
};

}  // namespace zort
