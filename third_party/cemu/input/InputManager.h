// Stand-in for Cemu's InputManager.h (botw-recomp, MIT): the renderer's overlays see no controllers.
#pragma once
#include "Common/precompiled.h"
class InputManager {
public:
    static constexpr int kMaxController = 8;
    struct Controller { bool is_start_down() const { return false; } bool is_a_down() const { return false; } bool is_b_down() const { return false; } bool is_left_down() const { return false; } bool is_right_down() const { return false; } bool is_up_down() const { return false; } bool is_down_down() const { return false; } std::string get_profile_name() const { return {}; } bool is_battery_low() const { return false; } };
    struct VPadController { bool is_start_down() const { return false; } bool is_a_down() const { return false; } bool is_b_down() const { return false; } bool is_left_down() const { return false; } bool is_right_down() const { return false; } bool is_up_down() const { return false; } bool is_down_down() const { return false; } bool is_screen_active() const { return false; } bool is_screen_active_toggle() const { return false; } };
    static InputManager& instance() { static InputManager m; return m; }
    std::shared_ptr<Controller> get_controller(size_t) const { return nullptr; }
    struct Pos { int x = -1, y = -1; };
    Pos get_mouse_position(bool) const { return {}; }
    std::optional<Pos> get_left_down_mouse_info(bool* pad) const { if (pad) *pad = false; return std::nullopt; }
    std::shared_ptr<VPadController> get_vpad_controller(size_t) const { return nullptr; }
};
