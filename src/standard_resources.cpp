#include "standard_resources.h"
#include <stdexcept>

namespace standard_resources {
namespace {
#include "standard_tables.inc"
}

const fleck::DictionarySources& sources() { return dictionaries; }

const fleck::Page* control_template(std::string_view name)
{
    // Parse once, on first use. Expansion always copies the declaration into the caller's tree.
    static const auto pages = [] {
        std::map<std::string,fleck::Page,std::less<>> result;
        for (const auto& [key, xml] : templates) {
            ui_fleck_diagnostic diagnostic{};
            auto& page = result[key];
            if (!fleck::parse(xml,page,diagnostic) || page.document_kind != "ControlTemplate")
                throw std::range_error("Invalid standard template " + key + ": " + diagnostic.message);
            page.source_uri = "sunfleck:" + key;
        }
        return result;
    }();
    auto found = pages.find(name);
    return found == pages.end() ? nullptr : &found->second;
}
}
