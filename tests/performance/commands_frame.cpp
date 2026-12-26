// All scenarios use the same public API, even when compiled against 1.2.x.
// Run 0/1 on every revision. Only the XML in 2/3/4 requires the P1 runtime.
#include <sunfleck/ui.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using Clock = std::chrono::steady_clock;

// Fixed fixture from tools/development/fluent-icons/names.txt. Close is an
// alias of Dismiss. Pin this list to keep measurements comparable over time.
constexpr const char* icons[] = {
    "Add","Back","Bug","Calendar","Chart","Check","CheckBox","ChevronDown","ChevronLeft","ChevronRight",
    "ChevronUp","Clear","Clipboard","Clock","Code","Copy","Cut","Database","Delete","Dismiss",
    "Document","Down","Download","Edit","EnterFullScreen","Error","ExitFullScreen","Export","Filter","Folder",
    "FolderAdd","Forward","Globe","Grid","Help","Hidden","History","Home","Image","Import",
    "Info","Link","List","Lock","Mail","Maximize","Menu","Minimize","More","MoreVertical",
    "New","Next","Notification","Open","OpenExternal","PanelLeft","PanelRight","Paste","Pause","People",
    "Person","Pin","Play","Power","Previous","Print","Redo","Refresh","Restart","Restore",
    "Save","SaveAs","Search","SelectAll","Send","Settings","Share","Shield","Sort","SortAscending",
    "SortDescending","Star","StarOff","Stop","Success","Sync","Table","TextBold","TextItalic","TextUnderline",
    "Tools","Undo","Unlock","Unpin","Up","Upload","Visible","Warning","ZoomIn","ZoomOut"
};
static_assert(std::size(icons) == 100);

std::string page(int which) {
    std::string xml = R"(<Window xmlns="urn:sunfleck:v1" Width="1280" Height="800"><StackPanel Padding="24" Spacing="16">)";
    if (which == 2 || which == 3) {
        for (int row = 0; row < 10; ++row) {
            xml += R"(<StackPanel Orientation="Horizontal" Spacing="16">)";
            for (int col = 0; col < 10; ++col) {
                const int i = 10*row + col;
                xml += "<Icon Id='i" + std::to_string(i) + "' Width='20' Height='20' Source='";
                xml += which == 2 ? "Save" : icons[i];
                xml += "'/>";
            }
            xml += "</StackPanel>";
        }
    } else if (which == 1 || which == 4) {
        xml += R"(<TextBlock Text="服务管理" FontSize="24" FontWeight="SemiBold"/>)";
        xml += which == 1 ? R"(
            <StackPanel Orientation="Horizontal" Spacing="8">
              <Button Content="新建服务"/><Button Content="停止"/><Button Content="刷新"/>
              <Button Content="导出" IsEnabled="false"/><ToggleButton Text="固定" Value="true"/>
            </StackPanel>)" : R"(
            <CommandBar AccessibleName="服务命令" Spacing="8">
              <Button Icon="Add" Content="新建服务" Appearance="Primary" Overflow="Never"/>
              <Button Icon="Stop" Content="停止" Appearance="Danger"/>
              <Separator/>
              <Button Icon="Refresh" Appearance="Subtle" AccessibleName="刷新" ToolTip="刷新"/>
              <Button Icon="Export" Content="导出" IsEnabled="false" Overflow="Always"/>
              <ToggleButton Icon="Pin" Text="固定" Value="true"/>
            </CommandBar>)";
        xml += R"(
            <TextBlock Text="详情" FontSize="18" FontWeight="SemiBold"/>
            <TabView Height="180">
              <TabItem Text="概览">
                <StackPanel Padding="12" Spacing="8">
                  <TextBlock Text="服务已启动，正在等待请求。"/>
                  <StackPanel Orientation="Horizontal" Spacing="8">
                    <Button Content="查看日志"/><Button Content="Open configuration folder"/>
                  </StackPanel>
                </StackPanel>
              </TabItem>
              <TabItem Text="设置"><Switch Text="自动启动"/></TabItem>
            </TabView>
            <TextBlock Text="新建服务" FontSize="18" FontWeight="SemiBold"/>
            <TextBox PlaceholderText="服务名称" Width="343"/>
            <StackPanel Orientation="Horizontal" Spacing="8">
              <Button Content="保存"/><Button Content="取消"/>
            </StackPanel>
            <Flex Width="300" Spacing="8"><Button Content="上一步"/><Button Content="下一步"/></Flex>)";
    }
    return xml + "</StackPanel></Window>";
}

void verify_frame(sunfleck::App& app, int which) {
    uint32_t width = 0, height = 0;
    const auto* pixels = ui_host_pixels(app.nativeHandle(), &width, &height);
    if (!pixels || width != 1280 || height != 800) throw std::runtime_error("Expected a 1280x800 CPU frame");
    if (which != 2 && which != 3) return;
    // Do not report apparently fast icon results when a row was clipped or a
    // lookup silently yielded a blank glyph. This check is outside the timer.
    for (int i = 0; i < 100; ++i) {
        auto icon = app.findFleckNode(("i" + std::to_string(i)).c_str());
        ui_point origin{};
        if (ui_node_to_window(icon.nativeHandle(), {}, &origin) != UI_OK ||
            origin.x < 0 || origin.y < 0 || origin.x+20 > width || origin.y+20 > height)
            throw std::runtime_error("Icon outside viewport");
        bool found = false;
        for (int y = int(origin.y); !found && y < int(origin.y)+20; ++y) {
            for (int x = int(origin.x); x < int(origin.x)+20; ++x) {
                if (!std::equal(pixels, pixels+3, pixels+4*(y*width+x))) { found = true; break; }
            }
        }
        if (!found) throw std::runtime_error("Empty icon cell " + std::to_string(i));
    }
}

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
}

int main(int argc, char** argv) {
    try {
        if (argc != 2 || std::string_view(argv[1]).size() != 1 || argv[1][0] < '0' || argv[1][0] > '4')
            throw std::invalid_argument("Expected scenario 0 (empty), 1 (commands), 2 (repeated icon), 3 (distinct icons) or 4 (CommandBar)");
        const int which = argv[1][0]-'0';
        const auto start = Clock::now();
        sunfleck::App app(UI_SOFTWARE,true);
        app.setTheme(UI_BUILTIN_FLUENT_2);
        const auto xml = page(which);
        app.loadFleck(xml);
        app.openWindow();
        app.poll(0);
        const double startup = elapsed(start);
        verify_frame(app,which);
        std::array<double,50> refreshes{};
        for (int i = -5; i < int(refreshes.size()); ++i) {
            const auto before = Clock::now();
            app.refreshFleck(xml);
            app.poll(0);
            if (i >= 0) refreshes[i] = elapsed(before);
        }
        verify_frame(app,which);
        std::cout << "{\"scenario\":" << which << ",\"viewport\":[1280,800],\"warmup\":5,\"samples\":50,\"startupMs\":"
                  << startup << ",\"refreshFrameMs\":[";
        for (size_t i = 0; i < refreshes.size(); ++i) std::cout << (i ? "," : "") << refreshes[i];
        std::cout << "]}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
