#include "windows/editor_window.h"
#include "windows/resources/resource.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#ifdef ZORT_WINUI
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#endif

#include <algorithm>
#include <cwchar>

namespace zort {
namespace {

using Microsoft::WRL::ComPtr;

struct RenameItemFields {
    std::wstring name;
    int selection_end;
};

INT_PTR CALLBACK rename_item_dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        const auto& fields = *reinterpret_cast<const RenameItemFields*>(lparam);
        const auto input = GetDlgItem(window, IDC_WORKSPACE_ITEM_NAME);
        SendMessageW(input, EM_SETLIMITTEXT, 255, 0);
        SetWindowTextW(input, fields.name.c_str());
        SetFocus(input);
        SendMessageW(input, EM_SETSEL, 0, fields.selection_end);
        return FALSE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(wparam) == IDCANCEL) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(wparam) != IDOK) return FALSE;

    wchar_t text[256]{};
    GetDlgItemTextW(window, IDC_WORKSPACE_ITEM_NAME, text, static_cast<int>(std::size(text)));
    const std::wstring_view name(text);
    if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L"\\/:*?\"<>|") != name.npos ||
        std::ranges::any_of(name, [](wchar_t ch) { return ch < 32; })) {
        MessageBoxW(window, L"请输入有效的 Windows 文件或文件夹名称。", L"重命名", MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(window, IDC_WORKSPACE_ITEM_NAME));
        return TRUE;
    }

    auto* fields = reinterpret_cast<RenameItemFields*>(GetWindowLongPtrW(window, DWLP_USER));
    fields->name = name;
    EndDialog(window, IDOK);
    return TRUE;
}

HRESULT recycle_workspace_item(HWND owner, const std::filesystem::path& target) {
    ComPtr<IShellItem> item;
    auto result = SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (FAILED(result)) return result;

    ComPtr<IFileOperation> operation;
    result = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&operation));
    if (FAILED(result)) return result;
    result = operation->SetOwnerWindow(owner);
    if (SUCCEEDED(result)) result = operation->SetOperationFlags(FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD |
        FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_NOERRORUI | FOFX_EARLYFAILURE);
    if (SUCCEEDED(result)) result = operation->DeleteItem(item.Get(), nullptr);
    if (SUCCEEDED(result)) result = operation->PerformOperations();
    if (FAILED(result)) return result;

    BOOL aborted{};
    result = operation->GetAnyOperationsAborted(&aborted);
    if (FAILED(result)) return result;
    if (aborted) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) return E_FAIL;
    const auto error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(error);
}

HRESULT reveal_in_explorer(HWND owner, std::filesystem::path target) {
    target.make_preferred();
    if (target.has_filename()) {
        PIDLIST_ABSOLUTE item{};
        if (SUCCEEDED(SHParseDisplayName(target.c_str(), nullptr, &item, 0, nullptr))) {
            const auto result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
            CoTaskMemFree(item);
            if (SUCCEEDED(result)) return result;
        }
    }

    const auto directory = target.has_filename() ? target.parent_path() : target;
    SHELLEXECUTEINFOW open{sizeof(open)};
    open.fMask = SEE_MASK_FLAG_NO_UI;
    open.hwnd = owner;
    open.lpVerb = L"open";
    open.lpFile = directory.c_str();
    open.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&open)) return S_OK;
    const auto error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

void show_explorer_error(HWND owner, const std::filesystem::path& target, HRESULT result) {
    wchar_t code[11]{};
    swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(result));
    auto message = L"无法在文件资源管理器中打开此位置。\n\n" + target.native() +
        L"\n\nWindows 错误代码 " + code;
    if (result == E_ACCESSDENIED) {
        message += L"（拒绝访问）。如果 Zort 在受限环境中运行，请从文件资源管理器重新启动 Zort。";
    }
    MessageBoxW(owner, message.c_str(), L"Zort", MB_OK | MB_ICONWARNING);
}

#ifdef ZORT_WINUI
winrt::fire_and_forget reveal_with_launcher(HWND owner, std::filesystem::path target, bool is_folder) {
    using namespace winrt::Windows::Storage;
    using namespace winrt::Windows::System;
    try {
        target.make_preferred();
        const auto directory = target.has_filename() ? target.parent_path() : target;
        const FolderLauncherOptions options;
        winrt::check_hresult(options.as<IInitializeWithWindow>()->Initialize(owner));
        if (target.has_filename()) {
            IStorageItem item{nullptr};
            if (is_folder) item = co_await StorageFolder::GetFolderFromPathAsync(target.native());
            else item = co_await StorageFile::GetFileFromPathAsync(target.native());
            options.ItemsToSelect().Append(item);
        }
        if (co_await Launcher::LaunchFolderPathAsync(directory.native(), options)) co_return;
    } catch (const winrt::hresult_error&) {
        // The shell already reported access denied. Show that result if the launcher also refuses.
    }
    if (IsWindow(owner)) show_explorer_error(owner, target, E_ACCESSDENIED);
}
#endif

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
constexpr WORD link_text_field = 502;

struct LinkFields {
    std::wstring text;
    std::wstring address;
};

INT_PTR CALLBACK link_dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        const auto& fields = *reinterpret_cast<const LinkFields*>(lparam);
        SetDlgItemTextW(window, link_text_field, fields.text.c_str());
        SetDlgItemTextW(window, link_field, fields.address.c_str());
        SetFocus(GetDlgItem(window, fields.text.empty() ? link_text_field : link_field));
        return FALSE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL) { EndDialog(window, IDCANCEL); return TRUE; }
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        const auto read = [&](WORD id) {
            const auto item = GetDlgItem(window, id);
            std::wstring value(static_cast<std::size_t>(GetWindowTextLengthW(item)) + 1, L'\0');
            value.resize(static_cast<std::size_t>(GetWindowTextW(item, value.data(), static_cast<int>(value.size()))));
            return value;
        };
        auto text = read(link_text_field);
        auto address = read(link_field);
        if (text.find_first_not_of(L" \t") != text.npos && address.find_first_not_of(L" \t") != address.npos) {
            *reinterpret_cast<LinkFields*>(GetWindowLongPtrW(window, DWLP_USER)) = {std::move(text), std::move(address)};
            EndDialog(window, IDOK);
        } else {
            SetFocus(GetDlgItem(window, text.find_first_not_of(L" \t") == text.npos ? link_text_field : link_field));
        }
        return TRUE;
    }
    return FALSE;
}

LinkFields ask_for_link(HWND owner, std::wstring text) {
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
    contents.insert(contents.end(), {6, 0, 0, 268, 77, 0, 0});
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
    add(SS_LEFT, 10, 12, 27, 10, 0xffff, 0x0082, L"文本");
    add(WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 39, 9, 219, 15, link_text_field, 0x0081, L"");
    add(SS_LEFT, 10, 34, 27, 10, 0xffff, 0x0082, L"链接");
    add(WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 39, 31, 219, 15, link_field, 0x0081, L"");
    add(WS_TABSTOP | BS_DEFPUSHBUTTON, 151, 55, 50, 14, IDOK, 0x0080, L"确认");
    add(WS_TABSTOP | BS_PUSHBUTTON, 208, 55, 50, 14, IDCANCEL, 0x0080, L"取消");
    LinkFields output{std::move(text), {}};
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), reinterpret_cast<const DLGTEMPLATE*>(contents.data()),
                                owner, link_dialog, reinterpret_cast<LPARAM>(&output)) != IDOK) return {};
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

std::string markdown_target(std::wstring_view path, bool encode_percent = false) {
    std::string target = "<";
    for (const char ch : to_utf8(path)) {
        if (ch == '%' && encode_percent) target += "%25";
        else if (ch == '<') target += "%3C";
        else if (ch == '>') target += "%3E";
        else if (ch == '(') target += "%28";
        else if (ch == ')') target += "%29";
        else if (ch == ' ') target += "%20";
        else if (ch != '\n' && ch != '\r') target += ch;
    }
    return target + '>';
}

std::string_view link_source(const SourceLine& line, const DelimiterPair& pair) {
    return std::string_view(line.text).substr(pair.end + 2, pair.close - pair.end - 3);
}

std::string unescape_link(std::string_view address) {
    std::string result;
    result.reserve(address.size());
    for (std::size_t at = 0; at < address.size(); ++at) {
        if (address[at] == '\\' && at + 1 < address.size() && ascii_punctuation(address[at + 1])) ++at;
        result += address[at];
    }
    return result;
}

std::wstring_view trim_field(std::wstring_view field) {
    const auto start = field.find_first_not_of(L" \t\r\n");
    if (start == field.npos) return {};
    return field.substr(start, field.find_last_not_of(L" \t\r\n") - start + 1);
}

std::string plain_link_label(std::wstring_view label) {
    std::string escaped;
    for (const auto ch : to_utf8(label)) {
        if (std::string_view{"[]\\*_`~<"}.find(ch) != std::string_view::npos) escaped += '\\';
        escaped += ch == '\r' || ch == '\n' ? ' ' : ch;
    }
    return escaped;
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
        for (std::size_t i = 0; i < text_colors.size(); ++i) {
            menu_item(menu, first_text_color + static_cast<UINT>(i), text_colors[i].label);
        }
        break;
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

void EditorWindow::workspace_item_command(UINT id, std::filesystem::path target) {
    if (target.empty() || workspace_.empty() || closing_git_) return;
    close_language_field(true);
    close_link_form(true);

    target = target.lexically_normal();
    if (!target.has_filename() && target.has_relative_path()) target = target.parent_path();
    auto root = workspace_.lexically_normal();
    if (!root.has_filename() && root.has_relative_path()) root = root.parent_path();
    const bool workspace_root = workspace_name_equal(root.native(), target.native());
    if (!workspace_root && !workspace_relative(root, target)) return;

    const auto attributes = GetFileAttributesW(target.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(window_, L"该项目已移动或不存在。", L"Zort", MB_OK | MB_ICONWARNING);
        set_workspace(workspace_);
        sync_workspace(false);
        return;
    }

    if (id == reveal_workspace_item) {
        const auto result = reveal_in_explorer(window_, target);
#ifdef ZORT_WINUI
        if (result == E_ACCESSDENIED) {
            reveal_with_launcher(window_, target, (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
            return;
        }
#endif
        if (FAILED(result)) show_explorer_error(window_, target, result);
        return;
    }
    if (id != rename_workspace_item && id != delete_workspace_item) return;
    if (!target.has_relative_path()) {
        MessageBoxW(window_, L"磁盘根目录无法重命名或移入回收站。", L"Zort", MB_OK | MB_ICONWARNING);
        return;
    }
    const auto relative_in_folder = workspace_relative(target, path_);
    const bool same_file = !path_.empty() && workspace_name_equal(target.native(), path_.native());
    const bool affects_document = same_file || relative_in_folder.has_value();
    if (id == rename_workspace_item) {
        auto filename = target.filename().wstring();
        const auto selection_end = (attributes & FILE_ATTRIBUTE_DIRECTORY) ? filename.size() : target.stem().native().size();
        RenameItemFields fields{filename, static_cast<int>(selection_end)};
        if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_RENAME_WORKSPACE_ITEM),
                            window_, rename_item_dialog, reinterpret_cast<LPARAM>(&fields)) != IDOK ||
            fields.name == filename) return;

        const auto renamed = target.parent_path() / fields.name;
        if (!MoveFileExW(target.c_str(), renamed.c_str(), 0)) {
            const auto error = GetLastError();
            const auto text = error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS
                ? L"同一文件夹中已有这个名称。" : L"无法重命名。请检查名称、权限，或该项目是否被其他程序占用。";
            MessageBoxW(window_, text, L"重命名", MB_OK | MB_ICONWARNING);
            return;
        }
        if (affects_document) {
            path_ = same_file ? renamed : renamed / *relative_in_folder;
            cache_.clear();
            update_title();
            update_scroll();
            refresh();
        }
        set_workspace(workspace_root ? renamed : workspace_);
    } else {
        auto prompt = L"将「" + target.filename().wstring() + L"」移入回收站？";
        if (affects_document && document_.state() != saved_state_) {
            prompt += L"\n\n当前文档的未保存修改也将丢失。";
        }
        if (MessageBoxW(window_, prompt.c_str(), L"删除", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES) return;

        const auto recycled = recycle_workspace_item(window_, target);
        if (recycled == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
        if (FAILED(recycled)) {
            MessageBoxW(window_, L"无法将此项目移入回收站。请检查权限，或该项目是否被其他程序占用。",
                        L"删除", MB_OK | MB_ICONWARNING);
            return;
        }
        if (affects_document) {
            document_.reset({});
            path_.clear();
            file_stamp_.reset();
            saved_state_ = document_.state();
            opened_at_.reset();
            edited_at_.reset();
            reset_view();
        }
        set_workspace(workspace_root ? std::filesystem::path{} : workspace_);
    }
    sync_workspace(false);
    refresh_git_status(true);
    if (GetActiveWindow() == window_) SetFocus(window_);
}

bool EditorWindow::workspace_command(UINT id) {
    if (id >= first_text_color && id - first_text_color < text_colors.size()) {
        perform_edit(style_edit(document_, selection_, text_colors[id - first_text_color].style));
        return true;
    }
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
            refresh_git_status(true);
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
    case choose_color:
#ifdef ZORT_WINUI
        if (winui_shell_) { winui_shell_->show_text_colors(); break; }
#endif
        show_command_menu(id, area().width - 250, toolbar_height);
        break;
    case choose_paragraph: case choose_alignment: case more_tools:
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
        insert("![" + (name.empty() ? std::string("图片") : name) + "](" + markdown_target(link.generic_wstring(), true) + ')');
        break;
    }
    case insert_link: {
#ifdef ZORT_WINUI
        if (winui_shell_) {
            close_language_field(true);
            if (show_link_form({}, true)) break;
        }
#endif
        const auto fields = ask_for_link(window_, to_utf16(document_.text(selection_.begin(), selection_.end())));
        const auto address = trim_field(fields.address);
        if (address.empty()) break;
        const auto begin = selection_.begin();
        const auto label = plain_link_label(trim_field(fields.text));
        const Position start{begin.row, begin.byte + 1};
        replace(begin, selection_.end(), '[' + label + "](" + markdown_target(address) + ')',
                Selection{start, {start.row, start.byte + label.size()}});
        break;
    }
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

void EditorWindow::insert_hyperlink(std::wstring_view target, std::string_view fallback) {
    if (target.empty()) return;
    const auto begin = selection_.begin();
    const auto label = selection_.empty() ? std::string(fallback) : escaped_label(document_.text(begin, selection_.end()));
    if (label.empty()) return;
    const Position start{begin.row, begin.byte + 1};
    replace(begin, selection_.end(), '[' + label + "](" + markdown_target(target) + ')',
            Selection{start, {start.row, start.byte + label.size()}});
}

#ifdef ZORT_WINUI
bool EditorWindow::show_link_form(std::optional<LinkHit> link, bool focus) {
    const auto bounds = area();
    auto range = selection_;
    std::wstring text, address;
    D2D1_POINT_2F anchor{bounds.left, body_top() + 8};
    if (!link) {
        close_link_form(true);
        const auto caret = visual_position(range.caret);
        const auto& row = layout(caret.row);
        if (caret.row >= top_ && caret.row <= row_at(bounds.bottom - 1, bounds).first) {
            const auto y = visible_row_y(caret.row);
            const auto pos = text_caret(row.text.Get(), row.projection.display_offset(caret.byte), row.projection.text.size());
            anchor = {row_x(row, bounds) + pos.x, y + row.height};
        }
        const auto begin = range.begin(), end = range.end();
        if (begin.row == caret.row && end.row == caret.row) {
            const auto& pairs = row.projection.pairs;
            const auto existing = std::ranges::find_if(pairs, [&](const DelimiterPair& pair) {
                return pair.style == hyperlink && begin.byte >= pair.begin && end.byte <= pair.end;
            });
            if (existing != pairs.end()) link = LinkHit{caret.row, *existing, anchor};
        }
    }
    if (link) {
        const auto& [index, pair, at] = *link;
        const auto& view = layout(index).projection;
        const auto first = view.display_offset(pair.begin);
        text = view.text.substr(first, view.display_offset(pair.end) - first);
        address = to_utf16(unescape_link(scan_link_destination(link_source(document_.line(index), pair)).address));
        range = {{index, pair.open}, {index, pair.close}};
        anchor = at;
    } else if (!range.empty()) {
        const auto begin = range.begin(), end = range.end();
        for (auto index = begin.row; index <= end.row; ++index) {
            const auto view = project(document_.line(index), source_);
            const auto left = index == begin.row ? view.display_offset(begin.byte) : 0;
            const auto right = index == end.row ? view.display_offset(end.byte) : view.text.size();
            if (!text.empty()) text += L' ';
            text.append(view.text, left, right - left);
        }
    }
    const auto px = [this](float value) { return static_cast<LONG>(value * scale_ + 0.5f); };
    const RECT editor{px(bounds.sidebar + 8), px(body_top() + 2), px(bounds.width - 8), px(bounds.bottom - 4)};
    if (!winui_shell_->show_link({px(anchor.x), px(anchor.y)}, editor, text, address, focus)) return false;
    link_form_ = LinkForm{range, link, document_.state(), {}, !focus};
    return true;
}

void EditorWindow::accept_link_form() {
    if (!link_form_) return;
    const auto form = *link_form_;
    const auto text = winui_shell_->link_text(), address = winui_shell_->link_target();
    close_link_form(true);
    const auto label = trim_field(text), target = trim_field(address);
    if (form.revision != document_.state() || label.empty() || target.empty()) return;

    auto raw_label = plain_link_label(label);
    auto raw_target = markdown_target(target);
    const auto begin = form.range.begin(), end = form.range.end();
    if (form.link) {
        const auto index = form.link->row;
        const auto& pair = form.link->pair;
        const auto& line = document_.line(index);
        const auto& view = layout(index).projection;
        const auto left = view.display_offset(pair.begin);
        const auto displayed = std::wstring_view(view.text).substr(left, view.display_offset(pair.end) - left);
        if (text == displayed) raw_label = line.text.substr(pair.begin, pair.end - pair.begin);
        const auto original = link_source(line, pair);
        const auto destination = scan_link_destination(original);
        if (address == to_utf16(unescape_link(destination.address))) raw_target = original;
        else raw_target += destination.suffix;
    }
    const auto replacement = '[' + raw_label + "](" + raw_target + ')';
    if (form.link && replacement == document_.text(begin, end)) return;
    const Position start{begin.row, begin.byte + 1};
    const Position finish{start.row, start.byte + raw_label.size()};
    replace(begin, end, replacement, Selection{form.link ? finish : start, finish});
}
#endif

void EditorWindow::open_hyperlink(const LinkHit& link) {
    const auto destination = scan_link_destination(link_source(document_.line(link.row), link.pair));
    if (destination.address.empty()) return;
    auto address = to_utf16(unescape_link(destination.address));
    const auto starts = [&](std::wstring_view prefix) {
        return address.size() > prefix.size() &&
            CompareStringOrdinal(address.data(), static_cast<int>(prefix.size()), prefix.data(),
                                 static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
    };
    if (starts(L"www.")) address.insert(0, L"https://");
    if (starts(L"https://") || starts(L"http://")) {
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", address.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
            MessageBoxW(window_, L"无法在默认浏览器中打开此链接。", L"Zort", MB_OK | MB_ICONWARNING);
        }
        return;
    }
    const auto base = path_.empty() ? workspace_ : path_.parent_path();
    const auto note = local_image_path(link_source(document_.line(link.row), link.pair), base);
    const auto extension = note.extension().native();
    if (workspace_name_equal(extension, L".md") || workspace_name_equal(extension, L".markdown")) {
        if (maybe_save()) load(note);
    }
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
