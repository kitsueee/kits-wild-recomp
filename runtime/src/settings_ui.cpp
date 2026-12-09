// In-game settings menu (F1). Drawn with Dear ImGui in the renderer's overlay pass; every change is
// applied immediately and saved to settings.ini.
#include "Common/precompiled.h"
#include "settings.h"
#include "config/CemuConfig.h"
#include "WindowSystem.h"
#include "imgui/imgui_extension.h"

#include <imgui.h>
#include <atomic>
#include <cmath>

namespace cafe {

namespace {
std::atomic<bool> s_open{false};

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

void helpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

bool sliderWithReset(const char* label, float* v, float lo, float hi, float def, const char* fmt = "%.2f") {
    ImGui::PushID(label);
    bool changed = ImGui::SliderFloat(label, v, lo, hi, fmt);
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset")) { *v = def; changed = true; }
    ImGui::PopID();
    return changed;
}

void bindingRow(const char* action, const char* keyboard, const char* controller) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(action);
    ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(keyboard);
    ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(controller);
}

bool sameSettings(const UserSettings& a, const UserSettings& b) {
    const auto &da = a.display, &db = b.display;
    const auto &ca = a.color, &cb = b.color;
    return da.fullscreen == db.fullscreen && da.vsync == db.vsync && da.upscaleFilter == db.upscaleFilter &&
           da.downscaleFilter == db.downscaleFilter && da.stretch == db.stretch &&
           ca.brightness == cb.brightness && ca.contrast == cb.contrast && ca.saturation == cb.saturation &&
           ca.gamma == cb.gamma && ca.warmth == cb.warmth && ca.red == cb.red && ca.green == cb.green && ca.blue == cb.blue &&
           a.graphics.fastPipelines == b.graphics.fastPipelines && a.graphics.waitForShaders == b.graphics.waitForShaders &&
           a.graphics.shaderPopups == b.graphics.shaderPopups &&
           a.overlay.position == b.overlay.position && a.overlay.fps == b.overlay.fps &&
           a.overlay.drawcalls == b.overlay.drawcalls && a.overlay.vram == b.overlay.vram;
}

void applyTheme() {
    static bool done = false;
    if (done) return;
    done = true;
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 8.0f;
    st.FrameRounding = 5.0f;
    st.GrabRounding = 5.0f;
    st.TabRounding = 5.0f;
    st.WindowPadding = ImVec2(16, 14);
    st.FramePadding = ImVec2(10, 6);
    st.ItemSpacing = ImVec2(10, 9);
    ImVec4* c = st.Colors;
    const ImVec4 accent(0.16f, 0.62f, 0.58f, 1.0f);
    const ImVec4 accentHover(0.22f, 0.72f, 0.67f, 1.0f);
    c[ImGuiCol_WindowBg] = ImVec4(0.07f, 0.09f, 0.10f, 0.96f);
    c[ImGuiCol_TitleBg] = ImVec4(0.07f, 0.09f, 0.10f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.10f, 0.14f, 0.15f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.18f, 0.19f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.24f, 0.25f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.20f, 0.28f, 0.29f, 1.0f);
    c[ImGuiCol_Tab] = ImVec4(0.12f, 0.16f, 0.17f, 1.0f);
    c[ImGuiCol_TabHovered] = accentHover;
    c[ImGuiCol_TabActive] = accent;
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.20f, 0.21f, 1.0f);
    c[ImGuiCol_ButtonHovered] = accentHover;
    c[ImGuiCol_ButtonActive] = accent;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = accentHover;
    c[ImGuiCol_CheckMark] = accentHover;
    c[ImGuiCol_Header] = ImVec4(0.14f, 0.20f, 0.21f, 1.0f);
    c[ImGuiCol_HeaderHovered] = accentHover;
    c[ImGuiCol_HeaderActive] = accent;
    c[ImGuiCol_Separator] = ImVec4(0.20f, 0.26f, 0.27f, 1.0f);
}
} // namespace

bool settingsUiIsOpen() { return s_open.load(); }
void settingsUiToggle() { s_open = !s_open.load(); }

void settingsUiRender() {
    UserSettings s = settingsGet();
    applyToRenderer(s);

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
    const float scale = std::max(1.0f, h / 900.0f);
    ImFont* font = ImGui_GetFont(std::round(17.0f * scale));
    if (!font)
        return; // font is created before the next frame

    applyTheme();
    ImGui::PushFont(font);
    const ImVec2 size(std::min(w * 0.9f, 760.0f * scale), std::min(h * 0.9f, 620.0f * scale));
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowFocus();
    bool open = true;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("Settings  (F1 to close)", &open, flags)) {
        UserSettings n = s;
        const float labelWidth = ImGui::GetFontSize() * 14.0f;
        if (ImGui::BeginTabBar("tabs")) {
            if (ImGui::BeginTabItem("Display")) {
                ImGui::PushItemWidth(labelWidth);
                ImGui::Checkbox("Fullscreen", &n.display.fullscreen);
                helpMarker("Borderless fullscreen on the current monitor. F11 also toggles it.");
                const char* vsyncNames[] = {"Off", "On", "On (low latency, mailbox)"};
                ImGui::Combo("VSync", &n.display.vsync, vsyncNames, 3);
                helpMarker("Off can tear. The game's own speed is not affected: it still runs at its normal 30 fps.");
                const char* filters[] = {"Bilinear (smooth)", "Bicubic (sharper)", "Bicubic Hermite", "Nearest (pixelated)"};
                ImGui::Combo("Upscaling filter", &n.display.upscaleFilter, filters, 4);
                helpMarker("Used when the window is larger than the game's 1280x720 image.");
                ImGui::Combo("Downscaling filter", &n.display.downscaleFilter, filters, 4);
                helpMarker("Used when the window is smaller than the game's image.");
                ImGui::Checkbox("Stretch to window", &n.display.stretch);
                helpMarker("Off keeps the 16:9 picture with black bars when the window has a different shape.");
                ImGui::PopItemWidth();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Color")) {
                ImGui::TextWrapped("Adjusts the final picture. Changes show immediately.");
                ImGui::Spacing();
                ImGui::PushItemWidth(labelWidth);
                sliderWithReset("Brightness", &n.color.brightness, 0.5f, 1.5f, 1.0f);
                sliderWithReset("Contrast", &n.color.contrast, 0.5f, 1.5f, 1.0f);
                sliderWithReset("Saturation", &n.color.saturation, 0.0f, 2.0f, 1.0f);
                sliderWithReset("Gamma", &n.color.gamma, 0.5f, 2.0f, 1.0f);
                helpMarker("Above 1 lifts dark areas, below 1 deepens them.");
                sliderWithReset("Warmth", &n.color.warmth, -1.0f, 1.0f, 0.0f);
                helpMarker("Negative is cooler and bluer, positive is warmer and more orange. Try -0.1 to -0.3 if the picture looks too orange.");
                ImGui::Separator();
                ImGui::TextUnformatted("Channels");
                sliderWithReset("Red", &n.color.red, 0.5f, 1.5f, 1.0f);
                sliderWithReset("Green", &n.color.green, 0.5f, 1.5f, 1.0f);
                sliderWithReset("Blue", &n.color.blue, 0.5f, 1.5f, 1.0f);
                ImGui::PopItemWidth();
                ImGui::Spacing();
                if (ImGui::Button("Reset all colors"))
                    n.color = ColorSettings{};
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Graphics")) {
                ImGui::Checkbox("Fast-linked pipelines", &n.graphics.fastPipelines);
                helpMarker("Builds pipelines from reusable parts, which cuts shader stutter. Needs a GPU driver with VK_EXT_graphics_pipeline_library (recent NVIDIA, AMD and Intel drivers have it).");
                if (n.graphics.fastPipelines != s.graphics.fastPipelines || ImGui::IsItemHovered())
                    ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.35f, 1.0f), "Takes effect after restarting the game.");
                ImGui::Checkbox("Never skip drawing while shaders compile", &n.graphics.waitForShaders);
                helpMarker("On: nothing pops in late, but the game can pause briefly the first time it sees a new shader.\nOff: no pauses, but a new object can appear a moment late.");
                ImGui::Checkbox("Show shader compiling popups", &n.graphics.shaderPopups);
                helpMarker("Shows a small notice in the corner while new shaders and pipelines are being built.");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Overlay")) {
                ImGui::PushItemWidth(labelWidth);
                const char* positions[] = {"Off", "Top left", "Top right", "Bottom left", "Bottom right"};
                ImGui::Combo("Stats overlay", &n.overlay.position, positions, 5);
                ImGui::PopItemWidth();
                ImGui::BeginDisabled(n.overlay.position == 0);
                ImGui::Checkbox("Frame rate", &n.overlay.fps);
                ImGui::Checkbox("Draw calls per frame", &n.overlay.drawcalls);
                ImGui::Checkbox("Video memory use", &n.overlay.vram);
                ImGui::EndDisabled();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Audio")) {
                ImGui::TextWrapped("Sound isn't implemented yet. Volume and output settings will appear here once it is.");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Controls")) {
                ImGui::TextWrapped("Keyboard and the first connected controller both work at the same time. Changing the layout isn't supported yet.");
                ImGui::Spacing();
                if (ImGui::BeginTable("bindings", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                                      ImVec2(0, ImGui::GetContentRegionAvail().y))) {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("Wii U GamePad");
                    ImGui::TableSetupColumn("Keyboard");
                    ImGui::TableSetupColumn("Controller");
                    ImGui::TableHeadersRow();
                    bindingRow("Left stick", "W A S D", "Left stick");
                    bindingRow("Right stick (camera)", "I J K L", "Right stick");
                    bindingRow("A", "Enter", "A / Cross");
                    bindingRow("B", "Backspace", "B / Circle");
                    bindingRow("X", "X", "X / Square");
                    bindingRow("Y", "Y", "Y / Triangle");
                    bindingRow("L / R", "Q / E", "LB / RB");
                    bindingRow("ZL / ZR", "1 / 3", "LT / RT");
                    bindingRow("+ (pause menu)", "P", "Start / Menu");
                    bindingRow("- (map)", "M", "Back / View");
                    bindingRow("Left stick click", "F", "Left stick click");
                    bindingRow("Right stick click", "H", "Right stick click");
                    bindingRow("D-pad", "Arrow keys", "D-pad");
                    bindingRow("Settings menu", "F1", "-");
                    bindingRow("Fullscreen", "F11", "-");
                    bindingRow("GPU capture (debug)", "F9", "-");
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("About")) {
                ImGui::TextWrapped("The Legend of Zelda: Breath of the Wild, statically recompiled from the Wii U version (v1.5.0) and run natively on PC.");
                ImGui::Spacing();
                ImGui::TextWrapped("The game runs from your own dump of your own copy. No game files are included or downloaded.");
                ImGui::Spacing();
                ImGui::TextWrapped("Graphics, GX2 and shader translation are based on Cemu (MPL-2.0).");
                ImGui::Spacing();
                ImGui::TextWrapped("Settings are saved to settings.ini in the folder the game was started from.");
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        // bottom bar
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - ImGui::GetFrameHeightWithSpacing() - ImGui::GetStyle().WindowPadding.y);
        ImGui::Separator();
        if (ImGui::Button("Restore all defaults"))
            n = UserSettings{};
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - ImGui::CalcTextSize("Close").x - ImGui::GetStyle().FramePadding.x * 2);
        if (ImGui::Button("Close"))
            open = false;

        if (!sameSettings(n, s)) {
            settingsSet(n);
            applyToRenderer(n);
        }
    }
    ImGui::End();
    ImGui::PopFont();
    if (!open)
        s_open = false;
}

} // namespace cafe
