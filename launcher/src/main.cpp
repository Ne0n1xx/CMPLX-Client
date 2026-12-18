#include "core.hpp"
#include "ui.hpp"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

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

// Backdrop blur used while the launcher updates itself.
ID3D11ShaderResourceView* g_target_srv = nullptr;
ID3D11Texture2D* g_blur_tex[2] = {nullptr, nullptr};
ID3D11RenderTargetView* g_blur_rtv[2] = {nullptr, nullptr};
ID3D11ShaderResourceView* g_blur_srv[2] = {nullptr, nullptr};
ID3D11VertexShader* g_blur_vs = nullptr;
ID3D11PixelShader* g_blur_ps = nullptr;
ID3D11PixelShader* g_copy_ps = nullptr;
ID3D11PixelShader* g_copy_mask_ps = nullptr;
ID3D11Buffer* g_blur_cb = nullptr;
ID3D11Buffer* g_mask_cb = nullptr;
ID3D11SamplerState* g_blur_sampler = nullptr;
UINT g_blur_w = 0;
UINT g_blur_h = 0;
bool g_blur_ready = false;

AppState g_app;

// Window fade (fade in on open/restore, fade out on close/minimize).
float g_alpha = 0.f;
float g_alpha_target = 0.f;
float g_fade_from = 0.f;
float g_fade_ms = 300.f;
double g_fade_start = 0.0;

// High-resolution clock: GetTickCount64 only ticks every ~16 ms, which turns a
// 180 ms animation into a handful of visible steps.
double NowMs() {
    static LARGE_INTEGER freq{};
    static bool ready = false;
    if (!ready) {
        QueryPerformanceFrequency(&freq);
        ready = true;
    }
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

// Vertical drift (logical px) so minimize reads differently from close:
// minimizing sinks a little, closing just dissolves, restoring rises back.
float g_slide = 0.f;
float g_slide_from = 0.f;
float g_slide_target = 0.f;
constexpr float kMinimizeSlide = 56.f;
POINT g_base_pos{0, 0};
enum class PendingAction { None, Close, Minimize };
PendingAction g_pending = PendingAction::None;

void FadeTo(float target, float duration_ms, float slide_target = 0.f) {
    g_fade_from = g_alpha;
    g_slide_from = g_slide;
    g_alpha_target = target;
    g_slide_target = slide_target;
    g_fade_ms = duration_ms > 1.f ? duration_ms : 1.f;
    g_fade_start = NowMs();
}

void StepFade() {
    if (g_fade_start == 0.0) return;
    const float t = std::clamp(static_cast<float>((NowMs() - g_fade_start) / g_fade_ms), 0.f, 1.f);
    // Smootherstep (6t^5 - 15t^4 + 10t^3): zero velocity and zero acceleration
    // at both ends, so nothing visibly starts or stops.
    const float ease = t * t * t * (t * (t * 6.f - 15.f) + 10.f);
    g_alpha = g_fade_from + (g_alpha_target - g_fade_from) * ease;
    g_slide = g_slide_from + (g_slide_target - g_slide_from) * ease;
}

float DpiScale(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return dpi ? static_cast<float>(dpi) / 96.f : 1.f;
}

void ReleaseOffscreen() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    if (g_target_srv) {
        g_target_srv->Release();
        g_target_srv = nullptr;
    }
    for (int i = 0; i < 2; ++i) {
        if (g_blur_srv[i]) {
            g_blur_srv[i]->Release();
            g_blur_srv[i] = nullptr;
        }
        if (g_blur_rtv[i]) {
            g_blur_rtv[i]->Release();
            g_blur_rtv[i] = nullptr;
        }
        if (g_blur_tex[i]) {
            g_blur_tex[i]->Release();
            g_blur_tex[i] = nullptr;
        }
    }
    g_blur_w = g_blur_h = 0;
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
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &g_target)) || !g_target) return false;
    if (FAILED(g_device->CreateRenderTargetView(g_target, nullptr, &g_rtv)) || !g_rtv) return false;
    if (FAILED(g_device->CreateShaderResourceView(g_target, nullptr, &g_target_srv)) || !g_target_srv)
        return false;

    // Half-resolution ping-pong targets for the separable blur.
    g_blur_w = w > 2 ? w / 2 : 1;
    g_blur_h = h > 2 ? h / 2 : 1;
    D3D11_TEXTURE2D_DESC bdesc = desc;
    bdesc.Width = g_blur_w;
    bdesc.Height = g_blur_h;
    for (int i = 0; i < 2; ++i) {
        if (FAILED(g_device->CreateTexture2D(&bdesc, nullptr, &g_blur_tex[i])) || !g_blur_tex[i]) return false;
        if (FAILED(g_device->CreateRenderTargetView(g_blur_tex[i], nullptr, &g_blur_rtv[i])) || !g_blur_rtv[i])
            return false;
        if (FAILED(g_device->CreateShaderResourceView(g_blur_tex[i], nullptr, &g_blur_srv[i])) ||
            !g_blur_srv[i])
            return false;
    }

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

const char kBlurHlsl[] = R"HLSL(
Texture2D src : register(t0);
SamplerState samp : register(s0);
cbuffer Params : register(b0) { float4 g_params; };
cbuffer Mask : register(b1) { float4 g_mask; };

struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.uv = p;
    o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float4 PSBlur(VSOut i) : SV_TARGET {
    float2 off = g_params.xy * g_params.zw;
    float4 c = src.Sample(samp, i.uv) * 0.2270270;
    c += src.Sample(samp, i.uv + off) * 0.1945946;
    c += src.Sample(samp, i.uv - off) * 0.1945946;
    c += src.Sample(samp, i.uv + off * 2.0) * 0.1216216;
    c += src.Sample(samp, i.uv - off * 2.0) * 0.1216216;
    c += src.Sample(samp, i.uv + off * 3.0) * 0.0540540;
    c += src.Sample(samp, i.uv - off * 3.0) * 0.0540540;
    c += src.Sample(samp, i.uv + off * 4.0) * 0.0162162;
    c += src.Sample(samp, i.uv - off * 4.0) * 0.0162162;
    return c;
}

float4 PSCopy(VSOut i) : SV_TARGET { return src.Sample(samp, i.uv); }

// Copies the blurred frame back, keeping the launcher's rounded card shape:
// everything outside the rounded rectangle becomes fully transparent.
float4 PSCopyMask(VSOut i) : SV_TARGET {
    float2 half_size = g_mask.xy * 0.5;
    float radius = g_mask.z;
    float2 q = abs(i.uv * g_mask.xy - half_size) - (half_size - radius);
    float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
    float cover = saturate(0.5 - dist);

    float4 c = src.Sample(samp, i.uv);
    c.rgb *= cover;
    c.a *= cover;
    return c;
}
)HLSL";

bool CompileBlur(const char* entry, const char* target, ID3DBlob** out) {
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(kBlurHlsl, strlen(kBlurHlsl), "cmplx_blur", nullptr, nullptr, entry, target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
    if (FAILED(hr)) {
        if (errors) {
            AppendLog("blur: %s failed: %s", entry, static_cast<const char*>(errors->GetBufferPointer()));
            errors->Release();
        }
        return false;
    }
    if (errors) errors->Release();
    return true;
}

bool CreateBlurPipeline() {
    if (g_blur_ready) return true;
    if (!g_device) return false;

    ID3DBlob* vs_code = nullptr;
    ID3DBlob* ps_code = nullptr;
    ID3DBlob* copy_code = nullptr;
    ID3DBlob* mask_code = nullptr;
    const bool compiled = CompileBlur("VSMain", "vs_4_0", &vs_code) &&
                          CompileBlur("PSBlur", "ps_4_0", &ps_code) &&
                          CompileBlur("PSCopy", "ps_4_0", &copy_code) &&
                          CompileBlur("PSCopyMask", "ps_4_0", &mask_code);

    bool ok = compiled;
    if (ok) {
        ok = SUCCEEDED(g_device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(),
                                                    nullptr, &g_blur_vs)) &&
             SUCCEEDED(g_device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(),
                                                   nullptr, &g_blur_ps)) &&
             SUCCEEDED(g_device->CreatePixelShader(copy_code->GetBufferPointer(), copy_code->GetBufferSize(),
                                                   nullptr, &g_copy_ps)) &&
             SUCCEEDED(g_device->CreatePixelShader(mask_code->GetBufferPointer(), mask_code->GetBufferSize(),
                                                   nullptr, &g_copy_mask_ps));
    }
    if (vs_code) vs_code->Release();
    if (ps_code) ps_code->Release();
    if (copy_code) copy_code->Release();
    if (mask_code) mask_code->Release();
    if (!ok) return false;

    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = 16;
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(g_device->CreateBuffer(&cb, nullptr, &g_blur_cb)) || !g_blur_cb) return false;
    if (FAILED(g_device->CreateBuffer(&cb, nullptr, &g_mask_cb)) || !g_mask_cb) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(g_device->CreateSamplerState(&sd, &g_blur_sampler)) || !g_blur_sampler) return false;

    g_blur_ready = true;
    return true;
}

void BlurPass(ID3D11ShaderResourceView* srv, ID3D11RenderTargetView* rtv, UINT w, UINT h, ID3D11PixelShader* ps,
              float texel_x, float texel_y, float dir_x, float dir_y) {
    D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(w), static_cast<float>(h), 0.f, 1.f};
    g_context->RSSetViewports(1, &vp);
    g_context->OMSetRenderTargets(1, &rtv, nullptr);

    const float params[4] = {texel_x, texel_y, dir_x, dir_y};
    g_context->UpdateSubresource(g_blur_cb, 0, nullptr, params, 0, 0);

    g_context->IASetInputLayout(nullptr);
    g_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_context->VSSetShader(g_blur_vs, nullptr, 0);
    g_context->PSSetShader(ps, nullptr, 0);
    g_context->PSSetConstantBuffers(0, 1, &g_blur_cb);
    g_context->PSSetShaderResources(0, 1, &srv);
    g_context->PSSetSamplers(0, 1, &g_blur_sampler);
    g_context->Draw(3, 0);
}

// Blurs the whole frame, then copies the result back into the main target.
void RenderBackdropBlur() {
    if (!g_blur_ready || !g_target_srv || !g_rtv || g_blur_w == 0 || g_blur_h == 0) return;
    const float sx = 1.f / static_cast<float>(g_width);
    const float sy = 1.f / static_cast<float>(g_height);
    const float bx = 1.f / static_cast<float>(g_blur_w);
    const float by = 1.f / static_cast<float>(g_blur_h);
    const float strength = 2.3f;

    // Two H/V rounds give a soft, even frost instead of a visible 9-tap ripple.
    for (int round = 0; round < 2; ++round) {
        ID3D11ShaderResourceView* input = (round == 0) ? g_target_srv : g_blur_srv[1];
        const float ix = (round == 0) ? sx : bx;
        const float iy = (round == 0) ? sy : by;
        BlurPass(input, g_blur_rtv[0], g_blur_w, g_blur_h, g_blur_ps, ix, iy, strength, 0.f);
        BlurPass(g_blur_srv[0], g_blur_rtv[1], g_blur_w, g_blur_h, g_blur_ps, bx, by, 0.f, strength);
    }
    // Final copy keeps the rounded card silhouette instead of a square frame.
    const float radius = 32.f * (static_cast<float>(g_height) / 470.f);
    D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(g_width), static_cast<float>(g_height), 0.f, 1.f};
    g_context->RSSetViewports(1, &vp);
    g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
    const float mask[4] = {static_cast<float>(g_width), static_cast<float>(g_height), radius, 0.f};
    g_context->UpdateSubresource(g_mask_cb, 0, nullptr, mask, 0, 0);
    g_context->IASetInputLayout(nullptr);
    g_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_context->VSSetShader(g_blur_vs, nullptr, 0);
    g_context->PSSetShader(g_copy_mask_ps, nullptr, 0);
    g_context->PSSetConstantBuffers(0, 1, &g_blur_cb);
    g_context->PSSetConstantBuffers(1, 1, &g_mask_cb);
    g_context->PSSetShaderResources(0, 1, &g_blur_srv[1]);
    g_context->PSSetSamplers(0, 1, &g_blur_sampler);
    g_context->Draw(3, 0);

    ID3D11ShaderResourceView* none = nullptr;
    g_context->PSSetShaderResources(0, 1, &none);
}

void CleanupDevice() {
    ReleaseOffscreen();
    if (g_blur_vs) { g_blur_vs->Release(); g_blur_vs = nullptr; }
    if (g_blur_ps) { g_blur_ps->Release(); g_blur_ps = nullptr; }
    if (g_copy_ps) { g_copy_ps->Release(); g_copy_ps = nullptr; }
    if (g_copy_mask_ps) { g_copy_mask_ps->Release(); g_copy_mask_ps = nullptr; }
    if (g_blur_cb) { g_blur_cb->Release(); g_blur_cb = nullptr; }
    if (g_mask_cb) { g_mask_cb->Release(); g_mask_cb = nullptr; }
    if (g_blur_sampler) { g_blur_sampler->Release(); g_blur_sampler = nullptr; }
    g_blur_ready = false;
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

    POINT dst_pt{g_base_pos.x, g_base_pos.y + static_cast<int>(std::lround(g_slide * DpiScale(g_hwnd)))};
    SIZE size{static_cast<LONG>(g_width), static_cast<LONG>(g_height)};
    POINT src_pt{0, 0};
    const BYTE constant = static_cast<BYTE>(std::lround(std::clamp(g_alpha, 0.f, 1.f) * 255.f));
    BLENDFUNCTION blend{AC_SRC_OVER, 0, constant, AC_SRC_ALPHA};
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
        case WM_SYSCOMMAND: {
            const WPARAM cmd = wParam & 0xFFF0;
            if (cmd == SC_MAXIMIZE) return 0;
            if (cmd == SC_MINIMIZE) {
                if (g_pending == PendingAction::None) g_pending = PendingAction::Minimize;
                FadeTo(0.f, 150.f, kMinimizeSlide);
                return 0;
            }
            if (cmd == SC_RESTORE) {
                g_alpha = 0.f;
                g_slide = kMinimizeSlide;
                g_pending = PendingAction::None;
                FadeTo(1.f, 220.f, 0.f);
            }
            break;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) != WA_INACTIVE && !IsIconic(hwnd) && g_alpha_target <= 0.f &&
                g_pending == PendingAction::None) {
                g_alpha = 0.f;
                g_slide = kMinimizeSlide;
                FadeTo(1.f, 220.f, 0.f);
            }
            break;
        case WM_WINDOWPOSCHANGED: {
            // Our own presents move the window to base + slide; anything else is
            // the user dragging it, so the base position follows.
            const auto* wp = reinterpret_cast<const WINDOWPOS*>(lParam);
            if (wp && !(wp->flags & SWP_NOMOVE)) {
                const int slide_px = static_cast<int>(std::lround(g_slide * DpiScale(hwnd)));
                if (std::abs(wp->x - g_base_pos.x) > 2 || std::abs(wp->y - (g_base_pos.y + slide_px)) > 2) {
                    g_base_pos.x = wp->x;
                    g_base_pos.y = wp->y - slide_px;
                }
            }
            break;
        }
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
            if (g_alpha <= 0.01f) {
                DestroyWindow(hwnd);
            } else {
                g_pending = PendingAction::Close;
                FadeTo(0.f, 220.f);
            }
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
    g_base_pos = POINT{x, y};
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    // Cold start: the window rises a little while it fades in (close keeps
    // dissolving in place, minimize sinks much further, so all three differ).
    g_alpha = 0.f;
    g_slide = 18.f;
    FadeTo(1.f, 380.f, 0.f);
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
    style.AntiAliasedLines = true;
    style.AntiAliasedFill = true;
    style.CircleTessellationMaxError = 0.10f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.35f, 0.35f, 0.35f, 0.8f);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.5f, 0.5f, 0.5f, 0.9f);

    std::string err;
    EnsureClientInstalled(g_app.settings, false, err);
    ProvisionAcl(err);
    CleanupOldLauncher();
    CreateBlurPipeline();
    CheckLauncherUpdate(g_app);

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

        // A finished launcher update asks for a quiet restart.
        if (g_app.launcher_restarting.load() && g_pending == PendingAction::None) {
            g_pending = PendingAction::Close;
            FadeTo(0.f, 180.f);
        }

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

        // While the launcher updates itself: blur the whole frame, then draw
        // the spinner overlay on top of the blurred image.
        if (g_app.launcher_update_downloading.load()) {
            RenderBackdropBlur();
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            UiDrawUpdateOverlay(g_app);
            ImGui::Render();
            g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }
        PresentLayered();

        StepFade();
        // Run the deferred close/minimize once fully transparent.
        if (g_alpha <= 0.001f && g_alpha_target <= 0.f && g_pending != PendingAction::None) {
            const PendingAction action = g_pending;
            g_pending = PendingAction::None;
            if (action == PendingAction::Close) {
                running = false;
                const bool restart = g_app.launcher_restarting.load();
                DestroyWindow(g_hwnd);
                if (restart) {
                    // Release the single-instance mutex so the fresh build starts,
                    // then launch it from the (already replaced) executable path.
                    if (mutex) {
                        CloseHandle(mutex);
                        mutex = nullptr;
                    }
                    wchar_t exe[MAX_PATH * 4]{};
                    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(ARRAYSIZE(exe)));
                    std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
                    STARTUPINFOW si{};
                    si.cb = sizeof(si);
                    PROCESS_INFORMATION pi{};
                    if (CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                        CloseHandle(pi.hThread);
                        CloseHandle(pi.hProcess);
                    }
                }
                break;
            }
            if (action == PendingAction::Minimize) {
                ShowWindow(g_hwnd, SW_MINIMIZE);
            }
        }
        const bool animating = (NowMs() - g_fade_start) < static_cast<double>(g_fade_ms) + 24.0;
        Sleep(animating ? 4 : 16);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    return 0;
}