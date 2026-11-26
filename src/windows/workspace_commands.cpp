#include "windows/editor_window.h"

#include <shobjidl.h>

#include <algorithm>
#include <cwchar>

namespace zort {
namespace {

using Microsoft::WRL::ComPtr;

std::filesystem::path pick_path(HWND owner, bool folder, const std::filesystem::path& current) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return {};
    FILEOPENDIALOGOPTIONS options{};
    if (FAILED(dialog->GetOptions(&options))) return {};
    options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST);
    if (FAILED(dialog->SetOptions(options))) return {};
    const COMDLG_FILTERSPEC images[]{{L"图片", L"*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp;*.svg"}};
    if (!folder) dialog->SetFileTypes(1, images);
    dialog->SetTitle(folder ? L"打开工作区文件夹" : L"插入本地图片");
    if (!current.empty()) {
        ComPtr<IShellItem> initial;
        if (SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_PPV_ARGS(&initial)))) dialog->SetFolder(initial.Get());
    }
    if (FAILED(dialog->Show(owner))) return {};
    ComPtr<IShellItem> item;
    PWSTR value{};
    if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &value))) return {};
    const std::filesystem::path path(value);
    CoTaskMemFree(value);
    return path;
}

constexpr WORD link_field = 501;

INT_PTR CALLBACK link_dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetFocus(GetDlgItem(window, link_field));
        SendDlgItemMessageW(window, link_field, EM_SETLIMITTEXT, 4095, 0);
        return FALSE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL) { EndDialog(window, IDCANCEL); return TRUE; }
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        wchar_t data[4096]{};
        if (GetDlgItemTextW(window, link_field, data, static_cast<int>(std::size(data)))) {
            *reinterpret_cast<std::wstring*>(GetWindowLongPtrW(window, DWLP_USER)) = data;
            EndDialog(window, IDOK);
        } else {
            SetFocus(GetDlgItem(window, link_field));
        }
        return TRUE;
    }
    return FALSE;
}

std::wstring ask_for_link(HWND owner) {
    std::vector<WORD> contents;
    const auto put = [&contents](DWORD number) {
        contents.push_back(LOWORD(number)); contents.push_back(HIWORD(number));
    };
    const auto title = [&contents](std::wstring_view text) {
        contents.insert(contents.end(), text.begin(), text.end());
        contents.push_back(0);
    };
    put(WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT);
    put(0);
    contents.insert(contents.end(), {4, 0, 0, 268, 67, 0, 0});
    title(L"插入超链接");
    contents.push_back(9);
    title(L"Segoe UI");
    const auto add = [&](DWORD style, WORD x, WORD y, WORD w, WORD h, WORD id, WORD type, std::wstring_view text) {
        if (contents.size() % 2) contents.push_back(0);
        put(WS_CHILD | WS_VISIBLE | style);
        put(0);
        contents.insert(contents.end(), {x, y, w, h, id, 0xffff, type});
        title(text);
        contents.push_back(0);
    };
    add(SS_LEFT, 10, 9, 248, 10, 0xffff, 0x0082, L"输入网址或 Markdown 文件路径");
    add(WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 10, 23, 248, 14, link_field, 0x0081, L"");
    add(WS_TABSTOP | BS_DEFPUSHBUTTON, 151, 46, 50, 14, IDOK, 0x0080, L"插入");
    add(WS_TABSTOP | BS_PUSHBUTTON, 208, 46, 50, 14, IDCANCEL, 0x0080, L"取消");
    std::wstring output;
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), reinterpret_cast<const DLGTEMPLATE*>(contents.data()),
                            owner, link_dialog, reinterpret_cast<LPARAM>(&output));
    return output;
}

std::string escaped_label(std::string_view text) {
    std::string result;
    for (const auto ch : text) {
        if (ch == '[' || ch == ']' || ch == '\\') result += '\\';
        if (ch != '\r' && ch != '\n') result += ch;
        else if (!result.empty() && result.back() != ' ') result += ' ';
    }
    return result;
}

std::string markdown_target(std::wstring_view path) {
    std::string target = "<";
    for (const char ch : to_utf8(path)) {
        if (ch == '<') target += "%3C";
        else if (ch == '>') target += "%3E";
        else if (ch == '(') target += "%28";
        else if (ch == ')') target += "%29";
        else if (ch == ' ') target += "%20";
        else if (ch != '\n' && ch != '\r') target += ch;
    }
    return target + '>';
}

void menu_item(HMENU menu, UINT command, const wchar_t* text) { AppendMenuW(menu, MF_STRING, command, text); }

void paragraph_menu(HMENU menu) {
    menu_item(menu, body_text, L"正文");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (UINT i = 0; i < 6; ++i) {
        auto text = L"标题 " + std::to_wstring(i + 1);
        menu_item(menu, heading_1 + i, text.c_str());
    }
}

}  // namespace

void EditorWindow::show_command_menu(UINT id, float x, float y) {
    close_panel();
    const auto menu = CreatePopupMenu();
    if (!menu) return;
    switch (id) {
    case choose_paragraph: paragraph_menu(menu); break;
    case choose_color:
        menu_item(menu, red_text, L"石榴红"); menu_item(menu, blue_text, L"靛蓝"); menu_item(menu, green_text, L"松绿"); break;
    case choose_alignment:
        menu_item(menu, align_left, L"左对齐"); menu_item(menu, align_center, L"居中"); menu_item(menu, align_right, L"右对齐"); break;
    case choose_table:
        menu_item(menu, table_two, L"2 列 × 2 行"); menu_item(menu, table_three, L"3 列 × 2 行");
        menu_item(menu, table_four, L"4 列 × 2 行"); break;
    case choose_date: menu_item(menu, date_only, L"今天"); menu_item(menu, date_time, L"日期和时间"); break;
    case choose_emoji:
        menu_item(menu, emoji_smile, L"🙂 微笑"); menu_item(menu, emoji_check, L"✅ 完成");
        menu_item(menu, emoji_idea, L"💡 灵感"); menu_item(menu, emoji_star, L"⭐ 星标"); break;
    case more_tools: {
        const auto paragraph = CreatePopupMenu();
        paragraph_menu(paragraph);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(paragraph), L"段落样式");
        menu_item(menu, bold_text, L"粗体"); menu_item(menu, italic_text, L"斜体"); menu_item(menu, underline_text, L"下划线");
        menu_item(menu, strike_text, L"删除线"); menu_item(menu, choose_color, L"文字颜色…");
        menu_item(menu, highlight_text, L"高亮"); menu_item(menu, inline_code, L"行内代码");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        menu_item(menu, bullet_list, L"无序列表"); menu_item(menu, ordered_list, L"有序列表"); menu_item(menu, task_list, L"任务列表");
        menu_item(menu, choose_alignment, L"对齐方式…"); menu_item(menu, outdent_list, L"减少列表缩进");
        menu_item(menu, indent_list, L"增加列表缩进");
        break;
    }
    default: break;
    }
    POINT point{static_cast<LONG>(x * scale_), static_cast<LONG>(y * scale_)};
    ClientToScreen(window_, &point);
    const auto selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                         point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (selected) control_command(static_cast<UINT>(selected), x, y);
}

void EditorWindow::perform_edit(const std::optional<TextEdit>& edit) {
    if (edit) replace(edit->begin, edit->end, edit->text, edit->selection);
}

void EditorWindow::toggle_task(std::size_t row) {
    const auto& line = document_.line(row);
    const auto alignment = scan_alignment(line.text);
    const auto body = std::string_view(line.text).substr(alignment.begin, alignment.end - alignment.begin);
    const auto prefix = scan_paragraph(body);
    if (prefix.kind != ParagraphKind::task) return;
    const auto open = body.find('[', prefix.indent + 1);
    if (open == body.npos) return;
    const auto pos = alignment.begin + open + 1;
    const Position caret{row, alignment.begin + prefix.content};
    replace({row, pos}, {row, pos + 1}, prefix.checked ? " " : "x", Selection{caret, caret});
}

bool EditorWindow::workspace_command(UINT id) {
    if (id >= heading_1 && id <= heading_6) {
        perform_edit(paragraph_edit(document_, selection_, ParagraphKind::text, id - heading_1 + 1));
        return true;
    }
    switch (id) {
    case open_folder: {
        auto path = pick_path(window_, true, workspace_);
        if (!path.empty()) {
            set_workspace(std::move(path));
            if (workspace_relative(workspace_, path_)) sync_workspace();
        }
        break;
    }
    case refresh_folder:
        if (!workspace_.empty()) {
            set_workspace(workspace_);
            if (workspace_relative(workspace_, path_)) sync_workspace();
        }
        break;
    case toggle_sidebar: sidebar_open_ = !sidebar_open_; resize_workspace(); ensure_visible(); refresh(); break;
    case insert_panel:
#ifdef ZORT_WINUI
        if (winui_shell_) { winui_shell_->toggle_insert(); break; }
#endif
        panel_open_ = !panel_open_;
        panel_focus_ = 0;
        refresh();
        break;
    case choose_paragraph: case choose_color: case choose_alignment: case more_tools:
    case choose_table: case choose_date: case choose_emoji:
        show_command_menu(id, area().width - (id == choose_paragraph ? 360 : 250), toolbar_height); break;
    case body_text: perform_edit(paragraph_edit(document_, selection_, ParagraphKind::text)); break;
    case bullet_list: perform_edit(paragraph_edit(document_, selection_, ParagraphKind::bullet)); break;
    case ordered_list: perform_edit(paragraph_edit(document_, selection_, ParagraphKind::ordered)); break;
    case task_list: perform_edit(paragraph_edit(document_, selection_, ParagraphKind::task)); break;
    case insert_quote: perform_edit(paragraph_edit(document_, selection_, ParagraphKind::quote)); break;
    case bold_text: perform_edit(style_edit(document_, selection_, bold)); break;
    case italic_text: perform_edit(style_edit(document_, selection_, italic)); break;
    case underline_text: perform_edit(style_edit(document_, selection_, underline)); break;
    case strike_text: perform_edit(style_edit(document_, selection_, strike)); break;
    case inline_code: perform_edit(style_edit(document_, selection_, monospace)); break;
    case highlight_text: perform_edit(style_edit(document_, selection_, highlight)); break;
    case red_text: perform_edit(style_edit(document_, selection_, text_red)); break;
    case blue_text: perform_edit(style_edit(document_, selection_, text_blue)); break;
    case green_text: perform_edit(style_edit(document_, selection_, text_green)); break;
    case align_left: perform_edit(alignment_edit(document_, selection_, TextAlignment::left)); break;
    case align_center: perform_edit(alignment_edit(document_, selection_, TextAlignment::center)); break;
    case align_right: perform_edit(alignment_edit(document_, selection_, TextAlignment::right)); break;
    case outdent_list: case indent_list: perform_edit(indent_edit(document_, selection_, id == indent_list)); break;
    case find_text:
#ifdef ZORT_WINUI
        if (winui_shell_) { winui_shell_->show_find(search_); break; }
#endif
        if (find_window_) { SetActiveWindow(find_window_); break; }
        find_ = {};
        find_.lStructSize = sizeof(find_);
        find_.hwndOwner = window_;
        find_.lpstrFindWhat = search_;
        find_.wFindWhatLen = static_cast<WORD>(std::size(search_));
        find_.Flags = FR_DOWN | FR_MATCHCASE | FR_HIDEUPDOWN | FR_HIDEWHOLEWORD | FR_HIDEMATCHCASE;
        find_window_ = FindTextW(&find_);
        break;
    case insert_image: {
        const auto target = pick_path(window_, false, workspace_);
        if (target.empty()) break;
        auto link = path_.empty() ? target : target.lexically_relative(path_.parent_path());
        if (link.empty()) link = target;
        const auto name = escaped_label(to_utf8(target.stem().wstring()));
        insert("![" + (name.empty() ? std::string("图片") : name) + "](" + markdown_target(link.generic_wstring()) + ')');
        break;
    }
    case insert_link:
#ifdef ZORT_WINUI
        if (winui_shell_) { winui_shell_->show_link(); break; }
#endif
        insert_hyperlink(ask_for_link(window_));
        break;
    case insert_note_link: {
        const auto note = choose_file(window_, false, workspace_.wstring());
        if (note.empty()) break;
        const auto relative = path_.empty() ? std::filesystem::path{} : note.lexically_relative(path_.parent_path());
        insert_hyperlink((relative.empty() ? note : relative).generic_wstring(), escaped_label(to_utf8(note.stem().wstring())));
        break;
    }
#ifdef ZORT_WINUI
    case winui_find_next:
        if (winui_shell_) {
            const auto query = winui_shell_->find_query();
            const auto size = std::min(query.size(), std::size(search_) - 1);
            std::copy_n(query.data(), size, search_);
            search_[size] = L'\0';
            find_next();
        }
        break;
    case winui_insert_link:
        if (winui_shell_) insert_hyperlink(winui_shell_->link_target());
        break;
#endif
    case insert_callout: {
        const std::string newline(document_.newline());
        const auto start = std::string("> [!NOTE]") + newline + "> ";
        const auto original = document_.text(selection_.begin(), selection_.end());
        std::string body = start;
        if (original.empty()) body += "填写提示内容";
        else {
            for (std::size_t i = 0; i < original.size(); ++i) {
                if (original[i] == '\r' || original[i] == '\n') {
                    if (original[i] == '\r' && i + 1 < original.size() && original[i + 1] == '\n') ++i;
                    body += newline + "> ";
                } else body += original[i];
            }
        }
        auto edit = block_edit(document_, selection_, body + newline, start.size());
        if (original.empty()) edit.selection->caret.byte += std::string_view("填写提示内容").size();
        perform_edit(edit);
        break;
    }
    case insert_code: {
        const auto selected = document_.text(selection_.begin(), selection_.end());
        std::size_t longest = 0, run = 0;
        for (const char ch : selected) { run = ch == '`' ? run + 1 : 0; longest = std::max(longest, run); }
        const auto fence = std::string(std::max<std::size_t>(3, longest + 1), '`');
        const std::string newline(document_.newline());
        perform_edit(block_edit(document_, selection_, fence + newline + selected + newline + fence + newline,
                                fence.size() + newline.size()));
        break;
    }
    case table_two: case table_three: case table_four: {
        const auto columns = id - table_two + 2;
        std::string header("|"), divider("|"), body("|");
        for (UINT i = 0; i < columns; ++i) {
            header += " 列 " + std::to_string(i + 1) + " |";
            divider += " --- |";
            body += "  |";
        }
        const std::string newline(document_.newline());
        perform_edit(block_edit(document_, selection_, header + newline + divider + newline + body + newline,
                                header.size() + divider.size() + newline.size() * 2 + 2));
        break;
    }
    case insert_rule: {
        const auto text = std::string("---") + std::string(document_.newline());
        perform_edit(block_edit(document_, selection_, text, text.size()));
        break;
    }
    case date_only: case date_time: {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t value[32]{};
        if (id == date_time) {
            swprintf_s(value, L"%04u-%02u-%02u %02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
        } else {
            swprintf_s(value, L"%04u-%02u-%02u", now.wYear, now.wMonth, now.wDay);
        }
        insert(to_utf8(value));
        break;
    }
    case emoji_smile: insert("🙂"); break;
    case emoji_check: insert("✅"); break;
    case emoji_idea: insert("💡"); break;
    case emoji_star: insert("⭐"); break;
    default: return false;
    }
    return true;
}

void EditorWindow::insert_hyperlink(std::wstring_view target, const std::string& fallback) {
    if (target.empty()) return;
    const auto begin = selection_.begin();
    const auto label = selection_.empty() ? fallback : escaped_label(document_.text(begin, selection_.end()));
    if (label.empty()) return;
    const Position start{begin.row, begin.byte + 1};
    replace(begin, selection_.end(), '[' + label + "](" + markdown_target(target) + ')',
            Selection{start, {start.row, start.byte + label.size()}});
}

void EditorWindow::find_next() {
    const auto needle = to_utf8(search_);
    if (needle.empty()) return;
    const auto initial = selection_.end();
    auto row = initial.row;
    for (std::size_t visited = 0; visited <= document_.size(); ++visited) {
        const auto& text = document_.line(row).text;
        auto at = text.find(needle, visited == 0 ? initial.byte : 0);
        for (; at != text.npos && (visited < document_.size() || at < initial.byte); at = text.find(needle, at + needle.size())) {
            const auto end = at + needle.size();
            const auto& view = layout(row).projection;
            if (view.display_offset(at) == view.display_offset(end)) continue;
            selection_.anchor = {row, at};
            move({row, end}, true);
            return;
        }
        row = row + 1 == document_.size() ? 0 : row + 1;
    }
    MessageBeep(MB_ICONASTERISK);
}

}  // namespace zort
