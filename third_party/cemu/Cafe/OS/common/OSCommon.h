// Stand-in for Cemu's Cafe/OS/common/OSCommon.h: lets Cemu library code register its
// exports with the botw-recomp HLE registry. Typed exports are marshalled from PowerPC
// registers by type; legacy exports receive the CPU context directly. Part of botw-recomp (MIT).
#pragma once
#include "Common/precompiled.h"
#include "runtime.h"
#include <tuple>

using PPCInterpreter_t = PPCContext;
uint32 PPCInterpreter_getCurrentCoreIndex();

namespace cemu_compat {

template <typename T> struct is_memptr : std::false_type {};
template <typename T> struct is_memptr<MEMPTR<T>> : std::true_type {};
template <typename T> struct is_betype : std::false_type {};
template <typename T> struct is_betype<betype<T>> : std::true_type { using inner = T; };

struct ArgState { int gpr = 3, fpr = 1; };

template <typename T> T readArg(PPCContext& ctx, ArgState& s) {
    using U = std::remove_cv_t<std::remove_reference_t<T>>;
    if constexpr (std::is_pointer_v<U>) {
        uint32 a = ctx.r[s.gpr++];
        return a ? (U)(memory_base + a) : nullptr;
    } else if constexpr (is_memptr<U>::value) {
        return U(ctx.r[s.gpr++]);
    } else if constexpr (is_betype<U>::value) {
        return U((typename is_betype<U>::inner)ctx.r[s.gpr++]);
    } else if constexpr (std::is_floating_point_v<U>) {
        return (U)ctx.f[s.fpr++].ps0;
    } else if constexpr (std::is_same_v<U, bool>) {
        return ctx.r[s.gpr++] != 0;
    } else if constexpr (sizeof(U) == 8) {
        if (s.gpr % 2 == 0) s.gpr++;                 // 64-bit values use an odd/even register pair
        uint64 v = uint64(ctx.r[s.gpr]) << 32 | ctx.r[s.gpr + 1];
        s.gpr += 2;
        return (U)v;
    } else {
        return (U)ctx.r[s.gpr++];
    }
}

template <typename R> void writeRet(PPCContext& ctx, R v) {
    using U = std::remove_cv_t<R>;
    if constexpr (std::is_pointer_v<U>) ctx.r[3] = v ? uint32((uint8*)v - memory_base) : 0;
    else if constexpr (is_memptr<U>::value) ctx.r[3] = v.GetMPTR();
    else if constexpr (is_betype<U>::value) ctx.r[3] = (uint32)v.value();
    else if constexpr (std::is_floating_point_v<U>) ctx.f[1].ps0 = double(v);
    else if constexpr (sizeof(U) == 8) { ctx.r[3] = uint32(uint64(v) >> 32); ctx.r[4] = uint32(uint64(v)); }
    else ctx.r[3] = (uint32)v;
}

template <typename F> struct FnTraits;
template <typename R, typename... A> struct FnTraits<R (*)(A...)> { using Ret = R; using Args = std::tuple<A...>; };

template <auto F> void typedAdapter(PPCContext& ctx, uint8_t*) {
    using T = FnTraits<decltype(F)>;
    ArgState s;
    auto args = std::apply([&](auto... dummy) { return std::tuple<decltype(dummy)...>{readArg<decltype(dummy)>(ctx, s)...}; },
                           typename T::Args{});
    if constexpr (std::is_void_v<typename T::Ret>) std::apply(F, args);
    else writeRet(ctx, std::apply(F, args));
}

template <void (*F)(PPCInterpreter_t*)> void legacyAdapter(PPCContext& ctx, uint8_t*) { F(&ctx); }

} // namespace cemu_compat

#define cafeExportRegister(__lib, __func, __logtype) cafe::hleRegister(__lib, #__func, &cemu_compat::typedAdapter<&__func>)
#define cafeExportRegisterFunc(__func, __lib, __name, __logtype) cafe::hleRegister(__lib, __name, &cemu_compat::typedAdapter<&__func>)
#define osLib_addFunction(__lib, __name, __func) cafe::hleRegister(__lib, __name, &cemu_compat::legacyAdapter<__func>)
inline void osLib_returnFromFunction(PPCInterpreter_t* h, uint32 v) { h->gpr[3] = v; }
inline void osLib_returnFromFunction64(PPCInterpreter_t* h, uint64 v) { h->gpr[3] = uint32(v >> 32); h->gpr[4] = uint32(v); }
#define ppcDefineParamU32(__n, __i) uint32 __n = hCPU->gpr[3 + (__i)]
#define ppcDefineParamS32(__n, __i) sint32 __n = (sint32)hCPU->gpr[3 + (__i)]
#define ppcDefineParamMPTR(__n, __i) MPTR __n = hCPU->gpr[3 + (__i)]
#define ppcDefineParamMEMPTR(__n, __t, __i) MEMPTR<__t> __n{hCPU->gpr[3 + (__i)]}
#define ppcDefineParamTypePtr(__n, __t, __i) __t* __n = (__t*)(hCPU->gpr[3 + (__i)] ? memory_base + hCPU->gpr[3 + (__i)] : nullptr)
#define ppcDefineParamStructPtr(__n, __t, __i) ppcDefineParamTypePtr(__n, __t, __i)
#define ppcDefineParamPtr(__n, __t, __i) ppcDefineParamTypePtr(__n, __t, __i)
#define ppcDefineParamU32BEPtr(__n, __i) uint32be* __n = (uint32be*)(hCPU->gpr[3 + (__i)] ? memory_base + hCPU->gpr[3 + (__i)] : nullptr)
#define ppcDefineParamU8(__n, __i) uint8 __n = (uint8)hCPU->gpr[3 + (__i)]
#define ppcDefineParamU16(__n, __i) uint16 __n = (uint16)hCPU->gpr[3 + (__i)]
#define ppcDefineParamU64(__n, __i) uint64 __n = (uint64(hCPU->gpr[3 + (__i)]) << 32) | hCPU->gpr[3 + (__i) + 1]
#define ppcDefineParamStr(__n, __i) const char* __n = (const char*)(memory_base + hCPU->gpr[3 + (__i)])
