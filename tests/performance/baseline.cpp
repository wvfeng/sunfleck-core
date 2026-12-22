#include <sunfleck/property_model.hpp>
#include <algorithm>
#include <chrono>
#include <memory>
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

// Exercise independent row contexts, not just a repeated template over a shared model.
static void stressSources(bool grid)
{
    sunfleck::App app(UI_SOFTWARE, true);
    constexpr unsigned count = 1000;
    std::vector<std::unique_ptr<sunfleck::PropertyModel>> models;
    sunfleck::PropertyModel a(app), b(app);
    unsigned reads[2]{};
    auto populate = [&](sunfleck::PropertyModel& source, unsigned group) {
        source.enableTextCollection();
        std::vector<const char*> labels(count,"record");
        std::vector<ui_model*> contexts;
        for (unsigned i=0;i<count;++i) {
            auto& model = models.emplace_back(std::make_unique<sunfleck::PropertyModel>(app));
            model->property("Kind", [&,group] { ++reads[group]; return std::string("Entry"); });
            model->property("Caption", [&,group,i] { ++reads[group]; return std::to_string(i); });
            contexts.push_back(model->nativeHandle());
        }
        source.spliceModels(0,0,labels,contexts);
    };
    populate(a,0);
    populate(b,1);
    app.loadFleck(grid ?
        R"(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600"><DataGrid Id="host" SelectionMode="Multiple">
          <DataGrid.RowTemplate><Grid><Border Width="4" CornerRadius="2" IsHitTestVisible="false" Visibility="{TemplateBinding IsSelected}"/><DataGridCellsPresenter/></Grid></DataGrid.RowTemplate>
          <DataGrid.Columns><DataGridTemplateColumn Header="Name" Width="240"><DataGridTemplateColumn.CellTemplateSelector Path="Kind">
          <DataTemplate Key="Entry"><TextBlock Text="{Binding Caption}"/></DataTemplate></DataGridTemplateColumn.CellTemplateSelector></DataGridTemplateColumn></DataGrid.Columns></DataGrid></Window>)" :
        R"(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600"><ListView Id="host"><ListView.ItemTemplateSelector Path="Kind">
          <DataTemplate Key="Entry"><TextBlock Text="{Binding Caption}"/></DataTemplate></ListView.ItemTemplateSelector></ListView></Window>)");
    auto host = app.findFleckNode("host");
    host.setItemsSource(a.nativeHandle());
    app.openWindow();
    sunfleck::detail::check(ui_host_resize(app.nativeHandle(),800,600,96));
    sunfleck::detail::check(ui_host_focus(app.nativeHandle(),1));
    app.poll(0);
    std::vector<double> frames;
    unsigned peak = 0;
    std::size_t warm = 0;
    for (unsigned cycle=0;cycle<64;++cycle) {
        if (cycle==8) warm=privateBytes();
        auto first=host.child(UI_VISUAL_TREE,2); // Skip the offscreen overscan row.
        const auto start=host.child(UI_VISUAL_TREE,0).itemIdentity();
        uint64_t focused_id = 0;
        sunfleck::detail::check(ui_node_get_debug_id(first.nativeHandle(), &focused_id));
        if (ui_node_focus(first.nativeHandle()) != UI_OK) throw std::runtime_error("Visible row not focusable");
        if (grid) {
            sunfleck::detail::check(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,80,55));
            sunfleck::detail::check(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,80,55));
        }
        for (int i=0;i<16;++i) {
            const auto frame=timed([&]{
                sunfleck::detail::check(ui_host_scroll(app.nativeHandle(),100,100,(cycle%2 ? -1 : 1)*120));
                app.poll(0);
            });
            if (cycle>=8) frames.push_back(frame);
            peak=(std::max)(peak,host.childCount(UI_VISUAL_TREE));
        }
        if (host.child(UI_VISUAL_TREE,0).itemIdentity()==start && !(cycle%2))
            throw std::runtime_error("Scroll did not advance");
        host.setItemsSource((cycle%2 ? a : b).nativeHandle());
        app.poll(0);
        if (grid && host.isRowSelected(start)) throw std::runtime_error("Selection leaked across sources");
        ui_node* expired = nullptr;
        if (ui_app_find_debug_node(app.nativeHandle(), focused_id, &expired)==UI_OK && expired)
            throw std::runtime_error("Focused row survived source replacement");
        // The binding engine evaluates the notified property once even without subscribers.
        // A detached model must not cause a second read or invalidate the current view.
        const auto before=reads[cycle%2], live=reads[1-cycle%2];
        const auto liveId=host.child(UI_VISUAL_TREE,0).itemIdentity();
        models[(cycle%2)*count]->notify("Caption");
        app.poll(0);
        if (reads[cycle%2]>before+1 || reads[1-cycle%2]!=live || host.child(UI_VISUAL_TREE,0).itemIdentity()!=liveId)
            throw std::runtime_error("Detached notification affected the live source");
    }
    std::sort(frames.begin(),frames.end());
    const auto p95=frames[(frames.size()*95+99)/100-1];
    const auto end=privateBytes();
    std::cout << "{\"control\":\"" << (grid ? "DataGrid" : "ListView")
              << "\",\"models\":2000,\"swaps\":64,\"scrolls\":1024,\"peakRows\":" << peak
              << ",\"scrollP95Ms\":" << p95 << ",\"warmBytes\":" << warm << ",\"endBytes\":" << end << "}\n";
    if (peak>=64 || p95>16.67 || (warm && end>warm+32*1024*1024))
        throw std::runtime_error("Virtualization stress budget exceeded");
    host.setItemsSource(nullptr);
}

static void measureVariable()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel shortRow(app), tallRow(app), source(app);
    shortRow.property("Size",[]{return std::string("Small");});
    tallRow.property("Size",[]{return std::string("Large");});
    source.enableTextCollection();
    std::vector<const char*> labels(1000,"row");
    std::vector<ui_model*> contexts;
    for (int i=0; i<1000; ++i) contexts.push_back((i%2 ? tallRow : shortRow).nativeHandle());
    source.spliceModels(0,0,labels,contexts);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600"><ScrollView><ItemsControl Id="host">
      <ItemsControl.ItemTemplateSelector Path="Size">
        <DataTemplate Key="Small"><Border Height="24"/></DataTemplate>
        <DataTemplate Key="Large"><Border Height="52"/></DataTemplate>
      </ItemsControl.ItemTemplateSelector></ItemsControl></ScrollView></Window>)");
    auto host=app.findFleckNode("host");
    const auto first=timed([&]{
        host.setItemsSource(source.nativeHandle());
        app.openWindow();
        sunfleck::detail::check(ui_host_resize(app.nativeHandle(),800,600,96));
        app.poll(0);
    });
    for (unsigned i=0;i<1000;++i) {
        if (host.child(UI_VISUAL_TREE,i).child(UI_VISUAL_TREE,0).height()!=(i%2 ? 52 : 24))
            throw std::runtime_error("Incorrect height in mixed templates");
    }
    std::vector<double> frames;
    for (int i=0;i<55;++i) {
        auto ms=timed([&]{
            sunfleck::detail::check(ui_host_scroll(app.nativeHandle(),80,100,120));
            app.poll(0);
        });
        if (i>=5) frames.push_back(ms);
    }
    std::sort(frames.begin(),frames.end());
    std::cout << "{\"control\":\"ItemsControl\",\"variableHeights\":[24,52],\"rows\":1000,\"firstFrameMs\":" << first
              << ",\"scrollP95Ms\":" << frames[47] << ",\"realized\":" << host.childCount(UI_VISUAL_TREE) << "}\n";
}

int main(int argc, char** argv)
{
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--stress") {
            measureVariable();
            stressSources(false);
            stressSources(true);
            return 0;
        }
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
