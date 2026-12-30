#pragma once
#include <sunfleck/ui.h>
#include <string.h>
#include <stdio.h>

/* Exercise a real edit. Setting a local Text value would replace the binding. */
static int edit_text(ui_app* app, ui_node* editor, const char* text)
{
    const uint32_t length = (uint32_t)strlen(text);
    ui_host_text_state state = {0};
    state.struct_size = sizeof(state);
    state.version = 1;
#define CHECK_EDIT(call) do { ui_result status = (call); if (status != UI_OK) { \
    fprintf(stderr, "%s failed (%d)\n", #call, (int)status); return 0; } } while (0)
    CHECK_EDIT(ui_app_set_root(app, editor));
    CHECK_EDIT(ui_app_open_window(app));
    CHECK_EDIT(ui_host_resize(app, 480, 240, 96));
    CHECK_EDIT(ui_host_focus(app, 1));
    CHECK_EDIT(ui_app_poll(app, 0));
    CHECK_EDIT(ui_node_focus(editor));
    CHECK_EDIT(ui_app_poll(app, 0));
    CHECK_EDIT(ui_host_text_read(app, &state));
    if (!state.active) return 0;
    CHECK_EDIT(ui_host_text_update(app, state.session, state.revision, text, length, length, length, 0));
    CHECK_EDIT(ui_app_poll(app, 0));
    CHECK_EDIT(ui_node_update_source(editor, UI_PROPERTY_TEXT));
#undef CHECK_EDIT
    return 1;
}
