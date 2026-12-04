#pragma once

#include <windows.h>

#include <array>

namespace zort {

enum Command : UINT {
    new_file = 100, open_file, save_file, save_as, exit_app,
    undo_edit, redo_edit, cut_text, copy_text, paste_text, all_text, toggle_view,
    open_folder, toggle_sidebar, refresh_folder,
    choose_paragraph, body_text, heading_1, heading_2, heading_3, heading_4, heading_5, heading_6,
    bold_text, italic_text, underline_text, strike_text, inline_code, choose_color,
    highlight_text,
    bullet_list, ordered_list, task_list, choose_alignment, align_left, align_center, align_right,
    outdent_list, indent_list, find_text, insert_panel, more_tools,
    insert_image, choose_table, table_two, table_three, table_four, insert_code, insert_quote,
    choose_date, date_only, date_time, choose_emoji, emoji_smile, emoji_check, emoji_idea, emoji_star,
    insert_link, insert_rule, insert_note_link, insert_callout,
    rename_workspace_item, delete_workspace_item, reveal_workspace_item, cleanup_images,
    theme_native, theme_white_jade, sync_git,
    first_text_color = 200
};

inline constexpr wchar_t paragraph_font_family[] = L"Segoe UI";
inline constexpr std::array paragraph_font_sizes{17.0f, 29.0f, 25.0f, 22.0f, 19.0f, 17.0f, 16.0f};
inline constexpr std::array<BYTE, 3> editor_paper_rgb{254, 254, 252};
enum class EditorTheme { native, white_jade };
inline constexpr float language_popup_height = 34.0f;
inline constexpr float language_popup_width = 148.0f;

inline constexpr float toolbar_height = 54.0f;
inline constexpr float sidebar_footer = 42.0f;
inline constexpr float sidebar_open_folder_top = 16.0f;
inline constexpr float sidebar_grip_width = 8.0f;
inline constexpr wchar_t find_message_name[] = L"commdlg_FindReplace";

}  // namespace zort
