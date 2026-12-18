#include "core.hpp"

#include <winhttp.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct InternetHandle {
    HINTERNET h = nullptr;
    ~InternetHandle() {
        if (h) WinHttpCloseHandle(h);
    }
};

bool Crack(const std::wstring& url, std::wstring& host, std::wstring& path, INTERNET_PORT& port, bool& secure,
           std::string& err) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        err = "WinHttpCrackUrl failed";
        return false;
    }
    host.assign(uc.lpszHostName, uc.dwHostNameLength);
    path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength) path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    port = uc.nPort;
    secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    return true;
}

}  // namespace

namespace {

// Browsers use the WinINET/WinHTTP proxy settings of the current user; our
// WinHTTP sessions used to ignore them entirely, so on machines behind a
// VPN/proxy the browser could download a release while the launcher hung.
struct UserProxy {
    bool loaded = false;
    bool autodetect = false;
    std::wstring proxy;
    std::wstring bypass;
};

const UserProxy& ProxySettings() {
    static UserProxy cfg;
    if (!cfg.loaded) {
        cfg.loaded = true;
        WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ie{};
        if (WinHttpGetIEProxyConfigForCurrentUser(&ie)) {
            cfg.autodetect = ie.fAutoDetect != FALSE;
            if (ie.lpszProxy) cfg.proxy = ie.lpszProxy;
            if (ie.lpszProxyBypass) cfg.bypass = ie.lpszProxyBypass;
            if (ie.lpszProxy) GlobalFree(ie.lpszProxy);
            if (ie.lpszProxyBypass) GlobalFree(ie.lpszProxyBypass);
            if (ie.lpszAutoConfigUrl) GlobalFree(ie.lpszAutoConfigUrl);
        }
    }
    return cfg;
}

void ApplyUserProxy(HINTERNET session) {
    if (!session) return;
    const UserProxy& cfg = ProxySettings();
    if (cfg.proxy.empty() && !cfg.autodetect) return;

    WINHTTP_PROXY_INFO info{};
    if (!cfg.proxy.empty()) {
        info.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        info.lpszProxy = const_cast<wchar_t*>(cfg.proxy.c_str());
        info.lpszProxyBypass =
            cfg.bypass.empty() ? WINHTTP_NO_PROXY_BYPASS : const_cast<wchar_t*>(cfg.bypass.c_str());
    } else {
        info.dwAccessType = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
        info.lpszProxy = WINHTTP_NO_PROXY_NAME;
        info.lpszProxyBypass = WINHTTP_NO_PROXY_BYPASS;
    }
    WinHttpSetOption(session, WINHTTP_OPTION_PROXY, &info, sizeof(info));
}

}  // namespace

std::string HttpGet(const std::wstring& url, const std::wstring& headers, std::string& err) {
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!Crack(url, host, path, port, secure, err)) return {};

    InternetHandle session;
    session.h = WinHttpOpen(L"CMPLX-Launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        err = "WinHttpOpen failed";
        return {};
    }
    ApplyUserProxy(session.h);
    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 20000);

    InternetHandle connect;
    connect.h = WinHttpConnect(session.h, host.c_str(), port, 0);
    if (!connect.h) {
        err = "WinHttpConnect failed";
        return {};
    }

    InternetHandle request;
    request.h = WinHttpOpenRequest(connect.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) {
        err = "WinHttpOpenRequest failed";
        return {};
    }
    if (!headers.empty()) {
        WinHttpAddRequestHeaders(request.h, headers.c_str(), static_cast<DWORD>(headers.size()),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        err = "HTTP request failed (" + std::to_string(GetLastError()) + ")";
        return {};
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (status >= 400) {
        err = "HTTP " + std::to_string(status);
        return {};
    }

    std::string body;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) break;
        if (available == 0) break;
        const size_t old = body.size();
        body.resize(old + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.h, body.data() + old, available, &read)) {
            body.resize(old);
            break;
        }
        body.resize(old + read);
        if (read == 0) break;
    }
    return body;
}

bool HttpDownload(const std::wstring& url, const std::wstring& dest, std::string& err) {
    const std::string body = HttpGet(url, L"Accept: */*\r\n", err);
    if (body.empty() && !err.empty()) return false;
    if (!EnsureDir(std::filesystem::path(dest).parent_path().wstring())) {
        err = "cannot create download folder";
        return false;
    }
    if (!WriteFileAtomic(dest, body.data(), body.size())) {
        err = "cannot write " + Utf8(dest);
        return false;
    }
    AppendLog("http: downloaded %s (%zu bytes)", Utf8(url).c_str(), body.size());
    return true;
}

bool HttpDownloadFile(const std::wstring& url, const std::wstring& dest,
                      const std::function<void(uint64_t, uint64_t)>& progress, std::string& err) {
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!Crack(url, host, path, port, secure, err)) return false;

    InternetHandle session;
    session.h = WinHttpOpen(L"CMPLX-Launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        err = "WinHttpOpen failed";
        return false;
    }
    ApplyUserProxy(session.h);
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 20000);

    InternetHandle connect;
    connect.h = WinHttpConnect(session.h, host.c_str(), port, 0);
    if (!connect.h) {
        err = "WinHttpConnect failed";
        return false;
    }

    InternetHandle request;
    request.h = WinHttpOpenRequest(connect.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) {
        err = "WinHttpOpenRequest failed";
        return false;
    }
    const wchar_t* req_headers = L"Accept: */*\r\nUser-Agent: CMPLX-Launcher\r\n";
    WinHttpAddRequestHeaders(request.h, req_headers, static_cast<DWORD>(wcslen(req_headers)),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        err = "HTTP request failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX);
    AppendLog("httpfile: status=%lu host=%s path=%s", status, Utf8(host).c_str(), Utf8(path).c_str());
    if (status >= 400) {
        err = "HTTP " + std::to_string(status);
        return false;
    }

    DWORD content_length = 0;
    DWORD len_size = sizeof(content_length);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &content_length, &len_size, WINHTTP_NO_HEADER_INDEX);

    AppendLog("httpfile: length=%lu", content_length);
    const std::wstring part = dest + L".part";
    if (!EnsureDir(std::filesystem::path(dest).parent_path().wstring())) {
        err = "cannot create download folder";
        return false;
    }
    std::ofstream out(std::filesystem::path(part), std::ios::binary | std::ios::trunc);
    if (!out) {
        err = "cannot write " + Utf8(part);
        return false;
    }

    uint64_t done = 0;
    std::vector<char> buffer(64 * 1024);
    bool ok = true;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            ok = false;
            break;
        }
        if (available == 0) break;
        while (available > 0) {
            const DWORD chunk = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            DWORD read = 0;
            if (!WinHttpReadData(request.h, buffer.data(), chunk, &read) || read == 0) {
                ok = false;
                break;
            }
            out.write(buffer.data(), read);
            if (!out) {
                ok = false;
                break;
            }
            done += read;
            available -= read;
            if (progress) progress(done, content_length);
        }
        if (!ok) break;
    }
    out.close();
    if (!ok) {
        DeleteFileW(part.c_str());
        err = "download failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    if (!MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(part.c_str());
        err = "cannot move downloaded file";
        return false;
    }
    AppendLog("httpfile: done %s (%llu bytes)", Utf8(url).c_str(), static_cast<unsigned long long>(done));
    return true;
}

static bool QueryHeaderString(HINTERNET request, DWORD query, std::string& out) {
    DWORD size = 0;
    WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return false;
    std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &size,
                             WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }
    out = Utf8(buffer.c_str());
    return true;
}

bool HttpProbe(const std::wstring& url, HttpProbeResult& out, std::string& err) {
    out = HttpProbeResult{};
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!Crack(url, host, path, port, secure, err)) return false;

    InternetHandle session;
    session.h = WinHttpOpen(L"CMPLX-Launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        err = "WinHttpOpen failed";
        return false;
    }
    ApplyUserProxy(session.h);
    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 20000);

    InternetHandle connect;
    connect.h = WinHttpConnect(session.h, host.c_str(), port, 0);
    if (!connect.h) {
        err = "WinHttpConnect failed";
        return false;
    }

    InternetHandle request;
    request.h = WinHttpOpenRequest(connect.h, L"HEAD", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) {
        err = "WinHttpOpenRequest failed";
        return false;
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));
    const wchar_t* req_headers = L"Accept: */*\r\nUser-Agent: CMPLX-Launcher\r\n";
    WinHttpAddRequestHeaders(request.h, req_headers, static_cast<DWORD>(wcslen(req_headers)),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        err = "HTTP HEAD failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX);
    out.status = status;
    if (status >= 400) {
        err = "HTTP " + std::to_string(status);
        return true;
    }

    DWORD length = 0;
    DWORD length_size = sizeof(length);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &length, &length_size, WINHTTP_NO_HEADER_INDEX);
    out.length = length;
    QueryHeaderString(request.h, WINHTTP_QUERY_ETAG, out.etag);
    QueryHeaderString(request.h, WINHTTP_QUERY_LAST_MODIFIED, out.last_modified);
    return true;
}
