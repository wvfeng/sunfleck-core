#include <sunfleck/ui.hpp>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static constexpr auto empty_document = R"({"version":1,"blocks":[]})";

static void check_arguments()
{
    App app(UI_SOFTWARE,true);
    auto node = app.createNode(UI_DOCUMENT_VIEW);
    node.loadDocument(empty_document);
    auto settings = documentPageSettings(320,200,16,144);
    ui_document_pages* raw = nullptr;
    auto create = [&](const auto& options) { return ui_document_paginate(node.nativeHandle(),&options,&raw); };
    CHECK(ui_document_paginate(node.nativeHandle(),nullptr,&raw) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_document_paginate(node.nativeHandle(),&settings,nullptr) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_document_paginate(app.createNode(UI_BUTTON).nativeHandle(),&settings,&raw) == UI_ERROR_INVALID_ARGUMENT);
    auto invalid = settings;
    invalid.struct_size = 0;
    CHECK(create(invalid) != UI_OK);
    invalid = settings;
    ++invalid.version;
    CHECK(create(invalid) != UI_OK);
    invalid = settings;
    invalid.margin_left = settings.width - settings.margin_right;
    CHECK(create(invalid) == UI_ERROR_INVALID_ARGUMENT);
    invalid = settings;
    invalid.margin_bottom = UINT32_MAX;
    CHECK(create(invalid) == UI_ERROR_INVALID_ARGUMENT);
    invalid = settings;
    invalid.dpi = 95;
    CHECK(create(invalid) == UI_ERROR_INVALID_ARGUMENT);
    invalid.dpi = 601;
    CHECK(create(invalid) == UI_ERROR_INVALID_ARGUMENT);
    invalid = settings;
    invalid.width = UINT32_MAX;
    CHECK(create(invalid) != UI_OK);

    ui_result wrong = UI_OK;
    std::thread worker([&] { wrong = create(settings); });
    worker.join();
    CHECK(wrong == UI_ERROR_WRONG_THREAD);
    CHECK(create(settings) == UI_OK && raw);
    uint32_t count = 0, width = 0, height = 0;
    CHECK(ui_document_pages_info(raw,&count,&width,&height) == UI_OK);
    CHECK(count == 1 && width == 480 && height == 300);
    std::vector<uint8_t> buffer(size_t(width)*height*4,0x5a);
    CHECK(ui_document_pages_render(raw,0,nullptr,buffer.size()) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_document_pages_render(raw,0,buffer.data(),buffer.size()-1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(ui_document_pages_render(raw,count,buffer.data(),buffer.size()) == UI_ERROR_INVALID_ARGUMENT);
    std::thread renderer([&] { wrong = ui_document_pages_render(raw,0,buffer.data(),buffer.size()); });
    renderer.join();
    CHECK(wrong == UI_ERROR_WRONG_THREAD);
    CHECK(std::all_of(buffer.begin(),buffer.end(),[](auto value) { return value == 0x5a; }));
    CHECK(ui_document_pages_render(raw,0,buffer.data(),buffer.size()) == UI_OK);
    CHECK(std::all_of(buffer.begin(),buffer.end(),[](auto value) { return value == 255; }));
    ui_document_pages_destroy(raw);
}

static DocumentPages capture(std::vector<uint8_t>& preview)
{
    App app(UI_SOFTWARE,true);
    auto node = app.createNode(UI_DOCUMENT_VIEW);
    app.setRoot(node);
    std::string json = R"({"version":1,"blocks":[{"kind":"image","image":{"width":2,"height":2,"rows":["ff0000ff0000","ff0000ff0000"]}},)";
    json += R"({"kind":"paragraph","spans":[{"text":")";
    for (int i=0; i<60; ++i) json += R"(abc\n)";
    json += R"("}]},{"kind":"table","spans":[{"text":"A\tB\nC\tD"}]},)";
    json += R"({"kind":"image","image":{"width":2,"height":2,"rows":["00ff0000ff00","00ff0000ff00"]}}]})";
    node.loadDocument(json);
    const auto settings = documentPageSettings(320,200,16,144);
    // Pagination must work before the first viewer layout.
    auto pages = node.paginateDocument(settings);
    CHECK(pages.count() > 2 && pages.width() == 480 && pages.height() == 300);
    preview = pages.render(0);
    app.openWindow();
    CHECK(ui_host_resize(app.nativeHandle(),420,280,96) == UI_OK);
    app.poll(0);
    node.selectDocument();
    node.setDocumentScroll(90);
    app.poll(0);
    const auto selected = node.documentSelection();
    const auto scroll = node.documentScroll();
    CHECK(scroll > 0 && selected.find("A\tB\nC\tD") != std::string::npos);
    auto again = node.paginateDocument(settings);
    CHECK(again.count() == pages.count() && again.render(0) == preview);
    CHECK(node.documentScroll() == scroll && node.documentSelection() == selected);
    node.loadDocument(empty_document);
    app.poll(0);
    CHECK(pages.render(0) == preview);
    return pages;
}

static void check_breaks()
{
    App app(UI_SOFTWARE,true);
    auto node = app.createNode(UI_DOCUMENT_VIEW);
    auto settings = documentPageSettings(64,64,16);
    // Each image is exactly as tall as the page body. The inter-block gap
    // must not create a third page or consume the top of the second image.
    std::string json = R"({"version":1,"blocks":[)";
    for (int i=0; i<2; ++i) {
        if (i) json += ',';
        json += R"({"kind":"image","image":{"width":1,"height":32,"rows":[)";
        for (int y=0; y<32; ++y) {
            if (y) json += ',';
            json += i ? R"("0000ff")" : R"("ff0000")";
        }
        json += "]}}";
    }
    node.loadDocument(json + "]}");
    auto images = node.paginateDocument(settings);
    CHECK(images.count()==2);
    for (int i=0; i<2; ++i) {
        auto pixels = images.render(i);
        for (int y=0; y<64; ++y) {
            const auto* p=pixels.data()+(y*64+16)*4;
            CHECK(p[3]==255 && p[i*2]==255);
            CHECK(p[1]==(y>=16 && y<48 ? 0 : 255));
        }
    }
    // A single long paragraph must flow into successive nonempty pages.
    node.loadDocument(R"({"version":1,"blocks":[{"kind":"paragraph","spans":[{"text":"First\nSecond\nThird\nFourth\nFifth\nSixth\nSeventh\nEighth\nNinth\nTenth"}]}]})");
    auto paragraphs = node.paginateDocument(documentPageSettings(180,100,12));
    CHECK(paragraphs.count()>=2);
    for (uint32_t i=0; i<paragraphs.count(); ++i) {
        auto pixels=paragraphs.render(i);
        CHECK(std::any_of(pixels.begin(),pixels.end(),[](uint8_t value){return value<200;}));
    }
}

static void check_snapshot()
{
    std::vector<uint8_t> preview;
    auto pages = capture(preview); // Source node and app are both gone.
    const auto width = pages.width(), height = pages.height();
    bool red = false, green = false;
    for (uint32_t page=0; page<pages.count(); ++page) {
        const auto pixels = pages.render(page);
        CHECK(pixels.size() == size_t(width)*height*4);
        for (uint32_t y=0; y<height; ++y) for (uint32_t x=0; x<width; ++x) {
            const auto* p = pixels.data() + (size_t(y)*width+x)*4;
            CHECK(p[3] == 255);
            if (x<24 || x>=width-24 || y<24 || y>=height-24) CHECK(p[0]==255 && p[1]==255 && p[2]==255);
            if (p[0]==255 && p[1]==0 && p[2]==0) { CHECK(page == 0); red = true; }
            if (p[0]==0 && p[1]==255 && p[2]==0) { CHECK(page > 0); green = true; }
        }
    }
    CHECK(red && green && pages.render(0) == preview);
    try { (void)pages.render(pages.count()); CHECK(false); }
    catch (const Error& error) { CHECK(error.result() == UI_ERROR_INVALID_ARGUMENT); }
}

int main() try {
    check_arguments();
    check_breaks();
    check_snapshot();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Document pages: %s\n",error.what());
    return 1;
}
