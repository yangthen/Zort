#include "windows/winui_shell.h"
#include "windows/files.h"
#include "windows/workspace_items.h"
#include "editor/projection.h"

#include <unknwn.h>
#undef GetCurrentTime

#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Content.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Microsoft.UI.Xaml.XamlTypeInfo.h>
#include <winrt/Microsoft.UI.Dispatching.Interop.h>
#include <winrt/Microsoft.UI.Interop.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.System.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace zort {
namespace {

using namespace winrt;
using namespace winrt::Microsoft::UI;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Controls::Primitives;
using winrt::Microsoft::UI::Input::InputCursor;
using winrt::Microsoft::UI::Input::InputSystemCursor;
using winrt::Microsoft::UI::Input::InputSystemCursorShape;

std::span<const ChromeItem> menu_choices(UINT id) {
    static constexpr ChromeItem alignment[]{
        {align_left, L"左对齐", L"\ue8e4"}, {align_center, L"居中", L"\ue8e3"}, {align_right, L"右对齐", L"\ue8e2"}};
    static constexpr ChromeItem tables[]{
        {table_two, L"2 列 × 2 行", L""}, {table_three, L"3 列 × 2 行", L""}, {table_four, L"4 列 × 2 行", L""}};
    static constexpr ChromeItem dates[]{
        {date_only, L"今天", L""}, {date_time, L"日期和时间", L""}};
    static constexpr ChromeItem emoji[]{
        {emoji_smile, L"🙂 微笑", L""}, {emoji_check, L"✅ 完成", L""},
        {emoji_idea, L"💡 灵感", L""}, {emoji_star, L"⭐ 星标", L""}};
    switch (id) {
    case choose_paragraph: return std::span{block_items}.first(7);
    case choose_alignment: return alignment;
    case choose_table: return tables;
    case choose_date: return dates;
    case choose_emoji: return emoji;
    default: return {};
    }
}

FontIcon icon(const wchar_t* glyph, double size = 16) {
    FontIcon element;
    element.FontFamily(Media::FontFamily{L"Segoe MDL2 Assets"});
    element.Glyph(glyph);
    element.FontSize(size);
    return element;
}

FontIcon sidebar_icon(const wchar_t* glyph) {
    FontIcon element;
    element.Glyph(glyph);
    element.FontSize(16);
    return element;
}

IconElement command_icon(const ChromeItem& item) {
    std::wstring_view path;
    switch (item.command) {
    case strike_text: return icon(L"\uede0");
    case ordered_list:
        path = L"M0,2 L3,0 V6 H2 V2 L0,3 Z M6,1 H16 V2.3 H6 Z M6,5 H16 V6.3 H6 Z "
               L"M0,9 H4 V12 L1.5,14 H4 V15.3 H0 V13.5 L2.7,11.3 V10.3 H0 Z M6,11 H16 V12.3 H6 Z M6,15 H16 V16 H6 Z";
        break;
    case outdent_list:
        path = L"M0,1 H16 V2.3 H0 Z M0,14 H16 V15.3 H0 Z M9,5 H16 V6.3 H9 Z M9,10 H16 V11.3 H9 Z "
               L"M1,8 L5,4 V7.3 H7 V8.7 H5 V12 Z";
        break;
    case indent_list:
        path = L"M0,1 H16 V2.3 H0 Z M0,14 H16 V15.3 H0 Z M9,5 H16 V6.3 H9 Z M9,10 H16 V11.3 H9 Z "
               L"M7,8 L3,4 V7.3 H1 V8.7 H3 V12 Z";
        break;
    case choose_table:
        path = L"F0 M0,1 H16 V15 H0 Z M1.3,2.3 H14.7 V13.7 H1.3 Z M1,5 H15 V6.3 H1 Z M1,9.5 H15 V10.8 H1 Z M7.4,2 H8.7 V14 H7.4 Z";
        break;
    case insert_quote:
        path = L"M0,7 L4,2 H6 L4,7 H6 V13 H0 Z M9,7 L13,2 H15 L13,7 H15 V13 H9 Z";
        break;
    case insert_rule:
        path = L"M1,7 H15 V8.4 H1 Z";
        break;
    default: return icon(item.glyph);
    }
    std::wstring markup = L"<PathIcon xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'"
                          L" Width='16' Height='16' Data='";
    markup.append(path).append(L"'/>");
    return Markup::XamlReader::Load(markup).as<PathIcon>();
}

TextBlock label(const wchar_t* text, double size = 14) {
    TextBlock element;
    element.Text(text);
    element.FontSize(size);
    element.VerticalAlignment(VerticalAlignment::Center);
    return element;
}

StackPanel row(double spacing) {
    StackPanel panel;
    panel.Orientation(Orientation::Horizontal);
    panel.Spacing(spacing);
    return panel;
}

void set_pointer_feedback(const FrameworkElement& element, const wchar_t* over, const wchar_t* down) {
    const auto resources = element.Resources();
    resources.Insert(box_value(over), Media::SolidColorBrush{ColorHelper::FromArgb(255, 224, 215, 247)});
    resources.Insert(box_value(down), Media::SolidColorBrush{ColorHelper::FromArgb(255, 208, 194, 241)});
}

void set_button_feedback(const Button& button) {
    set_pointer_feedback(button, L"ButtonBackgroundPointerOver", L"ButtonBackgroundPressed");
    button.Loaded([](const winrt::Windows::Foundation::IInspectable& sender, const RoutedEventArgs&) {
        const auto control = sender.as<Button>();
        if (Media::VisualTreeHelper::GetChildrenCount(control) == 0) return;
        if (const auto presenter = Media::VisualTreeHelper::GetChild(control, 0).try_as<ContentPresenter>()) {
            // Switch directly between the native button states instead of blending their backgrounds.
            presenter.BackgroundTransition(nullptr);
        }
    });
}

Button tool_button(const ChromeItem& item) {
    Button button;
    set_button_feedback(button);
    button.Width(item.width);
    button.Height(34);
    button.Padding({0, 0, 0, 0});
    button.Background(Media::SolidColorBrush{ColorHelper::FromArgb(0, 0, 0, 0)});
    button.BorderThickness({0, 0, 0, 0});
    button.CornerRadius({6, 6, 6, 6});
    if (*item.glyph) button.Content(command_icon(item));
    Automation::AutomationProperties::SetName(button, item.label);
    ToolTipService::SetToolTip(button, box_value(item.label));
    return button;
}

Visibility visible(bool value) { return value ? Visibility::Visible : Visibility::Collapsed; }

winrt::Windows::UI::Color rgb(unsigned value, BYTE alpha = 255) {
    return ColorHelper::FromArgb(alpha, static_cast<BYTE>(value >> 16),
                                 static_cast<BYTE>(value >> 8), static_cast<BYTE>(value));
}

struct ShellApplication : ApplicationT<ShellApplication, Xaml::Markup::IXamlMetadataProvider> {
    ShellApplication() : manager(Hosting::WindowsXamlManager::InitializeForCurrentThread()) {}

    void initialize_controls() {
        // TreeView and other WinUI controls resolve their templates through this provider.
        provider = Xaml::XamlTypeInfo::XamlControlsXamlMetaDataProvider{};
        Resources().MergedDictionaries().Append(XamlControlsResources{});
    }

    Xaml::Markup::IXamlType GetXamlType(const winrt::Windows::UI::Xaml::Interop::TypeName& type) const {
        return provider ? provider.GetXamlType(type) : nullptr;
    }

    Xaml::Markup::IXamlType GetXamlType(const hstring& name) const {
        return provider ? provider.GetXamlType(name) : nullptr;
    }

    com_array<Xaml::Markup::XmlnsDefinition> GetXmlnsDefinitions() const {
        return provider ? provider.GetXmlnsDefinitions() : com_array<Xaml::Markup::XmlnsDefinition>{};
    }

    Hosting::WindowsXamlManager manager;
    Xaml::XamlTypeInfo::XamlControlsXamlMetaDataProvider provider{nullptr};
};

struct Island {
    Hosting::DesktopWindowXamlSource source{nullptr};
    HWND window{};
    RECT bounds{};

    void initialize(WindowId owner) {
        source = Hosting::DesktopWindowXamlSource{};
        source.Initialize(owner);
        window = GetWindowFromWindowId(source.SiteBridge().WindowId());
    }

    void resize(const RECT& next) {
        if (EqualRect(&bounds, &next)) return;
        const auto site = source.SiteBridge();
        if (next.right <= next.left || next.bottom <= next.top) site.Hide();
        else {
            site.MoveAndResize({next.left, next.top, next.right - next.left, next.bottom - next.top});
            site.Show();
        }
        bounds = next;
    }

    bool owns(HWND target) const { return window && (window == target || IsChild(window, target)); }

    void close() {
        window = nullptr;
        if (source) {
            source.Close();
            source = nullptr;
        }
    }
};

void append_row(const Grid& grid, GridLength height) {
    RowDefinition row;
    row.Height(height);
    grid.RowDefinitions().Append(row);
}

FrameworkElement node_content(const TreeViewNode& node) {
    return node.Content().as<FrameworkElement>();
}

std::filesystem::path node_path(const TreeViewNode& node) {
    return std::wstring{unbox_value<hstring>(node_content(node).Tag()).c_str()};
}

void set_pointer_cursor(const UIElement& element, const InputCursor& cursor) {
    if (const auto target = element.try_as<IUIElementProtected>()) target.ProtectedCursor(cursor);
}

void prepare_tree_row(const FrameworkElement& content, const InputCursor& cursor) {
    for (auto parent = Media::VisualTreeHelper::GetParent(content); parent;
         parent = Media::VisualTreeHelper::GetParent(parent)) {
        const auto item = parent.try_as<TreeViewItem>();
        if (!item) continue;
        set_pointer_cursor(item, cursor);
        if (Media::VisualTreeHelper::GetChildrenCount(item) != 0) {
            const auto root = Media::VisualTreeHelper::GetChild(item, 0).try_as<FrameworkElement>();
            if (root) {
                if (const auto chevron = root.FindName(L"ExpandCollapseChevron").try_as<Grid>()) {
                    chevron.Padding({7, 0, 5, 0});
                }
            }
        }
        break;
    }
}

TreeViewNode make_node(const std::filesystem::path& path, bool directory, const InputCursor& cursor,
                       const Media::SolidColorBrush& icon_color) {
    auto name = path.filename().wstring();
    if (name.empty()) name = path.wstring();
    const auto content = row(5);
    content.Loaded([cursor](const auto& sender, const RoutedEventArgs&) {
        prepare_tree_row(sender.template as<FrameworkElement>(), cursor);
    });
    content.Tag(box_value(hstring{path.native()}));
    Automation::AutomationProperties::SetName(content, name);
    auto glyph = sidebar_icon(directory ? L"\uf12b" : L"\ue7c3");
    glyph.Foreground(icon_color);
    content.Children().Append(glyph);
    auto title = label(name.c_str(), 14);
    title.TextTrimming(TextTrimming::CharacterEllipsis);
    content.Children().Append(title);

    TreeViewNode node;
    node.Content(content);
    node.HasUnrealizedChildren(directory);
    return node;
}

}  // namespace

struct WinUiShell::State {
    explicit State(HWND window) : owner(window) {}

    ~State() {
        close();
        if (dispatcher) dispatcher.ShutdownQueue();
    }

    void close() {
        if (language_popup) language_popup.IsOpen(false);
        link_form.close();
        toolbar.close();
        menu_bar.close();
        sidebar.close();
        scrollbar.close();
        if (application && application->manager) {
            application->manager.Close();
            application->manager = nullptr;
        }
    }

    void post(UINT id = 0) const {
        if (toolbar.window) PostMessageW(owner, winui_command_message, id, 0);
    }

    MenuFlyoutItem action(const ChromeItem& item, bool from_insert) {
        MenuFlyoutItem entry;
        set_pointer_feedback(entry, L"MenuFlyoutItemBackgroundPointerOver", L"MenuFlyoutItemBackgroundPressed");
        entry.Text(item.label);
        if (item.command >= body_text && item.command <= heading_6) {
            const auto level = item.command - body_text;
            entry.FontFamily(Media::FontFamily{paragraph_font_family});
            entry.FontSize(paragraph_font_sizes[level]);
            if (level != 0) entry.FontWeight({700});
        } else if (*item.glyph) {
            entry.Icon(command_icon(item));
        }
        entry.Click([this, id = item.command, from_insert](auto const&, auto const&) {
            if (from_insert) insert_flyout.Hide();
            post(id);
        });
        return entry;
    }

    MenuFlyout menu(std::span<const ChromeItem> choices, bool from_insert) {
        MenuFlyout flyout;
        flyout.ShouldConstrainToRootBounds(false);
        for (const auto& item : choices) flyout.Items().Append(action(item, from_insert));
        if (!from_insert) flyout.Closed([this](auto const&, auto const&) { post(); });
        else flyout.Placement(FlyoutPlacementMode::Right);
        return flyout;
    }

    void connect(const Button& button, UINT id, bool from_insert = false) {
        if (id == choose_color) {
            text_color_button = button;
            button.Flyout(text_color_flyout);
            return;
        }
        const auto choices = menu_choices(id);
        if (!choices.empty()) {
            button.Flyout(menu(choices, from_insert));
            return;
        }
        button.Click([this, id, from_insert](auto const&, auto const&) {
            if (from_insert) insert_flyout.Hide();
            post(id);
        });
    }

    void rebuild_overflow(std::size_t first) {
        const auto items = overflow.Items();
        items.Clear();
        for (std::size_t i = first; i < toolbar_items.size(); ++i) {
            const auto& item = toolbar_items[i];
            if (!item.command) {
                if (items.Size() != 0) items.Append(MenuFlyoutSeparator{});
                continue;
            }
            const auto choices = menu_choices(item.command);
            if (choices.empty()) {
                items.Append(action(item, false));
                continue;
            }
            MenuFlyoutSubItem submenu;
            set_pointer_feedback(submenu, L"MenuFlyoutSubItemBackgroundPointerOver", L"MenuFlyoutSubItemBackgroundPressed");
            submenu.Text(item.label);
            if (*item.glyph) submenu.Icon(command_icon(item));
            for (const auto& choice : choices) submenu.Items().Append(action(choice, false));
            items.Append(submenu);
        }
    }

    void build_text_colors() {
        StackPanel content;
        content.Spacing(8);
        content.XYFocusKeyboardNavigation(Xaml::Input::XYFocusKeyboardNavigationMode::Enabled);
        constexpr std::size_t columns = 6;
        for (std::size_t first = 0; first < text_colors.size(); first += columns) {
            const auto group = row(7);
            for (auto i = first; i < std::min(first + columns, text_colors.size()); ++i) {
                const auto& color = text_colors[i];
                const auto id = first_text_color + static_cast<UINT>(i);
                const auto swatch = tool_button({id, color.label, L"", 32});
                swatch.Height(32);
                swatch.BorderThickness({1, 1, 1, 1});
                swatch.BorderBrush(Media::SolidColorBrush{ColorHelper::FromArgb(255, 219, 223, 234)});
                const auto sample = label(L"A", 17);
                sample.FontWeight({600});
                const auto rgb = color.rgb();
                sample.Foreground(Media::SolidColorBrush{ColorHelper::FromArgb(
                    255, static_cast<BYTE>(rgb >> 16), static_cast<BYTE>(rgb >> 8), static_cast<BYTE>(rgb))});
                swatch.Content(sample);
                swatch.Click([this, id](auto const&, auto const&) {
                    text_color_flyout.Hide();
                    post(id);
                });
                group.Children().Append(swatch);
            }
            content.Children().Append(group);
        }
        text_color_flyout = Flyout{};
        text_color_flyout.Content(content);
        text_color_flyout.ShouldConstrainToRootBounds(false);
        text_color_flyout.Placement(FlyoutPlacementMode::BottomEdgeAlignedRight);
        text_color_flyout.Closed([this](auto const&, auto const&) { post(); });
    }

    void show_text_colors() {
        if (overflow_open) {
            text_colors_pending = true;
            overflow.Hide();
            return;
        }
        const auto anchor = text_color_button.Visibility() == Visibility::Visible ? text_color_button : overflow_button;
        text_color_flyout.ShowAt(anchor);
    }

    void build_insert() {
        insert_button = tool_button({insert_panel, L"插入", L"", 76});
        insert_button.Background(Media::SolidColorBrush{ColorHelper::FromArgb(18, 89, 68, 170)});
        insert_button.AccessKey(L"I");
        const auto caption = row(7);
        caption.Children().Append(icon(L"\ue710", 14));
        caption.Children().Append(label(L"插入"));
        insert_button.Content(caption);

        StackPanel content;
        content.Width(238);
        content.Spacing(3);
        content.XYFocusKeyboardNavigation(Xaml::Input::XYFocusKeyboardNavigationMode::Enabled);
        for (std::size_t first : {std::size_t{0}, std::size_t{5}}) {
            const auto group = row(4);
            for (std::size_t i = first; i < first + 5; ++i) {
                const auto& item = block_items[i];
                const auto button = tool_button({item.command, item.label, L"", 44});
                if (i < 7) button.Content(label(item.glyph));
                else button.Content(command_icon(item));
                connect(button, item.command, true);
                group.Children().Append(button);
            }
            content.Children().Append(group);
        }

        auto section = label(L"插入内容", 12);
        section.Margin({9, 10, 0, 3});
        content.Children().Append(section);
        for (const auto& item : insert_items) {
            const auto button = tool_button({item.command, item.label, L"", 238});
            button.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            button.Padding({10, 0, 10, 0});
            const auto entry = row(11);
            auto glyph = command_icon(item);
            glyph.Foreground(Media::SolidColorBrush{ColorHelper::FromArgb(255, 90, 70, 172)});
            entry.Children().Append(glyph);
            entry.Children().Append(label(item.label));
            Grid layout;
            layout.Children().Append(entry);
            if (!menu_choices(item.command).empty()) {
                auto chevron = icon(L"\ue76c", 10);
                chevron.HorizontalAlignment(HorizontalAlignment::Right);
                layout.Children().Append(chevron);
            }
            button.Content(layout);
            connect(button, item.command, true);
            content.Children().Append(button);
        }

        insert_scroll = ScrollViewer{};
        insert_scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        insert_scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        insert_scroll.Content(content);
        insert_flyout = Flyout{};
        insert_flyout.Content(insert_scroll);
        insert_flyout.ShouldConstrainToRootBounds(false);
        insert_flyout.Placement(FlyoutPlacementMode::BottomEdgeAlignedRight);
        insert_flyout.Opening([this](auto const&, auto const&) { insert_open = true; });
        insert_flyout.Closed([this](auto const&, auto const&) {
            insert_open = false;
            post();
        });
        insert_button.Flyout(insert_flyout);
    }

    void build() {
        dispatcher = Dispatching::DispatcherQueueController::CreateOnCurrentThread();
        application = make_self<ShellApplication>();
        application->initialize_controls();
        transparent = Media::SolidColorBrush{rgb(0, 0)};
        menu_hover = Media::SolidColorBrush{rgb(0xe0d7f7)};
        menu_pressed = Media::SolidColorBrush{rgb(0xd0c2f1)};
        sidebar_icon_color = Media::SolidColorBrush{rgb(0x615198)};
        tree_hover = Media::SolidColorBrush{rgb(0, 9)};
        tree_pressed = Media::SolidColorBrush{rgb(0, 6)};
        tree_selected = Media::SolidColorBrush{rgb(0, 9)};
        tree_selected_hover = Media::SolidColorBrush{rgb(0, 6)};
        tree_selected_text = Media::SolidColorBrush{rgb(0, 228)};
        const auto id = GetWindowIdFromWindow(owner);
        for (auto* island : {&toolbar, &menu_bar, &sidebar, &scrollbar}) {
            island->initialize(id);
            island->source.TakeFocusRequested([this](auto const&, auto const&) { post(); });
        }
        build_toolbar();
        build_menu();
        build_sidebar();
        build_scrollbar();
        build_forms();
        build_language_form();
    }

    Grid surface(BYTE r, BYTE g, BYTE b) {
        Grid root;
        root.Background(Media::SolidColorBrush{ColorHelper::FromArgb(255, r, g, b)});
        root.RequestedTheme(ElementTheme::Light);
        root.KeyDown([this](auto const&, const Xaml::Input::KeyRoutedEventArgs& args) {
            using winrt::Windows::System::VirtualKey;
            if (args.Key() == VirtualKey::F6 || args.Key() == VirtualKey::Escape) {
                if (insert_open) insert_flyout.Hide();
                post();
                args.Handled(true);
            }
        });
        return root;
    }

    void build_toolbar() {
        build_text_colors();
        const auto root = surface(253, 253, 255);
        toolbar_fill = root.Background().as<Media::SolidColorBrush>();
        const auto strip = row(2);
        strip.HorizontalAlignment(HorizontalAlignment::Right);
        strip.VerticalAlignment(VerticalAlignment::Center);
        strip.Margin({12, 0, 12, 0});
        workspace = tool_button({toggle_sidebar, L"工作区", L"\ue8b7"});
        connect(workspace, toggle_sidebar);
        strip.Children().Append(workspace);
        tools.reserve(toolbar_items.size());
        for (const auto& item : toolbar_items) {
            FrameworkElement tool{nullptr};
            if (!item.command) {
                Border divider;
                divider.Width(1);
                divider.Height(20);
                divider.Margin({4, 0, 4, 0});
                divider.VerticalAlignment(VerticalAlignment::Center);
                divider.Background(Media::SolidColorBrush{ColorHelper::FromArgb(255, 224, 225, 233)});
                tool = divider;
            } else {
                const auto button = tool_button(item);
                if (item.command == choose_paragraph) {
                    const auto caption = row(6);
                    paragraph = label(L"正文", 13);
                    caption.Children().Append(paragraph);
                    caption.Children().Append(icon(L"\ue70d", 9));
                    button.Content(caption);
                }
                connect(button, item.command);
                tool = button;
            }
            strip.Children().Append(tool);
            tools.push_back(tool);
        }
        const auto more = tool_button({more_tools, L"更多工具", L"\ue712"});
        overflow = MenuFlyout{};
        overflow.ShouldConstrainToRootBounds(false);
        overflow.Opened([this](auto const&, auto const&) { overflow_open = true; });
        overflow.Closed([this](auto const&, auto const&) {
            overflow_open = false;
            if (std::exchange(text_colors_pending, false)) show_text_colors();
            else post();
        });
        more.Flyout(overflow);
        overflow_button = more;
        strip.Children().Append(more);
        build_insert();
        insert_button.Margin({6, 0, 0, 0});
        strip.Children().Append(insert_button);
        root.Children().Append(strip);
        toolbar.source.Content(root);
    }

    void build_menu() {
        const auto root = surface(248, 249, 252);
        menu_root = root;
        menu_fill = root.Background().as<Media::SolidColorBrush>();
        const auto buttons = row(2);
        buttons.Margin({8, 0, 0, 0});
        buttons.VerticalAlignment(VerticalAlignment::Center);
        file_button = tool_button({0, L"文件", L"", 54});
        view_button = tool_button({0, L"视图", L"", 54});
        for (const auto& button : {file_button, view_button}) {
            button.Height(28);
            button.Resources().Insert(box_value(L"ButtonBackgroundPointerOver"), menu_hover);
            button.Resources().Insert(box_value(L"ButtonBackgroundPressed"), menu_pressed);
        }
        file_button.Content(label(L"文件", 13));
        view_button.Content(label(L"视图", 13));
        file_button.AccessKey(L"F");
        view_button.AccessKey(L"V");

        MenuFlyout file;
        file.ShouldConstrainToRootBounds(false);
        file.Placement(FlyoutPlacementMode::BottomEdgeAlignedLeft);
        const auto append = [&](UINT id, const wchar_t* text, const wchar_t* shortcut) {
            auto item = action({id, text, L""}, false);
            item.KeyboardAcceleratorTextOverride(shortcut);
            file.Items().Append(item);
        };
        append(new_file, L"新建", L"Ctrl+N");
        append(open_file, L"打开…", L"Ctrl+O");
        append(open_folder, L"打开文件夹…", L"Ctrl+Shift+O");
        append(refresh_folder, L"刷新工作区", L"");
        append(cleanup_images, L"清理无效图片", L"");
        file.Items().Append(MenuFlyoutSeparator{});
        append(save_file, L"保存", L"Ctrl+S");
        append(save_as, L"另存为…", L"Ctrl+Shift+S");
        file.Items().Append(MenuFlyoutSeparator{});
        append(exit_app, L"退出", L"");
        file.Opened([this](auto const&, auto const&) { select_menu(file_button); });
        file.Closed([this](auto const&, auto const&) {
            if (active_menu == file_button) select_menu(nullptr);
            post();
        });
        file_button.Flyout(file);

        MenuFlyout view;
        view.ShouldConstrainToRootBounds(false);
        view.Placement(FlyoutPlacementMode::BottomEdgeAlignedLeft);
        source_view = ToggleMenuFlyoutItem{};
        set_pointer_feedback(source_view, L"MenuFlyoutItemBackgroundPointerOver", L"MenuFlyoutItemBackgroundPressed");
        source_view.Text(L"Markdown 源码");
        source_view.KeyboardAcceleratorTextOverride(L"Ctrl+Shift+M");
        source_view.Click([this](auto const&, auto const&) { post(toggle_view); });
        workspace_view = ToggleMenuFlyoutItem{};
        set_pointer_feedback(workspace_view, L"MenuFlyoutItemBackgroundPointerOver", L"MenuFlyoutItemBackgroundPressed");
        workspace_view.Text(L"显示工作区");
        workspace_view.KeyboardAcceleratorTextOverride(L"Ctrl+\\");
        workspace_view.Click([this](auto const&, auto const&) { post(toggle_sidebar); });
        view.Items().Append(source_view);
        view.Items().Append(workspace_view);
        MenuFlyoutSubItem themes;
        themes.Text(L"主题");
        native_theme = theme_item(L"原生", theme_native);
        white_jade_theme = theme_item(L"白玉", theme_white_jade);
        native_theme.IsChecked(true);
        themes.Items().Append(native_theme);
        themes.Items().Append(white_jade_theme);
        view.Items().Append(themes);
        view.Opened([this](auto const&, auto const&) { select_menu(view_button); });
        view.Closed([this](auto const&, auto const&) {
            if (active_menu == view_button) select_menu(nullptr);
            post();
        });
        view_button.Flyout(view);
        buttons.Children().Append(file_button);
        buttons.Children().Append(view_button);
        root.Children().Append(buttons);
        menu_bar.source.Content(root);
    }

    ToggleMenuFlyoutItem theme_item(const wchar_t* text, UINT command) {
        ToggleMenuFlyoutItem item;
        item.Text(text);
        item.Click([this, command](auto const&, auto const&) {
            update_theme_checks();
            post(command);
        });
        return item;
    }

    void update_theme_checks() {
        native_theme.IsChecked(!white_jade);
        white_jade_theme.IsChecked(white_jade);
    }

    void select_menu(const Button& button) {
        if (active_menu) active_menu.Background(transparent);
        active_menu = button;
        if (active_menu) active_menu.Background(white_jade ? menu_hover : transparent);
    }

    void set_theme(EditorTheme theme) {
        white_jade = theme == EditorTheme::white_jade;
        update_theme_checks();
        menu_fill.Color(rgb(white_jade ? 0xffffff : 0xf8f9fc));
        toolbar_fill.Color(rgb(white_jade ? 0xffffff : 0xfdfdff));
        scroll_fill.Color(toolbar_fill.Color());
        if (link_backing) link_backing.Color(paper_color());
        if (language_backing) language_backing.Color(paper_color());
        menu_hover.Color(rgb(white_jade ? 0xf1f1f1 : 0xe0d7f7));
        menu_pressed.Color(rgb(white_jade ? 0xe9e9e9 : 0xd0c2f1));
        select_menu(active_menu);
        sidebar_fill.Color(rgb(white_jade ? 0xf5f7f9 : 0xf1f3fa));
        sidebar_icon_color.Color(rgb(white_jade ? 0x3b454e : 0x615198));
        tree_hover.Color(white_jade ? rgb(0xe6ecf1) : rgb(0, 9));
        tree_pressed.Color(white_jade ? rgb(0xdce4ea) : rgb(0, 6));
        tree_selected.Color(white_jade ? rgb(0xffffff) : rgb(0, 9));
        tree_selected_hover.Color(white_jade ? rgb(0xfafcfd) : rgb(0, 6));
        tree_selected_text.Color(white_jade ? rgb(0x008c82) : rgb(0, 228));
    }

    winrt::Windows::UI::Color paper_color() const {
        const auto [r, g, b] = editor_paper_rgb;
        return white_jade ? rgb(0xffffff) : ColorHelper::FromArgb(255, r, g, b);
    }

    void build_sidebar() {
        const auto root = surface(241, 243, 250);
        sidebar_fill = root.Background().as<Media::SolidColorBrush>();
        sidebar_cursor = InputSystemCursor::Create(InputSystemCursorShape::Hand);
        append_row(root, {1, GridUnitType::Star});
        append_row(root, {42, GridUnitType::Pixel});

        tree = TreeView{};
        const auto resources = tree.Resources();
        resources.Insert(box_value(L"TreeViewItemBackgroundPointerOver"), tree_hover);
        resources.Insert(box_value(L"TreeViewItemBackgroundPressed"), tree_pressed);
        resources.Insert(box_value(L"TreeViewItemBackgroundSelected"), tree_selected);
        resources.Insert(box_value(L"TreeViewItemBackgroundSelectedPointerOver"), tree_selected_hover);
        resources.Insert(box_value(L"TreeViewItemBackgroundSelectedPressed"), tree_selected);
        resources.Insert(box_value(L"TreeViewItemForegroundSelected"), tree_selected_text);
        resources.Insert(box_value(L"TreeViewItemForegroundSelectedPointerOver"), tree_selected_text);
        tree.ItemTemplate(Markup::XamlReader::Load(
            LR"(<DataTemplate xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation">
                    <TreeViewItem CollapsedGlyph="&#xE974;" ExpandedGlyph="&#xE972;" GlyphSize="12" MinHeight="36">
                        <ContentPresenter Content="{Binding Content}"/>
                    </TreeViewItem>
                </DataTemplate>)").as<DataTemplate>());
        tree.CanDragItems(false);
        tree.CanReorderItems(false);
        tree.AllowDrop(false);
        tree.SelectionMode(TreeViewSelectionMode::Single);
        tree.Margin({4, 6, 8, 0});
        Automation::AutomationProperties::SetName(tree, L"工作区文件");
        tree.Loaded([this](auto const&, auto const&) {
            if (pending_selection) select_file(std::exchange(pending_selection, {}).value());
        });
        tree.Expanding([this](auto const&, TreeViewExpandingEventArgs const& args) { populate(args.Node()); });
        tree.ItemInvoked([this](auto const&, TreeViewItemInvokedEventArgs const& args) {
            const auto node = args.InvokedItem().try_as<TreeViewNode>();
            if (!node) return;
            if (node.HasUnrealizedChildren() || node.HasChildren()) {
                node.IsExpanded(!node.IsExpanded());
                return;
            }
            const auto path = node_path(node);
            const auto attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return;
            requested_file = path;
            PostMessageW(owner, winui_file_message, 0, 0);
        });
        MenuFlyout item_menu;
        item_menu.ShouldConstrainToRootBounds(false);
        for (const auto& item : workspace_item_menu) {
            MenuFlyoutItem entry;
            entry.Text(item.label);
            set_pointer_feedback(entry, L"MenuFlyoutItemBackgroundPointerOver", L"MenuFlyoutItemBackgroundPressed");
            entry.Click([this, command = item.command](auto const&, auto const&) {
                requested_workspace_item = {command, context_path};
                PostMessageW(owner, winui_workspace_item_message, 0, 0);
            });
            item_menu.Items().Append(entry);
        }
        tree.RightTapped([this, item_menu](auto const&, const Xaml::Input::RightTappedRoutedEventArgs& args) {
            for (auto element = args.OriginalSource().try_as<DependencyObject>(); element && element != tree;
                 element = Media::VisualTreeHelper::GetParent(element)) {
                const auto item = element.try_as<TreeViewItem>();
                if (!item) continue;
                const auto node = tree.NodeFromContainer(item);
                if (!node) continue;
                context_path = node_path(node);
                FlyoutShowOptions options;
                options.Position(box_value(args.GetPosition(item)).as<winrt::Windows::Foundation::IReference<winrt::Windows::Foundation::Point>>());
                options.Placement(FlyoutPlacementMode::BottomEdgeAlignedLeft);
                item_menu.ShowAt(item, options);
                args.Handled(true);
                return;
            }
        });
        root.Children().Append(tree);

        folder_button = tool_button({open_folder, L"打开文件夹", L"", 146});
        folder_button.Margin({12, sidebar_open_folder_top, 12, 0});
        folder_button.HorizontalAlignment(HorizontalAlignment::Center);
        folder_button.VerticalAlignment(VerticalAlignment::Top);
        folder_button.Background(Media::SolidColorBrush{ColorHelper::FromArgb(25, 89, 68, 170)});
        const auto folder_caption = row(9);
        folder_caption.Children().Append(sidebar_icon(L"\ued25"));
        folder_caption.Children().Append(label(L"打开文件夹", 13));
        folder_button.Content(folder_caption);
        folder_button.Loaded([cursor = sidebar_cursor](const auto& sender, const RoutedEventArgs&) {
            set_pointer_cursor(sender.template as<UIElement>(), cursor);
        });
        connect(folder_button, open_folder);
        root.Children().Append(folder_button);
        tree.Visibility(Visibility::Collapsed);

        Border footer;
        footer.BorderThickness({0, 1, 0, 0});
        footer.BorderBrush(Media::SolidColorBrush{ColorHelper::FromArgb(255, 222, 224, 237)});
        footer.Margin({12, 0, 12, 0});
        const auto plus = tool_button({new_file, L"新建笔记", L"\ue710"});
        plus.HorizontalAlignment(HorizontalAlignment::Left);
        plus.VerticalAlignment(VerticalAlignment::Center);
        connect(plus, new_file);
        footer.Child(plus);
        Grid::SetRow(footer, 1);
        root.Children().Append(footer);
        build_sidebar_grip(root);
        sidebar.source.Content(root);
    }

    void build_sidebar_grip(const Grid& root) {
        Border grip;
        grip.Width(sidebar_grip_width);
        grip.HorizontalAlignment(HorizontalAlignment::Right);
        grip.Background(Media::SolidColorBrush{ColorHelper::FromArgb(0, 0, 0, 0)});
        set_pointer_cursor(grip, InputSystemCursor::Create(InputSystemCursorShape::SizeWestEast));
        Automation::AutomationProperties::SetName(grip, L"调整目录宽度");

        Border line;
        line.HorizontalAlignment(HorizontalAlignment::Right);
        grip.Child(line);
        const Media::SolidColorBrush normal{ColorHelper::FromArgb(255, 222, 224, 237)};
        const Media::SolidColorBrush hover{ColorHelper::FromArgb(255, 158, 144, 204)};
        const Media::SolidColorBrush active{ColorHelper::FromArgb(255, 103, 79, 174)};
        const auto paint_grip = [this, line, normal, hover, active] {
            line.Width(sidebar_grab_offset ? 3 : sidebar_grip_hovered ? 2 : 1);
            line.Background(sidebar_grab_offset ? active : sidebar_grip_hovered ? hover : normal);
        };
        paint_grip();

        const auto pointer_x = [this](const Xaml::Input::PointerRoutedEventArgs& args) {
            return std::lround(args.GetCurrentPoint(nullptr).Position().X * GetDpiForWindow(owner) / 96.0);
        };
        const auto send_width = [this, pointer_x](const Xaml::Input::PointerRoutedEventArgs& args) {
            PostMessageW(owner, winui_sidebar_resize_message, 0, pointer_x(args) + *sidebar_grab_offset);
        };
        grip.PointerEntered([this, paint_grip](auto const&, auto const&) {
            sidebar_grip_hovered = true;
            paint_grip();
        });
        grip.PointerExited([this, paint_grip](auto const&, auto const&) {
            sidebar_grip_hovered = false;
            paint_grip();
        });
        grip.PointerPressed([this, pointer_x, paint_grip](auto const& sender, const Xaml::Input::PointerRoutedEventArgs& args) {
            using winrt::Microsoft::UI::Input::PointerDeviceType;
            if (sidebar_grab_offset || args.Pointer().PointerDeviceType() != PointerDeviceType::Mouse ||
                !args.GetCurrentPoint(nullptr).Properties().IsLeftButtonPressed()) return;
            if (!sender.template as<Border>().CapturePointer(args.Pointer())) return;
            sidebar_grab_offset = sidebar.bounds.right - pointer_x(args);
            paint_grip();
            args.Handled(true);
        });
        grip.PointerMoved([this, send_width](auto const&, const Xaml::Input::PointerRoutedEventArgs& args) {
            if (!sidebar_grab_offset) return;
            send_width(args);
            args.Handled(true);
        });
        grip.PointerReleased([this, send_width, paint_grip](auto const& sender, const Xaml::Input::PointerRoutedEventArgs& args) {
            if (!sidebar_grab_offset) return;
            send_width(args);
            sidebar_grab_offset.reset();
            sender.template as<Border>().ReleasePointerCapture(args.Pointer());
            paint_grip();
            args.Handled(true);
        });
        const auto cancel_drag = [this, paint_grip](auto const&, auto const&) {
            sidebar_grab_offset.reset();
            paint_grip();
        };
        grip.PointerCaptureLost(cancel_drag);
        grip.PointerCanceled(cancel_drag);
        Grid::SetRowSpan(grip, 2);
        root.Children().Append(grip);
    }

    void populate(const TreeViewNode& node) {
        if (!node.HasUnrealizedChildren()) return;
        node.HasUnrealizedChildren(false);
        for (const auto& entry : workspace_entries(node_path(node))) {
            node.Children().Append(make_node(entry.path, entry.directory, sidebar_cursor, sidebar_icon_color));
        }
    }

    void select_file(const std::filesystem::path& relative) {
        if (!tree.IsLoaded()) {
            pending_selection = relative;
            return;
        }
        const auto roots = tree.RootNodes();
        TreeViewNode node = !relative.empty() && roots.Size() != 0 ? roots.GetAt(0) : nullptr;
        for (const auto& part : relative) {
            if (!node) break;
            populate(node);
            node.IsExpanded(true);
            const auto children = node.Children();
            node = nullptr;
            for (const auto& child : children) {
                if (workspace_name_equal(node_path(child).filename().native(), part.native())) {
                    node = child;
                    break;
                }
            }
        }
        tree.SelectedNode(node);
    }

    void build_scrollbar() {
        const auto root = surface(253, 253, 255);
        scroll_fill = root.Background().as<Media::SolidColorBrush>();
        scroll = ScrollBar{};
        scroll.Orientation(Orientation::Vertical);
        scroll.IndicatorMode(ScrollingIndicatorMode::MouseIndicator);
        scroll.HorizontalAlignment(HorizontalAlignment::Stretch);
        scroll.VerticalAlignment(VerticalAlignment::Stretch);
        scroll.IsTabStop(false);
        scroll.SmallChange(1);
        Automation::AutomationProperties::SetName(scroll, L"文档滚动条");
        scroll.Loaded([](const winrt::Windows::Foundation::IInspectable& sender, const RoutedEventArgs&) {
            const auto bar = sender.as<ScrollBar>();
            bar.ApplyTemplate();
            const auto control = bar.try_as<IControlProtected>();
            if (!control) return;
            if (const auto panning = control.GetTemplateChild(L"VerticalPanningThumb").try_as<Border>()) {
                panning.Width(5);
            }
            const auto thumb = control.GetTemplateChild(L"VerticalThumb").try_as<Thumb>();
            if (!thumb) return;
            thumb.ApplyTemplate();
            const auto thumb_control = thumb.try_as<IControlProtected>();
            if (!thumb_control) return;
            if (const auto shape = thumb_control.GetTemplateChild(L"ThumbVisual").try_as<Shapes::Rectangle>()) {
                // Keep the transparent inset steady while WinUI animates the thumb width.
                shape.StrokeThickness(3.0);
            }
        });
        scroll.Scroll([this](auto const&, ScrollEventArgs const& args) {
            if (toolbar.window) PostMessageW(owner, winui_scroll_message, static_cast<WPARAM>(args.NewValue() + 0.5), 0);
        });
        root.Children().Append(scroll);
        scrollbar.source.Content(root);
    }

    Flyout text_form(const wchar_t* title, const wchar_t* placeholder, const wchar_t* submit_text,
                     TextBox& box, UINT id) {
        Flyout popup;
        popup.ShouldConstrainToRootBounds(false);
        popup.Placement(FlyoutPlacementMode::BottomEdgeAlignedRight);
        StackPanel content;
        content.Width(284);
        content.Spacing(10);
        content.Children().Append(label(title));
        box = TextBox{};
        box.PlaceholderText(placeholder);
        Automation::AutomationProperties::SetName(box, title);
        content.Children().Append(box);
        Button submit;
        set_button_feedback(submit);
        submit.Content(box_value(submit_text));
        submit.HorizontalAlignment(HorizontalAlignment::Right);
        const auto weak_popup = make_weak(popup);
        const auto submit_form = [this, weak_popup, id] {
            if (const auto form = weak_popup.get()) form.Hide();
            post(id);
        };
        submit.Click([submit_form](auto const&, auto const&) { submit_form(); });
        box.KeyDown([submit_form](auto const&, const Xaml::Input::KeyRoutedEventArgs& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                args.Handled(true);
                submit_form();
            }
        });
        content.Children().Append(submit);
        popup.Content(content);
        const auto weak_box = make_weak(box);
        popup.Opened([weak_box](auto const&, auto const&) {
            if (const auto input = weak_box.get()) {
                input.Focus(FocusState::Programmatic);
                input.SelectAll();
            }
        });
        popup.Closed([this](auto const&, auto const&) { post(); });
        return popup;
    }

    void build_forms() {
        find_popup = text_form(L"查找", L"输入关键词", L"查找下一个", find_box, winui_find_next);
        find_box.MaxLength(255);
    }

    void build_link_form() {
        link_form.initialize(GetWindowIdFromWindow(owner));
        StackPanel content;
        content.Spacing(10);
        const auto add_field = [&](TextBox& input, const wchar_t* title, const wchar_t* placeholder) {
            Grid field;
            ColumnDefinition caption, value;
            caption.Width({40, GridUnitType::Pixel});
            value.Width({1, GridUnitType::Star});
            field.ColumnDefinitions().Append(caption);
            field.ColumnDefinitions().Append(value);
            auto name = label(title);
            name.VerticalAlignment(VerticalAlignment::Center);
            field.Children().Append(name);
            input = TextBox{};
            input.PlaceholderText(placeholder);
            Automation::AutomationProperties::SetName(input, title);
            Grid::SetColumn(input, 1);
            field.Children().Append(input);
            content.Children().Append(field);
        };
        add_field(link_label, L"文本", L"输入文本");
        add_field(link_box, L"链接", L"输入链接地址");
        link_submit = Button{};
        link_submit.Content(box_value(L"确认"));
        link_submit.MinWidth(72);
        link_submit.HorizontalAlignment(HorizontalAlignment::Right);
        set_button_feedback(link_submit);
        link_submit.Click([this](auto const&, auto const&) { post(winui_accept_link); });
        content.Children().Append(link_submit);

        const auto update = [this](auto const&, auto const&) {
            const auto text = link_label.Text(), address = link_box.Text();
            link_submit.IsEnabled(std::wstring_view{text}.find_first_not_of(L" \t") != std::wstring_view::npos &&
                                  std::wstring_view{address}.find_first_not_of(L" \t") != std::wstring_view::npos);
        };
        link_label.TextChanged(update);
        link_box.TextChanged(update);
        content.KeyDown([this](auto const&, const Xaml::Input::KeyRoutedEventArgs& args) {
            using winrt::Windows::System::VirtualKey;
            if (args.Key() == VirtualKey::Escape) {
                args.Handled(true);
                post(winui_cancel_link);
            } else if (args.Key() == VirtualKey::Enter && link_submit.IsEnabled()) {
                args.Handled(true);
                post(winui_accept_link);
            }
        });
        Border frame;
        frame.RequestedTheme(ElementTheme::Light);
        frame.Padding({16, 13, 16, 13});
        frame.BorderThickness({1, 1, 1, 1});
        frame.CornerRadius({8, 8, 8, 8});
        frame.Background(Media::SolidColorBrush{ColorHelper::FromArgb(255, 255, 255, 255)});
        frame.BorderBrush(Media::SolidColorBrush{ColorHelper::FromArgb(255, 222, 223, 230)});
        frame.Child(content);

        // Fill the island behind the rounded border so its transparent corners match the editor.
        Grid backing;
        link_backing = Media::SolidColorBrush{paper_color()};
        backing.Background(link_backing);
        backing.Children().Append(frame);
        link_form.source.Content(backing);
    }

    void build_language_form() {
        language_input = TextBox{};
        language_input.MaxLength(128);
        language_input.PlaceholderText(L"设置语言");
        language_input.VerticalAlignment(VerticalAlignment::Top);
        Automation::AutomationProperties::SetName(language_input, L"代码块语言");
        const auto cursor = InputSystemCursor::Create(InputSystemCursorShape::IBeam);
        language_input.Loaded([cursor](const winrt::Windows::Foundation::IInspectable& sender, const RoutedEventArgs&) {
            const auto input = sender.as<TextBox>();
            set_pointer_cursor(input, cursor);
            input.ApplyTemplate();
            if (const auto control = input.try_as<IControlProtected>()) {
                if (const auto button = control.GetTemplateChild(L"DeleteButton").try_as<Button>()) {
                    // The default template toggles visibility as the text and focus change.
                    button.Width(0);
                    button.Opacity(0);
                    button.IsHitTestVisible(false);
                }
            }
        });
        language_input.KeyDown([this](auto const&, const Xaml::Input::KeyRoutedEventArgs& args) {
            using winrt::Windows::System::VirtualKey;
            if (args.Key() != VirtualKey::Enter && args.Key() != VirtualKey::Escape) return;
            args.Handled(true);
            post(args.Key() == VirtualKey::Enter ? winui_apply_language : winui_cancel_language);
        });
        language_input.LostFocus([this](auto const&, auto const&) {
            if (language_popup.IsOpen()) post(winui_blur_language);
        });

        language_popup = Popup{};
        language_popup.ShouldConstrainToRootBounds(false);
        language_popup.IsLightDismissEnabled(false);
        language_popup.Opened([this](auto const&, auto const&) {
            language_input.Focus(FocusState::Programmatic);
        });
        Border backing;
        language_backing = Media::SolidColorBrush{paper_color()};
        backing.Background(language_backing);
        set_pointer_cursor(backing, cursor);
        backing.Child(language_input);
        language_popup.Child(backing);
    }

    void layout(double width, double height, bool sidebar_visible) {
        const double available = width - 108 - (sidebar_visible ? 0 : 34);
        double needed = 0;
        for (const auto& item : toolbar_items) needed += item.width + 2;
        auto shown = toolbar_items.size();
        if (needed > available) {
            while (shown && (needed > available - 34 || !toolbar_items[shown - 1].command)) {
                needed -= toolbar_items[--shown].width + 2;
            }
        }
        workspace.Visibility(visible(!sidebar_visible));
        if (shown != visible_tools) {
            for (std::size_t i = 0; i < tools.size(); ++i) tools[i].Visibility(visible(i < shown));
            overflow_button.Visibility(visible(shown < tools.size()));
            rebuild_overflow(shown);
            visible_tools = shown;
        }
        insert_scroll.MaxHeight(std::clamp(height - toolbar_height - winui_menu_height - 42, 160.0, 468.0));
    }

    HWND owner;
    Dispatching::DispatcherQueueController dispatcher{nullptr};
    com_ptr<ShellApplication> application;
    Island toolbar, menu_bar, sidebar, scrollbar, link_form;
    Grid menu_root{nullptr};
    TreeView tree{nullptr};
    InputCursor sidebar_cursor{nullptr};
    Media::SolidColorBrush menu_fill{nullptr}, toolbar_fill{nullptr}, sidebar_fill{nullptr}, scroll_fill{nullptr};
    Media::SolidColorBrush link_backing{nullptr}, language_backing{nullptr};
    Media::SolidColorBrush transparent{nullptr}, menu_hover{nullptr}, menu_pressed{nullptr};
    Media::SolidColorBrush sidebar_icon_color{nullptr}, tree_hover{nullptr}, tree_pressed{nullptr};
    Media::SolidColorBrush tree_selected{nullptr}, tree_selected_hover{nullptr}, tree_selected_text{nullptr};
    Button folder_button{nullptr};
    Button file_button{nullptr};
    Button view_button{nullptr};
    Button active_menu{nullptr};
    ToggleMenuFlyoutItem source_view{nullptr};
    ToggleMenuFlyoutItem workspace_view{nullptr};
    ToggleMenuFlyoutItem native_theme{nullptr}, white_jade_theme{nullptr};
    ScrollBar scroll{nullptr};
    Flyout find_popup{nullptr};
    TextBox find_box{nullptr};
    TextBox link_label{nullptr};
    TextBox link_box{nullptr};
    TextBox language_input{nullptr};
    Popup language_popup{nullptr};
    Button link_submit{nullptr};
    std::filesystem::path requested_file;
    std::filesystem::path context_path;
    std::pair<UINT, std::filesystem::path> requested_workspace_item;
    std::optional<std::filesystem::path> pending_selection;
    std::vector<FrameworkElement> tools;
    Button workspace{nullptr};
    Button overflow_button{nullptr};
    Button text_color_button{nullptr};
    Button insert_button{nullptr};
    TextBlock paragraph{nullptr};
    MenuFlyout overflow{nullptr};
    Flyout text_color_flyout{nullptr};
    Flyout insert_flyout{nullptr};
    ScrollViewer insert_scroll{nullptr};
    std::size_t visible_tools{toolbar_items.size() + 1};
    std::optional<LONG> sidebar_grab_offset;
    unsigned heading{};
    bool sidebar_grip_hovered{};
    bool insert_open{};
    bool white_jade{};
    bool overflow_open{};
    bool text_colors_pending{};
};

WinUiShell::WinUiShell(HWND owner) : state_(std::make_unique<State>(owner)) {}

WinUiShell::~WinUiShell() = default;

std::unique_ptr<WinUiShell> WinUiShell::create(HWND owner) {
    try {
        auto shell = std::unique_ptr<WinUiShell>(new WinUiShell(owner));
        shell->state_->build();
        return shell;
    } catch (const hresult_error& error) {
        const auto message = std::wstring{L"WinUI 3 界面初始化失败。此窗口将使用原有界面。\n\n"} + error.message().c_str();
        MessageBoxW(owner, message.c_str(), L"Zort", MB_OK | MB_ICONWARNING);
        return {};
    }
}

void WinUiShell::resize(RECT client, LONG sidebar, LONG scroll_left, LONG body_top) {
    if (!state_->toolbar.window || client.right <= 0 || client.bottom <= 0) return;
    const auto dpi = GetDpiForWindow(state_->owner);
    const auto menu_bottom = MulDiv(static_cast<int>(winui_menu_height), dpi, 96);
    const double scale = 96.0 / dpi;
    state_->menu_bar.resize({0, 0, client.right, menu_bottom});
    state_->toolbar.resize({sidebar, menu_bottom, client.right, body_top});
    state_->sidebar.resize({0, menu_bottom, sidebar, client.bottom});
    state_->scrollbar.resize({scroll_left, body_top, client.right, client.bottom});
    state_->layout((client.right - sidebar) * scale, client.bottom * scale, sidebar != 0);
}

void WinUiShell::set_workspace(const std::filesystem::path& path) {
    const auto roots = state_->tree.RootNodes();
    state_->pending_selection.reset();
    roots.Clear();
    state_->tree.Visibility(visible(!path.empty()));
    state_->folder_button.Visibility(visible(path.empty()));
    if (!path.empty()) {
        auto root = make_node(path, true, state_->sidebar_cursor, state_->sidebar_icon_color);
        state_->populate(root);
        root.IsExpanded(true);
        roots.Append(root);
    }
}

void WinUiShell::select_file(const std::filesystem::path& relative) {
    state_->select_file(relative);
}

std::filesystem::path WinUiShell::take_file() { return std::exchange(state_->requested_file, {}); }

std::pair<UINT, std::filesystem::path> WinUiShell::take_workspace_item_command() {
    return std::exchange(state_->requested_workspace_item, {});
}

void WinUiShell::set_scroll(double position, std::size_t total, std::size_t page) {
    const auto remaining = total > page ? total - page : 0;
    state_->scroll.Maximum(static_cast<double>(remaining));
    state_->scroll.ViewportSize(static_cast<double>(page));
    state_->scroll.LargeChange(static_cast<double>(page));
    set_scroll_position(position);
    state_->scroll.Visibility(visible(remaining != 0));
}

void WinUiShell::set_scroll_position(double position) { state_->scroll.Value(position); }

void WinUiShell::set_view(bool source, bool workspace_visible) {
    state_->source_view.IsChecked(source);
    state_->workspace_view.IsChecked(workspace_visible);
}

void WinUiShell::set_theme(EditorTheme theme) { state_->set_theme(theme); }

void WinUiShell::set_paragraph(unsigned level) {
    if (!state_->toolbar.window || level == state_->heading) return;
    state_->heading = level;
    state_->paragraph.Text(level ? hstring{L"标题 " + std::to_wstring(level)} : hstring{L"正文"});
}

void WinUiShell::toggle_insert() {
    if (!state_->toolbar.window) return;
    if (state_->insert_open) state_->insert_flyout.Hide();
    else state_->insert_flyout.ShowAt(state_->insert_button);
}

void WinUiShell::show_text_colors() {
    if (state_->toolbar.window) state_->show_text_colors();
}

void WinUiShell::focus() {
    if (state_->toolbar.window) state_->toolbar.source.NavigateFocus(Hosting::XamlSourceFocusNavigationRequest{
        Hosting::XamlSourceFocusNavigationReason::First});
}

bool WinUiShell::owns_window(HWND window) const {
    return state_->toolbar.owns(window) || state_->menu_bar.owns(window) || state_->sidebar.owns(window) ||
           state_->scrollbar.owns(window) || state_->link_form.owns(window) || language_owns_window(window);
}

bool WinUiShell::pre_translate(const MSG& message) const {
    if (!state_->toolbar.window) return false;
    if (message.message == WM_MOUSEWHEEL && state_->scrollbar.owns(message.hwnd)) {
        SendMessageW(state_->owner, message.message, message.wParam, message.lParam);
        return true;
    }
    if (message.hwnd == state_->owner &&
        ((message.message >= WM_KEYFIRST && message.message <= WM_KEYLAST) ||
         (message.message >= WM_IME_STARTCOMPOSITION && message.message <= WM_IME_COMPOSITION))) return false;
    return ContentPreTranslateMessage(&message);
}

void WinUiShell::show_find(std::wstring_view query) {
    state_->find_box.Text(hstring{query});
    state_->find_popup.ShowAt(state_->insert_button);
}

bool WinUiShell::show_link(POINT anchor, RECT editor, std::wstring_view text, std::wstring_view address, bool focus) {
    const auto dpi = GetDpiForWindow(state_->owner);
    const LONG width = std::min<LONG>(MulDiv(448, dpi, 96), editor.right - editor.left);
    const LONG height = MulDiv(152, dpi, 96);
    if (width <= 0 || editor.bottom - editor.top < height) return false;
    if (!state_->link_form.window) state_->build_link_form();
    state_->link_label.Text(hstring{text});
    state_->link_box.Text(hstring{address});
    state_->link_submit.IsEnabled(text.find_first_not_of(L" \t") != text.npos &&
                                  address.find_first_not_of(L" \t") != address.npos);
    const auto x = std::clamp(anchor.x, editor.left, editor.right - width);
    const auto above = anchor.y - height - MulDiv(38, dpi, 96);
    const auto y = anchor.y + height <= editor.bottom ? std::max(anchor.y, editor.top)
                                                       : std::max(above, editor.top);
    state_->link_form.resize({x, y, x + width, y + height});
    SetWindowPos(state_->link_form.window, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
    if (focus) {
        const auto field = text.empty() ? state_->link_label : state_->link_box;
        if (field.Focus(FocusState::Programmatic)) {
            field.SelectAll();
        } else {
            field.DispatcherQueue().TryEnqueue([weak = make_weak(field), window = state_->link_form.window] {
                if (IsWindowVisible(window)) {
                    if (const auto input = weak.get(); input && input.Focus(FocusState::Programmatic)) input.SelectAll();
                }
            });
        }
    }
    return true;
}

void WinUiShell::hide_link() { state_->link_form.resize({}); }

bool WinUiShell::link_contains(POINT point) const {
    return PtInRect(&state_->link_form.bounds, point) != FALSE;
}

bool WinUiShell::link_has_focus() const { return state_->link_form.owns(GetFocus()); }

bool WinUiShell::open_language(float x, float y, float width, std::wstring_view value) {
    if (language_open()) return true;
    const auto root = state_->menu_root.XamlRoot();
    if (!root) return false;
    const auto popup = state_->language_popup;
    popup.XamlRoot(root);
    popup.HorizontalOffset(x);
    popup.VerticalOffset(y);
    state_->language_input.Width(width);
    state_->language_input.Text(hstring{value});
    popup.IsOpen(true);
    state_->language_input.Focus(FocusState::Programmatic);
    return true;
}

void WinUiShell::hide_language() { state_->language_popup.IsOpen(false); }

bool WinUiShell::language_open() const { return state_->language_popup.IsOpen(); }

bool WinUiShell::language_has_focus() const { return language_open(); }

bool WinUiShell::language_owns_window(HWND window) const {
    return window && language_open() && GetAncestor(window, GA_ROOTOWNER) == state_->owner;
}

std::wstring WinUiShell::language_value() const { return state_->language_input.Text().c_str(); }

void WinUiShell::show_menu(bool view) {
    const auto button = view ? state_->view_button : state_->file_button;
    button.Flyout().ShowAt(button);
}

std::wstring WinUiShell::find_query() const { return state_->find_box.Text().c_str(); }

std::wstring WinUiShell::link_text() const { return state_->link_label.Text().c_str(); }

std::wstring WinUiShell::link_target() const { return state_->link_box.Text().c_str(); }

void WinUiShell::close() { state_->close(); }

}  // namespace zort
