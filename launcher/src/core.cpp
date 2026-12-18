#include "core.hpp"
#include "ui.hpp"

#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <thread>

#include "json.hpp"

extern HWND g_hwnd;

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::mutex g_log_mu;

bool RunHidden(const std::wstring& cmdline, DWORD timeout_ms, DWORD* exit_code = nullptr) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                        &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, timeout_ms);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    if (exit_code) *exit_code = code;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

std::string ReadFileTail(const std::wstring& path, size_t max_bytes) {
    std::ifstream in(fs::path(path), std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size <= 0) return {};
    const std::streamoff start = size > static_cast<std::streamoff>(max_bytes) ? size - max_bytes : 0;
    in.seekg(start, std::ios::beg);
    std::string data(static_cast<size_t>(size - start), '\0');
    in.read(data.data(), static_cast<std::streamsize>(data.size()));
    return data;
}

}  // namespace

double NowSeconds() { return static_cast<double>(GetTickCount64()) / 1000.0; }

// ---------------------------------------------------------------- strings / files

std::string Utf8(const std::wstring& s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}

bool FileExists(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool EnsureDir(const std::wstring& path) {
    std::error_code ec;
    fs::create_directories(fs::path(path), ec);
    return !ec;
}

bool ReadFileBytes(const std::wstring& path, std::string& out) {
    std::ifstream in(fs::path(path), std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool WriteFileAtomic(const std::wstring& path, const void* data, size_t size) {
    const std::wstring tmp = path + L".tmp";
    {
        std::ofstream out(fs::path(tmp), std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!out) return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool CopyFileAtomic(const std::wstring& from, const std::wstring& to) {
    const std::wstring tmp = to + L".new";
    if (!CopyFileW(from.c_str(), tmp.c_str(), FALSE)) return false;
    if (!MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

std::string Timestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[64]{};
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
             st.wMinute, st.wSecond);
    return buf;
}

// ---------------------------------------------------------------- paths

std::wstring ExeDir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring path(buf);
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path.resize(slash);
    return path;
}

static std::wstring EnvDir(const wchar_t* name) {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    return buf;
}

std::wstring UserDir() { return JoinPath(EnvDir(L"USERPROFILE"), L"cmplx"); }
std::wstring ConfigDir() { return JoinPath(UserDir(), L"configs"); }
std::wstring LogsDir() { return JoinPath(UserDir(), L"logs"); }
std::wstring VersionsDir() { return JoinPath(UserDir(), L"versions"); }
std::wstring LauncherConfigPath() { return JoinPath(UserDir(), L"launcher.json"); }

std::wstring LocalStateDir() {
    return JoinPath(EnvDir(L"LOCALAPPDATA"),
                    L"Packages\\Microsoft.MinecraftUWP_8wekyb3d8bbwe\\LocalState");
}

// ---------------------------------------------------------------- logging

void AppendLog(const char* fmt, ...) {
    char msg[2048]{};
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);
    va_end(args);

    std::lock_guard<std::mutex> lock(g_log_mu);
    EnsureDir(LogsDir());
    std::ofstream out(fs::path(JoinPath(LogsDir(), L"launcher.log")), std::ios::app);
    if (out) out << "[" << Timestamp() << "] " << msg << "\n";
    OutputDebugStringA(msg);
    OutputDebugStringA("\n");
}

void SetStatus(AppState& app, const std::string& text) {
    {
        std::lock_guard<std::mutex> lock(app.mu);
        app.status = text;
        app.status_until = NowSeconds() + 4.0;
    }
    AppendLog("STATUS %s", text.c_str());
}

void SetToast(AppState& app, const std::string& text) {
    {
        std::lock_guard<std::mutex> lock(app.mu);
        app.toast = text;
        app.toast_until = NowSeconds() + 2.8;
    }
    AppendLog("TOAST %s", text.c_str());
}

// ---------------------------------------------------------------- config

bool LoadSettings(Settings& out) {
    out = Settings{};
    std::ifstream in{fs::path(LauncherConfigPath())};
    if (!in) return false;
    try {
        json j;
        in >> j;
        out.hide_after_launch = j.value("hide_after_launch", out.hide_after_launch);
        out.discord_rpc = j.value("discord_rpc", out.discord_rpc);
        out.check_updates = j.value("check_updates", out.check_updates);
        out.use_custom_dll = j.value("use_custom_dll", out.use_custom_dll);
        out.fix_uwp = j.value("fix_uwp", out.fix_uwp);
        out.custom_dll = j.value("custom_dll", out.custom_dll);
        out.selected_version = j.value("selected_version", out.selected_version);
        return true;
    } catch (...) {
        return false;
    }
}

bool SaveSettings(const Settings& s) {
    EnsureDir(UserDir());
    json j;
    j["hide_after_launch"] = s.hide_after_launch;
    j["discord_rpc"] = s.discord_rpc;
    j["check_updates"] = s.check_updates;
    j["use_custom_dll"] = s.use_custom_dll;
    j["fix_uwp"] = s.fix_uwp;
    j["custom_dll"] = s.custom_dll;
    j["selected_version"] = s.selected_version;
    const std::string text = j.dump(2);
    return WriteFileAtomic(LauncherConfigPath(), text.data(), text.size());
}

// ---------------------------------------------------------------- game

GameInfo DetectGame() {
    GameInfo info;
    HKEY root = nullptr;
    const wchar_t* key =
        L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages";
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &root) != ERROR_SUCCESS) return info;

    wchar_t name[512]{};
    DWORD index = 0;
    DWORD name_len = 0;
    while (true) {
        name_len = static_cast<DWORD>(std::size(name));
        const LSTATUS status = RegEnumKeyExW(root, index++, name, &name_len, nullptr, nullptr, nullptr, nullptr);
        if (status != ERROR_SUCCESS) break;
        std::wstring sub(name);
        if (sub.rfind(L"Microsoft.MinecraftUWP_", 0) != 0) continue;

        // Microsoft.MinecraftUWP_1.20.8101.0_x64__8wekyb3d8bbwe
        const size_t first = sub.find(L'_');
        const size_t second = sub.find(L'_', first + 1);
        if (first == std::wstring::npos || second == std::wstring::npos) continue;
        const std::wstring version = sub.substr(first + 1, second - first - 1);
        const bool x64 = sub.find(L"_x64_") != std::wstring::npos;
        if (info.installed && !x64) continue;

        wchar_t path[1024]{};
        DWORD bytes = sizeof(path);
        if (RegGetValueW(root, name, L"PackageRootFolder", RRF_RT_REG_SZ, nullptr, path, &bytes) !=
            ERROR_SUCCESS) {
            continue;
        }

        info.installed = true;
        info.version = Utf8(version);
        info.install_path = Utf8(path);

        // Bedrock package versions look like 1.20.8101.0 / 1.21.11401.0.
        // The display version is major.minor.(third / 100): 8101 -> 81,
        // 11401 -> 114. This is the number the Store and in-game UI show.
        std::wstring display = version;
        size_t p1 = version.find(L'.');
        size_t p2 = p1 == std::wstring::npos ? std::wstring::npos : version.find(L'.', p1 + 1);
        size_t p3 = p2 == std::wstring::npos ? std::wstring::npos : version.find(L'.', p2 + 1);
        if (p1 != std::wstring::npos && p2 != std::wstring::npos && p3 != std::wstring::npos) {
            const std::wstring third = version.substr(p2 + 1, p3 - p2 - 1);
            const int patch = _wtoi(third.c_str()) / 100;
            display = version.substr(0, p1) + L"." + version.substr(p1 + 1, p2 - p1 - 1) + L"." +
                      std::to_wstring(patch);
        }
        info.display = Utf8(display);
        info.supported = display == L"1.20.81";
    }
    RegCloseKey(root);
    return info;
}

DWORD FindGamePid() {
    HWND w = FindWindowW(L"Bedrock", nullptr);
    if (w) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid) return pid;
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Minecraft.Windows.exe") == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

bool IsModuleLoaded(DWORD pid, const wchar_t* module_name) {
    if (!pid) return false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    bool found = false;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, module_name) == 0) {
                found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

bool LaunchGame(const GameInfo& game, std::string& err) {
    if (!game.installed || game.install_path.empty()) {
        err = "Minecraft Bedrock не установлен";
        return false;
    }
    // Normal Store activation. Minecraft on Windows is a full-trust package, so
    // the process accepts LoadLibraryW injection; no desktop-package bridge is
    // needed (and Invoke-CommandInDesktopPackage can block in non-interactive
    // contexts).
    const wchar_t* uri = L"shell:AppsFolder\\Microsoft.MinecraftUWP_8wekyb3d8bbwe!App";
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
    AppendLog("launch: %s", game.install_path.c_str());
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        err = "не удалось активировать Minecraft";
        return false;
    }
    return true;
}

DWORD WaitForGameWindow(int timeout_ms) {
    const ULONGLONG start = GetTickCount64();
    const ULONGLONG deadline = start + static_cast<ULONGLONG>(timeout_ms);
    while (GetTickCount64() < deadline) {
        HWND w = FindWindowW(L"Bedrock", nullptr);
        if (w && IsWindowVisible(w)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid) return pid;
        }
        // The renderer window is not guaranteed to have the "Bedrock" class on
        // every build; once the process exists and is alive, injection works.
        if (GetTickCount64() - start > 4000) {
            const DWORD pid = FindGamePid();
            if (pid) {
                HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                if (h) {
                    CloseHandle(h);
                    return pid;
                }
            }
        }
        Sleep(200);
    }
    return FindGamePid();
}

bool InjectDll(DWORD pid, const std::wstring& dll, std::string& err) {
    if (!FileExists(dll)) {
        err = "cmplx.dll не найден: " + Utf8(dll);
        return false;
    }
    AppendLog("inject: pid=%lu dll=%s", pid, Utf8(dll).c_str());

    HANDLE process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!process) {
        err = "OpenProcess failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }

    const SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        err = "VirtualAllocEx failed (" + std::to_string(GetLastError()) + ")";
        CloseHandle(process);
        return false;
    }

    bool ok = false;
    if (!WriteProcessMemory(process, remote, dll.c_str(), bytes, nullptr)) {
        err = "WriteProcessMemory failed (" + std::to_string(GetLastError()) + ")";
    } else {
        HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(kernel, "LoadLibraryW"));
        HANDLE thread = CreateRemoteThread(process, nullptr, 0, load, remote, 0, nullptr);
        if (!thread) {
            err = "CreateRemoteThread failed (" + std::to_string(GetLastError()) + ")";
        } else {
            WaitForSingleObject(thread, 15000);
            DWORD base = 0;
            GetExitCodeThread(thread, &base);
            CloseHandle(thread);
            ok = base != 0 || IsModuleLoaded(pid, L"cmplx.dll");
            if (!ok) err = "LoadLibraryW returned 0";
        }
    }

    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    CloseHandle(process);
    return ok;
}

bool EnablePowerThrottling(DWORD pid, std::string& err) {
    HANDLE h = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
    if (!h) {
        err = "OpenProcess(SET_INFORMATION) failed";
        return false;
    }
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = 0;
    const BOOL ok = SetProcessInformation(h, ProcessPowerThrottling, &state, sizeof(state));
    CloseHandle(h);
    if (!ok) err = "SetProcessInformation failed";
    return ok != FALSE;
}

void FocusGameWindow() {
    HWND w = FindWindowW(L"Bedrock", nullptr);
    if (!w) return;
    if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
}

// ---------------------------------------------------------------- client install


std::wstring ResolveBundleDll() {
    const std::wstring exe = ExeDir();
    const std::wstring candidates[] = {
        JoinPath(exe, L"cmplx.dll"),
        JoinPath(exe, L"client\\cmplx.dll"),
        JoinPath(exe, L"..\\build\\client\\Release\\cmplx.dll"),
        JoinPath(exe, L"..\\..\\build\\client\\Release\\cmplx.dll"),
        JoinPath(exe, L"..\\..\\..\\build\\client\\Release\\cmplx.dll"),
    };
    for (const auto& c : candidates) {
        if (FileExists(c)) return fs::weakly_canonical(fs::path(c)).wstring();
    }
    return {};
}

std::wstring ResolveClientDll(const Settings& s) {
    if (s.use_custom_dll && !s.custom_dll.empty()) {
        const std::wstring custom = Wide(s.custom_dll);
        if (FileExists(custom)) return custom;
    }
    if (!s.selected_version.empty()) {
        const std::wstring v = JoinPath(JoinPath(VersionsDir(), Wide(s.selected_version)), L"cmplx.dll");
        if (FileExists(v)) return v;
    }
    const std::wstring client = JoinPath(UserDir(), L"client.dll");
    if (FileExists(client)) return client;
    const std::wstring legacy = JoinPath(UserDir(), L"cmplx.dll");
    if (FileExists(legacy)) return legacy;
    return ResolveBundleDll();
}

std::wstring ActiveClientDll(const Settings& s) { return ResolveClientDll(s); }


bool EnsureClientInstalled(const Settings& s, bool force, std::string& err) {
    if (!EnsureDir(UserDir()) || !EnsureDir(ConfigDir()) || !EnsureDir(LogsDir()) || !EnsureDir(VersionsDir())) {
        err = "не удалось создать папку клиента";
        return false;
    }
    if (s.use_custom_dll && !s.custom_dll.empty()) {
        if (!FileExists(Wide(s.custom_dll))) {
            err = "выбранная DLL не найдена";
            return false;
        }
        return true;
    }
    if (!s.selected_version.empty()) {
        const std::wstring v = JoinPath(JoinPath(VersionsDir(), Wide(s.selected_version)), L"cmplx.dll");
        if (FileExists(v)) return true;
        AppendLog("client: selected version '%s' is missing, falling back", s.selected_version.c_str());
    }

    const std::wstring root = JoinPath(UserDir(), L"client.dll");
    if (!force && FileExists(root)) return true;

    // Development fallback: a client next to the launcher or in the build tree.
    // Release builds have no sidecar; StartLaunch downloads client.dll first.
    const std::wstring bundle = ResolveBundleDll();
    if (bundle.empty()) {
        err = "client.dll не найден; скачайте клиент из релиза";
        return false;
    }
    if (!CopyFileAtomic(bundle, root)) {
        err = "не удалось скопировать client.dll";
        return false;
    }
    AppendLog("client: installed %s", Utf8(root).c_str());
    return true;
}

static std::string StateLine(const std::string& text, const char* key) {
    const std::string prefix = std::string(key) + "=";
    size_t pos = text.find(prefix);
    if (pos == std::string::npos) return {};
    pos += prefix.size();
    size_t end = text.find('\n', pos);
    std::string value = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    while (!value.empty() && (value.back() == '\r' || value.back() == ' ')) value.pop_back();
    return value;
}

static bool Sha256File(const std::wstring& path, std::string& out);

bool UpdateClientFromRelease(std::string& err) {
    constexpr const wchar_t* kUrl =
        L"https://github.com/Ne0n1xx/CMPLX-Client/releases/latest/download/client.dll";
    HttpProbeResult probe;
    std::string probe_err;
    if (!HttpProbe(kUrl, probe, probe_err)) {
        err = probe_err;
        return false;
    }
    if (probe.status == 404) {
        // No release published yet; the embedded client is the fallback.
        AppendLog("client update: no release published yet");
        return true;
    }
    if (probe.status >= 400) {
        err = "HTTP " + std::to_string(probe.status);
        return false;
    }

    const std::wstring root = JoinPath(UserDir(), L"client.dll");
    const std::wstring state_path = JoinPath(UserDir(), L"client.state");
    std::string state_text;
    ReadFileBytes(state_path, state_text);
    const std::string known_etag = StateLine(state_text, "etag");
    const std::string known_length = StateLine(state_text, "length");
    const std::string known_modified = StateLine(state_text, "last_modified");

    bool same = false;
    if (FileExists(root)) {
        if (!probe.etag.empty() && probe.etag == known_etag) {
            same = true;
        } else if (probe.etag.empty() && probe.length > 0 &&
                   std::to_string(probe.length) == known_length && probe.last_modified == known_modified) {
            same = true;
        }
    }
    if (same) {
        AppendLog("client update: up to date");
        return true;
    }

    const std::wstring temp = root + L".new";
    std::string download_err;
    if (!HttpDownloadFile(kUrl, temp, {}, download_err)) {
        err = download_err;
        return false;
    }
    std::string data;
    if (!ReadFileBytes(temp, data) || data.size() < 100 * 1024 || data[0] != 'M' || data[1] != 'Z') {
        DeleteFileW(temp.c_str());
        err = "downloaded client.dll is not a valid DLL";
        return false;
    }
    std::string sha;
    Sha256File(temp, sha);
    if (!MoveFileExW(temp.c_str(), root.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        err = "cannot replace client.dll";
        return false;
    }

    const std::string new_state = "etag=" + probe.etag + "\nlength=" + std::to_string(probe.length) +
                                  "\nlast_modified=" + probe.last_modified + "\nsha256=" + sha + "\n";
    WriteFileAtomic(state_path, new_state.data(), new_state.size());
    AppendLog("client update: downloaded %zu bytes sha256=%s", data.size(), sha.c_str());
    return true;
}

bool StageClient(const std::wstring& dll, std::string& err) {
    if (dll.empty() || !FileExists(dll)) {
        err = "cmplx.dll не найден";
        return false;
    }
    const std::wstring dir = JoinPath(LocalStateDir(), L"cmplx");
    if (!EnsureDir(dir)) {
        err = "нет доступа к LocalState Minecraft";
        return false;
    }
    const std::wstring target = JoinPath(dir, L"cmplx.dll");
    if (!CopyFileAtomic(dll, target)) {
        err = "не удалось скопировать клиент в LocalState";
        return false;
    }
    AppendLog("client: staged %s", Utf8(target).c_str());
    return true;
}

bool ProvisionAcl(std::string& err) {
    if (!EnsureDir(UserDir()) || !EnsureDir(ConfigDir())) {
        err = "не удалось создать папку конфигов";
        return false;
    }
    bool ok = true;
    for (const std::wstring& path : {UserDir(), ConfigDir()}) {
        const std::wstring cmd = L"icacls \"" + path + L"\" /grant *S-1-15-2-1:(OI)(CI)M";
        DWORD code = 1;
        if (!RunHidden(cmd, 15000, &code) || code != 0) ok = false;
    }
    if (!ok) err = "icacls не выдал доступ к папке конфигов";
    return ok;
}

static std::string HexLower(const unsigned char* data, size_t size) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        out.push_back(hex[data[i] >> 4]);
        out.push_back(hex[data[i] & 0x0F]);
    }
    return out;
}

static bool Sha256File(const std::wstring& path, std::string& out) {
    std::ifstream in(fs::path(path), std::ios::binary);
    if (!in) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD object_size = 0, result = 0;
    std::vector<unsigned char> object;
    unsigned char digest[32]{};
    std::vector<char> buffer(1024 * 1024);
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size),
                          &result, 0) == 0) {
        object.resize(object_size);
        if (BCryptCreateHash(alg, &hash, object.data(), object_size, nullptr, 0, 0) == 0) {
            ok = true;
            while (in) {
                in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const std::streamsize got = in.gcount();
                if (got <= 0) break;
                if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()), static_cast<ULONG>(got), 0) != 0) {
                    ok = false;
                    break;
                }
            }
            if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
                out = HexLower(digest, sizeof(digest));
            } else {
                ok = false;
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}
std::vector<std::string> ScanVersions() {
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::exists(fs::path(VersionsDir()), ec)) return out;
    for (const auto& entry : fs::directory_iterator(fs::path(VersionsDir()), ec)) {
        if (!entry.is_directory()) continue;
        const fs::path dll = entry.path() / L"cmplx.dll";
        if (fs::exists(dll)) out.push_back(Utf8(entry.path().filename().wstring()));
    }
    std::sort(out.begin(), out.end(), std::greater<>());
    return out;
}

// Versions the client supports. Add an entry here when a new client build is
// released. The URLs are the signed Microsoft packages published by the public
// Onix appx manifest; SHA-256 comes from the same manifest.
const std::vector<VersionEntry>& SupportedVersions() {
    static const std::vector<VersionEntry> versions = {
        {"1.20.81",
         "https://github.com/OnixClient/onix_compatible_appx/releases/download/1.20.81/1.20.81.Appx",
         "b7a1f0e53abc5de95b8e4b0842d33fed0fac84068369aef4004573d8752dbf5f"},
    };
    return versions;
}

static void SetInstallStatus(AppState& app, const std::string& text) {
    std::lock_guard<std::mutex> lock(app.mu);
    app.install_status = text;
}

static bool PackageInstalled(const std::wstring& name) {
    const std::wstring cmd =
        L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"if (Get-AppxPackage -Name '" +
        name + L"' -ErrorAction SilentlyContinue) { exit 0 } else { exit 1 }\"";
    DWORD code = 1;
    RunHidden(cmd, 30000, &code);
    return code == 0;
}

static bool InstallAppx(const std::wstring& path, bool force_update, std::string& err) {
    const std::wstring log = JoinPath(LogsDir(), L"install.log");
    std::wstring cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"try { Add-AppxPackage -Path '";
    cmd += path;
    cmd += L"' -ForceApplicationShutdown";
    if (force_update) cmd += L" -ForceUpdateFromAnyVersion";
    cmd += L" -ErrorAction Stop; exit 0 } catch { $_ | Out-File -FilePath '";
    cmd += log;
    cmd += L"' -Encoding UTF8; exit 10 }\"";
    DWORD code = 1;
    RunHidden(cmd, 900000, &code);
    if (code != 0) {
        std::string detail;
        ReadFileBytes(log, detail);
        if (!detail.empty()) AppendLog("install: %s", detail.c_str());
        err = "Add-AppxPackage exit " + std::to_string(code);
        return false;
    }
    return true;
}

static bool EnsureDependency(const std::wstring& name, const std::wstring& url, const std::wstring& sha,
                             const std::wstring& cache_name, std::string& err) {
    if (PackageInstalled(name)) return true;
    const std::wstring cache = JoinPath(VersionsDir(), L".cache");
    if (!EnsureDir(cache)) {
        err = "cannot create cache";
        return false;
    }
    const std::wstring file = JoinPath(cache, cache_name);
    bool need = true;
    if (FileExists(file) && !sha.empty()) {
        std::string hash;
        need = !Sha256File(file, hash) || _wcsicmp(Wide(hash).c_str(), sha.c_str()) != 0;
    }
    if (need) {
        std::string download_err;
        if (!HttpDownloadFile(url, file, {}, download_err)) {
            err = download_err;
            return false;
        }
    }
    return InstallAppx(file, false, err);
}

void StartInstall(AppState& app, const std::string& version, const std::string& url,
                  const std::string& sha256) {
    bool expected = false;
    if (!app.installing.compare_exchange_strong(expected, true)) return;
    app.install_progress = 0.f;
    {
        std::lock_guard<std::mutex> lock(app.mu);
        app.install_version = version;
        app.install_status = "Скачивание " + version + "...";
    }

    std::thread([&app, version, url, sha256]() {
        auto fail = [&](const std::string& text) {
            SetInstallStatus(app, text);
            app.installing = false;
            app.install_progress = 0.f;
            AppendLog("install: %s", text.c_str());
        };

        const std::wstring cache = JoinPath(VersionsDir(), L".cache");
        if (!EnsureDir(cache)) {
            fail("Не удалось создать папку загрузки");
            return;
        }
        const std::wstring file = JoinPath(cache, Wide(version) + L".Appx");

        bool need_download = true;
        if (FileExists(file) && !sha256.empty()) {
            std::string actual;
            need_download = !Sha256File(file, actual) || _stricmp(actual.c_str(), sha256.c_str()) != 0;
        }
        if (need_download) {
            SetInstallStatus(app, "Скачивание " + version + "...");
            std::string err;
            const bool ok = HttpDownloadFile(
                Wide(url), file,
                [&app](uint64_t done, uint64_t total) {
                    app.install_progress = total ? static_cast<float>(done) / static_cast<float>(total) : 0.f;
                },
                err);
            if (!ok) {
                fail("Ошибка скачивания: " + err);
                return;
            }
            if (!sha256.empty()) {
                SetInstallStatus(app, "Проверка файла...");
                std::string actual;
                if (!Sha256File(file, actual) || _stricmp(actual.c_str(), sha256.c_str()) != 0) {
                    DeleteFileW(file.c_str());
                    fail("SHA-256 скачанного пакета не совпал");
                    return;
                }
            }
        }

        app.install_progress = 1.f;
        SetInstallStatus(app, "Установка " + version + "...");

        std::string err;
        // 1.20.81 is in the uwp_engagement profile: VCLibs + Store Engagement.
        if (!EnsureDependency(
                L"Microsoft.VCLibs.140.00",
                L"https://raw.githubusercontent.com/OnixClient/onix_compatible_appx/main/Microsoft.VCLibs.140.00.Appx",
                L"9c17b521f9d690a1f504da5108ed6eec5669eb3a8fd1331eef43e40d84e74283",
                L"Microsoft.VCLibs.140.00.Appx", err)) {
            fail("Зависимость VCLibs: " + err);
            return;
        }
        if (!EnsureDependency(
                L"Microsoft.Services.Store.Engagement",
                L"https://raw.githubusercontent.com/OnixClient/onix_compatible_appx/main/"
                L"Microsoft.Services.Store.Engagement_10.0.19011.0_x64__8wekyb3d8bbwe.Appx",
                L"9c95ae33bf1350383a6a19648f592a4acd6d2b1f856210ff01278f6c288aba81",
                L"Microsoft.Services.Store.Engagement.Appx", err)) {
            fail("Зависимость Engagement: " + err);
            return;
        }

        if (!InstallAppx(file, true, err)) {
            fail("Ошибка установки: " + err);
            return;
        }

        // The package is installed now; no need to keep a ~950 MB file around.
        DeleteFileW(file.c_str());
        app.install_progress = 0.f;
        app.installing = false;
        SetInstallStatus(app, "");
        SetStatus(app, "Установлено: " + version);
    }).detach();
}

static std::string SafeTag(std::string tag) {
    for (char& c : tag) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
            c == '|' || static_cast<unsigned char>(c) < 0x20) {
            c = '_';
        }
    }
    if (tag.empty()) tag = "unnamed";
    return tag;
}

void FetchReleases(AppState& app) {
    {
        std::lock_guard<std::mutex> lock(app.mu);
        if (app.releases_loading) return;
        app.releases_loading = true;
        app.releases_error.clear();
    }

    std::thread([&app]() {
        std::string err;
        const std::string body = HttpGet(
            L"https://api.github.com/repos/Ne0n1xx/CMPLX-Client/releases?per_page=20",
            L"Accept: application/vnd.github+json\r\nUser-Agent: CMPLX-Launcher\r\n", err);
        std::vector<ReleaseInfo> releases;
        std::string error = err;
        if (!body.empty()) {
            try {
                json j = json::parse(body);
                if (j.is_array()) {
                    for (const auto& r : j) {
                        ReleaseInfo info;
                        info.tag = r.value("tag_name", "");
                        info.name = r.value("name", info.tag);
                        if (info.tag.empty()) continue;
                        if (r.contains("assets") && r["assets"].is_array()) {
                            for (const auto& a : r["assets"]) {
                                const std::string an = a.value("name", "");
                                if (an != "cmplx.dll" && an.find("cmplx") == std::string::npos) continue;
                                if (an.size() < 4 || an.substr(an.size() - 4) != ".dll") continue;
                                info.dll_url = a.value("browser_download_url", "");
                                info.size = a.value("size", static_cast<uint64_t>(0));
                                info.sha256 = a.value("digest", "");
                                break;
                            }
                        }
                        releases.push_back(std::move(info));
                    }
                    error.clear();
                } else if (j.contains("message")) {
                    error = j.value("message", "GitHub API error");
                }
            } catch (const std::exception& e) {
                error = e.what();
            }
        }

        {
            std::lock_guard<std::mutex> lock(app.mu);
            app.releases = std::move(releases);
            app.releases_loading = false;
            app.releases_error = error;
        }
        if (!error.empty()) AppendLog("github: %s", error.c_str());
    }).detach();
}

// Compares dotted versions ("v1.2.0" vs "1.1"). Returns true when candidate is newer.
static bool VersionIsNewer(const std::string& candidate, const std::string& current) {
    auto parse = [](const std::string& text) {
        std::vector<int> parts;
        int value = -1;
        for (char c : text) {
            if (c >= '0' && c <= '9') {
                value = (value < 0 ? 0 : value) * 10 + (c - '0');
            } else if (value >= 0) {
                parts.push_back(value);
                value = -1;
            }
        }
        if (value >= 0) parts.push_back(value);
        return parts;
    };
    const std::vector<int> a = parse(candidate);
    const std::vector<int> b = parse(current);
    const size_t count = std::max(a.size(), b.size());
    for (size_t i = 0; i < count; ++i) {
        const int av = i < a.size() ? a[i] : 0;
        const int bv = i < b.size() ? b[i] : 0;
        if (av != bv) return av > bv;
    }
    return false;
}

static std::wstring SelfExePath() {
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf)) return {};
    return std::wstring(buf, len);
}

static bool LooksLikeLauncherExe(const std::wstring& path) {
    std::ifstream in{fs::path(path), std::ios::binary};
    if (!in) return false;
    char sig[2]{};
    in.read(sig, 2);
    if (!in) return false;
    if (sig[0] != 'M' || sig[1] != 'Z') return false;
    std::error_code ec;
    const auto size = fs::file_size(fs::path(path), ec);
    return !ec && size > 512 * 1024;
}

void CleanupOldLauncher() {
    const std::wstring exe = SelfExePath();
    if (exe.empty()) return;
    DeleteFileW((exe + L".old").c_str());
}

void CheckLauncherUpdate(AppState& app) {
    std::thread([&app]() {
        std::string err;
        const std::string body = HttpGet(
            L"https://api.github.com/repos/Ne0n1xx/CMPLX-Client/releases/latest",
            L"Accept: application/vnd.github+json\r\nUser-Agent: CMPLX-Launcher\r\n", err);
        if (body.empty()) {
            AppendLog("launcher update: %s", err.empty() ? "empty response" : err.c_str());
            return;
        }

        std::string tag;
        std::string page_url;
        std::string asset_url;
        try {
            json j = json::parse(body);
            tag = j.value("tag_name", "");
            page_url = j.value("html_url", "");
            if (j.contains("assets") && j["assets"].is_array()) {
                for (const auto& a : j["assets"]) {
                    if (a.value("name", "") != "CMPLX.exe") continue;
                    asset_url = a.value("browser_download_url", "");
                    break;
                }
            }
        } catch (const std::exception& e) {
            AppendLog("launcher update: %s", e.what());
            return;
        }
        if (tag.empty()) {
            AppendLog("launcher update: no tag in response");
            return;
        }
        if (!VersionIsNewer(tag, CMPLX_LAUNCHER_VERSION)) {
            AppendLog("launcher update: up to date (%s, current %s)", tag.c_str(), CMPLX_LAUNCHER_VERSION);
            return;
        }

        // Remember the release for the fallback button; auto-update replaces it
        // with the direct CMPLX.exe download when the asset exists.
        {
            std::lock_guard<std::mutex> lock(app.mu);
            app.launcher_update_version = tag;
            app.launcher_update_url = asset_url.empty() ? page_url : asset_url;
        }
        app.launcher_update_available = true;

        if (asset_url.empty()) {
            AppendLog("launcher update: %s has no CMPLX.exe asset, leaving the manual link", tag.c_str());
            return;
        }
        const std::wstring exe = SelfExePath();
        if (exe.empty()) {
            AppendLog("launcher update: cannot resolve launcher path");
            return;
        }

        const std::wstring temp = exe + L".new";
        DeleteFileW(temp.c_str());
        app.launcher_update_progress = 0.f;
        app.launcher_update_downloading = true;
        AppendLog("launcher update: %s available, downloading", tag.c_str());

        std::string download_err;
        const bool downloaded = HttpDownloadFile(
            Wide(asset_url), temp,
            [&app](uint64_t done, uint64_t total) {
                app.launcher_update_progress =
                    total ? static_cast<float>(done) / static_cast<float>(total) : 0.f;
            },
            download_err);

        if (!downloaded || !LooksLikeLauncherExe(temp)) {
            DeleteFileW(temp.c_str());
            app.launcher_update_downloading = false;
            AppendLog("launcher update: download failed (%s)",
                      downloaded ? "not a valid executable" : download_err.c_str());
            return;
        }

        // A running executable can be renamed on NTFS, then the fresh one takes
        // its place; the main loop restarts the process right after this.
        const std::wstring old = exe + L".old";
        DeleteFileW(old.c_str());
        if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(temp.c_str());
            app.launcher_update_downloading = false;
            AppendLog("launcher update: cannot rename the running launcher");
            return;
        }
        if (!MoveFileExW(temp.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
            app.launcher_update_downloading = false;
            AppendLog("launcher update: cannot place the new launcher");
            return;
        }
        // Antivirus can delete the fresh binary right after it lands on disk.
        // Never leave the install without an executable: roll the old one back.
        if (!FileExists(exe)) {
            const bool restored = MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
            app.launcher_update_downloading = false;
            AppendLog("launcher update: new build disappeared, rollback %s",
                      restored ? "ok" : "failed");
            return;
        }

        app.launcher_update_progress = 1.f;
        app.launcher_update_downloading = false;
        AppendLog("launcher update: %s installed, restarting", tag.c_str());
        app.launcher_restarting = true;
    }).detach();
}

void DownloadRelease(AppState& app, const ReleaseInfo& release) {
    if (release.dll_url.empty()) {
        SetToast(app, "В релизе нет cmplx.dll");
        return;
    }
    SetStatus(app, "Скачивание " + release.tag + "...");
    std::thread([&app, release]() {
        std::string err;
        const std::string tag = SafeTag(release.tag);
        const std::wstring dir = JoinPath(VersionsDir(), Wide(tag));
        if (!EnsureDir(dir)) {
            SetToast(app, "Не удалось создать папку версии");
            return;
        }
        const std::wstring dest = JoinPath(dir, L"cmplx.dll");
        if (!HttpDownload(Wide(release.dll_url), dest, err)) {
            SetStatus(app, "Ошибка загрузки: " + err);
            SetToast(app, "Не удалось скачать клиент");
            return;
        }
        const size_t colon = release.sha256.find(':');
        if (colon != std::string::npos) {
            const std::string algo = release.sha256.substr(0, colon);
            const std::string expected = release.sha256.substr(colon + 1);
            if (algo == "sha256") {
                std::string actual;
                if (!Sha256File(dest, actual) || _stricmp(actual.c_str(), expected.c_str()) != 0) {
                    DeleteFileW(dest.c_str());
                    SetStatus(app, "SHA-256 не совпал");
                    SetToast(app, "Скачанный клиент повреждён");
                    return;
                }
            }
        }
        app.settings.selected_version = tag;
        SaveSettings(app.settings);
        app.versions = ScanVersions();
        SetStatus(app, "Клиент " + tag + " установлен");
        SetToast(app, "Клиент " + tag + " установлен");
    }).detach();
}

// ---------------------------------------------------------------- options.txt

static std::wstring OptionsPath() {
    return JoinPath(LocalStateDir(), L"games\\com.mojang\\minecraftpe\\options.txt");
}

static bool ReadOptionsLines(std::vector<std::string>& lines, bool& crlf) {
    std::ifstream in{fs::path(OptionsPath())};
    if (!in) return false;
    std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    crlf = all.find("\r\n") != std::string::npos;
    std::stringstream ss(all);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return true;
}

static bool WriteOptionsLines(const std::vector<std::string>& lines, bool crlf) {
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        out += lines[i];
        if (i + 1 < lines.size()) out += crlf ? "\r\n" : "\n";
    }
    if (!out.empty()) out += crlf ? "\r\n" : "\n";
    const std::wstring path = OptionsPath();
    const std::wstring backup = path + L".cmplx-backup";
    if (!FileExists(backup)) CopyFileW(path.c_str(), backup.c_str(), FALSE);
    return WriteFileAtomic(path, out.data(), out.size());
}

bool ReadVsync(bool& found, bool& value) {
    found = false;
    value = false;
    std::vector<std::string> lines;
    bool crlf = false;
    if (!ReadOptionsLines(lines, crlf)) return false;
    for (const auto& line : lines) {
        if (line.rfind("gfx_vsync:", 0) == 0) {
            found = true;
            value = line.substr(10) != "0";
            return true;
        }
    }
    return true;
}

bool SetVsync(bool value, std::string& err) {
    std::vector<std::string> lines;
    bool crlf = false;
    if (!ReadOptionsLines(lines, crlf)) {
        err = "options.txt не найден";
        return false;
    }
    const std::string want = std::string("gfx_vsync:") + (value ? "1" : "0");
    bool found = false;
    for (auto& line : lines) {
        if (line.rfind("gfx_vsync:", 0) == 0) {
            line = want;
            found = true;
            break;
        }
    }
    if (!found) lines.push_back(want);
    if (!WriteOptionsLines(lines, crlf)) {
        err = "не удалось записать options.txt";
        return false;
    }
    AppendLog("options: vsync=%d", value ? 1 : 0);
    return true;
}

bool ResetRender(std::string& err) {
    std::vector<std::string> lines;
    bool crlf = false;
    if (!ReadOptionsLines(lines, crlf)) {
        err = "options.txt не найден";
        return false;
    }
    const std::pair<const char*, const char*> defaults[] = {
        {"gfx_fancygraphics", "1"},  {"gfx_fancyskies", "1"},   {"gfx_transparentleaves", "1"},
        {"gfx_smoothlighting", "1"}, {"gfx_viewbobbing", "1"},  {"gfx_particleviewdistance", "1.0"},
        {"gfx_msaa", "2"},           {"gfx_upscaling", "1"},      {"gfx_multithreaded_renderer", "1"},
        {"gfx_max_framerate", "0"},
    };
    for (const auto& [key, value] : defaults) {
        const std::string prefix = std::string(key) + ":";
        const std::string want = prefix + value;
        bool found = false;
        for (auto& line : lines) {
            if (line.rfind(prefix, 0) == 0) {
                line = want;
                found = true;
                break;
            }
        }
        if (!found) lines.push_back(want);
    }
    if (!WriteOptionsLines(lines, crlf)) {
        err = "не удалось записать options.txt";
        return false;
    }
    AppendLog("options: render reset");
    return true;
}

// ---------------------------------------------------------------- logs

static std::string ReportText() {
    const GameInfo g = DetectGame();
    std::ostringstream ss;
    ss << "=== CMPLX launcher report ===\r\n";
    ss << "time:       " << Timestamp() << "\r\n";
    ss << "launcher:   " << CMPLX_LAUNCHER_VERSION << "\r\n";
    ss << "game:       " << (g.installed ? g.version : "not installed") << "\r\n";
    ss << "display:    " << g.display << "\r\n";
    ss << "supported:  " << (g.supported ? "yes" : "no") << "\r\n";
    ss << "path:       " << g.install_path << "\r\n";
    ss << "user dir:   " << Utf8(UserDir()) << "\r\n";
    ss << "localstate: " << Utf8(LocalStateDir()) << "\r\n";
    ss << "client dll: " << Utf8(ResolveClientDll(Settings{})) << "\r\n";
    return ss.str();
}

std::wstring SaveLogs(std::string& err) {
    std::vector<std::pair<std::string, std::string>> files;
    files.emplace_back("report.txt", ReportText());

    auto add_file = [&](const std::string& name, const std::wstring& path, size_t cap) {
        if (!FileExists(path)) return;
        std::string data = ReadFileTail(path, cap);
        if (!data.empty()) files.emplace_back(name, std::move(data));
    };

    add_file("launcher.log", JoinPath(LogsDir(), L"launcher.log"), 2 * 1024 * 1024);
    add_file("cmplx.log", JoinPath(JoinPath(LocalStateDir(), L"cmplx"), L"cmplx.log"), 4 * 1024 * 1024);
    add_file("cmplx-user.log", JoinPath(UserDir(), L"cmplx.log"), 4 * 1024 * 1024);
    add_file("options.txt", OptionsPath(), 512 * 1024);

    std::error_code ec;
    const fs::path game_logs = fs::path(LocalStateDir()) / L"logs";
    if (fs::exists(game_logs, ec)) {
        for (const auto& e : fs::directory_iterator(game_logs, ec)) {
            if (!e.is_regular_file()) continue;
            const std::string name = "minecraft_logs/" + Utf8(e.path().filename().wstring());
            add_file(name, e.path().wstring(), 4 * 1024 * 1024);
        }
    }
    const fs::path crash = fs::path(LocalStateDir()) / L"crash";
    if (fs::exists(crash, ec)) {
        for (const auto& e : fs::directory_iterator(crash, ec)) {
            if (!e.is_regular_file()) continue;
            const std::string name = "crash/" + Utf8(e.path().filename().wstring());
            add_file(name, e.path().wstring(), 2 * 1024 * 1024);
        }
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char name[64]{};
    snprintf(name, sizeof(name), "cmplx-logs-%04u%02u%02u-%02u%02u%02u.zip", st.wYear, st.wMonth, st.wDay, st.wHour,
             st.wMinute, st.wSecond);
    const std::wstring out = JoinPath(LogsDir(), Wide(name));
    if (!WriteZip(out, files, err)) return {};
    AppendLog("logs: %s", Utf8(out).c_str());
    return out;
}

void CopyFileToClipboard(const std::wstring& path) {
    if (!g_hwnd || !OpenClipboard(g_hwnd)) return;
    EmptyClipboard();

    const size_t chars = path.size() + 2;
    const size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (mem) {
        auto* df = static_cast<DROPFILES*>(GlobalLock(mem));
        if (df) {
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            wchar_t* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<unsigned char*>(df) + sizeof(DROPFILES));
            memcpy(dst, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_HDROP, mem)) GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }

    const std::wstring text = path;
    HGLOBAL txt = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    if (txt) {
        auto* dst = static_cast<wchar_t*>(GlobalLock(txt));
        if (dst) {
            memcpy(dst, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(txt);
            if (!SetClipboardData(CF_UNICODETEXT, txt)) GlobalFree(txt);
        } else {
            GlobalFree(txt);
        }
    }
    CloseClipboard();
}

void CopyTextToClipboard(const std::string& text) {
    const std::wstring w = Wide(text);
    if (!g_hwnd || !OpenClipboard(g_hwnd)) return;
    EmptyClipboard();
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (mem) {
        auto* dst = static_cast<wchar_t*>(GlobalLock(mem));
        if (dst) {
            memcpy(dst, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void OpenPath(const std::wstring& path) {
    ShellExecuteW(g_hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenUrl(const std::string& url) {
    const std::wstring w = Wide(url);
    ShellExecuteW(g_hwnd, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------- launch

void StartLaunch(AppState& app) {
    if (app.injected.load()) {
        FocusGameWindow();
        return;
    }
    if (!app.game.installed) {
        SetStatus(app, "Minecraft Bedrock не установлен");
        return;
    }
    if (!app.game.supported) {
        SetStatus(app, "Эта версия Minecraft не поддерживается");
        return;
    }
    bool expected = false;
    if (!app.launching.compare_exchange_strong(expected, true)) return;
    app.launch_started = NowSeconds();
    app.launch_done_until = 0.0;
    const GameInfo game = app.game;

    SetStatus(app, "Подготовка клиента...");
    std::thread([&app, game]() {
        std::string err;
        auto fail = [&](const std::string& text) {
            SetStatus(app, text);
            app.launching = false;
        };

        // No embedded client: fetch the latest client.dll first. If the
        // release is unreachable, an existing local client is still usable.
        SetStatus(app, "Проверка клиента...");
        std::string update_err;
        if (!UpdateClientFromRelease(update_err) && !update_err.empty()) {
            AppendLog("client update skipped: %s", update_err.c_str());
        }
        if (!EnsureClientInstalled(app.settings, false, err)) {
            fail("Клиент: " + err);
            return;
        }
        ProvisionAcl(err);
        const std::wstring dll = ResolveClientDll(app.settings);
        if (dll.empty()) {
            fail("client.dll не найден");
            return;
        }
        if (!StageClient(dll, err)) {
            fail("Деплой: " + err);
            return;
        }

        SetStatus(app, "Запуск Minecraft...");
        DWORD pid = FindGamePid();
        if (!pid) {
            if (!LaunchGame(game, err)) {
                fail("Запуск: " + err);
                return;
            }
            SetStatus(app, "Ожидание окна игры...");
            pid = WaitForGameWindow(120000);
        }
        if (!pid) {
            fail("Игра не запустилась (окно не найдено)");
            return;
        }

        SetStatus(app, "Инжект...");
        // Always inject the copy inside the package LocalState: an AppContainer
        // game cannot read %USERPROFILE%, so the source DLL there is only a
        // staging copy.
        const std::wstring staged = JoinPath(JoinPath(LocalStateDir(), L"cmplx"), L"cmplx.dll");
        if (!InjectDll(pid, staged, err)) {
            fail("Инжект: " + err);
            return;
        }
        // UWP fix is always on: Minecraft for Windows is a UWP package, and the
        // power-throttling flag is harmless if the game is already full-trust.
        {
            std::string e;
            if (!EnablePowerThrottling(pid, e)) AppendLog("uwp fix: %s", e.c_str());
        }

        app.game_pid = pid;
        app.game_running = true;
        app.injected = true;
        SetStatus(app, "Клиент загружен");
        app.launching = false;
        app.launch_done_until = NowSeconds() + 2.2;
    }).detach();
}

static void SyncClientLog() {
    const std::wstring src = JoinPath(JoinPath(LocalStateDir(), L"cmplx"), L"cmplx.log");
    if (!FileExists(src)) return;
    if (!EnsureDir(LogsDir())) return;
    const std::wstring dst = JoinPath(LogsDir(), L"client.log");
    const std::wstring tmp = dst + L".tmp";
    if (CopyFileW(src.c_str(), tmp.c_str(), FALSE)) {
        MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
}

void RefreshGameStatus(AppState& app) {
    const DWORD pid = FindGamePid();
    app.game_running = pid != 0;
    app.game_pid = pid;
    app.injected = pid != 0 && IsModuleLoaded(pid, L"cmplx.dll");

    // The install worker can change the package version; re-read the registry
    // on the UI thread so AppState.game is never written from two threads.
    static ULONGLONG last_detect = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - last_detect > 2000) {
        last_detect = now;
        const GameInfo game = DetectGame();
        std::lock_guard<std::mutex> lock(app.mu);
        app.game = game;
    }

    // Keep the user-facing logs folder useful: copy the client log next to
    // launcher.log every couple of seconds while the launcher is alive.
    static ULONGLONG last_log = 0;
    if (now - last_log > 2500) {
        last_log = now;
        SyncClientLog();
    }
}
