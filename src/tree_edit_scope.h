#pragma once

struct ui_app;

// Prevent callbacks from mutating a tree while its links are being staged,
// iterated for property validation or committed. Nested scopes restore both flags.
class TreeEditScope {
    ui_app& app;
    bool dispatching, changing;
public:
    explicit TreeEditScope(ui_app& app);
    TreeEditScope(const TreeEditScope&) = delete;
    TreeEditScope& operator=(const TreeEditScope&) = delete;
    ~TreeEditScope();
};
