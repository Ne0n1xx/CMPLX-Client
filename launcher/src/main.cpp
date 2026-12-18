#include "core.hpp"
#include "ui.hpp"

#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <commctrl.h>
#include <windowsx.h>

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
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_width = 0;
UINT g_height = 0;
AppState g_app;

float DpiScale(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return dpi ? static_cast<float>(dpi) / 96.f : 1.f;
}

void UpdateRounded(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    // A window region gives the site's 2rem (32 px) radius on every Windows
    // version; DWM's own rounding is much smaller.
    const int radius = static_cast<int>(32.f * DpiScale(hwnd));
    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, radius * 2, radius * 2);
    if (rgn) SetWindowRgn(hwnd, rgn, TRUE);
}

bool CreateDevice(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    g_width = static_cast<UINT>(rc.right - rc.left);
    g_height = static_cast<UINT>(rc.bottom - rc.top);
    if (g_width == 0 || g_height == 0) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = g_width;
    sd.BufferDesc.Height = g_height;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    sd.Flags = 0;

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
                                               IM_ARRAYSIZE(levels), D3D11_SDK_VERSION, &sd, &g_swap, &g_device,
                                               &got, &g_context);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels,
                                           IM_ARRAYSIZE(levels), D3D11_SDK_VERSION, &sd, &g_swap, &g_device, &got,
                                           &g_context);
    }
    if (FAILED(hr)) return false;

    ID3D11Texture2D* back = nullptr;
    if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back)
        return false;
    g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
    return g_rtv != nullptr;
}

void CleanupDevice() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    if (g_swap) {
        g_swap->Release();
        g_swap = nullptr;
    }
    if (g_context) {
        g_context->Release();
        g_context = nullptr;
    }
    if (g_device) {
        g_device->Release();
        g_device = nullptr;
    }
}

void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back) {
        g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}

void Resize(UINT w, UINT h) {
    if (!g_device || w == 0 || h == 0) return;
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    g_swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    g_width = w;
    g_height = h;
    CreateRenderTarget();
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
                UpdateRounded(hwnd);
            }
            return 0;
        case WM_DPICHANGED: {
            const float s = static_cast<float>(HIWORD(wParam)) / 96.f;
            RECT rc{};
            GetWindowRect(hwnd, &rc);
            const int w = static_cast<int>(kLogicalW * s);
            const int h = static_cast<int>(kLogicalH * s);
            SetWindowPos(hwnd, nullptr, rc.left, rc.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            UpdateRounded(hwnd);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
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

    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, kClass, kTitle, WS_POPUP, x, y, w, h, nullptr, nullptr, inst,
                             nullptr);
    if (!g_hwnd) return false;

    UpdateRounded(g_hwnd);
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
        const float clear[4] = {11.f / 255.f, 11.f / 255.f, 11.f / 255.f, 1.f};
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_context->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swap->Present(1, 0);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    return 0;
}
