#include <sunfleck/ui.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

constexpr char pdf[] = "Microsoft Print to PDF";
constexpr char title[] = "Sunfleck 分页输出";

static ui_result result(auto operation)
{
    try {
        operation();
        return UI_OK;
    } catch (const Error& error) {
        return error.result();
    }
}

static void validate(const DocumentPages& pages)
{
    CHECK(ui_document_pages_print(nullptr, pdf, title, nullptr, 0, 1) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.print(nullptr, title); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.print("", title); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.print(pdf, ""); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.print(pdf, title, ""); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.printRange(0, 0, pdf, title); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.printRange(pages.count(), 1, pdf, title); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.printRange(1, UINT32_MAX, pdf, title); }) == UI_ERROR_INVALID_ARGUMENT);
    ui_result other = UI_OK;
    std::thread worker([&] { other = result([&] { pages.print(pdf, title); }); });
    worker.join();
    CHECK(other == UI_ERROR_WRONG_THREAD);
#ifdef _WIN32
    CHECK(result([&] { pages.print(pdf, title); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.print(pdf, title, "relative.pdf"); }) == UI_ERROR_INVALID_ARGUMENT);
    CHECK(result([&] { pages.print(pdf, title, "\xff"); }) == UI_ERROR_INVALID_ARGUMENT);
#else
    CHECK(result([&] { pages.print(pdf, title); }) == UI_ERROR_UNSUPPORTED);
#endif
}

#ifdef _WIN32
static void print_pdf(const DocumentPages& pages, const fs::path& path)
{
    CHECK(path.is_absolute() && (path.extension() == ".pdf" || path.extension() == ".PDF"));
    CHECK(!fs::exists(path));
    const auto utf8 = path.u8string();
    const auto* name = reinterpret_cast<const char*>(utf8.c_str());
    // This is the only job submitted by this test. There is no queue-name
    // argument, default printer fallback or implicit dialog.
    pages.printRange(1, 2, pdf, title, name);
    CHECK(fs::file_size(path) > 64);
    std::ifstream stream(path, std::ios::binary);
    std::string header(5, '\0'), tail(64, '\0');
    CHECK(stream.read(header.data(), header.size()) && header == "%PDF-");
    stream.seekg(-64, std::ios::end);
    CHECK(stream.read(tail.data(), tail.size()) && tail.find("%%EOF") != tail.npos);
    std::printf("Printed pages 2 and 3 of %u to PDF (%u x %u pixel snapshots).\n",
                pages.count(), pages.width(), pages.height());
}
#endif

#if defined(_WIN32) && defined(_MSC_VER)
int wmain(int argc, wchar_t** argv) try {
#else
int main(int argc, char** argv) try {
#endif
    CHECK(argc == 1 || argc == 2);
    App app(UI_SOFTWARE, true);
    auto article = app.createNode(UI_DOCUMENT_VIEW);
    std::string json = R"({"version":1,"blocks":[{"kind":"heading","level":1,"spans":[{"text":"Document preview"}]})";
    for (int i = 1; i <= 90; ++i) {
        json += R"(,{"kind":"paragraph","spans":[{"text":"Sunfleck  段落 )" + std::to_string(i) + R"(  —  Preview and print."}]})";
    }
    article.loadDocument(json + "]}");
    auto pages = article.paginateDocument(documentPageSettings(794, 1123, 48, 96));
    CHECK(pages.count() >= 3 && pages.width() == 794 && pages.height() == 1123);
    validate(pages);
    if (argc == 2) {
#ifdef _WIN32
        print_pdf(pages, fs::path(argv[1]));
#else
        return 77;
#endif
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Document print: %s\n", error.what());
    return 1;
}
