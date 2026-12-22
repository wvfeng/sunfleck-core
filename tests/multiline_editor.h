#pragma once
#include <sunfleck/ui.hpp>

inline sunfleck::Node make_multiline_editor(sunfleck::App& app)
{
    auto editor = app.createNode(UI_TEXT_BOX);
    editor.setAcceptsReturn(true);
    return editor;
}
