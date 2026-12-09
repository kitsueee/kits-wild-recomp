// Glue between the Cemu renderer and this runtime: the globals, memory helpers, timers,
// logging backend and OS hooks that Cemu's renderer expects from the rest of Cemu.
#include "Common/precompiled.h"
#include "runtime.h"
#include "config/CemuConfig.h"
#include "Cafe/GameProfile/GameProfile.h"
#include "Cafe/CafeSystem.h"
#include <chrono>

// ---- settings, game profile, state flags ----
CemuConfig& GetConfig() { static CemuConfig c; return c; }
std::unique_ptr<GameProfile> g_current_game_profile = std::make_unique<GameProfile>();
std::atomic_bool g_isGPUInitFinished = false;
std::mutex g_friend_notification_mutex;
std::vector<std::pair<std::string, int>> g_friend_notifications;

// ---- logging: Cemu log lines go to our log; only Force-type messages are enabled ----
uint64 s_loggingFlagMask = cemuLog_getFlag(LogType::Force) | cemuLog_getFlag(LogType::APIErrors);
bool cemuLog_log(LogType type, std::string_view text) {
    if (!cemuLog_isLoggingEnabled(type)) return false;
    std::string s(text);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    cafe::log(cafe::Log::Info, "[cemu] %s", s.c_str());
    return true;
}
bool cemuLog_log(LogType type, std::u8string_view text) { return cemuLog_log(type, std::string_view((const char*)text.data(), text.size())); }
void cemuLog_waitForFlush() {}

// ---- guest memory (Cemu maps virtual to physical 1:1, as do we) ----
uint8* memory_getPointerFromVirtualOffset(uint32 v) { return memory_base + v; }
uint8* memory_getPointerFromVirtualOffsetAllowNull(uint32 v) { return v ? memory_base + v : nullptr; }
uint8* memory_getPointerFromPhysicalOffset(uint32 p) { return memory_base + p; }
uint32 memory_getVirtualOffsetFromPointer(void* p) { return p ? uint32((uint8*)p - memory_base) : 0; }
uint32 memory_virtualToPhysical(uint32 v) { return v; }
uint32 memory_physicalToVirtual(uint32 p) { return p; }
void memory_writeU32(uint32 a, uint32 v) { *(uint32*)(memory_base + a) = _swapEndianU32(v); }
void memory_writeU64(uint32 a, uint64 v) { *(uint64*)(memory_base + a) = _swapEndianU64(v); }
void memory_writeU16(uint32 a, uint16 v) { *(uint16*)(memory_base + a) = _swapEndianU16(v); }
void memory_writeU8(uint32 a, uint8 v) { memory_base[a] = v; }
uint32 memory_readU32(uint32 a) { return _swapEndianU32(*(uint32*)(memory_base + a)); }
uint64 memory_readU64(uint32 a) { return _swapEndianU64(*(uint64*)(memory_base + a)); }
uint16 memory_readU16(uint32 a) { return _swapEndianU16(*(uint16*)(memory_base + a)); }
uint8 memory_readU8(uint32 a) { return memory_base[a]; }

MMURange::MMURange(const uint32 base, const uint32 sz, MMU_MEM_AREA_ID id, const std::string_view n, MFLAG f)
    : baseAddress(base), initSize(sz), name(n), flags(f), areaId(id), size(sz), m_isMapped(true) {}
MMURange mmuRange_MEM1{0xF4000000, 0x02000000, MMU_MEM_AREA_ID::MEM1, "MEM1"};
// IOSU static data area: never mapped here (snd_core only uses the COS static data area)
MMURange mmuRange_IOSU_AREA{0xFE000000, 0x01000000, MMU_MEM_AREA_ID::SHAREDDATA, "IOSU area (unused)"};
MMURange mmuRange_MEM2{0x10000000, 0x40000000, MMU_MEM_AREA_ID::MEM2_DATA, "MEM2"};
MMURange mmuRange_SHARED_AREA{0xF8000000, 0x02000000, MMU_MEM_AREA_ID::SHAREDDATA, "SHARED_AREA", MMURange::FLAG_MAP_EARLY};
MMURange mmuRange_FGBUCKET{0xE0000000, 0x04000000, MMU_MEM_AREA_ID::FGBUCKET, "FGBUCKET"};

// OS-owned memory for the GPU core (index arrays, shared area)
MPTR coreinit_allocFromSysArea(uint32 size, uint32 align) { return cafe::runtimeAlloc(size, std::max<uint32>(align, 4)); }
void coreinit_freeToSysArea(MPTR) {}   // the runtime's system area is never freed (allocations are made once)
// microphone (snd_core calls this every AX frame); there is no mic input
void mic_updateOnAXFrame() {}

// ---- timers ----
static uint64 hostNs() {
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    return (uint64)duration_cast<nanoseconds>(steady_clock::now() - start).count();
}
uint64 PPCTimer_getRawTsc() { return hostNs(); }
uint64 PPCTimer_tscToMicroseconds(uint64 t) { return t / 1000; }
uint64 PPCTimer_getFromRDTSC() { return ppcReadTimebase(); }
uint64 PPCInterpreter_getMainCoreCycleCounter() { return ppcReadTimebase() * 20; }   // core clock = 20x timer clock
PPCInterpreter_t* PPCInterpreter_getCurrentInstance() { return cafe::currentGuestContext(); }

// ---- host-to-guest calls (GX2 event callbacks) ----
uint32 PPCCoreCallbackWithArgs(MPTR function, const uint32* args, uint32 count) {
    thread_local uint32 stack = 0;
    if (!stack) stack = cafe::runtimeAlloc(0x10000, 0x20) + 0x10000;
    PPCContext ctx;
    cafe::initGuestCallContext(ctx, stack);
    for (uint32 i = 0; i < count && i < 8; i++) ctx.r[3 + i] = args[i];
    cafe::callGuest(ctx, function);
    return ctx.r[3];
}

// minimum vsyncs per flip (LatteTiming.cpp); 2 = 30 fps like the console, set by --fps
uint32 g_minSwapInterval = 2;

// F8 presses (window.cpp); written into watch.log as markers by the CAFE_WATCH_VS logger (LatteBufferData.cpp)
std::atomic<uint32> g_watchMarks{0};
