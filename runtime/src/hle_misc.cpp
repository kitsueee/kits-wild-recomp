// Small system libraries: proc_ui, vpad, padscore, nn_save, nn_aoc, nn_act, nn_boss,
// nn_nfp, sysapp, zlib125, snd_core (silent), h264 (no decoding yet).
#include <thread>
#include <chrono>
#include <atomic>
#include "runtime.h"
#include <zlib.h>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace cafe {
void hleForward(PPCContext& ctx, const char* lib, const char* name) {
    if (HleFunc f = hleFind(lib, name)) f(ctx, g_base);
    else { log(Log::Error, "hleForward: %s.%s missing", lib, name); ctx.r[3] = uint32_t(-1); }
}
}
using namespace cafe;

// ------------------------------------------------------------------ proc_ui
HLE_FUNC(proc_ui, ProcUIInit) {}
HLE_FUNC(proc_ui, ProcUIProcessMessages) { RET(0); }   // PROCUI_STATUS_IN_FOREGROUND
HLE_FUNC(proc_ui, ProcUIRegisterCallback) {}
HLE_FUNC(proc_ui, ProcUIDrawDoneRelease) {}
HLE_FUNC(proc_ui, ProcUIShutdown) {}

// ------------------------------------------------------------------ GamePad (vpad): connected, nothing pressed yet
// VPADRead(chan, VPADStatus* buffers, count, s32* error) -> samples written
// VPADStatus (0xAC bytes, big-endian): +0 hold, +4 trigger, +8 release, +0x0C left stick (x, y),
// +0x14 right stick, +0x50 error, +0x52 touch, +0xA1 battery. Input comes from the window (keyboard
// and controller); trigger/release are the edges since the previous read.
namespace { std::mutex g_vpadMutex; uint32_t g_vpadPrevHold = 0; }
static void wrf32(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); wr32(a, u); }
HLE_FUNC(vpad, VPADRead) {
    uint32_t chan = ARG(0), buf = ARG(1), count = ARG(2), err = ARG(3);
    if (chan != 0 || !count) { if (err) wr32(err, uint32_t(-2)); RET(0); }
    PadState p = inputGetPad();
    uint32_t prev;
    { std::lock_guard<std::mutex> lk(g_vpadMutex); prev = g_vpadPrevHold; g_vpadPrevHold = p.buttons; }
    memset(gptr(buf), 0, 0xAC);
    wr32(buf + 0x00, p.buttons);
    wr32(buf + 0x04, p.buttons & ~prev);
    wr32(buf + 0x08, prev & ~p.buttons);
    wrf32(buf + 0x0C, p.lx); wrf32(buf + 0x10, p.ly);
    wrf32(buf + 0x14, p.rx); wrf32(buf + 0x18, p.ry);
    wr8(buf + 0xA1, 0xC0);          // battery: full
    if (err) wr32(err, 0);
    RET(1);
}
// VPADGetTPCalibratedPoint(chan, VPADTouchData* out, const VPADTouchData* in)
HLE_FUNC(vpad, VPADGetTPCalibratedPoint) { memcpy(gptr(ARG(1)), gptr(ARG(2)), 8); }
HLE_FUNC(vpad, VPADControlMotor) { RET(0); }
HLE_FUNC(vpad, VPADStopMotor) {}
HLE_FUNC(vpad, VPADSetSamplingCallback) { RET(0); }
HLE_FUNC(vpad, VPADDisableGyroDirRevise) {}
HLE_FUNC(vpad, VPADEnableGyroAccRevise) {}
HLE_FUNC(vpad, VPADSetGyroAccReviseParam) {}
HLE_FUNC(vpad, VPADSetGyroDirection) {}
HLE_FUNC(vpad, VPADSetGyroZeroDriftMode) {}
HLE_FUNC(vpadbase, VPADBASEGetHeadphoneStatus) { RET(0); }

// ------------------------------------------------------------------ Wii Remotes (padscore): none connected
HLE_FUNC(padscore, KPADInitEx) {}
HLE_FUNC(padscore, KPADGetMplsWorkSize) { RET(0x5FE0); }
HLE_FUNC(padscore, KPADSetMplsWorkarea) {}
HLE_FUNC(padscore, KPADReadEx) { if (ARG(3)) wr32(ARG(3), uint32_t(-2)); RET(0); }   // KPAD_ERROR_NO_CONTROLLER
HLE_FUNC(padscore, WPADProbe) { if (ARG(1)) wr32(ARG(1), 253); RET(-1); }             // WPAD_ERROR_NO_CONTROLLER
HLE_FUNC(padscore, WPADControlMotor) {}
HLE_FUNC(padscore, WPADControlSpeaker) { RET(-1); }
HLE_FUNC(padscore, WPADCanSendStreamData) { RET(0); }
HLE_FUNC(padscore, WPADSendStreamData) { RET(-1); }
HLE_FUNC(padscore, WPADEnableURCC) {}
HLE_FUNC(padscore, WPADStartSyncDevice) { RET(0); }
HLE_FUNC(padscore, WENCGetEncodeData) { RET(0); }

// ------------------------------------------------------------------ nn_save: forwarded to FS under /vol/save/<user dir>/
// Folder names follow Cemu (user/80000001 for account slot 1, user/common for 0xFF),
// so an existing Cemu save can be copied into ./save/.
namespace {
uint32_t savePath(uint32_t slot, uint32_t relPath) {
    thread_local uint32_t buf = 0;
    if (!buf) buf = runtimeAlloc(0x400);
    std::string rel = gstr(relPath);
    if (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
    char dir[32];
    if ((slot & 0xFF) == 0xFF) snprintf(dir, sizeof dir, "common");
    else snprintf(dir, sizeof dir, "%08x", 0x80000000u + (slot & 0xFF));
    std::string full = std::string("/vol/save/user/") + dir + (rel.empty() ? "" : "/" + rel);
    memset(gptr(buf), 0, 0x400);
    memcpy(gptr(buf), full.c_str(), std::min<size_t>(full.size(), 0x3FF));
    return buf;
}
// SAVExxx(client, block, slot, path, ...) -> FSxxx(client, block, path, ...)
void shiftForSave(PPCContext& ctx) {
    uint32_t p = savePath(ctx.r[5], ctx.r[6]);
    for (int i = 5; i < 10; i++) ctx.r[i] = ctx.r[i + 1];
    ctx.r[5] = p;
}
}
HLE_FUNC(nn_save, SAVEInit) { RET(0); }
HLE_FUNC(nn_save, SAVEShutdown) {}
HLE_FUNC(nn_save, SAVEInitSaveDir) {
    std::string host;
    uint32_t p = savePath(ARG(0), 0);
    fsResolve(gstr(p), host);
    log(Log::Hle, "SAVEInitSaveDir(slot %u) -> %s", ARG(0), gstr(p));
    RET(0);
}
HLE_FUNC(nn_save, SAVEOpenFile) { shiftForSave(ctx); hleForward(ctx, "coreinit", "FSOpenFile"); }
HLE_FUNC(nn_save, SAVEGetStat) { shiftForSave(ctx); hleForward(ctx, "coreinit", "FSGetStat"); }
HLE_FUNC(nn_save, SAVEOpenDir) { shiftForSave(ctx); hleForward(ctx, "coreinit", "FSOpenDir"); }
HLE_FUNC(nn_save, SAVEMakeDir) { shiftForSave(ctx); hleForward(ctx, "coreinit", "FSMakeDir"); }
HLE_FUNC(nn_save, SAVERemove) { shiftForSave(ctx); hleForward(ctx, "coreinit", "FSRemove"); }
HLE_FUNC(nn_save, SAVEFlushQuota) { RET(0); }

// ------------------------------------------------------------------ nn_aoc: the DLC folder, if given, is one owned add-on title
namespace { constexpr uint64_t AOC_TITLE = 0x0005000C101C9400ull; const char* AOC_PATH = "/vol/aoc0005000c101c9400"; }
HLE_FUNC(nn_aoc, AOC_Initialize) { RET(0); }
HLE_FUNC(nn_aoc, AOC_DebugRealDeviceAccess) { RET(0); }
HLE_FUNC(nn_aoc, AOC_CalculateWorkBufferSize) { RET(0x1000); }
// AOC_ListTitle(u32* count, AOC_TitleListType* titles, u32 max, void* work, u32 workSize)
// AOC_TitleListType: u64 titleId; u32 groupId; u16 version; char path[88]; pad -> 0x68 bytes
HLE_FUNC(nn_aoc, AOC_ListTitle) {
    uint32_t n = (fsHasDlc() && ARG(2) > 0) ? 1 : 0;
    if (n) {
        uint32_t t = ARG(1);
        memset(gptr(t), 0, 0x68);
        wr32(t, uint32_t(AOC_TITLE >> 32)); wr32(t + 4, uint32_t(AOC_TITLE));
        wr32(t + 8, 0x00001C94); wr16(t + 12, 80);
        strcpy((char*)gptr(t + 14), AOC_PATH);
    }
    if (ARG(0)) wr32(ARG(0), n);
    log(Log::Hle, "AOC_ListTitle -> %u title(s)", n);
    RET(0);
}
// AOC_OpenTitle(char* pathOut, AOC_TitleListType*, void* work, u32 size)
HLE_FUNC(nn_aoc, AOC_OpenTitle) { if (ARG(0)) strcpy((char*)gptr(ARG(0)), AOC_PATH); RET(0); }
HLE_FUNC(nn_aoc, AOC_CloseTitle) { RET(0); }
// AOC_GetPurchaseInfo(u32* results, u64 titleId, u16* contentIndices, u32 count, void* work, u32 size)
HLE_FUNC(nn_aoc, AOC_GetPurchaseInfo) {
    uint32_t results = ARG(0), count = ctx.r[8];
    for (uint32_t i = 0; i < count && results; i++) wr32(results + 4 * i, 1);
    RET(0);
}

// ------------------------------------------------------------------ accounts, BOSS (SpotPass), amiibo, system app
HLE_FUNC(nn_act, Initialize__Q2_2nn3actFv) { RET(0); }
HLE_FUNC(nn_act, Finalize__Q2_2nn3actFv) { RET(0); }
HLE_FUNC(nn_act, GetSlotNo__Q2_2nn3actFv) { RET(1); }
HLE_FUNC(nn_boss, Initialize__Q2_2nn4bossFv) { RET(0); }
HLE_FUNC(nn_boss, Finalize__Q2_2nn4bossFv) { RET(0); }
HLE_FUNC(nn_boss, __ct__Q3_2nn4boss4TaskFv) { RET(ARG(0)); }
HLE_FUNC(nn_boss, __dt__Q3_2nn4boss4TaskFv) {}
HLE_FUNC(nn_boss, Initialize__Q3_2nn4boss4TaskFPCc) { RET(0); }
HLE_FUNC(nn_boss, IsRegistered__Q3_2nn4boss4TaskCFv) { RET(0); }
HLE_FUNC(nn_boss, Register__Q3_2nn4boss4TaskFRQ3_2nn4boss11TaskSetting) { RET(0); }
HLE_FUNC(nn_boss, Unregister__Q3_2nn4boss4TaskFv) { RET(0); }
HLE_FUNC(nn_boss, Run__Q3_2nn4boss4TaskFb) { RET(0); }
HLE_FUNC(nn_boss, GetTurnState__Q3_2nn4boss4TaskCFPUi) { if (ARG(1)) wr32(ARG(1), 0); RET(0); }
HLE_FUNC(nn_boss, GetResult__Q3_2nn4boss4TaskCFPUi) { if (ARG(1)) wr32(ARG(1), 0); RET(0); }
HLE_FUNC(nn_boss, __ct__Q3_2nn4boss10TaskResultFQ2_2nn6Result) { RET(ARG(0)); }
HLE_FUNC(nn_boss, ErrorCode__Q3_2nn4boss10TaskResultCFv) { RET(0); }
HLE_FUNC(nn_boss, __ct__Q3_2nn4boss17PlayReportSettingFv) { RET(ARG(0)); }
HLE_FUNC(nn_boss, __dt__Q3_2nn4boss17PlayReportSettingFv) {}
HLE_FUNC(nn_boss, Initialize__Q3_2nn4boss17PlayReportSettingFPvUi) {}
HLE_FUNC(nn_boss, Set__Q3_2nn4boss17PlayReportSettingFPCcUi) { RET(1); }
HLE_FUNC(nn_nfp, Initialize__Q2_2nn3nfpFv) { RET(0); }
HLE_FUNC(nn_nfp, Finalize__Q2_2nn3nfpFv) { RET(0); }
HLE_FUNC(nn_nfp, GetNfpState__Q2_2nn3nfpFv) { RET(1); }          // initialized, no tag
HLE_FUNC(nn_nfp, StartDetection__Q2_2nn3nfpFv) { RET(0); }
HLE_FUNC(nn_nfp, StopDetection__Q2_2nn3nfpFv) { RET(0); }
HLE_FUNC(nn_nfp, SetActivateEvent__Q2_2nn3nfpFP7OSEvent) { RET(0); }
HLE_FUNC(nn_nfp, SetDeactivateEvent__Q2_2nn3nfpFP7OSEvent) { RET(0); }
HLE_FUNC(sysapp, SYSGetArguments) { if (ARG(0)) memset(gptr(ARG(0)), 0, 0x10); RET(0); }
HLE_FUNC(sysapp, SYSLaunchMenu) {}
HLE_FUNC(sysapp, SYSLaunchSettings) {}
HLE_FUNC(sysapp, SYSSwitchToEShop) {}

// ------------------------------------------------------------------ zlib125: the system zlib, via a host z_stream per guest stream
// guest z_stream: next_in, avail_in, total_in, next_out, avail_out, total_out, msg, state, zalloc, zfree, opaque, data_type, adler, reserved
namespace {
std::mutex g_zMutex;
std::unordered_map<uint32_t, z_stream*> g_zStreams;
z_stream* zIn(uint32_t g) {
    std::lock_guard<std::mutex> lk(g_zMutex);
    auto it = g_zStreams.find(g);
    if (it == g_zStreams.end()) return nullptr;
    z_stream* z = it->second;
    z->next_in = rd32(g) ? gptr(rd32(g)) : nullptr; z->avail_in = rd32(g + 4);
    z->next_out = rd32(g + 12) ? gptr(rd32(g + 12)) : nullptr; z->avail_out = rd32(g + 16);
    return z;
}
void zOut(uint32_t g, z_stream* z) {
    wr32(g, z->next_in ? gaddr(z->next_in) : 0); wr32(g + 4, z->avail_in); wr32(g + 8, uint32_t(z->total_in));
    wr32(g + 12, z->next_out ? gaddr(z->next_out) : 0); wr32(g + 16, z->avail_out); wr32(g + 20, uint32_t(z->total_out));
    wr32(g + 24, 0); wr32(g + 28, 1); wr32(g + 44, uint32_t(z->data_type)); wr32(g + 48, uint32_t(z->adler));
}
z_stream* zNew(uint32_t g) {
    auto* z = new z_stream{};
    std::lock_guard<std::mutex> lk(g_zMutex);
    if (auto it = g_zStreams.find(g); it != g_zStreams.end()) delete it->second;
    g_zStreams[g] = z;
    return z;
}
void zFree(uint32_t g) { std::lock_guard<std::mutex> lk(g_zMutex); auto it = g_zStreams.find(g); if (it != g_zStreams.end()) { delete it->second; g_zStreams.erase(it); } }
}
HLE_FUNC(zlib125, inflateInit2_) { z_stream* z = zNew(ARG(0)); int r = inflateInit2(z, int32_t(ARG(1))); zOut(ARG(0), z); RET(r); }
HLE_FUNC(zlib125, inflate) { z_stream* z = zIn(ARG(0)); if (!z) RET(Z_STREAM_ERROR); int r = ::inflate(z, int(ARG(1))); zOut(ARG(0), z); RET(r); }
HLE_FUNC(zlib125, inflateEnd) { z_stream* z = zIn(ARG(0)); int r = z ? ::inflateEnd(z) : Z_STREAM_ERROR; zFree(ARG(0)); RET(r); }
HLE_FUNC(zlib125, deflateInit2_) {
    z_stream* z = zNew(ARG(0));
    int r = deflateInit2(z, int32_t(ARG(1)), int32_t(ARG(2)), int32_t(ARG(3)), int32_t(ARG(4)), int32_t(ARG(5)));
    zOut(ARG(0), z); RET(r);
}
HLE_FUNC(zlib125, deflate) { z_stream* z = zIn(ARG(0)); if (!z) RET(Z_STREAM_ERROR); int r = ::deflate(z, int(ARG(1))); zOut(ARG(0), z); RET(r); }
HLE_FUNC(zlib125, deflateEnd) { z_stream* z = zIn(ARG(0)); int r = z ? ::deflateEnd(z) : Z_STREAM_ERROR; zFree(ARG(0)); RET(r); }

// ------------------------------------------------------------------ snd_core (AX): silent but well-formed
namespace {
constexpr uint32_t AX_VOICE_SIZE = 0x200, AX_MAX_VOICES = 96;
uint32_t g_voicePool = 0;
bool g_voiceUsed[AX_MAX_VOICES] = {};
std::mutex g_axMutex;
}
// AX runs a 3 ms audio frame on the DSP side and calls the app's frame callbacks after each one.
// nw::snd drives its sound threads and task processing from that callback, so it must tick
// even though nothing is mixed yet. Aux and final-mix callbacks need sample buffers; they are
// recorded (so the AXGet* calls return what was set) but not called until audio output exists.
namespace {
constexpr int AX_MAX_APP_CALLBACKS = 64;
uint32_t g_axAppFrameCallbacks[AX_MAX_APP_CALLBACKS] = {};
uint32_t g_axAuxCallback[3][3] = {}, g_axAuxContext[3][3] = {}; // [device][aux bus]
uint32_t g_axFinalMixCallback[3] = {};
uint32_t g_axExceedCallback = 0;
std::atomic<bool> g_axTickStarted{false};
std::atomic<uint64_t> g_axFrames{0};

void axStartTick() {
    if (g_axTickStarted.exchange(true)) return;
    startGuestServiceThread(0, [](PPCContext& ctx, uint32_t stackTop) {
        using clock = std::chrono::steady_clock;
        auto next = clock::now();
        for (;;) {
            next += std::chrono::microseconds(3000);
            std::this_thread::sleep_until(next);
            uint32_t cbs[AX_MAX_APP_CALLBACKS];
            { std::lock_guard<std::mutex> lk(g_axMutex); memcpy(cbs, g_axAppFrameCallbacks, sizeof cbs); }
            for (uint32_t cb : cbs) {
                if (!cb) continue;
                initGuestCallContext(ctx, stackTop);
                ctx.coreId = 0;
                callGuest(ctx, cb);
            }
            // final mix: each device callback gets AXFINALMIXCBPARAM { u32 data (-> per-channel s32 buffers),
            // u16 numChannelInput, u16 numSamples, u16 numDevices, u16 numChannelOutput } with silent samples
            for (uint32_t dev = 0; dev < 2; dev++) {
                uint32_t cb = g_axFinalMixCallback[dev];
                if (!cb) continue;
                const uint32_t channels = dev == 0 ? 6 : 4, samples = 144;
                static uint32_t param[2] = {}, ptrs[2] = {}, bufs[2] = {};
                if (!param[dev]) {
                    param[dev] = runtimeAlloc(0x10, 0x20);
                    ptrs[dev] = runtimeAlloc(4 * channels * 2, 0x20);
                    bufs[dev] = runtimeAlloc(4 * samples * channels * 2, 0x40);
                }
                memset(gptr(bufs[dev]), 0, 4 * samples * channels * 2);
                for (uint32_t c = 0; c < channels * 2; c++) wr32(ptrs[dev] + 4 * c, bufs[dev] + c * samples * 4);
                wr32(param[dev], ptrs[dev]);
                wr16(param[dev] + 4, uint16_t(channels));
                wr16(param[dev] + 6, uint16_t(samples));
                wr16(param[dev] + 8, 1);
                wr16(param[dev] + 10, uint16_t(channels));
                initGuestCallContext(ctx, stackTop);
                ctx.coreId = 0;
                ctx.r[3] = param[dev];
                callGuest(ctx, cb);
            }
            g_axFrames++;
            if (clock::now() - next > std::chrono::milliseconds(100)) next = clock::now(); // don't try to catch up after a stall
        }
    });
}
}
uint64_t axFrameCount() { return g_axFrames.load(); }

HLE_FUNC(snd_core, AXInit) { axStartTick(); }
HLE_FUNC(snd_core, AXInitProfile) { axStartTick(); }
HLE_FUNC(snd_core, AXIsInit) { RET(g_axTickStarted ? 1 : 0); }
HLE_FUNC(snd_core, AXQuit) {}
// AXRegisterAppFrameCallback(func) -> 0 ok, -15 already registered / table full (AX_RESULT_*)
HLE_FUNC(snd_core, AXRegisterAppFrameCallback) {
    std::lock_guard<std::mutex> lk(g_axMutex);
    uint32_t f = ARG(0);
    if (!f) RET(uint32_t(-17));
    for (uint32_t cb : g_axAppFrameCallbacks) if (cb == f) RET(uint32_t(-15));
    for (uint32_t& cb : g_axAppFrameCallbacks) if (!cb) { cb = f; RET(0); }
    RET(uint32_t(-15));
}
HLE_FUNC(snd_core, AXDeregisterAppFrameCallback) {
    std::lock_guard<std::mutex> lk(g_axMutex);
    for (uint32_t& cb : g_axAppFrameCallbacks) if (cb == ARG(0)) { cb = 0; RET(0); }
    RET(uint32_t(-17));
}
// AXRegisterAuxCallback(device, deviceId, auxId, func, context)
HLE_FUNC(snd_core, AXRegisterAuxCallback) {
    uint32_t dev = ARG(0), aux = ARG(2);
    if (dev < 3 && aux < 3) { g_axAuxCallback[dev][aux] = ARG(3); g_axAuxContext[dev][aux] = ARG(4); }
    RET(0);
}
// AXRegisterDeviceFinalMixCallback(device, func)
HLE_FUNC(snd_core, AXRegisterDeviceFinalMixCallback) { if (ARG(0) < 3) g_axFinalMixCallback[ARG(0)] = ARG(1); RET(0); }
// AXRegisterExceedCallback(func) -> previous
HLE_FUNC(snd_core, AXRegisterExceedCallback) { uint32_t prev = g_axExceedCallback; g_axExceedCallback = ARG(0); RET(prev); }
HLE_FUNC(snd_core, AXUserIsProtected) { RET(0); }
// AXAcquireVoiceEx(priority, callback, userContext) -> AXVoice*
HLE_FUNC(snd_core, AXAcquireVoiceEx) {
    std::lock_guard<std::mutex> lk(g_axMutex);
    if (!g_voicePool) g_voicePool = runtimeAlloc(AX_VOICE_SIZE * AX_MAX_VOICES);
    for (uint32_t i = 0; i < AX_MAX_VOICES; i++) {
        if (g_voiceUsed[i]) continue;
        g_voiceUsed[i] = true;
        uint32_t v = g_voicePool + i * AX_VOICE_SIZE;
        memset(gptr(v), 0, AX_VOICE_SIZE);
        wr32(v, i);                      // index
        wr32(v + 0x0C, ARG(0));          // priority
        RET(v);
    }
    RET(0);
}
HLE_FUNC(snd_core, AXFreeVoice) {
    std::lock_guard<std::mutex> lk(g_axMutex);
    if (g_voicePool && ARG(0) >= g_voicePool) { uint32_t i = (ARG(0) - g_voicePool) / AX_VOICE_SIZE; if (i < AX_MAX_VOICES) g_voiceUsed[i] = false; }
}
HLE_FUNC(snd_core, AXGetVoiceOffsets) { if (ARG(1)) memset(gptr(ARG(1)), 0, 0x14); }
HLE_FUNC(snd_core, AXGetVoiceCurrentOffsetEx) { RET(0); }
HLE_FUNC(snd_core, AXGetVoiceLoopCount) { RET(0); }
HLE_FUNC(snd_core, AXGetDeviceMode) { if (ARG(1)) wr32(ARG(1), 0); RET(0); }
HLE_FUNC(snd_core, AXGetDeviceFinalMixCallback) { if (ARG(1)) wr32(ARG(1), ARG(0) < 3 ? g_axFinalMixCallback[ARG(0)] : 0); RET(0); }
HLE_FUNC(snd_core, AXGetDeviceFinalOutput) { RET(0); }
HLE_FUNC(snd_core, AXGetDeviceUpsampleStage) { if (ARG(1)) wr32(ARG(1), 0); RET(0); }
// AXGetAuxCallback(device, deviceId, auxId, outFunc, outContext)
HLE_FUNC(snd_core, AXGetAuxCallback) {
    uint32_t dev = ARG(0), aux = ARG(2);
    bool ok = dev < 3 && aux < 3;
    if (ARG(3)) wr32(ARG(3), ok ? g_axAuxCallback[dev][aux] : 0);
    if (ARG(4)) wr32(ARG(4), ok ? g_axAuxContext[dev][aux] : 0);
    RET(0);
}
HLE_FUNC(snd_core, AXGetSwapProfile) { RET(0); }
HLE_FUNC(snd_core, AXRmtGetSamplesLeft) { RET(0); }
HLE_FUNC(snd_core, AXRmtGetSamples) { RET(0); }
HLE_FUNC(snd_core, AXRmtAdvancePtr) { RET(0); }
// AXComputeLpfCoefs(u16 freq, u16* a0, u16* b0)
HLE_FUNC(snd_core, AXComputeLpfCoefs) { if (ARG(1)) wr16(ARG(1), 0x7FFF); if (ARG(2)) wr16(ARG(2), 0); }

// ------------------------------------------------------------------ h264 (movies): report memory needs, decode nothing yet
HLE_FUNC(h264, H264DECMemoryRequirement) { if (ctx.r[7]) wr32(ctx.r[7], 0x400000); RET(0); }
HLE_FUNC(h264, H264DECCheckMemSegmentation) { RET(0); }
HLE_FUNC(h264, H264DECInitParam) { RET(0); }
HLE_FUNC(h264, H264DECOpen) { RET(0); }
HLE_FUNC(h264, H264DECBegin) { RET(0); }
HLE_FUNC(h264, H264DECEnd) { RET(0); }
HLE_FUNC(h264, H264DECClose) { RET(0); }
HLE_FUNC(h264, H264DECSetBitstream) { RET(0); }
HLE_FUNC(h264, H264DECExecute) { RET(0x80); }   // nothing decoded
HLE_FUNC(h264, H264DECGetImageSize) { RET(-1); }
