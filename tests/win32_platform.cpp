// Interactive Windows acceptance fixture. Build with the installed SDK.
// No desktop settings, keyboard state or other applications are modified here.
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <imm.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <sunfleck/ui.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace fs = std::filesystem;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + " " #expr); } while (false)

struct Monitor {
    HMONITOR handle;
    MONITORINFOEXW info;
    UINT dpi;
};
static BOOL CALLBACK enumerate(HMONITOR handle, HDC, LPRECT, LPARAM param)
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    UINT x{}, y{};
    if (!GetMonitorInfoW(handle, &info) || GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &x, &y) != S_OK || x != y) return FALSE;
    auto& displays = *reinterpret_cast<std::vector<Monitor>*>(param);
    displays.push_back({handle, info, x});
    return TRUE;
}

struct Log {
    unsigned changes{}, messages{}, starts{}, finishes{}, cand{}, copies{}, enters{}, moves{};
    unsigned target_dpi{};
    bool active{}, valid = true;
    std::vector<fs::path> expected;
    static void state(ui_window*, uint32_t flags, const ui_window_state* state, void* p)
    {
        auto& log = *static_cast<Log*>(p);
        log.changes |= flags;
        if (flags & UI_WINDOW_DPI_CHANGED) {
            log.target_dpi = state->dpi;
            std::printf("UI_WINDOW_DPI_CHANGED dpi=%u flags=%u\n",state->dpi,flags);
        }
    }
    static LRESULT CALLBACK trace(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
    {
        auto& log = *reinterpret_cast<Log*>(data);
        if (msg == WM_DPICHANGED) {
            ++log.messages;
            std::printf("WM_DPICHANGED %u x %u\n",LOWORD(w),HIWORD(w));
        }
        if (msg == WM_IME_STARTCOMPOSITION) { ++log.starts; std::puts("WM_IME_STARTCOMPOSITION"); }
        if (msg == WM_IME_ENDCOMPOSITION) { ++log.finishes; std::puts("WM_IME_ENDCOMPOSITION"); }
        if (msg == WM_IME_COMPOSITION) std::printf("WM_IME_COMPOSITION flags=%lx\n",static_cast<unsigned long>(l));
        if (msg == WM_IME_NOTIFY && w == IMN_OPENCANDIDATE) { ++log.cand; std::puts("IMN_OPENCANDIDATE"); }
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(h, trace, 1);
        return DefSubclassProc(h,msg,w,l);
    }
    static ui_drop_effect accept(ui_node*, ui_drag_action action, ui_drop_kind kind, int x, int y,
                                 uint32_t allowed, const ui_drop_data* data, void* context)
    {
        auto& log = *static_cast<Log*>(context);
        if (action == UI_DRAG_LEAVE) {
            log.active = false;
            std::puts("Leave");
            return UI_DROP_EFFECT_NONE;
        }
        if (kind != UI_DROP_FILES || !(allowed & UI_DROP_EFFECT_COPY)) return UI_DROP_EFFECT_NONE;
        if (action == UI_DRAG_ENTER) {
            log.active = true;
            ++log.enters;
            log.moves = 0;
            std::printf("Enter x=%d y=%d allowed=%u\n", x, y, allowed);
        }
        if (action == UI_DRAG_MOVE) ++log.moves;
        if (action == UI_DRAG_DROP) {
            std::printf("Drop x=%d y=%d moves=%u count=%u\n", x, y, log.moves, data ? data->count : 0);
            log.valid = log.active && x >= 0 && y >= 0 && data && data->kind == kind &&
                        data->paths && data->count == log.expected.size();
            log.active = false;
            try {
                for (const auto& path : log.expected) {
                    if (!log.valid) break;
                    log.valid = std::count_if(data->paths, data->paths + data->count,
                        [&](const char* file) { return file && fs::equivalent(path,fs::u8path(file)); }) == 1;
                    if (log.valid) std::printf("matched %s\n",reinterpret_cast<const char*>(path.filename().u8string().c_str()));
                }
            } catch (...) { log.valid = false; }
            if (log.valid) ++log.copies;
        }
        return log.valid ? UI_DROP_EFFECT_COPY : UI_DROP_EFFECT_NONE;
    }
};

static bool candidate(HWND hwnd)
{
    POINT pt{};
    CANDIDATEFORM form{};
    const auto ime = ImmGetContext(hwnd);
    if (!ime) return false;
    const bool valid = GetCaretPos(&pt) && ImmGetCandidateWindow(ime, 0, &form) &&
        form.dwStyle == CFS_EXCLUDE && form.rcArea.left == pt.x && form.rcArea.top == pt.y &&
        form.ptCurrentPos.x == pt.x && form.ptCurrentPos.y == form.rcArea.bottom && form.ptCurrentPos.y > pt.y;
    std::printf("caret=%ld,%ld candidate=%ld,%ld style=%lu aligned=%d\n", pt.x, pt.y,
        form.ptCurrentPos.x,form.ptCurrentPos.y,form.dwStyle,valid);
    ImmReleaseContext(hwnd,ime);
    return valid;
}

int wmain(int argc, wchar_t** argv)
try {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(argc >= 2);
    const std::wstring mode(argv[1]);
    CHECK(mode == L"--move" || mode == L"--mixed" || mode == L"--ime" || mode == L"--files");
    CHECK(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2));
    std::vector<Monitor> displays;
    CHECK(EnumDisplayMonitors(nullptr,nullptr,enumerate,reinterpret_cast<LPARAM>(&displays)));
    CHECK(!displays.empty());
    auto primary = std::find_if(displays.begin(),displays.end(),[](auto& d){return d.info.dwFlags & MONITORINFOF_PRIMARY;});
    CHECK(primary != displays.end());
    std::iter_swap(displays.begin(),primary);
    for (auto& d : displays) std::printf("%ls %ld,%ld dpi=%u primary=%u\n",
        d.info.szDevice, d.info.rcWork.left, d.info.rcWork.top, d.dpi, d.info.dwFlags & MONITORINFOF_PRIMARY);

    Log log;
    sunfleck::App app(UI_SOFTWARE);
    auto window = app.currentWindow();
    window.setStateHandler(Log::state,&log);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck Platform Check" Width="540" Height="360">
        <StackPanel>
        <TextBox Id="editor" FontSize="24" Height="64"/>
        <Button Id="drop" Content="Drop two test files here" Height="220"/>
        </StackPanel></Window>)");
    auto editor = app.findFleckNode("editor");
    auto drop = app.findFleckNode("drop");
    drop.setDragFeedbackHandler(UI_DROP_FILES,Log::accept,&log);
    window.createHidden();
    HWND hwnd = static_cast<HWND>(window.nativeWindowHandle());
    CHECK(SetWindowSubclass(hwnd,Log::trace,1,reinterpret_cast<DWORD_PTR>(&log)));
    const auto work = displays[0].info.rcWork;
    window.setPosition(mode == L"--files" ? work.right-610 : work.left+180,work.top+180);
    window.show();
    window.activate();
    auto pump = [&](unsigned ms) {
        auto end = GetTickCount64()+ms;
        do {
            auto r = app.poll(10);
            CHECK(r == UI_OK || r == UI_TIMEOUT);
        } while (GetTickCount64() < end);
    };
    pump(250);
    std::puts("Window is ready");
    editor.focus();
    pump(150);
    if (mode == L"--move" || mode == L"--mixed") {
        CHECK(displays.size() > 1);
        editor.setText("1234567890123456789012345678901234");
        std::puts("Selecting text");
        editor.selectAll();
        pump(150);
        const auto before = window.state();
        unsigned transitions = 0;
        for (size_t i=1; i<=displays.size(); ++i) {
            auto& d = displays[i%displays.size()];
            const auto last = window.state().dpi;
            log.changes = log.messages = log.target_dpi = 0;
            window.setPosition(d.info.rcWork.left+120, d.info.rcWork.top+140);
            pump(450);
            auto s = window.state();
            RECT client{};
            CHECK(GetClientRect(hwnd,&client));
            std::printf("client=%ux%u state=%u native=%u target=%u flags=%u\n",
                s.client_width,s.client_height,s.dpi,GetDpiForWindow(hwnd),d.dpi,log.changes);
            CHECK(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONULL) == d.handle);
            CHECK(s.dpi == d.dpi && s.dpi == GetDpiForWindow(hwnd) && (log.changes & UI_WINDOW_MOVED));
            CHECK(s.client_width == client.right && s.client_height == client.bottom);
            CHECK(std::abs(MulDiv(s.client_width,96,s.dpi)-MulDiv(before.client_width,96,before.dpi)) <= 4);
            CHECK(std::abs(MulDiv(s.client_height,96,s.dpi)-MulDiv(before.client_height,96,before.dpi)) <= 4);
            if (last != d.dpi) {
                CHECK(log.messages && log.target_dpi == s.dpi && (log.changes & UI_WINDOW_DPI_CHANGED));
                ++transitions;
            } else {
                CHECK(!log.messages && !(log.changes & UI_WINDOW_DPI_CHANGED));
            }
            CHECK(editor.text()=="1234567890123456789012345678901234");
            ui_text_selection sel{};
            CHECK(ui_node_get_text_selection(editor.nativeHandle(),&sel)==UI_OK && sel.start==0 && sel.end==34);
            CHECK(editor.hasFocus() && candidate(hwnd));
        }
        CHECK(mode!=L"--mixed" || transitions>=2);
        std::printf("PASS monitor transitions=%u\n",transitions);
    } else if (mode == L"--ime") {
        CHECK(candidate(hwnd));
        std::puts("Waiting for the system input method to commit nihao");
        const auto deadline = GetTickCount64()+240000;
        bool positioned = false;
        while (editor.text() != "你好" && GetTickCount64()<deadline) {
            pump(40);
            if (!positioned && log.starts && !log.finishes) positioned = candidate(hwnd);
        }
        pump(250);
        std::printf("IME start=%u end=%u candidateNotify=%u\n",log.starts,log.finishes,log.cand);
        CHECK(editor.text()=="你好" && log.starts && log.finishes && positioned && candidate(hwnd));
        std::puts("PASS IME committed 你好");
    } else {
        CHECK(argc == 3);
        const auto folder = fs::absolute(argv[2]);
        log.expected = {folder/L"01 sunfleck.txt",folder/L"02 中文.txt"};
        for (auto& file:log.expected) CHECK(fs::is_regular_file(file));
        CHECK(SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE));
        PIDLIST_ABSOLUTE dir=ILCreateFromPathW(folder.c_str());
        CHECK(dir);
        PIDLIST_ABSOLUTE item1=ILCreateFromPathW(log.expected[0].c_str()), item2=ILCreateFromPathW(log.expected[1].c_str());
        CHECK(item1 && item2);
        PCUITEMID_CHILD items[]{ILFindLastID(item1),ILFindLastID(item2)};
        auto hr=SHOpenFolderAndSelectItems(dir,2,items,0);
        ILFree(item1); ILFree(item2); ILFree(dir);
        CHECK(SUCCEEDED(hr));
        std::puts("Waiting for both files from Explorer");
        const auto deadline = GetTickCount64()+240000;
        while (!log.copies && log.valid && GetTickCount64()<deadline) pump(40);
        CHECK(log.valid && log.enters && log.copies==1);
        for (auto& file:log.expected) CHECK(fs::is_regular_file(file));
        std::puts("PASS Explorer files copied without moving source");
    }
    window.requestClose();
    CHECK(app.poll(0)==UI_EXITED);
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
