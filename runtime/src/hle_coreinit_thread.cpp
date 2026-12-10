// coreinit threads, synchronization primitives, alarms and time.
// Every guest thread runs on its own host thread. Guest sync objects are backed by
// host objects keyed by the guest object's address.
#include "runtime.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace cafe {

constexpr uint64_t TIMER_HZ = 62156250;
constexpr size_t HOST_STACK = 256ull << 20;   // native stack per guest thread (reserved, not committed)
uint64_t nsToTicks(uint64_t ns) { return ns / 1000 * TIMER_HZ / 1000000 + ns % 1000 * TIMER_HZ / 1000000000; }
uint64_t ticksToNs(uint64_t t) { return t / TIMER_HZ * 1000000000ull + t % TIMER_HZ * 1000000000ull / TIMER_HZ; }
static uint64_t arg64(PPCContext& ctx, int firstReg) { return uint64_t(ctx.r[firstReg]) << 32 | ctx.r[firstReg + 1]; }

// ------------------------------------------------------------------ host threads
void startHostThread(void (*fn)(void*), void* arg, size_t stackBytes) {
#ifdef _WIN32
    struct P { void (*fn)(void*); void* arg; };
    auto* p = new P{fn, arg};
    HANDLE h = CreateThread(nullptr, stackBytes, [](LPVOID x) -> DWORD { auto* p = (P*)x; p->fn(p->arg); delete p; return 0; },
                            p, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (h) CloseHandle(h);
#else
    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, stackBytes);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    struct P { void (*fn)(void*); void* arg; };
    auto* p = new P{fn, arg};
    pthread_t t;
    pthread_create(&t, &at, [](void* x) -> void* { auto* p = (P*)x; p->fn(p->arg); delete p; return nullptr; }, p);
    pthread_attr_destroy(&at);
#endif
}

// ------------------------------------------------------------------ guest threads
namespace {
struct ThreadInfo {
    uint32_t addr = 0, entry = 0, argc = 0, argv = 0, stackTop = 0, stackSize = 0;
    int32_t priority = 16;
    uint32_t affinity = 2, core = 1;
    uint32_t name = 0;
    uint32_t specific[16] = {};
    int suspendCount = 1;
    bool started = false, finished = false;
    uint32_t result = 0;
    uint32_t tlsBlock = 0;
    // what the thread is blocked on (for the thread dump)
    std::atomic<const char*> waitKind{nullptr};
    std::atomic<uint32_t> waitObj{0}, waitLr{0};
    std::atomic<uint64_t> hleCalls{0};
    std::mutex m;
    std::condition_variable cv;
};
std::mutex g_threadsMutex;
std::unordered_map<uint32_t, std::shared_ptr<ThreadInfo>> g_threads;
thread_local ThreadInfo* t_self = nullptr;
uint32_t g_sda = 0, g_sda2 = 0;

struct WaitScope {
    const char* kind; uint32_t lr; std::chrono::steady_clock::time_point t0;
    WaitScope(const char* k, uint32_t obj, uint32_t l) : kind(k), lr(l), t0(std::chrono::steady_clock::now()) {
        if (t_self) { t_self->waitObj = obj; t_self->waitLr = lr; t_self->waitKind = kind; }
    }
    ~WaitScope() {
        if (t_self) t_self->waitKind = nullptr;
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        cafe::waitProfileAdd(kind, t_self ? t_self->addr : 0, lr, uint64_t(ns));
    }
};
#define WAIT_SCOPE(kind, obj) WaitScope _ws(kind, obj, ctx.lr)

std::shared_ptr<ThreadInfo> threadOf(uint32_t a) {
    std::lock_guard<std::mutex> lk(g_threadsMutex);
    auto it = g_threads.find(a);
    return it == g_threads.end() ? nullptr : it->second;
}

void threadMain(void* p) {
    auto ti = *(std::shared_ptr<ThreadInfo>*)p;
    delete (std::shared_ptr<ThreadInfo>*)p;
    t_self = ti.get();
    PPCContext ctx;
    initContext(ctx, ti->stackTop, g_sda, g_sda2);
    ctx.coreId = ti->core;
    ctx.r[3] = ti->argc; ctx.r[4] = ti->argv;
    callGuest(ctx, ti->entry);
    log(Log::Info, "thread %08x '%s' exited with %08x (lr %08x)", ti->addr, ti->name ? (const char*)gptr(ti->name) : "?", ctx.r[3], ctx.lr);
    std::lock_guard<std::mutex> lk(ti->m);
    ti->result = ctx.r[3];
    ti->finished = true;
    ti->cv.notify_all();
}

uint32_t coreFromAffinity(uint32_t aff) {
    for (uint32_t c = 0; c < 3; c++) if (aff & (1u << c)) return c;
    return 1;
}
} // namespace

void threadsInit(uint32_t sda, uint32_t sda2) { g_sda = sda; g_sda2 = sda2; }
void initGuestCallContext(PPCContext& ctx, uint32_t stackTop) { initContext(ctx, stackTop, g_sda, g_sda2); }
uint32_t currentThreadAddr() { return t_self ? t_self->addr : 0; }
uint32_t currentCoreId() { return t_self ? t_self->core : 1; }

static std::shared_ptr<ThreadInfo> g_mainThread;
bool mainThreadFinished() { if (!g_mainThread) return false; std::lock_guard<std::mutex> lk(g_mainThread->m); return g_mainThread->finished; }
int mainThreadResult() { return g_mainThread ? int(g_mainThread->result) : 0; }

// A host thread that runs guest callbacks (alarm-style service threads such as the AX tick).
// It gets its own OSThread block, so OSGetCurrentThread etc. behave inside the callbacks.
void startGuestServiceThread(uint32_t core, std::function<void(PPCContext&, uint32_t)> body) {
    struct Arg { uint32_t core; std::function<void(PPCContext&, uint32_t)> body; };
    startHostThread([](void* p) {
        std::unique_ptr<Arg> a((Arg*)p);
        auto ti = std::make_shared<ThreadInfo>();
        ti->addr = runtimeAlloc(0x6A0); ti->core = a->core; ti->affinity = 1u << a->core;
        ti->started = true; ti->suspendCount = 0; ti->priority = 1;
        { std::lock_guard<std::mutex> lk(g_threadsMutex); g_threads[ti->addr] = ti; }
        t_self = ti.get();
        uint32_t stackTop = defaultHeapAlloc(0x20000, 0x20) + 0x20000;
        PPCContext ctx;
        initContext(ctx, stackTop, g_sda, g_sda2);
        ctx.coreId = a->core;
        a->body(ctx, stackTop);
    }, new Arg{core, std::move(body)}, 64ull << 20);
}

void dumpGuestThreads() {
    std::vector<std::shared_ptr<ThreadInfo>> all;
    { std::lock_guard<std::mutex> lk(g_threadsMutex); for (auto& kv : g_threads) all.push_back(kv.second); }
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a->addr < b->addr; });
    log(Log::Info, "guest threads (%zu):", all.size());
    for (auto& t : all) {
        const char* name = t->name ? (const char*)gptr(t->name) : "?";
        const char* kind = t->waitKind.load();
        const char* state = t->finished ? "finished" : !t->started ? "not started" : kind ? "blocked" : "running";
        if (kind)
            log(Log::Info, "  %08x %-36.36s core %u prio %2d  %s on %s %08x (called from %08x)", t->addr, name, t->core, t->priority, state, kind, t->waitObj.load(), t->waitLr.load());
        else
            log(Log::Info, "  %08x %-36.36s core %u prio %2d  %s", t->addr, name, t->core, t->priority, state);
    }
}

int runMainThread(uint32_t entry, uint32_t argc, uint32_t argv, uint32_t stackSize, bool wait) {
    auto ti = std::make_shared<ThreadInfo>();
    ti->addr = runtimeAlloc(0x6A0);
    ti->entry = entry; ti->argc = argc; ti->argv = argv;
    ti->stackSize = stackSize;
    ti->stackTop = defaultHeapAlloc(stackSize, 0x20) + stackSize;
    ti->core = 1; ti->affinity = 2; ti->started = true; ti->suspendCount = 0;
    { std::lock_guard<std::mutex> lk(g_threadsMutex); g_threads[ti->addr] = ti; }
    g_mainThread = ti;
    startHostThread(threadMain, new std::shared_ptr<ThreadInfo>(ti), HOST_STACK);
    if (!wait) return 0;
    std::unique_lock<std::mutex> lk(ti->m);
    ti->cv.wait(lk, [&] { return ti->finished; });
    return int(ti->result);
}

} // namespace cafe

using namespace cafe;

// OSCreateThread(thread, entry, argc, argv, stackTop, stackSize, priority, attr)
HLE_FUNC(coreinit, OSCreateThread) {
    auto ti = std::make_shared<ThreadInfo>();
    ti->addr = ARG(0); ti->entry = ARG(1); ti->argc = ARG(2); ti->argv = ARG(3);
    ti->stackTop = ARG(4); ti->stackSize = ARG(5); ti->priority = int32_t(ARG(6));
    uint32_t attr = ARG(7);
    ti->affinity = attr & 7;
    ti->core = ti->affinity ? coreFromAffinity(ti->affinity) : currentCoreId();
    memset(gptr(ti->addr), 0, 0x6A0);
    wr32(ti->addr, 0x74487244); // 'tHrD' tag at offset 0 like the real OSThread
    std::lock_guard<std::mutex> lk(g_threadsMutex);
    g_threads[ti->addr] = ti;
    RET(1);
}
HLE_FUNC(coreinit, OSResumeThread) {
    auto ti = threadOf(ARG(0));
    if (!ti) RET(0);
    std::lock_guard<std::mutex> lk(ti->m);
    int prev = ti->suspendCount;
    if (ti->suspendCount > 0) ti->suspendCount--;
    if (ti->suspendCount == 0 && !ti->started) {
        ti->started = true;
        startHostThread(threadMain, new std::shared_ptr<ThreadInfo>(ti), HOST_STACK);
    }
    RET(prev);
}
HLE_FUNC(coreinit, OSJoinThread) {
    auto ti = threadOf(ARG(0));
    if (!ti) RET(0);
    WAIT_SCOPE("join", ARG(0));
    std::unique_lock<std::mutex> lk(ti->m);
    ti->cv.wait(lk, [&] { return ti->finished; });
    if (ARG(1)) wr32(ARG(1), ti->result);
    RET(1);
}
HLE_FUNC(coreinit, OSGetCurrentThread) { RET(currentThreadAddr()); }
HLE_FUNC(coreinit, OSGetCoreId) { RET(currentCoreId()); }
HLE_FUNC(coreinit, OSGetThreadPriority) { auto ti = threadOf(ARG(0)); RET(ti ? ti->priority : 16); }
HLE_FUNC(coreinit, OSSetThreadPriority) { if (auto ti = threadOf(ARG(0))) ti->priority = int32_t(ARG(1)); RET(1); }
HLE_FUNC(coreinit, OSGetThreadAffinity) { auto ti = threadOf(ARG(0)); RET(ti ? ti->affinity : 0); }
HLE_FUNC(coreinit, OSSetThreadAffinity) {
    if (auto ti = threadOf(ARG(0))) { ti->affinity = ARG(1) & 7; if (!ti->started) ti->core = coreFromAffinity(ti->affinity); }
    RET(1);
}
HLE_FUNC(coreinit, OSSetThreadName) { if (auto ti = threadOf(ARG(0))) ti->name = ARG(1); }
HLE_FUNC(coreinit, OSGetThreadSpecific) { uint32_t i = ARG(0); RET(t_self && i < 16 ? t_self->specific[i] : 0); }
HLE_FUNC(coreinit, OSSetThreadSpecific) { uint32_t i = ARG(0); if (t_self && i < 16) t_self->specific[i] = ARG(1); }
HLE_FUNC(coreinit, OSYieldThread) { std::this_thread::yield(); }
HLE_FUNC(coreinit, OSSleepTicks) { WAIT_SCOPE("sleep", 0); std::this_thread::sleep_for(std::chrono::nanoseconds(ticksToNs(arg64(ctx, 3)))); }
HLE_FUNC(coreinit, OSGetStackPointer) { RET(ctx.r[1]); }
HLE_FUNC(coreinit, OSInitThreadQueue) { memset(gptr(ARG(0)), 0, 16); }
HLE_FUNC(coreinit, OSBlockThreadsOnExit) {}

// TLS: __tls_get_addr(tls_index* {module, offset})
HLE_FUNC(coreinit, __tls_get_addr) {
    if (!t_self) RET(0);
    if (!t_self->tlsBlock) t_self->tlsBlock = runtimeAlloc(0x1000);
    RET(t_self->tlsBlock + rd32(ARG(0) + 4));
}

// ------------------------------------------------------------------ mutexes
namespace {
template <typename T> struct ObjMap {
    std::mutex m;
    std::unordered_map<uint32_t, std::unique_ptr<T>> map;
    T& get(uint32_t a) {
        std::lock_guard<std::mutex> lk(m);
        auto& p = map[a];
        if (!p) p = std::make_unique<T>();
        return *p;
    }
    void reset(uint32_t a) { std::lock_guard<std::mutex> lk(m); map[a] = std::make_unique<T>(); }
};
ObjMap<std::recursive_mutex> g_mutexes;
std::recursive_mutex g_ghsLock;
}
HLE_FUNC(coreinit, OSInitMutex) { g_mutexes.reset(ARG(0)); }
HLE_FUNC(coreinit, OSLockMutex) { WAIT_SCOPE("mutex", ARG(0)); g_mutexes.get(ARG(0)).lock(); }
HLE_FUNC(coreinit, OSUnlockMutex) { g_mutexes.get(ARG(0)).unlock(); }
HLE_FUNC(coreinit, OSFastMutex_Init) { g_mutexes.reset(ARG(0)); }
HLE_FUNC(coreinit, OSFastMutex_Lock) { WAIT_SCOPE("fastmutex", ARG(0)); g_mutexes.get(ARG(0)).lock(); }
HLE_FUNC(coreinit, OSFastMutex_TryLock) {
    bool ok = g_mutexes.get(ARG(0)).try_lock();
    if (!ok && getenv("CAFE_SHADER_DEBUG")) { static std::atomic<int> n{0}; if (n++ < 20) log(Log::Info, "TryLock %08x failed (lr %08x)", ARG(0), ctx.lr); }
    RET(ok ? 1 : 0);
}
HLE_FUNC(coreinit, OSFastMutex_Unlock) { g_mutexes.get(ARG(0)).unlock(); }
// GHS C library locks
HLE_FUNC(coreinit, __ghs_mtx_init) { g_mutexes.reset(ARG(0)); }
HLE_FUNC(coreinit, __ghs_mtx_dst) {}
HLE_FUNC(coreinit, __ghs_mtx_lock) { WAIT_SCOPE("ghs_mtx", ARG(0)); g_mutexes.get(ARG(0)).lock(); }
HLE_FUNC(coreinit, __ghs_mtx_unlock) { g_mutexes.get(ARG(0)).unlock(); }
HLE_FUNC(coreinit, __ghsLock) { g_ghsLock.lock(); }
HLE_FUNC(coreinit, __ghsUnlock) { g_ghsLock.unlock(); }
HLE_FUNC(coreinit, __ghs_flock_ptr) { RET(ARG(0)); }      // the FILE itself serves as its lock key
HLE_FUNC(coreinit, __ghs_flock_file) { g_mutexes.get(ARG(0) ^ 0x80000000u).lock(); }
HLE_FUNC(coreinit, __ghs_funlock_file) { g_mutexes.get(ARG(0) ^ 0x80000000u).unlock(); }
HLE_FUNC(coreinit, __gh_set_errno) {}

// ------------------------------------------------------------------ events
namespace {
struct Event { std::mutex m; std::condition_variable cv; bool signaled = false; bool autoReset = false; };
ObjMap<Event> g_events;
}
HLE_FUNC(coreinit, OSInitEvent) { g_events.reset(ARG(0)); auto& e = g_events.get(ARG(0)); e.signaled = ARG(1) != 0; e.autoReset = ARG(2) == 1; }
HLE_FUNC(coreinit, OSSignalEvent) {
    auto& e = g_events.get(ARG(0));
    std::lock_guard<std::mutex> lk(e.m);
    e.signaled = true;
    if (e.autoReset) e.cv.notify_one(); else e.cv.notify_all();
}
HLE_FUNC(coreinit, OSResetEvent) { auto& e = g_events.get(ARG(0)); std::lock_guard<std::mutex> lk(e.m); e.signaled = false; }
HLE_FUNC(coreinit, OSWaitEvent) {
    WAIT_SCOPE("event", ARG(0));
    auto& e = g_events.get(ARG(0));
    std::unique_lock<std::mutex> lk(e.m);
    e.cv.wait(lk, [&] { return e.signaled; });
    if (e.autoReset) e.signaled = false;
}
HLE_FUNC(coreinit, OSWaitEventWithTimeout) {
    auto& e = g_events.get(ARG(0));
    uint64_t ns = arg64(ctx, 5);
    std::unique_lock<std::mutex> lk(e.m);
    bool ok = e.cv.wait_for(lk, std::chrono::nanoseconds(std::min<uint64_t>(ns, 1ull << 62)), [&] { return e.signaled; });
    if (ok && e.autoReset) e.signaled = false;
    RET(ok ? 1 : 0);
}

// ------------------------------------------------------------------ semaphores
namespace {
struct Sema { std::mutex m; std::condition_variable cv; int32_t count = 0; };
ObjMap<Sema> g_semas;
}
HLE_FUNC(coreinit, OSInitSemaphore) { g_semas.reset(ARG(0)); g_semas.get(ARG(0)).count = int32_t(ARG(1)); }
HLE_FUNC(coreinit, OSWaitSemaphore) {
    WAIT_SCOPE("semaphore", ARG(0));
    auto& s = g_semas.get(ARG(0));
    std::unique_lock<std::mutex> lk(s.m);
    s.cv.wait(lk, [&] { return s.count > 0; });
    RET(s.count--);
}
HLE_FUNC(coreinit, OSSignalSemaphore) {
    auto& s = g_semas.get(ARG(0));
    std::lock_guard<std::mutex> lk(s.m);
    int32_t prev = s.count++;
    s.cv.notify_one();
    RET(prev);
}
HLE_FUNC(coreinit, OSGetSemaphoreCount) { auto& s = g_semas.get(ARG(0)); std::lock_guard<std::mutex> lk(s.m); RET(s.count); }

// ------------------------------------------------------------------ message queues (16-byte messages)
namespace {
struct Msg { uint32_t w[4]; };
struct Queue { std::mutex m; std::condition_variable cv; std::deque<Msg> q; uint32_t capacity = 1; };
ObjMap<Queue> g_queues;
}
HLE_FUNC(coreinit, OSInitMessageQueue) { g_queues.reset(ARG(0)); g_queues.get(ARG(0)).capacity = std::max<uint32_t>(1, ARG(2)); }
HLE_FUNC(coreinit, OSSendMessage) {
    auto& q = g_queues.get(ARG(0));
    uint32_t src = ARG(1), flags = ARG(2);
    Msg msg; for (int i = 0; i < 4; i++) msg.w[i] = rd32(src + 4 * i);
    std::unique_lock<std::mutex> lk(q.m);
    if (q.q.size() >= q.capacity) {
        if (!(flags & 1)) RET(0);
        WAIT_SCOPE("queue send", ARG(0));
        q.cv.wait(lk, [&] { return q.q.size() < q.capacity; });
    }
    if (flags & 2) q.q.push_front(msg); else q.q.push_back(msg);
    q.cv.notify_all();
    RET(1);
}
HLE_FUNC(coreinit, OSReceiveMessage) {
    auto& q = g_queues.get(ARG(0));
    uint32_t dst = ARG(1), flags = ARG(2);
    std::unique_lock<std::mutex> lk(q.m);
    if (q.q.empty()) {
        if (!(flags & 1)) RET(0);
        WAIT_SCOPE("queue recv", ARG(0));
        q.cv.wait(lk, [&] { return !q.q.empty(); });
    }
    Msg msg = q.q.front(); q.q.pop_front();
    q.cv.notify_all();
    for (int i = 0; i < 4; i++) wr32(dst + 4 * i, msg.w[i]);
    RET(1);
}
HLE_FUNC(coreinit, OSPeekMessage) {
    auto& q = g_queues.get(ARG(0));
    std::lock_guard<std::mutex> lk(q.m);
    if (q.q.empty()) RET(0);
    for (int i = 0; i < 4; i++) wr32(ARG(1) + 4 * i, q.q.front().w[i]);
    RET(1);
}

// ------------------------------------------------------------------ rendezvous (one flag per core in guest memory)
HLE_FUNC(coreinit, OSInitRendezvous) { for (int i = 0; i < 3; i++) wr32(ARG(0) + 4 * i, 0); }
HLE_FUNC(coreinit, OSWaitRendezvous) {
    uint32_t r = ARG(0), mask = ARG(1);
    WAIT_SCOPE("rendezvous", r);
    wr32(r + 4 * currentCoreId(), 1);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    for (;;) {
        bool all = true;
        for (uint32_t c = 0; c < 3; c++) if ((mask & (1u << c)) && !rd32(r + 4 * c)) all = false;
        if (all) break;
        std::this_thread::yield();
    }
    RET(1);
}

// ------------------------------------------------------------------ time
static uint64_t ticksSince2000AtBoot() {
    static uint64_t v = [] {
        time_t now = time(nullptr);
        const time_t y2000 = 946684800;
        return uint64_t(now - y2000) * TIMER_HZ;
    }();
    return v;
}
HLE_FUNC(coreinit, OSGetSystemTime) { RET64(ppcReadTimebase()); }
HLE_FUNC(coreinit, OSGetTime) { RET64(ticksSince2000AtBoot() + ppcReadTimebase()); }
// OSTicksToCalendarTime(OSTime t, OSCalendarTime* out): {sec,min,hour,mday,mon,year,wday,yday,msec,usec}
HLE_FUNC(coreinit, OSTicksToCalendarTime) {
    uint64_t t = arg64(ctx, 3);
    uint32_t out = ARG(2);
    time_t secs = time_t(t / TIMER_HZ) + 946684800;
    uint64_t rem = t % TIMER_HZ;
    std::tm tmv{};
#ifdef _WIN32
    gmtime_s(&tmv, &secs);
#else
    gmtime_r(&secs, &tmv);
#endif
    int32_t f[10] = {tmv.tm_sec, tmv.tm_min, tmv.tm_hour, tmv.tm_mday, tmv.tm_mon, tmv.tm_year + 1900, tmv.tm_wday, tmv.tm_yday,
                     int32_t(rem * 1000 / TIMER_HZ), int32_t(rem * 1000000 / TIMER_HZ % 1000)};
    for (int i = 0; i < 10; i++) wr32(out + 4 * i, uint32_t(f[i]));
}

// ------------------------------------------------------------------ alarms
// Handlers run on one alarm host thread: handler(OSAlarm* alarm, OSContext* context)
namespace {
struct Alarm { uint64_t fire = 0, period = 0; uint32_t handler = 0, userData = 0; bool active = false; uint64_t gen = 0; };
std::mutex g_alarmMutex;
std::condition_variable g_alarmCv;
std::unordered_map<uint32_t, Alarm> g_alarms;
bool g_alarmThreadStarted = false;

void alarmThread(void*) {
    static ThreadInfo self;
    self.addr = runtimeAlloc(0x6A0); self.core = 1;
    t_self = &self;
    PPCContext ctx;
    uint32_t stack = defaultHeapAlloc(0x10000, 0x20) + 0x10000;
    uint32_t osContext = runtimeAlloc(0x320);
    std::unique_lock<std::mutex> lk(g_alarmMutex);
    for (;;) {
        uint64_t now = ticksSince2000AtBoot() + ppcReadTimebase();
        uint32_t due = 0; uint64_t next = UINT64_MAX;
        for (auto& [a, al] : g_alarms) {
            if (!al.active) continue;
            if (al.fire <= now) { due = a; break; }
            next = std::min(next, al.fire);
        }
        if (!due) {
            if (next == UINT64_MAX) g_alarmCv.wait(lk);
            else g_alarmCv.wait_for(lk, std::chrono::nanoseconds(ticksToNs(next - now)));
            continue;
        }
        Alarm& al = g_alarms[due];
        uint32_t handler = al.handler;
        if (al.period) al.fire += al.period; else al.active = false;
        lk.unlock();
        initContext(ctx, stack, g_sda, g_sda2);
        ctx.r[3] = due; ctx.r[4] = osContext;
        callGuest(ctx, handler);
        lk.lock();
    }
}
void armAlarm(uint32_t a, uint64_t fire, uint64_t period, uint32_t handler) {
    std::lock_guard<std::mutex> lk(g_alarmMutex);
    Alarm& al = g_alarms[a];
    al.fire = fire; al.period = period; al.handler = handler; al.active = true;
    if (!g_alarmThreadStarted) { g_alarmThreadStarted = true; startHostThread(alarmThread, nullptr, 64ull << 20); }
    g_alarmCv.notify_all();
}
}
HLE_FUNC(coreinit, OSCreateAlarm) {
    std::lock_guard<std::mutex> lk(g_alarmMutex);
    g_alarms[ARG(0)] = Alarm{};
    memset(gptr(ARG(0)), 0, 0x58);
    wr32(ARG(0), 0x614C724D); // 'aLrM'
}
HLE_FUNC(coreinit, OSSetAlarm) {
    uint64_t delay = arg64(ctx, 5);
    armAlarm(ARG(0), ticksSince2000AtBoot() + ppcReadTimebase() + delay, 0, ctx.r[7]);
    RET(1);
}
HLE_FUNC(coreinit, OSSetPeriodicAlarm) {
    uint64_t start = arg64(ctx, 5), period = arg64(ctx, 7);
    armAlarm(ARG(0), start, period ? period : 1, ctx.r[9]);
    RET(1);
}
HLE_FUNC(coreinit, OSCancelAlarm) {
    std::lock_guard<std::mutex> lk(g_alarmMutex);
    auto it = g_alarms.find(ARG(0));
    if (it == g_alarms.end() || !it->second.active) RET(0);
    it->second.active = false;
    RET(1);
}
HLE_FUNC(coreinit, OSSetAlarmUserData) { std::lock_guard<std::mutex> lk(g_alarmMutex); g_alarms[ARG(0)].userData = ARG(1); }
HLE_FUNC(coreinit, OSGetAlarmUserData) { std::lock_guard<std::mutex> lk(g_alarmMutex); RET(g_alarms[ARG(0)].userData); }
