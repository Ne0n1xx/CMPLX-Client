#include "core.hpp"
#include "ui.hpp"

#include <d3d11.h>
#include <commctrl.h>
#include <windowsx.h>

#include <cstring>

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

HWND g_hwnd = nullptr;

namespace {

constexpr wchar_t kClass[] = L"CMPLX_Launcher_Window";
constexpr wchar_t kTitle[] = L"CMPLX";
constexpr float kLogicalW = 530.f;
constexpr float kLogicalH = 470.f;

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
ID3D11Texture2D* g_target = nullptr;
ID3D11Texture2D* g_staging = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_width = 0;
UINT g_height = 0;

HDC g_memdc = nullptr;
HBITMAP g_dib = nullptr;
HGDIOBJ g_old_bmp = nullptr;
void* g_dib_bits = nullptr;

AppState g_app;

float DpiScale(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return dpi ? static_cast<float>(dpi) / 96.f : 1.f;
}

void ReleaseOffscreen() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    if (g_staging) {
        g_staging->Release();
        g_staging = nullptr;
    }
    if (g_target) {
        g_target->Release();
        g_target = nullptr;
    }
    if (g_memdc) {
        if (g_old_bmp) SelectObject(g_memdc, g_old_bmp);
        g_old_bmp = nullptr;
        DeleteDC(g_memdc);
        g_memdc = nullptr;
    }
    if (g_dib) {
        DeleteObject(g_dib);
        g_dib = nullptr;
    }
    g_dib_bits = nullptr;
}

bool CreateOffscreen(UINT w, UINT h) {
    if (!g_device || w == 0 || h == 0) return false;
    ReleaseOffscreen();
    g_width = w;
    g_height = h;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &g_target)) || !g_target) return false;
    if (FAILED(g_device->CreateRenderTargetView(g_target, nullptr, &g_rtv)) || !g_rtv) return false;

    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &g_staging)) || !g_staging) return false;

    // 32-bit top-down DIB with premultiplied alpha for UpdateLayeredWindow.
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(w);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(h);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    g_dib = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &g_dib_bits, nullptr, 0);
    if (!g_dib || !g_dib_bits) return false;
    g_memdc = CreateCompatibleDC(nullptr);
    if (!g_memdc) return false;
    g_old_bmp = SelectObject(g_memdc, g_dib);
    return true;
}

bool CreateDevice(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const UINT w = static_cast<UINT>(rc.right - rc.left);
    const UINT h = static_cast<UINT>(rc.bottom - rc.top);
    if (w == 0 || h == 0) return false;

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, IM_ARRAYSIZE(levels),
                                   D3D11_SDK_VERSION, &g_device, &got, &g_context);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, IM_ARRAYSIZE(levels),
                               D3D11_SDK_VERSION, &g_device, &got, &g_context);
    }
    if (FAILED(hr)) return false;
    return CreateOffscreen(w, h);
}

void CleanupDevice() {
    ReleaseOffscreen();
    if (g_context) {
        g_context->Release();
        g_context = nullptr;
    }
    if (g_device) {
        g_device->Release();
        g_device = nullptr;
    }
}

void Resize(UINT w, UINT h) {
    if (!g_device || w == 0 || h == 0) return;
    CreateOffscreen(w, h);
}

void PresentLayered() {
    if (!g_target || !g_staging || !g_memdc || !g_dib_bits) return;
    g_context->CopyResource(g_staging, g_target);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(g_context->Map(g_staging, 0, D3D11_MAP_READ, 0, &mapped)) || !mapped.pData) return;
    const size_t row_bytes = static_cast<size_t>(g_width) * 4;
    auto* dst = static_cast<unsigned char*>(g_dib_bits);
    for (UINT y = 0; y < g_height; ++y) {
        memcpy(dst + static_cast<size_t>(y) * row_bytes,
               static_cast<const unsigned char*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
               row_bytes);
    }
    g_context->Unmap(g_staging, 0);

    RECT rc{};
    GetWindowRect(g_hwnd, &rc);
    POINT dst_pt{rc.left, rc.top};
    SIZE size{static_cast<LONG>(g_width), static_cast<LONG>(g_height)};
    POINT src_pt{0, 0};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(g_hwnd, screen, &dst_pt, &size, g_memdc, &src_pt, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

void ShowLauncher(HWND hwnd) {
    ShowWindow(hwnd, SW_SHOW);
    ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return true;

    switch (msg) {
        case WM_NCHITTEST: {
            POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &p);
            return UiHitTest(p.x, p.y) ? HTCLIENT : HTCAPTION;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMaxTrackSize = mmi->ptMaxSize = POINT{static_cast<LONG>(kLogicalW * DpiScale(hwnd)),
                                                         static_cast<LONG>(kLogicalH * DpiScale(hwnd))};
            return 0;
        }
        case WM_NCLBUTTONDBLCLK:
            return 0;
        case WM_SYSCOMMAND:
            if ((wParam & 0xFFF0) == SC_MAXIMIZE) return 0;
            break;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                Resize(static_cast<UINT>(rc.right - rc.left), static_cast<UINT>(rc.bottom - rc.top));
            }
            return 0;
        case WM_DPICHANGED: {
            const float s = static_cast<float>(HIWORD(wParam)) / 96.f;
            RECT rc{};
            GetWindowRect(hwnd, &rc);
            const int w = static_cast<int>(kLogicalW * s);
            const int h = static_cast<int>(kLogicalH * s);
            SetWindowPos(hwnd, nullptr, rc.left, rc.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_ERASEBKGND:
        case WM_PAINT:
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool InitWindow(HINSTANCE inst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = kClass;
    if (!RegisterClassExW(&wc)) return false;

    const float s = [] {
        const UINT dpi = GetDpiForSystem();
        return dpi ? static_cast<float>(dpi) / 96.f : 1.f;
    }();
    const int w = static_cast<int>(kLogicalW * s);
    const int h = static_cast<int>(kLogicalH * s);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int x = work.left + ((work.right - work.left) - w) / 2;
    const int y = work.top + ((work.bottom - work.top) - h) / 2;

    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_LAYERED, kClass, kTitle, WS_POPUP, x, y, w, h, nullptr,
                             nullptr, inst, nullptr);
    if (!g_hwnd) return false;
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    return true;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\CMPLX_Launcher_SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kClass, nullptr);
        if (existing) ShowLauncher(existing);
        return 0;
    }

    if (!InitWindow(inst)) return 1;

    g_app.game = DetectGame();
    RefreshGameStatus(g_app);

    if (!CreateDevice(g_hwnd)) {
        MessageBoxW(g_hwnd, L"Не удалось создать D3D11 устройство.", L"CMPLX", MB_ICONERROR);
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    UiInit();
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(0, 0);
    style.WindowBorderSize = 0;
    style.FrameBorderSize = 0;
    style.ItemSpacing = ImVec2(0, 0);
    style.ScrollbarSize = 8.f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.35f, 0.35f, 0.35f, 0.8f);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.5f, 0.5f, 0.5f, 0.9f);

    std::string err;
    EnsureClientInstalled(g_app.settings, false, err);
    ProvisionAcl(err);

    bool running = true;
    ULONGLONG last_status = 0;
    while (running) {
        if (!IsWindowVisible(g_hwnd)) {
            MSG msg{};
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }

        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;

        const ULONGLONG now = GetTickCount64();
        if (now - last_status > 1000) {
            last_status = now;
            RefreshGameStatus(g_app);
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##root", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground |
                         ImGuiWindowFlags_NoDecoration);
        UiDraw(g_app);
        ImGui::End();

        ImGui::Render();
        const float clear[4] = {0.f, 0.f, 0.f, 0.f};
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_context->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        PresentLayered();
        Sleep(16);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    return 0;
}