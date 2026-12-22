#pragma once
#include <sunfleck/ui.h>
#include <memory>
#include <string>

namespace devtools {
ui_result debug_snapshot_json(ui_app* app, std::string& output, uint64_t detail = UINT64_MAX);

// Transport advances only on the App owner thread. No worker can outlive App.
class DebugPipe {
    struct State;
    std::unique_ptr<State> state_;
public:
    explicit DebugPipe(const char* name);
    ~DebugPipe();
    DebugPipe(const DebugPipe&) = delete;
    DebugPipe& operator=(const DebugPipe&) = delete;
    const std::string& name() const;
    const std::string& session() const;
    void poll(ui_app* app);
};

#ifdef _WIN32
class DebugDiscovery {
    struct State;
    std::unique_ptr<State> state_;
public:
    DebugDiscovery();
    ~DebugDiscovery();
    void poll(ui_app* app);
};
#endif
}
