// Small system libraries: proc_ui, vpad, padscore, nn_save, nn_aoc, nn_act, nn_boss,
// nn_nfp, sysapp, zlib125, h264 (no decoding yet). snd_core comes from Cemu (audio_glue.cpp).
#include <thread>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include <chrono>
#include <atomic>
#include "runtime.h"
#include "settings.h"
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
// ---- right-stick probe (debugging: locating the game's camera input) ----
namespace {
constexpr float kStickProbeX = 0.6171875f;   // exact in binary floating point and unlikely to occur by chance
constexpr float kStickProbeY = -0.3046875f;
std::atomic<float> g_probeRx{kStickProbeX};
std::atomic<float> g_probeRy{kStickProbeY};
std::atomic<bool> g_pitchProbe{false};
void stickProbeScan() {
    auto scanFor = [](float v, const char* what) {
        uint32_t bits; memcpy(&bits, &v, 4);
        uint32_t be = __builtin_bswap32(bits);
        int found = 0;
        for (uint32_t a = 0x10000000; a < 0x50000000 && found < 64; a += 4) {
            if (*(const uint32_t*)gptr(a) == be) {
                log(Log::Info, "stick probe: %s (%g) at %08X  [next words %08X %08X]", what, v, a, rd32(a + 4), rd32(a + 8));
                found++;
            }
        }
        log(Log::Info, "stick probe: %d places hold %s", found, what);
    };
    scanFor(kStickProbeX, "right stick X");
    scanFor(kStickProbeY, "right stick Y");
    // places holding the X/Y pair side by side: watch who reads and writes them for 5 seconds
    uint32_t bx, by; float fx = kStickProbeX, fy = kStickProbeY;
    memcpy(&bx, &fx, 4); memcpy(&by, &fy, 4);
    bx = __builtin_bswap32(bx); by = __builtin_bswap32(by);
    std::vector<uint32_t> pairs;
    for (uint32_t a = 0x10000000; a < 0x50000000 - 8 && pairs.size() < 16; a += 4)
        if (*(const uint32_t*)gptr(a) == bx && *(const uint32_t*)gptr(a + 4) == by) pairs.push_back(a);
    cafe::watchStart(pairs, 5);
}
void stickProbeStart() {}

// Camera angle search: with the stick held right and then left, find floats whose rate of change flips sign.
// Those are the camera's yaw (or its direction vector); their writers are then watched to find the camera code.
void cameraAngleSearch() {
    using namespace std::chrono_literals;
    const uint32_t lo = 0x10000000, hi = 0x50000000, n = (hi - lo) / 4;
    auto f = [](uint32_t a) { uint32_t b = __builtin_bswap32(*(const uint32_t*)gptr(a)); float v; memcpy(&v, &b, 4); return v; };
    g_probeRx = kStickProbeX;
    std::this_thread::sleep_for(300ms);
    std::vector<float> s0(n);
    for (uint32_t i = 0; i < n; i++) s0[i] = f(lo + i * 4);
    std::this_thread::sleep_for(500ms);
    struct Cand { uint32_t addr; float d1; };
    std::vector<Cand> cands;
    for (uint32_t i = 0; i < n; i++) {
        float v = f(lo + i * 4), d = v - s0[i];
        if (d != 0.0f && std::isfinite(v) && std::isfinite(d) && std::fabs(v) < 1.0e4f && std::fabs(d) > 1.0e-4f && std::fabs(d) < 100.0f)
            cands.push_back({lo + i * 4, d});
    }
    std::vector<float>().swap(s0);
    log(Log::Info, "camera search: %zu values changed while turning right", cands.size());
    g_probeRx = -kStickProbeX;
    std::this_thread::sleep_for(400ms);
    std::vector<float> s2(cands.size());
    for (size_t i = 0; i < cands.size(); i++) s2[i] = f(cands[i].addr);
    std::this_thread::sleep_for(500ms);
    std::vector<uint32_t> hits;
    std::unordered_map<uint32_t, float> turnOf;   // address -> how much it changed while turning right
    for (size_t i = 0; i < cands.size(); i++) {
        float d2 = f(cands[i].addr) - s2[i], d1 = cands[i].d1;
        if (d1 * d2 < 0.0f && std::fabs(d2) > 0.6f * std::fabs(d1) && std::fabs(d2) < 1.6f * std::fabs(d1)) {
            hits.push_back(cands[i].addr);
            turnOf[cands[i].addr] = std::fabs(d1);
        }
    }
    log(Log::Info, "camera search: %zu values reversed with the stick", hits.size());
    // The camera's facing direction is a unit vector (x, y, z) whose x and z both reverse with the stick.
    // Keep only such triples, outside the game's static data (audio parameters reverse too, from 3D panning).
    std::sort(hits.begin(), hits.end());
    auto isHit = [&](uint32_t a) { return std::binary_search(hits.begin(), hits.end(), a); };
    struct Vec { uint32_t a; float turn; float x, y, z; };
    std::vector<Vec> found;
    for (uint32_t a : hits) {
        if (a < 0x10600000) continue;   // static data (audio voice parameters live here)
        float x = f(a), y = f(a + 4), z = f(a + 8);
        float len2 = x * x + y * y + z * z;
        if (len2 > 0.96f && len2 < 1.04f && isHit(a + 8) && (found.empty() || found.back().a != a - 8))
            found.push_back({a, turnOf[a] + turnOf[a + 8], x, y, z});
    }
    // biggest turners first; identical vectors (copies of one object's state) only once
    std::sort(found.begin(), found.end(), [](const Vec& l, const Vec& r) { return l.turn > r.turn; });
    std::vector<uint32_t> vecs;
    std::vector<Vec> shown;
    for (auto& v : found) {
        bool dup = false;
        for (auto& o : shown)
            if (std::fabs(o.x - v.x) < 1e-3f && std::fabs(o.y - v.y) < 1e-3f && std::fabs(o.z - v.z) < 1e-3f) { dup = true; break; }
        if (dup) continue;
        shown.push_back(v);
        vecs.push_back(v.a);
        log(Log::Info, "camera search: unit vector at %08X = (%.4f, %.4f, %.4f), turned %.3f", v.a, v.x, v.y, v.z, v.turn);
        if (vecs.size() >= 16) break;
    }
    log(Log::Info, "camera search: %zu unit vectors turn with the stick, watching the %zu that turned most", found.size(), vecs.size());
    g_probeRx = kStickProbeX;
    cafe::watchStart(vecs, 5);   // who writes them: the camera update
}

// Camera object search: capture the arguments of the hooked camera functions (hooks.txt), then look around
// each pointer argument for floats that reverse with the stick: the camera's own yaw/pitch state.
void cameraObjectSearch() {
    using namespace std::chrono_literals;
    auto f = [](uint32_t a) { uint32_t b = __builtin_bswap32(*(const uint32_t*)gptr(a)); float v; memcpy(&v, &b, 4); return v; };
    g_probeRx = kStickProbeX;
    std::this_thread::sleep_for(300ms);
    cafe::hookCaptureStart();
    std::this_thread::sleep_for(300ms);
    const cafe::HookCapture* caps = nullptr;
    int nc = cafe::hookCaptureStop(&caps);
    log(Log::Info, "camera object: %d hooked functions called", nc);
    struct Slot { uint32_t addr, func, reg, base; float v0, d1; };
    std::vector<Slot> slots;
    // the camera object (r3 of 03B0E76C) was mapped in an earlier run: leave it out so only new data shows
    uint32_t camObj = 0;
    for (int i = 0; i < nc; i++) if (caps[i].func == 0x03B0E76C) camObj = caps[i].r[0];
    uint32_t viewBlk = 0;   // the view matrix + eye block (r4 of 03B128E0), also mapped already
    for (int i = 0; i < nc; i++) if (caps[i].func == 0x03B128E0) viewBlk = caps[i].r[1];
    auto inCam = [&](uint32_t a) {
        return (camObj && a >= camObj - 0x200 && a < camObj + 0x2000) || (viewBlk && a >= viewBlk - 0x40 && a < viewBlk + 0x60);
    };
    // only search the arguments of the newly hooked controller functions (and keep the earlier ones for context)
    auto wanted = [](uint32_t fn) { return fn == 0x02C07C84 || fn == 0x02C0747C; };
    for (int i = 0; i < nc; i++) {
        log(Log::Info, "camera object: %08X called with r3 %08X r4 %08X r5 %08X r6 %08X r7 %08X r8 %08X", caps[i].func,
            caps[i].r[0], caps[i].r[1], caps[i].r[2], caps[i].r[3], caps[i].r[4], caps[i].r[5]);
        if (!wanted(caps[i].func)) continue;
        for (int r = 0; r < 8; r++) {
            uint32_t p = caps[i].r[r];
            if (p < 0x10000000 || p >= 0x4FFF0000) continue;
            for (uint32_t a = (p & ~3u) - 0x200; a < (p & ~3u) + 0x2000; a += 4)
                if (!inCam(a)) slots.push_back({a, caps[i].func, uint32_t(r + 3), p, f(a), 0});
        }
    }
    std::this_thread::sleep_for(500ms);
    for (auto& s : slots) s.d1 = f(s.addr) - s.v0;
    g_probeRx = -kStickProbeX;
    std::this_thread::sleep_for(400ms);
    for (auto& s : slots) s.v0 = f(s.addr);
    std::this_thread::sleep_for(500ms);
    int shown = 0;
    std::vector<uint32_t> done;
    for (auto& s : slots) {
        float d2 = f(s.addr) - s.v0, v = f(s.addr);
        if (!std::isfinite(v) || std::fabs(v) > 1.0e5f || s.d1 == 0.0f) continue;
        if (s.d1 * d2 < 0.0f && std::fabs(d2) > 0.5f * std::fabs(s.d1) && std::fabs(d2) < 2.0f * std::fabs(s.d1)) {
            if (std::find(done.begin(), done.end(), s.addr) != done.end()) continue;
            done.push_back(s.addr);
            if (shown++ < 150)
                log(Log::Info, "camera object: %08X (%08X r%u %+d) = %g, change right %+g, left %+g", s.addr, s.func, s.reg,
                    int(int64_t(s.addr) - int64_t(s.base)), v, s.d1, d2);
        }
    }
    log(Log::Info, "camera object: %d values near the camera arguments reverse with the stick", shown);
    g_probeRx = kStickProbeX;
}
}

// Calibration for the turn test: find the controller values (02C07C84's r3) that reverse with the stick.
std::atomic<bool> g_kickCalibrating{false};
std::atomic<bool> g_kickCalibrated{false};
void cameraKickCalibrate() {
    using namespace std::chrono_literals;
    auto f = [](uint32_t a) { uint32_t b = __builtin_bswap32(*(const uint32_t*)gptr(a)); float v; memcpy(&v, &b, 4); return v; };
    g_kickCalibrating = true;
    g_probeRx = kStickProbeX;
    std::this_thread::sleep_for(300ms);
    cafe::hookCaptureStart();
    std::this_thread::sleep_for(200ms);
    const cafe::HookCapture* caps = nullptr;
    int nc = cafe::hookCaptureStop(&caps);
    uint32_t ctl = 0;
    for (int i = 0; i < nc; i++) if (caps[i].func == 0x02C07C84) ctl = caps[i].r[0];
    if (!ctl) { log(Log::Info, "camera kick: controller update not seen (is hooks.txt in the recompiled code?)"); g_kickCalibrating = false; return; }
    const uint32_t n = 0x2000 / 4;
    std::vector<float> v0(n), d1(n);
    for (uint32_t i = 0; i < n; i++) v0[i] = f(ctl + i * 4);
    std::this_thread::sleep_for(500ms);
    for (uint32_t i = 0; i < n; i++) d1[i] = f(ctl + i * 4) - v0[i];
    g_probeRx = -kStickProbeX;
    std::this_thread::sleep_for(400ms);
    for (uint32_t i = 0; i < n; i++) v0[i] = f(ctl + i * 4);
    std::this_thread::sleep_for(500ms);
    std::vector<uint32_t> offs;
    for (uint32_t i = 0; i < n; i++) {
        float v = f(ctl + i * 4), d2 = v - v0[i];
        if (!std::isfinite(v) || d1[i] == 0.0f) continue;
        if (d1[i] * d2 < 0.0f && std::fabs(d2) > 0.4f * std::fabs(d1[i]) && std::fabs(d2) < 2.5f * std::fabs(d1[i]))
            offs.push_back(i * 4);
    }
    cafe::cameraKickSetFields(offs);
    log(Log::Info, "camera kick: calibrated on controller %08X, %zu values turn with the camera", ctl, offs.size());
    g_kickCalibrating = false;
    g_kickCalibrated = true;
    // then three 30-degree turns, 2 seconds apart (F7 adds more)
    for (int k = 0; k < 3; k++) {
        std::this_thread::sleep_for(2000ms);
        log(Log::Info, "camera kick: turn %d of 3", k + 1);
        cafe::cameraKickRequest();
    }
}
// Pitch probe (CAFE_STICK_PROBE=campitch, F7): tilt the camera up, then down, and list the controller values that follow.
void cameraPitchProbe() {
    using namespace std::chrono_literals;
    auto f = [](uint32_t a) { uint32_t b = __builtin_bswap32(*(const uint32_t*)gptr(a)); float v; memcpy(&v, &b, 4); return v; };
    cafe::hookCaptureStart();
    std::this_thread::sleep_for(200ms);
    const cafe::HookCapture* caps = nullptr;
    int nc = cafe::hookCaptureStop(&caps);
    uint32_t ctl = 0;
    for (int i = 0; i < nc; i++) if (caps[i].func == 0x02C07C84) ctl = caps[i].r[0];
    if (!ctl) { log(Log::Info, "camera pitch: controller update not seen"); return; }
    const uint32_t n = 0x3000 / 4;   // a bit past the 8 KB mapped so far
    std::vector<float> v0(n), d1(n);
    g_probeRy = 0.6f; g_pitchProbe = true;
    std::this_thread::sleep_for(300ms);
    for (uint32_t i = 0; i < n; i++) v0[i] = f(ctl + i * 4);
    std::this_thread::sleep_for(400ms);
    for (uint32_t i = 0; i < n; i++) d1[i] = f(ctl + i * 4) - v0[i];
    g_probeRy = -0.6f;
    std::this_thread::sleep_for(300ms);
    for (uint32_t i = 0; i < n; i++) v0[i] = f(ctl + i * 4);
    std::this_thread::sleep_for(400ms);
    g_pitchProbe = false;
    int shown = 0;
    const float tx = f(ctl + 1980), ty = f(ctl + 1984), tz = f(ctl + 1988);
    for (uint32_t i = 0; i < n && shown < 150; i++) {
        float v = f(ctl + i * 4), d2 = v - v0[i];
        if (!std::isfinite(v) || d1[i] == 0.0f) continue;
        // skip the eye/target coordinates and the camera matrices already mapped: look for the elevation state
        if (std::fabs(v - tx) < 80 || std::fabs(v - ty) < 80 || std::fabs(v - tz) < 80) continue;
        if ((i * 4 >= 504 && i * 4 < 552) || (i * 4 >= 5248 && i * 4 < 5296)) continue;
        if (d1[i] * d2 < 0.0f && std::fabs(d2) > 0.3f * std::fabs(d1[i]) && std::fabs(d2) < 3.0f * std::fabs(d1[i])) {
            log(Log::Info, "camera pitch: +%u = %g, change up %+g, down %+g", i * 4, v, d1[i], d2);
            shown++;
        }
    }
    log(Log::Info, "camera pitch: %d values follow the tilt (controller %08X, target y %g)", shown, ctl, f(ctl + 1984));
}
// Ease-back probe (CAFE_STICK_PROBE=camease, F7): tilt the camera up with the stick, let go, and watch which
// functions write the orientation quaternions and an eye copy while the game eases the camera back to center.
void cameraEaseProbe() {
    using namespace std::chrono_literals;
    cafe::hookCaptureStart();
    std::this_thread::sleep_for(200ms);
    const cafe::HookCapture* caps = nullptr;
    int nc = cafe::hookCaptureStop(&caps);
    uint32_t ctl = 0;
    for (int i = 0; i < nc; i++) if (caps[i].func == 0x02C07C84) ctl = caps[i].r[0];
    if (!ctl) { log(Log::Info, "camera ease: controller update not seen"); return; }
    g_probeRy = 1.0f; g_pitchProbe = true;
    std::this_thread::sleep_for(700ms);
    g_probeRy = 0.0f;   // let go: the game now eases the camera back
    std::this_thread::sleep_for(100ms);
    log(Log::Info, "camera ease: watching the orientation and eye of controller %08X while it eases back", ctl);
    cafe::watchStart({ctl + 5344, ctl + 5352, ctl + 5360, ctl + 5368, ctl + 652, ctl + 656, ctl + 3984}, 4);
    std::this_thread::sleep_for(4500ms);
    g_pitchProbe = false;
}
// Pitch state probe (CAFE_STICK_PROBE=campitch2, F7, standing still with the camera free): tilts the camera up, lets
// go, tilts it down, lets go, and lists controller values that move with the tilt and then stay put (the game's own
// up/down angle). Then watches the best ones to name the functions that write them.
void cameraPitchStateProbe() {
    using namespace std::chrono_literals;
    auto f = [](uint32_t a) { uint32_t b = __builtin_bswap32(*(const uint32_t*)gptr(a)); float v; memcpy(&v, &b, 4); return v; };
    cafe::hookCaptureStart();
    std::this_thread::sleep_for(200ms);
    const cafe::HookCapture* caps = nullptr;
    int nc = cafe::hookCaptureStop(&caps);
    uint32_t ctl = 0;
    for (int i = 0; i < nc; i++) if (caps[i].func == 0x02C07C84) ctl = caps[i].r[0];
    if (!ctl) { log(Log::Info, "pitch state: controller update not seen"); return; }
    const uint32_t n = 0x4000 / 4;
    auto snap = [&](std::vector<float>& v) { v.resize(n); for (uint32_t i = 0; i < n; i++) v[i] = f(ctl + i * 4); };
    std::vector<float> s0, s1, s2, s3, s4;
    g_pitchProbe = true; g_probeRy = 0.0f;
    std::this_thread::sleep_for(300ms); snap(s0);
    g_probeRy = 0.7f;  std::this_thread::sleep_for(800ms); snap(s1);
    g_probeRy = 0.0f;  std::this_thread::sleep_for(600ms); snap(s2);
    g_probeRy = -0.7f; std::this_thread::sleep_for(800ms); snap(s3);
    g_probeRy = 0.0f;  std::this_thread::sleep_for(600ms); snap(s4);
    struct Cand { uint32_t off; float up, down, held; };
    std::vector<Cand> c;
    for (uint32_t i = 0; i < n; i++) {
        float up = s1[i] - s0[i], down = s3[i] - s2[i];
        if (!std::isfinite(s1[i]) || !std::isfinite(s3[i]) || std::fabs(up) < 0.02f || up * down >= 0.0f) continue;
        if (std::fabs(s1[i]) > 400.0f) continue;   // positions, not angles
        float drift = std::fabs(s2[i] - s1[i]) + std::fabs(s4[i] - s3[i]);
        c.push_back({i * 4, up, down, drift / (std::fabs(up) + std::fabs(down))});
    }
    std::sort(c.begin(), c.end(), [](const Cand& a, const Cand& b) { return a.held < b.held; });
    int shown = 0;
    for (auto& x : c) {
        if (shown++ >= 60) break;
        log(Log::Info, "pitch state: +%u  before %g  up %g (%+g)  released %g  down %g (%+g)  released %g  drift %.2f",
            x.off, s0[x.off / 4], s1[x.off / 4], x.up, s2[x.off / 4], s3[x.off / 4], x.down, s4[x.off / 4], x.held);
    }
    log(Log::Info, "pitch state: %zu candidates (controller %08X); watching the 4 steadiest while tilting again", c.size(), ctl);
    std::vector<uint32_t> w;
    for (size_t k = 0; k < c.size() && w.size() < 4; k++) w.push_back(ctl + c[k].off);
    if (w.empty()) { g_pitchProbe = false; return; }
    cafe::watchStart(w, 3);
    g_probeRy = 0.7f; std::this_thread::sleep_for(700ms);
    g_probeRy = 0.0f; std::this_thread::sleep_for(2500ms);
    g_pitchProbe = false;
}
// Pitch angle test (CAFE_STICK_PROBE=campitch3, F7, standing still with the normal camera): +13800 in the camera
// controller looked like the up/down angle in degrees. Watch who writes it while tilting, then force it 15 degrees
// higher for 1.5 s and lower for 1.5 s, logging the camera's actual elevation, then let go and see whether it stays.
extern std::atomic<float> g_pitchForceDeg;
extern std::atomic<uint32_t> g_pitchCtl;
void cameraPitchForceTest() {
    using namespace std::chrono_literals;
    auto f = [](uint32_t a) { uint32_t b = __builtin_bswap32(*(const uint32_t*)gptr(a)); float v; memcpy(&v, &b, 4); return v; };
    const uint32_t ctl = g_pitchCtl.load();
    if (!ctl) { log(Log::Info, "pitch test: camera update not seen yet"); return; }
    auto elev = [&] {
        float tx = f(ctl + 1980), ty = f(ctl + 1984), tz = f(ctl + 1988);
        float dx = f(ctl + 652) - tx, dy = f(ctl + 656) - ty, dz = f(ctl + 660) - tz;
        return std::atan2(dy, std::sqrt(dx * dx + dz * dz)) * 57.29578f;
    };
    auto report = [&](const char* what) {
        log(Log::Info, "pitch test: %-22s angle(+13800) %7.2f  +13852 %6.3f  +3984 %6.3f  eye elevation %7.2f",
            what, f(ctl + 13800), f(ctl + 13852), f(ctl + 3984), elev());
    };
    report("start");
    cafe::watchStart({ctl + 13800, ctl + 13852}, 2);
    g_pitchProbe = true;
    g_probeRy = 0.6f;  std::this_thread::sleep_for(500ms);
    g_probeRy = -0.6f; std::this_thread::sleep_for(500ms);
    g_probeRy = 0.0f;  std::this_thread::sleep_for(1200ms);
    report("after stick tilt");
    const float a0 = f(ctl + 13800);
    for (float delta : {15.0f, -15.0f}) {
        g_pitchForceDeg = a0 + delta;
        for (int i = 0; i < 6; i++) { std::this_thread::sleep_for(250ms); report(delta > 0 ? "forced +15" : "forced -15"); }
    }
    g_pitchForceDeg = NAN;
    for (int i = 0; i < 6; i++) { std::this_thread::sleep_for(250ms); report("released"); }
    g_pitchProbe = false;
}
namespace cafe {
// F7 with CAFE_STICK_PROBE=1: scan now (press it while walking around in the game, camera active)
void stickProbeScanNow() {
    if (!getenv("CAFE_STICK_PROBE")) return;
    // CAFE_STICK_PROBE=camera: search for the camera angles instead of the stick locations
    static const bool s_camera = std::string(getenv("CAFE_STICK_PROBE")) == "camera";
    if (std::string(getenv("CAFE_STICK_PROBE")) == "campitch") { std::thread([] { cameraPitchProbe(); }).detach(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "sysopt") { cafe::systemOptionLive(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "syslist") { cafe::systemListProbeStep(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "menu") { cafe::menuProbeStep(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "invwatch") { cafe::inventoryHighlightWatch(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "invtest") { cafe::inventorySlotTestStep(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "invslot") { cafe::inventorySlotProbeStep(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "campitch3") { std::thread([] { cameraPitchForceTest(); }).detach(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "campitch2") { std::thread([] { cameraPitchStateProbe(); }).detach(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "camease") { std::thread([] { cameraEaseProbe(); }).detach(); return; }
    if (std::string(getenv("CAFE_STICK_PROBE")) == "camkick") {
        // first F7: calibrate (the camera turns right, then left, by itself), then every F7 turns it 30 degrees
        if (!g_kickCalibrated && !g_kickCalibrating) std::thread([] { cameraKickCalibrate(); }).detach();
        else if (g_kickCalibrated) cafe::cameraKickRequest();
        return;
    }
    static const bool s_camobj = std::string(getenv("CAFE_STICK_PROBE")) == "camobj";
    if (s_camobj) std::thread([] { cameraObjectSearch(); }).detach();
    else if (s_camera) std::thread([] { cameraAngleSearch(); }).detach();
    else std::thread([] { stickProbeScan(); }).detach();
}
}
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
    // touch screen (+0x52 raw, +0x5A/+0x62 processed copies): x, y, touch, validity (0 = valid, 3 = invalid)
    {
        static uint16_t s_tx = 2000, s_ty = 2000;   // games may read x/y after release, so keep the last spot
        if (p.touch) {
            s_tx = uint16_t(p.tx * 3883.0f + 92.0f);
            s_ty = uint16_t(4095.0f - p.ty * 3694.0f - 254.0f);
        }
        for (uint32_t o : {0x52u, 0x5Au, 0x62u}) {
            wr16(buf + o, s_tx); wr16(buf + o + 2, s_ty);
            wr16(buf + o + 4, p.touch ? 1 : 0); wr16(buf + o + 6, p.touch ? 0 : 3);
        }
    }
    wrf32(buf + 0x0C, p.lx); wrf32(buf + 0x10, p.ly);
    // motion sensor: a GamePad that isn't moving (as Cemu reports without a motion source): orientation matrix
    // at +0x6C = identity, accXY at +0x30 = (1, 0). All zeros is a reading no real GamePad gives.
    wrf32(buf + 0x30, 1.0f); wrf32(buf + 0x34, 0.0f);
    wrf32(buf + 0x6C, 1.0f); wrf32(buf + 0x70, 0.0f); wrf32(buf + 0x74, 0.0f);
    wrf32(buf + 0x78, 0.0f); wrf32(buf + 0x7C, 1.0f); wrf32(buf + 0x80, 0.0f);
    wrf32(buf + 0x84, 0.0f); wrf32(buf + 0x88, 0.0f); wrf32(buf + 0x8C, 1.0f);
    // CAFE_STICK_PROBE=1: hold the right stick at a marker value and, after 15 s, list every place in
    // memory that holds it when F7 is pressed (to find where the game keeps camera input)
    static const bool s_probe = getenv("CAFE_STICK_PROBE") != nullptr;
    // (camkick leaves the stick alone so the turn test is the only thing moving the camera)
    static const bool s_kickOnly = s_probe && std::string(getenv("CAFE_STICK_PROBE")) == "camkick";
    if (s_probe && g_pitchProbe) { p.rx = 0.0f; p.ry = g_probeRy.load(); }
    else if (s_probe && (!s_kickOnly || g_kickCalibrating)) { p.rx = g_probeRx.load(); p.ry = kStickProbeY; stickProbeStart(); }
    // mouse look: the right stick hands up/down back to the game; while ZL/ZR are held (bow aiming, lock-on) the
    // aiming camera is a different one, so the mouse moves the right stick there (speed-based, not 1:1)
    {
        if (std::fabs(p.ry) > 0.2f) cafe::mouseLookPitchResync();
        static const uint32_t kZL = 0x0080, kZR = 0x0040;
        const cafe::MouseSettings ms = cafe::settingsGet().mouse;
        const bool stickMode = ms.enabled && cafe::mouseLookCaptured() && (p.buttons & (kZL | kZR));
        cafe::mouseLookSetStickMode(stickMode);
        if (stickMode && std::fabs(p.rx) < 0.2f && std::fabs(p.ry) < 0.2f) {
            static auto s_last = std::chrono::steady_clock::now();
            auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - s_last).count();
            s_last = now;
            dt = std::fmin(std::fmax(dt, 1.0f / 500.0f), 0.1f);
            float dx = 0, dy = 0;
            cafe::mouseLookTake(dx, dy);
            float degX = dx * cafe::mouseDegreesPerCount(ms), degY = dy * cafe::mouseDegreesPerCount(ms);
            if (ms.invertX) degX = -degX;
            if (ms.invertY) degY = -degY;
            // full stick turns the aiming camera at roughly this many degrees per second
            const float kFullStickDegPerSec = 150.0f;
            auto toStick = [&](float deg) {
                float v = deg / (kFullStickDegPerSec * dt);
                if (v == 0.0f) return 0.0f;
                float a = std::fmin(0.2f + std::fabs(v) * 0.8f, 1.0f);   // past the game's dead zone
                return v < 0 ? -a : a;
            };
            p.rx = toStick(degX);
            p.ry = toStick(-degY);   // mouse up (negative dy) = stick up
        } else if (!stickMode && ms.enabled && std::fabs(p.ry) < 0.2f) {
            float ry;
            if (cafe::mouseLookPitchFallback(ry)) p.ry = ry;
        }
    }
    wrf32(buf + 0x14, p.rx); wrf32(buf + 0x18, p.ry);
    wr8(buf + 0xA1, 0xC0);          // battery: full
    if (err) wr32(err, 0);
    RET(1);
}
// VPADGetTPCalibratedPoint(chan, VPADTouchData* out, const VPADTouchData* in)
// Raw touch values use the GamePad's default calibration (as Cemu does): x = 92 + 3883 * u, y = 4095 - 254 - 3694 * v.
static void tpRawToScreen(uint32_t out, uint32_t in, int width, int height) {
    auto r16 = [](uint32_t a) { return uint16_t(gptr(a)[0] << 8 | gptr(a)[1]); };
    auto w16 = [](uint32_t a, uint16_t v) { gptr(a)[0] = uint8_t(v >> 8); gptr(a)[1] = uint8_t(v); };
    int x = std::max(int(r16(in)) - 92, 0), y = std::max(4095 - int(r16(in + 2)) - 254, 0);
    uint16_t touch = r16(in + 4), valid = r16(in + 6);
    w16(out, uint16_t(double(x) / 3883.0 * width));
    w16(out + 2, uint16_t(double(y) / 3694.0 * height));
    w16(out + 4, touch);
    w16(out + 6, valid);
}
HLE_FUNC(vpad, VPADGetTPCalibratedPoint) { tpRawToScreen(ARG(1), ARG(2), 1280, 720); }
// VPADGetTPCalibratedPointEx(chan, resolution, out, in): 1 = 1280x720, 2 = 854x480
HLE_FUNC(vpad, VPADGetTPCalibratedPointEx) {
    if (ARG(1) == 2) tpRawToScreen(ARG(2), ARG(3), 854, 480); else tpRawToScreen(ARG(2), ARG(3), 1280, 720);
}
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

// ------------------------------------------------------------------ snd_core (AX): Cemu's implementation
// (third_party/cemu/Cafe/OS/libs/snd_core, registered by cafe::sndCoreRegister in audio_glue.cpp)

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
