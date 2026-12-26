#include "standard_resources.h"
#include <memory>
#include <mutex>
#include <stdexcept>

namespace standard_resources {
namespace {
struct Source { std::string_view key, xml; };
#include "standard_tables.inc"

struct TemplateSlot {
    std::once_flag ready;
    std::unique_ptr<fleck::Page> page;
};
}

const fleck::DictionarySources& sources()
{
    // Ordinary pages never construct the map or copy the embedded XML.
    static const auto sources = [] {
        fleck::DictionarySources result;
        for (const auto& entry : dictionaries) result.emplace(entry.key, entry.xml);
        return result;
    }();
    return sources;
}

const fleck::Page* control_template(std::string_view name)
{
    // Each declaration has its own guard. Pages are immutable once published
    // and keep their addresses while another thread loads a different key.
    for (size_t i = 0; i < std::size(templates); ++i) {
        const auto& source = templates[i];
        if (source.key != name) continue;
        static TemplateSlot cache[std::size(templates)];
        auto& slot = cache[i];
        std::call_once(slot.ready, [&] {
            auto page = std::make_unique<fleck::Page>();
            ui_fleck_diagnostic diagnostic{};
            if (!fleck::parse(source.xml,*page,diagnostic) || page->document_kind != "ControlTemplate")
                throw std::range_error("Invalid standard template " + std::string(name) + ": " + diagnostic.message);
            page->source_uri = "sunfleck:" + std::string(name);
            slot.page = std::move(page);
        });
        return slot.page.get();
    }
    return nullptr;
}
}
