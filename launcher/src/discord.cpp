#include "core.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <mutex>
#include <thread>

#include "json.hpp"

namespace {

std::mutex g_mu;
std::condition_variable g_cv;
std::thread g_thread;
std::atomic<bool> g_run{false};
std::atomic<bool> g_enabled{false};

std::string g_app_id;
std::string g_details = "In launcher";
std::string g_state = "CMPLX";
bool g_dirty = true;

HANDLE g_pipe = INVALID_HANDLE_VALUE;
uint64_t g_started = 0;

bool WriteAll(HANDLE h, const void* data, DWORD size) {
    const auto* p = static_cast<const char*>(data);
    while (size) {
        DWORD wrote = 0;
        if (!WriteFile(h, p, size, &wrote, nullptr) || wrote == 0) return false;
        p += wrote;
        size -= wrote;
    }
    return true;
}

bool SendFrame(HANDLE h, uint32_t opcode, const std::string& payload) {
    const uint32_t len = static_cast<uint32_t>(payload.size());
    if (!WriteAll(h, &opcode, 4)) return false;
    if (!WriteAll(h, &len, 4)) return false;
    return WriteAll(h, payload.data(), len);
}

HANDLE ConnectPipe(std::string& err) {
    for (int i = 0; i < 10; ++i) {
        const std::wstring path = L"\\\\?\\pipe\\discord-ipc-" + std::to_wstring(i);
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) return h;
    }
    err = "Discord IPC pipe not found";
    return INVALID_HANDLE_VALUE;
}

void Disconnect() {
    if (g_pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(g_pipe);
        g_pipe = INVALID_HANDLE_VALUE;
    }
}

bool ConnectAndHandshake() {
    static int failures = 0;
    std::string err;
    g_pipe = ConnectPipe(err);
    if (g_pipe == INVALID_HANDLE_VALUE) {
        ++failures;
        if (failures == 1 || failures % 20 == 0) AppendLog("discord: %s", err.c_str());
        return false;
    }
    failures = 0;
    nlohmann::json hello;
    hello["v"] = 1;
    hello["client_id"] = g_app_id;
    if (!SendFrame(g_pipe, 0, hello.dump())) {
        Disconnect();
        return false;
    }
    g_started = static_cast<uint64_t>(std::time(nullptr));
    g_dirty = true;
    AppendLog("discord: connected");
    return true;
}

void SendActivity() {
    if (g_pipe == INVALID_HANDLE_VALUE) return;
    nlohmann::json activity;
    activity["details"] = g_details;
    activity["state"] = g_state;
    activity["timestamps"]["start"] = g_started;
    activity["assets"]["large_image"] = "cmplx";
    activity["assets"]["large_text"] = "CMPLX";

    nlohmann::json payload;
    payload["cmd"] = "SET_ACTIVITY";
    payload["args"]["pid"] = static_cast<int>(GetCurrentProcessId());
    payload["args"]["activity"] = activity;
    payload["nonce"] = std::to_string(GetTickCount64());

    if (!SendFrame(g_pipe, 1, payload.dump())) {
        Disconnect();
        AppendLog("discord: send failed, will reconnect");
        return;
    }
    g_dirty = false;
}

void ThreadMain() {
    while (g_run.load()) {
        {
            std::unique_lock<std::mutex> lock(g_mu);
            g_cv.wait_for(lock, std::chrono::seconds(2), [] { return !g_run.load() || g_dirty; });
        }
        if (!g_run.load()) break;

        if (!g_enabled.load()) {
            Disconnect();
            continue;
        }
        if (g_app_id.empty()) continue;
        if (g_pipe == INVALID_HANDLE_VALUE && !ConnectAndHandshake()) {
            std::this_thread::sleep_for(std::chrono::seconds(3));
            continue;
        }
        if (g_dirty) SendActivity();
    }
    Disconnect();
}

}  // namespace

void DiscordStart(const std::string& app_id) {
    if (g_run.load()) return;
    g_app_id = app_id;
    g_run = true;
    g_thread = std::thread(ThreadMain);
}

void DiscordStop() {
    if (!g_run.exchange(false)) return;
    g_cv.notify_all();
    if (g_thread.joinable()) g_thread.join();
    Disconnect();
}

void DiscordSet(bool enabled, const std::string& details, const std::string& state) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_enabled = enabled && !g_app_id.empty();
        if (!details.empty()) g_details = details;
        if (!state.empty()) g_state = state;
        g_dirty = true;
    }
    g_cv.notify_all();
}
