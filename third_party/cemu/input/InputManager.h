// Stand-in for Cemu's InputManager.h (botw-recomp, MIT): the renderer's overlays see no controllers.
#pragma once
#include "Common/precompiled.h"
class InputManager {
public:
    static constexpr int kMaxController = 8;
    struct Controller { std::string get_profile_name() const { return {}; } bool is_battery_low() const { return false; } };
    struct VPadController { bool is_screen_active() const { return false; } bool is_screen_active_toggle() const { return false; } };
    static InputManager& instance() { static InputManager m; return m; }
    std::shared_ptr<Controller> get_controller(size_t) const { return nullptr; }
    std::shared_ptr<VPadController> get_vpad_controller(size_t) const { return nullptr; }
};
