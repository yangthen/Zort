#pragma once

#include "editor/projection.h"
#include "editor/commands.h"
#include "windows/canvas.h"
#include "windows/files.h"
#include "windows/workspace.h"
#ifdef ZORT_WINUI
#include "windows/winui_shell.h"
#endif

#include <commctrl.h>
#include <commdlg.h>

#include <chrono>
#include <unordered_map>

namespace zort {

class EditorWindow {
public:
    LRESULT dispatch(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    bool load(const std::filesystem::path& path);
    bool pre_translate(MSG& message);

private:
    using Clock = std::chrono::steady_clock;

    struct Layout {
        std::uint64_t stamp{};
        bool table_header{};
        Projection projection;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> text;
        std::vector<UINT32> clusters;
    };

    struct Area {
        float width;
        float bottom;
        float left;
        float right;
        float sidebar;
        UINT width_px;
        UINT height_px;
    };

    struct CaretPoint {
        float x;
        float y;
        float height;
    };

    struct Control {
        D2D1_RECT_F bounds;
        UINT command;
        const wchar_t* label;
        const wchar_t* icon;
    };

    bool initialize();
    bool using_winui_shell() const;
    float body_top() const;
    float first_row_y() const;
    void command(UINT id);
    bool key_down(WPARAM key);
    void character(wchar_t ch);
    void paint();
    void paint_document();
    void draw_row(std::size_t row, float y, const Area& area);
    void draw_selection(const Layout& row, std::size_t index, float x, float y, const Area& area);
    void draw_composition(Layout& row, float x, float y, ID2D1SolidColorBrush* brush);
    void draw_chrome(const Area&);
    void draw_sidebar(HDC, const Area&);
    void draw_block(const Layout&, const Area&, float y, float x);
    void draw_styled_text(const Layout&, float x, float y);
    std::vector<Control> toolbar(const Area&) const;
    D2D1_RECT_F panel_bounds(const Area&) const;
    std::vector<Control> panel_controls(const Area&) const;
    UINT sidebar_control(const Area&, float x, float y) const;
    bool chrome_click(float x, float y);
    bool chrome_hover(float x, float y);
    bool panel_key(WPARAM key);
    void close_panel();
    void control_command(UINT id, float x, float y);
    bool workspace_command(UINT id);
    void show_command_menu(UINT id, float x, float y);
    bool initialize_workspace();
    static LRESULT CALLBACK render_host_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT tree_notify(NMHDR* event);
    void resize_workspace();
    void set_workspace(std::filesystem::path root);
    void sync_workspace();
    void fill_tree(HTREEITEM parent, const std::filesystem::path& path);
    void find_next();
    void insert_hyperlink(std::wstring_view target, const std::string& fallback = "链接文字");
    void perform_edit(const std::optional<TextEdit>& edit);
    void toggle_task(std::size_t row);
    Area area() const;
    float text_x(const Area& area) const;
    float row_x(const Layout& row, const Area& area) const;
    float row_advance(std::size_t row) const;
    float visible_row_y(std::size_t row) const;
    float row_text_top(const Layout& row) const;
    Layout& layout(std::size_t row);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> make_layout(const Projection& projection,
                                                        std::wstring_view text) const;
    CaretPoint text_caret(IDWriteTextLayout* layout, std::size_t at, std::size_t length) const;
    Position point(float x, float y);
    Position point_in_row(std::size_t row, float x);
    void trim_cache(std::size_t visible_end);

    void move(Position point, bool extend);
    Position adjacent(Position point, bool forward);
    void vertical(int rows, bool extend);
    void ensure_visible();
    void update_scroll();
    void scroll_to(std::size_t first);
    void scroll_window(UINT command);
    std::size_t page_rows() const;
    void refresh();
    void update_title();

    void reset_view();
    void replace(Position begin, Position end, std::string_view text, std::optional<Selection> result = {});
    void insert(std::string_view text);
    void erase(bool forward);
    void undo(bool redo);
    void clipboard_copy(bool cut);
    void clipboard_paste();
    bool maybe_save();
    bool save(bool as);
    void toggle_source();
    void start_composition();
    void read_composition(LPARAM changes);
    void end_composition();
    void position_ime(float x, float y, float height) const;
    void trace(std::wstring_view event, Clock::time_point start) const;

    HWND window_{};
    HWND render_host_{};
    HWND tree_{};
    HWND find_window_{};
    HIMAGELIST tree_icons_{};
    HFONT tree_font_{};
    UINT find_message_{};
    FINDREPLACEW find_{};
    wchar_t search_[256]{};
    std::filesystem::path workspace_;
    Canvas canvas_;
    Document document_;
    Selection selection_{};
    std::filesystem::path path_;
    std::optional<FileStamp> file_stamp_;
    std::uint64_t saved_state_{};
    std::unordered_map<std::size_t, Layout> cache_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> normal_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> mono_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> note_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> chrome_font_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> icon_font_;
    std::wstring title_;
    std::wstring composition_;
    std::optional<Clock::time_point> opened_at_;
    std::optional<Clock::time_point> edited_at_;
    std::optional<float> vertical_x_;
    std::size_t composition_cursor_{};
    std::size_t top_{};
    float horizontal_{};
    float scale_{1.0f};
    int wheel_{};
    wchar_t high_surrogate_{};
    bool source_{};
    bool focused_{};
    bool caret_visible_{true};
    bool dragging_{};
    bool composing_{};
    bool tracing_{};
    bool trace_presents_{};
    bool retry_device_{};
    bool sidebar_open_{true};
    bool tree_sync_{};
    bool panel_open_{};
    bool suppress_popup_return_{};
    UINT sidebar_pressed_{};
    UINT hovered_{};
    std::size_t panel_focus_{};
#ifdef ZORT_WINUI
    std::unique_ptr<WinUiShell> winui_shell_;
#endif
};

}  // namespace zort
