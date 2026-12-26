#include "debug_pipe.h"
#include "dock_json.h"
#include <atomic>
#include <algorithm>
#include <charconv>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <filesystem>
#include <fstream>
#include <future>
#endif

namespace devtools {
#ifdef _WIN32
struct DebugPipe::State {
    std::string name, session, input, output;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    OVERLAPPED operation{};
    enum Phase { connect, read, write } phase = connect;
    bool pending = false;
    DWORD transferred = 0;
    size_t written = 0;
    ULONGLONG deadline = 0;
    char buffer[4096]{};

    ~State()
    {
        cancel();
        if (pipe != INVALID_HANDLE_VALUE) { CloseHandle(pipe); }
        if (operation.hEvent) { CloseHandle(operation.hEvent); }
    }
    void cancel()
    {
        if (pending) {
            CancelIoEx(pipe, &operation);
            DWORD ignored;
            GetOverlappedResult(pipe, &operation, &ignored, TRUE);
            pending = false;
        }
    }
    void disconnect()
    {
        cancel();
        DisconnectNamedPipe(pipe);
        phase = connect;
        input.clear(); output.clear(); written = 0; deadline = 0;
    }
    std::string response(ui_app* app, const std::string& line)
    {
        using docking::json::quote;
        try {
            const auto request = docking::json::Reader(line).parse();
            const auto method = request.at("method").string();
            if (request.has("session") && request.at("session").string() != session) {
                throw std::runtime_error("The selected Sunfleck session has ended.");
            }
            if (method == "hello") {
                return "{\"protocol\":1,\"session\":" + quote(session) + ",\"methods\":[\"snapshot\",\"request\"]}";
            }
            if (method == "snapshot") {
                std::string snapshot;
                uint64_t detail = UINT64_MAX;
                if (request.has("detailObject")) {
                    const auto& text = request.at("detailObject").string();
                    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), detail);
                    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
                        throw std::runtime_error("Invalid object identity.");
                }
                if (debug_snapshot_json(app, snapshot, detail) != UI_OK) {
                    throw std::runtime_error("Debug snapshot is unavailable.");
                }
                snapshot.pop_back();
                return "{\"result\":" + snapshot + ",\"debugSession\":" + quote(session) +
                    ",\"processId\":" + std::to_string(GetCurrentProcessId()) +
                    ",\"debugProtocol\":{\"version\":1,\"methods\":[\"snapshot\",\"pick\",\"cancelPick\",\"highlight\"]}}}";
            }
            if (method == "request") {
                const auto action = request.at(request.has("request") ? "request" : "command").string();
                if (action != "pick" && action != "cancelPick" && action != "highlight") { throw std::runtime_error("Unsupported debug request."); }
                ui_result result;
                if (action == "highlight") {
                    const auto& text = request.at("object").string();
                    uint64_t id = 0;
                    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), id);
                    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) { throw std::runtime_error("Invalid highlight object identity."); }
                    result = ui_app_set_debug_highlight(app, id, 1000);
                } else { result = ui_app_set_debug_picking(app, action == "pick"); }
                return "{\"result\":{\"session\":" + quote(session) + ",\"result\":" +
                    std::to_string(result) + ",\"method\":" + quote(action) + "}}";
            }
            throw std::runtime_error("Unsupported debug method.");
        } catch (const std::exception& error) { return "{\"error\":" + quote(error.what()) + "}"; }
    }
    void poll(ui_app* app)
    {
        // A write may have completed while the UI thread was busy. Check it before timing out.
        if (phase != write && deadline && GetTickCount64() >= deadline) { disconnect(); }
        // Bound work per frame, including a client pipelining many requests.
        for (unsigned work = 0; work < 8; ++work) {
            if (!pending) {
                if (phase == read) {
                    const auto newline = input.find('\n');
                    if (newline != std::string::npos) {
                        output = response(app, input.substr(0, newline)) + '\n';
                        input.erase(0, newline + 1);
                        written = 0;
                        phase = write;
                        deadline = GetTickCount64() + 2000;
                    }
                }
                ResetEvent(operation.hEvent);
                transferred = 0;
                BOOL done = phase == connect ? ConnectNamedPipe(pipe, &operation) :
                    phase == read ? ReadFile(pipe, buffer, sizeof(buffer), &transferred, &operation) :
                    WriteFile(pipe, output.data() + written,
                        static_cast<DWORD>(std::min<size_t>(output.size() - written, 65536)), &transferred, &operation);
                if (!done) {
                    const auto error = GetLastError();
                    if (error == ERROR_IO_PENDING) { pending = true; return; }
                    if (!(phase == connect && error == ERROR_PIPE_CONNECTED)) { disconnect(); return; }
                }
            } else {
                if (!GetOverlappedResult(pipe, &operation, &transferred, FALSE)) {
                    if (GetLastError() == ERROR_IO_INCOMPLETE) {
                        if (phase == write && GetTickCount64() >= deadline) { disconnect(); }
                        return;
                    }
                    pending = false; disconnect(); return;
                }
                pending = false;
            }
            if (phase == connect) { phase = read; deadline = GetTickCount64() + 2000; }
            else if (phase == read) {
                if (!transferred) { disconnect(); return; }
                input.append(buffer, transferred);
                if (input.size() > 65536) { disconnect(); return; }
            } else {
                if (!transferred) { disconnect(); return; }
                written += transferred;
                // Bound idle time per chunk, not the duration of a multi-buffer snapshot.
                deadline = GetTickCount64() + 2000;
                if (written == output.size()) { output.clear(); phase = read; }
            }
        }
    }
};

DebugPipe::DebugPipe(const char* name) : state_(std::make_unique<State>())
{
    state_->name = name;
    // Explicit current-user ACL and remote rejection match the managed server.
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) { throw std::runtime_error("Cannot read debug Pipe owner."); }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<unsigned char> user(size);
    const bool owner = GetTokenInformation(token, TokenUser, user.data(), size, &size) != FALSE;
    CloseHandle(token);
    LPWSTR sid = nullptr;
    if (!owner || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, &sid)) {
        throw std::runtime_error("Cannot read debug Pipe owner.");
    }
    const std::wstring acl = L"D:P(A;;GA;;;" + std::wstring(sid) + L")";
    LocalFree(sid);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
        throw std::runtime_error("Cannot secure debug Pipe.");
    }
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, nullptr, 0);
    std::wstring wide(count > 0 ? count : 0, L'\0');
    if (count) { MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, wide.data(), count); wide.pop_back(); }
    const auto path = L"\\\\.\\pipe\\" + wide;
    state_->pipe = count ? CreateNamedPipeW(path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 4096, 0, &security) : INVALID_HANDLE_VALUE;
    LocalFree(descriptor);
    if (state_->pipe == INVALID_HANDLE_VALUE) { throw std::runtime_error("Cannot open debug Pipe; choose a unique local name."); }
    state_->operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!state_->operation.hEvent) { throw std::runtime_error("Cannot create debug Pipe event."); }
    static std::atomic_uint64_t sequence{0};
    state_->session = "pipe-" + std::to_string(GetCurrentProcessId()) + "-" +
        std::to_string(GetTickCount64()) + "-" + std::to_string(++sequence);
}
void DebugPipe::poll(ui_app* app) { state_->poll(app); }
const std::string& DebugPipe::name() const { return state_->name; }
const std::string& DebugPipe::session() const { return state_->session; }

namespace {
namespace fs = std::filesystem;
using docking::json::quote;

std::string process_start(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) { return {}; }
    FILETIME created{}, exited{}, kernel{}, user{};
    const bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
        GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    return alive ? std::to_string((uint64_t{created.dwHighDateTime} << 32) | created.dwLowDateTime) : std::string{};
}

std::wstring environment(const wchar_t* name)
{
    const auto count = GetEnvironmentVariableW(name, nullptr, 0);
    if (!count || count > 32768) { return {}; }
    std::wstring value(count, L'\0');
    const auto length = GetEnvironmentVariableW(name, value.data(), count);
    if (!length || length >= count) { return {}; }
    value.resize(length);
    return value;
}

bool launch_id(std::wstring_view value)
{
    return value.size() == 32 && value.find_first_not_of(L"0123456789abcdef") == std::wstring_view::npos;
}

struct Grant {
    std::string id, root, label;
};

Grant read_grant(const fs::path& path, DWORD pid, const std::string& started)
{
    try {
        std::ifstream stream(path, std::ios::binary);
        std::string data(16385, '\0');
        stream.read(data.data(), static_cast<std::streamsize>(data.size()));
        if (stream.gcount() == 0 || stream.gcount() == data.size()) { return {}; }
        data.resize(static_cast<size_t>(stream.gcount()));
        auto record = docking::json::Reader(data).parse();
        if (record.at("version").number(1, 1) != 1) { return {}; }
        const auto owner = record.at("ownerPid").number(1, INT_MAX);
        const auto owner_started = process_start(static_cast<DWORD>(owner));
        if (owner_started.empty() || owner_started != record.at("ownerStart").string()) { return {}; }
        if (record.has("pid") && (static_cast<DWORD>(record.at("pid").number(1, INT_MAX)) != pid ||
            record.at("start").string() != started)) { return {}; }
        const auto& id = record.at("launch").string();
        if (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != std::string::npos) { return {}; }
        return {id, record.at("root").string(), record.at("label").string()};
    } catch (...) { return {}; }
}

Grant find_grant(const fs::path& folder, DWORD pid, const std::string& started, const std::wstring& token)
{
    if (launch_id(token)) {
        if (auto grant = read_grant(folder / (token + L".json"), pid, started); !grant.id.empty()) { return grant; }
    }
    const auto prefix = L"pid-" + std::to_wstring(pid) + L"-";
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const auto file = it->path().filename().wstring();
        if (!file.starts_with(prefix) || !file.ends_with(L".json")) { continue; }
        if (auto grant = read_grant(it->path(), pid, started); !grant.id.empty()) { return grant; }
    }
    return {};
}
}

struct DebugDiscovery::State {
    fs::path base = fs::path(environment(L"LOCALAPPDATA")) / L"Sunfleck" / L"Inspector" / L"v1";
    const DWORD pid = GetCurrentProcessId();
    const std::string started = process_start(pid);
    const std::wstring token = environment(L"SUNFLECK_INSPECTOR_LAUNCH");
    std::future<Grant> pending;
    std::unique_ptr<DebugPipe> pipe;
    fs::path record;
    std::string launch;
    // A launch grant may already exist. An ordinary process is discovered by
    // PID on the regular cadence, without starting a worker in the opening poll.
    static constexpr ULONGLONG interval_ms = 750;
    ULONGLONG next_check = launch_id(token) ? 0 : GetTickCount64() + interval_ms;

    ~State() { clear(); }

    void clear()
    {
        pipe.reset();
        if (!record.empty()) {
            std::error_code ignored;
            fs::remove(record, ignored);
            record.clear();
        }
        launch.clear();
    }

    void publish(const Grant& grant)
    {
        GUID guid{};
        wchar_t id[39]{};
        if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, id, 39)) {
            throw std::runtime_error("Cannot allocate inspector Pipe name.");
        }
        std::string name = "sunfleck-";
        for (const wchar_t digit : std::wstring_view(id + 1, 36)) {
            name.push_back(static_cast<char>(digit));
        }
        auto listener = std::make_unique<DebugPipe>(name.c_str());
        auto directory = base / L"targets";
        fs::create_directories(directory);
        auto destination = directory / (name + ".json");
        auto temporary = directory / (name + ".tmp");
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream << "{\"version\":1,\"kind\":\"pipe\",\"id\":" << quote(listener->session())
            << ",\"pid\":" << pid << ",\"start\":" << quote(started) << ",\"launch\":" << quote(grant.id)
            << ",\"root\":" << quote(grant.root) << ",\"label\":" << quote(grant.label)
            << ",\"pipe\":" << quote(name) << "}";
        stream.close();
        std::error_code error;
        if (stream) { fs::rename(temporary, destination, error); }
        if (!stream || error) {
            fs::remove(temporary, error);
            throw std::runtime_error("Cannot publish the Sunfleck inspector target.");
        }
        record = std::move(destination);
        pipe = std::move(listener);
        launch = grant.id;
    }

    void poll(ui_app* app)
    {
        if (!base.is_absolute() || started.empty()) { return; }
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                const auto grant = pending.get();
                if (grant.id != launch) { clear(); }
                if (!grant.id.empty() && !pipe) { publish(grant); }
            } catch (const std::exception& error) {
                OutputDebugStringA(error.what());
            }
        }
        const auto now = GetTickCount64();
        if (!pending.valid() && now >= next_check) {
            next_check = now + interval_ms;
            pending = std::async(std::launch::async, find_grant, base / L"grants", pid, started, token);
        }
        if (pipe) { pipe->poll(app); }
    }
};

DebugDiscovery::DebugDiscovery() : state_(std::make_unique<State>()) {}
DebugDiscovery::~DebugDiscovery() = default;
void DebugDiscovery::poll(ui_app* app) { state_->poll(app); }
#else
struct DebugPipe::State {};
DebugPipe::DebugPipe(const char*) { throw std::runtime_error("Named Pipe requires Windows."); }
void DebugPipe::poll(ui_app*) {}
const std::string& DebugPipe::name() const { static const std::string empty; return empty; }
const std::string& DebugPipe::session() const { static const std::string empty; return empty; }
#endif
DebugPipe::~DebugPipe() = default;
}
