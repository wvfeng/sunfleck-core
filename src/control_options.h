#pragma once
#include <sunfleck/ui.h>
#include "numeric_literal.h"
#include <array>
#include <optional>

namespace control_options {
inline constexpr std::array<std::string_view, 4> severities{"Information", "Success", "Warning", "Error"};
inline constexpr std::array<std::string_view, 4> coordinates{"X1", "Y1", "X2", "Y2"};

inline int coordinate(std::string_view name)
{
    for (int i = 0; i < 4; ++i) {
        if (name == coordinates[i]) return i;
    }
    return -1;
}

// Keep source validation, compiled Fleck validation and node construction in sync.
inline bool supports(ui_node_kind kind, std::string_view name)
{
    return (kind == UI_LINE && coordinate(name) >= 0) ||
        (kind == UI_INFO_BAR && name == "Severity") ||
        (kind == UI_DIALOG && name == "OverlayOpacity") ||
        (kind == UI_TEXT_BLOCK && name == "IsTextSelectionEnabled");
}

inline std::optional<double> parse(std::string_view name, std::string_view text)
{
    if (name == "Severity") {
        for (size_t i = 0; i < severities.size(); ++i) {
            if (severities[i] == text) return double(i);
        }
        return {};
    }
    if (name == "IsTextSelectionEnabled") {
        if (text == "true") return 1.;
        if (text == "false") return 0.;
        return {};
    }
    double value;
    if (!numeric_literal::real_literal(text, value)) return {};
    if (name == "OverlayOpacity" ? value < 0 || value > 1 : std::abs(value) > 1000000) return {};
    return value;
}
}
