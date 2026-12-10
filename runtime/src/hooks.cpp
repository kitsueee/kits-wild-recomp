// Entry hooks: game functions listed in hooks.txt call ppcEntryHook() when they start.
// Returning true skips the game's own function.
#include "runtime.h"
#include "ppc_context.h"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace cafe {

namespace {
std::atomic<bool> g_capture{false};
HookCapture g_caps[kMaxHookCaptures];
std::atomic<int> g_capCount{0};
}

void hookCaptureStart() { g_capCount = 0; g_capture = true; }
int hookCaptureStop(const HookCapture** out) { g_capture = false; *out = g_caps; return g_capCount.load(); }

} // namespace cafe

namespace {
float rdf(uint8_t* base, uint32_t a) { uint32_t b; memcpy(&b, base + a, 4); b = __builtin_bswap32(b); float v; memcpy(&v, &b, 4); return v; }
void wrf(uint8_t* base, uint32_t a, float v) { uint32_t b; memcpy(&b, &v, 4); b = __builtin_bswap32(b); memcpy(base + a, &b, 4); }

// Camera turn test (CAFE_STICK_PROBE=camkick, F7): inside the camera controller's update (02C07C84, r3 = controller),
// turn every camera position around the orbit target (Link, at +1980/+1984/+1988) and every direction vector in the
// controller by the same angle around the vertical axis. If the view jumps and stays, this is how mouse look will work.
std::atomic<int> g_kickPending{0};
void cameraKick(uint8_t* base, uint32_t ctl, float degrees) {
    const float tx = rdf(base, ctl + 1980), ty = rdf(base, ctl + 1984), tz = rdf(base, ctl + 1988);
    const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
    int positions = 0, vectors = 0;
    for (uint32_t off = 0; off + 12 <= 0x2000; off += 4) {
        const uint32_t p = ctl + off;
        if (off == 1980) continue;   // the target itself stays
        float x = rdf(base, p), y = rdf(base, p + 4), z = rdf(base, p + 8);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
        if (std::fabs(x - tx) < 40 && std::fabs(z - tz) < 40 && std::fabs(y - ty) < 40 && (std::fabs(x - tx) + std::fabs(z - tz)) > 0.5f) {
            float dx = x - tx, dz = z - tz;
            wrf(base, p, tx + dx * c + dz * s);
            wrf(base, p + 8, tz - dx * s + dz * c);
            positions++;
            off += 8;
            continue;
        }
        float n = x * x + y * y + z * z;
        if (n > 0.97f && n < 1.03f && (std::fabs(x) + std::fabs(z)) > 0.05f) {
            wrf(base, p, x * c + z * s);
            wrf(base, p + 8, -x * s + z * c);
            vectors++;
            off += 8;
        }
    }
    cafe::log(cafe::Log::Info, "camera kick: turned %d positions and %d direction vectors by %.0f degrees around (%.1f, %.1f, %.1f)",
              positions, vectors, degrees, tx, ty, tz);
}
}

namespace cafe {
void cameraKickRequest() { g_kickPending = 1; }
}

bool ppcEntryHook(PPCContext& ctx, uint8_t* base, uint32_t address) {
    using namespace cafe;
    if (address == 0x02C07C84 && g_kickPending.exchange(0))
        cameraKick(base, ctx.r[3], 30.0f);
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
