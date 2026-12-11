#include <cstring>
#include <tuple>
// Guest memory, function lookup, HLE dispatch, CPU helpers, logging, crash reporting.
#include "runtime.h"
#include <thread>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#include <dlfcn.h>
#include <execinfo.h>
#include <sys/mman.h>
#include <ucontext.h>
#endif

// tables emitted by cafe-recomp
struct PPCFuncMapping { uint32_t guest; PPCFunc* host; };
extern const PPCFuncMapping PPCFuncMappings[];
extern const PPCFuncMapping PPCImportMappings[];
extern const PPCImportInfo PPCFuncImports[];

namespace cafe {

uint8_t* g_base = nullptr;
bool g_traceHle = false;
static std::mutex g_logMutex;
static thread_local const char* t_lastHle = nullptr;

// ------------------------------------------------------------------ logging
void log(Log kind, const char* f, ...) {
    static const char* tag[] = {"info", "warn", "ERROR", "hle", "game"};
    char buf[2048];
    va_list ap; va_start(ap, f); vsnprintf(buf, sizeof buf, f, ap); va_end(ap);
    std::lock_guard<std::mutex> lk(g_logMutex);
    fprintf(stderr, "[%s] %s\n", tag[int(kind)], buf);
    fflush(stderr);
}

// ------------------------------------------------------------------ memory
bool memoryInit() {
    const uint64_t size = 0x100000000ull;
#ifdef _WIN32
    g_base = (uint8_t*)VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
#else
    void* p = mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    g_base = p == MAP_FAILED ? nullptr : (uint8_t*)p;
#endif
    if (!g_base) { log(Log::Error, "could not reserve 4 GiB of address space"); return false; }
    struct { uint32_t a, s; } regions[] = {
        {0x00E00000, 0x00200000},      // trampoline area
        {0x01800000, 0x00400000},      // code cave for code patches (same place Cemu puts it)
        {TEXT_AREA, 0x0C000000},       // code
        {RUNTIME_AREA, RUNTIME_AREA_END - RUNTIME_AREA},
        {MEM2_START, MEM2_END - MEM2_START},
        {0xE0000000, 0x04000000},      // foreground bucket
        {MEM1_START, MEM1_END - MEM1_START},
        {0xF8000000, 0x02000000},      // shared area
        {0xFFC00000, 0x00100000},      // locked cache + per-core page area
        {0xFFFFF000, 0x00001000},
    };
    for (auto& r : regions) if (!memoryCommit(r.a, r.s)) return false;
    return true;
}

bool memoryCommit(uint32_t addr, uint32_t size) {
#ifdef _WIN32
    bool ok = VirtualAlloc(g_base + addr, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
    bool ok = mprotect(g_base + addr, size, PROT_READ | PROT_WRITE) == 0;
#endif
    if (!ok) log(Log::Error, "commit failed at %08X size %08X", addr, size);
    return ok;
}

// ---- allocators ----
static std::mutex g_allocMutex;
static uint32_t g_runtimeTop = RUNTIME_AREA + 0x00900000; // after data imports and thunk addresses
uint32_t runtimeAlloc(uint32_t size, uint32_t align) {
    std::lock_guard<std::mutex> lk(g_allocMutex);
    uint32_t a = (g_runtimeTop + align - 1) & ~(align - 1);
    if (a + size > RUNTIME_AREA_END) { log(Log::Error, "runtime area exhausted"); abort(); }
    g_runtimeTop = a + size;
    memset(gptr(a), 0, size);
    return a;
}

// ------------------------------------------------------------------ function lookup
static std::vector<PPCFunc*> g_textTable;
static uint32_t g_textStart = 0;
static std::unordered_map<uint32_t, PPCFunc*> g_otherFuncs;  // import stubs
static std::vector<HleFunc> g_thunks;
static std::vector<const char*> g_thunkNames;
static std::mutex g_thunkMutex;

void buildFunctionTable(uint32_t textStart, uint32_t textEnd) {
    g_textStart = textStart;
    g_textTable.assign((textEnd - textStart) / 4, nullptr);
    size_t n = 0;
    for (auto* m = PPCFuncMappings; m->host; m++, n++)
        if (m->guest >= textStart && m->guest < textEnd) g_textTable[(m->guest - textStart) / 4] = m->host;
    for (auto* m = PPCImportMappings; m->host; m++) g_otherFuncs[m->guest] = m->host;
    log(Log::Info, "function table: %zu functions, %zu import stubs", n, g_otherFuncs.size());
}

uint32_t hleThunk(HleFunc f, const char* name) {
    std::lock_guard<std::mutex> lk(g_thunkMutex);
    for (size_t i = 0; i < g_thunks.size(); i++) if (g_thunks[i] == f) return HLE_THUNK_BASE + uint32_t(i) * 4;
    g_thunks.push_back(f); g_thunkNames.push_back(name);
    return HLE_THUNK_BASE + uint32_t(g_thunks.size() - 1) * 4;
}

} // namespace cafe

using namespace cafe;

PPCFunc* ppcLookupFunc(uint32_t a) {
    if (a >= g_textStart && a - g_textStart < g_textTable.size() * 4 && !(a & 3)) return g_textTable[(a - g_textStart) / 4];
    if (a >= HLE_THUNK_BASE && a < HLE_THUNK_END) {
        size_t i = (a - HLE_THUNK_BASE) / 4;
        std::lock_guard<std::mutex> lk(g_thunkMutex);
        return i < g_thunks.size() ? (PPCFunc*)g_thunks[i] : nullptr;
    }
    auto it = g_otherFuncs.find(a);
    return it == g_otherFuncs.end() ? nullptr : it->second;
}

void ppcUnresolvedCall(PPCContext& ctx, uint32_t a, uint32_t pc) {
    log(Log::Error, "call to unknown guest address %08X from %08X (lr=%08X, last HLE: %s)", a, pc, ctx.lr, t_lastHle ? t_lastHle : "-");
    abort();
}
void ppcTrap(PPCContext& ctx, uint8_t*, uint32_t pc) {
    log(Log::Error, "guest trap at %08X (lr=%08X, last HLE: %s)", pc, ctx.lr, t_lastHle ? t_lastHle : "-");
    abort();
}
void ppcSyscall(PPCContext&, uint8_t*, uint32_t pc) { log(Log::Warn, "syscall at %08X ignored", pc); }

// Same condition as Cemu's hleExport_breathOfTheWild_busyLoop: r24 points at the job queue
// (+0x7C pending count, +0x80 active flag), r22 != 0 means the worker has its own reason to keep going.
void ppcSpinHint(PPCContext& ctx, uint8_t* base) {
    uint32_t pending = PPC_LOAD_U32(ctx.r[24] + 0x7C);
    uint8_t active = PPC_LOAD_U8(ctx.r[24] + 0x80);
    if (!(active == 0 || ctx.r[22] != 0 || pending > 0)) std::this_thread::yield();
}

uint64_t ppcReadTimebase() {
    // Espresso timebase: bus clock 248.625 MHz / 4 = 62.15625 MHz
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    uint64_t ns = duration_cast<nanoseconds>(steady_clock::now() - start).count();
    return (ns / 1000) * 62156250ull / 1000000ull + (ns % 1000) * 62156250ull / 1000000000ull;
}

// ---- quantized paired single load/store (GQR != 0) ----
static double dequant(uint32_t type, int32_t raw, int scale) { (void)type; return std::ldexp(double(raw), -scale); }
static int gqrScale(uint32_t bits) { int s = bits & 0x3F; return s & 0x20 ? s - 64 : s; }
void ppcPsqLoad(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t fd, uint32_t w, uint32_t gi) {
    uint32_t g = ctx.gqr[gi], type = (g >> 16) & 7; int scale = gqrScale(g >> 24);
    auto one = [&](uint32_t a) -> double {
        switch (type) {
        case 4: return dequant(type, PPC_LOAD_U8(a), scale);
        case 5: return dequant(type, PPC_LOAD_U16(a), scale);
        case 6: return dequant(type, int8_t(PPC_LOAD_U8(a)), scale);
        case 7: return dequant(type, int16_t(PPC_LOAD_U16(a)), scale);
        default: return ppcLoadF32(base, a);
        }
    };
    uint32_t sz = (type == 4 || type == 6) ? 1 : (type == 5 || type == 7) ? 2 : 4;
    ctx.f[fd].ps0 = one(ea);
    ctx.f[fd].ps1 = w ? 1.0 : one(ea + sz);
}
void ppcPsqStore(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t fs, uint32_t w, uint32_t gi) {
    uint32_t g = ctx.gqr[gi], type = g & 7; int scale = gqrScale(g >> 8);
    auto q = [&](double v, double lo, double hi) { v = std::ldexp(v, scale); return v < lo ? lo : v > hi ? hi : v; };
    auto one = [&](uint32_t a, double v) {
        switch (type) {
        case 4: PPC_STORE_U8(a, uint8_t(q(v, 0, 255))); break;
        case 5: PPC_STORE_U16(a, uint16_t(q(v, 0, 65535))); break;
        case 6: PPC_STORE_U8(a, uint8_t(int8_t(q(v, -128, 127)))); break;
        case 7: PPC_STORE_U16(a, uint16_t(int16_t(q(v, -32768, 32767)))); break;
        default: ppcStoreF32(base, a, v); break;
        }
    };
    uint32_t sz = (type == 4 || type == 6) ? 1 : (type == 5 || type == 7) ? 2 : 4;
    one(ea, ctx.f[fs].ps0);
    if (!w) one(ea + sz, ctx.f[fs].ps1);
}

// ------------------------------------------------------------------ HLE registry + dispatch
namespace cafe {
static std::map<std::string, HleFunc>& registry() { static std::map<std::string, HleFunc> r; return r; }
void hleRegister(const char* lib, const char* name, HleFunc f) { registry()[std::string(lib) + "." + name] = f; }
HleFunc hleFind(const char* lib, const char* name) {
    auto it = registry().find(std::string(lib) + "." + name);
    return it == registry().end() ? nullptr : it->second;
}
static std::vector<HleFunc> g_importTable;
static std::vector<std::string> g_importNames;
static std::vector<std::atomic<uint32_t>>* g_importCalls;

void resolveImports() {
    size_t n = 0, ok = 0;
    for (auto* i = PPCFuncImports; i->library; i++) n++;
    g_importTable.resize(n); g_importNames.resize(n);
    g_importCalls = new std::vector<std::atomic<uint32_t>>(n);
    for (size_t k = 0; k < n; k++) {
        auto& i = PPCFuncImports[k];
        g_importNames[k] = std::string(i.library) + "." + i.name;
        g_importTable[k] = hleFind(i.library, i.name);
        ok += g_importTable[k] != nullptr;
    }
    log(Log::Info, "imports: %zu of %zu implemented", ok, n);
}

void dumpImportStats() {
    if (!g_importCalls) return;
    std::vector<std::pair<uint32_t, size_t>> v;
    for (size_t k = 0; k < g_importCalls->size(); k++) if ((*g_importCalls)[k]) v.push_back({(*g_importCalls)[k].load(), k});
    std::sort(v.rbegin(), v.rend());
    log(Log::Info, "import call counts (%zu distinct functions called):", v.size());
    for (auto& [c, k] : v) log(Log::Info, "  %8u %s%s", c, g_importNames[k].c_str(), g_importTable[k] ? "" : "   <-- NOT IMPLEMENTED");
}
} // namespace cafe

// CAFE_BT=name1,name2[,...] prints the guest call stack for the first CAFE_BT_COUNT (default 3) calls of each import.
static std::vector<uint8_t>* g_btImports = nullptr;
static uint32_t g_btLimit = 3;
// The live guest context of this thread (every translated function on a thread shares one PPCContext);
// lets the crash handler print the game's call stack on any platform, without debug symbols.
static thread_local PPCContext* t_guestCtx = nullptr;
static void guestBacktrace(PPCContext& ctx, const char* what) {
    std::string line;
    char buf[16];
    snprintf(buf, sizeof buf, "%08X", ctx.lr); line += buf;
    uint32_t sp = ctx.r[1];
    // stacks live in the MEM2 heap; never read outside it (this also runs inside the crash handler)
    for (int i = 0; i < 24 && sp >= 0x10000000u && sp < 0x50000000u - 8; i++) {
        uint32_t back = rd32(sp);
        if (!back || back <= sp || back >= 0x50000000u - 8) break;
        uint32_t lr = rd32(back + 4);
        if (!lr) break;
        snprintf(buf, sizeof buf, " <- %08X", lr); line += buf;
        sp = back;
    }
    log(Log::Info, "[bt] %s: %s", what, line.c_str());
}
// Stall report (photo mode watchdog): which imports a stuck thread keeps calling, and where its guest stack is.
namespace cafe {
void stallReport(PPCContext* frameCtx) {
    std::thread([frameCtx] {
        std::vector<uint32_t> before;
        if (g_importCalls) for (auto& c : *g_importCalls) before.push_back(c.load());
        if (frameCtx) {
            log(Log::Info, "stall report: frame thread lr %08X sp %08X", frameCtx->lr, frameCtx->r[1]);
            guestBacktrace(*frameCtx, "frame thread");
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (frameCtx) guestBacktrace(*frameCtx, "frame thread, 1 s later");
        if (!g_importCalls) return;
        std::vector<std::pair<uint32_t, size_t>> v;
        for (size_t k = 0; k < before.size(); k++) {
            const uint32_t d = (*g_importCalls)[k].load() - before[k];
            if (d) v.push_back({d, k});
        }
        std::sort(v.rbegin(), v.rend());
        log(Log::Info, "stall report: system calls in the next second (%zu kinds):", v.size());
        for (size_t i = 0; i < v.size() && i < 15; i++) log(Log::Info, "  %8u %s", v[i].first, g_importNames[v[i].second].c_str());
    }).detach();
}
}

static void initGuestBacktraceFilterImpl() {
    const char* env = getenv("CAFE_BT");
    if (!env) return;
    if (const char* n = getenv("CAFE_BT_COUNT")) g_btLimit = uint32_t(atoi(n));
    g_btImports = new std::vector<uint8_t>(g_importNames.size(), 0);
    std::string list = env;
    for (size_t i = 0; i < g_importNames.size(); i++) {
        const std::string& n = g_importNames[i];
        size_t dot = n.find('.');
        std::string shortName = dot == std::string::npos ? n : n.substr(dot + 1);
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t c = list.find(',', pos); if (c == std::string::npos) c = list.size();
            std::string item = list.substr(pos, c - pos);
            if (!item.empty() && (item == n || item == shortName)) (*g_btImports)[i] = 1;
            pos = c + 1;
        }
    }
}

void ppcHleCall(PPCContext& ctx, uint8_t* base, uint32_t idx) {
    (*g_importCalls)[idx]++;
    t_lastHle = g_importNames[idx].c_str();
    t_guestCtx = &ctx;
    if (g_traceHle) log(Log::Hle, "%s(%08X, %08X, %08X, %08X) lr=%08X", t_lastHle, ctx.r[3], ctx.r[4], ctx.r[5], ctx.r[6], ctx.lr);
    if (g_btImports && (*g_btImports)[idx] && (*g_importCalls)[idx] <= g_btLimit) guestBacktrace(ctx, t_lastHle);
    if (HleFunc f = g_importTable[idx]) { f(ctx, base); return; }
    if ((*g_importCalls)[idx] == 1) log(Log::Warn, "unimplemented: %s (lr=%08X) -> returning 0", t_lastHle, ctx.lr);
    ctx.r[3] = 0;
}

namespace cafe {
// ---- wait profile: where game threads spend time blocked, logged with the status line ----
namespace {
struct WaitKey { const char* kind; uint32_t thread, lr; bool operator<(const WaitKey& o) const {
    return std::tie(kind, thread, lr) < std::tie(o.kind, o.thread, o.lr); } };
struct WaitStat { uint64_t ns = 0, count = 0; };
std::mutex g_waitProfMutex;
std::map<WaitKey, WaitStat> g_waitProf;
}
void waitProfileAdd(const char* kind, uint32_t thread, uint32_t lr, uint64_t ns) {
    std::lock_guard<std::mutex> lk(g_waitProfMutex);
    auto& w = g_waitProf[{kind, thread, lr}];
    w.ns += ns; w.count++;
}
std::string waitProfileTake(double seconds) {
    std::vector<std::pair<WaitKey, WaitStat>> v;
    { std::lock_guard<std::mutex> lk(g_waitProfMutex); v.assign(g_waitProf.begin(), g_waitProf.end()); g_waitProf.clear(); }
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.ns > b.second.ns; });
    // the frame thread (the one that swaps buffers) first: everything it waits on, since that sets the frame rate
    uint32_t frameThread = 0;
    for (auto& [k, w] : v) if (!strcmp(k.kind, "SwapScanBuf")) { frameThread = k.thread; break; }
    std::vector<std::pair<WaitKey, WaitStat>> sel;
    for (auto& e : v) if (frameThread && e.first.thread == frameThread && sel.size() < 14) sel.push_back(e);
    for (auto& e : v) if (e.first.thread != frameThread && sel.size() < 20) sel.push_back(e);
    v = sel;
    std::string out;
    char buf[160];
    for (size_t i = 0; i < v.size(); i++) {
        snprintf(buf, sizeof buf, "\n    %-12s thread %08X lr %08X: %5.0f ms/s, %6.1f per s, %.2f ms each", v[i].first.kind,
                 v[i].first.thread, v[i].first.lr, v[i].second.ns / 1e6 / seconds, v[i].second.count / seconds,
                 v[i].second.ns / 1e6 / double(v[i].second.count));
        out += buf;
    }
    return out;
}
PPCContext* currentGuestContext() { return t_guestCtx; }
void setCurrentGuestContext(PPCContext* ctx) { t_guestCtx = ctx; }
void initGuestBacktraceFilter() { initGuestBacktraceFilterImpl(); }
void callGuest(PPCContext& ctx, uint32_t func) {
    PPCFunc* f = ppcLookupFunc(func);
    if (!f) ppcUnresolvedCall(ctx, func, 0);
    PPCContext* prevCtx = t_guestCtx;
    t_guestCtx = &ctx;
    uint32_t savedLr = ctx.lr;
    f(ctx, g_base);
    ctx.lr = savedLr;
    t_guestCtx = prevCtx;
}

// ------------------------------------------------------------------ crash reporting
static void reportFault(const void* hostAddr) {
    uintptr_t a = uintptr_t(hostAddr), b = uintptr_t(g_base);
    if (a >= b && a - b < 0x100000000ull)
        log(Log::Error, "guest memory fault at guest address %08X (last HLE call: %s)", uint32_t(a - b), t_lastHle ? t_lastHle : "-");
    else
        log(Log::Error, "host memory fault at %p (last HLE call: %s)", hostAddr, t_lastHle ? t_lastHle : "-");
    if (t_guestCtx) {
        // guest call stack: the game functions that were running, innermost first (addresses in U-King.rpx)
        log(Log::Error, "guest registers: lr %08X sp %08X r3 %08X r4 %08X", t_guestCtx->lr, t_guestCtx->r[1], t_guestCtx->r[3], t_guestCtx->r[4]);
        guestBacktrace(*t_guestCtx, "crash: guest call stack");
    } else {
        log(Log::Error, "no guest context on this thread (crash outside game code)");
    }
    cafe::fsLogRecentOpens();
    dumpImportStats();
}
#ifdef _WIN32
// ------------------------------------------------------------------ memory watchpoints (debugging, Windows)
// watchStart(addresses, seconds): watches 8 bytes at each guest address for a few seconds. The guest pages
// holding them are made inaccessible, and every access is caught, attributed to the recompiled guest function
// that made it (by host code address), let through with a single step, and counted. A summary goes to the log.
namespace {
struct WatchHit { uint32_t func; uint32_t watch; uint32_t write; std::atomic<uint32_t> count; uint32_t bt[6]; };
constexpr int kMaxHits = 256;
WatchHit g_hits[kMaxHits];
std::atomic<int> g_hitCount{0};
std::atomic_flag g_hitLock = ATOMIC_FLAG_INIT;
std::vector<uint32_t> g_watchAddrs;
std::vector<uintptr_t> g_watchPages;
std::atomic<bool> g_watchArmed{false};
std::vector<std::pair<uintptr_t, uint32_t>> g_hostToGuest;   // sorted host function start -> guest address
thread_local uintptr_t t_reprotectPage = 0;

uint32_t guestFuncForHost(uintptr_t rip) {
    auto it = std::upper_bound(g_hostToGuest.begin(), g_hostToGuest.end(), std::make_pair(rip, UINT32_MAX));
    if (it == g_hostToGuest.begin()) return 0;
    --it;
    return rip - it->first < 0x40000 ? it->second : 0;   // further away than any function: not recompiled code
}

void protectWatchPages(bool on) {
    for (uintptr_t pg : g_watchPages) { DWORD old; VirtualProtect((void*)pg, 4096, on ? PAGE_NOACCESS : PAGE_READWRITE, &old); }
}

void recordHit(uint32_t func, uint32_t watch, bool write) {
    while (g_hitLock.test_and_set(std::memory_order_acquire)) {}
    int n = g_hitCount.load();
    for (int i = 0; i < n; i++)
        if (g_hits[i].func == func && g_hits[i].watch == watch && g_hits[i].write == (uint32_t)write) { g_hits[i].count++; g_hitLock.clear(std::memory_order_release); return; }
    if (n < kMaxHits) {
        WatchHit& h = g_hits[n];
        h.func = func; h.watch = watch; h.write = write; h.count = 1;
        memset(h.bt, 0, sizeof h.bt);
        if (t_guestCtx) {
            h.bt[0] = t_guestCtx->lr;
            uint32_t sp = t_guestCtx->r[1];
            for (int k = 1; k < 6 && sp >= 0x10000000u && sp < 0x50000000u - 8; k++) {
                uint32_t back = rd32(sp);
                if (!back || back <= sp || back >= 0x50000000u - 8) break;
                h.bt[k] = rd32(back + 4);
                sp = back;
            }
        }
        g_hitCount = n + 1;
    }
    g_hitLock.clear(std::memory_order_release);
}
} // namespace

// (already inside namespace cafe here)
void watchStart(const std::vector<uint32_t>& addrs, int seconds) {
    if (g_watchArmed) return;
    g_watchAddrs = addrs;
    g_watchPages.clear();
    for (uint32_t v : g_watchAddrs) {
        uintptr_t pg = (uintptr_t(g_base) + v) & ~uintptr_t(4095);
        if (std::find(g_watchPages.begin(), g_watchPages.end(), pg) == g_watchPages.end()) g_watchPages.push_back(pg);
    }
    static bool inited = false;
    if (!inited) {
        inited = true;
        for (size_t i = 0; i < g_textTable.size(); i++)
            if (g_textTable[i]) g_hostToGuest.push_back({uintptr_t(g_textTable[i]), uint32_t(g_textStart + i * 4)});
        std::sort(g_hostToGuest.begin(), g_hostToGuest.end());
        g_hostToGuest.erase(std::unique(g_hostToGuest.begin(), g_hostToGuest.end(),
            [](auto& a, auto& b) { return a.first == b.first; }), g_hostToGuest.end());
        log(Log::Info, "watch: %zu functions mapped", g_hostToGuest.size());
    }
    log(Log::Info, "watch: %zu addresses on %zu pages", g_watchAddrs.size(), g_watchPages.size());
    if (g_watchAddrs.empty() || g_watchArmed.exchange(true)) return;
    log(Log::Info, "watch: armed for %d s", seconds);
    protectWatchPages(true);
    std::thread([seconds] {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        g_watchArmed = false;
        protectWatchPages(false);
        int n = g_hitCount.load();
        std::vector<int> order(n);
        for (int i = 0; i < n; i++) order[i] = i;
        std::sort(order.begin(), order.end(), [](int a, int b) { return g_hits[a].count > g_hits[b].count; });
        log(Log::Info, "watch: %d distinct accessors", n);
        for (int i : order) {
            WatchHit& h = g_hits[i];
            log(Log::Info, "watch: %s %08X by %s%08X x%u  [bt %08X %08X %08X %08X %08X %08X]",
                h.write ? "WRITE" : "read ", h.watch, h.func ? "func " : "host/unknown ", h.func, h.count.load(),
                h.bt[0], h.bt[1], h.bt[2], h.bt[3], h.bt[4], h.bt[5]);
        }
        g_hitCount = 0;
    }).detach();
}

static LONG CALLBACK vectoredHandler(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_SINGLE_STEP && t_reprotectPage) {
        // the watched access went through: close the page again
        if (g_watchArmed) { DWORD old; VirtualProtect((void*)t_reprotectPage, 4096, PAGE_NOACCESS, &old); }
        t_reprotectPage = 0;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code == EXCEPTION_ACCESS_VIOLATION && !g_watchPages.empty()) {
        uintptr_t addr = (uintptr_t)e->ExceptionRecord->ExceptionInformation[1];
        uintptr_t pg = addr & ~uintptr_t(4095);
        if (std::find(g_watchPages.begin(), g_watchPages.end(), pg) != g_watchPages.end()) {
            uint32_t guest = uint32_t(addr - uintptr_t(g_base));
            for (uint32_t w : g_watchAddrs)
                if (guest >= w && guest < w + 8) {
                    recordHit(guestFuncForHost((uintptr_t)e->ContextRecord->Rip), w, e->ExceptionRecord->ExceptionInformation[0] == 1);
                    break;
                }
            DWORD old;
            VirtualProtect((void*)pg, 4096, PAGE_READWRITE, &old);
            t_reprotectPage = pg;
            e->ContextRecord->EFlags |= 0x100;   // trap after this one instruction
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (code == EXCEPTION_ACCESS_VIOLATION) {
        reportFault((const void*)e->ExceptionRecord->ExceptionInformation[1]);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
void installCrashHandler() { AddVectoredExceptionHandler(1, vectoredHandler); }
#else
void watchStart(const std::vector<uint32_t>&, int) { log(Log::Info, "watch: memory watchpoints are only available on Windows"); }
// Print the faulting host function and a backtrace; recompiled functions are named sub_<guest address>.
static void segv(int, siginfo_t* si, void* uc) {
    reportFault(si->si_addr);
#if defined(__x86_64__)
    void* pc = (void*)((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP];
    Dl_info di{};
    if (dladdr(pc, &di) && di.dli_sname) log(Log::Error, "faulting function: %s+0x%lx", di.dli_sname, (long)((char*)pc - (char*)di.dli_saddr));
#endif
    void* frames[48];
    int n = backtrace(frames, 48);
    char** names = backtrace_symbols(frames, n);
    bool guestOnly = uintptr_t(si->si_addr) - uintptr_t(g_base) < 0x100000000ull;
    for (int i = 0; i < n && names; i++)
        if (!guestOnly || strstr(names[i], "sub_") || strstr(names[i], "hle_")) log(Log::Error, "  at %s", names[i]);
    _exit(3);
}
void installCrashHandler() {
    static char altstack[1 << 16];
    stack_t ss{}; ss.ss_sp = altstack; ss.ss_size = sizeof altstack; sigaltstack(&ss, nullptr);
    struct sigaction sa{}; sa.sa_sigaction = segv; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
}
#endif

void initContext(PPCContext& ctx, uint32_t stackTop, uint32_t sda, uint32_t sda2) {
    ctx = PPCContext{};
    stackTop &= ~7u;
    wr32(stackTop - 4, 0); wr32(stackTop - 8, 0);
    ctx.r[1] = stackTop - 8;
    ctx.r[2] = sda2;
    ctx.r[13] = sda;
    ctx.fpscr = 4;
    ctx.gqr[2] = 0x40004; ctx.gqr[3] = 0x50005; ctx.gqr[4] = 0x60006; ctx.gqr[5] = 0x70007;
    ctx.reservedAddr = 0xFFFFFFFF;
}
} // namespace cafe
