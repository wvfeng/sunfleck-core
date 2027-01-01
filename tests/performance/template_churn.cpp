// Run against installed, static Release SDKs. Time only the frame replacement.
#include <sunfleck/ui.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sunfleck;

static void measure(int count)
{
    App app(UI_SOFTWARE, true);
    ui_fleck_diagnostic diagnostic{};
    for (const std::string name : {"Plain", "Framed"}) {
        const auto xml = "<ControlTemplate xmlns='urn:sunfleck:v1' Namespace='urn:views' Class='" +
            name + "' TargetType='ComboBox'><Border Padding='" + (name == "Plain" ? "0" : "4") +
            "'><ItemsPresenter/></Border></ControlTemplate>";
        const auto file = name + ".fleck";
        const ui_fleck_resource_entry resource{file.c_str(),xml.data(),xml.size()};
        if (ui_app_register_fleck_resources(app.nativeHandle(), &resource, 1, &diagnostic) != UI_OK)
            throw std::runtime_error(diagnostic.message);
    }
    std::string xml = "<Window xmlns='urn:sunfleck:v1' xmlns:v='urn:views'>"
                      "<ComboBox Id='combo' Template='v:Plain' SelectedIndex='1'>";
    for (int i = 0; i < count; ++i)
        xml += "<ComboBoxItem Content='Option number " + std::to_string(i) + "'/>";
    app.loadFleck(xml + "</ComboBox></Window>");
    auto combo = app.findFleckNode("combo");
    const auto selected = combo.child(UI_LOGICAL_TREE,1).debugId();
    ui_component* control = nullptr;
    if (ui_node_get_component(combo.nativeHandle(), &control) != UI_OK)
        throw std::runtime_error("Missing ComboBox control");
    using namespace std::chrono;
    std::vector<double> times;
    for (int i = 0; i < 108; ++i) {
        const auto start = steady_clock::now();
        if (ui_component_apply_template(control, "urn:views", i % 2 ? "Plain" : "Framed", &diagnostic) != UI_OK)
            throw std::runtime_error(diagnostic.message);
        const auto elapsed = duration<double, std::micro>(steady_clock::now() - start).count();
        if (i >= 8) times.push_back(elapsed);
        if (combo.value() != 1 || combo.childCount(UI_LOGICAL_TREE) != static_cast<unsigned>(count) ||
            combo.itemsPresenter()->child(UI_VISUAL_TREE,1).debugId() != selected)
            throw std::runtime_error("Frame replacement lost live items or selection");
    }
    std::sort(times.begin(), times.end());
    std::printf("ComboBox items=%d swaps=%zu p50_us=%.2f p95_us=%.2f\n", count, times.size(), times[49], times[94]);
}

int main() try {
    for (int n : {10, 1000, 2000}) measure(n);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Template replacement: %s\n", error.what());
    return 1;
}
