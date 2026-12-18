#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

struct GameInfo {
    bool installed = false;
    bool supported = false;
    std::string version;       // package version, e.g. 1.20.8101.0
    std::string display;       // human label, e.g. 1.20.81
    std::string install_path;  // C:\Program Files\WindowsApps\...
};

struct Settings {
    bool hide_after_launch = false;
    bool discord_rpc = true;
    bool check_updates = true;
    bool use_custom_dll = false;
    bool fix_uwp = true;
    std::string custom_dll;
    std::string selected_version;  // empty = bundled / installed client
};

struct VersionEntry {
    std::string version;   // display version, e.g. 1.20.81
    std::string url;       // signed Microsoft Appx / package URL
    std::string sha256;    // lowercase hex, empty = skip
};

struct ReleaseInfo {
    std::string tag;
    std::string name;
    std::string dll_url;
    std::string sha256;
    uint64_t size = 0;
};

struct AppState {
    std::mutex mu;
    GameInfo game;
    Settings settings;

    std::atomic<bool> launching{false};
    std::atomic<bool> injected{false};
    std::atomic<bool> game_running{false};
    DWORD game_pid = 0;

    std::string status;
    std::string toast;
    double status_until = 0.0;
    double toast_until = 0.0;

    bool switch_view = false;
    std::atomic<double> launch_started{0.0};
    std::atomic<double> launch_done_until{0.0};

    std::atomic<bool> installing{false};
    std::atomic<bool> launcher_update_available{false};
    std::atomic<bool> launcher_update_downloading{false};
    std::atomic<bool> launcher_restarting{false};
    std::atomic<float> launcher_update_progress{0.f};
    std::string launcher_update_version;
    std::string launcher_update_url;
    std::atomic<float> install_progress{0.f};
    std::string install_status;   // protected by mu
    std::string install_version;  // protected by mu

    std::vector<std::string> versions;
    bool versions_loading = false;
    std::string versions_error;
    std::string github_status;

    std::vector<ReleaseInfo> releases;
    bool releases_loading = false;
    std::string releases_error;

    double now = 0.0;
};

// ---------------------------------------------------------------- paths
std::wstring ExeDir();
std::wstring UserDir();       // %USERPROFILE%\cmplx
std::wstring ConfigDir();     // ...\cmplx\configs
std::wstring LogsDir();       // ...\cmplx\logs
std::wstring VersionsDir();   // ...\cmplx\versions
std::wstring LocalStateDir(); // package LocalState
std::wstring LauncherConfigPath();
std::wstring ActiveClientDll(const Settings& s);

// ---------------------------------------------------------------- strings / files
std::string Utf8(const std::wstring& s);
std::wstring Wide(const std::string& s);
std::wstring JoinPath(const std::wstring& a, const std::wstring& b);
double NowSeconds();
bool FileExists(const std::wstring& path);
bool DirExists(const std::wstring& path);
bool EnsureDir(const std::wstring& path);
bool ReadFileBytes(const std::wstring& path, std::string& out);
bool WriteFileAtomic(const std::wstring& path, const void* data, size_t size);
bool CopyFileAtomic(const std::wstring& from, const std::wstring& to);
std::string Timestamp();

// ---------------------------------------------------------------- logging
void AppendLog(const char* fmt, ...);
void SetStatus(AppState& app, const std::string& text);
void SetToast(AppState& app, const std::string& text);

// ---------------------------------------------------------------- config
bool LoadSettings(Settings& out);
bool SaveSettings(const Settings& s);

// ---------------------------------------------------------------- game
GameInfo DetectGame();
DWORD FindGamePid();
bool IsModuleLoaded(DWORD pid, const wchar_t* module_name);
bool LaunchGame(const GameInfo& game, std::string& err);
DWORD WaitForGameWindow(int timeout_ms);
bool InjectDll(DWORD pid, const std::wstring& dll, std::string& err);
bool EnablePowerThrottling(DWORD pid, std::string& err);
void FocusGameWindow();

// ---------------------------------------------------------------- client install
std::wstring ResolveBundleDll();
std::wstring ResolveClientDll(const Settings& s);
bool EnsureClientInstalled(const Settings& s, bool force, std::string& err);
bool StageClient(const std::wstring& dll, std::string& err);
bool UpdateClientFromRelease(std::string& err);
bool ProvisionAcl(std::string& err);
std::vector<std::string> ScanVersions();
const std::vector<VersionEntry>& SupportedVersions();
void StartInstall(AppState& app, const std::string& version, const std::string& url,
                  const std::string& sha256);
void FetchReleases(AppState& app);
void CheckLauncherUpdate(AppState& app);
void CleanupOldLauncher();
void DownloadRelease(AppState& app, const ReleaseInfo& release);

// ---------------------------------------------------------------- options.txt
bool ReadVsync(bool& found, bool& value);
bool SetVsync(bool value, std::string& err);
bool ResetRender(std::string& err);

// ---------------------------------------------------------------- logs
std::wstring SaveLogs(std::string& err);
void CopyFileToClipboard(const std::wstring& path);
void CopyTextToClipboard(const std::string& text);
void OpenPath(const std::wstring& path);
void OpenUrl(const std::string& url);

// ---------------------------------------------------------------- zip / http
bool WriteZip(const std::wstring& path, const std::vector<std::pair<std::string, std::string>>& files,
              std::string& err);
std::string HttpGet(const std::wstring& url, const std::wstring& headers, std::string& err);
bool HttpDownload(const std::wstring& url, const std::wstring& dest, std::string& err);
bool HttpDownloadFile(const std::wstring& url, const std::wstring& dest,
                      const std::function<void(uint64_t, uint64_t)>& progress, std::string& err);

struct HttpProbeResult {
    DWORD status = 0;
    uint64_t length = 0;
    std::string etag;
    std::string last_modified;
};
bool HttpProbe(const std::wstring& url, HttpProbeResult& out, std::string& err);

// ---------------------------------------------------------------- discord
void DiscordStart(const std::string& app_id);
void DiscordStop();
void DiscordSet(bool enabled, const std::string& details, const std::string& state);

// ---------------------------------------------------------------- launcher version
#ifndef CMPLX_LAUNCHER_VERSION
#define CMPLX_LAUNCHER_VERSION "0.1.0"
#endif
