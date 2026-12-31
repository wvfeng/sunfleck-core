#pragma once
#include <algorithm>
#include <string>
#include <vector>

namespace text_editing {
struct Selection {
    size_t first, last;
    bool backward;
};
struct Change {
    size_t start;
    std::wstring removed, inserted;
    Selection before, after;
    size_t units() const { return removed.size() + inserted.size(); }
};

// Deltas, not snapshots. A large replacement never leaves a partial edit
// in the stack. No history is allocated for untouched or password editors.
struct History {
    static constexpr size_t max_changes = 100;
    static constexpr size_t max_units = (1024 * 1024) / sizeof(wchar_t);
    std::vector<Change> changes;
    size_t cursor = 0, units = 0;

    void push(Change change) {
        while (changes.size() > cursor) {
            units -= changes.back().units();
            changes.pop_back();
        }
        changes.push_back(std::move(change));
        units += changes.back().units();
        size_t expired = 0;
        while (units > max_units || changes.size() - expired > max_changes)
            units -= changes[expired++].units();
        if (expired) changes.erase(changes.begin(),changes.begin()+expired);
        cursor = changes.size();
    }
};
}
