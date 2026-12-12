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
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <thread>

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

// Facing directions in the controller that turned with the camera in the probe runs: (x, z) pairs 8 bytes apart.
constexpr uint32_t kDirOffsets[] = {504, 536, 3948, 3960, 3972, 5248, 5272, 6336, 6360};
// Camera orientation quaternions (x, y, z, w): current and target, plus the duplicate block 1088 bytes later.
// The pitch probe showed them tilting about the camera's own x axis by the same angle as the eye.
constexpr uint32_t kQuatOffsets[] = {5344, 5360, 6432, 6448};

bool readQuat(uint8_t* base, uint32_t p, float q[4]) {
    for (int i = 0; i < 4; i++) q[i] = rdf(base, p + i * 4);
    float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    return std::isfinite(n) && std::fabs(n - 1.0f) < 0.05f;
}
void writeQuat(uint8_t* base, uint32_t p, float q[4]) {
    float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++) wrf(base, p + i * 4, q[i] / n);
}
// q = a * b (Hamilton product, (x, y, z, w))
void quatMul(const float a[4], const float b[4], float out[4]) {
    out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

// Is this really the gameplay camera controller with the layout we mapped? (02C07C84 also runs for other
// cameras, e.g. on the title screen.) Checked before every write, so nothing is touched otherwise.
bool looksLikeOrbitController(uint8_t* base, uint32_t ctl) {
    if (ctl < 0x10000000u || ctl > 0x50000000u - kControllerSize) return false;
    const float tx = rdf(base, ctl + 1980), ty = rdf(base, ctl + 1984), tz = rdf(base, ctl + 1988);
    if (!std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz) || std::fabs(tx) > 1.0e5f || std::fabs(tz) > 1.0e5f) return false;
    const float ex = rdf(base, ctl + 652), ez = rdf(base, ctl + 660);
    if (!std::isfinite(ex) || !std::isfinite(ez) || std::fabs(ex - tx) > 60 || std::fabs(ez - tz) > 60) return false;
    const float fx = rdf(base, ctl + 504), fz = rdf(base, ctl + 512);
    const float fl = fx * fx + fz * fz;
    return std::isfinite(fl) && fl > 0.04f && fl < 1.1f;
}

void cameraTurn(uint8_t* base, uint32_t ctl, float degrees) {
    if (!looksLikeOrbitController(base, ctl)) return;
    const float tx = rdf(base, ctl + 1980), tz = rdf(base, ctl + 1988);
    const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
    for (uint32_t off : kEyeOffsets) {
        const uint32_t p = ctl + off;
        float x = rdf(base, p), z = rdf(base, p + 8);
        if (!std::isfinite(x) || !std::isfinite(z) || std::fabs(x - tx) > 80 || std::fabs(z - tz) > 80) continue;
        float dx = x - tx, dz = z - tz;
        wrf(base, p, tx + dx * c + dz * s);
        wrf(base, p + 8, tz - dx * s + dz * c);
    }
    for (uint32_t off : kDirOffsets) {
        const uint32_t p = ctl + off;
        float x = rdf(base, p), z = rdf(base, p + 8);
        if (!std::isfinite(x) || !std::isfinite(z)) continue;
        float l = x * x + z * z;
        if (l < 0.0025f || l > 1.1f) continue;   // only real direction components
        wrf(base, p, x * c + z * s);
        wrf(base, p + 8, -x * s + z * c);
    }
    // orientation quaternions: q' = yaw(a) * q
    const float yq[4] = {0.0f, std::sin(a * 0.5f), 0.0f, std::cos(a * 0.5f)};
    for (uint32_t off : kQuatOffsets) {
        float q[4], r[4];
        if (!readQuat(base, ctl + off, q)) continue;
        quatMul(yq, q, r);
        writeQuat(base, ctl + off, r);
    }
}

// Tilt by an angle (positive = look up): quaternions rotate about the camera's own x axis (q' = q * pitch),
// and the eye copies move the opposite way in elevation around the target, as the game does for the stick.
constexpr float kPiT = 3.14159265f;
void cameraPitchBy(uint8_t* base, uint32_t ctl, float degrees) {
    if (!looksLikeOrbitController(base, ctl)) return;
    const float tx = rdf(base, ctl + 1980), ty = rdf(base, ctl + 1984), tz = rdf(base, ctl + 1988);
    // keep the elevation within -70..80 degrees (eye below/above the target)
    {
        float dx = rdf(base, ctl + 652) - tx, dy = rdf(base, ctl + 656) - ty, dz = rdf(base, ctl + 660) - tz;
        float e = std::atan2(dy, std::sqrt(dx * dx + dz * dz)) * 180.0f / kPiT;   // eye elevation
        float e2 = std::fmin(std::fmax(e - degrees, -70.0f), 80.0f);              // looking up lowers the eye
        degrees = e - e2;
        if (std::fabs(degrees) < 1e-6f) return;
    }
    const float a = degrees * kPiT / 180.0f;
    const float pq[4] = {std::sin(a * 0.5f), 0.0f, 0.0f, std::cos(a * 0.5f)};
    for (uint32_t off : kQuatOffsets) {
        float q[4], r[4];
        if (!readQuat(base, ctl + off, q)) continue;
        quatMul(q, pq, r);
        writeQuat(base, ctl + off, r);
    }
    for (uint32_t off : kEyeOffsets) {
        const uint32_t px = ctl + off, py = px + 4, pz = px + 8;
        float x = rdf(base, px), y = rdf(base, py), z = rdf(base, pz);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
        float dx = x - tx, dy = y - ty, dz = z - tz;
        if (std::fabs(dx) > 80 || std::fabs(dz) > 80 || std::fabs(dy) > 80) continue;
        float h = std::sqrt(dx * dx + dz * dz), r = std::sqrt(h * h + dy * dy);
        if (h < 1e-3f || r < 1e-3f) continue;
        float e = std::atan2(dy, h) - a;
        float nh = r * std::cos(e);
        wrf(base, px, tx + dx / h * nh);
        wrf(base, py, ty + r * std::sin(e));
        wrf(base, pz, tz + dz / h * nh);
    }
}

// Tilt (pitch). The game eases the camera back to its default height whenever the stick isn't held up or down,
// so mouse look keeps its own elevation angle (changed only by the mouse) and puts every eye copy at that angle
// each frame. Elevation = angle of (eye - target) above the horizontal; looking down = eye higher.
constexpr float kPi = 3.14159265f;
constexpr float kMinElev = -70.0f * kPi / 180.0f, kMaxElev = 80.0f * kPi / 180.0f;

float currentElevation(uint8_t* base, uint32_t ctl) {
    const float tx = rdf(base, ctl + 1980), ty = rdf(base, ctl + 1984), tz = rdf(base, ctl + 1988);
    const float dx = rdf(base, ctl + 652) - tx, dy = rdf(base, ctl + 656) - ty, dz = rdf(base, ctl + 660) - tz;
    return std::atan2(dy, std::sqrt(dx * dx + dz * dz));
}

// Rebuild the camera's facing from its eye and target, so a tilted eye also looks at Link from the new angle.
// +504 is a 3x4 camera matrix (row-major, 16-byte rows) whose columns are the right, up and back axes and whose
// last column is the eye. +5248 holds the inverse (rows are the axes, last column = -R * eye); it is only written
// when its current contents match that layout.
void cameraRebuildOrientation(uint8_t* base, uint32_t ctl) {
    const float tx = rdf(base, ctl + 1980), ty = rdf(base, ctl + 1984), tz = rdf(base, ctl + 1988);
    const float ex = rdf(base, ctl + 516), ey = rdf(base, ctl + 532), ez = rdf(base, ctl + 548);
    float bx = ex - tx, by = ey - ty, bz = ez - tz;                 // back axis: from target towards the eye
    float bl = std::sqrt(bx * bx + by * by + bz * bz);
    if (!std::isfinite(bl) || bl < 1e-3f) return;
    bx /= bl; by /= bl; bz /= bl;
    float rx = bz, ry = 0.0f, rz = -bx;                             // right = worldUp x back
    float rl = std::sqrt(rx * rx + rz * rz);
    if (rl < 1e-4f) return;                                         // looking straight up/down: leave it
    rx /= rl; rz /= rl;
    float ux = by * rz - bz * ry, uy = bz * rx - bx * rz, uz = bx * ry - by * rx;   // up = back x right
    // camera matrix at +504: columns right, up, back
    const float M[3][3] = {{rx, ux, bx}, {ry, uy, by}, {rz, uz, bz}};
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) wrf(base, ctl + 504 + r * 16 + c * 4, M[r][c]);
    // inverse at +5248: rows right, up, back, translation -R * eye; check the layout first
    const uint32_t V = ctl + 5248;
    float cur[3][4];
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) cur[r][c] = rdf(base, V + r * 16 + c * 4);
    bool ok = true;
    for (int r = 0; r < 3 && ok; r++) {
        float n = cur[r][0] * cur[r][0] + cur[r][1] * cur[r][1] + cur[r][2] * cur[r][2];
        if (!std::isfinite(n) || std::fabs(n - 1.0f) > 0.05f) ok = false;
        float t = -(cur[r][0] * ex + cur[r][1] * ey + cur[r][2] * ez);
        if (!std::isfinite(cur[r][3]) || std::fabs(t - cur[r][3]) > 50.0f) ok = false;   // translation consistent with the eye
    }
    if (!ok) return;
    const float R[3][3] = {{rx, ry, rz}, {ux, uy, uz}, {bx, by, bz}};
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) wrf(base, V + r * 16 + c * 4, R[r][c]);
        wrf(base, V + r * 16 + 12, -(R[r][0] * ex + R[r][1] * ey + R[r][2] * ez));
    }
}

void cameraSetElevation(uint8_t* base, uint32_t ctl, float elev) {
    const float tx = rdf(base, ctl + 1980), ty = rdf(base, ctl + 1984), tz = rdf(base, ctl + 1988);
    auto place = [&](uint32_t px, uint32_t py, uint32_t pz) {
        float x = rdf(base, px), y = rdf(base, py), z = rdf(base, pz);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
        float dx = x - tx, dy = y - ty, dz = z - tz;
        if (std::fabs(dx) > 80 || std::fabs(dz) > 80 || std::fabs(dy) > 80) return;
        float h = std::sqrt(dx * dx + dz * dz);
        float r = std::sqrt(h * h + dy * dy);
        if (h < 1e-3f || r < 1e-3f) return;
        float nh = r * std::cos(elev), ny = r * std::sin(elev);
        wrf(base, px, tx + dx / h * nh);
        wrf(base, py, ty + ny);
        wrf(base, pz, tz + dz / h * nh);
    };
    for (uint32_t off : kEyeOffsets) place(ctl + off, ctl + off + 4, ctl + off + 8);
    place(ctl + 516, ctl + 532, ctl + 548);   // translation column of the camera matrix at +504
    cameraRebuildOrientation(base, ctl);
}

// The game keeps its own elevation and rebuilds the eye from it during its update, easing it back to the default
// height. So the tilt is applied late in the update: in 02C0747C, which sets the final eye and view matrix from the
// controller. The mouse's angle is kept here; it re-syncs only when the game's own angle jumps within one frame
// (cutscene, respawn, another camera), not when it slowly drifts back to center.
struct PitchState { uint32_t ctl = 0; float elev = 0; float lastGame = 0; bool valid = false; float pendingDeg = 0; };
PitchState g_pitch;
bool g_mouseOn = false;
std::atomic<float> g_pitchTarget{0.0f}, g_pitchGame{0.0f};
std::atomic<bool> g_pitchValid{false};
// Some cameras (e.g. inside shrines) keep setting the up/down angle themselves every frame, so a direct write
// doesn't stick. If the game overrides our angle 8 frames running, that camera gets up/down through the right
// stick instead (speed-based), until a different camera controller takes over.
std::atomic<bool> g_pitchStickFallback{false};
uint32_t g_fallbackCtl = 0;
int g_pitchFights = 0;
std::atomic<float> g_pitchStickDeg{0};

void cameraQueuePitch(float mouseDegrees) { g_pitch.pendingDeg += mouseDegrees; }

void cameraApplyPitch(uint8_t* base, uint32_t ctl) {
    if (!looksLikeOrbitController(base, ctl)) { g_pitch.valid = false; g_pitch.pendingDeg = 0; return; }
    const float game = currentElevation(base, ctl);   // where the game put the camera this frame
    if (!std::isfinite(game)) return;
    if (!g_pitch.valid || g_pitch.ctl != ctl || std::fabs(game - g_pitch.lastGame) > 20.0f * kPi / 180.0f) {
        g_pitch.ctl = ctl;
        g_pitch.elev = game;
        g_pitch.valid = true;
    }
    g_pitch.lastGame = game;
    g_pitch.elev = std::fmin(std::fmax(g_pitch.elev + g_pitch.pendingDeg * kPi / 180.0f, kMinElev), kMaxElev);
    g_pitch.pendingDeg = 0;
    if (std::fabs(game - g_pitch.elev) > 1e-5f) cameraSetElevation(base, ctl, g_pitch.elev);
}

namespace cafe {
// VPADRead: right-stick up/down that steers the game's camera to the mouse's elevation (0 when nothing to do).
// VPADRead: right-stick up/down for cameras that ignore a direct angle (see g_pitchStickFallback)
bool mouseLookPitchFallback(float& ry) {
    if (!g_pitchStickFallback.load()) { g_pitchStickDeg = 0; return false; }
    static auto s_last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::fmin(std::fmax(std::chrono::duration<float>(now - s_last).count(), 1.0f / 500.0f), 0.1f);
    s_last = now;
    const float deg = g_pitchStickDeg.exchange(0.0f);
    if (deg == 0.0f) return false;
    const float v = deg / (150.0f * dt);
    const float a = std::fmin(0.2f + std::fabs(v) * 0.8f, 1.0f);
    ry = v > 0 ? -a : a;   // mouse up (negative) = stick up
    return true;
}

bool mouseLookPitchStick(float& ry) {
    (void)ry;
    return false;   // up/down now sets the game's angle directly (see ppcEntryHook)
    if (!g_mouseOn || !g_pitchValid.load() || !mouseLookCaptured()) return false;
    const float err = g_pitchGame.load() - g_pitchTarget.load();   // >0: eye too high -> look up -> stick up
    if (std::fabs(err) < 0.25f) { ry = 0.0f; return true; }
    float v = err * 0.12f;
    v = std::fmin(std::fmax(v, -1.0f), 1.0f);
    if (std::fabs(v) < 0.2f) v = v < 0 ? -0.2f : 0.2f;   // past the stick dead zone so small corrections still move
    ry = v;
    return true;
}
void mouseLookPitchResync() { g_pitchValid = false; }
std::atomic<bool> g_mouseStickMode{false};
bool mouseLookStickMode() { return g_mouseStickMode.load(std::memory_order_relaxed); }
void mouseLookSetStickMode(bool on) { g_mouseStickMode.store(on, std::memory_order_relaxed); }
void cameraKickRequest() { if (g_kickReady) g_kickPending = 1; }
void cameraKickSetFields(const std::vector<uint32_t>& offsets) {
    g_kickFields = offsets;
    std::sort(g_kickFields.begin(), g_kickFields.end());
    g_kickReady = !g_kickFields.empty();
}
}

// pitch test (CAFE_STICK_PROBE=campitch3): while set, the controller's pitch angle (+13800, degrees) is forced
// to this value at the start of each camera update; NaN = off
std::atomic<float> g_pitchForceDeg{NAN};

// ---- photo mode ----
// Free camera: the game's view camera (a sead::LookAtCamera; its eye, look-at point and up vector are rewritten at the
// start of its matrix update, 030BF280) is flown with the move keys and the mouse. The game gets no input meanwhile
// (window.cpp). With FPS++ the world is frozen as well: FPS++ reads a fixed frame rate from framework+0xD0 when it's
// non-zero, and a huge frame rate makes every per-frame step (actors, physics, animation, weather) next to nothing.
namespace cafe {
namespace {
std::atomic<bool> g_photoOn{false};
std::atomic<uint32_t> g_photoGen{0};
std::mutex g_photoMutex;
PhotoInput g_photoIn;
}
std::atomic<uint64_t> g_photoCamCalls{0};
// world freeze (set on the game thread in photoFramework, undone from either thread)
std::atomic<uint32_t> g_frozenFw{0};      // framework object whose FPS++ speed field we set; 0 = not frozen
std::atomic<uint32_t> g_frozenSavedBits{0};
std::atomic<uint64_t> g_gameFrames{0};    // game frames seen (031FA880)
std::atomic<PPCContext*> g_frameCtx{nullptr};   // the frame thread's guest context (for the stall report)
uint64_t g_framesSeen = 0;
std::chrono::steady_clock::time_point g_framesAt{};
// Frame thread hot spots: a background thread samples the frame thread's last call site (ctx.lr) 500 times a
// second; the status log lists where it spent most of its time. Shows what makes a slow frame slow.
std::mutex g_hotMutex;
std::unordered_map<uint32_t, uint32_t> g_hotCounts;
uint32_t g_hotTotal = 0;
void hotSamplerStart() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::microseconds(2000));
                PPCContext* c = g_frameCtx.load(std::memory_order_relaxed);
                if (!c) continue;
                const uint32_t lr = c->lr;
                std::lock_guard lk(g_hotMutex);
                g_hotCounts[lr]++;
                g_hotTotal++;
            }
        }).detach();
    });
}
std::string frameHotspotsTake() {
    std::lock_guard lk(g_hotMutex);
    if (!g_hotTotal) return {};
    std::vector<std::pair<uint32_t, uint32_t>> v(g_hotCounts.begin(), g_hotCounts.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
    std::string out;
    char buf[48];
    for (size_t i = 0; i < v.size() && i < 8; i++) {
        snprintf(buf, sizeof buf, " %08X %.0f%%", v[i].first, 100.0 * v[i].second / g_hotTotal);
        out += buf;
    }
    g_hotCounts.clear();
    g_hotTotal = 0;
    return out;
}

void photoUnfreeze() {
    const uint32_t fw = g_frozenFw.exchange(0);
    if (!fw) return;
    const uint32_t v = g_frozenSavedBits.load();
    memcpy(g_base + fw + 0xD0, &v, 4);   // stored big-endian already
}   // calls of the camera hook (none: the game code predates the photo mode hooks)
std::chrono::steady_clock::time_point g_photoOnAt{};
uint64_t g_photoCallsAtOn = 0;
void photoModeToggle() {
    const bool on = !g_photoOn.load();
    g_photoGen++;
    g_photoOnAt = std::chrono::steady_clock::now();
    g_photoCallsAtOn = g_photoCamCalls.load();
    g_photoOn = on;
    if (!on) photoUnfreeze();   // straight away, even if the game isn't running frames
    g_framesSeen = g_gameFrames.load();
    g_framesAt = std::chrono::steady_clock::now();
    log(Log::Info, "photo mode %s", on ? "on" : "off");
}
bool photoModeOn() { return g_photoOn.load(std::memory_order_relaxed); }
void photoModeSetInput(const PhotoInput& in) {
    { std::lock_guard lk(g_photoMutex); g_photoIn = in; }
    // without the camera hook photo mode would only take the input away: switch it off again
    if (g_photoOn.load() && g_photoCamCalls.load() == g_photoCallsAtOn &&
        std::chrono::steady_clock::now() - g_photoOnAt > std::chrono::milliseconds(1500)) {
        g_photoOn = false;
        g_photoGen++;
        log(Log::Warn, "photo mode needs the game code generated again with the current hooks.txt (the camera hook isn't in it); switched off");
    }
    // watchdog: if the game stops producing frames while frozen, undo the freeze and leave photo mode
    const auto now = std::chrono::steady_clock::now();
    if (const uint64_t f = g_gameFrames.load(); f != g_framesSeen) { g_framesSeen = f; g_framesAt = now; }
    else if (g_photoOn.load() && g_frozenFw.load() && now - g_framesAt > std::chrono::milliseconds(2000)) {
        photoUnfreeze();
        g_photoOn = false;
        g_photoGen++;
        log(Log::Warn, "photo mode: the game stopped running frames while frozen; unfroze it and left photo mode");
        stallReport(g_frameCtx.load());
    }
}
}

namespace {
constexpr float kPhotoFrozenFps = 3000.0f;    // FPS++ fixed frame rate while frozen: the world runs at 1% speed (a frame
                                              // time near zero hung the game during combat)
constexpr float kPhotoMaxDistance = 150.0f;  // metres from where the camera started (the world is only loaded near Link)
std::atomic<float> g_eyeX{0}, g_eyeY{0}, g_eyeZ{0};   // the orbit camera's eye this frame (02C07C84)
std::atomic<bool> g_eyeValid{false};
// Mouse look only steers the orbit camera; during cutscenes (and other scripted cameras) another camera is on
// screen, so mouse movement would turn an unseen camera that the game then snaps back. Tracked per frame:
std::atomic<bool> g_orbitSeenThisFrame{false};
std::atomic<bool> g_orbitOnScreen{true};
int g_orbitMissFrames = 0;
float g_orbitBestD2 = 1e30f;   // closest view camera to the follow camera's eye this frame
struct PhotoCam {
    uint32_t gen = 0;
    bool active = false;
    uint32_t cams[4] = {};
    int camCount = 0;
    float pos[3] = {}, start[3] = {};
    float yaw = 0, pitch = 0;
    std::chrono::steady_clock::time_point last{};
    bool loggedMiss = false;
} g_photo;
void photoFramework(uint8_t* base, uint32_t fw) {
    cafe::g_gameFrames.fetch_add(1, std::memory_order_relaxed);
    cafe::g_frameCtx.store(cafe::currentGuestContext(), std::memory_order_relaxed);
    cafe::hotSamplerStart();
    const bool want = cafe::photoModeOn() && cafe::fpsPatchActive();
    if (want) {
        if (!cafe::g_frozenFw.load()) {
            uint32_t v; memcpy(&v, base + fw + 0xD0, 4);
            cafe::g_frozenSavedBits = v;
            cafe::g_frozenFw = fw;
        }
        if (cafe::g_frozenFw.load() == fw) wrf(base, fw + 0xD0, kPhotoFrozenFps);
    } else if (cafe::g_frozenFw.load() == fw) {
        cafe::photoUnfreeze();
    }
}

void photoCamera(uint8_t* base, uint32_t cam) {
    cafe::g_photoCamCalls.fetch_add(1, std::memory_order_relaxed);
    PhotoCam& s = g_photo;
    const uint32_t gen = cafe::g_photoGen.load();
    if (s.gen != gen) { s = PhotoCam{}; s.gen = gen; }
    if (!cafe::photoModeOn()) return;
    if (cam < 0x10000000u || cam > 0x4FFFFF00u) return;
    float pos[3] = {rdf(base, cam + 52), rdf(base, cam + 56), rdf(base, cam + 60)};
    float at[3] = {rdf(base, cam + 64), rdf(base, cam + 68), rdf(base, cam + 72)};
    bool mine = false;
    for (int i = 0; i < s.camCount; i++) if (s.cams[i] == cam) mine = true;
    if (!mine) {
        // the view camera is the one at the orbit camera's eye
        if (!g_eyeValid.load()) {
            if (!s.loggedMiss) { s.loggedMiss = true; cafe::log(cafe::Log::Info, "photo mode: no orbit camera this frame (try again on foot)"); }
            return;
        }
        const float dx = pos[0] - g_eyeX.load(), dy = pos[1] - g_eyeY.load(), dz = pos[2] - g_eyeZ.load();
        if (dx * dx + dy * dy + dz * dz > 0.5f * 0.5f || s.camCount >= 4) return;
        s.cams[s.camCount++] = cam;
        cafe::log(cafe::Log::Info, "photo mode: camera %08x at %.1f %.1f %.1f", cam, pos[0], pos[1], pos[2]);
        if (!s.active) {
            float d[3] = {at[0] - pos[0], at[1] - pos[1], at[2] - pos[2]};
            const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (len < 1e-4f) { s.camCount--; return; }
            for (float& v : d) v /= len;
            s.yaw = std::atan2(d[0], d[2]);
            s.pitch = std::asin(std::fmax(-1.0f, std::fmin(1.0f, d[1])));
            for (int i = 0; i < 3; i++) s.pos[i] = s.start[i] = pos[i];
            s.last = std::chrono::steady_clock::now();
            s.active = true;
        }
    }
    // move once per frame (several cameras may share the view)
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float>(now - s.last).count();
    if (dt > 0.001f) {
        s.last = now;
        const float step = std::fmin(dt, 0.1f);
        cafe::PhotoInput in;
        { std::lock_guard lk(cafe::g_photoMutex); in = cafe::g_photoIn; }
        static thread_local cafe::MouseSettings s_mouse;
        static thread_local uint64_t s_tick = 0;
        if ((s_tick++ % 30) == 0) s_mouse = cafe::settingsGet().mouse;
        float mdx = 0, mdy = 0;
        cafe::mouseLookTake(mdx, mdy);
        const float k = cafe::mouseDegreesPerCount(s_mouse) * kPi / 180.0f;
        float turn = -mdx * k, tilt = -mdy * k;   // mouse right = turn right, mouse up = look up
        if (s_mouse.invertX) turn = -turn;
        if (s_mouse.invertY) tilt = -tilt;
        constexpr float kStickRadPerSec = 120.0f * kPi / 180.0f;
        turn -= in.lookX * kStickRadPerSec * step;
        tilt += in.lookY * kStickRadPerSec * step;
        s.yaw += turn;
        s.pitch = std::fmax(-1.5f, std::fmin(1.5f, s.pitch + tilt));
        const float cp = std::cos(s.pitch), sp = std::sin(s.pitch), cy = std::cos(s.yaw), sy = std::sin(s.yaw);
        const float fwd[3] = {sy * cp, sp, cy * cp};
        const float right[3] = {-cy, 0.0f, sy};
        const float speed = (in.fast ? 25.0f : 6.0f) * step;   // metres per second
        for (int i = 0; i < 3; i++)
            s.pos[i] += (fwd[i] * in.moveY + right[i] * in.moveX) * speed + (i == 1 ? in.up * speed : 0.0f);
        float off[3] = {s.pos[0] - s.start[0], s.pos[1] - s.start[1], s.pos[2] - s.start[2]};
        const float dist = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
        if (dist > kPhotoMaxDistance)
            for (int i = 0; i < 3; i++) s.pos[i] = s.start[i] + off[i] * (kPhotoMaxDistance / dist);
    }
    const float cp = std::cos(s.pitch);
    const float fwd[3] = {std::sin(s.yaw) * cp, std::sin(s.pitch), std::cos(s.yaw) * cp};
    for (int i = 0; i < 3; i++) {
        wrf(base, cam + 52 + 4 * i, s.pos[i]);
        wrf(base, cam + 64 + 4 * i, s.pos[i] + fwd[i]);
    }
    wrf(base, cam + 76, 0.0f); wrf(base, cam + 80, 1.0f); wrf(base, cam + 84, 0.0f);
}
}
std::atomic<uint32_t> g_pitchCtl{0};

namespace {
// a guest C string for the log, if the address looks like one
std::string guestStr(uint8_t* base, uint32_t a) {
    if (a < 0x01000000u || a > 0x4FFFFF00u) return "-";
    std::string s;
    for (int i = 0; i < 80; i++) {
        const char c = char(base[a + i]);
        if (!c) break;
        if (c < 32 || c > 126) return "-";
        s += c;
    }
    return s.empty() ? std::string("-") : s;
}
}

bool ppcEntryHook(PPCContext& ctx, uint8_t* base, uint32_t address) {
    using namespace cafe;
    // Array lookup used while loading map data (0314EB4C..0314EB58): with the BotW Randomizer the array the
    // game looks the entry up in comes back missing in our version (not in Cemu). Log what was being looked up and
    // return "nothing" instead of crashing, so the investigation can see what fails.
    if (address == 0x0314DB28 && ctx.r[3] == 0) {
        static std::atomic<int> s_count{0};
        const int n = s_count++;
        if (n < 40 || (n % 1000) == 0) {
            const uint32_t sp = ctx.r[1];
            cafe::log(cafe::Log::Warn, "map load: lookup in a missing list (#%d) index %d, caller r25 %u r27 %08X '%s' r28 %08X '%s' r29 %08X '%s' r31 %08X '%s'",
                      n, int32_t(ctx.r[4]), ctx.r[25], ctx.r[27], guestStr(base, ctx.r[27]).c_str(), ctx.r[28], guestStr(base, ctx.r[28]).c_str(),
                      ctx.r[29], guestStr(base, ctx.r[29]).c_str(), ctx.r[31], guestStr(base, ctx.r[31]).c_str());
            (void)sp;
        }
        ctx.r[3] = 0;
        return true;   // skip: the game gets "no entry"
    }
    if (address == 0x030BF280) {
        // is the orbit camera the one on screen? (a view camera at its eye this frame)
        if (g_eyeValid.load(std::memory_order_relaxed) && ctx.r[3] >= 0x10000000u && ctx.r[3] < 0x4FFFFF00u) {
            const float dx = rdf(base, ctx.r[3] + 52) - g_eyeX.load(std::memory_order_relaxed);
            const float dy = rdf(base, ctx.r[3] + 56) - g_eyeY.load(std::memory_order_relaxed);
            const float dz = rdf(base, ctx.r[3] + 60) - g_eyeZ.load(std::memory_order_relaxed);
            // the follow camera's final eye can sit a few metres from the controller's eye (climbing, aiming a
            // throw), so allow 6 m; cutscene cameras are almost always further away
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < g_orbitBestD2) g_orbitBestD2 = d2;
            if (d2 < 6.0f * 6.0f) g_orbitSeenThisFrame = true;
        }
        photoCamera(base, ctx.r[3]);
        return false;
    }
    if (address == 0x031FA880) {
        // once per frame: the orbit camera counts as on screen after one frame with it, off after 3 frames without
        const bool was = g_orbitOnScreen.load();
        if (g_orbitSeenThisFrame.exchange(false)) { g_orbitMissFrames = 0; g_orbitOnScreen = true; }
        else if (++g_orbitMissFrames >= 3) g_orbitOnScreen = false;
        if (was != g_orbitOnScreen.load())
            cafe::log(cafe::Log::Info, "mouse look: %s (closest view camera %.1f m from the follow camera)",
                      g_orbitOnScreen.load() ? "follow camera back on screen" : "another camera on screen, mouse ignored",
                      g_orbitBestD2 < 1e30f ? std::sqrt(g_orbitBestD2) : -1.0f);
        g_orbitBestD2 = 1e30f;
        photoFramework(base, ctx.r[3]);
        return false;
    }
    if (address == 0x02C07C84) {
        g_pitchCtl = ctx.r[3];
        if (looksLikeOrbitController(base, ctx.r[3])) {
            g_eyeX = rdf(base, ctx.r[3] + 652); g_eyeY = rdf(base, ctx.r[3] + 656); g_eyeZ = rdf(base, ctx.r[3] + 660);
            g_eyeValid = true;
        } else {
            g_eyeValid = false;
        }
        if (float f = g_pitchForceDeg.load(); !std::isnan(f) && looksLikeOrbitController(base, ctx.r[3]))
            wrf(base, ctx.r[3] + 13800, f);
        if (g_kickPending.exchange(0))
            cameraKick(base, ctx.r[3], 30.0f);
        // mouse look: turn the camera by exactly the mouse movement since the last frame
        static thread_local uint64_t s_tick = 0;
        static thread_local cafe::MouseSettings s_mouse;
        if ((s_tick++ % 30) == 0) s_mouse = cafe::settingsGet().mouse;   // re-read settings about once a second
        // while ZL/ZR are held (bow aiming, lock-on) another camera is in charge: VPADRead turns the mouse into
        // right-stick input instead (see mouseLookStickMode), so leave the mouse movement for it
        if (cafe::photoModeOn()) g_pitchValid = false;   // photo mode has the mouse
        else if (s_mouse.enabled && cafe::mouseLookStickMode()) g_pitchValid = false;
        else if (s_mouse.enabled && !g_orbitOnScreen.load(std::memory_order_relaxed)) {
            // a cutscene or other scripted camera is on screen: drop the mouse movement
            float dx = 0, dy = 0;
            cafe::mouseLookTake(dx, dy);
            g_pitchValid = false;
        }
        else if (s_mouse.enabled) {
            float dx = 0, dy = 0;
            cafe::mouseLookTake(dx, dy);
            if (dx != 0.0f) {
                float deg = -dx * cafe::mouseDegreesPerCount(s_mouse);   // mouse right = turn right
                if (s_mouse.invertX) deg = -deg;
                cameraTurn(base, ctx.r[3], deg);
            }
            // Up/down: set the camera controller's own up/down angle (+13800, degrees; found with the campitch2/3
            // probes) directly, 1:1 with the mouse. The game builds the eye from it this frame, so there's no easing
            // delay. The angle is held while the mouse is in charge; the right stick (or the game moving the angle
            // itself, e.g. a camera mode change) hands control back until the mouse moves again.
            {
                const uint32_t ctl = ctx.r[3];
                // CAFE_INPUT_DEBUG: every 2 s, how much up/down mouse movement arrived and what happened to it
                static const bool s_dbg = getenv("CAFE_INPUT_DEBUG") != nullptr;
                static thread_local float s_dbgDy = 0;
                static thread_local auto s_dbgAt = std::chrono::steady_clock::now();
                if (s_dbg) {
                    s_dbgDy += dy;
                    if (std::chrono::steady_clock::now() - s_dbgAt > std::chrono::seconds(2)) {
                        s_dbgAt = std::chrono::steady_clock::now();
                        if (s_dbgDy != 0)
                            cafe::log(cafe::Log::Info, "mouse look: up/down %.0f counts in 2 s, camera %08X %s, angle %.1f, held %d",
                                      s_dbgDy, ctl, looksLikeOrbitController(base, ctl) ? "ok" : "NOT RECOGNISED",
                                      looksLikeOrbitController(base, ctl) ? rdf(base, ctl + 13800) : 0.0f, g_pitchValid.load() ? 1 : 0);
                        s_dbgDy = 0;
                    }
                }
                if (ctl != g_fallbackCtl) { g_fallbackCtl = ctl; g_pitchFights = 0; g_pitchStickFallback = false; }
                if (g_pitchStickFallback.load() && looksLikeOrbitController(base, ctl)) {
                    float deg = dy * cafe::mouseDegreesPerCount(s_mouse);
                    if (s_mouse.invertY) deg = -deg;
                    g_pitchStickDeg = g_pitchStickDeg.load() + deg;   // VPADRead turns it into right-stick up/down
                    g_pitchValid = false;
                } else if (looksLikeOrbitController(base, ctl)) {
                    const float game = rdf(base, ctl + 13800);
                    float deg = dy * cafe::mouseDegreesPerCount(s_mouse);    // mouse down = eye up = look down
                    if (s_mouse.invertY) deg = -deg;
                    bool valid = g_pitchValid.load();
                    if (valid && std::fabs(game - g_pitchGame.load()) > 4.0f) {   // the game moved it
                        valid = false;
                        if (deg != 0.0f && ++g_pitchFights >= 8) {
                            g_pitchStickFallback = true;
                            cafe::log(cafe::Log::Info, "mouse look: camera %08X keeps setting its own up/down angle (%.1f); using the right stick for up/down", ctl, game);
                        }
                    } else if (valid) {
                        g_pitchFights = 0;
                    }
                    if (valid || deg != 0.0f) {
                        float target = (valid ? g_pitchTarget.load() : game) + deg;
                        target = std::fmin(std::fmax(target, -70.0f), 80.0f);
                        wrf(base, ctl + 13800, target);
                        g_pitchTarget = target;
                        g_pitchGame = target;   // what the game should still hold next frame
                        g_pitchValid = true;
                    }
                } else {
                    g_pitchValid = false;
                }
            }
        }
        g_mouseOn = s_mouse.enabled;
    }
    // up/down mouse look is switched off until the game's own elevation value is located (see the pitch probe):
    // moving the eye and rebuilding the facing matrix fought the game's camera state (spin, then snap back)
    (void)&cameraApplyPitch;
    g_pitch.pendingDeg = 0;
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
