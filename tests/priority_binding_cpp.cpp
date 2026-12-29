#include <sunfleck/binding.hpp>
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); return 1; } } while (0)

static int priority()
{
    App app(UI_SOFTWARE, true);
    PropertyModel model(app);
    bool unavailable = true;
    std::optional<std::string> preferred = "primary";
    model.property("Preferred", [&] {
        if (unavailable) throw std::runtime_error("unavailable");
        return preferred;
    });
    model.property("Backup", [] { return std::string("backup"); });
    auto label = app.createNode(UI_TEXT_BLOCK);
    auto expr = label.setBinding(UI_PROPERTY_TEXT, PriorityBinding{Binding("Preferred"), Binding("Backup")}
        .source(model).targetNullValue("empty"));
    CHECK(expr.activePath() == "Backup" && label.text() == "backup" && !model.takeError());
    unavailable = false;
    model.notify("Preferred");
    CHECK(expr.path() == "Preferred" && label.text() == "primary");
    preferred.reset();
    model.notify("Preferred");
    CHECK(expr.activePath() == "Preferred" && label.text() == "empty");
    unavailable = true;
    model.notify("Preferred");
    CHECK(expr.path() == "Backup" && label.text() == "backup" && !model.takeError());
    auto fallback = label.setBinding(UI_PROPERTY_TEXT, PriorityBinding{Binding("Missing")}
        .source(model).fallbackValue("offline"));
    CHECK(!expr.isAttached() && !fallback.activePath() && label.text() == "offline");
    CHECK(!BindingOperations::getBindingExpression(label, UI_PROPERTY_TEXT)->activePath());

    struct Item {
        std::string first() const { throw std::runtime_error("unavailable"); }
        std::string second = "adapter";
    } item;
    auto adapted = label.setBinding(UI_PROPERTY_TEXT, PriorityBinding{
        Binding::from(item, "First", &Item::first), Binding::from(item, "Second", &Item::second)});
    CHECK(adapted.path() == "Second" && label.text() == "adapter");
    adapted.clear();
    return 0;
}

static void setNumber(Node node, ui_property property, double number)
{
    ui_binding_value value{};
    value.kind = UI_VALUE_DOUBLE;
    value.number = number;
    node.setPropertyValue(property, value);
}

static int slider()
{
    App app(UI_SOFTWARE, true);
    PropertyModel model(app);
    std::optional<double> amount = -.375;
    model.property("Amount", [&] { return amount; }, [&](std::optional<double> value) { amount = value; });
    float narrow = 0;
    int writes = 0;
    model.property("Narrow", [&] { return narrow; }, [&](float value) { narrow = value; ++writes; });
    auto slider = app.createNode(UI_SLIDER);
    setNumber(slider, UI_PROPERTY_MINIMUM, -1);
    setNumber(slider, UI_PROPERTY_MAXIMUM, 1e50);
    setNumber(slider, UI_PROPERTY_SMALL_CHANGE, .125);
    BindingGroup group(slider, "Edit");
    auto expr = slider.setBinding(UI_PROPERTY_VALUE, Binding("Amount").source(model)
        .bindingGroupName("Edit").updateSourceTrigger(UI_UPDATE_PROPERTY_CHANGED));
    app.setRoot(slider);
    app.openWindow();
    auto* host = app.nativeHandle();
    ui_host_resize(host, 400, 100, 96);
    ui_host_focus(host, 1);
    app.poll(0);
    slider.focus();
    CHECK(slider.propertyValue(UI_PROPERTY_VALUE).number == -.375);
    CHECK(ui_host_key_event(host, UI_HOST_RIGHT, 0) == UI_OK);
    CHECK(amount == -.25 && !expr.isPending());
    amount.reset();
    model.notify("Amount");
    CHECK(slider.propertyValue(UI_PROPERTY_VALUE).number == 0);
    CHECK(ui_host_key_event(host, UI_HOST_RIGHT, 0) == UI_OK);
    CHECK(amount == .125);

    auto grouped = slider.setBinding(UI_PROPERTY_VALUE, PriorityBinding{Binding("Missing"), Binding("Amount")}
        .source(model).bindingGroupName("Edit"));
    CHECK(ui_host_key_event(host, UI_HOST_RIGHT, 0) == UI_OK);
    CHECK(grouped.activePath() == "Amount" && grouped.isPending() && amount == .125);
    CHECK(group.commitEdit() && amount == .25 && !grouped.isPending());

    for (double step : {1e45, 1e-50}) {
        setNumber(slider, UI_PROPERTY_SMALL_CHANGE, step);
        slider.setBinding(UI_PROPERTY_VALUE, Binding("Narrow").source(model).bindingGroupName("Edit"));
        CHECK(ui_host_key_event(host, UI_HOST_RIGHT, 0) == UI_OK);
        CHECK(!group.validateWithoutUpdate() && !group.commitEdit());
        CHECK(narrow == 0 && writes == 0 && !model.takeError());
        group.cancelEdit();
    }
    return 0;
}

int main() try
{
    return priority() || slider();
} catch (const std::exception& error) {
    std::fprintf(stderr, "PriorityBinding: %s\n", error.what());
    return 1;
} catch (...) {
    std::fprintf(stderr, "PriorityBinding: unexpected exception\n");
    return 1;
}
