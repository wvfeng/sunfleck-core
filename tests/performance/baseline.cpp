#include <sunfleck/property_model.hpp>
#include <algorithm>
#include <chrono>
#include <vector>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <fstream>
#include <sstream>
#endif

using Clock = std::chrono::steady_clock;
template<class Work> double timed(Work work)
{
    const auto start = Clock::now(); work();
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
static size_t privateBytes()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
        return counters.PrivateUsage;
#elif defined(__linux__)
    // Linux reports private resident pages here, not Windows private commit.
    std::ifstream rollup("/proc/self/smaps_rollup");
    std::string line;
    size_t totalKiB = 0;
    while (std::getline(rollup,line)) {
        if (line.rfind("Private_Clean:", 0) != 0 && line.rfind("Private_Dirty:", 0) != 0) continue;
        std::istringstream field(line.substr(line.find(':') + 1));
        size_t kib;
        if (!(field >> kib)) return 0;
        totalKiB += kib;
    }
    return totalKiB * 1024;
#endif
    return 0;
}
// Deliberately share a model to isolate collection and realized-visual costs.
static void measureTemplates(unsigned rows, bool grid)
{
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::PropertyModel item(app), source(app);
    unsigned reads = 0;
    item.property("Kind", [&] { ++reads; return std::string("Entry"); });
    item.property("Caption", [] { return std::string("Template row"); });
    source.enableTextCollection();
    std::vector<const char*> labels(rows, "row");
    std::vector<ui_model*> contexts(rows, item.nativeHandle());
    const auto populate = timed([&] { source.spliceModels(0,0,labels,contexts); });
    const auto xml = grid ? R"xml(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600">
        <DataGrid Id="host"><DataGrid.Columns>
          <DataGridTemplateColumn Header="Name" Width="240">
            <DataGridTemplateColumn.CellTemplateSelector Path="Kind">
              <DataTemplate Key="Entry"><Border><TextBlock Text="{Binding Caption}"/></Border></DataTemplate>
            </DataGridTemplateColumn.CellTemplateSelector>
          </DataGridTemplateColumn>
          <DataGridTextColumn Binding="{Binding Caption}" Width="120"/>
        </DataGrid.Columns></DataGrid></Window>)xml" :
        R"xml(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600">
        <ListView Id="host"><ListView.ItemTemplateSelector Path="Kind">
          <DataTemplate Key="Entry"><Border><TextBlock Text="{Binding Caption}"/></Border></DataTemplate>
        </ListView.ItemTemplateSelector></ListView></Window>)xml";
    const auto first = timed([&] {
        app.loadFleck(xml);
        app.findFleckNode("host").setItemsSource(source.nativeHandle());
        app.openWindow();
        sunfleck::detail::check(ui_host_resize(app.nativeHandle(),800,600,96));
        app.poll(0);
    });
    auto host = app.findFleckNode("host");
    auto peak = host.childCount(UI_VISUAL_TREE);
    const auto initial = host.child(UI_VISUAL_TREE,0).itemIdentity();
    auto memory = privateBytes();
    std::vector<double> frames;
    for (int i = 0; i < 55; ++i) {
        const auto frame = timed([&] {
            sunfleck::detail::check(ui_host_scroll(app.nativeHandle(),100,80,120));
            app.poll(0);
        });
        if (i >= 5) frames.push_back(frame);
        peak = (std::max)(peak,host.childCount(UI_VISUAL_TREE));
        memory = (std::max)(memory,privateBytes());
    }
    if (host.child(UI_VISUAL_TREE,0).itemIdentity() == initial || peak >= 64 || !reads)
        throw std::runtime_error("Expected virtualized template rows and active scrolling");
    std::sort(frames.begin(), frames.end());
    std::cout << "{\"control\":\"" << (grid ? "DataGrid" : "ListView") << "\",\"rows\":" << rows
              << ",\"populateMs\":" << populate << ",\"firstFrameMs\":" << first
              << ",\"scrollP95Ms\":" << frames[47] << ",\"peakRows\":" << peak
              << ",\"fieldReads\":" << reads << ",\"sampledPrivateBytes\":" << memory << "}\n";
}

int main(int argc, char** argv)
{
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--templates") {
            for (auto count : {1000u,10000u,100000u}) {
                measureTemplates(count,false);
                measureTemplates(count,true);
            }
            return 0;
        }
        const int nodes = argc > 1 ? std::stoi(argv[1]) : 100;
        if (nodes < 1 || nodes > 10000) return 1;
        const auto memoryBefore = privateBytes();
        const auto start = Clock::now();
        sunfleck::App app(UI_SOFTWARE, true);
        sunfleck::PropertyModel model(app);
        int count = 0;
        model.property("Count", [&] { return count; });
        ui_command* raw = nullptr;
        sunfleck::detail::check(ui_command_create(app.nativeHandle(), [](ui_node*, void* value) {
            ++*static_cast<int*>(value);
        }, &count, &raw));
        std::unique_ptr<ui_command, decltype(&ui_command_destroy)> command(raw, ui_command_destroy);
        model.command("Increment", raw);
        std::string xml = "<Window xmlns='urn:sunfleck:v1' Width='800' Height='600'><StackPanel Spacing='1'><Button Command='{Binding Increment}' Content='Increment'/>";
        for (int i = 0; i < nodes; ++i) xml += "<TextBlock Id='n" + std::to_string(i) + "' Text='{Binding Count}'/>";
        xml += "</StackPanel></Window>";
        sunfleck::detail::check(ui_app_load_fleck_with_model(app.nativeHandle(), xml.data(), xml.size(), model.nativeHandle(), nullptr, nullptr));
        app.openWindow(); app.poll(0);
        const auto startup = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        const auto memoryLoaded = privateBytes();
        std::vector<double> frames, refreshes, idle;
        for (int i = 0; i < 55; ++i) {
            const auto frame = timed([&] { app.activateButton(); model.notify("Count"); app.poll(0); });
            if (app.findFleckNode("n0").text() != std::to_string(count)) throw std::runtime_error("Binding failed during benchmark");
            const auto refresh = timed([&] { app.refreshFleck(xml, model.nativeHandle()); app.poll(0); });
            const auto noChange = timed([&] { app.poll(0); });
            if (i >= 5) { frames.push_back(frame); refreshes.push_back(refresh); idle.push_back(noChange); }
        }
        auto array = [](const auto& values) {
            std::cout << '[';
            for (size_t i = 0; i < values.size(); ++i) { if (i) std::cout << ','; std::cout << values[i]; }
            std::cout << ']';
        };
        std::cout << "{\"nodes\":" << nodes << ",\"viewport\":[800,600],\"warmup\":5,\"samples\":50,\"startupMs\":" << startup
            << ",\"privateBeforeBytes\":" << memoryBefore << ",\"privateLoadedBytes\":" << memoryLoaded
            << ",\"privateAfterBytes\":" << privateBytes() << ",\"commandNotifyFrameMs\":";
        array(frames); std::cout << ",\"refreshFrameMs\":"; array(refreshes);
        std::cout << ",\"idlePollMs\":"; array(idle); std::cout << "}\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
