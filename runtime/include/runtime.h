// Native runtime for recompiled Cafe OS (Wii U) executables.
#pragma once
#include <functional>
#include "ppc_context.h"
#include <cstdarg>
#include <cstdint>
#include <string>
#include <vector>

namespace cafe {

// ---- guest memory ----
// The 32-bit guest address space is reserved as one 4 GiB host range; regions are committed on demand.
extern uint8_t* g_base;
bool memoryInit();
bool memoryCommit(uint32_t addr, uint32_t size);
inline uint8_t* gptr(uint32_t a) { return g_base + a; }
inline uint32_t gaddr(const void* p) { return uint32_t((const uint8_t*)p - g_base); }

// Guest memory areas (following Cemu's map)
constexpr uint32_t TEXT_AREA        = 0x02000000;
constexpr uint32_t RUNTIME_AREA     = 0x0E000000;   // data imports, OS objects owned by the runtime
constexpr uint32_t RUNTIME_AREA_END = 0x0FC00000;
constexpr uint32_t HLE_THUNK_BASE   = 0x0E800000;   // fake code addresses for host functions (never dereferenced)
constexpr uint32_t HLE_THUNK_END    = 0x0E900000;
constexpr uint32_t MEM2_START       = 0x10000000;
constexpr uint32_t MEM2_END         = 0x50000000;
constexpr uint32_t OVERLAY_START    = 0xA0000000;   // optional arena, committed when the game enables it
constexpr uint32_t OVERLAY_SIZE     = 0x1C000000;
constexpr uint32_t FG_BUCKET_START  = 0xE0000000;
constexpr uint32_t FG_BUCKET_SIZE   = 0x04000000;
constexpr uint32_t MEM1_START       = 0xF4000000;
constexpr uint32_t MEM1_END         = 0xF6000000;

// OS-private objects in the runtime area (never freed)
uint32_t runtimeAlloc(uint32_t size, uint32_t align = 32);
// Cafe OS heaps (implemented in hle_coreinit_mem.cpp)
void     heapInitDefault(uint32_t arenaStart, uint32_t arenaEnd);
uint32_t defaultHeapAlloc(uint32_t size, uint32_t align = 0x40);
void     defaultHeapFree(uint32_t addr);

// ---- big-endian guest memory access ----
inline uint32_t rd32(uint32_t a) { return PPC_BSWAP32(*(uint32_t*)gptr(a)); }
inline uint16_t rd16(uint32_t a) { return PPC_BSWAP16(*(uint16_t*)gptr(a)); }
inline uint8_t  rd8(uint32_t a)  { return *gptr(a); }
inline void wr32(uint32_t a, uint32_t v) { *(uint32_t*)gptr(a) = PPC_BSWAP32(v); }
inline void wr16(uint32_t a, uint16_t v) { *(uint16_t*)gptr(a) = PPC_BSWAP16(v); }
inline void wr8(uint32_t a, uint8_t v)   { *gptr(a) = v; }
inline const char* gstr(uint32_t a) { return a ? (const char*)gptr(a) : "(null)"; }

// ---- HLE (host implementations of Cafe OS functions) ----
using HleFunc = void (*)(PPCContext& ctx, uint8_t* base);
void hleRegister(const char* lib, const char* name, HleFunc f);
HleFunc hleFind(const char* lib, const char* name);
// Give a host function a guest code address so the game can call it through a pointer.
uint32_t hleThunk(HleFunc f, const char* debugName);
struct HleRegistrar { HleRegistrar(const char* l, const char* n, HleFunc f) { hleRegister(l, n, f); } };

#define HLE_FUNC(lib, name) \
    static void hle_##lib##_##name(PPCContext& ctx, uint8_t* base); \
    static cafe::HleRegistrar hleReg_##lib##_##name(#lib, #name, hle_##lib##_##name); \
    static void hle_##lib##_##name(PPCContext& ctx, [[maybe_unused]] uint8_t* base)

// Argument / return helpers for HLE functions (PowerPC EABI: r3..r10, f1..f8)
#define ARG(n) (ctx.r[3 + (n)])
#define ARGF(n) (ctx.f[1 + (n)].ps0)
#define RET(v) do { ctx.r[3] = (uint32_t)(v); return; } while (0)
#define RET64(v) do { uint64_t __v = (uint64_t)(v); ctx.r[3] = uint32_t(__v >> 32); ctx.r[4] = uint32_t(__v); return; } while (0)

// Call a guest function (by guest address) from host code, preserving the caller's registers.
void callGuest(PPCContext& ctx, uint32_t func);

// ---- logging ----
enum class Log { Info, Warn, Error, Hle, Game };
void log(Log kind, const char* fmt, ...);
std::string formatGuest(PPCContext& ctx, uint32_t fmtAddr, int firstGpr, int firstFpr);
std::string formatGuestVa(uint32_t fmtAddr, uint32_t vaList);
extern bool g_traceHle;
extern bool g_rendererEnabled;   // false with --headless: GPU commands are discarded

// ---- loading ----
struct LoadedExecutable {
    uint32_t entry = 0, sdaBase = 0, sda2Base = 0, stackSize = 0, loadEnd = 0;
    uint32_t textStart = 0, textEnd = 0;
};
bool loadExecutable(const std::string& rpxPath, LoadedExecutable& out);

// ---- threads (hle_coreinit_thread.cpp) ----
void initContext(PPCContext& ctx, uint32_t stackTop, uint32_t sda, uint32_t sda2);
// A fresh context with the game's small-data registers, for host-initiated guest calls
void initGuestCallContext(PPCContext& ctx, uint32_t stackTop);
void threadsInit(uint32_t sda, uint32_t sda2);
// Run the game's entry point on a new main thread (core 1) and wait for it.
int  runMainThread(uint32_t entry, uint32_t argc, uint32_t argv, uint32_t stackSize, bool wait = true);
bool mainThreadFinished();
void dumpGuestThreads();
void startGuestServiceThread(uint32_t core, std::function<void(PPCContext&, uint32_t)> body);
int  mainThreadResult();
// The game flushed CPU writes to [addr, addr+size): lets the renderer's buffer cache reload the range
// (Cemu's LatteBufferCache_notifyDCFlush; a no-op without the renderer). hle_gx2.cpp
void gpuNotifyCpuWrite(uint32_t addr, uint32_t size);

// window (window.cpp)
bool windowCreate(int width, int height, const char* title);
bool windowPump();
// GamePad input sampled by windowPump (keyboard + first connected controller); VPAD button bits
struct PadState {
    uint32_t buttons = 0; float lx = 0, ly = 0, rx = 0, ry = 0;
    bool touch = false; float tx = 0, ty = 0;   // GamePad touch screen: position 0..1 across the picture
};
PadState inputGetPad();
bool screenshotKeyTaken();   // the screenshot key was pressed (window.cpp)
// inventory point-and-click (menu_click.cpp): a click in 1280x720 picture coordinates, and the queued moves
void menuPointer(bool held, bool hasPos, float mx, float my, bool leftClick, bool rightClick);
void menuClickApply(PadState& p);
bool menuIsOpen();   // pause menu / inventory open (game flag)
uint32_t menuState();
bool menuOnSystemTab(); // the flag's value: 0 playing, 1 inventory, other screens to be learned
// F9: capture the next frame's draws to capture/capture_NNN.txt (gpu_capture.cpp)
void gpuCaptureRequest();
void windowDestroy();
uint32_t currentThreadAddr();
// Guest context of the current host thread (set while guest code runs; service threads can set it permanently).
PPCContext* currentGuestContext();
void fsLogRecentOpens();   // hle_coreinit_fs.cpp: the last files opened, for crash reports
void stallReport(PPCContext* frameCtx);
std::string frameHotspotsTake();   // hooks.cpp: the frame thread's most frequent last call sites since the last call   // core.cpp: logs where a stuck thread is (stack, system calls)
// wait profile: time game threads spend blocked, by kind / thread / caller (logged every few seconds)
void waitProfileAdd(const char* kind, uint32_t thread, uint32_t lr, uint64_t ns);
std::string waitProfileTake(double seconds);
// game folders (base, update[, dlc]): from the command line, settings.ini [game] or a folder picker
bool resolveGameFolders(std::vector<std::string>& dirs);
void inventorySlotProbeStep();
void inventorySlotTestStep();
void inventoryHighlightWatch();
void menuProbeStep();
void systemListProbeStep();
void systemOptionLive();   // menu_probe.cpp (CAFE_STICK_PROBE=invslot, F7)
bool importSave(const std::string& from);   // copies a save folder into ./save (backs up the current one)
std::string pickSaveFolder();               // Windows folder picker; empty elsewhere or when cancelled
void setCurrentGuestContext(PPCContext* ctx);
// Audio (audio_glue.cpp)
void sndCoreRegister();
void h264Register();   // Cemu's h264 library (movies)
void axFrameTick();
uint64_t axFrameCount();
int audioVolumeNow();
bool windowIsFocused();
void stickProbeScanNow();
// Entry hooks (hooks.cpp): capture the arguments (r3..r10) of hooked game functions for a short time.
constexpr int kMaxHookCaptures = 16;
struct HookCapture { uint32_t func; uint32_t r[8]; };
void hookCaptureStart();
bool mouseLookPitchStick(float& ry);
bool mouseLookPitchFallback(float& ry);   // hooks.cpp: up/down as right stick for cameras that hold their own angle   // hooks.cpp: stick up/down that steers the camera to the mouse's elevation
void mouseLookPitchResync();
void cameraKickRequest();   // CAFE_STICK_PROBE=camkick + F7: turn the camera 30 degrees inside its update
void cameraKickSetFields(const std::vector<uint32_t>& controllerOffsets);
int hookCaptureStop(const HookCapture** out);
void watchStart(const std::vector<uint32_t>& guestAddrs, int seconds);   // debugging watchpoints (core.cpp, Windows)   // debugging: CAFE_STICK_PROBE (hle_misc.cpp)
uint32_t currentCoreId();
uint64_t nsToTicks(uint64_t ns);
uint64_t ticksToNs(uint64_t ticks);
// Start a host thread with a large native stack (recompiled code recurses on the host stack).
void startHostThread(void (*fn)(void*), void* arg, size_t stackBytes);

// ---- title files (base game + update + DLC layered) ----
void fsSetTitleRoots(const std::vector<std::string>& contentRootsLowToHigh, const std::string& aocRoot);
bool fsResolve(const std::string& guestPath, std::string& hostPath);   // "/vol/content/..." -> host file
bool fsHasDlc();
void fsAddModRoots(const std::vector<std::string>& contentHighToLow, const std::vector<std::string>& aocHighToLow);
// Call a registered HLE function by name with the current register contents (used for forwarding).
void hleForward(PPCContext& ctx, const char* lib, const char* name);

} // namespace cafe
