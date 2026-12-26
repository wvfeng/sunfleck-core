// Public SDK comparison. The first 12 rows are short so that the wider row
// first enters the realized window during layout, after assigning ItemsSource.
#include <sunfleck/property_model.hpp>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

template<typename F> double frame(F work) {
    const auto start = Clock::now();
    work();
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}

void run(unsigned count, bool automatic) {
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::PropertyModel root(app), short_row(app), long_row(app), source(app);
    unsigned reads = 0;
    root.property("Level", [&] { ++reads; return 0; });
    short_row.property("Level", [&] { ++reads; return 1; });
    long_row.property("Level", [&] { ++reads; return 1; });
    root.property("Name", [] { return std::string("Root"); });
    short_row.property("Name", [] { return std::string("Short"); });
    long_row.property("Name", [] { return std::string(32,'W'); });
    source.enableTextCollection();
    std::vector<const char*> labels(count,"row");
    std::vector<ui_model*> models(count, short_row.nativeHandle());
    models[0] = root.nativeHandle();
    models[12] = long_row.nativeHandle();
    source.spliceModels(0,0,labels,models);
    app.loadFleck(automatic ?
        R"(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600"><DataGrid Id="host" RowDepthPath="Level">
        <DataGrid.Columns><DataGridTextColumn Header="Name" Binding="{Binding Name}" Width="Auto"/>
        <DataGridTextColumn Header="Other" Binding="{Binding Name}" Width="*"/></DataGrid.Columns></DataGrid></Window>)" :
        R"(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600"><DataGrid Id="host" RowDepthPath="Level">
        <DataGrid.Columns><DataGridTextColumn Header="Name" Binding="{Binding Name}" Width="240"/>
        <DataGridTextColumn Header="Other" Binding="{Binding Name}" Width="240"/></DataGrid.Columns></DataGrid></Window>)");
    auto grid = app.findFleckNode("host");
    grid.setItemsSource(source.nativeHandle());
    app.openWindow();
    sunfleck::detail::check(ui_host_resize(app.nativeHandle(),800,600,96));
    app.poll(0);
    const auto first = grid.columnWidth(0);
    auto peak = grid.childCount(UI_VISUAL_TREE);
    const auto initial = grid.child(UI_VISUAL_TREE,0).itemIdentity();
    const auto initial_reads = reads;
    if (peak <= 12 || !reads) throw std::runtime_error("Fixture did not exercise hierarchical row 12");
    std::vector<double> redraw, scroll;
    for (int i = -5; i < 100; ++i) {
        const auto elapsed = frame([&]{
            grid.setColumnHeader(1, i%2 ? "Other" : "Value");
            app.poll(0);
        });
        if (i >= 0) redraw.push_back(elapsed);
    }
    const auto stable = grid.columnWidth(0);
    for (int i = -5; i < 100; ++i) {
        const auto elapsed = frame([&]{
            sunfleck::detail::check(ui_host_scroll(app.nativeHandle(),100,100,120));
            app.poll(0);
        });
        peak = std::max(peak,grid.childCount(UI_VISUAL_TREE));
        if (i >= 0) scroll.push_back(elapsed);
    }
    if (grid.child(UI_VISUAL_TREE,0).itemIdentity() == initial || peak >= 64 || reads != initial_reads ||
        (automatic && stable <= grid.columnWidth(0)))
        throw std::runtime_error("Expected bounded scrolling, stable hierarchy, and a narrower cell after scrolling");
    std::sort(redraw.begin(),redraw.end());
    std::sort(scroll.begin(),scroll.end());
    std::cout << "{\"rows\":" << count << ",\"mode\":\"" << (automatic ? "Auto" : "Fixed")
              << "\",\"firstWidth\":" << first << ",\"settledWidth\":" << stable
              << ",\"scrolledWidth\":" << grid.columnWidth(0) << ",\"depthReads\":" << reads
              << ",\"peakRows\":" << peak << ",\"redrawP50Ms\":" << (redraw[49]+redraw[50])/2
              << ",\"redrawP95Ms\":" << redraw[94] << ",\"scrollP95Ms\":" << scroll[94] << "}\n";
}
}

int main(int argc, char** argv) {
    const int count = argc == 2 ? std::stoi(argv[1]) : 0;
    if (count < 1000 || count > 1000000) return 1;
    run(count,false);
    run(count,true);
}
