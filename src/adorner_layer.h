#pragma once
#include "affine.h"
#include "raster.h"
#include <memory>
#include <vector>

namespace adorners {
// The node owns the registration. Tokens and input records never keep a
// detached node (or its managed callback) alive.
struct Entry {
    ui_node* target = nullptr;
    ui_render_callback callback{};
    ui_adorner_pointer_handler pointer = nullptr;
    double outset = 0;
    bool captured = false;
    ~Entry();
};

struct Layer {
    std::vector<std::shared_ptr<Entry>> entries;
    ~Layer();
};

struct Hit {
    std::weak_ptr<Entry> entry;
    layout::Rect local_clip;
    struct Transform { ui_matrix inverse; layout::Rect clip; };
    std::vector<Transform> transforms;
    bool contains(int x, int y) const;
};
struct Hits { std::vector<Hit> items; };

// The painter keeps these spans separate until all ordinary siblings have
// drawn. Each transform applies to just the portion emitted in its subtree.
struct Pass {
    std::vector<FillRectCommand> commands;
    Hits* hits = nullptr;
    struct Mark { size_t command, hit; };
    Mark mark() const { return {commands.size(), hits ? hits->items.size() : 0}; }
    void paint(const ui_node& node, layout::Rect clip, unsigned dpi);
    void transform(Mark start, const ui_matrix& matrix, const ui_matrix& inverse, layout::Rect clip);
    void flush(std::vector<FillRectCommand>& destination);
};

void release_capture(ui_node& target, Entry& entry);
} // namespace adorners
