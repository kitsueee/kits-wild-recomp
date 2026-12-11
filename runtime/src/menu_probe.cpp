// Inventory slot probe (CAFE_STICK_PROBE=invslot): finds where the game keeps the selected inventory slot.
// With the inventory open on a full page (e.g. weapons), press F7 four times:
//   1. on the first slot (top left)   2. one slot to the right   3. one more to the right   4. one row down
// After the 4th press, values that went i, i+1, i+2, i+2+columns are listed (32-, 16- and 8-bit).
#include "runtime.h"
#include <cstdint>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <algorithm>
#include <cstring>
#include <vector>

namespace cafe {
namespace {
constexpr uint32_t kStart = 0x10000000, kEnd = 0x50000000;   // MEM2
std::vector<uint8_t> g_snap[4];
int g_step = 0;

void snapshot(std::vector<uint8_t>& v) {
    v.resize(kEnd - kStart);
    memcpy(v.data(), gptr(kStart), v.size());
}

template <typename T> T be(const uint8_t* p) {
    T v = 0;
    for (size_t i = 0; i < sizeof(T); i++) v = T((v << 8) | p[i]);
    return v;
}

std::vector<uint32_t> g_rowOf5;   // candidates whose row length was 5 (the inventory grid)

template <typename T> void search(const char* kind, int& shown) {
    const size_t n = g_snap[0].size();
    for (size_t o = 0; o + sizeof(T) <= n && shown < 80; o += sizeof(T)) {
        T a = be<T>(&g_snap[0][o]), b = be<T>(&g_snap[1][o]), c = be<T>(&g_snap[2][o]), d = be<T>(&g_snap[3][o]);
        if (a > 64 || b != T(a + 1) || c != T(a + 2)) continue;
        int cols = int(d) - int(c);
        if (cols < 3 || cols > 12) continue;
        if (cols == 5 && g_rowOf5.size() < 4) g_rowOf5.push_back(uint32_t(kStart + o));
        log(Log::Info, "inventory slot: %s at %08X  %u -> %u -> %u -> %u  (row of %d)", kind, uint32_t(kStart + o),
            unsigned(a), unsigned(b), unsigned(c), unsigned(d), cols);
        shown++;
    }
}
} // namespace

void inventorySlotProbeStep() {
    if (g_step >= 4) g_step = 0;
    snapshot(g_snap[g_step]);
    static const char* what[] = {"first slot", "one right", "two right", "one row down"};
    log(Log::Info, "inventory slot: snapshot %d (%s) taken", g_step + 1, what[g_step]);
    if (++g_step < 4) return;
    int shown = 0;
    search<uint32_t>("u32", shown);
    search<uint16_t>("u16", shown);
    search<uint8_t>("u8", shown);
    log(Log::Info, "inventory slot: %d candidates listed", shown);
    // the highlight's position on screen (floats): x steps evenly right twice then stays (row down keeps the
    // column); y stays for the two right steps, then moves on the row down
    std::vector<uint32_t> xs, ys, idx;
    {
        const size_t n = g_snap[0].size();
        auto fl = [](const uint8_t* p) { uint32_t u = be<uint32_t>(p); float f; memcpy(&f, &u, 4); return f; };
        for (size_t o = 0; o + 4 <= n; o += 4) {
            float a = fl(&g_snap[0][o]), b = fl(&g_snap[1][o]), c = fl(&g_snap[2][o]), d = fl(&g_snap[3][o]);
            if (!(std::fabs(a) < 4000.0f && std::fabs(d) < 4000.0f)) continue;
            float s1 = b - a, s2 = c - b;
            if (std::fabs(s1) > 20.0f && std::fabs(s1) < 400.0f && std::fabs(s1 - s2) < 0.5f && std::fabs(d - c) < 0.5f) {
                if (xs.size() < 8) { log(Log::Info, "inventory x: %08X  %.1f %.1f %.1f %.1f", uint32_t(kStart + o), a, b, c, d); xs.push_back(uint32_t(kStart + o)); }
            } else if (a != 0.0f && std::fabs(b - a) < 0.01f && std::fabs(c - b) < 0.01f && std::fabs(d - c) > 30.0f && std::fabs(d - c) < 250.0f) {
                if (ys.size() < 24) { log(Log::Info, "inventory y: %08X  %.1f %.1f %.1f %.1f", uint32_t(kStart + o), a, b, c, d); ys.push_back(uint32_t(kStart + o)); }
            }
            uint32_t ua = be<uint32_t>(&g_snap[0][o]), ub = be<uint32_t>(&g_snap[1][o]), uc = be<uint32_t>(&g_snap[2][o]);
            if (ua < 400 && ub == ua + 1 && uc == ua + 2 && idx.size() < 8) idx.push_back(uint32_t(kStart + o));
        }
        log(Log::Info, "inventory highlight: %zu x and %zu y candidates", xs.size(), ys.size());
    }
    // a lasting way to find them: the cursor function (02FF7590) keeps the item index at object+7040, so look for
    // pointers from that object (one and two levels) to near the x/y candidates
    {
        auto rd = [](uint32_t a) { return be<uint32_t>(gptr(a)); };
        auto inMem = [](uint32_t a) { return a >= kStart && a < kEnd - 4; };
        std::vector<uint32_t> targets = xs;
        targets.insert(targets.end(), ys.begin(), ys.end());
        int found = 0;
        for (uint32_t ia : idx) {
            uint32_t obj = ia - 7040;
            for (uint32_t off = 0; off < 0x2000 && found < 40; off += 4) {
                uint32_t p1 = rd(obj + off);
                if (!inMem(p1)) continue;
                for (uint32_t t : targets)
                    if (t >= p1 && t - p1 < 0x2000) { log(Log::Info, "inventory path: [obj %08X + %u] + %u = %08X", obj, off, t - p1, t); found++; }
                for (uint32_t off2 = 0; off2 < 0x400 && found < 40; off2 += 4) {
                    if (!inMem(p1 + off2)) break;
                    uint32_t p2 = rd(p1 + off2);
                    if (!inMem(p2)) continue;
                    for (uint32_t t : targets)
                        if (t >= p2 && t - p2 < 0x1000) { log(Log::Info, "inventory path: [[obj %08X + %u] + %u] + %u = %08X", obj, off, off2, t - p2, t); found++; }
                }
            }
        }
        log(Log::Info, "inventory path: %d paths from %zu index candidates", found, idx.size());
    }
    // live readout for 10 s while the cursor is moved around: which x/y follow it everywhere
    {
        // the x values that stepped by a slot width (about 98) and the float right after each (likely its y)
        std::vector<uint32_t> live;
        for (uint32_t x : xs) { live.push_back(x); live.push_back(x + 4); if (live.size() >= 16) break; }
        if (!xs.empty()) {
            std::vector<uint32_t> w(xs.begin(), xs.begin() + std::min<size_t>(xs.size(), 6));
            watchStart(w, 10);   // name the code that moves the highlight
        }
        std::thread([live] {
            using namespace std::chrono_literals;
            auto fl = [](uint32_t a) { uint32_t u = be<uint32_t>(gptr(a)); float f; memcpy(&f, &u, 4); return f; };
            std::vector<float> last(live.size(), NAN);
            for (int t = 0; t < 50; t++) {
                std::string line;
                bool changed = false;
                for (size_t k = 0; k < live.size(); k++) {
                    float v = fl(live[k]);
                    if (v != last[k]) changed = true;
                    last[k] = v;
                    char b[32]; snprintf(b, sizeof b, " %.0f", v); line += b;
                }
                if (changed) log(Log::Info, "inventory live %4.1fs:%s", t * 0.2, line.c_str());
                std::this_thread::sleep_for(200ms);
            }
        }).detach();
    }
    for (auto& s : g_snap) { s.clear(); s.shrink_to_fit(); }
    // the address changes between runs, so name the code that writes it: watch the row-of-5 candidates while the
    // cursor is moved around for the next 6 seconds
    if (!g_rowOf5.empty()) {
        log(Log::Info, "inventory slot: move the cursor around for 10 s now");
    }
    g_rowOf5.clear();
}

// Menu probe (CAFE_STICK_PROBE=menu), F7 seven times:
//   1 weapons tab  2 System tab  3 weapons tab  4 System tab   -> the inventory's current tab
//   5 System tab, first option  6 second option  7 third option     -> the System list's highlight position
void menuProbeStep() {
    static std::vector<uint8_t> snap[7];
    static int step = 0;
    if (step >= 7) step = 0;
    static const char* what[] = {"weapons tab", "System tab", "weapons tab", "System tab",
                                 "System: first option", "System: second option", "System: third option"};
    snapshot(snap[step]);
    log(Log::Info, "menu probe: snapshot %d (%s) taken", step + 1, what[step]);
    step++;
    const size_t n = kEnd - kStart;
    if (step == 4) {
        int shown = 0;
        for (size_t o = 0; o + 4 <= n && shown < 60; o += 4) {
            uint32_t a = be<uint32_t>(&snap[0][o]), b = be<uint32_t>(&snap[1][o]), c = be<uint32_t>(&snap[2][o]), d = be<uint32_t>(&snap[3][o]);
            if (a == b || a != c || b != d) continue;
            if (!(a <= 16 && b <= 16 && o < 0x01000000)) continue;   // small values in the game's static data
            log(Log::Info, "menu tab: %08X  weapons %u System %u", uint32_t(kStart + o), a, b);
            shown++;
        }
        // byte flags too, but only in the game's static data (lasting addresses)
        for (size_t o = 0; o < 0x01000000 && shown < 120; o++) {
            uint8_t a = snap[0][o], b = snap[1][o], c = snap[2][o], d = snap[3][o];
            if (a == b || a != c || b != d || a > 16 || b > 16) continue;
            log(Log::Info, "menu tab: u8 %08X  weapons %u System %u", uint32_t(kStart + o), a, b);
            shown++;
        }
        log(Log::Info, "menu probe: %d tab candidates; stay on the System tab, first option, and press F7", shown);
        for (int k = 0; k < 4; k++) { snap[k].clear(); snap[k].shrink_to_fit(); }
    }
    if (step == 7) {
        auto fl = [](const uint8_t* p) { uint32_t u = be<uint32_t>(p); float f; memcpy(&f, &u, 4); return f; };
        std::vector<uint32_t> ys;
        for (size_t o = 4; o + 4 <= n; o += 4) {
            float a = fl(&snap[4][o]), b = fl(&snap[5][o]), c = fl(&snap[6][o]);
            float xa = fl(&snap[4][o - 4]), xc = fl(&snap[6][o - 4]);
            float s1 = b - a, s2 = c - b;
            if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c) || !std::isfinite(xa) || !std::isfinite(xc)) continue;
            if (!(std::fabs(a) < 2000.0f) || std::fabs(s1) < 15.0f || std::fabs(s1) > 300.0f || std::fabs(s1 - s2) > 0.5f) continue;
            if (std::fabs(xa - xc) > 0.5f || !(std::fabs(xa) < 2000.0f)) continue;   // the float before it (x) stays
            if (ys.size() < 30) {
                log(Log::Info, "system list: y at %08X  %.1f %.1f %.1f  (x %.1f)", uint32_t(kStart + o), a, b, c, xa);
                ys.push_back(uint32_t(kStart + o));
            }
        }
        log(Log::Info, "system list: %zu candidates; move up and down the options for 8 s", ys.size());
        for (int k = 4; k < 7; k++) { snap[k].clear(); snap[k].shrink_to_fit(); }
        std::thread([ys] {
            using namespace std::chrono_literals;
            auto rf = [](uint32_t a) { uint32_t u = be<uint32_t>(gptr(a)); float f; memcpy(&f, &u, 4); return f; };
            std::vector<float> last(ys.size(), NAN);
            for (int t = 0; t < 40; t++) {
                std::string line;
                bool changed = false;
                for (size_t k = 0; k < ys.size() && k < 12; k++) {
                    float v = rf(ys[k]);
                    if (v != last[k]) changed = true;
                    last[k] = v;
                    char b[24]; snprintf(b, sizeof b, " %.0f", v); line += b;
                }
                if (changed) log(Log::Info, "system live %4.1fs:%s", t * 0.2, line.c_str());
                std::this_thread::sleep_for(200ms);
            }
        }).detach();
    }
}

// System tab list probe (CAFE_STICK_PROBE=syslist): F7 on the first, second and third option of the System tab.
void systemListProbeStep() {
    static std::vector<uint8_t> snap[3];
    static int step = 0;
    if (step >= 3) step = 0;
    snapshot(snap[step]);
    log(Log::Info, "system list: snapshot %d taken", step + 1);
    if (++step < 3) return;
    const size_t n = kEnd - kStart;
    auto fl = [](const uint8_t* p) { uint32_t u = be<uint32_t>(p); float f; memcpy(&f, &u, 4); return f; };
    std::vector<uint32_t> ys;
    for (size_t o = 4; o + 4 <= n; o += 4) {
        float a = fl(&snap[0][o]), b = fl(&snap[1][o]), c = fl(&snap[2][o]);
        float xa = fl(&snap[0][o - 4]), xc = fl(&snap[2][o - 4]);
        float s1 = b - a, s2 = c - b;
        if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c) || !std::isfinite(xa) || !std::isfinite(xc)) continue;
        if (!(std::fabs(a) < 2000.0f) || std::fabs(s1) < 15.0f || std::fabs(s1) > 300.0f || std::fabs(s1 - s2) > 0.5f) continue;
        if (std::fabs(xa - xc) > 0.5f || !(std::fabs(xa) < 2000.0f)) continue;
        if (ys.size() < 30) {
            log(Log::Info, "system list: y at %08X  %.1f %.1f %.1f  (x %.1f)", uint32_t(kStart + o), a, b, c, xa);
            ys.push_back(uint32_t(kStart + o));
        }
    }
    // the selected option as a number (0, 1, 2 ...): the list may not move a highlight at all
    {
        int shown = 0;
        for (size_t o = 0; o < n && shown < 60; o++) {   // bytes
            uint8_t a = snap[0][o], b = snap[1][o], c = snap[2][o];
            if (a > 30 || b != a + 1 || c != a + 2) continue;
            if (o >= 0x01000000 && shown >= 30) continue;   // prefer the game's static data
            log(Log::Info, "system option: u8 %08X  %u %u %u", uint32_t(kStart + o), a, b, c);
            shown++;
        }
        for (size_t o = 0; o + 4 <= n && shown < 90; o += 4) {
            uint32_t a = be<uint32_t>(&snap[0][o]), b = be<uint32_t>(&snap[1][o]), c = be<uint32_t>(&snap[2][o]);
            if (a > 30 || b != a + 1 || c != a + 2) continue;
            log(Log::Info, "system option: u32 %08X  %u %u %u", uint32_t(kStart + o), a, b, c);
            shown++;
        }
    }
    for (auto& v : snap) { v.clear(); v.shrink_to_fit(); }
    log(Log::Info, "system list: %zu candidates; move up and down the options for 8 s", ys.size());
    std::thread([ys] {
        using namespace std::chrono_literals;
        auto rf = [](uint32_t a) { uint32_t u = be<uint32_t>(gptr(a)); float f; memcpy(&f, &u, 4); return f; };
        std::vector<float> last(ys.size(), NAN);
        for (int t = 0; t < 40; t++) {
            std::string line;
            bool changed = false;
            for (size_t k = 0; k < ys.size() && k < 12; k++) {
                float v = rf(ys[k]);
                if (v != last[k]) changed = true;
                last[k] = v;
                char b[24]; snprintf(b, sizeof b, " %.0f", v); line += b;
            }
            if (changed) log(Log::Info, "system live %4.1fs:%s", t * 0.2, line.c_str());
            std::this_thread::sleep_for(200ms);
        }
    }).detach();
}

// System option check (CAFE_STICK_PROBE=sysopt, F7 once on the System tab): live readout for 10 s of the bytes
// that counted 0, 1, 2 in the syslist run, to see which follow the selected option up and down.
void systemOptionLive() {
    static const uint32_t cand[] = {0x12B99BDE, 0x12B99C5E, 0x12B99C6A, 0x38E7E3C1, 0x39069E46, 0x39069EC6, 0x3906E7AA,
        0x3906EEB6, 0x3906EFD2, 0x3906F671, 0x3906F676, 0x39070B9F, 0x39071DB7, 0x39076313, 0x39076483, 0x390765F3,
        0x39076763, 0x390768D3};
    log(Log::Info, "system option live: move up and down the System options for 10 s");
    std::thread([] {
        using namespace std::chrono_literals;
        std::string last;
        for (int t = 0; t < 50; t++) {
            std::string line;
            for (uint32_t a : cand) { char b[8]; snprintf(b, sizeof b, " %u", *gptr(a)); line += b; }
            if (line != last) log(Log::Info, "system option live %4.1fs:%s", t * 0.2, line.c_str());
            last = line;
            std::this_thread::sleep_for(200ms);
        }
    }).detach();
}

// Highlight writer probe (CAFE_STICK_PROBE=invwatch, F7 once with the inventory open): the last two runs had the
// highlight x/y at 435797B0/435797B4 (x -521..-129 in steps of 98, y 44, 142, ...). Check that, then watch it for
// 10 s while the cursor moves to name the code that moves the highlight.
void inventoryHighlightWatch() {
    auto fl = [](uint32_t a) { uint32_t u = be<uint32_t>(gptr(a)); float f; memcpy(&f, &u, 4); return f; };
    const uint32_t a = 0x435797B0;
    float x = fl(a), y = fl(a + 4);
    bool plausible = x >= -530 && x <= 400 && std::fabs(std::fmod(x + 521.0f, 98.0f)) < 1.0f;
    log(Log::Info, "inventory watch: x %.1f y %.1f at %08X (%s); move the cursor around for 10 s", x, y, a,
        plausible ? "looks like the highlight" : "NOT the highlight this time");
    if (plausible) watchStart({a, a + 4}, 10);
}

// Slot test (CAFE_STICK_PROBE=invtest): the first probe found a byte at 390A5F41 that counted 0,1,2 then +5 for a row
// (5 columns). Each F7 logs it; every second F7 also writes it (+1, wrapping in the row) to see if the highlight follows.
void inventorySlotTestStep() {
    static int n = 0;
    const uint32_t a = 0x390A5F41;
    uint8_t* p = gptr(a);
    log(Log::Info, "inventory test: F7 #%d  byte %08X = %u  (bytes around: %02X %02X %02X [%02X] %02X %02X %02X)", n + 1, a, p[0],
        p[-3], p[-2], p[-1], p[0], p[1], p[2], p[3]);
    if (n % 2 == 1) {
        uint8_t v = uint8_t((p[0] / 5) * 5 + (p[0] % 5 + 1) % 5);
        p[0] = v;
        log(Log::Info, "inventory test: wrote %u (one slot right, same row)", v);
    }
    n++;
}

} // namespace cafe
