// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// GX2 pieces not taken directly from Cemu: the command buffer writer (same interface as
// Cemu's GX2_Command.h), display lists, context state, scan buffers / swap, fences, timing,
// queries, plus registration of the Cemu GX2 modules in third_party/cemu.
// GX2CalcTVSize / GX2CalcDRCSize and the scan buffer setup are adapted from Cemu's GX2.cpp.
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LattePM4.h"
#include "Cafe/OS/libs/gx2/GX2.h"
#include "Cafe/OS/libs/gx2/GX2_Surface.h"
#include "Cafe/OS/libs/gx2/GX2_Resource.h"
#include "Cafe/OS/libs/gx2/GX2_Misc.h"
#include "Cafe/OS/libs/gx2/GX2_Event.h"
#include "Cafe/OS/libs/TCL/TCL.h"
#include <condition_variable>
#include <deque>
#include <chrono>
#include <thread>
#include <cstring>
#include "settings.h"
#include "Cafe/HW/Latte/Core/LatteTiming.h"
#include <algorithm>
#include <string>
#include "Cafe/HW/Latte/Core/LatteBufferCache.h"
#include "Cafe/OS/libs/gx2/GX2_Surface_Copy.h"
#include "Cafe/OS/libs/gx2/GX2_Query.h"
extern uint32 g_minSwapInterval;  // cemu_glue.cpp: minimum vsyncs per flip (--fps)
extern std::atomic<uint32> g_drawSkipStats[8]; // VulkanRendererCore.cpp (debug)

uint8* memory_base = nullptr;

uint32 PPCInterpreter_getCurrentCoreIndex() { return cafe::currentCoreId() % 3; }
namespace coreinit { uint32 __OSGetProcessSDKVersion() { return 21301; } }

// GX2 module init functions from the Cemu sources
namespace GX2 {
void GX2SurfaceInit(); void GX2TextureInit(); void GX2ShaderInit(); void GX2StateInit();
void GX2DrawInit(); void GX2BlitInit(); void GX2StreamoutInit();
}
// legacy exports implemented in the Cemu sources (registered by GX2.cpp in Cemu)
void gx2Export_GX2InitColorBufferRegs(PPCInterpreter_t*); void gx2Export_GX2InitDepthBufferRegs(PPCInterpreter_t*);
void gx2Export_GX2SetColorBuffer(PPCInterpreter_t*); void gx2Export_GX2SetDepthBuffer(PPCInterpreter_t*);
void gx2Export_GX2SetDRCBuffer(PPCInterpreter_t*); void gx2Export_GX2MarkScanBufferCopied(PPCInterpreter_t*);

namespace cafe {
bool g_rendererEnabled = true;
std::atomic<uint64_t> g_gx2SubmittedWords{0};
static std::atomic<uint64> s_lastSubmitTs{0};
// Hands a finished command buffer to the GPU core as an indirect-buffer packet.
// Returns the retire timestamp (reached once the GPU has processed it).
uint64 gpuSubmit(uint32 addr, uint32 numU32) {
    g_gx2SubmittedWords += numU32;
    if (!g_rendererEnabled) return 0;
    uint32be cmd[4];
    cmd[0] = pm4HeaderType3(IT_INDIRECT_BUFFER_PRIV, 3);
    cmd[1] = addr; cmd[2] = 0; cmd[3] = numU32;
    betype<TCL::TCLSubmissionFlag> flags = TCL::TCLSubmissionFlag::USE_RETIRED_MARKER;
    uint64be ts = 0;
    TCL::TCLSubmitToRing(cmd, 4, &flags, &ts);
    s_lastSubmitTs = ts;
    return ts;
}
void gpuWaitIdle() {
    if (!g_rendererEnabled) return;
    TCL::TCLWaitTimestamp(TCL::TCLTimestampId::TIMESTAMP_LAST_BUFFER_RETIRED, s_lastSubmitTs, 0);
}
}

// ------------------------------------------------------------------ command buffers
// Each core writes into a pool of buffers; a buffer is reused only after the GPU retired it.
namespace GX2 {
GX2PerCoreCBState s_perCoreCBState[Espresso::CORE_COUNT];
static constexpr uint32 MAIN_CB_U32S = 0x40000;   // 1 MiB per buffer
static constexpr int CB_POOL = 4;
static uint32 s_buffers[Espresso::CORE_COUNT][CB_POOL];
static uint64 s_bufferRetireTs[Espresso::CORE_COUNT][CB_POOL];
static int s_curBuffer[Espresso::CORE_COUNT];
static uint32 s_displayListStart[Espresso::CORE_COUNT];
static uint64 s_submitCount = 0;

static void beginMainBuffer(uint32 core, bool rotate = true) {
    if (rotate) {
        int next = (s_curBuffer[core] + 1) % CB_POOL;
        if (cafe::g_rendererEnabled && s_bufferRetireTs[core][next])
            TCL::TCLWaitTimestamp(TCL::TCLTimestampId::TIMESTAMP_LAST_BUFFER_RETIRED, s_bufferRetireTs[core][next], 0);
        s_curBuffer[core] = next;
    }
    auto& cb = s_perCoreCBState[core];
    cb.bufferPtr = (uint32be*)(memory_base + s_buffers[core][s_curBuffer[core]]);
    cb.bufferSizeInU32s = MAIN_CB_U32S;
    cb.currentWritePtr = cb.bufferPtr;
    cb.isDisplayList = false;
}

void GX2CommandInit() {
    for (uint32 c = 0; c < Espresso::CORE_COUNT; c++) {
        for (int i = 0; i < CB_POOL; i++) { s_buffers[c][i] = cafe::runtimeAlloc(MAIN_CB_U32S * 4, 0x100); s_bufferRetireTs[c][i] = 0; }
        s_curBuffer[c] = 0;
        beginMainBuffer(c, false);
    }
}

void GX2Command_Flush(uint32 /*numU32sForNextBuffer*/, bool /*triggerMarker*/) {
    uint32 core = PPCInterpreter_getCurrentCoreIndex();
    auto& cb = s_perCoreCBState[core];
    if (cb.isDisplayList) return;
    uint32 n = uint32(cb.currentWritePtr - cb.bufferPtr);
    if (!n) return;
    s_bufferRetireTs[core][s_curBuffer[core]] = cafe::gpuSubmit(s_buffers[core][s_curBuffer[core]], n);
    s_submitCount++;
    beginMainBuffer(core);
}

void GX2ReserveCmdSpace(uint32 reserved) {
    uint32 core = PPCInterpreter_getCurrentCoreIndex();
    auto& cb = s_perCoreCBState[core];
    uint32 used = uint32(cb.currentWritePtr - cb.bufferPtr);
    if (used + reserved <= cb.bufferSizeInU32s) return;
    if (cb.isDisplayList) { cafe::log(cafe::Log::Warn, "GX2: display list overflow"); return; }
    GX2Command_Flush(reserved, false);
}

uint64 GX2GetLastSubmittedTimeStamp() { return s_submitCount; }
uint64 GX2GetRetiredTimeStamp() { return s_submitCount; }
bool GX2WaitTimeStamp(uint64) { return true; }

void GX2BeginDisplayListEx(MEMPTR<void> addr, uint32 size, bool) {
    uint32 core = PPCInterpreter_getCurrentCoreIndex();
    auto& cb = s_perCoreCBState[core];
    if (!cb.isDisplayList) GX2Command_Flush(0, false);
    cb.bufferPtr = (uint32be*)addr.GetPtr();
    cb.bufferSizeInU32s = size / 4;
    cb.currentWritePtr = cb.bufferPtr;
    cb.isDisplayList = true;
    s_displayListStart[core] = addr.GetMPTR();
}
void GX2BeginDisplayList(MEMPTR<void> addr, uint32 size) { GX2BeginDisplayListEx(addr, size, false); }
uint32 GX2EndDisplayList(MEMPTR<void>) {
    uint32 core = PPCInterpreter_getCurrentCoreIndex();
    auto& cb = s_perCoreCBState[core];
    if (!cb.isDisplayList) return 0;
    uint32 bytes = uint32(cb.currentWritePtr - cb.bufferPtr) * 4;
    // pad to 32 bytes with type-2 filler packets, as the real GX2 does
    while (bytes & 31) { *cb.currentWritePtr++ = 0x80000000; bytes += 4; }
    beginMainBuffer(core, false);   // the main buffer was flushed when the display list began
    return bytes;
}
bool GX2GetDisplayListWriteStatus() { return s_perCoreCBState[PPCInterpreter_getCurrentCoreIndex()].isDisplayList; }
void GX2CallDisplayList(MPTR addr, uint32 size) {
    if (!addr || !size) return;
    GX2ReserveCmdSpace(4);
    gx2WriteGather_submit(pm4HeaderType3(IT_INDIRECT_BUFFER_PRIV, 3), addr, 0u, size / 4);
}
void GX2DirectCallDisplayList(void* addr, uint32 size) { GX2CallDisplayList(memory_getVirtualOffsetFromPointer(addr), size); }
void GX2CopyDisplayList(MEMPTR<uint32be> addr, uint32 size) {
    uint32 n = size / 4;
    GX2ReserveCmdSpace(n);
    auto& cb = s_perCoreCBState[PPCInterpreter_getCurrentCoreIndex()];
    memcpy(cb.currentWritePtr, addr.GetPtr(), n * 4);
    cb.currentWritePtr += n;
}
void GX2GetCurrentDisplayList(uint32be* addrOut, uint32be* sizeOut) {
    uint32 core = PPCInterpreter_getCurrentCoreIndex();
    auto& cb = s_perCoreCBState[core];
    if (addrOut) *addrOut = cb.isDisplayList ? s_displayListStart[core] : 0;
    if (sizeOut) *sizeOut = cb.isDisplayList ? cb.bufferSizeInU32s * 4 : 0;
}
void GX2PatchDisplayList(MEMPTR<void>, uint32, MEMPTR<void>, uint32) {}
} // namespace GX2

void gx2WriteGather_submitU32AsBE(uint32 v) { gx2WriteGather_submit(uint32be(v)); }
void gx2WriteGather_submitU32AsLE(uint32 v) { gx2WriteGather_submit(v); }
void gx2WriteGather_submitU32AsLEArray(uint32* v, uint32 n) {
    auto& cb = GX2::s_perCoreCBState[PPCInterpreter_getCurrentCoreIndex()];
    memcpy(cb.currentWritePtr, v, n * 4);
    cb.currentWritePtr += n;
}

// ------------------------------------------------------------------ context state
// The game allocates GX2ContextState itself; we keep the shadow-register state on the host
// side and record an (empty) display list for it so GX2GetContextStateDisplayList is valid.
// Cache invalidation: nothing to do until the renderer tracks guest memory.
// GX2Invalidate (from Cemu's GX2_Misc.cpp, MPL-2.0): tells the GPU which caches to reload after the
// CPU or GPU wrote memory. Without it the renderer kept stale vertex/uniform data (skinned models,
// grass, text drawn from old data or not at all).
namespace GX2 {
void GX2Invalidate(GX2InvalidationFlag invalidationFlags, MPTR invalidationAddr, uint32 invalidationSize)
{
    Latte::E_COHER_CNTL coherCntl{};
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_ATTRIB) || HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_TEXTURE))
        coherCntl |= Latte::E_COHER_CNTL::TC_ACTION_ENA;
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_UNIFORM_BLOCK))
        coherCntl |= Latte::E_COHER_CNTL::TC_ACTION_ENA | Latte::E_COHER_CNTL::SH_ACTION_ENA;
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_SHADER))
        coherCntl |= Latte::E_COHER_CNTL::SH_ACTION_ENA;
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_COLOR_BUFFER))
        coherCntl |= Latte::E_COHER_CNTL::CB_ACTION_ENA | Latte::E_COHER_CNTL::CB_ALL_DEST_BASE_ENA;
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_DEPTH_BUFFER))
        coherCntl |= Latte::E_COHER_CNTL::DB_ACTION_ENA | Latte::E_COHER_CNTL::DB_DEST_BASE_ENA;
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_STREAM_OUT))
        coherCntl |= Latte::E_COHER_CNTL::SX_ACTION_ENA
                   | Latte::E_COHER_CNTL::SO0_DEST_BASE_ENA | Latte::E_COHER_CNTL::SO1_DEST_BASE_ENA
                   | Latte::E_COHER_CNTL::SO2_DEST_BASE_ENA | Latte::E_COHER_CNTL::SO3_DEST_BASE_ENA;
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::GPU_EXPORT_BUFFER))
        coherCntl |= Latte::E_COHER_CNTL::SX_ACTION_ENA | Latte::E_COHER_CNTL::DB_ACTION_ENA | Latte::E_COHER_CNTL::CB_ACTION_ENA
                   | Latte::E_COHER_CNTL::TC_ACTION_ENA | Latte::E_COHER_CNTL::DEST_BASE_0_ENA;
    if (HAS_FLAG(invalidationFlags, GX2InvalidationFlag::CPU))
        cafe::gpuNotifyCpuWrite(invalidationAddr, invalidationSize);
    if (coherCntl == static_cast<Latte::E_COHER_CNTL>(0))
        return; // no GPU-side invalidation
    coherCntl |= Latte::E_COHER_CNTL::ENGINE_ME;
    uint32 physicalAddr = memory_virtualToPhysical(invalidationAddr);
    uint32 sizeUnits = (invalidationSize == 0xFFFFFFFFu) ? 0x00FFFFFFu : ((invalidationSize + 0xFF) >> 8);
    GX2ReserveCmdSpace(5);
    gx2WriteGather_submitU32AsBE(pm4HeaderType3(IT_SURFACE_SYNC, 4));
    gx2WriteGather_submitU32AsBE(static_cast<uint32>(coherCntl));
    gx2WriteGather_submitU32AsBE(sizeUnits);
    gx2WriteGather_submitU32AsBE(physicalAddr >> 8);
    gx2WriteGather_submitU32AsBE(4u);
}
}
namespace cafe {
void gpuNotifyCpuWrite(uint32_t addr, uint32_t size) {
    if (g_rendererEnabled && size) LatteBufferCache_notifyDCFlush(addr, size);
}
}

// GX2SetDefaultState, GX2SetupContextStateEx, GX2SetContextState and GX2GetContextStateDisplayList
// come from Cemu's GX2_ContextState.cpp: they write GX2's default register state (viewport transform,
// clip control, ...) and save/restore it through shadow memory and a restore display list.
void gx2Export_GX2SetDefaultState(PPCInterpreter_t*); void gx2Export_GX2SetupContextStateEx(PPCInterpreter_t*);
void gx2Export_GX2SetContextState(PPCInterpreter_t*); void gx2Export_GX2GetContextStateDisplayList(PPCInterpreter_t*);

// ------------------------------------------------------------------ scan buffers, swap, vsync
namespace {
const struct { uint32 w, h; } kTvRes[6] = {{0, 0}, {640, 480}, {854, 480}, {1280, 720}, {1280, 720}, {1920, 1080}};
std::atomic<uint64> s_lastFlip{0}, s_lastVsync{0}, s_lastSwapTime{0};
uint32 s_tvBuffer = 0, s_tvBufferSize = 0, s_tvRenderMode = 0, s_tvFormat = 0;

void initScanBuffer(GX2ColorBuffer* cb, uint32 width, uint32 height, uint32 format) {
    memset(cb, 0, sizeof(*cb));
    cb->surface.resFlag = GX2_RESFLAG_USAGE_TEXTURE | GX2_RESFLAG_USAGE_COLOR_BUFFER;
    cb->surface.width = width; cb->surface.height = height;
    cb->viewNumSlices = 1;
    cb->surface.numLevels = 1;
    cb->surface.dim = Latte::E_DIM::DIM_2D;
    cb->surface.depth = 1;
    cb->surface.tileMode = Latte::E_GX2TILEMODE::TM_LINEAR_GENERAL;
    cb->surface.format = (Latte::E_GX2SURFFMT)format;
    GX2::GX2CalcSurfaceSizeAndAlignment(&cb->surface);
}
uint32 bufferedSize(uint32 imageSize, uint32 alignment, uint32 buffering, uint32 mult) {
    uint32 pad = (alignment - (imageSize % alignment)) % alignment;
    return ((imageSize + pad) * buffering) * mult - pad;
}
}

static void GX2CalcTVSize(uint32 renderMode, uint32 format, uint32 buffering, uint32be* sizeOut, uint32be* scaleNeeded) {
    if (renderMode > 5) renderMode = 3;
    GX2ColorBuffer cb;
    initScanBuffer(&cb, kTvRes[renderMode].w, kTvRes[renderMode].h, format);
    uint32 mult = renderMode == 4 ? 2 : 1;                 // 720i
    uint32 buf = renderMode < 3 ? 4 : buffering;
    if (sizeOut) *sizeOut = bufferedSize(cb.surface.imageSize, cb.surface.alignment, buf, mult);
    if (scaleNeeded) *scaleNeeded = 0;
}
static void GX2CalcDRCSize(sint32 drcMode, uint32 format, uint32 buffering, uint32be* sizeOut, uint32be* scaleNeeded) {
    GX2ColorBuffer cb;
    initScanBuffer(&cb, drcMode > 0 ? 854 : 0, drcMode > 0 ? 480 : 0, format);
    if (sizeOut) *sizeOut = bufferedSize(cb.surface.imageSize, cb.surface.alignment, buffering, 1);
    if (scaleNeeded) *scaleNeeded = 0;
}
static void GX2SetTVBuffer(MEMPTR<void> buf, uint32 size, uint32 renderMode, uint32 format, uint32) {
    s_tvBuffer = buf.GetMPTR(); s_tvBufferSize = size; s_tvRenderMode = renderMode; s_tvFormat = format;
    cafe::log(cafe::Log::Hle, "GX2SetTVBuffer %08X size %X mode %u format %X", s_tvBuffer, size, renderMode, format);
}
static void GX2SetTVEnable(bool) {}
static void GX2SetDRCEnable(bool) {}
static void GX2SetTVScale(uint32, uint32) {}
static void GX2SetDRCScale(uint32, uint32) {}
namespace {
// ---- swap / flip / vsync, following Cemu's GX2: the GPU core executes the swap packets,
// counts executed flips in the shared area and reports VSYNC / FLIP events back to us.
std::mutex s_eventMutex;
std::condition_variable s_eventCv;
uint64 s_vsyncCount = 0, s_flipEventCount = 0;
struct EventCb { uint32 func = 0, user = 0; } s_eventCb[GX2::GX2CallbackEventTypeCount];
std::deque<GX2::GX2CallbackEventType> s_eventQueue;
bool s_eventThreadStarted = false;

uint32 flipRequests() { return _swapEndianU32(LatteGPUState.sharedArea->flipRequestCountBE); }
uint32 flipExecutes() { return _swapEndianU32(LatteGPUState.sharedArea->flipExecuteCountBE); }

// Runs the game's GX2 event callbacks on their own thread, like the real GX2 callback thread.
void eventThread(void*) {
    for (;;) {
        GX2::GX2CallbackEventType t;
        uint32 func, user;
        {
            std::unique_lock<std::mutex> lk(s_eventMutex);
            s_eventCv.wait(lk, [] { return !s_eventQueue.empty(); });
            t = s_eventQueue.front(); s_eventQueue.pop_front();
            func = s_eventCb[(size_t)t].func; user = s_eventCb[(size_t)t].user;
        }
        if (func) PPCCoreCallback(func, (uint32)t, user);
    }
}
}

namespace GX2 {
void __GX2NotifyNewRetirementTimestamp(uint64) {}
void __GX2NotifyEvent(GX2CallbackEventType type) {
    std::lock_guard<std::mutex> lk(s_eventMutex);
    if (type == GX2CallbackEventType::VSYNC) { s_vsyncCount++; s_lastVsync = ppcReadTimebase(); }
    else if (type == GX2CallbackEventType::FLIP) { s_flipEventCount++; s_lastFlip = ppcReadTimebase(); }
    if ((size_t)type < GX2CallbackEventTypeCount && s_eventCb[(size_t)type].func) s_eventQueue.push_back(type);
    s_eventCv.notify_all();
}
}

namespace {
// times a GX2 wait for the wait profile, attributed to the guest caller
struct Gx2Wait {
    const char* kind; std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    explicit Gx2Wait(const char* k) : kind(k) {}
    ~Gx2Wait() {
        auto* c = cafe::currentGuestContext();
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        cafe::waitProfileAdd(kind, cafe::currentThreadAddr(), c ? c->lr : 0, uint64_t(ns));
    }
};
void waitHeadlessVsync() {
    using namespace std::chrono;
    static auto next = steady_clock::now();
    const auto period = nanoseconds(16683350) * g_minSwapInterval;   // 59.94 Hz vsync, flips every Nth (--fps)
    next += period;
    auto now = steady_clock::now();
    if (next < now - period * 4) next = now;
    std::this_thread::sleep_until(next);
    s_lastVsync = ppcReadTimebase();
}
}

static void GX2SetSwapInterval(uint32 v) { LatteGPUState.sharedArea->swapInterval = v; }
static uint32 GX2GetSwapInterval() { return LatteGPUState.sharedArea->swapInterval; }
static void GX2CopyColorBufferToScanBuffer(GX2ColorBuffer* colorBuffer, uint32 scanTarget) {
    GX2::GX2ReserveCmdSpace(10);
    gx2WriteGather_submitU32AsBE(pm4HeaderType3(IT_HLE_COPY_COLORBUFFER_TO_SCANBUFFER, 9));
    gx2WriteGather_submitU32AsBE(memory_virtualToPhysical(colorBuffer->surface.imagePtr));
    gx2WriteGather_submitU32AsBE((uint32)colorBuffer->surface.width);
    gx2WriteGather_submitU32AsBE((uint32)colorBuffer->surface.height);
    gx2WriteGather_submitU32AsBE((uint32)colorBuffer->surface.pitch);
    gx2WriteGather_submitU32AsBE((uint32)colorBuffer->surface.tileMode.value());
    gx2WriteGather_submitU32AsBE((uint32)colorBuffer->surface.swizzle);
    gx2WriteGather_submitU32AsBE((uint32)colorBuffer->viewFirstSlice);
    gx2WriteGather_submitU32AsBE((uint32)colorBuffer->surface.format.value());
    gx2WriteGather_submitU32AsBE(scanTarget);
}
extern const char* const PPCPatchPacks[];   // ppc_patches.cpp: patch packs applied at recompile time

bool cafe::fpsPatchActive() {
    static const bool active = [] {
        for (auto* p = PPCPatchPacks; *p; p++) if (strstr(*p, "FPS++")) return true;
        return false;
    }();
    return active;
}

// Frame rate cap from the settings (display.fps_limit), only with FPS++: it measures real frame times, so the
// game keeps its speed whatever the cap is.
static void fpsCapWait() {
    using namespace std::chrono;
    static steady_clock::time_point next{};
    if (!cafe::fpsPatchActive()) return;
    static int s_check = 0, s_limit = 0;
    if ((s_check++ & 31) == 0) {
        s_limit = cafe::settingsGet().display.fpsLimit;
        // BotW makes the GPU wait for one vsync after each flip (FPS++ keeps that fence), so the vsync rate is a
        // frame rate ceiling. With vsync off in the game (swap interval 0), tick vsync at the cap, or 1000 Hz
        // with no cap, instead of the console's 60 Hz.
        uint32 si = LatteGPUState.sharedArea ? (uint32)LatteGPUState.sharedArea->swapInterval : 1;
        int freq = si == 0 ? (s_limit > 0 ? std::max(s_limit, 60) : 1000) : -1;
        static int s_freq = -1;
        if (freq != s_freq) {
            s_freq = freq;
            if (freq > 0) LatteTiming_setCustomVsyncFrequency(freq); else LatteTiming_disableCustomVsyncFrequency();
            cafe::log(cafe::Log::Info, "vsync events: %s", freq > 0 ? std::to_string(freq).append(" Hz (vsync off in the game)").c_str() : "59.94 Hz");
        }
    }
    if (s_limit <= 0) { next = {}; return; }
    const auto period = nanoseconds(1000000000ll / s_limit);
    auto now = steady_clock::now();
    if (next.time_since_epoch().count() == 0 || next < now - period * 4) next = now;
    if (next > now) std::this_thread::sleep_until(next);
    next += period;
}

static void GX2WaitForFlip();
static void GX2SwapScanBuffers() {
    Gx2Wait pw("SwapScanBuf");
    fpsCapWait();
    // like Cemu: GX2GetSwapStatus reports the CPU time of the last swap request as both the last
    // flip and the last vsync time. BotW paces itself from these; reporting the real vsync/flip
    // times instead made it skip its second vsync wait and run at double speed.
    s_lastSwapTime = ppcReadTimebase();
    GX2::GX2ReserveCmdSpace(5 + 2);
    LatteGPUState.sharedArea->flipRequestCountBE = _swapEndianU32(flipRequests() + 1);
    gx2WriteGather_submitU32AsBE(pm4HeaderType3(IT_HLE_REQUEST_SWAP_BUFFERS, 1));
    gx2WriteGather_submitU32AsBE(0);
    gx2WriteGather_submitU32AsBE(pm4HeaderType3(IT_HLE_TRIGGER_SCANBUFFER_SWAP, 1));
    gx2WriteGather_submitU32AsBE(0);
    if (!cafe::g_rendererEnabled) {                       // nobody executes the swap: count it ourselves
        LatteGPUState.sharedArea->flipExecuteCountBE = _swapEndianU32(flipRequests());
        s_lastFlip = ppcReadTimebase();
        return;
    }
    while ((sint32)(flipRequests() - flipExecutes()) > 5) GX2WaitForFlip();
}
static void GX2GetSwapStatus(uint32be* swapCount, uint32be* flipCount, uint64be* lastFlip, uint64be* lastVsync) {
    if (swapCount) *swapCount = flipRequests();
    if (flipCount) *flipCount = flipExecutes();
    if (lastFlip) *lastFlip = s_lastSwapTime.load();
    if (lastVsync) *lastVsync = s_lastSwapTime.load();
}
static void GX2WaitForVsync() {
    Gx2Wait pw("WaitForVsync");
    if (!cafe::g_rendererEnabled) { waitHeadlessVsync(); return; }
    std::unique_lock<std::mutex> lk(s_eventMutex);
    uint64 start = s_vsyncCount;
    s_eventCv.wait_for(lk, std::chrono::milliseconds(50), [&] { return s_vsyncCount != start; });
}
static void GX2WaitForFlip() {
    if (flipRequests() == flipExecutes()) return;
    Gx2Wait pw("WaitForFlip");
    if (!cafe::g_rendererEnabled) return;
    std::unique_lock<std::mutex> lk(s_eventMutex);
    uint64 start = s_flipEventCount;
    s_eventCv.wait_for(lk, std::chrono::milliseconds(50), [&] { return s_flipEventCount != start; });
}
static void GX2DrawDone() { Gx2Wait pw("DrawDone"); GX2::GX2Command_Flush(0, false); cafe::gpuWaitIdle(); }
static void GX2Flush() { GX2::GX2Command_Flush(0, false); }
// GX2SetGPUFence (from Cemu's GX2_Event.cpp, MPL-2.0): makes the GPU wait until (*fence & mask) compares
// true against value. The game uses it to hold the GPU back until the CPU has finished writing data
// (e.g. grass and tree instances built on another core). Earlier this modified the fence on the CPU
// instead, so the GPU drew from half-written data.
static void GX2SetGPUFence(uint32be* fencePtr, uint32 mask, uint32 compareOp, uint32 compareValue) {
    GX2::GX2ReserveCmdSpace(7);
    static const uint8 compareOpTable[] = { 0x7, 0x1, 0x3, 0x2, 0x6, 0x4, 0x5, 0x0 };
    gx2WriteGather_submitU32AsBE(pm4HeaderType3(IT_WAIT_REG_MEM, 6));
    gx2WriteGather_submitU32AsBE((uint32)(compareOpTable[compareOp & 7]) | 0x10); // compare op + memory select
    gx2WriteGather_submitU32AsBE(memory_virtualToPhysical(memory_getVirtualOffsetFromPointer(fencePtr)) | 2);
    gx2WriteGather_submitU32AsBE(0);
    gx2WriteGather_submitU32AsBE(compareValue);
    gx2WriteGather_submitU32AsBE(mask);
    gx2WriteGather_submitU32AsBE(0xA);
}
static void GX2SetEventCallback(uint32 type, MPTR func, MPTR user) {
    std::lock_guard<std::mutex> lk(s_eventMutex);
    if (type < GX2::GX2CallbackEventTypeCount) s_eventCb[type] = {func, user};
    if (func && !s_eventThreadStarted) { s_eventThreadStarted = true; cafe::startHostThread(eventThread, nullptr, 64ull << 20); }
}
// GPU timing as in Cemu: the top sample is the CPU time, the bottom sample is always invalid and GPU time
// converts to 0. With real timings games adapt to measured GPU load (dynamic resolution and the like),
// which misbehaves on a PC; BotW's grass and trees animated far too fast.
static uint64 GX2GPUTimeToCPUTime(uint64) { return 0; }
static void GX2SampleTopGPUCycle(uint64be* out) { if (out) *out = ppcReadTimebase(); }
static void GX2SampleBottomGPUCycle(uint64be* out) { if (out) *out = 0xFFFFFFFFFFFFFFFFull; }
static uint32 GX2TempGetGPUVersion() { return 2; }
// Left as no-ops, like Cemu: Hi-Z is only a speed optimisation, line width only affects line primitives,
// and Cemu's renderer ignores alpha-to-mask too.
static void GX2SetAlphaToMaskReg(void*) {}
static void GX2InitDepthBufferHiZEnable(void*, uint32) {}
static void GX2SetLineWidth(float) {}
// GX2Init: set up the shared flip/vsync area and tell the GPU core that GX2 is ready.
static void GX2Init(MEMPTR<void>) {
    if (LatteGPUState.sharedAreaAddr == MPTR_NULL) {
        LatteGPUState.sharedAreaAddr = cafe::runtimeAlloc(sizeof(gx2GPUSharedArea_t), 0x20);
        LatteGPUState.sharedArea = (gx2GPUSharedArea_t*)memory_getPointerFromVirtualOffset(LatteGPUState.sharedAreaAddr);
    }
    LatteGPUState.sharedArea->flipRequestCountBE = _swapEndianU32(0);
    LatteGPUState.sharedArea->flipExecuteCountBE = _swapEndianU32(0);
    LatteGPUState.sharedArea->swapInterval = 1;
    LatteGPUState.gx2InitCalled++;
    cafe::log(cafe::Log::Hle, "GX2Init");
}
static void GX2SetVerifyLevel(uint32) {}
static void GX2ExpandAAColorBuffer(GX2ColorBuffer*) {}
static void GX2ExpandDepthBuffer(GX2DepthBuffer*) {}

// ------------------------------------------------------------------ registration
namespace {
struct Gx2Registration {
    Gx2Registration() {
        GX2::GX2SurfaceInit(); GX2::GX2TextureInit(); GX2::GX2ShaderInit(); GX2::GX2StateInit();
        GX2::GX2DrawInit(); GX2::GX2BlitInit(); GX2::GX2StreamoutInit();
        // Cemu's surface copies (GX2CopySurface, GX2ConvertDepthBufferToTextureSurface) and occlusion queries
        // / conditional rendering. These were stubs before: copies and depth-to-texture conversions never
        // happened and queries always reported 0 samples (wrong glows, missing haze in the first room).
        GX2::GX2SurfaceCopyInit(); GX2::GX2QueryInit();
        osLib_addFunction("gx2", "GX2InitColorBufferRegs", gx2Export_GX2InitColorBufferRegs);
        osLib_addFunction("gx2", "GX2InitDepthBufferRegs", gx2Export_GX2InitDepthBufferRegs);
        osLib_addFunction("gx2", "GX2SetColorBuffer", gx2Export_GX2SetColorBuffer);
        osLib_addFunction("gx2", "GX2SetDepthBuffer", gx2Export_GX2SetDepthBuffer);
        osLib_addFunction("gx2", "GX2SetDRCBuffer", gx2Export_GX2SetDRCBuffer);
        osLib_addFunction("gx2", "GX2MarkScanBufferCopied", gx2Export_GX2MarkScanBufferCopied);
        osLib_addFunction("gx2", "GX2SetPixelShader", gx2Export_GX2SetPixelShader);
        osLib_addFunction("gx2", "GX2SetGeometryShader", gx2Export_GX2SetGeometryShader);
        osLib_addFunction("gx2", "GX2SetComputeShader", gx2Export_GX2SetComputeShader);
        osLib_addFunction("gx2", "GX2SetVertexUniformBlock", gx2Export_GX2SetVertexUniformBlock);
        osLib_addFunction("gx2", "GX2SetPixelUniformBlock", gx2Export_GX2SetPixelUniformBlock);
        osLib_addFunction("gx2", "GX2SetGeometryUniformBlock", gx2Export_GX2SetGeometryUniformBlock);
        osLib_addFunction("gx2", "GX2CalcGeometryShaderInputRingBufferSize", gx2Export_GX2CalcGeometryShaderInputRingBufferSize);
        osLib_addFunction("gx2", "GX2CalcGeometryShaderOutputRingBufferSize", gx2Export_GX2CalcGeometryShaderOutputRingBufferSize);
        cafeExportRegisterFunc(GX2::GX2BeginDisplayListEx, "gx2", "GX2BeginDisplayListEx", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2BeginDisplayList, "gx2", "GX2BeginDisplayList", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2EndDisplayList, "gx2", "GX2EndDisplayList", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2CallDisplayList, "gx2", "GX2CallDisplayList", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2DirectCallDisplayList, "gx2", "GX2DirectCallDisplayList", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2CopyDisplayList, "gx2", "GX2CopyDisplayList", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2GetCurrentDisplayList, "gx2", "GX2GetCurrentDisplayList", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2PatchDisplayList, "gx2", "GX2PatchDisplayList", LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2GetDisplayListWriteStatus, "gx2", "GX2GetDisplayListWriteStatus", LogType::GX2);
        osLib_addFunction("gx2", "GX2SetupContextStateEx", gx2Export_GX2SetupContextStateEx);
        osLib_addFunction("gx2", "GX2SetContextState", gx2Export_GX2SetContextState);
        osLib_addFunction("gx2", "GX2SetDefaultState", gx2Export_GX2SetDefaultState);
        osLib_addFunction("gx2", "GX2GetContextStateDisplayList", gx2Export_GX2GetContextStateDisplayList);
        cafeExportRegister("gx2", GX2CalcTVSize, LogType::GX2);
        cafeExportRegister("gx2", GX2CalcDRCSize, LogType::GX2);
        cafeExportRegister("gx2", GX2SetTVBuffer, LogType::GX2);
        cafeExportRegister("gx2", GX2SetTVEnable, LogType::GX2);
        cafeExportRegister("gx2", GX2SetDRCEnable, LogType::GX2);
        cafeExportRegister("gx2", GX2SetTVScale, LogType::GX2);
        cafeExportRegister("gx2", GX2SetDRCScale, LogType::GX2);
        cafeExportRegister("gx2", GX2SetSwapInterval, LogType::GX2);
        cafeExportRegister("gx2", GX2GetSwapInterval, LogType::GX2);
        cafeExportRegister("gx2", GX2CopyColorBufferToScanBuffer, LogType::GX2);
        cafeExportRegister("gx2", GX2SwapScanBuffers, LogType::GX2);
        cafeExportRegister("gx2", GX2GetSwapStatus, LogType::GX2);
        cafeExportRegister("gx2", GX2WaitForVsync, LogType::GX2);
        cafeExportRegister("gx2", GX2WaitForFlip, LogType::GX2);
        cafeExportRegister("gx2", GX2DrawDone, LogType::GX2);
        cafeExportRegister("gx2", GX2Flush, LogType::GX2);
        cafeExportRegister("gx2", GX2SetGPUFence, LogType::GX2);
        cafeExportRegister("gx2", GX2SetEventCallback, LogType::GX2);
        cafeExportRegister("gx2", GX2SetAlphaToMaskReg, LogType::GX2);
        cafeExportRegister("gx2", GX2InitDepthBufferHiZEnable, LogType::GX2);
        cafeExportRegister("gx2", GX2SetLineWidth, LogType::GX2);
        cafeExportRegister("gx2", GX2GPUTimeToCPUTime, LogType::GX2);
        cafeExportRegister("gx2", GX2SampleTopGPUCycle, LogType::GX2);
        cafeExportRegister("gx2", GX2SampleBottomGPUCycle, LogType::GX2);
        cafeExportRegister("gx2", GX2TempGetGPUVersion, LogType::GX2);
        cafeExportRegister("gx2", GX2Init, LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2Invalidate, "gx2", "GX2Invalidate", LogType::GX2);
        cafeExportRegister("gx2", GX2SetVerifyLevel, LogType::GX2);
        cafeExportRegister("gx2", GX2ExpandAAColorBuffer, LogType::GX2);
        cafeExportRegister("gx2", GX2ExpandDepthBuffer, LogType::GX2);
    }
} s_gx2Registration;
}

namespace cafe {
std::string gpuStatusLine() {
    char buf[256];
    std::lock_guard<std::mutex> lk(s_eventMutex);
    snprintf(buf, sizeof buf, "flips requested %u, executed %u; GPU vsync events %llu, flip events %llu; submitted %llu words",
             flipRequests(), flipExecutes(), (unsigned long long)s_vsyncCount, (unsigned long long)s_flipEventCount,
             (unsigned long long)g_gx2SubmittedWords.load());
    std::string out = buf;
    if (g_rendererEnabled) {
        snprintf(buf, sizeof buf, "; draws entered %u, skipped: shader err %u, bad RT %u, no RT %u, raster off %u, null pipeline %u/%u",
                 g_drawSkipStats[4].load(), g_drawSkipStats[0].load(), g_drawSkipStats[1].load(), g_drawSkipStats[2].load(),
                 g_drawSkipStats[3].load(), g_drawSkipStats[5].load(), g_drawSkipStats[6].load());
        out += buf;
    }
    return out;
}
void gx2RuntimeInit() {
    memory_base = g_base;
    // the shared area must exist before GX2Init for headless runs and early swap queries
    LatteGPUState.sharedAreaAddr = runtimeAlloc(sizeof(gx2GPUSharedArea_t), 0x20);
    LatteGPUState.sharedArea = (gx2GPUSharedArea_t*)memory_getPointerFromVirtualOffset(LatteGPUState.sharedAreaAddr);
    LatteGPUState.sharedArea->swapInterval = 1;
    GX2::GX2CommandInit();
}
}
