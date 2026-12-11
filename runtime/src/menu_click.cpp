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
#include <vector>

namespace cafe {
namespace {
constexpr uint32_t kHighlight = 0x435797B0;
constexpr float kX0 = -521.0f, kY0 = 142.0f, kSlot = 98.0f;   // top-left slot centre, slot spacing (layout y points up)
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

bool menuOnSystemTab();
namespace {
// System tab: the selected option's number is a byte (0 = first option) whose address changes between runs, so
// it is found again each run: when an up/down move is made on the System tab, bytes in the likely heap areas are
// compared before and after; the one that moved by exactly one in the right direction every time is it.
uint32_t kSystemOption = 0;
struct OptionSearch {
    std::vector<uint32_t> cands;      // addresses still possible
    std::vector<uint8_t> before;      // their values when the move started
    int dir = 0;                      // +1 down, -1 up
    std::chrono::steady_clock::time_point at{};
    int moves = 0;
} g_opt;
const uint32_t kOptRegions[][2] = {{0x12000000, 0x14000000}, {0x38000000, 0x3A000000}};

void optionMoveStart(int dir) {
    if (kSystemOption) return;
    if (g_opt.cands.empty()) {
        // first move: copy the whole search area (64 MB) instead of listing every byte
        g_opt.before.clear();
        for (auto& r : kOptRegions) g_opt.before.insert(g_opt.before.end(), gptr(r[0]), gptr(r[0]) + (r[1] - r[0]));
    } else {
        g_opt.before.resize(g_opt.cands.size());
        for (size_t i = 0; i < g_opt.cands.size(); i++) g_opt.before[i] = *gptr(g_opt.cands[i]);
    }
    g_opt.dir = dir;
    g_opt.at = std::chrono::steady_clock::now();
}
void optionMoveCheck() {
    if (kSystemOption || !g_opt.dir) return;
    if (std::chrono::steady_clock::now() - g_opt.at < std::chrono::milliseconds(250)) return;
    std::vector<uint32_t> keep;
    if (g_opt.cands.empty()) {
        size_t k = 0;
        for (auto& r : kOptRegions)
            for (uint32_t a = r[0]; a < r[1]; a++, k++)
                if (g_opt.before[k] < 20 && int(*gptr(a)) == int(g_opt.before[k]) + g_opt.dir) keep.push_back(a);
    } else {
        for (size_t i = 0; i < g_opt.cands.size(); i++)
            if (int(*gptr(g_opt.cands[i])) == int(g_opt.before[i]) + g_opt.dir) keep.push_back(g_opt.cands[i]);
    }
    g_opt.before.clear();
    g_opt.before.shrink_to_fit();
    g_opt.cands.swap(keep);
    g_opt.dir = 0;
    g_opt.moves++;
    log(Log::Info, "system pointer: %zu option candidates after %d moves", g_opt.cands.size(), g_opt.moves);
    if (g_opt.cands.size() == 1 || (g_opt.moves >= 4 && !g_opt.cands.empty())) {
        kSystemOption = g_opt.cands.front();
        log(Log::Info, "system pointer: option number at %08X", kSystemOption);
    }
    if (g_opt.cands.empty()) g_opt.moves = 0;   // start over with the next move
}
int g_sysTarget = -1;
bool g_sysFirstDone = false;
float g_sysFirstY = 0;
int g_sysFirstIdx = 0;

// called with g_mutex held
void systemTabPointer(bool hasPos, float my, bool leftClick) {
    if (!kSystemOption) {
        if (leftClick) g_steps.push_back({0, 0, kA});
        return;   // still learning where the option number is: move up/down with the keys or stick once or twice
    }
    const int cur = *gptr(kSystemOption);
    if (cur > 20) return;   // not the option number this run
    UserSettings s = settingsGet();
    if (!s.mouse.sysCalibrated) {
        if (!leftClick || !hasPos) return;
        if (!g_sysFirstDone) {
            g_sysFirstDone = true; g_sysFirstY = my; g_sysFirstIdx = cur;
            log(Log::Info, "system pointer: first calibration click (option %d); move to another option and click it", cur);
        } else if (cur != g_sysFirstIdx) {
            s.mouse.sysSpacing = (my - g_sysFirstY) / float(cur - g_sysFirstIdx);
            s.mouse.sysOriginY = g_sysFirstY - g_sysFirstIdx * s.mouse.sysSpacing;
            s.mouse.sysCalibrated = std::fabs(s.mouse.sysSpacing) > 5.0f;
            g_sysFirstDone = false;
            settingsSet(s);
            log(Log::Info, "system pointer: calibrated (option 0 at y %.1f, %.1f apart)", s.mouse.sysOriginY, s.mouse.sysSpacing);
        }
        return;
    }
    if (leftClick) { g_steps.push_back({0, 0, kA}); return; }
    if (!hasPos || !g_steps.empty()) return;
    const int tgt = std::clamp(int(std::lround((my - s.mouse.sysOriginY) / s.mouse.sysSpacing)), 0, 20);
    if (tgt == g_sysTarget) return;
    g_sysTarget = tgt;
    const int d = tgt - cur;
    for (int i = 0; i < std::abs(d); i++) g_steps.push_back({0, d > 0 ? -1.0f : 1.0f, 0});
}

int g_targetCol = -9999, g_targetRow = -9999;   // slot the mouse was last over (rows counted from the layout origin)
} // namespace

// Every pad sample while the pointer key is held: when the mouse moves onto another slot, the highlight is moved
// there; a left click presses A, a right click B. mx, my: the mouse in 1280x720 picture coordinates.
void menuPointer(bool held, bool hasPos, float mx, float my, bool leftClick, bool rightClick) {
    std::lock_guard lk(g_mutex);
    if (!held) { g_targetCol = g_targetRow = -9999; g_sysTarget = -1; return; }
    {   // diagnostics: log the highlight x/y and the item index whenever they change while the pointer is held
        static float s_lx = NAN, s_ly = NAN;
        static uint32_t s_li = 0xFFFFFFFF;
        float rx = rdf(kHighlight), ry = rdf(kHighlight + 4);
        uint32_t ri; memcpy(&ri, gptr(0x439A42E0), 4); ri = __builtin_bswap32(ri);
        if (rx != s_lx || ry != s_ly || ri != s_li) {
            log(Log::Info, "inventory pointer: highlight x %.1f y %.1f, item index %u, mouse %.0f,%.0f", rx, ry, ri, mx, my);
            s_lx = rx; s_ly = ry; s_li = ri;
        }
    }
    if (rightClick) { g_steps.push_back({0, 0, kB}); return; }
    float x, y;
    const bool ok = highlight(x, y);
    if (menuOnSystemTab()) { systemTabPointer(hasPos, my, leftClick); return; }
    if (leftClick) {
        UserSettings s = settingsGet();
        if (ok && hasPos && !s.mouse.invCalibrated) {
            s.mouse.invCalibrated = true;
            s.mouse.invCalX = mx - x;
            s.mouse.invCalY = my + y;   // screen y points down, layout y up
            settingsSet(s);
            log(Log::Info, "inventory pointer: calibrated (layout origin at %.1f, %.1f); the highlight now follows the mouse", s.mouse.invCalX, s.mouse.invCalY);
            return;
        }
        g_steps.push_back({0, 0, kA});
        return;
    }
    if (!ok || !hasPos || !g_steps.empty() || menuState() > 1 || menuOnSystemTab()) return;   // other screens: no grid
    const UserSettings s = settingsGet();
    if (!s.mouse.invCalibrated) return;
    const float tx = mx - s.mouse.invCalX, ty = s.mouse.invCalY - my;   // mouse in layout coordinates
    const int tgtCol = std::clamp(int(std::lround((tx - kX0) / kSlot)), 0, kColumns - 1);
    const int tgtRow = int(std::lround((kY0 - ty) / kSlot));   // rows count downward
    if (tgtCol == g_targetCol && tgtRow == g_targetRow) return;    // only when the mouse goes onto another slot
    g_targetCol = tgtCol; g_targetRow = tgtRow;
    const int curCol = int(std::lround((x - kX0) / kSlot));
    const int curRow = int(std::lround((kY0 - y) / kSlot));
    const int dCol = tgtCol - curCol, dRow = tgtRow - curRow;
    for (int i = 0; i < std::abs(dCol); i++) g_steps.push_back({dCol > 0 ? 1.0f : -1.0f, 0, 0});
    for (int i = 0; i < std::abs(dRow); i++) g_steps.push_back({0, dRow > 0 ? -1.0f : 1.0f, 0});   // stick up = row up
    if (dCol || dRow) log(Log::Info, "inventory pointer: highlight %d,%d -> %d,%d", curCol, curRow, tgtCol, tgtRow);
}

// called for every pad sample: applies the queued flicks (60 ms held, 60 ms released each)
void menuClickApply(PadState& p) {
    std::lock_guard lk(g_mutex);
    // learn the System option number from up/down moves (the player's or ours)
    if (menuIsOpen() && menuOnSystemTab() && !kSystemOption) {
        optionMoveCheck();
        static int s_dir = 0;
        float ly = p.ly;
        if (!g_steps.empty() && g_stepDown) ly = g_steps.front().ly != 0 ? g_steps.front().ly : ly;
        const uint32_t dpad = p.buttons & 0x0300;   // D-pad up 0x200 / down 0x100
        int dir = ly > 0.5f || dpad == 0x200 ? -1 : (ly < -0.5f || dpad == 0x100 ? 1 : 0);
        if (dir != 0 && s_dir == 0 && !g_opt.dir) optionMoveStart(dir);
        s_dir = dir;
    }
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

// The pause menu's open flag: a word in the game's static data (so its address never changes), 0 while playing and
// 1 with the inventory open (found with CAFE_STICK_PROBE=menu).
uint32_t menuState() {
    uint32_t v; memcpy(&v, gptr(0x1046F57C), 4);
    v = __builtin_bswap32(v);
    static uint32_t s_last = 0xFFFFFFFF;
    if (v != s_last) { log(Log::Info, "menu state %u", v); s_last = v; }   // to learn the values of other screens
    return v;
}
bool menuIsOpen() { return menuState() != 0; }
// System tab of the inventory screen: a byte in the game's static data, 1 on the System tab, 0 on the item tabs
// (found with the tab probe: weapons 0 / System 1 at 104726C2, and the reverse at 1046F589)
bool menuOnSystemTab() { return *gptr(0x104726C2) == 1 && *gptr(0x1046F589) == 0; }

} // namespace cafe
