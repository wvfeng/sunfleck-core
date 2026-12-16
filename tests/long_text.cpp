#include <sunfleck/ui.hpp>
#include "../src/ui_tree.h"
#include "../src/fleck.h"
#include "../src/dwrite_text.h"
#include <iostream>

static void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

static void round_trip(ui_node* node, const std::string& expected)
{
    uint32_t size = 0;
    check(ui_node_get_text(node, nullptr, &size) == UI_OK && size == expected.size() + 1, "UTF-8 byte count");
    std::string actual(size, '\0');
    check(ui_node_get_text(node, actual.data(), &size) == UI_OK && actual.c_str() == expected, "Full text round trip");
}

int main()
{
    try {
        const std::string emoji = "\xf0\x9f\x8c\x8d";
        const std::string line = std::string(1023, 'A') + emoji + std::string(32000, 'B');
        const std::string xml = "<Window xmlns='urn:sunfleck:v1' Width='320' Height='180'>"
            "<ScrollView Id='scroll' Height='150'><TextBlock Id='t' Text='" + line + "'/></ScrollView></Window>";
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        check(fleck::parse(xml, page, diagnostic), "Long literal");
        const auto bytes = fleck::compile_resource(page);
        sunfleck::App compiled(UI_SOFTWARE, true);
        check(ui_app_load_fleck_resource(compiled.nativeHandle(), bytes.data(), bytes.size(), &diagnostic) == UI_OK,
              "Compiled text");
        round_trip(compiled.findFleckNode("t").nativeHandle(), line);

        sunfleck::App app(UI_SOFTWARE, true);
        app.loadFleck(xml);
        auto* text = app.findFleckNode("t").nativeHandle();
        auto* scroll = app.findFleckNode("scroll").nativeHandle();
        round_trip(text, line);
        check(ui_host_set_text_selectable(text, 1) == UI_OK, "Selectable");
        app.openWindow();
        app.poll(0);
        const auto verify_end = [&] {
            check(ui_scroll_to(scroll, 1e8, 1e8) == UI_OK, "Scroll to end");
            app.poll(0);
            check(!text->text_stops.empty() && text->text_stops.back().index == text->display_text().size(),
                  "Visible stops use global text indices");
            check(text->text_stops.size() < 5 * TextPages::page_size, "Bounded selection geometry");
        };
        check(text->text_pages && scroll->scroll_limit > 1000, "Wrapped scroll range");
        verify_end();
        check(ui_host_resize(app.nativeHandle(), 480, 300, 144) == UI_OK, "DPI change");
        app.poll(0);
        verify_end();

        ui_binding_value wrap{};
        wrap.kind = UI_VALUE_ENUM;
        wrap.integer = UI_TEXT_NO_WRAP;
        check(ui_node_set_property(text, UI_PROPERTY_TEXT_WRAPPING, &wrap) == UI_OK, "NoWrap");
        check(ui_scroll_set_policies(scroll, UI_SCROLL_AUTO, UI_SCROLL_AUTO) == UI_OK, "Horizontal scroll");
        app.poll(0);
        check(scroll->horizontal_limit > 10000 && scroll->scroll_limit == 0, "Single long line");
        verify_end();

        std::string log;
        for (int i = 0; i < 10000; ++i) log += "log row " + std::to_string(i) + "\r\n";
        log += "last";
        check(ui_node_set_text(text, log.c_str()) == UI_OK, "Long Text property");
        round_trip(text, log);
        check(ui_node_set_text(text, "\xff") == UI_ERROR_INVALID_ARGUMENT, "Malformed UTF-8");
        round_trip(text, log);
        app.poll(0);
        check(scroll->scroll_limit > 100000, "Full multiline range");
        verify_end();
        check(text->text_stops.front().index > 100000, "Offscreen pages skipped");
        auto editor = app.createNode(UI_TEXT_BOX);
        ui_text_source* source = nullptr;
        check(ui_text_source_create(app.nativeHandle(), line.c_str(), &source) == UI_OK, "Long source");
        check(ui_node_bind_text(text, source, UI_BIND_ONE_WAY) == UI_OK, "One-way source");
        check(ui_node_bind_text(editor.nativeHandle(), source, UI_BIND_TWO_WAY) == UI_OK, "Two-way source");
        round_trip(text, line);
        round_trip(editor.nativeHandle(), line);
        ui_model* model = nullptr;
        auto bound = app.createNode(UI_TEXT_BLOCK);
        ui_binding_options binding{sizeof(binding), 1, UI_PROPERTY_TEXT, "Body", UI_BIND_ONE_WAY,
                                   UI_UPDATE_PROPERTY_CHANGED, nullptr};
        check(ui_model_create(app.nativeHandle(), &model) == UI_OK &&
              ui_model_add_text_source(model, "Body", source) == UI_OK &&
              ui_node_bind_property(bound.nativeHandle(), model, &binding) == UI_OK, "Long model string");
        round_trip(bound.nativeHandle(), line);
        check(ui_text_source_set(source, log.c_str()) == UI_ERROR_INVALID_ARGUMENT, "Single-line constraint");
        check(ui_text_source_set(source, "short") == UI_OK, "Shrink source");
        app.poll(0);
        check(!text->text_pages && scroll->scroll_limit == 0, "Release stale pages");
        round_trip(text, "short");
        round_trip(bound.nativeHandle(), "short");

        // A clipped, fixed-height label should not shape the rest of the document.
        sunfleck::App fixed(UI_SOFTWARE, true);
        fixed.loadFleck("<Window xmlns='urn:sunfleck:v1' Width='300' Height='180'>"
                        "<TextBlock Id='fixed' Height='100'><Run Id='body' Text='A'/>"
                        "<Run Text='tail' Foreground='#ff008800'/></TextBlock></Window>");
        auto* body = fixed.findFleckNode("body").nativeHandle();
        auto* block = fixed.findFleckNode("fixed").nativeHandle();
        const std::string large(1000000, 'm');
        check(ui_node_set_text(body, large.c_str()) == UI_OK, "Million-character inline");
        fixed.openWindow();
        fixed.poll(0);
        round_trip(block, large + "tail");
        check(block->text_pages && block->text_pages->current.pages.size() == 1 &&
              block->text_pages->current.next <= TextPages::page_size, "Only the first visible page measured");
        check(ui_node_set_text(body, "new ") == UI_OK, "Shorten inline");
        fixed.poll(0);
        round_trip(block, "new tail");
        check(!block->text_pages, "Inline changes invalidate page geometry");
        std::cout << "Long text, Fleck resources, viewport selection and binding passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
