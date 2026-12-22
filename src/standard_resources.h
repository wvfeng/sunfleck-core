#pragma once
#include "fleck.h"

namespace standard_resources {
inline constexpr std::string_view uri = "urn:sunfleck:standard";
const fleck::DictionarySources& sources();
const fleck::Page* control_template(std::string_view name);
}
