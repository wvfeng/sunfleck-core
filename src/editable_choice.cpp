#include "editable_choice.h"
#include "ui_tree.h"
#include "utf8_text.h"
#include <algorithm>
#include <stdexcept>

// The view is owned by the App just like the four generated nodes. It has
// its own currency and filter. Never keep a pointer to a row across a splice.
struct EditableChoiceState {
    ui_node *root{}, *editor{}, *popup{}, *list{};
    ui_choice_mode mode{};
    uint64_t view_id{}, selected{}, highlight{};
    std::string text;
    bool editing = false, invalid = false;
    std::shared_ptr<ModelObserver> changes = std::make_shared<ModelObserver>();

    ui_model* view() const
    {
        auto* model = list->items_source;
        return model && model->debug_id == view_id ? model : nullptr;
    }

    static const CollectionItem* find(ui_model* model, uint64_t identity)
    {
        if (!identity || !model) return nullptr;
        const auto& rows = model->collection->items;
        auto match = std::find_if(rows.begin(), rows.end(), [identity](const auto& row) {
            return row.identity == identity;
        });
        return match == rows.end() ? nullptr : &*match;
    }

    void clear_highlight()
    {
        highlight = 0;
        list->selection_cleared = true;
        list->selected_identity = 0;
        list->reveal_index = 0;
    }

    ui_result refresh()
    {
        auto* projection = view();
        if (!projection || !projection->collection->source) return UI_OK;
        if (selected && !find(projection->collection->source, selected)) {
            selected = 0;
            text.clear();
            // Removing a row must not replace a user's draft or IME preview.
            if (!editing && !editable_choice::composing(*editor)) return ui_node_set_text(editor, "");
        }
        if (!editing) return UI_OK;
        if (highlight && !find(projection, highlight)) clear_highlight();
        const auto size = projection->collection->items.size();
        if (auto status = ui_node_set_height(list, int32_t(std::min<size_t>(size, 5) * 36)); status != UI_OK)
            return status;
        return ui_node_set_value(popup, size != 0);
    }

    ui_result filter(const char* query)
    {
        auto* projection = view();
        auto* source = projection->collection->source;
        editing = true;
        invalid = false;
        clear_highlight();
        if (projection->collection->filter != query) {
            // A new filter replaces the view subscription. Bound the number of
            // expired weak references even if the source never changes.
            std::erase_if(source->observers, [](const auto& observer) { return observer.expired(); });
            return ui_collection_set_view(projection, source, UI_COLLECTION_SOURCE_ORDER, query);
        }
        return refresh();
    }

    ui_result navigate(bool forward)
    {
        if (!editing) {
            if (auto status = filter(""); status != UI_OK) return status;
        }
        auto* projection = view();
        const auto& rows = projection->collection->items;
        if (rows.empty()) return UI_OK;
        const auto* previous = find(projection, highlight);
        auto index = previous ? size_t(previous - rows.data()) : forward ? 0 : rows.size() - 1;
        if (previous && forward && index + 1 < rows.size()) ++index;
        if (previous && !forward && index) --index;
        if (auto status = ui_node_set_value(list, uint32_t(index)); status != UI_OK) return status;
        list->reveal_index = uint32_t(index);
        highlight = rows[index].identity;
        invalid = false;
        return ui_node_set_value(popup, 1);
    }

    ui_result apply(uint64_t identity, std::string value)
    {
        if (auto status = ui_node_set_text(editor, value.c_str()); status != UI_OK) return status;
        if (auto status = ui_node_set_value(popup, 0); status != UI_OK) return status;
        selected = identity;
        text = std::move(value);
        highlight = 0;
        editing = invalid = false;
        return UI_OK;
    }

    ui_result finish(bool commit)
    {
        if (!commit) {
            if (selected && !find(view()->collection->source, selected)) return apply(0, {});
            return apply(selected, text);
        }
        const auto draft = utf8_text::encode(editor->text);
        if (!editing && selected && draft == text && find(view()->collection->source, selected)) return UI_OK;
        const auto* match = find(view(), highlight);
        if (!highlight) {
            // Exact text can stand in for choosing a unique label. Duplicates
            // require an explicit choice, not an arbitrary first match.
            const auto& rows = view()->collection->source->collection->items;
            for (const auto& row : rows) {
                if (row.text != draft) continue;
                if (match) { match = nullptr; break; }
                match = &row;
            }
        }
        if (match) return apply(match->identity, match->text);
        if (!highlight && mode == UI_CHOICE_FREE_TEXT) return apply(0, draft);
        invalid = editing = true;
        return UI_ERROR_INVALID_ARGUMENT;
    }
};

namespace {
template<class F>
ui_result access_choice(ui_node* root, bool writing, F run)
{
    if (!root || !root->editable_choice || root->editable_choice->root != root) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(root->owner); status != UI_OK) return status;
    auto& choice = *root->editable_choice;
    if (!choice.view() || !choice.view()->collection->source) return UI_ERROR_INVALID_STATE;
    if (writing && editable_choice::composing(*choice.editor)) return UI_ERROR_INVALID_STATE;
    try { return run(choice); }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
    catch (...) { return UI_ERROR_INVALID_STATE; }
}
}

ui_result ui_editable_choice_create(ui_app* app, ui_model* source, ui_choice_mode mode, ui_node** root)
{
    if (!root) return UI_ERROR_INVALID_ARGUMENT;
    *root = nullptr;
    if (!app || !source || source->owner != app ||
        (mode != UI_CHOICE_FREE_TEXT && mode != UI_CHOICE_RESTRICTED)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(app); status != UI_OK) return status;
    if (!source->collection) return UI_ERROR_INVALID_STATE;
    try {
        auto choice = std::make_shared<EditableChoiceState>();
        choice->mode = mode;
        ui_model* projection = nullptr;
        if (auto status = ui_model_create(app, &projection); status != UI_OK) return status;
        const auto build = [&]() -> ui_result {
            if (auto status = ui_collection_set_view(projection, source, UI_COLLECTION_SOURCE_ORDER, ""); status != UI_OK) return status;
            if (auto status = ui_node_create(app, UI_STACK_PANEL, &choice->root); status != UI_OK) return status;
            if (auto status = ui_node_create(app, UI_TEXT_BOX, &choice->editor); status != UI_OK) return status;
            if (auto status = ui_node_create(app, UI_POPUP, &choice->popup); status != UI_OK) return status;
            if (auto status = ui_node_create(app, UI_LIST_VIEW, &choice->list); status != UI_OK) return status;
            if (auto status = ui_node_set_layout(choice->root, 0, 0); status != UI_OK) return status;
            if (auto status = ui_node_append(choice->root, choice->editor); status != UI_OK) return status;
            if (auto status = ui_node_append(choice->root, choice->popup); status != UI_OK) return status;
            if (auto status = ui_node_append(choice->popup, choice->list); status != UI_OK) return status;
            if (auto status = ui_node_set_anchor(choice->popup, choice->editor); status != UI_OK) return status;
            return ui_node_set_items_source(choice->list, projection);
        };
        if (auto status = build(); status != UI_OK) {
            (void)ui_model_destroy(projection);
            return status;
        }
        choice->view_id = projection->debug_id;
        choice->changes->notify = [weak = std::weak_ptr(choice)](const std::string& path, bool destroyed) {
            if (destroyed || (!path.empty() && path != "Revision")) return UI_OK;
            if (auto state = weak.lock()) return state->refresh();
            return UI_OK;
        };
        projection->observers.push_back(choice->changes);
        for (auto* node : {choice->root, choice->editor, choice->popup, choice->list}) node->editable_choice = choice;
        *root = choice->root;
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (...) { return UI_ERROR_INVALID_STATE; }
}

ui_result ui_editable_choice_get_state(ui_node* root, ui_editable_choice_state* state)
{
    if (!state) return UI_ERROR_INVALID_ARGUMENT;
    return access_choice(root, false, [&](auto& choice) {
        auto* view = choice.view();
        const auto* row = choice.find(view->collection->source, choice.selected);
        *state = {choice.editor, choice.popup, choice.list, row ? row->model : nullptr,
                  choice.selected && !row ? "" : choice.text.c_str(), row ? row->identity : 0,
                  choice.find(view, choice.highlight) ? choice.highlight : 0, uint32_t(view->collection->items.size()),
                  choice.popup->value, uint32_t(choice.invalid)};
        return UI_OK;
    });
}

ui_result ui_editable_choice_select(ui_node* root, uint64_t identity)
{
    return access_choice(root, true, [&](auto& choice) {
        auto* row = choice.find(choice.view()->collection->source, identity);
        if (identity && !row) return UI_ERROR_INVALID_ARGUMENT;
        return choice.apply(identity, row ? row->text : std::string{});
    });
}

ui_result ui_editable_choice_query(ui_node* root, const char* text)
{
    if (!text) return UI_ERROR_INVALID_ARGUMENT;
    return access_choice(root, true, [&](auto& choice) {
        if (auto status = ui_node_set_text(choice.editor, text); status != UI_OK) return status;
        return choice.filter(text);
    });
}

ui_result ui_editable_choice_finish(ui_node* root, uint32_t commit)
{
    if (commit > 1) return UI_ERROR_INVALID_ARGUMENT;
    return access_choice(root, true, [&](auto& choice) { return choice.finish(commit != 0); });
}

namespace editable_choice {
ui_result typed(ui_node& editor)
{
    // Only committed text reaches this path. During IME commit, the host
    // clears its preview flag after publishing the editor's replacement.
    return access_choice(editor.editable_choice->root, false, [&](auto& choice) {
        return choice.filter(utf8_text::encode(editor.text).c_str());
    });
}

bool key(ui_node& editor, unsigned code, bool repeat, ui_result& result, bool& confirmed)
{
    auto& choice = *editor.editable_choice;
    if (code == UI_KEY_UP || code == UI_KEY_DOWN) {
        result = access_choice(choice.root, true, [&](auto& value) { return value.navigate(code == UI_KEY_DOWN); });
    } else if (code == UI_KEY_ESCAPE && choice.editing) {
        if (!repeat) result = ui_editable_choice_finish(choice.root, 0);
    } else if (code == UI_KEY_ENTER) {
        if (!repeat) {
            result = ui_editable_choice_finish(choice.root, 1);
            confirmed = result == UI_OK;
            if (result == UI_ERROR_INVALID_ARGUMENT) result = UI_OK; // local validation
        }
    } else return false;
    return true;
}

void leaving(ui_node* previous, ui_node* next)
{
    auto* owner = previous;
    while (owner && !owner->editable_choice) owner = owner->parent;
    if (!owner || !owner->editable_choice->editing) return;
    const auto& choice = *owner->editable_choice;
    for (; next; next = next->parent) if (next == choice.root) return;
    (void)ui_editable_choice_finish(choice.root, 0);
}

ui_node* activate(ui_node& list, uint64_t identity)
{
    auto& choice = *list.editable_choice;
    if (!identity || !choice.popup->value || !choice.view() || !choice.find(choice.view(), identity)) return nullptr;
    if (ui_editable_choice_select(choice.root, identity) != UI_OK) return nullptr;
    return choice.editor;
}
}
