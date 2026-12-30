#include <sunfleck/date_picker.hpp>
#include <cstdio>
#include <initializer_list>
#include <stdexcept>
#include <string_view>

using namespace sunfleck;
using std::chrono::year;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void check_weekdays(ui_node* grid, std::initializer_list<const char*> expected)
{
    unsigned column = 0;
    for (const auto* label : expected) {
        ui_node* header{};
        OK(ui_node_get_child(grid, UI_VISUAL_TREE, column, &header));
        char text[8]{};
        uint32_t size = sizeof(text);
        OK(ui_node_get_text(header, text, &size));
        CHECK(std::string_view(text) == label);
        ++column;
    }
}

static void dates()
{
    App app(UI_SOFTWARE, true);
    ui_node* root{};
    auto* native = app.nativeHandle();
    ui_date_picker_options options{sizeof(options), 1, 0, 1, {2000, 2, 29}, {2000, 2, 29}, {}};
    OK(ui_date_picker_create(native, &options, &root));
    ui_date_picker_state state{};
    OK(ui_date_picker_get_state(root, &state));
    CHECK(state.value.year == 2000 && state.value.month == 2 && state.value.day == 29);
    CHECK(ui_date_picker_select(root, {}) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_date_picker_select(root, {2000, 2, 28}) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_date_picker_select(root, {2000, 258, 29}) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_date_picker_get_state(state.editor, &state) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_date_picker_edit(root, nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_date_picker_finish(root, 2) == UI_ERROR_INVALID_ARGUMENT);
    OK(ui_date_picker_edit(root, ""));
    CHECK(ui_date_picker_finish(root, 1) == UI_ERROR_INVALID_ARGUMENT);
    OK(ui_date_picker_finish(root, 0));
    options.value = {2000, 3, 1};
    CHECK(ui_calendar_create(native, &options, &root) == UI_ERROR_INVALID_ARGUMENT && !root);
    options.value = {};
    options.minimum = {2000, 3, 1};
    CHECK(ui_calendar_create(native, &options, &root) == UI_ERROR_INVALID_ARGUMENT);
    options.minimum = {1900, 2, 29};
    CHECK(ui_calendar_create(native, &options, &root) == UI_ERROR_INVALID_ARGUMENT);
    options.minimum = {};
    options.first_day_of_week = 7;
    CHECK(ui_calendar_create(native, &options, &root) == UI_ERROR_INVALID_ARGUMENT);
    OK(ui_date_picker_create(native, nullptr, &root));
    OK(ui_date_picker_get_state(root, &state));
    CHECK(!state.value.year && !state.is_open && state.button && state.popup);
    const auto mondayFirst = {"一", "二", "三", "四", "五", "六", "日"};
    check_weekdays(state.grid, mondayFirst);
    DatePicker picker(app);
    check_weekdays(picker.grid().nativeHandle(), mondayFirst);
    CHECK(!picker.value() && picker.editor().text().empty());
    picker.edit("2000-02-29");
    CHECK(picker.tryCommit() && picker.value() == year(2000) / 2 / 29);
    for (const auto* bad : {"2100-02-29", "0000-01-01", "0000-00-00", "2000-02-30", "1999-04-31",
                            "2000-00-01", "2000-13-01", "2000-1-01", "2000/02/29", " 2000-02-29", "2000-02-29 "}) {
        picker.edit(bad);
        CHECK(!picker.tryCommit() && picker.hasError() && picker.editor().text() == bad);
        CHECK(picker.value() == year(2000) / 2 / 29);
        picker.cancel();
        CHECK(!picker.hasError() && picker.editor().text() == "2000-02-29");
    }
    picker.navigate(12);
    CHECK(picker.cursor() == year(2001) / 2 / 28 && picker.value() == year(2000) / 2 / 29);
    picker.navigate(INT32_MAX);
    CHECK(picker.cursor() == year(9999) / 12 / 31);
    picker.navigate(0, INT32_MIN);
    CHECK(picker.cursor() == year(1) / 1 / 1 && picker.editor().text() == "0001-01-01");
    picker.navigate(INT32_MIN);
    picker.navigate(0, INT32_MAX);
    CHECK(picker.cursor() == year(9999) / 12 / 31);
    picker.edit("");
    CHECK(picker.tryCommit() && !picker.value());

    Calendar defaultCalendar(app);
    check_weekdays(defaultCalendar.grid().nativeHandle(), mondayFirst);
    Calendar calendar(app, {.firstDayOfWeek = 0, .minimum = year(2100) / 2 / 2,
                            .maximum = year(2100) / 3 / 2, .value = year(2100) / 2 / 28});
    CHECK(calendar.isOpen() && !calendar.popup() && !calendar.button());
    check_weekdays(calendar.grid().nativeHandle(), {"日", "一", "二", "三", "四", "五", "六"});
    CHECK(calendar.grid().child(UI_VISUAL_TREE, 8).text() == "1" && !calendar.grid().child(UI_VISUAL_TREE, 8).enabled());
    CHECK(calendar.grid().child(UI_VISUAL_TREE, 36).text().empty());
    CHECK(calendar.grid().child(UI_VISUAL_TREE, 36).propertyValue(UI_PROPERTY_VISIBILITY).integer == UI_HIDDEN);
    CHECK(calendar.grid().child(UI_VISUAL_TREE, 8).propertyValue(UI_PROPERTY_VISIBILITY).integer == UI_VISIBLE);
    CHECK(calendar.grid().child(UI_VISUAL_TREE, 8).propertyValue(UI_PROPERTY_PADDING).number <= 2);
    calendar.navigate(0, 1);
    CHECK(calendar.cursor() == year(2100) / 3 / 1);
    calendar.navigate(1);
    CHECK(calendar.cursor() == year(2100) / 3 / 2);
    calendar.navigate(-12);
    CHECK(calendar.cursor() == year(2100) / 2 / 2);
    calendar.cancel();
    CHECK(calendar.value() == year(2100) / 2 / 28 && calendar.isOpen());
    calendar.edit("2100-03-03");
    CHECK(!calendar.tryCommit() && calendar.hasError());
    calendar.select(std::nullopt);
    CHECK(!calendar.hasError() && !calendar.value());
}

static void input()
{
    App app(UI_SOFTWARE, true);
    auto* native = app.nativeHandle();
    DatePicker picker(app, {.minimum = year(1999) / 12 / 15, .maximum = year(2100) / 3 / 1,
                            .value = year(2000) / 1 / 31});
    int actions = 0;
    picker.editor().setAction([](ui_node*, void* counter) noexcept { ++*static_cast<int*>(counter); }, &actions);
    auto panel = app.createNode(UI_STACK_PANEL);
    auto next = app.createNode(UI_BUTTON);
    panel.append(picker.root());
    panel.append(next);
    app.setRoot(panel);
    app.openWindow();
    OK(ui_host_resize(native, 480, 480, 96));
    OK(ui_host_focus(native, 1));
    app.poll(0);
    picker.editor().focus();
    app.poll(0);
    auto key = [&](unsigned code, unsigned modifiers = 0u, uint32_t repeat = 0u) {
        uint32_t handled = 0;
        OK(ui_host_key_down(native, code, modifiers, repeat, &handled));
        CHECK(handled);
        app.poll(0);
    };
    auto read = [&] {
        ui_host_text_state t{};
        t.struct_size = sizeof(t);
        t.version = 1;
        OK(ui_host_text_read(native, &t));
        CHECK(t.active);
        return t;
    };
    auto edit = [&](const std::string& ascii) {
        const auto t = read();
        const auto n = uint32_t(ascii.size());
        OK(ui_host_text_update(native, t.session, t.revision, ascii.c_str(), n, n, n, 0));
        app.poll(0);
    };
    auto click = [&](Node node) {
        const auto point = node.toWindow({10, 12});
        OK(ui_host_pointer(native, UI_POINTER_DOWN, int32_t(point.x), int32_t(point.y)));
        OK(ui_host_pointer(native, UI_POINTER_UP, int32_t(point.x), int32_t(point.y)));
        app.poll(0);
    };
    key(UI_KEY_DOWN, UI_KEY_ALT);
    CHECK(picker.isOpen() && picker.cursor() == year(2000) / 1 / 31);
    key(UI_KEY_PAGE_DOWN);
    CHECK(picker.cursor() == year(2000) / 2 / 29 && picker.editor().text() == "2000-02-29");
    key(UI_KEY_PAGE_DOWN, UI_KEY_CTRL);
    CHECK(picker.cursor() == year(2001) / 2 / 28);
    key(UI_KEY_PAGE_UP, UI_KEY_CTRL);
    key(UI_KEY_RIGHT);
    CHECK(picker.cursor() == year(2000) / 2 / 29);
    key(UI_KEY_RIGHT);
    key(UI_KEY_LEFT);
    key(UI_KEY_UP);
    CHECK(picker.cursor() == year(2000) / 2 / 22);
    key(UI_KEY_DOWN);
    key(UI_KEY_HOME);
    CHECK(picker.cursor() == year(2000) / 2 / 1);
    key(UI_KEY_END);
    CHECK(picker.cursor() == year(2000) / 2 / 29);
    key(UI_KEY_ESCAPE);
    CHECK(!picker.isOpen() && picker.editor().text() == "2000-01-31" && actions == 0);
    edit("2100-02-29");
    key(UI_KEY_ENTER);
    CHECK(picker.hasError() && picker.editor().text() == "2100-02-29" && actions == 0);
    key(UI_KEY_ESCAPE);
    edit("2100-02-28");
    key(UI_KEY_ENTER);
    key(UI_KEY_ENTER, 0, 1);
    CHECK(picker.value() == year(2100) / 2 / 28 && actions == 1);
    key(UI_KEY_F4);
    key(UI_KEY_END);
    key(UI_KEY_RIGHT);
    key(UI_KEY_RIGHT);
    CHECK(picker.cursor() == year(2100) / 3 / 1);
    OK(ui_host_key_event(native, UI_HOST_TAB, 0));
    app.poll(0);
    CHECK(next.hasFocus() && !picker.isOpen() && picker.editor().text() == "2100-02-28" && actions == 1);
    picker.editor().focus();
    app.poll(0);
    const auto t = read();
    const ui_host_composition_range preview{sizeof(preview), 1, 2, 2, 0, 0, 2};
    OK(ui_host_text_preview(native, t.session, t.revision, "20", 2, &preview));
    key(UI_KEY_ENTER);
    key(UI_KEY_DOWN);
    key(UI_KEY_ESCAPE);
    CHECK(!picker.isOpen() && actions == 1);
    CHECK(ui_date_picker_open(picker.root().nativeHandle()) == UI_ERROR_INVALID_STATE);
    OK(ui_host_text_update(native, t.session, t.revision, "2000-01-31", 10, 10, 10, 0));
    app.poll(0);
    click(*picker.button());
    CHECK(picker.isOpen() && picker.editor().hasFocus() && picker.cursor() == year(2000) / 1 / 31);
    const auto header = picker.calendar().child(UI_VISUAL_TREE, 0);
    click(header.child(UI_VISUAL_TREE, 3));
    CHECK(header.child(UI_VISUAL_TREE, 2).text() == "2000-02" && picker.cursor() == year(2000) / 2 / 29);
    click(header.child(UI_VISUAL_TREE, 4));
    CHECK(picker.cursor() == year(2001) / 2 / 28);
    click(header.child(UI_VISUAL_TREE, 0));
    auto leap = picker.grid().child(UI_VISUAL_TREE, 36);
    CHECK(leap.text() == "29" && leap.enabled());
    click(leap);
    CHECK(!picker.isOpen() && picker.value() == year(2000) / 2 / 29 && picker.editor().hasFocus() && actions == 2);
    edit("");
    key(UI_KEY_ENTER);
    CHECK(!picker.value() && actions == 3);
}

int main() try
{
    dates();
    input();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "DatePicker: %s\n", error.what());
    return 1;
}
