#include "controls.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace cafe {
namespace {

// Default PC layout. Breath of the Wild's GamePad roles: A interact, B sprint/cancel, X jump, Y attack,
// ZL lock-on, ZR draw the bow, R throw (hold), L Sheikah Slate rune, + inventory, - map.
const PadActionInfo kActions[kPadActionCount] = {
    {"a", "A", "Interact, pick up, talk, confirm", "E, Enter"},
    {"b", "B", "Sprint (hold), cancel, back", "Left Shift, Backspace"},
    {"x", "X", "Jump", "Space"},
    {"y", "Y", "Attack", "Mouse Left"},
    {"l", "L", "Use rune", "Q"},
    {"r", "R", "Throw weapon (hold)", "R"},
    {"zl", "ZL", "Lock on, shield (hold)", "Mouse Right"},
    {"zr", "ZR", "Draw and aim the bow (hold)", "Mouse Middle, F"},
    {"plus", "+", "Inventory and pause", "Tab"},
    {"minus", "-", "Map", "M"},
    {"dpad_up", "D-pad up", "Choose rune", "1, Up"},
    {"dpad_down", "D-pad down", "Whistle", "4, Down"},
    {"dpad_left", "D-pad left", "Choose shield", "Mouse 4, 3, Left"},
    {"dpad_right", "D-pad right", "Choose weapon", "Mouse 5, 2, Right"},
    {"left_stick_click", "Left stick click", "Crouch and sneak", "Left Ctrl, C"},
    {"right_stick_click", "Right stick click", "Right stick button", "V"},
    {"move_up", "Move forward", "Left stick up", "W"},
    {"move_down", "Move back", "Left stick down", "S"},
    {"move_left", "Move left", "Left stick left", "A"},
    {"move_right", "Move right", "Left stick right", "D"},
    {"camera_up", "Camera up", "Right stick up (the mouse also turns the camera)", "I"},
    {"camera_down", "Camera down", "Right stick down", "K"},
    {"camera_left", "Camera left", "Right stick left", "J"},
    {"camera_right", "Camera right", "Right stick right", "L"},
    {"pointer", "Pointer", "Hold to show the cursor (the inventory shows it by itself)", "Left Alt"},
    {"screenshot", "Screenshot", "Save a screenshot to the screenshots folder", "F12"},
    {"photo_mode", "Photo mode", "Free camera: move with the move keys, look with the mouse, up/down with jump/crouch", "P"},
};

struct Named { int code; const char* name; };
const Named kNames[] = {
    {GLFW_KEY_SPACE, "Space"}, {GLFW_KEY_APOSTROPHE, "Apostrophe"}, {GLFW_KEY_COMMA, "Comma"},
    {GLFW_KEY_MINUS, "Minus"}, {GLFW_KEY_PERIOD, "Period"}, {GLFW_KEY_SLASH, "Slash"},
    {GLFW_KEY_SEMICOLON, "Semicolon"}, {GLFW_KEY_EQUAL, "Equal"}, {GLFW_KEY_LEFT_BRACKET, "Left Bracket"},
    {GLFW_KEY_BACKSLASH, "Backslash"}, {GLFW_KEY_RIGHT_BRACKET, "Right Bracket"}, {GLFW_KEY_GRAVE_ACCENT, "Grave"},
    {GLFW_KEY_ESCAPE, "Escape"}, {GLFW_KEY_ENTER, "Enter"}, {GLFW_KEY_TAB, "Tab"}, {GLFW_KEY_BACKSPACE, "Backspace"},
    {GLFW_KEY_INSERT, "Insert"}, {GLFW_KEY_DELETE, "Delete"}, {GLFW_KEY_RIGHT, "Right"}, {GLFW_KEY_LEFT, "Left"},
    {GLFW_KEY_DOWN, "Down"}, {GLFW_KEY_UP, "Up"}, {GLFW_KEY_PAGE_UP, "Page Up"}, {GLFW_KEY_PAGE_DOWN, "Page Down"},
    {GLFW_KEY_HOME, "Home"}, {GLFW_KEY_END, "End"}, {GLFW_KEY_CAPS_LOCK, "Caps Lock"},
    {GLFW_KEY_LEFT_SHIFT, "Left Shift"}, {GLFW_KEY_LEFT_CONTROL, "Left Ctrl"}, {GLFW_KEY_LEFT_ALT, "Left Alt"},
    {GLFW_KEY_RIGHT_SHIFT, "Right Shift"}, {GLFW_KEY_RIGHT_CONTROL, "Right Ctrl"}, {GLFW_KEY_RIGHT_ALT, "Right Alt"},
    {GLFW_KEY_KP_ENTER, "Keypad Enter"}, {GLFW_KEY_KP_ADD, "Keypad Plus"}, {GLFW_KEY_KP_SUBTRACT, "Keypad Minus"},
    {kMouseButtonBase + GLFW_MOUSE_BUTTON_LEFT, "Mouse Left"}, {kMouseButtonBase + GLFW_MOUSE_BUTTON_RIGHT, "Mouse Right"},
    {kMouseButtonBase + GLFW_MOUSE_BUTTON_MIDDLE, "Mouse Middle"}, {kMouseButtonBase + 3, "Mouse 4"}, {kMouseButtonBase + 4, "Mouse 5"},
};

std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::atomic<bool> g_capture{false};
std::atomic<int> g_captured{-1};

} // namespace

const PadActionInfo& padActionInfo(int action) { return kActions[std::clamp(action, 0, kPadActionCount - 1)]; }

std::string inputName(int code) {
    for (auto& n : kNames) if (n.code == code) return n.name;
    if (code >= GLFW_KEY_A && code <= GLFW_KEY_Z) return std::string(1, char('A' + code - GLFW_KEY_A));
    if (code >= GLFW_KEY_0 && code <= GLFW_KEY_9) return std::string(1, char('0' + code - GLFW_KEY_0));
    if (code >= GLFW_KEY_F1 && code <= GLFW_KEY_F25) return "F" + std::to_string(code - GLFW_KEY_F1 + 1);
    if (code >= GLFW_KEY_KP_0 && code <= GLFW_KEY_KP_9) return "Keypad " + std::to_string(code - GLFW_KEY_KP_0);
    if (code >= kMouseButtonBase) return "Mouse " + std::to_string(code - kMouseButtonBase + 1);
    return "Key " + std::to_string(code);
}

int inputFromName(const std::string& raw) {
    std::string n = lower(trim(raw));
    if (n.empty()) return -1;
    for (auto& k : kNames) if (lower(k.name) == n) return k.code;
    if (n.size() == 1 && n[0] >= 'a' && n[0] <= 'z') return GLFW_KEY_A + (n[0] - 'a');
    if (n.size() == 1 && n[0] >= '0' && n[0] <= '9') return GLFW_KEY_0 + (n[0] - '0');
    if (n[0] == 'f' && n.size() <= 3 && std::isdigit((unsigned char)n[1])) {
        int f = std::atoi(n.c_str() + 1);
        if (f >= 1 && f <= 25) return GLFW_KEY_F1 + f - 1;
    }
    if (n.rfind("keypad ", 0) == 0 && n.size() == 8 && std::isdigit((unsigned char)n[7])) return GLFW_KEY_KP_0 + (n[7] - '0');
    if (n.rfind("mouse ", 0) == 0 && std::isdigit((unsigned char)n[6])) {
        int b = std::atoi(n.c_str() + 6);
        if (b >= 1 && b <= 8) return kMouseButtonBase + b - 1;
    }
    if (n.rfind("key ", 0) == 0) return std::atoi(n.c_str() + 4);
    return -1;
}

std::vector<int> parseInputs(const std::string& list) {
    std::vector<int> out;
    std::stringstream ss(list);
    std::string item;
    while (std::getline(ss, item, ',')) {
        int c = inputFromName(item);
        if (c >= 0 && std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    }
    return out;
}

std::string formatInputs(const std::vector<int>& codes) {
    std::string s;
    for (size_t i = 0; i < codes.size(); i++) { if (i) s += ", "; s += inputName(codes[i]); }
    return s;
}

std::vector<std::vector<int>> defaultBindings() {
    std::vector<std::vector<int>> b(kPadActionCount);
    for (int i = 0; i < kPadActionCount; i++) b[i] = parseInputs(kActions[i].defaults);
    return b;
}

void bindCaptureStart() { g_captured = -1; g_capture = true; }
void bindCaptureCancel() { g_capture = false; g_captured = -1; }
bool bindCaptureActive() { return g_capture.load(); }
int bindCaptureTake() { return g_captured.exchange(-1); }
void bindCaptureReport(int code) {
    if (!g_capture.load()) return;
    g_captured = code;
    g_capture = false;
}

} // namespace cafe
