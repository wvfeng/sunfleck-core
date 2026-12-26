// Private harness. Compile against the corresponding Core headers and static library.
#include "ui_tree.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <string>

using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
    const int count = argc == 2 ? std::stoi(argv[1]) : 0;
    if (count < 1 || count > 10000) return 1;
    ui_node root{nullptr,UI_STACK_PANEL};
    root.orientation = UI_HORIZONTAL;
    root.spacing = 6;
    std::vector<std::unique_ptr<ui_node>> nodes;
    for (int i=0;i<count;++i) {
        auto& child = nodes.emplace_back(std::make_unique<ui_node>(nullptr,i%3 ? UI_BUTTON : UI_TOGGLE_BUTTON));
        child->parent = &root;
        child->text = (i%2 ? L"停止 " : L"Refresh ") + std::to_wstring(i);
        root.children.push_back(child.get());
    }
    const auto style = builtin_palette(UI_BUILTIN_FLUENT_2,false,false);
    const auto measure = [&](int width) {
        const auto start = Clock::now();
        const auto height = measure_tree_height(root,width,style,builtin_themes[0].shape,96);
        if (height < 36) throw std::runtime_error("Command height");
        return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    };
    const double first = measure(1280);
    const auto work = nodes.front()->layout_cache.measures;
    if (!work || !nodes.front()->layout_cache.natural_width_valid) return 2;
    std::cout << "{\"commands\":" << count << ",\"firstMeasureMs\":" << first << ",\"cachedMeasureMs\":[";
    for (int i=0;i<55;++i) {
        const auto time = measure(i%2 ? 1280 : 960);
        if (i>=5) std::cout << (i>5 ? "," : "") << time;
    }
    if (nodes.front()->layout_cache.measures != work) return 3;
    std::cout << "]}\n";
}
