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
#include <chrono>
#include <thread>

uint8* memory_base = nullptr;
LatteGPUStateCompat LatteGPUState;

void cemuCompatLog(const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    cafe::log(cafe::Log::Hle, "[cemu] %s", buf);
}
void cemuCompatAssertFailed(const char* what) { cafe::log(cafe::Log::Warn, "[cemu] %s", what); }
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
// Called with each finished command buffer (guest address, size in 32-bit words).
// The renderer will consume these; for now they are only counted.
std::atomic<uint64_t> g_gx2SubmittedWords{0};
void gpuSubmit(uint32_t /*addr*/, uint32_t numU32) { g_gx2SubmittedWords += numU32; }
}

// ------------------------------------------------------------------ command buffers
namespace GX2 {
GX2PerCoreCBState s_perCoreCBState[Espresso::CORE_COUNT];
static constexpr uint32 MAIN_CB_U32S = 0x40000;   // 1 MiB per core
static uint32 s_mainBuffer[Espresso::CORE_COUNT];
static uint32 s_displayListStart[Espresso::CORE_COUNT];
static uint64 s_submitCount = 0;

static void beginMainBuffer(uint32 core) {
    auto& cb = s_perCoreCBState[core];
    cb.bufferPtr = (uint32be*)(memory_base + s_mainBuffer[core]);
    cb.bufferSizeInU32s = MAIN_CB_U32S;
    cb.currentWritePtr = cb.bufferPtr;
    cb.isDisplayList = false;
}

void GX2CommandInit() {
    for (uint32 c = 0; c < Espresso::CORE_COUNT; c++) {
        s_mainBuffer[c] = cafe::runtimeAlloc(MAIN_CB_U32S * 4, 0x100);
        beginMainBuffer(c);
    }
}

void GX2Command_Flush(uint32 /*numU32sForNextBuffer*/, bool /*triggerMarker*/) {
    uint32 core = PPCInterpreter_getCurrentCoreIndex();
    auto& cb = s_perCoreCBState[core];
    if (cb.isDisplayList) return;
    uint32 n = uint32(cb.currentWritePtr - cb.bufferPtr);
    if (n) cafe::gpuSubmit(s_mainBuffer[core], n);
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
    beginMainBuffer(core);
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
namespace GX2 { void GX2Invalidate(GX2InvalidationFlag, MPTR, uint32) {} }

namespace {
uint32 s_contextStateDL = 0;
}
static void GX2SetupContextStateEx(MEMPTR<void> state, bool) { if (!s_contextStateDL) s_contextStateDL = cafe::runtimeAlloc(64, 0x100); }
static void GX2SetContextState(MEMPTR<void>) {}
static void GX2SetDefaultState() {}
static void GX2GetContextStateDisplayList(MEMPTR<void>, uint32be* dlOut, uint32be* sizeOut) {
    if (dlOut) *dlOut = 0;
    if (sizeOut) *sizeOut = 0;
}

// ------------------------------------------------------------------ scan buffers, swap, vsync
namespace {
const struct { uint32 w, h; } kTvRes[6] = {{0, 0}, {640, 480}, {854, 480}, {1280, 720}, {1280, 720}, {1920, 1080}};
std::atomic<uint32> s_swapCount{0}, s_flipCount{0};
std::atomic<uint64> s_lastFlip{0}, s_lastVsync{0};
uint32 s_swapInterval = 1;
uint32 s_tvBuffer = 0, s_tvBufferSize = 0, s_tvRenderMode = 0, s_tvFormat = 0;
struct EventCb { uint32 func = 0, user = 0; } s_eventCb[16];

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
static void GX2SetSwapInterval(uint32 v) { s_swapInterval = v ? v : 1; }
static void GX2CopyColorBufferToScanBuffer(GX2ColorBuffer*, uint32) {}
static void GX2SwapScanBuffers() {
    s_swapCount++; s_flipCount++;
    s_lastFlip = ppcReadTimebase();
}
static void GX2GetSwapStatus(uint32be* swapCount, uint32be* flipCount, uint64be* lastFlip, uint64be* lastVsync) {
    if (swapCount) *swapCount = s_swapCount.load();
    if (flipCount) *flipCount = s_flipCount.load();
    if (lastFlip) *lastFlip = s_lastFlip.load();
    if (lastVsync) *lastVsync = s_lastVsync.load();
}
// Paces the game at the real display rate (59.94 Hz).
static void GX2WaitForVsync() {
    using namespace std::chrono;
    static auto next = steady_clock::now();
    const auto period = nanoseconds(16683350);
    next += period;
    auto now = steady_clock::now();
    if (next < now - period * 4) next = now;
    std::this_thread::sleep_until(next);
    s_lastVsync = ppcReadTimebase();
}
static void GX2WaitForFlip() { GX2WaitForVsync(); }
static void GX2DrawDone() { GX2::GX2Command_Flush(0, false); }
static void GX2Flush() { GX2::GX2Command_Flush(0, false); }
// GX2SetGPUFence(ptr, mask, op, value): op 0 = set, 1 = add. Applied immediately.
static void GX2SetGPUFence(uint32be* ptr, uint32 mask, uint32 op, uint32 value) {
    if (!ptr) return;
    uint32 v = *ptr;
    v = op == 1 ? (v & ~mask) | ((v + value) & mask) : (v & ~mask) | (value & mask);
    *ptr = v;
}
static void GX2SetEventCallback(uint32 type, MPTR func, MPTR user) {
    if (type < 16) s_eventCb[type] = {func, user};
}
static uint64 GX2GPUTimeToCPUTime(uint64 gpuTime) { return gpuTime; }
static void GX2SampleTopGPUCycle(uint64be* out) { if (out) *out = ppcReadTimebase(); }
static void GX2SampleBottomGPUCycle(uint64be* out) { if (out) *out = ppcReadTimebase(); }
static uint32 GX2TempGetGPUVersion() { return 2; }
static void GX2Init(MEMPTR<void>) { cafe::log(cafe::Log::Hle, "GX2Init"); }
static void GX2SetVerifyLevel(uint32) {}
static void GX2SetSpecialState(uint32, bool) {}
static void GX2CopySurface(GX2Surface*, uint32, uint32, GX2Surface*, uint32, uint32) {}
static void GX2ExpandAAColorBuffer(GX2ColorBuffer*) {}
static void GX2ExpandDepthBuffer(GX2DepthBuffer*) {}
static void GX2ConvertDepthBufferToTextureSurface(GX2DepthBuffer*, GX2Surface*, uint32, uint32) {}
// queries: the GPU result is not available yet; report "no samples passed" as finished
static void GX2QueryBegin(uint32, MEMPTR<void>) {}
static void GX2QueryEnd(uint32, MEMPTR<void>) {}
static bool GX2QueryGetOcclusionResult(MEMPTR<void>, uint64be* result) { if (result) *result = 0; return true; }
static void GX2QueryBeginConditionalRender(uint32, MEMPTR<void>, uint32, uint32) {}
static void GX2QueryEndConditionalRender() {}

// ------------------------------------------------------------------ registration
namespace {
struct Gx2Registration {
    Gx2Registration() {
        GX2::GX2SurfaceInit(); GX2::GX2TextureInit(); GX2::GX2ShaderInit(); GX2::GX2StateInit();
        GX2::GX2DrawInit(); GX2::GX2BlitInit(); GX2::GX2StreamoutInit();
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
        cafeExportRegister("gx2", GX2SetupContextStateEx, LogType::GX2);
        cafeExportRegister("gx2", GX2SetContextState, LogType::GX2);
        cafeExportRegister("gx2", GX2SetDefaultState, LogType::GX2);
        cafeExportRegister("gx2", GX2GetContextStateDisplayList, LogType::GX2);
        cafeExportRegister("gx2", GX2CalcTVSize, LogType::GX2);
        cafeExportRegister("gx2", GX2CalcDRCSize, LogType::GX2);
        cafeExportRegister("gx2", GX2SetTVBuffer, LogType::GX2);
        cafeExportRegister("gx2", GX2SetTVEnable, LogType::GX2);
        cafeExportRegister("gx2", GX2SetDRCEnable, LogType::GX2);
        cafeExportRegister("gx2", GX2SetTVScale, LogType::GX2);
        cafeExportRegister("gx2", GX2SetDRCScale, LogType::GX2);
        cafeExportRegister("gx2", GX2SetSwapInterval, LogType::GX2);
        cafeExportRegister("gx2", GX2CopyColorBufferToScanBuffer, LogType::GX2);
        cafeExportRegister("gx2", GX2SwapScanBuffers, LogType::GX2);
        cafeExportRegister("gx2", GX2GetSwapStatus, LogType::GX2);
        cafeExportRegister("gx2", GX2WaitForVsync, LogType::GX2);
        cafeExportRegister("gx2", GX2WaitForFlip, LogType::GX2);
        cafeExportRegister("gx2", GX2DrawDone, LogType::GX2);
        cafeExportRegister("gx2", GX2Flush, LogType::GX2);
        cafeExportRegister("gx2", GX2SetGPUFence, LogType::GX2);
        cafeExportRegister("gx2", GX2SetEventCallback, LogType::GX2);
        cafeExportRegister("gx2", GX2GPUTimeToCPUTime, LogType::GX2);
        cafeExportRegister("gx2", GX2SampleTopGPUCycle, LogType::GX2);
        cafeExportRegister("gx2", GX2SampleBottomGPUCycle, LogType::GX2);
        cafeExportRegister("gx2", GX2TempGetGPUVersion, LogType::GX2);
        cafeExportRegister("gx2", GX2Init, LogType::GX2);
        cafeExportRegisterFunc(GX2::GX2Invalidate, "gx2", "GX2Invalidate", LogType::GX2);
        cafeExportRegister("gx2", GX2SetVerifyLevel, LogType::GX2);
        cafeExportRegister("gx2", GX2SetSpecialState, LogType::GX2);
        cafeExportRegister("gx2", GX2CopySurface, LogType::GX2);
        cafeExportRegister("gx2", GX2ExpandAAColorBuffer, LogType::GX2);
        cafeExportRegister("gx2", GX2ExpandDepthBuffer, LogType::GX2);
        cafeExportRegister("gx2", GX2ConvertDepthBufferToTextureSurface, LogType::GX2);
        cafeExportRegister("gx2", GX2QueryBegin, LogType::GX2);
        cafeExportRegister("gx2", GX2QueryEnd, LogType::GX2);
        cafeExportRegister("gx2", GX2QueryGetOcclusionResult, LogType::GX2);
        cafeExportRegister("gx2", GX2QueryBeginConditionalRender, LogType::GX2);
        cafeExportRegister("gx2", GX2QueryEndConditionalRender, LogType::GX2);
    }
} s_gx2Registration;
}

namespace cafe {
void gx2RuntimeInit() { memory_base = g_base; GX2::GX2CommandInit(); }
}
