#include <sunfleck/property_model.hpp>
#include <sunfleck/decimal.hpp>
#include <sunfleck/numeric_box.hpp>
#include <sunfleck/choice.hpp>
#include <sunfleck/date_picker.hpp>
#include <sunfleck/elements.hpp>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <type_traits>
class Counter {
public:
    int Count = 0;
    void Increment() { ++Count; }
};
#include "counter.hpp"
#include "edit_text.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

static bool decimal_binding()
{
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::decimal reading = sunfleck::decimal("0.1") + sunfleck::decimal("0.2");
    sunfleck::PropertyModel measurement(app);
    measurement.property("Reading", [&] { return reading; }, [&](sunfleck::decimal v) { reading = v; });
    auto input = app.createNode(UI_TEXT_BOX);
    measurement.bind(input, UI_PROPERTY_TEXT, "Reading", UI_BIND_TWO_WAY);
    return input.text() == "0.3" && edit_text(app.nativeHandle(), input.nativeHandle(), "1.25") &&
        reading == sunfleck::decimal("1.25");
}

static bool desktop_editors()
{
    using namespace sunfleck;
    App app(UI_SOFTWARE,true);
    app.setCulture("de-DE");
    DatePicker day(app,{.value=std::chrono::year(2024)/2/29});
    if (day.editor().text() != "29.02.2024") return false;
    auto editor = app.createNode(UI_TEXT_BOX);
    editor.setMaxLength(3);
    editor.replaceSelection("12345");
    if (editor.text() != "123" || !editor.canUndo()) return false;
    editor.undo();
    if (!editor.text().empty() || !editor.canRedo()) return false;
    editor.redo();
    elements::ComboBoxItem option(app);
    elements::ListViewItem row(app);
    elements::TreeViewItem branch(app);
    static_assert(elements::ComboBoxItem::ContentProperty.target == UI_PROPERTY_TEXT);
    PropertyModel source(app);
    source.property("Title", [] { return std::string("Bound"); });
    option.bind(elements::ComboBoxItem::ContentProperty,source,"Title");
    return editor.text() == "123" && option.node().text() == "Bound" &&
        option.node().kind() == UI_COMBO_BOX_ITEM && row.node().kind() == UI_LIST_VIEW_ITEM &&
        branch.node().kind() == UI_TREE_VIEW_ITEM;
}

static bool custom_drawing()
{
    unsigned calls = 0;
    sunfleck::App app(UI_SOFTWARE, true);
    auto surface = app.createNode(UI_CANVAS);
    app.setRoot(surface);
    surface.setRenderCallback([&](sunfleck::DrawingContext& draw) {
        ++calls;
        draw.fillRectangle({0,0,32,32}, ui_color{0xff336699}, 4);
        draw.drawLine({4,16}, {28,16}, ui_color{0xffffffff}, 2);
    });
    app.openWindow();
    app.poll(0);
    const auto initial = calls;
    surface.invalidateVisual();
    app.poll(0);
    const auto repainted = calls;
    surface.clearRenderCallback();
    app.poll(0);
    return initial > 0 && repainted > initial && calls == repainted;
}

static bool adorner_layer()
{
    static_assert(!std::is_copy_constructible_v<sunfleck::Adorner>);
    static_assert(std::is_nothrow_move_constructible_v<sunfleck::Adorner>);
    sunfleck::App app(UI_SOFTWARE, true);
    auto canvas = app.createNode(UI_CANVAS), target = app.createNode(UI_BORDER);
    target.setCanvasPosition(32, 24);
    target.setWidth(48);
    target.setHeight(32);
    canvas.append(target);
    app.setRoot(canvas);
    app.openWindow();
    auto* host = app.nativeHandle();
    if (ui_host_resize(host, 320, 200, 96) != UI_OK || ui_host_focus(host, 1) != UI_OK) return false;
    app.poll(0);

    unsigned paints = 0;
    bool down = false, moved = false, up = false;
    sunfleck::Adorner grip;
    grip = sunfleck::AdornerLayer::add(target, [&](sunfleck::DrawingContext& draw) {
        ++paints;
        draw.fillRectangle({-4,4,8,8}, ui_color{0xff336699});
    }, [&](ui_pointer_action action, ui_point local) {
        if (action == UI_POINTER_DOWN) down = local.x >= -4 && local.x < 0 && local.y >= 4 && local.y < 12;
        if (action == UI_POINTER_MOVE) moved = down && local.x > 52;
        if (action == UI_POINTER_UP) {
            grip.reset();
            up = moved && local.x > 52;
        }
        return true;
    }, 4);
    auto outline = sunfleck::AdornerLayer::add(target, [](sunfleck::DrawingContext& draw) {
        draw.drawRectangle({-4,-4,draw.size().width + 8,draw.size().height + 8}, ui_color{0xff336699});
    }, {}, 4);
    app.poll(0);
    const auto initial = paints;
    grip.invalidate();
    app.poll(0);
    if (!grip.isAttached() || !outline.isAttached() || !initial || paints <= initial) return false;
    const auto start = target.toWindow({-2,8});
    if (ui_host_pointer(host, UI_POINTER_DOWN, int(start.x), int(start.y)) != UI_OK ||
        ui_host_pointer(host, UI_POINTER_MOVE, 200, 80) != UI_OK ||
        ui_host_pointer(host, UI_POINTER_UP, 200, 80) != UI_OK || !up || grip.isAttached()) return false;

    target.detach();
    if (outline.isAttached()) return false;
    try { outline.invalidate(); }
    catch (const sunfleck::Error& error) { return error.result() == UI_ERROR_INVALID_STATE; }
    return false;
}

template<class Action>
static bool native_control_error(ui_result expected, Action action)
{
    try { action(); }
    catch (const sunfleck::Error& error) { return error.result() == expected; }
    return false;
}

static bool native_control_headless()
{
    using Host = sunfleck::NativeControlHost;
    sunfleck::App app(UI_SOFTWARE, true);
    auto target = app.createNode(UI_BORDER);
    app.setRoot(target);
    app.openWindow();
    int handle = 0;
    return Host::getBackend(app) == UI_NATIVE_CONTROL_NONE &&
        native_control_error(UI_ERROR_UNSUPPORTED, [&] { Host::attach(target, &handle); }) &&
        native_control_error(UI_ERROR_UNSUPPORTED, [&] { Host::detach(target); }) &&
        native_control_error(UI_ERROR_UNSUPPORTED, [&] { (void)Host::getHandle(target); });
}

#ifdef _WIN32
static int native_control_desktop()
{
    using Host = sunfleck::NativeControlHost;
    sunfleck::App app(UI_SOFTWARE);
    auto canvas = app.createNode(UI_CANVAS), target = app.createNode(UI_BORDER);
    target.setCanvasPosition(16, 12);
    target.setWidth(160);
    target.setHeight(32);
    canvas.append(target);
    app.setRoot(canvas);
    app.openWindow();
    app.poll(0);
    if (Host::getBackend(app) != UI_NATIVE_CONTROL_WIN32_CHILD || Host::getHandle(target)) return 29;
    const auto parent = static_cast<HWND>(app.currentWindow().nativeWindowHandle());
    const auto create = [&] {
        return CreateWindowExW(0, L"EDIT", L"Sunfleck SDK", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 1, 1, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    };
    const auto edit = create();
    if (!edit) return 30;
    Host::attach(target, edit);
    app.poll(0);
    RECT bounds{};
    if (Host::getHandle(target) != edit || GetParent(edit) != parent || !IsWindowVisible(edit) ||
        !GetWindowRect(edit, &bounds) || bounds.right - bounds.left <= 1 || bounds.bottom - bounds.top <= 1) return 31;
    if (!native_control_error(UI_ERROR_INVALID_STATE, [&] { Host::attach(target, edit); })) return 32;
    target.focus();
    if (!target.hasFocus() || GetFocus() != edit) return 33;
    Host::detach(target);
    Host::detach(target);
    if (Host::getHandle(target) || !IsWindow(edit) || IsWindowVisible(edit) || GetWindowRgnBox(edit, &bounds) != ERROR) return 34;

    Host::attach(target, edit, UI_NATIVE_CONTROL_OWNED);
    Host::detach(target);
    if (IsWindow(edit) || Host::getHandle(target)) return 35;
    const auto owned = create();
    if (!owned) return 36;
    Host::attach(target, owned, UI_NATIVE_CONTROL_OWNED);
    target.detach();
    return !IsWindow(owned) && !Host::getHandle(target) ? 0 : 37;
}
#endif

static bool input_and_close()
{
    uint64_t request = 0;
    sunfleck::App app(UI_SOFTWARE, true);
    auto field = app.createNode(UI_TEXT_BOX);
    field.setText("Draft");
    app.setRoot(field);
    auto window = app.currentWindow();
    window.setClosingHandler([](ui_window*, ui_close_reason, uint64_t id, void* context) {
        *static_cast<uint64_t*>(context) = id;
        return UI_CLOSE_DEFER;
    }, &request);
    app.openWindow();
    if (ui_host_focus(app.nativeHandle(), 1) != UI_OK) return false;
    app.poll(0);
    field.focus();
    if (!app.hostKeyDown('A', UI_KEY_CTRL) || field.textSelection().end != 5) return false;
    field.setTextSelection(1, 3, true);
    window.requestClose();
    if (!request) return false;
    window.completeClose(request, UI_CLOSE_CANCEL);
    return field.hasFocus() && field.caretIndex() == 1 && field.textSelection().end == 3;
}

static bool calendar_and_input()
{
    using namespace std::chrono;
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::Calendar calendar(app, {.value = year(2000)/February/29});
    calendar.navigate(12);
    if (calendar.cursor() != year(2001)/February/28 || !calendar.tryCommit() ||
        calendar.value() != year(2001)/February/28) return false;
    auto button = app.createNode(UI_BUTTON);
    button.setDragFeedbackHandler(UI_DROP_FILES, [](ui_node*, ui_drag_action, ui_drop_kind,
        int32_t, int32_t, uint32_t, const ui_drop_data*, void*) { return UI_DROP_EFFECT_COPY; });
    app.setRoot(button);
    app.openWindow();
    if (ui_host_focus(app.nativeHandle(), 1) != UI_OK) return false;
    app.poll(0);
    button.capturePointer();
    if (!button.hasPointerCapture()) return false;
    button.releasePointer();
    return !button.hasPointerCapture() &&
        app.hostDrag(UI_DRAG_ENTER, 40, 40, UI_DROP_FILES) == UI_DROP_EFFECT_COPY &&
        app.hostDrag(UI_DRAG_LEAVE, 40, 40, UI_DROP_FILES) == UI_DROP_EFFECT_NONE;
}

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
#ifdef _WIN32
    if (std::string_view(argv[1]) == "--native-control-desktop") return native_control_desktop();
#endif
    if (!native_control_headless()) return 28;
    {
        sunfleck::App app(UI_SOFTWARE,true);
        auto grid=app.createNode(UI_DATA_GRID);
        if (grid.accessibleGridSize().first!=0) return 30;
        auto editor=app.createNode(UI_TEXT_BOX);
        editor.setText("sample");
        editor.selectAccessibleText(4,1);
        ui_accessible_text_info range{};
        if (editor.accessibleText(&range)!="sample" || range.anchor!=4 || range.caret!=1) return 31;
    }
    {
        sunfleck::App app(UI_SOFTWARE,true);
        auto article = app.createNode(UI_DOCUMENT_VIEW);
        article.loadDocument(R"({"version":1,"blocks":[{"kind":"rule"}]})");
        auto pages = article.paginateDocument(sunfleck::documentPageSettings(320,200,16));
        auto pixels = pages.render(0);
        if (pages.count()!=1 || pixels.size()!=320*200*4 || pixels[(16*320+16)*4]==255) return 29;
    }
    if (!decimal_binding()) return 21;
    if (!input_and_close()) return 22;
    if (!calendar_and_input()) return 25;
    if (!custom_drawing()) return 26;
    if (!desktop_editors()) return 27;
    if (!adorner_layer()) return 27;
    std::ifstream file(argv[1]);
    std::string xml{std::istreambuf_iterator<char>(file), {}};
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::NumericBox number(app, {.step = sunfleck::decimal("0.1"), .displayDigits = 2});
    for (int i = 0; i < 10; ++i) number.step(1);
    if (!number.tryCommit() || number.value() != sunfleck::decimal(1) || number.editor().text() != "1.00") return 23;
    sunfleck::elements::CheckBox choice(app);
    sunfleck::elements::ToggleButton& toggle = choice;
    toggle.setChecked(true);
    if (choice.node().value() != 1 || !choice.isChecked()) return 4;
    choice.node().setValue(0);
    if (toggle.isChecked() || choice.IsCheckedProperty.target != choice.ValueProperty.target) return 5;
    choice.setIndeterminate();
    if (!choice.isIndeterminate() || toggle.isChecked()) return 6;
    static_assert(std::is_base_of_v<sunfleck::elements::ButtonBase,sunfleck::elements::CheckBox>);
    static_assert(std::is_base_of_v<sunfleck::elements::RangeBase,sunfleck::elements::SpinBox>);
    static_assert(std::is_base_of_v<sunfleck::elements::Selector,sunfleck::elements::ComboBox>);
    static_assert(sunfleck::elements::InfoBar::SeverityProperty.target == UI_PROPERTY_SEVERITY);
    static_assert(sunfleck::elements::Path::DataProperty.target == UI_PROPERTY_DATA);
    static_assert(sunfleck::elements::ComboBox::SelectedIndexProperty.target == UI_PROPERTY_VALUE);
    sunfleck::elements::TabView tabs(app);
    if (!tabs.node().propertyValue(tabs.IsEqualWidthProperty.target).integer) return 3;
    sunfleck::elements::ToggleButton pin(app);
    ui_binding_value symbol{};
    symbol.kind = UI_VALUE_STRING;
    symbol.string = "Pin";
    pin.node().setPropertyValue(pin.IconProperty.target, symbol);
    if (std::string(pin.node().propertyValue(pin.IconProperty.target).string) != "Pin") return 2;
    sunfleck::PropertyModel rows(app);
    rows.enableTextCollection();
    const char* labels[] = {"first", "second"};
    rows.spliceItems(0, 0, labels);
    auto second = rows.item(1);
    rows.moveItems(1, 1, 0);
    if (rows.itemCount() != 2 || rows.item(0) != second) return 1;
    sunfleck::EditableChoice search(app, rows);
    search.select(second.first);
    search.query("fi");
    search.cancel();
    if (search.text() != "second" || search.selectedIdentity() != second.first) return 24;
    sunfleck::PropertyModel grouped(app);
    grouped.setCollectionView(rows);
    grouped.setGroupByLabel(true);
    if (grouped.groupCount()!=2 || grouped.group(0).key!="second") return 18;
    auto animated = app.createNode(UI_BORDER);
    ui_binding_value tab{}; tab.kind = UI_VALUE_INT; tab.integer = 7;
    animated.setInputBinding(UI_KEY_F8,0,UI_EVENT_DIRECT,"IncrementCount");
    animated.setInputBinding(UI_KEY_F8,0,UI_EVENT_DIRECT,nullptr);
    animated.setPropertyValue(UI_PROPERTY_TAB_INDEX,tab);
    if (animated.propertyValue(UI_PROPERTY_TAB_INDEX).integer != 7) return 1;
    ui_binding_value fade{}; fade.kind = UI_VALUE_DOUBLE; fade.number = .75;
    animated.setResourceReference(UI_PROPERTY_OPACITY,"Fade");
    app.setResource("Fade",fade);
    if (animated.propertyValue(UI_PROPERTY_OPACITY).number != .75) return 1;
    app.clearResource("Fade");
    ui_key_frame frames[2]{};
    frames[0].value.kind = frames[1].value.kind = UI_VALUE_DOUBLE;
    frames[1].position = frames[1].value.number = 1;
    animated.registerVisualState("Input","Normal",nullptr);
    animated.goToVisualState("Input","Normal");
    animated.startAnimation(UI_PROPERTY_OPACITY,{frames,2,200,0,1,0,0});
    animated.controlAnimation(UI_PROPERTY_OPACITY,UI_ANIMATION_SEEK,100);
    if (animated.propertyValue(UI_PROPERTY_OPACITY).number != .5) return 1;
    animated.controlAnimation(UI_PROPERTY_OPACITY,UI_ANIMATION_STOP);
    Counter counter;
    auto page = sunfleck::generated::consumer_page::load(app, counter, xml);
    app.openWindow(); app.poll(0); app.activateButton();
    if (auto error = page->takeError()) std::rethrow_exception(error);
    auto label = app.findFleckNode("count");
    if (label.propertyValue(UI_PROPERTY_LINE_HEIGHT).number != 32 || label.propertyValue(UI_PROPERTY_FOREGROUND).integer != 0x80224466 || label.propertyValue(UI_PROPERTY_FLOW_DIRECTION).integer != UI_FLOW_RIGHT_TO_LEFT) return 15;
    if (label.propertyValue(UI_PROPERTY_FONT_SIZE).number != 23.5 || label.propertyValue(UI_PROPERTY_FONT_WEIGHT).integer != UI_FONT_BOLD || label.propertySource(UI_PROPERTY_FONT_SIZE) != UI_PROPERTY_SOURCE_INHERITED) return 14;
    label.setWidth(120.5);
    const auto registeredWidth = label.resolveProperty("Width");
    if (label.describeProperty(registeredWidth).kind != UI_VALUE_LENGTH || label.propertyValue(registeredWidth).number != 120.5) return 12;
    if (label.propertySource(UI_PROPERTY_WIDTH) != UI_PROPERTY_SOURCE_LOCAL) return 3;
    label.clearProperty(UI_PROPERTY_WIDTH);
    if (label.width() != -1 || sunfleck::describeProperty(UI_TEXT_BLOCK, UI_PROPERTY_WIDTH).default_value.integer != UI_LENGTH_AUTO) return 4;
    const auto point = sunfleck::PropertyModel::parse<ui_point>("3.5,-2");
    if (point.x != 3.5 || point.y != -2) return 5;
    ui_binding_value width{}; width.kind = UI_VALUE_INT; width.integer = 100;
    label.setPropertyLayer(UI_PROPERTY_WIDTH, UI_PRECEDENCE_STYLE, width);
    width.integer = 150;
    label.setPropertyLayer(UI_PROPERTY_WIDTH, UI_PRECEDENCE_ANIMATION, width);
    if (label.width() != 150 || label.basePropertyValue(UI_PROPERTY_WIDTH).number != 100) return 6;
    label.clearPropertyLayer(UI_PROPERTY_WIDTH, UI_PRECEDENCE_ANIMATION);
    if (label.width() != 100 || label.propertySource(UI_PROPERTY_WIDTH) != UI_PROPERTY_SOURCE_STYLE) return 7;
    auto contextNode = app.createNode(UI_TEXT_BLOCK);
    sunfleck::PropertyModel contextModel(app);
    contextModel.property("Caption", [] { return std::string("installed context"); });
    contextNode.bindContext(contextNode.resolveProperty("Text"), "Caption", UI_BIND_ONE_WAY);
    contextNode.setDataContext(contextModel.nativeHandle());
    if (contextNode.text() != "installed context") return 8;
    contextNode.setDataContext(nullptr);
    if (!contextNode.text().empty() || contextNode.dataContextSource() != UI_PROPERTY_SOURCE_LOCAL) return 9;
    auto parent = app.createNode(UI_STACK_PANEL);
    parent.append(contextNode);
    sunfleck::PropertyModel source(app);
    source.property("Selected", [&] { return contextModel.nativeHandle(); });
    parent.setDataContext(source.nativeHandle());
    contextNode.bindContext(UI_PROPERTY_DATA_CONTEXT, "Selected", UI_BIND_ONE_WAY);
    if (contextNode.text() != "installed context" || contextNode.propertySource(UI_PROPERTY_DATA_CONTEXT) != UI_PROPERTY_SOURCE_BINDING) return 10;
    ui_binding_value gap{}; gap.kind = UI_VALUE_INT; gap.integer = 7;
    parent.setPropertyValue(UI_PROPERTY_SPACING, gap);
    if (parent.propertyValue(UI_PROPERTY_SPACING).number != 7) return 11;
    parent.setLayout(1.25, 2.75);
    if (parent.propertyValue(UI_PROPERTY_SPACING).number != 1.25 || parent.propertyValue(UI_PROPERTY_PADDING).number != 2.75) return 16;
    label.setRenderTransform({1,0,0,1,8,4});
    app.poll(0);
    const auto local = label.fromWindow(label.toWindow({1,2}));
    if (local.x != 1 || local.y != 2) return 17;
    return counter.Count == 1 && app.findFleckNode("count").text() == "1" ? 0 : 2;
}
