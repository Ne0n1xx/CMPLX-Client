#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern HWND g_hwnd;

namespace {

constexpr float kW = 530.f;
constexpr float kH = 470.f;
constexpr float kPad = 28.f;
constexpr float kContentH = 386.f;
constexpr float kFooterY = kContentH;
constexpr float kFooterPad = 20.f;
constexpr float kFooterButtonH = 52.f;
constexpr float kFooterGap = 12.f;
constexpr float kRadius = 32.f;

// Site palette (cmplx-site/app/globals.css).
const ImU32 kCard = IM_COL32(21, 20, 25, 255);        // #151419
const ImU32 kBorder = IM_COL32(37, 35, 43, 255);      // #25232b
const ImU32 kForeground = IM_COL32(238, 234, 246, 255);
const ImU32 kMuted = IM_COL32(144, 141, 155, 255);    // #908d9b
const ImU32 kPrimary = IM_COL32(201, 184, 236, 255);  // #c9b8ec
const ImU32 kPrimaryFg = IM_COL32(11, 11, 13, 255);   // #0b0b0d
const ImU32 kAccent = IM_COL32(130, 102, 207, 255);   // #8266cf
const ImU32 kWarn = IM_COL32(224, 168, 96, 255);

ImFont* g_display_m = nullptr;
ImFont* g_display_b = nullptr;
ImFont* g_display_xb = nullptr;
ImFont* g_body_m = nullptr;
ImFont* g_body_b = nullptr;
ImFont* g_version = nullptr;
float g_scale = 1.f;
float g_toggle_anim = -1.f;
bool g_last_switch = false;
std::vector<ImVec4> g_version_buttons;
ImVec4 g_update_button{0.f, 0.f, 0.f, 0.f};
ImVector<ImWchar> g_big_ranges;
ImVector<ImWchar> g_version_ranges;
bool g_input_locked = false;

// Flip-In-X state for the big title (1.20.81 / Bedrock).
double g_title_anim_start = 0.0;
bool g_title_anim_primed = false;

const char* kClientVersion = "1.20.81";
constexpr float kTitleAnimSeconds = 0.45f;

float S(float v) { return v * g_scale; }
ImVec2 P(float x, float y) { return ImVec2(x * g_scale, y * g_scale); }

ImU32 Mix(ImU32 a, ImU32 b, float t) {
    const ImVec4 ca = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 cb = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(
        ImVec4(ca.x + (cb.x - ca.x) * t, ca.y + (cb.y - ca.y) * t, ca.z + (cb.z - ca.z) * t,
               ca.w + (cb.w - ca.w) * t));
}

ImU32 WithAlpha(ImU32 c, float a) {
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
    v.w = a;
    return ImGui::ColorConvertFloat4ToU32(v);
}

void Text(ImDrawList* dl, ImFont* font, float px, ImVec2 pos, ImU32 color, const std::string& text) {
    if (!font || text.empty()) return;
    dl->AddText(font, S(px), pos, color, text.c_str());
}

ImVec2 TextSize(ImFont* font, float px, const std::string& text) {
    if (!font || text.empty()) return ImVec2(0, 0);
    return font->CalcTextSizeA(S(px), FLT_MAX, 0.f, text.c_str());
}

float EaseOutCubic(float t) {
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

// Flip-In-X from Canvas: the glyphs are squashed vertically to nothing around
// their center line and unfold while fading in.
void TextFlipInX(ImDrawList* dl, ImFont* font, float px, ImVec2 pos, ImU32 color, const std::string& text,
                 float t) {
    if (!font || text.empty()) return;
    const float p = std::clamp(t, 0.f, 1.f);
    if (p <= 0.001f) return;
    const int first = dl->VtxBuffer.Size;
    dl->AddText(font, S(px), pos, color, text.c_str());
    const int last = dl->VtxBuffer.Size;
    const float sy = std::max(0.02f, EaseOutCubic(p));
    const float alpha = std::clamp(p * 1.7f, 0.f, 1.f);
    const ImVec2 size = font->CalcTextSizeA(S(px), FLT_MAX, 0.f, text.c_str());
    const float cy = pos.y + size.y * 0.5f;
    for (int i = first; i < last; ++i) {
        ImDrawVert& v = dl->VtxBuffer[i];
        v.pos.y = cy + (v.pos.y - cy) * sy;
        const ImU32 c = v.col;
        const ImU32 a = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
        v.col = (c & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
    }
}

std::string Ellipsize(ImFont* font, float px, const std::string& text, float max_w) {
    if (!font || TextSize(font, px, text).x <= max_w) return text;
    std::string out = text;
    const char* dots = "...";
    while (!out.empty()) {
        out.pop_back();
        if (TextSize(font, px, out + dots).x <= max_w) return out + dots;
    }
    return dots;
}

// The site's labels use tracking-[0.2em]. ImGui has no letter spacing, so draw
// one UTF-8 codepoint at a time.
void TextSpaced(ImDrawList* dl, ImFont* font, float px, ImVec2 pos, ImU32 color, const std::string& text,
                float tracking) {
    if (!font) return;
    float x = pos.x;
    const float size = S(px);
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        int len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > text.size()) len = 1;
        const std::string glyph = text.substr(i, len);
        dl->AddText(font, size, ImVec2(x, pos.y), color, glyph.c_str());
        x += font->CalcTextSizeA(size, FLT_MAX, 0.f, glyph.c_str()).x + S(tracking);
        i += len;
    }
}

void WindowControls() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 close_c = P(kW - 28.f, 28.f);
    const ImVec2 min_c = P(kW - 56.f, 28.f);

    ImGui::SetCursorScreenPos(ImVec2(close_c.x - S(14.f), close_c.y - S(14.f)));
    ImGui::InvisibleButton("##close", ImVec2(S(28.f), S(28.f)));
    const bool close_hov = ImGui::IsItemHovered();
    if (!g_input_locked && ImGui::IsItemClicked()) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);

    ImGui::SetCursorScreenPos(ImVec2(min_c.x - S(14.f), min_c.y - S(14.f)));
    ImGui::InvisibleButton("##min", ImVec2(S(28.f), S(28.f)));
    const bool min_hov = ImGui::IsItemHovered();
    if (!g_input_locked && ImGui::IsItemClicked()) PostMessageW(g_hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);

    const ImU32 cc = close_hov ? kForeground : kMuted;
    const ImU32 mc = min_hov ? kForeground : kMuted;
    const float xr = S(6.f);
    dl->AddLine(ImVec2(close_c.x - xr, close_c.y - xr), ImVec2(close_c.x + xr, close_c.y + xr), cc, S(1.5f));
    dl->AddLine(ImVec2(close_c.x - xr, close_c.y + xr), ImVec2(close_c.x + xr, close_c.y - xr), cc, S(1.5f));
    dl->AddLine(ImVec2(min_c.x - S(7.f), min_c.y), ImVec2(min_c.x + S(7.f), min_c.y), mc, S(1.5f));
}

struct ButtonStyle {
    ImU32 fill;
    ImU32 text;
    bool bold = false;
    bool disabled = false;
    bool accent = false;
    bool progress = false;
    float progress_t = 0.f;
};

// Solid folder silhouette (Font Awesome "folder" from folder.svg), filled with
// the same colour as the button label.
void DrawFolderIcon(ImDrawList* dl, ImVec2 at, float size, ImU32 color) {
    const float r = size * 0.16f;
    dl->AddRectFilled(ImVec2(at.x + size * 0.05f, at.y), ImVec2(at.x + size * 0.60f, at.y + size * 0.38f), color,
                      r, ImDrawFlags_RoundCornersTop);
    dl->AddRectFilled(ImVec2(at.x, at.y + size * 0.20f), ImVec2(at.x + size, at.y + size), color, r);
}

bool FooterButton(const char* id, ImVec2 a, ImVec2 b, const std::string& label, const ButtonStyle& st,
                  bool icon_folder = false) {
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y));
    const bool hovered = ImGui::IsItemHovered() && !st.disabled;
    const bool clicked = !st.disabled && !g_input_locked && ImGui::IsItemClicked();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = b.y - a.y;
    const float rounding = S(16.f);
    ImU32 fill = st.fill;
    if (!st.disabled && hovered) fill = Mix(fill, IM_COL32_WHITE, 0.06f);
    if (st.disabled) {
        fill = st.accent ? Mix(kCard, kPrimary, 0.38f) : Mix(kCard, kForeground, 0.06f);
    }
    dl->AddRectFilled(a, b, fill, rounding);

    if (st.progress && st.progress_t > 0.f) {
        const float w = (b.x - a.x) * std::clamp(st.progress_t, 0.f, 1.f);
        dl->PushClipRect(a, b, true);
        dl->AddRectFilled(a, ImVec2(a.x + w, b.y), Mix(kPrimary, kAccent, 0.55f), rounding);
        dl->PopClipRect();
    }

    ImFont* font = g_body_b;
    const float fs = 17.f;
    const ImVec2 ts = TextSize(font, fs, label);
    const float isz = S(17.f);
    const float icon_gap = S(9.f);
    const float group_w = ts.x + (icon_folder ? isz + icon_gap : 0.f);
    float x = a.x + ((b.x - a.x) - group_w) * 0.5f;
    const float y = a.y + (h - ts.y) * 0.5f;
    if (icon_folder) {
        const ImVec2 ic(x, a.y + (h - isz) * 0.5f);
        DrawFolderIcon(dl, ic, isz, st.disabled ? kMuted : st.text);
        x += isz + icon_gap;
    }
    const ImU32 text_col = st.disabled ? (st.accent ? Mix(kPrimaryFg, kCard, 0.35f) : Mix(kMuted, kCard, 0.18f)) : st.text;
    Text(dl, font, fs, ImVec2(x, y), text_col, label);
    return clicked;
}

bool VersionPill(const char* id, ImVec2 a, ImVec2 b, const std::string& label, bool installed,
                 bool enabled) {
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y));
    const bool hovered = enabled && ImGui::IsItemHovered();
    const bool clicked = enabled && !installed && !g_input_locked && ImGui::IsItemClicked();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = b.y - a.y;
    const float rounding = h * 0.5f;

    ImU32 fill;
    ImU32 border;
    ImU32 text_col;
    if (installed) {
        fill = hovered ? Mix(kPrimary, IM_COL32_WHITE, 0.08f) : kPrimary;
        border = fill;
        text_col = kPrimaryFg;
    } else {
        fill = hovered ? Mix(kCard, kPrimary, 0.24f) : Mix(kCard, kPrimary, 0.10f);
        border = hovered ? kPrimary : Mix(kPrimary, kCard, 0.55f);
        text_col = hovered ? kForeground : kPrimary;
        if (!enabled) {
            fill = Mix(kCard, kForeground, 0.04f);
            border = kBorder;
            text_col = Mix(kMuted, kCard, 0.25f);
        }
    }
    dl->AddRectFilled(a, b, fill, rounding);
    if (!installed) dl->AddRect(a, b, border, rounding, 0, S(1.f));

    const float fs = 12.f;
    const ImVec2 ts = TextSize(g_display_m, fs, label);
    const float check = S(10.f);
    const float total = (installed ? check + S(7.f) : 0.f) + ts.x;
    const float x = a.x + ((b.x - a.x) - total) * 0.5f;
    const float cy = a.y + h * 0.5f;
    if (installed) {
        dl->AddLine(ImVec2(x, cy), ImVec2(x + check * 0.36f, cy + check * 0.55f), kPrimaryFg, S(1.5f));
        dl->AddLine(ImVec2(x + check * 0.36f, cy + check * 0.55f), ImVec2(x + check, cy - check * 0.45f),
                    kPrimaryFg, S(1.5f));
    }
    Text(dl, g_display_m, fs, ImVec2(x + (installed ? check + S(7.f) : 0.f), cy - ts.y * 0.5f), text_col, label);
    return clicked;
}
void DashedPill(ImDrawList* dl, ImVec2 a, ImVec2 b, const std::string& label, const std::string& value) {
    const float h = b.y - a.y;
    const float r = h * 0.5f;
    ImU32 col = kBorder;
    const float dash = S(5.f), gap = S(4.f);
    auto hline = [&](float x1, float x2, float y) {
        for (float x = x1; x < x2; x += dash + gap) {
            dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + dash, x2), y), col, S(1.f));
        }
    };
    auto vline = [&](float y1, float y2, float x) {
        for (float y = y1; y < y2; y += dash + gap) {
            dl->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + dash, y2)), col, S(1.f));
        }
    };
    hline(a.x + r, b.x - r, a.y);
    hline(a.x + r, b.x - r, b.y);
    vline(a.y + r, b.y - r, a.x);
    vline(a.y + r, b.y - r, b.x);
    // solid corner arcs
    dl->PathArcTo(ImVec2(a.x + r, a.y + r), r, 3.14159265f, 4.71238898f, 10);
    dl->PathStroke(col, 0, S(1.f));
    dl->PathArcTo(ImVec2(b.x - r, a.y + r), r, 4.71238898f, 6.28318531f, 10);
    dl->PathStroke(col, 0, S(1.f));
    dl->PathArcTo(ImVec2(b.x - r, b.y - r), r, 0.f, 1.57079633f, 10);
    dl->PathStroke(col, 0, S(1.f));
    dl->PathArcTo(ImVec2(a.x + r, b.y - r), r, 1.57079633f, 3.14159265f, 10);
    dl->PathStroke(col, 0, S(1.f));

    const float fs = 12.f;
    const ImVec2 t1 = TextSize(g_body_m, fs, label);
    const ImVec2 t2 = TextSize(g_body_m, fs, value);
    const float x = a.x + S(12.f);
    const float y = a.y + (h - t1.y) * 0.5f;
    Text(dl, g_body_m, fs, ImVec2(x, y), kMuted, label);
    Text(dl, g_body_m, fs, ImVec2(x + t1.x, y), kForeground, value);
    (void)t2;
}

bool VsyncToggle(bool on) {
    const float w = S(44.f), h = S(24.f);
    const ImVec2 a = P(kW - kPad - 44.f, kContentH - 40.f);
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##vsync", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const float target = on ? 1.f : 0.f;
    if (g_toggle_anim < 0.f) g_toggle_anim = target;
    g_toggle_anim += (target - g_toggle_anim) * std::min(1.f, ImGui::GetIO().DeltaTime * 14.f);

    if (g_toggle_anim > 0.02f) {
        const ImU32 glow = WithAlpha(kPrimary, 0.14f * g_toggle_anim);
        dl->AddRectFilled(ImVec2(a.x - S(3.f), a.y - S(3.f)), ImVec2(a.x + w + S(3.f), a.y + h + S(3.f)), glow,
                          (h + S(6.f)) * 0.5f);
    }
    const ImU32 track = Mix(Mix(kCard, kForeground, 0.10f), kPrimary, g_toggle_anim);
    dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), track, h * 0.5f);
    const float kr = S(8.f);
    const float cx = a.x + S(12.f) + (w - S(24.f)) * g_toggle_anim;
    const ImU32 knob = Mix(kMuted, kPrimaryFg, g_toggle_anim);
    dl->AddCircleFilled(ImVec2(cx, a.y + h * 0.5f), kr, knob, 20);
    (void)hovered;
    return clicked && !g_input_locked;
}

void DrawShell(AppState& app, bool main_view, float title_t) {
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(ImVec2(0, 0), P(kW, kH), kCard, S(kRadius));

    // Lavender plate: polygon(0 0, 62% 0, 82% 56%, 34% 56%, 16% 100%, 0 100%).
    // Edges are inset by 1px so the card outline sits on top cleanly and no
    // background leaks past it. The top-left corner follows the card's rounded
    // edge, otherwise the square polygon would cover the transparent corner.
    const float inset = 1.f;
    const float r = kRadius - inset;
    std::vector<ImVec2> poly;
    poly.reserve(32);
    poly.push_back(P(kRadius, inset));
    poly.push_back(P(kW * 0.62f, inset));
    poly.push_back(P(kW * 0.82f, kContentH * 0.56f));
    poly.push_back(P(kW * 0.34f, kContentH * 0.56f));
    poly.push_back(P(kW * 0.16f, kContentH));
    poly.push_back(P(inset, kContentH));
    poly.push_back(P(inset, kRadius));
    for (int i = 1; i <= 24; ++i) {
        const float a = 3.14159265f + (1.57079633f * static_cast<float>(i) / 24.f);
        poly.push_back(P(kRadius + std::cos(a) * r, kRadius + std::sin(a) * r));
    }
    dl->AddConcavePolyFilled(poly.data(), static_cast<int>(poly.size()), kPrimary);

    TextSpaced(dl, g_display_b, 11.5f, P(kPad, 24.f), Mix(kPrimaryFg, kPrimary, 0.30f),
               main_view ? "ВЕРСИЯ КЛИЕНТА" : "ВЫБОР ВЕРСИИ", 2.0f);

    const std::string big = main_view ? kClientVersion : "Bedrock";
    TextFlipInX(dl, g_display_xb, 70.f, P(kPad, 120.f), kPrimaryFg, big, title_t);

    if (!main_view) {
        // Launcher version, bottom-left inside the lavender plate: same colour
        // and typeface as the "Bedrock" title, still small next to it.
        const float vx = kPad - 4.f;
        Text(dl, g_version, 22.f, P(vx, kContentH - 36.f), kPrimaryFg, "v");
        const float vw = TextSize(g_version, 22.f, "v").x / g_scale;
        Text(dl, g_version, 22.f, P(vx + vw + 2.5f, kContentH - 36.f), kPrimaryFg, CMPLX_LAUNCHER_VERSION);
    }

    // footer separator
    dl->AddLine(P(0.f, kFooterY), P(kW, kFooterY), kBorder, S(1.f));
}

void DrawMain(AppState& app) {
    ImDrawList* dl = ImGui::GetWindowDrawList();

    bool vsync_found = false, vsync_on = false;
    ReadVsync(vsync_found, vsync_on);

    // status / version warning, left side above the footer
    std::string status;
    double status_until = 0.0;
    {
        std::lock_guard<std::mutex> lock(app.mu);
        status = app.status;
        status_until = app.status_until;
    }
    std::string note;
    ImU32 note_col = Mix(kPrimaryFg, kPrimary, 0.05f);
    if (!app.launching.load() && !status.empty() && app.now < status_until) {
        note = status;
    }
    if (!note.empty()) {
        Text(dl, g_body_b, 11.5f, P(kPad, 208.f), note_col,
             Ellipsize(g_body_b, 11.5f, note, S(kW - kPad * 2.f)));
    }

    // VSync row
    const float vfs = 11.f;
    const std::string vlabel = "Minecraft VSync";
    const ImVec2 vts = TextSize(g_display_m, vfs, vlabel);
    const float toggle_x = kW - kPad - 44.f;
    Text(dl, g_display_m, vfs, P(toggle_x - 12.f, kContentH - 40.f + 7.f) - ImVec2(vts.x, 0.f), kMuted, vlabel);
    if (VsyncToggle(vsync_on)) {
        std::string err;
        if (!SetVsync(!vsync_on, err)) AppendLog("vsync: %s", err.c_str());
    }

    // footer buttons
    const float content_w = kW - kFooterPad * 2.f;
    const float switch_w = (content_w - kFooterGap) / 2.4f;
    const float launch_w = switch_w * 1.4f;
    const float by = kFooterY + (kH - kFooterY - kFooterButtonH) * 0.5f;
    const ImVec2 sa = P(kFooterPad, by);
    const ImVec2 sb = P(kFooterPad + switch_w, by + kFooterButtonH);
    const ImVec2 la = P(kFooterPad + switch_w + kFooterGap, by);
    const ImVec2 lb = P(kFooterPad + switch_w + kFooterGap + launch_w, by + kFooterButtonH);

    const bool busy = app.launching.load();
    const bool can_launch = (app.game.installed && app.game.supported) || app.injected.load();

    ButtonStyle ss;
    ss.fill = Mix(kCard, kForeground, 0.06f);
    ss.text = kMuted;
    ss.disabled = busy;
    if (FooterButton("##switch", sa, sb, "Switch", ss)) app.switch_view = true;

    ButtonStyle ls;
    ls.fill = kPrimary;
    ls.text = kPrimaryFg;
    ls.bold = true;
    ls.accent = true;
    ls.disabled = !can_launch;
    ls.progress = busy;
    const double started = app.launch_started.load();
    ls.progress_t = (started > 0.0) ? std::min(1.f, static_cast<float>((app.now - started) / 1.6)) : 0.f;
    const bool done = app.injected.load() && app.now < app.launch_done_until.load();
    const std::string launch_label = busy ? ("Запуск " + std::string(kClientVersion) + "…")
                                   : (done ? "Приятной игры" : "Launch");
    if (FooterButton("##launch", la, lb, launch_label, ls)) StartLaunch(app);
}

void DrawSwitch(AppState& app) {
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const bool installing = app.installing.load();
    const std::vector<VersionEntry>& supported = SupportedVersions();
    const float pill_fs = 12.f;
    const float pill_pad = 24.f;
    const float pill_h = 28.f;
    const float pill_gap = 8.f;
    float row_w = 0.f;
    for (size_t i = 0; i < supported.size(); ++i) {
        const bool installed = app.game.installed && app.game.display == supported[i].version;
        const float text_w = TextSize(g_display_m, pill_fs, supported[i].version).x / g_scale;
        row_w += pill_pad + text_w + (installed ? 17.f : 0.f);
        if (i + 1 < supported.size()) row_w += pill_gap;
    }
    float px = kW - kPad - row_w;
    g_version_buttons.clear();
    for (const VersionEntry& v : supported) {
        const bool installed = app.game.installed && app.game.display == v.version;
        const float text_w = TextSize(g_display_m, pill_fs, v.version).x / g_scale;
        const float w = pill_pad + text_w + (installed ? 17.f : 0.f);
        const ImVec2 a = P(px, kContentH - 100.f);
        const ImVec2 b = P(px + w, kContentH - 100.f + pill_h);
        g_version_buttons.emplace_back(px, kContentH - 100.f, px + w, kContentH - 100.f + pill_h);
        const std::string id = "##ver" + v.version;
        if (VersionPill(id.c_str(), a, b, v.version, installed, !installing)) {
            StartInstall(app, v.version, v.url, v.sha256);
        }
        px += w + pill_gap;
    }

    std::string current;
    ImU32 current_col = kMuted;
    std::string install_status;
    std::string install_version;
    {
        std::lock_guard<std::mutex> lock(app.mu);
        install_status = app.install_status;
        install_version = app.install_version;
    }
    if (installing) {
        current = install_status;
        if (current.empty()) current = "Установка " + install_version + "...";
        const float progress = app.install_progress.load();
        if (current.rfind("Скачивание", 0) == 0 && progress > 0.f && progress < 1.f) {
            char pct[32]{};
            snprintf(pct, sizeof(pct), " %d%%", static_cast<int>(progress * 100.f));
            current += pct;
        }
        current_col = kPrimary;
    } else if (!install_status.empty()) {
        current = install_status;
        current_col = kWarn;
    } else {
        current = "Сейчас у вас: " + (app.game.installed ? app.game.display : std::string("Minecraft не найден"));
    }
    const ImVec2 cts = TextSize(g_body_b, 15.f, current);
    Text(dl, g_body_b, 15.f, ImVec2(S(kW - kPad) - cts.x, S(kContentH - 62.f)), current_col,
         Ellipsize(g_body_b, 15.f, current, S(kW - kPad * 2.f)));

    // Launcher self-update pill: "Обновить до vX.Y", opens the release page.
    g_update_button = ImVec4(0.f, 0.f, 0.f, 0.f);
    if (app.launcher_update_available.load()) {
        std::string update_version;
        std::string update_url;
        {
            std::lock_guard<std::mutex> lock(app.mu);
            update_version = app.launcher_update_version;
            update_url = app.launcher_update_url;
        }
        if (!update_version.empty()) {
            const std::string label = "Обновить до v" + update_version;
            const float fs = 11.5f;
            const ImVec2 ts = TextSize(g_body_b, fs, label);
            const float pw = ts.x / g_scale + 26.f;
            const float ph = 26.f;
            const ImVec2 ua = P(kW - kPad - pw, 78.f);
            const ImVec2 ub = P(kW - kPad, 78.f + ph);
            g_update_button = ImVec4(kW - kPad - pw, 78.f, kW - kPad, 78.f + ph);

            ImGui::SetCursorScreenPos(ua);
            ImGui::InvisibleButton("##launcher-update", ImVec2(ub.x - ua.x, ub.y - ua.y));
            const bool hovered = ImGui::IsItemHovered();
            if (!g_input_locked && ImGui::IsItemClicked() && !update_url.empty()) OpenUrl(update_url);

            dl->AddRectFilled(ua, ub, hovered ? Mix(kPrimary, IM_COL32_WHITE, 0.12f) : kPrimary, S(ph * 0.5f));
            Text(dl, g_body_b, fs,
                 P(kW - kPad - pw + (pw - ts.x / g_scale) * 0.5f, 78.f + (ph - ts.y / g_scale) * 0.5f),
                 kPrimaryFg, label);
        }
    }

    const float content_w = kW - kFooterPad * 2.f;
    const float bw = (content_w - kFooterGap) * 0.5f;
    const float by = kFooterY + (kH - kFooterY - kFooterButtonH) * 0.5f;
    const ImVec2 fa = P(kFooterPad, by);
    const ImVec2 fb = P(kFooterPad + bw, by + kFooterButtonH);
    const ImVec2 ba = P(kFooterPad + bw + kFooterGap, by);
    const ImVec2 bb = P(kFooterPad + bw + kFooterGap + bw, by + kFooterButtonH);

    ButtonStyle st;
    st.fill = Mix(kCard, kForeground, 0.06f);
    st.text = kMuted;
    if (FooterButton("##folder", fa, fb, "Папка", st, true)) OpenPath(UserDir());
    if (FooterButton("##back", ba, bb, "Назад", st)) app.switch_view = false;
}

}  // namespace

float UiScale() { return g_scale; }

static void AddFontFromResource(int id, float px, ImFont** out, const ImWchar* ranges) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return;
    HGLOBAL g = LoadResource(nullptr, r);
    const void* data = g ? LockResource(g) : nullptr;
    const DWORD size = SizeofResource(nullptr, r);
    if (!data || !size) return;
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    ImGuiIO& io = ImGui::GetIO();
    *out = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(data), static_cast<int>(size), px, &cfg,
                                          ranges ? ranges : io.Fonts->GetGlyphRangesCyrillic());
}

void UiInit() {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;

    ImFontGlyphRangesBuilder big_ranges_builder;
    big_ranges_builder.AddText("0123456789.Bedrock");
    big_ranges_builder.BuildRanges(&g_big_ranges);

    ImFontGlyphRangesBuilder version_ranges_builder;
    version_ranges_builder.AddText("vV0123456789.");
    version_ranges_builder.BuildRanges(&g_version_ranges);

    AddFontFromResource(105, 20.f, &g_display_m, nullptr);
    AddFontFromResource(106, 20.f, &g_display_b, nullptr);
    AddFontFromResource(107, 112.f, &g_display_xb, g_big_ranges.Data);
    AddFontFromResource(108, 28.f, &g_body_m, nullptr);
    AddFontFromResource(109, 28.f, &g_body_b, nullptr);
    // Rasterised large so the version stays sharp when drawn big.
    AddFontFromResource(106, 96.f, &g_version, g_version_ranges.Data);

    if (!g_display_m) g_display_m = io.Fonts->AddFontDefault();
    if (!g_display_b) g_display_b = g_display_m;
    if (!g_display_xb) g_display_xb = g_display_b;
    if (!g_body_m) g_body_m = io.Fonts->AddFontDefault();
    if (!g_body_b) g_body_b = g_body_m;
    if (!g_version) g_version = g_display_b;
    io.FontDefault = g_body_m;
}

void UiDraw(AppState& app) {
    ImGuiIO& io = ImGui::GetIO();
    g_scale = io.DisplaySize.y / kH;
    if (g_scale <= 0.f) g_scale = 1.f;
    app.now = NowSeconds();

    // Flip-In-X runs when the window opens and on every tab switch.
    if (!g_title_anim_primed) {
        g_title_anim_primed = true;
        g_title_anim_start = app.now;
    }
    if (app.switch_view != g_last_switch) {
        g_last_switch = app.switch_view;
        g_title_anim_start = app.now;
    }
    const float title_t = static_cast<float>((app.now - g_title_anim_start) / kTitleAnimSeconds);
    g_input_locked = app.launcher_update_downloading.load();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool main_view = !app.switch_view;
    DrawShell(app, main_view, title_t);
    if (main_view) DrawMain(app);
    else DrawSwitch(app);

    // Card outline on top, slightly inside the window edge so no background
    // pixel can leak past the frame.
    dl->AddRect(P(0.75f, 0.75f), P(kW - 0.75f, kH - 0.75f), kBorder, S(kRadius - 0.75f), 0, S(1.5f));
    WindowControls();
}
void UiDrawUpdateOverlay(AppState& app) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    // The wash follows the card's rounded silhouette, otherwise the square
    // window rect shows through the blur.
    dl->AddRectFilled(ImVec2(0, 0), size, IM_COL32(14, 13, 18, 104), S(kRadius));

    const ImVec2 c(size.x * 0.5f, size.y * 0.5f);
    const float radius = S(23.f);
    const float thickness = S(4.8f);
    const float angle = static_cast<float>(ImGui::GetTime()) * 3.4f;

    // One opaque arc with round caps, nothing else.
    const float a0 = angle;
    const float a1 = angle + 4.4f;
    dl->PathArcTo(c, radius, a0, a1, 48);
    dl->PathStroke(kPrimary, 0, thickness);
    dl->AddCircleFilled(ImVec2(c.x + std::cos(a0) * radius, c.y + std::sin(a0) * radius), thickness * 0.5f,
                        kPrimary, 16);
    dl->AddCircleFilled(ImVec2(c.x + std::cos(a1) * radius, c.y + std::sin(a1) * radius), thickness * 0.5f,
                        kPrimary, 16);

    // Percent tells "slow" apart from "stuck": a frozen number means the
    // download stalled, a growing one just needs time.
    const float progress = app.launcher_update_progress.load();
    if (progress > 0.01f && progress < 0.999f) {
        char text[16]{};
        snprintf(text, sizeof(text), "%d%%", static_cast<int>(progress * 100.f));
        const ImVec2 ts = TextSize(g_body_b, 12.f, text);
        Text(dl, g_body_b, 12.f, ImVec2(c.x - ts.x * 0.5f, c.y + radius + S(16.f)),
             WithAlpha(kPrimary, 0.85f), text);
    }
}

bool UiHitTest(int x, int y) {
    if (g_scale <= 0.f) return false;
    const float lx = static_cast<float>(x) / g_scale;
    const float ly = static_cast<float>(y) / g_scale;

    // window controls (minimize / close)
    if (ly >= 14.f && ly <= 42.f &&
        ((lx >= kW - 42.f && lx <= kW - 14.f) || (lx >= kW - 70.f && lx <= kW - 42.f)))
        return true;

    const float content_w = kW - kFooterPad * 2.f;
    const float by = kFooterY + (kH - kFooterY - kFooterButtonH) * 0.5f;
    if (ly >= by && ly <= by + kFooterButtonH) {
        if (!g_last_switch) {
            const float sw = (content_w - kFooterGap) / 2.4f;
            const float lw = sw * 1.4f;
            const float sx = kFooterPad;
            const float lx0 = kFooterPad + sw + kFooterGap;
            if ((lx >= sx && lx <= sx + sw) || (lx >= lx0 && lx <= lx0 + lw)) return true;
        } else {
            const float bw = (content_w - kFooterGap) * 0.5f;
            const float fx = kFooterPad;
            const float bx = kFooterPad + bw + kFooterGap;
            if ((lx >= fx && lx <= fx + bw) || (lx >= bx && lx <= bx + bw)) return true;
        }
    }

    if (!g_last_switch) {
        if (lx >= kW - kPad - 44.f && lx <= kW - kPad && ly >= kContentH - 40.f && ly <= kContentH - 16.f)
            return true;
    } else {
        if (g_update_button.z > g_update_button.x && lx >= g_update_button.x && lx <= g_update_button.z &&
            ly >= g_update_button.y && ly <= g_update_button.w)
            return true;
        for (const ImVec4& r : g_version_buttons) {
            if (lx >= r.x && lx <= r.z && ly >= r.y && ly <= r.w) return true;
        }
    }
    return false;
}
