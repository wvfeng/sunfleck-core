#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include <cstdio>
#include <stdexcept>
#include <vector>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

namespace {
struct Event {
    ui_node* target;
    ui_drag_action action;
    ui_drop_kind kind;
    int x, y;
    uint32_t allowed;
};

struct Log {
    std::vector<Event> events;
    ui_drop_effect answer = UI_DROP_EFFECT_COPY;
    bool reject_final = false, reject_legacy = false;
    bool disable_on_enter = false;
    int legacy = 0;
    std::string text;
    std::vector<std::string> files;

    static ui_drop_effect feedback(ui_node* target, ui_drag_action action, ui_drop_kind kind, int x, int y,
                                   uint32_t allowed, const ui_drop_data* data, void* context)
    {
        auto& log = *static_cast<Log*>(context);
        log.events.push_back({target,action,kind,x,y,allowed});
        if (action == UI_DRAG_ENTER && log.disable_on_enter) CHECK(ui_node_set_enabled(target,0) == UI_OK);
        CHECK((action == UI_DRAG_DROP) == (data != nullptr));
        if (data) {
            CHECK(data->kind == kind);
            if (kind == UI_DROP_TEXT) log.text = data->text;
            if (kind == UI_DROP_FILES) {
                log.files.clear();
                for (uint32_t i = 0; i < data->count; ++i) log.files.emplace_back(data->paths[i]);
            }
            if (log.reject_final) return UI_DROP_EFFECT_NONE;
        }
        return log.answer;
    }
    static int deliver(ui_node*, const ui_drop_data* data, void* context)
    {
        auto& log = *static_cast<Log*>(context);
        ++log.legacy;
        if (data->kind == UI_DROP_TEXT) log.text = data->text;
        return !log.reject_legacy;
    }
};

void exercise()
{
    Log log;
    App app(UI_SOFTWARE,true);
    const auto* page = R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <Border Id="left" Height="48"><TextBlock Text="child"/></Border>
        <Button Id="right" Content="right" Height="48"/>
        <TextBox Id="editor" AllowDrop="true" Text="old"/>
    </StackPanel></Window>)";
    app.loadFleck(page);
    auto left = app.findFleckNode("left"), right = app.findFleckNode("right"), editor = app.findFleckNode("editor");
    left.setDragFeedbackHandler(UI_DROP_TEXT | UI_DROP_FILES,Log::feedback,&log);
    right.setDragFeedbackHandler(UI_DROP_TEXT | UI_DROP_FILES,Log::feedback,&log);
    right.setDropHandler(UI_DROP_TEXT,Log::deliver,&log);
    app.openWindow();
    auto* native = app.nativeHandle();
    CHECK(ui_host_resize(native,560,360,144) == UI_OK);
    CHECK(ui_host_focus(native,1) == UI_OK);
    app.poll(0);
    const auto a = left.nativeHandle()->visible, b = right.nativeHandle()->visible, c = editor.nativeHandle()->visible;
    const int x = a.left + 8, y = a.top + 12, bx = b.left + 8, by = b.top + 12;
    const int cx = c.left + 8, cy = c.top + 12;
    ui_drop_data text{UI_DROP_TEXT,"测试 🌐"};
    auto enter = [&] { return app.hostDrag(UI_DRAG_ENTER,x,y,UI_DROP_TEXT); };
    auto cancel = [&] { CHECK(app.hostDrag(UI_DRAG_LEAVE,0,0,UI_DROP_TEXT) == UI_DROP_EFFECT_NONE); };
    auto drop = [&](int px,int py) { return app.hostDrag(UI_DRAG_DROP,px,py,UI_DROP_TEXT,UI_DROP_EFFECT_COPY,&text); };
    CHECK(enter() == UI_DROP_EFFECT_COPY);
    CHECK(log.events.size() == 1 && log.events[0].action == UI_DRAG_ENTER);
    CHECK(log.events[0].target == left.nativeHandle() && log.events[0].x == x && log.events[0].y == y);
    CHECK(app.hostDrag(UI_DRAG_MOVE,x+2,y,UI_DROP_TEXT) == UI_DROP_EFFECT_COPY);
    CHECK(app.hostDrag(UI_DRAG_MOVE,bx,by,UI_DROP_TEXT) == UI_DROP_EFFECT_COPY);
    CHECK(log.events.size() == 4 && log.events[1].action == UI_DRAG_MOVE && log.events[1].x == x+2);
    CHECK(log.events[2].target == left.nativeHandle() && log.events[2].action == UI_DRAG_LEAVE);
    CHECK(log.events[3].target == right.nativeHandle() && log.events[3].action == UI_DRAG_ENTER);
    CHECK(log.legacy == 0 && log.text.empty());
    CHECK(drop(bx,by) == UI_DROP_EFFECT_COPY && log.legacy == 1 && log.text == text.text);
    cancel();
    CHECK(log.events.size() == 5 && log.events.back().action == UI_DRAG_DROP);
    CHECK(log.events.back().x == bx && log.events.back().y == by);

    const char* files[] = {"C:/路径/a.txt","C:/spaced file.csv"};
    ui_drop_data paths{UI_DROP_FILES,nullptr,files,2};
    log.answer = UI_DROP_EFFECT_LINK;
    CHECK(app.hostDrag(UI_DRAG_ENTER,x,y,UI_DROP_FILES) == UI_DROP_EFFECT_NONE);
    CHECK(app.hostDrag(UI_DRAG_MOVE,x,y,UI_DROP_FILES,5) == UI_DROP_EFFECT_LINK);
    CHECK(log.events.back().allowed == 5);
    CHECK(app.hostDrag(UI_DRAG_DROP,x,y,UI_DROP_FILES,5,&paths) == UI_DROP_EFFECT_LINK);
    CHECK(log.files.size() == 2 && log.files[0] == files[0] && log.files[1] == files[1]);
    log.answer = UI_DROP_EFFECT_MOVE;
    CHECK(app.hostDrag(UI_DRAG_ENTER,x,y,UI_DROP_TEXT,3) == UI_DROP_EFFECT_MOVE);
    cancel();
    CHECK(log.events.back().action == UI_DRAG_LEAVE);

    log.answer = UI_DROP_EFFECT_NONE;
    CHECK(enter() == UI_DROP_EFFECT_NONE && drop(x,y) == UI_DROP_EFFECT_NONE);
    CHECK(log.events.back().action == UI_DRAG_LEAVE);
    log.answer = UI_DROP_EFFECT_COPY;
    log.reject_final = true;
    CHECK(app.hostDrag(UI_DRAG_ENTER,bx,by,UI_DROP_TEXT) == UI_DROP_EFFECT_COPY);
    CHECK(drop(bx,by) == UI_DROP_EFFECT_NONE && log.legacy == 1);
    log.reject_final = false;
    log.reject_legacy = true;
    CHECK(app.hostDrag(UI_DRAG_ENTER,bx,by,UI_DROP_TEXT) == UI_DROP_EFFECT_COPY);
    CHECK(drop(bx,by) == UI_DROP_EFFECT_NONE && log.legacy == 2);
    log.reject_legacy = false;
    CHECK(app.hostDrag(UI_DRAG_ENTER,cx,cy,UI_DROP_TEXT) == UI_DROP_EFFECT_COPY);
    CHECK(editor.text() == "old");
    CHECK(drop(cx,cy) == UI_DROP_EFFECT_COPY && editor.text() == text.text);

    CHECK(enter() == UI_DROP_EFFECT_COPY);
    CHECK(app.hostDrag(UI_DRAG_MOVE,-1,-1,UI_DROP_TEXT) == UI_DROP_EFFECT_NONE);
    CHECK(log.events.back().action == UI_DRAG_LEAVE);
    CHECK(app.hostDrag(UI_DRAG_MOVE,x,y,UI_DROP_TEXT) == UI_DROP_EFFECT_COPY);
    left.setEnabled(false);
    CHECK(log.events.back().action == UI_DRAG_LEAVE);
    cancel();
    left.setEnabled(true);
    CHECK(enter() == UI_DROP_EFFECT_COPY);
    left.setDragFeedbackHandler(0,nullptr);
    CHECK(log.events.back().action == UI_DRAG_LEAVE);
    cancel();
    CHECK(enter() == UI_DROP_EFFECT_NONE);
    cancel();
    right.setDragFeedbackHandler(0,nullptr);
    CHECK(app.hostDrag(UI_DRAG_ENTER,bx,by,UI_DROP_TEXT) == UI_DROP_EFFECT_COPY);
    CHECK(drop(bx,by) == UI_DROP_EFFECT_COPY && log.legacy == 3);
    left.setDragFeedbackHandler(UI_DROP_TEXT | UI_DROP_FILES,Log::feedback,&log);
    ui_drop_effect effect{};
    CHECK(app.hostDrag(UI_DRAG_ENTER,x,y,UI_DROP_FILES) == UI_DROP_EFFECT_COPY);
    ui_drop_data invalid{UI_DROP_FILES};
    CHECK(ui_host_drag(native,UI_DRAG_DROP,x,y,UI_DROP_FILES,1,&invalid,&effect) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(effect == UI_DROP_EFFECT_NONE && log.events.back().action == UI_DRAG_LEAVE);
    log.disable_on_enter = true;
    CHECK(enter() == UI_DROP_EFFECT_NONE && log.events.back().action == UI_DRAG_LEAVE);
    log.disable_on_enter = false;
    cancel();
    left.setEnabled(true);
    CHECK(enter() == UI_DROP_EFFECT_COPY);
    app.refreshFleck(page);
    CHECK(log.events.back().action == UI_DRAG_LEAVE);
    app.poll(0);
    CHECK(app.findFleckNode("left").nativeHandle() == left.nativeHandle());
    CHECK(enter() == UI_DROP_EFFECT_COPY);
    CHECK(ui_host_focus(native,0) == UI_OK && log.events.back().action == UI_DRAG_LEAVE);
    CHECK(ui_host_drag(native,UI_DRAG_DROP,x,y,UI_DROP_TEXT,1,&text,&effect) == UI_ERROR_INVALID_STATE);
    CHECK(enter() == UI_DROP_EFFECT_COPY);
    app.requestClose();
    CHECK(app.poll(0) == UI_EXITED && log.events.back().action == UI_DRAG_LEAVE);
}
}

int main()
{
    try { exercise(); return 0; }
    catch (const std::exception& error) { std::fprintf(stderr,"%s\n",error.what()); return 1; }
}
