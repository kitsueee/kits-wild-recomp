// Entry hooks: game functions listed in hooks.txt call ppcEntryHook() when they start.
// Returning true skips the game's own function.
#include "runtime.h"
#include "ppc_context.h"
#include <atomic>

namespace cafe {

namespace {
std::atomic<bool> g_capture{false};
HookCapture g_caps[kMaxHookCaptures];
std::atomic<int> g_capCount{0};
}

void hookCaptureStart() { g_capCount = 0; g_capture = true; }
int hookCaptureStop(const HookCapture** out) { g_capture = false; *out = g_caps; return g_capCount.load(); }

} // namespace cafe

bool ppcEntryHook(PPCContext& ctx, uint8_t* base, uint32_t address) {
    (void)base;
    using namespace cafe;
    if (g_capture.load(std::memory_order_relaxed)) {
        // remember the arguments of the first call of each hooked function
        int n = g_capCount.load();
        bool seen = false;
        for (int i = 0; i < n; i++) if (g_caps[i].func == address) { seen = true; break; }
        if (!seen && n < kMaxHookCaptures) {
            g_caps[n].func = address;
            for (int r = 0; r < 8; r++) g_caps[n].r[r] = ctx.r[3 + r];
            g_capCount = n + 1;
        }
    }
    return false;
}
