#include "components.h"
#include "tree_edit_scope.h"
#include "resource_limits.h"
#include <sunfleck/ui.h>
#include "raster.h"
#include "gallery.h"
#include "dwrite_text.h"
#include "ui_tree.h"
#include "accessible_grid.h"
#include "accessible_text.h"
#include "adorner_layer.h"
#include "native_control_host.h"
#include "command_options.h"
#include "template_states.h"
#include "utf8_text.h"
#include "input/hosted_text.h"
#include "input/hosted_window.h"
#include "input/text_navigation.h"
#include "editable_choice.h"
#include "date_picker.h"
#include "culture.h"
#include "numeric_box.h"
#include "fleck.h"
#include "dock.h"
#include "debug_pipe.h"
#include "timeline.h"

#include <algorithm>
#include <bit>
#include <bitset>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>
#include <mutex>
#include <sstream>
#include <set>
#include <unordered_map>
#include "dock_json.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <imm.h>
#include <dwmapi.h>
#include "input/text_breaks.h"
#include "windows_accessibility.h"
#include "windows_drop.h"
#elif defined(SUNFLECK_X11)
#include "x11_drop.h"
#ifdef SUNFLECK_ATSPI
#include "x11_accessibility.h"
#endif
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>
#include <poll.h>
#include <cstdlib>
#include <cerrno>
#elif defined(SUNFLECK_MACOS)
#include "macos_window.h"
#endif

#include "gpu_surface.h"
#ifdef SUNFLECK_SKIA_D3D12
#include "skia_d3d12_surface.h"
#endif
#include <cstdio>
#include <cstdlib>
#ifdef SUNFLECK_D3D11
#include "d3d11_surface.h"
#endif
#ifdef SUNFLECK_GLES3
#include "gles_surface.h"
#endif

static void update_host_state(ui_node& node, const char* group, const char* state,
                              std::string_view& current, const char* fallback = nullptr);
static ui_result grid_cell_key(ui_node& grid, ui_node* row, unsigned key, unsigned modifiers);
static ui_result extend_grid_drag(ui_node& grid, int x, int y, unsigned dpi);

#ifdef _WIN32
// Shape a local window around the requested edit position. Expand both
// ends to whole graphemes and include nearby hard breaks for deletion.
static std::vector<size_t> editor_clusters(std::wstring_view text, size_t pos)
{
    if (text.size() <= TextPages::page_size) return windows_text::clusters(text);
    constexpr size_t context = 128;
    pos = std::min(pos, text.size());
    size_t start = pos - std::min(pos, context);
    size_t end = pos + std::min(text.size() - pos, context);
    const auto left = text.substr(start, pos - start).find_last_of(L"\r\n");
    const auto right = text.substr(pos, end - pos).find_first_of(L"\r\n");
    if (left != text.npos) start += left;
    if (right != text.npos) end = pos + right + 1;
    start = text_breaks::before(text, start);
    end = text_breaks::after(text, end);
    auto edges = windows_text::clusters(text.substr(start, end - start));
    for (auto& edge : edges) edge += start;
    return edges;
}

static bool editor_boundary(std::wstring_view text, size_t pos)
{
    if (!pos || pos == text.size()) return true;
    const auto edges = editor_clusters(text, pos);
    return std::binary_search(edges.begin(), edges.end(), pos);
}
#else
static bool editor_boundary(std::wstring_view text, size_t pos)
{
    return hosted_text::selection_boundary(text, pos);
}
#endif

bool accessible_text::boundary(std::wstring_view text, size_t pos) { return editor_boundary(text,pos); }

std::wstring ui_node::accessible_label() const
{
    if (!accessible_name.empty()) return utf8_text::decode(accessible_name);
    if (kind == UI_COMMAND_BAR) return utf8_text::decode(fleck_id);
    if (kind == UI_EXPANDER) return header;
    if (kind != UI_BUTTON && kind != UI_TOGGLE_BUTTON && kind != UI_CHECK_BOX) return display_text();
    if (!display_text().empty()) return display_text();
    // Only descend through visual content. Do not expose nested editor values.
    std::wstring label;
    const auto collect = [&](auto&& self, const ui_node& child) -> void {
        if (child.visibility != UI_VISIBLE || is_editor(child.kind) || child.presented_button) return;
        if (child.kind == UI_LABEL || child.kind == UI_TEXT_BLOCK || !child.accessible_name.empty()) {
            const auto text = child.accessible_label();
            if (!text.empty()) {
                if (!label.empty()) label += L' ';
                label += text;
            }
        } else {
            for (const auto* item : child.children) self(self, *item);
        }
    };
    for (const auto* child : children) collect(collect, *child);
    if (!label.empty()) return label;
    if (!tool_tip.empty()) return tool_tip;
    return utf8_text::decode(icon_name);
}

/* One context per native/headless window. App owns content; contexts only borrow it.
   The inherited context is the currently dispatched window. WindowScope exchanges
   contexts so existing input/editor/rendering paths stay identical for all windows. */
struct ui_window_context {
    ui_app* application = nullptr;
    ui_window* session = nullptr;
    unsigned debug_window_id = 0;
    unsigned dock_window = 0;
    bool opened = false, closing = false, dirty = true, render_failed = false;
    bool active = false, focused = false, keyboard_focus = false;
    bool host_pointer_down = false, pointer_down_handled = false;
    bool editor_return = false, editor_escape = false;
    std::bitset<256> consumed_keys;
    bool notifying_focus = false;
    uint64_t rendered_dialog_revision = 0;
    int pointer_x = 0, pointer_y = 0;
    bool hosted_input = false;
#ifdef _WIN32
    bool disabled_for_dialog = false;
#endif
    bool animated_spinner = false;
    hosted_window::State hosted_window;
    hosted_text::Session host_text;
    std::chrono::steady_clock::time_point hosted_caret_tick = std::chrono::steady_clock::now();
    bool ime_composing = false;
    ui_node* hovered_control = nullptr;
    ui_node* pressed_control = nullptr;
    ui_node* captured_control = nullptr;
    std::shared_ptr<adorners::Hits> adorner_hits;
    native_control::Registry native_controls;
    bool repaint_after_draw = false;
    std::shared_ptr<adorners::Entry> captured_adorner;
    bool changing_capture = false;
    std::wstring window_title = L"Sunfleck";
    std::string window_title_utf8 = "Sunfleck";
    bool configured_window = false;
    ui_node* root = nullptr;
    std::unique_ptr<ui_node> dock_root;
    ui_node* focus = nullptr;
    bool caret_visible = true;
    ui_node* dragged_control = nullptr;
    struct DragHover {
        uint64_t target = 0;
        ui_drop_kind kind{};
        int x = 0, y = 0;
        uint32_t allowed = 0;
        ui_drop_effect effect = UI_DROP_EFFECT_NONE;
    } drop_hover;
    bool drop_active = false;
    int scrollbar_grab_offset = 0;
    std::vector<ui_node*> interactive, scrollable;
    uint64_t headless_button_id = 0;
    std::vector<UiOverlay> overlays;
    std::vector<ui_node*> debug_paint_order;
    uint64_t debug_hover = 0;
    layout::Rect debug_hover_bounds{};
    std::unique_ptr<GpuSurface> gpu;
    int width = 320, height = 200;
    unsigned dpi = 96;
    bool maximized = false, custom_frame = false;
    bool native_dock_move = false;
    ui_dock_part chrome_hover = UI_DOCK_PART_COUNT, chrome_pressed = UI_DOCK_PART_COUNT;
    FramePixels pixels;
    struct HostedRect { int32_t left,top,right,bottom; std::array<uint8_t,4> color; };
    std::vector<HostedRect> hosted_wire_commands;
    std::vector<FillRectCommand> hosted_commands;
#ifdef _WIN32
    HWND window = nullptr;
    std::optional<COLORREF> dwm_border_color;
    uint32_t minimum_width = 0, minimum_height = 0;
    ui_window_state_handler state_handler = nullptr;
    void* state_context = nullptr;
    ui_window_state last_state{};
    bool first_show = false, notifying_state = false;
    accessibility::Window accessibility_window;
    bool drop_registered = false, drop_attempted = false, drop_requested = false;
    POINT drag_origin{};
    bool native_caret = false;
    POINT ime_point{-1, -1};
    int ime_line_height = 0;
    FramePixels dib;
    POINT native_grab{};
    RECT native_move_origin{};
#elif defined(SUNFLECK_X11)
    Display* display = nullptr;
    XIM input_method = nullptr;
    XIC input_context = nullptr;
    XFontSet xim_fontset = nullptr;
    bool xim_focused = false, xim_positioned = false;
    XPoint xim_spot{-1, -1};
    Atom clipboard = 0, utf8 = 0, targets = 0, paste_property = 0;
    x11_drop::Target drop_target;
#ifdef SUNFLECK_ATSPI
    x11_accessibility::Window* accessibility_window = nullptr;
#endif
    std::string clipboard_text;
    ui_node* paste_target = nullptr;
    std::chrono::steady_clock::time_point animation_tick{};
    long long last_animation_tick = -1;
    Window window = 0;
    Atom wm_protocols = 0, wm_delete = 0;
    bool mapped = false, pending_native_focus = false;
    bool native_position_known = false, native_move_cancelled = false;
    int native_x = 0, native_y = 0, native_origin_x = 0, native_origin_y = 0;
    bool chrome_manual = false;
    int chrome_resize = -1, chrome_grab_x = 0, chrome_grab_y = 0, chrome_origin_width = 0, chrome_origin_height = 0;
    ui_rect chrome_restore{};
    Time chrome_click_time = 0;
#elif defined(SUNFLECK_MACOS)
    std::unique_ptr<macos::Window> window;
#endif
};

struct ui_window_session {
    bool ended = false;
    std::unique_ptr<ui_window_context> main_state = std::make_unique<ui_window_context>();
    ui_window_context* current = main_state.get();
    std::map<unsigned, std::unique_ptr<ui_window_context>> dock_windows;
    std::unique_ptr<ui_dock> workspace;
#ifdef _WIN32
    HWND dock_overlay = nullptr;
    bool may_accept_text_drop = false;
#elif defined(SUNFLECK_X11)
    Display* dock_overlay_display = nullptr;
    Window dock_overlay = 0;
    std::vector<FillRectCommand> dock_overlay_commands;
    int dock_overlay_width = 0, dock_overlay_height = 0;
#endif
    struct FleckPageSession {
        std::vector<ui_node*> named;
        std::vector<ui_node*> nodes;
        std::shared_ptr<devtools::Source> source;
        ui_model* exported_model = nullptr;
        ui_node* root = nullptr;
        std::unique_ptr<ui_dock> workspace;
    } fleck_page;
    std::vector<FleckPageSession> inactive_fleck_pages;
    struct FleckRefreshReport {
        uint64_t sequence = 0;
        ui_result result = UI_OK;
        int64_t elapsed_us = 0;
        ui_fleck_diagnostic diagnostic{};
    } fleck_refresh_report;
    struct QueuedFleckRefresh {
        std::string text; uint64_t page, model;
        struct Resource { std::string uri, text; bool removed = false; };
        std::vector<Resource> resources;
    };
    std::optional<QueuedFleckRefresh> queued_fleck_refresh;
    bool applying_queued_fleck_refresh = false;
    uint64_t fleck_queue_generation = 0;
    ui_fleck_refresh_state_callback fleck_state_callback = nullptr;
    void* fleck_state_context = nullptr;
};

struct ui_window : ui_window_session {
    ui_app* owner = nullptr;
    unsigned id = 0;
    // These belong to the stable handle, not to the session state exchanged
    // by SessionScope when a native event temporarily selects another window.
    ui_window_closing_handler closing_handler = nullptr;
    void* closing_context = nullptr;
    uint64_t pending_close = 0;
    bool deciding_close = false;
    ui_window* owner_window = nullptr;
    ui_window* modal_child = nullptr;
    ui_dialog_result requested_result = UI_DIALOG_PENDING;
    ui_dialog_result dialog_result = UI_DIALOG_PENDING;
    bool restore_focus = false;

    bool modal() const { return owner_window && owner_window->modal_child == this; }
};

namespace {
void leave_drop(ui_app& app, ui_window_context& view, bool end = true);
ui_drop_effect deliver_drag(ui_app& app, ui_drag_action action, int x, int y, uint32_t kinds,
                            uint32_t allowed, const ui_drop_data* data, ui_drop_kind* chosen = nullptr);
}

struct ui_app : ui_window_context, ui_window_session {
    components::Registry component_registry;
    windows_text::FontResources font_resources;
    ui_font_id next_font_id=1;
    unsigned hosted_view = 0;
    const culture::Profile* culture_default = &culture::profiles[0];
    bool updating_culture = false;
    bool hosted_command_rendering = false;
    std::string hosted_text_snapshot;
    ui_window primary_window;
    ui_window* active_session = &primary_window;
    std::vector<std::unique_ptr<ui_window>> windows;
    unsigned next_window_id = 1;
    uint64_t next_close_request = 0;
    unsigned window_callback_depth = 0;
    bool polling = false;
    bool has_pending_items = false;
    uint64_t requested_edit_row = 0;
    uint32_t requested_edit_column = 0;
    ui_binding_group_handler grid_edit_adapter = nullptr;
    void* grid_edit_context = nullptr;
    bool committing_inputs = false;
    docking::Theme theme_resource;
    std::map<std::string,BindingValue> application_resources, theme_values;
    std::map<std::string, docking::Skin> dock_skins;
    bool drawing = false;
    ui_app()
    {
        primary_window.owner = this;
        application = this;
        session = &primary_window;
        main_state->application = this;
        main_state->session = &primary_window;
    }
    std::thread::id owner = std::this_thread::get_id();
    bool headless = false;
    bool show_renderer = false;
    bool gallery = false;
    GalleryStyle gallery_style = builtin_palette(UI_BUILTIN_SUNFLECK_LITE, false, false);
#ifdef _WIN32
    std::optional<std::array<uint32_t, UI_THEME_COLOR_COUNT>> contrast_colors;

    void refresh_system_colors()
    {
        HIGHCONTRASTW setting{sizeof(setting)};
        if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(setting), &setting, 0)) return;
        if (!(setting.dwFlags & HCF_HIGHCONTRASTON)) {
            contrast_colors.reset();
            return;
        }
        constexpr int roles[] = {COLOR_WINDOW, COLOR_BTNFACE, COLOR_WINDOW, COLOR_WINDOWTEXT,
            COLOR_HIGHLIGHT, COLOR_HIGHLIGHTTEXT, COLOR_BTNFACE, COLOR_BTNFACE,
            COLOR_WINDOWTEXT, COLOR_WINDOWTEXT, COLOR_WINDOW};
        static_assert(std::size(roles) == UI_THEME_COLOR_COUNT);
        auto& colors = contrast_colors.emplace();
        for (size_t i = 0; i < colors.size(); ++i) {
            const auto rgb = GetSysColor(roles[i]);
            colors[i] = (GetRValue(rgb) << 16) | (GetGValue(rgb) << 8) | GetBValue(rgb);
        }
    }
#endif
    GalleryStyle effective_palette() const
    {
        auto palette = gallery_style;
#ifdef _WIN32
        if (contrast_colors) std::copy(contrast_colors->begin(), contrast_colors->end(), palette.colors);
#endif
        return palette;
    }
    ui_corner_mode corner_mode = UI_CORNER_INHERIT;
    ThemeShape theme_shape = builtin_themes[UI_BUILTIN_SUNFLECK_LITE].shape;
    GalleryImage gallery_image;
    std::map<std::string, GalleryImage> image_resources;
    int gallery_scroll = 0;
    std::vector<std::unique_ptr<ui_node>> nodes;
    uint64_t dialog_revision = 0;
    struct Playback {
        ui_node* node;
        std::weak_ptr<char> lifetime;
        ui_property property;
        animation::Timeline timeline;
        animation::Clock::time_point started;
        double offset_ms = 0;
        bool paused = false, hold = false, ended = false;
        std::string state_group;
        double position(animation::Clock::time_point now) const {
            return offset_ms + (paused ? 0 : animation::Milliseconds(now-started).count());
        }
    };
    std::vector<Playback> animations;
    std::optional<animation::Clock::time_point> manual_frame_time;
    ui_animation_completed animation_completed = nullptr;
    void* animation_context = nullptr;
    bool reduced_motion = false;
    bool track_drop_targets = false;
    bool notifying_drop = false;
    struct Completion { ui_node* node; std::weak_ptr<char> lifetime; ui_property property; };
    std::vector<Completion> completions;
    animation::Clock::time_point frame_time() const {
        return manual_frame_time ? *manual_frame_time : animation::Clock::now();
    }
    uint64_t next_debug_id = 1;
    uint64_t diagnostic_sequence = 0, delivered_diagnostic_sequence = 0;
    std::vector<devtools::Diagnostic> diagnostics;
    bool debug_picking = false;
    std::unique_ptr<devtools::DebugPipe> debug_pipe;
#ifdef _WIN32
    std::optional<devtools::DebugDiscovery> debug_discovery;
    bool debug_discovery_disabled = false;
#endif
    uint64_t debug_selection = 0;
    uint64_t debug_highlight = 0;
    std::chrono::steady_clock::time_point debug_highlight_until{};
    ui_diagnostic_callback diagnostic_callback = nullptr;
    void* diagnostic_context = nullptr;
    ui_diagnostic_callback diagnostic_log_callback = nullptr;
    void* diagnostic_log_context = nullptr;
    uint64_t logged_diagnostic_sequence = 0;
    std::vector<std::unique_ptr<ui_text_source>> sources;
    std::vector<std::unique_ptr<ui_command>> commands;
    std::vector<std::unique_ptr<ui_model>> models;
    std::set<ui_model*> collections;
    ui_model* pending_model_releases = nullptr;
    bool in_post = false;
    ui_result binding_error = UI_OK;
    struct Posted { ui_post_callback work, release; void* context; std::shared_ptr<std::atomic_bool> cancellation; };
    bool stopping = false; // Protected by post_mutex for cross-thread enqueue.
    std::mutex post_mutex;
    ui_resource_limits limits{sizeof(ui_resource_limits), 1024, resource_limits::mib, 0};
    ui_resource_usage usage{sizeof(ui_resource_usage)};
    bool reading_cell = false;
    std::vector<Posted> posted;
    bool dispatching = false;
    bool changing_tree = false;
    struct ActionDispatch {
        ui_node* node;
        bool deferred = false;
    };
    ActionDispatch* current_action = nullptr;
    ui_renderer renderer = UI_AUTO;
#if defined(SUNFLECK_X11)
    static unsigned long x11_channel(unsigned value, unsigned long mask)
    {
        const auto low = mask & (0ul - mask);
        return low ? ((value * (mask / low) + 127) / 255) * low : 0ul;
    }

    unsigned long x11_background() const
    {
        const auto* visual = DefaultVisual(display, DefaultScreen(display));
        const auto color = theme_rgb(gallery_style.colors[UI_THEME_BACKGROUND]);
        return x11_channel(color[0], visual->red_mask) | x11_channel(color[1], visual->green_mask) |
            x11_channel(color[2], visual->blue_mask);
    }

    void close_x11()
    {
        if (display) {
#ifdef SUNFLECK_ATSPI
            x11_accessibility::close(std::exchange(accessibility_window, nullptr));
#endif
            if (input_context) {
                XDestroyIC(input_context);
                input_context = nullptr;
            }
            xim_positioned = false;
            xim_focused = false;
            xim_spot = {-1, -1};
            if (xim_fontset) {
                XFreeFontSet(display, xim_fontset);
                xim_fontset = nullptr;
            }
            if (input_method) {
                XCloseIM(input_method);
                input_method = nullptr;
            }
            if (window) {
                x11_drop::cancel(drop_target, display, window);
                XDestroyWindow(display, window);
            }
            XCloseDisplay(display);
            display = nullptr;
            window = 0;
        }
    }
#endif

    FillRectCommand button() const
    {
        const auto palette = effective_palette();
        if (gallery) {
            return gallery_button(palette, active, dpi);
        }
        FillRectCommand rect{24, 24, 144, 64,
            theme_rgb(palette.colors[active ? UI_THEME_SELECTED : UI_THEME_PRIMARY])};
        const auto scale = [this](int value) { return (value * dpi + 48) / 96; };
        rect.left = scale(rect.left);
        rect.top = scale(rect.top);
        rect.right = scale(rect.right);
        rect.bottom = scale(rect.bottom);
        return rect;
    }

    void activate()
    {
        active = !active;
        dirty = true;
    }

    ui_command* find_routed_command(ui_node& source,const std::string& name,ui_model*& model)
    {
        ui_command* result = nullptr;
        binding_app_error(this,source.resolve_command(name,result,model));
        return result;
    }

    // A model refresh must enforce exclusivity without writing back into the
    // notifying model. Only a user gesture changes the sources of the old peers.
    static bool clear_radio_peers(ui_node& selected, bool user_action)
    {
        std::vector<ui_node*> changed;
        for (auto* peer : selected.parent->children) {
            if (peer != &selected && peer->kind == UI_RADIO_BUTTON && peer->value) {
                changed.push_back(peer);
            }
        }
        // A setter can raise notifications, so don't hold a child iterator or
        // leave a checked peer for a nested property application to clear again.
        for (auto* peer : changed) peer->value = 0;
        for (auto* peer : changed) {
            if (user_action) {
                binding_user_changed(*peer, UI_PROPERTY_VALUE);
            } else {
                properties::capture(*peer, UI_PROPERTY_VALUE);
            }
        }
        // A rejected setter restores the old selection. Don't select a second
        // radio or dispatch its command in that case.
        return std::none_of(changed.begin(), changed.end(), [](const auto* peer) { return peer->value != 0; });
    }

    bool committing_grid = false;
    bool commit_grid_edits()
    {
        // A button, gesture or pointer command can run before the next Poll
        // or without taking focus at all. Resolve the command and query its
        // availability only after writing the visible editor's pending value.
        if (committing_grid) return false;
        struct Reset {
            bool& flag;
            ~Reset() { flag = false; }
        } reset{committing_grid};
        committing_grid = true;
        const auto* dialog = modal_scope();
        for (size_t i = 0; i < nodes.size(); ++i) {
            auto* cell = nodes[i].get();
            if (!cell->grid_cell_editor) continue;
            const auto* edit = cell->grid_edit_binding();
            if (!edit || !edit->pending) continue;
            if (!cell->is_visible() || !owns_input(cell) || !in_scope(cell, dialog)) continue;
            auto* row = cell->grid_row();
            const auto status = row ? ui_data_grid_finish_row_edit(row,1) : ui_data_grid_finish_edit(cell,1);
            if (status != UI_OK) {
                // Conversion errors are local validation feedback. Returning
                // them from Poll would terminate an otherwise healthy UI.
                if (status != UI_ERROR_INVALID_ARGUMENT) binding_app_error(this, status);
                return false;
            }
        }
        return true;
    }

    void invoke(ui_node& node, double value)
    {
        invoke(node, value, [] { return true; });
    }

    template<class Prepare> void invoke(ui_node& node, double number, Prepare prepare)
    {
        if (!node.is_enabled() || node.action_busy()) {
            return;
        }
        if ((node.command || node.action || !node.routed_command.empty()) && !commit_grid_edits()) return;
        ui_model* model = nullptr;
        auto* command = node.command;
        if (!node.routed_command.empty()) {
            command = find_routed_command(node,node.routed_command,model);
            if (!command) return;
        }
        // The query may have changed since the last notification. Authorize the
        // whole interaction once, before changing selection or a two-way value.
        if (!node.allows(command)) {
            if (command && command->query) node.set_command_enabled(false);
            return;
        }
        if (command && command->asynchronous() && node.command_mode == UI_COMMAND_SYNC) {
            binding_app_error(this, UI_ERROR_INVALID_ARGUMENT);
            return;
        }
        if (!prepare()) return;
        const auto value = node.kind == UI_SLIDER ? 0u : static_cast<unsigned>(number);
        if (node.kind == UI_RADIO_BUTTON && value && node.parent && !clear_radio_peers(node, true)) return;
        if (node.kind == UI_EXPANDER) {
            if (node.expanded == (value != 0)) return;
            node.expanded = value != 0;
            binding_user_changed(node, UI_PROPERTY_IS_EXPANDED);
            reconcile_input_state(node);
            dirty = true;
            execute_command(node, command, model);
            return;
        }
        node.set_range_value(number);
        if (node.items_source && devtools::indexed(node.kind) && value < node.item_count()) {
            const auto source = node.table ? node.table->source_index(value) : value;
            if (source >= node.items_source->collection->items.size()) return;
            node.selected_identity = node.items_source->collection->items[source].identity;
            node.selection_cleared = false;
            node.pending_selection_model.reset();
            if (node.kind == UI_COMBO_BOX || node.selection_templates) queue_items_refresh(node);
        }
        if (node.sync_currency) binding_app_error(this,binding_sync_currency(node,true));
        binding_user_changed(node, UI_PROPERTY_VALUE);
        if (is_selector(node.kind) && node.items_source) binding_user_changed(node, UI_PROPERTY_SELECTED_ITEM);
        if (node.component && fleck::range_template(node.kind))
            binding_app_error(this, ui_model_notify_property_changed(node.component->properties.get(), "Value"));
        dirty = true;
        execute_command(node,command,model);
    }

    void execute_command(ui_node& node, ui_command* command,ui_model* model)
    {
        if (command && command->asynchronous()) {
            const bool previous = std::exchange(dispatching, true);
            binding_app_error(this, async_command_start(node,*command,model));
            dispatching = previous;
            return;
        }
        const auto action = command ? command->action : node.action;
        void* context = command ? command->context : node.context;
        if (action) {
            const bool previous_dispatching = std::exchange(dispatching, true);
            ActionDispatch dispatch{&node};
            auto* previous_action = std::exchange(current_action, &dispatch);
            ++node.running_actions;
            try {
                action(&node, context);
            } catch (...) {
                closing = true;
            }
            const bool was_busy = node.action_busy();
            --node.running_actions;
            dirty |= was_busy != node.action_busy();
            current_action = previous_action;
            dispatching = previous_dispatching;
        }
    }

    ui_node* modal_scope() const
    {
        // A setter can open a dialog between two native events in the same
        // poll. Until the next layout, the previous hit list is stale.
        if (rendered_dialog_revision != dialog_revision) {
            for (auto i = nodes.rbegin(); i != nodes.rend(); ++i) {
                auto* node = i->get();
                if (node->kind == UI_DIALOG && node->value && node->is_visible() && owns_input(node) &&
                    in_scope(node,nullptr)) return node;
            }
            return nullptr;
        }
        for (auto i = overlays.rbegin(); i != overlays.rend(); ++i)
            if (i->owner->kind == UI_DIALOG) return i->owner;
        return nullptr;
    }

    static bool in_scope(const ui_node* node, const ui_node* dialog)
    {
        for (auto* current = node; current; current = current->parent) {
            if (current->overflow_hidden()) return false;
            if (is_popup(current->kind) && !current->value) return false;
            if (current == dialog) return true;
        }
        return !dialog;
    }

    static ui_node* command_bar_of(ui_node* item) {
        if (!item || item->kind == UI_COMMAND_BAR) return item;
        return item->parent && item->parent->kind == UI_COMMAND_BAR ? item->parent : nullptr;
    }

    void close_commands(ui_node& bar) {
        bar.expanded = false;
        if (focus && focus->parent == &bar && focus->in_overflow) assign_focus(&bar);
        dirty = true;
    }

    void dismiss_commands(int x, int y) {
        for (const auto& overlay : overlays) {
            auto& bar = *overlay.owner;
            if (bar.kind == UI_COMMAND_BAR && bar.expanded &&
                !contains(overlay.bounds,x,y) && !contains(bar.viewport,x,y)) close_commands(bar);
        }
    }

    void command_edge(bool last) {
        auto* bar = command_bar_of(focus);
        if (bar && bar->is_enabled() && in_scope(bar,modal_scope()))
            command_focus(*bar,bar->expanded,last,true);
    }

    void command_focus(ui_node& bar, bool menu, bool reverse, bool edge = false) {
        // Do not use just the interactive list for menu navigation. A command
        // can be below the fold and still needs to be reached by keyboard.
        std::vector<ui_node*> items;
        for (auto* child : bar.children) {
            if (child->kind == UI_SEPARATOR || child->in_overflow != menu || !child->is_tab_stop ||
                !child->is_visible() || !child->is_enabled()) continue;
            if (menu || child->visible.right > child->visible.left) items.push_back(child);
        }
        if (!menu && bar.viewport.right > bar.viewport.left && bar.is_tab_stop) items.push_back(&bar);
        if (items.empty()) return;
        const auto it = edge ? items.end() : std::find(items.begin(),items.end(),focus);
        const auto next = reverse ? (it == items.begin() || it == items.end() ? items.back() : *std::prev(it)) :
                                    (it == items.end() || std::next(it) == items.end() ? items.front() : *std::next(it));
        if (menu) bar.reveal_index = unsigned(std::find(bar.children.begin(),bar.children.end(),next)-bar.children.begin());
        assign_focus(next);
        keyboard_focus = true;
        dirty = true;
    }

    void open_commands(ui_node& bar, bool navigate, bool reverse = false) {
        if (bar.viewport.right <= bar.viewport.left) return;
        for (const auto& overlay : overlays) {
            if (overlay.owner->kind == UI_COMMAND_BAR && overlay.owner != &bar) close_commands(*overlay.owner);
        }
        bar.expanded = true;
        bar.offset = 0;
        if (navigate) command_focus(bar,true,reverse);
        dirty = true;
    }

    bool dismiss_overlay()
    {
        auto* dialog = modal_scope();
        for (auto i = overlays.rbegin(); i != overlays.rend(); ++i) {
            auto* node = i->owner;
            if (!in_scope(node,dialog)) continue;
            if (node->kind == UI_COMMAND_BAR) {
                if (!node->expanded) continue;
                close_commands(*node);
            } else if (node->kind == UI_COMBO_BOX) {
                if (!node->expanded) continue;
                node->expanded = false;
                assign_focus(node);
            } else {
                node->value = 0;
                if (node->kind == UI_DIALOG) ++dialog_revision;
                binding_user_changed(*node, UI_PROPERTY_VALUE);
            }
            dirty = true;
            return true;
        }
        return false;
    }

    bool key_gesture(unsigned key, unsigned modifiers)
    {
        auto* dialog = modal_scope();
        auto* source = focus && in_scope(focus,dialog) ? focus : dialog ? dialog : root;
        if (!source || !source->is_enabled() || !source->is_visible()) return false;
        bool matched = false;
        route_event(*source,[&](ui_node* scope, ui_event_phase phase) {
            auto gesture = scope->input_bindings.find(fleck::gesture_code(key, modifiers, phase));
            if (gesture == scope->input_bindings.end()) return false;
            const auto name = gesture->second.command;
            if (!commit_grid_edits()) {
                matched = true;
                return true;
            }
            ui_model* model = nullptr;
            auto* command = find_routed_command(*source, name, model);
            if (command) {
                matched = true;
                if (!source->action_busy() && source->allows(command)) execute_command(*source,command,model);
            }
            return true;
        });
        return matched;
    }

    struct DispatchGuard {
        bool& flag;
        bool previous;
        explicit DispatchGuard(bool& state) : flag(state), previous(std::exchange(state,true)) {}
        ~DispatchGuard() { flag = previous; }
    };

    template<class Handler> bool route_event(ui_node& source, Handler handled, bool teardown = false)
    {
        std::vector<ui_node*> route;
        auto* dialog = teardown ? nullptr : modal_scope();
        if (!teardown && !in_scope(&source,dialog)) return false;
        for (auto* current = &source; current; current = current->inheritance_parent()) {
            if (dialog && !in_scope(current,dialog)) break;
            route.push_back(current);
            if (current == dialog) break;
        }
        DispatchGuard guard(dispatching);
        try {
            for (auto it = route.rbegin(); it != route.rend(); ++it)
                if (handled(*it,UI_EVENT_PREVIEW)) return true;
            if (handled(&source,UI_EVENT_DIRECT)) return true;
            for (auto* sender : route)
                if (handled(sender,UI_EVENT_BUBBLE)) return true;
        } catch (...) { closing = true; return true; }
        return false;
    }

    bool activation_handled(ui_node& source) {
        return route_event(source,[&](ui_node* sender, ui_event_phase phase) {
            auto handler = sender->activation_handlers[phase];
            return handler.callback && handler.callback(sender,&source,phase,handler.context);
        });
    }

    // Pin the registration while user code runs. It can remove itself or
    // detach its target, including during a captured gesture.
    int send_adorner(std::shared_ptr<adorners::Entry> entry, ui_pointer_action action, int x, int y) {
        const auto* node = entry->target;
        if (!node) return 0;
        const auto inverse = affine::inverse(node->world_transform);
        if (!inverse) return 0;
        const auto point = affine::map(*inverse,x,y);
        const auto box = node->layout_cache.arranged;
        const auto scale = dpi/96.;
        int result = -1;
        try {
            result = entry->pointer(entry->callback.context,action,
                                    {(point.x-box.left)/scale,(point.y-box.top)/scale});
        } catch (...) {}
        if (result < 0) binding_app_error(this,UI_ERROR_INVALID_STATE);
        return result;
    }

    bool adorner_handled(ui_pointer_action action, int x, int y) {
        if (!captured_adorner && (!adorner_hits || adorner_hits->items.empty())) return false;
        DispatchGuard guard(dispatching);
        if (captured_adorner) {
            const auto* target = captured_adorner->target;
            if (!target || !target->accepts_input() || !in_scope(target,modal_scope()) ||
                !owns_input(target) || send_adorner(captured_adorner,action,x,y) < 0)
                release_pointer(true);
            return true;
        }
        if (captured_control || dragged_control || action == UI_POINTER_CANCEL) return false;
        // BringIntoView can repaint synchronously inside a handler. Keep this
        // event on its original hit list and let a nested paint build a new one.
        const auto hits = adorner_hits;
        for (auto it = hits->items.rbegin(); it != hits->items.rend(); ++it) {
            if (!it->contains(x,y)) continue;
            const auto entry = it->entry.lock();
            auto* node = entry ? entry->target : nullptr;
            if (!node || !node->accepts_input() || !owns_input(node) ||
                !in_scope(node,modal_scope()) || node->overflow_hidden()) continue;
            const auto* overlay = overlay_at(x,y);
            if (overlay && !in_scope(node,overlay)) continue;
            const auto handled = send_adorner(entry, action, x, y);
            if (!handled && !captured_control) continue;
            if (action == UI_POINTER_DOWN && handled > 0 && entry->target && !captured_control &&
                node->accepts_input() && owns_input(node) && in_scope(node,modal_scope()) && !closing) {
                const auto status = capture_pointer(node);
                if (status == UI_OK) {
                    captured_adorner = entry;
                    entry->captured = true;
                } else binding_app_error(this,status);
            }
            return true;
        }
        return false;
    }

    bool pointer_handled(ui_pointer_action action, int x, int y) {
        pointer_x = x;
        pointer_y = y;
        if (adorner_handled(action, x, y)) return true;
        const bool captured = captured_control != nullptr;
        auto* source = captured ? captured_control : dragged_control;
        if (action == UI_POINTER_CANCEL && !source) source = pressed_control;
        if (action == UI_POINTER_CANCEL && !source) return false;
        if (!source) {
            const auto hit = std::find_if(interactive.rbegin(),interactive.rend(),[&](auto* node) {
                return hit_allowed(node,x,y) && contains(node->input_bounds(),x,y);
            });
            if (hit != interactive.rend()) source = *hit;
        }
        if (!source) return false;
        const bool handled = route_pointer(source, action, x, y);
        // A captured gesture cannot fall through to a built-in drag or
        // activate another control, even when the handler returns false.
        return captured || captured_control || handled;
    }

    bool route_pointer(ui_node* source, ui_pointer_action action, int x, int y) {
        auto* ancestor = source;
        while (ancestor && ancestor->pointer_handlers.empty() && ancestor->pointer_commands.empty()) ancestor = ancestor->inheritance_parent();
        if (!ancestor) return false;
        return route_event(*source,[&](ui_node* sender, ui_event_phase phase) {
            auto handler = sender->pointer_handlers.find({action,phase});
            if (handler != sender->pointer_handlers.end()) {
                auto [callback,context] = handler->second;
                if (callback(sender,source,action,phase,x,y,context) ||
                    (closing && action != UI_POINTER_CANCEL && action != UI_POINTER_CAPTURE_LOST)) return true;
            }
            const auto binding = sender->pointer_commands.find({action,phase});
            if (binding == sender->pointer_commands.end()) return false;
            const auto name = binding->second;
            if (!commit_grid_edits()) return true;
            ui_model* model = nullptr;
            auto* command = find_routed_command(*sender,name,model);
            if (!command) return false;
            if (!source->action_busy() && source->allows(command)) execute_command(*source,command,model);
            return true;
        }, action == UI_POINTER_CAPTURE_LOST || (changing_capture && action == UI_POINTER_CANCEL));
    }

    void capture_notification(ui_node* source, ui_pointer_action action) {
        if (captured_adorner) {
            DispatchGuard guard(dispatching);
            auto entry = captured_adorner;
            if (action == UI_POINTER_CAPTURE_LOST) {
                entry->captured = false;
                captured_adorner.reset();
            }
            send_adorner(entry,action,pointer_x,pointer_y);
            return;
        }
        try { route_pointer(source, action, pointer_x, pointer_y); }
        catch (const std::bad_alloc&) { binding_app_error(this, UI_ERROR_OUT_OF_MEMORY); }
        catch (...) { binding_app_error(this, UI_ERROR_INVALID_STATE); }
    }

    void release_pointer(bool cancel) {
        if (!captured_control || changing_capture) return;
        changing_capture = true;
        if (cancel) {
            host_pointer_down = false;
            pointer_down_handled = true;
            capture_notification(captured_control, UI_POINTER_CANCEL);
        }
        auto* old = std::exchange(captured_control, nullptr);
#ifdef _WIN32
        // ReleaseCapture synchronously sends WM_CAPTURECHANGED. Do not
        // cancel a gesture already being released or a peer's new capture.
        if (window && GetCapture() == window) ReleaseCapture();
#elif defined(SUNFLECK_X11)
        if (display && window) { XUngrabPointer(display, CurrentTime); XFlush(display); }
#endif
        capture_notification(old, UI_POINTER_CAPTURE_LOST);
        changing_capture = false;
    }

    ui_result capture_pointer(ui_node* target) {
        if (changing_capture || !opened || closing || !target->accepts_input() ||
            !owns_input(target) || !in_scope(target, modal_scope()) ||
            dragged_control || native_dock_move || chrome_pressed != UI_DOCK_PART_COUNT ||
            hosted_window.drag || (workspace && workspace->drag.prepared)) return UI_ERROR_INVALID_STATE;
        if (captured_control == target) return UI_OK;
        changing_capture = true;
#ifdef _WIN32
        if (window && !captured_control) {
            SetCapture(window);
            if (GetCapture() != window) { changing_capture = false; return UI_ERROR_PLATFORM; }
        }
#elif defined(SUNFLECK_X11)
        if (display && window && !captured_control && XGrabPointer(display, window, False,
            PointerMotionMask | ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync,
            None, None, CurrentTime) != GrabSuccess) {
            changing_capture = false;
            return UI_ERROR_PLATFORM;
        }
#endif
        pressed_control = nullptr;
        pointer_down_handled = true;
        if (auto* old = std::exchange(captured_control, target))
            capture_notification(old, UI_POINTER_CAPTURE_LOST);
        changing_capture = false;
        if (closing || !target->accepts_input() || !owns_input(target)) release_pointer(true);
        return UI_OK;
    }

    bool end_pointer_event(int x,int y) {
        const bool suppressed = std::exchange(pointer_down_handled,false);
        if (!pointer_handled(UI_POINTER_UP,x,y) && !suppressed) return false;
        release_pointer(false);
        pressed_control = nullptr;
        cancel_drag();
        dirty = true;
        return true;
    }

    ui_node* keyboard_target() const {
        return focused || (headless && !hosted_input) ? focus : nullptr;
    }

    void notify_focus(ui_node* previous) {
        if (notifying_focus || previous == keyboard_target()) return;
        if (previous && previous->numeric) numeric_box::format(*previous, false);
        if (auto* next = keyboard_target(); next && next->numeric) numeric_box::format(*next, true);
        const auto send = [&](ui_node* source, ui_focus_action action, ui_node* other) {
            if (!source) return;
            auto* current = source;
            while (current && !current->input_handlers) current = current->inheritance_parent();
            if (!current) return;
            route_event(*source, [&](ui_node* sender, ui_event_phase phase) {
                if (!sender->input_handlers) return false;
                const auto handler = sender->input_handlers->focus[action][phase];
                return handler.callback && handler.callback(sender, source, action, phase, other, handler.context);
            });
        };
        // A lost-focus listener may redirect focus. Notify only the final
        // recipient, without recursively dispatching the same loss.
        notifying_focus = true;
        try {
            for (int hop = 0; previous != keyboard_target(); ++hop) {
                if (hop == 32) { binding_app_error(this, UI_ERROR_INVALID_STATE); break; }
                send(previous, UI_FOCUS_LOST, keyboard_target());
                auto* next = keyboard_target();
                send(next, UI_FOCUS_GAINED, previous);
                previous = next;
            }
        } catch (const std::bad_alloc&) { binding_app_error(this, UI_ERROR_OUT_OF_MEMORY); }
        notifying_focus = false;
    }

    void set_window_focus(bool value) {
        if (!value && drop_active) leave_drop(*this,*this);
        auto* previous = keyboard_target();
        focused = value;
        if (!focused) release_pointer(true);
        if (!focused) consumed_keys.reset();
        notify_focus(previous);
    }

    void assign_focus(ui_node* target) {
        auto* previous = keyboard_target();
        const bool changed=focus!=target;
        if (changed) editable_choice::leaving(focus, target);
        if (changed && focus && focus->date_picker) date_picker::leaving(focus, target);
        if (auto* bar = command_bar_of(focus); bar && bar->expanded &&
            target != bar && (!target || target->parent != bar || !target->in_overflow)) {
            bar->expanded = false;
            dirty = true;
        }
        focus = target;
#ifdef _WIN32
        if (target && target->native_control) {
            auto child = static_cast<HWND>(native_control::handle(*target));
            if (child && IsWindowVisible(child) && IsWindowEnabled(child)) SetFocus(child);
        } else if (target && window && !native_controls.empty() && native_control::find(native_controls,GetFocus())) {
            SetFocus(window);
        }
        if (changed && focused) accessibility::focus_changed(accessibility_window,target ? target->debug_id : 0);
#endif
        if (target)
            if (auto* scope = target->focus_scope()) scope->logical_focus_id = target->debug_id;
        notify_focus(previous);
    }

    bool select_grid_row(ui_node& grid, const ui_node& row, bool activate)
    {
        if (!grid.table || !row.collection_item_id) return true;
        const auto id = row.collection_item_id;
        ui_result status = UI_OK;
        if (!grid.table->multiple) {
            status = ui_data_grid_set_selected_items(&grid, &id, 1);
        } else {
            // In a multi-select grid arrows move the cursor. Only an explicit
            // activation toggles membership and writes the bound collection.
            if (activate) {
                const auto& selected = grid.table->selected_rows;
                std::vector<uint64_t> ids;
                for (auto current : selected) if (current != id) ids.push_back(current);
                if (!selected.contains(id)) ids.push_back(id);
                status = ui_data_grid_set_selected_items(&grid, ids.data(), static_cast<uint32_t>(ids.size()));
            }
            if (status == UI_OK) grid.selected_identity = id;
        }
        if (status != UI_OK) binding_app_error(this, status);
        return status == UI_OK;
    }

    void activate_node(ui_node& node, std::optional<int> pointer_column_x = std::nullopt)
    {
        if (!in_scope(&node,modal_scope())) return;
        if (!node.is_enabled() || !node.is_visible() || node.action_busy() || activation_handled(node)) { return; }
        if (!node.is_enabled() || !node.is_visible() || closing) return;
        if (node.date_picker && (node.kind == UI_BUTTON || node.kind == UI_TOGGLE_BUTTON)) {
            // Updating the month can disable the pressed day or navigation
            // button. Keep focus on the editor throughout that update.
            auto* input = date_picker::editor(node);
            assign_focus(input);
            reset_caret();
            bool confirmed = false;
            binding_app_error(this, date_picker::activate(node, confirmed));
            if (confirmed) invoke(*input, 0);
            return;
        }
        if (node.kind == UI_COMMAND_BAR) {
            if (node.expanded) close_commands(node);
            else open_commands(node,keyboard_focus);
            return;
        }
        if (node.in_overflow && node.parent && node.parent->kind == UI_COMMAND_BAR) close_commands(*node.parent);
        if (node.kind == UI_COMBO_BOX) {
            node.expanded = !node.expanded;
            dirty = true;
        } else if (is_list_item_or_row(node.kind) || node.kind == UI_TAB_ITEM) {
            if (node.parent) {
                auto& parent = *node.item_owner();
                if (parent.editable_choice && parent.kind == UI_LIST_VIEW) {
                    if (auto* editor = editable_choice::activate(parent, node.collection_item_id)) {
                        assign_focus(editor);
                        reset_caret();
                        invoke(*editor, 0);
                    }
                    return;
                }
                const auto& rows = parent.item_panel().children;
                const auto item = std::find(rows.begin(), rows.end(), &node);
                if (item == rows.end()) return;
                const auto index = parent.first_realized + static_cast<unsigned>(item - rows.begin());
                invoke(parent, index, [&] {
                    if (!select_grid_row(parent, node, true)) return false;
                    parent.expanded = false;
                    if (parent.kind == UI_COMBO_BOX) assign_focus(&parent);
                    if (!parent.table || node.kind != UI_DATA_GRID_ROW || !node.local_data_context) return true;
                    auto& table = *parent.table;
                    const auto hit_column = pointer_column_x ? table.column_at(*pointer_column_x,dpi/96.) : UINT32_MAX;
                    for (uint32_t slot = 0; slot < table.visible; ++slot) {
                        const auto i = table.logical_column(slot);
                        const auto& column = table.columns[i];
                        const bool hit = !pointer_column_x || hit_column == i;
                        if (column.width > 0 && hit && (column.edit_template || !column.edit_templates.empty())) {
                            requested_edit_row = node.debug_id;
                            requested_edit_column = i;
                            break;
                        }
                    }
                    return true;
                });
            }
        } else if (node.kind == UI_TREE_ITEM) {
            auto* tree = &node;
            while (tree->parent && tree->kind != UI_TREE_VIEW) {
                tree = tree->parent;
            }
            const auto clear_selection = [](auto&& self, ui_node& item) -> void {
                item.tree_selected = false;
                for (auto* child : item.children) {
                    self(self, *child);
                }
            };
            const bool expand = node.item_count() > 0 && !node.expanded;
            invoke(node, expand, [&] {
                clear_selection(clear_selection, *tree);
                node.tree_selected = true;
                node.expanded = expand;
                if (node.items_source) queue_items_refresh(node);
                return true;
            });
        } else if (node.kind == UI_SPIN_BOX) {
            invoke(node, node.step_value(1));
        } else if (node.kind == UI_CHECK_BOX) {
            bool cycle_mixed = node.three_state;
            // A Boolean source cannot round-trip indeterminate. Integer
            // bindings and unbound three-state controls can represent 0/1/2.
            if (cycle_mixed) {
                for (const auto& binding : node.bindings) {
                    if (binding.property != UI_PROPERTY_VALUE || !binding.model ||
                        (binding.mode != UI_BIND_TWO_WAY && binding.mode != UI_BIND_ONE_WAY_TO_SOURCE)) continue;
                    const auto source = binding.model->properties.find(binding.path);
                    if (source != binding.model->properties.end() && source->second.kind == UI_VALUE_BOOL) cycle_mixed = false;
                }
            }
            invoke(node, cycle_mixed ? (node.value + 1) % 3 : node.value != 1);
        } else if (!is_editor(node.kind) && node.kind != UI_SPLIT_VIEW) {
            invoke(node, node.kind == UI_RADIO_BUTTON ? 1 : node.kind == UI_EXPANDER ? !node.expanded : !node.value);
        }
    }

    static bool contains(layout::Rect area, int x, int y)
    {
        return x >= area.left && x < area.right && y >= area.top && y < area.bottom;
    }

    void reset_caret()
    {
        caret_visible = true;
        if (focus) focus->hosted_editor.reveal=true;
        dirty = true;
        hosted_caret_tick = std::chrono::steady_clock::now();
#if defined(SUNFLECK_X11)
        animation_tick = std::chrono::steady_clock::now();
        last_animation_tick = -1;
#endif
    }

    static bool low_surrogate(wchar_t character)
    {
        return character >= 0xdc00 && character <= 0xdfff;
    }

    static std::size_t next_character(const ui_node& node, std::size_t position)
    {
#ifdef _WIN32
        const auto font = text_format::effective(node);
        TextFormatScope font_scope(font);
        const auto stops = editor_clusters(node.text, position);
        const auto next = std::upper_bound(stops.begin(),stops.end(),position);
        return next == stops.end() ? node.text.size() : *next;
#else
        if (position < node.text.size()) ++position;
        while (position < node.text.size() && !editor_boundary(node.text, position)) ++position;
        return position;
#endif
    }

    static std::size_t previous_character(const ui_node& node, std::size_t position)
    {
#ifdef _WIN32
        const auto font = text_format::effective(node);
        TextFormatScope font_scope(font);
        const auto stops = editor_clusters(node.text, position);
        const auto previous = std::lower_bound(stops.begin(),stops.end(),position);
        return previous == stops.begin() ? 0 : *std::prev(previous);
#else
        if (position) --position;
        while (position && !editor_boundary(node.text, position)) --position;
        return position;
#endif
    }

    ui_node* overlay_at(int x, int y) const
    {
        for (auto it = overlays.rbegin(); it != overlays.rend(); ++it) {
            if (it->owner->kind == UI_COMMAND_BAR && !it->owner->expanded) continue;
            if (it->owner->accepts_input() && contains(it->bounds, x, y)) { return it->owner; }
        }
        return nullptr;
    }

    uint64_t debug_hit(int x, int y, layout::Rect* bounds = nullptr) const
    {
        if (x < 0 || y < 0 || x >= width || y >= height) { return 0; }
        const auto* overlay = overlay_at(x, y);
        if (!overlay && workspace) {
            const auto view = workspace->views.find(dock_window);
            if (view != workspace->views.end()) {
                for (auto hit = view->second.hits.rbegin(); hit != view->second.hits.rend(); ++hit) {
                    if (!contains(hit->bounds, x, y)) { continue; }
                    if (hit->part == UI_DOCK_PART_SPLITTER && workspace->host) {
                        if (bounds) { *bounds = hit->bounds; }
                        return workspace->host->debug_id;
                    }
                    if (hit->item.empty()) { continue; }
                    const auto item = std::find_if(workspace->items.begin(), workspace->items.end(),
                        [&](const auto& entry) { return entry->id == hit->item; });
                    if (item != workspace->items.end()) {
                        if (bounds) { *bounds = hit->bounds; }
                        return (*item)->content->debug_id;
                    }
                }
            }
        }
        for (auto it = debug_paint_order.rbegin(); it != debug_paint_order.rend(); ++it) {
            const auto* node = *it;
            if (!node->debug_id || !contains(node->visible, x, y) || !geometry_hit(node,x,y)) { continue; }
            if (!overlay) {
                if (bounds) { *bounds = node->visible; }
                return node->debug_id;
            }
            for (auto* ancestor = node; ancestor; ancestor = ancestor->parent) {
                if (ancestor == overlay) {
                    if (bounds) { *bounds = node->visible; }
                    return node->debug_id;
                }
            }
        }
        if (!overlay) { return 0; }
        if (bounds) { *bounds = overlay->visible; }
        return overlay->debug_id;
    }

    void update_debug_hover(int x, int y)
    {
        layout::Rect bounds{};
        const auto hit = debug_hit(x, y, &bounds);
        if (std::exchange(debug_hover, hit) != hit || bounds.left != debug_hover_bounds.left ||
            bounds.top != debug_hover_bounds.top || bounds.right != debug_hover_bounds.right ||
            bounds.bottom != debug_hover_bounds.bottom) { dirty = true; }
        debug_hover_bounds = bounds;
    }

    static ui_point layout_point(const ui_node& node,int x,int y)
    {
        const auto inverse = affine::inverse(node.world_transform);
        return inverse ? affine::map(*inverse,x,y) : ui_point{};
    }

    static bool geometry_hit(const ui_node* node,int x,int y)
    {
        for (auto* ancestor = node; ancestor; ancestor = ancestor->parent) {
            if (ancestor->kind == UI_COMMAND_BAR && ancestor != node && node->in_overflow) break;
            if (affine::trivial(ancestor->world_transform) || (ancestor != node && !ancestor->clip_to_bounds)) continue;
            auto inverse = affine::inverse(ancestor->world_transform);
            if (!inverse) return false;
            auto p = affine::map(*inverse,x+0.5,y+0.5);
            const auto& b = ancestor == node && node->kind == UI_EXPANDER ? node->expander_header_hit : ancestor->local_hit;
            if (p.x < b.left || p.y < b.top || p.x >= b.right || p.y >= b.bottom) return false;
        }
        return true;
    }

    bool hit_allowed(const ui_node* node, int x, int y) const
    {
        if (!node->accepts_input() || node->overflow_hidden()) { return false; }
        if (rendered_dialog_revision != dialog_revision && !in_scope(node,modal_scope())) return false;
        if (!geometry_hit(node,x,y)) return false;
        const auto* overlay = overlay_at(x, y);
        if (!overlay) { return true; }
        for (auto* ancestor = node; ancestor; ancestor = ancestor->parent) {
            if (ancestor == overlay) { return true; }
        }
        return false;
    }

    bool scroll_hit(const ui_node& node, int x, int y) const {
        if (node.kind == UI_COMMAND_BAR) return node.expanded && overlay_at(x,y) == &node;
        return hit_allowed(&node,x,y) && contains(node.visible,x,y);
    }

    bool owns_input(const ui_node* node) const
    {
        if (node->window_owner && node->window_owner != active_session) { return false; }
        for (auto* ancestor = node; ancestor; ancestor = ancestor->parent) {
            if (workspace) {
                for (const auto& item : workspace->items) {
                    if (item->content != ancestor) { continue; }
                    const auto& place = workspace->layout.placements.at(item->id);
                    return place.state == UI_DOCK_FLOATING
                        ? docking::window_of(workspace->layout, place.group) == dock_window
                        : dock_window == 0;
                }
            }
            if (ancestor == root) { return true; }
        }
        return false;
    }

    void click(int x, int y)
    {
        if (workspace && (workspace->drag.prepared || (!overlay_at(x, y) && docking::consumes(*workspace, dock_window, x, y)))) {
            for (const auto& node : nodes) {
                if (!owns_input(node.get())) { continue; }
                if (node->kind == UI_COMBO_BOX && node->expanded) { node->expanded = false; dirty = true; }
            }
            docking::pointer(*workspace, dock_window, UI_POINTER_UP, x, y); return;
        }
        if (std::exchange(keyboard_focus, false)) {
            dirty = true;
        }
        if (!root) {
            const auto rect = button();
            if (contains({rect.left, rect.top, rect.right, rect.bottom}, x, y)) {
                activate();
            }
            return;
        }
        for (auto it = scrollable.rbegin(); it != scrollable.rend(); ++it) {
            auto& node = **it;
            const bool horizontal = contains(node.horizontal_bar, x, y);
            if (scroll_hit(node,x,y) && (horizontal || contains(node.scrollbar, x, y))) {
                if (horizontal) {
                    const auto bar = node.horizontal_bar;
                    node.horizontal_offset = (x-bar.left)*node.horizontal_limit/std::max(1,bar.right-bar.left-1);
                } else {
                    const auto bar = node.scrollbar;
                    node.offset = (y-bar.top)*node.scroll_limit/std::max(1,bar.bottom-bar.top-1);
                }
                if (node.scroll_state) node.scroll_state->origin |= UI_SCROLL_USER;
                dirty = true;
                return;
            }
        }
        ui_node* target = nullptr;
        for (auto it = interactive.rbegin(); it != interactive.rend(); ++it) {
            if (hit_allowed(*it, x, y) && contains((*it)->input_bounds(), x, y)) {
                target = *it;
                break;
            }
        }
        for (const auto& node : nodes) {
            if (!owns_input(node.get())) { continue; }
            if (node->kind == UI_COMBO_BOX && node->expanded &&
                target != node.get() && (!target || target->item_owner() != node.get())) {
                node->expanded = false;
                dirty = true;
            }
        }
        if (target) {
            auto& node = *target;
            if (node.kind == UI_LABEL && node.anchor) {
                if (!owns_input(node.anchor) || !node.anchor->is_visible() || !node.anchor->is_enabled() || !in_scope(node.anchor,modal_scope())) return;
                assign_focus(node.anchor);
                reset_caret();
                return;
            }
            assign_focus(&node);
            if (!owns_input(&node)) return;
            reset_caret();
            if (is_editor(node.kind) || node.text_selectable) {
                const auto font = text_format::effective(node);
                TextFormatScope font_scope(font);
                const auto point = layout_point(node,x,y);
                const auto* nearest=text_navigation::nearest(node.text_stops,int(std::round(point.x)),int(std::round(point.y)),text_line_height(dpi));
                node.caret = nearest ? nearest->index : node.display_text().size();
                node.caret_trailing=nearest && nearest->trailing;
                node.clear_selection();
                node.pending_surrogate = 0;
            } else if (node.kind == UI_SPIN_BOX) {
                const int third = (node.bounds.right - node.bounds.left) / 3;
                if (x >= node.bounds.left + third && x < node.bounds.right - third) return;
                const int delta = x >= node.bounds.right - third ? 1 : -1;
                invoke(node, node.step_value(delta));
            } else if (node.kind == UI_SLIDER) {
                update_drag_value(node, x, y);
            } else {
                activate_node(node, x);
            }
        }
    }

    bool over_clear_button(const ui_node& node, int x, int y) const
    {
        if (node.read_only || !node.is_clear_button_enabled || node.text.empty() || node.hosted_editor.composing ||
            !node.is_enabled() || !node.is_visible() || !contains(node.visible, x, y)) return false;
        const auto point = layout_point(node, x, y);
        return contains(node.clear_button_hit, int(std::floor(point.x)), int(std::floor(point.y)));
    }

    void update_drag_value(ui_node& node, int x, int y)
    {
        if (node.clearing_text) return;
        if (node.table && node.table->cell_selection && node.table->cell_selection->dragging) {
            binding_app_error(this, extend_grid_drag(node, x, y, dpi));
            return;
        }
        if (node.table && node.table->resizing_column>=0) {
            auto& table=*node.table;
            auto width=std::clamp(table.resize_width+(x-table.resize_origin)*96.0/dpi,16.0,visual_layout::maximum_extent);
            (void)ui_data_grid_set_column_width(&node,static_cast<uint32_t>(table.resizing_column),width);
            return;
        }
        if (is_editor(node.kind) || node.text_selectable) {
            const auto font = text_format::effective(node);
            TextFormatScope font_scope(font);
            const auto point = layout_point(node,x,y);
            if (const auto* stop=text_navigation::nearest(node.text_stops,int(std::round(point.x)),int(std::round(point.y)),text_line_height(dpi))) {
                node.caret=stop->index; node.caret_trailing=stop->trailing; node.select_all=false; node.caret_column.reset();
                reset_caret();
            }
            return;
        }

        if (node.kind == UI_DOCUMENT_VIEW && node.document && node.document->selecting) {
            document::pointer(node, 1, x, y); dirty = true; return;
        }
        if (node.kind == UI_SCROLL_VIEW || node.kind == UI_LIST_VIEW ||
            node.kind == UI_TREE_VIEW || node.kind == UI_DATA_GRID || node.kind == UI_DOCUMENT_VIEW) {
            const bool horizontal = node.dragging_horizontal;
            const auto bar = horizontal ? node.horizontal_bar : node.scrollbar;
            const auto thumb = horizontal ? node.horizontal_thumb : node.scrollbar_thumb;
            const int start = horizontal ? bar.left : bar.top;
            const int end = horizontal ? bar.right : bar.bottom;
            const int thumb_start = horizontal ? thumb.left : thumb.top;
            const int thumb_end = horizontal ? thumb.right : thumb.bottom;
            const int travel = end-start-(thumb_end-thumb_start);
            if (travel > 0) {
                const int position = std::clamp((horizontal ? x : y)-start-scrollbar_grab_offset,0,travel);
                if (position == thumb_start-start && position != 0 && position != travel) return;
                const double next = position*(horizontal ? node.horizontal_limit : node.scroll_limit)/travel;
                double& offset = horizontal ? node.horizontal_offset : node.offset;
                if (offset != next) {
                    offset = next;
                    if (node.scroll_state) node.scroll_state->origin |= UI_SCROLL_USER;
                    dirty = true;
                }
            }
            return;
        }
        const int padding = node.kind == UI_SLIDER ? slider_padding(theme_shape, gallery_style, dpi, node.height >= 0,
            node.bounds.right-node.bounds.left, node.bounds.bottom-node.bounds.top) : 0;
        const int left = node.bounds.left + padding;
        const int extent = std::max(1, node.bounds.right - padding - left);
        const auto offset = std::clamp<int64_t>(int64_t(x) - left, 0, extent);
        if (node.kind == UI_SLIDER) {
            const auto raw = std::lerp(node.minimum, node.maximum, double(offset) / extent);
            const auto steps = (raw - node.minimum) / node.small_change;
            const auto snapped = std::fma(std::round(steps), node.small_change, node.minimum);
            const bool explicit_step = node.local_properties.test(UI_PROPERTY_SMALL_CHANGE) ||
                node.property_slots.contains(UI_PROPERTY_SMALL_CHANGE);
            const double next = !explicit_step || !std::isfinite(snapped) || offset == extent
                ? raw : std::clamp(snapped, node.minimum, node.maximum);
            if (next != node.slider_value) invoke(node, next);
            return;
        }
        const auto span = int64_t(node.maximum - node.minimum);
        const auto raw = offset * span / extent;
        const auto value = node.minimum + raw;
        if (value != node.value) {
            invoke(node, value);
        }
    }

    bool begin_grid_drag(ui_node* hit, int x, int y, bool extend)
    {
        // Writable text columns use an inline editor even before editing.
        // Select on the first press and leave a second press to the editor.
        auto* row = hit;
        if (is_editor(row->kind) && !row->grid_cell_editor) {
            while (row && row->kind != UI_DATA_GRID_ROW && row->kind != UI_DATA_GRID) row = row->parent;
        }
        auto* grid = row && row->kind == UI_DATA_GRID_ROW ? row->item_owner() : nullptr;
        if (!grid || !grid->table || !grid->table->cell_selection) return false;
        auto& selection = *grid->table->cell_selection;
        const auto column = grid->table->column_at(layout_point(*grid,x,y).x,dpi/96.);
        if (hit != row && !extend && selection.range.active_identity == row->collection_item_id &&
            selection.range.active_column == column) return false;
        // Scrolling can recycle the row before button-up. Keep focus and the
        // gesture on the grid and address the row only by its identity.
        pressed_control = nullptr;
        if (column == UINT32_MAX) return true;
        auto status = ui_data_grid_select_cell(grid,row->collection_item_id,column,extend);
        if (status != UI_OK) { binding_app_error(this,status); return true; }
        dragged_control = grid;
        selection.dragging = grid->dragging = true;
        assign_focus(grid);
        dirty = true;
        return true;
    }

    void begin_drag(int x, int y, bool extend_cells = false)
    {
        dismiss_commands(x,y);
        pointer_down_handled = pointer_handled(UI_POINTER_DOWN,x,y);
        if (pointer_down_handled) { pressed_control = nullptr; dirty = true; return; }
        if (workspace && !overlay_at(x, y) && docking::pointer(*workspace, dock_window, UI_POINTER_DOWN, x, y)) { return; }
        if (std::exchange(keyboard_focus, false)) {
            dirty = true;
        }
        cancel_drag();
        for (auto it = scrollable.rbegin(); it != scrollable.rend(); ++it) {
            auto& node = **it;
            if (node.table && !node.table->expanders.empty() && hit_allowed(&node,x,y)) {
                for (const auto& [box, id] : node.table->expanders) {
                    if (!contains(box,x,y)) continue;
                    binding_app_error(this, ui_data_grid_set_row_expanded(&node, id, node.table->collapsed.contains(id)));
                    pressed_control = nullptr;
                    return;
                }
            }
            if (node.table && contains(node.table->header,x,y) && hit_allowed(&node,x,y)) {
                auto& table=*node.table;
                bool resizing = false;
                const auto i = table.column_at(x,dpi/96.,4*dpi/96.,&resizing);
                if (i != UINT32_MAX) {
                    if (resizing) {
                        table.resizing_column=static_cast<int>(i);
                        table.resize_origin=x;
                        table.resize_width=table.columns[i].width;
                        dragged_control=&node;
                        node.dragging=true;
                        return;
                    }
                    if (!table.provider && !table.columns[i].path.empty()) binding_app_error(this,ui_data_grid_sort_column(&node,i,table.sort_path==table.columns[i].path && !table.descending));
                    return;
                }
            }
            const bool horizontal = contains(node.horizontal_bar, x, y);
            if (scroll_hit(node,x,y) && (horizontal || contains(node.scrollbar, x, y))) {
                const auto thumb = horizontal ? node.horizontal_thumb : node.scrollbar_thumb;
                if (contains(thumb, x, y)) {
                    node.dragging_horizontal = horizontal;
                    dragged_control = &node;
                    node.dragging = true;
                    scrollbar_grab_offset = horizontal ? x-thumb.left : y-thumb.top;
                    dirty = true;
                }
                return;
            }
        }
        const auto hit = std::find_if(interactive.rbegin(), interactive.rend(), [&](const ui_node* node) {
            return hit_allowed(node, x, y) && contains(node->input_bounds(), x, y);
        });
        if (hit != interactive.rend() && begin_grid_drag(*hit,x,y,extend_cells)) return;
        if (hit != interactive.rend() && (is_editor((*hit)->kind) || (*hit)->text_selectable)) {
            auto* node=*hit;
            if (over_clear_button(*node, x, y)) {
                dragged_control = node;
                node->clearing_text = node->dragging = true;
                dirty = true;
                return;
            }
            const auto anchor=node->selection_anchor.value_or(node->caret);
            const bool anchor_trailing=node->selection_anchor ? node->anchor_trailing : node->caret_trailing;
            bool extend=false;
#ifdef _WIN32
            extend=GetKeyState(VK_SHIFT)<0;
#endif
            click(x,y);
            if (focus != node || !owns_input(node)) return;
            node->selection_anchor=extend?anchor:node->caret;
            node->anchor_trailing=extend?anchor_trailing:node->caret_trailing;
            dragged_control=node; node->dragging=true; return;
        }
        if (hit != interactive.rend() && (*hit)->kind == UI_DOCUMENT_VIEW) {
            auto* document_node = *hit;
            dragged_control = document_node;
            assign_focus(document_node);
            if (dragged_control != document_node || !owns_input(document_node)) return;
            document_node->dragging = true;
            document::pointer(*document_node, 0, x, y); dirty = true; return;
        }
        if (hit == interactive.rend() || ((*hit)->kind != UI_SLIDER && (*hit)->kind != UI_SPLIT_VIEW)) {
            return;
        }
        dragged_control = *hit;
        dragged_control->dragging = true;
        dirty = true;
        if (dragged_control->kind == UI_SLIDER) {
            click(x, y);
        } else {
            assign_focus(dragged_control);
        }
    }

    static void end_drag(ui_node& node)
    {
        node.dragging = node.clearing_text = false;
        if (node.table) node.table->resizing_column = -1;
        if (node.table && node.table->cell_selection) node.table->cell_selection->dragging = false;
        if (node.kind == UI_DOCUMENT_VIEW) document::pointer(node,3,0,0);
    }

    void cancel_drag()
    {
        if (workspace && (!workspace->drag.window_move || workspace->drag.window == dock_window)) {
            docking::cancel(*workspace);
        }
        if (auto* node = std::exchange(dragged_control, nullptr)) {
            end_drag(*node);
            dirty = true;
        }
    }

    void cancel_pointer(int x, int y)
    {
        pointer_x = x;
        pointer_y = y;
        release_pointer(true);
        if (pressed_control || dragged_control) {
            pointer_handled(UI_POINTER_CANCEL, x, y);
            pointer_down_handled = true;
            dirty = true;
        }
        host_pointer_down = false;
        pressed_control = nullptr;
        cancel_drag();
    }

    void finish_drag(int x, int y)
    {
        if (auto* node = dragged_control) {
            if (node->clearing_text) {
                cancel_drag();
                if (!hit_allowed(node, x, y) || !over_clear_button(*node, x, y)) return;
                assign_focus(node);
                edit_range(*node,0,node->text.size(),{});
                return;
            }
            if(node->kind == UI_DOCUMENT_VIEW && node->document && node->document->selecting) {
                document::pointer(*node,2,x,y); cancel_drag(); return;
            }
            if (node->table && node->table->cell_selection && node->table->cell_selection->dragging) {
                update_drag_value(*node, x, y);
                cancel_drag();
                return;
            }
            cancel_drag();
            update_drag_value(*node, x, y);
            // A single click on selectable cell text should still select the ListView row.
            // A text drag belongs to the TextBlock and must not replace the selection.
            if (node->text_selectable && node->selection_anchor == node->caret && contains(node->visible,x,y)) {
                for (auto* owner = node->parent; owner; owner = owner->parent) {
                    if (owner->kind == UI_LIST_ITEM && owner->parent && owner->parent->kind == UI_LIST_VIEW) {
                        activate_node(*owner, x);
                        break;
                    }
                    if (is_interactive(owner->kind)) break;
                }
            }
        }
    }

    void move_directional_focus(int step, bool vertical)
    {
        const auto origin = focus->visible;
        const double cx = (origin.left + double(origin.right)) / 2, cy = (origin.top + double(origin.bottom)) / 2;
        ui_node* nearest = nullptr;
        double best = std::numeric_limits<double>::infinity();
        for (auto* candidate : interactive) {
            const auto rect = candidate->visible;
            if (candidate == focus || candidate->text_selectable || !candidate->is_tab_stop || !candidate->is_enabled() ||
                !candidate->is_visible() || rect.left >= rect.right || rect.top >= rect.bottom) continue;
            const double dx = (rect.left + double(rect.right)) / 2 - cx, dy = (rect.top + double(rect.bottom)) / 2 - cy;
            const double forward = vertical ? dy : dx, side = vertical ? dx : dy;
            if (step * forward <= 0) continue;
            const double distance = forward * forward + 4 * side * side;
            if (distance < best) { nearest = candidate; best = distance; }
        }
        if (nearest) {
            assign_focus(nearest);
            keyboard_focus = true;
            reset_caret();
        }
    }

    void key(bool tab, bool reverse, int adjustment, bool directional = false, bool vertical = false)
    {
        if (!root) {
            if (!tab && !adjustment) {
                activate();
            }
            return;
        }
        const auto* dialog = modal_scope();
        if (tab && !interactive.empty()) {
            auto stops = interactive;
            std::erase_if(stops, [dialog](const ui_node* node) { return node->in_overflow || node->text_selectable || !node->is_tab_stop || !node->is_enabled() || !node->is_visible() || !in_scope(node,dialog); });
            // A bar is a single Tab stop. Arrows traverse its commands.
            auto* current = focus;
            if (auto* bar = command_bar_of(focus)) {
                if (bar->expanded) close_commands(*bar);
                const auto it = std::find_if(stops.begin(),stops.end(),[&](auto* item){return command_bar_of(item)==bar;});
                if (it != stops.end()) current = *it;
            }
            stops.erase(std::unique(stops.begin(),stops.end(),[](auto* a,auto* b) {
                return command_bar_of(a) && command_bar_of(a)==command_bar_of(b);
            }),stops.end());
            if (stops.empty()) return;
            std::stable_sort(stops.begin(), stops.end(), [](const ui_node* a, const ui_node* b) { return a->tab_index < b->tab_index; });
            keyboard_focus = true;
            auto next = std::find(stops.begin(), stops.end(), current);
            if (reverse) {
                assign_focus(next == stops.begin() || next == stops.end()
                    ? stops.back() : *std::prev(next));
            } else {
                assign_focus(next == stops.end() || ++next == stops.end()
                    ? stops.front() : *next);
            }
            reset_caret();
        } else if (adjustment && command_bar_of(focus) && in_scope(focus,dialog)) {
            auto& bar = *command_bar_of(focus);
            if (vertical && focus == &bar && !bar.expanded) open_commands(bar,true,adjustment<0);
            else if (!vertical && bar.expanded) close_commands(bar);
            else command_focus(bar,bar.expanded,adjustment<0);
        } else if (!tab && focus && in_scope(focus,dialog) &&
                   std::find(interactive.begin(), interactive.end(), focus) != interactive.end()) {
            if (focus->kind == UI_DOCUMENT_VIEW && adjustment) {
                focus->offset = std::clamp(focus->offset + adjustment * 12, 0.0, focus->scroll_limit); dirty = true;
            } else if ((focus->kind == UI_SLIDER || focus->kind == UI_SPIN_BOX ||
                 focus->kind == UI_SPLIT_VIEW) && adjustment) {
                // Keep the original five-unit arrow step only for sliders without an explicit SmallChange.
                ui_property_source source = UI_PROPERTY_SOURCE_DEFAULT;
                const bool explicit_step = focus->kind == UI_SLIDER &&
                    ui_node_get_property_source(focus, UI_PROPERTY_SMALL_CHANGE, &source) == UI_OK &&
                    source != UI_PROPERTY_SOURCE_DEFAULT;
                const int delta = focus->kind == UI_SPIN_BOX || explicit_step ? adjustment / 5 : adjustment;
                invoke(*focus, focus->step_value(delta));
            } else if (adjustment && (focus->kind == UI_COMBO_BOX || focus->kind == UI_TAB_ITEM ||
                                      is_list_item_or_row(focus->kind))) {
                auto* selection = focus->kind == UI_COMBO_BOX ? focus : focus->item_owner();
                if (!selection || selection->item_panel().children.empty()) return;
                const auto& rows = selection->item_panel().children;
                const bool virtual_list = selection->items_source &&
                    (selection->kind == UI_LIST_VIEW || selection->kind == UI_DATA_GRID);
                int64_t current = selection->value;
                if (virtual_list) {
                    // Focus can enter a scrolled viewport by Tab without changing
                    // the selection. The realized row, not Value, is our origin.
                    const auto it = std::find(rows.begin(), rows.end(), focus);
                    if (it == rows.end()) return;
                    current = it - rows.begin();
                }
                const int64_t stride = vertical ? selection->items_columns : 1;
                const int64_t step = adjustment > 0 ? stride : -stride;
                for (auto next = current + step; next >= 0 && next < int64_t(rows.size()); next += step) {
                    auto* row = rows[static_cast<size_t>(next)];
                    if (!row->is_visible() || !row->is_enabled()) continue;
                    const auto index = selection->first_realized + static_cast<unsigned>(next);
                    invoke(*selection, index, [&] {
                        if (!select_grid_row(*selection, *row, false)) return false;
                        if (virtual_list) {
                            selection->reveal_index = index;
                            if (selection->scroll_state) selection->scroll_state->origin |= UI_SCROLL_USER;
                        }
                        if (focus != selection) assign_focus(row);
                        keyboard_focus = true;
                        return true;
                    });
                    break;
                }
            } else if (directional && !is_editor(focus->kind)) {
                move_directional_focus(adjustment, vertical);
            } else if (!adjustment) {
                activate_node(*focus);
            }
        }
    }

    void hover(int x, int y)
    {
        if (workspace) {
            const bool overlay = overlay_at(x, y) && !workspace->drag.prepared;
            if (docking::pointer(*workspace, dock_window, UI_POINTER_MOVE, overlay ? -1 : x, overlay ? -1 : y) && !overlay) { return; }
        }
        const auto hit = std::find_if(interactive.rbegin(), interactive.rend(), [&](const ui_node* node) {
            return hit_allowed(node, x, y) && contains(node->input_bounds(), x, y);
        });
        auto* next = hit == interactive.rend() ? nullptr : *hit;
        dirty = dirty || hovered_control != next;
        hovered_control = next;
        for (const auto& node : nodes) {
            if (!owns_input(node.get())) { continue; }
            if (node->kind == UI_TOOLTIP && node->anchor) {
                const unsigned visible = contains(node->anchor->visible, x, y);
                dirty = dirty || node->value != visible;
                node->value = visible;
            }
        }
    }

    void context_menu(int x, int y)
    {
        for (const auto& node : nodes) {
            if (!owns_input(node.get())) { continue; }
            if (node->kind == UI_CONTEXT_MENU && node->anchor) {
                const unsigned visible = contains(node->anchor->visible, x, y);
                dirty = dirty || node->value != visible;
                node->value = visible;
            }
        }
    }

    bool allows_line_breaks(const ui_node& editor) const
    {
        return editor.accepts_return && binding_allows_line_breaks(editor) && (!editor.text_source ||
            std::none_of(nodes.begin(), nodes.end(), [&](const auto& node) {
                return node->text_source == editor.text_source &&
                    is_editor(node->kind) && !node->accepts_return;
            }));
    }

    void replace_node_text(ui_node& node, const std::wstring& value)
    {
        if (node.text != value) node.text_history.reset();
        node.text.assign(value);
        node.text_stops.clear();
        node.caret_trailing=false;
        node.caret = node.text.size();
        node.clear_selection();
        node.pending_surrogate = 0;
        if (focus == &node) {
            reset_caret();
        } else {
            dirty = true;
        }
        binding_app_dirty(this);
    }

    void update_text_source(ui_text_source& source, const std::wstring& value, ui_node* origin = nullptr)
    {
        if (source.value == value) {
            return;
        }
        source.value.assign(value);
        binding_text_source_changed(source);
        bool affected = false;
        for (const auto& node : nodes) {
            if (node->text_source == &source) {
                affected = true;
                properties::capture(*node, UI_PROPERTY_TEXT);
                if (node.get() != origin && is_editor(node->kind)) {
                    replace_node_text(*node, source.value);
                }
                dirty = true;
            }
        }
        if (affected) { binding_app_dirty(this); }
    }

    void publish_editor_text(ui_node& node)
    {
        node.text_stops.clear();
        node.caret_column.reset();
        if (node.editable_choice) binding_app_error(this, editable_choice::typed(node));
        if (node.date_picker) binding_app_error(this, date_picker::typed(node));
        binding_user_changed(node, UI_PROPERTY_TEXT);
        if (node.text_source) {
            update_text_source(*node.text_source, node.text, &node);
        }
    }

    static text_editing::Selection edit_selection(const ui_node& node)
    {
        const auto [first,last] = node.selection();
        return {first,last,first != last && node.caret == first};
    }

    // MaxLength and public selections use UTF-16 even when wchar_t is 32 bits.
    // Keep the suffix after the replaced range and never split a shaped cluster.
    static size_t fitting_prefix(const ui_node& node, size_t first, size_t last, std::wstring_view input)
    {
        if (!node.max_length || input.empty()) return input.size();
        const auto text = std::wstring_view(node.text);
        const auto suffix = text.substr(last);
        const size_t kept = size_t(hosted_text::utf16_offset(text,first)) +
            hosted_text::utf16_offset(suffix,suffix.size());
        if (kept >= node.max_length) return 0;
        const auto room = node.max_length - kept;
        if (hosted_text::utf16_offset(input,input.size()) <= room) return input.size();
#ifdef _WIN32
        const auto font = text_format::effective(node);
        TextFormatScope font_scope(font);
        const auto stops = editor_clusters(input,room);
        const auto end = std::upper_bound(stops.begin(),stops.end(),room);
        return end == stops.begin() ? 0 : *std::prev(end);
#else
        size_t count = 0, offset = 0;
        while (offset < input.size()) {
            count += uint32_t(input[offset]) > 0xffff ? 2 : 1;
            if (count > room) break;
            ++offset;
        }
        while (offset && !editor_boundary(input,offset)) --offset;
        return offset;
#endif
    }

    void finish_edit(ui_node& node, text_editing::Selection selection, bool changed)
    {
        node.set_text_selection(selection.first,selection.last,selection.backward);
        // After a hard break the insertion point belongs to the new line.
        // Replay and IME commits must use the same edge as keyboard input.
        if (selection.first == selection.last) {
            node.clear_selection();
            if (node.caret && (node.text[node.caret-1] == L'\n' || node.text[node.caret-1] == L'\r'))
                node.caret_trailing = false;
        }
        if (changed) publish_editor_text(node);
        if (focus == &node) reset_caret();
        else binding_app_dirty(this);
    }

    // All committed input, including paste and IME results, enters here once.
    // A replacement that cannot fit even one cluster keeps the original selection.
    void edit_range(ui_node& node, size_t first, size_t last, std::wstring_view input,
                    std::optional<text_editing::Selection> selection = {})
    {
        if (node.read_only) return;
        const auto length = fitting_prefix(node,first,last,input);
        if (!length && !input.empty()) return;
        if (length != input.size()) selection.reset();
        const auto inserted = input.substr(0,length);
        const auto removed = std::wstring_view(node.text).substr(first,last-first);
        const auto after = selection.value_or(text_editing::Selection{first+length,first+length,false});
        const bool changed = removed != inserted;
        if (changed) {
            const auto next_size = node.text.size() - removed.size() + inserted.size();
            if (node.kind == UI_TEXT_BOX) {
                if (removed.size() + inserted.size() > text_editing::History::max_units) {
                    node.text_history.reset();
                } else {
                    if (!node.text_history) node.text_history = std::make_unique<text_editing::History>();
                    text_editing::Change change{first,std::wstring(removed),std::wstring(inserted),edit_selection(node),after};
                    if (next_size > node.text.capacity()) node.text.reserve(next_size);
                    node.text_history->push(std::move(change));
                }
            }
            node.text.replace(first,last-first,inserted);
        }
        finish_edit(node,after,changed);
    }

    void replace_selection(ui_node& node, std::wstring_view text)
    {
        const auto [first,last] = node.selection();
        edit_range(node,first,last,text);
    }

    // A host supplies the complete value. Preserve the original replacement
    // range when possible, including a suffix that repeats the pasted text.
    void edit_snapshot(ui_node& node, std::wstring_view text, text_editing::Selection selection)
    {
        const auto old = std::wstring_view(node.text);
        auto [first,last] = node.selection();
        size_t tail = old.size()-last;
        if (text.size() < first+tail || !text.starts_with(old.substr(0,first)) || !text.ends_with(old.substr(last))) {
            const auto common = std::min(old.size(),text.size());
            first = tail = 0;
            while (first < common && old[first] == text[first]) ++first;
            while (first && (!editor_boundary(old,first) || !editor_boundary(text,first))) --first;
            while (tail < common-first && old[old.size()-tail-1] == text[text.size()-tail-1]) ++tail;
            while (tail && (!editor_boundary(old,old.size()-tail) || !editor_boundary(text,text.size()-tail))) --tail;
        }
        edit_range(node,first,old.size()-tail,text.substr(first,text.size()-first-tail),selection);
    }

    void backspace(ui_node& node)
    {
        const auto [first,last] = node.selection();
        edit_range(node,first == last ? previous_character(node,first) : first,last,{});
    }

    bool can_replay(const ui_node& node, bool redo) const
    {
        const auto* history = node.text_history.get();
        if (!history || node.read_only || node.hosted_editor.composing || (focus == &node && ime_composing)) return false;
        return redo ? history->cursor < history->changes.size() : history->cursor != 0;
    }

    void replay(ui_node& node, bool redo)
    {
        if (!can_replay(node,redo)) return;
        auto& history = *node.text_history;
        const auto& change = history.changes[redo ? history.cursor : history.cursor-1];
        const auto& removed = redo ? change.removed : change.inserted;
        const auto& inserted = redo ? change.inserted : change.removed;
        if (change.start > node.text.size() || node.text.compare(change.start,removed.size(),removed) != 0 ||
            (!allows_line_breaks(node) && inserted.find_first_of(L"\r\n") != inserted.npos)) {
            node.text_history.reset();
            return;
        }
        node.text.replace(change.start,removed.size(),inserted);
        if (redo) ++history.cursor;
        else --history.cursor;
        finish_edit(node,redo ? change.after : change.before,true);
    }

    enum class EditKey { left, right, up, down, home, end, remove };
    bool composing_text() const {
        return ime_composing || (focus && focus->hosted_editor.composing);
    }

    // Discrete keys and committed text have separate input channels. Do not
    // synthesize characters from a key code (IME, dead keys, keyboard layout).
    bool route_key(unsigned code, unsigned modifiers, bool repeat, ui_result& result) {
        if (composing_text()) return true;
        auto* dialog = modal_scope();
        auto* source = focus && in_scope(focus, dialog) ? focus : dialog ? dialog : root;
        if (!source || !source->is_enabled() || !source->is_visible()) return false;
        const auto* initial = focus;
        return route_event(*source, [&](ui_node* sender, ui_event_phase phase) {
            if (sender->input_handlers) {
                const auto handler = sender->input_handlers->keys[phase];
                if (handler.callback && handler.callback(sender, source, phase, code, modifiers, repeat, handler.context))
                    return true;
            }
            // Never replay the same key on a new recipient.
            if (closing || focus != initial || composing_text() || !source->is_enabled() || !source->is_visible())
                return true;
            if (phase != UI_EVENT_DIRECT) return false;
            if (source->date_picker && is_editor(source->kind)) {
                bool confirmed = false;
                if (date_picker::key(*source, code, modifiers, repeat, result, confirmed)) {
                    if (confirmed) invoke(*source, 0);
                    return true;
                }
            }
            if (!modifiers && source->numeric && !source->grid_cell_editor) {
                if (code == UI_KEY_UP || code == UI_KEY_DOWN) {
                    result = ui_numeric_box_step(source, code == UI_KEY_UP ? 1 : -1);
                    // Reaching a bound consumes the arrow without moving focus.
                    if (result == UI_ERROR_INVALID_ARGUMENT) result = UI_OK;
                    return true;
                }
                if (code == UI_KEY_ENTER || (code == UI_KEY_ESCAPE && source->numeric->dirty)) {
                    result = ui_numeric_box_finish(source, code == UI_KEY_ENTER);
                    if (result == UI_OK && code == UI_KEY_ENTER) invoke(*source, 0);
                    return true;
                }
            }
            if (!modifiers && source->editable_choice && is_editor(source->kind)) {
                bool confirmed = false;
                if (editable_choice::key(*source, code, repeat, result, confirmed)) {
                    if (confirmed) invoke(*source, 0);
                    return true;
                }
            }
            if (fleck::valid_gesture(code, modifiers) && key_gesture(code, modifiers)) return true;
            if (code == UI_KEY_ESCAPE && repeat) return true;
            if (source->grid_cell_editor && (code == UI_KEY_ESCAPE || code == UI_KEY_ENTER)) {
                result = ui_data_grid_finish_edit(source, code == UI_KEY_ENTER);
                return true;
            }
            if (code == UI_KEY_ESCAPE) {
                if (native_dock_move || (workspace && workspace->drag.prepared)) return false;
                return dismiss_overlay();
            }
            if (source != focus) return false;
            if (source->kind == UI_DATA_GRID || source->kind == UI_DATA_GRID_ROW) {
                auto* grid = source->kind == UI_DATA_GRID ? source : source->item_owner();
                if (grid && grid->table && grid->table->cell_selection && !(modifiers & ~UI_KEY_SHIFT) &&
                    ((code >= UI_KEY_LEFT && code <= UI_KEY_END) || code == UI_KEY_PAGE_UP ||
                     code == UI_KEY_PAGE_DOWN || code == UI_KEY_ENTER || code == UI_KEY_F2 || code == UI_KEY_SPACE)) {
                    result = grid_cell_key(*grid, source == grid ? nullptr : source, code, modifiers);
                    if (result == UI_OK && source != grid && focus == source) assign_focus(grid);
                    keyboard_focus = true;
                    return true;
                }
            }
            if (is_editor(source->kind)) {
                if (code == UI_KEY_BACKSPACE && !modifiers) {
                    backspace(*source);
                    return true;
                }
                if (source->kind == UI_TEXT_BOX && ((code == 'Z' && (modifiers == UI_KEY_CTRL ||
                    modifiers == (UI_KEY_CTRL | UI_KEY_SHIFT))) || (code == 'Y' && modifiers == UI_KEY_CTRL))) {
                    replay(*source,code == 'Y' || (modifiers & UI_KEY_SHIFT));
                    return true;
                }
                if (code == 'A' && modifiers == UI_KEY_CTRL) {
                    result = ui_node_select_all(source);
                    return true;
                }
                if (code >= UI_KEY_LEFT && code <= UI_KEY_DELETE)
                    return editor_key(static_cast<EditKey>(code - UI_KEY_LEFT),
                                      (modifiers & UI_KEY_SHIFT) != 0, (modifiers & UI_KEY_CTRL) != 0);
                if (code == UI_KEY_ENTER && (!source->accepts_return || (modifiers & UI_KEY_CTRL))) {
                    invoke(*source, 0);
                    return true;
                }
            } else if (code >= UI_KEY_LEFT && code <= UI_KEY_DOWN &&
                       (command_bar_of(source) || source->kind == UI_SLIDER || source->kind == UI_SPIN_BOX ||
                        source->kind == UI_DOCUMENT_VIEW || source->kind == UI_SPLIT_VIEW ||
                        source->kind == UI_COMBO_BOX || source->kind == UI_TAB_ITEM || is_list_item_or_row(source->kind))) {
                key(false, false, code == UI_KEY_LEFT || code == UI_KEY_UP ? -5 : 5, true, code >= UI_KEY_UP);
                return true;
            }
            return false;
        });
    }

    bool native_key_down(unsigned code, unsigned modifiers, bool repeat) {
        if (!code || composing_text()) return false;
        const bool grid_commit = focus && (focus->grid_cell_editor || focus->numeric) && code == UI_KEY_ENTER;
        ui_result status = UI_OK;
        const bool handled = route_key(code, modifiers, repeat, status);
        if (status != UI_OK && !(grid_commit && status == UI_ERROR_INVALID_ARGUMENT))
            binding_app_error(this, status);
        return handled;
    }

    bool editor_key(EditKey key, bool extend=false, bool document_edge=false)
    {
        if (!focus || !is_editor(focus->kind) || !focus->is_enabled() || !in_scope(focus,modal_scope()) ||
            std::find(interactive.begin(),interactive.end(),focus)==interactive.end()) return false;
        auto& node=*focus;
#ifdef _WIN32
        if (ime_composing) return false; // Candidate navigation belongs to the native IME.
#endif
        if (node.hosted_editor.composing) return true;
        const auto [first,last]=node.selection();
        const auto original=node.caret;
        const bool vertical=key==EditKey::up || key==EditKey::down;
#ifdef _WIN32
        // A lazily measured unwrapped line has no visual stop at its true
        // end yet. Home/End target the original text, then reveal that edge.
        if ((key==EditKey::home || key==EditKey::end) && node.editor_pages &&
            node.editor_pages->partial_line() && node.editor_pages->source == node.text)
            document_edge=true;
#endif
        if (!vertical) node.caret_column.reset();
        if (key==EditKey::remove) {
            edit_range(node,first,first == last ? next_character(node,first) : last,{});
        } else {
            const bool left=key==EditKey::left, right=key==EditKey::right;
            if (extend && !node.selection_anchor) {
                node.selection_anchor=node.select_all ? (node.caret==first?last:first) : original;
                node.anchor_trailing=node.select_all ? *node.selection_anchor==last : node.caret_trailing;
            }
            if (!extend && first!=last && (left || right)) {
                const size_t anchor=node.selection_anchor.value_or(node.caret==first?last:first);
                const bool anchor_trailing=node.selection_anchor ? node.anchor_trailing : anchor==last;
                const auto* anchored=text_navigation::locate(node.text_stops,{anchor,anchor_trailing});
                const auto* active=text_navigation::locate(node.text_stops,{node.caret,node.caret_trailing});
                const bool anchor_on_left=anchored && active
                    ? std::pair{anchored->y,anchored->x}<=std::pair{active->y,active->x}
                    : anchor<=node.caret;
                if (left==anchor_on_left) {
                    node.caret=anchor;
                    node.caret_trailing=anchor_trailing;
                }
            } else if ((document_edge || !node.accepts_return) && (key==EditKey::home || key==EditKey::end)) {
                // A single-line editor has no soft breaks. Its edges are known
                // even after setText cleared the old stops and before repaint.
                node.caret=key==EditKey::home?0:node.text.size();
                node.caret_trailing=key==EditKey::end && (document_edge || !node.text.empty());
            } else {
                const int dx=(left || key==EditKey::home)?-1:1;
                const int dy=key==EditKey::up?-1:key==EditKey::down?1:0;
                std::optional<int> preferred_x;
                if (dy) {
                    if (!node.caret_column) {
                        if (const auto* current=text_navigation::locate(node.text_stops,{node.caret,node.caret_trailing}))
                            node.caret_column=(current->x-node.text_bounds.left+node.hosted_editor.scroll_x)*96.0/dpi;
                    }
                    if (node.caret_column) preferred_x=int(std::lround(*node.caret_column*dpi/96.0+
                        node.text_bounds.left-node.hosted_editor.scroll_x));
                }
                const auto next=text_navigation::move(node.text_stops,{node.caret,node.caret_trailing},dx,dy,
                    node.resolved_font.flow==UI_FLOW_RIGHT_TO_LEFT,key==EditKey::home || key==EditKey::end,preferred_x);
                if (next
#ifndef _WIN32
                    && editor_boundary(node.text, next->index)
#endif
                ) { node.caret=next->index; node.caret_trailing=next->trailing; }
                else if (left || right) { node.caret=left?previous_character(node,node.caret):next_character(node,node.caret); node.caret_trailing=false; }
            }
            node.select_all=false;
            if (!extend) node.selection_anchor.reset();
        }
        node.pending_surrogate=0; reset_caret(); return true;
    }

#ifdef _WIN32
    void place_ime(bool force = false)
    {
        if (!window || !focused || !focus || !is_editor(focus->kind) || !focus->is_enabled() ||
            std::find(interactive.begin(), interactive.end(), focus) == interactive.end()) {
            if (native_caret) {
                DestroyCaret();
                native_caret = false;
                ime_point = {-1, -1};
            }
            return;
        }
        const auto& node = *focus;
        const auto* stop=text_navigation::locate(node.text_stops,{node.caret,node.caret_trailing});
        const auto position = stop ? affine::map(node.world_transform,stop->x,stop->y)
                                   : ui_point{double(node.visible.left),double(node.visible.top)};
        const POINT point{LONG(std::round(position.x)),LONG(std::round(position.y))};
        const auto font = text_format::effective(node);
        TextFormatScope font_scope(font);
        const int line_height = text_line_height(dpi);
        if (native_caret && ime_line_height != line_height) { DestroyCaret(); native_caret = false; }
        if (!native_caret) {
            ime_line_height = line_height;
            native_caret = CreateCaret(window, nullptr, 1, std::max(1, line_height)) != 0;
            force = true;
        }
        if (!force && point.x == ime_point.x && point.y == ime_point.y) {
            return;
        }
        ime_point = point;
        if (native_caret) {
            SetCaretPos(point.x, point.y);
        }
        if (const auto context = ImmGetContext(window)) {
            COMPOSITIONFORM composition{};
            composition.dwStyle = CFS_POINT;
            composition.ptCurrentPos = point;
            ImmSetCompositionWindow(context, &composition);
            CANDIDATEFORM candidates{};
            candidates.dwStyle = CFS_EXCLUDE;
            const auto bottom = point.y + static_cast<LONG>(line_height);
            candidates.ptCurrentPos = {point.x, bottom};
            candidates.rcArea = {point.x, point.y, point.x + 2, bottom};
            ImmSetCandidateWindow(context, &candidates);
            ImmReleaseContext(window, context);
        }
    }

    void edit(HWND hwnd, wchar_t character)
    {
        if (!focus || !is_editor(focus->kind) || !focus->is_enabled() || !in_scope(focus,modal_scope()) ||
            std::find(interactive.begin(), interactive.end(), focus) == interactive.end()) {
            return;
        }
        auto& node = *focus;
        try {
            if (character == 1) {
                node.set_text_selection(0, node.text.size());
                reset_caret();
                return;
            }
            if (node.read_only && character != 3) return;
            if (character == 3 || character == 24) {
                if (node.kind != UI_PASSWORD_BOX && node.selection().first!=node.selection().second && OpenClipboard(hwnd)) {
                    const auto selected=node.selected_text();
                    const auto bytes = (selected.size() + 1) * sizeof(wchar_t);
                    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
                    if (memory) {
                        if (auto* target = GlobalLock(memory)) {
                            std::memcpy(target, selected.c_str(), bytes);
                            GlobalUnlock(memory);
                            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory)) {
                                memory = nullptr;
                                if (character == 24) replace_selection(node,{});
                            }
                        }
                        if (memory) {
                            GlobalFree(memory);
                        }
                    }
                    CloseClipboard();
                }
                return;
            }
            if (character == 13) {
                editor_return = true;
                if (node.grid_cell_editor) return;
                if (!node.accepts_return || GetKeyState(VK_CONTROL) < 0) {
                    invoke(node, 0);
                } else {
                    if (!allows_line_breaks(node)) {
                        return;
                    }
                    replace_selection(node,L"\n");
                }
                return;
            }
            if (character == 22 && OpenClipboard(hwnd)) {
                if (auto memory = GetClipboardData(CF_UNICODETEXT)) {
                    if (auto* text = static_cast<const wchar_t*>(GlobalLock(memory))) {
                        const auto capacity = GlobalSize(memory) / sizeof(wchar_t);
                        std::size_t length = 0;
                        const bool multiline = allows_line_breaks(node);
                        while (length < capacity && (text[length] >= L' ' ||
                            (multiline && (text[length] == L'\r' || text[length] == L'\n')))) {
                            ++length;
                        }
                        std::wstring buffer;
                        try {
                            buffer.assign(text, length);
                        } catch (...) {
                            GlobalUnlock(memory);
                            CloseClipboard();
                            throw;
                        }
                        GlobalUnlock(memory);
                        CloseClipboard();
                        if (length && buffer[length - 1] >= 0xd800 && buffer[length - 1] <= 0xdbff) {
                            --length;
                        }
                        if (length) replace_selection(node,{buffer.data(),length});
                        return;
                    }
                }
                CloseClipboard();
                return;
            }
            if (character == 8) {
                backspace(node);
            } else if (character >= 32 && character != 127) {
                if (character >= 0xd800 && character <= 0xdbff) {
                    node.pending_surrogate = character;
                    return;
                }
                if (character >= 0xdc00 && character <= 0xdfff) {
                    if (node.pending_surrogate) {
                        const wchar_t pair[] = {std::exchange(node.pending_surrogate,wchar_t{}), character};
                        replace_selection(node,{pair,2});
                    }
                } else {
                    node.pending_surrogate = 0;
                    replace_selection(node,{&character,1});
                }
            }
        } catch (const std::range_error&) {
        } catch (const std::bad_alloc&) {
            closing = true;
        }
    }
#endif

#if defined(SUNFLECK_X11)
    void place_xim()
    {
        if (!input_context || !xim_positioned || !focus || !is_editor(focus->kind)) {
            return;
        }
        const auto& node = *focus;
        const auto* stop=text_navigation::locate(node.text_stops,{node.caret,node.caret_trailing});
        const auto position = stop ? affine::map(node.world_transform,stop->x,stop->y)
                                   : ui_point{double(node.visible.left),double(node.visible.top)};
        const int x = int(std::round(position.x)), y = int(std::round(position.y));
        XPoint spot{static_cast<short>(std::clamp(x, 0, 32767)),
                    static_cast<short>(std::clamp(y + static_cast<int>((16 * dpi + 48) / 96), 0, 32767))};
        if (spot.x == xim_spot.x && spot.y == xim_spot.y) {
            return;
        }
        if (auto attributes = XVaCreateNestedList(0, XNSpotLocation, &spot, nullptr)) {
            if (!XSetICValues(input_context, XNPreeditAttributes, attributes, nullptr)) {
                xim_spot = spot;
                XFlush(display);
            }
            XFree(attributes);
        }
    }

    void sync_xim_focus()
    {
        const bool editing = focused && focus && focus->is_enabled() && is_editor(focus->kind) &&
            std::find(interactive.begin(), interactive.end(), focus) != interactive.end();
        if (editing) {
            place_xim();
        }
        if (input_context && editing != xim_focused) {
            if (editing) {
                XSetICFocus(input_context);
            } else {
                XUnsetICFocus(input_context);
            }
            xim_focused = editing;
        }
    }

    void selection_request(const XSelectionRequestEvent& request)
    {
        XEvent event{};
        auto& reply = event.xselection;
        reply.type = SelectionNotify;
        reply.display = display;
        reply.requestor = request.requestor;
        reply.selection = request.selection;
        reply.target = request.target;
        reply.time = request.time;
        const Atom property = request.property ? request.property : request.target;
        if (request.target == targets) {
            const Atom formats[] = {targets, utf8};
            XChangeProperty(display, request.requestor, property, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(formats), 2);
            reply.property = property;
        } else if (request.target == utf8) {
            XChangeProperty(display, request.requestor, property, utf8, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(clipboard_text.data()),
                            static_cast<int>(clipboard_text.size()));
            reply.property = property;
        }
        XSendEvent(display, request.requestor, False, NoEventMask, &event);
        XFlush(display);
    }

    void selection_notify(const XSelectionEvent& event)
    {
        auto* node = std::exchange(paste_target, nullptr);
        if (!node || node != focus || event.property != paste_property) {
            return;
        }
        Atom type = 0;
        int format = 0;
        unsigned long size = 0, remaining = 0;
        unsigned char* bytes = nullptr;
        const int status = XGetWindowProperty(display, window, paste_property, 0, std::numeric_limits<int>::max() / 4, True,
            utf8, &type, &format, &size, &remaining, &bytes);
        const auto release = [](unsigned char* data) { XFree(data); };
        std::unique_ptr<unsigned char, decltype(release)> storage(bytes, release);
        if (status != Success || type != utf8 || format != 8 || remaining || !bytes) {
            XDeleteProperty(display, window, paste_property);
            return;
        }
        try {
            const auto* start = reinterpret_cast<const char*>(bytes);
            auto value = utf8_text::decode({start, size});
            const bool multiline = allows_line_breaks(*node);
            const auto end = std::find_if(value.begin(), value.end(), [&](wchar_t c) {
                return c < L' ' && (!multiline || (c != L'\r' && c != L'\n'));
            });
            value.erase(end, value.end());
            if (!value.empty()) replace_selection(*node,value);
        } catch (const std::range_error&) {
        } catch (const std::bad_alloc&) {
            closing = true;
        }
    }

    bool x11_key_down(XKeyEvent& event, KeySym key)
    {
        unsigned code = 0;
        if (key >= XK_F1 && key <= XK_F24) code = UI_KEY_F1 + unsigned(key - XK_F1);
        else if (key >= XK_a && key <= XK_z) code = unsigned(key - XK_a) + 'A';
        else if (key >= 32 && key <= 126) code = unsigned(key);
        else switch (key) {
        case XK_Tab: case XK_ISO_Left_Tab: code = UI_KEY_TAB; break;
        case XK_Return: case XK_KP_Enter: code = UI_KEY_ENTER; break;
        case XK_Escape: code = UI_KEY_ESCAPE; break;
        case XK_BackSpace: code = UI_KEY_BACKSPACE; break;
        case XK_Delete: code = UI_KEY_DELETE; break;
        case XK_Insert: code = UI_KEY_INSERT; break;
        case XK_Page_Up: code = UI_KEY_PAGE_UP; break;
        case XK_Page_Down: code = UI_KEY_PAGE_DOWN; break;
        case XK_Left: code = UI_KEY_LEFT; break;
        case XK_Right: code = UI_KEY_RIGHT; break;
        case XK_Up: code = UI_KEY_UP; break;
        case XK_Down: code = UI_KEY_DOWN; break;
        case XK_Home: code = UI_KEY_HOME; break;
        case XK_End: code = UI_KEY_END; break;
        }
        const unsigned modifiers = (event.state & ShiftMask ? UI_KEY_SHIFT : 0) |
            (event.state & ControlMask ? UI_KEY_CTRL : 0) | (event.state & Mod1Mask ? UI_KEY_ALT : 0);
        const bool handled = native_key_down(code, modifiers, false);
        if (event.keycode < 256) consumed_keys.set(event.keycode, handled);
        return handled;
    }

    void edit_x11(XKeyEvent& event)
    {
        if (!focus || !is_editor(focus->kind) || !focus->is_enabled() || !in_scope(focus,modal_scope()) ||
            std::find(interactive.begin(), interactive.end(), focus) == interactive.end()) {
            if (event.keycode) x11_key_down(event, XLookupKeysym(&event, 0));
            return;
        }
        auto& node = *focus;
        std::string buffer(256, '\0');
        KeySym symbol{};
        Status lookup = XLookupNone;
        int size = input_context
            ? Xutf8LookupString(input_context, &event, buffer.data(), int(buffer.size()), &symbol, &lookup)
            : XLookupString(&event, buffer.data(), int(buffer.size()), &symbol, nullptr);
        if (lookup == XBufferOverflow && size > 0) {
            buffer.resize(size);
            size = Xutf8LookupString(input_context, &event, buffer.data(), size, &symbol, &lookup);
        }
        if (lookup == XBufferOverflow || size > int(buffer.size())) {
            return;
        }
        const auto key = event.keycode ? XLookupKeysym(&event, 0) : NoSymbol;
        // XIM may return a committed string alongside the candidate-selection keysym.
        const auto first = size > 0 ? static_cast<unsigned char>(buffer[0]) : 0;
        const bool commit = first >= ' ' && first != 127 &&
            (lookup == XLookupChars || (lookup == XLookupBoth &&
                (!event.keycode || first >= 0x80 || size > 1)));
        if (!commit && x11_key_down(event, key)) return;
        const bool enter = key == XK_Return || key == XK_KP_Enter;
        if (enter) editor_return = true;
        if (key == XK_Escape && (commit || node.grid_cell_editor)) editor_escape = true;
        if (!commit && node.grid_cell_editor && (enter || key == XK_Escape)) {
            binding_app_error(this, ui_data_grid_finish_edit(&node,enter));
            return;
        }
        if (!commit) {
            switch (key) {
            case XK_Left: editor_key(EditKey::left,(event.state & ShiftMask)!=0,(event.state & ControlMask)!=0); return;
            case XK_Right: editor_key(EditKey::right,(event.state & ShiftMask)!=0,(event.state & ControlMask)!=0); return;
            case XK_Home: editor_key(EditKey::home,(event.state & ShiftMask)!=0,(event.state & ControlMask)!=0); return;
            case XK_End: editor_key(EditKey::end,(event.state & ShiftMask)!=0,(event.state & ControlMask)!=0); return;
            case XK_Delete: editor_key(EditKey::remove,(event.state & ShiftMask)!=0,(event.state & ControlMask)!=0); return;
            }
        }
        try {
            if (!commit && event.state & ControlMask) {
                if (key == XK_a) {
                    node.set_text_selection(0, node.text.size());
                    reset_caret();
                } else if (key == XK_Return) {
                    invoke(node, 0);
                } else if ((key == XK_c || key == XK_x) && node.selection().first!=node.selection().second &&
                           node.kind != UI_PASSWORD_BOX) {
                    clipboard_text = utf8_text::encode(node.selected_text());
                    XSetSelectionOwner(display, clipboard, window, event.time);
                    if (key == XK_x) replace_selection(node,{});
                } else if (key == XK_v) {
                    paste_target = &node;
                    XConvertSelection(display, clipboard, utf8, paste_property, window, event.time);
                }
                return;
            }
            if (!commit && key == XK_BackSpace) {
                backspace(node);
            } else {
                std::wstring text;
                if (!commit && (key == XK_Return || key == XK_KP_Enter)) {
                    if (!node.accepts_return) {
                        invoke(node, 0);
                        return;
                    }
                    if (!allows_line_breaks(node)) {
                        return;
                    }
                    text = L"\n";
                } else {
                    if (size <= 0) {
                        return;
                    }
                    text = utf8_text::decode({buffer.data(), static_cast<std::size_t>(size)});
                    if (text.empty() || text.front() < L' ' ||
                        (!allows_line_breaks(node) && text.find_first_of(L"\r\n") != std::wstring::npos)) {
                        return;
                    }
                }
                replace_selection(node,text);
            }
        } catch (const std::range_error&) {
        } catch (const std::bad_alloc&) {
            closing = true;
        }
    }
#endif

    void scroll_gallery(double steps, int x, int y, bool horizontal = false)
    {
        scroll_pixels(steps * double(dpi) / 4, x, y, horizontal);
    }

    void scroll_nodes(double delta, int x, int y, bool horizontal)
    {
        for (auto it = scrollable.rbegin(); it != scrollable.rend(); ++it) {
            auto& node = **it;
            if (scroll_hit(node,x,y)) {
                double& offset = horizontal ? node.horizontal_offset : node.offset;
                const double limit = horizontal ? node.horizontal_limit : node.scroll_limit;
                const double next = std::clamp(offset + delta, 0.0, limit);
                if (next != offset) {
                    offset = next;
                    if (node.scroll_state) node.scroll_state->origin |= UI_SCROLL_USER;
                    dirty = true;
                    return;
                }
            }
        }
    }

    void scroll_pixels(double delta, int x, int y, bool horizontal)
    {
        if (root) {
            scroll_nodes(delta, x, y, horizontal);
            return;
        }
        if (gallery) {
            const int limit = gallery_scroll_limit(gallery_style, height, dpi);
            const int offset = std::clamp(gallery_scroll + static_cast<int>(delta), 0, limit);
            if (offset != gallery_scroll) {
                gallery_scroll = offset;
                dirty = true;
            }
        }
    }

#ifdef _WIN32
    void sync_dwm_border()
    {
        // Keep building with pre-Windows 11 SDKs. A successful border request
        // lets DWM own the outline even when it chooses square corners (Snap).
        constexpr DWORD border_attribute = 34; // DWMWA_BORDER_COLOR
        COLORREF color = 0xffffffff; // DWMWA_COLOR_DEFAULT
        if (custom_frame && !contrast_colors && !theme_resource.colors.empty()) {
            const auto it = theme_resource.colors.find("dock.window_title.border");
            if (it != theme_resource.colors.end()) {
                const auto rgb = it->second;
                color = RGB(rgb >> 16, rgb >> 8, rgb);
            }
        }
        if (dwm_border_color == color) { return; }
        const auto result = DwmSetWindowAttribute(window, border_attribute, &color, sizeof(color));
        if (custom_frame && SUCCEEDED(result)) { dwm_border_color = color; }
        else { dwm_border_color.reset(); }
    }
#endif

    void sync_window_frame(bool initial = false)
    {
        const bool wanted = workspace != nullptr;
        if ((!initial && custom_frame == wanted) || headless) { return; }
#if defined(_WIN32) || defined(SUNFLECK_X11)
        if (!window) { return; }
#endif
        custom_frame = wanted;
#ifdef _WIN32
        const DWORD corner = wanted ? 2 : 0; // DWMWCP_ROUND / DWMWCP_DEFAULT
        (void)DwmSetWindowAttribute(window, 33, &corner, sizeof(corner));
        dwm_border_color.reset();
        sync_dwm_border();
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
#elif defined(SUNFLECK_X11)
        unsigned long hints[] = {2, 0, wanted ? 0ul : 1ul, 0, 0};
        const auto atom = XInternAtom(display, "_MOTIF_WM_HINTS", False);
        XChangeProperty(display, window, atom, atom, 32, PropModeReplace, reinterpret_cast<unsigned char*>(hints), 5); XFlush(display);
#endif
    }
    docking::WindowFrame window_frame() const
    {
#ifdef _WIN32
        return docking::window_frame(theme_resource, width, dpi, dwm_border_color.has_value());
#else
        return docking::window_frame(theme_resource, width, dpi);
#endif
    }
    ui_dock_part caption_part(int x, int y) const
    {
        if (!workspace || (hosted_input && !dock_window)) { return UI_DOCK_PART_COUNT; }
        const auto frame = window_frame();
        if (contains(frame.close, x, y)) { return UI_DOCK_PART_WINDOW_CLOSE; }
        if (contains(frame.maximize, x, y)) { return UI_DOCK_PART_WINDOW_MAXIMIZE; }
        if (contains(frame.minimize, x, y)) { return UI_DOCK_PART_WINDOW_MINIMIZE; }
        return contains(frame.title, x, y) ? UI_DOCK_PART_WINDOW_TITLE : UI_DOCK_PART_COUNT;
    }
    void caption_hover(int x, int y)
    {
        const auto next = caption_part(x, y);
        if (chrome_hover != next) { chrome_hover = next; dirty = true; }
    }
    void request_close(ui_close_reason reason)
    {
        if (closing || active_session->modal_child) return;
        if (dock_window) {
            // Floating Dock hosts use their own per-item closing contract.
            if (!workspace || docking::close_window(*workspace, dock_window)) closing = true;
            if (closing) release_pointer(true);
            return;
        }
        auto& target = *active_session;
        if (target.pending_close) return;
        if (target.closing_handler) {
            // Publish before calling user code so even a nested WM_CLOSE or a
            // recursive RequestClose cannot begin a second confirmation.
            if (!++next_close_request) ++next_close_request;
            target.pending_close = next_close_request;
            target.deciding_close = true;
            ++window_callback_depth;
            auto decision = UI_CLOSE_CANCEL;
            try {
                decision = target.closing_handler(&target, reason, target.pending_close, target.closing_context);
            } catch (...) {
                // Do not let a callback exception escape a native event loop.
                binding_app_error(this, UI_ERROR_INVALID_STATE);
            }
            --window_callback_depth;
            target.deciding_close = false;
            if (decision == UI_CLOSE_DEFER) return;
            target.pending_close = 0;
            if (decision != UI_CLOSE_ALLOW) {
                target.requested_result = UI_DIALOG_PENDING;
                return;
            }
        }
        closing = true;
        release_pointer(true);
    }
    void caption_action(ui_dock_part part)
    {
        if (part == UI_DOCK_PART_WINDOW_CLOSE) {
            request_close(UI_CLOSE_CAPTION);
        }
#ifdef _WIN32
        else if (part == UI_DOCK_PART_WINDOW_MINIMIZE) { ShowWindow(window, SW_MINIMIZE); }
        else if (part == UI_DOCK_PART_WINDOW_MAXIMIZE) { ShowWindow(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE); }
#elif defined(SUNFLECK_X11)
        else if (part == UI_DOCK_PART_WINDOW_MINIMIZE) { XIconifyWindow(display, window, DefaultScreen(display)); XFlush(display); }
        else if (part == UI_DOCK_PART_WINDOW_MAXIMIZE) {
            const auto state = XInternAtom(display, "_NET_WM_STATE", False);
            XEvent event{}; event.xclient.type = ClientMessage; event.xclient.window = window; event.xclient.message_type = state; event.xclient.format = 32;
            event.xclient.data.l[0] = 2;
            event.xclient.data.l[1] = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
            event.xclient.data.l[2] = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_VERT", False); event.xclient.data.l[3] = 1;
            Atom actual = 0; int format = 0; unsigned long count = 0, remaining = 0; unsigned char* data = nullptr;
            const auto wm = XInternAtom(display, "_NET_SUPPORTING_WM_CHECK", False);
            const bool managed = XGetWindowProperty(display, DefaultRootWindow(display), wm, 0, 1, False, XA_WINDOW, &actual, &format, &count, &remaining, &data) == Success && count;
            if (data) { XFree(data); }
            if (managed) { XSendEvent(display, DefaultRootWindow(display), False, SubstructureRedirectMask | SubstructureNotifyMask, &event); }
            else {
                if (!maximized) {
                    Window child = 0; int x = 0, y = 0;
                    XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &x, &y, &child);
                    chrome_restore = {x, y, width, height}; XMoveResizeWindow(display, window, 0, 0, DisplayWidth(display, DefaultScreen(display)), DisplayHeight(display, DefaultScreen(display)));
                }
                else { XMoveResizeWindow(display, window, chrome_restore.x, chrome_restore.y, chrome_restore.width, chrome_restore.height); }
                maximized = !maximized;
            }
            dirty = true; XFlush(display);
        }
#endif
    }
#if defined(SUNFLECK_X11)
    bool begin_frame_drag(int x, int y, Time time)
    {
        if (!workspace) { return false; }
        const auto frame = window_frame();
        int direction = -1;
        if (!maximized) {
            const bool left = x < frame.resize, right = x >= width - frame.resize;
            const bool top = y < frame.resize, bottom = y >= height - frame.resize;
            direction = top ? (left ? 0 : right ? 2 : 1) : bottom ? (left ? 6 : right ? 4 : 5) : left ? 7 : right ? 3 : -1;
        }
        if (direction < 0 && caption_part(x, y) != UI_DOCK_PART_WINDOW_TITLE) { return false; }
        if (direction < 0) {
            if (time && chrome_click_time && time - chrome_click_time < 400) { chrome_click_time = 0; caption_action(UI_DOCK_PART_WINDOW_MAXIMIZE); return true; }
            chrome_click_time = time; direction = 8;
        }
        if (maximized) { caption_action(UI_DOCK_PART_WINDOW_MAXIMIZE); XSync(display, False); }
        Window child = 0;
        XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &native_origin_x, &native_origin_y, &child);
        chrome_grab_x = native_origin_x + x; chrome_grab_y = native_origin_y + y;
        chrome_origin_width = width; chrome_origin_height = height; chrome_resize = direction;
        if (direction == 8 && dock_window && docking::begin_window_drag(*workspace, dock_window, x, y)) { native_dock_move = true; }
        XSetInputFocus(display, window, RevertToParent, CurrentTime);
        const auto atom = XInternAtom(display, "_NET_WM_MOVERESIZE", False);
        Atom actual = 0; int format = 0; unsigned long count = 0, remaining = 0; unsigned char* data = nullptr;
        const auto supported = XInternAtom(display, "_NET_SUPPORTED", False);
        bool managed = false;
        if (XGetWindowProperty(display, DefaultRootWindow(display), supported, 0, 4096, False, XA_ATOM, &actual, &format, &count, &remaining, &data) == Success && format == 32 && count) {
            const auto* atoms = reinterpret_cast<const Atom*>(data); managed = std::find(atoms, atoms + count, atom) != atoms + count;
        }
        if (data) { XFree(data); }
        // A floating Dock caption needs pointer positions over other windows to
        // update the preview. The compositor's move grab can hide them from X11.
        if (managed && !native_dock_move) {
            XEvent event{}; event.xclient.type = ClientMessage; event.xclient.window = window; event.xclient.message_type = atom; event.xclient.format = 32;
            event.xclient.data.l[0] = chrome_grab_x; event.xclient.data.l[1] = chrome_grab_y;
            event.xclient.data.l[2] = direction; event.xclient.data.l[3] = Button1; event.xclient.data.l[4] = 1;
            XUngrabPointer(display, CurrentTime);
            XSendEvent(display, DefaultRootWindow(display), False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
        } else {
            chrome_manual = XGrabPointer(display, window, False, PointerMotionMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess;
            if (!chrome_manual) { native_dock_move = false; docking::cancel(*workspace); }
        }
        XFlush(display); return true;
    }
    void move_frame(int x, int y)
    {
        Window child = 0; int sx = 0, sy = 0;
        XTranslateCoordinates(display, window, DefaultRootWindow(display), x, y, &sx, &sy, &child);
        const int dx = sx - chrome_grab_x, dy = sy - chrome_grab_y;
        int left = native_origin_x, top = native_origin_y, right = left + chrome_origin_width, bottom = top + chrome_origin_height;
        if (chrome_resize == 8) { left += dx; right += dx; top += dy; bottom += dy; }
        else {
            const int min_width = 200 * static_cast<int>(dpi) / 96, min_height = 120 * static_cast<int>(dpi) / 96;
            if (chrome_resize == 0 || chrome_resize == 6 || chrome_resize == 7) { left = std::min(right - min_width, left + dx); }
            if (chrome_resize == 2 || chrome_resize == 3 || chrome_resize == 4) { right = std::max(left + min_width, right + dx); }
            if (chrome_resize == 0 || chrome_resize == 1 || chrome_resize == 2) { top = std::min(bottom - min_height, top + dy); }
            if (chrome_resize == 4 || chrome_resize == 5 || chrome_resize == 6) { bottom = std::max(top + min_height, bottom + dy); }
        }
        XMoveResizeWindow(display, window, left, top, right - left, bottom - top); XSync(display, False);
        if (native_dock_move && workspace && (dx || dy)) {
            workspace->drag.active = true;
            XTranslateCoordinates(display, DefaultRootWindow(display), window, sx, sy, &x, &y, &child);
            (void)docking::pointer(*workspace, dock_window, UI_POINTER_MOVE, x, y);
        }
    }
    void cancel_frame_drag()
    {
        if (!native_dock_move && !chrome_manual) { return; }
        native_dock_move = false; native_move_cancelled = true;
        if (chrome_manual) { XUngrabPointer(display, CurrentTime); }
        chrome_manual = false; chrome_resize = -1;
        if (workspace) { docking::cancel(*workspace); }
        XMoveResizeWindow(display, window, native_origin_x, native_origin_y,
            chrome_origin_width ? chrome_origin_width : width, chrome_origin_height ? chrome_origin_height : height); XFlush(display);
    }
#endif

    void update_renderer_title()
    {
        if (!show_renderer) {
            return;
        }
#ifdef _WIN32
        const auto title = window_title + (gpu ? L" [GPU]" : L" [CPU]");
        SetWindowTextW(window, title.c_str());
#elif defined(SUNFLECK_X11)
        const auto title = window_title_utf8 + (gpu ? " [GPU]" : " [CPU]");
        XStoreName(display, window, title.c_str());
        const Atom property = XInternAtom(display, "_NET_WM_NAME", False);
        XChangeProperty(display, window, property, utf8, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(title.data()),
                        static_cast<int>(title.size()));
#elif defined(SUNFLECK_MACOS)
        const auto title = window_title_utf8 + (gpu ? " [GPU]" : " [CPU]");
        window->title(title.c_str());
#endif
    }

    bool keyboard_focus_within(const ui_node& host) const
    {
        if (!focused && !(headless && !hosted_input)) return false;
        for (auto* part = focus; part; part = part->inheritance_parent()) {
            if (part == &host) return true;
        }
        return false;
    }

    ui_result apply_item_state(ui_node& node, ui_node* row, ui_node::ItemStateBinding& binding)
    {
        bool active = false;
        switch (binding.state) {
        case ui_node::ItemState::HostProperty: {
            ui_binding_value source{};
            auto status = ui_node_get_property(row,binding.target,&source);
            if (status == UI_OK) {
                // Compare the template layer itself, even when a local value hides it.
                const auto slot = node.property_slots.find(binding.target);
                if (slot != node.property_slots.end() &&
                    std::any_of(slot->second.values.begin(),slot->second.values.end(),[&](const auto& layer) {
                        return layer.first == UI_PRECEDENCE_TEMPLATE && property_values::equal(layer.second.value,source);
                    })) return UI_OK;
                status = ui_node_set_property_layer(&node,binding.target,UI_PRECEDENCE_TEMPLATE,&source);
            }
            return status;
        }
        case ui_node::ItemState::Selected:
            active = row->kind == UI_TREE_ITEM ? row->tree_selected :
                (is_list_item_or_row(row->kind) || row->kind == UI_TAB_ITEM) && row->is_selected_item();
            break;
        case ui_node::ItemState::MouseOver:
            for (auto* part = hovered_control; part; part = part->parent) {
                if (part == row) { active = true; break; }
            }
            break;
        case ui_node::ItemState::Pressed:
            active = pressed_control==row && hovered_control==row;
            break;
        case ui_node::ItemState::Enabled:
            active = row->is_enabled();
            break;
        case ui_node::ItemState::Expanded:
            active = row->expanded;
            break;
        case ui_node::ItemState::Checked:
            active = row->value == 1;
            break;
        case ui_node::ItemState::FocusWithin:
            active = keyboard_focus_within(*row);
            break;
        case ui_node::ItemState::Focused:
            active = focus==row && (focused || (headless && !hosted_input));
            break;
        case ui_node::ItemState::Editing:
            active = row->cell_edit != nullptr;
            break;
        }
        if (binding.current == active) return UI_OK;
        ui_binding_value value{};
        if (binding.target == UI_PROPERTY_VISIBILITY) {
            value.kind = UI_VALUE_ENUM;
            value.integer = active ? UI_VISIBLE : UI_HIDDEN;
        } else if (binding.target == UI_PROPERTY_OPACITY) {
            value.kind = UI_VALUE_DOUBLE;
            value.number = active ? 1.0 : 0.0;
        } else {
            value.kind = UI_VALUE_BOOL;
            value.integer = active;
        }
        // A code binding is a local expression. A template setter must remain
        // overridable by an ordinary local value on the same property.
        const bool previous = std::exchange(node.applying_binding, true);
        const auto layer = binding.expression_id ? UI_PRECEDENCE_LOCAL : UI_PRECEDENCE_TEMPLATE;
        const auto result = ui_node_set_property_layer(&node, binding.target, layer, &value);
        node.applying_binding = previous;
        if (result == UI_OK) binding.current = active;
        return result;
    }

    void update_item_states(ui_node& node)
    {
        if (!node.item_states) return;
        auto* row = template_states::host(node);
        if (!row) return;
        for (auto& binding : *node.item_states) {
            const auto status = apply_item_state(node, row, binding);
            if (status != UI_OK) binding_app_error(this, status);
        }
    }

    bool render([[maybe_unused]] bool notify_window = true)
    {
        // A callback may dispose an adorner which painted earlier this frame.
        // Keep its repaint request across all backend presentation paths.
        struct RepaintGuard {
            ui_window_context& window;
            ~RepaintGuard() { if (std::exchange(window.repaint_after_draw,false)) window.dirty = true; }
        } repaint{*this};
        binding_flush_focus(this);
        if (hosted_input) { host_text.observe(focused && focus && is_editor(focus->kind) && focus->is_enabled() ? focus : nullptr); }
        const auto palette = effective_palette();
        const auto background = theme_rgb(palette.colors[UI_THEME_BACKGROUND]);
        std::vector<FillRectCommand> commands{{0, 0, width, height, background}};
        drawing::CommandList display_list;
        auto* recording = gpu && gpu->records_commands() ? &display_list : nullptr;
        const bool paint_caption = workspace && (!hosted_input || dock_window)
#ifdef SUNFLECK_MACOS
            && !window
#endif
            ;
#ifdef _WIN32
        // Theme changes can also arrive during dispatch, before the next poll.
        if (paint_caption && dwm_border_color) { sync_dwm_border(); }
#endif
        const auto frame = paint_caption ? window_frame() : docking::WindowFrame{};
        if (root) {
            const auto floating_padding = theme_resource.metrics.find("dock.floating_padding");
            const unsigned logical_padding = dock_window
                ? (floating_padding == theme_resource.metrics.end() ? 4u : floating_padding->second)
                : gallery_style.window_padding;
            const int padding = (logical_padding * dpi + 48) / 96;
            const int caption = frame.height;
            const auto clear = [&](const auto& self, ui_node& node) -> void {
#ifdef _WIN32
                // This walk includes the contents of the current floating
                // window, even when they moved since the previous frame.
                drop_requested |= node.allow_text_drop || node.drop_handler != nullptr || node.drag_feedback != nullptr;
#endif
                update_item_states(node);
                if (node.items_presenter) node.items_presenter->spacing = node.spacing;
                // Content in another Dock window has its own visible geometry.
                if (!node.visual_groups.empty()) {
                    auto* control = &node;
                    if (node.component_scope && fleck::native_template(node.component_scope->declaration))
                        control = node.component_scope->host;
                    else if (node.collection_item_id && !is_interactive(node.kind)) {
                        for (auto* parent = node.parent; parent; parent = parent->parent) {
                            if (is_list_item_or_row(parent->kind) || parent->kind == UI_TREE_ITEM) {
                                control = parent;
                                break;
                            }
                        }
                    }
                    const char* input_state = !control->is_enabled() ? "Disabled" : hovered_control != control ? "Normal" :
                        pressed_control == control ? "Pressed" : "MouseOver";
                    update_host_state(node, "CommonStates", input_state, node.common_input_state, "Normal");
                    if (devtools::boolean_target(control->kind))
                        update_host_state(node, "CheckStates", control->value == 2 ? "Indeterminate" :
                                          control->value ? "Checked" : "Unchecked", node.check_state);
                    const bool focus_within = keyboard_focus_within(*control);
                    const bool has_focus = keyboard_focus && focus_within;
                    update_host_state(node, "FocusStates", has_focus ? "Focused" : "Unfocused", node.focus_state);
                    if (node.visual_groups.contains("ValidationStates")) {
                        const bool invalid = std::any_of(control->bindings.begin(), control->bindings.end(),
                            [](const auto& binding) { return binding.invalid || binding_validation_error(binding); });
                        const char* state = !invalid ? "Valid" : focus_within ?
                            "InvalidFocused" : "InvalidUnfocused";
                        update_host_state(node, "ValidationStates", state, node.validation_state);
                    }
                    if (is_list_item_or_row(control->kind) || control->kind == UI_TREE_ITEM) {
                        const bool selected = control->kind == UI_TREE_ITEM ? control->tree_selected : control->is_selected_item();
                        update_host_state(node, "SelectionStates", selected ? "Selected" : "Unselected", node.selection_state);
                    }
                }
                if (node.kind == UI_DOCK_HOST) { node.visible = {}; return; }
                node.visible = {};
                for (auto* child : node.children) { self(self, *child); }
            };
            clear(clear, *root);
            auto paint_shape = theme_shape;
            paint_shape.app_corner_mode = corner_mode;
#ifdef _WIN32
            paint_shape.high_contrast = contrast_colors.has_value();
#endif
            if (!adorner_hits || adorner_hits.use_count() > 1) adorner_hits = std::make_shared<adorners::Hits>();
            render_tree_with_pick_order(*root, {padding, padding + caption, width - padding, height - padding},
                        palette, paint_shape, dpi, focused ? focus : nullptr, keyboard_focus, caret_visible,
                        hovered_control, pressed_control == hovered_control ? pressed_control : nullptr,
                        commands, interactive, scrollable, &overlays, (debug_picking || debug_highlight || track_drop_targets || !native_controls.empty()) ? &debug_paint_order : nullptr,recording,
                        [&](ui_node& content) { clear(clear, content); }, adorner_hits.get());
#ifdef _WIN32
            if (!native_controls.empty()) {
                const auto previous = std::exchange(drawing,true);
                native_control::arrange(native_controls,debug_paint_order,overlays,modal_scope());
                drawing = previous;
            }
#endif
            headless_button_id = 0;
            rendered_dialog_revision = dialog_revision;
            // Shrinking moves focus to More. Growing restores a reachable
            // command when the More button itself has disappeared.
            if (auto* bar = command_bar_of(focus); bar && in_scope(bar,modal_scope())) {
                if (focus->overflow_hidden()) assign_focus(bar);
                if (focus == bar && std::find(interactive.begin(),interactive.end(),bar)==interactive.end()) {
                    auto first = std::find_if(interactive.begin(),interactive.end(),[bar](auto* child) {
                        return child->parent == bar && child->is_tab_stop;
                    });
                    assign_focus(first == interactive.end() ? nullptr : *first);
                }
            }
            if (focus && !in_scope(focus,modal_scope())) {
                assign_focus(nullptr);
                host_text.observe(nullptr);
                ime_composing = false;
            }
        } else {
            commands.push_back(button());
        }
        if (paint_caption) {
            const auto title = window_title_utf8 + (show_renderer ? (gpu ? " [GPU]" : " [CPU]") : "");
            docking::paint_window_frame(*workspace, frame, width, height, dpi, title.c_str(), focused, maximized, chrome_hover, chrome_pressed, commands);
        }
        const auto highlight_node = [&](const ui_node& node, bool fill) {
            const auto first = commands.size();
            const bool transformed = !affine::trivial(node.world_transform);
            const layout::Rect box = transformed ? layout::Rect(node.layout_cache.arranged) : node.bounds;
            const auto clip = transformed ? node.local_hit : node.visible;
            if (fill) drawing::rounded(commands, box, clip, {32, 133, 250, 45}, 0);
            drawing::rounded(commands, box, clip, {32, 133, 250, 255}, 0,
                             static_cast<int>(std::max(1u, (dpi + 48) / 96) * 2));
            if (transformed) drawing::transform(commands, first, node.world_transform, node.visible);
        };
        if (debug_highlight && std::chrono::steady_clock::now() < debug_highlight_until) {
            for (const auto* node : debug_paint_order) {
                if (node->debug_id != debug_highlight) { continue; }
                const auto clip = node->visible;
                if (clip.right > clip.left && clip.bottom > clip.top) {
                    highlight_node(*node, true);
                }
                break;
            }
        }
        if (debug_picking && debug_hover) {
            const auto thickness = std::max(1u, (dpi + 48) / 96) * 2;
            const auto found = std::find_if(debug_paint_order.begin(), debug_paint_order.end(),
                [&](const auto* node) { return node->debug_id == debug_hover && !affine::trivial(node->world_transform); });
            if (found != debug_paint_order.end()) highlight_node(**found, false);
            else drawing::rounded(commands, debug_hover_bounds, debug_hover_bounds, {32, 133, 250, 255}, 0, static_cast<int>(thickness));
        }
#ifdef _WIN32
        if (window) {
            place_ime();
        }
#endif
        if (hosted_input
#ifdef _WIN32
            || window
#endif
        ) {
            animated_spinner = std::any_of(nodes.begin(),nodes.end(),[&](const auto& n){
                return n->kind == UI_SPINNER && owns_input(n.get()) && n->visible.right > n->visible.left && n->visible.bottom > n->visible.top;
            });
        }
#if defined(SUNFLECK_X11)
        sync_xim_focus();
#endif
        if (gallery && !root) {
            gallery_scroll = std::min(gallery_scroll, gallery_scroll_limit(gallery_style, height, dpi));
            append_gallery(commands, palette, width, height, dpi, gallery_scroll, gallery_image);
        }
        if (headless && hosted_command_rendering) {
            hosted_wire_commands.clear();
            hosted_wire_commands.reserve(commands.size());
            for (const auto& c : commands)
                hosted_wire_commands.push_back({c.left,c.top,c.right,c.bottom,c.color});
            hosted_commands = std::move(commands);
            pixels.clear(); // CPU fallback is generated only when explicitly read.
            dirty = false;
            return true;
        }
        hosted_commands.clear();
        if (gpu) {
            dirty = false;
            if (recording) recording->flush(commands);
            if (gpu->present_frame(width,height,commands,display_list)) {
                return true;
            }
            gpu.reset();
            if (renderer != UI_AUTO && renderer != UI_ANGLE) {
                return false;
            }
            update_renderer_title();
            std::fprintf(stderr, "Sunfleck: switching to CPU after GPU presentation failure\n");
        }
        bool rasterized = false;
#ifdef _WIN32
        if (window) {
            dib.render(width, height, commands, PixelOrder::Bgra);
            rasterized = true;
            if (notify_window) {
                // WM_PAINT should present this DIB, not render the same frame again.
                dirty = false;
                InvalidateRect(window, nullptr, FALSE);
                UpdateWindow(window);
            }
        }
#endif
#if defined(SUNFLECK_X11)
        if (display) {
            auto* image = XCreateImage(display, DefaultVisual(display, DefaultScreen(display)),
                DefaultDepth(display, DefaultScreen(display)), ZPixmap, 0, nullptr,
                width, height, 32, 0);
            if (!image) {
                throw std::bad_alloc{};
            }
            const bool native_bgra = image->depth == 24 && image->bits_per_pixel == 32 &&
                image->byte_order == LSBFirst &&
                image->bytes_per_line == width * 4 && image->red_mask == 0xff0000 &&
                image->green_mask == 0xff00 && image->blue_mask == 0xff;
            const auto destroy = [native_bgra](XImage* value) {
                if (native_bgra) {
                    value->data = nullptr;
                }
                XDestroyImage(value);
            };
            std::unique_ptr<XImage, decltype(destroy)> guard(image, destroy);
            if (native_bgra) {
                pixels.render(width, height, commands, PixelOrder::Bgra);
                image->data = reinterpret_cast<char*>(pixels.data());
            } else {
                pixels.render(width, height, commands);
                image->data = static_cast<char*>(std::calloc(image->bytes_per_line, height));
                if (!image->data) {
                    throw std::bad_alloc{};
                }
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const auto* pixel = pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4;
                        XPutPixel(image, x, y, x11_channel(pixel[0], image->red_mask) |
                            x11_channel(pixel[1], image->green_mask) | x11_channel(pixel[2], image->blue_mask));
                    }
                }
            }
            rasterized = true;
            XPutImage(display, window, DefaultGC(display, DefaultScreen(display)), image,
                      0, 0, 0, 0, width, height);
            XSync(display, False);
        }
#endif
        if (!rasterized) {
            pixels.render(width, height, commands);
        }
#ifdef SUNFLECK_MACOS
        if (window && notify_window) {
            window->present(width, height, {pixels.data(), pixels.size()});
        }
#endif
        dirty = false;
        return true;
    }

    void close_window()
    {
        release_pointer(true);
        if (drop_active) leave_drop(*this,*this);
        gpu.reset();
#ifdef _WIN32
        if (window) {
            DestroyWindow(window);
            window = nullptr;
            custom_frame = false;
            dwm_border_color.reset();
        }
#elif defined(SUNFLECK_X11)
        close_x11();
#elif defined(SUNFLECK_MACOS)
        window.reset();
#endif
    }
};

TreeEditScope::TreeEditScope(ui_app& a) : app(a), dispatching(std::exchange(a.dispatching, true)),
    changing(std::exchange(a.changing_tree, true)) {}

TreeEditScope::~TreeEditScope()
{
    app.changing_tree = changing;
    app.dispatching = dispatching;
}

namespace {
// Session slots own stable context addresses used by native window callbacks.
// Park the currently dispatched context before exchanging session ownership.
class SessionScope {
    ui_app& app;
    ui_window* previous;
    bool exchanged;
    void activate(ui_window* target)
    {
        std::swap(static_cast<ui_window_context&>(app), *app.current);
        std::swap(static_cast<ui_window_session&>(app), static_cast<ui_window_session&>(*app.active_session));
        std::swap(static_cast<ui_window_session&>(app), static_cast<ui_window_session&>(*target));
        app.active_session = target;
        std::swap(static_cast<ui_window_context&>(app), *app.current);
        app.application = &app;
        app.session = target;
        app.current->application = &app;
        app.current->session = target;
    }
public:
    SessionScope(ui_app& owner, ui_window* target) : app(owner), previous(owner.active_session), exchanged(target && target != previous)
    {
        if (exchanged) { activate(target); }
    }
    ~SessionScope() { if (exchanged) { activate(previous); } }
};

template<class F> void for_each_session(ui_app& app, F operation)
{
    { SessionScope scope(app, &app.primary_window); operation(); }
    for (const auto& window : app.windows) { SessionScope scope(app, window.get()); operation(); }
}

class WindowScope {
    ui_app& app;
    SessionScope session_scope;
    ui_window_context* previous;
    bool exchanged;
public:
    WindowScope(ui_app& owner, ui_window_context* target) : app(owner), session_scope(owner, target->session), previous(owner.current), exchanged(target != previous)
    {
        if (exchanged) {
            std::swap(static_cast<ui_window_context&>(app), *previous);
            std::swap(static_cast<ui_window_context&>(app), *target);
            app.current = target;
        }
    }
    ~WindowScope()
    {
        if (exchanged) {
            std::swap(static_cast<ui_window_context&>(app), *app.current);
            std::swap(static_cast<ui_window_context&>(app), *previous);
            app.current = previous;
        }
    }
};
ui_window_context& main_window(ui_app& app)
{
    return app.current == app.main_state.get() ? static_cast<ui_window_context&>(app) : *app.main_state;
}

void cancel_window_capture(ui_app& app, ui_window_context& context)
{
    if (!context.captured_control) return;
    WindowScope window(app, &context == &app ? app.current : &context);
    app.release_pointer(true);
}

template<class Retired>
void cancel_retired_capture(ui_app& app, Retired retired)
{
    const auto clear = [&](ui_window_context& context) {
        if (context.captured_control && retired(context.captured_control)) cancel_window_capture(app, context);
    };
    clear(main_window(app));
    for (auto& [id, window] : app.dock_windows) {
        (void)id;
        clear(window.get() == app.current ? static_cast<ui_window_context&>(app) : *window);
    }
}

#ifdef SUNFLECK_MACOS
bool macos_event(void* user, const macos::Event& event, std::string* output)
{
    auto* context = static_cast<ui_window_context*>(user);
    auto& app = *context->application;
    WindowScope scope(app, context);
    struct CallbackScope {
        ui_app& app;
        ~CallbackScope() { --app.window_callback_depth; }
    } callback_scope{app};
    ++app.window_callback_depth;
    if (app.closing || app.render_failed) {
        return false;
    }
    using macos::Event;
    try {
        switch (event.kind) {
        case Event::resize:
            app.width = event.x;
            app.height = event.y;
            app.dpi = static_cast<unsigned>(event.value);
            app.dirty = true;
            return true;
        case Event::close:
            app.request_close(UI_CLOSE_SYSTEM);
            return true;
        case Event::focus:
            app.set_window_focus(event.value != 0);
            if (!app.focused) app.dismiss_commands(-1,-1);
            if (!app.focused && app.host_pointer_down) {
                app.cancel_pointer(app.pointer_x, app.pointer_y);
            }
            app.reset_caret();
            return true;
        default:
            break;
        }
        if (app.active_session->modal_child || !app.opened || app.width <= 0 || app.height <= 0) {
            return false;
        }
        if (app.dirty && !app.render()) {
            app.render_failed = true;
            return false;
        }
        const auto x = event.x, y = event.y;
        if (event.kind == Event::drag) {
            return deliver_drag(app,static_cast<ui_drag_action>(event.value),x,y,event.drag_kinds,
                                UI_DROP_EFFECT_COPY,event.payload,event.chosen) == UI_DROP_EFFECT_COPY;
        }
        if (event.kind == Event::pointer) {
            app.hover(x, y);
            if (event.value == UI_POINTER_DOWN) {
                app.host_pointer_down = true;
                app.pressed_control = app.hovered_control;
                app.begin_drag(x, y, (event.modifiers & UI_KEY_SHIFT) != 0);
                app.dirty = true;
            } else if (event.value == UI_POINTER_MOVE) {
                if (!app.pointer_handled(UI_POINTER_MOVE, x, y) && app.dragged_control) {
                    app.update_drag_value(*app.dragged_control, x, y);
                }
            } else if (std::exchange(app.host_pointer_down, false) || app.captured_control) {
                auto* pressed = std::exchange(app.pressed_control, nullptr);
                app.dirty = true;
                if (!app.end_pointer_event(x, y)) {
                    if (app.dragged_control) {
                        app.finish_drag(x, y);
                    } else if ((app.workspace && app.workspace->drag.prepared) ||
                               (pressed && pressed == app.hovered_control) || !app.root) {
                        app.click(x, y);
                    }
                }
            }
            return true;
        }
        if (event.kind == Event::context_menu) {
            app.context_menu(x, y);
            return true;
        }
        if (event.kind == Event::scroll) {
            app.scroll_pixels(event.value, x, y, (event.modifiers & UI_KEY_SHIFT) != 0);
            return true;
        }

        auto* editor = app.focused && app.focus && is_editor(app.focus->kind) && app.in_scope(app.focus,app.modal_scope()) &&
                       app.focus->is_enabled() ? app.focus : nullptr;
        if (event.kind == Event::copy || event.kind == Event::cut) {
            if (!editor || editor->kind == UI_PASSWORD_BOX) {
                return false;
            }
            const auto [first, last] = editor->selection();
            if (first == last) {
                return false;
            }
            *output = utf8_text::encode(std::wstring_view(editor->text).substr(first, last - first));
            if (event.kind == Event::cut) app.replace_selection(*editor,{});
            return true;
        }
        const auto key = event.value;
        if (event.kind == Event::key) {
            const auto gesture = key >= 'a' && key <= 'z' ? key - 'a' + 'A' : key;
            if (app.native_key_down(gesture == 127 ? UI_KEY_BACKSPACE : gesture, event.modifiers, event.repeat)) {
                return true;
            }
            const bool shift = (event.modifiers & UI_KEY_SHIFT) != 0;
            const bool control = (event.modifiers & UI_KEY_CTRL) != 0;
            if (editor && gesture == 'A' && control) {
                editor->set_text_selection(0, editor->text.size());
                app.reset_caret();
                return true;
            }
            if (key == '\t') {
                app.key(true, shift, 0);
                return true;
            }
            if (editor && editor->grid_cell_editor &&
                (key == '\r' || key == 27)) {
                binding_app_error(&app, ui_data_grid_finish_edit(editor, key == '\r'));
                return true;
            }
            if (key == 27) {
                app.cancel_pointer(app.pointer_x, app.pointer_y);
                app.dismiss_overlay();
                return true;
            }
            if (key >= macos::left && key <= macos::forward_delete) {
                const auto edit_key = static_cast<ui_app::EditKey>(key - macos::left);
                if (!editor && (key == macos::home || key == macos::end)) {
                    app.command_edge(key == macos::end);
                } else if (!app.editor_key(edit_key, shift, control) && key <= macos::down) {
                    app.key(false, false, key == macos::left || key == macos::up ? -5 : 5, true, key >= macos::up);
                }
                return true;
            }
            if (!editor && (key == ' ' || key == '\r')) {
                app.key(false, false, 0);
                return true;
            }
            if (key != '\r' && key != 127 && key != '\b') {
                return false;
            }
        }
        if (!editor) {
            return false;
        }
        if (event.kind == Event::key && key != '\r') {
            app.backspace(*editor);
        } else {
            auto value = event.kind == Event::text ? utf8_text::decode(event.characters) : std::wstring(1, L'\n');
            if (!app.allows_line_breaks(*editor)) {
                value.erase(std::find_if(value.begin(), value.end(), [](wchar_t ch) { return ch < L' '; }), value.end());
            }
            if (value.empty()) {
                return true;
            }
            app.replace_selection(*editor,value);
        }
        return true;
    } catch (...) {
        app.render_failed = true;
        return false;
    }
}
#endif
}

namespace {
ui_result check(const ui_app* app)
{
    if (!app) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->owner != std::this_thread::get_id()) { return UI_ERROR_WRONG_THREAD; }
    return app->reading_cell || app->drawing || (app->workspace && app->workspace->painting) ? UI_ERROR_INVALID_STATE : UI_OK;
}

std::wstring decode_ui_text(const char* utf8)
{
    return utf8_text::decode(utf8);
}

bool indexed(ui_node_kind kind);
bool has_value(ui_node_kind kind);

bool accepts_child(const ui_node& parent, ui_node_kind child)
{
    if (parent.kind == UI_BUTTON && !parent.icon_name.empty() && !parent.component) return false;
    return devtools::accepts_child(parent.kind, parent.children.size(), child);
}

struct FleckAnchor {
    ui_node* node;
    const std::string* id;
    std::size_t offset;
};

static ui_result apply_column_size(ui_node& grid, uint32_t index, const grid_layout::Track& size)
{
    auto& col = grid.table->columns[index];
    if (size == col.size) return UI_OK;
    if (size.unit == grid_layout::Unit::pixels && !size.value)
        for (const auto* row : grid.item_panel().children)
            if (row->cell_edit && row->cell_edit->column == index) return UI_ERROR_INVALID_STATE;
    col.size = size;
    if (size.unit == grid_layout::Unit::pixels) {
        const bool changed = col.width != size.value;
        col.width = size.value;
        grid.table->visible_cells.reset();
        queue_items_refresh(grid);
        if (changed) notify_grid_change(grid, UI_GRID_COLUMN_WIDTH_CHANGED, index);
    } else {
        // Reactivating a zero-width column must replace its collapsed placeholder
        // before Auto can measure the real cell. Its last pixel width is still zero.
        if (!col.width) {
            grid.table->visible_cells.reset();
            queue_items_refresh(grid);
        }
        invalidate_layout(grid, UI_PROPERTY_AFFECTS_MEASURE);
        binding_app_dirty(grid.owner);
    }
    return UI_OK;
}

namespace {
using ResourceValues = std::map<std::string,BindingValue>;

// During an update, substitute the proposed dictionary without publishing it.
struct ResourceChange {
    const ResourceValues* current = nullptr;
    const ResourceValues* proposed = nullptr;
    const ui_node* attaching = nullptr;
    ui_node* parent = nullptr;
    const BindingValue* find(const ResourceValues& dictionary, const std::string& key) const {
        const auto& values = current == &dictionary ? *proposed : dictionary;
        auto found = values.find(key);
        return found == values.end() ? nullptr : &found->second;
    }
};
ui_result apply_resource_value(ui_node& node, ui_property property, ui_value_precedence layer, const std::optional<BindingValue>& value)
{
    struct Guard {
        ui_node& node;
        bool previous;
        ~Guard() { node.applying_resource = previous; }
    } guard{node,std::exchange(node.applying_resource,true)};
    return value ? ui_node_set_property_layer(&node,property,layer,&value->value)
                 : ui_node_clear_property_layer(&node,property,layer);
}
// Resolve the scope before interpreting a Fleck literal for a particular target.
ui_result lookup_resource(ui_node& node, const std::string& key, const ResourceChange& change,
                          std::optional<BindingValue>& result)
{
    for (auto* owner = &node; owner; owner = owner == change.attaching ? change.parent : owner->inheritance_parent()) {
        if (!owner->resources) continue;
        if (auto value = change.find(owner->resources->overrides,key)) { result = *value; return UI_OK; }
        auto found = owner->resources->declarations.find(key);
        if (found != owner->resources->declarations.end()) {
            result.emplace();
            result->value.kind = UI_VALUE_STRING;
            result->text = found->second;
            result->repoint();
            return UI_OK;
        }
    }
    auto value = change.find(node.owner->application_resources,key);
    if (!value) value = change.find(node.owner->theme_values,key);
    if (value) result = *value;
    return UI_OK;
}
ui_result resolve_style_resource(ui_node& node, ui_property property, const std::string& key,
                                 const ResourceChange& change, std::optional<BindingValue>& result)
{
    if (auto status = lookup_resource(node,key,change,result); status != UI_OK) return status;
    if (result && result->value.kind == UI_VALUE_STRING) {
        BindingValue parsed;
        if (!fleck::style_value(node.kind,properties::name(property),result->text,property,parsed))
            return UI_ERROR_INVALID_ARGUMENT;
        result = std::move(parsed);
    } else if (result) {
        ui_property_descriptor descriptor{sizeof(descriptor),1};
        if (ui_property_describe(node.kind,property,&descriptor) != UI_OK) return UI_ERROR_INVALID_ARGUMENT;
        auto& v = result->value;
        if (v.kind == UI_VALUE_INT && descriptor.kind == UI_VALUE_DOUBLE) {
            v.kind = UI_VALUE_DOUBLE;
            v.number = static_cast<double>(v.integer);
        } else if (v.kind == UI_VALUE_BOOL && property == UI_PROPERTY_VALUE && devtools::boolean_target(node.kind)) {
            v.kind = UI_VALUE_INT;
        }
    }
    return UI_OK;
}
bool column_resource_size(const BindingValue& data, grid_layout::Track& size)
{
    const auto& v = data.value;
    if (v.kind == UI_VALUE_STRING) return grid_column_size(data.text,size);
    if (v.kind == UI_VALUE_LENGTH && v.integer == UI_LENGTH_AUTO) {
        size = {grid_layout::Unit::automatic, 1};
        return true;
    }
    size.unit = grid_layout::Unit::pixels;
    if (v.kind == UI_VALUE_INT) size.value = static_cast<double>(v.integer);
    else if (v.kind == UI_VALUE_DOUBLE || (v.kind == UI_VALUE_LENGTH && v.integer == UI_LENGTH_PIXELS)) size.value = v.number;
    else return false;
    return std::isfinite(size.value) && (size.value == 0 || (size.value >= 16 && size.value <= visual_layout::maximum_extent));
}
struct ResourceUpdate {
    ui_node* node;
    ui_property property;
    ui_value_precedence layer;
    std::optional<BindingValue> previous, selected;
    ui_node::TriggerSetter* trigger = nullptr;
    uint32_t column = UINT32_MAX;
    std::wstring header;
    grid_layout::Track size;
};

// Stage column updates alongside property layers. A bad value must not partially
// update other targets of the same key, or rebuild a template for a header change.
ui_result prepare_column_resources(ui_node& node, const ResourceChange& change,
                                   std::vector<ResourceUpdate>& changes, const std::string* changed_key)
{
    if (!node.table) return UI_OK;
    const auto matches = [&](const std::string& key) { return !key.empty() && (!changed_key || *changed_key == key); };
    for (uint32_t i = 0; i < node.table->columns.size(); ++i) {
        auto& col = node.table->columns[i];
        if (matches(col.header_resource)) {
            ResourceUpdate update{&node, UI_PROPERTY_HEADER, UI_PRECEDENCE_LOCAL};
            if (auto status = lookup_resource(node,col.header_resource,change,update.selected); status != UI_OK) return status;
            if (update.selected && update.selected->value.kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
            try { update.header = utf8_text::decode(update.selected ? update.selected->text : col.path); }
            catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
            update.column = i;
            if (update.header != col.header) changes.push_back(std::move(update));
        }
        if (matches(col.width_resource)) {
            ResourceUpdate update{&node, UI_PROPERTY_WIDTH, UI_PRECEDENCE_LOCAL};
            if (auto status = lookup_resource(node,col.width_resource,change,update.selected); status != UI_OK) return status;
            update.size = {grid_layout::Unit::pixels,120};
            if (update.selected && !column_resource_size(*update.selected,update.size)) return UI_ERROR_INVALID_ARGUMENT;
            update.column = i;
            if (update.size != col.size) changes.push_back(std::move(update));
        }
    }
    return UI_OK;
}
ui_result resolve_trigger_resource(ui_node& node, const ui_node::TriggerSetter& trigger,
                                   const ResourceChange& change, std::optional<BindingValue>& result)
{
    if (trigger.resource_key.empty()) return UI_OK;
    if (auto status = resolve_style_resource(node,trigger.property,trigger.resource_key,change,result); status != UI_OK)
        return status;
    return result ? properties::validate(node,trigger.property,result->value) : UI_OK;
}
ui_result prepare_resource_updates(ui_node& node, const ResourceChange& change, std::vector<ResourceUpdate>& changes,
                                   const std::string* changed_key = nullptr)
{
    if (auto status = prepare_column_resources(node,change,changes,changed_key); status != UI_OK) return status;
    for (auto& trigger : node.triggers) {
        if (trigger.resource_key.empty() || (changed_key && trigger.resource_key != *changed_key)) continue;
        ResourceUpdate update{&node,trigger.property,UI_PRECEDENCE_TRIGGER,trigger.resolved,{},&trigger};
        if (auto status = resolve_trigger_resource(node,trigger,change,update.selected); status != UI_OK) return status;
        if (!update.previous && !update.selected) continue;
        if (update.previous && update.selected && update.previous->equals(*update.selected)) continue;
        changes.push_back(std::move(update));
    }
    for (const auto& [property,layer,key] : node.resource_references) {
        if (changed_key && *changed_key != key) continue;
        ResourceUpdate update{&node,property,layer};
        if (auto status = resolve_style_resource(node,property,key,{},update.previous); status != UI_OK) return status;
        if (auto status = resolve_style_resource(node,property,key,change,update.selected); status != UI_OK) return status;
        if (!update.previous && !update.selected) continue;
        if (update.previous && update.selected && update.previous->equals(*update.selected)) continue;
        if (update.selected) {
            if (auto status = properties::validate(node,property,update.selected->value); status != UI_OK) return status;
        }
        changes.push_back(std::move(update));
    }
    return UI_OK;
}
ui_result apply_resource_update(ResourceUpdate& update, bool undo)
{
    if (update.column != UINT32_MAX) {
        auto& node = *update.node;
        auto& col = node.table->columns[update.column];
        if (update.property == UI_PROPERTY_HEADER) {
            col.header.swap(update.header);
            binding_app_dirty(node.owner);
            return UI_OK;
        }
        const auto previous = col.size;
        auto status = apply_column_size(node,update.column,update.size);
        if (status == UI_OK) update.size = previous;
        return status;
    }
    auto& value = undo ? update.previous : update.selected;
    if (!update.trigger) return apply_resource_value(*update.node,update.property,update.layer,value);
    update.trigger->resolved = std::move(value);
    return properties::update_triggers(*update.node);
}
void undo_resource_updates(std::vector<ResourceUpdate>& changes, size_t applied)
{
    while (applied > 0) {
        apply_resource_update(changes[--applied],true);
    }
}
ui_result apply_resource_updates(std::vector<ResourceUpdate>& changes)
{
    for (size_t i = 0; i < changes.size(); ++i) {
        if (auto status = apply_resource_update(changes[i],false); status != UI_OK) {
            undo_resource_updates(changes,i + (changes[i].trigger ? 1 : 0));
            return status;
        }
    }
    return UI_OK;
}

}
static ui_node::TriggerSetter decode_trigger(ui_node& node,const fleck::Element& element,
                                              const std::string& scope,std::string_view field,const std::string& text)
{
    ui_node::TriggerSetter trigger{};
    if (!fleck::trigger_setter(node.kind,field.substr(9),text,
        trigger.order,trigger.conditions,trigger.property,trigger.value,trigger.resource_key) ||
        (trigger.resource_key.empty() && properties::validate(node,trigger.property,trigger.value.value) != UI_OK))
        throw std::range_error("Invalid Trigger Setter");
    if (trigger.conditions.empty()) {
        const auto index = std::to_string(trigger.order);
        const auto prefix = scope+".DataPath."+index;
        for (size_t i = 0;; ++i) {
            const auto suffix = i ? index+"."+std::to_string(i) : index;
            auto path = element.properties.find(scope+".DataPath."+suffix);
            auto value = element.properties.find(scope+".DataValue."+suffix);
            if (i && path == element.properties.end() && value == element.properties.end()) break;
            if (path == element.properties.end() || !binding_path(path->second) || value == element.properties.end())
                throw std::range_error("Invalid DataTrigger condition");
            trigger.data.push_back({path->second,value->second});
        }
        const auto count = [&](const std::string& key) {
            auto extra = element.properties.lower_bound(key+".");
            size_t size = 1;
            while (extra != element.properties.end() && extra->first.starts_with(key+".")) { ++size; ++extra; }
            return size;
        };
        if (count(prefix) != trigger.data.size() || count(scope+".DataValue."+index) != trigger.data.size())
            throw std::range_error("Non-contiguous data conditions");
    }
    return trigger;
}

static ui_node* items_destination(ui_node& host, ui_node& root)
{
    if (!fleck::items_template(host.kind) || !host.component || !fleck::native_template(host.component->declaration))
        return nullptr;
    ui_node* presenter = nullptr;
    auto visit = [&](auto& self, ui_node& node) -> void {
        if (node.component_scope != host.component) return;
        if (node.is_items_presenter) {
            if (presenter) throw std::range_error("Duplicate ItemsPresenter");
            presenter = &node;
            return;
        }
        for (auto* child : node.children) self(self,*child);
    };
    visit(visit,root);
    if (!presenter) throw std::range_error("Collection template requires ItemsPresenter");
    presenter->orientation = host.orientation;
    presenter->wrap_items = host.wrap_items;
    presenter->spacing = host.spacing;
    return presenter;
}

static ui_node* content_destination(ui_node& host)
{
    if (!host.component || !fleck::native_template(host.component->declaration)) return &host;
    ui_node* presenter=nullptr;
    auto visit=[&](auto& self,ui_node* part)->void {
        if (part->component_scope!=host.component) return;
        if (part->kind==UI_CONTENT_PRESENTER) {
            if (presenter || part->content_template) throw std::range_error("Expected one untemplated ContentPresenter");
            presenter=part;
            return;
        }
        for (auto* child : part->children) self(self,child);
    };
    for (auto* child : host.children) visit(visit,child);
    if (!presenter) throw std::range_error("ContentTemplate requires a ContentPresenter");
    return presenter;
}

// Preserve declaration order for public lookup and refresh. Small templates
// use a linear scan. Only build an index while staging larger trees.
struct FleckNames {
    struct Key {
        std::string_view id;
        const ui_component* scope;
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        size_t operator()(const Key& key) const noexcept {
            return std::hash<std::string_view>{}(key.id) ^ std::hash<const ui_component*>{}(key.scope);
        }
    };
    std::vector<ui_node*> ordered;
    std::optional<std::unordered_map<Key, ui_node*, Hash>> index;

    static Key key(const ui_node& node) { return {node.fleck_id, node.component_scope.get()}; }

    ui_node* find(Key target) const {
        if (index) {
            const auto it = index->find(target);
            return it == index->end() ? nullptr : it->second;
        }
        for (auto* node : ordered) if (key(*node) == target) return node;
        return nullptr;
    }

    void add(ui_node& node) {
        constexpr size_t threshold = 32;
        if (ordered.size() == threshold) {
            index.emplace();
            index->reserve(threshold * 2);
            for (auto* previous : ordered) index->emplace(key(*previous), previous);
        }
        const auto id = key(node);
        if (index ? !index->emplace(id, &node).second : find(id) != nullptr)
            throw std::range_error("Duplicate Fleck Id");
        ordered.push_back(&node);
    }

    bool resolve(const FleckAnchor& anchor) const {
        auto* target = find({*anchor.id, anchor.node->component_scope.get()});
        if (!target || target == anchor.node) return false;
        anchor.node->anchor = target;
        return true;
    }

    // Discard borrowed keys before refresh moves strings into reused nodes.
    void finish_lookup() { index.reset(); }
    void clear() { finish_lookup(); ordered.clear(); }
};

ui_node* stage_fleck_node(ui_app* app, const fleck::Element& element, ui_node* parent,
                          std::vector<std::unique_ptr<ui_node>>& staged, FleckNames& named,
                          std::vector<FleckAnchor>& anchors, std::size_t& offset, ui_model* model = nullptr,
                          std::shared_ptr<ui_component> scope = {})
{
    offset = element.offset;
    auto node = std::make_unique<ui_node>();
    node->debug_id = devtools::next_id(app);
    node->location = element.location;
    node->location.source_uri = element.source_uri;
    node->owner = app;
    node->window_owner = app->active_session;
    node->parent = parent;
    if (element.projected && scope) {
        node->content_owner = scope->host;
        scope = scope->host->component_scope;
    }
    node->component_scope = scope;
    if (element.kind == UI_CONTENT_PRESENTER && scope && fleck::native_template(scope->declaration))
        node->presented_button = scope->host;
    node->source_uri = element.source_uri;
    node->scope_path = scope ? scope->host->scope_path + "/" + (scope->host->fleck_id.empty() ? "@" + std::to_string(scope->host->debug_id) : scope->host->fleck_id) + ":" + scope->type->key.first + ":" + scope->type->key.second : "";
    node->set_kind(element.kind);
    node->equal_width = element.kind == UI_TAB_VIEW;
    node->enabled = element.enabled;
    const bool template_root = scope && scope->host == parent && fleck::native_template(scope->declaration);
    if (parent && !(template_root ? devtools::accepts_child(UI_PANEL, 0, node->kind) :
        parent->is_items_presenter && node->content_owner ?
            devtools::accepts_child(node->content_owner->kind, parent->children.size(), node->public_kind()) :
            accepts_child(*parent, node->public_kind()))) {
        throw std::range_error("Invalid child for parent");
    }
    const bool collection_bound = is_selector(node->kind) && std::any_of(element.bindings.begin(),element.bindings.end(),
        [](const auto& binding){ return binding.property == UI_PROPERTY_ITEMS_SOURCE; });
    if (element.has_value && (!has_value(node->kind) || (indexed(node->kind)
        ? !collection_bound && element.value >= std::max<size_t>(1, fleck::native_template(element) ?
            element.supplied_content.size() : element.children.size())
        : !devtools::range_control(node->kind) && element.value > devtools::value_maximum(node->kind)))) {
        throw std::range_error("Invalid initial value for component");
    }
    node->text = decode_ui_text(element.text.c_str());
    if (element.properties.contains(".NumericBox")) {
        ui_numeric_options options{};
        if (const auto it = element.properties.find(".Numeric.Culture"); it != element.properties.end())
            node->culture_override = culture::find(it->second);
        if (!numeric_box::configure(element.properties, options) || ui_numeric_box_configure(node.get(), &options) != UI_OK)
            throw std::range_error("Invalid NumericBox settings or initial value");
    }
    node->caret = node->text.size();
    node->value = element.has_value ? element.value : node->kind == UI_SPLIT_VIEW || node->kind == UI_DOCK_SPLIT ? 50 : 0;
    if (node->kind == UI_SLIDER) {
        node->slider_value = node->value;
        if (const auto it = element.properties.find(".SliderValue"); it != element.properties.end()) {
            BindingValue parsed;
            if (binding_parse_value(it->second, UI_VALUE_DOUBLE, parsed) != UI_OK)
                throw std::range_error("Invalid Slider value");
            node->slider_value = parsed.value.number;
        }
    }
    if (node->kind == UI_DIALOG && node->value) ++app->dialog_revision;
    node->fleck_value = node->value;
    node->dock_title = element.text;
    node->dock_capabilities = element.dock_capabilities;
    node->dock_icon = element.dock_icon;
    (void)utf8_text::decode(node->dock_icon);
    node->dock_min_width = element.properties.contains("MinWidth") || element.layout.min_width > 0 ? std::max(32.0,element.layout.min_width) : element.dock_min_width;
    node->dock_min_height = element.properties.contains("MinHeight") || element.layout.min_height > 0 ? std::max(32.0,element.layout.min_height) : element.dock_min_height;
    node->expanded = node->kind == UI_TREE_ITEM && node->value != 0;
    node->height = element.height;
    node->layout = element.layout;
    node->weight = element.weight;
    node->dock = element.dock;
    node->spacing = element.spacing;
    node->padding = element.padding;
    if (element.kind==UI_DATA_GRID) {
        node->table = std::make_unique<DataGridState>();
        if (auto it = element.properties.find(".FrozenColumnCount"); it != element.properties.end())
            node->table->frozen_count = static_cast<uint32_t>(std::stoul(it->second));
        if (auto it = element.properties.find(".RowDepthPath"); it != element.properties.end()) node->table->depth_path = it->second;
        const auto mode = element.properties.find(".SelectionMode");
        node->table->multiple = mode != element.properties.end() && mode->second == "Multiple";
        const auto unit = element.properties.find(".SelectionUnit");
        if (unit != element.properties.end() && unit->second == "Cell") node->table->cell_selection.emplace();
        auto parse_visual = [&](const std::string& xml) {
            fleck::Page page;
            ui_fleck_diagnostic diagnostic{};
            if (!fleck::parse(xml,page,diagnostic) || page.document_kind != "Window")
                throw std::range_error("Invalid DataGrid template");
            components::expand(app->component_registry,page.root);
            return std::move(page.root);
        };
        auto parse_edit = [&](const std::string& xml) {
            auto visual = std::make_shared<fleck::Element>(parse_visual(xml));
            if (!fleck::prepare_cell_editor(*visual))
                throw std::range_error(fleck::cell_editor_error);
            return visual;
        };
        if (auto presenter = element.properties.find(".RowPresenter"); presenter != element.properties.end()) {
            auto row = std::make_shared<fleck::Element>();
            row->kind = UI_GRID;
            row->spacing = 0;
            bool inserted = false;
            for (unsigned i = 0; ; ++i) {
                if (presenter->second == std::to_string(i)) {
                    node->table->presenter = i;
                    fleck::Element slot;
                    slot.kind = UI_GRID;
                    slot.properties.emplace(".Presenter", "");
                    row->children.push_back(std::move(slot));
                    inserted = true;
                }
                auto layer = element.properties.find(".RowLayer."+std::to_string(i));
                if (layer == element.properties.end()) break;
                row->children.push_back(parse_visual(layer->second));
            }
            if (!inserted || element.properties.contains(".ItemTemplate"))
                throw std::range_error("Invalid DataGridCellsPresenter position");
            node->item_template = std::move(row);
        }
        for (unsigned i=0; i<UINT32_MAX; ++i) {
            const auto suffix = "."+std::to_string(i);
            auto path = element.properties.find(".ColumnPath"+suffix);
            auto cell = element.properties.find(".ColumnTemplate"+suffix);
            auto selector = element.properties.find(".ColumnSelector"+suffix);
            if (path==element.properties.end() && cell==element.properties.end() && selector==element.properties.end()) break;
            DataGridColumn column;
            if (selector != element.properties.end()) {
                column.selector_path = selector->second;
                const auto prefix = ".CellKey"+suffix+".";
                for (auto it = element.properties.lower_bound(prefix); it != element.properties.end() && it->first.starts_with(prefix); ++it)
                    column.templates.emplace(it->first.substr(prefix.size()),std::make_shared<fleck::Element>(parse_visual(it->second)));
            }
            if (auto edit = element.properties.find(".ColumnEditTemplate"+suffix); edit != element.properties.end())
                column.edit_template = parse_edit(edit->second);
            if (auto path = element.properties.find(".ColumnEditSelector"+suffix); path != element.properties.end()) {
                column.edit_selector_path = path->second;
                const auto prefix = ".EditKey"+suffix+".";
                for (auto it = element.properties.lower_bound(prefix); it != element.properties.end() && it->first.starts_with(prefix); ++it)
                    column.edit_templates.emplace(it->first.substr(prefix.size()),parse_edit(it->second));
            }
            if (path != element.properties.end()) column.path = path->second;
            if (cell != element.properties.end()) {
                column.cell_template = std::make_shared<fleck::Element>(parse_visual(cell->second));
            }
            auto header = element.properties.find(".ColumnHeader"+suffix);
            column.header = utf8_text::decode(header==element.properties.end() ? column.path : header->second);
            if (auto width=element.properties.find(".ColumnWidth"+suffix);width!=element.properties.end()) {
                if (!grid_column_size(width->second,column.size)) throw std::range_error("Invalid column width");
                if (column.size.unit == grid_layout::Unit::pixels) column.width = column.size.value;
            }
            if (auto it = element.properties.find(".ColumnHeaderPath"+suffix); it != element.properties.end()) column.header_path = it->second;
            if (auto it = element.properties.find(".ColumnWidthPath"+suffix); it != element.properties.end()) column.width_path = it->second;
            if (auto it = element.properties.find(".ColumnHeaderResource"+suffix); it != element.properties.end()) column.header_resource = it->second;
            if (auto it = element.properties.find(".ColumnWidthResource"+suffix); it != element.properties.end()) column.width_resource = it->second;
            column.write_width = element.properties.contains(".ColumnWriteWidth"+suffix);
            column.one_time = element.properties.contains(".ColumnOneTime"+suffix);
            column.explicit_update = element.properties.contains(".ColumnExplicit"+suffix);
            column.editable = !column.one_time && !element.properties.contains(".ColumnReadOnly"+suffix);
            node->table->columns.push_back(std::move(column));
        }
        node->table->automatic = node->table->columns.empty();
    }
    if (element.properties.contains("DataContext")) node->has_local_data_context = true;
    for (const auto& [name,text] : element.properties) {
        if (drawing::shape_kind(node->kind) && (name=="Fill" || name=="Stroke")) {
            BindingValue value;
            if (binding_parse_value(text,UI_VALUE_COLOR,value)!=UI_OK) throw std::range_error("Invalid shape color");
            auto brush=std::make_shared<drawing::Brush>(); brush->color=uint32_t(value.value.integer);
            node->brushes[name=="Fill" ? UI_BRUSH_BACKGROUND : UI_BRUSH_OUTLINE]=std::move(brush);
            continue;
        }
        if (control_options::supports(node->kind, name)) {
            const auto value = control_options::parse(name, text);
            if (!value) throw std::range_error("Invalid control property");
            if (node->kind == UI_LINE) node->line_coordinates[control_options::coordinate(name)] = *value;
            else if (node->kind == UI_DIALOG) node->overlay_opacity = *value;
            else if (node->kind == UI_INFO_BAR) node->severity = static_cast<ui_info_severity>(int(*value));
            else node->text_selectable = *value != 0;
            continue;
        }
        if (drawing::shape_kind(node->kind) && name=="StrokeThickness") {
            if (!numeric_literal::real_literal(text,node->stroke_thickness) || node->stroke_thickness<0 || node->stroke_thickness>4096)
                throw std::range_error("Invalid stroke thickness");
            continue;
        }
        if (node->kind==UI_PATH && name=="Data") {
            auto path=drawing::parse_path(text);
            if (!path) throw std::range_error("Invalid path");
            node->geometry=std::make_shared<drawing::Geometry>(std::move(*path)); continue;
        }
        if (name.starts_with(".Trigger.")) {
            node->triggers.push_back(decode_trigger(*node,element,"",name,text));
            continue;
        }
        if (name.starts_with(".Resource.")) {
            if (!node->resources) node->resources = std::make_unique<ui_node::Resources>();
            node->resources->declarations.emplace(name.substr(10),text);
            continue;
        }
        if (name == "CommandParameter") {
            auto& parameter = node->command_parameter.emplace();
            parameter.text = text;
            parameter.value.kind = UI_VALUE_STRING;
            parameter.repoint();
            continue;
        }
        if (name == "DragText") { node->drag_text = text; continue; }
        if (name == "AllowDrop") {
            node->allow_text_drop = text == "true";
#ifdef _WIN32
            app->may_accept_text_drop |= node->allow_text_drop;
#endif
            continue;
        }
        if (name == ".StyleKey") { node->style_key = text; continue; }
        if (auto key = fleck::pointer_binding(name)) { node->pointer_commands.emplace(*key,text); continue; }
        if (auto key = fleck::key_binding_code(name)) { node->input_bindings[*key] = {text, false}; continue; }
        if (name.starts_with(".CommandBinding.")) { node->command_paths.emplace(name.substr(16),text); continue; }
        if (name == ".RoutedCommand") { node->routed_command = text; continue; }
        if (name.starts_with(".State.")) {
            const auto split = name.find('/',7);
            if (split == name.npos || ui_node_register_visual_state(node.get(), name.substr(7,split-7).c_str(),
                name.substr(split+1).c_str(), text.empty() ? nullptr : text.c_str()) != UI_OK)
                throw std::range_error("Invalid VisualState declaration");
            continue;
        }
        if (name==".CurrencySync") { node->sync_currency=text=="true"; continue; }
        if (name==".NumericBox" || name.starts_with(".Numeric.")) continue;
        if (name==".BindingGroup") { node->binding_group=text; continue; }
        if (name.starts_with(".Priority.")) { node->binding_priorities.emplace(name.substr(10),text); continue; }
        if (name.starts_with(".Conversion.")) {
            fleck::Conversion conversion;
            auto path=name.substr(12);
            if (path!=fleck::conversion_path(text) || !fleck::parse_conversion(text,conversion))
                throw std::range_error("Invalid binding converter or input paths");
            conversion.inputs.insert(conversion.inputs.begin(),std::move(conversion.converter));
            node->binding_conversions.emplace(path,std::move(conversion.inputs));
            continue;
        }
        if (name==".ContainerPath" || name.starts_with(".Container/")) {
            if (!node->container_styles) node->container_styles = std::make_unique<ui_node::ContainerStyles>();
            auto& styles = *node->container_styles;
            if (name==".ContainerPath") {
                styles.path = text;
                continue;
            }
            const auto split = name.find('/',11);
            auto& style = styles.cases[name.substr(11,split-11)];
            const auto field = name.substr(split+1);
            const auto kind = item_container_kind(node->kind);
            if (field=="Key") style.key = text;
            else if (field==".TemplateName") style.control_template.second = text;
            else if (field==".TemplateNamespace") style.control_template.first = text;
            else if (field.starts_with(".Trigger.")) {
                ui_node probe(app,kind);
                style.triggers.push_back(decode_trigger(probe,element,name.substr(0,split+1),field,text));
            } else if (field.starts_with(".DynamicStyle.")) {
                ui_property property;
                if (!fleck::dynamic_style_target(kind,std::string_view(field).substr(14),text,property))
                    throw std::range_error("Invalid container resource reference");
                style.references.push_back({property,UI_PRECEDENCE_STYLE,text});
            } else if (!field.starts_with(".DataPath.") && !field.starts_with(".DataValue.")) {
                BindingValue parsed;
                ui_property property;
                if (!fleck::style_value(kind,field,text,property,parsed))
                    throw std::range_error("Invalid container style setter");
                ui_node probe(app,kind);
                if (ui_node_set_property_layer(&probe,property,UI_PRECEDENCE_STYLE,&parsed.value)!=UI_OK)
                    throw std::range_error("Invalid container style value");
                style.setters.emplace(property,std::move(parsed));
            }
            continue;
        }
        if (name==".SelectedValuePath") { node->selected_value_path=text; continue; }
        if (name==".SelectionSelectorPath" || name==".SelectionTemplate" || name.starts_with(".SelectionTemplateKey.")) {
            if (!node->selection_templates) node->selection_templates = std::make_unique<ui_node::SelectionTemplates>();
            if (name==".SelectionSelectorPath") { node->selection_templates->path=text; continue; }
        }
        if (name==".ItemSelectorPath") { node->item_selector_path=text; continue; }
        if (name==".ChildrenPath") { node->tree_children_path=text; continue; }
        if (name==".TreeLabelPath") { node->tree_label_path=text; continue; }
        if (name==".ItemTemplate" || name.starts_with(".ItemTemplateKey.") || name.starts_with(".ItemType.") ||
            name==".SelectionTemplate" || name.starts_with(".SelectionTemplateKey.")) {
            fleck::Page template_page;
            ui_fleck_diagnostic diagnostic{};
            if (!fleck::parse(text,template_page,diagnostic) || template_page.document_kind != "Window")
                throw std::range_error("Invalid DataTemplate visual tree");
            components::expand(app->component_registry,template_page.root);
            auto visual = std::make_shared<fleck::Element>(std::move(template_page.root));
            if (name==".SelectionTemplate") node->selection_templates->fallback = std::move(visual);
            else if (name.starts_with(".SelectionTemplateKey."))
                node->selection_templates->cases.emplace(utf8_text::decode(name.substr(22)),std::move(visual));
            else if (name==".ItemTemplate") node->item_template = std::move(visual);
            else if (name.starts_with(".ItemType.")) node->implicit_templates.emplace(name.substr(10),std::move(visual));
            else node->item_templates_by_label.emplace(utf8_text::decode(name.substr(17)),std::move(visual));
            continue;
        }
        if (name==".Storyboard") {
            if (!fleck::read_storyboard(text,node->kind,node->storyboard)) throw std::range_error("Invalid Storyboard");
            continue;
        }
        if (name==".Effect") {
            if (!fleck::read_drawing(text,nullptr,&node->effect)) throw std::range_error("Invalid effect");
            continue;
        }
        if (name==".OpacityMask" || name==".Background" || name==".BorderBrush" || name==".Fill" || name==".Stroke") {
            auto brush=std::make_shared<drawing::Brush>();
            if (!fleck::read_drawing(text,brush.get(),nullptr)) throw std::range_error("Invalid brush");
            node->brushes[name==".OpacityMask" ? UI_BRUSH_OPACITY_MASK : (name==".Background" || name==".Fill") ? UI_BRUSH_BACKGROUND : UI_BRUSH_OUTLINE]=std::move(brush);
            continue;
        }
        if (name == ".ItemsPresenter") {
            if (!scope || !fleck::items_template(scope->host->kind) || !fleck::native_template(scope->declaration))
                throw std::range_error("ItemsPresenter requires a collection template");
            node->is_items_presenter = true;
            continue;
        }
        if (name == ".ItemsPanel") {
            if (node->kind == UI_LIST_VIEW) {
                if (text != "StackVertical") node->items_columns = static_cast<uint32_t>(std::stoul(text));
            } else {
                node->wrap_items = text.starts_with("Wrap");
                node->orientation = text.ends_with("Vertical") ? UI_VERTICAL : UI_HORIZONTAL;
            }
            continue;
        }
        if (name == "Orientation" && (node->kind == UI_STACK_PANEL || node->kind == UI_WRAP_PANEL || node->kind == UI_SEPARATOR)) {
            node->orientation = text=="Vertical" ? UI_VERTICAL : UI_HORIZONTAL;
            continue;
        }
        if (name == "LayoutTransform" || name == "RenderTransform" || name == "RenderTransformOrigin") {
            BindingValue parsed;
            const bool matrix = name != "RenderTransformOrigin";
            if (binding_parse_value(text,matrix ? UI_VALUE_MATRIX : UI_VALUE_POINT,parsed) != UI_OK)
                throw std::range_error("Invalid transform");
            const auto& v = parsed.geometry;
            if (name == "LayoutTransform") node->layout_transform = {v[0],v[1],v[2],v[3],v[4],v[5]};
            else if (matrix) node->render_transform = {v[0],v[1],v[2],v[3],v[4],v[5]};
            else node->transform_origin = {v[0],v[1]};
            properties::written(*node,name == "LayoutTransform" ? UI_PROPERTY_LAYOUT_TRANSFORM : matrix ? UI_PROPERTY_RENDER_TRANSFORM : UI_PROPERTY_RENDER_TRANSFORM_ORIGIN);
            continue;
        }
        if (name == "Stretch") {
            ui_stretch value{};
            if (!visual_layout::parse_stretch(text,value)) throw std::range_error("Invalid stretch");
            node->stretch = value; continue;
        }
        if (name == "Opacity") {
            ui_binding_value parsed{};
            if (ui_value_parse(UI_VALUE_DOUBLE,text.c_str(),&parsed,nullptr,0) != UI_OK || parsed.number < 0 || parsed.number > 1)
                throw std::range_error("Invalid opacity");
            node->opacity = parsed.number; properties::written(*node,UI_PROPERTY_OPACITY); continue;
        }
        if (visual_layout::scroll_policy_name(name)) {
            auto& axis = name == "HorizontalScrollBarVisibility" ? node->horizontal_scroll : node->vertical_scroll;
            if (!visual_layout::parse_scroll_policy(text,axis)) throw std::range_error("Invalid scroll policy");
            continue;
        }
        if (visual_layout::canvas_coordinate(name)) {
            double& coordinate = name == "Canvas.Left" ? node->canvas_left : node->canvas_top;
            if (!visual_layout::parse_coordinate(text,coordinate)) throw std::range_error("Invalid Canvas coordinate");
            continue;
        }
        if (name == "Panel.ZIndex") {
            if (!grid_layout::parse_z_index(text,node->z_index)) throw std::range_error("Invalid Panel.ZIndex");
            continue;
        }
        if (grid_layout::attribute(name)) {
            if (!grid_layout::assign(node->grid,node->kind==UI_GRID,name,text)) throw std::range_error("Invalid grid layout");
            continue;
        }
        ui_property property; ui_binding_value value{};
        if (!properties::find(name,property)) continue;
        if (properties::text_box_property(property)) {
            BindingValue parsed;
            if (!fleck::style_value(node->kind,name,text,property,parsed))
                throw std::range_error("Invalid TextBox property");
            if (property == UI_PROPERTY_PLACEHOLDER_TEXT) node->placeholder_text = utf8_text::decode(parsed.value.string);
            else if (property == UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED) node->is_clear_button_enabled = parsed.value.integer != 0;
            else if (property == UI_PROPERTY_IS_READ_ONLY) node->read_only = parsed.value.integer != 0;
            else if (property == UI_PROPERTY_MAX_LENGTH) node->max_length = static_cast<uint32_t>(parsed.value.integer);
            else node->accepts_return = parsed.value.integer != 0;
            properties::written(*node,property);
            continue;
        }
        if (node->kind == UI_EXPANDER && properties::expander_property(property)) {
            BindingValue parsed;
            if (!fleck::style_value(node->kind, name, text, property, parsed))
                throw std::range_error("Invalid Expander property");
            if (property == UI_PROPERTY_HEADER) node->header = utf8_text::decode(parsed.value.string);
            else if (property == UI_PROPERTY_IS_EXPANDED) node->expanded = parsed.value.integer != 0;
            else node->expand_direction = ui_expand_direction(parsed.value.integer);
            properties::written(*node, property);
            continue;
        }
        if (command_options::property(node->kind, property)) {
            BindingValue parsed;
            if (!fleck::style_value(node->kind, name, text, property, parsed))
                throw std::range_error("Invalid command property");
            command_options::assign(*node, property, parsed.value);
            properties::written(*node, property);
            continue;
        }
        if (property == UI_PROPERTY_SOURCE) {
            (void)utf8_text::decode(text);
            node->image_source = text;
            properties::written(*node, property);
            continue;
        }
        if (text_format::property(property)) {
            if (!text_format::parse(property,text,value)) throw std::range_error("Invalid font property");
            text_format::set(node->font,property,value); properties::written(*node,property); continue;
        }
        if (!visual_state::property(property)) continue;
        if (!visual_state::parse(property,text,value)) throw std::range_error("Invalid visual state");
        if (corners::property(property)) {
            (property == UI_PROPERTY_CORNER_MODE ? node->corner_mode : node->child_corner_mode) = ui_corner_mode(value.integer);
        } else if (property == UI_PROPERTY_VISIBILITY) node->visibility = ui_visibility(value.integer);
        else if (property == UI_PROPERTY_IS_FOCUS_SCOPE) { node->is_focus_scope = value.integer != 0; node->logical_focus_id = 0; }
        else if (property == UI_PROPERTY_IS_TAB_STOP) node->is_tab_stop = value.integer != 0;
        else if (property == UI_PROPERTY_TAB_INDEX) node->tab_index = static_cast<int>(value.integer);
        else if (property == UI_PROPERTY_CLIP_TO_BOUNDS) node->clip_to_bounds = value.integer != 0;
        else node->hit_test_visible = value.integer != 0;
        properties::written(*node,property);
    }
    if (auto window = element.properties.find(".WindowCornerMode"); window != element.properties.end()) {
        if (parent || !corners::parse(window->second, node->window_corner_mode)) throw std::range_error("Invalid window corner mode");
    }
    if (corners::supported(node->kind)) for (const auto& [name, text] : element.properties) {
        ui_property property;
        if (!properties::find(name, property) || !border::property(property)) continue;
        if (!devtools::attribute_allowed(node->kind, name)) throw std::range_error("Unsupported appearance property");
        BindingValue value;
        if (binding_parse_value(text, border::kind(property), value) != UI_OK || !border::valid(property, value.value))
            throw std::range_error("Invalid Border property");
        border::set(node->border, property, value.value);
        properties::written(*node, property);
    }
    if (!parent && model && !node->has_local_data_context) {
        node->has_local_data_context = true;
        node->local_data_context = model;
    }
    properties::initialize(*node);
    if (node->table) {
        std::vector<ResourceUpdate> columns;
        if (prepare_column_resources(*node,{},columns,nullptr) != UI_OK || apply_resource_updates(columns) != UI_OK)
            throw std::range_error("Invalid dynamic DataGrid column resource");
    }
    const auto apply_setter = [&](ui_node& target, std::string_view name, const std::string& literal) {
        ui_property property;
        BindingValue value;
        if (!fleck::style_value(target.kind, name, literal, property, value) ||
            ui_node_set_property_layer(&target, property, UI_PRECEDENCE_STYLE, &value.value) != UI_OK)
            throw std::range_error("Invalid Style Setter for target");
    };
    // A resource expression occupies the local layer only while its key resolves.
    for (const auto& [name,key] : element.properties) {
        bool local = name.starts_with(".DynamicLocal.");
        if (!local && !name.starts_with(".DynamicStyle.")) continue;
        ui_property property;
        if (!fleck::dynamic_style_target(node->kind,std::string_view(name).substr(14),key,property))
            throw std::range_error("Invalid dynamic resource target");
        if (local) node->local_properties.reset(properties::canonical(property));
        node->resource_references.push_back({property,local ? UI_PRECEDENCE_LOCAL : UI_PRECEDENCE_STYLE,key});
    }
    for (const auto& [name, literal] : element.properties) {
        if (name.starts_with(".Style.") && name != ".Style.Value")
            apply_setter(*node, std::string_view(name).substr(7), literal);
    }
    for (auto& trigger : node->triggers) {
        if (resolve_trigger_resource(*node,trigger,{},trigger.resolved) != UI_OK)
            throw std::range_error("Invalid dynamic trigger resource");
    }
    for (const auto& reference : node->resource_references) {
        std::optional<BindingValue> value;
        if (reference.property == UI_PROPERTY_VALUE && devtools::indexed(node->kind)) continue;
        if (resolve_style_resource(*node,reference.property,reference.key,{},value) != UI_OK ||
            (value && apply_resource_value(*node,reference.property,reference.layer,value) != UI_OK))
            throw std::range_error("Incompatible dynamic resource");
    }
    for (const auto& track : node->storyboard)
        for (const auto& frame : track.timeline.frames)
            if (properties::validate(*node,track.property,frame.value.value) != UI_OK)
                throw std::range_error("Invalid Storyboard target value");
    if (devtools::range_control(node->kind)) {
        const auto value = node->range_value();
        if (node->minimum > node->maximum || (element.has_value &&
            (value < node->minimum || value > node->maximum))) throw std::range_error("Invalid numeric range");
        if (!element.has_value) node->set_range_value(std::clamp(value,node->minimum,node->maximum));
        node->fleck_value = node->range_value();
    }
    if (element.has_value) properties::written(*node, UI_PROPERTY_VALUE);
    node->children.reserve(element.children.size());
    auto* result = node.get();
    if (!element.id.empty()) {
        node->fleck_id = element.id;
        named.add(*result);
    }
    if (!element.anchor.empty()) {
        if (!is_popup(node->kind) && node->kind != UI_LABEL) {
            throw std::range_error("Anchor requires a label or popup");
        }
        anchors.push_back({result, &element.anchor, element.offset});
    }
    if (is_editor(node->kind) && !node->accepts_return &&
        node->text.find_first_of(L"\r\n") != std::wstring::npos &&
        std::none_of(element.bindings.begin(), element.bindings.end(), [](const auto& binding) {
            return binding.property == UI_PROPERTY_ACCEPTS_RETURN;
        })) {
        throw std::range_error("Single-line editor cannot contain a line break");
    }
    if (has_content(node->kind) && (node->item_template || !node->item_templates_by_label.empty())) {
        if (!element.children.empty() && !fleck::native_template(element)) throw std::range_error("Static child conflicts with ContentTemplate");
        node->content_template = std::make_unique<ui_node::ContentTemplateState>();
        if (auto path=element.properties.find(".ContentPath");path!=element.properties.end())
            node->content_template->path = path->second;
        queue_items_refresh(*node);
    }
    try { components::prepare(*node, element, model); }
    catch (const components::Error&) { throw; }
    catch (const std::range_error& error) { throw components::Error(element, error.what()); }
    staged.push_back(std::move(node));
    for (const auto& child : element.children) {
        // The header belongs to the template. Descendant items retain the outer name scope.
        const auto child_scope = result->component && !result->tree_header ? result->component : scope;
        result->children.push_back(stage_fleck_node(app, child, result, staged, named, anchors, offset, model, child_scope));
        if (result->public_kind() == UI_TREE_VIEW_ITEM && result->component && result->children.size() == 1)
            result->tree_header = result->children.front();
    }
    if (fleck::items_template(result->kind) && result->component && !result->children.empty())
        result->items_presenter = items_destination(*result,*result->children.front());
    if (result->content_template && !content_destination(*result)->children.empty())
        throw std::range_error("Static child conflicts with ContentTemplate");
    // An indexed Value is validated against the staged children.
    if (devtools::indexed(result->kind)) {
        for (const auto& ref : result->resource_references) {
            if (ref.property != UI_PROPERTY_VALUE) continue;
            std::optional<BindingValue> value;
            if (resolve_style_resource(*result,ref.property,ref.key,{},value) != UI_OK ||
                (value && apply_resource_value(*result,ref.property,ref.layer,value) != UI_OK))
                throw std::range_error("Invalid dynamic selection index");
            result->fleck_value = result->value;
        }
    }
    if (auto value = element.properties.find(".Style.Value"); value != element.properties.end()) {
        offset = element.offset;
        apply_setter(*result, "Value", value->second);
        result->fleck_value = result->range_value();
    }
    const auto by_order=[](const auto& left,const auto& right) { return left.order < right.order; };
    std::sort(result->triggers.begin(),result->triggers.end(),by_order);
    if (result->container_styles) {
        for (auto& [key,style] : result->container_styles->cases)
            std::sort(style.triggers.begin(),style.triggers.end(),by_order);
    }
    if (properties::update_triggers(*result) != UI_OK) throw std::range_error("Invalid active trigger");
    return result;
}

constexpr uint32_t drop_formats = UI_DROP_TEXT | UI_DROP_FILES | UI_DROP_OBJECT;
constexpr uint32_t drop_effects = UI_DROP_EFFECT_COPY | UI_DROP_EFFECT_MOVE | UI_DROP_EFFECT_LINK;

struct DropDispatch {
    ui_app& app;
    bool previous;
    explicit DropDispatch(ui_app& owner) : app(owner), previous(std::exchange(app.dispatching,true)) {
        app.notifying_drop = true;
    }
    ~DropDispatch() { app.notifying_drop = false; app.dispatching = previous; }
};

// A virtualized row can be retired and its memory reused between two messages.
// Keep only its stable node ID in the window, never a borrowed callback or payload.
ui_node* drag_node(ui_app& app, uint64_t id)
{
    if (id) for (const auto& node : app.nodes) if (node->debug_id == id) return node.get();
    return nullptr;
}

void leave_drop(ui_app& app, ui_window_context& view, bool end)
{
    if (end) view.drop_active = false;
    if (app.notifying_drop) return;
    const auto last = std::exchange(view.drop_hover,{});
    if (!last.target) return;
    auto* node = drag_node(app,last.target);
    if (!node || !(node->feedback_kinds & last.kind)) return;
    DropDispatch guard(app);
    try {
        node->drag_feedback(node,UI_DRAG_LEAVE,last.kind,last.x,last.y,last.allowed,nullptr,node->feedback_context);
    } catch (...) { binding_app_error(&app, UI_ERROR_INVALID_STATE); }
}

ui_node* drop_hit(ui_app& app, int x, int y, uint32_t kinds, ui_drop_kind& chosen)
{
    const auto& candidates = app.track_drop_targets ? app.debug_paint_order : app.interactive;
    for (auto it = candidates.rbegin(); it != candidates.rend(); ++it) {
        auto* hit = *it;
        if (!app.hit_allowed(hit,x,y) || !app.contains(hit->visible,x,y) || !app.owns_input(hit)) continue;
        // Negotiate the format once. Probing multiple native clipboard formats
        // must not emit an enter/leave pair for every format on every move.
        for (auto kind : {UI_DROP_OBJECT,UI_DROP_FILES,UI_DROP_TEXT}) {
            if (!(kinds & kind)) continue;
            for (auto* node = hit; node; node = node->inheritance_parent()) {
                if ((node->feedback_kinds & kind) || (node->drop_kinds & kind) ||
                    (kind == UI_DROP_TEXT && node->allow_text_drop && !node->drop_handler)) {
                    chosen = kind;
                    return node;
                }
            }
        }
        break;
    }
    return nullptr;
}

ui_drop_effect deliver_drag(ui_app& app, ui_drag_action action, int x, int y, uint32_t kinds,
                            uint32_t allowed, const ui_drop_data* data, ui_drop_kind* chosen)
{
    if (chosen) *chosen = {};
    if (app.notifying_drop || app.active_session->modal_child) return UI_DROP_EFFECT_NONE;
    if (action == UI_DRAG_LEAVE || app.closing || app.drawing ||
        (data && data->kind == UI_DROP_OBJECT && data->owner != &app)) {
        leave_drop(app,app);
        return UI_DROP_EFFECT_NONE;
    }
    if (action == UI_DRAG_ENTER) {
        leave_drop(app,app);
        app.drop_active = true;
    }
    if (!app.drop_active) return UI_DROP_EFFECT_NONE;
    const bool final = action == UI_DRAG_DROP;
    ui_drop_kind kind{};
    auto* node = drop_hit(app,x,y,kinds,kind);
    if (!node) {
        leave_drop(app,app,final);
        return UI_DROP_EFFECT_NONE;
    }
    const auto id = node->debug_id;
    auto& hover = app.drop_hover;
    const bool entered = hover.target != id || hover.kind != kind;
    if (entered && hover.target) {
        leave_drop(app,app,false);
        node = drag_node(app,id);
        if (!node || !app.drop_active || !node->accepts_input() || !app.owns_input(node)) {
            if (final) leave_drop(app,app);
            return UI_DROP_EFFECT_NONE;
        }
    }
    if (chosen) *chosen = kind;
    allowed &= drop_effects;
    const bool feedback = (node->feedback_kinds & kind) != 0;
    const bool paste = kind == UI_DROP_TEXT && node->allow_text_drop && !node->drop_handler;
    if (paste && node->read_only) allowed = 0;
    if (!feedback || paste) allowed &= UI_DROP_EFFECT_COPY;
    auto notify = [&](ui_drag_action stage, const ui_drop_data* payload) {
        if (!feedback) return allowed ? UI_DROP_EFFECT_COPY : UI_DROP_EFFECT_NONE;
        DropDispatch guard(app);
        auto result = node->drag_feedback(node,stage,kind,x,y,allowed,payload,node->feedback_context);
        if (result != UI_DROP_EFFECT_COPY && result != UI_DROP_EFFECT_MOVE && result != UI_DROP_EFFECT_LINK)
            return UI_DROP_EFFECT_NONE;
        return (allowed & result) ? result : UI_DROP_EFFECT_NONE;
    };
    if (!final || entered || hover.x != x || hover.y != y || hover.allowed != allowed) {
        hover = {id,kind,x,y,allowed};
        const auto effect = notify(entered ? UI_DRAG_ENTER : UI_DRAG_MOVE,nullptr);
        if (feedback) node = drag_node(app,id);
        if (!app.drop_active || app.closing || !node || !node->accepts_input() || !app.owns_input(node)) {
            leave_drop(app,app,final || app.closing);
            return UI_DROP_EFFECT_NONE;
        }
        hover.effect = effect;
    }
    if (!final) return hover.effect;
    if (!data || data->kind != kind || !hover.effect) {
        leave_drop(app,app);
        return UI_DROP_EFFECT_NONE;
    }
    // DROP and LEAVE are mutually exclusive terminal events.
    app.drop_active = false;
    hover = {};
    const bool legacy = (node->drop_kinds & kind) != 0;
    const auto effect = notify(UI_DRAG_DROP,data);
    if (!effect || (!legacy && !paste)) return effect;
    if (feedback) node = drag_node(app,id);
    if (!node || !node->accepts_input() || !app.owns_input(node)) return UI_DROP_EFFECT_NONE;
    if (node->drop_kinds & kind) {
        DropDispatch guard(app);
        if (!node->drop_handler(node,data,node->drop_context)) return UI_DROP_EFFECT_NONE;
    } else if (paste) {
        const auto text = utf8_text::decode(data->text);
        if (node->read_only || (!app.allows_line_breaks(*node) && text.find_first_of(L"\r\n") != text.npos))
            return UI_DROP_EFFECT_NONE;
        app.edit_range(*node,0,node->text.size(),text);
    }
    return effect;
}

#ifdef SUNFLECK_ATSPI
static bool x11_accessible_action(void* raw, uint64_t id, x11_accessibility::Action action)
{
    auto* context = static_cast<ui_window_context*>(raw);
    auto& app = *context->application;
    WindowScope scope(app, context);
    if (!app.window || app.closing || app.active_session->modal_child || app.drawing || app.dispatching) { return false; }
    const auto found = std::find_if(app.interactive.begin(), app.interactive.end(), [id](const ui_node* node) {
        return node->debug_id == id && node->is_enabled() && node->is_visible();
    });
    if (found == app.interactive.end() || !app.in_scope(*found,app.modal_scope())) { return false; }
    auto& node = **found;
    if (action == x11_accessibility::Action::focus) {
        XSetInputFocus(app.display, app.window, RevertToParent, CurrentTime);
        XFlush(app.display);
        app.assign_focus(&node);
        app.keyboard_focus = true;
        app.dirty = true;
    } else {
        app.activate_node(node);
    }
    return true;
}

static void update_x11_accessibility(ui_app& app)
{
    if (!app.accessibility_window || !app.mapped) { return; }
    Window child = 0;
    int origin_x = 0, origin_y = 0;
    if (!XTranslateCoordinates(app.display, app.window, DefaultRootWindow(app.display), 0, 0, &origin_x, &origin_y, &child)) {
        return;
    }
    std::vector<x11_accessibility::Element> elements;
    elements.push_back({0, 0, {}, app.window_title_utf8, {}, origin_x, origin_y, app.width, app.height});
    elements.back().active = app.focused;
    const auto visit = [&](auto& self, ui_node& node, uint64_t parent) -> void {
        if (!node.is_visible() || (is_popup(node.kind) && !node.value)) { return; }
        const auto r = node.visible;
        if (node.overflow_hidden()) return;
        if (node.kind == UI_COMMAND_BAR && app.owns_input(&node) && r.right > r.left && r.bottom > r.top) {
            // The strip groups commands. Its More button is the actual focus
            // and action target and keeps the same id as the native input.
            elements.push_back({~node.debug_id,parent,UI_TOOL_BAR,utf8_text::encode(node.accessible_label()),{},
                origin_x+r.left,origin_y+r.top,r.right-r.left,r.bottom-r.top,node.is_enabled()});
            parent = ~node.debug_id;
            const auto b = node.viewport;
            if (b.right > b.left && b.bottom > b.top) {
                elements.push_back({node.debug_id,parent,UI_COMMAND_BAR,
                    node.display_text().empty() ? "More commands" : utf8_text::encode(node.display_text()),{},
                    origin_x+b.left,origin_y+b.top,b.right-b.left,b.bottom-b.top,node.is_enabled(),
                    node.is_enabled(),app.focused && app.focus==&node});
                elements.back().expanded = node.expanded;
            }
        }
        if (app.owns_input(&node) && r.right > r.left && r.bottom > r.top &&
            (is_interactive(node.kind) || (node.kind == UI_ICON && !node.accessible_name.empty()) || node.kind == UI_LABEL || node.kind == UI_TEXT_BLOCK ||
             node.kind == UI_PROGRESS_BAR || node.kind == UI_TREE_VIEW || node.kind == UI_TAB_VIEW || node.kind == UI_LIST_VIEW)) {
            auto label = is_editor(node.kind) ? node.fleck_id : utf8_text::encode(node.accessible_label());
            if (label.empty()) { label = node.fleck_id; }
            if (label.empty() && is_editor(node.kind)) { label = node.kind == UI_PASSWORD_BOX ? "Password" : "Text"; }
            const bool focusable = std::find(app.interactive.begin(), app.interactive.end(), &node) != app.interactive.end();
            const bool checked = (node.kind == UI_CHECK_BOX || node.kind == UI_SWITCH ||
                node.kind == UI_RADIO_BUTTON || node.kind == UI_TOGGLE_BUTTON) && node.value == 1;
            elements.push_back({node.debug_id, parent, node.kind, std::move(label),
                is_editor(node.kind) && node.kind != UI_PASSWORD_BOX ? utf8_text::encode(node.display_text()) : std::string{},
                origin_x + r.left, origin_y + r.top, r.right - r.left, r.bottom - r.top,
                node.is_enabled(), focusable, app.focused && app.focus == &node, checked,
                is_editor(node.kind) && node.kind != UI_PASSWORD_BOX ? static_cast<int>(node.caret) : 0});
            elements.back().expanded = node.expanded;
            elements.back().indeterminate = devtools::three_values(node.kind) && node.value == 2;
            parent = node.debug_id;
        }
        for (auto* child_node : node.children) { self(self, *child_node, parent); }
    };
    auto* dialog = app.modal_scope();
    if (app.root) { visit(visit, dialog ? *dialog : *app.root, 0); }
    x11_accessibility::update(app.accessibility_window, std::move(elements));
}
#endif

#ifdef _WIN32
static ui_drop_effect receive_drop(void* owner, POINT p, ui_drag_action action, uint32_t kinds,
                                   uint32_t allowed, const ui_drop_data* data, ui_drop_kind* chosen)
{
    auto* context = static_cast<ui_window_context*>(owner);
    auto& app = *context->application;
    WindowScope scope(app, context);
    return deliver_drag(app, action, p.x, p.y, kinds, allowed, data, chosen);
}

// OLE registration is per HWND. Most windows never accept drops. Avoid
// initializing the UI thread's apartment until a target or drag source needs it.
static bool ensure_drop_registration(ui_app& app)
{
    if (!app.drop_attempted) {
        app.drop_attempted = true;
        app.drop_registered = SUCCEEDED(win_drop::attach(app.window, app.current, receive_drop));
    }
    return app.drop_registered;
}

static void register_drop_targets(ui_app& app)
{
    if (app.drop_attempted || !(app.may_accept_text_drop || app.track_drop_targets)) return;
    // Only committed nodes in this window count. An aborted Fleck refresh
    // or a handler in another window must not initialize OLE here.
    for (const auto& node : app.nodes) {
        if ((node->allow_text_drop || node->drop_handler || node->drag_feedback) && app.owns_input(node.get())) {
            ensure_drop_registration(app);
            return;
        }
    }
}

static bool accessible_scroll_metrics(const ui_node& node, ui_scroll_metrics& metrics)
{
    if (!node.scroll_state) return false;
    metrics = node.scroll_state->metrics;
    // A client can request another increment before the next paint. Use the
    // current logical offset with limits from the last completed layout.
    return ui_scroll_get_offset(&node, &metrics.left, &metrics.top) == UI_OK;
}

static HRESULT access_window(void* context, accessibility::Request& request)
{
    using accessibility::Action;
    auto& app = *static_cast<ui_app*>(context);
    if (app.closing || app.drawing || !app.window) return UIA_E_ELEMENTNOTAVAILABLE;
    const bool inspect = request.action == Action::inspect;
    if (!inspect && app.active_session->modal_child) return UIA_E_ELEMENTNOTENABLED;
    if (!inspect && !request.target) {
        if (request.action != Action::focus) return UIA_E_INVALIDOPERATION;
        SetFocus(app.window);
        return S_OK;
    }
    POINT origin{};
    ClientToScreen(app.window, &origin);
    if (inspect) {
        accessibility::Element window;
        GetWindowRect(app.window,&window.screen);
        window.name=app.window_title; window.enabled=true; window.focusable=true;
        window.focused=app.focused && !app.focus;
        request.elements.push_back(std::move(window));
    }
    ui_node* target=nullptr;
    const auto visit = [&](auto& self, ui_node& node, uint64_t parent) -> void {
        if (!node.is_visible() || (is_popup(node.kind) && !node.value)) return;
        const auto r=node.visible;
        if (node.overflow_hidden()) return;
        if (r.right>r.left && r.bottom>r.top) {
            const bool focusable=std::find(app.interactive.begin(),app.interactive.end(),&node)!=app.interactive.end();
            if (node.kind == UI_COMMAND_BAR) {
                accessibility::Element group;
                group.id=~node.debug_id; group.parent=parent; group.kind=UI_TOOL_BAR;
                group.name=node.accessible_label(); group.enabled=node.is_enabled();
                group.automation_id=utf8_text::decode(node.fleck_id);
                group.screen={origin.x+r.left,origin.y+r.top,origin.x+r.right,origin.y+r.bottom};
                parent=group.id;
                if (inspect) request.elements.push_back(std::move(group));
                const auto b=node.viewport;
                if (b.right>b.left && b.bottom>b.top) {
                    if (request.target==node.debug_id) target=&node;
                    if (inspect) {
                        accessibility::Element more;
                        more.id=node.debug_id; more.parent=parent; more.kind=UI_COMMAND_BAR;
                        more.name=node.display_text().empty() ? L"More commands" : node.display_text();
                        more.automation_id=utf8_text::decode(node.fleck_id)+L".More";
                        more.screen={origin.x+b.left,origin.y+b.top,origin.x+b.right,origin.y+b.bottom};
                        more.expanded=node.expanded; more.focusable=focusable;
                        more.enabled=node.is_enabled(); more.focused=app.focused && app.focus==&node;
                        request.elements.push_back(std::move(more));
                    }
                }
            }
            if (is_interactive(node.kind) || (node.kind == UI_ICON && !node.accessible_name.empty()) || node.kind==UI_LABEL || node.kind==UI_TEXT_BLOCK || node.kind==UI_PROGRESS_BAR ||
                node.kind==UI_TREE_VIEW || node.kind==UI_TAB_VIEW || node.kind==UI_LIST_VIEW || node.kind==UI_DOCUMENT_VIEW ||
                node.kind==UI_SCROLL_VIEW || node.kind==UI_DATA_GRID) {
                if (node.debug_id==request.target) target=&node;
                if (inspect) {
                    accessibility::Element e;
                    e.id=node.debug_id; e.parent=parent; e.kind=node.kind; e.number=node.range_value();
                    e.minimum=node.minimum; e.maximum=node.maximum; e.small_change=node.small_change;
                    e.enabled=node.is_enabled(); e.focusable=focusable; e.focused=app.focused && app.focus==&node;
                    e.expanded=node.expanded;
                    e.read_only=node.read_only;
                    ui_scroll_metrics metrics{};
                    if (accessible_scroll_metrics(node, metrics))
                        e.describe_scroll(metrics, node.resolved_font.flow == UI_FLOW_RIGHT_TO_LEFT);
                    e.selected=node.kind==UI_RADIO_BUTTON ? node.value!=0 : node.kind==UI_TREE_ITEM ? node.tree_selected :
                        (is_list_item_or_row(node.kind) || node.kind==UI_TAB_ITEM) && node.is_selected_item();
                    e.screen={origin.x+r.left,origin.y+r.top,origin.x+r.right,origin.y+r.bottom};
                    e.automation_id=utf8_text::decode(node.fleck_id);
                    e.name=is_editor(node.kind) ? e.automation_id : node.accessible_label();
                    if (e.name.empty()) e.name=e.automation_id;
                    if (is_editor(node.kind) && node.kind!=UI_PASSWORD_BOX) e.value=node.display_text();
                    if (node.kind==UI_DATA_GRID)
                        ui_data_grid_accessible_size(&node,&e.rows,&e.columns);
                    e.scroll_item=node.kind==UI_DATA_GRID_ROW || node.kind==UI_LIST_ITEM || node.kind==UI_TREE_ITEM;
                    if (is_editor(node.kind) || node.kind==UI_COMBO_BOX) {
                        if (auto* row=node.grid_row()) {
                            auto* grid=row->item_owner();
                            if (grid && accessible_grid::locate(*grid,&node,e.editor_cell.row,e.editor_cell.column)) {
                                e.editor_grid=grid->debug_id;
                                e.scroll_item=true;
                            }
                        }
                    }
                    request.elements.push_back(std::move(e));
                    if (node.kind==UI_DATA_GRID && request.include_cells)
                        accessibility::visible_parts(node,origin,request.elements);
                }
                parent=node.debug_id;
            }
        }
        for(auto* child:node.children) {
            if (!child->in_overflow) self(self,*child,parent);
        }
    };
    auto* dialog = app.modal_scope();
    if(app.root) visit(visit,dialog ? *dialog : *app.root,0);
    // Hit testing enumerates the accessibility tree in reverse paint order.
    // A menu can cover controls declared after its owning CommandBar.
    for (const auto& overlay : app.overlays) {
        auto* bar = overlay.owner;
        if (bar->kind != UI_COMMAND_BAR || !bar->expanded || !app.in_scope(bar,dialog) || !bar->is_visible()) continue;
        for (auto* child : bar->children) {
            if (child->in_overflow) visit(visit,*child,~bar->debug_id);
        }
    }
    if(inspect) return S_OK;
    if(!target) return UIA_E_ELEMENTNOTAVAILABLE;
    if(request.action==Action::grid_part) {
        auto& part=request.elements.emplace_back();
        return accessibility::describe_part(*target,request.part,origin,part,request.need_name);
    }
    if(request.action==Action::text_range)
        return accessibility::text_request(*target,request.range,app.window,origin);
    if(!target->is_enabled()) return UIA_E_ELEMENTNOTENABLED;
    switch(request.action) {
    case Action::scroll_item: {
        if(request.part.cell()) {
            accessibility::Element current;
            auto status=accessibility::describe_part(*target,request.part,origin,current,false);
            if(FAILED(status)) return status;
            return ui_data_grid_scroll_cell_into_view(target,request.part.row,request.part.column)==UI_OK
                ? S_OK : UIA_E_INVALIDOPERATION;
        }
        if(auto* row=target->grid_row()) {
            auto* grid=row->item_owner();
            uint32_t index{},column{};
            if(grid && accessible_grid::locate(*grid,target,index,column))
                return ui_data_grid_scroll_cell_into_view(grid,index,column)==UI_OK ? S_OK : UIA_E_INVALIDOPERATION;
        }
        auto* host=target->item_owner();
        if(host && target->collection_item_id && (host->kind==UI_DATA_GRID || host->kind==UI_LIST_VIEW))
            return ui_node_reveal_item(host,target->collection_item_id,UINT32_MAX,UI_REVEAL_ONLY)==UI_OK
                ? S_OK : UIA_E_INVALIDOPERATION;
        while(host && !host->scroll_state) host=host->parent;
        ui_scroll_metrics metrics{};
        if(!host || !accessible_scroll_metrics(*host,metrics)) return UIA_E_INVALIDOPERATION;
        const auto r=target->bounds;
        const auto v=host->visible;
        const double delta=r.top<v.top ? r.top-v.top : std::max(0.,double(r.bottom-v.bottom));
        return ui_scroll_to(host,metrics.left,metrics.top+delta*96/std::max(1u,host->scroll_dpi))==UI_OK
            ? S_OK : UIA_E_INVALIDOPERATION;
    }
    case Action::scroll: {
        ui_scroll_metrics metrics{};
        if (!accessible_scroll_metrics(*target, metrics)) return UIA_E_INVALIDOPERATION;
        double left{}, top{};
        const auto status = request.scroll_offsets(metrics, target->resolved_font.flow == UI_FLOW_RIGHT_TO_LEFT, left, top);
        if (FAILED(status)) return status;
        if (left == metrics.left && top == metrics.top) return S_OK;
        return ui_scroll_to(target, left, top) == UI_OK ? S_OK : UIA_E_INVALIDOPERATION;
    }
    case Action::focus:
        if(std::find(app.interactive.begin(),app.interactive.end(),target)==app.interactive.end()) return UIA_E_INVALIDOPERATION;
        SetFocus(app.window); app.assign_focus(target); app.keyboard_focus=true; app.dirty=true; break;
    case Action::invoke: case Action::toggle: case Action::select:
        app.activate_node(*target); break;
    case Action::expand: case Action::collapse:
        if (target->kind == UI_COMMAND_BAR) {
            if (request.action == Action::expand) app.open_commands(*target,false);
            else app.close_commands(*target);
            break;
        }
        if (target->kind == UI_EXPANDER) {
            app.invoke(*target, request.action == Action::expand);
            break;
        }
        target->expanded=request.action==Action::expand;
        if (target->kind == UI_TREE_ITEM) {
            target->value = target->expanded;
            binding_user_changed(*target, UI_PROPERTY_VALUE);
        }
        if(target->items_source) queue_items_refresh(*target);
        app.dirty=true; break;
    case Action::number:
        if(target->kind!=UI_SLIDER && target->kind!=UI_SPIN_BOX) return UIA_E_INVALIDOPERATION;
        if (request.number < target->minimum || request.number > target->maximum) return E_INVALIDARG;
        app.invoke(*target,target->kind == UI_SLIDER ? request.number : std::round(request.number)); break;
    case Action::text:
        if(!is_editor(target->kind) || target->read_only ||
            (!app.allows_line_breaks(*target) && request.text.find_first_of(L"\r\n") != request.text.npos))
            return UIA_E_INVALIDOPERATION;
        app.edit_range(*target,0,target->text.size(),request.text);
        break;
    default: return UIA_E_INVALIDOPERATION;
    }
    return S_OK;
}

// TranslateMessage normally enqueues a WM_CHAR before dispatch. For our own
// windows wait for the key route so a consumed character cannot edit the box.
struct KeyTranslation {
    HWND window;
    WPARAM key;
    bool consumed = false;
};
static thread_local KeyTranslation* pending_translation = nullptr;

static unsigned windows_key_code(unsigned vk)
{
    if (vk >= VK_F1 && vk <= VK_F24) return UI_KEY_F1 + vk - VK_F1;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return '0' + vk - VK_NUMPAD0;
    switch (vk) {
    case VK_LEFT: return UI_KEY_LEFT;
    case VK_RIGHT: return UI_KEY_RIGHT;
    case VK_UP: return UI_KEY_UP;
    case VK_DOWN: return UI_KEY_DOWN;
    case VK_HOME: return UI_KEY_HOME;
    case VK_END: return UI_KEY_END;
    case VK_DELETE: return UI_KEY_DELETE;
    case VK_INSERT: return UI_KEY_INSERT;
    case VK_PRIOR: return UI_KEY_PAGE_UP;
    case VK_NEXT: return UI_KEY_PAGE_DOWN;
    case VK_BACK: case VK_TAB: case VK_RETURN: case VK_ESCAPE: case VK_SPACE: return vk;
    default:
        if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return vk;
        const auto ch = MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR);
        return ch >= 32 && ch <= 126 ? ch : 0;
    }
}

// The API and WM_GETMINMAXINFO share one client-to-frame conversion.
SIZE window_extent(bool custom, int width, int height, unsigned dpi)
{
    RECT bounds{0, 0, width, height};
    if (!custom) AdjustWindowRectExForDpi(&bounds, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    return {bounds.right - bounds.left, bounds.bottom - bounds.top};
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* context = reinterpret_cast<ui_window_context*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!context || !context->application) {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    auto* app = context->application;
    WindowScope scope(*app, context);
    // A peer's message pump may still dispatch our queued input between
    // ALLOW and DestroyWindow. Keep system, COM and teardown messages flowing.
    // DEFER intentionally leaves the window editable.
    if (app->closing || main_window(*app).closing || app->active_session->modal_child) {
        if ((message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
            (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
            message == WM_IME_STARTCOMPOSITION || message == WM_IME_COMPOSITION ||
            message == WM_IME_ENDCOMPOSITION || message == WM_IME_CHAR ||
            message == WM_IME_KEYDOWN || message == WM_IME_KEYUP ||
            message == WM_CONTEXTMENU || message == WM_PASTE || message == WM_CUT ||
            message == WM_CLEAR || message == WM_UNDO) return 0;
    }
    if (app->debug_picking) {
        const int x = static_cast<short>(LOWORD(lparam)), y = static_cast<short>(HIWORD(lparam));
        switch (message) {
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
            TrackMouseEvent(&tracking);
            app->update_debug_hover(x, y);
            return 0;
        }
        case WM_MOUSELEAVE:
            app->update_debug_hover(-1, -1);
            return 0;
        case WM_LBUTTONUP:
            app->debug_selection = app->debug_hit(x, y);
            ui_app_set_debug_picking(app, 0);
            return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK:
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: case WM_CONTEXTMENU:
        case WM_CHAR: case WM_SYSCHAR: case WM_DEADCHAR: case WM_SYSDEADCHAR: case WM_IME_CHAR:
        case WM_PASTE: case WM_CUT: case WM_CLEAR: case WM_UNDO:
            // Picking observes the UI without editing, scrolling or invoking it.
            // Keep IME lifecycle and system window management messages flowing.
            return 0;
        case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK:
            return TRUE;
        case WM_KEYDOWN:
            return 0;
        case WM_KEYUP:
            if (wparam == VK_ESCAPE) { ui_app_set_debug_picking(app, 0); return 0; }
            return 0;
        }
    }
    switch (message) {
    case WM_GETOBJECT:
        if (static_cast<LONG>(lparam)==UiaRootObjectId && !app->closing) {
            try {
                if (!app->accessibility_window) app->accessibility_window=accessibility::create(window);
                return accessibility::provider(app->accessibility_window,wparam,lparam);
            } catch (...) { return 0; }
        }
        return DefWindowProcW(window,message,wparam,lparam);
    case accessibility::request_message:
        return accessibility::dispatch(app->accessibility_window,wparam,app,access_window);
    case WM_NCDESTROY:
        if (std::exchange(app->drop_registered,false)) win_drop::detach(window);
        app->drop_attempted = false;
        app->accessibility_window.reset();
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        return DefWindowProcW(window,message,wparam,lparam);
    case WM_CREATE:
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        app->refresh_system_colors();
        app->dirty = true;
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_NCCALCSIZE:
        if (app->workspace) { return 0; }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_NCPAINT:
        if (app->workspace) { return 0; }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_NCACTIVATE:
        if (app->workspace) { app->dirty = true; return TRUE; }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_NCHITTEST:
        if (app->workspace) {
            POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))}; ScreenToClient(window, &point);
            const int edge = app->window_frame().resize;
            if (!IsZoomed(window)) {
                const bool left = point.x < edge, right = point.x >= app->width - edge;
                const bool top = point.y < edge, bottom = point.y >= app->height - edge;
                if (top && left) { return HTTOPLEFT; } if (top && right) { return HTTOPRIGHT; }
                if (bottom && left) { return HTBOTTOMLEFT; } if (bottom && right) { return HTBOTTOMRIGHT; }
                if (left) { return HTLEFT; } if (right) { return HTRIGHT; }
                if (top) { return HTTOP; } if (bottom) { return HTBOTTOM; }
            }
            return app->caption_part(point.x, point.y) == UI_DOCK_PART_WINDOW_TITLE ? HTCAPTION : HTCLIENT;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        if (app->workspace) {
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
                limits->ptMaxPosition = {monitor.rcWork.left - monitor.rcMonitor.left, monitor.rcWork.top - monitor.rcMonitor.top};
                limits->ptMaxSize = {monitor.rcWork.right - monitor.rcWork.left, monitor.rcWork.bottom - monitor.rcWork.top};
            }
            limits->ptMinTrackSize = {MulDiv(200, app->dpi, 96), MulDiv(120, app->dpi, 96)};
        } else {
            DefWindowProcW(window, message, wparam, lparam);
        }
        if (app->minimum_width) {
            const auto dpi = GetDpiForWindow(window);
            const auto minimum = window_extent(app->workspace != nullptr,
                MulDiv(app->minimum_width, dpi, 96), MulDiv(app->minimum_height, dpi, 96), dpi);
            limits->ptMinTrackSize.x = std::max(limits->ptMinTrackSize.x, minimum.cx);
            limits->ptMinTrackSize.y = std::max(limits->ptMinTrackSize.y, minimum.cy);
        }
        return 0;
    }
    case WM_NCLBUTTONDOWN:
        if (wparam == HTCAPTION && app->dock_window && app->workspace) {
            POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
            const auto screen = point;
            ScreenToClient(window, &point);
            if (IsZoomed(window)) {
                ShowWindow(window, SW_RESTORE);
                RECT restored{}; GetWindowRect(window, &restored);
                SetWindowPos(window, nullptr, screen.x - std::min(100L, (restored.right - restored.left) / 2), screen.y - app->window_frame().height / 2,
                    0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                point = screen; ScreenToClient(window, &point);
            }
            if (docking::begin_window_drag(*app->workspace, app->dock_window, point.x, point.y)) {
                GetWindowRect(window, &app->native_move_origin);
                app->native_grab = {screen.x - app->native_move_origin.left, screen.y - app->native_move_origin.top};
                app->native_dock_move = true;
                SetForegroundWindow(window); SetFocus(window); SetCapture(window);
                return 0;
            }
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_CLOSE:
        app->request_close(UI_CLOSE_SYSTEM);
        return 0;
    case WM_SIZE:
        app->maximized = wparam == SIZE_MAXIMIZED;
        app->width = LOWORD(lparam);
        app->height = HIWORD(lparam);
        app->dirty = true;
        if (app->opened && !app->closing && app->width > 0 && app->height > 0) {
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_DPICHANGED: {
        app->dpi = LOWORD(wparam);
        const auto& rect = *reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left,
                     rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
        app->dirty = true;
        return 0;
    }
    case WM_MOUSEHWHEEL:
    case WM_MOUSEWHEEL:
        if (app->gallery || app->root) {
            POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
            ScreenToClient(window, &point);
            const bool horizontal = message == WM_MOUSEHWHEEL;
            const double steps = static_cast<double>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA;
            app->scroll_gallery(horizontal ? steps : -steps, point.x, point.y, horizontal);
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_LBUTTONDOWN: {
        const int x = static_cast<short>(LOWORD(lparam));
        const int y = static_cast<short>(HIWORD(lparam));
        if (app->captured_control) { app->begin_drag(x, y); return 0; }
        const auto part = app->caption_part(x, y);
        if (part >= UI_DOCK_PART_WINDOW_MINIMIZE && part <= UI_DOCK_PART_WINDOW_CLOSE) {
            app->chrome_pressed = part; app->caption_hover(x, y); app->dirty = true; SetCapture(window); return 0;
        }
        if (part == UI_DOCK_PART_WINDOW_TITLE) {
            POINT point{x, y}; ClientToScreen(window, &point);
            return SendMessageW(window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(point.x, point.y));
        }
        app->hover(x, y);
        app->pressed_control = app->hovered_control;
        app->dirty = app->dirty || app->pressed_control;
        app->drag_origin={x,y};
        app->begin_drag(x, y, (wparam & MK_SHIFT) != 0);
        if ((app->pressed_control && !app->pressed_control->drag_text.empty()) || app->dragged_control || (app->workspace && app->workspace->drag.prepared)) {
            SetCapture(window);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int x = static_cast<short>(LOWORD(lparam));
        const int y = static_cast<short>(HIWORD(lparam));
        if (app->captured_control) { app->pointer_handled(UI_POINTER_MOVE, x, y); return 0; }
        if (app->native_dock_move && app->workspace) {
            POINT point{x, y}; ClientToScreen(window, &point);
            SetWindowPos(window, nullptr, point.x - app->native_grab.x, point.y - app->native_grab.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            ScreenToClient(window, &point);
            app->workspace->drag.active = true;
            docking::pointer(*app->workspace, app->dock_window, UI_POINTER_MOVE, point.x, point.y);
            return 0;
        }
        app->caption_hover(x, y);
        if (app->chrome_hover != UI_DOCK_PART_COUNT || app->chrome_pressed != UI_DOCK_PART_COUNT) {
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0}; TrackMouseEvent(&tracking); return 0;
        }
        if ((wparam & MK_LBUTTON) && app->pressed_control && !app->pressed_control->drag_text.empty() &&
            !(app->workspace && app->workspace->drag.prepared) &&
            (std::abs(x-app->drag_origin.x)>=GetSystemMetricsForDpi(SM_CXDRAG,app->dpi) ||
             std::abs(y-app->drag_origin.y)>=GetSystemMetricsForDpi(SM_CYDRAG,app->dpi))) {
            auto* source=std::exchange(app->pressed_control,nullptr);
            if (GetCapture()==window) ReleaseCapture();
            ui_drop_data data{UI_DROP_TEXT,source->drag_text.c_str()};
            ui_node_start_drag(source,&data);
            return 0;
        }
        if (app->pointer_handled(UI_POINTER_MOVE,x,y)) return 0;
        if (auto* node = app->dragged_control) {
            app->update_drag_value(*node, x, y);
        } else {
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
            TrackMouseEvent(&tracking);
            app->hover(x, y);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        app->caption_hover(-1, -1);
        app->dirty = (std::exchange(app->pressed_control, nullptr) != nullptr) || app->dirty;
        app->hover(-1, -1);
        return 0;
    case WM_CANCELMODE:
        app->chrome_pressed = UI_DOCK_PART_COUNT;
        if (app->native_dock_move) {
            app->native_dock_move = false;
            SetWindowPos(window, nullptr, app->native_move_origin.left, app->native_move_origin.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        app->cancel_pointer(app->pointer_x, app->pointer_y);
        if (GetCapture() == window) {
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (app->changing_capture) return 0;
        app->chrome_pressed = UI_DOCK_PART_COUNT;
        if (app->native_dock_move) {
            app->native_dock_move = false;
            SetWindowPos(window, nullptr, app->native_move_origin.left, app->native_move_origin.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        app->cancel_pointer(app->pointer_x, app->pointer_y);
        return 0;
    case WM_RBUTTONUP:
        app->context_menu(static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)));
        return 0;
    case WM_LBUTTONUP: {
        if (app->chrome_pressed != UI_DOCK_PART_COUNT) {
            const auto part = std::exchange(app->chrome_pressed, UI_DOCK_PART_COUNT);
            const auto hit = app->caption_part(static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)));
            if (GetCapture() == window) { ReleaseCapture(); }
            if (hit == part) { app->caption_action(part); }
            app->dirty = true; return 0;
        }
        if (app->native_dock_move && app->workspace) {
            app->native_dock_move = false;
            docking::pointer(*app->workspace, app->dock_window, UI_POINTER_UP, static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)));
            if (GetCapture() == window) { ReleaseCapture(); }
            return 0;
        }
        app->dirty = (std::exchange(app->pressed_control, nullptr) != nullptr) || app->dirty;
        if (app->end_pointer_event(static_cast<short>(LOWORD(lparam)),static_cast<short>(HIWORD(lparam)))) {
            if (GetCapture() == window) ReleaseCapture();
            return 0;
        }
        if (app->dragged_control) {
            app->finish_drag(static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)));
            if (GetCapture() == window) {
                ReleaseCapture();
            }
            return 0;
        }
        const int x = static_cast<short>(LOWORD(lparam));
        const int y = static_cast<short>(HIWORD(lparam));
        app->click(x, y);
        if (GetCapture() == window && app->workspace && !app->workspace->drag.prepared) { ReleaseCapture(); }
        if (app->focus && is_editor(app->focus->kind)) {
            SetFocus(window);
            app->place_ime(true);
        }
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE) app->release_pointer(true);
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_SETFOCUS:
        app->set_window_focus(true);
        app->reset_caret();
        return 0;
    case WM_KILLFOCUS:
        app->dismiss_commands(-1,-1);
        app->ime_composing = false;
        app->editor_return = app->editor_escape = false;
        app->set_window_focus(false);
        app->dirty = true;
        app->place_ime();
        return 0;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        if (app->focused && wparam < 256) {
            const unsigned modifiers = (GetKeyState(VK_CONTROL)<0 ? UI_KEY_CTRL : 0) |
                (GetKeyState(VK_SHIFT)<0 ? UI_KEY_SHIFT : 0) | (GetKeyState(VK_MENU)<0 ? UI_KEY_ALT : 0);
            const bool repeat = (lparam & (1L << 30)) != 0;
            if (!repeat) app->consumed_keys.reset(wparam);
            if (app->composing_text() || wparam == VK_PROCESSKEY) {
                // A candidate may commit before key-up. Keep its release out
                // of default activation, navigation and overlay dismissal.
                app->consumed_keys.set(wparam);
                if (wparam == VK_PROCESSKEY) {
                    const auto original = ImmGetVirtualKey(window);
                    if (original < 256) app->consumed_keys.set(original);
                }
                return DefWindowProcW(window, message, wparam, lparam);
            }
            if (app->native_key_down(windows_key_code(static_cast<unsigned>(wparam)), modifiers, repeat)) {
                app->consumed_keys.set(wparam);
                if (pending_translation && pending_translation->window == window && pending_translation->key == wparam)
                    pending_translation->consumed = true;
                return 0;
            }
            if (wparam == VK_RETURN && !repeat) app->editor_return = app->focus && is_editor(app->focus->kind);
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_SYSKEYUP:
        if (wparam < 256 && app->consumed_keys.test(wparam)) {
            app->consumed_keys.reset(wparam);
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_KEYUP:
        if (wparam < 256 && app->consumed_keys.test(wparam)) {
            app->consumed_keys.reset(wparam);
            if (wparam == VK_RETURN) app->editor_return = false;
            return 0;
        }
        if (app->focused) {
            if ((wparam == VK_RETURN && std::exchange(app->editor_return,false)) ||
                (wparam == VK_ESCAPE && std::exchange(app->editor_escape,false))) return 0;
            if (wparam == VK_ESCAPE) {
                if (app->native_dock_move) {
                    app->native_dock_move = false;
                    SetWindowPos(window, nullptr, app->native_move_origin.left, app->native_move_origin.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    if (GetCapture() == window) { ReleaseCapture(); }
                }
                if (app->workspace) { docking::cancel(*app->workspace); }
                app->dismiss_overlay();
            } else if (wparam == VK_SPACE || wparam == VK_RETURN) {
                app->key(false, false, 0);
            } else if (wparam == VK_TAB) {
                app->key(true, GetKeyState(VK_SHIFT) < 0, 0);
            } else if (wparam == VK_HOME || wparam == VK_END) {
                app->command_edge(wparam == VK_END);
            } else if (wparam == VK_LEFT || wparam == VK_RIGHT || wparam == VK_UP || wparam == VK_DOWN) {
                app->key(false, false, wparam == VK_LEFT || wparam == VK_UP ? -5 : 5, true, wparam == VK_UP || wparam == VK_DOWN);
            }
        }
        return 0;
    case WM_CHAR:
        if (wparam == '\b' && app->consumed_keys.test(VK_BACK)) return 0;
        if (wparam == '\r' && app->consumed_keys.test(VK_RETURN)) return 0;
        if (app->focus && is_editor(app->focus->kind)) {
            app->edit(window, static_cast<wchar_t>(wparam));
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_IME_COMPOSITION:
        // DefWindowProc splits a completed result into WM_CHARs. Record the
        // entire IME result as one replacement and leave preedit to the IME.
        if ((lparam & GCS_RESULTSTR) && app->focus && app->focus->kind == UI_TEXT_BOX &&
            app->focus->is_enabled() && app->in_scope(app->focus,app->modal_scope())) {
            if (app->focus->read_only) return 0;
            if (auto context = ImmGetContext(window)) {
                const auto bytes = ImmGetCompositionStringW(context,GCS_RESULTSTR,nullptr,0);
                try {
                    if (bytes > 0 && bytes % sizeof(wchar_t) == 0) {
                        std::wstring result(bytes/sizeof(wchar_t),L'\0');
                        if (ImmGetCompositionStringW(context,GCS_RESULTSTR,result.data(),DWORD(bytes)) == bytes) {
                            ImmReleaseContext(window,context);
                            context = nullptr;
                            if (app->allows_line_breaks(*app->focus) || result.find_first_of(L"\r\n") == result.npos)
                                app->replace_selection(*app->focus,result);
                            return 0;
                        }
                    }
                } catch (...) {
                    if (context) ImmReleaseContext(window,context);
                    app->render_failed = true;
                    return 0;
                }
                ImmReleaseContext(window,context);
            }
        }
        return DefWindowProcW(window,message,wparam,lparam);
    case WM_IME_ENDCOMPOSITION:
        app->ime_composing = false;
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_IME_STARTCOMPOSITION:
        app->ime_composing = true;
        [[fallthrough]];
    case WM_IME_NOTIFY: {
        const auto result = DefWindowProcW(window, message, wparam, lparam);
        if (message == WM_IME_STARTCOMPOSITION || wparam == IMN_OPENCANDIDATE) {
            app->place_ime(true);
        }
        return result;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        // During interactive resizing the native modal loop dispatches paint before poll resumes.
        if (app->opened && app->dirty && !app->closing && app->width > 0 && app->height > 0) {
            try {
                if (!app->render(false)) {
                    app->render_failed = true;
                }
            } catch (...) {
                app->render_failed = true;
            }
        }
        if (app->width > 0 && app->height > 0 &&
            app->dib.size() == static_cast<std::size_t>(app->width) * app->height * 4) {
            BITMAPINFO bitmap{};
            bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bitmap.bmiHeader.biWidth = app->width;
            bitmap.bmiHeader.biHeight = -app->height;
            bitmap.bmiHeader.biPlanes = 1;
            bitmap.bmiHeader.biBitCount = 32;
            bitmap.bmiHeader.biCompression = BI_RGB;
            SetDIBitsToDevice(dc, 0, 0, app->width, app->height, 0, 0, 0, app->height,
                              app->dib.data(), &bitmap, DIB_RGB_COLORS);
        }
        EndPaint(window, &paint);
        return 0;
    }
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}
#endif
}

uint32_t ui_api_version(void) { return UI_API_VERSION; }
ui_result ui_app_create(const ui_app_options* options, ui_app** out_app)
{
    if (!out_app) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    *out_app = nullptr;
    if (!options || options->struct_size < sizeof(*options)) return UI_ERROR_INVALID_ARGUMENT;
    if (options->api_version != UI_API_VERSION) return UI_ERROR_VERSION_MISMATCH;
    if (options && (
                    options->renderer > UI_ANGLE || (options->flags & ~(UI_HEADLESS | UI_SHOW_RENDERER | UI_DEBUG_PIPE)))) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (options && options->renderer != UI_AUTO && options->renderer != UI_SOFTWARE) {
        bool supported = false;
        switch (options->renderer) {
#ifdef SUNFLECK_GLES3
        case UI_GLES3:
            supported = true;
            break;
#endif
#ifdef _WIN32
        case UI_ANGLE:
            supported = true;
            break;
#endif
#ifdef SUNFLECK_D3D11
        case UI_D3D11:
            supported = true;
            break;
#endif
#ifdef SUNFLECK_METAL
        case UI_METAL:
            supported = true;
            break;
#endif
        default:
            break;
        }
        if (!supported || (options->flags & UI_HEADLESS)) {
            return UI_ERROR_UNSUPPORTED;
        }
    }
    try {
        auto app = std::make_unique<ui_app>();
        app->headless = options && (options->flags & UI_HEADLESS);
#ifdef _WIN32
        BOOL client_animation = TRUE;
        if (!app->headless && SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&client_animation,0))
            app->reduced_motion = !client_animation;
#endif
        if (options) {
            app->show_renderer = (options->flags & UI_SHOW_RENDERER) != 0;
            app->renderer = static_cast<ui_renderer>(options->renderer);
        }
        if (const char* pipe = std::getenv("SUNFLECK_DEBUG_PIPE"); pipe && options && (options->flags & UI_DEBUG_PIPE)) {
            const auto status = ui_app_enable_debug_server(app.get(), pipe);
            if (status != UI_OK) { return status; }
        }
        *out_app = app.release();
        return UI_OK;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result fleck::can_load(ui_app* app)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    return app->opened || app->closing || app->changing_tree || (app->workspace && app->workspace->notifying)
        ? UI_ERROR_INVALID_STATE : UI_OK;
}

static bool accepts_text(ui_node_kind kind);

template<class Entry, class Object>
static bool valid_fleck_exports(ui_app* app, const Entry* entries, size_t count, Object* Entry::* object)
{
    if (count && !entries) return false;
    try {
        std::set<std::string_view> names;
        for (size_t i = 0; i < count; ++i) {
            const auto& entry = entries[i];
            if (!entry.name || !binding_path(entry.name) || !(entry.*object) ||
                (entry.*object)->owner != app || !names.insert(entry.name).second) return false;
        }
    } catch (const std::bad_alloc&) { return false; }
    return true;
}

static ui_result apply_fleck_bindings(ui_app* app, ui_node& node, const fleck::Element& element,
                                     bool resolve, const ui_fleck_data_context* context, ui_model* model, const char*& message)
{
    node.command_mode = element.async_command ? UI_COMMAND_ASYNC : UI_COMMAND_SYNC;
    for (const auto& binding : element.bindings) {
        if (!resolve) {
            const auto status = components::validate_binding(node, binding);
            if (status != UI_OK) { message = "Invalid component property, binding source, type or mode"; return status; }
            continue;
        }
        const ui_binding_options options{sizeof(options), 1, binding.property, binding.path.c_str(), binding.mode, binding.trigger, binding.format.c_str()};
        auto status = binding_validate(node, options);
        if (status == UI_OK && resolve) { status = ui_node_bind_property(&node, model, &options); }
        if (status != UI_OK) { message = node.binding_message.empty() ? "Invalid property Binding: target, path, type, mode or model" : node.binding_message.c_str(); return status; }
    }
    return UI_OK;
}

static ui_result refresh_items(ui_node& host, ui_model* source, bool update_selection=true, bool validate_only=false);
static ui_result install_fleck_page(ui_app* app, fleck::Page&& page, std::string_view input, ui_fleck_diagnostic& result,
                                    bool resolve_bindings, const ui_fleck_data_context* context, ui_model* model, bool refresh)
{
    if (app->changing_tree) return UI_ERROR_INVALID_STATE;
    if (model && model->owner != app) { return UI_ERROR_INVALID_ARGUMENT; }
    if (context && (!valid_fleck_exports(app, context->text_sources, context->text_source_count,
                                         &ui_fleck_text_export::source) ||
                    !valid_fleck_exports(app, context->commands, context->command_count,
                                         &ui_fleck_command_export::command))) {
        fleck::report(input, 0, UI_FLECK_VALUE, "Invalid Fleck DataContext exports", result);
        return UI_ERROR_INVALID_ARGUMENT;
    }
    std::size_t offset = 0;
    std::unique_ptr<ui_model, decltype(&ui_model_destroy)> exported_model(nullptr, ui_model_destroy);
    if (resolve_bindings && context && !model) {
        ui_model* exports = nullptr;
        if (const auto status = ui_model_create(app, &exports); status != UI_OK) { return status; }
        exported_model.reset(exports);
        for (size_t i = 0; i < context->text_source_count; ++i) {
            const auto& entry = context->text_sources[i];
            if (const auto status = ui_model_add_text_source(exports, entry.name, entry.source); status != UI_OK) { return status; }
        }
        for (size_t i = 0; i < context->command_count; ++i) {
            const auto& entry = context->commands[i];
            if (const auto status = ui_model_add_command(exports, entry.name, entry.command); status != UI_OK) { return status; }
        }
        model = exports;
    }
    try {
        if (page.document_kind != "Window") { throw std::range_error("Load a Window page; register UserControl and ControlTemplate resources first"); }
        components::expand(app->component_registry, page.root);
        auto title = decode_ui_text(page.title.c_str());
        std::vector<std::unique_ptr<ui_node>> staged;
        FleckNames named;
        std::vector<FleckAnchor> anchors;
        auto* root = stage_fleck_node(app, page.root, nullptr, staged, named, anchors, offset, model);
        if (model && !root->has_local_data_context) {
            root->has_local_data_context = true;
            root->local_data_context = model;
            properties::written(*root, UI_PROPERTY_DATA_CONTEXT);
        }
        auto source = std::make_shared<devtools::Source>();
        source->page_id = refresh ? app->fleck_page.source->page_id : devtools::next_id(app);
        if (refresh) { source->uri = app->fleck_page.source->uri; }
        source->model = page.model;
        source->model_id = model ? model->debug_id : 0;
        source->fingerprint = fleck::fingerprint(page);
        std::vector<ui_node*> page_nodes;
        page_nodes.reserve(staged.size());
        for (const auto& node : staged) { node->source = source; page_nodes.push_back(node.get()); }
        for (const auto& anchor : anchors) {
            offset = anchor.offset;
            if (!named.resolve(anchor)) throw std::range_error("Invalid Fleck anchor target");
        }
        named.finish_lookup();
        if (refresh) {
            std::map<std::pair<std::string, std::string>, const ui_node*> edited_contexts;
            for (auto* old : app->fleck_page.nodes) {
                if (old->data_context_edited && !old->fleck_id.empty())
                    edited_contexts.emplace(std::make_pair(old->scope_path, old->fleck_id), old);
            }
            for (auto& next : staged) {
                const ui_node* oldContext = nullptr;
                if (!edited_contexts.empty() && !next->fleck_id.empty()) {
                    auto found = edited_contexts.find({next->scope_path, next->fleck_id});
                    if (found != edited_contexts.end()) oldContext = found->second;
                } else if (next.get() == root && next->fleck_id.empty() && app->fleck_page.root->fleck_id.empty() &&
                           app->fleck_page.root->data_context_edited) oldContext = app->fleck_page.root;
                const bool sameComponent = oldContext && ((!oldContext->component && !next->component) ||
                    (oldContext->component && next->component && oldContext->component->type->key == next->component->type->key));
                if (oldContext && oldContext->kind == next->kind && sameComponent) {
                    next->has_local_data_context = oldContext->has_local_data_context;
                    next->local_data_context = oldContext->local_data_context;
                    next->data_context_edited = true;
                    if (const auto context = oldContext->property_slots.find(UI_PROPERTY_DATA_CONTEXT); context != oldContext->property_slots.end()) {
                        next->property_slots[UI_PROPERTY_DATA_CONTEXT] = context->second;
                        if (oldContext->local_properties.test(UI_PROPERTY_DATA_CONTEXT)) next->local_properties.set(UI_PROPERTY_DATA_CONTEXT);
                    }
                }
                if (!next->component || next->fleck_id.empty()) { continue; }
                auto previous = std::find_if(app->fleck_page.nodes.begin(), app->fleck_page.nodes.end(), [&](auto* old) {
                    return old->component && old->scope_path == next->scope_path && old->fleck_id == next->fleck_id && old->component->type->key == next->component->type->key;
                });
                if (previous == app->fleck_page.nodes.end()) { continue; }
                if (fleck::range_template(next->kind) && next->fleck_value == (*previous)->fleck_value &&
                    (*previous)->local_properties.test(UI_PROPERTY_VALUE)) {
                    const auto binds_value = [](const fleck::Element& element) {
                        return std::any_of(element.bindings.begin(), element.bindings.end(), [](const auto& binding) {
                            return binding.property == UI_PROPERTY_VALUE;
                        });
                    };
                    if (!binds_value(next->component->declaration) && !binds_value((*previous)->component->declaration)) {
                        ui_binding_value base{};
                        if (auto status = ui_node_get_base_property(*previous, UI_PROPERTY_VALUE, &base); status != UI_OK) return status;
                        if (auto status = ui_node_set_property(next.get(), UI_PROPERTY_VALUE, &base); status != UI_OK) return status;
                    }
                }
                for (auto& [name, value] : next->component->values) {
                    auto old = (*previous)->component->values.find(name);
                    const auto& old_literals = (*previous)->component->declaration.properties;
                    const auto& new_literals = next->component->declaration.properties;
                    auto old_literal = old_literals.find(name), new_literal = new_literals.find(name);
                    bool same_literal = (old_literal == old_literals.end() && new_literal == new_literals.end()) ||
                        (old_literal != old_literals.end() && new_literal != new_literals.end() && old_literal->second == new_literal->second);
                    if (same_literal && old != (*previous)->component->values.end() && old->second.value.kind == value.value.kind) {
                        value.layers = old->second.layers;
                        value.layers.values.erase(UI_PRECEDENCE_ANIMATION);
                        value.layers.values.erase(UI_PRECEDENCE_INHERITED);
                    }
                }
                if (auto status = components::resolve_retained_values(*next->component); status != UI_OK) {
                    components::report(next->component->declaration, "Retained component property is invalid", result);
                    return status;
                }
            }
        }
        // Staging uses preorder, so each descriptor pairs with its newly created node.
        std::size_t index = 0;
        const auto bind = [&](const auto& self, const fleck::Element& element) -> ui_result {
            const char* message = nullptr;
            auto& node = *staged[index++];
            auto* inherited = model;
            const auto status = resolve_bindings ? components::bind(node, element, inherited) : apply_fleck_bindings(app, node, element, false, context, model, message);
            if (!message) { message = "Invalid component or property binding"; }
            if (status != UI_OK) {
                components::report(element, message, result);
                return status;
            }
            if (resolve_bindings && node.items_source &&
                (node.container_styles || node.item_template || !node.item_templates_by_label.empty() || !node.tree_children_path.empty())) {
                if (auto checked=refresh_items(node,node.items_source,false,true); checked!=UI_OK) {
                    components::report(element,"Invalid item template or item model binding",result);
                    return checked;
                }
            }
            for (const auto& child : element.children) {
                if (const auto child_status = self(self, child); child_status != UI_OK) {
                    return child_status;
                }
            }
            return UI_OK;
        };
        if (const auto status = bind(bind, page.root); status != UI_OK) {
            return status;
        }
        for (auto& node : staged) { components::validate_parts(*node); }
        if (refresh) {
            auto declared_dock = docking::from_fleck(app, *root);
            auto* active_dock = app->workspace.get();
            const bool remove_dock = active_dock && !declared_dock;
            if (remove_dock && (!active_dock->host->source ||
                std::any_of(active_dock->items.begin(), active_dock->items.end(), [&](const auto& item) {
                    return std::find(app->fleck_page.nodes.begin(), app->fleck_page.nodes.end(), item->content) == app->fleck_page.nodes.end();
                }))) {
                throw std::range_error("Live refresh cannot remove a programmatically registered Dock workspace or item");
            }
            std::map<const ui_node*, ui_node*> remap;
            std::map<std::pair<std::string, std::string>, ui_node*> old_ids;
            std::set<const ui_node*> reused;
            for (auto* node : app->fleck_page.nodes) {
                if (!node->fleck_id.empty()) { old_ids.emplace(std::pair{node->scope_path, node->fleck_id}, node); }
            }
            for (size_t i = 0; i < staged.size(); ++i) {
                auto* next = staged[i].get();
                ui_node* existing = nullptr;
                if (next == root && active_dock && active_dock->host == app->root && next->kind == UI_DOCK_HOST) {
                    existing = active_dock->host;
                } else if (!next->fleck_id.empty()) {
                    const auto found = old_ids.find(std::pair{next->scope_path, next->fleck_id});
                    if (found != old_ids.end()) { existing = found->second; }
                } else if (!next->parent) {
                    existing = app->root;
                } else {
                    const auto* parent = remap.at(next->parent);
                    if (parent != next->parent && parent->children.size() == next->parent->children.size()) {
                        const auto position = std::find(next->parent->children.begin(), next->parent->children.end(), next);
                        auto* candidate = parent->children[static_cast<size_t>(position - next->parent->children.begin())];
                        if (candidate->fleck_id.empty()) { existing = candidate; }
                    }
                }
                // Component wrappers are instance-bound. Replacing a host must retire its handle.
                if (next->component) { existing = nullptr; }
                if (existing && (existing->kind != next->kind || bool(existing->component) != bool(next->component) ||
                    (existing->component && existing->component->type->key != next->component->type->key))) { existing = nullptr; }
                if (existing && !reused.insert(existing).second) {
                    throw std::range_error("Live refresh matched an existing node more than once");
                }
                remap.emplace(next, existing ? existing : next);
            }
            std::function<ui_result()> commit_extensions;
            if (auto status = components::prepare_extension_refresh(staged, remap, commit_extensions); status != UI_OK) {
                return status;
            }
            std::optional<docking::Layout> updated_layout;
            std::vector<std::unique_ptr<ui_dock_item>> refreshed_items;
            std::vector<size_t> retained_items;
            std::vector<size_t> programmatic_items;
            if (declared_dock && active_dock) {
                if (remap.at(declared_dock->host) != active_dock->host) {
                    throw std::range_error("Live refresh requires the same Dock host");
                }
                updated_layout = active_dock->layout;
                bool removed_items = false;
                retained_items.reserve(declared_dock->items.size());
                for (size_t i = 0; i < active_dock->items.size(); ++i) {
                    const auto& item = active_dock->items[i];
                    if (std::find(app->fleck_page.nodes.begin(), app->fleck_page.nodes.end(), item->content) == app->fleck_page.nodes.end()) {
                        if (docking::find(*declared_dock, item->id)) {
                            throw std::range_error("A declared Dock item conflicts with a programmatically registered item");
                        }
                        programmatic_items.push_back(i);
                        declared_dock->defaults.emplace(item->id, active_dock->defaults.at(item->id));
                        continue;
                    }
                    if (!docking::find(*declared_dock, item->id)) {
                        docking::remove(*updated_layout, item->id);
                        updated_layout->placements.erase(item->id);
                        removed_items = true;
                        if (updated_layout->expanded == item->id) { updated_layout->expanded.clear(); }
                    }
                }
                refreshed_items.resize(declared_dock->items.size() + programmatic_items.size());
                if (removed_items) { docking::normalize(*updated_layout); }
                const auto previous_layout = *updated_layout;
                for (const auto& item : declared_dock->items) {
                    const auto found = std::find_if(active_dock->items.begin(), active_dock->items.end(),
                        [&](const auto& current) { return current->id == item->id; });
                    if (found == active_dock->items.end()) {
                        retained_items.push_back(active_dock->items.size());
                        updated_layout->placements.emplace(item->id, docking::Placement{});
                        std::string target;
                        const auto& placement = declared_dock->layout.placements.at(item->id);
                        for (const auto& peer : declared_dock->layout.regions.at(placement.group).tabs) {
                            const auto group = docking::group_of(*updated_layout, peer);
                            if (group && !docking::window_of(*updated_layout, group)) { target = peer; break; }
                        }
                        docking::place(*updated_layout, item->id, item->kind, target, UI_DOCK_CENTER, placement.index);
                        continue;
                    }
                    const auto state = updated_layout->placements.at(item->id).state;
                    if ((state == UI_DOCK_FLOATING && !(item->capabilities & UI_DOCK_CAN_FLOAT)) ||
                        (state == UI_DOCK_AUTO_HIDDEN && item->kind == UI_DOCK_TOOL_KIND && !(item->capabilities & UI_DOCK_CAN_AUTO_HIDE))) {
                        throw std::range_error("New Dock capabilities conflict with the current layout");
                    }
                    if ((*found)->kind != item->kind) {
                        // The content wrapper changes type and retires with its item handle.
                        // Keep a legal placement without mixing document/tool tabs.
                        if (updated_layout->expanded == item->id) { updated_layout->expanded.clear(); }
                        if (state == UI_DOCK_DOCKED || state == UI_DOCK_FLOATING) {
                            docking::remove(*updated_layout, item->id);
                            docking::normalize(*updated_layout);
                            docking::return_to(*updated_layout, *item);
                        } else if (state == UI_DOCK_AUTO_HIDDEN && item->kind == UI_DOCK_DOCUMENT_KIND) {
                            docking::place(*updated_layout, item->id, item->kind, "", UI_DOCK_CENTER, UINT32_MAX);
                        }
                        auto& placement = updated_layout->placements.at(item->id);
                        if (item->kind == UI_DOCK_DOCUMENT_KIND && placement.resume == UI_DOCK_AUTO_HIDDEN) {
                            placement.resume = UI_DOCK_DOCKED;
                        }
                        retained_items.push_back(active_dock->items.size());
                        continue;
                    }
                    if ((*found)->content != remap.at(item->content)) {
                        throw std::range_error("Live refresh could not retain Dock item content");
                    }
                    retained_items.push_back(static_cast<size_t>(found - active_dock->items.begin()));
                }
                for (auto& [id, region] : updated_layout->regions) {
                    const auto previous = previous_layout.regions.find(id);
                    if (previous != previous_layout.regions.end() &&
                        std::find(region.tabs.begin(), region.tabs.end(), previous->second.active) != region.tabs.end()) {
                        region.active = previous->second.active;
                    }
                }
                declared_dock->host->workspace = active_dock;
            }
            const std::set<ui_node*> old_page(app->fleck_page.nodes.begin(), app->fleck_page.nodes.end());
            if (declared_dock && !active_dock) {
                declared_dock->host = remap.at(declared_dock->host);
                for (auto& item : declared_dock->items) {
                    item->content = remap.at(item->content);
                }
            }
            const auto retired = [&](ui_node* node) { return old_page.contains(node) && !reused.contains(node); };
#if defined(SUNFLECK_X11)
            // Positioned/server-side preedit does not expose composition start/end.
            // Keep its editor alive until XIM focus leaves, including in Dock windows.
            const auto xim_retired = [&](const ui_window_context& window) {
                return window.xim_focused && retired(window.focus);
            };
            if (xim_retired(*app) || std::any_of(app->dock_windows.begin(), app->dock_windows.end(),
                [&](const auto& entry) { return xim_retired(*entry.second); })) { return UI_ERROR_INVALID_STATE; }
#endif
            const auto value_bound = [](const ui_node& node) {
                return std::any_of(node.declared_bindings.begin(), node.declared_bindings.end(),
                    [](const auto& binding) { return binding.property == UI_PROPERTY_VALUE; });
            };
            std::set<ui_node*> retained_radio_groups;
            for (const auto& next : staged) {
                auto* existing = remap.at(next.get());
                if (existing == next.get()) { continue; }
                const auto radio_count = [](const ui_node& parent) {
                    return std::count_if(parent.children.begin(), parent.children.end(),
                        [](const auto* child) { return child->kind == UI_RADIO_BUTTON; });
                };
                if (radio_count(*next) == 0 || radio_count(*next) != radio_count(*existing)) { continue; }
                const auto unchanged = std::all_of(next->children.begin(), next->children.end(), [&](auto* child) {
                    if (child->kind != UI_RADIO_BUTTON) { return true; }
                    auto* previous = remap.at(child);
                    return previous != child && previous->parent == existing && previous->fleck_value == child->fleck_value &&
                        !value_bound(*previous) && !value_bound(*child);
                });
                if (unchanged) { retained_radio_groups.insert(existing); }
            }
            const auto added = staged.size() - reused.size();
            if (added > app->nodes.max_size() - app->nodes.size()) { throw std::bad_alloc(); }
            app->nodes.reserve(app->nodes.size() + added);
            for (auto*& node : named.ordered) { node = remap.at(node); }
            for (auto*& node : page_nodes) { node = remap.at(node); }
            for (auto* existing : app->fleck_page.nodes) {
                if (retired(existing) && std::any_of(existing->bindings.begin(), existing->bindings.end(),
                    [](const auto& binding) { return binding.pending; })) {
                    return UI_ERROR_INVALID_STATE;
                }
                if (existing->parent && !old_page.contains(existing->parent)) {
                    throw std::range_error("Live refresh cannot replace externally parented nodes");
                }
                for (auto* child : existing->children) {
                    if (!old_page.contains(child)) {
                        if (declared_dock && active_dock && existing == active_dock->host &&
                            std::any_of(programmatic_items.begin(), programmatic_items.end(),
                                [&](size_t i) { return active_dock->items[i]->content == child; })) { continue; }
                        throw std::range_error("Live refresh cannot replace externally appended children");
                    }
                }
            }
            for (size_t i = 0; i < staged.size(); ++i) {
                auto& next = *staged[i];
                auto& existing = *page_nodes[i];
                next.parent = next.parent ? remap.at(next.parent) : nullptr;
                if (next.content_owner) next.content_owner = remap.at(next.content_owner);
                if (next.presented_button) next.presented_button = remap.at(next.presented_button);
                for (auto*& child : next.children) { child = remap.at(child); }
                next.anchor = next.anchor ? remap.at(next.anchor) : nullptr;
                if (next.component) {
                    next.component->host = &existing;
                }
                if (&next == &existing) { continue; }
                bool preserve_draft = false;
                for (const auto& binding : existing.bindings) {
                    if (!binding.pending) { continue; }
                    const auto match = std::find_if(next.bindings.begin(), next.bindings.end(), [&](const auto& candidate) {
                        return candidate.model == binding.model && candidate.property == binding.property &&
                            candidate.path == binding.path && candidate.format == binding.format &&
                            candidate.mode == binding.mode && candidate.trigger == binding.trigger;
                    });
                    if (match == next.bindings.end() || binding.property != UI_PROPERTY_TEXT ||
                        !is_editor(next.kind) || existing.text_source) { return UI_ERROR_INVALID_STATE; }
                    match->pending = true;
                    match->edit_owner = binding.edit_owner;
                    match->edit_revision = binding.edit_revision;
                    match->edit_path = binding.edit_path;
                    preserve_draft = true;
                }
                next.debug_id = existing.debug_id;
                if (next.is_focus_scope && existing.is_focus_scope) next.logical_focus_id = existing.logical_focus_id;
                next.dock_window = remove_dock ? 0 : existing.dock_window;
                next.offset = existing.offset;
                next.horizontal_offset = existing.horizontal_offset;
                next.scroll_dpi = existing.scroll_dpi;
                if (next.fleck_value == existing.fleck_value) {
                    next.expanded = existing.expanded;
                    if (!value_bound(next) && !value_bound(existing)) {
                        if (is_selector(next.kind) && existing.value < existing.item_panel().children.size()) {
                            auto* selected = existing.item_panel().children[existing.value];
                            const auto& rows = next.item_panel().children;
                            const auto found = std::find_if(rows.begin(), rows.end(), [&](auto* candidate) {
                                if (candidate == selected) return true;
                                // Template hosts are recreated on refresh. Match a named item within its selector.
                                return selected->kind == UI_LIST_ITEM && candidate->kind == UI_LIST_ITEM &&
                                    !selected->fleck_id.empty() && selected->fleck_id == candidate->fleck_id &&
                                    selected->scope_path == candidate->scope_path;
                            });
                            if (found != rows.end()) {
                                next.value = static_cast<unsigned>(found - rows.begin());
                            }
                        } else if ((next.kind == UI_RADIO_BUTTON && retained_radio_groups.contains(next.parent)) ||
                            next.kind == UI_TREE_ITEM || next.kind == UI_CHECK_BOX || next.kind == UI_SWITCH || next.kind == UI_TOGGLE_BUTTON ||
                            next.kind == UI_SLIDER || next.kind == UI_SPIN_BOX || next.kind == UI_SPLIT_VIEW) {
                            next.set_range_value(existing.range_value());
                        }
                        if (auto slot = existing.property_slots.find(UI_PROPERTY_VALUE);
                            slot != existing.property_slots.end() && slot->second.values.contains(UI_PRECEDENCE_ANIMATION)) {
                            ui_binding_value base{};
                            if (ui_node_get_base_property(&existing,UI_PROPERTY_VALUE,&base) == UI_OK)
                                next.set_range_value(base.kind == UI_VALUE_DOUBLE ? base.number : double(base.integer));
                        }
                        if (devtools::range_control(next.kind))
                            next.set_range_value(std::clamp(next.range_value(), next.minimum, next.maximum));
                        if (next.range_value() == existing.range_value() && existing.local_properties.test(UI_PROPERTY_VALUE)) {
                            properties::written(next, UI_PROPERTY_VALUE);
                        }
                    }
                }
                next.panel_callbacks = existing.panel_callbacks;
                next.render_callback = existing.render_callback;
                next.adorners = existing.adorners;
                next.native_control = existing.native_control;
                next.routed_handlers = existing.routed_handlers;
                next.tree_selected = existing.tree_selected;
                if (!next.component_scope) {
                    next.action = existing.action;
                    next.context = existing.context;
                    next.activation_handlers = existing.activation_handlers;
                    if (existing.input_handlers)
                        next.input_handlers = std::make_unique<ui_node::InputHandlers>(*existing.input_handlers);
                    next.pointer_handlers = existing.pointer_handlers;
                    next.drop_handler = existing.drop_handler;
                    next.drop_context = existing.drop_context;
                    next.drop_kinds = existing.drop_kinds;
                    next.drag_feedback = existing.drag_feedback;
                    next.feedback_context = existing.feedback_context;
                    next.feedback_kinds = existing.feedback_kinds;
                    next.command_bindings = existing.command_bindings;
                    for (const auto& [gesture, binding] : existing.input_bindings)
                        if (binding.local) next.input_bindings.insert_or_assign(gesture, binding);
                    if (existing.local_routed_command) {
                        next.routed_command = existing.routed_command;
                        next.local_routed_command = true;
                    }
                }
                next.action_concurrency = existing.action_concurrency;
                next.bounds = existing.bounds;
                next.visible = existing.visible;
                next.scroll_limit = existing.scroll_limit;
                next.scrollbar = existing.scrollbar;
                next.scrollbar_thumb = existing.scrollbar_thumb;
                if (is_editor(next.kind)) {
                    if (preserve_draft || (next.declared_bindings.empty() && existing.declared_bindings.empty() && !existing.text_source)) {
                        if (!next.accepts_return && existing.text.find_first_of(L"\r\n") != std::wstring::npos) {
                            return UI_ERROR_INVALID_STATE;
                        }
                        next.text = existing.text;
                        if (existing.local_properties.test(UI_PROPERTY_TEXT)) properties::written(next, UI_PROPERTY_TEXT);
                    }
                    next.caret = std::min(existing.caret, next.display_text().size());
                    next.select_all = existing.select_all;
                    next.selection_anchor=existing.selection_anchor ? std::optional<size_t>{std::min(*existing.selection_anchor,next.text.size())} : std::nullopt;
                    next.caret_trailing=existing.caret_trailing;
                    next.anchor_trailing=existing.anchor_trailing;
                }
            }
            if (declared_dock && active_dock) {
                for (const auto i : programmatic_items) {
                    declared_dock->host->children.push_back(active_dock->items[i]->content);
                }
            }
            static_assert(std::is_nothrow_move_assignable_v<ui_node>);
            std::optional<TreeEditScope> edit(std::in_place, *app);
            if (app->drop_active) leave_drop(*app,*app);
            for (auto& [id, window] : app->dock_windows) {
                (void)id;
                if (window->drop_active) leave_drop(*app,*window);
            }
            cancel_retired_capture(*app, retired);
            for (auto& node : app->nodes) {
                if (retired(node->anchor)) { node->anchor = nullptr; }
            }
            if (retired(app->focus)) {
                app->focus = nullptr;
                app->keyboard_focus = false;
            }
            if (retired(app->hovered_control)) { app->hovered_control = nullptr; }
#if defined(SUNFLECK_X11)
            if (retired(app->paste_target)) { app->paste_target = nullptr; }
#endif
            app->interactive.clear();
            app->headless_button_id = 0;
            app->scrollable.clear();
            app->overlays.clear();
            app->debug_paint_order.clear();
            app->debug_hover = 0;
            for (auto& [id, window] : app->dock_windows) {
                (void)id;
                if (retired(window->focus)) { window->focus = nullptr; window->keyboard_focus = false; }
                if (retired(window->hovered_control)) { window->hovered_control = nullptr; }
#if defined(SUNFLECK_X11)
                if (retired(window->paste_target)) { window->paste_target = nullptr; }
#endif
                window->interactive.clear();
                window->headless_button_id = 0;
                window->scrollable.clear();
                window->overlays.clear();
                window->debug_paint_order.clear();
                window->debug_hover = 0;
                window->dirty = true;
            }
            for (auto* old : old_page) {
                if (retired(old) && old->debug_id == app->debug_selection) { app->debug_selection = 0; }
            }
            for (auto& diagnostic : app->diagnostics) {
                if (!diagnostic.active) { continue; }
                if (std::any_of(old_page.begin(), old_page.end(), [&](auto* node) {
                    return node->debug_id == diagnostic.object && retired(node);
                })) {
                    diagnostic.active = false;
                    diagnostic.sequence = ++app->diagnostic_sequence;
                }
            }
            if (remove_dock) {
                for (auto& [id, window] : app->dock_windows) {
                    (void)id;
                    WindowScope scope(*app, window.get());
                    app->close_window();
                }
                app->dock_windows.clear();
                app->workspace.reset();
            }
            for (auto* old : old_page) { components::shutdown(*old); }
            std::erase_if(app->nodes, [&](const auto& node) { return retired(node.get()); });
            for (size_t i = 0; i < staged.size(); ++i) {
                if (page_nodes[i] == staged[i].get()) {
                    app->nodes.push_back(std::move(staged[i]));
                } else {
                    *page_nodes[i] = std::move(*staged[i]);
                    if (auto& source=page_nodes[i]->element_property_source) source->node=page_nodes[i];
                    if (auto& holder=page_nodes[i]->extended_properties) holder->host=page_nodes[i];
                }
            }
            app->fleck_page.named = std::move(named.ordered);
            app->root = remap.at(root);
            app->fleck_page.root = app->root;
            app->fleck_page.nodes = std::move(page_nodes);
            app->fleck_page.source = std::move(source);
            if (declared_dock && active_dock && !remove_dock) {
                for (size_t i = 0; i < declared_dock->items.size(); ++i) {
                    auto& declared = *declared_dock->items[i];
                    const auto previous = retained_items[i];
                    if (previous == active_dock->items.size()) {
                        declared.dock = active_dock;
                        refreshed_items[i] = std::move(declared_dock->items[i]);
                        continue;
                    }
                    auto item = std::move(active_dock->items[previous]);
                    item->title.swap(declared.title);
                    item->icon.swap(declared.icon);
                    item->min_width = declared.min_width;
                    item->min_height = declared.min_height;
                    item->capabilities = declared.capabilities;
                    refreshed_items[i] = std::move(item);
                }
                for (size_t i = 0; i < programmatic_items.size(); ++i) {
                    refreshed_items[declared_dock->items.size() + i] = std::move(active_dock->items[programmatic_items[i]]);
                }
                active_dock->items.swap(refreshed_items);
                std::swap(active_dock->layout, *updated_layout);
                active_dock->hovered.reset();
                active_dock->pressed.reset();
                active_dock->initial.swap(declared_dock->initial);
                active_dock->defaults.swap(declared_dock->defaults);
            } else if (declared_dock) {
                app->workspace = std::move(declared_dock);
            }
            if (commit_extensions) binding_app_error(app, commit_extensions());
            // Mounted controls may add children once the live tree is complete.
            edit.reset();
            for (auto* node : app->fleck_page.nodes) {
                if (!node->routed_command.empty()) node->refresh_command();
                try { components::mount(*node); } catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); }
            }
            app->dirty = true;
            return UI_OK;
        }
        if (staged.size() > app->nodes.max_size() - app->nodes.size()) {
            throw std::bad_alloc();
        }
        app->nodes.reserve(app->nodes.size() + staged.size());
        auto workspace = docking::from_fleck(app, *root);
        if (app->workspace && (!app->fleck_page.root || app->workspace->host->source != app->fleck_page.source)) {
            throw std::range_error("A programmatic Dock workspace is already installed");
        }
        if (app->fleck_page.root) {
            app->inactive_fleck_pages.reserve(app->inactive_fleck_pages.size() + 1);
            app->fleck_page.workspace = std::move(app->workspace);
            app->inactive_fleck_pages.push_back(std::move(app->fleck_page));
            app->fleck_page = {};
        }
        for (auto& node : staged) {
            app->nodes.push_back(std::move(node));
        }
        app->window_title = std::move(title);
        app->fleck_page.named = std::move(named.ordered);
        app->fleck_page.nodes = std::move(page_nodes);
        app->fleck_page.source = std::move(source);
        app->window_title_utf8 = std::move(page.title);
        app->configured_window = true;
        app->width = page.width;
        app->height = page.height;
        if (workspace) { app->workspace = std::move(workspace); }
        const auto installed = ui_app_set_root(app, root);
        if (installed == UI_OK) {
            app->fleck_page.root = root;
            app->fleck_page.exported_model = exported_model.release();
            for (auto* node : app->fleck_page.nodes) {
                try { components::mount(*node); } catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); }
            }
        }
        return installed;
    } catch (const components::Error& error) {
        fleck::report(input, offset, UI_FLECK_VALUE, error.what(), result);
        result.line = error.line; result.column = error.column;
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::range_error& error) {
        fleck::report(input, offset, UI_FLECK_VALUE, error.what(), result);
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        fleck::report(input, offset, UI_FLECK_RUNTIME, "Unable to allocate Fleck page", result);
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result fleck::install(ui_app* app, Page&& page, std::string_view input, ui_fleck_diagnostic& result,
                         bool resolve_bindings, const ui_fleck_data_context* context, ui_model* model)
{
    return install_fleck_page(app, std::move(page), input, result, resolve_bindings, context, model, false);
}

ui_result ui_app_load_fleck(ui_app* app, const char* utf8, size_t length, ui_fleck_diagnostic* diagnostic)
{
    return ui_app_load_fleck_with_context(app, utf8, length, nullptr, diagnostic);
}

ui_result ui_app_refresh_fleck(ui_app* app, const char* utf8, size_t length, ui_model* model, ui_fleck_diagnostic* diagnostic)
{
    ui_fleck_diagnostic local{};
    auto& result = diagnostic ? *diagnostic : local;
    result = {};
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!utf8 || (model && model->owner != app)) { return UI_ERROR_INVALID_ARGUMENT; }
    const auto started = std::chrono::steady_clock::now();
    const auto queue_generation = app->fleck_queue_generation;
    const auto record = [&](ui_result status) {
        auto& report = app->fleck_refresh_report;
        ++report.sequence;
        report.result = status;
        report.elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count();
        report.diagnostic = result;
        if (app->fleck_queue_generation == queue_generation) { app->queued_fleck_refresh.reset(); }
        return status;
    };
    const auto window_busy = [](const ui_window_context& window) {
        return window.dragged_control || window.pressed_control || window.ime_composing ||
            window.chrome_pressed != UI_DOCK_PART_COUNT || window.native_dock_move
#if defined(SUNFLECK_X11)
            || window.chrome_manual
#endif
            ;
    };
    const auto uses_model = [&](const ui_model* candidate) {
        return candidate == model || candidate == app->fleck_page.exported_model ||
            std::any_of(app->fleck_page.nodes.begin(), app->fleck_page.nodes.end(), [&](const auto* node) {
                return binding_data_context(*node) == candidate || std::any_of(node->bindings.begin(), node->bindings.end(), [&](const auto& binding) { return binding.model == candidate; });
            });
    };
    if (!app->opened || app->closing || !app->fleck_page.source || app->fleck_page.nodes.empty() ||
        app->root != app->fleck_page.nodes.front() || app->dispatching || app->drawing || app->current_action ||
        (app->workspace && (app->workspace->notifying || app->workspace->drag.prepared || app->workspace->menu)) ||
        window_busy(*app) || app->current != app->main_state.get() ||
        std::any_of(app->dock_windows.begin(), app->dock_windows.end(),
            [&](const auto& entry) { return window_busy(*entry.second); }) ||
        std::any_of(app->models.begin(), app->models.end(), [&](const auto& candidate) {
            return (candidate->notifying || candidate->callbacks) && uses_model(candidate.get());
        }) ||
        std::any_of(app->commands.begin(), app->commands.end(), [&](const auto& command) {
            return command->run && std::any_of(app->fleck_page.nodes.begin(), app->fleck_page.nodes.end(),
                [&](const auto* node) { return node->command == command.get(); });
        }) ||
        std::any_of(app->fleck_page.nodes.begin(), app->fleck_page.nodes.end(), [](const auto* node) {
            return node->running_actions || node->deferred_actions;
        })) { return UI_ERROR_INVALID_STATE; }
    const std::string_view input(utf8, length);
    try {
        fleck::Page page;
        if (!fleck::parse(input, page, result, app->component_registry.dictionaries)) { return record(UI_ERROR_INVALID_ARGUMENT); }
        auto* exported = app->fleck_page.exported_model;
        auto* refresh_model = model ? model : exported;
        ui_result status;
        {
            struct RefreshScope { ui_app* app; ~RefreshScope() { app->dispatching = false; } } scope{app};
            app->dispatching = true;
            const auto state = [&](ui_fleck_refresh_phase phase, ui_result result) {
                if (!app->fleck_state_callback) { return UI_OK; }
                try { return app->fleck_state_callback(app, phase, result, app->fleck_state_context); }
                catch (...) { return UI_ERROR_INVALID_STATE; }
            };
            const auto captured = state(UI_FLECK_REFRESH_CAPTURE, UI_OK);
            if (captured != UI_OK) {
                fleck::report(input, 0, UI_FLECK_RUNTIME, "Application state capture rejected Fleck refresh", result);
                return record(captured);
            }
            try {
                status = install_fleck_page(app, std::move(page), input, result, true, nullptr, refresh_model, true);
            } catch (const std::bad_alloc&) {
                if (const auto completed = state(UI_FLECK_REFRESH_COMPLETE, UI_ERROR_OUT_OF_MEMORY); completed != UI_OK) { binding_app_error(app, completed); }
                throw;
            } catch (...) {
                if (const auto completed = state(UI_FLECK_REFRESH_COMPLETE, UI_ERROR_INVALID_STATE); completed != UI_OK) { binding_app_error(app, completed); }
                fleck::report(input, 0, UI_FLECK_RUNTIME, "Unexpected Fleck refresh staging failure", result);
                return record(UI_ERROR_INVALID_STATE);
            }
            if (const auto completed = state(UI_FLECK_REFRESH_COMPLETE, status); completed != UI_OK) { binding_app_error(app, completed); }
        }
        if (status == UI_OK && exported && refresh_model != exported) {
            (void)ui_model_destroy(exported);
        }
        return status == UI_ERROR_INVALID_STATE && result.code == UI_FLECK_NONE ? status : record(status);
    } catch (const std::bad_alloc&) {
        fleck::report(input, 0, UI_FLECK_RUNTIME, "Unable to allocate Fleck page", result);
        return record(UI_ERROR_OUT_OF_MEMORY);
    }
}

ui_result ui_app_set_fleck_refresh_state_callback(ui_app* app, ui_fleck_refresh_state_callback callback, void* context)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (app->dispatching || app->drawing || app->closing) { return UI_ERROR_INVALID_STATE; }
    app->fleck_state_callback = callback;
    app->fleck_state_context = context;
    return UI_OK;
}

ui_result ui_app_queue_fleck_refresh(ui_app* app, const char* utf8, size_t length, ui_model* model)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if ((!utf8 && length) || length > 1024 * 1024 || (model && model->owner != app)) { return UI_ERROR_INVALID_ARGUMENT; }
    if (!utf8) {
        app->queued_fleck_refresh.reset();
        ++app->fleck_queue_generation;
        return UI_OK;
    }
    if (!app->opened || app->closing || !app->fleck_page.source || app->root != app->fleck_page.root) { return UI_ERROR_INVALID_STATE; }
    try {
        ui_app::QueuedFleckRefresh request{std::string(utf8, length), app->fleck_page.source->page_id, model ? model->debug_id : 0};
        if (app->queued_fleck_refresh) ++app->usage.replaced_refreshes;
        app->queued_fleck_refresh = std::move(request);
        ++app->fleck_queue_generation;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_app_get_fleck_refresh_status(ui_app* app, ui_fleck_refresh_status* status)
{
    if (!status || status->struct_size != sizeof(*status) || status->version != 1) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto result = check(app); result != UI_OK) { return result; }
    const auto& report = app->fleck_refresh_report;
    *status = {sizeof(*status), 1, report.sequence, report.result,
        app->queued_fleck_refresh || app->applying_queued_fleck_refresh ? 1u : 0u, report.elapsed_us, report.diagnostic};
    return UI_OK;
}

static void poll_fleck_refresh(ui_app* app)
{
    if (!app->queued_fleck_refresh) { return; }
    auto request = std::move(*app->queued_fleck_refresh);
    app->queued_fleck_refresh.reset();
    const auto generation = app->fleck_queue_generation;
    ui_model* model = nullptr;
    if (request.model) {
        const auto found = std::find_if(app->models.begin(), app->models.end(), [&](const auto& model) { return model->debug_id == request.model; });
        if (found != app->models.end()) { model = found->get(); }
    }
    if (!app->fleck_page.source || request.page != app->fleck_page.source->page_id || (request.model && !model) || app->closing) {
        auto& report = app->fleck_refresh_report;
        ++report.sequence;
        report.result = UI_ERROR_INVALID_STATE;
        report.elapsed_us = 0;
        fleck::report(request.text, 0, UI_FLECK_RUNTIME, "Queued refresh page or model is no longer active", report.diagnostic);
        return;
    }
    ui_fleck_diagnostic diagnostic{};
    struct ApplyingScope { ui_app* app; ~ApplyingScope() { app->applying_queued_fleck_refresh = false; } } scope{app};
    app->applying_queued_fleck_refresh = true;
    auto previous_resources = app->component_registry.documents;
    auto previous_dictionaries = app->component_registry.dictionaries;
    std::vector<ui_fleck_resource_entry> entries;
    for (const auto& resource : request.resources) { entries.push_back({resource.uri.c_str(), resource.removed ? nullptr : resource.text.c_str(), resource.text.size()}); }
    auto status = entries.empty() ? UI_OK : ui_app_register_fleck_resources(app, entries.data(), entries.size(), &diagnostic);
    if (status == UI_OK) { status = ui_app_refresh_fleck(app, request.text.data(), request.text.size(), model, &diagnostic); }
    else { auto& report = app->fleck_refresh_report; ++report.sequence; report.result = status; report.elapsed_us = 0; report.diagnostic = diagnostic; }
    if (status != UI_OK) { app->component_registry.documents.swap(previous_resources); app->component_registry.dictionaries.swap(previous_dictionaries); }
    if (status == UI_ERROR_INVALID_STATE && diagnostic.code == UI_FLECK_NONE && app->fleck_queue_generation == generation) {
        app->queued_fleck_refresh = std::move(request);
    }
}

ui_result ui_app_load_fleck_with_context(ui_app* app, const char* utf8, size_t length,
                                        const ui_fleck_data_context* context, ui_fleck_diagnostic* diagnostic)
{
    return ui_app_load_fleck_with_model(app, utf8, length, nullptr, context, diagnostic);
}

ui_result ui_app_load_fleck_with_model(ui_app* app, const char* utf8, size_t length,
    ui_model* model, const ui_fleck_data_context* context, ui_fleck_diagnostic* diagnostic)
{
    ui_fleck_diagnostic local{};
    auto& result = diagnostic ? *diagnostic : local;
    result = {};
    if (const auto status = fleck::can_load(app); status != UI_OK) {
        return status;
    }
    if (!utf8) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    const std::string_view input(utf8, length);
    try {
        fleck::Page page;
        return fleck::parse(input, page, result, app->component_registry.dictionaries)
            ? fleck::install(app, std::move(page), input, result, true, context, model) : UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        fleck::report(input, 0, UI_FLECK_RUNTIME, "Unable to allocate Fleck page", result);
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_app_get_fleck_root(ui_app* app, ui_node** out_root)
{
    if (!out_root) { return UI_ERROR_INVALID_ARGUMENT; }
    *out_root = nullptr;
    if (const auto status = check(app); status != UI_OK) { return status; }
    *out_root = app->fleck_page.root;
    return *out_root ? UI_OK : UI_ERROR_INVALID_STATE;
}

ui_result ui_app_discard_fleck_page(ui_app* app, ui_node* root)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!root || app->dispatching || app->drawing || app->current != app->main_state.get()) { return UI_ERROR_INVALID_STATE; }
    auto page = std::find_if(app->inactive_fleck_pages.begin(), app->inactive_fleck_pages.end(),
        [&](const auto& entry) { return entry.root == root; });
    if (page == app->inactive_fleck_pages.end() || (page->workspace && page->workspace->notifying)) { return UI_ERROR_INVALID_STATE; }
    const auto owns = [&](const ui_node* node) { return node && node->source == page->source; };
    if (owns(app->root)) return UI_ERROR_INVALID_STATE;
    for (auto* node : page->nodes) {
        if ((node->parent && !owns(node->parent)) ||
            std::any_of(node->children.begin(), node->children.end(), [&](auto* child) { return !owns(child); }) ||
            node->running_actions || node->deferred_actions ||
            std::any_of(node->bindings.begin(), node->bindings.end(), [](const auto& binding) { return binding.pending; })) {
            return UI_ERROR_INVALID_STATE;
        }
    }
    if (page->exported_model) {
        if (const auto status = ui_model_destroy(page->exported_model); status != UI_OK) { return status; }
    }
    TreeEditScope edit(*app);
    cancel_retired_capture(*app, owns);
    page->workspace.reset();
    for (auto& node : app->nodes) {
        if (owns(node->anchor)) { node->anchor = nullptr; }
        if (owns(node.get())) {
            for (const auto& binding : node->declared_bindings) {
                devtools::recover(*node, binding.property, binding.path);
            }
        }
    }
    for (auto* node : page->nodes) { components::shutdown(*node); }
    std::erase_if(app->nodes, [&](const auto& node) { return owns(node.get()); });
    app->inactive_fleck_pages.erase(page);
    return UI_OK;
}

ui_result ui_app_find_fleck_node(ui_app* app, const char* id, ui_node** out_node)
{
    if (!out_node) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    *out_node = nullptr;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (!id) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    const auto found = std::find_if(app->fleck_page.named.begin(), app->fleck_page.named.end(),
        [&](const ui_node* node) { return node->fleck_id == id && !node->component_scope; });
    if (found == app->fleck_page.named.end()) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    *out_node = *found;
    return UI_OK;
}

ui_result ui_app_set_window_options(ui_app* app, const char* title, uint32_t width, uint32_t height)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (app->opened || app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    if (!title || !resource_limits::dimensions(width,height)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    try {
        auto wide_title = decode_ui_text(title);
        std::string utf8_title(title);
        app->window_title = std::move(wide_title);
        app->window_title_utf8 = std::move(utf8_title);
        app->width = width;
        app->height = height;
        app->configured_window = true;
        return UI_OK;
    } catch (const std::range_error&) {
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

#ifdef _WIN32
namespace {
struct PhysicalWindowCoordinates {
    DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~PhysicalWindowCoordinates() { if (previous) SetThreadDpiAwarenessContext(previous); }
};

ui_result read_window_state(HWND hwnd, ui_window_state& state)
{
    PhysicalWindowCoordinates physical;
    RECT bounds{}, client{};
    if (!GetWindowRect(hwnd, &bounds) || !GetClientRect(hwnd, &client)) return UI_ERROR_PLATFORM;
    state = {sizeof(state), 1, bounds.left, bounds.top,
        static_cast<uint32_t>(client.right), static_cast<uint32_t>(client.bottom),
        GetDpiForWindow(hwnd), IsWindowVisible(hwnd) ? 1u : 0u, GetActiveWindow() == hwnd ? 1u : 0u,
        IsIconic(hwnd) ? UI_WINDOW_MINIMIZED : IsZoomed(hwnd) ? UI_WINDOW_MAXIMIZED : UI_WINDOW_NORMAL};
    return UI_OK;
}

// Deliver consistent snapshots outside Win32 callbacks. One OS operation can
// send WM_MOVE, WM_SIZE and WM_DPICHANGED recursively, in varying orders.
void notify_window_state(ui_app& app, uint32_t changes = 0)
{
    if (app.dock_window || app.headless || app.notifying_state) return;
    auto& prior = app.last_state;
    ui_window_state next{};
    if (changes == UI_WINDOW_CLOSED) {
        next = prior;
        next.visible = next.active = 0;
    } else {
        if (!app.window || app.closing || read_window_state(app.window, next) != UI_OK) return;
        if (next.visible && !std::exchange(app.first_show, true)) changes |= UI_WINDOW_FIRST_SHOWN;
        if (prior.version) {
            if (prior.x != next.x || prior.y != next.y) changes |= UI_WINDOW_MOVED;
            if (prior.client_width != next.client_width || prior.client_height != next.client_height) changes |= UI_WINDOW_RESIZED;
            if (prior.dpi != next.dpi) changes |= UI_WINDOW_DPI_CHANGED;
            if (prior.visible != next.visible) changes |= UI_WINDOW_VISIBILITY_CHANGED;
            if (prior.active != next.active) changes |= UI_WINDOW_ACTIVATION_CHANGED;
            if (prior.display != next.display) changes |= UI_WINDOW_DISPLAY_CHANGED;
        }
    }
    prior = next;
    if (!changes || !app.state_handler) return;
    app.notifying_state = true;
    ++app.window_callback_depth;
    try { app.state_handler(app.active_session, changes, &next, app.state_context); }
    catch (...) { binding_app_error(&app, UI_ERROR_INVALID_STATE); }
    --app.window_callback_depth;
    app.notifying_state = false;
}
}
#endif

static ui_result open_window(ui_app* app, [[maybe_unused]] bool show);

namespace {
ui_window_context& session_main(ui_window& window)
{
    return window.owner->active_session == &window ? main_window(*window.owner) : *window.main_state;
}

// Keep the original logical focus on the owner. Do not hold a raw focused
// node across a dialog, since a refresh may replace it while input is blocked.
void modal_input(ui_window& owner, bool block)
{
    auto& app = *owner.owner;
    SessionScope session(app,&owner);
    WindowScope main(app,app.main_state.get());
    if (block) {
        owner.restore_focus = app.focused;
        app.dismiss_commands(-1,-1);
        app.set_window_focus(false);
    }
    auto update = [&](ui_window_context& context) {
        if (block) cancel_window_capture(app,context);
        context.dirty = true;
#ifdef _WIN32
        if (block) {
            context.disabled_for_dialog = context.window && IsWindowEnabled(context.window);
            if (context.disabled_for_dialog) EnableWindow(context.window,FALSE);
        } else if (std::exchange(context.disabled_for_dialog,false) && context.window) {
            EnableWindow(context.window,TRUE);
        }
#endif
    };
    update(app);
    for (auto& [id,view] : app.dock_windows) { (void)id; update(*view); }
    if (block || app.closing || app.ended) return;
    if (app.headless) app.set_window_focus(owner.restore_focus);
#ifdef _WIN32
    if (app.window && IsWindowVisible(app.window) && IsWindowEnabled(app.window)) {
        SetActiveWindow(app.window);
        HWND child = app.focus ? static_cast<HWND>(native_control::handle(*app.focus)) : nullptr;
        SetFocus(child && IsWindowVisible(child) && IsWindowEnabled(child) ? child : app.window);
    }
#elif defined(SUNFLECK_X11)
    if (app.mapped && app.window) {
        XSetInputFocus(app.display,app.window,RevertToParent,CurrentTime);
        XFlush(app.display);
    }
#elif defined(SUNFLECK_MACOS)
    if (app.window) app.window->show();
#endif
}

void finish_dialog(ui_window& window)
{
    if (!window.modal()) return;
    auto& owner = *window.owner_window;
    window.dialog_result = window.requested_result == UI_DIALOG_ACCEPTED ? UI_DIALOG_ACCEPTED : UI_DIALOG_CANCELLED;
    owner.modal_child = nullptr;
    modal_input(owner,false);
}
}

ui_result ui_window_get_owner(ui_window* window, ui_window** owner)
{
    if (!window || !owner) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(window->owner); status != UI_OK) return status;
    *owner = window->owner_window;
    return UI_OK;
}

ui_result ui_window_set_owner(ui_window* window, ui_window* owner)
{
    if (!window || (owner && owner->owner != window->owner)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(window->owner); status != UI_OK) return status;
    for (auto* next = owner; next; next = next->owner_window)
        if (next == window) return UI_ERROR_INVALID_ARGUMENT;
    if (session_main(*window).opened || window->modal() || (owner && session_main(*owner).closing))
        return UI_ERROR_INVALID_STATE;
    window->owner_window = owner;
    return UI_OK;
}

ui_result ui_window_begin_dialog(ui_window* window, ui_window* owner)
{
    if (!window || !owner || owner->owner != window->owner) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *owner->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    if (owner->modal_child || owner->pending_close || !session_main(*owner).opened ||
        session_main(*owner).closing || app.window_callback_depth || app.changing_tree ||
        (app.workspace && app.workspace->notifying)) return UI_ERROR_INVALID_STATE;
    auto* previous = window->owner_window;
    if (auto status = ui_window_set_owner(window,owner); status != UI_OK) return status;
    struct Guard {
        ui_app& app;
        ~Guard() { --app.window_callback_depth; }
    } guard{app};
    ++app.window_callback_depth;
    owner->modal_child = window;
    modal_input(*owner,true);
    ui_result status;
    {
        SessionScope session(app,window);
        WindowScope main(app,app.main_state.get());
        status = open_window(&app,true);
        if (status == UI_OK && app.headless) app.set_window_focus(true);
    }
    if (status != UI_OK) {
        owner->modal_child = nullptr;
        window->owner_window = previous;
        modal_input(*owner,false);
    }
    return status;
}

ui_result ui_window_get_dialog_result(ui_window* window, ui_dialog_result* result)
{
    if (!window || !result) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(window->owner); status != UI_OK) return status;
    *result = window->dialog_result;
    return UI_OK;
}

ui_result ui_window_end_dialog(ui_window* window, ui_dialog_result result)
{
    if (!window || (result != UI_DIALOG_ACCEPTED && result != UI_DIALOG_CANCELLED)) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *window->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    if (!window->modal() || window->modal_child || window->pending_close || window->deciding_close ||
        !session_main(*window).opened || session_main(*window).closing) return UI_ERROR_INVALID_STATE;
    SessionScope session(app,window);
    WindowScope main(app,app.main_state.get());
    window->requested_result = result;
    app.request_close(UI_CLOSE_PROGRAMMATIC);
    return UI_OK;
}

ui_result ui_window_show_dialog(ui_window* window, ui_window* owner, ui_dialog_result* result)
{
    if (!window || !owner || !result) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *window->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    if (app.polling || app.dispatching || app.current_action || app.window_callback_depth ||
        app.current != app.main_state.get()) return UI_ERROR_INVALID_STATE;
    if (auto status = ui_window_begin_dialog(window,owner); status != UI_OK) return status;
    while (window->modal()) {
        auto status = ui_app_poll(&app,16);
        if (status != UI_OK && status != UI_TIMEOUT && status != UI_EXITED) return status;
    }
    *result = window->dialog_result;
    return UI_OK;
}

static ui_result open_window(ui_app* app, [[maybe_unused]] bool show)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (app->opened) {
        return UI_ERROR_INVALID_STATE;
    }
    auto* owner = app->dock_window ? nullptr : app->active_session->owner_window;
    if (owner && (!session_main(*owner).opened || session_main(*owner).closing)) return UI_ERROR_INVALID_STATE;
    if (!app->headless) {
#ifdef _WIN32
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW window_class{};
        window_class.lpfnWndProc = window_proc;
        window_class.hInstance = instance;
        window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        window_class.lpszClassName = L"SunfleckPreview";
        if (!RegisterClassW(&window_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return UI_ERROR_PLATFORM;
        }
        const auto previous_dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        RECT bounds{0, 0, 480, 320};
        const auto dpi = GetDpiForSystem();
        if (app->configured_window) {
            bounds.right = MulDiv(app->width, dpi, 96);
            bounds.bottom = MulDiv(app->height, dpi, 96);
            if (!app->workspace) { AdjustWindowRectExForDpi(&bounds, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi); }
        }
        auto width = bounds.right - bounds.left;
        auto height = bounds.bottom - bounds.top;
        if (app->minimum_width) {
            const auto minimum = window_extent(app->workspace != nullptr,
                MulDiv(app->minimum_width, dpi, 96), MulDiv(app->minimum_height, dpi, 96), dpi);
            width = std::max(width, minimum.cx);
            height = std::max(height, minimum.cy);
        }
        app->window = CreateWindowExW(0, window_class.lpszClassName, app->window_title.c_str(),
            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, width, height,
            owner ? session_main(*owner).window : nullptr, nullptr, instance, app->current);
        if (previous_dpi) {
            SetThreadDpiAwarenessContext(previous_dpi);
        }
        if (!app->window) {
            return UI_ERROR_PLATFORM;
        }
        register_drop_targets(*app);
        app->dpi = GetDpiForWindow(app->window);
        app->sync_window_frame();
        RECT client{};
        if (GetClientRect(app->window, &client)) {
            app->width = client.right;
            app->height = client.bottom;
        }
#elif defined(SUNFLECK_X11)
        app->display = XOpenDisplay(nullptr);
        if (!app->display) {
            return UI_ERROR_PLATFORM;
        }
        auto* d = app->display;
        const int screen = DefaultScreen(d);
        if (DefaultVisual(d, screen)->c_class != TrueColor) {
            app->close_x11();
            return UI_ERROR_UNSUPPORTED;
        }
        const int mm = DisplayWidthMM(d, screen);
        if (mm > 0) {
            app->dpi = std::clamp(static_cast<unsigned>(DisplayWidth(d, screen) * 25.4 / mm + 0.5), 48u, 384u);
        }
        const auto dimension = [&](int logical) {
            return app->configured_window ? std::max(1u, (logical * app->dpi + 48) / 96)
                                          : static_cast<unsigned>(logical);
        };
        app->window = XCreateSimpleWindow(d, RootWindow(d, screen), 0, 0,
            dimension(app->width), dimension(app->height), 0, 0, app->x11_background());
        app->wm_protocols = XInternAtom(d, "WM_PROTOCOLS", False);
        app->wm_delete = XInternAtom(d, "WM_DELETE_WINDOW", False);
        app->clipboard = XInternAtom(d, "CLIPBOARD", False);
        app->utf8 = XInternAtom(d, "UTF8_STRING", False);
        app->targets = XInternAtom(d, "TARGETS", False);
        app->paste_property = XInternAtom(d, "SUNFLECK_PASTE", False);
        XSetWMProtocols(d, app->window, &app->wm_delete, 1);
        x11_drop::attach(app->drop_target, d, app->window);
        XStoreName(d, app->window, app->window_title_utf8.c_str());
        const Atom title = XInternAtom(d, "_NET_WM_NAME", False);
        XChangeProperty(d, app->window, title, app->utf8, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(app->window_title_utf8.data()),
                        static_cast<int>(app->window_title_utf8.size()));
        if (XSupportsLocale()) {
            if (!std::getenv("XMODIFIERS")) {
                XSetLocaleModifiers("@im=ibus");
                app->input_method = XOpenIM(d, nullptr, nullptr, nullptr);
            }
            if (!app->input_method) {
                XSetLocaleModifiers("");
                app->input_method = XOpenIM(d, nullptr, nullptr, nullptr);
            }
        }
        if (app->input_method) {
            char** missing = nullptr;
            char* default_string = nullptr;
            int missing_count = 0;
            app->xim_fontset = XCreateFontSet(d, "-*-*-medium-r-normal--14-*-*-*-*-*-*-*,fixed",
                &missing, &missing_count, &default_string);
            if (missing) {
                XFreeStringList(missing);
            }
            XIMStyles* styles = nullptr;
            if (app->xim_fontset &&
                !XGetIMValues(app->input_method, XNQueryInputStyle, &styles, nullptr) && styles) {
                for (const XIMStyle style : {XIMPreeditPosition | XIMStatusNothing,
                                             XIMPreeditPosition | XIMStatusNone}) {
                    auto* const end = styles->supported_styles + styles->count_styles;
                    if (std::find(styles->supported_styles, end, style) == end) {
                        continue;
                    }
                    XPoint initial{0, 0};
                    if (auto attributes = XVaCreateNestedList(0, XNSpotLocation, &initial,
                                                              XNFontSet, app->xim_fontset, nullptr)) {
                        app->input_context = XCreateIC(app->input_method, XNInputStyle, style,
                            XNClientWindow, app->window, XNFocusWindow, app->window,
                            XNPreeditAttributes, attributes, nullptr);
                        XFree(attributes);
                    }
                    if (app->input_context) {
                        app->xim_positioned = true;
                        break;
                    }
                }
                XFree(styles);
            }
            if (!app->input_context) {
                app->input_context = XCreateIC(app->input_method, XNInputStyle,
                    XIMPreeditNothing | XIMStatusNothing, XNClientWindow, app->window,
                    XNFocusWindow, app->window, nullptr);
            }
        }
        long input_mask = 0;
        if (app->input_context) {
            XGetICValues(app->input_context, XNFilterEvents, &input_mask, nullptr);
        }
        XSelectInput(d, app->window, ExposureMask | StructureNotifyMask | PropertyChangeMask | ButtonPressMask | ButtonReleaseMask |
            KeyPressMask | KeyReleaseMask | FocusChangeMask | PointerMotionMask | LeaveWindowMask | input_mask);
        app->sync_window_frame(true);
        if (owner) XSetTransientForHint(d,app->window,session_main(*owner).window);
        XMapWindow(d, app->window);
        XFlush(d);
#ifdef SUNFLECK_ATSPI
        app->accessibility_window = x11_accessibility::open(app->current, x11_accessible_action);
#endif
#elif defined(SUNFLECK_MACOS)
        try {
            auto window = std::make_unique<macos::Window>();
            if (!window->open(app->window_title_utf8.c_str(), app->configured_window ? app->width : 480,
                              app->configured_window ? app->height : 320, app->current, macos_event)) {
                return UI_ERROR_PLATFORM;
            }
            if (owner) window->set_owner(*session_main(*owner).window);
            app->window = std::move(window);
        } catch (const std::bad_alloc&) {
            return UI_ERROR_OUT_OF_MEMORY;
        }
#else
        return UI_ERROR_UNSUPPORTED;
#endif
        try {
#ifdef SUNFLECK_METAL
            if (app->renderer == UI_AUTO || app->renderer == UI_METAL) {
                app->gpu = app->window->metal();
            }
#endif
#ifdef SUNFLECK_SKIA_D3D12
            if (app->renderer == UI_AUTO) {
                auto gpu = std::make_unique<SkiaD3d12Surface>();
                if (gpu->open(app->window)) app->gpu = std::move(gpu);
            }
#endif
#ifdef SUNFLECK_D3D11
            if (app->renderer == UI_D3D11
#ifndef SUNFLECK_SKIA_D3D12
                || app->renderer == UI_AUTO
#endif
            ) {
                auto gpu = std::make_unique<D3d11Surface>();
                if (gpu->open(app->window)) {
                    app->gpu = std::move(gpu);
                }
            }
#endif
#ifdef SUNFLECK_GLES3
#ifdef _WIN32
            if (app->renderer == UI_GLES3 || app->renderer == UI_ANGLE) {
                auto gpu = std::make_unique<GlesSurface>();
                if (gpu->open(EGL_DEFAULT_DISPLAY, app->window, 0)) {
                    app->gpu = std::move(gpu);
                }
            }
#else
            if (app->renderer == UI_AUTO || app->renderer == UI_GLES3) {
                auto gpu = std::make_unique<GlesSurface>();
                const auto visual = XVisualIDFromVisual(DefaultVisual(app->display, DefaultScreen(app->display)));
                if (gpu->open(app->display, app->window, static_cast<int>(visual))) {
                    app->gpu = std::move(gpu);
                }
            }
#endif
#endif
            app->update_renderer_title();
        } catch (const std::bad_alloc&) {
            app->close_window();
            return UI_ERROR_OUT_OF_MEMORY;
        }
        if (!app->gpu) {
            if (app->renderer == UI_ANGLE) {
                std::fprintf(stderr, "Sunfleck: ANGLE unavailable, using CPU rendering\n");
            } else if (app->renderer != UI_AUTO && app->renderer != UI_SOFTWARE) {
                app->close_window();
                return UI_ERROR_PLATFORM;
            }
        }
    }
    app->opened = true;
#ifdef _WIN32
    if (app->window) {
        notify_window_state(*app, UI_WINDOW_CREATED);
        if (show && !app->closing) {
            ShowWindow(app->window, SW_SHOW);
            notify_window_state(*app);
        }
    }
#endif
#ifdef SUNFLECK_MACOS
    if (app->window) {
        app->window->show();
    }
#endif
    return UI_OK;
}

ui_result ui_app_open_window(ui_app* app)
{
    return open_window(app, true);
}

namespace {
ui_result native_window_access(ui_window* window)
{
    if (!window) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status = check(window->owner); status != UI_OK) return status;
#ifdef _WIN32
    return window->owner->headless ? UI_ERROR_UNSUPPORTED : UI_OK;
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}

#ifdef _WIN32
ui_window_context& native_window_context(ui_window& window)
{
    return window.owner->active_session == &window ? main_window(*window.owner) : *window.main_state;
}

ui_result size_native_client(ui_app& app, uint32_t width, uint32_t height)
{
    const auto dpi = GetDpiForWindow(app.window);
    width = std::max(width, static_cast<uint32_t>(MulDiv(app.minimum_width, dpi, 96)));
    height = std::max(height, static_cast<uint32_t>(MulDiv(app.minimum_height, dpi, 96)));
    if (!resource_limits::dimensions(width, height)) return UI_ERROR_INVALID_ARGUMENT;
    const auto size = window_extent(app.workspace != nullptr, width, height, dpi);
    return SetWindowPos(app.window, nullptr, 0, 0, size.cx, size.cy, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE)
        ? UI_OK : UI_ERROR_PLATFORM;
}
#endif

enum class WindowOperation { create, show, move, resize, minimum, activate, display };
ui_result change_native_window(ui_window* window, [[maybe_unused]] WindowOperation action,
                               [[maybe_unused]] int64_t first = 0, [[maybe_unused]] int64_t second = 0)
{
    if (auto status = native_window_access(window); status != UI_OK) return status;
#ifdef _WIN32
    auto& app = *window->owner;
    if (app.active_session != window && (app.window_callback_depth || (app.dispatching && !app.in_post)))
        return UI_ERROR_INVALID_STATE;
    SessionScope session(app, window);
    WindowScope view(app, app.main_state.get());
    if (app.closing || app.ended || app.notifying_state ||
        (app.active_session->modal_child && action == WindowOperation::activate)) return UI_ERROR_INVALID_STATE;
    if (!app.opened && action != WindowOperation::create && action != WindowOperation::minimum)
        return UI_ERROR_INVALID_STATE;
    struct NativeCall {
        ui_app& app;
        ~NativeCall() { --app.window_callback_depth; }
    } guard{app};
    ++app.window_callback_depth;
    PhysicalWindowCoordinates physical;
    switch (action) {
    case WindowOperation::create:
        return open_window(&app, false);
    case WindowOperation::minimum: {
        const auto width = static_cast<uint32_t>(first), height = static_cast<uint32_t>(second);
        if ((width || height) && !resource_limits::dimensions(width, height)) return UI_ERROR_INVALID_ARGUMENT;
        const auto old_width = std::exchange(app.minimum_width, width);
        const auto old_height = std::exchange(app.minimum_height, height);
        if (!width || !app.opened || IsZoomed(app.window) || IsIconic(app.window)) return UI_OK;
        if (auto status = size_native_client(app, app.width, app.height); status != UI_OK) {
            app.minimum_width = old_width;
            app.minimum_height = old_height;
            return status;
        }
        break;
    }
    case WindowOperation::show:
        if (!IsWindowVisible(app.window)) ShowWindow(app.window, SW_SHOW);
        break;
    case WindowOperation::move:
        if (IsZoomed(app.window) || IsIconic(app.window)) return UI_ERROR_INVALID_STATE;
        if (!SetWindowPos(app.window, nullptr, static_cast<int>(first), static_cast<int>(second), 0, 0,
                          SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER)) return UI_ERROR_PLATFORM;
        break;
    case WindowOperation::resize: {
        if (IsZoomed(app.window) || IsIconic(app.window)) return UI_ERROR_INVALID_STATE;
        const auto width = static_cast<uint32_t>(first), height = static_cast<uint32_t>(second);
        if (!resource_limits::dimensions(width, height)) return UI_ERROR_INVALID_ARGUMENT;
        if (auto status = size_native_client(app, width, height); status != UI_OK) return status;
        break;
    }
    case WindowOperation::activate:
        if (!IsWindowVisible(app.window)) return UI_ERROR_INVALID_STATE;
        if (IsIconic(app.window)) ShowWindow(app.window, SW_RESTORE);
        SetActiveWindow(app.window);
        if (GetActiveWindow() != app.window) return UI_ERROR_PLATFORM;
        break;
    case WindowOperation::display:
        if (first < UI_WINDOW_NORMAL || first > UI_WINDOW_MINIMIZED) return UI_ERROR_INVALID_ARGUMENT;
        if (!IsWindowVisible(app.window)) return UI_ERROR_INVALID_STATE;
        ShowWindow(app.window, first == UI_WINDOW_MAXIMIZED ? SW_MAXIMIZE :
                              first == UI_WINDOW_MINIMIZED ? SW_MINIMIZE : SW_RESTORE);
        break;
    }
    notify_window_state(app);
    return UI_OK;
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}
}

ui_result ui_window_get_native_handle(ui_window* window, void** handle)
{
    if (!handle) return UI_ERROR_INVALID_ARGUMENT;
    *handle = nullptr;
    const auto status = native_window_access(window);
#ifdef _WIN32
    if (status != UI_OK) return status;
    auto& target = native_window_context(*window);
    if (!target.opened || target.closing || !target.window) return UI_ERROR_INVALID_STATE;
    *handle = target.window;
#endif
    return status;
}

ui_result ui_app_get_native_control_backend(ui_app* app, ui_native_control_backend* backend)
{
    if (!backend) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    *backend = UI_NATIVE_CONTROL_NONE;
#ifdef _WIN32
    if (!app->headless) *backend = UI_NATIVE_CONTROL_WIN32_CHILD;
#endif
    return UI_OK;
}

static ui_result native_control_access(ui_node* target)
{
    if (!target) return UI_ERROR_INVALID_ARGUMENT;
    ui_native_control_backend backend{};
    if (auto status = ui_app_get_native_control_backend(target->owner,&backend); status != UI_OK) return status;
    if (backend == UI_NATIVE_CONTROL_NONE) return UI_ERROR_UNSUPPORTED;
    if (target->kind != UI_CANVAS && target->kind != UI_PANEL && target->kind != UI_BORDER)
        return UI_ERROR_UNSUPPORTED;
    return UI_OK;
}

ui_result ui_node_attach_native_control(ui_node* target, void* handle, ui_native_control_ownership ownership)
{
    if (!handle || (ownership != UI_NATIVE_CONTROL_BORROWED && ownership != UI_NATIVE_CONTROL_OWNED))
        return UI_ERROR_INVALID_ARGUMENT;
    auto status = native_control_access(target);
#ifdef _WIN32
    if (status != UI_OK) return status;
    auto& app = *target->owner;
    SessionScope session(app,target->window_owner);
    WindowScope context(app,app.main_state.get());
    if (!app.opened || app.closing || !app.window || !app.owns_input(target) || app.changing_tree)
        return UI_ERROR_INVALID_STATE;
    status = native_control::attach(app.native_controls,*target,app.window,handle,ownership);
    if (status == UI_OK) binding_app_dirty(&app);
#endif
    return status;
}

ui_result ui_node_detach_native_control(ui_node* target)
{
    if (auto status = native_control_access(target); status != UI_OK) return status;
    if (target->owner->changing_tree) return UI_ERROR_INVALID_STATE;
    if (target->native_control) {
        target->native_control.reset();
        binding_app_dirty(target->owner);
    }
    return UI_OK;
}

ui_result ui_node_get_native_control(ui_node* target, void** handle)
{
    if (!handle) return UI_ERROR_INVALID_ARGUMENT;
    *handle = nullptr;
    auto status = native_control_access(target);
#ifdef _WIN32
    if (status == UI_OK) *handle = native_control::handle(*target);
#endif
    return status;
}

ui_result ui_window_get_state(ui_window* window, ui_window_state* state)
{
    if (!state || state->struct_size < sizeof(ui_window_state) || state->version != 1) return UI_ERROR_INVALID_ARGUMENT;
    void* handle = nullptr;
    const auto status = ui_window_get_native_handle(window, &handle);
#ifdef _WIN32
    if (status == UI_OK) return read_window_state(static_cast<HWND>(handle), *state);
#endif
    return status;
}

ui_result ui_window_set_state_handler(ui_window* window, [[maybe_unused]] ui_window_state_handler handler,
                                      [[maybe_unused]] void* context)
{
    const auto status = native_window_access(window);
#ifdef _WIN32
    if (status != UI_OK) return status;
    auto& target = native_window_context(*window);
    if (target.notifying_state || target.closing) return UI_ERROR_INVALID_STATE;
    if (handler && target.opened) {
        if (auto result = read_window_state(target.window, target.last_state); result != UI_OK) return result;
    }
    target.state_handler = handler;
    target.state_context = handler ? context : nullptr;
#endif
    return status;
}

ui_result ui_window_create_hidden(ui_window* window) { return change_native_window(window, WindowOperation::create); }
ui_result ui_window_show(ui_window* window) { return change_native_window(window, WindowOperation::show); }
ui_result ui_window_set_position(ui_window* window, int32_t x, int32_t y)
{
    return change_native_window(window, WindowOperation::move, x, y);
}
ui_result ui_window_set_client_size(ui_window* window, uint32_t width, uint32_t height)
{
    return change_native_window(window, WindowOperation::resize, width, height);
}
ui_result ui_window_set_minimum_size(ui_window* window, uint32_t width, uint32_t height)
{
    return change_native_window(window, WindowOperation::minimum, width, height);
}
ui_result ui_window_activate(ui_window* window) { return change_native_window(window, WindowOperation::activate); }
ui_result ui_window_set_display_state(ui_window* window, ui_window_display_state display)
{
    return change_native_window(window, WindowOperation::display, display);
}

// A view can switch its backing collection while keeping its own model ID.
// Equal numeric identities from two unrelated collections must not alias.
static const ui_model* grid_source(const ui_model* source)
{
    while (source && source->collection->source) source = source->collection->source;
    return source;
}

static uint64_t item_domain(const ui_model* source)
{
    source = grid_source(source);
    return source ? source->debug_id : 0;
}

// The platform may have arranged a window in its paint callback. Finish here,
// outside drawing, because entering a cell editor may replace realized nodes.
static ui_result finish_scroll_layout(ui_app& app)
{
    std::vector<uint64_t> pending;
    for (auto* host : app.scrollable) {
        if (!host->scroll_state) continue;
        auto& state = *host->scroll_state;
        const auto origin = std::exchange(state.origin, 0u);
        const auto& next = state.metrics;
        const auto old = std::exchange(state.reported, next);
        if (state.handler) {
            const auto changed = [](double a, double b) { return std::abs(a-b) > 1.e-7; };
            uint32_t flags = 0;
            if (changed(old.left,next.left) || changed(old.top,next.top)) flags |= UI_SCROLL_OFFSET_CHANGED | origin;
            if (changed(old.viewport_width,next.viewport_width) || changed(old.viewport_height,next.viewport_height))
                flags |= UI_SCROLL_VIEWPORT_CHANGED;
            if (changed(old.extent_width,next.extent_width) || changed(old.extent_height,next.extent_height) ||
                (!(flags & UI_SCROLL_VIEWPORT_CHANGED) && (changed(old.max_left,next.max_left) || changed(old.max_top,next.max_top))))
                flags |= UI_SCROLL_EXTENT_CHANGED;
            if (flags) {
                const bool previous = std::exchange(app.reading_cell, true);
                try { state.handler(state.context, host, flags, &next); }
                catch (...) { binding_app_error(&app, UI_ERROR_INVALID_STATE); }
                app.reading_cell = previous;
            }
        }
        if (state.status == UI_REVEAL_PENDING && state.arranged_revision >= 0) pending.push_back(host->debug_id);
    }
    for (auto id : pending) {
        ui_node* host = nullptr;
        if (ui_app_find_debug_node(&app,id,&host) != UI_OK || !host->scroll_state) continue;
        auto& state = *host->scroll_state;
        if (state.status != UI_REVEAL_PENDING || state.arranged_revision < 0) continue;
        if (!host->items_source || state.source != item_domain(host->items_source) || !app.owns_input(host)) {
            state.status = UI_REVEAL_UNAVAILABLE;
            continue;
        }
        if (host->items_refresh_pending || state.arranged_revision != host->items_source->collection->revision) {
            state.arranged_revision = -1;
            binding_app_dirty(&app);
            continue;
        }
        ui_node* target = nullptr;
        if (ui_node_get_realized_item(host,state.identity,state.column,&target) != UI_OK || !target ||
            target->visible.left >= target->visible.right || target->visible.top >= target->visible.bottom) {
            state.status = UI_REVEAL_UNAVAILABLE;
            continue;
        }
        state.status = UI_REVEAL_COMPLETED;
        if (state.mode == UI_REVEAL_ONLY) continue;
        if (!ui_app::in_scope(target,app.modal_scope()) || !target->is_enabled()) {
            state.status = UI_REVEAL_NOT_FOCUSABLE;
            continue;
        }
        ui_result result = UI_ERROR_INVALID_STATE;
        if (state.mode == UI_REVEAL_EDIT && !target->grid_cell_editor) {
            ui_node* row = nullptr;
            ui_node* editor = nullptr;
            if (ui_node_get_realized_item(host,state.identity,UINT32_MAX,&row) == UI_OK && row) {
                if (row->cell_edit && row->cell_edit->column == state.column && row->cell_edit->input)
                    result = ui_node_focus(row->cell_edit->input);
                else result = ui_data_grid_begin_edit(row,state.column,&editor);
            }
        } else {
            result = ui_node_focus(target);
        }
        if (result != UI_OK && state.status == UI_REVEAL_COMPLETED) state.status = UI_REVEAL_NOT_FOCUSABLE;
        if (result != UI_OK && result != UI_ERROR_UNSUPPORTED && result != UI_ERROR_INVALID_STATE) return result;
    }
    return UI_OK;
}

static ui_result poll_window(ui_app* app, uint32_t timeout_ms)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (!app->opened || app->dispatching) {
        return UI_ERROR_INVALID_STATE;
    }
    app->sync_window_frame();
    bool handled = false;
#ifdef SUNFLECK_MACOS
    if (app->window && !app->closing) {
        handled = macos::Window::poll(app->dirty && app->window->visible() ? 0 : timeout_ms);
    }
#endif
#ifdef _WIN32
    if (app->window && !app->closing) {
        if (!(app->dirty && app->width > 0 && app->height > 0) && timeout_ms) {
            if (MsgWaitForMultipleObjectsEx(0, nullptr, timeout_ms == INFINITE ? INFINITE - 1 : timeout_ms,
                                            QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED) {
                return UI_ERROR_PLATFORM;
            }
        }
        MSG msg{};
        unsigned events = 0;
        // Text services and other Win32 helpers own windows on this UI thread too.
        // Filtering by the preview HWND can strand their messages and stall input.
        while (!app->closing && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                app->closing = true;
                break;
            }
            bool child_tab = false;
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && msg.hwnd) {
                auto parent = GetParent(msg.hwnd);
                if (parent && GetClassLongPtrW(parent,GCLP_WNDPROC) == reinterpret_cast<ULONG_PTR>(window_proc)) {
                    auto* context = reinterpret_cast<ui_window_context*>(GetWindowLongPtrW(parent,GWLP_USERDATA));
                    if (context && context->application) {
                        auto& owner = *context->application;
                        WindowScope scope(owner,context);
                        if (native_control::find(owner.native_controls,msg.hwnd) &&
                            !(SendMessageW(msg.hwnd,WM_GETDLGCODE,VK_TAB,reinterpret_cast<LPARAM>(&msg)) &
                              (DLGC_WANTTAB | DLGC_WANTALLKEYS))) {
                            if (auto* target = native_control::find(owner.native_controls,msg.hwnd)) {
                                owner.assign_focus(target);
                                owner.key(true,GetKeyState(VK_SHIFT) < 0,0);
                                child_tab = true;
                            }
                        }
                    }
                }
            }
            if (child_tab) {
                handled = true;
                if (++events >= 256) break;
                continue;
            }
            if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN ||
                 msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) && msg.hwnd &&
                GetClassLongPtrW(msg.hwnd, GCLP_WNDPROC) == reinterpret_cast<ULONG_PTR>(window_proc)) {
                KeyTranslation key{msg.hwnd, msg.wParam};
                auto* previous = std::exchange(pending_translation, &key);
                DispatchMessageW(&msg);
                pending_translation = previous;
                if (!key.consumed && (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN))
                    TranslateMessage(&msg);
            } else {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            handled = true;
            if (++events >= 256 || (events >= 32 && app->dragged_control && app->dirty)) {
                break;
            }
        }
    }
#endif
#if defined(SUNFLECK_X11)
    if (app->display && !app->closing) {
        auto* d = app->display;
#ifdef SUNFLECK_ATSPI
        x11_accessibility::poll();
        if (app->accessibility_window) { timeout_ms = std::min(timeout_ms, 50u); }
#endif
        const bool caret = app->mapped && app->focused && app->focus && is_editor(app->focus->kind) &&
            !app->focus->select_all && !app->focus->text_stops.empty();
        const bool spinner = app->mapped && std::any_of(app->nodes.begin(), app->nodes.end(), [&](const auto& node) {
            return app->owns_input(node.get()) && node->kind == UI_SPINNER && node->visible.right > node->visible.left &&
                node->visible.bottom > node->visible.top;
        });
        if (caret || spinner || app->drop_target.pending) {
            timeout_ms = std::min(timeout_ms, 100u);
        }
        if ((!app->dirty || !app->mapped) && timeout_ms && !XPending(d)) {
            pollfd connection{ConnectionNumber(d), POLLIN, 0};
            const int result = poll(&connection, 1, static_cast<int>(std::min(timeout_ms, 2147483647u)));
            if ((result < 0 && errno != EINTR) || (connection.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                return UI_ERROR_PLATFORM;
            }
        }
        unsigned events = 0;
        while (!app->closing && XPending(d)) {
            XEvent event{};
            XNextEvent(d, &event);
            handled = true;
            if (app->active_session->modal_child &&
                (event.type == KeyPress || event.type == KeyRelease || event.type == ButtonPress ||
                 event.type == ButtonRelease || event.type == MotionNotify || event.type == FocusIn)) continue;
            if (x11_drop::event(app->drop_target, d, app->window, event,
                [](void* context, int x, int y, ui_drag_action action, uint32_t kinds, const ui_drop_data* data) {
                    ui_drop_kind chosen{};
                    const auto effect = deliver_drag(*static_cast<ui_app*>(context),action,x,y,kinds,UI_DROP_EFFECT_COPY,data,&chosen);
                    return effect == UI_DROP_EFFECT_COPY ? chosen : ui_drop_kind{};
                }, app)) {
                if (!app->drop_target.source && app->drop_active) leave_drop(*app,*app);
                if (++events >= 256) { break; }
                continue;
            }
            if (XFilterEvent(&event, None)) {
                continue;
            }
            switch (event.type) {
            case MapNotify:
                app->mapped = true;
                app->dirty = true;
                if (std::exchange(app->pending_native_focus, false) && app->focus) {
                    XSetInputFocus(d, app->window, RevertToParent, CurrentTime);
                    XFlush(d);
                }
                break;
            case UnmapNotify:
                x11_drop::cancel(app->drop_target, d, app->window);
                app->cancel_drag();
                app->pressed_control = nullptr;
                app->chrome_pressed = UI_DOCK_PART_COUNT;
                if (app->chrome_manual) { XUngrabPointer(d, CurrentTime); app->chrome_manual = false; }
                app->native_dock_move = false;
                app->mapped = false;
                break;
            case Expose:
                app->dirty = true;
                break;
            case ConfigureNotify:
                if (app->dock_window && app->workspace && !app->workspace->drag.prepared && app->native_position_known && !app->native_move_cancelled &&
                    app->width == event.xconfigure.width && app->height == event.xconfigure.height) {
                    Window root = 0, child = 0; int sx = 0, sy = 0, x = 0, y = 0, wx = 0, wy = 0; unsigned mask = 0;
                    XTranslateCoordinates(d, app->window, DefaultRootWindow(d), 0, 0, &wx, &wy, &child);
                    if ((wx != app->native_x || wy != app->native_y) && XQueryPointer(d, app->window, &root, &child, &sx, &sy, &x, &y, &mask) &&
                        (mask & Button1Mask) && y < 0 && docking::begin_window_drag(*app->workspace, app->dock_window, x, y)) {
                        app->native_dock_move = true;
                        app->native_origin_x = app->native_x; app->native_origin_y = app->native_y;
                        app->chrome_origin_width = app->width; app->chrome_origin_height = app->height;
                        app->workspace->drag.active = true;
                    }
                }
                app->width = event.xconfigure.width;
                app->height = event.xconfigure.height;
                app->xim_spot = {-1, -1};
                app->dirty = true;
                break;
            case PropertyNotify:
                if (app->workspace && event.xproperty.atom == XInternAtom(d, "_NET_WM_STATE", False)) {
                    Atom actual = 0; int format = 0; unsigned long count = 0, remaining = 0; unsigned char* data = nullptr;
                    if (XGetWindowProperty(d, app->window, event.xproperty.atom, 0, 1024, False, XA_ATOM, &actual, &format, &count, &remaining, &data) == Success && format == 32) {
                        const auto horizontal = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_HORZ", False), vertical = XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_VERT", False);
                        bool h = false, v = false;
                        for (unsigned long i = 0; i < count; ++i) { const auto atom = reinterpret_cast<Atom*>(data)[i]; h |= atom == horizontal; v |= atom == vertical; }
                        app->maximized = h && v; app->dirty = true;
                    }
                    if (data) { XFree(data); }
                }
                break;
            case FocusIn:
                if (event.xfocus.mode == NotifyGrab || event.xfocus.mode == NotifyUngrab ||
                    event.xfocus.detail == NotifyInferior) {
                    break;
                }
                app->set_window_focus(true);
                app->reset_caret();
                app->sync_xim_focus();
                break;
            case FocusOut:
                if (event.xfocus.mode == NotifyGrab || event.xfocus.mode == NotifyUngrab ||
                    event.xfocus.detail == NotifyInferior) {
                    break;
                }
                app->dismiss_commands(-1,-1);
                app->set_window_focus(false);
                app->editor_return = app->editor_escape = false;
                app->dirty = true;
                app->sync_xim_focus();
                break;
            case KeyPress:
                app->edit_x11(event.xkey);
                break;
            case SelectionRequest:
                app->selection_request(event.xselectionrequest);
                break;
            case SelectionNotify:
                app->selection_notify(event.xselection);
                break;
            case ButtonPress:
                if (event.xbutton.button == Button1) {
                    if (app->captured_control) { app->begin_drag(event.xbutton.x, event.xbutton.y); break; }
                    if (app->begin_frame_drag(event.xbutton.x, event.xbutton.y, event.xbutton.time)) { break; }
                    const auto part = app->caption_part(event.xbutton.x, event.xbutton.y);
                    if (part >= UI_DOCK_PART_WINDOW_MINIMIZE && part <= UI_DOCK_PART_WINDOW_CLOSE) {
                        if (XGrabPointer(d, app->window, False, PointerMotionMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess) { app->chrome_pressed = part; }
                        app->caption_hover(event.xbutton.x, event.xbutton.y); app->dirty = true; break;
                    }
                    app->hover(event.xbutton.x, event.xbutton.y);
                    app->pressed_control = app->hovered_control;
                    app->dirty = app->dirty || app->pressed_control;
                    app->begin_drag(event.xbutton.x, event.xbutton.y, (event.xbutton.state & ShiftMask) != 0);
                }
                break;
            case MotionNotify:
                if (app->captured_control) {
                    app->pointer_handled(UI_POINTER_MOVE, event.xmotion.x, event.xmotion.y);
                    break;
                }
                if (app->chrome_manual) { app->move_frame(event.xmotion.x, event.xmotion.y); break; }
                app->caption_hover(event.xmotion.x, event.xmotion.y);
                if (app->chrome_hover != UI_DOCK_PART_COUNT || app->chrome_pressed != UI_DOCK_PART_COUNT) { break; }
                if (app->pointer_handled(UI_POINTER_MOVE,event.xmotion.x,event.xmotion.y)) break;
                if (auto* node = app->dragged_control) {
                    app->update_drag_value(*node, event.xmotion.x, event.xmotion.y);
                } else {
                    app->hover(event.xmotion.x, event.xmotion.y);
                }
                break;
            case LeaveNotify:
                app->caption_hover(-1, -1);
                app->hover(-1, -1);
                break;
            case ButtonRelease: {
                const auto& button = event.xbutton;
                if (button.button == Button4 || button.button == Button5) {
                    app->scroll_gallery(button.button == Button5 ? 1 : -1, button.x, button.y);
                } else if (button.button == Button3) {
                    app->context_menu(button.x, button.y);
                } else if (button.button == Button1) {
                    if (app->chrome_pressed != UI_DOCK_PART_COUNT) {
                        const auto part = std::exchange(app->chrome_pressed, UI_DOCK_PART_COUNT);
                        XUngrabPointer(d, CurrentTime);
                        if (app->caption_part(button.x, button.y) == part) { app->caption_action(part); }
                        app->dirty = true; break;
                    }
                    if (app->chrome_manual || app->native_dock_move) {
                        app->chrome_manual = false; app->native_dock_move = false; app->chrome_resize = -1;
                        XUngrabPointer(d, CurrentTime);
                        if (app->workspace && app->workspace->drag.prepared) { (void)docking::pointer(*app->workspace, app->dock_window, UI_POINTER_UP, button.x, button.y); }
                        XFlush(d); break;
                    }
                    app->dirty = (std::exchange(app->pressed_control, nullptr) != nullptr) || app->dirty;
                    if (app->end_pointer_event(button.x,button.y)) break;
                    if (app->dragged_control) {
                        app->finish_drag(button.x, button.y);
                    } else {
                        app->click(button.x, button.y);
                        app->sync_xim_focus();
                    }
                }
                break;
            }
            case KeyRelease: {
                if (event.xkey.keycode < 256 && app->consumed_keys.test(event.xkey.keycode)) {
                    app->consumed_keys.reset(event.xkey.keycode);
                    break;
                }
                const auto key = XLookupKeysym(&event.xkey, 0);
                const bool enter = key == XK_Return || key == XK_KP_Enter;
                if ((enter && std::exchange(app->editor_return,false)) ||
                    (key == XK_Escape && std::exchange(app->editor_escape,false))) break;
                if (app->focused && key == XK_Escape) {
                    app->cancel_frame_drag();
                    if (app->workspace) { docking::cancel(*app->workspace); }
                    app->dismiss_overlay();
                } else if (app->focused && (key == XK_space || enter)) {
                    app->key(false, false, 0);
                } else if (app->focused && key == XK_Tab) {
                    app->key(true, (event.xkey.state & ShiftMask) != 0, 0);
                } else if (app->focused && (key == XK_Home || key == XK_End)) {
                    app->command_edge(key == XK_End);
                } else if (app->focused && (key == XK_Left || key == XK_Right || key == XK_Up || key == XK_Down)) {
                    app->key(false, false, key == XK_Left || key == XK_Up ? -5 : 5, true, key == XK_Up || key == XK_Down);
                }
                break;
            }
            case ClientMessage:
                if (event.xclient.message_type == app->wm_protocols && event.xclient.format == 32 &&
                    static_cast<Atom>(event.xclient.data.l[0]) == app->wm_delete) {
                    app->request_close(UI_CLOSE_SYSTEM);
                }
                break;
            case DestroyNotify:
                app->window = 0;
                app->closing = true;
                break;
            }
            if (++events >= 32 && app->dragged_control && app->dirty) {
                break;
            }
        }
        if (app->window) {
            x11_drop::expire(app->drop_target, d, app->window);
            if (!app->drop_target.source && app->drop_active) leave_drop(*app,*app);
        }
        if (!app->closing && app->window && app->dock_window) {
            Window root = 0, child = 0; int sx = 0, sy = 0, x = 0, y = 0; unsigned mask = 0;
            if (app->native_move_cancelled && XQueryPointer(d, app->window, &root, &child, &sx, &sy, &x, &y, &mask) && !(mask & Button1Mask)) { app->native_move_cancelled = false; }
            if (app->native_dock_move && app->workspace) {
                char keys[32]{}; XQueryKeymap(d, keys);
                const auto escape = XKeysymToKeycode(d, XK_Escape);
                if (escape && (keys[escape / 8] & (1 << (escape % 8)))) {
                    app->cancel_frame_drag();
                } else if (!app->workspace->drag.prepared) { app->native_dock_move = false; }
                else if (XQueryPointer(d, app->window, &root, &child, &sx, &sy, &x, &y, &mask)) {
                    int wx = 0, wy = 0; XTranslateCoordinates(d, app->window, DefaultRootWindow(d), 0, 0, &wx, &wy, &child);
                    if (wx != app->native_origin_x || wy != app->native_origin_y) { app->workspace->drag.active = true; }
                    (void)docking::pointer(*app->workspace, app->dock_window, UI_POINTER_MOVE, x, y);
                    if (!(mask & Button1Mask)) {
                        app->native_dock_move = false;
                        if (app->chrome_manual) { XUngrabPointer(d, CurrentTime); app->chrome_manual = false; }
                        (void)docking::pointer(*app->workspace, app->dock_window, UI_POINTER_UP, x, y);
                    }
                } else { app->native_dock_move = false; docking::cancel(*app->workspace); }
            }
            XTranslateCoordinates(d, app->window, DefaultRootWindow(d), 0, 0, &app->native_x, &app->native_y, &child);
            app->native_position_known = true;
        }
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - app->animation_tick).count();
        const auto tick = elapsed / 100;
        if (tick != app->last_animation_tick && (caret || spinner)) {
            app->last_animation_tick = tick;
            const bool visible = !caret || (tick / 5) % 2 == 0;
            app->dirty = app->dirty || app->caret_visible != visible || spinner;
            app->caret_visible = visible;
            if (spinner) {
                for (const auto& node : app->nodes) {
                    if (!app->owns_input(node.get())) { continue; }
                    if (node->kind == UI_SPINNER) {
                        node->value = tick % 8;
                    }
                }
            }
        }
    }
#endif
    if (app->render_failed) {
        app->render_failed = false;
        app->closing = true;
        app->close_window();
        return UI_ERROR_PLATFORM;
    }
    if (app->closing) {
        app->close_window();
        return UI_EXITED;
    }
#if defined(SUNFLECK_X11)
    if (!app->headless && !app->mapped) {
        return handled ? UI_OK : UI_TIMEOUT;
    }
#endif
#ifdef _WIN32
    if (app->window && IsIconic(app->window)) return handled ? UI_OK : UI_TIMEOUT;
    if (app->window) {
        const auto now = app->frame_time();
        const auto blink = GetCaretBlinkTime();
        const bool blinking = app->focused && app->focus && is_editor(app->focus->kind) && !app->focus->select_all &&
            blink && blink != INFINITE && std::find(app->interactive.begin(),app->interactive.end(),app->focus) != app->interactive.end();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now-app->hosted_caret_tick).count();
        const bool visible = !blinking || (std::max(0LL,static_cast<long long>(elapsed))/blink)%2 == 0;
        if (app->caret_visible != visible) { app->caret_visible = visible; app->dirty = true; }
    }
#endif
    if (app->animated_spinner) {
        const auto tick = std::chrono::duration_cast<std::chrono::milliseconds>(app->frame_time().time_since_epoch()).count()/100;
        const auto phase = app->reduced_motion ? 0u : static_cast<unsigned>(tick%8);
        for (const auto& node : app->nodes) {
            if (node->kind == UI_SPINNER && node->value != phase && app->owns_input(node.get()) &&
                node->visible.right > node->visible.left && node->visible.bottom > node->visible.top) {
                node->value = phase;
                app->dirty = true;
            }
        }
    }
#ifdef SUNFLECK_MACOS
    if (app->window && !app->window->visible()) {
        return handled ? UI_OK : UI_TIMEOUT;
    }
    if (app->window && app->focused && app->focus && is_editor(app->focus->kind)) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(app->frame_time() - app->hosted_caret_tick);
        const bool visible = (elapsed.count() / 500) % 2 == 0;
        if (visible != app->caret_visible) {
            app->caret_visible = visible;
            app->dirty = true;
        }
    }
#endif
    if (app->headless && app->hosted_input && app->focused && app->focus && is_editor(app->focus->kind)) {
        const auto& view = app->focus->hosted_editor;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - app->hosted_caret_tick).count();
        const bool visible = view.composing || (elapsed / 500) % 2 == 0;
        if (view.first == view.last && visible != app->caret_visible) { app->caret_visible = visible; app->dirty = true; }
    }
    const bool redraw = app->dirty && app->width > 0 && app->height > 0;
    if (redraw) {
        try {
            if (!app->render()) {
                app->closing = true;
                app->close_window();
                return UI_ERROR_PLATFORM;
            }
#ifdef SUNFLECK_ATSPI
            update_x11_accessibility(*app);
#endif
        } catch (const std::bad_alloc&) {
            return UI_ERROR_OUT_OF_MEMORY;
        } catch (...) {
            return UI_ERROR_PLATFORM;
        }
    }
#ifdef _WIN32
    // The frame may also have been rendered inside WM_PAINT. Register
    // outside the paint/input callbacks, before returning from this poll.
    if (app->window && !app->closing && app->drop_requested && !app->drop_attempted)
        ensure_drop_registration(*app);
#endif
    if (auto status = finish_scroll_layout(*app); status != UI_OK) return status;
    if (redraw) return UI_OK;
    if (app->headless && timeout_ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
    }
    return handled ? UI_OK : UI_TIMEOUT;
}

namespace {
ui_window_context* find_window(ui_app& app, unsigned id)
{
    if (app.dock_window == id) { return &app; }
    if (!id) { return app.main_state.get(); }
    const auto found = app.dock_windows.find(id);
    return found == app.dock_windows.end() ? nullptr : found->second.get();
}
ui_result sync_dock_windows(ui_app& app)
{
    if (!app.workspace) { return UI_OK; }
    auto& dock = *app.workspace;
    struct PendingFocus { ui_node* node; unsigned window; bool keyboard; bool native; };
    std::vector<PendingFocus> pending_focus;
    std::map<ui_node*, unsigned> content_windows;
    for (const auto& item : dock.items) {
        const auto& placement = dock.layout.placements.at(item->id);
        unsigned target = UINT32_MAX - 1;
        const auto group = dock.layout.regions.find(placement.group);
        if ((placement.state == UI_DOCK_DOCKED || placement.state == UI_DOCK_FLOATING) && group != dock.layout.regions.end() && group->second.active == item->id) {
            target = docking::window_of(dock.layout, placement.group);
        } else if (dock.layout.expanded == item->id) { target = 0; }
        content_windows[item->content] = target;
    }
    const auto destination = [&](ui_node* node) -> unsigned {
        for (auto* parent = node; parent; parent = parent->parent) {
            const auto found = content_windows.find(parent);
            if (found != content_windows.end()) { return found->second; }
        }
        return UINT32_MAX;
    };
    const auto inspect = [&](ui_window_context& context) {
        if (context.drop_hover.target) {
            const auto owner = destination(drag_node(app,context.drop_hover.target));
            if (owner != UINT32_MAX && owner != context.dock_window) leave_drop(app,context,false);
        }
        const auto captured = destination(context.captured_control);
        if (captured != UINT32_MAX && captured != context.dock_window)
            cancel_window_capture(app, context);
        const auto target = destination(context.focus);
        if (target != UINT32_MAX && target != context.dock_window) {
            if (target != UINT32_MAX - 1) { pending_focus.push_back({context.focus, target, context.keyboard_focus, context.focused}); }
            context.focus = nullptr; context.keyboard_focus = false; context.dirty = true;
        }
        if (destination(context.hovered_control) != UINT32_MAX && destination(context.hovered_control) != context.dock_window) { context.hovered_control = nullptr; }
        if (destination(context.pressed_control) != UINT32_MAX && destination(context.pressed_control) != context.dock_window) { context.pressed_control = nullptr; }
        std::erase_if(context.interactive, [&](auto* node) { const auto target_window = destination(node); return target_window != UINT32_MAX && target_window != context.dock_window; });
        std::erase_if(context.scrollable, [&](auto* node) { const auto target_window = destination(node); return target_window != UINT32_MAX && target_window != context.dock_window; });
    };
    inspect(app);
    for (auto& [id, context] : app.dock_windows) { (void)id; inspect(*context); }
    if (!dock.initial) {
        const auto status = ui_dock_capture_default(&dock);
        if (status != UI_OK) { return status; }
    }
    for (auto it = app.dock_windows.begin(); it != app.dock_windows.end();) {
        if (std::none_of(dock.layout.floating.begin(), dock.layout.floating.end(), [&](const auto& w) { return w.id == it->first; })) {
            if (dock.drag.window == it->first || dock.drag.target_window == it->first) { docking::cancel(dock); }
            { WindowScope scope(app, it->second.get()); app.close_window(); }
            dock.views.erase(it->first); it = app.dock_windows.erase(it);
        } else { ++it; }
    }
    for (auto& floating : dock.layout.floating) {
        if (app.dock_windows.contains(floating.id)) { continue; }
        auto context = std::make_unique<ui_window_context>(); context->application = &app; context->dock_window = floating.id;
        context->session = app.active_session;
        if (app.next_window_id == UINT32_MAX) { return UI_ERROR_OUT_OF_MEMORY; }
        context->debug_window_id = app.next_window_id++;
        context->dock_root = std::make_unique<ui_node>(); context->dock_root->owner = &app;
        context->dock_root->window_owner = app.active_session;
        context->dock_root->kind = UI_DOCK_HOST; context->dock_root->workspace = &dock; context->dock_root->dock_window = floating.id;
        context->root = context->dock_root.get(); context->configured_window = true;
        context->width = floating.bounds.width; context->height = floating.bounds.height;
        context->window_title = L"Sunfleck Dock"; context->window_title_utf8 = "Sunfleck Dock";
        auto* window = context.get(); app.dock_windows.emplace(floating.id, std::move(context));
        ui_result result;
        {
            WindowScope scope(app, window);
            result = ui_app_open_window(&app);
            if (result == UI_OK && !app.headless) {
#ifdef _WIN32
                const auto scale = [&](int value) { return MulDiv(value, app.dpi, 96); };
                POINT point{scale(floating.bounds.x), scale(floating.bounds.y)};
                const auto monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
                MONITORINFO info{sizeof(info)};
                if (GetMonitorInfoW(monitor, &info)) {
                    point.x = std::clamp(point.x, info.rcWork.left, std::max(info.rcWork.left, info.rcWork.right - scale(floating.bounds.width)));
                    point.y = std::clamp(point.y, info.rcWork.top, std::max(info.rcWork.top, info.rcWork.bottom - scale(floating.bounds.height)));
                }
                // Keep ordinary top-level stacking: ownership would pin this
                // window above the main window even when the main window is active.
                SetWindowPos(app.window, nullptr, point.x, point.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
#elif defined(SUNFLECK_X11)
                const auto scale = [&](int value) { return value * static_cast<int>(app.dpi) / 96; };
                const int screen = DefaultScreen(app.display);
                const int x = std::clamp(scale(floating.bounds.x), 0, std::max(0, DisplayWidth(app.display, screen) - scale(floating.bounds.width)));
                const int y = std::clamp(scale(floating.bounds.y), 0, std::max(0, DisplayHeight(app.display, screen) - scale(floating.bounds.height)));
                // Group related windows without dialog/transient stacking rules.
                XWMHints hints{}; hints.flags = WindowGroupHint; hints.window_group = main_window(app).window;
                XSetWMHints(app.display, app.window, &hints);
                XMoveWindow(app.display, app.window, x, y); XFlush(app.display);
#elif defined(SUNFLECK_MACOS)
                app.window->move(floating.bounds.x, floating.bounds.y);
#endif
            }
        }
        if (result != UI_OK) {
            { WindowScope scope(app, window); app.close_window(); }
            app.dock_windows.erase(floating.id); return result;
        }
    }
    for (const auto& focus : pending_focus) {
        auto* target = find_window(app, focus.window);
        if (!target) { continue; }
        target->focus = focus.node; target->keyboard_focus = focus.keyboard; target->dirty = true;
        if (!focus.native || app.headless) { continue; }
#ifdef _WIN32
        SetFocus(target->window);
#elif defined(SUNFLECK_X11)
        XWindowAttributes attributes{};
        if (XGetWindowAttributes(target->display, target->window, &attributes) && attributes.map_state == IsViewable) {
            XSetInputFocus(target->display, target->window, RevertToParent, CurrentTime);
            XFlush(target->display);
        } else {
            target->pending_native_focus = true;
        }
#elif defined(SUNFLECK_MACOS)
        if (target->window) { target->window->show(); }
#endif
    }
    return UI_OK;
}
}

#ifdef _WIN32
static void sync_drag_overlay(ui_app& app)
{
    const auto clear = [&] {
        if (app.dock_overlay) { DestroyWindow(app.dock_overlay); app.dock_overlay = nullptr; }
        if (app.workspace && app.workspace->external_overlay) { app.workspace->external_overlay = false; dock_app_dirty(&app); }
    };
    if (app.headless || !app.workspace || !app.workspace->drag.active || app.workspace->drag.target_window == UINT32_MAX) { clear(); return; }
    auto* target = find_window(app, app.workspace->drag.target_window);
    if (!target || !target->window || target->closing || target->width <= 0 || target->height <= 0) { clear(); return; }
    if (!app.dock_overlay) {
        WNDCLASSW type{}; type.lpfnWndProc = DefWindowProcW; type.hInstance = GetModuleHandleW(nullptr); type.lpszClassName = L"SunfleckDockOverlay";
        RegisterClassW(&type);
        app.dock_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            type.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, main_window(app).window, nullptr, type.hInstance, nullptr);
        if (!app.dock_overlay) { return; }
        app.workspace->external_overlay = true; dock_app_dirty(&app);
    }
    std::vector<FillRectCommand> commands;
    docking::paint_drag_overlay(*app.workspace, app.workspace->drag.target_window, commands);
    std::vector<uint8_t> pixels;
    rasterize(pixels, target->width, target->height, commands, PixelOrder::Bgra);
    BITMAPINFO bitmap{}; bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bitmap.bmiHeader.biWidth = target->width;
    bitmap.bmiHeader.biHeight = -target->height; bitmap.bmiHeader.biPlanes = 1; bitmap.bmiHeader.biBitCount = 32; bitmap.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(nullptr), memory = CreateCompatibleDC(dc); void* bits = nullptr;
    HBITMAP surface = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (memory && surface && bits) {
        const auto previous = SelectObject(memory, surface);
        std::memcpy(bits, pixels.data(), pixels.size());
        POINT position{0, 0}; ClientToScreen(target->window, &position);
        POINT source{0, 0}; SIZE size{target->width, target->height}; BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(app.dock_overlay, dc, &position, &size, memory, &source, 0, &blend, ULW_ALPHA);
        SetWindowPos(app.dock_overlay, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SelectObject(memory, previous);
    }
    if (surface) { DeleteObject(surface); } if (memory) { DeleteDC(memory); } if (dc) { ReleaseDC(nullptr, dc); }
}
#elif defined(SUNFLECK_X11)
static void clear_drag_overlay(ui_app& app)
{
    if (app.dock_overlay_display) {
        if (app.dock_overlay) { XDestroyWindow(app.dock_overlay_display, app.dock_overlay); }
        XCloseDisplay(app.dock_overlay_display);
        app.dock_overlay_display = nullptr; app.dock_overlay = 0;
    }
    app.dock_overlay_commands.clear(); app.dock_overlay_width = 0; app.dock_overlay_height = 0;
    if (app.workspace && app.workspace->external_overlay) { app.workspace->external_overlay = false; dock_app_dirty(&app); }
}
static void sync_drag_overlay(ui_app& app)
{
    if (app.headless || !app.workspace || !app.workspace->drag.active || app.workspace->drag.target_window == UINT32_MAX) { clear_drag_overlay(app); return; }
    auto* target = find_window(app, app.workspace->drag.target_window);
    if (!target || !target->window || target->closing || target->width <= 0 || target->height <= 0) { clear_drag_overlay(app); return; }
    if (!app.dock_overlay_display) {
        app.dock_overlay_display = XOpenDisplay(nullptr);
        if (!app.dock_overlay_display) { return; }
        int event = 0, error = 0, major = 0, minor = 0;
        if (!XShapeQueryExtension(app.dock_overlay_display, &event, &error) ||
            !XShapeQueryVersion(app.dock_overlay_display, &major, &minor) || (major == 1 && minor < 1)) { clear_drag_overlay(app); return; }
    }
    auto* d = app.dock_overlay_display;
    const auto root = DefaultRootWindow(d);
    if (!app.dock_overlay) {
        XSetWindowAttributes attributes{}; attributes.override_redirect = True; attributes.background_pixel = 0;
        app.dock_overlay = XCreateWindow(d, root, 0, 0, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent,
            CWOverrideRedirect | CWBackPixel, &attributes);
        XStoreName(d, app.dock_overlay, "Sunfleck Dock Preview");
        XShapeCombineRectangles(d, app.dock_overlay, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
        app.workspace->external_overlay = true; dock_app_dirty(&app);
    }
    std::vector<FillRectCommand> commands;
    docking::paint_drag_overlay(*app.workspace, app.workspace->drag.target_window, commands);
    Window child = 0; int x = 0, y = 0;
    XTranslateCoordinates(target->display, target->window, DefaultRootWindow(target->display), 0, 0, &x, &y, &child);
    XMoveResizeWindow(d, app.dock_overlay, x, y, target->width, target->height);
    XRaiseWindow(d, app.dock_overlay);
    if (app.dock_overlay_width == target->width && app.dock_overlay_height == target->height &&
        std::equal(commands.begin(), commands.end(), app.dock_overlay_commands.begin(), app.dock_overlay_commands.end(), [](const auto& a, const auto& b) {
            return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom && a.color == b.color;
        })) { XFlush(d); return; }
    std::vector<uint8_t> pixels;
    rasterize(pixels, target->width, target->height, commands, PixelOrder::Rgba);
    auto* image = XCreateImage(d, DefaultVisual(d, DefaultScreen(d)), DefaultDepth(d, DefaultScreen(d)), ZPixmap,
        0, nullptr, target->width, target->height, 32, 0);
    if (!image) { return; }
    image->data = static_cast<char*>(std::calloc(image->bytes_per_line, target->height));
    if (!image->data) { XDestroyImage(image); return; }
    const size_t stride = (static_cast<size_t>(target->width) + 7) / 8;
    std::vector<char> mask(stride * target->height);
    // A shaped, stippled preview also works without a compositing window manager.
    constexpr unsigned threshold[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const auto* visual = DefaultVisual(d, DefaultScreen(d));
    for (int y = 0; y < target->height; ++y) {
        for (int x = 0; x < target->width; ++x) {
            const auto* pixel = pixels.data() + (static_cast<size_t>(y) * target->width + x) * 4;
            const unsigned alpha = pixel[3];
            if (alpha <= threshold[y % 4][x % 4] * 16 + 7) { continue; }
            mask[static_cast<size_t>(y) * stride + x / 8] |= static_cast<char>(1u << (x % 8));
            const auto channel = [&](int index, unsigned long bits) { return ui_app::x11_channel(std::min(255u, pixel[index] * 255u / alpha), bits); };
            XPutPixel(image, x, y, channel(0, visual->red_mask) | channel(1, visual->green_mask) | channel(2, visual->blue_mask));
        }
    }
    const auto bitmap = XCreateBitmapFromData(d, root, mask.data(), target->width, target->height);
    XShapeCombineMask(d, app.dock_overlay, ShapeBounding, 0, 0, bitmap, ShapeSet); XFreePixmap(d, bitmap);
    auto gc = XCreateGC(d, app.dock_overlay, 0, nullptr);
    XMapRaised(d, app.dock_overlay);
    XPutImage(d, app.dock_overlay, gc, image, 0, 0, 0, 0, target->width, target->height);
    XFreeGC(d, gc); XDestroyImage(image); XFlush(d);
    app.dock_overlay_commands = std::move(commands); app.dock_overlay_width = target->width; app.dock_overlay_height = target->height;
}
#endif

static ui_result poll_session(ui_app* app, uint32_t timeout_ms)
{
    try {
        poll_fleck_refresh(app);
        const auto sync = sync_dock_windows(*app);
        if (sync != UI_OK) { return sync; }
        if (app->dirty) { for (auto& [id, window] : app->dock_windows) { (void)id; window->dirty = true; } }
        // Bound the latency of queued cross-thread model notifications without
        // making worker threads touch Win32/X11 window state.
        auto result = poll_window(app, std::min(timeout_ms, 16u));
        if (result != UI_OK && result != UI_TIMEOUT) {
            for (auto& [id, window] : app->dock_windows) { (void)id; WindowScope scope(*app, window.get()); app->close_window(); }
#ifdef _WIN32
            if (app->dock_overlay) { DestroyWindow(app->dock_overlay); app->dock_overlay = nullptr; }
#elif defined(SUNFLECK_X11)
            clear_drag_overlay(*app);
#endif
            return result;
        }
        for (auto& [id, window] : app->dock_windows) {
            WindowScope scope(*app, window.get());
            const auto status = poll_window(app, 0);
            if (status != UI_OK && status != UI_TIMEOUT && status != UI_EXITED) { return status; }
            if (status == UI_OK) { result = UI_OK; }
            if (status == UI_EXITED && app->workspace) { (void)docking::close_window(*app->workspace, id); }
            if (!app->headless && app->workspace) {
                auto found = std::find_if(app->workspace->layout.floating.begin(), app->workspace->layout.floating.end(), [&](const auto& w) { return w.id == id; });
                if (found != app->workspace->layout.floating.end()) {
                    auto& bounds = found->bounds;
                    bounds.width = std::max(64, app->width * 96 / static_cast<int>(app->dpi)); bounds.height = std::max(64, app->height * 96 / static_cast<int>(app->dpi));
#ifdef _WIN32
                    RECT rect{}; if (app->window && GetWindowRect(app->window, &rect)) { bounds.x = MulDiv(rect.left, 96, app->dpi); bounds.y = MulDiv(rect.top, 96, app->dpi); }
#elif defined(SUNFLECK_X11)
                    int x = 0, y = 0; Window child = 0;
                    if (app->display && app->window && XTranslateCoordinates(app->display, app->window, DefaultRootWindow(app->display), 0, 0, &x, &y, &child)) {
                        bounds.x = x * 96 / static_cast<int>(app->dpi); bounds.y = y * 96 / static_cast<int>(app->dpi);
                    }
#elif defined(SUNFLECK_MACOS)
                    if (app->window) {
                        const auto native = app->window->bounds();
                        bounds.x = native.x;
                        bounds.y = native.y;
                    }
#endif
                }
            }
        }
#if defined(_WIN32) || defined(SUNFLECK_X11)
        sync_drag_overlay(*app);
#endif
        return result;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; } catch (...) { return UI_ERROR_PLATFORM; }
}

static ui_result sample_animation(ui_app::Playback& playback, double ms) {
    auto sample = playback.timeline.sample(ms);
    auto* app = playback.node->owner;
    if (app->reduced_motion) {
        sample.value = playback.timeline.auto_reverse ? playback.timeline.frames.front().value : playback.timeline.frames.back().value;
        sample.completed = true;
    }
    const bool notify = sample.completed && !playback.ended && app->animation_completed;
    if (notify) {
        try { app->completions.reserve(app->completions.size()+1); }
        catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    }
    const auto result = sample.completed && !playback.hold
        ? ui_node_clear_property_layer(playback.node, playback.property, UI_PRECEDENCE_ANIMATION)
        : ui_node_set_property_layer(playback.node, playback.property, UI_PRECEDENCE_ANIMATION, &sample.value.value);
    if (result == UI_OK) {
        playback.ended = sample.completed;
        if (notify) app->completions.push_back({playback.node,playback.lifetime,playback.property});
    }
    return result;
}

ui_result ui_node_start_animation(ui_node* node, ui_property property, const ui_timeline* options) {
    if (!node || !options || !options->frames || options->frame_count < 2 || !options->duration_ms ||
        options->auto_reverse > 1 || options->hold_end > 1) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    ui_property_descriptor descriptor{sizeof(descriptor),1};
    if (ui_property_describe(node->kind,property,&descriptor) != UI_OK ||
        !(descriptor.flags & UI_PROPERTY_ANIMATABLE)) return UI_ERROR_INVALID_ARGUMENT;
    try {
        animation::Timeline timeline;
        timeline.duration_ms = options->duration_ms;
        timeline.delay_ms = options->delay_ms;
        timeline.repeat = options->repeat_count;
        timeline.auto_reverse = options->auto_reverse != 0;
        timeline.frames.reserve(options->frame_count);
        double previous = -1;
        for (uint32_t i = 0; i < options->frame_count; ++i) {
            const auto& frame = options->frames[i];
            if (!std::isfinite(frame.position) || frame.position <= previous || frame.position > 1 ||
                (i == 0 && frame.position != 0) || (i+1 == options->frame_count && frame.position != 1) ||
                frame.easing < UI_EASE_LINEAR || frame.easing > UI_EASE_IN_OUT) return UI_ERROR_INVALID_ARGUMENT;
            previous = frame.position;
            auto value = visual_layout::normalize(property,frame.value);
            if (value.kind == UI_VALUE_LENGTH && value.integer != UI_LENGTH_PIXELS) return UI_ERROR_INVALID_ARGUMENT;
            if (auto status = properties::validate(*node,property,value); status != UI_OK) return status;
            BindingValue owned;
            if (auto status = binding_copy_value(value,owned,descriptor.kind); status != UI_OK) return status;
            timeline.frames.push_back({frame.position,std::move(owned),static_cast<animation::Easing>(frame.easing)});
        }
        if (!node->animation_lifetime) node->animation_lifetime = std::make_shared<char>();
        auto& active = node->owner->animations;
        active.reserve(active.size()+1);
        ui_app::Playback playback{node,node->animation_lifetime,property,std::move(timeline),node->owner->frame_time()};
        playback.hold = options->hold_end != 0;
        if (auto status = sample_animation(playback,0); status != UI_OK) return status;
        std::erase_if(active,[&](const auto& p){ return p.lifetime.expired() || (p.node == node && p.property == property); });
        active.push_back(std::move(playback));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

static ui_result play_tracks(ui_node* node, const std::vector<animation::Track>& tracks, std::string_view group = {}) {
    try {
        std::vector<ui_app::Playback> prepared;
        std::vector<std::pair<ui_property,properties::Slot>> before;
        auto& active = node->owner->animations;
        active.reserve(active.size()+tracks.size());
        if (!node->animation_lifetime) node->animation_lifetime = std::make_shared<char>();
        const auto now = node->owner->frame_time();
        for (const auto& track : tracks) {
            for (const auto& frame : track.timeline.frames)
                if (auto status = properties::validate(*node,track.property,frame.value.value); status != UI_OK) return status;
            auto found = node->property_slots.find(track.property);
            before.emplace_back(track.property,found == node->property_slots.end() ? properties::Slot{} : found->second);
            prepared.push_back({node,node->animation_lifetime,track.property,track.timeline,now});
            prepared.back().hold = track.hold;
            prepared.back().state_group = group;
        }
        std::vector<ui_property> leaving;
        for (const auto& old : active) {
            if (!group.empty() && old.node == node && old.state_group == group && !old.lifetime.expired() &&
                std::none_of(tracks.begin(), tracks.end(), [&](const auto& track){ return track.property == old.property; })) {
                leaving.push_back(old.property);
                auto slot = node->property_slots.find(old.property);
                before.emplace_back(old.property,slot == node->property_slots.end() ? properties::Slot{} : slot->second);
            }
        }
        const auto completion_count = node->owner->completions.size();
        for (size_t i = 0; i < before.size(); ++i) {
            const auto status = i < prepared.size() ? sample_animation(prepared[i],0) :
                ui_node_clear_property_layer(node,before[i].first,UI_PRECEDENCE_ANIMATION);
            if (status != UI_OK) {
                node->owner->completions.resize(completion_count);
                while (i > 0) {
                    const auto& [property,slot] = before[--i];
                    if (slot.values.contains(UI_PRECEDENCE_ANIMATION))
                        ui_node_set_property_layer(node,property,UI_PRECEDENCE_ANIMATION,&slot.effective()->value);
                    else ui_node_clear_property_layer(node,property,UI_PRECEDENCE_ANIMATION);
                }
                return status;
            }
        }
        std::erase_if(active,[&](const auto& old){ return old.node == node && old.state_group == group &&
            std::find(leaving.begin(),leaving.end(),old.property) != leaving.end(); });
        for (auto& p : prepared) {
            std::erase_if(active,[&](const auto& old){ return old.lifetime.expired() || (old.node == node && old.property == p.property); });
            active.push_back(std::move(p));
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

static void update_host_state(ui_node& node, const char* group, const char* state,
                              std::string_view& current, const char* fallback) {
    const auto states = node.visual_groups.find(group);
    if (states == node.visual_groups.end()) return;
    if (!states->second.contains(state) && fallback) state = fallback;
    if (current == state) return;
    const auto next = states->second.find(state);
    // A partial template can omit the destination state. Leave the group's old tracks.
    const auto status = next == states->second.end() ? play_tracks(&node, {}, group) :
        play_tracks(&node, next->second, group);
    if (status == UI_OK) current = state;
}

ui_result ui_node_begin_storyboard(ui_node* node) {
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (node->storyboard.empty()) return UI_ERROR_INVALID_STATE;
    return play_tracks(node,node->storyboard);
}

ui_result ui_node_register_visual_state(ui_node* node, const char* group, const char* name, const char* storyboard_xml) {
    if (!node || !group || !name || !fleck::valid_binding_name(group) || !fleck::valid_binding_name(name))
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        std::vector<animation::Track> tracks;
        if (storyboard_xml && !fleck::read_storyboard(storyboard_xml,node->kind,tracks)) return UI_ERROR_INVALID_ARGUMENT;
        for (const auto& track : tracks)
            for (const auto& frame : track.timeline.frames)
                if (auto status = properties::validate(*node,track.property,frame.value.value); status != UI_OK) return status;
        node->visual_groups[group].insert_or_assign(name,std::move(tracks));
        const std::string_view group_name(group);
        if (group_name == "CommonStates") node->common_input_state = {};
        else if (group_name == "CheckStates") node->check_state = {};
        else if (group_name == "FocusStates") node->focus_state = {};
        else if (group_name == "SelectionStates") node->selection_state = {};
        else if (group_name == "ValidationStates") node->validation_state = {};
        else return UI_OK;
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_go_to_visual_state(ui_node* node, const char* group, const char* name) {
    if (!node || !group || !name) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    const auto states = node->visual_groups.find(group);
    if (states == node->visual_groups.end()) return UI_ERROR_INVALID_ARGUMENT;
    const auto found = states->second.find(name);
    if (found == states->second.end()) return UI_ERROR_INVALID_ARGUMENT;
    return play_tracks(node,found->second,group);
}

ui_result ui_node_control_animation(ui_node* node, ui_property property, ui_animation_action action, uint32_t ms) {
    if (!node || action < UI_ANIMATION_PAUSE || action > UI_ANIMATION_STOP) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    auto& active = node->owner->animations;
    auto it = std::find_if(active.begin(),active.end(),[&](const auto& p){
        return p.node == node && p.property == property && !p.lifetime.expired();
    });
    if (it == active.end()) return UI_ERROR_INVALID_STATE;
    if (action == UI_ANIMATION_STOP) {
        if (auto status = ui_node_clear_property_layer(node,property,UI_PRECEDENCE_ANIMATION); status != UI_OK) return status;
        active.erase(it);
        return UI_OK;
    }
    const auto now = node->owner->frame_time();
    const auto position = action == UI_ANIMATION_SEEK ? double(ms) : it->position(now);
    if (auto status = sample_animation(*it,position); status != UI_OK) return status;
    if (it->ended && !it->hold) active.erase(it);
    else {
        it->offset_ms = position;
        it->started = now;
        if (action != UI_ANIMATION_SEEK) it->paused = action == UI_ANIMATION_PAUSE;
    }
    return UI_OK;
}

ui_result ui_app_advance_animation_clock(ui_app* app,uint32_t elapsed_ms) {
    if (auto status = check(app); status != UI_OK) return status;
    if (!app->manual_frame_time) app->manual_frame_time = animation::Clock::now();
    *app->manual_frame_time += std::chrono::milliseconds(elapsed_ms);
    return UI_OK;
}

ui_result ui_app_set_animation_completed(ui_app* app,ui_animation_completed callback,void* context) {
    if (auto status = check(app); status != UI_OK) return status;
    app->completions.clear();
    app->animation_completed = callback;
    app->animation_context = context;
    return UI_OK;
}

namespace {
ui_result update_resource(ui_app* app, const char* key, const ui_binding_value* input, bool theme, ui_node* scope = nullptr)
{
    if (!app || !key || !fleck::valid_binding_name(key)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    try {
        const std::string name(key);
        if (scope && !scope->resources) {
            if (!input) return UI_OK;
            scope->resources = std::make_unique<ui_node::Resources>();
        }
        auto& dictionary = scope ? scope->resources->overrides : theme ? app->theme_values : app->application_resources;
        auto next = dictionary;
        if (input) {
            if (input->kind == UI_VALUE_COMMAND || input->kind == UI_VALUE_MODEL) return UI_ERROR_INVALID_ARGUMENT;
            BindingValue copy;
            if (auto status = binding_copy_value(*input,copy,input->kind); status != UI_OK) return status;
            next.insert_or_assign(name,std::move(copy));
        } else next.erase(name);
        std::vector<ResourceUpdate> changes;
        for (const auto& node : app->nodes) {
            if (auto status = prepare_resource_updates(*node,{&dictionary,&next},changes,&name); status != UI_OK) return status;
        }
        if (auto status = apply_resource_updates(changes); status != UI_OK) return status;
        dictionary.swap(next);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
}
ui_result ui_node_set_resource_reference(ui_node* node, ui_property property, ui_value_precedence layer, const char* key) {
    if (!node || !key || (layer != UI_PRECEDENCE_STYLE && layer != UI_PRECEDENCE_LOCAL)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (!fleck::dynamic_style_target(node->kind,properties::name(property),key,property)) return UI_ERROR_INVALID_ARGUMENT;
    try {
        ui_node::ResourceReference reference{property,layer,key};
        std::optional<BindingValue> value;
        if (auto status = resolve_style_resource(*node,property,reference.key,{},value); status != UI_OK) return status;
        node->resource_references.reserve(node->resource_references.size()+1);
        if (auto status = apply_resource_value(*node,property,layer,value); status != UI_OK) return status;
        std::erase_if(node->resource_references,[&](const auto& old) { return properties::canonical(old.property) == properties::canonical(property) && old.layer == layer; });
        node->resource_references.push_back(std::move(reference));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_node_set_resource(ui_node* node, const char* key, const ui_binding_value* value) {
    return node ? update_resource(node->owner,key,value,false,node) : UI_ERROR_INVALID_ARGUMENT;
}
ui_result ui_app_set_resource(ui_app* app, const char* key, const ui_binding_value* value) {
    return update_resource(app,key,value,false);
}
ui_result ui_app_set_theme_resource(ui_app* app, const char* key, const ui_binding_value* value) {
    return update_resource(app,key,value,true);
}
const culture::Profile& culture::current(const ui_app* app) { return *app->culture_default; }
const culture::Profile& culture::effective(const ui_node& node)
{
    return node.culture_override ? *node.culture_override : current(node.owner);
}

static ui_result update_culture(ui_node& node, bool preview)
{
    if (date_picker::root(node)) return date_picker::localize(node,preview);
    if (node.numeric && node.numeric->fallback_separator) {
        auto& state = *node.numeric;
        if (state.dirty || numeric_box::composing(node)) return UI_ERROR_INVALID_STATE;
        if (!preview) {
            const auto& region = culture::effective(node);
            state.options.decimal_separator = *region.name ? region.decimal : state.fallback_separator;
            numeric_box::format(node,binding_node_focused(&node));
        }
    }
    return UI_OK;
}

static ui_result change_culture(ui_app* app, ui_node* target, const char* name)
{
    if (auto status = check(app); status != UI_OK) return status;
    if (app->changing_tree || app->updating_culture) return UI_ERROR_INVALID_STATE;
    if (target && !target->numeric && !date_picker::root(*target)) return UI_ERROR_INVALID_ARGUMENT;
    const auto* next = name ? culture::find(name) : nullptr;
    if (name && !next) return UI_ERROR_UNSUPPORTED;
    auto& slot = target ? target->culture_override : app->culture_default;
    if (slot == next) return UI_OK;
    ui_app::DispatchGuard guard(app->updating_culture);
    try {
        // Reject a pending draft before changing any other editor's display.
        for (bool preview : {true,false}) {
            if (!preview) slot = next;
            if (target) {
                if (auto result = update_culture(*target,preview); result != UI_OK) return result;
            } else {
                for (auto& node : app->nodes) {
                    if (node->culture_override) continue;
                    if (auto result = update_culture(*node,preview); result != UI_OK) return result;
                }
            }
        }
        binding_app_dirty(app);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_app_set_culture(ui_app* app, const char* name)
{
    return name ? change_culture(app,nullptr,name) : UI_ERROR_INVALID_ARGUMENT;
}
ui_result ui_app_get_culture(ui_app* app, const char** name)
{
    if (!name) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    *name = culture::current(app).name;
    return UI_OK;
}
ui_result ui_node_set_culture(ui_node* node, const char* name)
{
    return node ? change_culture(node->owner,node,name) : UI_ERROR_INVALID_ARGUMENT;
}
ui_result ui_node_get_culture(ui_node* node, const char** name)
{
    if (!node || !name) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (!node->numeric && !date_picker::root(*node)) return UI_ERROR_INVALID_ARGUMENT;
    *name = culture::effective(*node).name;
    return UI_OK;
}

ui_result ui_app_set_reduced_motion(ui_app* app,uint32_t enabled) {
    if (enabled > 1) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    app->reduced_motion = enabled != 0;
    binding_app_dirty(app);
    return UI_OK;
}


// Intrusive queue: retiring an adapter from a command or a posted callback
// cannot allocate, and both the entity and its callbacks live until disposal.
static bool model_callback_active(const ui_app& app)
{
    return std::any_of(app.models.begin(),app.models.end(),[](const auto& model) {
        return model->notifying || model->callbacks;
    });
}

static void release_pending_models(ui_app* app)
{
    if (!app->pending_model_releases || model_callback_active(*app)) return;
    while (auto* model = app->pending_model_releases) {
        app->pending_model_releases = std::exchange(model->next_release,nullptr);
        auto release = std::exchange(model->release_owner,nullptr);
        release(std::exchange(model->release_context,nullptr));
    }
}

ui_result ui_model_release_when_idle(ui_model* model, void (*release)(void*), void* context)
{
    if (!model || !release) return UI_ERROR_INVALID_ARGUMENT;
    auto* app = model->owner;
    const auto status = check(app);
    if (status != UI_OK && status != UI_ERROR_INVALID_STATE) return status;
    if (app->component_registry.retiring == model || model->release_owner || model->registry_index >= app->models.size() ||
        app->models[model->registry_index].get() != model) return UI_ERROR_INVALID_STATE;
    if (status == UI_OK && !app->dispatching && !app->polling && !app->window_callback_depth &&
        !app->current_action && !model_callback_active(*app)) {
        release(context);
    } else {
        model->release_owner = release;
        model->release_context = context;
        model->next_release = std::exchange(app->pending_model_releases,model);
    }
    return UI_OK;
}

ui_result ui_app_poll(ui_app* app, uint32_t timeout_ms)
{
#ifdef __EMSCRIPTEN__
    if (timeout_ms) { return UI_ERROR_UNSUPPORTED; }
#endif
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (app->dispatching || app->polling || app->window_callback_depth ||
        app->current != app->main_state.get() || (app->workspace && app->workspace->notifying)) { return UI_ERROR_INVALID_STATE; }
    struct PollScope {
        ui_app* app;
        ~PollScope() {
            app->polling = false;
            release_pending_models(app);
            devtools::dispatch_diagnostics(app);
        }
    } scope{app};
    app->polling = true;
    try {
        const auto frame_time = app->frame_time();
        for (auto it = app->animations.begin(); it != app->animations.end();) {
            if (it->lifetime.expired()) { it = app->animations.erase(it); continue; }
            if ((!it->paused || app->reduced_motion) && !it->ended) {
                if (auto status = sample_animation(*it,it->position(frame_time)); status != UI_OK) return status;
            }
            if (it->ended && !it->hold) it = app->animations.erase(it);
            else ++it;
        }
        binding_flush_focus(app);
#ifdef _WIN32
        if (!app->debug_discovery_disabled) {
            try {
                if (!app->debug_discovery) { app->debug_discovery.emplace(); }
                app->debug_discovery->poll(app);
            } catch (...) {
                app->debug_discovery.reset();
                app->debug_discovery_disabled = true;
            }
        }
#endif
        if (app->debug_pipe) { app->debug_pipe->poll(app); }
        if (app->debug_highlight && (std::chrono::steady_clock::now() >= app->debug_highlight_until ||
            std::none_of(app->nodes.begin(), app->nodes.end(), [&](const auto& n) { return n->debug_id == app->debug_highlight; }))) {
            app->debug_highlight = 0;
            binding_app_dirty(app);
        }
        if (app->binding_error != UI_OK) { return std::exchange(app->binding_error, UI_OK); }
        bool any_opened = false, any_live = false;
        for_each_session(*app, [&] {
            any_opened |= app->opened;
            any_live |= app->opened && !app->ended && !app->closing;
        });
        if (any_opened && !any_live) { async_app_shutdown(app); }
        std::vector<ui_app::Posted> posted;
        { std::lock_guard lock(app->post_mutex); posted.swap(app->posted); }
        {
            struct DispatchScope { ui_app* app; ~DispatchScope() { app->dispatching = false; } } dispatch{app};
            app->dispatching = true;
            auto completed = std::move(app->completions);
            for (const auto& item : completed) {
                if (!item.lifetime.expired() && app->animation_completed)
                    app->animation_completed(item.node,item.property,app->animation_context);
            }
            for (const auto& item : posted) {
                // The batch owns its work independently of the model registry.
                struct PostScope { ui_app* app; ~PostScope() { app->in_post = false; } } post{app};
                app->in_post = true;
                try { if (!item.cancellation || !item.cancellation->load()) { item.work(item.context); } }
                catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); }
                if (item.release) { item.release(item.context); }
            }
            async_command_poll(app);
        }
        ui_result result = UI_TIMEOUT;
        if (std::exchange(app->has_pending_items,false)) {
            std::vector<uint64_t> pending_items;
            for (const auto& node : app->nodes)
                if (node->items_refresh_pending) pending_items.push_back(node->debug_id);
            for (auto id : pending_items) {
                ui_node* node = nullptr;
                if (ui_app_find_debug_node(app,id,&node) != UI_OK) continue;
                if (auto status = refresh_items(*node,node->items_source); status != UI_OK) {
                    app->has_pending_items = true;
                    return status;
                }
            }
        }
        // Resolve the row after collection notifications. Input callbacks may have removed it.
        if (const auto id = std::exchange(app->requested_edit_row, uint64_t{})) {
            ui_node* row = nullptr;
            if (ui_app_find_debug_node(app,id,&row) == UI_OK && !row->cell_edit) {
                ui_node* input = nullptr;
                auto status = ui_data_grid_begin_edit(row,app->requested_edit_column,&input);
                if (status != UI_OK && status != UI_ERROR_UNSUPPORTED && status != UI_ERROR_INVALID_STATE) return status;
            }
        }
        bool opened = false, alive = false, waited = false;
        for_each_session(*app, [&] {
            if (!app->opened) { return; }
            opened = true;
            if (app->ended) { return; }
            // Owned modeless windows have the same lifetime ceiling as their
            // owner, including on backends that do not close them automatically.
            for (auto* parent = app->active_session->owner_window; parent; parent = parent->owner_window)
                if (session_main(*parent).closing) { app->closing = true; break; }
            const auto status = poll_session(app, waited ? 0 : std::min(timeout_ms, 16u));
#ifdef _WIN32
            if (app->state_handler) notify_window_state(*app, status == UI_EXITED ? UI_WINDOW_CLOSED : 0);
#endif
            waited = true;
            if (status == UI_EXITED) {
                app->ended = true;
                finish_dialog(*app->active_session);
                return;
            }
            if (app->closing && status != UI_OK && status != UI_TIMEOUT) finish_dialog(*app->active_session);
            alive = true;
            if (status != UI_OK && status != UI_TIMEOUT) { result = status; }
            else if (status == UI_OK && result == UI_TIMEOUT) { result = UI_OK; }
        });
        if (app->binding_error != UI_OK) { return std::exchange(app->binding_error, UI_OK); }
        if (result != UI_OK && result != UI_TIMEOUT) { return result; }
        if (opened && !alive) { async_app_shutdown(app); }
        return !opened ? UI_ERROR_INVALID_STATE : !alive ? UI_EXITED : result;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_PLATFORM; }
}

ui_result ui_app_run(ui_app* app)
{
#ifdef __EMSCRIPTEN__
    (void)app;
    return UI_ERROR_UNSUPPORTED;
#else
    for (;;) {
        const auto result = ui_app_poll(app, 1000);
        if (result != UI_OK && result != UI_TIMEOUT) {
            return result;
        }
    }
#endif
}

ui_result ui_node_get_kind(ui_node* node, ui_node_kind* kind)
{
    if (!node || !kind) return UI_ERROR_INVALID_ARGUMENT;
    if (auto result = check(node->owner); result != UI_OK) return result;
    *kind = node->public_kind();
    return UI_OK;
}

ui_result ui_node_create(ui_app* app, ui_node_kind kind, ui_node** out_node)
{
    if (!out_node) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    *out_node = nullptr;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    for (const auto& model : app->models) { if (model->callbacks || model->notifying) { return UI_ERROR_INVALID_STATE; } }
    if (!ui_node_kind_is_declarable(kind)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    try {
        if (app->nodes.size() == app->nodes.max_size()) { return UI_ERROR_OUT_OF_MEMORY; }
        auto node = std::make_unique<ui_node>();
        node->debug_id = devtools::next_id(app);
        node->owner = app;
        node->window_owner = app->active_session;
        node->set_kind(kind);
        node->equal_width = kind == UI_TAB_VIEW;
        if (kind == UI_SPLIT_VIEW || kind == UI_DOCK_SPLIT) {
            node->value = 50;
        }
        app->nodes.push_back(std::move(node));
        *out_node = app->nodes.back().get();
        return UI_OK;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

namespace {
bool can_edit_children(const ui_node& node)
{
    if (node.is_items_presenter || node.items_source || node.items_refresh_pending ||
        node.content_template || node.tree_header || (node.component && !node.items_presenter)) return false;
    // A generated row owns all its visuals, including nested layout panels.
    for (auto* n = &node; n; n = n->parent) {
        if (n->collection_item_id || n->content_template || binding_group_busy(*n)) return false;
    }
    return true;
}

bool owns_child_parts(const ui_node& parent, const ui_node& child)
{
    return child.is_items_presenter || child.collection_item_id || child.presented_button ||
        (child.component_scope && child.component_scope == parent.component_scope) ||
        (child.content_owner && parent.items_presenter != child.parent) ||
        (child.date_picker && child.date_picker == parent.date_picker) ||
        (child.editable_choice && child.editable_choice == parent.editable_choice) ||
        (parent.kind >= UI_DOCK_HOST && parent.kind <= UI_DOCK_GROUP);
}

struct StaticSelection {
    ui_node* parent;
    ui_node* selected = nullptr;
    explicit StaticSelection(ui_node* node) : parent(node) {
        if (node && is_selector(node->kind) && node->value < node->item_panel().children.size())
            selected = node->item_panel().children[node->value];
    }
    void restore() const {
        if (!selected) return;
        const auto& children = parent->item_panel().children;
        const auto found = std::find(children.begin(), children.end(), selected);
        const auto value = found != children.end() ? uint32_t(found - children.begin()) :
            children.empty() ? 0u : std::min(parent->value, uint32_t(children.size()-1));
        if (parent->value != value) {
            parent->value = value;
            properties::capture(*parent, UI_PROPERTY_VALUE);
        }
        if (children.empty()) parent->expanded = false;
    }
};
}

static void clear_visual_input(ui_app* app, const std::set<ui_node*>& old, bool detach);

// A null source attaches a new child. A null destination detaches it. With
// neither child nor destination, clear the source as one context change.
static ui_result edit_children(ui_node* from, ui_node* to, ui_node* child, uint32_t index)
{
    auto* parent = from ? from : to;
    if (!parent || (!child && to)) return UI_ERROR_INVALID_ARGUMENT;
    auto* app = parent->owner;
    if (auto status = check(app); status != UI_OK) return status;
    for (auto* node : {from, to, child}) {
        if (node && (node->owner != app || node->window_owner != parent->window_owner)) return UI_ERROR_INVALID_ARGUMENT;
    }
    SessionScope session(*app, parent->window_owner);
    if (app->changing_tree || app->closing || (app->workspace && app->workspace->notifying)) return UI_ERROR_INVALID_STATE;
    for (auto* container : {from, to}) {
        if (!container) continue;
        if (!is_container(container->kind) && !inline_container(container->kind)) return UI_ERROR_INVALID_ARGUMENT;
        if (!can_edit_children(*container)) return UI_ERROR_INVALID_STATE;
    }
    auto* source = from ? &from->item_panel() : nullptr;
    auto* destination = to ? &to->item_panel() : nullptr;
    size_t position = 0;
    if (child) {
        if (child->parent != source || child->inheritance_parent() != from || app->root == child ||
            app->fleck_page.root == child || std::any_of(app->inactive_fleck_pages.begin(), app->inactive_fleck_pages.end(),
                [child](const auto& page) { return page.root == child; })) return UI_ERROR_INVALID_STATE;
        if (source) {
            auto found = std::find(source->children.begin(),source->children.end(),child);
            if (found == source->children.end() || owns_child_parts(*from,*child)) return UI_ERROR_INVALID_STATE;
            position = size_t(found - source->children.begin());
        }
    }
    if (destination) {
        for (auto* n = destination; n; n = n->parent) if (n == child) return UI_ERROR_INVALID_ARGUMENT;
        if (source != destination && !accepts_child(*to,child->public_kind())) return UI_ERROR_INVALID_ARGUMENT;
        const auto last = destination->children.size() - (source == destination ? 1 : 0);
        if (index == UINT32_MAX) index = uint32_t(last);
        if (index > last) return UI_ERROR_INVALID_ARGUMENT;
    }

    TreeEditScope guard(*app);
    try {
        StaticSelection previous(from), next(to);
        if (source && source == destination) {
            if (position == index) return UI_OK;
            auto start = source->children.begin();
            if (position < index) std::rotate(start+position, start+position+1, start+index+1);
            else std::rotate(start+index, start+position, start+position+1);
            previous.restore();
            invalidate_layout(*source,UI_PROPERTY_AFFECTS_MEASURE);
            binding_app_dirty(app);
            return UI_OK;
        }

        std::vector<ui_node*> roots;
        if (child) roots.push_back(child);
        else roots = source->children;
        if (roots.empty()) return UI_OK;
        std::vector<ResourceUpdate> changes;
        std::set<ui_node*> detached;
        for (auto* root : roots) {
            if (from && owns_child_parts(*from,*root)) return UI_ERROR_INVALID_STATE;
            const ResourceChange attachment{nullptr,nullptr,root,to};
            auto prepare = [&](auto& self, ui_node& descendant) -> ui_result {
                if (binding_group_busy(descendant)) return UI_ERROR_INVALID_STATE;
                if (source) detached.insert(&descendant);
                if (auto status = prepare_resource_updates(descendant,attachment,changes); status != UI_OK) return status;
                for (auto* item : descendant.children) if (auto status = self(self,*item); status != UI_OK) return status;
                return UI_OK;
            };
            if (auto status = prepare(prepare,*root); status != UI_OK) return status;
        }

        // Allocate at the destination first. Erasing pointers from the old
        // vector retains enough capacity to undo even a full Clear.
        if (destination) destination->children.insert(destination->children.begin()+index,child);
        if (source) source->children.erase(source->children.begin()+position, source->children.begin()+position+roots.size());
        auto link = [&](ui_node* panel, ui_node* logical) {
            for (auto* root : roots) {
                root->parent = panel;
                root->content_owner = panel != logical ? logical : nullptr;
            }
        };
        link(destination,to);
        auto restore = [&] {
            link(source,from);
            if (destination) destination->children.erase(destination->children.begin()+index);
            if (source) source->children.insert(source->children.begin()+position,roots.begin(),roots.end());
        };
        ui_result status;
        try {
            status = apply_resource_updates(changes);
            if (status == UI_OK) {
                status = binding_refresh_data_contexts(roots);
                if (status != UI_OK) undo_resource_updates(changes,changes.size());
            }
        } catch (...) {
            restore();
            throw;
        }
        if (status != UI_OK) {
            restore();
            return status;
        }
        for (auto* root : roots) root->attached_by_app = destination != nullptr;
        if (source) {
            source->layout_children.clear();
            invalidate_layout(*source,UI_PROPERTY_AFFECTS_MEASURE);
            cancel_retired_capture(*app,[&](auto* node){ return detached.contains(node); });
            clear_visual_input(app,detached,true);
            // A single move keeps decorations. A committed removal expires
            // the whole subtree only after binding and resource updates succeed.
            if (!destination) for (auto* node : detached) {
                node->adorners.reset();
                node->native_control.reset();
            }
            previous.restore();
        }
        if (destination) {
            invalidate_layout(*destination,UI_PROPERTY_AFFECTS_MEASURE);
            if (child->kind == UI_RADIO_BUTTON && child->value) ui_app::clear_radio_peers(*child,false);
            next.restore();
        }
        for (auto* root : roots) invalidate_layout(*root,UI_PROPERTY_AFFECTS_MEASURE);
        binding_app_dirty(app);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_node_append(ui_node* parent, ui_node* child)
{
    return edit_children(nullptr,parent,child,UINT32_MAX);
}
ui_result ui_node_insert(ui_node* parent, uint32_t index, ui_node* child)
{
    if (index == UINT32_MAX) return UI_ERROR_INVALID_ARGUMENT;
    return edit_children(nullptr,parent,child,index);
}
ui_result ui_node_remove(ui_node* parent, ui_node* child)
{
    if (!child) return UI_ERROR_INVALID_ARGUMENT;
    return edit_children(parent,nullptr,child,0);
}
ui_result ui_node_remove_at(ui_node* parent, uint32_t index)
{
    ui_node* child = nullptr;
    if (auto status = ui_node_get_child(parent,UI_LOGICAL_TREE,index,&child); status != UI_OK) return status;
    return ui_node_remove(parent,child);
}
ui_result ui_node_clear_children(ui_node* parent)
{
    return edit_children(parent,nullptr,nullptr,0);
}
ui_result ui_node_move_to(ui_node* child, ui_node* new_parent, uint32_t index)
{
    if (!child || !new_parent) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(child->owner); status != UI_OK) return status;
    return edit_children(child->inheritance_parent(),new_parent,child,index);
}
ui_result ui_node_detach(ui_node* child)
{
    if (!child) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(child->owner); status != UI_OK) return status;
    if (!child->parent) return UI_ERROR_INVALID_STATE;
    return ui_node_remove(child->inheritance_parent(),child);
}

ui_result ui_node_set_layout_value(ui_node* node, ui_property property, const ui_binding_value* value)
{
    if (node && !node->applying_property) return ui_node_set_property(node, property, value);
    if (!node || !value || !visual_layout::property(property)) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status = check(node->owner); status != UI_OK) return status;
    try {
        auto next = node->layout;
        if (!visual_layout::set(next, property, *value) || !visual_layout::valid(next)) return UI_ERROR_INVALID_ARGUMENT;
        binding_detach(*node, property);
        properties::written(*node, property);
        node->layout = std::move(next);
        if (node->kind == UI_DOCK_DOCUMENT || node->kind == UI_DOCK_TOOL) {
            if (property == UI_PROPERTY_MIN_WIDTH) node->dock_min_width = std::max(32.0,node->layout.min_width);
            if (property == UI_PROPERTY_MIN_HEIGHT) node->dock_min_height = std::max(32.0,node->layout.min_height);
            auto* host = node;
            while (host && !host->workspace) host = host->parent;
            if (host && host->workspace) {
                for (auto& item : host->workspace->items) if (item->content == node) {
                    item->min_width = node->dock_min_width;
                    item->min_height = node->dock_min_height;
                }
            }
        }
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_node_get_layout_value(const ui_node* node, ui_property property, ui_binding_value* value)
{
    if (!node || !value || !visual_layout::property(property)) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status = check(node->owner); status != UI_OK) return status;
    *value = {};
    const auto& l = node->layout;
    if (visual_layout::numeric(property)) {
        const double fields[] = {l.width, l.min_width, l.max_width, l.min_height, l.max_height};
        *value=visual_layout::length(fields[property - UI_PROPERTY_WIDTH]);
    } else if (property==UI_PROPERTY_MARGIN) {
        value->kind=UI_VALUE_THICKNESS; value->geometry=l.margin.data();
    } else {
        value->kind = UI_VALUE_STRING;
        value->string = property == UI_PROPERTY_HORIZONTAL_ALIGNMENT ? visual_layout::horizontal[l.horizontal] : visual_layout::vertical[l.vertical];
    }
    return UI_OK;
}

ui_result ui_node_set_height(ui_node* node, int32_t height)
{
    if (height < -1 || height > visual_layout::maximum_extent) return UI_ERROR_INVALID_ARGUMENT;
    if (node && !node->applying_property) { ui_binding_value v{}; v.kind = UI_VALUE_INT; v.integer = height; return ui_node_set_property(node, UI_PROPERTY_HEIGHT, &v); }
    if (!node || height < -1 || height > visual_layout::maximum_extent) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = check(node->owner); status != UI_OK) { return status; }
    binding_detach(*node, UI_PROPERTY_HEIGHT);
    properties::written(*node, UI_PROPERTY_HEIGHT);
    node->height = height;
    binding_app_dirty(node->owner);
    return UI_OK;
}
ui_result ui_node_get_height(const ui_node* node, int32_t* height)
{
    if (!node || !height) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = check(node->owner); status != UI_OK) { return status; }
    if (!std::isfinite(node->height) || node->height>INT32_MAX || std::floor(node->height)!=node->height) return UI_ERROR_INVALID_STATE;
    *height = int32_t(node->height);
    return UI_OK;
}

ui_result ui_node_set_weight(ui_node* node, uint32_t weight)
{
    if (node && !node->applying_property) {
        ui_binding_value value{}; value.kind=UI_VALUE_INT; value.integer=weight;
        return ui_node_set_property(node,UI_PROPERTY_WEIGHT,&value);
    }
    if (!node || weight > 1024) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    node->weight = weight;
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_node_set_layout(ui_node* node, double spacing, double padding)
{
    if (node && !node->applying_property) return properties::set_metric_pair(*node, UI_PROPERTY_SPACING, spacing, UI_PROPERTY_PADDING, padding);
    if (!node || !is_container(node->kind) || !visual_layout::valid_metric(UI_PROPERTY_SPACING,spacing) || !visual_layout::valid_metric(UI_PROPERTY_PADDING,padding)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    node->spacing = spacing;
    node->padding = padding;
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_node_set_orientation(ui_node* node, ui_orientation orientation) {
    if (!node || (node->kind != UI_STACK_PANEL && node->kind != UI_WRAP_PANEL && node->kind != UI_SEPARATOR) ||
        (orientation != UI_HORIZONTAL && orientation != UI_VERTICAL)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    node->orientation = orientation;
    invalidate_layout(*node,UI_PROPERTY_AFFECTS_MEASURE);
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_node_set_canvas_position(ui_node* node, double left, double top) {
    if (!node || !visual_layout::valid_coordinate(left) || !visual_layout::valid_coordinate(top)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (node->canvas_left != left || node->canvas_top != top) {
        node->canvas_left = left;
        node->canvas_top = top;
        if (node->parent) invalidate_layout(*node->parent, UI_PROPERTY_AFFECTS_ARRANGE);
        binding_app_dirty(node->owner);
    }
    return UI_OK;
}

ui_result ui_node_set_z_index(ui_node* node, int32_t value) {
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (node->z_index != value) {
        node->z_index = value;
        binding_app_dirty(node->owner);
    }
    return UI_OK;
}

ui_result ui_grid_set_tracks(ui_node* node, const ui_grid_track* rows, uint32_t row_count,
                             const ui_grid_track* columns, uint32_t column_count) {
    if (!node || node->kind != UI_GRID ||
        (row_count && !rows) || (column_count && !columns)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    auto convert = [](const ui_grid_track* source, unsigned count, std::vector<grid_layout::Track>& output) {
        for (unsigned i=0; i<count; ++i) {
            const auto [unit,value] = source[i];
            if (unit < UI_GRID_PIXELS || unit > UI_GRID_STAR || !std::isfinite(value) ||
                value < 0 || value > 10000000 || (unit == UI_GRID_STAR && value == 0)) return false;
            output.push_back({static_cast<grid_layout::Unit>(unit), value});
        }
        return true;
    };
    try {
        std::vector<grid_layout::Track> new_rows, new_columns;
        if (!convert(rows,row_count,new_rows) || !convert(columns,column_count,new_columns)) return UI_ERROR_INVALID_ARGUMENT;
        node->grid.rows.swap(new_rows);
        node->grid.columns.swap(new_columns);
        invalidate_layout(*node,UI_PROPERTY_AFFECTS_MEASURE);
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

void adorners::release_capture(ui_node& target, Entry& entry)
{
    auto& app = *target.owner;
    SessionScope session(app, target.window_owner);
    auto clear = [&](ui_window_context& window) {
        if (window.captured_adorner.get() == &entry) cancel_window_capture(app, window);
    };
    clear(main_window(app));
    for (auto& [id, window] : app.dock_windows) {
        (void)id;
        clear(window.get() == app.current ? static_cast<ui_window_context&>(app) : *window);
    }
}

bool panel_drawing(ui_app* app, bool active) { return app && std::exchange(app->drawing, active); }

ui_result ui_panel_set_callbacks(ui_node* node, const ui_panel_callbacks* callbacks) {
    if (!node || node->kind != UI_PANEL) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (callbacks && (callbacks->struct_size != sizeof(*callbacks) || !callbacks->measure || !callbacks->arrange)) return UI_ERROR_INVALID_ARGUMENT;
    if (callbacks && callbacks->version != 1) return UI_ERROR_VERSION_MISMATCH;
    try {
        std::shared_ptr<ui_panel_callbacks> next;
        if (callbacks) {
            struct Registration : ui_panel_callbacks {
                ~Registration() { if (release) release(context); }
            };
            auto owned = std::make_shared<Registration>();
            static_cast<ui_panel_callbacks&>(*owned) = *callbacks;
            next = std::move(owned);
        }
        node->panel_callbacks = std::move(next);
        node->panel_desired = {};
        node->panel_slots.clear();
        invalidate_layout(*node, UI_PROPERTY_AFFECTS_MEASURE);
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_scroll_set_policies(ui_node* node, ui_scroll_policy horizontal, ui_scroll_policy vertical) {
    if (!node || node->kind != UI_SCROLL_VIEW || horizontal < UI_SCROLL_DISABLED || horizontal > UI_SCROLL_VISIBLE ||
        vertical < UI_SCROLL_DISABLED || vertical > UI_SCROLL_VISIBLE) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    node->horizontal_scroll = horizontal;
    node->vertical_scroll = vertical;
    binding_app_dirty(node->owner);
    return UI_OK;
}

static bool item_view(const ui_node* node) {
    return node && (node->kind == UI_LIST_VIEW || node->kind == UI_DATA_GRID);
}

static bool scroll_viewport(const ui_node* node) {
    return item_view(node) || (node && (node->kind == UI_SCROLL_VIEW || node->kind == UI_TREE_VIEW || node->kind == UI_DOCUMENT_VIEW));
}

ui_result ui_scroll_get_offset(const ui_node* node, double* left, double* top) {
    if (!scroll_viewport(node) || !left || !top) { return UI_ERROR_INVALID_ARGUMENT; }
    if (auto status = check(node->owner); status != UI_OK) { return status; }
    // A resize can precede the next layout, and a docked view may use its own DPI.
    const double scale = (node->scroll_dpi ? node->scroll_dpi : node->owner->dpi) / 96.;
    *left = node->horizontal_offset / scale;
    *top = node->offset / scale;
    return UI_OK;
}

ui_result ui_scroll_to(ui_node* node, double left, double top) {
    if (!scroll_viewport(node) || !std::isfinite(left) || !std::isfinite(top)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (node->kind==UI_DOCUMENT_VIEW) {
        if (!node->document) return UI_ERROR_INVALID_STATE;
        node->document->pending_anchor.clear();
    }
    if (!node->scroll_dpi) node->scroll_dpi = node->owner->dpi;
    const double scale = node->scroll_dpi/96.;
    if (node->scroll_state) node->scroll_state->origin |= UI_SCROLL_PROGRAMMATIC;
    node->horizontal_offset = node->kind == UI_SCROLL_VIEW || node->table ? std::max(0.,left*scale) : 0.;
    node->offset = std::max(0.,top*scale);
    if (node->kind==UI_DOCUMENT_VIEW && node->document->width>=0)
        node->offset=std::min(node->offset,node->scroll_limit);
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_scroll_get_metrics(const ui_node* node, ui_scroll_metrics* metrics)
{
    if (!scroll_viewport(node) || !metrics) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    *metrics = node->scroll_state ? node->scroll_state->metrics : ui_scroll_metrics{};
    return UI_OK;
}

ui_result ui_scroll_set_changed_handler(ui_node* node, ui_scroll_changed_handler handler, void* context)
{
    if (!scroll_viewport(node)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        auto& state = node->scrolling();
        state.reported = state.metrics;
        state.handler = handler;
        state.context = handler ? context : nullptr;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_reveal_item(ui_node* node, uint64_t identity, uint32_t column, ui_reveal_mode mode)
{
    if (!item_view(node) || !identity || mode < UI_REVEAL_ONLY || mode > UI_REVEAL_EDIT ||
        (column == UINT32_MAX ? mode == UI_REVEAL_EDIT : node->kind != UI_DATA_GRID)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (!node->items_source) return UI_ERROR_INVALID_STATE;
    if (column != UINT32_MAX && (!node->table || column >= node->table->columns.size())) return UI_ERROR_INVALID_ARGUMENT;
    try {
        auto& state = node->scrolling();
        state.source = item_domain(node->items_source);
        state.identity = identity;
        state.column = column;
        state.mode = mode;
        state.status = UI_REVEAL_PENDING;
        state.arranged_revision = -1;
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_get_reveal_status(const ui_node* node, ui_reveal_status* status)
{
    if (!item_view(node) || !status) return UI_ERROR_INVALID_ARGUMENT;
    if (auto result = check(node->owner); result != UI_OK) return result;
    *status = node->scroll_state ? node->scroll_state->status : UI_REVEAL_NONE;
    return UI_OK;
}

ui_result ui_node_get_realized_item(ui_node* node, uint64_t identity, uint32_t column, ui_node** target)
{
    if (!item_view(node) || !identity || !target || (column != UINT32_MAX && node->kind != UI_DATA_GRID))
        return UI_ERROR_INVALID_ARGUMENT;
    *target = nullptr;
    if (auto result = check(node->owner); result != UI_OK) return result;
    if (!node->items_source || node->items_refresh_pending || node->realized_source_id != node->items_source->debug_id ||
        node->realized_items_revision != node->items_source->collection->revision) return UI_OK;
    for (auto* row : node->item_panel().children) {
        if (row->collection_item_id != identity) continue;
        if (column == UINT32_MAX) { *target = row; break; }
        if (!node->table || row->children.empty()) break;
        const auto& table = *node->table;
        const auto local = table.column_slot(column);
        if (local == UINT32_MAX || column >= table.columns.size() || table.columns[column].hidden()) break;
        auto* cells = row->children.front();
        if (node->item_template)
            cells = table.presenter < cells->children.size() ? cells->children[table.presenter] : nullptr;
        if (cells && local < cells->children.size()) *target = cells->children[local];
        break;
    }
    return UI_OK;
}

ui_result ui_node_bring_into_view(ui_node* node) {
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (!node->is_visible()) return UI_ERROR_INVALID_STATE;
    auto* app = node->owner;
    if (app->dirty && !app->render(false)) return UI_ERROR_PLATFORM;
    // A fully clipped container can skip arranging its descendants. Reveal it
    // first so nested viewports and the target have current geometry.
    for (auto* ancestor = node->parent; ancestor; ancestor = ancestor->parent) {
        if (!ancestor->is_visible()) return UI_ERROR_INVALID_STATE;
        if ((ancestor->clip_to_bounds || ancestor->kind == UI_SCROLL_VIEW) &&
            (ancestor->visible.left >= ancestor->visible.right || ancestor->visible.top >= ancestor->visible.bottom)) {
            const auto result = ui_node_bring_into_view(ancestor);
            if (result != UI_OK) return result;
            if (!app->render(false)) return UI_ERROR_PLATFORM;
            break;
        }
    }
    auto target = node->bounds;
    const auto adjust = [](int start, int end, int viewport_start, int viewport_end) {
        if (start < viewport_start) return start - viewport_start;
        return end > viewport_end ? std::min(start-viewport_start,end-viewport_end) : 0;
    };
    for (auto* parent = node->parent; parent; parent = parent->parent) {
        if (parent->kind != UI_SCROLL_VIEW) continue;
        const auto viewport = parent->viewport;
        const double x = std::clamp(parent->horizontal_offset+adjust(target.left,target.right,viewport.left,viewport.right),0.,parent->horizontal_limit);
        const double y = std::clamp(parent->offset+adjust(target.top,target.bottom,viewport.top,viewport.bottom),0.,parent->scroll_limit);
        int dx = int(std::round(x-parent->horizontal_offset)), dy = int(std::round(y-parent->offset));
        parent->horizontal_offset = x; parent->offset = y;
        if ((dx || dy) && parent->scroll_state) parent->scroll_state->origin |= UI_SCROLL_PROGRAMMATIC;
        target.left -= dx; target.right -= dx; target.top -= dy; target.bottom -= dy;
    }
    binding_app_dirty(app);
    return UI_OK;
}

ui_result ui_grid_set_shared_size_group(ui_node* grid, ui_orientation axis, uint32_t index, const char* group) {
    if (!grid || grid->kind != UI_GRID || (axis != UI_HORIZONTAL && axis != UI_VERTICAL) ||
        !group || (*group && !grid_layout::valid_group(group))) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    auto& tracks = axis == UI_HORIZONTAL ? grid->grid.columns : grid->grid.rows;
    if (index >= tracks.size()) return UI_ERROR_INVALID_ARGUMENT;
    try {
        tracks[index].group = group;
        invalidate_layout(*grid, UI_PROPERTY_AFFECTS_MEASURE);
        binding_app_dirty(grid->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_set_grid_cell(ui_node* node, uint32_t row, uint32_t column, uint32_t rows, uint32_t columns) {
    if (!node || !rows || !columns)
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    node->grid.cell = {row,column,rows,columns};
    invalidate_layout(*node,UI_PROPERTY_AFFECTS_MEASURE);
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_node_set_dock(ui_node* node, ui_dock_edge edge)
{
    if (!node || edge < UI_DOCK_LEFT || edge > UI_DOCK_BOTTOM) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    node->dock = edge;
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_node_set_anchor(ui_node* node, ui_node* anchor)
{
    if (!node || !anchor || node == anchor || node->owner != anchor->owner || node->window_owner != anchor->window_owner ||
        (!is_popup(node->kind) && node->kind != UI_LABEL)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    node->anchor = anchor;
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_app_set_root(ui_app* app, ui_node* root)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (app->changing_tree) return UI_ERROR_INVALID_STATE;
    if (!root || root->owner != app || root->window_owner != app->active_session || root->parent || is_inline(root->kind)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->workspace && app->workspace->notifying) { return UI_ERROR_INVALID_STATE; }
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    auto page = std::find_if(app->inactive_fleck_pages.begin(), app->inactive_fleck_pages.end(),
        [&](const auto& entry) { return entry.root == root; });
    if (page != app->inactive_fleck_pages.end()) {
        if (!app->fleck_page.root || app->dispatching || app->drawing || app->current_action ||
            app->current != app->main_state.get() || app->ime_composing || app->pressed_control ||
            app->dragged_control || (app->workspace && (app->workspace->drag.prepared || app->workspace->menu))) {
            return UI_ERROR_INVALID_STATE;
        }
        for (const auto& [id, window] : app->dock_windows) {
            (void)id;
            if (window->ime_composing || window->pressed_control || window->dragged_control) {
                return UI_ERROR_INVALID_STATE;
            }
        }
        for (auto& [id, window] : app->dock_windows) {
            (void)id;
            WindowScope scope(*app, window.get());
            app->close_window();
        }
        app->dock_windows.clear();
        if (app->workspace) {
            app->workspace->views.clear();
            app->workspace->hovered.reset();
            app->workspace->pressed.reset();
        }
        app->fleck_page.workspace = std::move(app->workspace);
        std::swap(app->fleck_page, *page);
        app->workspace = std::move(app->fleck_page.workspace);
        app->debug_selection = 0;
    }
    if (app->dragged_control) {
        app->cancel_drag();
#ifdef _WIN32
        if (app->window && GetCapture() == app->window) {
            ReleaseCapture();
        }
#endif
    }
    if (app->root != root) app->release_pointer(true);
    app->root = root;
    if (app->drop_active) leave_drop(*app,*app);
    app->hovered_control = nullptr;
    app->pressed_control = nullptr;
    app->focus = nullptr;
    app->keyboard_focus = false;
    app->interactive.clear();
    app->headless_button_id = 0;
    app->scrollable.clear();
    app->overlays.clear();
    app->debug_paint_order.clear();
    app->debug_hover = 0;
    app->dirty = true;
    return UI_OK;
}

static bool accepts_text(ui_node_kind kind)
{
    if (kind == UI_COMMAND_BAR) return true;
    return (has_content(kind) || !is_container(kind) || kind == UI_COMBO_BOX || kind == UI_TAB_ITEM || kind == UI_TREE_ITEM || kind == UI_DOCK_DOCUMENT || kind == UI_DOCK_TOOL) &&
        kind != UI_IMAGE && kind != UI_ICON && kind != UI_SEPARATOR &&
        kind != UI_SLIDER && kind != UI_PROGRESS_BAR;
}

static bool valid_node_text(const ui_node& node, const std::wstring& text)
{
    return !is_editor(node.kind) || node.accepts_return ||
        text.find_first_of(L"\r\n") == std::wstring::npos;
}

void numeric_box::replace(ui_node& node, const std::wstring& text)
{
    SessionScope scope(*node.owner, node.window_owner);
    node.owner->replace_node_text(node, text);
}

bool numeric_box::composing(ui_node& node)
{
    SessionScope scope(*node.owner, node.window_owner);
    return node.owner->focus == &node && node.owner->composing_text();
}

ui_result binding_apply_text(ui_node& node, const std::wstring& text)
{
    if (!valid_node_text(node, text)) return UI_ERROR_INVALID_ARGUMENT;
    SessionScope scope(*node.owner, node.window_owner);
    try {
        if (node.numeric) {
            if (auto result = numeric_box::assign(node, text); result != UI_OK) return result;
        } else node.owner->replace_node_text(node, text);
        if (node.content_template) queue_items_refresh(node);
        binding_detach(node, UI_PROPERTY_TEXT);
        properties::written(node, UI_PROPERTY_TEXT);
        node.text_source = nullptr;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_node_set_text(ui_node* node, const char* utf8)
{
    if (node && !node->applying_property) { ui_binding_value v{}; v.kind = UI_VALUE_STRING; v.string = utf8; return ui_node_set_property(node, UI_PROPERTY_TEXT, &v); }
    if (!node || !utf8 || !accepts_text(node->kind)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    try {
        const auto text = decode_ui_text(utf8);
        return binding_apply_text(*node, text);
    } catch (const std::range_error&) {
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_node_get_text(ui_node* node, char* utf8, uint32_t* size)
{
    if (!node || !size) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
#ifdef _WIN32
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, node->display_text().c_str(),
                                          -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return UI_ERROR_INVALID_STATE;
    }
    const auto available = utf8 ? *size : 0;
    *size = needed;
    if (utf8 && (available < *size || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        node->display_text().c_str(), -1, utf8, needed, nullptr, nullptr))) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    return UI_OK;
#else
    try {
        const auto text = utf8_text::encode(node->display_text());
        const auto available = utf8 ? *size : 0;
        *size = static_cast<uint32_t>(text.size() + 1);
        if (utf8) {
            if (available < *size) {
                return UI_ERROR_INVALID_ARGUMENT;
            }
            std::memcpy(utf8, text.c_str(), *size);
        }
        return UI_OK;
    } catch (const std::range_error&) {
        return UI_ERROR_INVALID_STATE;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
#endif
}

ui_result ui_node_get_text_selection(ui_node* node, ui_text_selection* selection)
{
    if (!node || !is_editor(node->kind) || !selection) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        const auto [first, last] = node->selection();
        *selection = {hosted_text::utf16_offset(node->text, first), hosted_text::utf16_offset(node->text, last),
                      uint32_t(first != last && node->caret == first)};
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

static ui_window_context* editor_window(ui_app& app, ui_node* node)
{
    // Editing a background window must not disturb the current window's IME
    // or reset its caret blink. A detached editor can be prepared before focus.
    auto* target = app.current;
    if (app.focus != node) {
        if (app.main_state.get() != app.current && app.main_state->focus == node) target = app.main_state.get();
        for (auto& [id, window] : app.dock_windows) {
            if (window.get() != app.current && window->focus == node) target = window.get();
        }
    }
    return target;
}

ui_result ui_node_set_text_selection(ui_node* node, uint32_t start, uint32_t end, uint32_t backward)
{
    if (!node || !is_editor(node->kind) || start > end || backward > 1) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *node->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    SessionScope session(app, node->window_owner);
    WindowScope context(app, editor_window(app,node));
    if (app.focus == node && (app.ime_composing || node->hosted_editor.composing)) return UI_ERROR_INVALID_STATE;
    try {
        const auto first = hosted_text::native_offset(node->text, start);
        const auto last = start == end ? first : hosted_text::native_offset(node->text, end);
#ifdef _WIN32
        const auto font = text_format::effective(*node);
        TextFormatScope font_scope(font);
#endif
        if (!editor_boundary(node->text, first) || (first != last && !editor_boundary(node->text, last)))
            return UI_ERROR_INVALID_ARGUMENT;
        node->set_text_selection(first, last, backward && first != last);
        if (app.focus == node) {
            if (app.hosted_input && app.host_text.node_id == node->debug_id) app.host_text.observe(node);
            app.reset_caret();
        } else {
            binding_app_dirty(&app);
        }
        return UI_OK;
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_node_select_all(ui_node* node)
{
    if (!node || !is_editor(node->kind)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        return ui_node_set_text_selection(node, 0, hosted_text::utf16_offset(node->text, node->text.size()), 0);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

static ui_result editor_action(ui_node* node, auto action)
{
    if (!node || node->kind != UI_TEXT_BOX) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *node->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    SessionScope session(app,node->window_owner);
    WindowScope context(app,editor_window(app,node));
    try {
        return action(app);
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_node_replace_selection(ui_node* node, const char* utf8)
{
    if (!utf8) return UI_ERROR_INVALID_ARGUMENT;
    return editor_action(node,[&](ui_app& app) {
        if (node->read_only || node->hosted_editor.composing || (app.focus == node && app.ime_composing))
            return UI_ERROR_INVALID_STATE;
        const auto text = hosted_text::decode(utf8);
        if (!app.allows_line_breaks(*node) && text.find_first_of(L"\r\n") != text.npos)
            return UI_ERROR_INVALID_ARGUMENT;
        app.replace_selection(*node,text);
        return UI_OK;
    });
}

static ui_result editor_history(ui_node* node, bool redo, uint32_t* available)
{
    return editor_action(node,[&](ui_app& app) {
        if (available) *available = app.can_replay(*node,redo);
        else {
            if (!app.can_replay(*node,redo)) return UI_ERROR_INVALID_STATE;
            app.replay(*node,redo);
        }
        return UI_OK;
    });
}

ui_result ui_node_can_undo(ui_node* node, uint32_t* available)
{
    return available ? editor_history(node,false,available) : UI_ERROR_INVALID_ARGUMENT;
}

ui_result ui_node_can_redo(ui_node* node, uint32_t* available)
{
    return available ? editor_history(node,true,available) : UI_ERROR_INVALID_ARGUMENT;
}

ui_result ui_node_undo(ui_node* node) { return editor_history(node,false,nullptr); }
ui_result ui_node_redo(ui_node* node) { return editor_history(node,true,nullptr); }

ui_result ui_node_clear_undo(ui_node* node)
{
    return editor_action(node,[&](ui_app&) {
        node->text_history.reset();
        return UI_OK;
    });
}

static void clear_visual_input(ui_app* app, const std::set<ui_node*>& old, bool detach)
{
    auto clear_window = [&](ui_window_context& window) {
        std::erase_if(window.interactive,[&](auto* node){return old.contains(node);});
        if (detach && window.headless_button_id &&
            std::any_of(old.begin(),old.end(),[&](auto* node){return node->debug_id == window.headless_button_id;}))
            window.headless_button_id = 0;
        if (window.drop_hover.target && old.contains(drag_node(*app,window.drop_hover.target)))
            leave_drop(*app,window,false);
        if (old.contains(window.focus)) {
            if (detach) {
                WindowScope scope(*app,&window == app ? app->current : &window);
                app->assign_focus(nullptr);
            } else window.focus = nullptr;
            window.keyboard_focus = false;
            window.host_text.observe(nullptr);
            window.ime_composing = false;
#ifdef _WIN32
            if (window.window) {
                if (auto ime = ImmGetContext(window.window)) {
                    ImmNotifyIME(ime, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                    ImmReleaseContext(window.window, ime);
                }
            }
#endif
        }
        if (old.contains(window.hovered_control)) { window.hovered_control = nullptr; }
        const bool cancelled = old.contains(window.pressed_control) || old.contains(window.dragged_control);
        if (old.contains(window.pressed_control)) { window.pressed_control = nullptr; }
        if (old.contains(window.dragged_control)) {
            if (detach) ui_app::end_drag(*window.dragged_control);
            window.dragged_control = nullptr;
        }
        if (cancelled) {
            window.host_pointer_down = false;
            window.pointer_down_handled = true;
#ifdef _WIN32
            if (window.window && GetCapture() == window.window) ReleaseCapture();
#endif
        }
#if defined(SUNFLECK_X11)
        if (old.contains(window.paste_target)) { window.paste_target = nullptr; }
#endif
        std::erase_if(window.scrollable,[&](auto* node){return old.contains(node);});
        std::erase_if(window.debug_paint_order,[&](auto* node){return old.contains(node);});
        std::erase_if(window.overlays,[&](const auto& overlay){return old.contains(overlay.owner);});
        window.debug_hover = 0; window.dirty = true;
    };
    clear_window(main_window(*app));
    for (auto& [id, window] : app->dock_windows) {
        (void)id;
        clear_window(window.get() == app->current ? static_cast<ui_window_context&>(*app) : *window);
    }
    for (auto* node : old) {
        if (node->debug_id == app->debug_selection) app->debug_selection = 0;
        if (detach) {
            if (node->kind == UI_DIALOG && node->value) ++app->dialog_revision;
            node->visible = {};
            node->bounds = {};
            node->layout_cache.invalidate_measure();
            continue;
        }
        for (const auto& binding : node->bindings)
            if (binding.invalid) devtools::recover(*node,binding.property,binding.path);
    }
    if (old.contains(app->hovered_control)) { app->hovered_control = nullptr; }
}

static void retire_visual_nodes(ui_app* app, const std::set<ui_node*>& old, ui_window_session::FleckPageSession* page, std::vector<std::unique_ptr<ui_node>>* pool = nullptr)
{
    clear_visual_input(app,old,false);
    for (auto& node : app->nodes) { if (old.contains(node->anchor)) { node->anchor = nullptr; } }
    if (page) {
        std::erase_if(page->nodes, [&](auto* node) { return old.contains(node); });
        std::erase_if(page->named, [&](auto* node) { return old.contains(node); });
    }
    std::erase_if(app->nodes, [&](auto& node) {
        if (!old.contains(node.get())) return false;
        if (pool) pool->push_back(std::move(node));
        return true;
    });
}

void prepare_grid_columns(ui_node& host, uint32_t frozen, uint32_t first, uint32_t count)
{
    auto& table = *host.table;
    if (table.frozen==frozen && table.first==first && table.visible==count+frozen && table.visible_cells) return;
    auto visual = std::make_shared<fleck::Element>();
    visual->kind = UI_GRID;
    visual->spacing = 0;
    for (uint32_t i=0;i<count+frozen;++i) {
        const auto& column = table.columns[i < frozen ? i : first+(i-frozen)];
        fleck::Element cell;
        if (column.hidden()) {
            // Preserve column indices without running hidden templates or bindings.
            cell.kind = UI_TEXT_BLOCK;
            cell.properties["Visibility"] = "Collapsed";
        } else if (column.cell_template) {
            cell = *column.cell_template;
        } else if (column.path.empty()) {
            cell.kind = UI_TEXT_BLOCK;
        } else {
            cell.kind = UI_TEXT_BLOCK;
            fleck::Binding binding;
            binding.path = column.path;
            binding.mode = UI_BIND_ONE_WAY;
            cell.bindings.push_back(std::move(binding));
        }
        cell.properties["Grid.Column"] = std::to_string(i);
        visual->children.push_back(std::move(cell));
        if (i) visual->properties["ColumnDefinitions"] += ",";
        visual->properties["ColumnDefinitions"] += std::to_string(column.width);
    }
    table.frozen = frozen;
    table.first = first;
    table.visible = count+frozen;
    table.visible_cells = std::move(visual);
    for (auto* row : host.item_panel().children) row->item_selector_dirty = true;
    host.items_refresh_pending = true;
}

ui_result ui_data_grid_set_frozen_column_count(ui_node* grid, uint32_t count)
{
    if (!grid || grid->kind != UI_DATA_GRID) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    if (!grid->table && !count) return UI_OK;
    try {
        if (!grid->table) grid->table = std::make_unique<DataGridState>();
        if (grid->table->frozen_count == count) return UI_OK;
        grid->table->frozen_count = count;
        invalidate_layout(*grid, UI_PROPERTY_AFFECTS_ARRANGE);
        binding_app_dirty(grid->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_data_grid_get_frozen_column_count(const ui_node* grid, uint32_t* count)
{
    if (!grid || grid->kind != UI_DATA_GRID || !count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    *count = grid->table ? grid->table->frozen_count : 0;
    return UI_OK;
}

ui_result ui_data_grid_set_columns(ui_node* grid,const ui_data_grid_column* columns,uint32_t count)
{
    if (!grid || grid->kind!=UI_DATA_GRID || (count && !columns)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check(grid->owner);status!=UI_OK) return status;
    try {
        auto table = std::make_unique<DataGridState>();
        table->automatic = !count;
        if (grid->table) {
            table->frozen_count = grid->table->frozen_count;
            table->presenter = grid->table->presenter;
            table->changed = grid->table->changed;
            table->changed_context = grid->table->changed_context;
            table->single_binding = grid->table->single_binding;
            table->selected_model = grid->table->selected_model;
            table->selection_model = grid->table->selection_model;
            table->depth_path = grid->table->depth_path;
            table->multiple = grid->table->multiple;
            table->selected_rows = grid->table->selected_rows;
            table->selection_source = grid->table->selection_source;
            if (grid->table->cell_selection) table->cell_selection.emplace();
        }
        for (uint32_t i=0;i<count;++i) {
            const auto& col = columns[i];
            if (!col.path || !binding_path(col.path) || !std::isfinite(col.width) || (col.width!=0 && col.width<16) || col.width>visual_layout::maximum_extent || col.editable>1)
                return UI_ERROR_INVALID_ARGUMENT;
            table->columns.push_back({col.path,utf8_text::decode(col.header ? col.header : col.path),col.width,col.editable!=0});
        }
        const bool cleared = grid->table && grid->table->cell_selection && !grid->table->cell_selection->rows.empty();
        grid->table = std::move(table);
        grid->realized_source_id = 0;
        queue_items_refresh(*grid);
        if (cleared) notify_grid_change(*grid, UI_GRID_CELL_SELECTION_CHANGED);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result ui_data_grid_set_cell_provider(ui_node* grid, ui_data_grid_cell_provider provider, void* context)
{
    if (!grid || grid->kind != UI_DATA_GRID) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    if (!grid->table || grid->table->automatic) return UI_ERROR_INVALID_STATE;
    auto& table = *grid->table;
    table.order.clear();
    table.sorted_models.clear();
    table.provider = provider;
    table.provider_context = context;
    table.sort_path.clear();
    table.sort_column = UINT32_MAX;
    table.sorted_revision = -1;
    grid->realized_source_id = 0;
    queue_items_refresh(*grid);
    return UI_OK;
}

ui_result ui_data_grid_sort_column(ui_node* grid, uint32_t column, uint32_t descending)
{
    if (!grid || grid->kind!=UI_DATA_GRID || descending>1) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check(grid->owner);status!=UI_OK) return status;
    if (!grid->table || column>=grid->table->columns.size()) return UI_ERROR_INVALID_ARGUMENT;
    try {
        auto& table=*grid->table;
        if (table.provider) return UI_ERROR_INVALID_STATE;
        if (table.columns[column].path.empty()) return UI_ERROR_INVALID_ARGUMENT;
        const bool changed = table.sort_column != column || table.descending != (descending != 0);
        table.sort_path=table.columns[column].path;
        table.sort_column=column;
        table.descending=descending!=0;
        table.sorted_revision=-1;
        queue_items_refresh(*grid);
        if (changed) notify_grid_change(*grid, UI_GRID_SORT_CHANGED, column);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

static ui_model* grid_selection_model(ui_node& node)
{
    if (node.table->selection_model)
        for (auto* model : binding_collections(node.owner))
            if (model->debug_id == node.table->selection_model) return model;
    return nullptr;
}

static ui_result write_grid_selection(ui_node& grid, const std::set<uint64_t>& selected)
{
    auto& table = *grid.table;
    for (const auto& binding : grid.bindings)
        if (binding.property == UI_PROPERTY_SELECTED_ITEMS && binding.mode != UI_BIND_TWO_WAY) return UI_OK;
    auto* model = grid_selection_model(grid);
    if (!model) return UI_OK;
    if (model == grid.items_source) return UI_ERROR_INVALID_STATE;
    std::vector<const char*> labels;
    std::vector<ui_model*> models;
    if (grid.items_source) {
        for (const auto& row : grid.items_source->collection->items) {
            if (!selected.contains(row.identity)) continue;
            labels.push_back(row.text.c_str());
            models.push_back(row.model);
        }
    }
    // Publish the row change after the typed selection adapter has updated
    // its list, so CurrentItem getters see the new entity in this same pass.
    if (auto status = ui_model_begin_update(model); status != UI_OK) return status;
    const auto status = ui_collection_splice_models(model, 0, static_cast<uint32_t>(model->collection->items.size()),
                                                    labels.data(), models.data(), static_cast<uint32_t>(labels.size()));
    if (status == UI_OK) {
        table.selected_revision = model->collection->revision;
        if (auto changed = model->collection->selection_changed) {
            ++model->callbacks;
            try { changed(model->collection->selection_context); }
            catch (...) { binding_app_error(model->owner, UI_ERROR_INVALID_STATE); }
            --model->callbacks;
        }
    }
    const auto published = ui_model_end_update(model);
    return status == UI_OK ? published : status;
}

ui_result ui_data_grid_selected_items(ui_node* grid, uint64_t* items, uint32_t* count)
{
    if (!grid || !grid->table || !count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    const auto& table = *grid->table;
    const auto required = table.multiple ? static_cast<uint32_t>(table.selected_rows.size()) : uint32_t(grid->selected_identity != 0);
    const bool fits = !items || *count >= required;
    *count = required;
    if (!fits) return UI_ERROR_INVALID_ARGUMENT;
    if (items && required) {
        if (table.multiple) std::copy(table.selected_rows.begin(), table.selected_rows.end(), items);
        else items[0] = grid->selected_identity;
    }
    return UI_OK;
}

ui_result ui_data_grid_set_selected_items(ui_node* grid, const uint64_t* items, uint32_t count)
{
    if (!grid || !grid->table || (count && !items)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    auto& table = *grid->table;
    if ((!table.multiple && count > 1) || !grid->items_source) return UI_ERROR_INVALID_ARGUMENT;
    try {
        std::set<uint64_t> next;
        if (count) next.insert(items, items+count);
        if (next.size() != count) return UI_ERROR_INVALID_ARGUMENT;
        const auto& rows = grid->items_source->collection->items;
        // A click or arrow on a realized row already identifies its display
        // index. Reuse it for sorted grids instead of scanning from row zero.
        uint32_t realized = UINT32_MAX;
        if (count == 1 && grid->realized_source_id == grid->items_source->debug_id && !grid->items_refresh_pending) {
            const auto& visible = grid->item_panel().children;
            const auto found = std::find_if(visible.begin(), visible.end(),
                [&](const auto* row) { return row->collection_item_id == items[0]; });
            if (found != visible.end()) {
                const auto index = grid->first_realized + static_cast<uint32_t>(found - visible.begin());
                const auto source = table.source_index(index);
                if (source < rows.size() && rows[source].identity == items[0]) realized = index;
            }
        }
        if (count && realized == UINT32_MAX) {
            auto remaining = count;
            for (const auto& row : rows)
                if (next.contains(row.identity) && --remaining == 0) break;
            if (remaining) return UI_ERROR_INVALID_ARGUMENT;
        }
        const uint64_t current = count ? items[0] : 0;
        if (table.multiple ? next == table.selected_rows : current == grid->selected_identity) return UI_OK;
        if (auto status = write_grid_selection(*grid, next); status != UI_OK) return status;
        table.selected_rows.swap(next);
        table.selection_source = grid->items_source->debug_id;
        table.selection_revision = grid->items_source->collection->revision;
        if (!table.multiple) {
            grid->selected_identity = current;
            if (realized != UINT32_MAX) grid->value = realized;
            else if (current) {
                for (uint32_t i = 0; i < grid->item_count(); ++i) {
                    const auto index = table.source_index(i);
                    if (index < rows.size() && rows[index].identity == current) { grid->value = i; break; }
                }
            }
        }
        if (auto status=binding_sync_currency(*grid,true);status!=UI_OK) return status;
        if (table.single_binding) binding_user_changed(*grid, UI_PROPERTY_SELECTED_ITEM);
        notify_grid_change(*grid, UI_GRID_SELECTION_CHANGED);
        binding_app_dirty(grid->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

// Match collection entries by row model, falling back to label for text-only sources.
// Count duplicate occurrences without depending on the current sort or realized viewport.
static std::set<uint64_t> read_grid_selection(const TextCollection& source, const TextCollection& selection, bool multiple)
{
    std::map<ui_model*, size_t> models;
    std::map<std::string, size_t> labels;
    for (const auto& item : selection.items) {
        if (item.model) ++models[item.model];
        else ++labels[item.text];
    }
    std::set<uint64_t> result;
    for (const auto& item : source.items) {
        auto* count = item.model ? (models.contains(item.model) ? &models.at(item.model) : nullptr)
                                 : (labels.contains(item.text) ? &labels.at(item.text) : nullptr);
        if (count && *count) {
            --*count;
            result.insert(item.identity);
            if (!multiple || result.size() == selection.items.size()) break;
        }
    }
    return result;
}

ui_result ui_data_grid_is_selected(ui_node* grid, uint64_t identity, uint32_t* selected)
{
    if (!grid || grid->kind != UI_DATA_GRID || !identity || !selected) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    *selected = grid->table && grid->table->multiple ? grid->table->selected_rows.contains(identity)
                                                    : grid->selected_identity == identity;
    return UI_OK;
}

static thread_local const ui_template_selector_context* current_selector = nullptr;

const ui_template_selector_context* ui_current_template_selector_context(void)
{
    return current_selector;
}

static ui_result select_item_key(ui_node& host, ui_item_template_selector selector, void* context,
                                 const CollectionItem& item, std::string& key, uint32_t column = UINT32_MAX);

ui_result ui_data_grid_begin_edit(ui_node* row, uint32_t column, ui_node** input)
{
    if (!input) return UI_ERROR_INVALID_ARGUMENT;
    *input = nullptr;
    if (!row || !row->item_owner() || !row->item_owner()->table || row->kind != UI_DATA_GRID_ROW || !row->collection_item_id)
        return UI_ERROR_INVALID_ARGUMENT;
    auto& grid = *row->item_owner();
    auto& table = *grid.table;
    auto* app = row->owner;
    if (auto status = check(app); status != UI_OK) return status;
    if (column >= table.columns.size() || !table.columns[column].width) return UI_ERROR_INVALID_ARGUMENT;
    if (!row->local_data_context || !row->is_enabled() || !grid.items_source || grid.items_refresh_pending ||
        grid.realized_source_id != grid.items_source->debug_id || !row->is_visible() ||
        table.column_slot(column) == UINT32_MAX || app->drawing || row->cell_edit)
        return UI_ERROR_INVALID_STATE;
    try {
        const auto& col = table.columns[column];
        auto visual = col.edit_template;
        if (col.edit_selector || !col.edit_selector_path.empty()) {
            std::string selected;
            if (col.edit_selector) {
                CollectionItem item{row->collection_item_id, utf8_text::encode(row->text), row->local_data_context};
                if (auto status = select_item_key(grid, col.edit_selector, col.edit_context, item, selected, column); status != UI_OK)
                    return status;
            } else {
                BindingValue key;
                if (auto result = binding_read_value(*row->local_data_context, col.edit_selector_path, key); result != UI_OK)
                    return result;
                if (key.value.kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                selected = std::move(key.text);
            }
            auto match = col.edit_templates.find(selected);
            if (match != col.edit_templates.end()) visual = match->second;
        }
        if (!visual) return UI_ERROR_UNSUPPORTED;
        SessionScope scope(*app, row->window_owner);
        row->cell_edit = std::make_unique<ui_node::CellEdit>(ui_node::CellEdit{column,visual});
        row->item_selector_dirty = true;
        const auto status = refresh_items(grid,grid.items_source,false);
        if (status != UI_OK || !row->cell_edit || !row->cell_edit->input) {
            row->cell_edit.reset();
            return status == UI_OK ? UI_ERROR_INVALID_STATE : status;
        }
        *input = row->cell_edit->input;
        app->assign_focus(*input);
        app->keyboard_focus = true;
        app->reset_caret();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::exception&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result ui_data_grid_get_edit_input(ui_node* row, uint32_t index, ui_node** input)
{
    if (!input) return UI_ERROR_INVALID_ARGUMENT;
    *input = nullptr;
    if (!row || row->kind != UI_DATA_GRID_ROW) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(row->owner); status != UI_OK) return status;
    if (!row->cell_edit) return UI_ERROR_INVALID_STATE;
    if (index >= row->cell_edit->inputs.size()) return UI_ERROR_INVALID_ARGUMENT;
    *input = row->cell_edit->inputs[index];
    return UI_OK;
}

ui_result ui_app_set_grid_edit_adapter(ui_app* app, ui_binding_group_handler handler, void* context)
{
    if (!handler && context) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    if (app->committing_inputs) return UI_ERROR_INVALID_STATE;
    app->grid_edit_adapter = handler;
    app->grid_edit_context = context;
    return UI_OK;
}

bool binding_grid_committing(const ui_app* app) { return app->committing_inputs; }

ui_result binding_commit_multi(ui_node& node,ui_property target)
{
    auto& app = *node.owner;
    if (app.committing_inputs) return UI_ERROR_INVALID_STATE;
    ui_app::DispatchGuard committing(app.committing_inputs);
    TreeEditScope scope(app);
    ui_node* inputs[] = {&node};
    return binding_group_commit_inputs(inputs, nullptr, app.grid_edit_adapter, app.grid_edit_context, &target);
}

static ui_result binding_commit_grid_inputs(std::span<ui_node* const> inputs, ui_node** failed)
{
    if (failed) *failed = nullptr;
    if (inputs.empty()) return UI_OK;
    auto& app = *inputs.front()->owner;
    if (app.committing_inputs) return UI_ERROR_INVALID_STATE;
    ui_app::DispatchGuard committing(app.committing_inputs);
    TreeEditScope scope(app);
    for (auto* input : inputs) {
        if (input->owner != &app || !input->grid_cell_editor || !input->grid_edit_binding()) {
            if (failed) *failed = input;
            return UI_ERROR_INVALID_STATE;
        }
    }
    // Even one setter may mutate its receiver before reporting a failure.
    return binding_group_commit_inputs(inputs, failed, app.grid_edit_adapter, app.grid_edit_context);
}

static ui_result finish_grid_inputs(std::span<ui_node* const> inputs, ui_node* row, bool commit)
{
    auto* app = inputs.front()->owner;
    if (commit) {
        ui_node* failed = nullptr;
        if (auto status = binding_commit_grid_inputs(inputs, &failed); status != UI_OK) {
            (void)ui_node_focus(failed ? failed : inputs.front());
            return status;
        }
    } else {
        ui_app::DispatchGuard cancelling(app->committing_inputs);
        TreeEditScope scope(*app);
        for (auto* input : inputs) {
            const auto* edit = input->grid_edit_binding();
            if (!edit) return UI_ERROR_INVALID_STATE;
            if (auto status = ui_node_update_target(input, edit->property); status != UI_OK) return status;
        }
    }
    if (row) {
        const bool focused = std::find(inputs.begin(), inputs.end(), app->focus) != inputs.end();
        row->cell_edit.reset();
        row->item_selector_dirty = true;
        queue_items_refresh(*row->item_owner());
        if (focused) app->assign_focus(row);
    }
    return UI_OK;
}

ui_result ui_data_grid_finish_edit(ui_node* cell, uint32_t commit)
{
    if (!cell || !cell->grid_cell_editor || commit > 1) return UI_ERROR_INVALID_ARGUMENT;
    auto* app = cell->owner;
    if (auto status = check(app); status != UI_OK) return status;
    if (app->committing_inputs) return UI_ERROR_INVALID_STATE;
    auto* row = cell->editing_row();
    const auto inputs = row ? std::span<ui_node* const>(row->cell_edit->inputs) : std::span<ui_node* const>(&cell, 1);
    return finish_grid_inputs(inputs,row,commit != 0);
}

ui_result binding_finish_grid_row(ui_node* row, bool commit, bool on_blur)
{
    if (!row || row->kind != UI_DATA_GRID_ROW || !row->item_owner() || !row->item_owner()->table)
        return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *row->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    if (app.committing_inputs || !row->collection_item_id) return UI_ERROR_INVALID_STATE;
    if (on_blur && binding_node_focused(row,true) && !binding_node_focused(row)) return UI_OK;
    try {
        SessionScope session(app,row->window_owner);
        std::vector<ui_node*> inputs;
        bool deferred = false;
        // Walk only this realized row. Nested grids have their own transaction.
        auto collect = [&](auto& self, ui_node& node) -> void {
            if (node.kind == UI_DATA_GRID) return;
            if (node.grid_cell_editor) {
                if (const auto* edit = node.grid_edit_binding(); edit && (edit->pending || node.editing_row())) {
                    if (edit->trigger == UI_UPDATE_EXPLICIT) deferred = true;
                    inputs.push_back(&node);
                }
            }
            for (auto* child : node.children) self(self,*child);
        };
        collect(collect,*row);
        if (inputs.empty() || (on_blur && deferred)) return UI_OK;
        return finish_grid_inputs(inputs,row->cell_edit ? row : nullptr,commit);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_data_grid_finish_row_edit(ui_node* row, uint32_t commit)
{
    if (commit > 1) return UI_ERROR_INVALID_ARGUMENT;
    return binding_finish_grid_row(row,commit != 0,false);
}

ui_result ui_data_grid_set_row_expanded(ui_node* grid, uint64_t identity, uint32_t expanded)
{
    if (!grid || !grid->table || !grid->table->branches.contains(identity) || expanded > 1) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    try {
        auto& table = *grid->table;
        if (expanded) table.collapsed.erase(identity);
        else table.collapsed.insert(identity);
        table.sorted_revision = -1;
        queue_items_refresh(*grid);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

static ui_result update_grid_order(DataGridState& table, const TextCollection& rows)
{
    if ((table.sort_path.empty() && table.depth_path.empty()) || table.sorted_revision==rows.revision) return UI_OK;
    std::vector<uint32_t> depths;
    uint32_t levels = 0;
    std::set<uint64_t> branches;
    std::vector<BindingValue> keys(rows.items.size());
    std::vector<bool> missing(rows.items.size(), true);
    std::set<uint64_t> models;
    std::vector<uint32_t> order;
    order.reserve(rows.items.size());
    for (const auto& row : rows.items) {
        auto index=static_cast<uint32_t>(order.size());
        order.push_back(index);
        if (!table.depth_path.empty()) {
            BindingValue depth;
            if (!row.model || binding_read_value(*row.model, table.depth_path, depth) != UI_OK ||
                depth.value.kind != UI_VALUE_INT || depth.value.integer < 0 || depth.value.integer > 128 ||
                depth.value.integer > (depths.empty() ? 0u : depths.back()+1)) return UI_ERROR_INVALID_ARGUMENT;
            models.insert(row.model->debug_id);
            depths.push_back(static_cast<uint32_t>(depth.value.integer));
            levels = std::max(levels, depths.back() + 1);
        }
        if (row.model && row.model->properties.contains(table.sort_path)) {
            models.insert(row.model->debug_id);
            if (auto status=binding_read_value(*row.model,table.sort_path,keys[index]);status!=UI_OK) return status;
            const auto& property = row.model->properties.at(table.sort_path);
            missing[index] = property.is_null || property.unresolved;
        }
    }
    auto less = [&](uint32_t a,uint32_t b){
        if (missing[a] || missing[b]) return missing[a] && !missing[b];
        auto& left=keys[a]; auto& right=keys[b];
        if (left.value.kind==UI_VALUE_DECIMAL && right.value.kind==UI_VALUE_DECIMAL)
            return property_values::compare_decimal(left.value, right.value) < 0;
        if (left.value.kind!=right.value.kind) return left.value.kind<right.value.kind;
        if (left.value.kind==UI_VALUE_STRING) return left.text<right.text;
        if (left.value.kind==UI_VALUE_DOUBLE) return left.value.number<right.value.number;
        return left.value.integer<right.value.integer;
    };
    const auto compare = [&](auto a, auto b) { return table.descending ? less(b,a) : less(a,b); };
    if (depths.empty()) {
        std::stable_sort(order.begin(), order.end(), compare);
    } else {
        // The source is preorder. Sort only siblings, then flatten expanded branches for virtualization.
        std::vector<std::vector<uint32_t>> children(order.size()+1);
        std::vector<uint32_t> ancestors;
        const auto root = order.size();
        for (const auto index : order) {
            ancestors.resize(depths[index]);
            const auto parent = ancestors.empty() ? root : ancestors.back();
            children[parent].push_back(index);
            if (parent != root) branches.insert(rows.items[parent].identity);
            ancestors.push_back(index);
        }
        std::erase_if(table.collapsed, [&](auto id) { return !branches.contains(id); });
        order.clear();
        auto append = [&](auto& self, size_t parent) -> void {
            auto& group = children[parent];
            if (!table.sort_path.empty()) std::stable_sort(group.begin(), group.end(), compare);
            for (auto index : group) {
                order.push_back(index);
                if (!children[index].empty() && !table.collapsed.contains(rows.items[index].identity)) self(self, index);
            }
        };
        append(append, root);
    }
    table.branches.swap(branches);
    table.depths.swap(depths);
    // Commit with the validated source snapshot, including collapsed descendants.
    table.hierarchy_levels = levels;
    table.order=std::move(order);
    table.sorted_models.swap(models);
    table.sorted_revision=rows.revision;
    return UI_OK;
}

ui_result accessible_grid::prepare_order(ui_node& grid)
{
    return update_grid_order(*grid.table,*grid.items_source->collection);
}

bool& accessible_grid::reading_cell(ui_app& app) { return app.reading_cell; }

void notify_grid_change(ui_node& node, ui_grid_change change, uint32_t column)
{
    auto& table = *node.table;
    if (!table.changed) return;
    const bool previous = std::exchange(node.owner->reading_cell, true);
    try {
        table.changed(table.changed_context, &node, change, column,
                      column < table.columns.size() ? table.columns[column].width : 0, table.descending);
    } catch (...) { binding_app_error(node.owner, UI_ERROR_INVALID_STATE); }
    node.owner->reading_cell = previous;
}

ui_result ui_data_grid_set_selection_unit(ui_node* grid, ui_grid_selection_unit unit)
{
    if (!grid || grid->kind != UI_DATA_GRID || (unit != UI_GRID_SELECTION_ROW && unit != UI_GRID_SELECTION_CELL))
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    const bool cells = unit == UI_GRID_SELECTION_CELL;
    if (cells == bool(grid->table && grid->table->cell_selection)) return UI_OK;
    try {
        if (!grid->table) grid->table = std::make_unique<DataGridState>();
        auto& selection = grid->table->cell_selection;
        const bool cleared = selection && !selection->rows.empty();
        if (cells) selection.emplace();
        else selection.reset();
        binding_app_dirty(grid->owner);
        if (cleared) notify_grid_change(*grid, UI_GRID_CELL_SELECTION_CHANGED);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_data_grid_get_selection_unit(ui_node* grid, ui_grid_selection_unit* unit)
{
    if (!grid || grid->kind != UI_DATA_GRID || !unit) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    *unit = grid->table && grid->table->cell_selection ? UI_GRID_SELECTION_CELL : UI_GRID_SELECTION_ROW;
    return UI_OK;
}

// Display indices are used only while forming a range. Never retain a row
// container or a virtualized column slot as a selection endpoint.
static uint32_t grid_cell_index(const ui_node& grid, uint64_t id)
{
    if (!id) return UINT32_MAX;
    const auto& rows = grid.items_source->collection->items;
    const auto matches = [&](uint32_t index) {
        const auto source = grid.table->source_index(index);
        return source < rows.size() && rows[source].identity == id;
    };
    for (uint32_t i = 0; i < grid.item_panel().children.size(); ++i) {
        const auto index = grid.first_realized + i;
        if (grid.item_panel().children[i]->collection_item_id == id && index < grid.item_count() && matches(index)) return index;
    }
    for (uint32_t index = 0; index < grid.item_count(); ++index)
        if (matches(index)) return index;
    return UINT32_MAX;
}

ui_result ui_data_grid_select_cell(ui_node* grid, uint64_t identity, uint32_t column, uint32_t extend)
{
    if (!grid || grid->kind != UI_DATA_GRID || !identity || extend > 1) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    if (!grid->table || !grid->table->cell_selection || !grid->items_source) return UI_ERROR_INVALID_STATE;
    auto& table = *grid->table;
    if (column >= table.columns.size() || table.columns[column].hidden()) return UI_ERROR_INVALID_ARGUMENT;
    try {
        const auto& view = *grid->items_source->collection;
        if (auto status = update_grid_order(table,view); status != UI_OK) return status;
        const auto end = grid_cell_index(*grid, identity);
        if (end == UINT32_MAX) return UI_ERROR_INVALID_ARGUMENT;
        const auto* source = grid_source(grid->items_source);
        auto& selection = *table.cell_selection;
        const auto& old = selection.range;
        const auto start = extend && selection.domain == source->debug_id
            ? grid_cell_index(*grid, old.anchor_identity) : UINT32_MAX;
        const auto anchor = start == UINT32_MAX ? end : start;
        const auto anchor_column = start == UINT32_MAX ? column : old.anchor_column;
        std::vector<uint64_t> rows;
        const auto first = std::min(anchor,end), last = std::max(anchor,end);
        rows.reserve(last - first + 1);
        for (auto i = first; i <= last; ++i) rows.push_back(view.items[table.source_index(i)].identity);
        std::sort(rows.begin(), rows.end());
        const auto anchor_id = view.items[table.source_index(anchor)].identity;
        const bool changed = old.anchor_identity != anchor_id || old.active_identity != identity ||
            old.anchor_column != anchor_column || old.active_column != column || rows != selection.rows;
        selection.domain = source->debug_id;
        selection.revision = source->collection->revision;
        if (changed) {
            selection.rows.swap(rows);
            selection.range = {anchor_id,identity,anchor_column,column};
            binding_app_dirty(grid->owner);
            notify_grid_change(*grid, UI_GRID_CELL_SELECTION_CHANGED, column);
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

static ui_result grid_cell_key(ui_node& grid, ui_node* row, unsigned key, unsigned modifiers)
{
    auto& table = *grid.table;
    if (!grid.items_source || !grid.item_count() || table.columns.empty()) return UI_OK;
    const auto& range = table.cell_selection->range;
    const auto current = grid_cell_index(grid, row ? row->collection_item_id : range.active_identity);
    const auto total = static_cast<uint32_t>(grid.item_count());
    uint32_t index = current < total ? current : std::min(grid.first_realized, total-1);
    auto column = range.active_column;
    const auto count = static_cast<uint32_t>(table.columns.size());
    if (column >= count || table.columns[column].hidden() || key == UI_KEY_HOME) {
        column = 0;
        while (column < count && table.columns[column].hidden()) ++column;
        if (column == count) return UI_OK;
    }
    if (key == UI_KEY_END) {
        column = count-1;
        while (column && table.columns[column].hidden()) --column;
    } else if (current < total && (key == UI_KEY_LEFT || key == UI_KEY_RIGHT)) {
        const int step = key == UI_KEY_LEFT ? -1 : 1;
        for (int64_t next = int64_t(column)+step; next >= 0 && next < count; next += step) {
            if (table.columns[size_t(next)].hidden()) continue;
            column = static_cast<uint32_t>(next);
            break;
        }
    } else if (current < total && (key == UI_KEY_UP || key == UI_KEY_DOWN ||
                                  key == UI_KEY_PAGE_UP || key == UI_KEY_PAGE_DOWN)) {
        uint32_t step = 1;
        if (key == UI_KEY_PAGE_UP || key == UI_KEY_PAGE_DOWN) {
            const auto visible = std::count_if(grid.item_panel().children.begin(), grid.item_panel().children.end(), [](const auto* child) {
                return child->visible.bottom > child->visible.top;
            });
            if (visible > 1) step = static_cast<uint32_t>(visible-1);
        }
        if (key == UI_KEY_UP || key == UI_KEY_PAGE_UP) index -= std::min(step,index);
        else index += std::min(step,total-index-1);
    }
    const auto source = table.source_index(index);
    if (source >= grid.items_source->collection->items.size()) return UI_ERROR_INVALID_STATE;
    const auto id = grid.items_source->collection->items[source].identity;
    if (auto status = ui_data_grid_select_cell(&grid,id,column,(modifiers & UI_KEY_SHIFT) != 0); status != UI_OK)
        return status;
    const bool edit = (key == UI_KEY_F2 || key == UI_KEY_ENTER) && table.columns[column].editable;
    return ui_node_reveal_item(&grid,id,column,edit ? UI_REVEAL_EDIT : UI_REVEAL_ONLY);
}

static ui_result extend_grid_drag(ui_node& grid, int x, int y, unsigned dpi)
{
    auto& table = *grid.table;
    auto& selection = *table.cell_selection;
    if (!grid.items_source || !grid.is_enabled() || !grid.is_visible()) return UI_OK;
    const auto p = ui_app::layout_point(grid,x,y);
    const auto column = table.column_at(p.x, dpi/96.);
    for (const auto* row : grid.item_panel().children) {
        if (column == UINT32_MAX || !row->accepts_input() || !ui_app::contains(row->visible,x,y)) continue;
        if (selection.range.active_identity == row->collection_item_id &&
            selection.range.active_column == column) return UI_OK;
        return ui_data_grid_select_cell(&grid,row->collection_item_id,column,1);
    }
    // Continue by one logical row or column on each motion outside the viewport.
    if (p.y < table.header.bottom) return grid_cell_key(grid,nullptr,UI_KEY_UP,UI_KEY_SHIFT);
    if (y >= grid.visible.bottom) return grid_cell_key(grid,nullptr,UI_KEY_DOWN,UI_KEY_SHIFT);
    if (p.x < table.header.left) return grid_cell_key(grid,nullptr,UI_KEY_LEFT,UI_KEY_SHIFT);
    if (p.x >= table.header.right) return grid_cell_key(grid,nullptr,UI_KEY_RIGHT,UI_KEY_SHIFT);
    return UI_OK;
}

ui_result ui_data_grid_clear_cell_selection(ui_node* grid)
{
    if (!grid || grid->kind != UI_DATA_GRID) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    if (grid->table && grid->table->cell_selection && !grid->table->cell_selection->rows.empty()) {
        grid->table->cell_selection.emplace();
        binding_app_dirty(grid->owner);
        notify_grid_change(*grid, UI_GRID_CELL_SELECTION_CHANGED);
    }
    return UI_OK;
}

ui_result ui_data_grid_get_cell_selection(ui_node* grid, ui_grid_cell_selection* selection)
{
    if (!grid || grid->kind != UI_DATA_GRID || !selection) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    *selection = grid->table && grid->table->cell_selection ? grid->table->cell_selection->range : ui_grid_cell_selection{};
    return UI_OK;
}

ui_result ui_data_grid_is_cell_selected(ui_node* grid, uint64_t identity, uint32_t column, uint32_t* selected)
{
    if (!grid || !grid->table || !selected || !identity || column >= grid->table->columns.size())
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    const auto& selection = grid->table->cell_selection;
    *selected = selection && selection->contains(identity,column);
    return UI_OK;
}

ui_result ui_data_grid_selected_cell_rows(ui_node* grid, uint64_t* identities, uint32_t* count)
{
    if (!grid || grid->kind != UI_DATA_GRID || !count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    const auto* selection = grid->table && grid->table->cell_selection ? &*grid->table->cell_selection : nullptr;
    const auto required = selection ? static_cast<uint32_t>(selection->rows.size()) : 0;
    const bool fits = !identities || *count >= required;
    *count = required;
    if (!fits) return UI_ERROR_INVALID_ARGUMENT;
    if (identities && required) std::copy(selection->rows.begin(), selection->rows.end(), identities);
    return UI_OK;
}

ui_result ui_data_grid_set_changed_handler(ui_node* grid, ui_grid_changed_handler handler, void* context)
{
    if (!grid || grid->kind != UI_DATA_GRID) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    try {
        if (!grid->table) grid->table = std::make_unique<DataGridState>();
        grid->table->changed = handler;
        grid->table->changed_context = context;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_data_grid_set_column_header(ui_node* grid, uint32_t column, const char* header)
{
    if (!grid || !grid->table || column >= grid->table->columns.size() || !header) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    try {
        grid->table->columns[column].header = utf8_text::decode(header);
        grid->table->columns[column].header_resource.clear();
        binding_app_dirty(grid->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result ui_data_grid_column_width(ui_node* grid, uint32_t column, double* width)
{
    if (!grid || !grid->table || column >= grid->table->columns.size() || !width) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    *width = grid->table->columns[column].width;
    return UI_OK;
}

static ui_result change_column_size(ui_node& grid, uint32_t column, grid_layout::Track size, const char* literal)
{
    auto& col = grid.table->columns[column];
    auto* model = binding_data_context(grid);
    if (!model || !col.write_width) {
        const auto status = apply_column_size(grid, column, size);
        if (status == UI_OK) col.width_resource.clear();
        return status;
    }
    if (size == col.size) return UI_OK;
    const auto target = model->properties.find(col.width_path);
    if (target == model->properties.end() || !target->second.set || model->callbacks) return UI_ERROR_INVALID_STATE;
    if (size.unit == grid_layout::Unit::pixels && !size.value)
        for (const auto* row : grid.item_panel().children)
            if (row->cell_edit && row->cell_edit->column == column) return UI_ERROR_INVALID_STATE;
    ui_binding_value value{};
    value.kind = target->second.kind;
    std::string formatted;
    if (value.kind == UI_VALUE_STRING) {
        if (!literal) formatted = std::to_string(size.value);
        value.string = literal ? literal : formatted.c_str();
    } else if (value.kind == UI_VALUE_LENGTH && size.unit == grid_layout::Unit::automatic) {
        value.integer = UI_LENGTH_AUTO;
    } else {
        if (size.unit != grid_layout::Unit::pixels) return UI_ERROR_INVALID_ARGUMENT;
        if (value.kind == UI_VALUE_INT) value.integer = static_cast<int64_t>(std::round(size.value));
        else if (value.kind == UI_VALUE_DOUBLE || value.kind == UI_VALUE_LENGTH) value.number = size.value;
        else return UI_ERROR_INVALID_ARGUMENT;
    }
    ++model->callbacks;
    ui_result status;
    try { status = target->second.set(target->second.context, &value); } catch (...) { status = UI_ERROR_INVALID_STATE; }
    --model->callbacks;
    if (status != UI_OK) return status;
    return ui_model_notify_property_changed(model, col.width_path.c_str());
}

ui_result ui_data_grid_set_column_width(ui_node* grid,uint32_t column,double width)
{
    if (!grid || !grid->table || column >= grid->table->columns.size() || !std::isfinite(width) ||
        (width != 0 && width < 16) || width > visual_layout::maximum_extent) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    try { return change_column_size(*grid, column, {grid_layout::Unit::pixels, width}, nullptr); }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_data_grid_set_column_size(ui_node* grid, uint32_t column, const char* width)
{
    if (!grid || !grid->table || column >= grid->table->columns.size() || !width) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    try {
        grid_layout::Track size;
        if (!grid_column_size(width, size)) return UI_ERROR_INVALID_ARGUMENT;
        return change_column_size(*grid, column, size, width);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result refresh_grid_bindings(ui_node& node, ui_model* model, std::string_view path, const BindingValue* value)
{
    auto& table = *node.table;
    const auto matches = [&](const std::string& key) { return !key.empty() && (path.empty() || path == key); };
    BindingValue cached;
    auto read = [&](const std::string& key) -> ui_result {
        if (value) return UI_OK;
        return binding_read_value(*model, key, cached);
    };
    const auto& data = value ? *value : cached;
    try {
        for (uint32_t i = 0; i < table.columns.size(); ++i) {
            auto& col = table.columns[i];
            if (matches(col.header_path)) {
                if (model) {
                    if (auto status = read(col.header_path); status != UI_OK) return status;
                    if (data.value.kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                }
                col.header = utf8_text::decode(model ? data.text : col.path);
                binding_app_dirty(node.owner);
            }
            if (!matches(col.width_path)) continue;
            grid_layout::Track size{grid_layout::Unit::pixels, 120};
            if (model) {
                if (auto status = read(col.width_path); status != UI_OK) return status;
                if (col.write_width && !model->properties.at(col.width_path).set) return UI_ERROR_INVALID_ARGUMENT;
                if (!column_resource_size(data,size)) return UI_ERROR_INVALID_ARGUMENT;
            }
            if (auto status = apply_column_size(node, i, size); status != UI_OK) return status;
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}
static ui_result select_item_key(ui_node& host, ui_item_template_selector selector, void* context,
                                 const CollectionItem& item, std::string& key, uint32_t column)
{
    const char* selected = nullptr;
    const ui_template_selector_context info{&host, column};
    struct ReadScope {
        ui_app* app;
        bool reading;
        const ui_template_selector_context* previous;
        ~ReadScope() { current_selector = previous; app->reading_cell = reading; }
    } scope{host.owner, host.owner->reading_cell, current_selector};
    current_selector = &info;
    host.owner->reading_cell = true;
    try {
        const auto result = selector(context,item.identity,item.text.c_str(),item.model,&selected);
        if (result != UI_OK) return result;
    } catch (...) { return UI_ERROR_INVALID_STATE; }
    if (selected) key = selected;
    return UI_OK;
}

static ui_result refresh_content(ui_node& host)
{
    auto* app = host.owner;
    auto& state = *host.content_template;
    auto& destination = *content_destination(host);
    auto* model = binding_data_context(host);
    auto text = host.text;
    if (!state.path.empty()) {
        text.clear();
        if (model) {
            BindingValue content;
            if (auto status=binding_read_value(*model,state.path,content);status!=UI_OK) return status;
            if (content.value.kind==UI_VALUE_MODEL) model=content.value.model;
            else if (content.value.kind==UI_VALUE_STRING) text=utf8_text::decode(content.text);
            else return UI_ERROR_INVALID_ARGUMENT;
        }
    }
    const auto identity = model ? model->debug_id : 0;
    auto visual = host.item_template;
    if (!state.path.empty() && !model) visual.reset();
    else {
        if (!host.item_templates_by_label.empty()) {
            auto key = text;
            if (host.item_selector) {
                std::string selected;
                CollectionItem content{identity,utf8_text::encode(text),model};
                if (auto status=select_item_key(host,host.item_selector,host.item_selector_context,content,selected);status!=UI_OK)
                    return status;
                key=utf8_text::decode(selected);
            } else if (!host.item_selector_path.empty()) {
                key.clear();
                if (model) {
                    BindingValue field;
                    if (auto status=binding_read_value(*model,host.item_selector_path,field);status!=UI_OK) return status;
                    if (field.value.kind!=UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                    key=utf8_text::decode(field.text);
                }
            }
            if (auto found=host.item_templates_by_label.find(key);found!=host.item_templates_by_label.end())
                visual=found->second;
        }
        if (!visual && model && !model->data_type.empty()) {
            for (auto* scope=&host;scope;scope=scope->parent) {
                auto match=scope->implicit_templates.find(model->data_type);
                if (match!=scope->implicit_templates.end()) { visual=match->second; break; }
            }
        }
    }
    if (state.visual==visual && state.model_id==identity) {
        if (host.text!=text) {
            host.text=std::move(text);
            invalidate_layout(host,UI_PROPERTY_AFFECTS_MEASURE);
        }
        host.items_refresh_pending=false;
        return UI_OK;
    }
    std::vector<std::unique_ptr<ui_node>> staged;
    std::vector<ui_node*> children;
    if (visual) {
        unsigned depth=0;
        for (auto* scope=host.parent;scope;scope=scope->parent) {
            if (++depth>64 || (scope->content_template && scope->content_template->visual==visual &&
                               scope->content_template->model_id==identity)) return UI_ERROR_INVALID_ARGUMENT;
        }
        FleckNames named;
        std::vector<FleckAnchor> anchors;
        size_t offset=0;
        auto* root=stage_fleck_node(app,*visual,nullptr,staged,named,anchors,offset,model);
        root->has_local_data_context=true;
        root->local_data_context=model;
        children.push_back(root);
        for (const auto& anchor : anchors) {
            if (!named.resolve(anchor)) return UI_ERROR_INVALID_ARGUMENT;
        }
        size_t index=0;
        auto bind = [&](auto& self,const fleck::Element& element) -> ui_result {
            auto& part=*staged[index++];
            part.source=host.source;
            if (auto status=components::bind(part,element,binding_data_context(part));status!=UI_OK) return status;
            for (const auto& child : element.children)
                if (auto status=self(self,child);status!=UI_OK) return status;
            return UI_OK;
        };
        if (auto status=bind(bind,*visual);status!=UI_OK) return status;
        root->parent=&destination;
    }
    std::set<ui_node*> retired;
    auto collect=[&](auto& self,ui_node* node)->void {
        retired.insert(node);
        for (auto* child : node->children) self(self,child);
    };
    for (auto* child : destination.children) collect(collect,child);
    auto owns=[&](const auto& page){return std::find(page.nodes.begin(),page.nodes.end(),&host)!=page.nodes.end();};
    auto* page=owns(app->fleck_page) ? &app->fleck_page : nullptr;
    if (!page) for (auto& inactive : app->inactive_fleck_pages) if (owns(inactive)) {page=&inactive;break;}
    app->nodes.reserve(app->nodes.size()+staged.size());
    if (page) page->nodes.reserve(page->nodes.size()+staged.size());
    destination.layout_children.clear();
    if (!retired.empty()) {
        TreeEditScope edit(*app);
        cancel_retired_capture(*app, [&](ui_node* node) { return retired.contains(node); });
        for (auto* node : retired) components::shutdown(*node);
        retire_visual_nodes(app,retired,page);
    }
    destination.children.swap(children);
    host.text=std::move(text);
    state.visual=std::move(visual);
    state.model_id=identity;
    host.items_refresh_pending=false;
    for (auto& node : staged) {
        // The detached template could not see commands on the content host.
        if (!node->routed_command.empty()) node->refresh_command();
        if (page) page->nodes.push_back(node.get());
        app->nodes.push_back(std::move(node));
    }
    auto mount=[&](auto& self,ui_node* part)->void {
        try { components::mount(*part); } catch (...) { binding_app_error(app,UI_ERROR_INVALID_STATE); }
        for (auto* child : part->children) self(self,child);
    };
    for (auto* child : destination.children) mount(mount,child);
    invalidate_layout(destination,UI_PROPERTY_AFFECTS_MEASURE);
    binding_app_dirty(app);
    return UI_OK;
}

// Reconcile with the underlying collection, not the visible subset. Resorting,
// filtering and recycling containers must never transfer a selection to another row.
static std::optional<GridCellSelection> retained_cells(const ui_node& host, const ui_model* source)
{
    if (!host.table || !host.table->cell_selection || host.table->cell_selection->rows.empty()) return {};
    const auto& old = *host.table->cell_selection;
    source = grid_source(source);
    if (!source || source->debug_id != old.domain || old.range.anchor_column >= host.table->columns.size() ||
        old.range.active_column >= host.table->columns.size()) return GridCellSelection{};
    if (source->collection->revision == old.revision) return {};
    GridCellSelection next;
    next.domain = old.domain;
    next.revision = source->collection->revision;
    for (const auto& item : source->collection->items) {
        if (std::binary_search(old.rows.begin(),old.rows.end(),item.identity)) next.rows.push_back(item.identity);
        if (next.rows.size() == old.rows.size()) break;
    }
    if (!next.rows.empty()) {
        next.range = old.range;
        next.dragging = old.dragging;
        std::sort(next.rows.begin(),next.rows.end());
        if (!std::binary_search(next.rows.begin(),next.rows.end(),old.range.anchor_identity))
            next.range.anchor_identity = next.rows.front();
        if (!std::binary_search(next.rows.begin(),next.rows.end(),old.range.active_identity))
            next.range.active_identity = next.rows.back();
    }
    return next;
}

static ui_result refresh_items(ui_node& host, ui_model* source, bool update_selection, bool validate_only)
{
    auto* app = host.owner;
    if (app->changing_tree) return UI_ERROR_INVALID_STATE;
    SessionScope scope(*app, host.window_owner);
    try {
        if (host.content_template) return refresh_content(host);
        if (host.kind==UI_DATA_GRID && source) {
            if (!host.table) host.table = std::make_unique<DataGridState>();
            auto& table = *host.table;
            if (table.automatic && (source->debug_id!=host.realized_source_id || table.columns.empty())) {
                table.visible_cells.reset();
                table.columns.clear();
                table.realized_first = table.realized_frozen = table.frozen = table.first = table.visible = 0;
                auto row = std::find_if(source->collection->items.begin(),source->collection->items.end(),[](const auto& item){return item.model!=nullptr;});
                if (row!=source->collection->items.end()) {
                    for (const auto& [path,property] : row->model->properties) {
                        if (property.kind>UI_VALUE_DOUBLE && property.kind!=UI_VALUE_DECIMAL) continue;
                        table.columns.push_back({path,utf8_text::decode(path),120,property.set!=nullptr});
                    }
                }
            }
            if (source->debug_id!=host.realized_source_id) {
                table.sorted_revision=-1;
                table.collapsed.clear();
            }
            if (auto status=update_grid_order(table,*source->collection);status!=UI_OK) return status;
            if (!table.visible_cells && !table.columns.empty()) {
                // A width change invalidates the tracks, not the horizontal viewport.
                if (table.visible) prepare_grid_columns(host,table.frozen,table.first,table.visible-table.frozen);
                else prepare_grid_columns(host,0,0,std::min<uint32_t>(4,static_cast<uint32_t>(table.columns.size())));
            }
        }
        std::map<uint64_t,ui_node*> existing;
        auto& panel = host.item_panel();
        std::set<ui_node*> retired(panel.children.begin(),panel.children.end());
        const bool same_source = source && source->debug_id == host.realized_source_id;
        // A scalar can be bound before ItemsSource, or be absent from an
        // initially empty list. Resolve again on collection changes only.
        bool removed_scalar = false;
        if (update_selection && !validate_only && source &&
            (!same_source || host.realized_items_revision != source->collection->revision)) {
            for (const auto& binding : host.bindings) {
                if (binding.property != UI_PROPERTY_SELECTED_ITEM || !binding.model || binding.pending) continue;
                auto member = binding.model->properties.find(binding.path);
                if (member == binding.model->properties.end() || member->second.unresolved ||
                    member->second.kind == UI_VALUE_MODEL) break;
                removed_scalar = same_source && host.selected_identity &&
                    std::none_of(source->collection->items.begin(), source->collection->items.end(),
                        [&](const auto& row) { return row.identity == host.selected_identity; });
                if (auto status = ui_node_update_target(&host, UI_PROPERTY_SELECTED_ITEM); status != UI_OK) return status;
                break;
            }
        }
        if (same_source) {
            for (auto* node : panel.children) if (node != host.tree_header) existing.emplace(node->collection_item_id,node);
        }
        std::vector<ui_node*> next;
        if (host.tree_header) {
            retired.erase(host.tree_header);
            next.push_back(host.tree_header);
        }
        auto& owner = *host.template_owner();
        using ContainerStyle = ui_node::ContainerStyles::Style;
        struct StyleChange {
            size_t position;
            const ContainerStyle* style;
            std::vector<ui_node::TriggerSetter> triggers;
            std::vector<std::optional<BindingValue>> resources;
        };
        std::vector<StyleChange> style_changes;
        using Visual = std::shared_ptr<const fleck::Element>;
        struct NewRow {
            size_t position;
            uint64_t identity;
            std::wstring text;
            ui_model* context;
            uint32_t index;
            Visual visual, selection;
            ui_node* reuse;
            std::unique_ptr<ui_node::CellTemplates> cells;
            bool retain_primary = false;
            const ContainerStyle* frame = nullptr;
            bool relabeled = false;
        };
        std::vector<ui_node*> unchanged_templates;
        std::vector<NewRow> additions;
        unsigned index = host.value;
        if (source) {
            const auto& items = source->collection->items;
            const uint32_t total = static_cast<uint32_t>(host.table && !host.table->order.empty() ? host.table->order.size() : items.size());
            index = total ? std::min(index,total-1) : 0;
            const auto source_index = [&](uint32_t position) {
                return host.table && !host.table->order.empty() ? host.table->order[position] : position;
            };
            // An explicit grid selection may precede the first realization.
            // Resolve it by identity even when a sort was queued in the same frame.
            const bool selected_before_layout = host.table && !host.table->multiple &&
                host.table->selection_source == source->debug_id &&
                host.table->selection_revision == source->collection->revision &&
                host.table->selected_rows.contains(host.selected_identity);
            if (update_selection && (same_source || selected_before_layout) && host.selected_identity && total &&
                items[source_index(index)].identity != host.selected_identity) {
                for (uint32_t position = 0; position < total; ++position) {
                    if (items[source_index(position)].identity == host.selected_identity) {
                        index = position;
                        break;
                    }
                }
            }
            if (is_selector(host.kind) && host.pending_selection_model) {
                const auto wanted = *host.pending_selection_model;
                auto row = std::find_if(items.begin(),items.end(),[&](const auto& entry) {
                    return entry.model && entry.model->debug_id == wanted;
                });
                host.selection_cleared = row == items.end();
                if (!host.selection_cleared) index = unsigned(row - items.begin());
                if (!host.selection_cleared || !wanted) host.pending_selection_model.reset();
            }
            const uint32_t first = std::min(host.first_realized,total);
            const uint32_t count = host.kind == UI_TREE_ITEM && !host.expanded ? 0 : (host.kind == UI_LIST_VIEW || host.kind == UI_DATA_GRID) ? std::min(host.realized_limit,total-first) : total;
            next.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                const auto& item = items[source_index(first+i)];
                const auto found = existing.find(item.identity);
                const bool current = first+i == index && (host.kind == UI_COMBO_BOX || host.selection_templates);
                const bool relabeled = found != existing.end() &&
                    source->collection->label_revision > host.realized_items_revision &&
                    found->second->text != utf8_text::decode(item.text);
                if (found != existing.end() && !relabeled && !found->second->item_selector_dirty &&
                    !current && !found->second->realized_selection) {
                    next.push_back(found->second);
                    retired.erase(found->second);
                    continue;
                }
                const ContainerStyle* frame = nullptr;
                if (owner.container_styles) {
                    const auto& styles = *owner.container_styles;
                    auto chosen = styles.cases.find("");
                    if (styles.selector) {
                        std::string key;
                        if (auto status=select_item_key(owner,styles.selector,styles.context,item,key);status!=UI_OK)
                            return status;
                        if (auto match=styles.cases.find(key);match!=styles.cases.end()) chosen=match;
                    } else if (styles.path.empty()) {
                        if (auto match=styles.cases.find(item.text);match!=styles.cases.end()) chosen=match;
                    } else if (item.model) {
                        BindingValue field;
                        if (auto status = binding_read_value(*item.model,styles.path,field); status!=UI_OK) return status;
                        if (field.value.kind!=UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                        auto match = styles.cases.find(field.text);
                        if (match!=styles.cases.end()) chosen = match;
                    }
                    const auto* style = chosen==styles.cases.end() ? nullptr : &chosen->second;
                    if (style && !style->control_template.second.empty()) frame = style;
                    if (found==existing.end() || (style ? found->second->style_key!=style->key : !found->second->style_key.empty())) {
                        StyleChange change{next.size(),style};
                        if (style && (!style->triggers.empty() || !style->references.empty())) {
                            // Resolve getters before retiring any existing visuals.
                            ui_node probe(app,item_container_kind(owner.kind));
                            probe.parent=&host;
                            probe.has_local_data_context=true;
                            probe.local_data_context=item.model;
                            probe.triggers=style->triggers;
                            for (auto& trigger : probe.triggers) {
                                auto& target=found==existing.end() ? probe : *found->second;
                                if (auto status=resolve_trigger_resource(target,trigger,{},trigger.resolved);status!=UI_OK)
                                    return status;
                            }
                            if (auto status=binding_initialize_data_triggers(probe);status!=UI_OK) return status;
                            change.triggers=std::move(probe.triggers);
                            for (const auto& ref : style->references) {
                                auto& value=change.resources.emplace_back();
                                auto& target=found==existing.end() ? probe : *found->second;
                                if (auto status=resolve_style_resource(target,ref.property,ref.key,{},value);status!=UI_OK)
                                    return status;
                                if (value && properties::validate(target,ref.property,value->value)!=UI_OK)
                                    return UI_ERROR_INVALID_ARGUMENT;
                            }
                        }
                        style_changes.push_back(std::move(change));
                    }
                }
                auto visual = host.kind == UI_DATA_GRID ? host.table->visible_cells : owner.item_template;
                if (owner.kind == UI_TREE_VIEW && !item.model && !owner.tree_children_path.empty()) visual.reset();
                if (!owner.item_templates_by_label.empty()) {
                    std::wstring key;
                    if (owner.item_selector) {
                        std::string selected;
                        if (auto status=select_item_key(owner,owner.item_selector,owner.item_selector_context,item,selected);status!=UI_OK)
                            return status;
                        key = utf8_text::decode(selected);
                    } else if (owner.item_selector_path.empty()) {
                        key = utf8_text::decode(item.text);
                    } else if (item.model) {
                        BindingValue field;
                        if (auto result = binding_read_value(*item.model, owner.item_selector_path, field); result != UI_OK)
                            return result;
                        if (field.value.kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                        key = utf8_text::decode(field.text);
                    }
                    if (auto match = owner.item_templates_by_label.find(key); match != owner.item_templates_by_label.end())
                        visual = match->second;
                }
                if (!visual && item.model && !item.model->data_type.empty() &&
                    supports_item_selector(owner.kind)) {
                    for (auto* scope = &host; scope; scope = scope->parent) {
                        auto match = scope->implicit_templates.find(item.model->data_type);
                        if (match != scope->implicit_templates.end()) {
                            visual = match->second;
                            break;
                        }
                    }
                }
                Visual selection;
                if (current) {
                    // The closed ComboBox and the popup need separate visual instances.
                    if (host.kind == UI_COMBO_BOX) selection = visual;
                    if (const auto& slots = host.selection_templates) {
                        if (slots->fallback) selection = slots->fallback;
                        if (!slots->cases.empty()) {
                            std::string key;
                            if (slots->selector) {
                                if (auto status=select_item_key(owner,slots->selector,slots->context,item,key);status!=UI_OK)
                                    return status;
                            } else if (slots->path.empty()) key = item.text;
                            else if (item.model) {
                                BindingValue field;
                                if (auto status=binding_read_value(*item.model,slots->path,field);status!=UI_OK) return status;
                                if (field.value.kind!=UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                                key = field.text;
                            }
                            auto match=slots->cases.find(utf8_text::decode(key));
                            if (match!=slots->cases.end()) selection=match->second;
                        }
                        if (!selection && item.model && !item.model->data_type.empty()) {
                            for (auto* scope=&host;scope;scope=scope->parent) {
                                auto match=scope->implicit_templates.find(item.model->data_type);
                                if (match!=scope->implicit_templates.end()) { selection=match->second; break; }
                            }
                        }
                    }
                }
                std::unique_ptr<ui_node::CellTemplates> selected;
                if (host.kind == UI_DATA_GRID && visual && item.model) {
                    const auto& table = *host.table;
                    for (size_t index = 0; index < visual->children.size(); ++index) {
                        const auto logical = table.logical_column(static_cast<uint32_t>(index));
                        const auto& column = table.columns[logical];
                        if (column.hidden()) continue;
                        if (found != existing.end() && found->second->cell_edit &&
                            found->second->cell_edit->column == logical) {
                            if (!selected) selected = std::make_unique<ui_node::CellTemplates>(visual->children.size());
                            (*selected)[index] = found->second->cell_edit->visual;
                            continue;
                        }
                        if (!column.selector && column.selector_path.empty()) continue;
                        std::string key;
                        if (column.selector) {
                            auto status = select_item_key(host, column.selector, column.selector_context, item, key, logical);
                            if (status != UI_OK) return status;
                        } else {
                            BindingValue field;
                            if (auto result = binding_read_value(*item.model, column.selector_path, field); result != UI_OK)
                                return result;
                            if (field.value.kind != UI_VALUE_STRING) return UI_ERROR_INVALID_ARGUMENT;
                            key = std::move(field.text);
                        }
                        auto match = column.templates.find(key);
                        Visual content = match != column.templates.end() ? match->second : nullptr;
                        if (!content && !column.cell_template && !item.model->data_type.empty()) {
                            for (auto* scope = &host; scope; scope = scope->parent) {
                                auto typed = scope->implicit_templates.find(item.model->data_type);
                                if (typed != scope->implicit_templates.end()) { content = typed->second; break; }
                            }
                        }
                        if (!content) continue;
                        if (!selected) selected = std::make_unique<ui_node::CellTemplates>(visual->children.size());
                        (*selected)[index] = std::move(content);
                    }
                }
                const auto* previous = found == existing.end() ? nullptr : found->second->realized_cells.get();
                const bool same_cells = selected ? previous && *selected == *previous : !previous;
                const bool same_frame = found != existing.end() && (frame
                    ? found->second->component && found->second->component->selected_template == frame->control_template
                    : !found->second->component);
                if (same_frame && !relabeled && found->second->realized_template == visual && found->second->realized_selection == selection && same_cells) {
                    next.push_back(found->second);
                    retired.erase(found->second);
                    unchanged_templates.push_back(found->second);
                } else {
                    auto* reuse = same_frame ? found->second : nullptr;
                    if (reuse) retired.erase(reuse);
                    const bool retain_primary = reuse && (visual || frame) && reuse->realized_template == visual &&
                        (host.kind == UI_COMBO_BOX || tab_host(host.kind));
                    additions.push_back({next.size(),item.identity,utf8_text::decode(item.text),item.model,first+i,
                                         visual,selection,reuse,std::move(selected),retain_primary,frame,relabeled});
                    next.push_back(nullptr);
                }
            }
        }
        auto owns_host = [&](const auto& page) {
            return std::find(page.nodes.begin(),page.nodes.end(),&host) != page.nodes.end();
        };
        auto* page = owns_host(app->fleck_page) ? &app->fleck_page : nullptr;
        for (auto& inactive : app->inactive_fleck_pages) if (owns_host(inactive)) { page = &inactive; break; }
        struct TemplateContent {
            std::unique_ptr<ui_node> frame;
            std::vector<ui_node*> editors;
            std::vector<std::unique_ptr<ui_node>> nodes;
            std::vector<ui_node*> content;
        };
        std::vector<TemplateContent> templates;
        // Match live editors by logical column, even if the scrolling range moved
        // their slot. Defer both reparenting and slot changes until staging succeeds.
        struct EditorPlacement { ui_node* parent; uint32_t slot; };
        std::map<ui_node*,EditorPlacement> editor_parents;
        size_t descendant_count = 0;
        if (std::any_of(additions.begin(), additions.end(), [](const auto& row) { return row.frame || row.visual || row.selection || row.reuse; })) {
            templates.resize(additions.size());
            for (size_t i=0; i<additions.size(); ++i) {
                auto& parts = templates[i];
                FleckNames named;
                std::vector<FleckAnchor> anchors;
                size_t offset = 0;
                auto* model = additions[i].context;
                auto visual = additions[i].visual;
                std::vector<std::pair<uint32_t,ui_node*>> retained;
                if (!visual && !additions[i].selection && !additions[i].frame) continue;
                if (host.kind == UI_DATA_GRID && !model && host.table->provider) {
                    auto row = std::make_shared<fleck::Element>(*visual);
                    const auto& table = *host.table;
                    struct ReadScope { ui_app* app; ~ReadScope() { app->reading_cell = false; } } scope{app};
                    app->reading_cell = true;
                    for (size_t j = 0; j < row->children.size(); ++j) {
                        auto& cell = row->children[j];
                        const auto& column = table.columns[table.logical_column(static_cast<uint32_t>(j))];
                        if (column.hidden() || column.cell_template) continue;
                        const auto* value = table.provider(table.provider_context, additions[i].identity,
                                                           additions[i].index, column.path.c_str());
                        cell.bindings.clear();
                        cell.text = value ? value : "";
                    }
                    visual = std::move(row);
                }
                if (host.kind==UI_DATA_GRID && model) {
                    auto editable = std::make_shared<fleck::Element>(*visual);
                    const auto& table = *host.table;
                    const auto* reuse = additions[i].reuse;
                    auto* previous = reuse && reuse->local_data_context == model && !reuse->children.empty()
                        ? reuse->children.front() : nullptr;
                    if (previous && host.item_template)
                        previous = table.presenter < previous->children.size() ? previous->children[table.presenter] : nullptr;
                    for (uint32_t index=0;index<editable->children.size();++index) {
                        auto& cell=editable->children[index];
                        const auto logical = table.logical_column(index);
                        const auto& col=table.columns[logical];
                        if (col.hidden()) continue;
                        const auto old_slot = logical < table.realized_frozen ? logical :
                            logical >= table.realized_first ? table.realized_frozen + (logical - table.realized_first) : UINT32_MAX;
                        if (previous && old_slot < previous->children.size()) {
                            auto* old = previous->children[old_slot];
                            const bool editing = reuse->cell_edit && reuse->cell_edit->column == logical && reuse->cell_edit->input &&
                                reuse->realized_cells && old_slot < reuse->realized_cells->size() &&
                                (*reuse->realized_cells)[old_slot] == reuse->cell_edit->visual;
                            const auto* binding = old->grid_cell_editor ? old->grid_edit_binding() : nullptr;
                            const bool plain = col.editable && !col.cell_template && !col.selector && col.selector_path.empty() &&
                                !col.edit_template && col.edit_templates.empty() && binding && binding->property == UI_PROPERTY_TEXT &&
                                binding->model == model && binding->path == col.path &&
                                binding->trigger == (col.explicit_update ? UI_UPDATE_EXPLICIT : UI_UPDATE_LOST_FOCUS);
                            if ((editing || plain) && old->grid.cell.column == old_slot) {
                                retained.emplace_back(index,old);
                                if (editing) parts.editors = reuse->cell_edit->inputs;
                                continue;
                            }
                        }
                        if (additions[i].cells && (*additions[i].cells)[index]) {
                            cell = *(*additions[i].cells)[index];
                            cell.properties["Grid.Column"] = std::to_string(index);
                            continue;
                        }
                        if (col.cell_template) continue;
                        if (col.path.empty()) {
                            cell.text = utf8_text::encode(additions[i].text);
                            continue;
                        }
                        if (auto status=binding_ensure_path(*model,col.path);status!=UI_OK) return status;
                        auto field=model->properties.find(col.path);
                        if (field==model->properties.end()) { cell.bindings.clear(); continue; }
                        if (col.one_time) cell.bindings.front().mode=UI_BIND_ONE_TIME;
                        if (col.editable && (field->second.kind<=UI_VALUE_DOUBLE || field->second.kind==UI_VALUE_DECIMAL ||
                            (field->second.managed && field->second.kind==UI_VALUE_ENUM)) && field->second.set) {
                            cell.kind=UI_TEXT_BOX;
                            cell.bindings.front().mode=UI_BIND_TWO_WAY;
                            cell.bindings.front().trigger=col.explicit_update ? UI_UPDATE_EXPLICIT : UI_UPDATE_LOST_FOCUS;
                        }
                    }
                    for (auto it = retained.rbegin(); it != retained.rend(); ++it)
                        editable->children.erase(editable->children.begin() + it->first);
                    visual=std::move(editable);
                }
                // Only the presenter owns column indices. Decorators never participate in provider or editor lookup.
                if (host.kind == UI_DATA_GRID && host.item_template && host.table->visible_cells) {
                    auto row = std::make_shared<fleck::Element>(*host.item_template);
                    auto slot = std::find_if(row->children.begin(), row->children.end(), [](const auto& child) {
                        return child.properties.contains(".Presenter");
                    });
                    if (slot == row->children.end()) return UI_ERROR_INVALID_ARGUMENT;
                    *slot = *visual;
                    visual = std::move(row);
                }
                auto stage = [&](const fleck::Element& tree) -> ui_result {
                    named.clear();
                    anchors.clear();
                    const auto start = parts.nodes.size();
                    auto* root = stage_fleck_node(app,tree,nullptr,parts.nodes,named,anchors,offset,model);
                    root->has_local_data_context = true;
                    root->local_data_context = model;
                    parts.content.push_back(root);
                    for (const auto& anchor : anchors) {
                        if (!named.resolve(anchor)) return UI_ERROR_INVALID_ARGUMENT;
                    }
                    size_t at = start;
                    auto bind = [&](auto& self,const fleck::Element& visual) -> ui_result {
                        auto& n = *parts.nodes[at++];
                        n.source = host.source;
                        n.collection_item_id = additions[i].identity;
                        if (visual.editing_input) parts.editors.push_back(&n);
                        n.grid_cell_editor = visual.editing_input || (host.kind == UI_DATA_GRID && n.kind == UI_TEXT_BOX &&
                            std::any_of(visual.bindings.begin(), visual.bindings.end(), [](const auto& binding) {
                                return binding.property == UI_PROPERTY_TEXT && binding.mode == UI_BIND_TWO_WAY;
                            }));
                        if (auto status=components::bind(n,visual,binding_data_context(n));status!=UI_OK) return status;
                        for (const auto& child : visual.children)
                            if (auto status=self(self,child);status!=UI_OK) return status;
                        return UI_OK;
                    };
                    return bind(bind,tree);
                };
                if (additions[i].retain_primary) {
                    parts.content.push_back(additions[i].reuse->children.front());
                } else if (const auto* style = additions[i].frame) {
                    // Stage the same native template as an explicit item, including
                    // its own namescope. ItemTemplate supplies the projected visual.
                    fleck::Element item;
                    item.kind = item_container_kind(owner.kind);
                    item.template_namespace = style->control_template.first;
                    item.template_name = style->control_template.second;
                    item.text = utf8_text::encode(additions[i].text);
                    components::expand(app->component_registry,item);
                    if (visual) {
                        fleck::Element* presenter = nullptr;
                        const auto locate = [&](const auto& self, fleck::Element& part) -> void {
                            if (fleck::native_template(part) || !part.type_name.empty()) return;
                            if (part.kind == UI_CONTENT_PRESENTER) {
                                if (presenter) throw std::range_error("Duplicate item ContentPresenter");
                                presenter = &part;
                            } else for (auto& child : part.children) self(self,child);
                        };
                        locate(locate,item.children.front());
                        if (!presenter) return UI_ERROR_INVALID_ARGUMENT;
                        presenter->children = {*visual};
                        presenter->children.front().projected = true;
                    }
                    if (auto status=stage(item);status!=UI_OK) return status;
                    parts.frame = std::move(parts.nodes.front());
                    parts.nodes.erase(parts.nodes.begin());
                    parts.content = std::move(parts.frame->children);
                } else if (visual) {
                    if (auto status=stage(*visual);status!=UI_OK) return status;
                    if (!retained.empty()) {
                        auto* cells = parts.content.front();
                        if (host.item_template) cells = cells->children[host.table->presenter];
                        for (const auto& [slot,old] : retained) {
                            cells->children.insert(cells->children.begin()+slot, old);
                            editor_parents.emplace(old,EditorPlacement{cells,slot});
                        }
                    }
                }
                if (auto& selected=additions[i].selection) {
                    if (auto status=stage(*selected);status!=UI_OK) return status;
                }
                descendant_count += parts.nodes.size();
            }
        }
        const auto collect = [&](auto& self,ui_node* n) -> void {
            for (auto* child : n->children) {
                if (editor_parents.contains(child)) continue;
                retired.insert(child);
                self(self,child);
            }
        };
        for (auto* n : panel.children) if (retired.contains(n)) collect(collect,n);
        for (const auto& row : additions) {
            if (!row.reuse) continue;
            if (row.retain_primary) {
                if (auto* previous=row.reuse->selection_visual()) {
                    retired.insert(previous);
                    collect(collect,previous);
                }
            } else if (row.reuse->kind != UI_TREE_ITEM) {
                collect(collect,row.reuse);
            } else if (auto* header = row.reuse->tree_header) {
                retired.insert(header);
                collect(collect,header);
            }
        }
        std::vector<std::unique_ptr<ui_node>> tree_rows;
        if (host.kind == UI_TREE_VIEW || host.kind == UI_TREE_ITEM) {
            tree_rows.reserve(additions.size());
            for (size_t i = 0; i < additions.size(); ++i) {
                const auto& row = additions[i];
                if (row.reuse) {
                    auto& children = templates[i].content;
                    const auto& previous = row.reuse->children;
                    children.insert(children.end(), previous.begin() + (row.reuse->tree_header ? 1 : 0), previous.end());
                    continue;
                }
                auto tree = !templates.empty() && templates[i].frame ? std::move(templates[i].frame)
                    : std::make_unique<ui_node>(app,UI_TREE_VIEW_ITEM);
                tree->realized_template = row.visual;
                tree->parent = &panel;
                if (host.items_presenter) tree->content_owner = &host;
                tree->window_owner = host.window_owner;
                tree->debug_id = devtools::next_id(app);
                tree->collection_item_id = row.identity;
                tree->has_local_data_context = true;
                tree->local_data_context = row.context;
                tree->text = row.text;
                tree->tree_children_path = host.tree_children_path;
                tree->tree_label_path = host.tree_label_path;
                if (row.context && !tree->tree_children_path.empty()) {
                    for (auto* ancestor=&host; ancestor; ancestor=ancestor->parent)
                        if (ancestor->kind==UI_TREE_ITEM && ancestor->local_data_context==row.context) return UI_ERROR_INVALID_ARGUMENT;
                    for (auto property : {UI_PROPERTY_TEXT,UI_PROPERTY_ITEMS_SOURCE}) {
                        const auto& path = property == UI_PROPERTY_TEXT ? tree->tree_label_path : tree->tree_children_path;
                        if (path.empty()) continue;
                        ui_binding_options binding{sizeof(binding),1,property,path.c_str(),UI_BIND_ONE_WAY,UI_UPDATE_PROPERTY_CHANGED,nullptr};
                        if (auto status=ui_node_bind_property(tree.get(),row.context,&binding);status!=UI_OK) return status;
                    }
                }
                tree_rows.push_back(std::move(tree));
            }
        }
        if (validate_only) return UI_OK;
        auto cells = retained_cells(host,source);
        std::set<uint64_t> retained_selection;
        auto* selection = host.table ? grid_selection_model(host) : nullptr;
        if (selection && selection == source) return UI_ERROR_INVALID_ARGUMENT;
        const bool reconcile_selection = host.table && (host.table->multiple || host.table->single_binding || selection) &&
            (!source || source->debug_id != host.table->selection_source || host.table->selection_revision != source->collection->revision ||
             (selection && host.table->selected_revision != selection->collection->revision));
        if (reconcile_selection && source && host.table->single_binding) {
            const auto& items = source->collection->items;
            const auto cursor = host.table->source_index(index);
            if (cursor < items.size() && items[cursor].model && items[cursor].model->debug_id == host.table->selected_model) {
                retained_selection.insert(items[cursor].identity);
            } else if (host.table->selected_model) {
                for (const auto& row : items) {
                    if (row.model && row.model->debug_id == host.table->selected_model) {
                        retained_selection.insert(row.identity);
                        break;
                    }
                }
            }
        } else if (reconcile_selection && source && selection) {
            retained_selection = read_grid_selection(*source->collection, *selection->collection, host.table->multiple);
        } else if (reconcile_selection && source && host.table->selection_source == source->debug_id && !host.table->selected_rows.empty()) {
            for (const auto& item : source->collection->items) {
                if (host.table->selected_rows.contains(item.identity)) retained_selection.insert(item.identity);
                if (retained_selection.size() == host.table->selected_rows.size()) break;
            }
        }
        std::vector<std::unique_ptr<ui_node>> pool;
        pool.reserve(std::max(retired.size(),additions.size()));
        for (size_t i=retired.size();i<additions.size();++i) pool.push_back(std::make_unique<ui_node>());
        if (page) page->nodes.reserve(page->nodes.size()+additions.size()+descendant_count);
        app->nodes.reserve(app->nodes.size()+additions.size()+descendant_count);
        panel.layout_children.clear();
        if (!retired.empty()) {
            TreeEditScope edit(*app);
            cancel_retired_capture(*app, [&](ui_node* node) { return retired.contains(node); });
            for (auto* n : retired) components::shutdown(*n);
            retire_visual_nodes(app,retired,page,&pool);
        }
        // Commit only after every replacement subtree has been staged successfully.
        for (const auto& [editor,placement] : editor_parents) {
            editor->parent = placement.parent;
            editor->grid.cell.column = placement.slot;
        }
        auto attach_content = [&](ui_node& container, TemplateContent& parts) {
            if (container.cell_edit) {
                if (parts.editors.empty()) container.cell_edit.reset();
                else {
                    container.cell_edit->input = parts.editors.front();
                    container.cell_edit->inputs = std::move(parts.editors);
                }
            }
            if (parts.frame) {
                // A new frame can replace a row's visual without changing its
                // collection identity, expansion or selection.
                if (container.component) components::shutdown(container);
                container.component = std::move(parts.frame->component);
                container.component->host = &container;
                for (auto& part : parts.nodes) {
                    if (part->presented_button == parts.frame.get()) part->presented_button = &container;
                    if (part->content_owner == parts.frame.get()) part->content_owner = &container;
                }
            }
            container.layout_children.clear();
            container.children.swap(parts.content);
            if (container.kind == UI_TREE_ITEM)
                container.tree_header = parts.nodes.empty() ? nullptr : container.children.front();
            for (auto* root : container.children) root->parent = &container;
            for (auto& part : parts.nodes) {
                // The full logical route only exists after attaching the row.
                if (!part->routed_command.empty()) part->refresh_command();
                if (page) page->nodes.push_back(part.get());
                app->nodes.push_back(std::move(part));
            }
        };
        size_t template_index = 0, tree_index = 0;
        for (auto& row : additions) {
            if (row.reuse) {
                attach_content(*row.reuse, templates[template_index++]);
                if (row.relabeled) row.reuse->text = std::move(row.text);
                row.reuse->realized_template = row.visual;
                row.reuse->realized_selection = row.selection;
                row.reuse->realized_cells = std::move(row.cells);
                row.reuse->item_selector_dirty = false;
                next[row.position] = row.reuse;
                continue;
            }
            auto child = std::move(pool.back());
            pool.pop_back();
            *child = ui_node(app,item_container_kind(host.kind));
            child->window_owner = host.window_owner;
            child->debug_id = devtools::next_id(app);
            child->collection_item_id = row.identity;
            child->realized_template = row.visual;
            child->realized_selection = row.selection;
            child->realized_cells = std::move(row.cells);
            child->text = std::move(row.text);
            child->has_local_data_context = true;
            child->local_data_context = row.context;
            child->parent = &panel;
            if (host.items_presenter) child->content_owner = &host;
            if (!tree_rows.empty()) child = std::move(tree_rows[tree_index++]);
            child->source = host.source;
            if (!templates.empty()) attach_content(*child, templates[template_index++]);
            next[row.position] = child.get();
            if (page) page->nodes.push_back(child.get());
            app->nodes.push_back(std::move(child));
        }
        for (auto* unchanged : unchanged_templates) unchanged->item_selector_dirty = false;
        panel.children.swap(next);
        const bool selection_changed = reconcile_selection && host.table->selected_rows != retained_selection;
        if (reconcile_selection) {
            host.table->selected_rows.swap(retained_selection);
            host.table->selected_revision = selection ? selection->collection->revision : -1;
            host.table->selection_source = source ? source->debug_id : 0;
            host.table->selection_revision = source ? source->collection->revision : -1;
        }
        if (host.kind != UI_TREE_ITEM) {
            host.value = source ? index : 0;
            const auto position = host.table && !host.table->order.empty() ? host.table->order[index] : index;
            // An unbound grid also supports an explicit empty selection. Keep
            // its cursor for keyboard navigation without reselecting on scroll.
            const bool cleared = host.table && !host.table->multiple && source &&
                host.table->selection_source == source->debug_id && !host.selected_identity && host.table->selected_rows.empty();
            host.selected_identity = !cleared && !host.selection_cleared && source && !source->collection->items.empty()
                ? source->collection->items[position].identity : 0;
        }
        if (host.scroll_state && host.scroll_state->status == UI_REVEAL_PENDING &&
            (host.items_source != source || host.scroll_state->source != item_domain(source)))
            host.scroll_state->status = UI_REVEAL_UNAVAILABLE;
        host.realized_source_id = source ? source->debug_id : 0;
        host.realized_items_revision = source ? source->collection->revision : -1;
        host.items_source = source;
        host.items_refresh_pending = false;
        if (host.table) {
            host.table->realized_frozen = host.table->frozen;
            host.table->realized_first = host.table->first;
        }
        if (cells) {
            const bool changed = cells->rows != host.table->cell_selection->rows;
            host.table->cell_selection = std::move(cells);
            if (changed) notify_grid_change(host,UI_GRID_CELL_SELECTION_CHANGED);
        }
        if (host.table && (selection || host.table->single_binding) && !host.table->multiple) {
            const auto selected = host.table->selected_rows.empty() ? 0 : *host.table->selected_rows.begin();
            if (selected && host.selected_identity != selected && source)
                for (uint32_t i = 0; i < host.item_count(); ++i)
                    if (source->collection->items[host.table->source_index(i)].identity == selected) { host.value = i; break; }
            host.selected_identity = selected;
        }
        if (host.sync_currency && update_selection && !validate_only)
            if (auto status=binding_sync_currency(host,false);status!=UI_OK) return status;
        if (removed_scalar && !host.selected_identity)
            binding_user_changed(host, UI_PROPERTY_SELECTED_ITEM);
        if (selection_changed) {
            if (host.table->single_binding && host.table->selected_model && host.table->selected_rows.empty())
                binding_user_changed(host, UI_PROPERTY_SELECTED_ITEM);
            if (source && selection && selection->collection->items.size() != host.table->selected_rows.size())
                binding_app_error(app, write_grid_selection(host, host.table->selected_rows));
            notify_grid_change(host, UI_GRID_SELECTION_CHANGED);
        }
        for (auto& change : style_changes) {
            const auto* style=change.style;
            auto& row = *panel.children[change.position];
            for (const auto& trigger : row.triggers) {
                if (auto status=ui_node_clear_property_layer(&row,trigger.property,UI_PRECEDENCE_TRIGGER);status!=UI_OK)
                    return status;
            }
            row.triggers.clear();
            if (!row.style_key.empty()) {
                for (const auto& [match,previous] : owner.container_styles->cases) {
                    if (previous.key != row.style_key) continue;
                    for (const auto& ref : previous.references) {
                        if (auto status=ui_node_clear_property_layer(&row,ref.property,ref.layer);status!=UI_OK)
                            return status;
                    }
                    for (const auto& [property,value] : previous.setters) {
                        if (style && style->setters.contains(property)) continue;
                        if (auto status=ui_node_clear_property_layer(&row,property,UI_PRECEDENCE_STYLE);status!=UI_OK)
                            return status;
                    }
                    break;
                }
            }
            if (style) {
                for (const auto& [property,value] : style->setters) {
                    if (auto status=ui_node_set_property_layer(&row,property,UI_PRECEDENCE_STYLE,&value.value);status!=UI_OK)
                        return status;
                }
                for (size_t i=0;i<style->references.size();++i) {
                    const auto& ref=style->references[i];
                    if (auto status=apply_resource_value(row,ref.property,ref.layer,change.resources[i]);status!=UI_OK)
                        return status;
                    row.resource_references.push_back(ref);
                }
                row.triggers=std::move(change.triggers);
                if (auto status=properties::update_triggers(row);status!=UI_OK) return status;
            }
            row.style_key = style ? style->key : "";
        }
        for (const auto& row : additions) {
            auto mount = [&](auto& self,ui_node* n) -> void {
                if (editor_parents.contains(n)) return;
                app->update_item_states(*n);
                try { components::mount(*n); } catch (...) { binding_app_error(app,UI_ERROR_INVALID_STATE); }
                for (auto* child : n->children) self(self,child);
            };
            auto* container = panel.children[row.position];
            if (row.reuse) {
                if (row.retain_primary) {
                    if (auto* selected=container->selection_visual()) mount(mount,selected);
                } else if (container->kind == UI_TREE_ITEM) {
                    if (container->tree_header) mount(mount, container->tree_header);
                } else for (auto* child : container->children) mount(mount, child);
            } else if (!container->children.empty()) mount(mount,container);
        }
        invalidate_layout(host,UI_PROPERTY_AFFECTS_MEASURE);
        binding_app_dirty(app);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::exception&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result realize_list_range(ui_node& host, uint32_t first, uint32_t count)
{
    if (host.first_realized == first && host.realized_limit == count && !host.items_refresh_pending) return UI_OK;
    const auto old_first = std::exchange(host.first_realized,first);
    const auto old_count = std::exchange(host.realized_limit,count);
    auto result = refresh_items(host,host.items_source,host.items_refresh_pending);
    if (result != UI_OK) { host.first_realized = old_first; host.realized_limit = old_count; }
    return result;
}

ui_result ui_node_set_items_source(ui_node* node, ui_model* source)
{
    ui_binding_value value{};
    value.kind = UI_VALUE_MODEL;
    value.model = source;
    return ui_node_set_property(node,UI_PROPERTY_ITEMS_SOURCE,&value);
}

ui_result ui_node_set_selector_dependencies(ui_node* node, const char* const* paths, size_t count)
{
    if (!node || (!paths && count) || (!supports_container_style(node->kind) && !has_content(node->kind)))
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        std::vector<std::string> dependencies;
        for (size_t i = 0; i < count; ++i) {
            if (!paths[i] || !binding_path(paths[i])) return UI_ERROR_INVALID_ARGUMENT;
            dependencies.emplace_back(paths[i]);
        }
        node->selector_dependencies = std::move(dependencies);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

static ui_result replace_item_selector(ui_node* node, ui_item_template_selector selector, void* context,
                                       ui_item_template_selector& current, void*& current_context, bool active)
{
    if (auto status = check(node->owner); status != UI_OK) return status;
    auto previous = std::exchange(current,selector);
    auto previous_context = std::exchange(current_context,context);
    if ((!node->items_source && !node->content_template) || !active) return UI_OK;
    if (!node->content_template) for (auto* row : node->item_panel().children) row->item_selector_dirty = true;
    auto status = refresh_items(*node, node->items_source, false);
    if (status != UI_OK) {
        current = previous;
        current_context = previous_context;
    } else if (node->kind == UI_TREE_VIEW) {
        for (auto& entry : binding_app_nodes(node->owner)) {
            if (entry->kind != UI_TREE_ITEM || !entry->items_source || !entry->expanded || entry->template_owner() != node) continue;
            for (auto* child : entry->children) if (child != entry->tree_header) child->item_selector_dirty = true;
            queue_items_refresh(*entry);
        }
    }
    return status;
}

static ui_result set_cell_selector(ui_node* grid, uint32_t index, ui_item_template_selector selector,
                                   void* context, bool editing)
{
    if (!grid || grid->kind != UI_DATA_GRID || (!selector && context)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(grid->owner); status != UI_OK) return status;
    if (!grid->table || index >= grid->table->columns.size()) return UI_ERROR_INVALID_ARGUMENT;
    auto& column = grid->table->columns[index];
    if (editing) {
        if (column.edit_templates.empty()) return UI_ERROR_INVALID_ARGUMENT;
        // The active editor keeps its visual and pending value until the edit ends.
        return replace_item_selector(grid,selector,context,column.edit_selector,column.edit_context,false);
    }
    if (column.templates.empty()) return UI_ERROR_INVALID_ARGUMENT;
    return replace_item_selector(grid,selector,context,column.selector,column.selector_context,true);
}

ui_result ui_data_grid_set_cell_template_selector(ui_node* grid, uint32_t column, ui_item_template_selector selector, void* context)
{
    return set_cell_selector(grid,column,selector,context,false);
}

ui_result ui_data_grid_set_cell_editing_template_selector(ui_node* grid, uint32_t column, ui_item_template_selector selector, void* context)
{
    return set_cell_selector(grid,column,selector,context,true);
}

static ui_result set_selection_selector(ui_node* node, ui_item_template_selector selector, void* context)
{
    if (!selector && context) return UI_ERROR_INVALID_ARGUMENT;
    if (!node->selection_templates || node->selection_templates->cases.empty())
        return selector ? UI_ERROR_INVALID_ARGUMENT : check(node->owner);
    auto& slots = *node->selection_templates;
    return replace_item_selector(node,selector,context,slots.selector,slots.context,true);
}

ui_result ui_node_set_selection_box_item_template_selector(ui_node* node, ui_item_template_selector selector, void* context)
{
    if (!node || node->kind != UI_COMBO_BOX) return UI_ERROR_INVALID_ARGUMENT;
    return set_selection_selector(node,selector,context);
}

ui_result ui_node_set_content_template_selector(ui_node* node, ui_item_template_selector selector, void* context)
{
    if (node && tab_host(node->kind)) return set_selection_selector(node,selector,context);
    if (!node || !has_content(node->kind) || (!selector && context) || (selector && node->item_templates_by_label.empty()))
        return UI_ERROR_INVALID_ARGUMENT;
    return replace_item_selector(node,selector,context,node->item_selector,node->item_selector_context,
                                 !node->item_templates_by_label.empty());
}

ui_result ui_node_set_item_container_style_selector(ui_node* node, ui_item_container_style_selector selector, void* context)
{
    if (!node || !supports_container_style(node->kind) || (!selector && context)) return UI_ERROR_INVALID_ARGUMENT;
    if (!node->container_styles) return selector ? UI_ERROR_INVALID_ARGUMENT : check(node->owner);
    auto& styles = *node->container_styles;
    return replace_item_selector(node,selector,context,styles.selector,styles.context,true);
}

ui_result ui_node_set_item_template_selector(ui_node* node, ui_item_template_selector selector, void* context)
{
    if (!node || !supports_item_selector(node->kind) || (!selector && context))
        return UI_ERROR_INVALID_ARGUMENT;
    return replace_item_selector(node,selector,context,node->item_selector,node->item_selector_context,
                                 !node->item_templates_by_label.empty());
}

ui_result ui_node_set_item_template(ui_node* node,const char* label,const char* xml,size_t size)
{
    if (!node || !supports_item_selector(node->kind) || (!xml && size))
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check(node->owner); status!=UI_OK) return status;
    try {
        std::shared_ptr<const fleck::Element> visual;
        if (xml) {
            fleck::Page page;
            ui_fleck_diagnostic diagnostic{};
            if (!fleck::parse(std::string_view(xml,size),page,diagnostic) || page.document_kind!="Window")
                return UI_ERROR_INVALID_ARGUMENT;
            components::expand(node->owner->component_registry,page.root);
            visual=std::make_shared<fleck::Element>(std::move(page.root));
        }
        auto templates=node->item_templates_by_label;
        if (label) {
            const auto key=utf8_text::decode(label);
            if (visual) templates[key]=visual;
            else templates.erase(key);
        }
        node->item_templates_by_label.swap(templates);
        if (!label) node->item_template.swap(visual);
        if (!node->items_source) return UI_OK;
        auto previous=std::exchange(node->realized_source_id,0);
        auto status=refresh_items(*node,node->items_source,false);
        if (status!=UI_OK) {
            node->realized_source_id=previous;
            node->item_templates_by_label.swap(templates);
            if (!label) node->item_template.swap(visual);
        }
        return status;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::exception&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result ui_node_get_item_identity(ui_node* node, uint64_t* identity)
{
    if (!node || !identity) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    *identity = node->collection_item_id;
    return UI_OK;
}

ui_result ui_node_set_items(ui_node* node, const char* const* labels, uint32_t count)
{
    if (!node || (count && !labels) || (node->kind != UI_ITEMS_CONTROL &&
        node->kind != UI_LIST_VIEW && node->kind != UI_COMBO_BOX)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    auto* app = node->owner;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    SessionScope scope(*app, node->window_owner);
    auto& destination = node->item_panel();
    if (app->changing_tree || node->is_items_presenter || node->items_source || node->items_refresh_pending || !destination.children.empty() || app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    if (count > app->nodes.max_size() - app->nodes.size() || count > destination.children.max_size()) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
    try {
        std::vector<std::unique_ptr<ui_node>> items;
        items.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            auto child = std::make_unique<ui_node>();
            child->debug_id = devtools::next_id(app);
            child->owner = app;
            child->window_owner = node->window_owner;
            child->set_kind(item_container_kind(node->kind));
            child->parent = &destination;
            if (node->items_presenter) child->content_owner = node;
            if (const auto status = ui_node_set_text(child.get(), labels[i]); status != UI_OK) {
                return status;
            }
            items.push_back(std::move(child));
        }
        app->nodes.reserve(app->nodes.size() + count);
        destination.children.reserve(count);
        for (auto& child : items) {
            destination.children.push_back(child.get());
            app->nodes.push_back(std::move(child));
        }
        binding_app_dirty(app);
        return UI_OK;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_node_set_brush(ui_node* node,ui_brush_target target,const ui_brush_desc* brush)
{
    if (!node || target<UI_BRUSH_BACKGROUND || target>UI_BRUSH_OPACITY_MASK ||
        (target!=UI_BRUSH_OPACITY_MASK && node->kind!=UI_BORDER && !drawing::shape_kind(node->kind))) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check(node->owner); status!=UI_OK) return status;
    try {
        std::shared_ptr<const drawing::Brush> next;
        if (brush) {
            auto copy=drawing::Brush::copy(*brush);
            if (!copy) return UI_ERROR_INVALID_ARGUMENT;
            next=std::make_shared<drawing::Brush>(std::move(*copy));
        }
        if (!node->applying_property && drawing::shape_kind(node->kind) && target != UI_BRUSH_OPACITY_MASK) {
            const auto property = target == UI_BRUSH_BACKGROUND ? UI_PROPERTY_FILL : UI_PROPERTY_STROKE;
            if (!brush) return ui_node_clear_property(node,property);
            if (brush->kind == UI_BRUSH_SOLID) {
                ui_binding_value color{}; color.kind=UI_VALUE_COLOR; color.integer=brush->color.argb;
                return ui_node_set_property(node,property,&color);
            }
            if (auto status = ui_node_clear_property(node,property); status != UI_OK) return status;
            properties::written(*node,property);
        }
        node->brushes[target]=std::move(next);
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_dialog_set_overlay_opacity(ui_node* node, double opacity) {
    if (!node || node->kind!=UI_DIALOG || !(opacity>=0 && opacity<=1)) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status=check(node->owner); status!=UI_OK) return status;
    if (!node->applying_property) {
        ui_binding_value v{}; v.kind=UI_VALUE_DOUBLE; v.number=opacity;
        return ui_node_set_property(node,UI_PROPERTY_OVERLAY_OPACITY,&v);
    }
    node->overlay_opacity=opacity;
    binding_app_dirty(node->owner);
    return UI_OK;
}
ui_result ui_info_bar_set_severity(ui_node* node, ui_info_severity severity) {
    if (!node || node->kind!=UI_INFO_BAR || unsigned(severity)>UI_INFO_ERROR) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status=check(node->owner); status!=UI_OK) return status;
    if (!node->applying_property) {
        ui_binding_value v{}; v.kind=UI_VALUE_ENUM; v.integer=severity;
        return ui_node_set_property(node,UI_PROPERTY_SEVERITY,&v);
    }
    node->severity=severity;
    binding_app_dirty(node->owner);
    return UI_OK;
}
ui_result ui_line_set_coordinate(ui_node* node, ui_line_coordinate coordinate, double value) {
    if (!node || node->kind!=UI_LINE || unsigned(coordinate)>UI_LINE_Y2 || !(std::abs(value)<=1000000))
        return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status=check(node->owner); status!=UI_OK) return status;
    if (!node->applying_property) {
        ui_binding_value v{}; v.kind=UI_VALUE_DOUBLE; v.number=value;
        return ui_node_set_property(node,ui_property(UI_PROPERTY_X1+unsigned(coordinate)),&v);
    }
    node->line_coordinates[coordinate]=value;
    invalidate_layout(*node,UI_PROPERTY_AFFECTS_MEASURE);
    binding_app_dirty(node->owner);
    return UI_OK;
}
ui_result ui_path_set_data(ui_node* node,const char* data) {
    if (!node || node->kind!=UI_PATH || !data) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status=check(node->owner); status!=UI_OK) return status;
    try {
        if (!node->applying_property) {
            ui_binding_value v{}; v.kind=UI_VALUE_STRING; v.string=data;
            return ui_node_set_property(node,UI_PROPERTY_DATA,&v);
        }
        auto path=drawing::parse_path(data);
        if (!path) return UI_ERROR_INVALID_ARGUMENT;
        node->geometry=std::make_shared<drawing::Geometry>(std::move(*path));
        invalidate_layout(*node,UI_PROPERTY_AFFECTS_MEASURE);
        binding_app_dirty(node->owner); return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_shape_set_stroke_thickness(ui_node* node,double thickness) {
    if (!node || !drawing::shape_kind(node->kind) || !(thickness>=0 && thickness<=4096)) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status=check(node->owner); status!=UI_OK) return status;
    if (!node->applying_property) {
        ui_binding_value v{}; v.kind=UI_VALUE_DOUBLE; v.number=thickness;
        return ui_node_set_property(node,UI_PROPERTY_STROKE_THICKNESS,&v);
    }
    node->stroke_thickness=thickness;
    invalidate_layout(*node,UI_PROPERTY_AFFECTS_MEASURE); binding_app_dirty(node->owner); return UI_OK;
}
ui_result ui_node_set_effect(ui_node* node,const ui_effect_desc* effect)
{
    if (!node || (effect && !drawing::valid_effect(*effect))) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check(node->owner); status!=UI_OK) return status;
    node->effect=effect ? *effect : ui_effect_desc{};
    binding_app_dirty(node->owner);
    return UI_OK;
}

const GalleryImage& resolved_icon_image(const ui_node& node)
{
    static const GalleryImage missing;
    if (!node.owner) return missing;
    const auto found = node.owner->image_resources.find(node.icon_name);
    return found == node.owner->image_resources.end() ? missing : found->second;
}

const GalleryImage& resolved_image(const ui_node& node)
{
    if (node.image_source.empty()) { return node.image; }
    const auto found = node.owner->image_resources.find(node.image_source);
    static const GalleryImage missing;
    return found == node.owner->image_resources.end() ? missing : found->second;
}

ui_result ui_app_register_image_rgba(ui_app* app, const char* key, const uint8_t* rgba, uint32_t width, uint32_t height)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!key || !*key || std::string_view(key).size() > 1024 || !rgba ||
        !resource_limits::dimensions(width,height,resource_limits::image_axis)) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        (void)utf8_text::decode(key);
        GalleryImage image;
        image.rgb.assign(rgba, rgba + size_t(width) * height * 4);
        image.width = width;
        image.height = height;
        image.channels = 4;
        app->image_resources.insert_or_assign(key, std::move(image));
        binding_app_dirty(app);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}

static ui_result set_image_pixels(ui_node* node, const uint8_t* rgb, uint32_t width, uint32_t height, unsigned channels)
{
    if (!node || (node->kind != UI_IMAGE && node->kind != UI_ICON) ||
        !rgb || !resource_limits::dimensions(width,height,resource_limits::image_axis)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    try {
        GalleryImage replacement;
        replacement.rgb.assign(rgb, rgb + width * height * channels);
        if (node->kind == UI_ICON && !node->icon_name.empty()) {
            ui_binding_value clear{};
            clear.kind = UI_VALUE_STRING;
            clear.string = "";
            if (auto status = ui_node_set_property(node, UI_PROPERTY_SOURCE, &clear); status != UI_OK) return status;
        }
        node->image.rgb.swap(replacement.rgb);
        node->image.channels = channels;
        node->image.width = width;
        node->image.height = height;
        binding_app_dirty(node->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_node_set_render_transform(ui_node* node, ui_matrix matrix, ui_point origin) {
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    for (double value : {matrix.m11,matrix.m12,matrix.m21,matrix.m22,matrix.offset_x,matrix.offset_y,origin.x,origin.y})
        if (!std::isfinite(value)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    const double coefficients[] = {matrix.m11,matrix.m12,matrix.m21,matrix.m22,matrix.offset_x,matrix.offset_y};
    const double point[] = {origin.x,origin.y};
    ui_binding_value value{};
    value.kind = UI_VALUE_MATRIX; value.geometry = coefficients;
    if (const auto status = ui_node_set_property(node,UI_PROPERTY_RENDER_TRANSFORM,&value); status != UI_OK) return status;
    value.kind = UI_VALUE_POINT; value.geometry = point;
    return ui_node_set_property(node,UI_PROPERTY_RENDER_TRANSFORM_ORIGIN,&value);
}
// Coordinates describe the last arrangement. The active session may belong
// to another window, or the host may have queued a DPI change since layout.
static double node_layout_scale(const ui_node& node) {
    const auto dpi = node.layout_cache.inputs.dpi;
    return (dpi ? dpi : node.owner->dpi) / 96.;
}

ui_result ui_node_to_window(ui_node* node, ui_point local, ui_point* window) {
    if (!node || !window || !std::isfinite(local.x) || !std::isfinite(local.y)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    const double s = node_layout_scale(*node);
    auto box = node->layout_cache.arranged;
    auto p = affine::map(node->world_transform,box.left+local.x*s,box.top+local.y*s);
    *window = {p.x/s,p.y/s}; return UI_OK;
}
ui_result ui_node_from_window(ui_node* node, ui_point window, ui_point* local) {
    if (!node || !local || !std::isfinite(window.x) || !std::isfinite(window.y)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    const auto inverse = affine::inverse(node->world_transform);
    if (!inverse) return UI_ERROR_INVALID_STATE;
    const double s = node_layout_scale(*node);
    auto p = affine::map(*inverse,window.x*s,window.y*s);
    auto box = node->layout_cache.arranged;
    *local = {(p.x-box.left)/s,(p.y-box.top)/s}; return UI_OK;
}

ui_result ui_node_set_stretch(ui_node* node, ui_stretch stretch) {
    if (!node || (node->kind != UI_IMAGE && node->kind != UI_ICON && node->kind != UI_VIEWBOX) ||
        stretch < UI_STRETCH_NONE || stretch > UI_STRETCH_UNIFORM_TO_FILL) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    node->stretch = stretch;
    invalidate_layout(*node,UI_PROPERTY_AFFECTS_MEASURE);
    binding_app_dirty(node->owner);
    return UI_OK;
}
ui_result ui_node_set_image_rgba(ui_node* node, const uint8_t* rgba, uint32_t width, uint32_t height) {
    return set_image_pixels(node,rgba,width,height,4);
}

ui_result ui_node_set_image(ui_node* node, const uint8_t* rgb, uint32_t width, uint32_t height) {
    return set_image_pixels(node,rgb,width,height,3);
}
namespace {
bool indexed(ui_node_kind kind)
{
    return devtools::indexed(kind);
}

bool has_value(ui_node_kind kind)
{
    return devtools::has_value(kind);
}
}

ui_result ui_node_set_value(ui_node* node, uint32_t value)
{
    if (node && !node->applying_property) { ui_binding_value v{}; v.kind = UI_VALUE_INT; v.integer = value; return ui_node_set_property(node, UI_PROPERTY_VALUE, &v); }
    if (!node || !has_value(node->kind) ||
        (indexed(node->kind) ? value >= std::max<size_t>(1,node->item_count())
            : devtools::range_control(node->kind) ? value < node->minimum || value > node->maximum
            : value > devtools::value_maximum(node->kind))) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    if (node->kind == UI_RADIO_BUTTON && value && node->parent) {
        ui_app::clear_radio_peers(*node, false);
    }
    binding_detach(*node, UI_PROPERTY_VALUE);
    properties::written(*node, UI_PROPERTY_VALUE);
    const bool changed = node->value != value;
    node->value = value;
    if (changed && node->kind == UI_DIALOG) ++node->owner->dialog_revision;
    if (node->items_source && indexed(node->kind) && node->item_count()) {
        node->selection_cleared = false;
        node->pending_selection_model.reset();
        const auto source = node->table ? node->table->source_index(value) : value;
        if (source >= node->items_source->collection->items.size()) return UI_ERROR_INVALID_STATE;
        const auto id = node->items_source->collection->items[source].identity;
        if (node->table && !node->table->multiple) {
            if (auto status = ui_data_grid_set_selected_items(node, &id, 1); status != UI_OK) return status;
        } else node->selected_identity = id;
        if (auto status=binding_sync_currency(*node,true);status!=UI_OK) return status;
        if (changed && (node->kind == UI_COMBO_BOX || node->selection_templates)) queue_items_refresh(*node);
    }
    if (node->kind == UI_TREE_ITEM) {
        node->expanded = value != 0;
        if (node->items_source) queue_items_refresh(*node);
    }
    binding_app_dirty(node->owner);
    if (changed && node->component && fleck::range_template(node->kind))
        binding_app_error(node->owner, ui_model_notify_property_changed(node->component->properties.get(), "Value"));
    return UI_OK;
}

ui_result ui_node_get_value(ui_node* node, uint32_t* value)
{
    if (!node || !value || !has_value(node->kind)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    *value = node->kind == UI_SLIDER
        ? static_cast<uint32_t>(std::clamp(std::round(node->slider_value), 0., double(UINT32_MAX))) : node->value;
    return UI_OK;
}

ui_result ui_node_set_input_binding(ui_node* node,unsigned key,unsigned modifiers,const char* command_name)
{
    return ui_node_set_key_binding(node,key,modifiers,UI_EVENT_BUBBLE,command_name);
}

ui_result ui_node_set_key_binding(ui_node* node,unsigned key,unsigned modifiers,ui_event_phase phase,const char* command_name)
{
    if (phase < UI_EVENT_PREVIEW || phase > UI_EVENT_BUBBLE) return UI_ERROR_INVALID_ARGUMENT;
    if (!node || !fleck::valid_gesture(key,modifiers) || (command_name && !fleck::valid_binding_name(command_name)))
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        unsigned gesture = fleck::gesture_code(key,modifiers,phase);
        if (command_name) node->input_bindings.insert_or_assign(gesture,ui_node::InputBinding{command_name, true});
        else node->input_bindings.erase(gesture);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_set_routed_command(ui_node* node, const char* name)
{
    if (!node || !devtools::attribute_allowed(node->kind,"Command") || (name && !fleck::valid_binding_name(name))) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        node->routed_command = name ? name : "";
        node->local_routed_command = name != nullptr;
        node->refresh_command();
        return UI_OK;
    }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_set_command_binding(ui_node* node, const char* name, ui_command* command)
{
    if (!node || !name || !fleck::valid_binding_name(name) || (command && command->owner != node->owner))
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    if (command && node->owner->component_registry.retiring == command) return UI_ERROR_INVALID_STATE;
    try {
        if (command) node->command_bindings.insert_or_assign(name,command);
        else node->command_bindings.erase(name);
        for (const auto& source : node->owner->nodes)
            if (source->routed_command == name) source->refresh_command();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_set_drop_handler(ui_node* node,uint32_t kinds,ui_drop_handler handler,void* context)
{
    if (!node || (kinds & ~(UI_DROP_TEXT|UI_DROP_FILES|UI_DROP_OBJECT)) || (handler && !kinds)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check(node->owner);status!=UI_OK) return status;
    if (handler && (!node->owner->track_drop_targets || !node->drop_handler)) {
        node->owner->track_drop_targets=true;
        binding_app_dirty(node->owner);
    }
    node->drop_handler=handler;
    node->drop_context=handler ? context : nullptr;
    node->drop_kinds=handler ? kinds : 0;
    return UI_OK;
}

ui_result ui_node_set_drag_feedback_handler(ui_node* node, uint32_t kinds, ui_drag_feedback_handler handler, void* context)
{
    if (!node || (kinds & ~drop_formats) || (handler && !kinds)) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *node->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    if (app.notifying_drop) return UI_ERROR_INVALID_STATE;
    // End the old subscription while its callback context is still valid.
    SessionScope scope(app,node->window_owner);
    const auto detach = [&](ui_window_context& view) {
        if (view.drop_hover.target == node->debug_id) leave_drop(app,view,false);
    };
    detach(app);
    detach(*app.main_state);
    for (const auto& [id,window] : app.dock_windows) { (void)id; detach(*window); }
    node->drag_feedback = handler;
    node->feedback_context = handler ? context : nullptr;
    node->feedback_kinds = handler ? kinds : 0;
    if (handler) app.track_drop_targets = true;
    binding_app_dirty(&app);
    return UI_OK;
}

ui_result ui_node_start_drag(ui_node* node,const ui_drop_data* data)
{
    if(!node || !data) return UI_ERROR_INVALID_ARGUMENT;
    auto* app=node->owner;
    if (auto status=check(app);status!=UI_OK) return status;
#ifdef _WIN32
    if(!app->window) return UI_ERROR_UNSUPPORTED;
    if(app->closing || !app->owns_input(node) || !node->accepts_input()) return UI_ERROR_INVALID_STATE;
    struct Restore { bool& flag; bool previous; ~Restore(){flag=previous;} } guard{app->dispatching,std::exchange(app->dispatching,true)};
    if (!ensure_drop_registration(*app)) return UI_ERROR_UNSUPPORTED;
    try {return win_drop::drag(app->window,app,*data);}
    catch (const std::bad_alloc&) {return UI_ERROR_OUT_OF_MEMORY;}
    catch (...) {return UI_ERROR_INVALID_ARGUMENT;}
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}

namespace {
enum class CaptureRequest { acquire, release, query };

ui_result pointer_capture_request(ui_node* node, CaptureRequest request, int* captured = nullptr)
{
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *node->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    SessionScope session(app, node->window_owner);
    // Input can live in a detached Dock window of this session. In particular
    // a query or release must still find a node that is being removed.
    const auto visit = [&]() -> std::optional<ui_result> {
        if (request == CaptureRequest::acquire) {
            if (!app.owns_input(node)) return {};
            return app.capture_pointer(node);
        }
        if (app.captured_control != node) return {};
        if (request == CaptureRequest::release) app.release_pointer(false);
        else *captured = 1;
        return UI_OK;
    };
    if (auto status = visit()) return *status;
    if (app.current != app.main_state.get()) {
        WindowScope view(app, app.main_state.get());
        if (auto status = visit()) return *status;
    }
    for (auto& [id, window] : app.dock_windows) {
        (void)id;
        if (window.get() == app.current) continue;
        WindowScope view(app, window.get());
        if (auto status = visit()) return *status;
    }
    return request == CaptureRequest::acquire ? UI_ERROR_INVALID_STATE : UI_OK;
}
}

ui_result ui_node_capture_pointer(ui_node* node)
{
    return pointer_capture_request(node, CaptureRequest::acquire);
}

ui_result ui_node_release_pointer(ui_node* node)
{
    return pointer_capture_request(node, CaptureRequest::release);
}

ui_result ui_node_has_pointer_capture(ui_node* node, int* captured)
{
    if (!captured) return UI_ERROR_INVALID_ARGUMENT;
    *captured = 0;
    return pointer_capture_request(node, CaptureRequest::query, captured);
}

ui_result ui_node_set_pointer_handler(ui_node* node, ui_pointer_action action, ui_event_phase phase, ui_pointer_handler handler, void* context)
{
    if (!node || action < UI_POINTER_DOWN || action > UI_POINTER_CAPTURE_LOST || phase < UI_EVENT_PREVIEW || phase > UI_EVENT_BUBBLE)
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        if (handler) node->pointer_handlers.insert_or_assign({action,phase},ui_node::PointerHandler{handler,context});
        else node->pointer_handlers.erase({action,phase});
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_set_key_handler(ui_node* node, ui_event_phase phase, ui_key_handler handler, void* context)
{
    if (!node || phase < UI_EVENT_PREVIEW || phase > UI_EVENT_BUBBLE) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        if (handler && !node->input_handlers) node->input_handlers = std::make_unique<ui_node::InputHandlers>();
        if (node->input_handlers) node->input_handlers->keys[phase] = {handler, context};
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_set_focus_handler(ui_node* node, ui_focus_action action, ui_event_phase phase,
                                    ui_focus_handler handler, void* context)
{
    if (!node || action < UI_FOCUS_GAINED || action > UI_FOCUS_LOST ||
        phase < UI_EVENT_PREVIEW || phase > UI_EVENT_BUBBLE) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    try {
        if (handler && !node->input_handlers) node->input_handlers = std::make_unique<ui_node::InputHandlers>();
        if (node->input_handlers) node->input_handlers->focus[action][phase] = {handler, context};
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_node_has_focus(const ui_node* node, uint32_t* focused)
{
    if (!node || !focused) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    *focused = binding_node_focused(node);
    return UI_OK;
}

ui_result ui_node_set_activation_handler(ui_node* node, ui_event_phase phase, ui_activation_handler handler, void* context)
{
    if (!node || phase < UI_EVENT_PREVIEW || phase > UI_EVENT_BUBBLE) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(node->owner); status != UI_OK) return status;
    node->activation_handlers[phase] = {handler,context};
    return UI_OK;
}

ui_result ui_node_set_action(ui_node* node, ui_node_action action, void* context)
{
    return ui_node_set_action_with_concurrency(node, action, context, UI_ACTION_SINGLE_FLIGHT);
}

ui_result ui_node_set_action_with_concurrency(ui_node* node, ui_node_action action, void* context,
                                             ui_action_concurrency concurrency)
{
    if (concurrency != UI_ACTION_SINGLE_FLIGHT && concurrency != UI_ACTION_ALLOW_OVERLAP) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (!node || (!is_interactive(node->kind) && !indexed(node->kind))) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    binding_detach(*node, UI_PROPERTY_COMMAND);
    properties::written(*node, UI_PROPERTY_COMMAND);
    const bool was_busy = node->action_busy();
    node->action_concurrency = concurrency;
    node->action = action;
    node->context = context;
    node->command = nullptr;
    node->refresh_command();
    properties::capture(*node, UI_PROPERTY_COMMAND);
    if (was_busy != node->action_busy()) { binding_app_dirty(node->owner); }
    return UI_OK;
}

ui_result ui_node_defer_action(ui_node* node)
{
    if (!node) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    auto* app = node->owner;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    auto* dispatch = app->current_action;
    if (!dispatch || dispatch->node != node || dispatch->deferred) {
        return UI_ERROR_INVALID_STATE;
    }
    dispatch->deferred = true;
    ++node->deferred_actions;
    return UI_OK;
}

ui_result ui_node_complete_action(ui_node* node)
{
    if (!node) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    if (!node->deferred_actions) {
        return UI_ERROR_INVALID_STATE;
    }
    --node->deferred_actions;
    binding_app_dirty(node->owner);
    return UI_OK;
}

ui_result ui_text_source_create(ui_app* app, const char* utf8, ui_text_source** out_source)
{
    if (!out_source) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    *out_source = nullptr;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (!utf8) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    try {
        auto source = std::make_unique<ui_text_source>();
        source->owner = app;
        source->value = decode_ui_text(utf8);
        app->sources.push_back(std::move(source));
        *out_source = app->sources.back().get();
        return UI_OK;
    } catch (const std::range_error&) {
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_text_source_set(ui_text_source* source, const char* utf8)
{
    if (!source || !utf8) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    auto* app = source->owner;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    for (const auto& [model, path] : source->property_observers) {
        (void)path;
    }
    try {
        auto text = decode_ui_text(utf8);
        if (text.find_first_of(L"\r\n") != std::wstring::npos &&
            std::any_of(app->nodes.begin(), app->nodes.end(), [&](const auto& node) {
                if (!is_editor(node->kind) || node->accepts_return) { return false; }
                if (node->text_source == source) { return true; }
                return std::any_of(node->bindings.begin(), node->bindings.end(), [&](const auto& binding) {
                    return binding.property == UI_PROPERTY_TEXT && std::any_of(source->property_observers.begin(), source->property_observers.end(), [&](const auto& observer) {
                        return binding.model == observer.first && binding.path == observer.second;
                    });
                });
            })) {
            return UI_ERROR_INVALID_ARGUMENT;
        }
        app->update_text_source(*source, text);
        return UI_OK;
    } catch (const std::range_error&) {
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_text_source_destroy(ui_text_source* source)
{
    if (!source) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    auto* app = source->owner;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    for (const auto& [model, path] : source->property_observers) {
        (void)path;
        if (model->callbacks || model->notifying) { return UI_ERROR_INVALID_STATE; }
    }
    for (const auto& [model, path] : source->property_observers) {
        for (auto& node : app->nodes) { std::erase_if(node->bindings, [&](const auto& b) { return b.model == model && b.path == path; }); }
        for (auto& adapter : model->adapters) { if (adapter->source == source) { adapter->source = nullptr; } }
        model->properties.erase(path);
    }
    for (const auto& node : app->nodes) {
        if (node->text_source == source) {
            node->text_source = nullptr;
            binding_app_dirty(app);
        }
    }
    std::erase_if(app->sources, [&](const auto& item) { return item.get() == source; });
    return UI_OK;
}

ui_result ui_node_bind_text(ui_node* node, ui_text_source* source, ui_binding_mode mode)
{
    if (!node || (source && source->owner != node->owner) ||
        (mode != UI_BIND_ONE_WAY && mode != UI_BIND_ONE_TIME && mode != UI_BIND_TWO_WAY)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    auto* app = node->owner;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    SessionScope scope(*app, node->window_owner);
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    if (mode == UI_BIND_ONE_WAY) {
        if (node->kind != UI_TEXT_BLOCK) {
            return UI_ERROR_INVALID_ARGUMENT;
        }
        binding_detach(*node, UI_PROPERTY_TEXT);
        properties::written(*node, UI_PROPERTY_TEXT);
        if (source) {
            node->text.clear();
        }
        if (node->text_source != source) {
            node->text_source = source;
            binding_app_dirty(app);
        }
        properties::capture(*node, UI_PROPERTY_TEXT);
        return UI_OK;
    }
    if (mode == UI_BIND_ONE_TIME) {
        if (!source || !accepts_text(node->kind) || !valid_node_text(*node, source->value)) {
            return UI_ERROR_INVALID_ARGUMENT;
        }
        try {
            app->replace_node_text(*node, source->value);
            binding_detach(*node, UI_PROPERTY_TEXT);
            properties::written(*node, UI_PROPERTY_TEXT);
            node->text_source = nullptr;
            properties::capture(*node, UI_PROPERTY_TEXT);
            return UI_OK;
        } catch (const std::bad_alloc&) {
            return UI_ERROR_OUT_OF_MEMORY;
        }
    }
    if (!is_editor(node->kind)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (!source) {
        binding_detach(*node, UI_PROPERTY_TEXT);
        properties::written(*node, UI_PROPERTY_TEXT);
        node->text_source = nullptr;
        properties::capture(*node, UI_PROPERTY_TEXT);
        return UI_OK;
    }
    if (!valid_node_text(*node, source->value)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (node->text_source == source) {
        return UI_OK;
    }
    try {
        app->replace_node_text(*node, source->value);
        binding_detach(*node, UI_PROPERTY_TEXT);
        properties::written(*node, UI_PROPERTY_TEXT);
        node->text_source = source;
        properties::capture(*node, UI_PROPERTY_TEXT);
        return UI_OK;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_command_create(ui_app* app, ui_node_action action, void* context, ui_command** out_command)
{
    if (!out_command) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    *out_command = nullptr;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (!action) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    // A snapshot or a button action can insert a row with its own commands.
    // Destruction is still deferred until after the dispatcher returns.
    if (app->closing || app->stopping || (app->dispatching && !app->in_post && !app->current_action)) {
        return UI_ERROR_INVALID_STATE;
    }
    try {
        app->commands.push_back(std::make_unique<ui_command>(ui_command{app, action, context}));
        *out_command = app->commands.back().get();
        return UI_OK;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_command_set_task_adapter(ui_command* command, uint32_t enabled)
{
    if (!command || enabled > 1 || command->asynchronous()) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(command->owner); status != UI_OK) return status;
    command->task_adapter = enabled != 0;
    return UI_OK;
}

ui_result ui_command_notify_can_execute_changed(ui_command* command)
{
    if (!command) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(command->owner); status != UI_OK) return status;
    for (const auto& node : command->owner->nodes)
        if (node->command == command || !node->routed_command.empty()) node->refresh_command(command);
    return UI_OK;
}

ui_result ui_command_set_can_execute(ui_command* command, ui_can_execute query, void* context)
{
    if (!command) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(command->owner); status != UI_OK) return status;
    command->query = query;
    command->query_context = context;
    return ui_command_notify_can_execute_changed(command);
}

ui_result ui_command_destroy(ui_command* command)
{
    if (!command) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    auto* app = command->owner;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (app->dispatching || app->component_registry.retiring) { return UI_ERROR_INVALID_STATE; }
    for (const auto& model : app->models) { if (model->callbacks || model->notifying) { return UI_ERROR_INVALID_STATE; } }
    components::ReferenceRelease release(app->component_registry, command);
    async_command_dispose(*command);
    for (auto& model : app->models) {
        for (auto& adapter : model->adapters) { if (adapter->command == command) { adapter->command = nullptr; } }
    }
    for (const auto& node : app->nodes)
        std::erase_if(node->command_bindings,[&](const auto& entry){ return entry.second == command; });
    for (const auto& node : app->nodes) {
        if (node->command == command) {
            node->command = nullptr;
            node->refresh_command();
        } else if (!node->routed_command.empty()) node->refresh_command();
    }
    components::clear_reference(app, UI_VALUE_COMMAND, command);
    std::erase_if(app->commands, [&](const auto& item) { return item.get() == command; });
    return UI_OK;
}

ui_result ui_node_bind_command(ui_node* node, ui_command* command)
{
    if (node && !node->applying_property) { ui_binding_value v{}; v.kind = UI_VALUE_COMMAND; v.command = command; return ui_node_set_property(node, UI_PROPERTY_COMMAND, &v); }
    if (!node || (!is_interactive(node->kind) && !indexed(node->kind)) ||
        (command && command->owner != node->owner)) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (const auto status = check(node->owner); status != UI_OK) {
        return status;
    }
    if (node->owner->closing && command && !binding_releasing_model()) {
        return UI_ERROR_INVALID_STATE;
    }
    if (command && ((node->command_mode == UI_COMMAND_ASYNC && !command->asynchronous() && !command->task_adapter) ||
        (node->command_mode == UI_COMMAND_SYNC && command->asynchronous()))) { return UI_ERROR_INVALID_ARGUMENT; }
    binding_detach(*node, UI_PROPERTY_COMMAND);
    properties::written(*node, UI_PROPERTY_COMMAND);
    const bool was_busy = node->action_busy();
    if (command) {
        node->action = nullptr;
        node->context = nullptr;
    }
    node->command = command;
    node->refresh_command();
    if (command) {
        node->action_concurrency = UI_ACTION_SINGLE_FLIGHT;
    }
    if (was_busy != node->action_busy()) { binding_app_dirty(node->owner); }
    return UI_OK;
}

ui_result ui_theme_init(ui_theme* theme, uint32_t dark, uint32_t compact)
{
    if (!theme || dark > 1 || compact > 1) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    *theme = builtin_palette(UI_BUILTIN_SUNFLECK_LITE, dark != 0, compact != 0);
    return UI_OK;
}

static ui_result apply_theme_palette(ui_app* app, const ui_theme* theme)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (!theme || theme->struct_size < sizeof(ui_theme) || theme->gap > 64 ||
        theme->control_height < 16 || theme->control_height > 128 ||
        theme->window_padding > 64 || theme->gallery_gap > 64 ||
        std::any_of(std::begin(theme->colors), std::end(theme->colors),
                    [](uint32_t rgb) { return rgb > 0xffffff; })) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    const auto& previous = app->gallery_style;
    if (!std::equal(std::begin(theme->colors), std::end(theme->colors), std::begin(previous.colors)) ||
        theme->gap != previous.gap || theme->control_height != previous.control_height ||
        theme->window_padding != previous.window_padding || theme->gallery_gap != previous.gallery_gap) {
        app->gallery_style = *theme;
        app->gallery_style.struct_size = sizeof(ui_theme);
#if defined(SUNFLECK_X11)
        if (app->display && app->window) {
            XSetWindowBackground(app->display, app->window, app->x11_background());
            XFlush(app->display);
        }
#endif
        app->dirty = true;
    }
    return UI_OK;
}

ui_result ui_app_set_theme(ui_app* app, const ui_theme* theme)
{
    const auto status = apply_theme_palette(app, theme);
    const auto shape = builtin_themes[UI_BUILTIN_SUNFLECK_LITE].shape;
    if (status == UI_OK && app->theme_shape != shape) {
        app->theme_shape = shape;
        app->dirty = true;
    }
    if (status == UI_OK) {
        const bool custom = !app->theme_resource.colors.empty() || !app->theme_resource.metrics.empty() || !app->theme_resource.templates.empty() || !app->theme_resource.skin.empty();
        app->theme_resource = {}; app->theme_resource.palette = *theme; app->theme_resource.shape = shape;
        if (app->dirty || custom) { dock_app_dirty(app); }
    }
    return status;
}

ui_result ui_app_set_corner_mode(ui_app* app, ui_corner_mode mode)
{
    if (auto status = check(app); status != UI_OK) return status;
    if (mode < UI_CORNER_INHERIT || mode > UI_CORNER_ADAPTIVE) return UI_ERROR_INVALID_ARGUMENT;
    if (app->corner_mode != mode) {
        app->corner_mode = mode;
        dock_app_dirty(app);
    }
    return UI_OK;
}

ui_result ui_app_get_corner_mode(const ui_app* app, ui_corner_mode* mode)
{
    if (!mode) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    *mode = app->corner_mode;
    return UI_OK;
}

ui_result ui_app_set_builtin_theme(ui_app* app, ui_builtin_theme theme, uint32_t dark, uint32_t compact)
{
    if (!ui_builtin_theme_name(theme) || dark > 1 || compact > 1) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    const auto palette = builtin_palette(theme, dark != 0, compact != 0);
    const auto status = apply_theme_palette(app, &palette);
    if (status == UI_OK) {
        const auto shape = builtin_themes[theme].shape;
        if (app->theme_shape != shape) {
            app->theme_shape = shape;
            app->dirty = true;
        }
        const bool custom = !app->theme_resource.colors.empty() || !app->theme_resource.metrics.empty() || !app->theme_resource.templates.empty() || !app->theme_resource.skin.empty();
        app->theme_resource = {}; app->theme_resource.palette = palette; app->theme_resource.shape = shape;
        if (app->dirty || custom) { dock_app_dirty(app); }
    }
    return status;
}

ui_result ui_app_set_style(ui_app* app, uint32_t dark, uint32_t compact)
{
    return ui_app_set_builtin_theme(app, UI_BUILTIN_SUNFLECK_LITE, dark, compact);
}

ui_result ui_node_set_theme_color(ui_node* node, ui_theme_color token, uint32_t rgb)
{
    if (!node || token < UI_THEME_BACKGROUND || token >= UI_THEME_COLOR_COUNT || rgb > 0xffffff) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    auto* app = node->owner;
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    const unsigned bit = 1u << token;
    if (!(node->theme_override_mask & bit) || node->theme_overrides[token] != rgb) {
        node->theme_override_mask |= bit;
        node->theme_overrides[token] = rgb;
        app->dirty = true;
    }
    return UI_OK;
}

ui_result ui_app_set_gallery(ui_app* app, uint32_t dark, uint32_t compact)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (dark > 1 || compact > 1) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    if (!app->gallery) {
        app->gallery = true;
        app->dirty = true;
    }
    return ui_app_set_style(app, dark, compact);
}

ui_result ui_app_set_gallery_image(ui_app* app, const uint8_t* rgb, uint32_t width, uint32_t height)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (!rgb || !width || !height || width > 128 || height > 128) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (!app->gallery || app->closing) {
        return UI_ERROR_INVALID_STATE;
    }
    try {
        GalleryImage image;
        image.rgb.assign(rgb, rgb + width * height * 3);
        image.width = width;
        image.height = height;
        app->gallery_image = std::move(image);
        app->dirty = true;
        return UI_OK;
    } catch (const std::bad_alloc&) {
        return UI_ERROR_OUT_OF_MEMORY;
    }
}

ui_result ui_app_create_window(ui_app* app, ui_window** out_window)
{
#ifdef __EMSCRIPTEN__
    (void)app;
    if (out_window) { *out_window = nullptr; }
    return UI_ERROR_UNSUPPORTED;
#endif
    if (!out_window) { return UI_ERROR_INVALID_ARGUMENT; }
    *out_window = nullptr;
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (app->polling || app->dispatching || app->drawing || app->current_action || app->window_callback_depth ||
        (app->workspace && app->workspace->notifying)) { return UI_ERROR_INVALID_STATE; }
    if (app->next_window_id == UINT32_MAX) { return UI_ERROR_OUT_OF_MEMORY; }
    try {
        auto window = std::make_unique<ui_window>();
        window->owner = app;
        window->id = app->next_window_id++;
        window->main_state->application = app;
        window->main_state->session = window.get();
        window->main_state->debug_window_id = window->id;
        auto* handle = window.get();
        app->windows.push_back(std::move(window));
        *out_window = handle;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_app_get_current_window(ui_app* app, ui_window** out_window)
{
    if (!out_window) { return UI_ERROR_INVALID_ARGUMENT; }
    *out_window = nullptr;
    if (const auto status = check(app); status != UI_OK) { return status; }
    *out_window = app->active_session;
    return UI_OK;
}

ui_result ui_window_invoke(ui_window* window, ui_window_callback callback, void* context)
{
    if (!window || !callback) { return UI_ERROR_INVALID_ARGUMENT; }
    auto* app = window->owner;
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (app->polling || app->dispatching || app->drawing || app->current_action || (app->workspace && app->workspace->notifying) ||
        (app->window_callback_depth && app->active_session != window)) { return UI_ERROR_INVALID_STATE; }
    SessionScope scope(*app, window);
    struct CallbackScope { ui_app* app; ~CallbackScope() { --app->window_callback_depth; } } callback_scope{app};
    ++app->window_callback_depth;
    try { return callback(app, context); }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_window_request_close(ui_window* window)
{
    if (!window) return UI_ERROR_INVALID_ARGUMENT;
    auto* app = window->owner;
    if (const auto status = check(app); status != UI_OK) return status;
    if (app->active_session == window || (app->in_post && !app->window_callback_depth)) {
        SessionScope scope(*app, window);
        return ui_app_request_close(app);
    }
    return ui_window_invoke(window, [](ui_app* app, void*) { return ui_app_request_close(app); }, nullptr);
}

ui_result ui_window_set_closing_handler(ui_window* window, ui_window_closing_handler handler, void* context)
{
    if (!window) return UI_ERROR_INVALID_ARGUMENT;
    if (const auto status = check(window->owner); status != UI_OK) return status;
    if (window->deciding_close) return UI_ERROR_INVALID_STATE;
    window->pending_close = 0;
    window->requested_result = UI_DIALOG_PENDING;
    window->closing_handler = handler;
    window->closing_context = handler ? context : nullptr;
    return UI_OK;
}

ui_result ui_window_complete_close(ui_window* window, uint64_t request, ui_close_decision decision)
{
    if (!window || !request || (decision != UI_CLOSE_ALLOW && decision != UI_CLOSE_CANCEL)) return UI_ERROR_INVALID_ARGUMENT;
    auto* app = window->owner;
    if (const auto status = check(app); status != UI_OK) return status;
    if (window->deciding_close || window->pending_close != request) return UI_ERROR_INVALID_STATE;
    // Completion from a posted action can target an inactive window. Only
    // change its main context, without switching the caller's active page.
    auto& target = app->active_session == window ? main_window(*app) : *window->main_state;
    if (!target.opened || target.closing) return UI_ERROR_INVALID_STATE;
    window->pending_close = 0;
    if (decision == UI_CLOSE_CANCEL) window->requested_result = UI_DIALOG_PENDING;
    if (decision == UI_CLOSE_ALLOW) {
        target.closing = true;
        cancel_window_capture(*app, target);
    }
    return UI_OK;
}

ui_result ui_window_get_id(ui_window* window, uint32_t* id)
{
    if (!window || !id) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = check(window->owner); status != UI_OK) { return status; }
    *id = window->id;
    return UI_OK;
}

ui_result ui_app_request_close(ui_app* app)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    WindowScope scope(*app, app->main_state.get());
    if (!app->opened || app->active_session->modal_child) {
        return UI_ERROR_INVALID_STATE;
    }
    app->request_close(UI_CLOSE_PROGRAMMATIC);
    return UI_OK;
}

void ui_app_destroy(ui_app* app)
{
    if (check(app) != UI_OK || app->dispatching || app->polling || app->window_callback_depth || app->current_action || app->drawing || (app->workspace && app->workspace->notifying)) {
        return;
    }
    for (const auto& model : app->models) { if (model->callbacks || model->notifying) { return; } }
    app->component_registry.shutting_down = true;
    async_app_shutdown(app);
    release_pending_models(app);
    for (auto& command : app->commands) { async_command_dispose(*command); }
    for_each_session(*app, [&] {
        for (auto& [id, window] : app->dock_windows) { (void)id; WindowScope scope(*app, window.get()); app->close_window(); }
        app->close_window();
#ifdef _WIN32
        if (app->dock_overlay) { DestroyWindow(app->dock_overlay); app->dock_overlay = nullptr; }
#elif defined(SUNFLECK_X11)
        clear_drag_overlay(*app);
#endif
    });
    for (const auto& item : app->posted) { if (item.release) { item.release(item.context); } }
    for (auto& node : app->nodes) { components::shutdown(*node); }
    app->nodes.clear();
#ifdef _WIN32
    windows_text::discard_font_layouts(app->font_resources);
#endif
    delete app;
}

ui_result ui_app_activate_button(ui_app* app)
{
    if (const auto status = check(app); status != UI_OK) {
        return status;
    }
    if (!app->headless || !app->opened || app->closing || app->dispatching || app->active_session->modal_child) {
        return UI_ERROR_INVALID_STATE;
    }
    if (app->root) {
        const auto button = std::find_if(app->interactive.begin(), app->interactive.end(),
            [](const ui_node* node) { return node->kind == UI_BUTTON; });
        // CanExecuteChanged can remove the first command from hit testing during
        // activation. A second headless click in this frame still targets it,
        // never the next button. Resolve by ID only on this uncommon path.
        if (app->headless_button_id &&
            (button == app->interactive.end() || (*button)->debug_id != app->headless_button_id)) {
            ui_node* previous = nullptr;
            if (ui_app_find_debug_node(app, app->headless_button_id, &previous) == UI_OK &&
                previous->is_visible() && !previous->command_enabled) {
                return UI_OK;
            }
        }
        if (button == app->interactive.end()) {
            return UI_ERROR_INVALID_STATE;
        }
        app->headless_button_id = (*button)->debug_id;
        app->activate_node(**button);
    } else {
        app->activate();
    }
    return UI_OK;
}

ui_result ui_app_get_resource_limits(ui_app* app, ui_resource_limits* limits)
{
    if (!limits || limits->struct_size < sizeof(*limits)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    *limits = app->limits;
    return UI_OK;
}

ui_result ui_app_set_resource_limits(ui_app* app, const ui_resource_limits* limits)
{
    if (!limits || limits->struct_size < sizeof(*limits) || !limits->post_capacity ||
        !limits->host_input_bytes || limits->host_input_bytes > INT32_MAX) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    std::lock_guard lock(app->post_mutex);
    if (limits->post_capacity < app->posted.size() ||
        (limits->model_capacity && limits->model_capacity < app->models.size())) return UI_ERROR_INVALID_STATE;
    app->limits = *limits;
    app->limits.struct_size = sizeof(*limits);
    return UI_OK;
}

ui_result ui_app_get_resource_usage(ui_app* app, ui_resource_usage* usage)
{
    if (!usage || usage->struct_size < sizeof(*usage)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    std::lock_guard lock(app->post_mutex);
    *usage = app->usage;
    usage->models = app->models.size();
    usage->sources = app->sources.size();
    usage->commands = app->commands.size();
    usage->posts = static_cast<uint32_t>(app->posted.size());
    return UI_OK;
}

ui_result ui_app_post(ui_app* app, ui_post_callback work, void* context, ui_post_callback release)
{
    return ui_app_post_cancellable(app, async_command_token(app), work, context, release);
}
ui_result ui_app_post_cancellable(ui_app* app, const ui_cancellation_token* token,
    ui_post_callback work, void* context, ui_post_callback release)
{
    if (!app || !work) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        std::lock_guard lock(app->post_mutex);
        if (app->stopping || ui_cancellation_requested(token)) { return UI_CANCELLED; }
        if (app->posted.size() >= app->limits.post_capacity) {
            ++app->usage.rejected_posts;
            return UI_ERROR_INVALID_STATE;
        }
        app->posted.push_back({work, release, context, token ? token->requested : nullptr});
        app->usage.peak_posts = std::max(app->usage.peak_posts, static_cast<uint32_t>(app->posted.size()));
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
bool async_has_posts(ui_app* app, const ui_cancellation_token& token)
{
    std::lock_guard lock(app->post_mutex);
    return std::any_of(app->posted.begin(), app->posted.end(), [&](const auto& item) { return item.cancellation == token.requested; });
}
void async_cancel_posts(ui_app* app, const ui_cancellation_token& token)
{
    // Never invoke a release callback while holding the cross-thread queue lock.
    // Extract one at a time so cancellation needs no allocation.
    for (;;) {
        ui_app::Posted cancelled{};
        {
            std::lock_guard lock(app->post_mutex);
            auto found = std::find_if(app->posted.begin(), app->posted.end(), [&](const auto& item) { return item.cancellation == token.requested; });
            if (found == app->posted.end()) { break; }
            cancelled = std::move(*found);
            app->posted.erase(found);
        }
        try { if (cancelled.release) { cancelled.release(cancelled.context); } }
        catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); }
    }
}
void async_app_shutdown(ui_app* app)
{
    std::vector<ui_app::Posted> cancelled;
    {
        std::lock_guard lock(app->post_mutex);
        if (app->stopping) { return; }
        app->stopping = true;
        cancelled.swap(app->posted);
    }
    const bool previous = async_app_set_dispatching(app, true);
    binding_app_error(app, ui_app_cancel_commands(app));
    for (const auto& item : cancelled) {
        try { if (item.release) { item.release(item.context); } }
        catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); }
    }
    async_app_set_dispatching(app, previous);
}
ui_node* template_states::host(ui_node& node)
{
    if (node.component_scope && fleck::native_template(node.component_scope->declaration))
        return node.component_scope->host;
    auto* row = node.parent;
    while (row && !row->realized_template && !row->realized_selection) row = row->parent;
    return row;
}

ui_result template_states::refresh(ui_node& node, ui_node::ItemStateBinding& binding)
{
    auto* row = host(node);
    if (!row) return UI_ERROR_INVALID_STATE;
    binding.current.reset();
    return node.owner->apply_item_state(node, row, binding);
}

ui_result binding_app_check(ui_app* app) { return check(app); }
bool editable_choice::composing(const ui_node& editor)
{
    auto& app = *editor.owner;
    SessionScope session(app, editor.window_owner);
    const auto composing = [&](const ui_window_context& context) {
        return context.focus == &editor && (context.ime_composing || editor.hosted_editor.composing);
    };
    if (composing(app) || composing(main_window(app))) return true;
    for (const auto& [id, window] : app.dock_windows)
        if (window.get() != app.current && composing(*window)) return true;
    return false;
}
windows_text::FontResources windows_text::app_fonts(const ui_app* app) { return app ? app->font_resources : FontResources{}; }

ui_result ui_app_register_font(ui_app* app,const void* bytes,size_t size,ui_font_id* id) {
    if (auto status=check(app);status!=UI_OK) return status;
    if (!id || !bytes || !size || size>64*1024*1024) return UI_ERROR_INVALID_ARGUMENT;
    if (app->drawing || !app->next_font_id) return UI_ERROR_INVALID_STATE;
#ifdef _WIN32
    try {
        auto next=windows_text::register_font(app->font_resources,bytes,size,app->next_font_id);
        windows_text::discard_font_layouts(app->font_resources);
        app->font_resources=std::move(next); *id=app->next_font_id++;
        binding_app_dirty(app); return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (...) { return UI_ERROR_PLATFORM; }
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}
ui_result ui_app_unregister_font(ui_app* app,ui_font_id id) {
    if (auto status=check(app);status!=UI_OK) return status;
    if (!id) return UI_ERROR_INVALID_ARGUMENT;
    if (app->drawing) return UI_ERROR_INVALID_STATE;
#ifdef _WIN32
    try {
        auto next=windows_text::unregister_font(app->font_resources,id);
        windows_text::discard_font_layouts(app->font_resources);
        app->font_resources=std::move(next); binding_app_dirty(app); return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (...) { return UI_ERROR_PLATFORM; }
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}
ui_result ui_app_font_family_count(ui_app* app,ui_font_id id,uint32_t* count) {
    if (auto status=check(app);status!=UI_OK) return status;
    if (!count || !id) return UI_ERROR_INVALID_ARGUMENT;
#ifdef _WIN32
    try { *count=uint32_t(windows_text::font_families(app->font_resources,id).size()); return UI_OK; }
    catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}
ui_result ui_app_font_family(ui_app* app,ui_font_id id,uint32_t index,char* text,size_t* size) {
    if (auto status=check(app);status!=UI_OK) return status;
    if (!size || !id) return UI_ERROR_INVALID_ARGUMENT;
#ifdef _WIN32
    try {
        const auto& families=windows_text::font_families(app->font_resources,id);
        if (index>=families.size()) return UI_ERROR_INVALID_ARGUMENT;
        const auto& family=families[index]; const auto needed=family.size()+1;
        if (!text) { *size=needed; return UI_OK; }
        if (*size<needed) { *size=needed; return UI_ERROR_INVALID_ARGUMENT; }
        std::memcpy(text,family.c_str(),needed); *size=needed; return UI_OK;
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
#else
    (void)index; (void)text; return UI_ERROR_UNSUPPORTED;
#endif
}
void devtools::report(ui_node& node, ui_model* model, const ui_binding_options& options, ui_result status,
                      const char* code, const char* phase, const char* message, const char* actual_type) noexcept
{
    try {
        auto* app = node.owner;
        node.binding_message = message ? message : "Binding failed";
        const auto property = options.property == UI_PROPERTY_CONTENT ? UI_PROPERTY_TEXT : options.property;
        const auto path = options.path ? options.path : "";
        auto found = std::find_if(app->diagnostics.begin(), app->diagnostics.end(), [&](const auto& d) {
            return d.object == node.debug_id && d.property == property && d.path == path;
        });
        if (found == app->diagnostics.end()) {
            if (app->diagnostics.size() == 2048) {
                auto retired = std::find_if(app->diagnostics.begin(), app->diagnostics.end(), [](const auto& d) { return !d.active; });
                ++app->usage.evicted_diagnostics;
                app->diagnostics.erase(retired == app->diagnostics.end() ? app->diagnostics.begin() : retired);
            }
            app->diagnostics.emplace_back();
            found = std::prev(app->diagnostics.end());
        }
        auto& entry = *found;
        entry.object = node.debug_id;
        entry.model = model ? model->debug_id : 0;
        entry.fleck_id = node.fleck_id;
        entry.property = property;
        entry.path = path;
        entry.code = code;
        entry.phase = phase;
        entry.message = node.binding_message;
        entry.status = status;
        entry.expected_type = property == UI_PROPERTY_TEXT ? (options.mode == UI_BIND_TWO_WAY || (options.mode == UI_BIND_DEFAULT && is_editor(node.kind)) ? "string" : "string|bool|integer|number")
            : text_format::property(property) ? devtools::value_type(text_format::kind(property)) : visual_state::property(property) ? devtools::value_type(visual_state::kind(property)) : border::property(property) ? devtools::value_type(border::kind(property)) : property == UI_PROPERTY_DATA_CONTEXT ? "model" : visual_layout::scalar_metric(property) ? "number" : property == UI_PROPERTY_WEIGHT ? "integer" : visual_layout::dimension(property) ? "length" : property == UI_PROPERTY_MARGIN ? "thickness" : visual_layout::property(property) ? "string" : property == UI_PROPERTY_IS_ENABLED ? "bool" : property == UI_PROPERTY_COMMAND ? "command" : property == UI_PROPERTY_IS_THREE_STATE ? "bool" : node.kind == UI_CHECK_BOX ? "bool|integer(0..2)" : devtools::boolean_target(node.kind) ? "bool|integer(0..1)" : "integer(0..100)";
        if (property==UI_PROPERTY_SELECTED_ITEM || property==UI_PROPERTY_SELECTED_ITEMS) {
            entry.expected_type=property==UI_PROPERTY_SELECTED_ITEM ? "item" : "mutable collection";
            for (const auto& source : node.bindings) {
                if (source.property!=UI_PROPERTY_ITEMS_SOURCE || !source.model) continue;
                auto items=source.model->properties.find(source.path);
                if (items!=source.model->properties.end() && !items->second.item_model.empty())
                    entry.expected_type=property==UI_PROPERTY_SELECTED_ITEM ? items->second.item_model : "collection<"+items->second.item_model+">";
            }
        } else if (property==UI_PROPERTY_ITEMS_SOURCE) entry.expected_type="collection";
        else if (property==UI_PROPERTY_COMMAND_PARAMETER) entry.expected_type="object";
        else if (property==UI_PROPERTY_EXPAND_DIRECTION) entry.expected_type="ExpandDirection";
        entry.actual_type = "unknown";
        if (model && options.path) {
            const auto registered = model->properties.find(options.path);
            if (registered != model->properties.end()) { entry.actual_type = devtools::value_type(registered->second.kind); }
        }
        if (actual_type) { entry.actual_type = actual_type; }
        entry.source = node.source;
        entry.location = node.location;
        entry.active = true;
        ++entry.occurrences;
        entry.sequence = ++app->diagnostic_sequence;
    } catch (...) { /* Instrumentation must not change binding failure behavior. */ }
}
void devtools::recover(ui_node& node, ui_property property, std::string_view path) noexcept
{
    const auto target = property == UI_PROPERTY_CONTENT ? UI_PROPERTY_TEXT : property;
    for (auto& entry : node.owner->diagnostics) {
        if (entry.object == node.debug_id && entry.property == target && entry.path == path && entry.active) {
            entry.active = false;
            entry.sequence = ++node.owner->diagnostic_sequence;
        }
    }
}
std::string devtools::diagnostics_json(ui_app* app, uint64_t after_sequence)
{
    using docking::json::quote;
    std::ostringstream json;
    json << "{\"version\":1,\"sequence\":\"" << app->diagnostic_sequence << "\",\"diagnostics\":[";
    bool comma = false;
    for (const auto& entry : app->diagnostics) {
        if (entry.sequence <= after_sequence) { continue; }
        if (std::exchange(comma, true)) { json << ','; }
        auto property_location = entry.location;
        const auto attribute_name = properties::name(entry.property);
        const auto attribute = std::find_if(entry.location.attributes.begin(), entry.location.attributes.end(), [&](const auto& item) {
            return item.name == attribute_name || (entry.property == UI_PROPERTY_TEXT && item.name == "Content");
        });
        if (attribute != entry.location.attributes.end()) { property_location.element = attribute->value; }
        json << "{\"sequence\":\"" << entry.sequence << "\",\"object\":\"" << entry.object << "\",\"model\":\"" << entry.model
            << "\",\"page\":\"" << (entry.source ? entry.source->page_id : 0)
            << "\",\"fleckId\":" << quote(entry.fleck_id) << ",\"property\":" << entry.property << ",\"path\":" << quote(entry.path)
            << ",\"code\":" << quote(entry.code) << ",\"phase\":" << quote(entry.phase) << ",\"message\":" << quote(entry.message)
            << ",\"status\":" << entry.status << ",\"active\":" << (entry.active ? "true" : "false") << ",\"occurrences\":" << entry.occurrences
            << ",\"expectedType\":" << quote(entry.expected_type) << ",\"actualType\":" << quote(entry.actual_type)
            << ",\"source\":" << location_json(entry.source.get(), entry.location)
            << ",\"propertySource\":" << location_json(entry.source.get(), property_location) << "}";
    }
    return json.str() + "]}";
}
void devtools::dispatch_diagnostics(ui_app* app) noexcept
{
    if (app->dispatching) { return; }
    struct DispatchScope { ui_app& app; ~DispatchScope() { app.dispatching = false; } } scope{*app};
    app->dispatching = true;
    const auto sequence = app->diagnostic_sequence;
    std::optional<std::string> snapshot, log;
    try {
        if (app->diagnostic_callback && app->delivered_diagnostic_sequence != sequence) { snapshot = diagnostics_json(app); }
        if (app->diagnostic_log_callback && app->logged_diagnostic_sequence != sequence) {
            log = diagnostics_json(app, app->logged_diagnostic_sequence);
        }
    } catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); return; }
    if (snapshot && app->diagnostic_callback) {
        try {
            app->delivered_diagnostic_sequence = sequence;
            app->diagnostic_callback(snapshot->c_str(), app->diagnostic_context);
        } catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); }
    }
    if (log && app->diagnostic_log_callback) {
        try {
            app->logged_diagnostic_sequence = sequence;
            app->diagnostic_log_callback(log->c_str(), app->diagnostic_log_context);
        } catch (...) { binding_app_error(app, UI_ERROR_INVALID_STATE); }
    }
}
ui_result ui_node_get_validation(ui_node* node,ui_property property,ui_validation_result* result)
{
    if (!node || !result || !properties::valid(property)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status=check(node->owner);status!=UI_OK) return status;
    *result={UI_OK,"",""};
    const auto target=properties::canonical(property);
    for (const auto& binding : node->bindings) {
        if (binding.property != target) continue;
        if (!binding.invalid) {
            if (auto* error = binding_validation_error(binding)) {
                *result = {UI_ERROR_INVALID_STATE, "model_error", error->c_str()};
                break;
            }
            continue;
        }
        *result={UI_ERROR_INVALID_STATE,"invalid_binding","Bound value failed validation"};
        for (const auto& entry : node->owner->diagnostics) {
            if (entry.active && entry.object==node->debug_id && entry.property==target && entry.path==binding.path) {
                *result={entry.status,entry.code.c_str(),entry.message.c_str()};
                break;
            }
        }
        break;
    }
    return UI_OK;
}
ui_result ui_app_get_binding_diagnostics(ui_app* app, char* output, size_t* size)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    try { return devtools::copy_json(devtools::diagnostics_json(app), output, size); }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_app_set_diagnostic_callback(ui_app* app, ui_diagnostic_callback callback, void* context)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    app->diagnostic_callback = callback;
    app->diagnostic_context = context;
    app->delivered_diagnostic_sequence = 0;
    return UI_OK;
}
ui_result ui_app_dispatch_diagnostics(ui_app* app)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (app->dispatching) { return UI_ERROR_INVALID_STATE; }
    devtools::dispatch_diagnostics(app);
    return UI_OK;
}
ui_result ui_app_set_diagnostic_log_callback(ui_app* app, ui_diagnostic_callback callback, void* context)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (app->dispatching) { return UI_ERROR_INVALID_STATE; }
    app->diagnostic_log_callback = callback;
    app->diagnostic_log_context = context;
    app->logged_diagnostic_sequence = 0;
    return UI_OK;
}
uint64_t devtools::next_id(ui_app* app)
{
    if (app->next_debug_id == UINT64_MAX) { throw std::bad_alloc(); }
    return app->next_debug_id++;
}
namespace {
ui_node* projected_child(ui_node& host, ui_node& visual) {
    if (visual.content_owner == &host) return &visual;
    if (visual.component) return nullptr;
    for (auto* child : visual.children)
        if (auto* projected = projected_child(host, *child)) return projected;
    return nullptr;
}

ui_result read_tree(ui_node* node, ui_tree_kind tree) {
    if (!node || (tree != UI_VISUAL_TREE && tree != UI_LOGICAL_TREE)) return UI_ERROR_INVALID_ARGUMENT;
    return check(node->owner);
}
}

ui_result ui_node_get_parent(ui_node* node, ui_tree_kind tree, ui_node** parent) {
    if (!parent) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = read_tree(node, tree); status != UI_OK) return status;
    *parent = node->parent;
    if (tree == UI_LOGICAL_TREE) {
        if (node->parent && node->parent->tree_header == node) *parent = nullptr;
        else if (node->content_owner) *parent = node->content_owner;
        else if (node->parent && node->parent->component && !node->parent->tree_header) *parent = nullptr;
    }
    return UI_OK;
}

ui_result ui_node_get_child_count(ui_node* node, ui_tree_kind tree, uint32_t* count) {
    if (!count) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = read_tree(node, tree); status != UI_OK) return status;
    if (tree == UI_LOGICAL_TREE && (node->items_presenter || node->is_items_presenter)) {
        *count = node->is_items_presenter ? 0 : uint32_t(node->item_panel().children.size());
        return UI_OK;
    }
    *count = uint32_t(node->children.size());
    if (tree == UI_LOGICAL_TREE && !node->children.empty()) {
        if (node->tree_header) --*count;
        else if (node->component) *count = projected_child(*node, *node->children.front()) ? 1u : 0u;
        else if (node->children.front()->content_owner) *count = 0;
    }
    return UI_OK;
}

ui_result ui_node_get_child(ui_node* node, ui_tree_kind tree, uint32_t index, ui_node** child) {
    if (!child) return UI_ERROR_INVALID_ARGUMENT;
    uint32_t count;
    if (auto status = ui_node_get_child_count(node, tree, &count); status != UI_OK) return status;
    if (index >= count) return UI_ERROR_INVALID_ARGUMENT;
    if (tree == UI_LOGICAL_TREE && node->items_presenter) {
        *child = node->items_presenter->children[index];
        return UI_OK;
    }
    if (tree == UI_LOGICAL_TREE && node->tree_header) ++index;
    *child = tree == UI_LOGICAL_TREE && !node->tree_header && node->component ? projected_child(*node, *node->children.front()) : node->children[index];
    return UI_OK;
}

ui_result ui_node_get_debug_id(ui_node* node, uint64_t* id)
{
    if (!node || !id) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = check(node->owner); status != UI_OK) { return status; }
    *id = node->debug_id;
    return UI_OK;
}
ui_result ui_dock_item_get_debug_id(ui_dock_item* item, uint64_t* id)
{
    if (const auto status = docking::check(item); status != UI_OK) { return status; }
    return ui_node_get_debug_id(item->content, id);
}

ui_result ui_app_find_debug_node(ui_app* app, uint64_t id, ui_node** output)
{
    if (!output) { return UI_ERROR_INVALID_ARGUMENT; }
    *output = nullptr;
    if (const auto status = check(app); status != UI_OK) { return status; }
    for (const auto& node : app->nodes) { if (node->debug_id == id) { *output = node.get(); return UI_OK; } }
    return UI_ERROR_INVALID_ARGUMENT;
}
ui_result ui_app_set_fleck_source_uri(ui_app* app, const char* uri)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!uri || !app->fleck_page.source) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        (void)utf8_text::decode(uri);
        app->fleck_page.source->uri = uri;
        return UI_OK;
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_app_attach_fleck_source_map(ui_app* app, const char* text, size_t size, ui_fleck_diagnostic* diagnostic)
{
    if (diagnostic) { *diagnostic = {}; }
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!text || !app->fleck_page.source) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        const auto map = docking::json::Reader({text, size}).parse();
        (void)map.at("version").number(1, 1);
        if (map.at("fingerprint").string() != app->fleck_page.source->fingerprint) { throw std::range_error("Source map does not match this Fleck page"); }
        const auto& entries = map.at("nodes").array();
        if (entries.size() != app->fleck_page.nodes.size()) { throw std::range_error("Source map node count mismatch"); }
        const auto read_span = [](const docking::json::Value& value) {
            constexpr int limit = 1024 * 1024;
            devtools::Span span;
            span.offset = value.at("offset").number(0, limit);
            span.length = value.at("length").number(0, limit);
            if (span.length > limit - span.offset) { throw std::range_error("Source range exceeds Fleck input size"); }
            span.line = value.at("line").number(1, limit + 1);
            span.column = value.at("column").number(1, limit + 1);
            span.end_line = value.at("endLine").number(span.line, limit + 1);
            span.end_column = value.at("endColumn").number(span.line == span.end_line ? span.column : 1, limit + 1);
            return span;
        };
        std::vector<devtools::Location> locations;
        locations.reserve(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& entry = entries[i];
            if (entry.at("kind").number(0, UI_TREE_VIEW_ITEM) != app->fleck_page.nodes[i]->public_kind() || entry.at("id").string() != app->fleck_page.nodes[i]->fleck_id) { throw std::range_error("Source map node mismatch"); }
            const auto& location = entry.at("location");
            devtools::Location next;
            if (location.has("uri")) { next.source_uri = location.at("uri").string(); }
            next.element = read_span(location.at("range"));
            for (const auto& attribute : location.at("attributes").array()) {
                const auto& name = attribute.at("name").string();
                if ((!devtools::attribute_allowed(app->fleck_page.nodes[i]->kind, name) &&
                     !(app->fleck_page.nodes[i]->component && (name == "DataContext" || name == "Template" || app->fleck_page.nodes[i]->component->values.contains(name)))) ||
                    std::any_of(next.attributes.begin(), next.attributes.end(), [&](const auto& a) { return a.name == name; })) { throw std::range_error("Invalid source attribute"); }
                const auto range = read_span(attribute.at("range"));
                const auto value = read_span(attribute.at("value"));
                if (range.offset < next.element.offset || range.offset + range.length > next.element.offset + next.element.length ||
                    value.offset < range.offset || value.offset + value.length > range.offset + range.length) { throw std::range_error("Source attribute outside element"); }
                next.attributes.push_back({name, range, value});
            }
            locations.push_back(std::move(next));
        }
        auto uri = map.at("uri").string();
        auto model = map.at("model").string();
        app->fleck_page.source->uri = std::move(uri);
        app->fleck_page.source->model = std::move(model);
        for (size_t i = 0; i < locations.size(); ++i) { app->fleck_page.nodes[i]->location = std::move(locations[i]); }
        return UI_OK;
    } catch (const std::range_error& error) {
        if (diagnostic) { fleck::report({}, 0, UI_FLECK_VALUE, error.what(), *diagnostic); }
        return UI_ERROR_INVALID_ARGUMENT;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_app_set_debug_highlight(ui_app* app, uint64_t id, uint32_t lease_ms)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (id && (!lease_ms || lease_ms > 5000)) { return UI_ERROR_INVALID_ARGUMENT; }
    if (id && std::none_of(app->nodes.begin(), app->nodes.end(), [id](const auto& n) { return n->debug_id == id; })) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->debug_highlight != id) { binding_app_dirty(app); }
    app->debug_highlight = id;
    app->debug_highlight_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(lease_ms);
    return UI_OK;
}
ui_result ui_app_set_debug_picking(ui_app* app, uint32_t enabled)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
#ifndef _WIN32
    if (!app->headless) { return UI_ERROR_UNSUPPORTED; }
#endif
    if (enabled > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    const auto busy = [](const ui_window_context& window) {
        return window.dragged_control || window.pressed_control || window.native_dock_move || window.ime_composing ||
            window.host_pointer_down || window.hosted_window.drag || window.chrome_pressed != UI_DOCK_PART_COUNT;
    };
    if (enabled) {
        bool available = false, blocked = false;
        for_each_session(*app, [&] {
            if (!main_window(*app).opened || app->ended || main_window(*app).closing) { return; }
            available = true;
            blocked = blocked || busy(*app) || busy(main_window(*app)) ||
                (app->workspace && app->workspace->drag.prepared) ||
                std::any_of(app->dock_windows.begin(), app->dock_windows.end(), [&](const auto& entry) {
                    return entry.second.get() != app->current && busy(*entry.second);
                });
        });
        if (!available || blocked) { return UI_ERROR_INVALID_STATE; }
    }
    app->debug_picking = enabled != 0;
    if (enabled) { app->debug_selection = 0; }
    const auto reset = [](ui_window_context& window) {
        window.debug_paint_order.clear();
        window.debug_hover = 0;
        window.dirty = true;
    };
    for_each_session(*app, [&] {
        reset(*app);
        if (app->current != app->main_state.get()) { reset(*app->main_state); }
        for (auto& [id, window] : app->dock_windows) {
            (void)id;
            if (window.get() != app->current) { reset(*window); }
        }
    });
    return UI_OK;
}

ui_result devtools::debug_snapshot_json(ui_app* app, std::string& output, uint64_t detail)
{
    try {
        using docking::json::quote;
        const auto measurement = [](bool valid, double value) {
            return valid && std::isfinite(value) ? std::to_string(value) : std::string("null");
        };
        const auto rectangle = [](layout::Rect r) { return "[" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom) + "]"; };
        std::ostringstream json;
        const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        json << "{\"version\":1,\"timestamp\":" << timestamp << ",\"selection\":\"" << app->debug_selection
            << "\",\"picking\":" << (app->debug_picking ? "true" : "false")
            << ",\"highlight\":\"" << app->debug_highlight << "\"";
        const auto& refresh = app->fleck_refresh_report;
        if (refresh.sequence || app->queued_fleck_refresh || app->applying_queued_fleck_refresh) {
            json << ",\"fleckRefresh\":{\"sequence\":\"" << refresh.sequence
                << "\",\"result\":" << refresh.result << ",\"elapsedMicroseconds\":" << refresh.elapsed_us
                << ",\"pending\":" << (app->queued_fleck_refresh || app->applying_queued_fleck_refresh ? "true" : "false") << ",\"message\":" << quote(refresh.diagnostic.message) << "}";
        }
        json << ",\"windows\":[";
        bool window_comma = false;
        const auto write_window = [&](const ui_window_context& window, unsigned id) {
            if (std::exchange(window_comma, true)) { json << ','; }
            json << "{\"id\":" << id << ",\"title\":" << quote(window.window_title_utf8)
                << ",\"root\":\"" << (window.root ? window.root->debug_id : 0)
                << "\",\"width\":" << window.width << ",\"height\":" << window.height
                << ",\"dpi\":" << window.dpi << ",\"opened\":" << (window.opened && !window.closing ? "true" : "false")
                << ",\"ownerWindow\":" << app->active_session->id;
            if (!window.dock_window) {
                const auto& state = app->fleck_refresh_report;
                json << ",\"fleckRefresh\":{\"sequence\":\"" << state.sequence << "\",\"result\":" << state.result
                    << ",\"elapsedMicroseconds\":" << state.elapsed_us << ",\"pending\":"
                    << (app->queued_fleck_refresh || app->applying_queued_fleck_refresh ? "true" : "false")
                    << ",\"message\":" << quote(state.diagnostic.message) << "}";
            }
            json << "}";
        };
        for_each_session(*app, [&] {
            write_window(main_window(*app), app->active_session->id);
            for (const auto& [id, window] : app->dock_windows) {
                (void)id;
                const auto& context = app->current == window.get() ? static_cast<ui_window_context&>(*app) : *window;
                write_window(context, context.debug_window_id);
            }
        });
        json << "],\"dockItems\":[";
        std::map<const ui_node*, unsigned> item_windows;
        bool separator = false;
        for_each_session(*app, [&] {
            if (!app->workspace) { return; }
            const auto& dock = *app->workspace;
            for (const auto& item : dock.items) {
                const auto placement = dock.layout.placements.find(item->id);
                if (placement == dock.layout.placements.end()) { continue; }
                const auto& place = placement->second;
                const auto region = dock.layout.regions.find(place.group);
                const auto local = place.state == UI_DOCK_FLOATING ? docking::window_of(dock.layout, place.group) : 0;
                const auto* context = find_window(*app, local);
                const auto window = local && context ? context->debug_window_id : app->active_session->id;
                if (std::exchange(separator, true)) { json << ','; }
                item_windows.emplace(item->content, window);
                json << "{\"id\":" << quote(item->id) << ",\"title\":" << quote(item->title)
                    << ",\"object\":\"" << item->content->debug_id << "\",\"window\":" << window
                    << ",\"ownerWindow\":" << app->active_session->id
                    << ",\"group\":" << place.group << ",\"state\":" << place.state
                    << ",\"active\":" << (region != dock.layout.regions.end() && region->second.active == item->id ? "true" : "false") << "}";
            }
        });
        json << "],\"nodes\":[";
        bool comma = false;
        // Build the indices once. Looking up every node in its parent's vector is quadratic on wide pages.
        std::unordered_map<const ui_node*, size_t> sibling_indices;
        std::set<const ui_node*> dirty_groups;
        sibling_indices.reserve(app->nodes.size());
        for (const auto& parent : app->nodes) {
            for (size_t i = 0; i < parent->children.size(); ++i)
                sibling_indices.emplace(parent->children[i], i);
            for (const auto& binding : parent->bindings) {
                if (!binding.pending) continue;
                auto mode=binding.mode;
                auto trigger=binding.trigger;
                if (auto* group=binding_effective_options(*parent,binding,mode,trigger))
                    dirty_groups.insert(group);
            }
        }
        std::set<const devtools::Source*> inactive_sources;
        for_each_session(*app, [&] {
            for (const auto& page : app->inactive_fleck_pages) { inactive_sources.insert(page.source.get()); }
        });
        for (const auto& node : app->nodes) {
            if (inactive_sources.contains(node->source.get())) { continue; }
            if (std::exchange(comma, true)) { json << ','; }
            const bool expanded = detail == UINT64_MAX || detail == node->debug_id || app->nodes.size() <= 256;
            std::string text;
            if (node->kind != UI_PASSWORD_BOX) {
                uint32_t length = 0;
                if (ui_node_get_text(node.get(), nullptr, &length) != UI_OK) return UI_ERROR_INVALID_STATE;
                text.resize(length);
                if (ui_node_get_text(node.get(), text.data(), &length) != UI_OK) return UI_ERROR_INVALID_STATE;
                text.resize(length - 1);
            }
            unsigned window = node->window_owner ? node->window_owner->id : 0;
            for (auto* ancestor = node.get(); ancestor && !item_windows.empty(); ancestor = ancestor->parent) {
                const auto item = item_windows.find(ancestor);
                if (item != item_windows.end()) { window = item->second; break; }
            }
            ui_property_source context_source{};
            if (expanded) (void)ui_node_get_data_context_source(node.get(), &context_source);
            auto* data_context = expanded ? binding_data_context(*node) : nullptr;
            json << "{\"id\":\"" << node->debug_id << "\",\"parent\":\"" << (node->parent ? node->parent->debug_id : 0)
                << "\",\"page\":\"" << (node->source ? node->source->page_id : 0) << "\",\"fleckId\":" << quote(node->fleck_id)
                << ",\"siblingIndex\":" << sibling_indices[node.get()]
                << ",\"kind\":" << node->public_kind() << ",\"type\":" << quote(devtools::control_name(node->public_kind()))
                << ",\"text\":" << quote(node->kind == UI_PASSWORD_BOX ? "" : text) << ",\"value\":";
            if (node->kind==UI_SLIDER) {
                const auto digits=json.precision(std::numeric_limits<double>::max_digits10);
                json << node->slider_value;
                json.precision(digits);
            } else json << node->value;
            json
                << ",\"enabled\":" << (node->is_enabled() ? "true" : "false") << ",\"focused\":" << (binding_node_focused(node.get()) ? "true" : "false")
                << ",\"bounds\":" << rectangle(node->bounds) << ",\"clip\":" << rectangle(node->visible)
                << ",\"scopePath\":" << quote(node->scope_path);
            if (expanded) json
                << ",\"layoutBounds\":" << rectangle(node->layout_cache.arranged)
                << ",\"worldTransform\":[" << node->world_transform.m11 << ',' << node->world_transform.m12 << ','
                << node->world_transform.m21 << ',' << node->world_transform.m22 << ',' << node->world_transform.offset_x
                << ',' << node->world_transform.offset_y << ']'
                << ",\"componentType\":" << quote(node->component ? node->component->type->key.first + ":" + node->component->type->key.second : "")
                << ",\"dataContext\":{\"model\":\"" << (data_context ? data_context->debug_id : 0)
                << "\",\"source\":" << quote(properties::source_name(context_source)) << "}"
                << ",\"layoutWork\":{\"measure\":" << node->layout_cache.measures
                << ",\"arrange\":" << node->layout_cache.arranges
                << ",\"measureHits\":" << node->layout_cache.measure_hits
                << ",\"arrangeHits\":" << node->layout_cache.arrange_hits
                << ",\"invalidations\":" << node->layout_cache.invalidations
                << ",\"widthDependent\":" << (node->layout_cache.width_dependent_height ? "true" : "false")
                << ",\"constraintWidthPx\":" << measurement(node->layout_cache.height_valid &&
                    node->layout_cache.width_dependent_height,node->layout_cache.height_constraint)
                << ",\"measuredWidthPx\":" << measurement(node->layout_cache.width_valid,node->layout_cache.width)
                << ",\"measuredHeightPx\":" << measurement(node->layout_cache.height_valid,node->layout_cache.height)
                << ",\"naturalWidthPx\":" << measurement(node->layout_cache.natural_width_valid,node->layout_cache.natural_width)
                << ",\"naturalHeightPx\":" << measurement(node->layout_cache.natural_height_valid,node->layout_cache.natural_height)
                << ",\"slotPx\":" << (node->layout_cache.arrange_valid ? rectangle(node->layout_cache.slot) : "null")
                << ",\"dpi\":" << node->layout_cache.inputs.dpi << "}"
                << (node->items_source ? ",\"items\":{\"count\":" + std::to_string(node->item_count()) +
                    ",\"firstRealized\":" + std::to_string(node->first_realized) + ",\"realized\":" + std::to_string(node->children.size()) + "}" : "")
                << ",\"properties\":" << devtools::node_properties_json(*node);
            else json << ",\"summary\":true";
            json
                << ",\"window\":" << window << ",\"source\":" << devtools::location_json(node->source.get(), node->location) << ",\"animations\":[";
            bool animation_comma = false;
            for (const auto& track : app->animations) {
                if (track.node != node.get() || track.lifetime.expired()) continue;
                if (std::exchange(animation_comma,true)) json << ',';
                json << "{\"property\":" << quote(properties::name(track.property))
                     << ",\"paused\":" << (track.paused ? "true" : "false")
                     << ",\"holding\":" << (track.ended ? "true" : "false") << '}';
            }
            json << "]";
            if (node->binding_group) json << ",\"bindingGroup\":" << quote(*node->binding_group)
                                         << ",\"bindingGroupDirty\":" << (dirty_groups.contains(node.get()) ? "true" : "false");
            if (auto message=binding_group_error(*node)) json << ",\"bindingGroupErrors\":" << quote(message);
            if (node->sync_currency) {
                ui_collection_current current{-1,0,nullptr,nullptr,1,1};
                if (node->items_source && node->items_source->collection) {
                    (void)ui_collection_get_current(node->items_source,&current);
                }
                json << ",\"isSynchronizedWithCurrentItem\":true,\"currentPosition\":" << current.position
                     << ",\"currentItemModel\":\"" << (current.row ? current.row->debug_id : 0) << "\""
                     << ",\"isCurrentBeforeFirst\":" << (current.before_first ? "true" : "false")
                     << ",\"isCurrentAfterLast\":" << (current.after_last ? "true" : "false");
            }
            json << ",\"bindings\":[";
            bool binding_comma = false;
            for (const auto& binding : node->declared_bindings) {
                if (std::exchange(binding_comma, true)) { json << ','; }
                const auto live = std::find_if(node->bindings.begin(), node->bindings.end(), [&](const auto& b) { return b.property == binding.property && b.path == binding.path; });
                const auto& current=live!=node->bindings.end() ? *live : binding;
                auto model_id=current.model_id;
                json << "{\"property\":" << binding.property << ",\"path\":" << quote(binding.path);
                auto mode=binding.mode;
                auto trigger=binding.trigger;
                if (auto* owner=binding_effective_options(*node,current,mode,trigger))
                    json << ",\"bindingGroupName\":" << quote(*owner->binding_group);
                if (auto entry=node->binding_priorities.find(binding.path);entry!=node->binding_priorities.end()) {
                    std::vector<fleck::Binding> inputs;
                    fleck::parse_priority(entry->second,inputs);
                    json << ",\"priorityPaths\":[";
                    std::vector<uint64_t> models;
                    for (size_t i=0;i<inputs.size();++i) {
                        const auto source=binding_priority_source(current,inputs[i].path);
                        json << (i ? "," : "") << quote(source.path);
                        models.push_back(source.model_id);
                    }
                    json << "],\"priorityModels\":[";
                    for (size_t i=0;i<models.size();++i)
                        json << (i ? "," : "") << (models[i] ? quote(std::to_string(models[i])) : "null");
                    json << "],\"activePath\":";
                    ui_binding_state state{};
                    ui_node_binding_state(node.get(),binding.property,&state);
                    const int index=binding_priority_index(current);
                    model_id=state.model_id;
                    json << (state.path ? quote(state.path) : "null")
                         << ",\"activeIndex\":" << (index<0 ? "null" : std::to_string(index))
                         << ",\"activeModel\":" << (model_id ? quote(std::to_string(model_id)) : "null");
                }
                json << ",\"model\":\"" << model_id << "\""
                    << ",\"mode\":" << mode << ",\"trigger\":" << trigger << ",\"attached\":" << (binding.model ? "true" : "false")
                    << ",\"usesDataContext\":" << (binding.uses_data_context ? "true" : "false")
                    << ",\"pending\":" << (live != node->bindings.end() && live->pending ? "true" : "false") << "}";
            }
            json << "]}";
        }
        json << "],\"models\":[";
        comma = false;
        for (const auto& model : app->models) {
            if (std::exchange(comma, true)) { json << ','; }
            json << devtools::model_json(model.get(), "");
        }
        json << "],\"bindingDiagnostics\":" << devtools::diagnostics_json(app) << "}";
        output = json.str();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_app_enable_debug_server(ui_app* app, const char* name)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!name) {
        app->debug_pipe.reset();
#ifdef _WIN32
        app->debug_discovery_disabled = true;
        app->debug_discovery.reset();
#endif
        return UI_OK;
    }
    if (!*name || std::strlen(name) > 240 || std::strpbrk(name, "\\/ \t\r\n")) { return UI_ERROR_INVALID_ARGUMENT; }
#ifdef _WIN32
    try {
        (void)utf8_text::decode(name);
        if (app->debug_pipe && app->debug_pipe->name() == name) { return UI_OK; }
        auto next = std::make_unique<devtools::DebugPipe>(name);
        app->debug_pipe = std::move(next);
        app->debug_discovery_disabled = true;
        app->debug_discovery.reset();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_PLATFORM; }
#else
    return UI_ERROR_UNSUPPORTED;
#endif
}
ui_result ui_app_get_debug_snapshot(ui_app* app, char* output, size_t* size)
{
    return ui_app_get_debug_tree(app, UINT64_MAX, output, size);
}
ui_result ui_app_get_debug_tree(ui_app* app, uint64_t detail, char* output, size_t* size)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    std::string json;
    const auto status = devtools::debug_snapshot_json(app, json, detail);
    return status == UI_OK ? devtools::copy_json(json, output, size) : status;
}
std::vector<std::unique_ptr<ui_command>>& async_app_commands(ui_app* app) { return app->commands; }
bool async_app_set_dispatching(ui_app* app, bool dispatching) { return std::exchange(app->dispatching, dispatching); }
std::set<ui_model*>& binding_collections(ui_app* app) { return app->collections; }
std::vector<std::unique_ptr<ui_node>>& binding_app_nodes(ui_app* app) { return app->nodes; }
bool binding_model_alive(ui_app* app, ui_model* model, uint64_t id)
{
    return std::any_of(app->models.begin(),app->models.end(),[&](const auto& item){
        return item.get()==model && item->debug_id==id;
    });
}
void queue_items_refresh(ui_node& node)
{
    node.items_refresh_pending = true;
    node.owner->has_pending_items = true;
    binding_app_dirty(node.owner);
}

void binding_app_dirty(ui_app* app)
{
    if (app->drawing) app->repaint_after_draw = true;
    app->dirty = true;
    const auto dirty = [](ui_window_session& session) {
        session.main_state->dirty = true;
        for (auto& [id, window] : session.dock_windows) { (void)id; window->dirty = true; }
    };
    dirty(*app);
    if (app->active_session != &app->primary_window) { dirty(app->primary_window); }
    for (const auto& window : app->windows) { if (app->active_session != window.get()) { dirty(*window); } }
}
void reconcile_input_state(ui_node& changed)
{
    auto* app = changed.owner;
    if (!app) return;
    const auto unavailable = [](const ui_node* node) { return node && (!node->is_visible() || !node->is_enabled()); };
    const auto pointer_unavailable = [](const ui_node* node) { return node && !node->accepts_input(); };
    const auto clear = [&](ui_window_context& window) {
        if (auto* captured = window.captured_control;
            captured && (pointer_unavailable(captured) || !ui_app::in_scope(captured, nullptr) ||
                         (&window == app && !ui_app::in_scope(captured, app->modal_scope()))))
            cancel_window_capture(*app, window);
        if (window.drop_hover.target && pointer_unavailable(drag_node(*app,window.drop_hover.target)))
            leave_drop(*app,window,false);
        if (unavailable(window.focus)) {
            if (&window == app) app->assign_focus(nullptr);
            else window.focus = nullptr;
            window.keyboard_focus = false; window.ime_composing = false;
            window.host_text.observe(nullptr);
#ifdef _WIN32
            if (window.window) {
                if (auto ime = ImmGetContext(window.window)) { ImmNotifyIME(ime,NI_COMPOSITIONSTR,CPS_CANCEL,0); ImmReleaseContext(window.window,ime); }
            }
#endif
        }
        const bool release = pointer_unavailable(window.pressed_control) || pointer_unavailable(window.dragged_control);
        if (pointer_unavailable(window.hovered_control)) window.hovered_control = nullptr;
        if (pointer_unavailable(window.pressed_control)) window.pressed_control = nullptr;
        if (pointer_unavailable(window.dragged_control)) {
            window.dragged_control->dragging = false;
            if (window.dragged_control->kind == UI_DOCUMENT_VIEW) document::pointer(*window.dragged_control,3,0,0);
            window.dragged_control = nullptr;
        }
        if (release) {
            window.host_pointer_down = false;
#ifdef _WIN32
            if (window.window && GetCapture() == window.window) ReleaseCapture();
#endif
        }
#if defined(SUNFLECK_X11)
        if (unavailable(window.paste_target)) window.paste_target = nullptr;
#endif
        std::erase_if(window.interactive,unavailable);
        std::erase_if(window.scrollable,pointer_unavailable);
        std::erase_if(window.overlays,[&](const auto& overlay) {
            return overlay.owner->kind == UI_DIALOG ? !overlay.owner->is_visible() : unavailable(overlay.owner);
        });
        window.dirty = true;
    };
    const auto session = [&](ui_window_session& value) {
        clear(*value.main_state);
        for (auto& [id,window] : value.dock_windows) { (void)id; clear(*window); }
    };
    clear(*app); session(*app);
    if (app->active_session != &app->primary_window) session(app->primary_window);
    for (const auto& window : app->windows) if (app->active_session != window.get()) session(*window);
}
void binding_app_error(ui_app* app, ui_result status)
{
    if (app->binding_error == UI_OK) { app->binding_error = status; }
}
ui_result ui_node_get_logical_focus(ui_node* scope, ui_node** target)
{
    if (!scope || !target || !scope->is_focus_scope) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *scope->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    *target = nullptr;
    if (!scope->logical_focus_id) return UI_OK;
    SessionScope session(app,scope->window_owner);
    for (const auto& n : app.nodes) {
        if (n->debug_id == scope->logical_focus_id && n->is_visible() && n->is_enabled() && n->focus_scope() == scope) {
            *target = n.get();
            break;
        }
    }
    return UI_OK;
}

ui_result ui_node_focus(ui_node* node)
{
    if (!node) return UI_ERROR_INVALID_ARGUMENT;
    auto& app = *node->owner;
    if (auto status = check(&app); status != UI_OK) return status;
    if (node->is_focus_scope) {
        ui_node* target = nullptr;
        if (auto status = ui_node_get_logical_focus(node,&target); status != UI_OK) return status;
        if (target) node = target;
    }
    if (!node->is_visible() || !node->is_enabled()) return UI_ERROR_INVALID_STATE;
    SessionScope session(app,node->window_owner);
    if (app.active_session->modal_child) return UI_ERROR_INVALID_STATE;
    auto select = [&](ui_window_context& window) {
        if (std::find(window.interactive.begin(),window.interactive.end(),node) == window.interactive.end()) return false;
        WindowScope context(app,&window == &app ? app.current : &window);
        if (!ui_app::in_scope(node,app.modal_scope())) return false;
        app.assign_focus(node);
        app.keyboard_focus = true;
        app.reset_caret();
        return true;
    };
    if (select(app)) return UI_OK;
    if (app.current != app.main_state.get() && select(*app.main_state)) return UI_OK;
    for (auto& [id,window] : app.dock_windows)
        if (window.get() != app.current && select(*window)) return UI_OK;
    return UI_ERROR_INVALID_STATE;
}

bool binding_node_focused(const ui_node* node, bool within)
{
    auto* app = node->owner;
    if (node->window_owner && node->window_owner->modal_child) return false;
    if (!node->is_enabled() || !node->is_visible()) { return false; }
#ifdef _WIN32
    if (node->native_control) return native_control::focused(*node);
#endif
    const auto focused = [&](const ui_window_context& window) {
        if (!window.focused && (!app->headless || window.hosted_input)) return false;
        if (!within) return window.focus == node;
        for (auto* current = window.focus; current; current = current->inheritance_parent())
            if (current == node) return true;
        return false;
    };
    bool result = focused(*app);
    const auto inspect = [&](const ui_window_session& session) {
        if (session.main_state.get() != app->current && focused(*session.main_state)) { result = true; }
        for (const auto& [id, window] : session.dock_windows) {
            (void)id;
            if (window.get() != app->current && focused(*window)) { result = true; }
        }
    };
    inspect(*app);
    if (app->active_session != &app->primary_window) { inspect(app->primary_window); }
    for (const auto& window : app->windows) { if (window.get() != app->active_session) { inspect(*window); } }
    return result;
}
ui_result ui_model_create(ui_app* app, ui_model** out_model)
{
    if (!out_model) { return UI_ERROR_INVALID_ARGUMENT; }
    *out_model = nullptr;
    if (const auto status = check(app); status != UI_OK) { return status; }
    try {
        if (app->limits.model_capacity && app->models.size() >= app->limits.model_capacity) {
            ++app->usage.rejected_models;
            return UI_ERROR_INVALID_STATE;
        }
        auto model = std::make_unique<ui_model>();
        model->debug_id = devtools::next_id(app);
        model->owner = app;
        model->registry_index = app->models.size();
        app->models.push_back(std::move(model));
        app->usage.peak_models = std::max<uint64_t>(app->usage.peak_models, app->models.size());
        *out_model = app->models.back().get();
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}
ui_result ui_model_destroy(ui_model* model)
{
    if (!model) { return UI_ERROR_INVALID_ARGUMENT; }
    auto* app = model->owner;
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (model->release_owner || model->callbacks || model->notifying || app->component_registry.retiring ||
        (app->dispatching && (!app->in_post || app->changing_tree || app->component_registry.notifying_extension)))
        return UI_ERROR_INVALID_STATE;
    components::ReferenceRelease release(app->component_registry, model);
    // Detach synchronously before a C++/managed owner releases its callback context.
    // Nested callbacks during cancellation must not recursively retire the same model.
    struct RestorePost { bool& active; bool saved; ~RestorePost() { active = saved; } } guard{app->in_post, std::exchange(app->in_post, false)};
    std::vector<ui_command*> bound_commands;
    for (auto& command : app->commands) {
        if (async_uses_model(*command,model) || (command->run && std::any_of(app->nodes.begin(), app->nodes.end(), [&](const auto& node) {
            return node->command == command.get() && std::any_of(node->bindings.begin(), node->bindings.end(),
                [&](const auto& binding) { return binding.model == model && binding.property == UI_PROPERTY_COMMAND; });
        }))) { bound_commands.push_back(command.get()); }
    }
    if (const auto status = binding_release_data_context(*model); status != UI_OK) { return status; }
    for_each_session(*app, [&] {
        if (app->fleck_page.exported_model == model) { app->fleck_page.exported_model = nullptr; }
        for (auto& page : app->inactive_fleck_pages) {
            if (page.exported_model == model) { page.exported_model = nullptr; }
        }
    });
    for (auto* command : bound_commands) { binding_app_error(app, ui_command_cancel(command)); }
    for (auto* command : bound_commands) { async_command_dispose(*command); }
    app->collections.erase(model);
    for (const auto* owner : app->collections) {
        for (auto& item : owner->collection->items)
            if (item.model == model) item.model = nullptr;
    }
    components::model_destroyed(*model);
    for (auto& node : app->nodes) {
        if (node->local_data_context == model) node->local_data_context = nullptr;
        std::erase_if(node->bindings, [&](const auto& b) { return b.model == model; });
        for (auto& declaration : node->declared_bindings) {
            if (declaration.model == model) { declaration.model = nullptr; devtools::recover(*node, declaration.property, declaration.path); }
        }
    }
    for (auto& source : app->sources) { std::erase_if(source->property_observers, [&](const auto& observer) { return observer.first == model; }); }
    // Pop only after detaching the model. Observer callbacks see a consistent registry.
    auto removed = std::move(app->models[model->registry_index]);
    if (model->registry_index + 1 != app->models.size()) {
        app->models.back()->registry_index = model->registry_index;
        app->models[model->registry_index] = std::move(app->models.back());
    }
    app->models.pop_back();
    return UI_OK;
}
ui_result ui_node_set_enabled(ui_node* node, uint32_t enabled)
{
    if (node && !node->applying_property) { ui_binding_value v{}; v.kind = UI_VALUE_BOOL; v.integer = enabled; return ui_node_set_property(node, UI_PROPERTY_IS_ENABLED, &v); }
    if (!node || enabled > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = check(node->owner); status != UI_OK) { return status; }
    binding_detach(*node, UI_PROPERTY_IS_ENABLED);
    properties::written(*node, UI_PROPERTY_IS_ENABLED);
    if (node->enabled != (enabled != 0)) { node->enabled = enabled != 0; reconcile_input_state(*node); binding_app_dirty(node->owner); }
    return UI_OK;
}
ui_result ui_node_get_enabled(ui_node* node, uint32_t* enabled)
{
    if (!node || !enabled) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = check(node->owner); status != UI_OK) { return status; }
    *enabled = node->is_enabled();
    return UI_OK;
}

namespace {
struct HostedDispatch {
    ui_app& app;
    bool previous;
    explicit HostedDispatch(ui_app& value) : app(value), previous(std::exchange(value.dispatching, true)) {}
    ~HostedDispatch() { app.dispatching = previous; }
};
struct HostedViewScope {
    std::optional<WindowScope> scope;
    bool valid = false;
    explicit HostedViewScope(ui_app* app) {
        if (!app || check(app) != UI_OK) { return; }
        if (app->dock_window == app->hosted_view) { valid = true; return; }
        auto* target = find_window(*app, app->hosted_view);
        if (target) { scope.emplace(*app, target); valid = true; }
    }
};
ui_result check_host(ui_app* app, bool input = true)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!app->headless) { return UI_ERROR_UNSUPPORTED; }
    if (input && app->active_session->modal_child) return UI_ERROR_INVALID_STATE;
    if (!app->opened || app->closing || app->ended || app->dispatching || app->polling ||
        app->window_callback_depth || app->active_session != &app->primary_window) { return UI_ERROR_INVALID_STATE; }
    app->hosted_input = true;
    return UI_OK;
}
}

ui_result ui_host_select_view(ui_app* app, uint32_t id)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!app->headless) { return UI_ERROR_UNSUPPORTED; }
    if (app->dispatching || app->polling || app->closing || !find_window(*app, id)) { return UI_ERROR_INVALID_STATE; }
    app->hosted_view = id;
    return UI_OK;
}

uint32_t ui_host_capabilities(void)
{ return UI_HOST_CAP_TEXT | UI_HOST_CAP_SCROLL | UI_HOST_CAP_DOCK_VIEWS | UI_HOST_CAP_SEMANTICS | UI_HOST_CAP_EXTERNAL_COMMANDS | UI_HOST_CAP_DRAW_COMMANDS; }

ui_result ui_host_set_render_mode(ui_app* app, uint32_t mode)
{
    if (const auto status = check_host(app,false); status != UI_OK) { return status; }
    if (mode > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    if (mode && std::endian::native != std::endian::little) { return UI_ERROR_UNSUPPORTED; }
    if (app->hosted_command_rendering != (mode != 0)) {
        app->hosted_command_rendering = mode != 0;
        binding_app_dirty(app);
    }
    return UI_OK;
}

ui_result ui_host_draw_commands(ui_app* app, const uint8_t** data, uint32_t* size)
{
    if (!data || !size) { return UI_ERROR_INVALID_ARGUMENT; }
    *data = nullptr; *size = 0;
    HostedViewScope scope(app);
    if (!scope.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app,false); status != UI_OK) { return status; }
    if (!app->hosted_command_rendering || app->dirty || app->hosted_commands.empty()) { return UI_ERROR_INVALID_STATE; }
    using HostedRect = ui_app::HostedRect;
    static_assert(sizeof(HostedRect) == 20 && offsetof(HostedRect, color) == 16);
    const auto& wire = app->hosted_wire_commands;
    if (wire.size() > UINT32_MAX / sizeof(HostedRect)) return UI_ERROR_OUT_OF_MEMORY;
    *data = reinterpret_cast<const uint8_t*>(wire.data());
    *size = static_cast<uint32_t>(wire.size() * sizeof(HostedRect));
    return UI_OK;
}

ui_result ui_host_context_menu(ui_app* app, int32_t x, int32_t y)
{
    HostedViewScope scope(app);
    if (!scope.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (x < -32768 || x > 32768 || y < -32768 || y > 32768) { return UI_ERROR_INVALID_ARGUMENT; }
    try { app->context_menu(x, y); return UI_OK; }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    catch (...) { return UI_ERROR_INVALID_STATE; }
}

const uint8_t* ui_host_pixels(ui_app* app, uint32_t* width, uint32_t* height)
{
    if (check(app) != UI_OK) { return nullptr; }
    return dock_app_pixels(app, app->hosted_view, width, height);
}

ui_result ui_host_semantic_action(ui_app* app, uint64_t id, uint32_t action)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (action > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        auto found = std::find_if(app->interactive.begin(), app->interactive.end(), [&](auto* n) { return n->debug_id == id; });
        if (found == app->interactive.end() || !(*found)->is_enabled() || !app->in_scope(*found,app->modal_scope())) { return UI_ERROR_INVALID_STATE; }
        auto* node = *found;
        if (node->visible.right <= node->visible.left || node->visible.bottom <= node->visible.top) { return UI_ERROR_INVALID_STATE; }
        app->assign_focus(node); app->set_window_focus(true); app->keyboard_focus = true; app->dirty = true;
        if (action) { app->key(false, false, 0); }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_snapshot(ui_app* app, char* output, size_t* size)
{
    if (const auto status = check(app); status != UI_OK) { return status; }
    if (!app->headless || !size) { return UI_ERROR_INVALID_ARGUMENT; }
    if (app->dispatching || app->polling || app->closing) { return UI_ERROR_INVALID_STATE; }
    try {
        using docking::json::quote;
        std::ostringstream json;
        json << "{\"version\":1,\"views\":[";
        std::vector<unsigned> ids{0};
        if (app->workspace) { for (const auto& w : app->workspace->layout.floating) { ids.push_back(w.id); } }
        bool comma = false;
        for (unsigned id : ids) {
            auto* target = app->dock_window == id ? app->current : find_window(*app, id);
            if (!target) { continue; }
            WindowScope scope(*app, target);
            if (std::exchange(comma, true)) { json << ','; }
            int x = 0, y = 0;
            if (id && app->workspace) { for (const auto& w : app->workspace->layout.floating) { if (w.id == id) { x = w.bounds.x; y = w.bounds.y; } } }
            json << "{\"id\":" << id << ",\"x\":" << x << ",\"y\":" << y
                 << ",\"width\":" << app->width << ",\"height\":" << app->height << ",\"dpi\":" << app->dpi << ",\"nodes\":[";
            bool node_comma = false;
            // Accessible nodes include disabled controls. Input remains gated by
            // the interactive list and the active modal scope in semantic_action.
            struct Semantic { ui_node* node; bool toolbar; };
            std::vector<Semantic> semantic_nodes;
            std::set<ui_node*> seen;
            const auto include = [&](ui_node* node) {
                if (!seen.insert(node).second) return;
                if (node->kind == UI_COMMAND_BAR) {
                    semantic_nodes.push_back({node, true});
                    if (node->viewport.right <= node->viewport.left) return;
                }
                semantic_nodes.push_back({node, false});
            };
            const auto collect = [&](auto&& self, ui_node* node) -> void {
                if (!node || node->visibility != UI_VISIBLE || (is_popup(node->kind) && !node->value) ||
                    (node->in_overflow && node->parent && !node->parent->expanded)) return;
                if (is_interactive(node->kind) || node->kind == UI_COMMAND_BAR ||
                    (node->kind == UI_ICON && !node->accessible_name.empty()) ||
                    node->kind == UI_TEXT_BLOCK || node->kind == UI_LABEL || node->kind == UI_INFO_BAR ||
                    node->kind == UI_PROGRESS_BAR)
                    include(node);
                for (auto* child : node->children) self(self, child);
            };
            auto* dialog = app->modal_scope();
            collect(collect, dialog ? dialog : app->root);
            for (auto* item : app->interactive) include(item);
            for (auto [node, toolbar] : semantic_nodes) {
                // Floating panels share the document tree, but their controls
                // belong to a single hosted view, including disabled controls.
                if (app->workspace && !app->owns_input(node)) continue;
                if (!app->in_scope(node,dialog) || !node->is_visible() || node->overflow_hidden()) continue;
                const bool more = !toolbar && node->kind == UI_COMMAND_BAR;
                const auto& r = more ? node->viewport : node->visible;
                if (r.right <= r.left || r.bottom <= r.top) { continue; }
                const char* role = toolbar ? "toolbar" : node->kind == UI_ICON ? "img" :
                    node->kind == UI_DOCUMENT_VIEW ? "article" : node->kind == UI_TEXT_BLOCK || node->kind == UI_LABEL || node->kind == UI_INFO_BAR ? "status" : is_editor(node->kind) ? "textbox" :
                    node->kind == UI_CHECK_BOX || node->kind == UI_SWITCH || node->kind == UI_TOGGLE_BUTTON ? "checkbox" :
                    node->kind == UI_RADIO_BUTTON ? "radio" : node->kind == UI_SLIDER ? "slider" :
                    node->kind == UI_SPIN_BOX ? "spinbutton" : node->kind == UI_PROGRESS_BAR ? "progressbar" :
                    node->kind == UI_TREE_ITEM ? "treeitem" : node->kind == UI_DATA_GRID_ROW ? "row" : node->kind == UI_LIST_ITEM ? "option" :
                    node->kind == UI_TAB_ITEM ? "tab" : "button";
                std::string label;
                if (more) label = node->display_text().empty() ? "More commands" : utf8_text::encode(node->display_text());
                else if (node->kind == UI_DOCUMENT_VIEW && node->document) label = node->fleck_id;
                else if (node->kind != UI_PASSWORD_BOX) label = utf8_text::encode(node->accessible_label());
                const auto parent = more ? ~node->debug_id : !node->parent ? uint64_t{} :
                    node->parent->kind == UI_COMMAND_BAR ? ~node->parent->debug_id : node->parent->debug_id;
                if (std::exchange(node_comma, true)) { json << ','; }
                json << "{\"id\":\"" << (toolbar ? ~node->debug_id : node->debug_id) << "\",\"parent\":\"" << parent
                     << "\",\"role\":" << quote(role) << ",\"name\":" << quote(is_editor(node->kind) ? (node->fleck_id.empty() ? "Text" : node->fleck_id) : label)
                     << ",\"value\":" << quote(node->kind == UI_PASSWORD_BOX ? "" : label)
                     << ",\"enabled\":" << (node->is_enabled() ? "true" : "false")
                     << ",\"focused\":" << (!toolbar && app->focus == node && app->focused ? "true" : "false")
                     << (more ? ",\"hasPopup\":true" : "")
                     << ",\"checked\":" << (devtools::three_values(node->kind) && node->value == 2 ? "\"mixed\"" : node->value ? "true" : "false")
                     << ",\"minimum\":" << node->minimum << ",\"maximum\":" << node->maximum
                     << ",\"number\":" << node->range_value() << ",\"expanded\":" << (node->expanded ? "true" : "false")
                     << ",\"selected\":" << ((node->kind == UI_TREE_ITEM ? node->tree_selected : node->is_selected_item()) ? "true" : "false")
                     << ",\"x\":" << r.left << ",\"y\":" << r.top << ",\"width\":" << r.right-r.left << ",\"height\":" << r.bottom-r.top << '}';
            }
            json << "]}";
        }
        json << "]}";
        return devtools::copy_json(json.str(), output, size);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_resize(ui_app* app, uint32_t width, uint32_t height, uint32_t dpi)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app,false); status != UI_OK) { return status; }
    // Bound pixel allocation and integer layout arithmetic for untrusted hosts.
    if (!resource_limits::dimensions(width,height) || dpi < 48 || dpi > 768) { return UI_ERROR_INVALID_ARGUMENT; }
    if (app->width != int(width) || app->height != int(height) || app->dpi != dpi) {
        app->hosted_window.scale(app->dpi, dpi);
        if (app->dock_window && app->workspace) {
            for (auto& floating : app->workspace->layout.floating) {
                if (floating.id != app->dock_window) { continue; }
                floating.bounds.x = static_cast<int>(int64_t(floating.bounds.x) * dpi / app->dpi);
                floating.bounds.y = static_cast<int>(int64_t(floating.bounds.y) * dpi / app->dpi);
                floating.bounds.width = int(width); floating.bounds.height = int(height);
            }
        }
        app->width = int(width); app->height = int(height); app->dpi = dpi; app->dirty = true;
        if (!app->dock_window && app->workspace) {
            for (auto& floating : app->workspace->layout.floating) {
                auto* child = find_window(*app, floating.id);
                if (!child || !child->maximized) { continue; }
                auto& bounds = floating.bounds;
                bounds.x = bounds.y = 0;
                bounds.width = child->width = static_cast<int>(uint64_t(width) * child->dpi / dpi);
                const int child_height = static_cast<int>(uint64_t(height) * child->dpi / dpi);
                if (child->hosted_window.minimized_height) { child->hosted_window.minimized_height = child_height; }
                else { bounds.height = child->height = child_height; }
                child->dirty = true;
            }
        }
        if (app->focus) { app->focus->hosted_editor.reveal = true; }
    }
    return UI_OK;
}

ui_result ui_host_set_font(const void* bytes, size_t size)
{
#ifdef SUNFLECK_FREETYPE
    return freetype_set_font(bytes, size);
#else
    (void)bytes; (void)size;
    return UI_ERROR_UNSUPPORTED;
#endif
}

ui_result ui_host_debug_pointer(ui_app* app, uint32_t view_id, ui_pointer_action action, int32_t x, int32_t y)
{
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (!app->debug_picking) { return UI_ERROR_INVALID_STATE; }
    auto* target = find_window(*app, view_id);
    if (!target) { return UI_ERROR_INVALID_ARGUMENT; }
    WindowScope view(*app, target == app ? app->current : target);
    try {
        if (action == UI_POINTER_CANCEL) { return ui_app_set_debug_picking(app, 0); }
        if (action != UI_POINTER_MOVE && action != UI_POINTER_UP) { return UI_ERROR_INVALID_ARGUMENT; }
        if (app->dirty && !app->render(false)) { return UI_ERROR_PLATFORM; }
        if (action == UI_POINTER_UP) {
            app->debug_selection = app->debug_hit(x, y);
            return ui_app_set_debug_picking(app, 0);
        }
        // A highlighted node in a different hosted view must disappear when crossing canvases.
        const auto clear_hover = [&](ui_window_context& window) {
            if (&window != app->current && window.debug_hover) {
                window.debug_hover = 0;
                window.dirty = true;
            }
        };
        clear_hover(*app->main_state);
        for (auto& [id, window] : app->dock_windows) {
            (void)id;
            clear_hover(*window);
        }
        app->update_debug_hover(x, y);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_pointer(ui_app* app, ui_pointer_action action, int32_t x, int32_t y)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (action < UI_POINTER_DOWN || action > UI_POINTER_CANCEL ||
        x < -32768 || x > 32768 || y < -32768 || y > 32768) { return UI_ERROR_INVALID_ARGUMENT; }
    // A hosted pointer call is synchronous. Report a callback failure here
    // once and leave the next gesture ready for a fresh Down.
    const auto previous_error = app->binding_error;
    const auto finish = [&] {
        if (previous_error != UI_OK || app->binding_error == UI_OK) return UI_OK;
        if (app->captured_control || app->host_pointer_down) app->cancel_pointer(x,y);
        return std::exchange(app->binding_error, UI_OK);
    };
    try {
        if (action == UI_POINTER_CANCEL) {
            auto& frame = app->hosted_window;
            if ((frame.drag == 1 || frame.drag == 2) && app->workspace) {
                for (auto& floating : app->workspace->layout.floating) {
                    if (floating.id != app->dock_window) { continue; }
                    floating.bounds = frame.drag_origin;
                    app->width = floating.bounds.width; app->height = floating.bounds.height;
                }
            }
            frame.drag = 0; app->chrome_pressed = UI_DOCK_PART_COUNT;
            app->cancel_pointer(x, y);
            app->dirty = true;
            return finish();
        }
        if (app->dirty && !app->render(false)) {
            app->cancel_pointer(x,y);
            return UI_ERROR_PLATFORM;
        }
        if (previous_error == UI_OK && app->binding_error != UI_OK) return finish();
        if (!app->captured_control && app->workspace && app->dock_window) {
            auto& windows = app->workspace->layout.floating;
            auto floating = std::find_if(windows.begin(), windows.end(), [&](const auto& w) { return w.id == app->dock_window; });
            if (floating != windows.end()) {
                auto& bounds = floating->bounds;
                auto& frame = app->hosted_window;
                app->caption_hover(x, y);
                if (action == UI_POINTER_DOWN && (app->chrome_hover != UI_DOCK_PART_COUNT ||
                    (x >= app->width - 8 && y >= app->height - 8))) {
                    app->chrome_pressed = app->chrome_hover;
                    frame.drag = app->chrome_hover == UI_DOCK_PART_WINDOW_TITLE ? 1 : app->chrome_hover == UI_DOCK_PART_COUNT ? 2 : 3;
                    if ((frame.drag <= 2 && app->maximized) || (frame.drag == 2 && frame.minimized_height)) {
                        frame.drag = 0; app->chrome_pressed = UI_DOCK_PART_COUNT; return UI_OK;
                    }
                    frame.grab_x = x; frame.grab_y = y;
                    if (frame.drag <= 2) { frame.drag_origin = bounds; }
                    app->dirty = true; return UI_OK;
                }
                if (frame.drag) {
                    if (action == UI_POINTER_MOVE && frame.drag == 1) {
                        bounds.x += x - frame.grab_x; bounds.y += y - frame.grab_y;
                        app->dirty = true;
                    } else if (action == UI_POINTER_MOVE && frame.drag == 2) {
                        bounds.width = app->width = std::clamp(frame.drag_origin.width + x - frame.grab_x, 160, int(resource_limits::surface_axis));
                        bounds.height = app->height = std::clamp(frame.drag_origin.height + y - frame.grab_y, 100, std::min(int(resource_limits::surface_axis), int(resource_limits::pixels / bounds.width)));
                        app->dirty = true;
                    } else if (action == UI_POINTER_UP) {
                        const auto pressed = std::exchange(app->chrome_pressed, UI_DOCK_PART_COUNT);
                        frame.drag = 0; app->dirty = true;
                        if (pressed == app->chrome_hover) {
                            if (pressed == UI_DOCK_PART_WINDOW_CLOSE) { app->caption_action(pressed); }
                            else if (pressed == UI_DOCK_PART_WINDOW_MAXIMIZE) {
                                frame.toggle_maximize(bounds, app->maximized, main_window(*app).width, main_window(*app).height);
                                app->width = bounds.width; app->height = bounds.height;
                            } else if (pressed == UI_DOCK_PART_WINDOW_MINIMIZE) {
                                frame.toggle_minimize(bounds, app->window_frame().height + 4);
                                app->height = bounds.height;
                            }
                        }
                    }
                    return UI_OK;
                }
            }
        }
        if (!app->captured_control) app->hover(x, y);
        if (action == UI_POINTER_DOWN) {
            if (app->host_pointer_down) { return UI_ERROR_INVALID_STATE; }
            app->host_pointer_down = true;
            app->set_window_focus(true);
            if (app->focus && app->focus->text_selectable) { app->assign_focus(nullptr); }
            app->pressed_control = app->hovered_control;
            app->begin_drag(x, y);
            app->dirty = true;
        } else if (action == UI_POINTER_MOVE) {
            if (app->pointer_handled(action,x,y)) return finish();
            if (app->dragged_control) { app->update_drag_value(*app->dragged_control, x, y); }
        } else if (std::exchange(app->host_pointer_down, false) || app->captured_control) {
            if (app->end_pointer_event(x,y)) return finish();
            auto* pressed = std::exchange(app->pressed_control, nullptr);
            app->dirty = true;
            if (app->dragged_control) { app->finish_drag(x, y); }
            else if ((app->workspace && app->workspace->drag.prepared) ||
                     (pressed && pressed == app->hovered_control) || !app->root) { app->click(x, y); }
        }
        return finish();
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_set_text_selectable(ui_node* node, uint32_t enabled)
{
    if (!node || node->kind != UI_TEXT_BLOCK || enabled > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    if (const auto status = check(node->owner); status != UI_OK) { return status; }
    if (!node->applying_property) {
        ui_binding_value v{}; v.kind=UI_VALUE_BOOL; v.integer=enabled;
        return ui_node_set_property(node,UI_PROPERTY_IS_TEXT_SELECTION_ENABLED,&v);
    }
    if (node->text_selectable != bool(enabled)) {
        node->text_selectable = enabled != 0;
        node->clear_selection();
        node->owner->dirty = true;
    }
    return UI_OK;
}

ui_result ui_host_selected_text(ui_app* app, char* output, size_t* size)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    try {
        auto* node = app->focus;
        std::string selected;
        if (node && node->text_selectable && node->accepts_input()) {
            const auto& text = node->display_text();
            const auto [first, last] = node->selection(text.size());
            selected = utf8_text::encode(std::wstring_view(text).substr(first, last - first));
        }
        return devtools::copy_json(selected, output, size);
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_drag(ui_app* app, ui_drag_action action, int32_t x, int32_t y,
                       ui_drop_kind kind, uint32_t allowed, const ui_drop_data* data, ui_drop_effect* effect)
{
    if (!effect) return UI_ERROR_INVALID_ARGUMENT;
    *effect = UI_DROP_EFFECT_NONE;
    if (auto status = check(app); status != UI_OK) return status;
    HostedViewScope view(app);
    if (!view.valid) return UI_ERROR_INVALID_STATE;
    if (auto status = check_host(app); status != UI_OK) return status;
    if (action < UI_DRAG_ENTER || action > UI_DRAG_DROP ||
        (action != UI_DRAG_LEAVE && kind != UI_DROP_TEXT && kind != UI_DROP_FILES && kind != UI_DROP_OBJECT) ||
        (allowed & ~drop_effects) || (action != UI_DRAG_DROP && data)) {
        if (action == UI_DRAG_DROP) leave_drop(*app,*app);
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if ((action == UI_DRAG_MOVE || action == UI_DRAG_DROP) && !app->drop_active) return UI_ERROR_INVALID_STATE;
    try {
        if (action == UI_DRAG_DROP) {
            const auto valid = [&] {
                if (!data || data->kind != kind) return false;
                if (kind == UI_DROP_OBJECT) return data->owner == app;
                if (kind == UI_DROP_TEXT) {
                    if (!data->text) return false;
                    (void)utf8_text::decode(data->text);
                } else {
                    if (!data->paths || !data->count) return false;
                    for (uint32_t i = 0; i < data->count; ++i) {
                        if (!data->paths[i] || !*data->paths[i]) return false;
                        (void)utf8_text::decode(data->paths[i]);
                    }
                }
                return true;
            };
            if (!valid()) { leave_drop(*app,*app); return UI_ERROR_INVALID_ARGUMENT; }
        }
        if (action != UI_DRAG_LEAVE && app->dirty && !app->render(false)) {
            leave_drop(*app,*app);
            return UI_ERROR_PLATFORM;
        }
        *effect = deliver_drag(*app,action,x,y,kind,allowed,data);
        return UI_OK;
    } catch (const std::bad_alloc&) { leave_drop(*app,*app); return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { leave_drop(*app,*app); return UI_ERROR_INVALID_ARGUMENT; }
      catch (...) { leave_drop(*app,*app); return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_scroll(ui_app* app, int32_t x, int32_t y, int32_t dy)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (x < -32768 || x > 32768 || y < -32768 || y > 32768 || dy < -32768 || dy > 32768) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        if (app->dirty && !app->render(false)) { return UI_ERROR_PLATFORM; }
        app->scroll_nodes(dy, x, y, false);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_key_down(ui_app* app, unsigned key, unsigned modifiers, uint32_t repeat, uint32_t* handled)
{
    if (!app || !handled || repeat > 1 || modifiers >= 8 ||
        !(key == UI_KEY_BACKSPACE || key == UI_KEY_TAB || key == UI_KEY_ENTER || key == UI_KEY_ESCAPE ||
          (key >= 32 && key <= 126) || (key >= UI_KEY_LEFT && key <= UI_KEY_PAGE_DOWN) ||
          (key >= UI_KEY_F1 && key <= UI_KEY_F24))) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = check(app); status != UI_OK) return status;
    HostedViewScope view(app);
    if (!view.valid) return UI_ERROR_INVALID_STATE;
    if (auto status = check_host(app); status != UI_OK) return status;
    *handled = 0;
    try {
        if (app->dirty && !app->render(false)) return UI_ERROR_PLATFORM;
        if (key >= 'a' && key <= 'z') key -= 'a' - 'A';
        ui_result result = UI_OK;
        if (app->route_key(key, modifiers, repeat != 0, result)) {
            *handled = 1;
            return result;
        }
        if (key == UI_KEY_TAB) app->key(true, (modifiers & UI_KEY_SHIFT) != 0, 0);
        else if (key == UI_KEY_LEFT || key == UI_KEY_RIGHT || key == UI_KEY_DOWN || key == UI_KEY_UP)
            app->key(false, false, key == UI_KEY_LEFT || key == UI_KEY_UP ? -5 : 5, true, key >= UI_KEY_UP);
        else if ((key == UI_KEY_SPACE || key == UI_KEY_ENTER) && app->focus && !is_editor(app->focus->kind))
            app->key(false, false, 0);
        else if ((key == UI_KEY_HOME || key == UI_KEY_END) && ui_app::command_bar_of(app->focus))
            app->command_edge(key == UI_KEY_END);
        else if (key == UI_KEY_ESCAPE && (app->host_pointer_down || app->dragged_control)) {
            *handled = 1;
            return ui_host_pointer(app, UI_POINTER_CANCEL, 0, 0);
        } else return UI_OK;
        *handled = 1;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_key_gesture(ui_app* app,unsigned key,unsigned modifiers,uint32_t* handled)
{
    if (!handled || !fleck::valid_gesture(key,modifiers)) return UI_ERROR_INVALID_ARGUMENT;
    return ui_host_key_down(app, key, modifiers, 0, handled);
}

ui_result ui_host_key_event(ui_app* app, ui_host_key key, uint32_t shift)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (key < UI_HOST_TAB || key > UI_HOST_END || shift > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        if (app->dirty && !app->render(false)) { return UI_ERROR_PLATFORM; }
        constexpr unsigned keys[] = {UI_KEY_TAB, UI_KEY_ENTER, UI_KEY_LEFT, UI_KEY_RIGHT, UI_KEY_ESCAPE,
                                    UI_KEY_LEFT, UI_KEY_RIGHT, UI_KEY_UP, UI_KEY_DOWN, UI_KEY_HOME, UI_KEY_END};
        ui_result result = UI_OK;
        if (app->route_key(keys[key], shift ? UI_KEY_SHIFT : 0, false, result)) return result;
        if (key == UI_HOST_ESCAPE) {
            return ui_host_pointer(app, UI_POINTER_CANCEL, 0, 0);
        }
        if (key == UI_HOST_HOME || key == UI_HOST_END) {
            app->command_edge(key == UI_HOST_END);
        } else if (key >= UI_HOST_LEFT) {
            app->key(false,false,key == UI_HOST_LEFT || key == UI_HOST_UP ? -5 : 5,true,key == UI_HOST_UP || key == UI_HOST_DOWN);
        } else {
            app->key(key == UI_HOST_TAB, shift != 0, key == UI_HOST_PREVIOUS ? -5 : key == UI_HOST_NEXT ? 5 : 0);
        }
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_focus(ui_app* app, uint32_t focused)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (focused > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    app->set_window_focus(focused != 0);
    app->dirty = true;
    if (focused && app->dock_window && app->workspace) {
        auto& floating = app->workspace->layout.floating;
        auto found = std::find_if(floating.begin(), floating.end(), [&](const auto& w) { return w.id == app->dock_window; });
        if (found != floating.end()) { std::rotate(found, std::next(found), floating.end()); }
    }
    if (!focused) {
        app->dismiss_commands(-1,-1);
        return ui_host_pointer(app, UI_POINTER_CANCEL, 0, 0);
    }
    return UI_OK;
}

ui_result ui_host_text_read(ui_app* app, ui_host_text_state* state)
{
    HostedViewScope view(app);
    if (!view.valid) { return UI_ERROR_INVALID_STATE; }
    if (const auto status = check_host(app); status != UI_OK) { return status; }
    if (!state || state->struct_size != sizeof(*state) || state->version != 1) { return UI_ERROR_INVALID_ARGUMENT; }
    HostedDispatch dispatch(*app);
    try {
        if (app->dirty) {
            if (!app->render(false)) { return UI_ERROR_PLATFORM; }
            // A geometry query must not consume the frame that the host still
            // needs to present. Poll(0) will report it on the next host tick.
            app->dirty = true;
        }
        auto* node = app->focus;
        if (!app->focused || !node || !is_editor(node->kind) || !node->is_enabled() ||
            std::find(app->interactive.begin(), app->interactive.end(), node) == app->interactive.end() ||
            node->visible.right <= node->visible.left || node->visible.bottom <= node->visible.top) { node = nullptr; }
        auto& edit = app->host_text;
        edit.observe(node);
        *state = {}; state->struct_size = sizeof(*state); state->version = 1;
        if (!node) { return UI_OK; }
        state->active = 1; state->session = edit.id; state->revision = edit.revision;
        state->multiline = app->allows_line_breaks(*node); state->password = node->kind == UI_PASSWORD_BOX;
        state->left = node->bounds.left; state->top = node->bounds.top; state->right = node->bounds.right; state->bottom = node->bounds.bottom;
        state->clip_left = node->visible.left; state->clip_top = node->visible.top; state->clip_right = node->visible.right; state->clip_bottom = node->visible.bottom;
        // A transparent host editor must leave the clear affordance to the native hit tester.
        if (node->clear_button_hit.right > node->clear_button_hit.left)
            state->clip_right = std::min(state->clip_right, node->text_bounds.right);
        state->selection_start = edit.start; state->selection_end = edit.end; state->selection_backward = edit.backward;
        state->foreground = app->gallery_style.colors[UI_THEME_TEXT]; state->background = app->gallery_style.colors[UI_THEME_CONTROL];
        const auto font = text_format::effective(*node);
        TextFormatScope font_scope(font);
        state->font_size = int(std::lround(font.size * app->dpi / 96.0));
        if (font.foreground_set) state->foreground = font.foreground;
        state->text_left = node->text_bounds.left; state->text_top = node->text_bounds.top;
        state->text_right = node->text_bounds.right; state->text_bottom = node->text_bounds.bottom;
        state->line_height = text_line_height(app->dpi);
        state->caret_x = node->hosted_editor.caret_x; state->caret_y = node->hosted_editor.caret_y;
        state->scroll_x = node->hosted_editor.scroll_x; state->scroll_y = node->hosted_editor.scroll_y;
        // Context swaps move short strings through inline storage. Return an
        // App-owned snapshot whose address survives restoring the main view.
        app->hosted_text_snapshot = edit.utf8;
        state->text = app->hosted_text_snapshot.c_str(); state->text_size = static_cast<uint32_t>(app->hosted_text_snapshot.size());
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_text_get_options(ui_app* app, uint32_t session, uint32_t* read_only, uint32_t* max_length)
{
    if (!read_only || !max_length) return UI_ERROR_INVALID_ARGUMENT;
    HostedViewScope view(app);
    if (!view.valid) return UI_ERROR_INVALID_STATE;
    if (auto status = check_host(app); status != UI_OK) return status;
    if (!session || session != app->host_text.id || !app->focused || !app->focus ||
        app->focus->debug_id != app->host_text.node_id) return UI_ERROR_INVALID_STATE;
    *read_only = app->focus->read_only;
    *max_length = app->focus->max_length;
    return UI_OK;
}

ui_result ui_host_text_update(ui_app* app, uint32_t session, uint32_t revision,
    const char* utf8, uint32_t size, uint32_t first, uint32_t last, uint32_t backward)
{
    HostedViewScope host_scope(app);
    if (!host_scope.valid) { return UI_ERROR_INVALID_STATE; }
    ui_host_text_state state{}; state.struct_size = sizeof(state); state.version = 1;
    if (const auto status = ui_host_text_read(app, &state); status != UI_OK) { return status; }
    if (!state.active || state.session != session || state.revision != revision) { return UI_ERROR_INVALID_STATE; }
    if ((!utf8 && size) || size > app->limits.host_input_bytes || first > last || backward > 1) { return UI_ERROR_INVALID_ARGUMENT; }
    try {
        auto text = hosted_text::decode(std::string_view(utf8 ? utf8 : "", size));
        if (!state.multiline && text.find_first_of(L"\r\n") != std::wstring::npos) { return UI_ERROR_INVALID_ARGUMENT; }
        const auto start = hosted_text::native_offset(text, first);
        const auto end = hosted_text::native_offset(text, last);
        auto& node = *app->focus;
#ifdef _WIN32
        const auto font = text_format::effective(node);
        TextFormatScope font_scope(font);
#endif
        if (!editor_boundary(text, start) || (start != end && !editor_boundary(text, end))) return UI_ERROR_INVALID_ARGUMENT;
        HostedDispatch dispatch(*app);
        if (node.text != text) {
            if (node.read_only) return UI_ERROR_INVALID_STATE;
            app->edit_snapshot(node,text,{start,end,backward != 0});
            if (node.text != text) {
                const auto actual = ui_app::edit_selection(node);
                first = hosted_text::utf16_offset(node.text,actual.first);
                last = hosted_text::utf16_offset(node.text,actual.last);
                backward = actual.backward;
            }
        } else node.set_text_selection(start,end,backward != 0);
        app->host_text.accept(node, first, last, backward);
        app->reset_caret();
        return UI_OK;
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}


ui_result ui_host_text_preview(ui_app* app, uint32_t session, uint32_t revision,
    const char* utf8, uint32_t size, const ui_host_composition_range* range)
{
    if (!range || range->struct_size != sizeof(*range) || range->version != 1) { return UI_ERROR_INVALID_ARGUMENT; }
    const auto first = range->selection_start, last = range->selection_end, backward = range->backward;
    const auto composition_first = range->composition_start, composition_last = range->composition_end;
    HostedViewScope host_scope(app);
    if (!host_scope.valid) { return UI_ERROR_INVALID_STATE; }
    ui_host_text_state state{}; state.struct_size = sizeof(state); state.version = 1;
    if (const auto status = ui_host_text_read(app, &state); status != UI_OK) { return status; }
    if (!state.active || state.session != session || state.revision != revision) { return UI_ERROR_INVALID_STATE; }
    if ((!utf8 && size) || size > app->limits.host_input_bytes || first > last || backward > 1 || composition_first > composition_last) {
        return UI_ERROR_INVALID_ARGUMENT;
    }
    if (app->focus->read_only) return UI_ERROR_INVALID_STATE;
    try {
        auto text = hosted_text::decode(std::string_view(utf8 ? utf8 : "", size));
        if (!state.multiline && text.find_first_of(L"\r\n") != std::wstring::npos) { return UI_ERROR_INVALID_ARGUMENT; }
        const auto start = hosted_text::native_offset(text, first), end = hosted_text::native_offset(text, last);
        const auto cs = hosted_text::native_offset(text, composition_first), ce = hosted_text::native_offset(text, composition_last);
#ifdef _WIN32
        const auto font = text_format::effective(*app->focus);
        TextFormatScope font_scope(font);
#endif
        for (auto offset : {start, end, cs, ce})
            if (!editor_boundary(text, offset)) return UI_ERROR_INVALID_ARGUMENT;
        auto& view = app->focus->hosted_editor;
        view.draft = std::move(text); view.active = true; view.composing = true; view.reveal = true;
        view.first = start; view.last = end; view.caret = backward ? start : end;
        view.composition_first = cs; view.composition_last = ce;
        app->reset_caret();
        return UI_OK;
    } catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
      catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_text_hit_test(ui_app* app, uint32_t session, uint32_t revision,
    int32_t x, int32_t y, uint32_t* offset)
{
    if (!offset || x < -32768 || x > 32768 || y < -32768 || y > 32768) { return UI_ERROR_INVALID_ARGUMENT; }
    HostedViewScope host_scope(app);
    if (!host_scope.valid) { return UI_ERROR_INVALID_STATE; }
    ui_host_text_state state{}; state.struct_size = sizeof(state); state.version = 1;
    if (const auto status = ui_host_text_read(app, &state); status != UI_OK) { return status; }
    if (!state.active || state.session != session || state.revision != revision) { return UI_ERROR_INVALID_STATE; }
    try {
        const auto& node = *app->focus;
        const auto& text = node.hosted_editor.composing ? node.hosted_editor.draft : node.text;
        const auto local = ui_app::layout_point(node,x,y);
        const TextStop* nearest = nullptr;
        double best_y = std::numeric_limits<double>::infinity(), best_x = best_y;
        // Stops can include a distant caret and its navigation neighbours.
        // Rank by line first and only inspect the text for a better candidate.
        for (const auto& stop : node.text_stops) {
            const double dy = std::abs(stop.y + int(state.line_height) / 2 - local.y);
            if (dy > best_y) continue;
            const double dx = std::abs(stop.x - local.x);
            if (dy == best_y && dx >= best_x) continue;
            if (stop.index > text.size() || (stop.index < text.size() && ui_app::low_surrogate(text[stop.index]))) continue;
            nearest = &stop;
            best_y = dy;
            best_x = dx;
        }
        *offset = hosted_text::utf16_offset(text, nearest ? nearest->index : text.size());
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_host_text_scroll(ui_app* app, uint32_t session, uint32_t revision, int32_t dx, int32_t dy)
{
    if (dx < -32768 || dx > 32768 || dy < -32768 || dy > 32768) { return UI_ERROR_INVALID_ARGUMENT; }
    HostedViewScope host_scope(app);
    if (!host_scope.valid) { return UI_ERROR_INVALID_STATE; }
    ui_host_text_state state{}; state.struct_size = sizeof(state); state.version = 1;
    if (const auto status = ui_host_text_read(app, &state); status != UI_OK) { return status; }
    if (!state.active || state.session != session || state.revision != revision) { return UI_ERROR_INVALID_STATE; }
    auto& view = app->focus->hosted_editor;
#ifdef _WIN32
    // Centered or right-aligned overflowing text can start left of zero.
    // DirectWrite clamps the requested offset to the actual layout extent.
    view.scroll_x = int(std::clamp<int64_t>(int64_t(view.scroll_x) + dx, -100000000, 100000000));
#else
    view.scroll_x = std::clamp(view.scroll_x + dx, 0, 100000000);
#endif
    view.scroll_y = std::clamp(view.scroll_y + dy, 0, 100000000);
    view.reveal = false; app->dirty = true;
    return UI_OK;
}

const uint8_t* ui_app_pixels(const ui_app* app, uint32_t* width, uint32_t* height)
{
    if (check(app) != UI_OK || !app->headless || app->pixels.empty() || !width || !height) {
        return nullptr;
    }
    *width = app->width;
    *height = app->height;
    return app->pixels.data();
}

ui_result dock_app_check(ui_app* app)
{
    const auto status = check(app);
    if (status != UI_OK) { return status; }
    return main_window(*app).closing ? UI_ERROR_INVALID_STATE : UI_OK;
}
ui_result dock_app_check_workspace(ui_dock* dock)
{
    if (const auto status = check(dock->owner); status != UI_OK) { return status; }
    SessionScope scope(*dock->owner, dock->host->window_owner);
    return dock_app_check(dock->owner);
}
ui_result dock_app_pointer(ui_dock* dock, unsigned window, ui_pointer_action action, int x, int y)
{
    auto* app = dock->owner;
    SessionScope scope(*app, dock->host->window_owner);
    if (app->workspace.get() != dock) { return UI_ERROR_INVALID_STATE; }
    if (!dock->views.contains(window)) { return UI_ERROR_INVALID_ARGUMENT; }
    docking::pointer(*dock, window, action, x, y);
    return UI_OK;
}
const uint8_t* dock_workspace_pixels(ui_dock* dock, unsigned window, uint32_t* width, uint32_t* height)
{
    SessionScope scope(*dock->owner, dock->host->window_owner);
    return dock->owner->workspace.get() == dock ? dock_app_pixels(dock->owner, window, width, height) : nullptr;
}
uint32_t dock_app_callback(ui_dock& dock, ui_dock_item* item, ui_dock_event_kind event)
{
    SessionScope scope(*dock.owner, dock.host->window_owner);
    dock.notifying = true;
    uint32_t result = 1;
    try { result = dock.callback(&dock, item, event, dock.callback_context); } catch (...) { }
    dock.notifying = false;
    return result;
}
ui_dock* dock_app_workspace(ui_app* app) { return app->workspace.get(); }
void dock_app_set_workspace(ui_app* app, std::unique_ptr<ui_dock> dock) { app->workspace = std::move(dock); }
void dock_app_dirty(ui_app* app)
{
    binding_app_dirty(app);
}
docking::Theme& dock_app_theme(ui_app* app) { return app->theme_resource; }
std::map<std::string, docking::Skin>& dock_app_skins(ui_app* app) { return app->dock_skins; }
void dock_app_apply_theme(ui_app* app, docking::Theme theme)
{
    app->gallery_style = theme.palette; app->theme_shape = theme.shape; app->theme_resource = std::move(theme); dock_app_dirty(app);
}
ui_node* dock_app_root(ui_dock* dock)
{
    SessionScope scope(*dock->owner, dock->host->window_owner);
    return main_window(*dock->owner).root;
}
const uint8_t* dock_app_pixels(ui_app* app, unsigned window, uint32_t* width, uint32_t* height)
{
    if (!app->headless || !width || !height) { return nullptr; }
    auto* context = find_window(*app, window);
    if (!context) { return nullptr; }
    if (app->hosted_command_rendering && context->pixels.empty() && !context->hosted_commands.empty()) {
        try { context->pixels.render(context->width, context->height, context->hosted_commands); }
        catch (...) { return nullptr; }
    }
    if (context->pixels.empty()) { return nullptr; }
    *width = context->width; *height = context->height; return context->pixels.data();
}
bool dock_app_locate(ui_app* app, unsigned source, int x, int y, unsigned& target, int& tx, int& ty)
{
    auto* origin = find_window(*app, source);
    if (!origin || !app->workspace) { return false; }
    int sx = x, sy = y;
#ifdef SUNFLECK_MACOS
    double screen_x = x, screen_y = y;
    if (origin->window) { origin->window->convert_point(screen_x, screen_y, true); }
#endif
#ifdef _WIN32
    if (!app->headless) { POINT point{x, y}; ClientToScreen(origin->window, &point); sx = point.x; sy = point.y; }
#elif defined(SUNFLECK_X11)
    if (!app->headless) { Window child = 0; XTranslateCoordinates(origin->display, origin->window, DefaultRootWindow(origin->display), x, y, &sx, &sy, &child); }
#endif
    if (app->headless && source) {
        for (const auto& w : app->workspace->layout.floating) { if (w.id == source) { sx += w.bounds.x; sy += w.bounds.y; } }
    }
    std::vector<unsigned> ids;
    for (const auto& floating : app->workspace->layout.floating) { ids.push_back(floating.id); }
    std::reverse(ids.begin(), ids.end()); ids.push_back(0);
    for (const auto id : ids) {
        if (id == source && source && app->workspace->drag.window_move) { continue; }
        auto* context = find_window(*app, id);
        if (!context || !context->opened) { continue; }
        int local_x = sx, local_y = sy;
#ifdef _WIN32
        if (!app->headless) {
            POINT point{sx, sy}; ScreenToClient(context->window, &point); local_x = point.x; local_y = point.y;
            const auto hit = WindowFromPoint(POINT{sx, sy});
            const bool through_source = app->workspace->drag.window_move && hit == origin->window;
            if (hit != context->window && hit != app->dock_overlay && !through_source && !IsChild(context->window, hit) && context->dock_window != source) { continue; }
        }
#elif defined(SUNFLECK_X11)
        if (!app->headless) { Window child = 0; XTranslateCoordinates(context->display, DefaultRootWindow(context->display), context->window, sx, sy, &local_x, &local_y, &child); }
#elif defined(SUNFLECK_MACOS)
        if (!app->headless) {
            if (!context->window || !context->window->visible()) { continue; }
            double cx = screen_x, cy = screen_y;
            context->window->convert_point(cx, cy, false);
            local_x = static_cast<int>(std::floor(cx));
            local_y = static_cast<int>(std::floor(cy));
        }
#endif
        if (app->headless && id) { for (const auto& w : app->workspace->layout.floating) { if (w.id == id) { local_x -= w.bounds.x; local_y -= w.bounds.y; } } }
        const auto view = app->workspace->views.find(id);
        if (view != app->workspace->views.end() && ui_app::contains(view->second.area, local_x, local_y)) {
            target = id; tx = local_x; ty = local_y; return true;
        }
    }
    return false;
}
ui_rect dock_app_screen(ui_app* app, unsigned window, int x, int y)
{
    auto* context = find_window(*app, window);
    if (!context) { return {x, y, 480, 320}; }
#ifdef _WIN32
    if (!app->headless) { POINT point{x, y}; ClientToScreen(context->window, &point); x = MulDiv(point.x, 96, context->dpi); y = MulDiv(point.y, 96, context->dpi); }
#elif defined(SUNFLECK_X11)
    if (!app->headless) { Window child = 0; int sx = x, sy = y; XTranslateCoordinates(context->display, context->window, DefaultRootWindow(context->display), x, y, &sx, &sy, &child); x = sx * 96 / static_cast<int>(context->dpi); y = sy * 96 / static_cast<int>(context->dpi); }
#elif defined(SUNFLECK_MACOS)
    if (context->window) {
        double sx = x, sy = y;
        context->window->convert_point(sx, sy, true);
        x = static_cast<int>(std::lround(sx));
        y = static_cast<int>(std::lround(sy));
    }
#endif
    return {x, y, 480, 320};
}

namespace {
ui_result document_check(ui_node* node) {
    if(!node || node->kind!=UI_DOCUMENT_VIEW) return UI_ERROR_INVALID_ARGUMENT;
    const auto result=check(node->owner); if(result!=UI_OK) return result;
    return node->document?UI_OK:UI_ERROR_INVALID_STATE;
}
ui_result document_string(const std::string& value,char* output,size_t* size) {
    if(!size) return UI_ERROR_INVALID_ARGUMENT;
    const auto required=value.size()+1;
    if(!output) {*size=required;return UI_OK;}
    if(*size<required) {*size=required;return UI_ERROR_INVALID_ARGUMENT;}
    std::memcpy(output,value.c_str(),required);*size=required;return UI_OK;
}
}
ui_result ui_document_load(ui_node* node,const char* json,size_t size) {
    if(!node||node->kind!=UI_DOCUMENT_VIEW||!json) return UI_ERROR_INVALID_ARGUMENT;
    if(auto result=check(node->owner);result!=UI_OK) return result;
    try {auto next=document::parse(std::string_view(json,size));node->document=std::move(next);node->offset=0;binding_app_dirty(node->owner);return UI_OK;}
    catch(const std::bad_alloc&) {return UI_ERROR_OUT_OF_MEMORY;} catch(...) {return UI_ERROR_INVALID_ARGUMENT;}
}
ui_result ui_document_scroll_to(ui_node* node,const char* heading) {
    if(auto r=document_check(node);r!=UI_OK) return r;
    if(!heading) return UI_ERROR_INVALID_ARGUMENT;
    try {
        if(std::none_of(node->document->blocks.begin(),node->document->blocks.end(),[&](const auto& b){return b.id==heading;})) return UI_ERROR_INVALID_ARGUMENT;
        if(node->scroll_state) node->scroll_state->origin|=UI_SCROLL_PROGRAMMATIC;
        node->document->pending_anchor=heading;binding_app_dirty(node->owner);return UI_OK;
    } catch(const std::bad_alloc&) {return UI_ERROR_OUT_OF_MEMORY;}
}
ui_result ui_document_set_scroll(ui_node* node,int32_t offset) {
    if(auto r=document_check(node);r!=UI_OK) return r;
    if(offset<0) return UI_ERROR_INVALID_ARGUMENT;
    node->document->pending_anchor.clear();
    if(node->scroll_state) node->scroll_state->origin|=UI_SCROLL_PROGRAMMATIC;
    node->offset=offset;binding_app_dirty(node->owner);return UI_OK;
}
ui_result ui_document_get_scroll(ui_node* node,int32_t* offset) {
    if(auto r=document_check(node);r!=UI_OK) return r;
    if(!offset) return UI_ERROR_INVALID_ARGUMENT;*offset=static_cast<int32_t>(std::lround(node->offset));return UI_OK;
}
ui_result ui_document_selection(ui_node* node,char* text,size_t* size) {
    if(auto r=document_check(node);r!=UI_OK) return r;
    try {return document_string(document::selected(*node->document),text,size);}
    catch(const std::bad_alloc&) {return UI_ERROR_OUT_OF_MEMORY;} catch(...) {return UI_ERROR_INVALID_STATE;}
}
ui_result ui_document_select_all(ui_node* node) {
    if(auto r=document_check(node);r!=UI_OK) return r;
    node->document->first=0;node->document->last=node->document->plain.size();binding_app_dirty(node->owner);return UI_OK;
}
ui_result ui_document_take_event(ui_node* node,ui_document_event* event,char* text,size_t* size) {
    if(auto r=document_check(node);r!=UI_OK) return r;
    if(!event) return UI_ERROR_INVALID_ARGUMENT;
    *event=node->document->event;
    auto r=document_string(node->document->event_value,text,size);
    if(r==UI_OK&&text) {node->document->event=UI_DOCUMENT_NONE;node->document->event_value.clear();}return r;
}
ui_result ui_document_scroll_horizontal(ui_node* node,int32_t x,int32_t y,int32_t delta) {
    if(auto r=document_check(node);r!=UI_OK) return r;
    if(delta < -32768 || delta > 32768) return UI_ERROR_INVALID_ARGUMENT;
    try {document::horizontal(*node,x,y,delta);binding_app_dirty(node->owner);return UI_OK;}
    catch(const std::bad_alloc&) {return UI_ERROR_OUT_OF_MEMORY;}
}
ui_result ui_document_set_font(uint32_t role,const void* bytes,size_t size) {
#ifdef SUNFLECK_FREETYPE
    return freetype_document_font(role,bytes,size);
#else
    (void)role;(void)bytes;(void)size;return UI_ERROR_UNSUPPORTED;
#endif
}

components::Registry& components::registry(ui_app* app) { return app->component_registry; }

ui_result ui_component_apply_template(ui_component* component, const char* namespace_uri, const char* name, ui_fleck_diagnostic* diagnostic)
{
    if (!component || component->destroyed || !component->host || !component->is_control || !namespace_uri || !name) { return UI_ERROR_INVALID_ARGUMENT; }
    auto* app = component->host->owner;
    if (auto status = check(app); status != UI_OK) { return status; }
    if (app->dispatching || app->polling || app->current_action) { return UI_ERROR_INVALID_STATE; }
    ui_fleck_diagnostic local{}; if (!diagnostic) { diagnostic = &local; } *diagnostic = {};
    auto* host = component->host;
    SessionScope session(*app, host->window_owner);
    // Template callbacks can see staged parts. Attaching live children to
    // them would leave dangling parent links if the template is rejected.
    TreeEditScope edit(*app);
    decltype(host->children) saved_children;
    bool saved = false, callback_started = false;
    try {
        saved_children = host->children;
        saved = true;
        components::Key selected_template{namespace_uri, name};
        auto declaration = component->declaration;
        declaration.template_namespace = namespace_uri; declaration.template_name = name;
        components::expand(app->component_registry, declaration);
        std::vector<std::unique_ptr<ui_node>> staged;
        FleckNames named;
        std::vector<FleckAnchor> anchors;
        std::size_t offset = 0;
        auto* root = stage_fleck_node(app, declaration.children.front(), host, staged, named, anchors, offset,
                                     binding_data_context(*component->host), component->shared_from_this());
        for (const auto& anchor : anchors) {
            if (!named.resolve(anchor)) throw std::range_error("Invalid template anchor");
        }
        size_t index = 0;
        auto bind = [&](auto& self, const fleck::Element& element) -> void {
            auto& node = *staged[index++];
            auto* model = binding_data_context(node);
            if (components::bind(node, element, model) != UI_OK) { throw std::range_error("Invalid template binding"); }
            for (const auto& child : element.children) { self(self, child); }
        };
        bind(bind, declaration.children.front());
        auto* new_presenter = items_destination(*host,*root);
        // Generated rows project the live ItemTemplate into the frame after
        // expansion. It is not part of the control declaration. The closed
        // ComboBox selection, like tree descendants, lives beside the frame.
        ui_node* projection = nullptr;
        if (host->collection_item_id) {
            for (auto& part : staged) part->collection_item_id = host->collection_item_id;
            if (host->realized_template && !saved_children.empty()) {
                projection = projected_child(*host, *saved_children.front());
                if (!projection || !projection->parent || projection->parent->children.size() != 1)
                    throw std::range_error("Missing projected item content");
            }
        }
        std::set<ui_node*> old;
        const bool transfer = new_presenter && host->items_presenter && new_presenter->children.empty();
        auto collect = [&](auto& self, ui_node* node) -> void {
            if (node == projection) return;
            if (node->attached_by_app) throw std::range_error("Detach programmatic children before replacing their template");
            old.insert(node);
            if (transfer && node == host->items_presenter) return;
            for (auto* child : node->children) self(self,child);
        };
        const bool header = host->kind == UI_TREE_ITEM && host->tree_header;
        if (header || host->selection_visual()) {
            collect(collect, saved_children.front());
            host->children.front() = root;
        } else {
            for (auto* child : saved_children) collect(collect, child);
            host->children = {root};
        }
        auto* destination = projection ? content_destination(*host) : nullptr;
        if (destination && !destination->children.empty())
            throw std::range_error("Static child conflicts with ItemTemplate");
        if (host->content_template && !content_destination(*host)->children.empty())
            throw std::range_error("Static child conflicts with ContentTemplate");
        for (const auto& part : component->type->parts) {
            ui_node* found = nullptr;
            const auto status = ui_component_find_template_part(component, part.name.c_str(), &found);
            if ((status != UI_OK && part.required) || (found && found->public_kind() != part.kind)) { throw std::range_error("Missing or incompatible template part: " + part.name); }
        }
        for (auto& node : staged) { components::validate_parts(*node); }
        for (auto& node : staged) { components::mount(*node); }
        if (component->type->lifecycle) {
            struct CallbackGuard { ui_app* app; bool previous; ~CallbackGuard() { app->dispatching = previous; } } guard{app, std::exchange(app->dispatching, true)};
            callback_started = true;
            if (component->type->lifecycle(component, UI_COMPONENT_TEMPLATE_APPLIED, component->type->context) != UI_OK) { throw std::range_error("Template callback failed"); }
        }
        auto* page = &app->fleck_page;
        if (std::find(page->nodes.begin(), page->nodes.end(), host) == page->nodes.end()) {
            auto found = std::find_if(app->inactive_fleck_pages.begin(), app->inactive_fleck_pages.end(), [&](const auto& candidate) { return std::find(candidate.nodes.begin(), candidate.nodes.end(), host) != candidate.nodes.end(); });
            page = found == app->inactive_fleck_pages.end() ? nullptr : &*found;
        }
        app->nodes.reserve(app->nodes.size() + staged.size());
        if (page) { page->nodes.reserve(page->nodes.size() + staged.size()); page->named.reserve(page->named.size() + named.ordered.size()); }
        if (transfer) {
            new_presenter->children.swap(host->items_presenter->children);
            for (auto* child : new_presenter->children) child->parent = new_presenter;
        }
        if (projection) {
            destination->children.swap(projection->parent->children);
            projection->parent = destination;
        }
        host->layout_children.clear();
        if (header) host->tree_header = root;
        host->items_presenter = new_presenter;
        cancel_retired_capture(*app, [&](ui_node* node) { return old.contains(node); });
        for (auto* node : old) { components::shutdown(*node); }
        retire_visual_nodes(app, old, page);
        for (auto& node : staged) { node->source = host->source; if (page) { page->nodes.push_back(node.get()); } app->nodes.push_back(std::move(node)); }
        if (page) { page->named.insert(page->named.end(), named.ordered.begin(), named.ordered.end()); }
        declaration.children = std::move(declaration.supplied_content);
        component->declaration = std::move(declaration);
        component->selected_template = std::move(selected_template);
        if (host->content_template) {
            host->content_template->visual.reset();
            queue_items_refresh(*host);
        }
        binding_app_dirty(app);
        return UI_OK;
    } catch (const std::exception& error) {
        if (saved) { host->children = std::move(saved_children); }
        // Let behavior code reacquire parts from the retained template after a rejected callback.
        if (callback_started && component->type->lifecycle) {
            const bool previous = std::exchange(app->dispatching, true);
            try { (void)component->type->lifecycle(component, UI_COMPONENT_TEMPLATE_APPLIED, component->type->context); } catch (...) { }
            app->dispatching = previous;
        }
        fleck::report({}, 0, UI_FLECK_VALUE, error.what(), *diagnostic); return UI_ERROR_INVALID_ARGUMENT;
    }
}

ui_result ui_component_create(ui_app* app, const char* namespace_uri, const char* name, ui_model* model, ui_component** component, ui_fleck_diagnostic* diagnostic) {
    if(auto status=check(app);status!=UI_OK){return status;}
    if(!namespace_uri||!name||!component||(model&&model->owner!=app)||app->dispatching){return UI_ERROR_INVALID_ARGUMENT;}*component=nullptr;
    ui_fleck_diagnostic local{};if(!diagnostic){diagnostic=&local;}*diagnostic={};
    try {
        fleck::Element element;element.type_namespace=namespace_uri;element.type_name=name;element.kind=UI_PANEL;
        components::expand(app->component_registry,element);
        std::vector<std::unique_ptr<ui_node>> staged;FleckNames named;std::vector<FleckAnchor> anchors;size_t offset=0;
        auto* root=stage_fleck_node(app,element,nullptr,staged,named,anchors,offset,model);
        for (const auto& anchor : anchors) {
            if (!named.resolve(anchor)) throw std::range_error("Invalid component anchor");
        }
        size_t index=0;
        auto bind=[&](auto& self,const fleck::Element& declaration)->void{
            auto& node=*staged[index++];auto* context=model;
            if(components::bind(node,declaration,context)!=UI_OK){throw std::range_error("Invalid component binding");}
            for(const auto& child:declaration.children){self(self,child);}
        };bind(bind,element);
        for(auto& node:staged){components::validate_parts(*node);}
        app->nodes.reserve(app->nodes.size()+staged.size());
        std::vector<ui_node*> created;for(auto& node:staged){created.push_back(node.get());app->nodes.push_back(std::move(node));}
        for(auto* node:created){try{components::mount(*node);}catch(...){binding_app_error(app,UI_ERROR_INVALID_STATE);}}
        *component=root->component.get();return UI_OK;
    }catch(const std::bad_alloc&){return UI_ERROR_OUT_OF_MEMORY;}
    catch(const std::exception& error){fleck::report({},0,UI_FLECK_VALUE,error.what(),*diagnostic);return UI_ERROR_INVALID_ARGUMENT;}
}

ui_result ui_app_queue_fleck_refresh_with_resources(ui_app* app,const char* utf8,size_t length,const ui_fleck_resource_entry* entries,size_t count,ui_model* model) {
    if(auto status=check(app);status!=UI_OK){return status;}
    if((!entries&&count)||count>1024){return UI_ERROR_INVALID_ARGUMENT;}
    try {
        std::vector<ui_app::QueuedFleckRefresh::Resource> resources;
        size_t total=0;
        for(size_t i=0;i<count;++i){const auto& entry=entries[i];if(!entry.uri||(!entry.utf8&&entry.length)||entry.length>1024*1024){return UI_ERROR_INVALID_ARGUMENT;}total+=entry.length;if(total>9*1024*1024){return UI_ERROR_INVALID_ARGUMENT;}resources.push_back({entry.uri,entry.utf8?std::string(entry.utf8,entry.length):"",!entry.utf8});}
        auto status=ui_app_queue_fleck_refresh(app,utf8,length,model);
        if(status==UI_OK&&app->queued_fleck_refresh){app->queued_fleck_refresh->resources=std::move(resources);}return status;
    }catch(const std::bad_alloc&){return UI_ERROR_OUT_OF_MEMORY;}
}
