// Stand-in for Cemu's coreinit_Time.h (botw-recomp, MIT)
#pragma once
#include "Common/precompiled.h"
uint64_t ppcReadTimebase();
namespace coreinit {
namespace EspressoTime {
    constexpr uint64 TIMER_CLOCK = 62156250;
    inline uint64 ConvertNsToTimerTicks(uint64 ns) { return ns * TIMER_CLOCK / 1000000000ull; }
    inline uint64 GetTimerClock() { return TIMER_CLOCK; }
}
inline uint64 OSGetSystemTime() { return ppcReadTimebase(); }
inline uint64 OSGetTime() { return ppcReadTimebase(); }
inline uint32 OSGetCoreId() { return PPCInterpreter_getCurrentCoreIndex(); }
}
