// CPU state and helpers used by recompiled Espresso code.
// Design follows XenonRecomp's ppc_context.h (MIT, hedge-dev), adapted for the
// 32-bit Espresso core with paired singles. Generated code includes this file.
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define PPC_BSWAP16(x) _byteswap_ushort(x)
#define PPC_BSWAP32(x) _byteswap_ulong(x)
#define PPC_BSWAP64(x) _byteswap_uint64(x)
#define PPC_UNREACHABLE() __assume(0)
#define PPC_WEAK
#else
#define PPC_BSWAP16(x) __builtin_bswap16(x)
#define PPC_BSWAP32(x) __builtin_bswap32(x)
#define PPC_BSWAP64(x) __builtin_bswap64(x)
#define PPC_UNREACHABLE() __builtin_unreachable()
#define PPC_WEAK __attribute__((weak))
#endif

struct PPCCRField {
    uint8_t lt, gt, eq, so;
    template <typename T> inline void compare(T a, T b, uint8_t xerSo) {
        lt = a < b; gt = a > b; eq = a == b; so = xerSo;
    }
    inline void compareF(double a, double b) {
        bool un = std::isnan(a) || std::isnan(b);
        lt = !un && a < b; gt = !un && a > b; eq = !un && a == b; so = un;
    }
    inline uint32_t pack() const { return (lt << 3) | (gt << 2) | (eq << 1) | so; }
    inline void unpack(uint32_t v) { lt = (v >> 3) & 1; gt = (v >> 2) & 1; eq = (v >> 1) & 1; so = v & 1; }
    inline uint8_t& bit(uint32_t i) { return i == 0 ? lt : i == 1 ? gt : i == 2 ? eq : so; }
};

struct PPCXER { uint8_t so, ov, ca; uint8_t count; };

// Espresso FPR: two lanes. ps0 is a double; ps1 holds a single-precision value.
struct PPCFPR { double ps0, ps1; };

struct PPCContext {
    union { uint32_t r[32]; uint32_t gpr[32]; };   // gpr: name used by code ported from Cemu
    PPCFPR f[32];
    PPCCRField cr[8];
    PPCXER xer;
    uint32_t lr, ctr;
    uint32_t gqr[8];
    uint32_t fpscr;
    uint32_t msr;
    uint32_t reservedAddr, reservedVal;   // lwarx/stwcx. reservation (raw big-endian value)
    uint32_t coreId;
    void* runtime;                        // owned by the runtime (thread, scheduler data)
};

using PPCFunc = void(PPCContext& ctx, uint8_t* base);

#define PPC_FUNC(x) void x(PPCContext& __restrict ctx, uint8_t* base)
#define PPC_EXTERN_FUNC(x) extern PPC_FUNC(x)
#define PPC_WEAK_FUNC(x) PPC_WEAK PPC_FUNC(x)
// Generated functions. Define PPC_ENABLE_HOOKS to make them weak so the runtime
// can replace individual game functions (needs a linker with weak symbol support).
#ifdef PPC_ENABLE_HOOKS
#define PPC_HOOKABLE_FUNC(x) PPC_WEAK_FUNC(x)
#else
#define PPC_HOOKABLE_FUNC(x) PPC_FUNC(x)
#endif

// Entry hook for functions listed in hooks.txt at recompile time (runtime/src/hooks.cpp). Returns true to
// skip the game's own function (the hook did its work instead).
bool ppcEntryHook(PPCContext& ctx, uint8_t* base, uint32_t address);

struct PPCImportInfo { const char* library; const char* name; uint32_t address; };
// Code patches baked in by the recompiler (ppc_patches.cpp): bytes written into guest memory at startup.
struct PPCMemoryPatch { uint32_t address; uint32_t size; const uint8_t* bytes; };
// HLE dispatch: called by generated import entry points with the import's index
void ppcHleCall(PPCContext& ctx, uint8_t* base, uint32_t importIndex);

// ---- memory: guest address space is mapped 1:1 at `base` ----
#define PPC_MEM(a) (base + (uint32_t)(a))
#define PPC_LOAD_U8(a)  (*(volatile uint8_t*)PPC_MEM(a))
#define PPC_LOAD_U16(a) PPC_BSWAP16(*(volatile uint16_t*)PPC_MEM(a))
#define PPC_LOAD_U32(a) PPC_BSWAP32(*(volatile uint32_t*)PPC_MEM(a))
#define PPC_LOAD_U64(a) PPC_BSWAP64(*(volatile uint64_t*)PPC_MEM(a))
#define PPC_STORE_U8(a, v)  (*(volatile uint8_t*)PPC_MEM(a) = (uint8_t)(v))
#define PPC_STORE_U16(a, v) (*(volatile uint16_t*)PPC_MEM(a) = PPC_BSWAP16((uint16_t)(v)))
#define PPC_STORE_U32(a, v) (*(volatile uint32_t*)PPC_MEM(a) = PPC_BSWAP32((uint32_t)(v)))
#define PPC_STORE_U64(a, v) (*(volatile uint64_t*)PPC_MEM(a) = PPC_BSWAP64((uint64_t)(v)))

// Single <-> double conversion as the Espresso does it for lfs/stfs: NaN bit patterns (including
// signaling NaNs) pass through unchanged. A C++ float/double conversion would quiet signaling NaNs and
// flip a bit, corrupting packed data (colours, normals, integers) that games copy through FPRs.
inline double ppcF32BitsToF64(uint32_t v) {
    if ((v & 0x7F800000u) == 0x7F800000u && (v & 0x007FFFFFu)) {
        uint64_t d = (uint64_t(v >> 31) << 63) | (0x7FFull << 52) | (uint64_t(v & 0x007FFFFFu) << 29);
        double r; memcpy(&r, &d, 8); return r;
    }
    float f; memcpy(&f, &v, 4); return double(f);
}
inline uint32_t ppcF64ToF32Bits(double d) {
    uint64_t b; memcpy(&b, &d, 8);
    if ((b & 0x7FF0000000000000ull) == 0x7FF0000000000000ull && (b & 0x000FFFFFFFFFFFFFull))
        return uint32_t(b >> 63) << 31 | 0x7F800000u | uint32_t((b >> 29) & 0x007FFFFFu);
    float f = float(d); uint32_t v; memcpy(&v, &f, 4); return v;
}
inline double ppcLoadF32(uint8_t* base, uint32_t a) { return ppcF32BitsToF64(PPC_LOAD_U32(a)); }
inline double ppcLoadF64(uint8_t* base, uint32_t a) { uint64_t v = PPC_LOAD_U64(a); double d; memcpy(&d, &v, 8); return d; }
inline void ppcStoreF32(uint8_t* base, uint32_t a, double d) { PPC_STORE_U32(a, ppcF64ToF32Bits(d)); }
inline void ppcStoreF64(uint8_t* base, uint32_t a, double d) { uint64_t v; memcpy(&v, &d, 8); PPC_STORE_U64(a, v); }

// ---- integer helpers ----
inline uint32_t ppcRotl(uint32_t v, uint32_t n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }
inline uint32_t ppcMask(uint32_t mb, uint32_t me) {
    uint32_t a = 0xFFFFFFFFu >> mb, b = me == 31 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> (me + 1));
    return mb <= me ? (a & b) : (a | b);
}
inline uint32_t ppcCntlzw(uint32_t v) {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long i; return _BitScanReverse(&i, v) ? 31 - i : 32;
#else
    return v ? __builtin_clz(v) : 32;
#endif
}
inline uint32_t ppcCarryAdd(uint32_t a, uint32_t b, uint32_t c) { return (uint64_t(a) + b + c) >> 32; }

// ---- floating point helpers ----
inline double ppcRoundSingle(double v) { return double(float(v)); }
inline double ppcFres(double v) { return ppcRoundSingle(1.0 / v); }
inline double ppcFrsqrte(double v) { return 1.0 / std::sqrt(v); }
inline int32_t ppcFctiwz(double v) {
    if (std::isnan(v)) return INT32_MIN;
    if (v >= 2147483647.0) return INT32_MAX;
    if (v <= -2147483648.0) return INT32_MIN;
    return int32_t(v);
}
inline int32_t ppcFctiw(double v) { return ppcFctiwz(std::nearbyint(v)); }
inline uint64_t ppcF64Bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
inline double ppcBitsF64(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }

// ---- runtime-provided services (implemented by the runtime library) ----
// Indirect calls: look up the host function for a guest code address.
PPCFunc* ppcLookupFunc(uint32_t guestAddr);
[[noreturn]] void ppcUnresolvedCall(PPCContext& ctx, uint32_t guestAddr, uint32_t fromPc);
void ppcTrap(PPCContext& ctx, uint8_t* base, uint32_t pc);
void ppcSyscall(PPCContext& ctx, uint8_t* base, uint32_t pc);
uint64_t ppcReadTimebase();
// Inserted by the recompiler into BotW's job-queue spin loops (as Cemu does): yields while the queue is empty.
void ppcSpinHint(PPCContext& ctx, uint8_t* base);
// Quantized paired-single load/store for GQR != 0 (rare path).
void ppcPsqLoad(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t fd, uint32_t w, uint32_t gqrIndex);
void ppcPsqStore(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t fs, uint32_t w, uint32_t gqrIndex);

#define PPC_CALL_INDIRECT(addr, pc) do { \
    PPCFunc* __f = ppcLookupFunc(addr); \
    if (!__f) ppcUnresolvedCall(ctx, addr, pc); \
    __f(ctx, base); } while (0)
