// Inventory slot probe (CAFE_STICK_PROBE=invslot): finds where the game keeps the selected inventory slot.
// With the inventory open on a full page (e.g. weapons), press F7 four times:
//   1. on the first slot (top left)   2. one slot to the right   3. one more to the right   4. one row down
// After the 4th press, values that went i, i+1, i+2, i+2+columns are listed (32-, 16- and 8-bit).
#include "runtime.h"
#include <cstdint>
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

template <typename T> void search(const char* kind, int& shown) {
    const size_t n = g_snap[0].size();
    for (size_t o = 0; o + sizeof(T) <= n && shown < 80; o += sizeof(T)) {
        T a = be<T>(&g_snap[0][o]), b = be<T>(&g_snap[1][o]), c = be<T>(&g_snap[2][o]), d = be<T>(&g_snap[3][o]);
        if (a > 64 || b != T(a + 1) || c != T(a + 2)) continue;
        int cols = int(d) - int(c);
        if (cols < 3 || cols > 12) continue;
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
    for (auto& s : g_snap) { s.clear(); s.shrink_to_fit(); }
}

} // namespace cafe
