// Inventory slot probe (CAFE_STICK_PROBE=invslot): finds where the game keeps the selected inventory slot.
// With the inventory open on a full page (e.g. weapons), press F7 four times:
//   1. on the first slot (top left)   2. one slot to the right   3. one more to the right   4. one row down
// After the 4th press, values that went i, i+1, i+2, i+2+columns are listed (32-, 16- and 8-bit).
#include "runtime.h"
#include <cstdint>
#include <cmath>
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
    {
        std::vector<uint32_t> xs, ys;
        const size_t n = g_snap[0].size();
        auto fl = [](const uint8_t* p) { uint32_t u = be<uint32_t>(p); float f; memcpy(&f, &u, 4); return f; };
        for (size_t o = 0; o + 4 <= n; o += 4) {
            float a = fl(&g_snap[0][o]), b = fl(&g_snap[1][o]), c = fl(&g_snap[2][o]), d = fl(&g_snap[3][o]);
            if (!(std::fabs(a) < 4000.0f && std::fabs(d) < 4000.0f)) continue;
            float s1 = b - a, s2 = c - b;
            if (std::fabs(s1) > 20.0f && std::fabs(s1) < 400.0f && std::fabs(s1 - s2) < 0.5f && std::fabs(d - c) < 0.5f) {
                if (xs.size() < 40) { log(Log::Info, "inventory x: %08X  %.1f %.1f %.1f %.1f", uint32_t(kStart + o), a, b, c, d); xs.push_back(uint32_t(kStart + o)); }
            } else if (std::fabs(b - a) < 0.01f && std::fabs(c - b) < 0.01f && std::fabs(d - c) > 20.0f && std::fabs(d - c) < 400.0f) {
                if (ys.size() < 40) { log(Log::Info, "inventory y: %08X  %.1f %.1f %.1f %.1f", uint32_t(kStart + o), a, b, c, d); ys.push_back(uint32_t(kStart + o)); }
            }
        }
        log(Log::Info, "inventory highlight: %zu x and %zu y candidates", xs.size(), ys.size());
        // watch the first x candidates as well, to name the code that moves the highlight
        for (size_t k = 0; k < xs.size() && g_rowOf5.size() < 6; k++) g_rowOf5.push_back(xs[k]);
    }
    for (auto& s : g_snap) { s.clear(); s.shrink_to_fit(); }
    // the address changes between runs, so name the code that writes it: watch the row-of-5 candidates while the
    // cursor is moved around for the next 6 seconds
    if (!g_rowOf5.empty()) {
        log(Log::Info, "inventory slot: watching %zu candidate(s) for 6 s - move the cursor around now", g_rowOf5.size());
        watchStart(g_rowOf5, 6);
    }
    g_rowOf5.clear();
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
