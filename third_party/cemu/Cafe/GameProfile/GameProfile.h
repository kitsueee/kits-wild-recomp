// Stand-in for Cemu's GameProfile.h (botw-recomp, MIT): BotW's Cemu game profile settings.
#pragma once
#include "config/CemuConfig.h"
class GameProfile {
public:
    AccurateShaderMulOption GetAccurateShaderMul() const { return AccurateShaderMulOption::True; }
};
extern std::unique_ptr<GameProfile> g_current_game_profile;
