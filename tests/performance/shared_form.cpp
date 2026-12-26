// Public-API probe. Query cumulative counters outside the measured interval.
#include <sunfleck/ui.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
uint64_t work(const std::string& json) {
    constexpr std::string_view key = "\"layoutWork\":{\"measure\":";
    size_t n = 0;
    uint64_t total = 0;
    for (size_t pos = 0; (pos = json.find(key,pos)) != std::string::npos;) {
        pos += key.size();
        total += std::stoull(json.substr(pos,20));
        ++n;
    }
    if (n < 3) throw std::runtime_error("Missing layout counters");
    return total;
}
}

int main(int argc,char** argv) {
    const int count = argc == 2 ? std::stoi(argv[1]) : -1;
    if (count < 0 || count == 1 || count > 200) return 1;
    sunfleck::App app(UI_SOFTWARE,true);
    if (count == 0) {
        const auto start = Clock::now();
        app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" xmlns:s="urn:sunfleck:standard">
          <Window.Resources><ResourceDictionary>
            <Resource Key="SfAccent" Value="#0067b8"/><Resource Key="SfInk" Value="#101010"/>
          </ResourceDictionary></Window.Resources>
          <Button Id="action" Template="s:Action" Content="Save"/>
        </Window>)");
        const double ms = elapsed(start);
        if (!app.findFleckNode("action").childCount(UI_VISUAL_TREE)) return 2;
        std::cout << "{\"loadTemplateMs\":" << ms << "}\n";
        return 0;
    }
    std::string xml = R"(<Window xmlns="urn:sunfleck:v1" Width="800" Height="600"><StackPanel Spacing="0">)";
    for (int i = 0; i < count; ++i) {
        xml += "<Grid ColumnDefinitions='Auto@Caption,*' RowDefinitions='Auto@Line' Spacing='4'>"
               "<Label Text='Field " + std::to_string(i) + "'/><Button Grid.Column='1' Id='edit" +
               std::to_string(i) + "' Content='Choose'/></Grid>";
    }
    xml += "</StackPanel></Window>";
    app.loadFleck(xml);
    app.openWindow();
    app.poll(0);
    auto a = app.findFleckNode("edit0"), b = app.findFleckNode("edit1");
    const auto frame = [&](int index) {
        const auto start = Clock::now();
        (index%2 ? a : b).focus();
        sunfleck::detail::check(ui_host_pointer(app.nativeHandle(),UI_POINTER_MOVE,160,index%2 ? 20 : 56));
        app.poll(0);
        return elapsed(start);
    };
    for (int i=0;i<6;++i) frame(i);
    const auto before = work(app.debugSnapshot());
    std::vector<double> samples;
    samples.reserve(50);
    for (int i=0;i<50;++i) samples.push_back(frame(i));
    const auto after = work(app.debugSnapshot());
    std::cout << "{\"extraMeasures\":" << after-before << ",\"focusFrameMs\":[";
    for (size_t i=0;i<samples.size();++i) std::cout << (i ? "," : "") << samples[i];
    std::cout << "]}\n";
}
