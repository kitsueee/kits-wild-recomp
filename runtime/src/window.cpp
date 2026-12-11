#include <atomic>
#include <cstring>
// Main window (GLFW) behind Cemu's WindowSystem interface, which the Vulkan renderer uses
// for its surface, sizes and a few key states.
#include "Common/precompiled.h"
#include "runtime.h"
#include "WindowSystem.h"
#include "settings.h"
#include "controls.h"
#include <chrono>
#include <mutex>

#include <GLFW/glfw3.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#include <algorithm>
#include <cmath>
#include <mutex>
extern std::atomic<uint32> g_watchMarks; // cemu_glue.cpp: F8 markers for the CAFE_WATCH_VS log
// Native handle getters from glfw3native.h, declared directly: that header pulls in X11 /
// Windows headers whose macros clash with Cemu's platform header.
extern "C" {
#if defined(_WIN32)
void* glfwGetWin32Window(GLFWwindow* window);
#else
void* glfwGetX11Display(void);
unsigned long glfwGetX11Window(GLFWwindow* window);
#endif
}

namespace {
WindowSystem::WindowInfo g_info;
GLFWwindow* g_window = nullptr;
void updateSizes();
std::atomic<float> g_mouseX{-1}, g_mouseY{-1}, g_wheel{0};
std::atomic<bool> g_mouseL{false}, g_mouseR{false};
bool g_isFullscreen = false;
std::atomic<bool> g_focused{true};
// mouse look: raw movement accumulated while the cursor is captured
std::mutex g_lookMutex;
double g_lookDx = 0, g_lookDy = 0, g_lastCurX = 0, g_lastCurY = 0;
bool g_lookCaptured = false;
std::atomic<int64_t> g_lookLastTakeMs{0};
int64_t nowMsW() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::atomic<bool> g_pointerHeld{false};   // pointer key held: cursor shown
std::atomic<bool> g_screenshotRequested{false};   // screenshot key pressed, taken by main.cpp
void updateMouseCapture() {
    const auto st = cafe::settingsGet();
    const bool want = st.mouse.enabled && g_focused.load() && !cafe::settingsUiIsOpen() && !g_pointerHeld.load();
    std::lock_guard lock(g_lookMutex);
    if (want != g_lookCaptured) {
        g_lookCaptured = want;
        if (want) {
            glfwSetInputMode(g_window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            if (glfwRawMouseMotionSupported()) glfwSetInputMode(g_window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
        } else {
            glfwSetInputMode(g_window, GLFW_RAW_MOUSE_MOTION, GLFW_FALSE);
            glfwSetInputMode(g_window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
        }
        glfwGetCursorPos(g_window, &g_lastCurX, &g_lastCurY);
        g_lookDx = g_lookDy = 0;
    }
    // if the game isn't taking the movement (paused, menu, loading), don't let it pile up into a jump later
    if (nowMsW() - g_lookLastTakeMs.load() > 150) g_lookDx = g_lookDy = 0;
}
int g_windowedX = 100, g_windowedY = 100, g_windowedW = 1280, g_windowedH = 720;

void setFullscreen(bool on) {
    if (on == g_isFullscreen || !g_window) return;
    if (on) {
        glfwGetWindowPos(g_window, &g_windowedX, &g_windowedY);
        glfwGetWindowSize(g_window, &g_windowedW, &g_windowedH);
        // the monitor the window is mostly on
        int count = 0;
        GLFWmonitor** monitors = glfwGetMonitors(&count);
        GLFWmonitor* best = glfwGetPrimaryMonitor();
        int bestArea = -1;
        int wx = g_windowedX, wy = g_windowedY, ww = g_windowedW, wh = g_windowedH;
        for (int i = 0; i < count; i++) {
            int mx, my;
            glfwGetMonitorPos(monitors[i], &mx, &my);
            const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
            if (!mode) continue;
            int ox = std::max(0, std::min(wx + ww, mx + mode->width) - std::max(wx, mx));
            int oy = std::max(0, std::min(wy + wh, my + mode->height) - std::max(wy, my));
            if (ox * oy > bestArea) { bestArea = ox * oy; best = monitors[i]; }
        }
        const GLFWvidmode* mode = glfwGetVideoMode(best);
        if (!mode) return;
        glfwSetWindowMonitor(g_window, best, 0, 0, mode->width, mode->height, mode->refreshRate);
    } else {
        glfwSetWindowMonitor(g_window, nullptr, g_windowedX, g_windowedY, g_windowedW, g_windowedH, 0);
    }
    g_isFullscreen = on;
    g_info.is_fullscreen = on;
    updateSizes();
}

void updateSizes() {
    int w, h, fw, fh;
    glfwGetWindowSize(g_window, &w, &h);
    glfwGetFramebufferSize(g_window, &fw, &fh);
    g_info.width = w; g_info.height = h;
    g_info.phys_width = fw; g_info.phys_height = fh;
    float sx = 1.0f, sy = 1.0f;
    glfwGetWindowContentScale(g_window, &sx, &sy);
    g_info.dpi_scale = sx;
}
}

namespace cafe {
bool windowCreate(int width, int height, const char* title) {
    if (!glfwInit()) { log(Log::Error, "could not initialise the window system (GLFW)"); return false; }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);   // Vulkan renders into it
    g_window = glfwCreateWindow(width, height, title, nullptr, nullptr);
    if (!g_window) { log(Log::Error, "could not create the window"); return false; }
    WindowSystem::WindowHandleInfo h{};
#if defined(_WIN32)
    h.backend = WindowSystem::WindowHandleInfo::Backend::Windows;
    h.surface = glfwGetWin32Window(g_window);
#else
    h.backend = WindowSystem::WindowHandleInfo::Backend::X11;
    h.display = glfwGetX11Display();
    h.surface = (void*)(uintptr_t)glfwGetX11Window(g_window);
#endif
    g_info.window_main = h;
    g_info.canvas_main = h;
    g_info.pad_open = false;
    g_info.app_active = true;
    g_info.is_fullscreen = false;
    updateSizes();
    glfwSetFramebufferSizeCallback(g_window, [](GLFWwindow*, int, int) { updateSizes(); });
    glfwSetWindowFocusCallback(g_window, [](GLFWwindow*, int focused) { g_info.app_active = focused != 0; g_focused = focused != 0; });
    glfwSetKeyCallback(g_window, [](GLFWwindow*, int key, int, int action, int) {
        if (action == GLFW_REPEAT) return;
        g_info.set_keystate(uint32(key), action == GLFW_PRESS);
        if (action != GLFW_PRESS) return;
        if (key == GLFW_KEY_F1)
            cafe::settingsUiToggle();
        else if (key == GLFW_KEY_ESCAPE && cafe::settingsUiIsOpen())
            cafe::settingsUiToggle();
        else if (key == GLFW_KEY_F7)
            cafe::stickProbeScanNow();
        else if (key == GLFW_KEY_F11) {
            auto st = cafe::settingsGet();
            st.display.fullscreen = !st.display.fullscreen;
            cafe::settingsSet(st);
        }
    });
    glfwSetCursorPosCallback(g_window, [](GLFWwindow*, double x, double y) {
        {
            std::lock_guard lock(g_lookMutex);
            if (g_lookCaptured) {
                g_lookDx += x - g_lastCurX;
                g_lookDy += y - g_lastCurY;
            }
            g_lastCurX = x;
            g_lastCurY = y;
        }
        // window coordinates -> framebuffer pixels (they differ with display scaling)
        float sx = g_info.width > 0 ? float(g_info.phys_width) / float(g_info.width) : 1.0f;
        float sy = g_info.height > 0 ? float(g_info.phys_height) / float(g_info.height) : 1.0f;
        g_mouseX = float(x) * sx;
        g_mouseY = float(y) * sy;
    });
    glfwSetMouseButtonCallback(g_window, [](GLFWwindow*, int button, int action, int) {
        if (button == GLFW_MOUSE_BUTTON_LEFT) g_mouseL = action == GLFW_PRESS;
        if (button == GLFW_MOUSE_BUTTON_RIGHT) g_mouseR = action == GLFW_PRESS;
    });
    glfwSetScrollCallback(g_window, [](GLFWwindow*, double, double dy) {
        float cur = g_wheel.load();
        while (!g_wheel.compare_exchange_weak(cur, cur + float(dy))) {}
    });
    glfwSetCursorEnterCallback(g_window, [](GLFWwindow*, int entered) {
        if (!entered) { g_mouseX = -1; g_mouseY = -1; }
    });
    setFullscreen(cafe::settingsGet().display.fullscreen);
    // list controllers so run.log shows whether a controller was seen and has a button mapping
    auto describe = [](int j, const char* what) {
        const char* name = glfwGetJoystickName(j);
        const char* gp = glfwJoystickIsGamepad(j) ? glfwGetGamepadName(j) : nullptr;
        cafe::log(cafe::Log::Info, "controller %s: slot %d \"%s\" guid %s -> %s", what, j, name ? name : "?",
                  glfwGetJoystickGUID(j) ? glfwGetJoystickGUID(j) : "?",
                  gp ? gp : "NO GAMEPAD MAPPING (buttons can't be read by label)");
    };
    for (int j = GLFW_JOYSTICK_1; j <= GLFW_JOYSTICK_LAST; j++)
        if (glfwJoystickPresent(j)) describe(j, "found");
    glfwSetJoystickCallback([](int j, int event) {
        if (event == GLFW_CONNECTED) {
            const char* name = glfwGetJoystickName(j);
            const char* gp = glfwJoystickIsGamepad(j) ? glfwGetGamepadName(j) : nullptr;
            cafe::log(cafe::Log::Info, "controller connected: slot %d \"%s\" -> %s", j, name ? name : "?", gp ? gp : "NO GAMEPAD MAPPING");
        } else {
            cafe::log(cafe::Log::Info, "controller disconnected: slot %d", j);
        }
    });
    (void)describe;
    return true;
}

// ---- input: keyboard + first connected controller, mapped to the Wii U GamePad ----
namespace {
enum : uint32_t {
    VPAD_A = 0x8000, VPAD_B = 0x4000, VPAD_X = 0x2000, VPAD_Y = 0x1000,
    VPAD_LEFT = 0x0800, VPAD_RIGHT = 0x0400, VPAD_UP = 0x0200, VPAD_DOWN = 0x0100,
    VPAD_ZL = 0x0080, VPAD_ZR = 0x0040, VPAD_L = 0x0020, VPAD_R = 0x0010,
    VPAD_PLUS = 0x0008, VPAD_MINUS = 0x0004, VPAD_HOME = 0x0002,
    VPAD_STICK_R = 0x00020000, VPAD_STICK_L = 0x00040000,
    VPAD_L_UP = 0x10000000, VPAD_L_DOWN = 0x08000000, VPAD_L_LEFT = 0x40000000, VPAD_L_RIGHT = 0x20000000,
    VPAD_R_UP = 0x01000000, VPAD_R_DOWN = 0x00800000, VPAD_R_LEFT = 0x04000000, VPAD_R_RIGHT = 0x02000000,
};
std::mutex g_padMutex;
cafe::PadState g_pad;


void samplePad() {
    cafe::PadState p;
    auto key = [](int k) { return glfwGetKey(g_window, k) == GLFW_PRESS; };
    // keyboard and mouse buttons, through the bindings in settings.ini [controls] (F1 > Controls)
    static std::vector<std::vector<int>> s_binds = cafe::defaultBindings();
    static auto s_bindsAt = std::chrono::steady_clock::time_point{};
    if (auto now = std::chrono::steady_clock::now(); now - s_bindsAt > std::chrono::milliseconds(250)) {
        s_bindsAt = now;
        auto b = cafe::settingsGet().binds;
        s_binds = b.size() == size_t(cafe::kPadActionCount) ? b : cafe::defaultBindings();
    }
    const bool mouseButtonsLive = cafe::mouseLookCaptured();   // only while the game has the mouse
    auto down = [&](int code) {
        if (code >= cafe::kMouseButtonBase)
            return mouseButtonsLive && glfwGetMouseButton(g_window, code - cafe::kMouseButtonBase) == GLFW_PRESS;
        return code >= 0 && glfwGetKey(g_window, code) == GLFW_PRESS;
    };
    auto held = [&](cafe::PadAction a) {
        for (int c : s_binds[int(a)]) if (down(c)) return true;
        return false;
    };
    using PA = cafe::PadAction;
    const struct { PA a; uint32_t bit; } buttonActions[] = {
        {PA::A, VPAD_A}, {PA::B, VPAD_B}, {PA::X, VPAD_X}, {PA::Y, VPAD_Y}, {PA::L, VPAD_L}, {PA::R, VPAD_R},
        {PA::ZL, VPAD_ZL}, {PA::ZR, VPAD_ZR}, {PA::Plus, VPAD_PLUS}, {PA::Minus, VPAD_MINUS},
        {PA::DpadUp, VPAD_UP}, {PA::DpadDown, VPAD_DOWN}, {PA::DpadLeft, VPAD_LEFT}, {PA::DpadRight, VPAD_RIGHT},
        {PA::LeftStickClick, VPAD_STICK_L}, {PA::RightStickClick, VPAD_STICK_R},
    };
    // touch pointer: while held the cursor is shown and a left click touches the GamePad screen at that spot
    // (the picture area, with the black bars left out); mouse buttons don't press game buttons meanwhile
    {
        // the pointer key, or the inventory being open (Settings > Mouse: cursor in menus)
        static bool s_menuPointer = true;
        static auto s_menuAt = std::chrono::steady_clock::time_point{};
        if (auto now = std::chrono::steady_clock::now(); now - s_menuAt > std::chrono::milliseconds(500)) {
            s_menuAt = now;
            s_menuPointer = cafe::settingsGet().mouse.menuPointer;
        }
        const bool pointer = held(PA::Pointer) || (s_menuPointer && cafe::menuIsOpen());
        g_pointerHeld = pointer;
        if (false && pointer && glfwGetMouseButton(g_window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {   // touches: unused for now
            double cx, cy;
            int ww, wh;
            glfwGetCursorPos(g_window, &cx, &cy);
            glfwGetWindowSize(g_window, &ww, &wh);
            double iw = ww, ih = wh, ix = 0, iy = 0;
            if (!cafe::settingsGet().display.stretch && ww > 0 && wh > 0) {
                if (ww * 9 > wh * 16) { iw = wh * 16.0 / 9.0; ix = (ww - iw) / 2; }
                else { ih = ww * 9.0 / 16.0; iy = (wh - ih) / 2; }
            }
            if (iw > 0 && ih > 0) {
                p.touch = true;
                p.tx = float(std::clamp((cx - ix) / iw, 0.0, 1.0));
                p.ty = float(std::clamp((cy - iy) / ih, 0.0, 1.0));
            }
        }
        // inventory pointer (menu_click.cpp): hover moves the highlight, clicks press A / B
        static bool s_left = false, s_right = false;
        const bool left = pointer && glfwGetMouseButton(g_window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        const bool right = pointer && glfwGetMouseButton(g_window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
        float hx = 0, hy = 0;
        bool hasPos = false;
        if (pointer) {
            // the real cursor position inside the window's client area (not GLFW's virtual one, which keeps
            // counting while the cursor is captured for mouse look)
            double cx = 0, cy = 0;
            int ww = 0, wh = 0;
#if defined(_WIN32)
            HWND hwnd = (HWND)glfwGetWin32Window(g_window);
            POINT pt;
            RECT rc;
            if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt) && GetClientRect(hwnd, &rc)) {
                cx = pt.x; cy = pt.y; ww = rc.right - rc.left; wh = rc.bottom - rc.top;
            }
#else
            glfwGetCursorPos(g_window, &cx, &cy);
            glfwGetWindowSize(g_window, &ww, &wh);
#endif
            double iw = ww, ih = wh, ix = 0, iy = 0;
            if (!cafe::settingsGet().display.stretch && ww > 0 && wh > 0) {
                if (ww * 9 > wh * 16) { iw = wh * 16.0 / 9.0; ix = (ww - iw) / 2; }
                else { ih = ww * 9.0 / 16.0; iy = (wh - ih) / 2; }
            }
            if (iw > 0 && ih > 0 && cx >= ix && cy >= iy && cx <= ix + iw && cy <= iy + ih) {
                hasPos = true;
                hx = float((cx - ix) / iw * 1280.0);
                hy = float((cy - iy) / ih * 720.0);
            }
        }
        cafe::menuPointer(pointer, hasPos, hx, hy, left && !s_left, right && !s_right);
        s_left = left;
        s_right = right;
    }
    for (auto& b : buttonActions) if (held(b.a)) p.buttons |= b.bit;
    const uint32_t kbBits = p.buttons;   // from keyboard/mouse bindings (for CAFE_INPUT_DEBUG)
    p.lx = float(held(PA::MoveRight)) - float(held(PA::MoveLeft));
    p.ly = float(held(PA::MoveUp)) - float(held(PA::MoveDown));
    p.rx = float(held(PA::CameraRight)) - float(held(PA::CameraLeft));
    p.ry = float(held(PA::CameraUp)) - float(held(PA::CameraDown));
    // menu "press a key": report the next newly pressed key or mouse button. The previous state is tracked all
    // the time, so a click that started the capture doesn't count as the new binding.
    {
        static bool s_prev[GLFW_KEY_LAST + 1 + 8] = {};
        bool now[GLFW_KEY_LAST + 1 + 8] = {};
        const bool active = cafe::bindCaptureActive();
        if (active) {
            for (int k = GLFW_KEY_SPACE; k <= GLFW_KEY_LAST; k++) now[k] = glfwGetKey(g_window, k) == GLFW_PRESS;
            for (int m = 0; m < 8; m++) now[GLFW_KEY_LAST + 1 + m] = glfwGetMouseButton(g_window, m) == GLFW_PRESS;
            for (int k = GLFW_KEY_SPACE; k <= GLFW_KEY_LAST + 8; k++)
                if (now[k] && !s_prev[k]) {
                    cafe::bindCaptureReport(k > GLFW_KEY_LAST ? cafe::kMouseButtonBase + (k - GLFW_KEY_LAST - 1) : k);
                    break;
                }
        } else {
            // cheap while not capturing: only the mouse buttons matter for "started by a click"
            for (int m = 0; m < 8; m++) now[GLFW_KEY_LAST + 1 + m] = glfwGetMouseButton(g_window, m) == GLFW_PRESS;
        }
        memcpy(s_prev, now, sizeof now);
    }
    // first controller with a gamepad mapping (Xbox, PlayStation, Switch Pro, ...)
    static cafe::ControllerSettings s_pad;
    static auto s_padAt = std::chrono::steady_clock::time_point{};
    if (auto now = std::chrono::steady_clock::now(); now - s_padAt > std::chrono::milliseconds(500)) {
        s_padAt = now;
        s_pad = cafe::settingsGet().controller;
    }
    // round dead zone, rescaled so the stick still reaches 1.0, and anything past "outer" counts as all the way
    auto stick = [&](float x, float y, float& ox, float& oy) {
        const float m = std::sqrt(x * x + y * y);
        const float dz = s_pad.deadzone, out = std::max(s_pad.outer, dz + 0.05f);
        if (m <= dz) { ox = oy = 0.0f; return; }
        const float scaled = std::min(1.0f, (m - dz) / (out - dz));
        ox = std::clamp(x / m * scaled, -1.0f, 1.0f);
        oy = std::clamp(y / m * scaled, -1.0f, 1.0f);
    };
    for (int j = GLFW_JOYSTICK_1; j <= GLFW_JOYSTICK_LAST; j++) {
        GLFWgamepadstate gs;
        if (!glfwJoystickIsGamepad(j) || !glfwGetGamepadState(j, &gs)) continue;
        // GLFW names face buttons by position (Xbox layout: A bottom, B right, X left, Y top)
        const bool pos = s_pad.byPosition;
        struct { int b; uint32_t bit; } btn[] = {
            {GLFW_GAMEPAD_BUTTON_A, pos ? VPAD_B : VPAD_A}, {GLFW_GAMEPAD_BUTTON_B, pos ? VPAD_A : VPAD_B},
            {GLFW_GAMEPAD_BUTTON_X, pos ? VPAD_Y : VPAD_X}, {GLFW_GAMEPAD_BUTTON_Y, pos ? VPAD_X : VPAD_Y},
            {GLFW_GAMEPAD_BUTTON_LEFT_BUMPER, VPAD_L}, {GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER, VPAD_R},
            {GLFW_GAMEPAD_BUTTON_BACK, VPAD_MINUS}, {GLFW_GAMEPAD_BUTTON_START, VPAD_PLUS},
            {GLFW_GAMEPAD_BUTTON_LEFT_THUMB, VPAD_STICK_L}, {GLFW_GAMEPAD_BUTTON_RIGHT_THUMB, VPAD_STICK_R},
            {GLFW_GAMEPAD_BUTTON_DPAD_UP, VPAD_UP}, {GLFW_GAMEPAD_BUTTON_DPAD_DOWN, VPAD_DOWN},
            {GLFW_GAMEPAD_BUTTON_DPAD_LEFT, VPAD_LEFT}, {GLFW_GAMEPAD_BUTTON_DPAD_RIGHT, VPAD_RIGHT},
        };
        for (auto& b : btn) if (gs.buttons[b.b] == GLFW_PRESS) p.buttons |= b.bit;
        if (gs.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] > 0.0f) p.buttons |= VPAD_ZL;    // triggers rest at -1
        if (gs.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] > 0.0f) p.buttons |= VPAD_ZR;
        float lx, ly, rx, ry;
        stick(gs.axes[GLFW_GAMEPAD_AXIS_LEFT_X], -gs.axes[GLFW_GAMEPAD_AXIS_LEFT_Y], lx, ly);   // GLFW: down is +, Wii U: up is +
        stick(gs.axes[GLFW_GAMEPAD_AXIS_RIGHT_X], -gs.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y], rx, ry);
        auto pick = [](float kb, float pad) { return kb != 0.0f ? kb : pad; };
        p.lx = pick(p.lx, lx); p.ly = pick(p.ly, ly);
        p.rx = pick(p.rx, rx); p.ry = pick(p.ry, ry);
        // run.log: the biggest raw stick values seen, every few seconds while a stick is moving
        static float s_maxL = 0, s_maxR = 0;
        static auto s_logAt = std::chrono::steady_clock::now();
        const float mL = std::hypot(gs.axes[GLFW_GAMEPAD_AXIS_LEFT_X], gs.axes[GLFW_GAMEPAD_AXIS_LEFT_Y]);
        const float mR = std::hypot(gs.axes[GLFW_GAMEPAD_AXIS_RIGHT_X], gs.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y]);
        s_maxL = std::max(s_maxL, mL); s_maxR = std::max(s_maxR, mR);
        if (auto now = std::chrono::steady_clock::now(); now - s_logAt > std::chrono::seconds(5)) {
            s_logAt = now;
            if (s_maxL > 0.3f || s_maxR > 0.3f)
                cafe::log(cafe::Log::Info, "controller \"%s\": furthest stick push in the last 5 s: left %.2f, right %.2f (1.00 = all the way)",
                          glfwGetGamepadName(j), s_maxL, s_maxR);
            s_maxL = s_maxR = 0;
        }
        break;
    }
    {   // photo mode: the move/camera/jump/crouch/run inputs fly the free camera; the game gets no input meanwhile
        static bool s_photoKey = false;
        const bool pk = held(PA::PhotoMode);
        if (pk && !s_photoKey && !cafe::settingsUiIsOpen() && (cafe::photoModeOn() || !cafe::menuIsOpen())) cafe::photoModeToggle();
        s_photoKey = pk;
        if (cafe::photoModeOn()) {
            cafe::PhotoInput in;
            in.moveX = p.lx; in.moveY = p.ly; in.lookX = p.rx; in.lookY = p.ry;
            in.up = float((p.buttons & VPAD_X) ? 1 : 0) - float((p.buttons & VPAD_STICK_L) ? 1 : 0);
            in.fast = (p.buttons & VPAD_B) != 0;
            cafe::photoModeSetInput(in);
            p = cafe::PadState{};
        }
    }
    {   // screenshot key: picked up by the main loop (main.cpp)
        static bool s_shot = false;
        const bool shot = held(PA::Screenshot);
        if (shot && !s_shot) g_screenshotRequested = true;
        s_shot = shot;
    }
    const uint32_t beforeSteps = p.buttons;
    cafe::menuClickApply(p);   // queued inventory moves from a click
    const uint32_t stepBits = p.buttons & ~beforeSteps;
    // stick directions also show up as buttons on the real GamePad
    if (p.lx < -0.5f) p.buttons |= VPAD_L_LEFT;  if (p.lx > 0.5f) p.buttons |= VPAD_L_RIGHT;
    if (p.ly > 0.5f) p.buttons |= VPAD_L_UP;     if (p.ly < -0.5f) p.buttons |= VPAD_L_DOWN;
    if (p.rx < -0.5f) p.buttons |= VPAD_R_LEFT;  if (p.rx > 0.5f) p.buttons |= VPAD_R_RIGHT;
    if (p.ry > 0.5f) p.buttons |= VPAD_R_UP;     if (p.ry < -0.5f) p.buttons |= VPAD_R_DOWN;
    // F8 drops a marker into watch.log (CAFE_WATCH_VS), e.g. "the foliage just went crazy"
    static bool s_f8 = false;
    bool f8 = key(GLFW_KEY_F8);
    if (f8 && !s_f8) { g_watchMarks++; cafe::log(cafe::Log::Info, "marker %u", g_watchMarks.load()); }
    s_f8 = f8;
    // F9 arms a one-frame GPU capture (debugging)
    static bool s_f9 = false;
    bool f9 = key(GLFW_KEY_F9);
    if (f9 && !s_f9) cafe::gpuCaptureRequest();
    s_f9 = f9;
    // ignore input while another window has focus (CAFE_INPUT_ALWAYS=1 turns this off)
    static const bool s_always = getenv("CAFE_INPUT_ALWAYS") != nullptr;
    bool focused = glfwGetWindowAttrib(g_window, GLFW_FOCUSED) != 0;
    if (!focused && !s_always) p = cafe::PadState{};
    if (cafe::settingsUiIsOpen()) p = cafe::PadState{};   // the settings menu has the input
    static const bool s_debug = getenv("CAFE_INPUT_DEBUG") != nullptr;
    static uint32_t s_lastButtons = 0;
    if (s_debug && p.buttons != s_lastButtons)
        cafe::log(cafe::Log::Info, "input: buttons %08x (focused %d) sticks %.2f %.2f %.2f %.2f  [keys/mouse %08x, controller %08x, menu clicks %08x, pointer %d, menu %u]",
                  p.buttons, focused, p.lx, p.ly, p.rx, p.ry, kbBits & p.buttons, p.buttons & ~kbBits & ~stepBits & 0xFFFF, stepBits,
                  g_pointerHeld.load() ? 1 : 0, cafe::menuState());
    s_lastButtons = p.buttons;
    std::lock_guard<std::mutex> lk(g_padMutex);
    g_pad = p;
}
}

// Updated by the focus callback on the window's thread: asking Windows from another thread (the audio
// thread) always reports "not focused", which muted all sound.
bool windowIsFocused() { return g_focused.load(); }

void mouseLookTake(float& dx, float& dy) {
    std::lock_guard lock(g_lookMutex);
    dx = float(g_lookDx);
    dy = float(g_lookDy);
    g_lookDx = g_lookDy = 0;
    g_lookLastTakeMs = nowMsW();
}
bool mouseLookCaptured() { std::lock_guard lock(g_lookMutex); return g_lookCaptured; }

MouseState windowGetMouse() {
    MouseState m;
    m.x = g_mouseX; m.y = g_mouseY;
    m.left = g_mouseL; m.right = g_mouseR;
    m.wheel = g_wheel.exchange(0.0f);
    return m;
}
MouseState windowPeekMouse() {
    MouseState m;
    m.x = g_mouseX; m.y = g_mouseY;
    m.left = g_mouseL; m.right = g_mouseR;
    return m;
}

PadState inputGetPad() { std::lock_guard<std::mutex> lk(g_padMutex); return g_pad; }

// Pumps window events and samples input; returns false once the window was closed.
bool windowPump() {
    if (!g_window) return true;
    glfwPollEvents();
    setFullscreen(settingsGet().display.fullscreen);
    updateMouseCapture();
    samplePad();
    return !glfwWindowShouldClose(g_window);
}

void windowDestroy() {
    if (g_window) glfwDestroyWindow(g_window);
    glfwTerminate();
    g_window = nullptr;
}
} // namespace cafe

// ---- Cemu WindowSystem interface ----
namespace WindowSystem {
WindowInfo& GetWindowInfo() { return g_info; }
void GetWindowPhysSize(int& w, int& h) { w = g_info.phys_width; h = g_info.phys_height; }
void GetPadWindowPhysSize(int& w, int& h) { w = 0; h = 0; }
double GetWindowDPIScale() { return g_info.dpi_scale; }
double GetPadDPIScale() { return 1.0; }
bool IsPadWindowOpen() { return false; }
bool IsKeyDown(PlatformKeyCodes key) {
    switch (key) {
    case PlatformKeyCodes::LCONTROL: return g_info.get_keystate(GLFW_KEY_LEFT_CONTROL);
    case PlatformKeyCodes::RCONTROL: return g_info.get_keystate(GLFW_KEY_RIGHT_CONTROL);
    case PlatformKeyCodes::TAB: return false;   // Cemu shows the GamePad screen while Tab is held; Tab is a game key here
    case PlatformKeyCodes::ESCAPE: return g_info.get_keystate(GLFW_KEY_ESCAPE);
    }
    return false;
}
void UpdateWindowTitles(bool, bool, double fps) {
    // window titles must be changed from the main thread; remember the value for the pump
    static double lastFps = 0;
    lastFps = fps;
    (void)lastFps;
}
}

namespace cafe { bool screenshotKeyTaken() { return g_screenshotRequested.exchange(false); } }
