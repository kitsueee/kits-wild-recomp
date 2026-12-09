// Stand-in for Cemu's CafeSystem.h (botw-recomp, MIT)
#pragma once
#include "Common/precompiled.h"
namespace CafeSystem {
enum class TitleCompatibility { None, TekkenTagTournament2 };
inline uint64 GetForegroundTitleId() { return 0x00050000101C9400ull; }
inline TitleCompatibility GetForegroundTitleCompatibility() { return TitleCompatibility::None; }
inline bool IsTitleRunning() { return true; }
inline uint32 GetRPXHashBase() { return 0; } // only used for per-game workarounds that do not apply to BotW
inline std::string GetMlcStoragePath(uint64 titleId) { return fmt::format("mlc01/usr/title/{:08x}/{:08x}", uint32(titleId >> 32), uint32(titleId)); }
}

extern std::atomic_bool g_isGPUInitFinished;
