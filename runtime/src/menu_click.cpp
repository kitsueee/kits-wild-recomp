// Inventory pointer. Hold the pointer key (Left Alt): the highlight follows the slot under the mouse (the runtime
// flicks the left stick toward it slot by slot); left click presses A, right click presses B.
//
// The highlight's position is a pair of floats in the inventory layout (x -521, -423, ... -129 across the 5 columns,
// y 44, 142, ... down the rows; 98 units per slot), found with the invslot/invwatch probes at 435797B0. It has been
// at the same address on every run so far; each click checks that the values still look like the grid before using
// them. The layout's origin on screen is calibrated once: the first click goes on the highlighted slot.
#include "runtime.h"
#include "settings.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <deque>
#include <mutex>

namespace cafe {
namespace {
constexpr uint32_t kHighlight = 0x435797B0;
constexpr float kX0 = -521.0f, kSlot = 98.0f;
constexpr int kColumns = 5;

enum : uint32_t { kA = 0x8000, kB = 0x4000 };
struct Step { float lx, ly; uint32_t buttons; };
std::mutex g_mutex;
std::deque<Step> g_steps;
std::chrono::steady_clock::time_point g_stepStart{};
bool g_stepDown = false;

float rdf(uint32_t a) { uint32_t u; memcpy(&u, gptr(a), 4); u = __builtin_bswap32(u); float f; memcpy(&f, &u, 4); return f; }

bool highlight(float& x, float& y) {
    x = rdf(kHighlight); y = rdf(kHighlight + 4);
    if (!std::isfinite(x) || !std::isfinite(y) || x < kX0 - 1 || x > kX0 + kSlot * (kColumns - 1) + 1 || std::fabs(y) > 2000) return false;
    float col = (x - kX0) / kSlot;
    return std::fabs(col - std::round(col)) < 0.05f;   // only between slots while it slides; then retry later
}
} // namespace

namespace {
bool g_hoverPaused = false;        // a move went nowhere (a popup has the cursor): wait until B or Alt is released
int g_sentCol = -1, g_sentRow = 0; // where the last batch was heading
float g_sentFromX = 0, g_sentFromY = 0;
bool g_batchActive = false;
} // namespace

// Every pad sample while the pointer key is held: the highlight follows the slot under the mouse (hover); a left
// click presses A there, a right click presses B. mx, my: the mouse in 1280x720 picture coordinates.
void menuPointer(bool held, bool hasPos, float mx, float my, bool leftClick, bool rightClick) {
    std::lock_guard lk(g_mutex);
    if (!held) { g_hoverPaused = false; return; }
    if (rightClick) { g_steps.push_back({0, 0, kB}); g_hoverPaused = false; return; }
    float x, y;
    const bool ok = highlight(x, y);
    if (leftClick && ok && !hasPos) return;
    if (leftClick && ok) {
        UserSettings s = settingsGet();
        if (!s.mouse.invCalibrated) {
            s.mouse.invCalibrated = true;
            s.mouse.invCalX = mx - x;
            s.mouse.invCalY = my - y;
            settingsSet(s);
            log(Log::Info, "inventory pointer: calibrated (layout origin at %.1f, %.1f); the highlight now follows the mouse", s.mouse.invCalX, s.mouse.invCalY);
            return;
        }
        g_steps.push_back({0, 0, kA});   // after any moves still queued
        return;
    }
    if (leftClick && !ok) {
        // not on the grid (a popup or another screen): a click is just A
        g_steps.push_back({0, 0, kA});
        return;
    }
    if (!ok || !hasPos || g_hoverPaused || !g_steps.empty()) return;
    const UserSettings s = settingsGet();
    if (!s.mouse.invCalibrated) return;
    // a finished batch that didn't move the highlight at all: something else has the stick (item popup)
    if (g_batchActive) {
        g_batchActive = false;
        if (std::fabs(x - g_sentFromX) < 0.5f && std::fabs(y - g_sentFromY) < 0.5f) {
            g_hoverPaused = true;
            log(Log::Info, "inventory pointer: the highlight didn't move (a popup is open?); right click or let go of the pointer key to resume");
            return;
        }
    }
    const float tx = mx - s.mouse.invCalX, ty = my - s.mouse.invCalY;
    int curCol = int(std::lround((x - kX0) / kSlot));
    int tgtCol = std::clamp(int(std::lround((tx - kX0) / kSlot)), 0, kColumns - 1);
    int dCol = tgtCol - curCol;
    float rowF = (ty - y) / kSlot;
    if (std::fabs(rowF) < 0.6f) rowF = 0;   // a little slack so the edge between rows doesn't flicker
    int dRow = int(std::lround(rowF));
    if (dCol == 0 && dRow == 0) return;
    for (int i = 0; i < std::abs(dCol); i++) g_steps.push_back({dCol > 0 ? 1.0f : -1.0f, 0, 0});
    for (int i = 0; i < std::abs(dRow); i++) g_steps.push_back({0, dRow > 0 ? -1.0f : 1.0f, 0});   // stick up = row up
    g_batchActive = true;
    g_sentFromX = x; g_sentFromY = y;
    (void)g_sentCol; (void)g_sentRow;
}

// called for every pad sample: applies the queued flicks (60 ms held, 60 ms released each)
void menuClickApply(PadState& p) {
    std::lock_guard lk(g_mutex);
    if (g_steps.empty()) return;
    auto now = std::chrono::steady_clock::now();
    if (g_stepStart.time_since_epoch().count() == 0) { g_stepStart = now; g_stepDown = true; }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_stepStart).count();
    if (g_stepDown && ms >= 60) { g_stepDown = false; g_stepStart = now; ms = 0; }
    else if (!g_stepDown && ms >= 60) {
        g_steps.pop_front();
        g_stepStart = g_steps.empty() ? std::chrono::steady_clock::time_point{} : now;
        g_stepDown = !g_steps.empty();
        if (g_steps.empty()) return;
    }
    if (g_stepDown) {
        const Step& s = g_steps.front();
        if (s.lx != 0) p.lx = s.lx;
        if (s.ly != 0) p.ly = s.ly;
        p.buttons |= s.buttons;
    }
}

} // namespace cafe
