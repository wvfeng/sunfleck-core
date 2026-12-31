#pragma once
#include <sunfleck/ui.hpp>
#include <chrono>

namespace sunfleck {

struct DatePickerOptions {
    bool nullable = true;
    unsigned firstDayOfWeek = UINT32_MAX; // Follow App culture unless explicitly set.
    std::optional<std::chrono::year_month_day> minimum, maximum, value;
};

// Borrowed nodes owned by the App. Civil dates have no time zone or time of day.
class DatePicker {
    ui_node* root_{};
    using Date = std::chrono::year_month_day;

    static ui_date native(std::optional<Date> value)
    {
        if (!value) return {};
        if (!value->ok() || int(value->year()) < 1 || int(value->year()) > 9999)
            throw Error(UI_ERROR_INVALID_ARGUMENT);
        return {uint32_t(int(value->year())), unsigned(value->month()), unsigned(value->day())};
    }
    static Date date(ui_date value)
    {
        return std::chrono::year(int(value.year)) / value.month / value.day;
    }

protected:
    DatePicker(App& app, const DatePickerOptions& options, bool embedded)
    {
        const ui_date_picker_options config{sizeof(config), 1, uint32_t(options.nullable), options.firstDayOfWeek,
                                            native(options.minimum), native(options.maximum), native(options.value)};
        const auto create = embedded ? ui_calendar_create : ui_date_picker_create;
        detail::check(create(app.nativeHandle(), &config, &root_));
    }
public:
    explicit DatePicker(App& app, const DatePickerOptions& options = {}) : DatePicker(app, options, false) {}
    Node root() const { return Node(root_); }
    ui_date_picker_state state() const
    {
        ui_date_picker_state result{};
        detail::check(ui_date_picker_get_state(root_, &result));
        return result;
    }
    Node editor() const { return Node(state().editor); }
    Node calendar() const { return Node(state().calendar); }
    Node grid() const { return Node(state().grid); }
    std::optional<Node> button() const
    {
        if (auto* node = state().button) return Node(node);
        return {};
    }
    std::optional<Node> popup() const
    {
        if (auto* node = state().popup) return Node(node);
        return {};
    }
    std::optional<Date> value() const
    {
        const auto selected = state().value;
        if (selected.year) return date(selected);
        return {};
    }
    Date cursor() const { return date(state().cursor); }
    bool isOpen() const { return state().is_open != 0; }
    bool hasError() const { return state().invalid != 0; }
    void select(std::optional<Date> value) const { detail::check(ui_date_picker_select(root_, native(value))); }
    void edit(const char* draft) const { detail::check(ui_date_picker_edit(root_, draft)); }
    void open() const { detail::check(ui_date_picker_open(root_)); }
    void navigate(int32_t months, int32_t days = 0) const
    {
        detail::check(ui_date_picker_navigate(root_, months, days));
    }
    bool tryCommit() const
    {
        const auto status = ui_date_picker_finish(root_, 1);
        if (status == UI_ERROR_INVALID_ARGUMENT) return false;
        detail::check(status);
        return true;
    }
    void cancel() const { detail::check(ui_date_picker_finish(root_, 0)); }
};

class Calendar final : public DatePicker {
public:
    explicit Calendar(App& app, const DatePickerOptions& options = {}) : DatePicker(app, options, true) {}
};
}
