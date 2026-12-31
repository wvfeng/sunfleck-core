#include "adorner_layer.h"
#include "ui_tree.h"
#include <thread>

struct ui_adorner {
    std::weak_ptr<adorners::Entry> entry;
    std::thread::id thread = std::this_thread::get_id();
};

namespace adorners {
Entry::~Entry() {
    // Foreign code must not unwind through retirement or a C ABI call.
    try { if (callback.release) callback.release(callback.context); } catch (...) {}
}

Layer::~Layer() {
    for (const auto& entry : entries) entry->target = nullptr;
}

bool Hit::contains(int x, int y) const {
    ui_point point{x + .5, y + .5};
    auto inside = [&](layout::Rect r) {
        return point.x >= r.left && point.x < r.right && point.y >= r.top && point.y < r.bottom;
    };
    // Check the clips in the coordinate space where the painter applied them.
    for (auto it = transforms.rbegin(); it != transforms.rend(); ++it) {
        if (!inside(it->clip)) return false;
        point = affine::map(it->inverse, point.x, point.y);
    }
    return inside(local_clip);
}

void Pass::paint(const ui_node& node, layout::Rect clip, unsigned dpi) {
    // Pin the current callbacks, allowing a token to be disposed from its own
    // callback. An entry removed earlier in the same pass is skipped.
    const auto entries = node.adorners->entries;
    const auto box = node.layout_cache.arranged;
    for (const auto& entry : entries) {
        if (!entry->target) continue;
        const auto d = entry->outset * dpi / 96.;
        const layout::Rect bounds = layout::Box{box.left-d,box.top-d,box.right+d,box.bottom+d};
        const layout::Rect region{std::max(bounds.left,clip.left),std::max(bounds.top,clip.top),
                                  std::min(bounds.right,clip.right),std::min(bounds.bottom,clip.bottom)};
        if (region.left >= region.right || region.top >= region.bottom) continue;
        const auto first = commands.size();
        const auto status = drawing::render_node(node, entry->callback, region, dpi, commands);
        if (status != UI_OK) binding_app_error(node.owner, status);
        else if (!entry->target) commands.resize(first);
        else if (entry->pointer && hits) hits->items.push_back({entry,region,{}});
    }
}

void Pass::transform(Mark start, const ui_matrix& matrix, const ui_matrix& inverse, layout::Rect clip) {
    if (commands.size() > start.command) drawing::transform(commands, start.command, matrix, clip);
    if (hits) {
        for (auto i = start.hit; i < hits->items.size(); ++i)
            hits->items[i].transforms.push_back({inverse,clip});
    }
}

void Pass::flush(std::vector<FillRectCommand>& destination) {
    if (commands.empty()) return;
    destination.insert(destination.end(), commands.begin(), commands.end());
    commands.clear();
}
} // namespace adorners

ui_result ui_adorner_layer_add(ui_node* target, const ui_render_callback* callback, double outset,
                               ui_adorner_pointer_handler pointer, ui_adorner** out) {
    if (!out) return UI_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!callback || !(outset >= 0 && outset <= 4096)) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = drawing::check_render_callback(target, callback); status != UI_OK) return status;
    try {
        auto token = std::make_unique<ui_adorner>();
        auto entry = std::make_shared<adorners::Entry>();
        if (!target->adorners) target->adorners = std::make_shared<adorners::Layer>();
        target->adorners->entries.push_back(entry);
        // Ownership transfers only after all potentially throwing operations.
        entry->target = target;
        entry->callback = *callback;
        entry->pointer = pointer;
        entry->outset = outset;
        token->entry = entry;
        *out = token.release();
        binding_app_dirty(target->owner);
        return UI_OK;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
}

ui_result ui_adorner_is_attached(const ui_adorner* token, uint32_t* attached) {
    if (!token || !attached) return UI_ERROR_INVALID_ARGUMENT;
    *attached = 0;
    if (token->thread != std::this_thread::get_id()) return UI_ERROR_WRONG_THREAD;
    if (auto entry = token->entry.lock()) *attached = entry->target != nullptr;
    return UI_OK;
}

ui_result ui_adorner_invalidate(ui_adorner* token) {
    if (!token) return UI_ERROR_INVALID_ARGUMENT;
    if (token->thread != std::this_thread::get_id()) return UI_ERROR_WRONG_THREAD;
    const auto entry = token->entry.lock();
    if (!entry || !entry->target) return UI_ERROR_INVALID_STATE;
    return ui_node_invalidate_visual(entry->target);
}

ui_result ui_adorner_destroy(ui_adorner* token) {
    if (!token) return UI_OK;
    if (token->thread != std::this_thread::get_id() && !token->entry.expired()) return UI_ERROR_WRONG_THREAD;
    const auto entry = token->entry.lock();
    delete token;
    if (entry && entry->target) {
        auto* node = entry->target;
        entry->target = nullptr;
        if (entry->captured) adorners::release_capture(*node, *entry);
        std::erase(node->adorners->entries, entry);
        if (node->adorners->entries.empty()) node->adorners.reset();
        binding_app_dirty(node->owner);
    }
    return UI_OK;
}
