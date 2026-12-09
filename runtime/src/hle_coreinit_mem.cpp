// coreinit memory: expanded heaps, frame heaps, allocators, default heap, memory bounds.
// Heap bookkeeping lives on the host; a heap handle is the guest address of its region,
// whose first HEAP_HEADER bytes are reserved like the real heap header.
#include "runtime.h"
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace cafe {
namespace {

constexpr uint32_t HEAP_HEADER = 0x80;
constexpr uint32_t MEM_ALLOCATOR_FUNCS_SIZE = 8;

struct Heap {
    enum Kind { Exp, Frm } kind;
    uint32_t start, end;                       // usable range (after header)
    std::map<uint32_t, uint32_t> freeBlocks;   // Exp: addr -> size
    std::unordered_map<uint32_t, uint32_t> used; // Exp: addr -> size (incl. leading pad)
    std::unordered_map<uint32_t, uint32_t> pad;  // Exp: addr -> bytes before addr belonging to block
    uint32_t head = 0, tail = 0;               // Frm: bump pointers
};

std::recursive_mutex g_heapMutex;
std::map<uint32_t, std::unique_ptr<Heap>> g_heaps;   // handle -> heap
uint32_t g_baseHeap[9] = {};                          // index = MEMBaseHeapType: 0 MEM1, 1 MEM2, 8 foreground bucket
uint32_t g_arenaStart = 0, g_arenaEnd = 0;

Heap* heapOf(uint32_t h) { auto it = g_heaps.find(h); return it == g_heaps.end() ? nullptr : it->second.get(); }

uint32_t createHeap(Heap::Kind k, uint32_t start, uint32_t size) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    uint32_t h = (start + 3) & ~3u;
    size -= h - start;
    if (size <= HEAP_HEADER + 16) return 0;
    auto heap = std::make_unique<Heap>();
    heap->kind = k;
    heap->start = h + HEAP_HEADER;
    heap->end = (h + size) & ~3u;
    if (k == Heap::Exp) heap->freeBlocks[heap->start] = heap->end - heap->start;
    heap->head = heap->start; heap->tail = heap->end;
    memset(gptr(h), 0, HEAP_HEADER);
    wr32(h, k == Heap::Exp ? 0x45585048 /*'EXPH'*/ : 0x46524D48 /*'FRMH'*/);
    g_heaps[h] = std::move(heap);
    return h;
}

uint32_t expAlloc(Heap& hp, uint32_t size, int32_t align) {
    size = std::max<uint32_t>((size + 3) & ~3u, 4);
    bool fromTail = align < 0;
    uint32_t al = uint32_t(fromTail ? -align : align);
    if (al < 4) al = 4;
    if (!fromTail) {
        for (auto it = hp.freeBlocks.begin(); it != hp.freeBlocks.end(); ++it) {
            uint32_t a = (it->first + al - 1) & ~(al - 1);
            if (it->second < (a - it->first) + size) continue;
            uint32_t bs = it->first, bsz = it->second;
            hp.freeBlocks.erase(it);
            uint32_t rest = bsz - (a - bs) - size;
            if (rest >= 16) hp.freeBlocks[a + size] = rest; else size += rest;
            hp.used[a] = size; hp.pad[a] = a - bs;
            return a;
        }
    } else {
        for (auto it = hp.freeBlocks.rbegin(); it != hp.freeBlocks.rend(); ++it) {
            uint32_t bs = it->first, bsz = it->second;
            if (bsz < size) continue;
            uint32_t a = (bs + bsz - size) & ~(al - 1);
            if (a < bs) continue;
            hp.freeBlocks.erase(bs);
            if (a - bs >= 16) hp.freeBlocks[bs] = a - bs; else { hp.pad[a] = a - bs; }
            if (!hp.pad.count(a)) hp.pad[a] = 0;
            uint32_t tailRest = bs + bsz - (a + size);
            if (tailRest >= 16) hp.freeBlocks[a + size] = tailRest; else size += tailRest;
            hp.used[a] = size;
            return a;
        }
    }
    return 0;
}

void expFree(Heap& hp, uint32_t a) {
    auto it = hp.used.find(a);
    if (it == hp.used.end()) return;
    uint32_t start = a - hp.pad[a], size = it->second + hp.pad[a];
    hp.used.erase(it); hp.pad.erase(a);
    auto next = hp.freeBlocks.lower_bound(start);
    if (next != hp.freeBlocks.end() && next->first == start + size) { size += next->second; next = hp.freeBlocks.erase(next); }
    if (next != hp.freeBlocks.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == start) { prev->second += size; return; }
    }
    hp.freeBlocks[start] = size;
}

uint32_t expLargest(Heap& hp, uint32_t al) {
    uint32_t best = 0;
    for (auto& [s, sz] : hp.freeBlocks) {
        uint32_t a = (s + al - 1) & ~(al - 1);
        if (sz > a - s) best = std::max(best, sz - (a - s));
    }
    return best;
}

uint32_t frmAlloc(Heap& hp, uint32_t size, int32_t align) {
    size = (size + 3) & ~3u;
    if (align >= 0) {
        uint32_t al = std::max<uint32_t>(align, 4);
        uint32_t a = (hp.head + al - 1) & ~(al - 1);
        if (a + size > hp.tail) return 0;
        hp.head = a + size;
        return a;
    }
    uint32_t al = uint32_t(-align);
    uint32_t a = (hp.tail - size) & ~(al - 1);
    if (a < hp.head || a > hp.tail) return 0;
    hp.tail = a;
    return a;
}

uint32_t heapAlloc(uint32_t h, uint32_t size, int32_t align) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    Heap* hp = heapOf(h);
    if (!hp) { log(Log::Warn, "alloc from unknown heap %08X", h); return 0; }
    uint32_t a = hp->kind == Heap::Exp ? expAlloc(*hp, size, align) : frmAlloc(*hp, size, align);
    if (!a) log(Log::Warn, "heap %08X out of memory (size %X align %d)", h, size, align);
    return a;
}

} // namespace

void heapInitDefault(uint32_t arenaStart, uint32_t arenaEnd) {
    g_arenaStart = arenaStart; g_arenaEnd = arenaEnd;
    g_baseHeap[1] = createHeap(Heap::Exp, arenaStart, arenaEnd - arenaStart);
    g_baseHeap[0] = createHeap(Heap::Frm, MEM1_START, MEM1_END - MEM1_START);        // MEM1 base heap is a frame heap
    g_baseHeap[8] = createHeap(Heap::Frm, FG_BUCKET_START, FG_BUCKET_SIZE);           // foreground bucket
    log(Log::Info, "MEM2 arena %08X-%08X (%u MiB), default heap %08X", arenaStart, arenaEnd, (arenaEnd - arenaStart) >> 20, g_baseHeap[1]);
}
uint32_t defaultHeapAlloc(uint32_t size, uint32_t align) { return heapAlloc(g_baseHeap[1], size, int32_t(align)); }
void defaultHeapFree(uint32_t a) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    if (Heap* hp = heapOf(g_baseHeap[1])) expFree(*hp, a);
}

} // namespace cafe

using namespace cafe;

// ---- expanded heap ----
HLE_FUNC(coreinit, MEMCreateExpHeapEx) { RET(createHeap(Heap::Exp, ARG(0), ARG(1))); }
HLE_FUNC(coreinit, MEMDestroyExpHeap) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    uint32_t h = ARG(0); g_heaps.erase(h);
    for (auto& b : g_baseHeap) if (b == h) b = 0;
    RET(h);
}
HLE_FUNC(coreinit, MEMAllocFromExpHeapEx) { RET(heapAlloc(ARG(0), ARG(1), int32_t(ARG(2)))); }
HLE_FUNC(coreinit, MEMFreeToExpHeap) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    if (Heap* hp = heapOf(ARG(0))) expFree(*hp, ARG(1));
}
HLE_FUNC(coreinit, MEMGetAllocatableSizeForExpHeapEx) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    Heap* hp = heapOf(ARG(0));
    int32_t al = int32_t(ARG(1));
    RET(hp ? expLargest(*hp, uint32_t(std::max(4, al < 0 ? -al : al))) : 0);
}
HLE_FUNC(coreinit, MEMGetTotalFreeSizeForExpHeap) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    Heap* hp = heapOf(ARG(0));
    uint32_t t = 0;
    if (hp) for (auto& [a, s] : hp->freeBlocks) t += s;
    RET(t);
}

// ---- frame heap ----
HLE_FUNC(coreinit, MEMCreateFrmHeapEx) { RET(createHeap(Heap::Frm, ARG(0), ARG(1))); }
HLE_FUNC(coreinit, MEMDestroyFrmHeap) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    g_heaps.erase(ARG(0)); RET(ARG(0));
}
HLE_FUNC(coreinit, MEMAllocFromFrmHeapEx) { RET(heapAlloc(ARG(0), ARG(1), int32_t(ARG(2)))); }
HLE_FUNC(coreinit, MEMGetAllocatableSizeForFrmHeapEx) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    Heap* hp = heapOf(ARG(0));
    if (!hp) RET(0);
    uint32_t al = std::max<uint32_t>(4, ARG(1)), a = (hp->head + al - 1) & ~(al - 1);
    RET(a < hp->tail ? hp->tail - a : 0);
}

// ---- base heaps and default heap ----
HLE_FUNC(coreinit, MEMGetBaseHeapHandle) { uint32_t i = ARG(0); RET(i < 9 ? g_baseHeap[i] : 0); }
// These three are data imports (function pointer variables); the loader points them here.
HLE_FUNC(coreinit, MEMAllocFromDefaultHeap) { RET(defaultHeapAlloc(ARG(0), 0x40)); }
HLE_FUNC(coreinit, MEMAllocFromDefaultHeapEx) { RET(defaultHeapAlloc(ARG(0), ARG(1))); }
HLE_FUNC(coreinit, MEMFreeToDefaultHeap) { defaultHeapFree(ARG(0)); }

// ---- allocators: struct MEMAllocator { MEMAllocatorFunc* funcs; heap; param1; param2; } ----
static void allocatorExpAlloc(PPCContext& ctx, uint8_t*) {
    uint32_t alloc = ARG(0), size = ARG(1);
    RET(heapAlloc(rd32(alloc + 4), size, int32_t(rd32(alloc + 8))));
}
static void allocatorExpFree(PPCContext& ctx, uint8_t*) {
    std::lock_guard<std::recursive_mutex> lk(g_heapMutex);
    if (Heap* hp = heapOf(rd32(ARG(0) + 4))) expFree(*hp, ARG(1));
}
HLE_FUNC(coreinit, MEMInitAllocatorForExpHeap) {
    static uint32_t funcs = 0;
    if (!funcs) {
        funcs = runtimeAlloc(MEM_ALLOCATOR_FUNCS_SIZE);
        wr32(funcs, hleThunk(allocatorExpAlloc, "ExpHeapAllocatorAlloc"));
        wr32(funcs + 4, hleThunk(allocatorExpFree, "ExpHeapAllocatorFree"));
    }
    uint32_t a = ARG(0);
    wr32(a, funcs); wr32(a + 4, ARG(1)); wr32(a + 8, ARG(2)); wr32(a + 12, 0);
}
HLE_FUNC(coreinit, MEMAllocFromAllocator) {
    uint32_t a = ARG(0);
    callGuest(ctx, rd32(rd32(a)));          // funcs->alloc(allocator, size): args already in r3/r4
}
HLE_FUNC(coreinit, MEMFreeToAllocator) {
    uint32_t a = ARG(0);
    callGuest(ctx, rd32(rd32(a) + 4));
}

// ---- memory bounds: OSGetMemBound(type, u32* addr, u32* size) ----
HLE_FUNC(coreinit, OSGetMemBound) {
    uint32_t type = ARG(0), pa = ARG(1), ps = ARG(2);
    uint32_t a = 0, s = 0;
    if (type == 1) { a = MEM1_START; s = MEM1_END - MEM1_START; }
    else if (type == 2) { a = g_arenaStart; s = g_arenaEnd - g_arenaStart; }
    if (pa) wr32(pa, a);
    if (ps) wr32(ps, s);
    RET(type == 1 || type == 2 ? 0 : -1);
}
HLE_FUNC(coreinit, OSIsAddressValid) { uint32_t a = ARG(0); RET((a >= TEXT_AREA && a < 0x0E000000) || (a >= MEM2_START && a < MEM2_END) || (a >= MEM1_START && a < MEM1_END)); }
HLE_FUNC(coreinit, OSIsAddressRangeDCValid) { RET(1); }
// The overlay arena: 448 MiB at 0xA0000000 that an application may claim.
static bool g_overlayEnabled = false;
HLE_FUNC(coreinit, OSEnableOverlayArena) {
    if (!g_overlayEnabled) { memoryCommit(OVERLAY_START, OVERLAY_SIZE); g_overlayEnabled = true; }
    if (ARG(1)) wr32(ARG(1), OVERLAY_START);
    if (ARG(2)) wr32(ARG(2), OVERLAY_SIZE);
    RET(0);
}
HLE_FUNC(coreinit, OSIsEnabledOverlayArena) { RET(g_overlayEnabled ? 1 : 0); }
