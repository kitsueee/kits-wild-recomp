// Main window (GLFW) behind Cemu's WindowSystem interface, which the Vulkan renderer uses
// for its surface, sizes and a few key states.
#include "Common/precompiled.h"
#include "runtime.h"
#include "WindowSystem.h"

#include <GLFW/glfw3.h>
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
    glfwSetWindowFocusCallback(g_window, [](GLFWwindow*, int focused) { g_info.app_active = focused != 0; });
    glfwSetKeyCallback(g_window, [](GLFWwindow*, int key, int, int action, int) {
        if (action == GLFW_REPEAT) return;
        g_info.set_keystate(uint32(key), action == GLFW_PRESS);
    });
    return true;
}

// Pumps window events; returns false once the window was closed.
bool windowPump() {
    if (!g_window) return true;
    glfwPollEvents();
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
    case PlatformKeyCodes::TAB: return g_info.get_keystate(GLFW_KEY_TAB);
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
