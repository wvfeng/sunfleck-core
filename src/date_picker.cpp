#include "date_picker.h"
#include "culture.h"
#include "editable_choice.h"
#include "ui_tree.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <stdexcept>

namespace {
using Date = std::chrono::year_month_day;
using Days = std::chrono::sys_days;
using std::chrono::days;
constexpr Date earliest = std::chrono::year(1) / 1 / 1;
constexpr Date latest = std::chrono::year(9999) / 12 / 31;

bool empty(ui_date date) { return !date.year && !date.month && !date.day; }

Date civil(ui_date date)
{
    // Check wide inputs before constructing the narrower chrono fields.
    if (!date.year || date.year > 9999 || !date.month || date.month > 12 || !date.day || date.day > 31)
        throw UI_ERROR_INVALID_ARGUMENT;
    const Date value = std::chrono::year(int(date.year)) / date.month / date.day;
    if (!value.ok()) throw UI_ERROR_INVALID_ARGUMENT;
    return value;
}

ui_date fields(Date date)
{
    return {uint32_t(int(date.year())), unsigned(date.month()), unsigned(date.day())};
}

Date local_today()
{
    const auto now = std::time(nullptr);
    std::tm date{};
#ifdef _WIN32
    if (localtime_s(&date, &now)) throw UI_ERROR_INVALID_STATE;
#else
    if (!localtime_r(&now, &date)) throw UI_ERROR_INVALID_STATE;
#endif
    return std::chrono::year(date.tm_year + 1900) / (date.tm_mon + 1) / date.tm_mday;
}

std::string format(Date date, const culture::Profile& region)
{
    std::array<unsigned,3> fields{unsigned(int(date.year())),unsigned(date.month()),unsigned(date.day())};
    if (region.order == culture::Order::mdy) std::rotate(fields.begin(),fields.begin()+1,fields.end());
    if (region.order == culture::Order::dmy) std::swap(fields[0],fields[2]);
    char result[24]{};
    std::snprintf(result,sizeof(result),region.order == culture::Order::ymd ? "%04u%c%02u%c%02u" : "%02u%c%02u%c%04u",
                  fields[0],region.separator,fields[1],region.separator,fields[2]);
    return result;
}

bool parse(std::wstring_view text, ui_date& value, const culture::Profile& region)
{
    value = {};
    if (text.empty()) return true;
    if (text.size() != 10) return false;
    const unsigned first = region.order == culture::Order::ymd ? 4 : 2;
    std::array<unsigned,3> fields{};
    for (unsigned i = 0; i < text.size(); ++i) {
        if (i == first || i == first+3) {
            if (text[i] != region.separator) return false;
            continue;
        }
        if (text[i] < '0' || text[i] > '9') return false;
        auto& field = fields[i < first ? 0 : i < first+3 ? 1 : 2];
        field = field * 10 + (text[i] - '0');
    }
    if (region.order == culture::Order::mdy) std::rotate(fields.begin(),fields.begin()+2,fields.end());
    if (region.order == culture::Order::dmy) std::swap(fields[0],fields[2]);
    value = {fields[0],fields[1],fields[2]};
    return value.year != 0 && (std::chrono::year(int(value.year)) / value.month / value.day).ok();
}

Date shift(Date from, int32_t months, int32_t offset)
{
    // Bound the target before converting to chrono::year or adding days.
    const auto index = int64_t(int(from.year()) - 1) * 12 + unsigned(from.month()) - 1;
    const int64_t target = index + months;
    Date result;
    if (target < 0) result = earliest;
    else if (target >= 9999 * 12) result = latest;
    else {
        const auto month = std::chrono::year(int(target / 12) + 1) / int(target % 12 + 1);
        result = month / from.day();
        if (!result.ok()) result = month / std::chrono::last;
    }
    const auto distance = std::clamp<int64_t>(offset, (Days(earliest) - Days(result)).count(),
                                                     (Days(latest) - Days(result)).count());
    return Days(result) + days(distance);
}

void check_date(ui_result status)
{
    if (status != UI_OK) throw status;
}

template<class F> ui_result guarded(F operation)
{
    try { operation(); return UI_OK; }
    catch (ui_result status) { return status; }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
    catch (...) { return UI_ERROR_INVALID_STATE; }
}
}

struct DatePickerState {
    ui_node *root{}, *editor{}, *button{}, *popup{}, *calendar{}, *grid{}, *caption{};
    std::array<ui_node*, 4> arrows{};
    std::array<ui_node*, 42> cells{};
    std::array<ui_node*, 7> weekdays{};
    const culture::Profile* region = nullptr;
    bool inherit_first = true;
    static constexpr int moves[] = {-12, -1, 1, 12};
    Date minimum = earliest, maximum = latest, cursor = earliest;
    std::chrono::year_month rendered{};
    ui_date value{};
    unsigned first_day = 1, start = 0;
    bool nullable = true, editing = false, invalid = false;

    bool open() const { return !popup || popup->value; }
    bool within(Date date) const { return date >= minimum && date <= maximum; }
    Date clamp(Date date) const { return std::clamp(date, minimum, maximum); }
    Date fallback() const { return empty(value) ? clamp(local_today()) : civil(value); }

    void configure(const ui_date_picker_options* options)
    {
        if (options) {
            if (options->struct_size != sizeof(*options) || options->version != 1 ||
                options->nullable > 1 || (options->first_day_of_week != UINT32_MAX && options->first_day_of_week > 6))
                throw UI_ERROR_INVALID_ARGUMENT;
            inherit_first = options->first_day_of_week == UINT32_MAX;
            if (!inherit_first) first_day = options->first_day_of_week;
            nullable = options->nullable != 0;
            if (!empty(options->minimum)) minimum = civil(options->minimum);
            if (!empty(options->maximum)) maximum = civil(options->maximum);
            if (minimum > maximum) throw UI_ERROR_INVALID_ARGUMENT;
            value = options->value;
        }
        cursor = fallback();
        if (!within(cursor)) throw UI_ERROR_INVALID_ARGUMENT;
        if (!nullable && empty(value)) value = fields(cursor);
    }

    void redraw()
    {
        const auto month = cursor.year() / cursor.month();
        const bool new_month = month != rendered;
        if (new_month) {
            const auto weekday = std::chrono::weekday(Days(month / 1)).c_encoding();
            start = (weekday + 7 - first_day) % 7;
            auto label = format(cursor,*region);
            label = region->order == culture::Order::ymd ? label.substr(0,7) :
                label.substr(region->order == culture::Order::mdy ? 0 : 3,2) + region->separator + label.substr(6);
            check_date(ui_node_set_text(caption,label.c_str()));
        }
        for (unsigned i = 0; i < arrows.size(); ++i) {
            const bool enabled = clamp(shift(cursor, moves[i], 0)) != cursor;
            if (arrows[i]->enabled != enabled) check_date(ui_node_set_enabled(arrows[i], enabled));
        }
        // Day arrows normally touch just two button states. Month changes
        // reuse all 42 cells, including the disabled leading/trailing blanks.
        const auto last = unsigned((month / std::chrono::last).day());
        for (unsigned i = 0; i < cells.size(); ++i) {
            auto* cell = cells[i];
            const bool populated = i >= start && i < start + last;
            const auto day = populated ? i - start + 1 : 0;
            if (new_month) {
                check_date(ui_node_set_text(cell, populated ? std::to_string(day).c_str() : ""));
                const auto visibility = populated ? UI_VISIBLE : UI_HIDDEN;
                if (cell->visibility != visibility) {
                    ui_binding_value visible{};
                    visible.kind = UI_VALUE_ENUM;
                    visible.integer = visibility;
                    check_date(ui_node_set_property(cell, UI_PROPERTY_VISIBILITY, &visible));
                }
                const bool enabled = populated && within(month / day);
                if (cell->enabled != enabled) check_date(ui_node_set_enabled(cell, enabled));
            }
            const uint32_t selected = day == unsigned(cursor.day());
            if (cell->value != selected) check_date(ui_node_set_value(cell, selected));
        }
        rendered = month;
    }

    void apply(ui_date next)
    {
        if (empty(next) ? !nullable : !within(civil(next))) throw UI_ERROR_INVALID_ARGUMENT;
        check_date(ui_node_set_text(editor, empty(next) ? "" : format(civil(next),*region).c_str()));
        if (popup) check_date(ui_node_set_value(popup, 0));
        value = next;
        editing = invalid = false;
        cursor = fallback();
        redraw();
    }

    void typed()
    {
        editing = true;
        invalid = false;
        ui_date next{};
        if (parse(editor->text, next,*region) && !empty(next) && within(civil(next))) {
            cursor = civil(next);
            redraw();
        }
    }

    void show()
    {
        if (popup && !popup->value) {
            ui_date next{};
            cursor = parse(editor->text, next,*region) && !empty(next) && within(civil(next)) ? civil(next) : fallback();
            redraw();
            check_date(ui_node_set_value(popup, 1));
        }
    }

    void navigate(int32_t months, int32_t offset)
    {
        show();
        cursor = clamp(shift(cursor, months, offset));
        check_date(ui_node_set_text(editor, format(cursor,*region).c_str()));
        editing = true;
        invalid = false;
        redraw();
    }

    void finish(bool commit)
    {
        ui_date next = value;
        if (commit && (!parse(editor->text, next,*region) || (empty(next) ? !nullable : !within(civil(next))))) {
            invalid = editing = true;
            throw UI_ERROR_INVALID_ARGUMENT;
        }
        apply(next);
    }
};

namespace {
template<class F> ui_result access(ui_node* root, bool writing, F operation)
{
    if (!root || !root->date_picker || root->date_picker->root != root) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(root->owner); status != UI_OK) return status;
    auto& picker = *root->date_picker;
    if (writing && editable_choice::composing(*picker.editor)) return UI_ERROR_INVALID_STATE;
    return guarded([&] { operation(picker); });
}

ui_result create(ui_app* app, const ui_date_picker_options* options, ui_node** root, bool embedded)
{
    if (!root) return UI_ERROR_INVALID_ARGUMENT;
    *root = nullptr;
    if (!app) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    return guarded([&] {
        auto picker = std::make_shared<DatePickerState>();
        auto& p = *picker;
        p.region = &culture::current(app);
        p.first_day = p.region->first;
        p.configure(options);
        auto add = [&](ui_node* parent, ui_node_kind kind, const char* label = nullptr) {
            ui_node* node{};
            check_date(ui_node_create(app, kind, &node));
            if (kind == UI_STACK_PANEL || kind == UI_GRID) check_date(ui_node_set_layout(node, 2, 0));
            if (kind == UI_BUTTON || kind == UI_TOGGLE_BUTTON) {
                // The editor is the single Tab stop. The calendar is navigated
                // through its arrows or the pointer without 42 extra Tab stops.
                ui_binding_value stop{};
                stop.kind = UI_VALUE_BOOL;
                check_date(ui_node_set_property(node, UI_PROPERTY_IS_TAB_STOP, &stop));
                // A seven-column calendar needs room for both digits at narrow widths.
                ui_binding_value padding{};
                padding.kind = UI_VALUE_DOUBLE;
                padding.number = 2;
                check_date(ui_node_set_property(node, UI_PROPERTY_PADDING, &padding));
            } else if (kind == UI_TEXT_BLOCK) {
                ui_binding_value center{};
                center.kind = UI_VALUE_ENUM;
                center.integer = UI_TEXT_ALIGN_CENTER;
                check_date(ui_node_set_property(node, UI_PROPERTY_TEXT_ALIGNMENT, &center));
            }
            if (label) check_date(ui_node_set_text(node, label));
            if (parent) check_date(ui_node_append(parent, node));
            node->date_picker = picker;
            return node;
        };
        auto cell = [&](ui_node* parent, ui_node_kind kind, unsigned row, unsigned col, const char* label = nullptr) {
            auto* node = add(parent, kind, label);
            check_date(ui_node_set_grid_cell(node, row, col, 1, 1));
            return node;
        };

        constexpr ui_grid_track star{UI_GRID_STAR, 1}, button{UI_GRID_PIXELS, 36};
        p.root = add(nullptr, UI_STACK_PANEL);
        auto* field = add(p.root, UI_GRID);
        const ui_grid_track fields[] = {star, button};
        check_date(ui_grid_set_tracks(field, &button, 1, fields, embedded ? 1 : 2));
        p.editor = cell(field, UI_TEXT_BOX, 0, 0);
        check_date(ui_node_set_placeholder_text(p.editor, p.region->pattern));
        if (p.nullable) check_date(ui_node_set_is_clear_button_enabled(p.editor, 1));
        if (!embedded) {
            p.button = cell(field, UI_BUTTON, 0, 1, "\xE2\x96\xBE");
            p.popup = add(p.root, UI_POPUP);
            check_date(ui_node_set_anchor(p.popup, field));
        }
        p.calendar = add(embedded ? p.root : p.popup, UI_STACK_PANEL);
        auto* header = add(p.calendar, UI_GRID);
        const ui_grid_track columns[] = {button, button, star, button, button};
        check_date(ui_grid_set_tracks(header, &button, 1, columns, 5));
        p.arrows[0] = cell(header, UI_BUTTON, 0, 0, "\xC2\xAB");
        p.arrows[1] = cell(header, UI_BUTTON, 0, 1, "\xE2\x80\xB9");
        p.caption = cell(header, UI_TEXT_BLOCK, 0, 2);
        p.arrows[2] = cell(header, UI_BUTTON, 0, 3, "\xE2\x80\xBA");
        p.arrows[3] = cell(header, UI_BUTTON, 0, 4, "\xC2\xBB");

        p.grid = add(p.calendar, UI_GRID);
        const ui_grid_track rows[] = {{UI_GRID_PIXELS, 24}, button, button, button, button, button, button};
        const ui_grid_track week[] = {star, star, star, star, star, star, star};
        check_date(ui_grid_set_tracks(p.grid, rows, 7, week, 7));
        for (unsigned i = 0; i < 7; ++i)
            p.weekdays[i] = cell(p.grid, UI_TEXT_BLOCK, 0, i, p.region->days[(i + p.first_day) % 7]);
        for (unsigned i = 0; i < p.cells.size(); ++i)
            p.cells[i] = cell(p.grid, UI_TOGGLE_BUTTON, i / 7 + 1, i % 7);
        p.apply(p.value);
        *root = p.root;
    });
}
}

bool date_picker::root(const ui_node& node)
{
    return node.date_picker && node.date_picker->root == &node;
}

ui_result date_picker::localize(ui_node& node, bool preview)
{
    return access(&node,true,[&](auto& p) {
        if (p.editing || (p.popup && p.open())) throw UI_ERROR_INVALID_STATE;
        if (preview) return;
        p.region = &culture::effective(node);
        if (p.inherit_first) p.first_day = p.region->first;
        p.rendered = {};
        check_date(ui_node_set_placeholder_text(p.editor,p.region->pattern));
        for (unsigned i = 0; i < 7; ++i)
            check_date(ui_node_set_text(p.weekdays[i],p.region->days[(i+p.first_day)%7]));
        p.apply(p.value);
    });
}

ui_result ui_date_picker_create(ui_app* app, const ui_date_picker_options* options, ui_node** root)
{
    return create(app, options, root, false);
}

ui_result ui_calendar_create(ui_app* app, const ui_date_picker_options* options, ui_node** root)
{
    return create(app, options, root, true);
}

ui_result ui_date_picker_get_state(ui_node* root, ui_date_picker_state* state)
{
    if (!state) return UI_ERROR_INVALID_ARGUMENT;
    return access(root, false, [&](auto& p) {
        *state = {p.editor, p.button, p.popup, p.calendar, p.grid, p.value, fields(p.cursor),
                  uint32_t(p.open()), uint32_t(p.invalid)};
    });
}

ui_result ui_date_picker_select(ui_node* root, ui_date value)
{
    return access(root, true, [&](auto& p) { p.apply(value); });
}

ui_result ui_date_picker_edit(ui_node* root, const char* draft)
{
    if (!draft) return UI_ERROR_INVALID_ARGUMENT;
    return access(root, true, [&](auto& p) {
        check_date(ui_node_set_text(p.editor, draft));
        p.typed();
    });
}

ui_result ui_date_picker_open(ui_node* root)
{
    return access(root, true, [](auto& p) { p.show(); });
}

ui_result ui_date_picker_navigate(ui_node* root, int32_t months, int32_t offset)
{
    return access(root, true, [&](auto& p) { p.navigate(months, offset); });
}

ui_result ui_date_picker_finish(ui_node* root, uint32_t commit)
{
    if (commit > 1) return UI_ERROR_INVALID_ARGUMENT;
    return access(root, true, [&](auto& p) { p.finish(commit != 0); });
}

namespace date_picker {
ui_result typed(ui_node& input)
{
    // The host publishes committed text before it retires its IME preview.
    return access(input.date_picker->root, false, [](auto& p) { p.typed(); });
}

ui_node* editor(ui_node& button) { return button.date_picker->editor; }

void leaving(ui_node* previous, ui_node* next)
{
    auto& p = *previous->date_picker;
    if (next && next->date_picker == previous->date_picker) return;
    if (p.editing || (p.popup && p.open())) (void)ui_date_picker_finish(p.root, 0);
}

ui_result activate(ui_node& button, bool& confirmed)
{
    return access(button.date_picker->root, true, [&](auto& p) {
        if (&button == p.button) {
            if (p.open()) p.finish(false);
            else p.show();
            return;
        }
        if (!p.open()) return;
        for (unsigned i = 0; i < p.arrows.size(); ++i) {
            if (&button == p.arrows[i]) {
                p.navigate(p.moves[i], 0);
                return;
            }
        }
        for (unsigned i = p.start; i < p.cells.size(); ++i) {
            if (&button == p.cells[i]) {
                p.apply({uint32_t(int(p.cursor.year())), unsigned(p.cursor.month()), i - p.start + 1});
                confirmed = true;
                return;
            }
        }
    });
}

bool key(ui_node& input, unsigned code, unsigned modifiers, bool repeat, ui_result& result, bool& confirmed)
{
    auto& p = *input.date_picker;
    if ((code == UI_KEY_F4 && !modifiers) || (code == UI_KEY_DOWN && modifiers == UI_KEY_ALT)) {
        if (!repeat) result = p.popup && p.open() ? ui_date_picker_finish(p.root, 0) : ui_date_picker_open(p.root);
    } else if (!modifiers && (code == UI_KEY_ENTER ||
               (code == UI_KEY_ESCAPE && (p.editing || (p.popup && p.open()))))) {
        if (!repeat) {
            result = ui_date_picker_finish(p.root, code == UI_KEY_ENTER);
            confirmed = result == UI_OK && code == UI_KEY_ENTER;
            if (result == UI_ERROR_INVALID_ARGUMENT) result = UI_OK;
        }
    } else if ((code == UI_KEY_PAGE_UP || code == UI_KEY_PAGE_DOWN) && (!modifiers || modifiers == UI_KEY_CTRL)) {
        const int jump = modifiers ? 12 : 1;
        result = ui_date_picker_navigate(p.root, code == UI_KEY_PAGE_UP ? -jump : jump, 0);
    } else if (!modifiers && !p.open() && (code == UI_KEY_UP || code == UI_KEY_DOWN)) {
        result = ui_date_picker_open(p.root);
    } else if (!modifiers && p.open()) {
        int delta = 0;
        switch (code) {
        case UI_KEY_LEFT: delta = -1; break;
        case UI_KEY_RIGHT: delta = 1; break;
        case UI_KEY_UP: delta = -7; break;
        case UI_KEY_DOWN: delta = 7; break;
        case UI_KEY_HOME: delta = 1 - int(unsigned(p.cursor.day())); break;
        case UI_KEY_END:
            delta = int(unsigned((p.cursor.year() / p.cursor.month() / std::chrono::last).day())) -
                    int(unsigned(p.cursor.day()));
            break;
        default: return false;
        }
        result = ui_date_picker_navigate(p.root, 0, delta);
    } else return false;
    return true;
}
}
