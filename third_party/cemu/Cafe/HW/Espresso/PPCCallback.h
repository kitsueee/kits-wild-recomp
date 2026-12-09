// Stand-in for Cemu's PPCCallback.h (botw-recomp, MIT): host-to-guest calls via the runtime.
#pragma once
#include "Common/precompiled.h"
uint32 PPCCoreCallbackWithArgs(MPTR function, const uint32* args, uint32 count);
// Calls a guest function on the current thread's guest context (registers already set by the caller).
void PPCCore_executeCallbackInternal(uint32 functionMPTR);
template <typename... TArgs> uint32 PPCCoreCallback(MPTR function, TArgs... args) {
    auto conv = [](auto v) -> uint32 {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_pointer_v<T>) return v ? uint32((uint8*)v - memory_base) : 0;
        else if constexpr (requires { v.GetMPTR(); }) return v.GetMPTR();
        else if constexpr (requires { v.value(); }) return (uint32)v.value();
        else return (uint32)v;
    };
    uint32 a[] = {0u, conv(args)...};
    return PPCCoreCallbackWithArgs(function, a + 1, sizeof...(TArgs));
}
template <typename... TArgs> uint32 PPCCoreCallback(MEMPTR<void> function, TArgs... args) { return PPCCoreCallback(function.GetMPTR(), args...); }
