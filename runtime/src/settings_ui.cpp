// In-game settings menu (F1). Drawn with Dear ImGui in the renderer's overlay pass; every change is
// applied immediately and saved to settings.ini.
//
// Layout: dimmed game in the background, a centred rounded panel with a sidebar of pages on the left
// and the selected page on the right. Settings are rows: name and a short explanation on the left,
// the control on the right.
#include "Common/precompiled.h"
#include "settings.h"
#include "graphic_packs.h"
#include "controls.h"
#include <GLFW/glfw3.h>
#include "runtime.h"
#include "config/CemuConfig.h"
#include "WindowSystem.h"
#include "imgui/imgui_extension.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

namespace cafe {

namespace {
std::atomic<bool> s_open{false};
std::atomic<int64_t> s_openedAtMs{0};

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- palette ----
const ImU32 kPanel      = IM_COL32(18, 21, 26, 245);
const ImU32 kSidebar    = IM_COL32(13, 15, 19, 255);
const ImU32 kBorder     = IM_COL32(255, 255, 255, 18);
const ImU32 kRowLine    = IM_COL32(255, 255, 255, 12);
const ImU32 kAccent     = IM_COL32(86, 196, 182, 255);
const ImU32 kAccentDim  = IM_COL32(86, 196, 182, 40);
const ImU32 kTrackOff   = IM_COL32(58, 64, 74, 255);
const ImVec4 kText      = ImVec4(0.93f, 0.94f, 0.95f, 1.0f);
const ImVec4 kTextDim   = ImVec4(0.58f, 0.62f, 0.67f, 1.0f);
const ImVec4 kWarn      = ImVec4(0.96f, 0.76f, 0.38f, 1.0f);

struct Fonts { ImFont* body = nullptr; ImFont* small = nullptr; ImFont* title = nullptr; ImFont* heading = nullptr; };
Fonts g_fonts;
float g_scale = 1.0f;

ScreenPosition overlayPos(int p) {
    switch (p) {
    case 1: return ScreenPosition::kTopLeft;
    case 2: return ScreenPosition::kTopRight;
    case 3: return ScreenPosition::kBottomLeft;
    case 4: return ScreenPosition::kBottomRight;
    default: return ScreenPosition::kDisabled;
    }
}

// Pushes the settings into the renderer's configuration (cheap; runs every frame).
void applyToRenderer(const UserSettings& s) {
    auto& cfg = GetConfig();
    cfg.vsync = s.display.vsync;
    cfg.upscale_filter = s.display.upscaleFilter;
    cfg.downscale_filter = s.display.downscaleFilter;
    cfg.fullscreen_scaling = s.display.stretch ? kStretch : kKeepAspectRatio;
    cfg.async_compile = !s.graphics.waitForShaders;
    static const bool s_envPopups = [] { const char* e = getenv("CAFE_SHADER_OVERLAY"); return e && e[0] == '1'; }();
    cfg.notification.shader_compiling = s.graphics.shaderPopups || s_envPopups;
    cfg.overlay.position = overlayPos(s.overlay.position);
    cfg.overlay.fps = s.overlay.fps;
    cfg.overlay.drawcalls = s.overlay.drawcalls;
    cfg.overlay.vram_usage = s.overlay.vram;
}

bool sameSettings(const UserSettings& a, const UserSettings& b) {
    const auto &da = a.display, &db = b.display;
    const auto &ca = a.color, &cb = b.color;
    if (a.game.base != b.game.base || a.game.update != b.game.update || a.game.dlc != b.game.dlc || a.game.importSave != b.game.importSave) return false;
    if (a.binds != b.binds) return false;
    if (a.mods.size() != b.mods.size()) return false;
    for (size_t i = 0; i < a.mods.size(); i++)
        if (a.mods[i].folder != b.mods[i].folder || a.mods[i].enabled != b.mods[i].enabled) return false;
    return da.fullscreen == db.fullscreen && da.vsync == db.vsync && da.upscaleFilter == db.upscaleFilter &&
           da.downscaleFilter == db.downscaleFilter && da.stretch == db.stretch && da.fpsLimit == db.fpsLimit &&
           ca.brightness == cb.brightness && ca.contrast == cb.contrast && ca.saturation == cb.saturation &&
           ca.gamma == cb.gamma && ca.warmth == cb.warmth && ca.red == cb.red && ca.green == cb.green && ca.blue == cb.blue &&
           a.graphics.resolution == b.graphics.resolution && a.graphics.fastPipelines == b.graphics.fastPipelines && a.graphics.waitForShaders == b.graphics.waitForShaders &&
           a.graphics.shaderPopups == b.graphics.shaderPopups && a.graphics.directMemory == b.graphics.directMemory &&
           a.controller.byPosition == b.controller.byPosition && a.controller.deadzone == b.controller.deadzone && a.controller.outer == b.controller.outer &&
           a.mouse.enabled == b.mouse.enabled && a.mouse.sensitivity == b.mouse.sensitivity &&
           a.mouse.invertX == b.mouse.invertX && a.mouse.invertY == b.mouse.invertY &&
           a.mouse.invCalibrated == b.mouse.invCalibrated && a.mouse.menuPointer == b.mouse.menuPointer && a.mouse.sysCalibrated == b.mouse.sysCalibrated && a.mouse.sysOriginY == b.mouse.sysOriginY && a.mouse.sysSpacing == b.mouse.sysSpacing && a.mouse.invCalX == b.mouse.invCalX && a.mouse.invCalY == b.mouse.invCalY &&
           a.audio.volume == b.audio.volume && a.audio.mute == b.audio.mute &&
           a.audio.muteInBackground == b.audio.muteInBackground && a.audio.channels == b.audio.channels &&
           a.overlay.position == b.overlay.position && a.overlay.fps == b.overlay.fps &&
           a.overlay.drawcalls == b.overlay.drawcalls && a.overlay.vram == b.overlay.vram;
}

void applyStyle() {
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 14.0f * g_scale;
    st.ChildRounding = 10.0f * g_scale;
    st.FrameRounding = 8.0f * g_scale;
    st.PopupRounding = 10.0f * g_scale;
    st.GrabRounding = 20.0f * g_scale;
    st.ScrollbarRounding = 20.0f * g_scale;
    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = 0.0f;
    st.FrameBorderSize = 0.0f;
    st.PopupBorderSize = 1.0f;
    st.WindowPadding = ImVec2(0, 0);
    st.FramePadding = ImVec2(12 * g_scale, 7 * g_scale);
    st.ItemSpacing = ImVec2(10 * g_scale, 8 * g_scale);
    st.ScrollbarSize = 8.0f * g_scale;
    st.GrabMinSize = 16.0f * g_scale;
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = kText;
    c[ImGuiCol_TextDisabled] = kTextDim;
    c[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.10f, 0.13f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.08f);
    c[ImGuiCol_FrameBg] = ImVec4(0.16f, 0.18f, 0.22f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.20f, 0.23f, 0.28f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.26f, 0.31f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.16f, 0.18f, 0.22f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.25f, 0.30f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.34f, 0.77f, 0.71f, 0.55f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.34f, 0.77f, 0.71f, 1.0f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.46f, 0.86f, 0.80f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.34f, 0.77f, 0.71f, 0.20f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.34f, 0.77f, 0.71f, 0.30f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.34f, 0.77f, 0.71f, 0.40f);
    c[ImGuiCol_CheckMark] = ImVec4(0.46f, 0.86f, 0.80f, 1.0f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(1, 1, 1, 0.10f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1, 1, 1, 0.18f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(1, 1, 1, 0.25f);
    c[ImGuiCol_Separator] = ImVec4(1, 1, 1, 0.06f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.025f);
    c[ImGuiCol_TableBorderLight] = ImVec4(1, 1, 1, 0.05f);
}

// ---- widgets ----

// Switch with an animated knob; returns true when toggled
bool toggle(const char* id, bool* v) {
    const float h = ImGui::GetFrameHeight() * 0.82f;
    const float w = h * 1.8f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    p.y += (ImGui::GetFrameHeight() - h) * 0.5f;
    ImGui::InvisibleButton(id, ImVec2(w, ImGui::GetFrameHeight()));
    bool changed = false;
    if (ImGui::IsItemClicked()) { *v = !*v; changed = true; }
    ImGuiID gid = ImGui::GetItemID();
    ImGuiStorage* store = ImGui::GetStateStorage();
    float t = store->GetFloat(gid, *v ? 1.0f : 0.0f);
    float target = *v ? 1.0f : 0.0f;
    t += (target - t) * std::min(1.0f, ImGui::GetIO().DeltaTime * 18.0f);
    store->SetFloat(gid, t);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec4 off = ImGui::ColorConvertU32ToFloat4(kTrackOff), on = ImGui::ColorConvertU32ToFloat4(kAccent);
    ImVec4 col(off.x + (on.x - off.x) * t, off.y + (on.y - off.y) * t, off.z + (on.z - off.z) * t, ImGui::GetStyle().Alpha);
    if (ImGui::IsItemHovered()) { col.x = std::min(1.0f, col.x + 0.05f); col.y = std::min(1.0f, col.y + 0.05f); col.z = std::min(1.0f, col.z + 0.05f); }
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::ColorConvertFloat4ToU32(col), h * 0.5f);
    float r = h * 0.5f - 3.0f * g_scale;
    ImVec2 knob(p.x + h * 0.5f + (w - h) * t, p.y + h * 0.5f);
    dl->AddCircleFilled(ImVec2(knob.x, knob.y + 1.0f), r, IM_COL32(0, 0, 0, 60));
    dl->AddCircleFilled(knob, r, IM_COL32(245, 247, 250, 255));
    return changed;
}

// Segmented choice (for 2-5 short options); returns true when changed
bool segmented(const char* id, int* v, const char* const* items, int count, float width) {
    ImGui::PushID(id);
    const float h = ImGui::GetFrameHeight();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), IM_COL32(40, 45, 54, 255), h * 0.5f);
    const float seg = width / count;
    bool changed = false;
    for (int i = 0; i < count; i++) {
        ImGui::SetCursorScreenPos(ImVec2(p.x + seg * i, p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("seg", ImVec2(seg, h))) { if (*v != i) { *v = i; changed = true; } }
        bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        ImVec2 a(p.x + seg * i + 3 * g_scale, p.y + 3 * g_scale), b(p.x + seg * (i + 1) - 3 * g_scale, p.y + h - 3 * g_scale);
        if (*v == i) dl->AddRectFilled(a, b, kAccent, (h - 6 * g_scale) * 0.5f);
        else if (hovered) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 14), (h - 6 * g_scale) * 0.5f);
        ImVec2 ts = ImGui::CalcTextSize(items[i]);
        ImU32 tc = *v == i ? IM_COL32(10, 24, 22, 255) : ImGui::ColorConvertFloat4ToU32(hovered ? kText : kTextDim);
        dl->AddText(ImVec2(p.x + seg * i + (seg - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), tc, items[i]);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
    ImGui::Dummy(ImVec2(width, 0));
    ImGui::PopID();
    return changed;
}

// One settings row: title + description on the left, control on the right. Call rowEnd() after the control.
float g_controlWidth = 260.0f;
float g_rowTop = 0.0f, g_rowTextBottom = 0.0f, g_rowLeft = 0.0f;
void rowBegin(const char* title, const char* desc) {
    const float avail = ImGui::GetContentRegionAvail().x;
    const float textWidth = avail - g_controlWidth - 24 * g_scale;
    ImVec2 start = ImGui::GetCursorScreenPos();
    g_rowTop = start.y;
    g_rowLeft = start.x;
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
    ImGui::TextUnformatted(title);
    if (desc && *desc) {
        ImGui::PushFont(g_fonts.small);
        ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
        ImGui::TextWrapped("%s", desc);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    g_rowTextBottom = ImGui::GetItemRectMax().y;
    const float textH = g_rowTextBottom - start.y;
    // control vertically centred against the text block
    float y = start.y + std::max(0.0f, (textH - ImGui::GetFrameHeight()) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(start.x + avail - g_controlWidth, y));
    ImGui::BeginGroup();
}
void rowEnd() {
    ImGui::EndGroup();
    float bottom = std::max(g_rowTextBottom, ImGui::GetItemRectMax().y);
    ImGui::SetCursorScreenPos(ImVec2(g_rowLeft, bottom + 12 * g_scale));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y), kRowLine);
    ImGui::Dummy(ImVec2(0, 12 * g_scale));
}

void sectionLabel(const char* text) {
    ImGui::Dummy(ImVec2(0, 4 * g_scale));
    ImGui::PushFont(g_fonts.small);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kAccent));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 2 * g_scale));
}

bool slider(const char* id, float* v, float lo, float hi, float def, const char* fmt = "%.2f") {
    ImGui::PushID(id);
    const float resetW = ImGui::CalcTextSize("Reset").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(g_controlWidth - resetW - ImGui::GetStyle().ItemSpacing.x);
    bool changed = ImGui::SliderFloat("##s", v, lo, hi, fmt);
    ImGui::SameLine();
    bool isDefault = std::fabs(*v - def) < 1e-4f;
    ImGui::BeginDisabled(isDefault);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f);
    if (ImGui::Button("Reset", ImVec2(resetW, 0))) { *v = def; changed = true; }
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    ImGui::PopID();
    return changed;
}

bool combo(const char* id, int* v, const char* const* items, int count) {
    ImGui::SetNextItemWidth(g_controlWidth);
    return ImGui::Combo(id, v, items, count);
}

bool pillButton(const char* label, bool primary = false, float width = 0) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f);
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(kAccent));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.46f, 0.86f, 0.80f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.04f, 0.09f, 0.09f, 1.0f));
    }
    bool r = ImGui::Button(label, ImVec2(width, 0));
    if (primary) ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    return r;
}

void pageHeader(const char* title, const char* subtitle) {
    ImGui::PushFont(g_fonts.heading);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    if (subtitle) {
        ImGui::PushFont(g_fonts.small);
        ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
        ImGui::TextWrapped("%s", subtitle);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, 10 * g_scale));
}

// ---- pages ----
enum Page { kDisplay, kColor, kGraphics, kMouse, kMods, kOverlay, kAudio, kControls, kAbout, kPageCount };
const char* kPageNames[kPageCount] = {"Display", "Color", "Graphics", "Mouse", "Mods", "Overlay", "Audio", "Controls", "About"};
int g_page = kDisplay;

void pageDisplay(UserSettings& n) {
    pageHeader("Display", "How the picture is shown in the window.");
    rowBegin("Fullscreen", "Borderless, on the monitor the window is on. F11 toggles it anywhere.");
    toggle("fs", &n.display.fullscreen);
    rowEnd();
    rowBegin("VSync", "Low latency keeps tear-free output with less input delay. The game itself always runs at its normal speed.");
    const char* vs[] = {"Off", "On", "Low latency"};
    segmented("vsync", &n.display.vsync, vs, 3, g_controlWidth);
    rowEnd();
    {
        static const int caps[] = {0, 30, 60, 120, 144, 165, 240, 360};
        const char* capNames[] = {"No cap", "30", "60", "120", "144", "165", "240", "360"};
        int idx = 0;
        for (int k = 0; k < 8; k++) if (caps[k] == n.display.fpsLimit) idx = k;
        rowBegin("Frame rate cap", fpsPatchActive()
            ? "FPS++ is built in, so the game keeps its normal speed at any frame rate. VSync also caps it at your monitor's refresh rate."
            : "Needs FPS++ applied when recompiling (see the README). Without it the game stays at 30 fps.");
        if (combo("##fpscap", &idx, capNames, 8)) n.display.fpsLimit = caps[idx];
        rowEnd();
    }
    rowBegin("Keep 16:9", "Off stretches the picture to fill the window.");
    bool keep = !n.display.stretch;
    if (toggle("aspect", &keep)) n.display.stretch = !keep;
    rowEnd();
    sectionLabel("SCALING");
    const char* filters[] = {"Bilinear", "Bicubic", "Bicubic Hermite", "Nearest"};
    rowBegin("Upscaling filter", "When the window is larger than the game's image. Bicubic is sharpest; Nearest keeps hard pixels.");
    combo("##up", &n.display.upscaleFilter, filters, 4);
    rowEnd();
    rowBegin("Downscaling filter", "When the window is smaller than the game's image.");
    combo("##down", &n.display.downscaleFilter, filters, 4);
    rowEnd();
}

void colorPreview(const ColorSettings& c) {
    // a strip of swatches passed through the same adjustment as the output shader, so changes show here too
    const float sw[][3] = {{0.92f, 0.80f, 0.60f}, {0.35f, 0.55f, 0.85f}, {0.40f, 0.70f, 0.35f}, {0.80f, 0.35f, 0.30f}, {0.5f, 0.5f, 0.5f}, {0.15f, 0.15f, 0.17f}};
    const float gain[3] = {c.red * (1.0f + 0.2f * c.warmth), c.green * (1.0f + 0.03f * c.warmth), c.blue * (1.0f - 0.2f * c.warmth)};
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float h = 26 * g_scale, gap = 6 * g_scale;
    const float w = (avail - gap * 5) / 6;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < 6; i++) {
        float col[3];
        for (int k = 0; k < 3; k++) col[k] = sw[i][k] * gain[k];
        float l = 0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2];
        for (int k = 0; k < 3; k++) {
            float v = l + (col[k] - l) * c.saturation;
            v = (v - 0.5f) * c.contrast + 0.5f;
            v *= c.brightness;
            col[k] = std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / c.gamma);
        }
        ImVec2 a(p.x + i * (w + gap), p.y);
        dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), ImGui::ColorConvertFloat4ToU32(ImVec4(col[0], col[1], col[2], ImGui::GetStyle().Alpha)), 6 * g_scale);
    }
    ImGui::Dummy(ImVec2(avail, h + 10 * g_scale));
}

void pageColor(UserSettings& n) {
    pageHeader("Color", "Fine-tune the final picture. Changes show instantly.");
    colorPreview(n.color);
    rowBegin("Brightness", nullptr);  slider("br", &n.color.brightness, 0.5f, 1.5f, 1.0f); rowEnd();
    rowBegin("Contrast", nullptr);    slider("co", &n.color.contrast, 0.5f, 1.5f, 1.0f);   rowEnd();
    rowBegin("Saturation", "0 is black and white.");  slider("sa", &n.color.saturation, 0.0f, 2.0f, 1.0f); rowEnd();
    rowBegin("Gamma", "Higher lifts dark areas, lower deepens them.");  slider("ga", &n.color.gamma, 0.5f, 2.0f, 1.0f); rowEnd();
    rowBegin("Warmth", "Left is cooler and bluer, right is warmer. Try a little to the left if it looks too orange.");
    slider("wa", &n.color.warmth, -1.0f, 1.0f, 0.0f, "%+.2f");
    rowEnd();
    sectionLabel("CHANNELS");
    rowBegin("Red", nullptr);   slider("r", &n.color.red, 0.5f, 1.5f, 1.0f);   rowEnd();
    rowBegin("Green", nullptr); slider("g", &n.color.green, 0.5f, 1.5f, 1.0f); rowEnd();
    rowBegin("Blue", nullptr);  slider("b", &n.color.blue, 0.5f, 1.5f, 1.0f);  rowEnd();
    if (pillButton("Reset all colors")) n.color = ColorSettings{};
}

void pageGraphics(UserSettings& n, const UserSettings& atStart) {
    pageHeader("Graphics", "Rendering resolution, shaders and pipelines.");
    rowBegin("Internal resolution", "The resolution the game renders at. Higher is sharper but needs more GPU power; 4K wants a fast card. Restart to apply.");
    {
        const char* names[kResolutionPresetCount];
        for (int i = 0; i < kResolutionPresetCount; i++) names[i] = resolutionName(i);
        combo("##res", &n.graphics.resolution, names, kResolutionPresetCount);
    }
    rowEnd();
    if (resolutionScale(n.graphics.resolution) != resolutionScaleAtStartup()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextUnformatted("Restart the game to change the resolution.");
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 6 * g_scale));
    }
    rowBegin("Fast-linked pipelines", "Builds pipelines from reusable parts so new effects appear with less stutter. Needs a recent GPU driver.");
    toggle("gpl", &n.graphics.fastPipelines);
    rowEnd();
    if (n.graphics.fastPipelines != atStart.graphics.fastPipelines) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextUnformatted("Restart the game to apply.");
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 6 * g_scale));
    }
    rowBegin("Never skip drawing", "On: nothing pops in late, but the game may pause briefly on a new shader. Off: smooth, but a new object can appear a moment late.");
    toggle("wait", &n.graphics.waitForShaders);
    rowEnd();
    rowBegin("Shader compile notices", "A small notice in the corner while new shaders are being built.");
    toggle("pop", &n.graphics.shaderPopups);
    rowEnd();
    sectionLabel("EXPERIMENTAL");
    rowBegin("Direct memory access", "The graphics card reads model and constant data straight from game memory instead of the CPU copying it for every draw. Much less CPU work, higher fps; may cause flickering or broken models. Restart to apply.");
    toggle("dmem", &n.graphics.directMemory);
    rowEnd();
}

std::vector<ModInfo> g_modsCache;
bool g_modsLoaded = false;

void pageMods(UserSettings& n) {
    pageHeader("Mods", "Put each mod in its own folder inside mods/. Cemu graphic packs (file replacements, texture rules, replacement shaders, "
                       "presets and code patches) and BCML output can be copied in as they are.");
    bool refresh = false;
    if (!g_modsLoaded) { refresh = true; g_modsLoaded = true; }
    if (pillButton("Open mods folder", true)) modsOpenFolder();
    ImGui::SameLine();
    if (pillButton("Refresh")) refresh = true;
    if (refresh) {
        g_modsCache = modsList(true);           // also adds new folders to settings.ini
        n = settingsGet();                      // pick up that updated list
    }
    ImGui::Dummy(ImVec2(0, 6 * g_scale));

    if (modsPendingRestart(n)) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextUnformatted("Restart the game to apply mod changes.");
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 4 * g_scale));
    }
    if (n.mods.empty()) {
        ImGui::Dummy(ImVec2(0, 20 * g_scale));
        ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
        ImGui::TextWrapped("No mods yet. Open the mods folder, copy a mod folder in, then press Refresh.");
        ImGui::PopStyleColor();
        return;
    }
    sectionLabel("LOAD ORDER  -  WHEN TWO MODS CHANGE THE SAME FILE, THE HIGHER ONE WINS");
    int moveFrom = -1, moveTo = -1;
    for (size_t i = 0; i < n.mods.size(); i++) {
        ModEntry& e = n.mods[i];
        const ModInfo* info = nullptr;
        for (auto& m : g_modsCache) if (m.folder == e.folder) { info = &m; break; }
        ImGui::PushID((int)i);
        std::string desc;
        if (info) {
            if (!info->description.empty()) desc = info->description + "\n";
            desc += std::to_string(info->fileCount) + " files";
            if (info->hasContent && info->hasAoc) desc += " (game + DLC)";
            else if (info->hasAoc) desc += " (DLC)";
            if (!info->hasContent && !info->hasAoc) desc += " - no content or aoc folder, nothing to load";
            if (info->folder != info->name) desc += "   mods/" + info->folder;
        }
        const float saved = g_controlWidth;
        const float bw = ImGui::GetFrameHeight();
        g_controlWidth = bw * 2 + ImGui::GetStyle().ItemSpacing.x * 2 + ImGui::GetFrameHeight() * 0.82f * 1.8f;
        rowBegin(info ? info->name.c_str() : e.folder.c_str(), desc.c_str());
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, bw * 0.5f);
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("up", ImGuiDir_Up)) { moveFrom = (int)i; moveTo = (int)i - 1; }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 == n.mods.size());
        if (ImGui::ArrowButton("down", ImGuiDir_Down)) { moveFrom = (int)i; moveTo = (int)i + 1; }
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        ImGui::SameLine();
        toggle("on", &e.enabled);
        rowEnd();
        g_controlWidth = saved;
        // graphic pack presets (rules.txt), one dropdown per category
        if (info && (info->hasGraphics || info->hasCodePatches)) {
            static std::map<std::string, std::vector<cafe::GpPresetCategory>> s_presetCache;   // folder|choices -> presets
            std::string key = e.folder + "|";
            for (auto& [c, p] : e.presets) key += c + "=" + p + ";";
            if (refresh) s_presetCache.clear();
            auto it = s_presetCache.find(key);
            if (it == s_presetCache.end()) it = s_presetCache.emplace(key, cafe::graphicPackPresets(e.folder, e.presets)).first;
            for (const auto& cat : it->second) {
                if (cat.presets.size() < 2) continue;
                ImGui::PushID(cat.category.c_str());
                rowBegin(("    " + (cat.category.empty() ? std::string("Preset") : cat.category)).c_str(), nullptr);
                int idx = 0;
                for (size_t k = 0; k < cat.presets.size(); k++) if (cat.presets[k] == cat.active) idx = (int)k;
                std::vector<const char*> names;
                for (auto& p : cat.presets) names.push_back(p.c_str());
                if (combo("##preset", &idx, names.data(), (int)names.size())) e.presets[cat.category] = cat.presets[idx];
                rowEnd();
                ImGui::PopID();
            }
        }
        if (info && info->hasCodePatches) {
            ImGui::PushFont(g_fonts.small);
            ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
            ImGui::TextWrapped("Has code patches: these are built into the game code. After turning this mod on or off or changing its presets, run setup.bat -Regenerate (or cafe-recomp with --mods).");
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, 6 * g_scale));
        }
        ImGui::PopID();
    }
    if (moveFrom >= 0 && moveTo >= 0 && moveTo < (int)n.mods.size())
        std::swap(n.mods[moveFrom], n.mods[moveTo]);
}

void pageMouse(UserSettings& n) {
    pageHeader("Mouse", "Mouse look: the camera turns by exactly how far you move the mouse, with no acceleration or smoothing.");
    rowBegin("Mouse look", "While playing, the cursor is hidden and the mouse turns the camera. F1 or switching windows releases it.");
    toggle("ml", &n.mouse.enabled);
    rowEnd();
    ImGui::BeginDisabled(!n.mouse.enabled);
    rowBegin("Sensitivity", "0.022 degrees per mouse count x this value.");
    {
        ImGui::PushID("sens");
        ImGui::SetNextItemWidth(g_controlWidth);
        ImGui::SliderFloat("##s", &n.mouse.sensitivity, 0.1f, 10.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
        ImGui::PopID();
    }
    rowEnd();
    {
        // cm per full turn, for a few common mouse DPIs
        const float deg = mouseDegreesPerCount(n.mouse);
        ImGui::PushFont(g_fonts.small);
        ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
        ImGui::Text("Full turn: %.1f cm at 400 DPI   %.1f cm at 800 DPI   %.1f cm at 1600 DPI",
                    360.0f / deg / 400.0f * 2.54f, 360.0f / deg / 800.0f * 2.54f, 360.0f / deg / 1600.0f * 2.54f);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 8 * g_scale));
    }
    rowBegin("Invert left/right", nullptr); toggle("ix", &n.mouse.invertX); rowEnd();
    rowBegin("Invert up/down", nullptr);
    toggle("iy", &n.mouse.invertY);
    rowEnd();
    rowBegin("Cursor in the inventory", "Shows the mouse in the inventory: the highlight follows it, left click uses an item, right click goes back. Outside menus, hold Left Alt for the cursor.");
    toggle("mp", &n.mouse.menuPointer);
    rowEnd();
    ImGui::EndDisabled();
}

void pageOverlay(UserSettings& n) {
    pageHeader("Overlay", "A small stats readout over the game.");
    rowBegin("Position", nullptr);
    const char* positions[] = {"Off", "Top left", "Top right", "Bottom left", "Bottom right"};
    combo("##pos", &n.overlay.position, positions, 5);
    rowEnd();
    ImGui::BeginDisabled(n.overlay.position == 0);
    rowBegin("Frame rate", nullptr);           toggle("fps", &n.overlay.fps);       rowEnd();
    rowBegin("Draw calls per frame", nullptr); toggle("dc", &n.overlay.drawcalls);  rowEnd();
    rowBegin("Video memory use", nullptr);     toggle("vram", &n.overlay.vram);     rowEnd();
    ImGui::EndDisabled();
}

void pageAudio(UserSettings& n, const UserSettings& atStart) {
    pageHeader("Audio", "Sound output. Volume changes apply immediately.");
    rowBegin("Volume", nullptr);
    {
        ImGui::PushID("vol");
        ImGui::SetNextItemWidth(g_controlWidth);
        ImGui::SliderInt("##v", &n.audio.volume, 0, 100, "%d%%");
        ImGui::PopID();
    }
    rowEnd();
    rowBegin("Mute", nullptr);
    toggle("mute", &n.audio.mute);
    rowEnd();
    rowBegin("Mute in background", "Silence the game while another window is in front.");
    toggle("bgmute", &n.audio.muteInBackground);
    rowEnd();
    rowBegin("Speakers", "5.1 needs a surround setup in Windows. Restart to apply.");
    const char* ch[] = {"Stereo", "5.1", "Mono"};
    segmented("ch", &n.audio.channels, ch, 3, g_controlWidth);
    rowEnd();
    if (n.audio.channels != atStart.audio.channels) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextUnformatted("Restart the game to change the speaker setup.");
        ImGui::PopStyleColor();
    }
}

void pageControls(UserSettings& n) {
    pageHeader("Controls", "Keyboard and mouse buttons can be rebound below. Controllers use the Wii U GamePad layout.");
    if (n.binds.size() != size_t(cafe::kPadActionCount)) n.binds = cafe::defaultBindings();
    rowBegin("Controller buttons by position", "On: the bottom face button is B, right is A, left is Y, top is X, like the Wii U GamePad and Cemu. Off: by the letters printed on the controller.");
    toggle("cbp", &n.controller.byPosition);
    rowEnd();
    rowBegin("Stick dead zone", "How far a stick moves before it counts. Raise it if Link or the camera drifts.");
    ImGui::SliderFloat("##cdz", &n.controller.deadzone, 0.0f, 0.5f, "%.2f");
    rowEnd();
    rowBegin("Stick full range", "How far a stick has to go to count as pushed all the way. Lower it if running or turning feels slow.");
    ImGui::SliderFloat("##cout", &n.controller.outer, 0.55f, 1.0f, "%.2f");
    rowEnd();
    ImGui::Dummy(ImVec2(0, 6 * g_scale));
    static int s_capturing = -1;   // action waiting for a key
    if (s_capturing >= 0) {
        int code = cafe::bindCaptureTake();
        if (code >= 0) {
            if (code != GLFW_KEY_ESCAPE) {
                auto& v = n.binds[s_capturing];
                if (std::find(v.begin(), v.end(), code) == v.end()) v.push_back(code);
            }
            s_capturing = -1;
        } else if (!cafe::bindCaptureActive()) {
            s_capturing = -1;
        }
    }
    if (pillButton("Reset all to defaults")) { n.binds = cafe::defaultBindings(); cafe::bindCaptureCancel(); s_capturing = -1; }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
    ImGui::TextUnformatted(s_capturing >= 0 ? "Press a key or mouse button (Escape cancels)..." : "Add a key with +, remove all with x.");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 4 * g_scale));

    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(10 * g_scale, 5 * g_scale));
    if (ImGui::BeginTable("bindings", 3, flags)) {
        ImGui::TableSetupColumn("ACTION", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("KEYS", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 70 * g_scale);
        ImGui::PushFont(g_fonts.small);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kAccent));
        ImGui::TableHeadersRow();
        ImGui::PopStyleColor();
        ImGui::PopFont();
        for (int i = 0; i < cafe::kPadActionCount; i++) {
            const auto& info = cafe::padActionInfo(i);
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%s", info.gameUse);
            ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
            ImGui::SameLine();
            ImGui::Text("(%s)", info.label);
            ImGui::PopStyleColor();
            ImGui::TableSetColumnIndex(1);
            if (s_capturing == i) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kAccent), "press a key...");
            else if (n.binds[i].empty()) { ImGui::PushStyleColor(ImGuiCol_Text, kTextDim); ImGui::TextUnformatted("none"); ImGui::PopStyleColor(); }
            else ImGui::TextUnformatted(cafe::formatInputs(n.binds[i]).c_str());
            ImGui::TableSetColumnIndex(2);
            if (ImGui::SmallButton("+")) { s_capturing = i; cafe::bindCaptureStart(); }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) n.binds[i].clear();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::Dummy(ImVec2(0, 8 * g_scale));
    ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
    ImGui::TextWrapped("Fixed keys: F1 settings, F11 fullscreen. The mouse turns the camera when mouse look is on (Mouse page). "
                       "Mouse buttons only act while the game has the mouse (menu closed, window focused).");
    ImGui::PopStyleColor();
}

void pageAbout(UserSettings& n) {
    pageHeader("About", nullptr);
    sectionLabel("SAVES");
    ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
    ImGui::TextWrapped("Saves are kept in the save folder next to settings.ini. To bring over an existing save (for example "
                       "from Cemu: mlc01/usr/save/00050000/101c9400), pick its folder; it's copied in on the next start and "
                       "your current saves are moved to a save_backup folder first.");
    ImGui::PopStyleColor();
    if (pillButton("Import save...", true)) {
        std::string d = cafe::pickSaveFolder();
        if (!d.empty()) n.game.importSave = d;
    }
    if (!n.game.importSave.empty()) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
        ImGui::TextWrapped("Will be imported on the next start: %s", n.game.importSave.c_str());
        ImGui::PopStyleColor();
        if (pillButton("Cancel import")) n.game.importSave.clear();
    }
    ImGui::Dummy(ImVec2(0, 10 * g_scale));
    sectionLabel("ABOUT");
    ImGui::TextWrapped("Breath of the Wild, statically recompiled from the Wii U version (v1.5.0) and running natively on PC.");
    ImGui::Dummy(ImVec2(0, 6 * g_scale));
    ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
    ImGui::TextWrapped("Runs from your own dump of your own copy of the game. No game files are included or downloaded.");
    ImGui::Dummy(ImVec2(0, 6 * g_scale));
    ImGui::TextWrapped("Graphics, GX2 and shader translation are based on Cemu (MPL-2.0).");
    ImGui::Dummy(ImVec2(0, 6 * g_scale));
    ImGui::TextWrapped("Settings are saved to settings.ini, and mods go in the mods folder, both in the folder the game was started from.");
    ImGui::PopStyleColor();
}

} // namespace

bool settingsUiIsOpen() { return s_open.load(); }
void settingsUiToggle() {
    bool open = !s_open.load();
    if (open) { s_openedAtMs = nowMs(); g_modsLoaded = false; }
    s_open = open;
}

void settingsUiRender() {
    UserSettings s = settingsGet();
    applyToRenderer(s);
    static const UserSettings s_atStart = s;   // for "restart to apply" notes

    ImGuiIO& io = ImGui::GetIO();
    MouseState m = windowGetMouse();
    if (m.wheel != 0.0f && s_open)
        io.AddMouseWheelEvent(0.0f, m.wheel);

    if (!s_open)
        return;

    int w = 0, h = 0;
    WindowSystem::GetWindowPhysSize(w, h);
    if (w <= 0 || h <= 0)
        return;
    g_scale = std::clamp(h / 900.0f, 0.8f, 3.0f);
    g_fonts.body = ImGui_GetFont(std::round(17.0f * g_scale));
    g_fonts.small = ImGui_GetFont(std::round(14.0f * g_scale));
    g_fonts.heading = ImGui_GetFont(std::round(26.0f * g_scale));
    g_fonts.title = ImGui_GetFont(std::round(15.0f * g_scale));
    if (!g_fonts.body || !g_fonts.small || !g_fonts.heading || !g_fonts.title)
        return; // fonts are created before the next frame

    // fade and slight rise when opening
    float t = std::clamp((nowMs() - s_openedAtMs.load()) / 160.0f, 0.0f, 1.0f);
    float ease = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);

    ImGuiStyle backup = ImGui::GetStyle();
    applyStyle();
    ImGui::PushFont(g_fonts.body);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::max(0.01f, ease));

    // dim the game
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)w, (float)h), IM_COL32(4, 6, 9, (int)(150 * ease)));

    const ImVec2 size(std::min(w * 0.92f, 940.0f * g_scale), std::min(h * 0.88f, 640.0f * g_scale));
    const ImVec2 pos(w * 0.5f - size.x * 0.5f, h * 0.5f - size.y * 0.5f + (1.0f - ease) * 16.0f * g_scale);
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoScrollWithMouse;
    bool close = false;
    UserSettings n = s;
    if (ImGui::Begin("##settings", nullptr, flags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float r = 14.0f * g_scale;
        const float sideW = 210.0f * g_scale;
        // shadow, panel, sidebar
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        for (int i = 6; i >= 1; i--)
            bg->AddRectFilled(ImVec2(pos.x - i * 2.0f, pos.y - i * 2.0f + 6 * g_scale), ImVec2(pos.x + size.x + i * 2.0f, pos.y + size.y + i * 2.0f + 6 * g_scale),
                              IM_COL32(0, 0, 0, (int)(14 * ease)), r + i * 2.0f);
        dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), kPanel, r);
        dl->AddRectFilled(pos, ImVec2(pos.x + sideW, pos.y + size.y), kSidebar, r, ImDrawFlags_RoundCornersLeft);
        dl->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), kBorder, r);

        // ---- sidebar ----
        const float pad = 18.0f * g_scale;
        ImGui::PushFont(g_fonts.title);
        dl->AddText(ImVec2(pos.x + pad + 8 * g_scale, pos.y + pad + 6 * g_scale), kAccent, "SETTINGS");
        ImGui::PopFont();
        float y = pos.y + pad + 44 * g_scale;
        const float itemH = 38.0f * g_scale;
        for (int i = 0; i < kPageCount; i++) {
            ImVec2 a(pos.x + 10 * g_scale, y), b(pos.x + sideW - 10 * g_scale, y + itemH);
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("nav", ImVec2(b.x - a.x, itemH))) g_page = i;
            bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            if (g_page == i) {
                dl->AddRectFilled(a, b, kAccentDim, 8 * g_scale);
                dl->AddRectFilled(ImVec2(a.x, a.y + 9 * g_scale), ImVec2(a.x + 3 * g_scale, b.y - 9 * g_scale), kAccent, 2 * g_scale);
            } else if (hovered) {
                dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 10), 8 * g_scale);
            }
            ImVec2 ts = ImGui::CalcTextSize(kPageNames[i]);
            dl->AddText(ImVec2(a.x + 16 * g_scale, a.y + (itemH - ts.y) * 0.5f),
                        ImGui::ColorConvertFloat4ToU32((g_page == i || hovered) ? kText : kTextDim), kPageNames[i]);
            y += itemH + 2 * g_scale;
        }
        ImGui::PushFont(g_fonts.small);
        const char* hint = "F1 or Esc to close";
        ImVec2 hs = ImGui::CalcTextSize(hint);
        dl->AddText(ImVec2(pos.x + pad + 8 * g_scale, pos.y + size.y - pad - hs.y), ImGui::ColorConvertFloat4ToU32(kTextDim), hint);
        ImGui::PopFont();

        // ---- close button (top right) ----
        {
            const float cs = 30.0f * g_scale;
            ImVec2 c(pos.x + size.x - pad - cs + 4 * g_scale, pos.y + pad - 4 * g_scale);
            ImGui::SetCursorScreenPos(c);
            if (ImGui::InvisibleButton("close", ImVec2(cs, cs))) close = true;
            bool hov = ImGui::IsItemHovered();
            ImVec2 mid(c.x + cs * 0.5f, c.y + cs * 0.5f);
            if (hov) dl->AddCircleFilled(mid, cs * 0.5f, IM_COL32(255, 255, 255, 18));
            const float k = cs * 0.18f;
            ImU32 xc = ImGui::ColorConvertFloat4ToU32(hov ? kText : kTextDim);
            dl->AddLine(ImVec2(mid.x - k, mid.y - k), ImVec2(mid.x + k, mid.y + k), xc, 1.6f * g_scale);
            dl->AddLine(ImVec2(mid.x - k, mid.y + k), ImVec2(mid.x + k, mid.y - k), xc, 1.6f * g_scale);
        }

        // ---- content ----
        const float contentX = pos.x + sideW + 28 * g_scale;
        const float contentW = size.x - sideW - 28 * g_scale - 24 * g_scale;
        const float footerH = 58.0f * g_scale;
        ImGui::SetCursorScreenPos(ImVec2(contentX, pos.y + pad));
        g_controlWidth = std::min(300.0f * g_scale, contentW * 0.45f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 4 * g_scale));
        if (ImGui::BeginChild("content", ImVec2(contentW, size.y - pad - footerH), false, ImGuiWindowFlags_AlwaysUseWindowPadding)) {
            // leave room for the scrollbar so controls don't jump when it appears
            ImGui::PushItemWidth(-1);
            switch (g_page) {
            case kDisplay: pageDisplay(n); break;
            case kColor: pageColor(n); break;
            case kGraphics: pageGraphics(n, s_atStart); break;
            case kMouse: pageMouse(n); break;
            case kMods: pageMods(n); break;
            case kOverlay: pageOverlay(n); break;
            case kAudio: pageAudio(n, s_atStart); break;
            case kControls: pageControls(n); break;
            case kAbout: pageAbout(n); break;
            }
            ImGui::PopItemWidth();
            ImGui::Dummy(ImVec2(0, 8 * g_scale));
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        // ---- footer ----
        const float fy = pos.y + size.y - footerH;
        dl->AddLine(ImVec2(pos.x + sideW, fy), ImVec2(pos.x + size.x, fy), kRowLine);
        const float by = fy + (footerH - ImGui::GetFrameHeight()) * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(contentX, by));
        if (pillButton("Restore defaults")) {
            auto mods = n.mods;
            n = UserSettings{};
            n.mods = mods;   // keep the installed mods and their order
        }
        const float doneW = 110 * g_scale;
        ImGui::SetCursorScreenPos(ImVec2(pos.x + size.x - 24 * g_scale - doneW, by));
        if (pillButton("Done", true, doneW)) close = true;
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::GetStyle() = backup;

    if (!sameSettings(n, s)) {
        settingsSet(n);
        applyToRenderer(n);
    }
    if (close)
        s_open = false;
}

} // namespace cafe
