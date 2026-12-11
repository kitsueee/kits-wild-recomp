// Keyboard and mouse bindings: which keys and mouse buttons press which Wii U GamePad button or stick direction.
// Saved in settings.ini [controls] as "<action> = <input>, <input>" and changed in the settings menu (Controls).
#pragma once
#include <string>
#include <vector>

namespace cafe {

enum class PadAction : int {
    A, B, X, Y, L, R, ZL, ZR, Plus, Minus,
    DpadUp, DpadDown, DpadLeft, DpadRight, LeftStickClick, RightStickClick,
    MoveUp, MoveDown, MoveLeft, MoveRight,
    CameraUp, CameraDown, CameraLeft, CameraRight,
    Pointer,   // hold: show the cursor (inventory point-and-click)
    Screenshot,
    PhotoMode,
    Count
};
constexpr int kPadActionCount = int(PadAction::Count);

struct PadActionInfo {
    const char* key;         // settings.ini name
    const char* label;       // shown in the menu
    const char* gameUse;     // what Breath of the Wild does with it
    const char* defaults;    // default inputs, comma-separated
};
const PadActionInfo& padActionInfo(int action);

// Inputs are GLFW key codes; mouse buttons are kMouseButtonBase + GLFW mouse button (0 = left, 1 = right, 2 = middle).
constexpr int kMouseButtonBase = 1000;
std::string inputName(int code);                 // "E", "Space", "Mouse Left", ...
int inputFromName(const std::string& name);      // -1 if unknown
std::vector<int> parseInputs(const std::string& list);
std::string formatInputs(const std::vector<int>& codes);
std::vector<std::vector<int>> defaultBindings();

// Menu "press a key" capture: the window thread reports the next newly pressed key or mouse button.
void bindCaptureStart();
void bindCaptureCancel();
bool bindCaptureActive();
int bindCaptureTake();     // -1 while nothing pressed yet; then the code (once)
void bindCaptureReport(int code);   // window thread

} // namespace cafe
