#include <sunfleck/fleck_page.hpp>
#include "../src/ui_tree.h"
#include "../src/fleck.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <atomic>

#define REQUIRE(value) do { if (!(value)) { throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + ": " #value); } } while (false)

class BindingTestModel {
public:
    explicit BindingTestModel(sunfleck::App& app) : app_(app) {}
    inline static std::atomic<bool> progress_seen = false;
    inline static std::atomic<bool> continue_work = false;
    mutable int getterReads = 0;
    struct Details { std::string directField = "Field"; } details;
    int count() const { ++getterReads; return count_; }
    std::string caption() const { return caption_; }
    void configureConverters(sunfleck::PropertyModel& properties) {
        properties.addConverter("Twice",UI_VALUE_INT,[](void*,const ui_binding_value* inputs,uint32_t count,ui_binding_value* result) {
            if (count!=1 || inputs[0].kind!=UI_VALUE_INT) return UI_ERROR_INVALID_ARGUMENT;
            result->kind=UI_VALUE_INT;
            result->integer=2*inputs[0].integer;
            return UI_OK;
        });
    }
    void caption(std::string value) { caption_ = std::move(value); changed_.notify("caption"); }
    bool enabled() const { return enabled_; }
    void enabled(bool value) { enabled_ = value; changed_.notify("enabled"); }
    std::string name() const { return name_; }
    void name(std::string value)
    {
        if (value == "reject") { throw std::runtime_error("Rejected name"); }
        name_ = std::move(value);
        changed_.notify("name");
    }
    int volume() const { return volume_; }
    void volume(int value) { volume_ = value; changed_.notify("volume"); }
    void increment(sunfleck::CancellationToken token)
    {
        app_.invokeAsync([&] { caption("Processing..."); progress_seen = true; }, token).get();
        while (!continue_work.load()) { token.throwIfCancelled(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        app_.invokeAsync([&] { count_ += *resource_; changed_.notify("count"); caption("Increment"); }, token).get();
    }
    auto subscribePropertyChanged(sunfleck::PropertyChangedHandler handler) { return changed_.subscribe(std::move(handler)); }
private:
    sunfleck::App& app_;
    std::unique_ptr<int> resource_ = std::make_unique<int>(1); // Deliberately noncopyable model.
    int count_ = 0, volume_ = 25;
    bool enabled_ = true;
    std::string name_ = "Initial", caption_ = "Increment";
    sunfleck::PropertyChangedEvent changed_;
};
#include "property_page.hpp"

namespace {
std::string xml, binary;
using Page = sunfleck::FleckPage<BindingTestModel>;
ui_result load_xml(ui_app* app, ui_model* model, const ui_fleck_data_context* context, ui_fleck_diagnostic* diagnostic)
{
    return ui_app_load_fleck_with_model(app, xml.data(), xml.size(), model, context, diagnostic);
}
ui_result load_binary(ui_app* app, ui_model* model, const ui_fleck_data_context* context, ui_fleck_diagnostic* diagnostic)
{
    return ui_app_load_fleck_resource_with_model(app, binary.data(), binary.size(), model, context, diagnostic);
}
std::unique_ptr<Page> load(sunfleck::App& app, BindingTestModel& model, unsigned mode)
{
    if (mode == 0) { return sunfleck::generated::load_properties::load(app, model); }
    if (mode == 3) { return sunfleck::generated::load_properties::load(app, model, xml); }
    auto page = std::make_unique<Page>(app, model);
    model.configureConverters(page->properties());
    page->bindAsyncCommand<&BindingTestModel::increment>("increment");
    page->bindProperty("caption", [](const auto& m) { return m.caption(); });
    page->bindProperty("count", [](const auto& m) { return m.count(); });
    page->bindProperty("enabled", [](const auto& m) { return m.enabled(); }, [](auto& m, bool v) { m.enabled(v); });
    page->bindProperty("name", [](const auto& m) { return m.name(); }, [](auto& m, std::string v) { m.name(std::move(v)); });
    page->bindProperty("volume", [](const auto& m) { return m.volume(); }, [](auto& m, int v) { m.volume(v); });
    page->bindProperty("details.directField", [](const auto& m) { return m.details.directField; }, [](auto& m, std::string v) { m.details.directField = std::move(v); });
    page->load(mode == 1 ? load_xml : load_binary);
    return page;
}
std::vector<uint8_t> exercise(unsigned mode)
{
    BindingTestModel::progress_seen = false;
    BindingTestModel::continue_work = false;
    // Always release a waiting worker if an assertion throws.
    struct Release { ~Release() { BindingTestModel::continue_work = true; } };
    sunfleck::App app(UI_SOFTWARE, true);
    BindingTestModel model(app);
    auto page = load(app, model, mode);
    Release release;
    auto count = app.findFleckNode("count"), button = app.findFleckNode("increment"), editor = app.findFleckNode("editor");
    REQUIRE(count.text() == "Count: 0" && app.findFleckNode("other").text() == "Total, 0");
    REQUIRE(app.findFleckNode("literal").text() == "{Binding caption}");
    auto field = app.findFleckNode("field");
    REQUIRE(field.text() == "Field");
    field.nativeHandle()->text = L"Edited field";
    binding_user_changed(*field.nativeHandle(), UI_PROPERTY_TEXT);
    REQUIRE(model.details.directField == "Edited field");
    model.details.directField = "Notified field";
    page->notifyPropertyChanged("details.directField");
    REQUIRE(field.text() == "Notified field");
    app.openWindow(); page->poll(0);
    app.activateButton(); app.activateButton();
    REQUIRE(page->busy() && button.text() == "Increment" && model.count() == 0);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (button.text() != "Processing..." && std::chrono::steady_clock::now() < deadline) { page->poll(0); std::this_thread::yield(); }
    REQUIRE(BindingTestModel::progress_seen && page->busy() && button.text() == "Processing..." && model.caption() == "Processing...");
    REQUIRE(model.count() == 0);
    editor.nativeHandle()->text = L"While running";
    binding_user_changed(*editor.nativeHandle(), UI_PROPERTY_TEXT);
    REQUIRE(model.name() == "While running");
    BindingTestModel::continue_work = true;
    while (page->busy() && std::chrono::steady_clock::now() < deadline) { page->poll(2); }
    REQUIRE(!page->busy() && model.count() == 1 && count.text() == "Count: 1");
    REQUIRE(app.findFleckNode("twice").text()=="2");
    REQUIRE(app.findFleckNode("snapshot").text() == "0");
    model.caption("Updated caption");
    REQUIRE(button.text() == "Updated caption");
    // The original model keeps its event subscription throughout execution.
    model.name("Changed");
    REQUIRE(editor.text() == "Changed" && app.findFleckNode("name").text() == "Changed");
    editor.nativeHandle()->text = L"Edited";
    binding_user_changed(*editor.nativeHandle(), UI_PROPERTY_TEXT);
    REQUIRE(model.name() == "Edited" && app.findFleckNode("name").text() == "Edited");
    auto deferred = app.findFleckNode("deferred");
    deferred.nativeHandle()->text = L"Deferred";
    binding_user_changed(*deferred.nativeHandle(), UI_PROPERTY_TEXT);
    REQUIRE(model.name() == "Edited");
    deferred.updateSource(UI_PROPERTY_TEXT);
    REQUIRE(model.name() == "Deferred" && editor.text() == "Deferred");
    editor.nativeHandle()->text = L"reject";
    REQUIRE(ui_node_update_source(editor.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_STATE);
    REQUIRE(editor.text() == "Deferred" && page->takeError());
    auto slider = app.findFleckNode("slider");
    slider.nativeHandle()->slider_value = 75;
    binding_user_changed(*slider.nativeHandle(), UI_PROPERTY_VALUE);
    REQUIRE(model.volume() == 75 && app.findFleckNode("progress").value() == 75);
    model.enabled(false); page->poll(0);
    REQUIRE(!button.enabled());
    app.activateButton(); REQUIRE(!page->busy() && model.count() == 1);
    model.enabled(true);
    button.setText("Custom");
    page->refresh();
    REQUIRE(button.text() == "Custom" && button.enabled());
    page->poll(0);
    uint32_t width = 0, height = 0;
    const auto* pixels = ui_app_pixels(app.nativeHandle(), &width, &height);
    REQUIRE(pixels);
    std::vector<uint8_t> frame(pixels, pixels + size_t(width) * height * 4);
    page.reset();
    model.name("After unsubscribe");
    REQUIRE(editor.text().empty()); // Destroyed inherited context resolves the default.

    return frame;
}
void notifications()
{
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::PropertyModel model(app);
    auto root = app.createNode(UI_STACK_PANEL), label = app.createNode(UI_TEXT_BLOCK), slider = app.createNode(UI_SLIDER);
    root.append(label); root.append(slider); app.setRoot(root);
    int number = 2, reads = 0;
    model.property("Number", [&] { ++reads; return number; }, [&](int value) { number = value; });
    model.bind(label, UI_PROPERTY_TEXT, "Number", UI_BIND_ONE_WAY, UI_UPDATE_PROPERTY_CHANGED, "Value: {0}");
    model.bind(slider, UI_PROPERTY_VALUE, "Number");
    const auto before = reads;
    model.beginUpdate(); number = 3; model.notify("Number"); number = 4; model.notify("Number");
    REQUIRE(label.text() == "Value: 2");
    model.endUpdate(); REQUIRE(reads == before + 1 && label.text() == "Value: 4" && slider.value() == 4);
    ui_result thread_status = UI_OK;
    std::thread worker([&] {
        thread_status = ui_model_notify_property_changed(model.nativeHandle(), "Number");
        app.post([&] { number = 5; model.notify("Number"); });
    });
    worker.join(); REQUIRE(thread_status == UI_ERROR_WRONG_THREAD);
    app.openWindow(); app.poll(0); REQUIRE(label.text() == "Value: 5");
    number = 101;
    REQUIRE(ui_model_notify_property_changed(model.nativeHandle(), "Number") == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(slider.value() == 5);
    number = 6; model.notify();
    app.post([] { throw std::runtime_error("Posted error"); });
    try { app.poll(0); REQUIRE(false); } catch (const std::runtime_error& e) { REQUIRE(std::string(e.what()) == "Posted error"); }
}
void errors()
{
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::PropertyModel model(app);
    model.property("Caption", [] { return std::string("test"); });
    ui_fleck_diagnostic diagnostic{};
    const std::string valid = "<Window xmlns='urn:sunfleck:v1'><Button Id='keep' Content='{Binding Caption}'/></Window>";
    REQUIRE(ui_app_load_fleck_with_model(app.nativeHandle(), valid.data(), valid.size(), model.nativeHandle(), nullptr, &diagnostic) == UI_OK);
    auto previous = app.findFleckNode("keep");
    const char* invalid[] = {
        "<Button TextBinding='Caption'/>",
        "<Button Content='{Binding Missing}'/>",
        "<Button IsEnabled='{Binding Caption}'/>",
        "<Button Content='{Binding Caption, Mode=TwoWay}'/>",
        "<Button Content='{Binding Caption, Mode=OneWay, Mode=OneTime}'/>",
        "<Button Content='{Binding Caption, StringFormat=oops}'/>",
        "<Button Content='{Binding Caption, Unknown=1}'/>",
        "<Button Content='{Binding Caption}' Text='{Binding Caption}'/>",
        "<Button Command='Caption'/>"
    };
    for (auto element : invalid) {
        const auto input = std::string("<Window xmlns='urn:sunfleck:v1'>") + element + "</Window>";
        REQUIRE(ui_app_load_fleck_with_model(app.nativeHandle(), input.data(), input.size(), model.nativeHandle(), nullptr, &diagnostic) == UI_ERROR_INVALID_ARGUMENT);
        REQUIRE(diagnostic.code != UI_FLECK_NONE && diagnostic.line && diagnostic.column);
        REQUIRE(app.findFleckNode("keep").nativeHandle() == previous.nativeHandle());
    }
    auto old = binary; old[5] = 3;
    REQUIRE(ui_app_load_fleck_resource_with_model(app.nativeHandle(), old.data(), old.size(), model.nativeHandle(), nullptr, &diagnostic) == UI_ERROR_VERSION_MISMATCH);
    const std::string two_way = "<Window xmlns='urn:sunfleck:v1'>\n  <Button Content='{Binding Caption, Mode=TwoWay}'/>\n</Window>";
    REQUIRE(ui_app_load_fleck_with_model(app.nativeHandle(), two_way.data(), two_way.size(), model.nativeHandle(), nullptr, &diagnostic) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(diagnostic.code == UI_FLECK_VALUE && diagnostic.line == 2 && diagnostic.column == 11);
    REQUIRE(std::string(diagnostic.message) == "Button.Content does not support TwoWay; use OneWay for model changes");
    REQUIRE(app.findFleckNode("keep").nativeHandle() == previous.nativeHandle());
}
void shared_editors()
{
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::PropertyModel model(app);
    auto area = app.createNode(UI_TEXT_BOX), line = app.createNode(UI_TEXT_BOX);
    area.setAcceptsReturn(true);
    std::string value = "Initial";
    int writes = 0;
    model.property("Text", [&] { return value; }, [&](std::string next) { ++writes; value = std::move(next); });
    model.bind(area, UI_PROPERTY_TEXT, "Text");
    model.bind(line, UI_PROPERTY_TEXT, "Text");
    REQUIRE(!binding_allows_line_breaks(*area.nativeHandle()));
    area.nativeHandle()->text = L"First\nSecond";
    REQUIRE(ui_node_update_source(area.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(writes == 0 && value == "Initial" && area.text() == "Initial" && line.text() == "Initial");
    // A rejected low-level bind must preserve the active property subscription.
    REQUIRE(ui_node_bind_text(line.nativeHandle(), nullptr, UI_BIND_ONE_TIME) == UI_ERROR_INVALID_ARGUMENT);
    value = "Changed"; model.notify("Text");
    REQUIRE(line.text() == "Changed");
    line.clearBinding(UI_PROPERTY_TEXT);
    REQUIRE(binding_allows_line_breaks(*area.nativeHandle()));
    area.nativeHandle()->text = L"First\nSecond";
    area.updateSource(UI_PROPERTY_TEXT);
    REQUIRE(writes == 1 && value == "First\nSecond");
}
class FailureModel {
public:
    explicit FailureModel(sunfleck::App& owner) : app(owner) {}
    std::string caption() const { return text; }
    std::string text = "Initial";
    bool fail = true;
    inline static std::atomic<bool> release = false;
    inline static std::atomic<bool> exited = false;
    void run(sunfleck::CancellationToken token)
    {
        struct Exit { ~Exit() { exited = true; } } exit;
        app.invokeAsync([&] { text = "Provisional"; changed.notify("caption"); }, token).get();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!release && std::chrono::steady_clock::now() < deadline) { token.throwIfCancelled(); std::this_thread::yield(); }
        if (fail) { throw std::runtime_error("Async failure"); }
        app.invokeAsync([&] { text = "Finished"; changed.notify("caption"); }, token).get();
    }
    auto subscribePropertyChanged(sunfleck::PropertyChangedHandler handler) { return changed.subscribe(std::move(handler)); }
private:
    sunfleck::App& app;
    sunfleck::PropertyChangedEvent changed;
};
ui_result load_failure(ui_app* app, ui_model* model, const ui_fleck_data_context* context, ui_fleck_diagnostic* diagnostic)
{
    const std::string input = "<Window xmlns='urn:sunfleck:v1'><Button Id='run' Content='{Binding caption}' Command='{Binding run}' CommandMode='Async'/></Window>";
    return ui_app_load_fleck_with_model(app, input.data(), input.size(), model, context, diagnostic);
}
void async_failure_and_disposal()
{
    for (bool dispose : {false, true}) {
        sunfleck::App app(UI_SOFTWARE, true);
        FailureModel model(app);
        FailureModel::release = false; FailureModel::exited = false;
        auto page = std::make_unique<sunfleck::FleckPage<FailureModel>>(app, model);
        // Release worker before destroying page during exception unwinding.
        struct Guard { ~Guard() { FailureModel::release = true; } } guard;
        page->bindAsyncCommand<&FailureModel::run>("run");
        page->bindProperty("caption", [](const auto& m) { return m.caption(); });
        page->load(load_failure);
        app.openWindow(); page->poll(0); app.activateButton();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        auto button = app.findFleckNode("run");
        while (button.text() != "Provisional" && std::chrono::steady_clock::now() < deadline) { page->poll(0); }
        REQUIRE(button.text() == "Provisional" && model.caption() == "Provisional" && page->busy());
        FailureModel::release = true;
        if (dispose) {
            page.reset();
            REQUIRE(FailureModel::exited && button.text().empty() && model.caption() == "Provisional");
            app.poll(0);
        } else {
            while (page->busy() && std::chrono::steady_clock::now() < deadline) { page->poll(0); }
            REQUIRE(!page->busy() && model.caption() == "Provisional" && button.text() == "Provisional");
            const auto error = page->takeError(); REQUIRE(error);
            try { std::rethrow_exception(error); } catch (const std::runtime_error& e) { REQUIRE(std::string(e.what()) == "Async failure"); }
            // A failed command releases its single-flight state and may be retried.
            model.fail = false;
            app.activateButton();
            while (page->busy() && std::chrono::steady_clock::now() < deadline) { page->poll(0); }
            REQUIRE(!page->busy() && model.caption() == "Finished" && button.text() == "Finished");
        }
    }
}
void native_async_source_lifetime()
{
    sunfleck::App app(UI_SOFTWARE, true);
    auto source = app.createTextSource("Initial");
    sunfleck::PropertyModel properties(app);
    properties.textSource("Text", source);
    auto button = app.createNode(UI_BUTTON);
    properties.bind(button, UI_PROPERTY_CONTENT, "Text");
    app.setRoot(button);
    struct State { sunfleck::App& app; ui_text_source* source; std::atomic<bool> release = false; } state{app, source.nativeHandle()};
    const ui_async_command_options options{sizeof(options), 2,
        [](void* raw, const ui_cancellation_token* token) -> ui_result {
            auto& state = *static_cast<State*>(raw);
            state.app.invokeAsync([&] { REQUIRE(ui_text_source_set(state.source, "Busy") == UI_OK); }, sunfleck::CancellationToken(token)).get();
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!state.release && std::chrono::steady_clock::now() < deadline) {
                if (ui_cancellation_requested(token)) { return UI_CANCELLED; }
                std::this_thread::yield();
            }
            return UI_OK;
        },
        nullptr,
        [](void* raw, ui_result result) { if (result == UI_OK) { ui_text_source_set(static_cast<State*>(raw)->source, "Final"); } }, &state};
    ui_command* raw = nullptr;
    REQUIRE(ui_command_create_async(app.nativeHandle(), &options, &raw) == UI_OK);
    std::unique_ptr<ui_command, decltype(&ui_command_destroy)> command(raw, ui_command_destroy);
    struct Guard { State& state; ~Guard() { state.release = true; } } guard{state};
    REQUIRE(ui_node_bind_command(button.nativeHandle(), raw) == UI_OK);
    app.openWindow(); app.poll(0); app.activateButton();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (button.text() != "Busy" && std::chrono::steady_clock::now() < deadline) { app.poll(0); }
    REQUIRE(button.text() == "Busy");
    REQUIRE(ui_text_source_set(source.nativeHandle(), "External") == UI_OK);
    REQUIRE(button.text() == "External");
    state.release = true;
    uint32_t running = 1;
    while (running && std::chrono::steady_clock::now() < deadline) { app.poll(0); REQUIRE(ui_command_is_running(raw, &running) == UI_OK); }
    REQUIRE(!running && button.text() == "Final");
}
void cancel_pending_cpp_dispatch()
{
    sunfleck::App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    app.setRoot(button);
    struct State {
        sunfleck::App& app;
        std::atomic<bool> queued = false, exited = false;
        bool changed = false;
    } state{app};
    const ui_async_command_options options{sizeof(options), 2,
        [](void* raw, const ui_cancellation_token* token) -> ui_result {
            auto& state = *static_cast<State*>(raw);
            // Explicit token works even on a child thread without native TLS.
            auto child = std::async(std::launch::async, [&] {
                auto pending = state.app.invokeAsync([&] { state.changed = true; }, sunfleck::CancellationToken(token));
                state.queued = true;
                try { pending.get(); return UI_ERROR_INVALID_STATE; }
                catch (const sunfleck::Error& error) { return error.result(); }
            });
            const auto result = child.get();
            state.exited = true;
            return result;
        }, nullptr, nullptr, &state};
    ui_command* raw = nullptr;
    REQUIRE(ui_command_create_async(app.nativeHandle(), &options, &raw) == UI_OK);
    std::unique_ptr<ui_command, decltype(&ui_command_destroy)> command(raw, ui_command_destroy);
    REQUIRE(ui_node_bind_command(button.nativeHandle(), raw) == UI_OK);
    app.openWindow(); app.poll(0); app.activateButton();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!state.queued && std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
    REQUIRE(state.queued);
    command.reset(); // Must release the queued future before joining the worker.
    REQUIRE(state.exited && !state.changed);
    app.poll(0);
    REQUIRE(!state.changed);
}
void native_completion_order()
{
    sunfleck::App app(UI_SOFTWARE, true);
    auto button = app.createNode(UI_BUTTON);
    app.setRoot(button);
    struct State {
        ui_app* app;
        std::atomic<bool> posted = false;
        int progress = 0, completed = 0;
    } state{app.nativeHandle()};
    const ui_async_command_options options{sizeof(options), 2,
        [](void* raw, const ui_cancellation_token* token) -> ui_result {
            auto& state = *static_cast<State*>(raw);
            const auto result = ui_app_post_cancellable(state.app, token,
                [](void* raw) { ++static_cast<State*>(raw)->progress; }, raw, nullptr);
            state.posted = true;
            return result;
        }, nullptr,
        [](void* raw, ui_result result) {
            auto& state = *static_cast<State*>(raw);
            state.completed = result == UI_OK && state.progress == 1 ? 1 : -1;
        }, &state};
    ui_command* raw = nullptr;
    REQUIRE(ui_command_create_async(app.nativeHandle(), &options, &raw) == UI_OK);
    std::unique_ptr<ui_command, decltype(&ui_command_destroy)> command(raw, ui_command_destroy);
    REQUIRE(ui_node_bind_command(button.nativeHandle(), raw) == UI_OK);
    app.openWindow(); app.poll(0); app.activateButton();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!state.posted && std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
    REQUIRE(state.posted);
    // Simulate a slow frame/debugger pause: execute finishes before UI resumes.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    while (!state.completed && std::chrono::steady_clock::now() < deadline) { app.poll(0); }
    REQUIRE(state.completed == 1 && state.progress == 1);
}
}
static void collection_bindings() {
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel rows(app);
    rows.enableTextCollection();
    const char* initial[] = {"same","same","last"};
    rows.spliceItems(0,0,initial);
    auto original = rows.item(1);
    REQUIRE(rows.item(0).first != original.first);
    const std::string page = "<Window xmlns='urn:sunfleck:v1'><StackPanel Id='scope'><TextBlock Id='count' Text='{Binding Count}'/>"
                  "<TextBlock Id='revision' Text='{Binding Revision}'/></StackPanel></Window>";
    REQUIRE(ui_app_load_fleck_with_model(app.nativeHandle(),page.data(),page.size(),rows.nativeHandle(),nullptr,nullptr)==UI_OK);
    auto count = app.findFleckNode("count"), revision = app.findFleckNode("revision");
    REQUIRE(count.text()=="3" && revision.text()=="1");
    auto list = app.createNode(UI_LIST_VIEW);
    list.setItemsSource(rows.nativeHandle());
    app.setRoot(list);
    app.openWindow();
    app.poll(0);
    REQUIRE(list.childCount(UI_VISUAL_TREE)==3);
    list.setValue(1);
    auto selected = list.child(UI_VISUAL_TREE,1).nativeHandle();
    rows.moveItems(1,1,0);
    app.poll(0);
    REQUIRE(rows.item(0)==original && revision.text()=="2");
    REQUIRE(list.value()==0 && list.child(UI_VISUAL_TREE,0).nativeHandle()==selected);
    const char* invalid[]={"ok","\xff"};
    REQUIRE(ui_collection_splice(rows.nativeHandle(),0,1,invalid,2)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(rows.item(0)==original && revision.text()=="2");
    rows.spliceItems(1,2,{});
    app.poll(0);
    REQUIRE(count.text()=="1" && revision.text()=="3");
    REQUIRE(list.childCount(UI_VISUAL_TREE)==1 && list.child(UI_VISUAL_TREE,0).text()=="same");
    list.setItemsSource(nullptr);
    app.poll(0);
    REQUIRE(list.childCount(UI_VISUAL_TREE)==0);
    std::vector<const char*> many(100000,"row");
    rows.spliceItems(1,0,many);
    REQUIRE(count.text()=="100001" && rows.item(100000).second=="row");
    list.setItemsSource(rows.nativeHandle());
    REQUIRE(list.childCount(UI_VISUAL_TREE)<32);
    app.poll(0);
    const auto realized = list.childCount(UI_VISUAL_TREE);
    REQUIRE(realized>0 && realized<64);
    list.setValue(100000);
    auto chosen = rows.item(100000).first;
    list.nativeHandle()->offset = list.nativeHandle()->scroll_limit;
    binding_app_dirty(app.nativeHandle());
    app.poll(0);
    REQUIRE(list.childCount(UI_VISUAL_TREE)<64);
    REQUIRE(list.child(UI_VISUAL_TREE,list.childCount(UI_VISUAL_TREE)-1).itemIdentity()==chosen);
    rows.moveItems(100000,1,0);
    app.poll(0);
    REQUIRE(list.value()==0);
    {
        sunfleck::PropertyModel detail(app), records(app);
        std::string caption="entry";
        detail.property("Caption",[&]{return caption;});
        int quantity = 7;
        detail.property("Quantity", [&]{ return quantity; }, [&](int value){ quantity = value; });
        records.enableTextCollection();
        std::vector<ui_model*> contexts(many.size(),detail.nativeHandle());
        records.spliceModels(0,0,many,contexts);
        auto table=app.createNode(UI_DATA_GRID);
        std::vector<ui_data_grid_column> columns(200,{"Caption","Name",96,0});
        columns.front() = {"Quantity", "Quantity", 96, 1};
        table.setGridColumns(columns.data(),static_cast<uint32_t>(columns.size()));
        table.setItemsSource(records.nativeHandle());
        app.setRoot(table);
        app.poll(0);
        REQUIRE(table.childCount(UI_VISUAL_TREE)>0 && table.childCount(UI_VISUAL_TREE)<32);
        auto row=table.child(UI_VISUAL_TREE,0);
        auto cells=row.child(UI_VISUAL_TREE,0).childCount(UI_VISUAL_TREE);
        REQUIRE(cells>0 && cells<16);
        auto cell = row.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0);
        auto edit = [&](const wchar_t* value) {
            cell.nativeHandle()->text = value;
            binding_user_changed(*cell.nativeHandle(), UI_PROPERTY_TEXT);
        };
        edit(L"11");
        REQUIRE(quantity == 7);
        cell.finishCellEdit(false);
        REQUIRE(cell.text() == "7" && quantity == 7);
        edit(L"-23");
        cell.finishCellEdit(true);
        REQUIRE(quantity == -23);
        edit(L"5x");
        REQUIRE(ui_data_grid_finish_edit(cell.nativeHandle(),1) == UI_ERROR_INVALID_ARGUMENT);
        REQUIRE(quantity == -23 && cell.text() == "5x");
        REQUIRE(ui_data_grid_finish_edit(cell.nativeHandle(),1) == UI_ERROR_INVALID_ARGUMENT);
        REQUIRE(cell.validation(UI_PROPERTY_TEXT).code == "invalid_source_value");
        edit(L"12");
        cell.finishCellEdit(true);
        REQUIRE(cell.validation(UI_PROPERTY_TEXT).status == UI_OK);
        table.setSelectedItems({records.item(1).first});
        REQUIRE(table.selectedItems()==std::vector<uint64_t>{records.item(1).first});
        table.setSelectedItems({});
        table.nativeHandle()->offset=table.nativeHandle()->scroll_limit;
        table.nativeHandle()->horizontal_offset=table.nativeHandle()->horizontal_limit;
        binding_app_dirty(app.nativeHandle());
        app.poll(0);
        REQUIRE(table.nativeHandle()->table->first>180);
        REQUIRE(table.selectedItems().empty());
        REQUIRE(table.child(UI_VISUAL_TREE,table.childCount(UI_VISUAL_TREE)-1).itemIdentity()==records.item(99999).first);
        app.setRoot(list);
    }
    {
        sunfleck::PropertyModel detail(app);
        ui_model* contexts[] = {detail.nativeHandle()};
        const char* labels[] = {"detail"};
        rows.spliceModels(0,100001,labels,contexts);
        app.poll(0);
        REQUIRE(rows.itemModel(0)==detail.nativeHandle());
        REQUIRE(binding_data_context(*list.child(UI_VISUAL_TREE,0).nativeHandle())==detail.nativeHandle());
    }
    REQUIRE(rows.itemModel(0)==nullptr && rows.itemCount()==1);
    sunfleck::PropertyModel view(app);
    const char* choices[] = {"zinc","tin","tin","lead"};
    rows.spliceItems(0,1,choices);
    view.setCollectionView(rows,UI_COLLECTION_ASCENDING,"in");
    REQUIRE(view.itemCount()==3 && view.item(0)==rows.item(1));
    REQUIRE(view.item(1)==rows.item(2) && view.item(2)==rows.item(0));
    rows.moveItems(2,1,1);
    REQUIRE(view.item(0)==rows.item(1));
    REQUIRE(ui_collection_splice(view.nativeHandle(),0,1,nullptr,0)==UI_ERROR_INVALID_STATE);
    REQUIRE(ui_collection_set_view(view.nativeHandle(),view.nativeHandle(),UI_COLLECTION_ASCENDING,"")==UI_ERROR_INVALID_ARGUMENT);
    view.setCollectionView(rows,UI_COLLECTION_DESCENDING,"");
    REQUIRE(view.itemCount()==4 && view.item(0)==rows.item(0));
    view.setCollectionView(rows);
    view.setGroupByLabel(true);
    REQUIRE(view.groupCount()==3 && view.group(0).key=="zinc");
    rows.moveItems(1,1,3);
    REQUIRE(view.group(1).key=="tin" && view.group(1).first==1 && view.group(1).count==2);
    REQUIRE(view.item(1)==rows.item(1) && view.item(2)==rows.item(3));
    view.setGroupByLabel(false);
    REQUIRE(view.groupCount()==0 && view.item(2)==rows.item(2));
}

static void native_template_properties()
{
    const std::string face=R"xml(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.Frame" Namespace="urn:face" TargetType="Button">
      <Border CornerRadius="{TemplateBinding CornerRadius}" Padding="{TemplateBinding Padding}"
              ClipToBounds="{TemplateBinding ClipToBounds}" IsHitTestVisible="{TemplateBinding IsHitTestVisible}"
              Visibility="{TemplateBinding Visibility}" Opacity="{TemplateBinding Opacity}">
        <TextBlock FontSize="{TemplateBinding FontSize}" Foreground="{TemplateBinding Foreground}" Text="OK"/>
      </Border>
    </ControlTemplate>)xml";
    for (bool binary : {false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        ui_fleck_diagnostic diagnostic{};
        ui_fleck_resource_entry entry{"frame.fleck",face.data(),face.size()};
        REQUIRE(ui_app_register_fleck_resources(app.nativeHandle(),&entry,1,&diagnostic)==UI_OK);
        const std::string markup=R"xml(<Window xmlns="urn:sunfleck:v1" xmlns:f="urn:face">
          <Button Id="host" Template="f:Frame" Padding="6" CornerRadius="9" ClipToBounds="true"
                  IsHitTestVisible="false" FontSize="17" Foreground="#185792" Opacity="0.75"/>
        </Window>)xml";
        if (binary) {
            fleck::Page page;
            REQUIRE(fleck::parse(markup,page,diagnostic));
            const auto resource=fleck::compile_resource(page);
            REQUIRE(ui_app_load_fleck_resource(app.nativeHandle(),resource.data(),resource.size(),&diagnostic)==UI_OK);
        } else app.loadFleck(markup);
        app.openWindow();
        app.poll(0);
        auto host=app.findFleckNode("host"), frame=host.child(UI_VISUAL_TREE,0);
        REQUIRE(frame.nativeHandle()->opacity==0.75 && frame.nativeHandle()->padding==6);
        REQUIRE(frame.nativeHandle()->border.radius[0]==9 && !frame.nativeHandle()->hit_test_visible);
        auto text=frame.child(UI_VISUAL_TREE,0);
        for (auto target : {UI_PROPERTY_FONT_SIZE,UI_PROPERTY_FOREGROUND,UI_PROPERTY_CLIP_TO_BOUNDS,UI_PROPERTY_VISIBILITY}) {
            auto child=(target==UI_PROPERTY_FONT_SIZE || target==UI_PROPERTY_FOREGROUND) ? text : frame;
            REQUIRE(property_values::equal(child.propertyValue(target),host.propertyValue(target)));
        }
        ui_binding_value value{};
        value.kind=UI_VALUE_DOUBLE;
        value.number=0.25;
        frame.setPropertyValue(UI_PROPERTY_OPACITY,value);
        value.number=0.5;
        host.setPropertyValue(UI_PROPERTY_OPACITY,value);
        app.poll(0);
        REQUIRE(frame.nativeHandle()->opacity==0.25);
        frame.clearProperty(UI_PROPERTY_OPACITY);
        app.poll(0);
        REQUIRE(frame.nativeHandle()->opacity==0.5);
    }
}

static void checked_binding()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel model(app);
    bool flag = true;
    model.property("Flag",[&]{return flag;},[&](bool value){flag=value;});
    int state = 2;
    model.property("State",[&]{return state;},[&](int value){state=value;});
    const std::string xml=R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <CheckBox Id="box" IsChecked="{Binding Flag}" IsThreeState="true" Height="72" Text="Save"/>
        <ToggleButton Id="peer" Value="{Binding Flag}"/>
        <CheckBox Id="mixed" Value="{Binding State}" IsThreeState="true"/>
    </StackPanel></Window>)";
    ui_fleck_diagnostic diagnostic{};
    REQUIRE(ui_app_load_fleck_with_model(app.nativeHandle(),xml.data(),xml.size(),model.nativeHandle(),nullptr,&diagnostic)==UI_OK);
    app.openWindow();
    app.poll(0);
    auto box=app.findFleckNode("box"), peer=app.findFleckNode("peer");
    REQUIRE(box.value()==1 && peer.value()==1);
    auto bounds=box.nativeHandle()->visible;
    const int x=bounds.left+20, y=(bounds.top+bounds.bottom)/2;
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,x,y)==UI_OK);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,x,y)==UI_OK);
    app.poll(0);
    REQUIRE(!flag && !box.value() && !peer.value());
    flag=true;
    model.notify("Flag");
    app.poll(0);
    REQUIRE(box.value()==1 && peer.value()==1);
    auto mixed=app.findFleckNode("mixed");
    REQUIRE(mixed.value()==2);
    bounds=mixed.nativeHandle()->visible;
    const int cy=(bounds.top+bounds.bottom)/2;
    for (int expected : {0,1,2,0}) {
        REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,bounds.left+20,cy)==UI_OK);
        REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,bounds.left+20,cy)==UI_OK);
        app.poll(0);
        REQUIRE(state==expected && mixed.value()==unsigned(expected));
    }
}

static void radio_group_binding()
{
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::PropertyModel model(app);
    bool first = true, second = false, one_way = false;
    unsigned first_writes = 0, second_writes = 0, one_way_writes = 0;
    model.property("First", [&] { return first; }, [&](bool value) {
        ++first_writes;
        first = value;
        // A source may notify all properties while the group is changing.
        model.notify();
    });
    model.property("Second", [&] { return second; }, [&](bool value) {
        ++second_writes;
        second = value;
    });
    model.property("OneWay", [&] { return one_way; }, [&](bool value) {
        ++one_way_writes;
        one_way = value;
    });
    const std::string page = R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
        <RadioButton Id="first" Value="{Binding First, Mode=TwoWay}"/>
        <RadioButton Id="second" Value="{Binding Second}"/>
        <RadioButton Id="oneWay" Value="{Binding OneWay, Mode=OneWay}"/>
        <CheckBox Id="mirror" Value="{Binding First}"/>
        <StackPanel><RadioButton Id="other" Value="true"/></StackPanel>
    </StackPanel></Window>)";
    ui_fleck_diagnostic diagnostic{};
    REQUIRE(ui_app_load_fleck_with_model(app.nativeHandle(), page.data(), page.size(), model.nativeHandle(), nullptr, &diagnostic) == UI_OK);
    app.openWindow();
    app.poll(0);
    const auto a = app.findFleckNode("first"), b = app.findFleckNode("second");
    const auto mirror = app.findFleckNode("mirror"), other = app.findFleckNode("other");
    const auto click = [&](sunfleck::Node node) {
        const auto bounds = node.nativeHandle()->visible;
        const int x = bounds.left + 12, y = (bounds.top + bounds.bottom) / 2;
        REQUIRE(ui_host_pointer(app.nativeHandle(), UI_POINTER_DOWN, x, y) == UI_OK);
        REQUIRE(ui_host_pointer(app.nativeHandle(), UI_POINTER_UP, x, y) == UI_OK);
        app.poll(0);
    };
    REQUIRE(a.value() && !b.value() && mirror.value() && other.value());
    click(b);
    REQUIRE(!first && second && !a.value() && b.value() && !mirror.value() && other.value());
    model.notify("First");
    app.poll(0);
    REQUIRE(!a.value() && b.value());
    click(b);
    REQUIRE(first_writes == 1 && second_writes == 1);
    click(a);
    REQUIRE(first && !second && a.value() && !b.value() && mirror.value());
    REQUIRE(first_writes == 2 && second_writes == 2);

    // A programmatic change affects only the UI. It must not write back to
    // another binding while its source model is notifying.
    one_way = true;
    model.notify("OneWay");
    app.poll(0);
    REQUIRE(first && !a.value() && app.findFleckNode("oneWay").value());
    REQUIRE(first_writes == 2 && second_writes == 2);
    click(b);
    REQUIRE(!app.findFleckNode("oneWay").value() && one_way && one_way_writes == 0);
    REQUIRE(other.value());
}

static void selector_and_range_bindings()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel page(app), rows(app), a(app), b(app);
    rows.enableTextCollection();
    const char* labels[]={"first","second"};
    ui_model* models[]={a.nativeHandle(),b.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    ui_model* current = b.nativeHandle();
    int index = 1, level = 150;
    bool expanded = true, enabled = false;
    page.property("Current",[&]{return current;},[&](ui_model* v){current=v;});
    page.property("Index",[&]{return index;},[&](int v){index=v;});
    page.property("Level",[&]{return level;},[&](int v){level=v;});
    page.property("Expanded",[&]{return expanded;},[&](bool v){expanded=v;});
    page.property("On",[&]{return enabled;},[&](bool v){enabled=v;});
    const std::string xml=R"(<Window xmlns="urn:sunfleck:v1"><StackPanel>
      <ComboBox Id="combo" SelectedIndex="{Binding Index}"><ListItem Text="A"/><ListItem Text="B"/></ComboBox>
      <ListView Id="list" Height="104"/>
      <SpinBox Id="spin" Minimum="120" Maximum="160" SmallChange="7" Value="{Binding Level}"/>
      <ProgressBar Id="bar" Maximum="200" Minimum="120" Value="{Binding Level}"/>
      <Slider Id="slider" Maximum="200" Minimum="120" SmallChange="4"/>
      <Slider Id="fine" SmallChange="1"/>
      <Switch Id="switch" IsChecked="{Binding On}"/>
      <TreeView Height="100"><TreeItem Id="tree" IsExpanded="{Binding Expanded}" Text="parent"><TreeItem Text="child"/></TreeItem></TreeView>
    </StackPanel></Window>)";
    auto* host=app.nativeHandle();
    ui_fleck_diagnostic diag{};
    REQUIRE(ui_app_load_fleck_with_model(host,xml.data(),xml.size(),page.nativeHandle(),nullptr,&diag)==UI_OK);
    auto list=app.findFleckNode("list"), combo=app.findFleckNode("combo"), spin=app.findFleckNode("spin");
    list.setItemsSource(rows.nativeHandle());
    page.bind(list,UI_PROPERTY_SELECTED_ITEM,"Current",UI_BIND_TWO_WAY);
    app.openWindow();
    REQUIRE(ui_host_resize(host,480,680,96)==UI_OK);
    app.poll(0);
    REQUIRE(combo.value()==1 && list.value()==1);
    REQUIRE(list.propertyValue(UI_PROPERTY_SELECTED_ITEM).model==b.nativeHandle());
    REQUIRE(spin.value()==150 && app.findFleckNode("bar").value()==150 && app.findFleckNode("slider").value()==120);
    REQUIRE(app.findFleckNode("tree").nativeHandle()->expanded);
    REQUIRE(ui_host_focus(host,1)==UI_OK);
    app.findFleckNode("fine").focus();
    REQUIRE(ui_host_key_event(host,UI_HOST_RIGHT,0)==UI_OK);
    REQUIRE(app.findFleckNode("fine").value()==1);
    app.findFleckNode("slider").focus();
    REQUIRE(ui_host_key_event(host,UI_HOST_RIGHT,0)==UI_OK);
    REQUIRE(app.findFleckNode("slider").value()==124);
    auto click=[&](sunfleck::Node node,bool right=false) {
        auto rect=node.nativeHandle()->visible;
        int x=right ? rect.right-15 : rect.left+15, y=(rect.top+rect.bottom)/2;
        REQUIRE(ui_host_pointer(host,UI_POINTER_DOWN,x,y)==UI_OK);
        REQUIRE(ui_host_pointer(host,UI_POINTER_UP,x,y)==UI_OK);
        app.poll(0);
    };
    click(list.child(UI_VISUAL_TREE,0));
    REQUIRE(current==a.nativeHandle() && list.value()==0);
    current=b.nativeHandle();
    page.notify("Current");
    app.poll(0);
    REQUIRE(list.value()==1);
    click(spin,true);
    REQUIRE(level==157 && app.findFleckNode("bar").value()==157);
    click(spin,true);
    REQUIRE(level==160);
    click(app.findFleckNode("switch"));
    REQUIRE(enabled);
    click(app.findFleckNode("tree"));
    REQUIRE(!expanded);
    index=0;
    page.notify("Index");
    app.poll(0);
    REQUIRE(combo.value()==0);
    REQUIRE(ui_node_set_value(spin.nativeHandle(),161)==UI_ERROR_INVALID_ARGUMENT);
}

static void native_state_templates()
{
    for (const std::string kind : {"CheckBox","RadioButton","ToggleButton","Switch"}) {
        sunfleck::App app(UI_SOFTWARE,true);
        const std::string face = "<ControlTemplate xmlns='urn:sunfleck:v1' Class='Test.Face' Namespace='urn:face' TargetType='" + kind +
            "'><Grid><Border Opacity='{TemplateBinding IsChecked}'/><ContentPresenter/></Grid></ControlTemplate>";
        ui_fleck_resource_entry entry{"checked.fleck",face.data(),face.size()};
        ui_fleck_diagnostic diagnostic{};
        REQUIRE(ui_app_register_fleck_resources(app.nativeHandle(),&entry,1,&diagnostic)==UI_OK);
        const std::string page = "<Window xmlns='urn:sunfleck:v1' xmlns:f='urn:face'><StackPanel><" + kind +
            " Id='a' Template='f:Face'/><" + kind + " Id='b' Template='f:Face'/></StackPanel></Window>";
        app.loadFleck(page);
        app.openWindow();
        app.poll(0);
        auto a = app.findFleckNode("a"), b = app.findFleckNode("b");
        auto mark = [](sunfleck::Node host) { return host.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0); };
        auto first = mark(a), second = mark(b);
        REQUIRE(first.nativeHandle()->opacity==0 && second.nativeHandle()->opacity==0);
        REQUIRE(ui_node_set_value(a.nativeHandle(),1)==UI_OK);
        app.poll(0);
        REQUIRE(first.nativeHandle()->opacity==1 && second.nativeHandle()->opacity==0);
        ui_binding_value local{};
        local.kind=UI_VALUE_DOUBLE;
        local.number=0.4;
        first.setPropertyValue(UI_PROPERTY_OPACITY,local);
        REQUIRE(ui_node_set_value(a.nativeHandle(),0)==UI_OK);
        app.poll(0);
        REQUIRE(first.nativeHandle()->opacity==0.4);
        first.clearProperty(UI_PROPERTY_OPACITY);
        app.poll(0);
        REQUIRE(first.nativeHandle()->opacity==0 && mark(a).nativeHandle()==first.nativeHandle());
    }
}

static void native_content_templates()
{
    sunfleck::App app(UI_SOFTWARE,true);
    const std::string buttonFace=R"xml(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.ActionFace" Namespace="urn:face" TargetType="Button">
      <Grid>
        <Border Id="hover" Opacity="{TemplateBinding IsMouseOver}" IsHitTestVisible="false"/>
        <Border Id="press" Opacity="{TemplateBinding IsPressed}" IsHitTestVisible="false"/>
        <ContentPresenter/>
      </Grid>
    </ControlTemplate>)xml";
    const std::string panelFace=R"xml(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.PanelFace" Namespace="urn:face" TargetType="Expander">
      <Border Opacity="{TemplateBinding IsExpanded}"><ContentPresenter/></Border>
    </ControlTemplate>)xml";
    const std::string contentFace=R"xml(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.ContentFace" Namespace="urn:face" TargetType="ContentControl">
      <Border Opacity="{TemplateBinding IsEnabled}"><ContentPresenter/></Border>
    </ControlTemplate>)xml";
    ui_fleck_resource_entry entries[]={{"action.fleck",buttonFace.data(),buttonFace.size()},
        {"panel.fleck",panelFace.data(),panelFace.size()},{"content.fleck",contentFace.data(),contentFace.size()}};
    ui_fleck_diagnostic diagnostic{};
    for (const auto* face : {&buttonFace,&panelFace,&contentFace})
        REQUIRE(ui_app_validate_fleck(app.nativeHandle(),face->data(),face->size(),&diagnostic)==UI_OK);
    auto invalid=buttonFace;
    invalid.replace(invalid.find("IsPressed"),9,"IsExpanded");
    REQUIRE(ui_app_validate_fleck(app.nativeHandle(),invalid.data(),invalid.size(),&diagnostic)!=UI_OK);
    invalid=buttonFace;
    invalid.replace(invalid.find("IsPressed"),9,"IsChecked");
    REQUIRE(ui_app_validate_fleck(app.nativeHandle(),invalid.data(),invalid.size(),&diagnostic)!=UI_OK);
    REQUIRE(ui_app_register_fleck_resources(app.nativeHandle(),entries,3,&diagnostic)==UI_OK);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1" xmlns:f="urn:face"><StackPanel>
      <Button Id="action" Template="f:ActionFace" Height="55" Content="Open">
        <Button.ContentTemplateSelector><DataTemplate Key="Open"><TextBlock Text="Open item"/></DataTemplate></Button.ContentTemplateSelector>
      </Button>
      <Expander Id="panel" Template="f:PanelFace" Header="Details" IsExpanded="true">
        <Expander.ContentTemplate><DataTemplate><TextBlock Text="Details body"/></DataTemplate></Expander.ContentTemplate>
      </Expander>
      <ContentControl Id="content" Template="f:ContentFace" Content="Sample"/>
    </StackPanel></Window>)xml");
    auto action=app.findFleckNode("action"),panel=app.findFleckNode("panel"),content=app.findFleckNode("content");
    app.openWindow();
    REQUIRE(ui_host_resize(app.nativeHandle(),800,600,96)==UI_OK);
    app.poll(0);
    auto child=[](sunfleck::Node node,unsigned i=0){return node.child(UI_VISUAL_TREE,i);};
    auto frame=child(action), slot=child(frame,2), body=child(child(panel));
    REQUIRE(child(slot).text()=="Open item" && child(body).text()=="Details body");
    REQUIRE(child(panel).nativeHandle()->opacity==1 && child(content).nativeHandle()->opacity==1);
    auto bounds=action.nativeHandle()->visible;
    int x=(bounds.left+bounds.right)/2, y=(bounds.top+bounds.bottom)/2;
    REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_MOVE,x,y)==UI_OK);
    app.poll(0);
    REQUIRE(child(frame).nativeHandle()->opacity==1 && child(frame,1).nativeHandle()->opacity==0);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,x,y)==UI_OK);
    app.poll(0);
    REQUIRE(child(frame,1).nativeHandle()->opacity==1);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,x,y)==UI_OK);
    action.setText("Other");
    content.setEnabled(false);
    ui_binding_value expanded{};
    expanded.kind=UI_VALUE_BOOL;
    REQUIRE(ui_node_set_property(panel.nativeHandle(),UI_PROPERTY_IS_EXPANDED,&expanded)==UI_OK);
    app.poll(0);
    REQUIRE(child(action).nativeHandle()==frame.nativeHandle() && child(frame,1).nativeHandle()->opacity==0);
    REQUIRE(slot.childCount(UI_VISUAL_TREE)==0 && slot.text()=="Other");
    REQUIRE(child(content).nativeHandle()->opacity==0 && child(panel).nativeHandle()->opacity==0);
    expanded.integer=1;
    REQUIRE(ui_node_set_property(panel.nativeHandle(),UI_PROPERTY_IS_EXPANDED,&expanded)==UI_OK);
    app.poll(0);
    REQUIRE(child(panel).nativeHandle()->opacity==1 && child(body).text()=="Details body");
}

static void content_templates()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel page(app), first(app), second(app);
    std::string name="first", kind="Folder";
    first.setDataType("Entry");
    first.property("Name",[&]{return name;});
    first.property("Kind",[&]{return kind;});
    second.property("Name",[]{return std::string("second");});
    second.property("Kind",[]{return std::string("File");});
    ui_model* selected=first.nativeHandle();
    page.property("Selected",[&]{return selected;});
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1"><StackPanel Id="root">
      <StackPanel.Resources>
        <DataTemplate DataType="Entry"><TextBlock Text="implicit"/></DataTemplate>
      </StackPanel.Resources>
      <ContentControl Id="details" Content="{Binding Selected}">
        <ContentControl.ContentTemplateSelector Path="Kind">
          <DataTemplate Key="Folder"><TextBlock Text="folder"/></DataTemplate>
        </ContentControl.ContentTemplateSelector>
        <ContentControl.ContentTemplate>
          <DataTemplate><TextBlock Text="{Binding Name}"/></DataTemplate>
        </ContentControl.ContentTemplate>
      </ContentControl>
      <ContentPresenter Id="preview" Content="{Binding Selected}">
        <ContentPresenter.ContentTemplateSelector Path="Kind">
          <DataTemplate Key="Other"><TextBlock Text="other"/></DataTemplate>
        </ContentPresenter.ContentTemplateSelector>
      </ContentPresenter>
      <ContentControl Id="label" Content="Open">
        <ContentControl.ContentTemplateSelector>
          <DataTemplate Key="Open"><TextBlock Text="open template"/></DataTemplate>
        </ContentControl.ContentTemplateSelector>
      </ContentControl>
      <ContentControl Id="plain" Content="unchanged"/>
    </StackPanel></Window>)xml");
    auto details=app.findFleckNode("details"), preview=app.findFleckNode("preview"), label=app.findFleckNode("label");
    app.findFleckNode("root").setDataContext(page.nativeHandle());
    app.openWindow();
    app.poll(0);
    auto child=[](sunfleck::Node host){return host.child(UI_VISUAL_TREE,0);};
    REQUIRE(child(details).text()=="folder" && child(preview).text()=="implicit");
    REQUIRE(child(label).text()=="open template" && app.findFleckNode("plain").text()=="unchanged");
    label.setText("Closed");
    kind="File";
    first.notify("Kind");
    app.poll(0);
    REQUIRE(label.childCount(UI_VISUAL_TREE)==0 && label.text()=="Closed");
    REQUIRE(child(details).text()=="first");
    details.setContentTemplateSelector([](void* context,uint64_t id,const char*,const ui_model* model,const char** key){
        if (!id || context!=model) return UI_ERROR_INVALID_ARGUMENT;
        *key="Folder";
        return UI_OK;
    },first.nativeHandle());
    REQUIRE(child(details).text()=="folder");
    details.setContentTemplateSelector(nullptr);
    REQUIRE(child(details).text()=="first");
    const auto id=child(details).nativeHandle()->debug_id;
    name="updated";
    first.notify("Name");
    first.notify("Kind");
    app.poll(0);
    REQUIRE(child(details).text()=="updated" && child(details).nativeHandle()->debug_id==id);
    selected=second.nativeHandle();
    page.notify("Selected");
    app.poll(0);
    REQUIRE(child(details).text()=="second" && preview.childCount(UI_VISUAL_TREE)==0);
    selected=nullptr;
    page.notify("Selected");
    app.poll(0);
    REQUIRE(details.childCount(UI_VISUAL_TREE)==0);
}

static void container_style_triggers()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel model(app),rows(app);
    bool busy=true;
    std::string kind="File";
    model.property("Busy",[&]{return busy;});
    model.property("Kind",[&]{return kind;});
    rows.enableTextCollection();
    const char* labels[]={"row"};
    ui_model* models[]={model.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    const auto xml=R"xml(<Window xmlns="urn:sunfleck:v1"><ListView Id="list" Height="120" ItemContainerStyle="Normal">
      <ListView.Resources>
        <Resource Key="Fade" Value="0.5"/>
        <Resource Key="BusyOpacity" Value="0.25"/>
        <Style Key="Normal" TargetType="ListItem"><Setter Property="Opacity" Value="0.875"/></Style>
        <Style Key="Active" TargetType="ListItem">
          <Setter Property="Opacity" Value="{DynamicResource Fade}"/>
          <Style.Triggers>
            <DataTrigger Binding="{Binding Busy}" Value="true"><Setter Property="Opacity" Value="{DynamicResource BusyOpacity}"/></DataTrigger>
            <Trigger Property="IsEnabled" Value="false"><Setter Property="Opacity" Value="0.125"/></Trigger>
            <MultiTrigger>
              <MultiTrigger.Conditions>
                <Condition Property="IsEnabled" Value="false"/>
                <Condition Property="IsHitTestVisible" Value="false"/>
              </MultiTrigger.Conditions>
              <Setter Property="Opacity" Value="0.0625"/>
            </MultiTrigger>
          </Style.Triggers>
        </Style>
      </ListView.Resources>
      <ListView.ItemContainerStyleSelector Path="Kind">
        <StyleCase Value="File" Style="Active"/>
      </ListView.ItemContainerStyleSelector>
    </ListView></Window>)xml";
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    REQUIRE(fleck::parse(xml,page,diagnostic));
    const auto bytes=fleck::compile_resource(page);
    REQUIRE(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&diagnostic)==UI_OK);
    auto list=app.findFleckNode("list");
    list.setItemsSource(rows.nativeHandle());
    app.openWindow();
    app.poll(0);
    auto row=list.child(UI_VISUAL_TREE,0);
    REQUIRE(row.nativeHandle()->opacity==0.25);
    ui_binding_value busyOpacity{};
    busyOpacity.kind=UI_VALUE_DOUBLE;
    busyOpacity.number=0.375;
    list.setResource("BusyOpacity",busyOpacity);
    REQUIRE(row.nativeHandle()->opacity==0.375);
    busyOpacity.number=2;
    REQUIRE(ui_node_set_resource(list.nativeHandle(),"BusyOpacity",&busyOpacity)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(row.nativeHandle()->opacity==0.375);
    list.setEnabled(false);
    busyOpacity.number=0.25;
    list.setResource("BusyOpacity",busyOpacity);
    REQUIRE(row.nativeHandle()->opacity==0.125);
    ui_binding_value hit{};
    hit.kind=UI_VALUE_BOOL;
    REQUIRE(ui_node_set_property(row.nativeHandle(),UI_PROPERTY_IS_HIT_TEST_VISIBLE,&hit)==UI_OK);
    REQUIRE(row.nativeHandle()->opacity==0.0625);
    REQUIRE(ui_node_clear_property(row.nativeHandle(),UI_PROPERTY_IS_HIT_TEST_VISIBLE)==UI_OK);
    REQUIRE(row.nativeHandle()->opacity==0.125);
    list.setEnabled(true);
    REQUIRE(row.nativeHandle()->opacity==0.25);
    busy=false;
    model.notify("Busy");
    REQUIRE(row.nativeHandle()->opacity==0.5);
    ui_binding_value fade{};
    fade.kind=UI_VALUE_DOUBLE;
    fade.number=0.625;
    list.setResource("Fade",fade);
    REQUIRE(row.nativeHandle()->opacity==0.625);
    fade.number=2;
    REQUIRE(ui_node_set_resource(list.nativeHandle(),"Fade",&fade)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(row.nativeHandle()->opacity==0.625);
    busy=true;
    model.notify("Busy");
    REQUIRE(row.nativeHandle()->opacity==0.25);
    kind="Folder";
    model.notify("Kind");
    app.poll(0);
    REQUIRE(row.nativeHandle()==list.child(UI_VISUAL_TREE,0).nativeHandle());
    REQUIRE(row.nativeHandle()->opacity==0.875 && row.nativeHandle()->triggers.empty());
    fade.number=0.75;
    list.setResource("Fade",fade);
    REQUIRE(row.nativeHandle()->opacity==0.875 && row.nativeHandle()->resource_references.empty());
    kind="File";
    model.notify("Kind");
    app.poll(0);
    REQUIRE(row.nativeHandle()->opacity==0.25);
    busy=false;
    model.notify("Busy");
    REQUIRE(row.nativeHandle()->opacity==0.75);
    std::vector<const char*> others(200,"other");
    rows.spliceItems(1,0,others);
    app.poll(0);
    list.nativeHandle()->offset=list.nativeHandle()->scroll_limit;
    binding_app_dirty(app.nativeHandle());
    app.poll(0);
    REQUIRE(list.nativeHandle()->first_realized>0);
    for (auto* visible : list.nativeHandle()->children)
        REQUIRE(visible->opacity==0.875 && visible->resource_references.empty() && visible->triggers.empty());
    list.nativeHandle()->offset=0;
    binding_app_dirty(app.nativeHandle());
    app.poll(0);
    REQUIRE(list.child(UI_VISUAL_TREE,0).nativeHandle()->opacity==0.75);
}

static void container_styles()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel model(app), rows(app);
    std::string kind="File";
    model.property("Kind",[&]{return kind;});
    rows.enableTextCollection();
    const char* labels[]={"one","two"};
    ui_model* contexts[]={model.nativeHandle(),nullptr};
    rows.spliceModels(0,0,labels,contexts);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1"><StackPanel>
      <StackPanel.Resources>
        <Style Key="Normal" TargetType="ListItem"><Setter Property="Opacity" Value="0.5"/></Style>
        <Style Key="FileRow" TargetType="ListItem" BasedOn="{StaticResource Normal}">
          <Setter Property="Opacity" Value="0.75"/>
        </Style>
        <Style Key="Title" TargetType="TextBlock"><Setter Property="Opacity" Value="0.25"/></Style>
      </StackPanel.Resources>
      <ListView Id="list" Height="100" ItemContainerStyle="{StaticResource Normal}">
        <ListView.ItemContainerStyleSelector Path="Kind">
          <StyleCase Value="File" Style="{StaticResource FileRow}"/>
        </ListView.ItemContainerStyleSelector>
      </ListView>
      <ItemsControl Id="items">
        <ItemsControl.ItemContainerStyleSelector Path="Kind">
          <StyleCase Value="File" Style="Title"/>
        </ItemsControl.ItemContainerStyleSelector>
      </ItemsControl>
    </StackPanel></Window>)xml");
    auto list=app.findFleckNode("list"),items=app.findFleckNode("items");
    list.setItemsSource(rows.nativeHandle());
    items.setItemsSource(rows.nativeHandle());
    app.openWindow();
    app.poll(0);
    auto* row=list.child(UI_VISUAL_TREE,0).nativeHandle();
    auto* title=items.child(UI_VISUAL_TREE,0).nativeHandle();
    REQUIRE(row->opacity==0.75 && title->opacity==0.25);
    REQUIRE(list.child(UI_VISUAL_TREE,1).nativeHandle()->opacity==0.5);
    ui_binding_value local{};
    local.kind=UI_VALUE_DOUBLE;
    local.number=0.125;
    REQUIRE(ui_node_set_property(row,UI_PROPERTY_OPACITY,&local)==UI_OK);
    kind="Folder";
    model.notify("Kind");
    app.poll(0);
    REQUIRE(row==list.child(UI_VISUAL_TREE,0).nativeHandle() && row->opacity==0.125);
    REQUIRE(title==items.child(UI_VISUAL_TREE,0).nativeHandle() && title->opacity==1);
    REQUIRE(ui_node_clear_property(row,UI_PROPERTY_OPACITY)==UI_OK && row->opacity==0.5);
    kind="File";
    model.notify("Kind");
    app.poll(0);
    REQUIRE(row->opacity==0.75 && title->opacity==0.25);
    auto choose = [](void* context,uint64_t identity,const char* label,const ui_model* data,const char** key) -> ui_result {
        if (!identity || !label || !context) return UI_ERROR_INVALID_STATE;
        *key = data ? nullptr : static_cast<const char*>(context);
        return UI_OK;
    };
    char file[]="File";
    list.setItemContainerStyleSelector(choose,file);
    REQUIRE(row->opacity==0.5 && list.child(UI_VISUAL_TREE,1).nativeHandle()->opacity==0.75);
    REQUIRE(ui_node_set_item_container_style_selector(list.nativeHandle(),choose,nullptr)==UI_ERROR_INVALID_STATE);
    model.notify("Kind");
    app.poll(0);
    REQUIRE(row->opacity==0.5);
    list.setItemContainerStyleSelector(nullptr);
    REQUIRE(row->opacity==0.75 && list.child(UI_VISUAL_TREE,1).nativeHandle()->opacity==0.5);
    items.setItemsSource(nullptr);
    std::vector<const char*> more(200,"other");
    rows.spliceItems(2,0,more);
    app.poll(0);
    list.nativeHandle()->offset=list.nativeHandle()->scroll_limit;
    binding_app_dirty(app.nativeHandle());
    app.poll(0);
    REQUIRE(list.nativeHandle()->first_realized>0);
    for (auto* current : list.nativeHandle()->children) REQUIRE(current->opacity==0.5);
    list.nativeHandle()->offset=0;
    binding_app_dirty(app.nativeHandle());
    app.poll(0);
    REQUIRE(list.child(UI_VISUAL_TREE,0).nativeHandle()->opacity==0.75);
}

static void multiline_text_box()
{
    sunfleck::App app(UI_SOFTWARE,true);
    ui_node* retired=nullptr;
    REQUIRE(!ui_node_kind_is_valid(35) && !ui_node_kind_is_valid(36) && UI_TREE_VIEW==37);
    REQUIRE(ui_node_create(app.nativeHandle(),static_cast<ui_node_kind>(35),&retired)==UI_ERROR_INVALID_ARGUMENT);
    fleck::Page page;
    ui_fleck_diagnostic diagnostic{};
    for (const std::string element : {"<TextArea/>","<SearchBox/>","<TextBox IsClearButtonEnabled='bad'/>","<PasswordBox PlaceholderText='no'/>",
                                       "<PasswordBox AcceptsReturn='true'/>","<TextBox AcceptsReturn='bad'/>"}) {
        REQUIRE(!fleck::parse("<Window xmlns='urn:sunfleck:v1'>"+element+"</Window>",page,diagnostic));
    }
    const std::string xml=R"xml(<Window xmlns="urn:sunfleck:v1">
      <Window.Resources><Style Key="Notes" TargetType="TextBox">
        <Setter Property="AcceptsReturn" Value="true"/>
        <Setter Property="PlaceholderText" Value="Write notes"/>
        <Setter Property="IsClearButtonEnabled" Value="true"/>
      </Style></Window.Resources>
      <StackPanel>
        <TextBox Id="literal" Text="A&#10;B" AcceptsReturn="true"/>
        <TextBox Id="styled" Text="A&#10;B" Style="Notes"/>
        <TextBox Id="line" Style="Notes" AcceptsReturn="false" PlaceholderText="Find" IsClearButtonEnabled="true"/>
      </StackPanel>
    </Window>)xml";
    REQUIRE(fleck::parse(xml,page,diagnostic));
    const auto binary=fleck::compile_resource(page);
    REQUIRE(ui_app_load_fleck_resource(app.nativeHandle(),binary.data(),binary.size(),&diagnostic)==UI_OK);
    for (const char* id : {"literal","styled"}) {
        auto editor=app.findFleckNode(id);
        REQUIRE(editor.text()=="A\nB" && editor.propertyValue(UI_PROPERTY_ACCEPTS_RETURN).integer==1);
        REQUIRE(ui_node_set_accepts_return(editor.nativeHandle(),0)==UI_ERROR_INVALID_ARGUMENT);
        REQUIRE(editor.text()=="A\nB" && editor.propertyValue(UI_PROPERTY_ACCEPTS_RETURN).integer==1);
    }
    auto styled=app.findFleckNode("styled");
    REQUIRE(std::string(styled.propertyValue(UI_PROPERTY_PLACEHOLDER_TEXT).string)=="Write notes");
    REQUIRE(styled.propertyValue(UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED).integer);
    auto line=app.findFleckNode("line");
    REQUIRE(!line.propertyValue(UI_PROPERTY_ACCEPTS_RETURN).integer);
    REQUIRE(line.propertyValue(UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED).integer);
    REQUIRE(std::string(line.propertyValue(UI_PROPERTY_PLACEHOLDER_TEXT).string)=="Find" && line.text().empty());
    line.setPlaceholderText("Search");
    line.setIsClearButtonEnabled(false);
    REQUIRE(std::string(line.propertyValue(UI_PROPERTY_PLACEHOLDER_TEXT).string)=="Search");
    REQUIRE(!line.propertyValue(UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED).integer);
    REQUIRE(ui_node_set_text(line.nativeHandle(),"A\nB")==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(ui_node_set_accepts_return(line.nativeHandle(),2)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(ui_node_set_accepts_return(app.createNode(UI_PASSWORD_BOX).nativeHandle(),1)==UI_ERROR_INVALID_ARGUMENT);

    auto single=xml;
    single.replace(single.find("Text=\"A&#10;B\" AcceptsReturn=\"true\""),std::string("Text=\"A&#10;B\" AcceptsReturn=\"true\"").size(),"AcceptsReturn=\"false\"");
    REQUIRE(ui_app_refresh_fleck(app.nativeHandle(),single.data(),single.size(),nullptr,&diagnostic)==UI_ERROR_INVALID_STATE);
    REQUIRE(app.findFleckNode("literal").text()=="A\nB");

    sunfleck::App data_app(UI_SOFTWARE,true);
    sunfleck::PropertyModel model(data_app);
    model.property("Multi",[]{ return true; });
    model.property("Hint",[]{ return std::string("Search files"); });
    model.property("Draft",[]{ return std::string("A\nB"); });
    const std::string bound=R"xml(<Window xmlns="urn:sunfleck:v1"><StackPanel>
      <TextBox Id="draft" PlaceholderText="{Binding Hint}" IsClearButtonEnabled="{Binding Multi}" Text="{Binding Draft, Mode=OneWay}" AcceptsReturn="{Binding Multi}"/>
      <TextBox Id="fixed" Text="A&#10;B" AcceptsReturn="{Binding Multi}"/>
    </StackPanel></Window>)xml";
    REQUIRE(ui_app_load_fleck_with_model(data_app.nativeHandle(),bound.data(),bound.size(),model.nativeHandle(),nullptr,&diagnostic)==UI_OK);
    REQUIRE(data_app.findFleckNode("draft").text()=="A\nB");
    REQUIRE(std::string(data_app.findFleckNode("draft").propertyValue(UI_PROPERTY_PLACEHOLDER_TEXT).string)=="Search files");
    REQUIRE(data_app.findFleckNode("draft").propertyValue(UI_PROPERTY_IS_CLEAR_BUTTON_ENABLED).integer);
    REQUIRE(data_app.findFleckNode("fixed").text()=="A\nB");
}

static void standard_resources()
{
    for (bool binary : {false,true}) {
        sunfleck::App app(UI_SOFTWARE,true);
        const std::string source=binary ? "sunfleck:Standard.Dark" : "sunfleck:Standard";
        const auto xml=R"xml(<Window xmlns="urn:sunfleck:v1" xmlns:s="urn:sunfleck:standard" Height="520">
          <Window.Resources><ResourceDictionary>
            <ResourceDictionary.MergedDictionaries>
              <ResourceDictionary Source=")xml"+source+R"xml("/>
            </ResourceDictionary.MergedDictionaries>
            <Resource Key="SfAccent" Value="#8A2044"/>
            <Style Key="Large" TargetType="Button" BasedOn="{StaticResource SfAction}">
              <Setter Property="Height" Value="48"/>
            </Style>
          </ResourceDictionary></Window.Resources>
          <Border Id="card" Style="SfCard">
            <StackPanel>
              <Button Id="button" Style="Large" Content="Save" Padding="12"/>
              <Button Id="quiet" Style="Large" Template="s:QuietAction" Content="Cancel"/>
              <ToggleButton Id="toggle" Style="SfSwitch" Text="Enable workspace updates"/>
              <ContentControl Style="SfNotice"><TextBlock Id="message" Text="Message"/></ContentControl>
              <ItemsControl Id="items" Style="SfItemsFrame"><TextBlock Text="First"/></ItemsControl>
              <ListView Id="list" ItemContainerStyle="SfListRow"/>
            </StackPanel>
          </Border>
        </Window>)xml";
        if (binary) {
            fleck::Page page;
            ui_fleck_diagnostic diagnostic{};
            REQUIRE(fleck::parse(xml,page,diagnostic));
            const auto bytes=fleck::compile_resource(page);
            REQUIRE(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&diagnostic)==UI_OK);
        } else app.loadFleck(xml);
        sunfleck::PropertyModel rows(app);
        rows.enableTextCollection();
        const char* names[]={"first"};
        rows.spliceItems(0,0,names);
        auto list=app.findFleckNode("list");
        list.setItemsSource(rows.nativeHandle());
        app.openWindow();
        app.poll(0);
        REQUIRE(list.child(UI_VISUAL_TREE,0).nativeHandle()->style_key=="SfListRow");
        auto card=app.findFleckNode("card");
        REQUIRE(card.nativeHandle()->border.background==(binary ? 0xff202934u : 0xffffffffu));
        auto button=app.findFleckNode("button");
        auto face=button.child(UI_VISUAL_TREE,0);
        REQUIRE(button.nativeHandle()->height==48 && face.child(UI_VISUAL_TREE,4).nativeHandle()->padding==12);
        REQUIRE(face.child(UI_VISUAL_TREE,0).nativeHandle()->border.background==0xff8a2044u);
        REQUIRE(app.findFleckNode("quiet").child(UI_VISUAL_TREE,0).childCount(UI_VISUAL_TREE)==4);
        button.setEnabled(false);
        REQUIRE(button.nativeHandle()->opacity==0.5);
        button.setEnabled(true);
        REQUIRE(button.nativeHandle()->opacity==1);
        auto items=app.findFleckNode("items");
        REQUIRE(items.childCount(UI_LOGICAL_TREE)==1 && items.child(UI_LOGICAL_TREE,0).text()=="First");
        REQUIRE(app.findFleckNode("message").text()=="Message");
        auto toggle=app.findFleckNode("toggle");
        auto track=toggle.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0);
        REQUIRE(track.child(UI_VISUAL_TREE,2).nativeHandle()->opacity==0);
        REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
        auto bounds=toggle.nativeHandle()->visible;
        REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,bounds.left+8,bounds.top+8)==UI_OK);
        REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,bounds.left+8,bounds.top+8)==UI_OK);
        app.poll(0);
        REQUIRE(toggle.value()==1 && track.child(UI_VISUAL_TREE,2).nativeHandle()->opacity==1);
    }
    for (const std::string body : {
        "<Setter Property='Template' Value='s:Action'/><Setter Property='Template' Value='s:QuietAction'/>",
        "<Trigger Property='IsEnabled' Value='false'><Setter Property='Template' Value='s:Action'/></Trigger>",
        "<Setter Property='Template' Value='other:Action'/>"}) {
        const auto xml="<Window xmlns='urn:sunfleck:v1' xmlns:s='urn:sunfleck:standard'><Window.Resources>"
            "<Style TargetType='Button'>"+body+"</Style></Window.Resources><Button/></Window>";
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        REQUIRE(!fleck::parse(xml,page,diagnostic));
    }
}

static void navigation_templates()
{
    for (const std::string name : {"ComboBox","TabView","NavigationView","MenuBar","ToolBar"}) {
        sunfleck::App app(UI_SOFTWARE,true);
        unsigned clicks=0;
        ui_command* raw=nullptr;
        REQUIRE(ui_command_create(app.nativeHandle(),[](ui_node*,void* p){ ++*static_cast<unsigned*>(p); },&clicks,&raw)==UI_OK);
        std::unique_ptr<ui_command,decltype(&ui_command_destroy)> command(raw,ui_command_destroy);
        sunfleck::PropertyModel rows(app), first(app), second(app);
        first.command("Execute",raw);
        second.command("Execute",raw);
        std::string kind="special";
        first.property("Kind",[&]{return kind;});
        second.property("Kind",[]{return std::string("plain");});
        rows.enableTextCollection();
        const char* labels[]={"A","B"};
        ui_model* contexts[]={first.nativeHandle(),second.nativeHandle()};
        rows.spliceModels(0,0,labels,contexts);
        const bool bar = name=="ToolBar" || name=="MenuBar";
        const bool combo = name=="ComboBox";
        const std::string slot = name+(combo ? ".SelectionBoxItemTemplate" : ".ContentTemplate");
        const auto item=name+".ItemTemplate";
        std::string xml="<Window xmlns='urn:sunfleck:v1'><StackPanel><"+name+" Id='nav'><"+item+"><DataTemplate>";
        xml+=bar ? "<Button Text='{Binding Kind}' Command='{Binding Execute}'/>" : "<TextBlock Text='{Binding Kind}'/>";
        xml+="</DataTemplate></"+item+">";
        if (!bar) {
            xml+="<"+slot+"><DataTemplate><TextBlock Text='default'/></DataTemplate></"+slot+">"
                 "<"+slot+"Selector Path='Kind'><DataTemplate Key='special'>"
                 "<TextBlock Text='selected' Opacity='{TemplateBinding IsSelected}'/></DataTemplate></"+slot+"Selector>";
        }
        xml+="</"+name+"></StackPanel></Window>";
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        REQUIRE(fleck::parse(xml,page,diagnostic));
        const auto bytes=fleck::compile_resource(page);
        REQUIRE(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&diagnostic)==UI_OK);
        auto nav=app.findFleckNode("nav");
        nav.setItemsSource(rows.nativeHandle());
        app.openWindow();
        app.poll(0);
        REQUIRE(nav.childCount(UI_VISUAL_TREE)==2);
        auto a=nav.child(UI_VISUAL_TREE,0), b=nav.child(UI_VISUAL_TREE,1);
        REQUIRE(a.child(UI_VISUAL_TREE,0).text()=="special");
        REQUIRE(b.child(UI_VISUAL_TREE,0).text()=="plain");
        if (bar) {
            REQUIRE(a.nativeHandle()->kind==UI_CONTENT_PRESENTER);
            auto button=a.child(UI_VISUAL_TREE,0);
            REQUIRE(button.nativeHandle()->kind==UI_BUTTON);
            const auto bounds=button.nativeHandle()->visible;
            REQUIRE(bounds.right>bounds.left && bounds.bottom>bounds.top);
            REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
            REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,bounds.left+4,bounds.top+4)==UI_OK);
            REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,bounds.left+4,bounds.top+4)==UI_OK);
            app.poll(0);
            REQUIRE(clicks==1);
            kind="updated";
            first.notify("Kind");
            app.poll(0);
            REQUIRE(button.text()=="updated");
            nav.setItemsSource(nullptr);
            app.poll(0);
            REQUIRE(nav.childCount(UI_LOGICAL_TREE)==0);
            continue;
        }
        REQUIRE(a.nativeHandle()->kind==(combo ? UI_LIST_ITEM : UI_TAB_ITEM));
        REQUIRE(a.childCount(UI_VISUAL_TREE)==2 && b.childCount(UI_VISUAL_TREE)==1);
        auto header=a.child(UI_VISUAL_TREE,0);
        auto selected=a.child(UI_VISUAL_TREE,1);
        REQUIRE(selected.text()=="selected" && selected.nativeHandle()->opacity==1);
        REQUIRE(selected.nativeHandle()->visible.right>selected.nativeHandle()->visible.left);
        kind="plain";
        first.notify("Kind");
        app.poll(0);
        REQUIRE(a.child(UI_VISUAL_TREE,1).text()=="default");
        auto choose=[](void*,uint64_t,const char*,const ui_model*,const char** key)->ui_result {
            *key="special";
            return UI_OK;
        };
        if (combo) nav.setSelectionBoxItemTemplateSelector(choose);
        else nav.setContentTemplateSelector(choose);
        app.poll(0);
        REQUIRE(a.child(UI_VISUAL_TREE,1).text()=="selected");
        auto fail=[](void*,uint64_t,const char*,const ui_model*,const char**)->ui_result { return UI_ERROR_INVALID_STATE; };
        auto set_selector=combo ? ui_node_set_selection_box_item_template_selector : ui_node_set_content_template_selector;
        REQUIRE(set_selector(nav.nativeHandle(),fail,nullptr)==UI_ERROR_INVALID_STATE);
        REQUIRE(a.child(UI_VISUAL_TREE,1).text()=="selected");
        REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
        auto click=[&](ui_node* node){
            const auto rect=node->visible;
            REQUIRE(rect.right>rect.left && rect.bottom>rect.top);
            REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,rect.left+4,rect.top+4)==UI_OK);
            REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,rect.left+4,rect.top+4)==UI_OK);
            app.poll(0);
        };
        if (combo) {
            click(nav.nativeHandle());
            REQUIRE(nav.nativeHandle()->expanded);
            const auto preview=a.child(UI_VISUAL_TREE,1).nativeHandle()->visible;
            REQUIRE(preview.bottom>preview.top && a.child(UI_VISUAL_TREE,0).nativeHandle()->visible.top>=preview.bottom);
        }
        click(b.nativeHandle());
        REQUIRE(nav.nativeHandle()->value==1 && !nav.nativeHandle()->expanded);
        REQUIRE(a.childCount(UI_VISUAL_TREE)==1 && b.childCount(UI_VISUAL_TREE)==2);
        REQUIRE(b.child(UI_VISUAL_TREE,1).text()=="selected");
        REQUIRE(a.child(UI_VISUAL_TREE,0).nativeHandle()==header.nativeHandle() && header.text()=="plain");
        if (combo) nav.setSelectionBoxItemTemplateSelector(nullptr);
        else nav.setContentTemplateSelector(nullptr);
        REQUIRE(b.child(UI_VISUAL_TREE,1).text()=="default");
        nav.setValue(0);
        app.poll(0);
        REQUIRE(a.childCount(UI_VISUAL_TREE)==2 && b.childCount(UI_VISUAL_TREE)==1);
        rows.spliceItems(0,1,{});
        app.poll(0);
        REQUIRE(nav.childCount(UI_VISUAL_TREE)==1 && nav.child(UI_VISUAL_TREE,0).nativeHandle()==b.nativeHandle());
        REQUIRE(b.childCount(UI_VISUAL_TREE)==2);
    }
}

static void items_presenter()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel rows(app);
    rows.enableTextCollection();
    const char* labels[]={"one","two"};
    rows.spliceItems(0,0,labels);
    const std::string framed=R"xml(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.Framed" Namespace="urn:view" TargetType="ItemsControl">
      <Border Padding="4"><StackPanel><TextBlock Text="header"/><ItemsPresenter/></StackPanel></Border>
    </ControlTemplate>)xml";
    const std::string plain=R"xml(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.Plain" Namespace="urn:view" TargetType="ItemsControl">
      <ItemsPresenter/>
    </ControlTemplate>)xml";
    ui_fleck_diagnostic diagnostic{};
    for (const char* replacement : {"<Grid/>","<Grid><ItemsPresenter/><ItemsPresenter/></Grid>","<ItemsPresenter><Button/></ItemsPresenter>"}) {
        auto invalid=plain;
        invalid.replace(invalid.find("<ItemsPresenter/>"),17,replacement);
        REQUIRE(ui_app_validate_fleck(app.nativeHandle(),invalid.data(),invalid.size(),&diagnostic)!=UI_OK);
    }
    ui_fleck_resource_entry entries[]={{"framed.fleck",framed.data(),framed.size()},{"plain.fleck",plain.data(),plain.size()}};
    REQUIRE(ui_app_register_fleck_resources(app.nativeHandle(),entries,2,&diagnostic)==UI_OK);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1" xmlns:v="urn:view"><StackPanel>
      <ItemsControl Id="items" Template="v:Framed" Spacing="5">
        <ItemsControl.ItemsPanel><StackPanel Orientation="Horizontal"/></ItemsControl.ItemsPanel>
        <ItemsControl.ItemTemplate><DataTemplate><Border Width="35" Height="22"/></DataTemplate></ItemsControl.ItemTemplate>
      </ItemsControl>
      <ItemsControl Id="fixed" Template="v:Plain"><TextBlock Text="first"/><TextBlock Text="second"/></ItemsControl>
    </StackPanel></Window>)xml");
    auto host=app.findFleckNode("items"), fixed=app.findFleckNode("fixed");
    host.setItemsSource(rows.nativeHandle());
    app.openWindow();
    app.poll(0);
    REQUIRE(fixed.childCount(UI_LOGICAL_TREE)==2 && fixed.child(UI_LOGICAL_TREE,1).text()=="second");
    REQUIRE(ui_node_set_items_source(fixed.nativeHandle(),rows.nativeHandle())==UI_ERROR_INVALID_STATE);
    auto fixedFirst=fixed.child(UI_LOGICAL_TREE,0);
    auto extra=app.createNode(UI_TEXT_BLOCK);
    REQUIRE(ui_node_append(fixed.nativeHandle(),extra.nativeHandle())==UI_OK);
    ui_component* fixedOwner=nullptr;
    REQUIRE(ui_node_get_component(fixed.nativeHandle(),&fixedOwner)==UI_OK);
    for (auto frame : {"Framed","Plain"}) {
        REQUIRE(ui_component_apply_template(fixedOwner,"urn:view",frame,&diagnostic)==UI_OK);
        app.poll(0);
        REQUIRE(fixed.childCount(UI_LOGICAL_TREE)==3);
        REQUIRE(fixed.child(UI_LOGICAL_TREE,0).nativeHandle()==fixedFirst.nativeHandle());
        REQUIRE(fixed.child(UI_LOGICAL_TREE,2).nativeHandle()==extra.nativeHandle());
        REQUIRE(fixed.child(UI_LOGICAL_TREE,1).text()=="second");
    }
    REQUIRE(host.childCount(UI_LOGICAL_TREE)==2 && host.childCount(UI_VISUAL_TREE)==1);
    auto first=host.child(UI_LOGICAL_TREE,0), second=host.child(UI_LOGICAL_TREE,1);
    auto panel=host.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,1);
    REQUIRE(panel.childCount(UI_VISUAL_TREE)==2 && panel.childCount(UI_LOGICAL_TREE)==0);
    REQUIRE(panel.child(UI_VISUAL_TREE,0).nativeHandle()==first.nativeHandle());
    REQUIRE(first.nativeHandle()->bounds.top==second.nativeHandle()->bounds.top);
    REQUIRE(second.nativeHandle()->bounds.left-first.nativeHandle()->bounds.right==5);
    ui_component* owner=nullptr;
    REQUIRE(ui_node_get_component(host.nativeHandle(),&owner)==UI_OK);
    REQUIRE(ui_component_apply_template(owner,"urn:view","Plain",&diagnostic)==UI_OK);
    app.poll(0);
    REQUIRE(host.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0).nativeHandle()==first.nativeHandle());
    REQUIRE(ui_component_apply_template(owner,"urn:view","Missing",&diagnostic)!=UI_OK);
    rows.spliceItems(0,1,{});
    app.poll(0);
    REQUIRE(host.childCount(UI_LOGICAL_TREE)==1 && host.child(UI_LOGICAL_TREE,0).nativeHandle()==second.nativeHandle());
    host.setItemsSource(nullptr);
    app.poll(0);
    REQUIRE(host.childCount(UI_LOGICAL_TREE)==0 && host.childCount(UI_VISUAL_TREE)==1);
    REQUIRE(ui_node_set_items(host.nativeHandle(),labels,2)==UI_OK);
    REQUIRE(host.child(UI_LOGICAL_TREE,1).text()=="two");
    auto manual=app.createNode(UI_TEXT_BLOCK);
    REQUIRE(ui_node_append(host.nativeHandle(),manual.nativeHandle())==UI_OK);
    REQUIRE(host.childCount(UI_LOGICAL_TREE)==3);
    ui_node* parent=nullptr;
    REQUIRE(ui_node_get_parent(manual.nativeHandle(),UI_LOGICAL_TREE,&parent)==UI_OK && parent==host.nativeHandle());
    REQUIRE(ui_node_get_parent(manual.nativeHandle(),UI_VISUAL_TREE,&parent)==UI_OK &&
            parent==host.child(UI_VISUAL_TREE,0).nativeHandle());
}

static void compiled_items_presenter()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel rows(app), item(app);
    std::string kind="File";
    item.property("Kind",[&]{return kind;});
    rows.enableTextCollection();
    const char* labels[]={"same"};
    ui_model* models[]={item.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    fleck::Page page,face;
    ui_fleck_diagnostic d{};
    REQUIRE(fleck::parse(R"xml(<ControlTemplate xmlns="urn:sunfleck:v1" Class="Test.Face" Namespace="urn:items" TargetType="ItemsControl">
      <Border><ItemsPresenter/></Border>
    </ControlTemplate>)xml",face,d));
    REQUIRE(fleck::parse(R"xml(<Window xmlns="urn:sunfleck:v1" xmlns:v="urn:items">
      <ItemsControl Id="items" Template="v:Face">
        <ItemsControl.ItemTemplateSelector Path="Kind">
          <DataTemplate Key="File"><TextBlock Text="file"/></DataTemplate>
          <DataTemplate Key="Folder"><TextBlock Text="folder"/></DataTemplate>
        </ItemsControl.ItemTemplateSelector>
      </ItemsControl>
    </Window>)xml",page,d));
    page.resources.push_back(std::move(face));
    const auto bytes=fleck::compile_resource(page);
    REQUIRE(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&d)==UI_OK);
    auto host=app.findFleckNode("items");
    host.setItemsSource(rows.nativeHandle());
    app.openWindow();
    app.poll(0);
    auto container=host.child(UI_LOGICAL_TREE,0);
    REQUIRE(container.child(UI_VISUAL_TREE,0).text()=="file");
    kind="Folder";
    item.notify("Kind");
    app.poll(0);
    REQUIRE(host.child(UI_LOGICAL_TREE,0).nativeHandle()==container.nativeHandle());
    REQUIRE(container.child(UI_VISUAL_TREE,0).text()=="folder");
}

static void item_panel_layout()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel rows(app), labels(app);
    rows.enableTextCollection();
    labels.enableTextCollection();
    std::vector<const char*> many(100000,"row");
    rows.spliceItems(0,0,many);
    const char* names[]={"one","two","three"};
    labels.spliceItems(0,0,names);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1"><StackPanel>
      <ListView Id="staticList" Height="50">
        <ListView.ItemsPanel><UniformGrid Columns="2"/></ListView.ItemsPanel>
        <ListItem Text="first"/><ListItem Text="second"/>
      </ListView>
      <ItemsControl Id="stack" Height="50" Spacing="5">
        <ItemsControl.ItemsPanel><StackPanel Orientation="Horizontal"/></ItemsControl.ItemsPanel>
      </ItemsControl>
      <ItemsControl Id="wrap" Width="115" Height="100" Spacing="4">
        <ItemsControl.ItemsPanel><WrapPanel/></ItemsControl.ItemsPanel>
        <ItemsControl.ItemTemplate><DataTemplate><Border Width="48" Height="22"/></DataTemplate></ItemsControl.ItemTemplate>
      </ItemsControl>
      <ListView Id="list" Height="160" Spacing="4">
        <ListView.ItemsPanel><UniformGrid Columns="3"/></ListView.ItemsPanel>
      </ListView>
    </StackPanel></Window>)xml");
    auto stack=app.findFleckNode("stack"), wrap=app.findFleckNode("wrap"), list=app.findFleckNode("list");
    stack.setItemsSource(labels.nativeHandle());
    wrap.setItemsSource(labels.nativeHandle());
    list.setItemsSource(rows.nativeHandle());
    app.openWindow();
    REQUIRE(ui_host_resize(app.nativeHandle(),800,600,96)==UI_OK);
    app.poll(0);
    auto box=[](sunfleck::Node host, unsigned index){return host.child(UI_VISUAL_TREE,index).nativeHandle()->visible;};
    auto fixed=app.findFleckNode("staticList");
    REQUIRE(box(fixed,1).left>box(fixed,0).left && box(fixed,1).top==box(fixed,0).top);
    REQUIRE(box(stack,1).left>box(stack,0).left && box(stack,1).top==box(stack,0).top);
    REQUIRE(box(wrap,1).left>box(wrap,0).left && box(wrap,2).top>box(wrap,0).top);
    REQUIRE(box(list,2).left>box(list,1).left && box(list,2).top==box(list,0).top);
    REQUIRE(box(list,3).top>box(list,0).top && box(list,3).left==box(list,0).left);
    list.setValue(99999);
    list.nativeHandle()->offset=list.nativeHandle()->scroll_limit;
    binding_app_dirty(app.nativeHandle());
    app.poll(0);
    const auto count=list.childCount(UI_VISUAL_TREE);
    REQUIRE(count>0 && count<64 && list.nativeHandle()->first_realized%3==0);
    auto last=list.child(UI_VISUAL_TREE,count-1);
    REQUIRE(last.itemIdentity()==rows.item(99999).first && last.nativeHandle()->is_selected_item());
    REQUIRE(box(list,count-1).left==box(list,count-4).left);
    REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
    std::vector<unsigned> notifications;
    REQUIRE(ui_node_set_action(list.nativeHandle(),[](ui_node* node,void* ctx) {
        static_cast<std::vector<unsigned>*>(ctx)->push_back(node->value);
    }, &notifications)==UI_OK);
    last.focus();
    for (unsigned i=1; i<=10; ++i) {
        REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_UP,0)==UI_OK);
        app.poll(0);
        const auto index=99999-3*i;
        REQUIRE(list.value()==index && list.childCount(UI_VISUAL_TREE)<64);
        REQUIRE(notifications.size()==i && notifications.back()==index);
        auto* row=list.child(UI_VISUAL_TREE,index-list.nativeHandle()->first_realized).nativeHandle();
        REQUIRE(row->is_selected_item() && row->collection_item_id==rows.item(index).first);
        REQUIRE(row->visible.bottom>row->visible.top && row->visible.top==row->bounds.top);
    }
    REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_RIGHT,0)==UI_OK && list.value()==99970);
    REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_DOWN,0)==UI_OK && list.value()==99973);
    REQUIRE(ui_node_set_action(list.nativeHandle(),nullptr,nullptr)==UI_OK);
}

static void virtual_grid_keyboard_selection()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel page(app), rows(app);
    rows.enableTextCollection();
    std::vector<std::unique_ptr<sunfleck::PropertyModel>> models;
    std::vector<ui_model*> contexts;
    for (int i=0;i<80;++i) {
        auto item=std::make_unique<sunfleck::PropertyModel>(app);
        item->property("Name",[i]{return std::to_string(100+i);});
        contexts.push_back(item->nativeHandle());
        models.push_back(std::move(item));
    }
    std::vector<const char*> labels(contexts.size(),"row");
    rows.spliceModels(0,0,labels,contexts);
    ui_model* selected=nullptr;
    unsigned writes=0, changes=0;
    page.property("Current",[&]{return selected;},[&](ui_model* value){selected=value; ++writes;});
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid" Height="160">
      <DataGrid.Columns><DataGridTextColumn Binding="{Binding Name}"/></DataGrid.Columns>
    </DataGrid></Window>)xml");
    auto grid=app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    page.bind(grid,UI_PROPERTY_SELECTED_ITEM,"Current",UI_BIND_TWO_WAY);
    app.openWindow();
    app.poll(0);
    grid.sortColumn(0,true);
    auto* host=grid.nativeHandle();
    host->offset=host->scroll_limit;
    app.poll(0);
    REQUIRE(host->first_realized>0 && grid.selectedItems().empty());
    REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
    grid.child(UI_VISUAL_TREE,79-host->first_realized).focus();
    grid.onGridChanged([](void* ctx,ui_node*,ui_grid_change event,uint32_t,double,uint32_t) {
        if (event==UI_GRID_SELECTION_CHANGED) ++*static_cast<unsigned*>(ctx);
    },&changes);
    for (unsigned i=1;i<=10;++i) {
        REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_UP,0)==UI_OK);
        app.poll(0);
        REQUIRE(writes==i && changes==i && selected==contexts[i]);
        REQUIRE(grid.selectedItems()==std::vector<uint64_t>{rows.item(i).first});
        REQUIRE(host->value==79-i && grid.childCount(UI_VISUAL_TREE)<16);
        auto* row=grid.child(UI_VISUAL_TREE,host->value-host->first_realized).nativeHandle();
        REQUIRE(row->is_selected_item() && row->visible.bottom>row->visible.top && row->visible.top==row->bounds.top);
    }
    grid.sortColumn(0,false);
    app.poll(0);
    REQUIRE(host->value==10 && selected==contexts[10] && writes==10 && changes==10);
    grid.onGridChanged(nullptr);
}

static void virtual_grid_auto_columns()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel short_row(app), wide_row(app), rows(app);
    short_row.property("Name",[]{return std::string("Short");});
    std::string caption(24,'W');
    wide_row.property("Name",[&]{return caption;});
    rows.enableTextCollection();
    std::vector<const char*> labels(10000,"row");
    std::vector<ui_model*> models(labels.size(),short_row.nativeHandle());
    // Outside the initial 12 rows, inside the first rendered viewport.
    models[12]=wide_row.nativeHandle();
    rows.spliceModels(0,0,labels,models);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1" Width="1000" Height="900">
        <DataGrid Id="grid">
          <DataGrid.RowTemplate><Grid><Border Width="3"/><DataGridCellsPresenter/></Grid></DataGrid.RowTemplate>
          <DataGrid.Columns>
            <DataGridTextColumn Header="Name" Binding="{Binding Name}" Width="Auto"/>
            <DataGridTextColumn Header="Star" Binding="{Binding Name}" Width="*"/>
          </DataGrid.Columns>
        </DataGrid></Window>)xml");
    auto grid=app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    unsigned changes[2]{};
    grid.onGridChanged([](void* context,ui_node*,ui_grid_change event,uint32_t column,double,uint32_t){
        if (event==UI_GRID_COLUMN_WIDTH_CHANGED && column<2) ++static_cast<unsigned*>(context)[column];
    },changes);
    app.openWindow();
    REQUIRE(ui_host_resize(app.nativeHandle(),1000,900,96)==UI_OK);
    app.poll(0);
    auto& host=*grid.nativeHandle();
    auto cells=[&](size_t index){return host.children.at(index)->children.at(0)->children.at(1);};
    REQUIRE(host.children.size()>12 && host.children.size()<64);
    const auto wide=grid.columnWidth(0), star=grid.columnWidth(1);
    REQUIRE(wide>160 && cells(12)->grid.columns.at(0).value==wide);
    REQUIRE(changes[0]==1 && changes[1]==1);
    const auto cell=cells(12)->children.at(0);
    grid.setColumnHeader(1,"Redraw");
    app.poll(0);
    REQUIRE(grid.columnWidth(0)==wide && changes[0]==1 && changes[1]==1);
    caption.resize(18);
    wide_row.notify("Name");
    app.poll(0);
    REQUIRE(grid.columnWidth(0)<wide && grid.columnWidth(1)>star && cells(12)->children.at(0)==cell);
    REQUIRE(changes[0]==2 && changes[1]==2);
    REQUIRE(ui_host_scroll(app.nativeHandle(),100,100,1600)==UI_OK);
    app.poll(0);
    REQUIRE(host.first_realized>12 && grid.columnWidth(0)<120 && host.children.size()<64);
    REQUIRE(changes[0]==3 && changes[1]==3 && cells(0)->grid.columns.at(0).value==grid.columnWidth(0));
    REQUIRE(ui_host_scroll(app.nativeHandle(),100,100,-1600)==UI_OK);
    app.poll(0);
    REQUIRE(host.first_realized==0 && grid.columnWidth(0)>120);
    grid.setColumnSize(0,"0");
    app.poll(0);
    REQUIRE(grid.columnWidth(0)==0);
    grid.setColumnSize(0,"Auto");
    app.poll(0);
    REQUIRE(grid.columnWidth(0)>120 && cells(12)->children.at(0)->visibility==UI_VISIBLE);
    grid.onGridChanged(nullptr);
}

static void bound_grid_columns(bool compiled)
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel page(app), first(app), second(app), third(app), rows(app), selected(app);
    sunfleck::PropertyModel captions(app);
    std::string title = "Name";
    double width = 120;
    first.property("Name",[]{return std::string("Parent");});
    second.property("Name",[]{return std::string("Child");});
    third.property("Name",[]{return std::string("Another");});
    first.property("Level",[]{return 0;});
    second.property("Level",[]{return 1;});
    int third_level=0;
    third.property("Level",[&]{return third_level;});
    rows.enableTextCollection();
    selected.enableTextCollection();
    const char* labels[] = {"parent","child","another"};
    ui_model* models[] = {first.nativeHandle(),second.nativeHandle(),third.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    captions.property("Title",[&]{return title;});
    page.property("View",[&]{return captions.nativeHandle();});
    page.property("Size",[&]{return width;},[&](double value){width=value;});
    page.property("Rows",[&]{return rows.nativeHandle();});
    page.property("Chosen",[&]{return selected.nativeHandle();});
    const std::string markup=R"xml(<Window xmlns="urn:sunfleck:v1">
      <DataGrid Id="grid" ItemsSource="{Binding Rows}" SelectionMode="Multiple"
                SelectedItems="{Binding Chosen, Mode=TwoWay}" RowDepthPath="Level">
        <DataGrid.Columns>
          <DataGridTemplateColumn Header="{Binding View.Title}" Width="{Binding Size, Mode=TwoWay}" Binding="{Binding Name}">
            <DataGridTemplateColumn.CellTemplate><DataTemplate><TextBlock Text="{Binding Name}"/></DataTemplate></DataGridTemplateColumn.CellTemplate>
          </DataGridTemplateColumn>
          <DataGridTextColumn Binding="{Binding Name}" Width="Auto"/>
          <DataGridTextColumn Binding="{Binding Name}" Width="*"/>
          <DataGridTextColumn Binding="{Binding Name}" Width="2*"/>
        </DataGrid.Columns>
      </DataGrid></Window>)xml";
    ui_fleck_diagnostic diag{};
    if (compiled) {
        fleck::Page document;
        REQUIRE(fleck::parse(markup,document,diag));
        const auto bytes=fleck::compile_resource(document);
        REQUIRE(ui_app_load_fleck_resource_with_model(app.nativeHandle(),bytes.data(),bytes.size(),page.nativeHandle(),nullptr,&diag)==UI_OK);
    } else {
        REQUIRE(ui_app_load_fleck_with_model(app.nativeHandle(),markup.data(),markup.size(),page.nativeHandle(),nullptr,&diag)==UI_OK);
    }
    auto grid = app.findFleckNode("grid");
    grid.setDataContext(page.nativeHandle());
    app.openWindow();
    app.poll(0);
    auto& table = *grid.nativeHandle()->table;
    auto cell = [&]{return grid.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0);};
    REQUIRE(cell().text()=="Parent");
    const auto original = cell().nativeHandle();
    title="Updated";
    captions.notify("Title");
    app.poll(0);
    REQUIRE(table.columns[0].header==L"Updated" && cell().nativeHandle()==original);
    grid.setColumnHeader(0,"Runtime");
    REQUIRE(table.columns[0].header==L"Runtime" && table.columns[0].cell_template);
    REQUIRE(grid.columnWidth(1)>=16 && grid.columnWidth(1)<120);
    REQUIRE(grid.columnWidth(2)>16 && std::abs(grid.columnWidth(3)-2*grid.columnWidth(2))<1);
    REQUIRE(table.hierarchy_levels==2);
    const auto left=table.header.left;
    third_level=2;
    third.notify("Level");
    app.poll(0);
    REQUIRE(table.hierarchy_levels==3 && table.header.left>left);
    third_level=0;
    third.notify("Level");
    app.poll(0);
    REQUIRE(table.hierarchy_levels==2 && table.header.left==left);
    unsigned changes[3]{};
    grid.onGridChanged([](void* context,ui_node*,ui_grid_change event,uint32_t,double,uint32_t){
        ++static_cast<unsigned*>(context)[event];
    },changes);
    width=160;
    page.notify("Size");
    REQUIRE(grid.columnWidth(0)==160);
    grid.setColumnWidth(0,135);
    REQUIRE(width==135 && changes[UI_GRID_COLUMN_WIDTH_CHANGED]==2);
    REQUIRE(ui_data_grid_set_column_size(grid.nativeHandle(),0,"0*")==UI_ERROR_INVALID_ARGUMENT);
    grid.setColumnSize(1,"98");
    app.poll(0);
    REQUIRE(grid.columnWidth(1)==98 && cell().text()=="Parent");
    const auto parent = rows.item(0).first, child = rows.item(1).first;
    grid.setSelectedItems({child});
    ui_model* chosen = nullptr;
    REQUIRE(ui_collection_item_model(selected.nativeHandle(),0,&chosen)==UI_OK && chosen==second.nativeHandle());
    grid.sortColumn(0);
    app.poll(0);
    REQUIRE(changes[UI_GRID_SORT_CHANGED]==1 && cell().text()=="Another");
    REQUIRE(grid.child(UI_VISUAL_TREE,2).itemIdentity()==child);
    grid.setRowExpanded(parent,false);
    app.poll(0);
    REQUIRE(grid.childCount(UI_VISUAL_TREE)==2 && grid.selectedItems()==std::vector<uint64_t>{child});
    REQUIRE(table.hierarchy_levels==2 && table.header.left==left);
    grid.setRowExpanded(parent,true);
    selected.spliceModels(0,1,labels,models);
    app.poll(0);
    REQUIRE(grid.childCount(UI_VISUAL_TREE)==3 && grid.selectedItems().size()==3);
    REQUIRE(changes[UI_GRID_SELECTION_CHANGED]>=2 && !table.expanders.empty());
    const auto arrow = table.expanders.front().first;
    const auto x = (arrow.left+arrow.right)/2, y = (arrow.top+arrow.bottom)/2;
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,x,y)==UI_OK);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,x,y)==UI_OK);
    app.poll(0);
    REQUIRE(grid.childCount(UI_VISUAL_TREE)==2);
    grid.setRowExpanded(parent,true);
    app.poll(0);
    REQUIRE(ui_collection_splice_models(rows.nativeHandle(),1,1,nullptr,nullptr,0)==UI_OK);
    app.poll(0);
    uint32_t count = 0;
    REQUIRE(grid.selectedItems().size()==2 && ui_collection_size(selected.nativeHandle(),&count)==UI_OK && count==2);
    REQUIRE(table.hierarchy_levels==1 && table.header.left<left);
    grid.onGridChanged(nullptr);
}

static void multiple_grid_selection()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel first(app),second(app),rows(app),replacement(app);
    first.property("Name",[]{return std::string("A");});
    second.property("Name",[]{return std::string("B");});
    rows.enableTextCollection();
    replacement.enableTextCollection();
    const char* labels[] = {"A","B"};
    ui_model* models[] = {first.nativeHandle(),second.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    replacement.spliceModels(0,0,labels,models);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid" SelectionMode="Multiple">
      <DataGrid.RowTemplate><Grid>
        <Border Width="4" CornerRadius="2" Background="#247BC4" Visibility="{TemplateBinding IsSelected}" IsHitTestVisible="false"/>
        <DataGridCellsPresenter/>
      </Grid></DataGrid.RowTemplate>
      <DataGrid.Columns>
        <DataGridTextColumn Header="Name" Binding="{Binding Name}" Width="120"/>
        <DataGridTextColumn Header="Hidden" Binding="{Binding Name}" Width="0"/>
        <DataGridTextColumn Header="Status" Binding="{Binding Name}" Width="80"/>
      </DataGrid.Columns>
    </DataGrid></Window>)xml");
    auto grid = app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    app.openWindow();
    app.poll(0);
    REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
    auto row = [&](unsigned i){return grid.child(UI_VISUAL_TREE,i);};
    auto stripe = [&](unsigned i){
        return row(i).child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0).nativeHandle()->visibility==UI_VISIBLE;
    };
    auto click = [&](unsigned i){
        const auto rect = row(i).nativeHandle()->visible;
        REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,rect.left+8,rect.top+8)==UI_OK);
        REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,rect.left+8,rect.top+8)==UI_OK);
        app.poll(0);
    };
    const auto a=row(0).itemIdentity(), b=row(1).itemIdentity();
    REQUIRE(!stripe(0) && !stripe(1));
    click(0);
    click(1);
    REQUIRE(stripe(0) && stripe(1) && grid.isRowSelected(a) && grid.isRowSelected(b));
    REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_UP,0)==UI_OK);
    app.poll(0);
    REQUIRE(stripe(0) && stripe(1) && grid.nativeHandle()->value==0);
    REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_ACTIVATE,0)==UI_OK);
    app.poll(0);
    REQUIRE(!stripe(0) && stripe(1));
    REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_ACTIVATE,0)==UI_OK);
    app.poll(0);
    REQUIRE(stripe(0) && stripe(1));
    auto cell = [&](unsigned col) {
        return row(0).child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,1).child(UI_VISUAL_TREE,col).nativeHandle();
    };
    REQUIRE(cell(1)->visibility==UI_COLLAPSED);
    REQUIRE(cell(2)->bounds.left == cell(0)->bounds.right);
    for (bool dark : {true,false}) {
        app.setTheme(UI_BUILTIN_FLUENT_2,dark);
        grid.setColumnWidth(0,dark ? 160 : 120);
        grid.setColumnWidth(1,dark ? 60 : 0);
        app.poll(0);
        REQUIRE(stripe(0) && stripe(1));
        REQUIRE(cell(0)->bounds.right-cell(0)->bounds.left==(dark ? 160 : 120));
        REQUIRE(cell(2)->bounds.left-cell(0)->bounds.right==(dark ? 60 : 0));
    }
    click(0);
    grid.sortColumn(0,true);
    app.poll(0);
    REQUIRE(row(0).itemIdentity()==b && stripe(0) && !stripe(1));
    REQUIRE(ui_collection_splice(rows.nativeHandle(),1,1,nullptr,0)==UI_OK);
    app.poll(0);
    REQUIRE(!grid.isRowSelected(b) && !stripe(0));
    click(0);
    REQUIRE(grid.isRowSelected(a));
    grid.setItemsSource(replacement.nativeHandle());
    app.poll(0);
    REQUIRE(!grid.isRowSelected(a) && !stripe(0));
}

static void row_template_states()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel first(app),second(app),rows(app);
    std::string a="A", b="B";
    first.property("Name",[&]{return a;},[&](std::string value){a=value;});
    second.property("Name",[&]{return b;},[&](std::string value){b=value;});
    rows.enableTextCollection();
    const char* labels[] = {"A","B"};
    ui_model* models[] = {first.nativeHandle(),second.nativeHandle()};
    rows.spliceModels(0,0,labels,models);
    ui_node* standalone=nullptr;
    REQUIRE(ui_node_create(app.nativeHandle(),UI_DATA_GRID_ROW,&standalone)==UI_ERROR_INVALID_ARGUMENT);
    ui_fleck_diagnostic diagnostic{};
    const std::string invalid=R"xml(<Window xmlns="urn:sunfleck:v1"><DataGridRow/></Window>)xml";
    REQUIRE(ui_app_validate_fleck(app.nativeHandle(),invalid.data(),invalid.size(),&diagnostic)!=UI_OK);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1"><StackPanel>
      <StackPanel.Resources>
        <Style Key="GridRow" TargetType="DataGridRow"><Setter Property="Opacity" Value="0.875"/></Style>
      </StackPanel.Resources>
      <DataGrid Id="grid" ItemContainerStyle="{StaticResource GridRow}">
      <DataGrid.RowTemplate><Grid>
        <Border Width="3" Background="#1682A7" Visibility="{TemplateBinding IsSelected}"/>
        <Border Opacity="{TemplateBinding IsMouseOver}"/>
        <Border Visibility="{TemplateBinding IsEditing}"/>
        <Border Opacity="{TemplateBinding IsKeyboardFocusWithin}" IsHitTestVisible="false"/>
        <Border Opacity="{TemplateBinding IsEnabled}" IsHitTestVisible="false"/>
        <DataGridCellsPresenter/>
      </Grid></DataGrid.RowTemplate>
      <DataGrid.Columns><DataGridTemplateColumn Header="Name" Binding="{Binding Name}">
        <DataGridTemplateColumn.CellTemplate>
          <DataTemplate><TextBlock Text="{Binding Name}"/></DataTemplate>
        </DataGridTemplateColumn.CellTemplate>
        <DataGridTemplateColumn.CellEditingTemplate>
          <DataTemplate><TextBox Text="{Binding Name, Mode=TwoWay}"/></DataTemplate>
        </DataGridTemplateColumn.CellEditingTemplate>
      </DataGridTemplateColumn></DataGrid.Columns>
    </DataGrid></StackPanel></Window>)xml");
    auto grid = app.findFleckNode("grid");
    grid.setItemsSource(rows.nativeHandle());
    app.openWindow();
    app.poll(0);
    REQUIRE(grid.child(UI_VISUAL_TREE,0).nativeHandle()->kind==UI_DATA_GRID_ROW);
    REQUIRE(grid.child(UI_VISUAL_TREE,0).nativeHandle()->opacity==0.875);
    auto part = [&](unsigned index,unsigned layer) {
        return grid.child(UI_VISUAL_TREE,index).child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,layer).nativeHandle();
    };
    REQUIRE(part(0,0)->visibility==UI_VISIBLE && part(1,0)->visibility==UI_HIDDEN);
    REQUIRE(part(1,1)->opacity==0 && part(1,2)->visibility==UI_HIDDEN);
    auto row = grid.child(UI_VISUAL_TREE,1);
    const auto bounds = row.nativeHandle()->visible;
    const int x=bounds.left+8, y=bounds.top+8;
    REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_MOVE,x,y)==UI_OK);
    app.poll(0);
    REQUIRE(part(1,1)->opacity==1 && part(0,1)->opacity==0);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,x,y)==UI_OK);
    REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,x,y)==UI_OK);
    app.poll(0);
    REQUIRE(part(1,0)->visibility==UI_VISIBLE && part(0,0)->visibility==UI_HIDDEN);
    REQUIRE(part(1,2)->visibility==UI_VISIBLE);
    REQUIRE(part(1,3)->opacity==1 && part(0,3)->opacity==0);
    REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_ESCAPE,0)==UI_OK);
    app.poll(0);
    REQUIRE(part(1,2)->visibility==UI_HIDDEN);
    // CellEditingTemplate replaces the visual subtree. Attach to the current
    // display template and verify that changes of selection and order reuse it.
    grid.setSelectedItems({grid.child(UI_VISUAL_TREE,0).itemIdentity()});
    app.poll(0);
    auto indicator = row.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0);
    auto selected = indicator.setBinding(UI_PROPERTY_OPACITY,
        sunfleck::Binding("IsSelected").relativeSource(sunfleck::RelativeSource::TemplatedParent));
    REQUIRE(selected.isAttached() && indicator.nativeHandle()->opacity == 0);
    grid.setSelectedItems({row.itemIdentity()});
    app.poll(0);
    REQUIRE(part(1,0) == indicator.nativeHandle() && selected.isAttached());
    REQUIRE(part(1,0)->opacity == 1 && part(1,0)->visibility == UI_VISIBLE);
    grid.sortColumn(0,true);
    app.poll(0);
    REQUIRE(grid.child(UI_VISUAL_TREE,0).itemIdentity()==row.itemIdentity());
    REQUIRE(part(0,0) == indicator.nativeHandle() && selected.isAttached());
    selected.updateTarget();
    REQUIRE(part(0,0)->opacity == 1);
    selected.clear();
    REQUIRE(!selected.isAttached());
    REQUIRE(part(0,4)->opacity==1);
    grid.setEnabled(false);
    app.poll(0);
    REQUIRE(part(0,4)->opacity==0 && part(1,4)->opacity==0);
    REQUIRE(part(0,0)->visibility==UI_VISIBLE && part(1,0)->visibility==UI_HIDDEN);
}

static void fractional_slider()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel model(app);
    double amount = -1.125;
    model.property("Amount",[&]{ return amount; },[&](double value){ amount = value; });
    const std::string page = R"(<Window xmlns="urn:sunfleck:v1" Width="400" Height="100">
      <Slider Id="slider" Height="40" Minimum="-1.25" Maximum="1.75" SmallChange="0.125" Value="{Binding Amount}"/>
    </Window>)";
    ui_fleck_diagnostic diagnostic{};
    auto* host = app.nativeHandle();
    REQUIRE(ui_app_load_fleck_with_model(host,page.data(),page.size(),model.nativeHandle(),nullptr,&diagnostic)==UI_OK);
    app.openWindow();
    REQUIRE(ui_host_resize(host,400,100,96)==UI_OK && ui_host_focus(host,1)==UI_OK);
    app.poll(0);
    auto slider = app.findFleckNode("slider");
    REQUIRE(slider.propertyValue(UI_PROPERTY_VALUE).number == -1.125);
    const auto rect = slider.nativeHandle()->visible;
    const auto x = (rect.left+rect.right)/2, y = (rect.top+rect.bottom)/2;
    REQUIRE(ui_host_pointer(host,UI_POINTER_DOWN,x,y)==UI_OK);
    REQUIRE(ui_host_pointer(host,UI_POINTER_UP,x,y)==UI_OK);
    REQUIRE(amount == .25 && slider.propertyValue(UI_PROPERTY_VALUE).number == amount);
    slider.focus();
    REQUIRE(ui_host_key_event(host,UI_HOST_LEFT,0)==UI_OK);
    REQUIRE(amount == .125 && slider.propertyValue(UI_PROPERTY_VALUE).number == amount);
}

static void template_value_editing()
{
    for (const std::string control : {"CheckBox","ToggleButton","SpinBox","Slider"}) {
        sunfleck::App app(UI_SOFTWARE,true);
        sunfleck::PropertyModel item(app), items(app);
        const bool boolean = control=="CheckBox" || control=="ToggleButton";
        bool flag=false;
        int number=0;
        if (boolean) {
            item.property("Field",[&]{return flag;},[&](bool value){flag=value;});
        } else {
            item.property("Field",[&]{return number;},[&](int value){number=value;});
        }
        items.enableTextCollection();
        const char* labels[]={"row"};
        ui_model* models[]={item.nativeHandle()};
        items.spliceModels(0,0,labels,models);
        const std::string xml=R"xml(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="grid">
          <DataGrid.Columns><DataGridTemplateColumn Header="Field" Binding="{Binding Field}">
            <DataGridTemplateColumn.CellTemplate>
              <DataTemplate><TextBlock Text="{Binding Field}"/></DataTemplate>
            </DataGridTemplateColumn.CellTemplate>
            <DataGridTemplateColumn.CellEditingTemplate>
              <DataTemplate><Border><)xml"+control+R"xml( Value="{Binding Field, Mode=TwoWay}"/></Border></DataTemplate>
            </DataGridTemplateColumn.CellEditingTemplate>
          </DataGridTemplateColumn></DataGrid.Columns>
        </DataGrid></Window>)xml";
        app.loadFleck(xml);
        auto grid=app.findFleckNode("grid");
        grid.setItemsSource(items.nativeHandle());
        app.openWindow();
        app.poll(0);
        REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
        auto row=grid.child(UI_VISUAL_TREE,0);
        const int step=control=="Slider" ? 5 : 1;
        for (auto action : {UI_HOST_ESCAPE,UI_HOST_ACTIVATE,UI_HOST_TAB}) {
            const bool commit=action!=UI_HOST_ESCAPE;
            const bool lostFocus=action==UI_HOST_TAB;
            auto editor=row.beginCellEdit(0);
            app.poll(0);
            REQUIRE(editor.nativeHandle()->grid_cell_editor);
            if (boolean) {
                const auto bounds=editor.nativeHandle()->visible;
                REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,bounds.left+4,bounds.top+4)==UI_OK);
                REQUIRE(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,bounds.left+4,bounds.top+4)==UI_OK);
                REQUIRE(editor.nativeHandle()->value==unsigned(!lostFocus));
            } else {
                REQUIRE(ui_host_key_event(app.nativeHandle(),UI_HOST_RIGHT,0)==UI_OK);
                REQUIRE(editor.nativeHandle()->range_value()==number+step);
            }
            REQUIRE(flag==(lostFocus && boolean) && number==(lostFocus && !boolean ? step : 0));
            if (lostFocus) row.focus();
            else REQUIRE(ui_host_key_event(app.nativeHandle(),action,0)==UI_OK);
            app.poll(0);
            REQUIRE(!row.nativeHandle()->cell_edit);
            REQUIRE(flag==(commit && boolean && !lostFocus));
            REQUIRE(number==(commit && !boolean ? (lostFocus ? 2 : 1)*step : 0));
        }
    }
}

static void template_column_editing()
{
    sunfleck::App app(UI_SOFTWARE,true);
    sunfleck::PropertyModel item(app), items(app);
    int count = 4;
    std::string kind = "normal";
    item.property("Count",[&]{return count;},[&](int value){count=value;});
    item.property("Kind",[&]{return kind;});
    items.enableTextCollection();
    const char* labels[] = {"first"};
    ui_model* models[] = {item.nativeHandle()};
    items.spliceModels(0,0,labels,models);
    app.loadFleck(R"xml(<Window xmlns="urn:sunfleck:v1"><DataGrid Id="table">
      <DataGrid.Columns><DataGridTemplateColumn Header="Count" Binding="{Binding Count}">
        <DataGridTemplateColumn.CellTemplate>
          <DataTemplate><TextBlock Text="{Binding Count}"/></DataTemplate>
        </DataGridTemplateColumn.CellTemplate>
        <DataGridTemplateColumn.CellEditingTemplate>
          <DataTemplate><TextBox Text="{Binding Count, Mode=TwoWay}"/></DataTemplate>
        </DataGridTemplateColumn.CellEditingTemplate>
        <DataGridTemplateColumn.CellEditingTemplateSelector Path="Kind">
          <DataTemplate Key="special"><Border><TextBox Text="{Binding Count, Mode=TwoWay}"/></Border></DataTemplate>
        </DataGridTemplateColumn.CellEditingTemplateSelector>
      </DataGridTemplateColumn></DataGrid.Columns>
    </DataGrid></Window>)xml");
    auto grid = app.findFleckNode("table");
    grid.setItemsSource(items.nativeHandle());
    app.openWindow();
    app.poll(0);
    auto row = grid.child(UI_VISUAL_TREE,0);
    auto cell = [&] {return row.child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0);};
    REQUIRE(cell().text()=="4");
    auto editor = row.beginCellEdit(0);
    REQUIRE(editor.nativeHandle()==cell().nativeHandle() && editor.text()=="4");
    auto type = [&](const wchar_t* draft) {
        editor.nativeHandle()->text = draft;
        binding_user_changed(*editor.nativeHandle(),UI_PROPERTY_TEXT);
    };
    type(L"12");
    REQUIRE(count==4);
    editor.finishCellEdit(false);
    app.poll(0);
    REQUIRE(cell().text()=="4" && count==4);
    kind = "special";
    editor = row.beginCellEdit(0);
    REQUIRE(cell().child(UI_VISUAL_TREE,0).nativeHandle()==editor.nativeHandle());
    type(L"invalid");
    REQUIRE(ui_data_grid_finish_edit(editor.nativeHandle(),1)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(count==4 && row.nativeHandle()->cell_edit);
    type(L"13");
    editor.finishCellEdit(true);
    app.poll(0);
    REQUIRE(cell().text()=="13" && count==13 && !row.nativeHandle()->cell_edit);
    REQUIRE(ui_host_focus(app.nativeHandle(),1)==UI_OK);
    const auto rect = row.nativeHandle()->visible;
    REQUIRE(ui_host_pointer(app.nativeHandle(), UI_POINTER_DOWN,rect.left+10,rect.top+8)==UI_OK);
    REQUIRE(ui_host_pointer(app.nativeHandle(), UI_POINTER_UP,rect.left+10,rect.top+8)==UI_OK);
    app.poll(0);
    REQUIRE(row.nativeHandle()->cell_edit);
    editor = cell().child(UI_VISUAL_TREE,0);
    type(L"99");
    REQUIRE(ui_host_key_event(app.nativeHandle(), UI_HOST_ESCAPE,0)==UI_OK);
    app.poll(0);
    REQUIRE(count==13 && !row.nativeHandle()->cell_edit);
    REQUIRE(ui_host_key_event(app.nativeHandle(), UI_HOST_ACTIVATE,0)==UI_OK);
    app.poll(0);
    REQUIRE(row.nativeHandle()->cell_edit);
    editor = cell().child(UI_VISUAL_TREE,0);
    type(L"22");
    row.focus();
    app.poll(0);
    REQUIRE(count==22 && cell().text()=="22" && !row.nativeHandle()->cell_edit);
}

static void scalar_text_editing()
{
    sunfleck::App app(UI_SOFTWARE, true);
    sunfleck::PropertyModel model(app);
    int count = 10;
    double ratio = 0.000000123456789;
    bool selected = false;
    model.property("Count", [&]{ return count; }, [&](int value){ count = value; });
    model.property("Ratio", [&]{ return ratio; }, [&](double value){ ratio = value; });
    model.property("Selected", [&]{ return selected; }, [&](bool value){ selected = value; });
    auto editor = app.createNode(UI_TEXT_BOX);
    model.bind(editor, UI_PROPERTY_TEXT, "Count", UI_BIND_TWO_WAY);
    editor.nativeHandle()->text = L"32";
    editor.updateSource(UI_PROPERTY_TEXT);
    REQUIRE(count == 32);
    editor.nativeHandle()->text = L"32x";
    REQUIRE(ui_node_update_source(editor.nativeHandle(), UI_PROPERTY_TEXT) == UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(count == 32 && editor.text() == "32");
    model.bind(editor, UI_PROPERTY_TEXT, "Ratio", UI_BIND_TWO_WAY);
    editor.updateSource(UI_PROPERTY_TEXT);
    REQUIRE(ratio == 0.000000123456789);
    editor.nativeHandle()->text = L"1.25";
    editor.updateSource(UI_PROPERTY_TEXT);
    REQUIRE(ratio == 1.25);
    model.bind(editor, UI_PROPERTY_TEXT, "Selected", UI_BIND_TWO_WAY);
    editor.nativeHandle()->text = L"true";
    editor.updateSource(UI_PROPERTY_TEXT);
    REQUIRE(selected);
}

int main(int argc, char** argv)
{
    try {
        REQUIRE(argc == 3);
        scalar_text_editing();
        template_column_editing();
        template_value_editing();
        row_template_states();
        native_template_properties();
        checked_binding();
        radio_group_binding();
        selector_and_range_bindings();
        fractional_slider();
        native_state_templates();
        native_content_templates();
        content_templates();
        container_style_triggers();
        container_styles();
        multiline_text_box();
        standard_resources();
        navigation_templates();
        items_presenter();
        compiled_items_presenter();
        item_panel_layout();
        virtual_grid_keyboard_selection();
        virtual_grid_auto_columns();
        bound_grid_columns(false);
        bound_grid_columns(true);
        multiple_grid_selection();
        std::ifstream xml_file(argv[1], std::ios::binary), binary_file(argv[2], std::ios::binary);
        xml.assign(std::istreambuf_iterator<char>(xml_file), {});
        binary.assign(std::istreambuf_iterator<char>(binary_file), {});
        REQUIRE(!xml.empty() && binary.starts_with(std::string("FLECK")+char(UI_FLECK_RESOURCE_VERSION)));
        const auto generated = exercise(0);
        REQUIRE(generated == exercise(1) && generated == exercise(2) && generated == exercise(3));
        // Old payloads must be recompiled, even when their node kinds are unchanged.
        for (unsigned version : {5, 6, 7, 8, 9, 11}) {
            auto previous = binary; previous[5] = char(version);
            sunfleck::App app(UI_SOFTWARE, true);
            ui_fleck_diagnostic diagnostic{};
            REQUIRE(ui_app_load_fleck_resource(app.nativeHandle(), previous.data(), previous.size(), &diagnostic) == UI_ERROR_VERSION_MISMATCH);
            REQUIRE(std::string(diagnostic.message).find("regenerate") != std::string::npos);
        }
        {
            sunfleck::App app(UI_SOFTWARE, true);
            BindingTestModel model(app);
            auto bindings = sunfleck::generated::load_properties::bind(app, model);
            const auto metadata = bindings->properties().describe("BindingTestModel");
            REQUIRE(model.getterReads == 0 && metadata.find("Async") != std::string::npos);
            REQUIRE(metadata.find("properties.fleck") != std::string::npos);
            bindings->load(xml);
            REQUIRE(model.getterReads > 0 && app.findFleckNode("count").text() == "Count: 0");
        }
        collection_bindings();
        notifications(); errors(); shared_editors(); async_failure_and_disposal(); native_async_source_lifetime(); cancel_pending_cpp_dispatch(); native_completion_order();
        return 0;
    } catch (const std::exception& error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
}
