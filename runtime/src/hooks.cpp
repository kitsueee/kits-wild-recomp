// Entry hooks: game functions listed in hooks.txt call ppcEntryHook() when they start.
// Returning true skips the game's own function.
#include "runtime.h"
#include "ppc_context.h"
#include "settings.h"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <vector>
#include <string>
#include <cstdio>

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
std::vector<uint32_t> g_kickFields;   // controller offsets proven to turn with the camera (set by calibration)
std::atomic<bool> g_kickReady{false};

void cameraKick(uint8_t* base, uint32_t ctl, float degrees) {
    const float tx = rdf(base, ctl + 1980), ty = rdf(base, ctl + 1984), tz = rdf(base, ctl + 1988);
    const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
    int positions = 0, vectors = 0;
    // fields come in (x, z) pairs 8 bytes apart: x at off, z at off + 8
    for (size_t i = 0; i < g_kickFields.size(); i++) {
        const uint32_t off = g_kickFields[i];
        if (i + 1 >= g_kickFields.size() || g_kickFields[i + 1] != off + 8) continue;
        const uint32_t p = ctl + off;
        float x = rdf(base, p), z = rdf(base, p + 8);
        if (!std::isfinite(x) || !std::isfinite(z)) { i++; continue; }
        if (std::fabs(x - tx) < 60 && std::fabs(z - tz) < 60) {          // a position: turn around the target
            float dx = x - tx, dz = z - tz;
            wrf(base, p, tx + dx * c + dz * s);
            wrf(base, p + 8, tz - dx * s + dz * c);
            positions++;
        } else if (std::fabs(x) <= 1.05f && std::fabs(z) <= 1.05f) {   // a direction: turn its horizontal part
            wrf(base, p, x * c + z * s);
            wrf(base, p + 8, -x * s + z * c);
            vectors++;
        }
        i++;
    }
    (void)ty;
    cafe::log(cafe::Log::Info, "camera kick: turned %d positions and %d directions by %.0f degrees around (%.1f, %.1f)",
              positions, vectors, degrees, tx, tz);
    // list the (x, z) pairs once, so mouse look can use fixed offsets
    static bool s_listed = false;
    if (!s_listed) {
        s_listed = true;
        std::string pos, dir;
        for (size_t i = 0; i + 1 < g_kickFields.size(); i++) {
            const uint32_t off = g_kickFields[i];
            if (g_kickFields[i + 1] != off + 8) continue;
            float x = rdf(base, ctl + off), z = rdf(base, ctl + off + 8);
            char buf[16];
            snprintf(buf, sizeof buf, "%u,", off);
            if (std::fabs(x - tx) < 60 && std::fabs(z - tz) < 60) pos += buf;
            else if (std::fabs(x) <= 1.05f && std::fabs(z) <= 1.05f) dir += buf;
            i++;
        }
        cafe::log(cafe::Log::Info, "camera kick: position pairs at %s", pos.c_str());
        cafe::log(cafe::Log::Info, "camera kick: direction pairs at %s", dir.c_str());
    }
}
}

// ---- mouse look (yaw) ----
// Turns the camera controller (02C07C84's r3) by an exact angle around the orbit target (Link, +1980/+1984/+1988):
// every stored eye position (current and history copies, offsets found with the turn test) is moved around the
// target, and every stored facing direction is turned in place. Directions are found by matching the controller's
// current facing (+504/+512), so stray values (flags, pointers) are never touched.
constexpr uint32_t kEyeOffsets[] = {652, 664, 676, 688, 700, 712, 724, 736, 1360, 1416, 1472, 1528, 1584, 1640,
                                    3340, 3708, 3764, 3820, 3876, 5296, 5312, 5328, 5472, 5488, 6384, 6400, 6416, 6560, 6576};
constexpr uint32_t kControllerSize = 0x2000;

void cameraTurn(uint8_t* base, uint32_t ctl, float degrees) {
    const float tx = rdf(base, ctl + 1980), tz = rdf(base, ctl + 1988);
    if (!std::isfinite(tx) || !std::isfinite(tz)) return;
    const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
    for (uint32_t off : kEyeOffsets) {
        const uint32_t p = ctl + off;
        float x = rdf(base, p), z = rdf(base, p + 8);
        if (!std::isfinite(x) || !std::isfinite(z) || std::fabs(x - tx) > 80 || std::fabs(z - tz) > 80) continue;
        float dx = x - tx, dz = z - tz;
        wrf(base, p, tx + dx * c + dz * s);
        wrf(base, p + 8, tz - dx * s + dz * c);
    }
    // facing directions: (x, z) pairs whose horizontal part matches the current facing or its perpendicular (+/-)
    float fx = rdf(base, ctl + 504), fz = rdf(base, ctl + 512);
    float fl = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(fl) || fl < 0.2f) return;
    fx /= fl; fz /= fl;
    for (uint32_t off = 0; off + 12 <= kControllerSize; off += 4) {
        const uint32_t p = ctl + off;
        float x = rdf(base, p), z = rdf(base, p + 8);
        if (!std::isfinite(x) || !std::isfinite(z)) continue;
        float l = std::sqrt(x * x + z * z);
        if (l < 0.2f || l > 1.05f) continue;
        float nx = x / l, nz = z / l;
        float d = nx * fx + nz * fz, q = nx * -fz + nz * fx;   // along facing / along its perpendicular
        bool matches = (std::fabs(std::fabs(d) - 1.0f) < 0.02f) || (std::fabs(std::fabs(q) - 1.0f) < 0.02f);
        if (!matches) continue;
        wrf(base, p, x * c + z * s);
        wrf(base, p + 8, -x * s + z * c);
        off += 8;
    }
}

namespace cafe {
void cameraKickRequest() { if (g_kickReady) g_kickPending = 1; }
void cameraKickSetFields(const std::vector<uint32_t>& offsets) {
    g_kickFields = offsets;
    std::sort(g_kickFields.begin(), g_kickFields.end());
    g_kickReady = !g_kickFields.empty();
}
}

bool ppcEntryHook(PPCContext& ctx, uint8_t* base, uint32_t address) {
    using namespace cafe;
    if (address == 0x02C07C84) {
        if (g_kickPending.exchange(0))
            cameraKick(base, ctx.r[3], 30.0f);
        // mouse look: turn the camera by exactly the mouse movement since the last frame
        static thread_local uint64_t s_tick = 0;
        static thread_local cafe::MouseSettings s_mouse;
        if ((s_tick++ % 30) == 0) s_mouse = cafe::settingsGet().mouse;   // re-read settings about once a second
        if (s_mouse.enabled) {
            float dx = 0, dy = 0;
            cafe::mouseLookTake(dx, dy);
            if (dx != 0.0f) {
                float deg = -dx * cafe::mouseDegreesPerCount(s_mouse);   // mouse right = turn right
                if (s_mouse.invertX) deg = -deg;
                cameraTurn(base, ctx.r[3], deg);
            }
        }
    }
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
