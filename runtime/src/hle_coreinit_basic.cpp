// coreinit basics: memory copies, logging, system information, dynamic loading, exit.
#include "runtime.h"
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace cafe {

void dumpImportStats();

// ---- guest printf ----
// Arguments come from an iterator so the same formatter serves register varargs and va_list.
struct ArgSource {
    virtual uint32_t nextGpr() = 0;
    virtual uint64_t nextGpr64() = 0;
    virtual double nextFpr() = 0;
    virtual ~ArgSource() = default;
};

static std::string formatWith(uint32_t fmtAddr, ArgSource& src) {
    std::string out;
    const char* f = gstr(fmtAddr);
    for (; *f; f++) {
        if (*f != '%') { out += *f; continue; }
        std::string spec = "%";
        f++;
        while (*f && strchr("-+ #0", *f)) spec += *f++;
        while (*f && (isdigit((unsigned char)*f) || *f == '.' || *f == '*')) {
            if (*f == '*') { spec += std::to_string(int32_t(src.nextGpr())); f++; } else spec += *f++;
        }
        int lng = 0;
        while (*f && strchr("hlLqjzt", *f)) { if (*f == 'l' || *f == 'q' || *f == 'L' || *f == 'j') lng++; f++; }
        char conv = *f;
        if (!conv) break;
        char buf[512];
        switch (conv) {
        case '%': out += '%'; continue;
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
            if (lng >= 2) { spec += "ll"; spec += conv; snprintf(buf, sizeof buf, spec.c_str(), (long long)src.nextGpr64()); }
            else { spec += conv; uint32_t v = src.nextGpr();
                   if (conv == 'd' || conv == 'i') snprintf(buf, sizeof buf, spec.c_str(), int32_t(v));
                   else snprintf(buf, sizeof buf, spec.c_str(), v); }
            break;
        case 'p': snprintf(buf, sizeof buf, "0x%08X", src.nextGpr()); break;
        case 's': spec += 's'; snprintf(buf, sizeof buf, spec.c_str(), gstr(src.nextGpr())); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
            spec += conv; snprintf(buf, sizeof buf, spec.c_str(), src.nextFpr()); break;
        case 'n': src.nextGpr(); continue;
        default: buf[0] = '%'; buf[1] = conv; buf[2] = 0; break;
        }
        out += buf;
    }
    return out;
}

// Register varargs (EABI): GPRs r3..r10 then stack; FPRs f1..f8 then stack. 64-bit ints use odd/even pairs.
struct RegArgs : ArgSource {
    PPCContext& ctx; int gpr, fpr; uint32_t stack;
    RegArgs(PPCContext& c, int g, int f) : ctx(c), gpr(g), fpr(f), stack(c.r[1] + 8) {}
    uint32_t nextGpr() override { if (gpr <= 10) return ctx.r[gpr++]; uint32_t v = rd32(stack); stack += 4; return v; }
    uint64_t nextGpr64() override {
        if (gpr % 2 == 0) gpr++;
        if (gpr <= 9) { uint64_t v = uint64_t(ctx.r[gpr]) << 32 | ctx.r[gpr + 1]; gpr += 2; return v; }
        gpr = 11; stack = (stack + 7) & ~7u; uint64_t v = uint64_t(rd32(stack)) << 32 | rd32(stack + 4); stack += 8; return v;
    }
    double nextFpr() override {
        if (fpr <= 8) return ctx.f[fpr++].ps0;
        stack = (stack + 7) & ~7u; uint64_t v = uint64_t(rd32(stack)) << 32 | rd32(stack + 4); stack += 8; return ppcBitsF64(v);
    }
};

// PPC va_list: { u8 gpr; u8 fpr; u16 pad; u32 overflow_arg_area; u32 reg_save_area; }
// reg_save_area: r3..r10 (32 bytes) then f1..f8 (64 bytes)
struct VaArgs : ArgSource {
    uint32_t va;
    explicit VaArgs(uint32_t v) : va(v) {}
    uint32_t nextGpr() override {
        uint8_t g = rd8(va);
        if (g < 8) { wr8(va, g + 1); return rd32(rd32(va + 8) + 4 * g); }
        uint32_t o = rd32(va + 4); wr32(va + 4, o + 4); return rd32(o);
    }
    uint64_t nextGpr64() override {
        uint8_t g = rd8(va);
        if (g & 1) g++;
        if (g < 7) { wr8(va, g + 2); uint32_t r = rd32(va + 8); return uint64_t(rd32(r + 4 * g)) << 32 | rd32(r + 4 * g + 4); }
        wr8(va, 8);
        uint32_t o = (rd32(va + 4) + 7) & ~7u; wr32(va + 4, o + 8); return uint64_t(rd32(o)) << 32 | rd32(o + 4);
    }
    double nextFpr() override {
        uint8_t fp = rd8(va + 1);
        uint32_t a;
        if (fp < 8) { wr8(va + 1, fp + 1); a = rd32(va + 8) + 32 + 8 * fp; }
        else { a = (rd32(va + 4) + 7) & ~7u; wr32(va + 4, a + 8); }
        return ppcBitsF64(uint64_t(rd32(a)) << 32 | rd32(a + 4));
    }
};

std::string formatGuest(PPCContext& ctx, uint32_t fmtAddr, int firstGpr, int firstFpr) {
    RegArgs a(ctx, firstGpr, firstFpr); return formatWith(fmtAddr, a);
}
std::string formatGuestVa(uint32_t fmtAddr, uint32_t va) { VaArgs a(va); return formatWith(fmtAddr, a); }

static void gameLog(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    if (!s.empty()) log(Log::Game, "%s", s.c_str());
}

} // namespace cafe

using namespace cafe;

// ---- memory ----
HLE_FUNC(coreinit, memcpy) { memcpy(gptr(ARG(0)), gptr(ARG(1)), ARG(2)); gpuNotifyCpuWrite(ARG(0), ARG(2)); RET(ARG(0)); }   // COS memcpy flushes the cache
HLE_FUNC(coreinit, memmove) { memmove(gptr(ARG(0)), gptr(ARG(1)), ARG(2)); RET(ARG(0)); }
HLE_FUNC(coreinit, memset) { memset(gptr(ARG(0)), int(ARG(1)), ARG(2)); RET(ARG(0)); }
HLE_FUNC(coreinit, OSBlockMove) { memmove(gptr(ARG(0)), gptr(ARG(1)), ARG(2)); if (ARG(3)) gpuNotifyCpuWrite(ARG(0), ARG(2)); RET(ARG(0)); }
HLE_FUNC(coreinit, OSBlockSet) { memset(gptr(ARG(0)), int(ARG(1)), ARG(2)); RET(ARG(0)); }
HLE_FUNC(coreinit, DCFlushRange) { gpuNotifyCpuWrite(ARG(0), ARG(1)); }
HLE_FUNC(coreinit, DCStoreRangeNoSync) { gpuNotifyCpuWrite(ARG(0), ARG(1)); }
HLE_FUNC(coreinit, DCFlushRangeNoSync) { gpuNotifyCpuWrite(ARG(0), ARG(1)); }
HLE_FUNC(coreinit, DCInvalidateRange) {}
HLE_FUNC(coreinit, DCZeroRange) { uint32_t a = ARG(0) & ~31u, n = ((ARG(0) & 31) + ARG(1) + 31) & ~31u; memset(gptr(a), 0, n); gpuNotifyCpuWrite(a, n); }
HLE_FUNC(coreinit, OSCoherencyBarrier) { std::atomic_thread_fence(std::memory_order_seq_cst); }
HLE_FUNC(coreinit, OSMemoryBarrier) { std::atomic_thread_fence(std::memory_order_seq_cst); }

// ---- logging ----
HLE_FUNC(coreinit, OSReport) { gameLog(formatGuest(ctx, ARG(0), 4, 1)); }
HLE_FUNC(coreinit, OSVReport) { gameLog(formatGuestVa(ARG(0), ARG(1))); }
HLE_FUNC(coreinit, COSWarn) { gameLog(formatGuest(ctx, ARG(1), 5, 1)); }
HLE_FUNC(coreinit, OSConsoleWrite) { gameLog(std::string(gstr(ARG(0)), ARG(1))); }
HLE_FUNC(coreinit, OSPanic) {
    log(Log::Error, "OSPanic %s:%u: %s", gstr(ARG(0)), ARG(1), formatGuest(ctx, ARG(2), 6, 1).c_str());
    dumpImportStats(); exit(2);
}
HLE_FUNC(coreinit, OSFatal) { log(Log::Error, "OSFatal: %s", gstr(ARG(0))); dumpImportStats(); exit(2); }

// ---- process ----
HLE_FUNC(coreinit, exit) { log(Log::Info, "game called exit(%d)", int32_t(ARG(0))); dumpImportStats(); exit(int(ARG(0))); }
HLE_FUNC(coreinit, _Exit) { log(Log::Info, "game called _Exit(%d)", int32_t(ARG(0))); dumpImportStats(); exit(int(ARG(0))); }
HLE_FUNC(coreinit, OSGetShutdownReason) { RET(0); }
HLE_FUNC(coreinit, OSSavesDone_ReadyToRelease) {}
HLE_FUNC(coreinit, OSIsDebuggerInitialized) { RET(0); }
HLE_FUNC(coreinit, OSIsDebuggerPresent) { RET(0); }
HLE_FUNC(coreinit, OSEnableHomeButtonMenu) { RET(1); }
HLE_FUNC(coreinit, OSIsHomeButtonMenuEnabled) { RET(1); }
HLE_FUNC(coreinit, IMEnableDim) { RET(0); }
HLE_FUNC(coreinit, IMDisableDim) { RET(0); }
HLE_FUNC(coreinit, ENVGetEnvironmentVariable) { if (ARG(1) && ARG(2)) wr8(ARG(1), 0); RET(1); }

// OSSystemInfo { busClock, coreClock, u64 ticksSince2000, l2cacheSize[3], coreClockToBusClockRatio }
HLE_FUNC(coreinit, OSGetSystemInfo) {
    static uint32_t info = 0;
    if (!info) {
        info = runtimeAlloc(0x20);
        wr32(info, 248625000); wr32(info + 4, 1243125000);
        wr32(info + 0x10, 0x80000); wr32(info + 0x14, 0x200000); wr32(info + 0x18, 0x80000); wr32(info + 0x1C, 5);
    }
    RET(info);
}

// ---- system settings ----
HLE_FUNC(coreinit, MCP_Open) { RET(1); }
HLE_FUNC(coreinit, MCP_Close) { RET(0); }
HLE_FUNC(coreinit, MCP_GetSysProdSettings) { memset(gptr(ARG(1)), 0, 0x46); wr8(ARG(1) + 0x3, 2); wr8(ARG(1) + 0x7, 2); RET(0); }   // region: USA
HLE_FUNC(coreinit, UCOpen) { RET(1); }
HLE_FUNC(coreinit, UCClose) { RET(0); }
// UCReadSysConfig(handle, count, UCSysConfig* settings): {char name[64]; u32 access; u32 type; s32 error; u32 size; u32 data}
HLE_FUNC(coreinit, UCReadSysConfig) {
    uint32_t n = ARG(1), s = ARG(2);
    for (uint32_t i = 0; i < n; i++, s += 0x54) {
        std::string name = gstr(s);
        uint32_t size = rd32(s + 0x4C), data = rd32(s + 0x50);
        if (data && size) memset(gptr(data), 0, size);
        uint32_t value = 0;
        if (name.find("language") != std::string::npos) value = 1;          // English
        else if (name.find("cntry_reg") != std::string::npos) value = 49;   // United States
        if (data) { if (size >= 4) wr32(data, value); else if (size == 1) wr8(data, uint8_t(value)); }
        wr32(s + 0x48, 0);
        log(Log::Hle, "UCReadSysConfig %s -> %u", name.c_str(), value);
    }
    RET(0);
}

// ---- dynamic loading: modules are identified by small handles; exports resolve to HLE thunks ----
static std::mutex g_dynMutex;
static std::unordered_map<uint32_t, std::string> g_dynModules;
HLE_FUNC(coreinit, OSDynLoad_SetAllocator) { RET(0); }
HLE_FUNC(coreinit, OSDynLoad_Acquire) {
    std::string name = gstr(ARG(0));
    if (auto p = name.rfind(".rpl"); p != std::string::npos) name.resize(p);
    std::lock_guard<std::mutex> lk(g_dynMutex);
    uint32_t h = 0x1000 + uint32_t(g_dynModules.size());
    g_dynModules[h] = name;
    if (ARG(1)) wr32(ARG(1), h);
    log(Log::Hle, "OSDynLoad_Acquire(%s) -> %X", name.c_str(), h);
    RET(0);
}
HLE_FUNC(coreinit, OSDynLoad_Release) {}
// OSDynLoad_FindExport(handle, isData, name, void** out)
HLE_FUNC(coreinit, OSDynLoad_FindExport) {
    std::string mod;
    { std::lock_guard<std::mutex> lk(g_dynMutex); auto it = g_dynModules.find(ARG(0)); if (it != g_dynModules.end()) mod = it->second; }
    const char* name = gstr(ARG(2));
    HleFunc f = hleFind(mod.c_str(), name);
    if (!f || ARG(1)) {
        log(Log::Warn, "OSDynLoad_FindExport(%s, %s%s): not available", mod.c_str(), name, ARG(1) ? " [data]" : "");
        if (ARG(3)) wr32(ARG(3), 0);
        RET(0xBAD10001);
    }
    if (ARG(3)) wr32(ARG(3), hleThunk(f, name));
    RET(0);
}
