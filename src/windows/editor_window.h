#pragma once

#include "editor/code_highlighting.h"
#include "editor/commands.h"
#include "editor/projection.h"
#include "windows/canvas.h"
#include "windows/files.h"
#include "windows/git_title_badge.h"
#include "windows/git_workspace.h"
#include "windows/images.h"
#include "windows/workspace.h"
#ifdef ZORT_WINUI
#include "windows/winui_shell.h"
#endif

#include <commctrl.h>
#include <commdlg.h>

#include <array>
#include <chrono>
#include <unordered_map>
#include <utility>

namespace zort {

struct WindowSession;

class EditorWindow {
public:
    LRESULT dispatch(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    void open_initial_document(const WindowSession& session, const std::filesystem::path& requested_file);
    bool pre_translate(MSG& message);

private:
    enum class FileOpen { explicit_request, session_restore };

    static constexpr float code_padding = 12.0f;

    using Clock = std::chrono::steady_clock;

    struct InlinePicture {
        std::shared_ptr<ImageAsset> asset;
        Microsoft::WRL::ComPtr<IDWriteInlineObject> box;
        DWRITE_TEXT_RANGE range;
        float width;
        float height;
    };

    struct Layout {
        std::uint64_t stamp{};
        bool table_header{};
        Projection projection;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> text;
        std::vector<UINT32> clusters;
        std::vector<D2D1_RECT_F> inline_code_bounds;
        std::vector<InlinePicture> pictures;
        std::uint64_t image_revision{};
        float image_width{};
        float image_height{};
        float height{};
        bool images_requested{};
        std::uint64_t code_state{};
        std::uint64_t code_device{};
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

    struct LinkHit {
        std::size_t row;
        DelimiterPair pair;
        D2D1_POINT_2F anchor;
    };

#ifdef ZORT_WINUI
    struct LinkForm {
        Selection range;
        std::optional<LinkHit> link;
        std::uint64_t revision;
        std::optional<Clock::time_point> pointer_left;
        bool hovering;
    };
#endif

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
    float scrolled_row_y() const;
    void command(UINT id);
    bool key_down(WPARAM key);
    void character(wchar_t ch);
    void paint();
    void paint_document();
    void draw_row(std::size_t row, float y, float height, const Area& area, Position caret);
    void draw_code_background(std::size_t row, float y, float height, const Area& area, bool continues_above);
    void draw_pictures(IDWriteTextLayout* text, std::span<const InlinePicture> pictures, float x, float y);
    void draw_selection(const Layout& row, std::size_t index, float x, float y, const Area& area);
    void draw_composition(const Layout& row, float x, float y);
    void draw_chrome(const Area&);
    void draw_sidebar(HDC, const Area&);
    void draw_block(const Layout&, const Area&, float y, float x);
    void draw_styled_text(const Layout&, float x, float y);
    void draw_code_text(Layout&, std::size_t row, float x, float y);
    bool draw_language_popup(const Area& bounds, Position caret, std::size_t visible_end);
    bool language_popup_at(float x, float y) const;
    bool open_language_field();
    bool language_has_focus() const;
    void close_language_field(bool apply, bool focus_editor = false);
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
    void workspace_item_command(UINT command, std::filesystem::path target);
    void resize_workspace();
    void resize_sidebar(float width);
    void set_workspace(std::filesystem::path root);
    void sync_workspace(bool use_file_folder = true);
    void fill_tree(HTREEITEM parent, const std::filesystem::path& path);
    void find_next();
    std::optional<LinkHit> link_at(float x, float y, const Area& bounds);
    void open_hyperlink(const LinkHit& link);
    void insert_hyperlink(std::wstring_view target, std::string_view fallback);
    void close_link_form(bool restore_focus = false);
#ifdef ZORT_WINUI
    bool show_link_form(std::optional<LinkHit> link, bool focus);
    void accept_link_form();
    void hover_link(float x, float y);
    void check_link_hover();
#endif
    void perform_edit(const std::optional<TextEdit>& edit);
    void toggle_task(std::size_t row);
    Area area() const;
    float text_x(const Area& area) const;
    float row_x(const Layout& row, const Area& area) const;
    float row_advance(std::size_t row, bool request_images = false);
    float visible_row_y(std::size_t row);
    Position visual_position(Position position) const;
    float row_text_top(const Layout& row, std::size_t index) const;
    bool first_code_row(std::size_t index) const;
    Layout& layout(std::size_t row, bool request_images = false);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> make_layout(const Projection& projection,
                                                        std::wstring_view text) const;
    CaretPoint text_caret(IDWriteTextLayout* layout, std::size_t at, std::size_t length) const;
    Position point(float x, float y);
    std::pair<std::size_t, float> row_at(float y, const Area& bounds);
    Position point_in_row(std::size_t row, float x);
    void trim_cache(std::size_t visible_end);

    void move(Position point, bool extend);
    Position adjacent(Position point, bool forward);
    void vertical(int rows, bool extend);
    void ensure_visible();
    void update_scroll();
    void scroll_to(std::size_t first);
    void scroll_by_pixels(float distance);
    void animate_wheel_scroll(float distance);
    void tick_wheel_scroll(Clock::time_point now);
    void stop_wheel_scroll();
    void scroll_window(UINT command);
    std::size_t page_rows();
    std::size_t page_start(std::size_t last);
    void refresh();
    void update_title();
    void refresh_git_badge();
    void pull_workspace(bool startup = false);
    void set_theme(EditorTheme theme);

    void reset_view();
    void replace(Position begin, Position end, std::string_view text, std::optional<Selection> result = {});
    void insert(std::string_view text);
    void erase(bool forward);
    void undo(bool redo);
    void clipboard_copy(bool cut);
    void clipboard_paste();
    void insert_images(const ClipboardImages& images);
    void cleanup_workspace_images();
    bool prepare_image_links(const std::filesystem::path& destination, std::string& bytes,
                             std::vector<std::filesystem::path>& copies, Selection& selection) const;
    bool load(const std::filesystem::path& path, FileOpen mode = FileOpen::explicit_request);
    bool maybe_save(bool exiting = false);
    bool save(bool as);
    void process_git_results();
    void refresh_git_status(bool force = false);
    void close_window();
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
    HWND language_field_{};
    HFONT language_font_{};
    std::optional<std::size_t> language_row_;
    std::uint64_t language_stamp_{};
    std::uint64_t language_revision_{};
    std::size_t language_block_end_{};
    int language_font_height_{};
    D2D1_RECT_F language_popup_{};
    std::wstring language_label_;
    HIMAGELIST tree_icons_{};
    HFONT tree_font_{};
    UINT find_message_{};
    FINDREPLACEW find_{};
    wchar_t search_[256]{};
    std::filesystem::path workspace_;
    GitWorkspace git_;
    GitTitleBadge git_badge_;
    GitTitleState git_title_state_{};
    std::filesystem::path git_root_;
    std::optional<bool> git_clean_;
    std::filesystem::path pull_repository_;
    EditorTheme theme_{EditorTheme::native};
    std::wstring last_git_notice_;
    Clock::time_point last_git_notice_at_{};
    Canvas canvas_;
    Document document_;
    Selection selection_{};
    std::filesystem::path path_;
    std::optional<FileStamp> file_stamp_;
    std::uint64_t saved_state_{};
    std::unordered_map<std::size_t, Layout> cache_;
    ImageCache images_;
    CodeHighlighting highlighting_;
    std::array<Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>, static_cast<std::size_t>(CodeColor::count) - 1>
        code_brushes_;
    std::uint64_t code_device_{};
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
    std::size_t scroll_limit_{};
    float top_offset_{};
    struct WheelScroll {
        Clock::time_point started;
        float distance;
        float applied{};
    };
    std::optional<WheelScroll> wheel_scroll_;
    float horizontal_{};
    float scale_{1.0f};
    int horizontal_wheel_{};
    wchar_t high_surrogate_{};
    bool source_{};
    bool focused_{};
    bool caret_visible_{true};
    bool dragging_{};
    std::optional<Position> pressed_link_;
    POINT link_press_point_{};
    bool composing_{};
    bool tracing_{};
    bool trace_presents_{};
    bool retry_device_{};
    bool sidebar_open_{true};
    std::optional<float> sidebar_width_;
    std::optional<float> sidebar_drag_offset_;
    bool last_maximized_{};
    bool displaying_git_notice_{};
    bool ready_for_git_{};
    bool tree_sync_{};
    bool panel_open_{};
    bool suppress_popup_return_{};
    UINT sidebar_pressed_{};
    UINT hovered_{};
    std::size_t panel_focus_{};
#ifdef ZORT_WINUI
    std::unique_ptr<WinUiShell> winui_shell_;
    std::optional<LinkForm> link_form_;
#endif
};

}  // namespace zort
