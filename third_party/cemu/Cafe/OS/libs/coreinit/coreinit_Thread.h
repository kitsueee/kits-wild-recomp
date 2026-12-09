// Stand-in for Cemu's coreinit_Thread.h (botw-recomp, MIT): just what Cemu's snd_core needs.
// Threads are the runtime's guest threads; the mutex is a host lock (only taken by host-side AX code).
#pragma once
#include "Common/precompiled.h"
#include "Cafe/OS/RPL/COSModule.h"
#include "Cafe/HW/MMU/MMU.h"
#include <mutex>

struct OSThread_t {
    enum class THREAD_TYPE : uint32 { TYPE_IDLE = 0, TYPE_APP = 1, TYPE_DRIVER = 2 };
    uint8 opaque[0x6A0];
};

namespace cafe { uint32_t currentThreadAddr(); }

namespace coreinit {
inline OSThread_t* OSGetCurrentThread() {
    uint32 a = cafe::currentThreadAddr();
    return a ? (OSThread_t*)memory_getPointerFromVirtualOffset(a) : nullptr;
}

// OSMutex used only from host code here: backed by a host recursive mutex keyed by its address.
struct OSMutex { uint8 opaque[0x2C]; };
std::recursive_mutex& hostMutexFor(const void* p);
inline void OSInitMutexEx(OSMutex*, void*) {}
inline void OSInitMutex(OSMutex*) {}
inline void OSLockMutex(OSMutex* m) { hostMutexFor(m).lock(); }
inline void OSUnlockMutex(OSMutex* m) { hostMutexFor(m).unlock(); }
}

// scheduler hints from Cemu's interpreter; not needed with native threads
inline void PPCCore_boostQuantum(sint32) {}
inline void PPCCore_deboostQuantum(sint32) {}
inline void PPCCore_switchToScheduler() { std::this_thread::yield(); }
// Calls a guest function on the current thread's guest context (registers r3.. already set by the caller).
void PPCCore_executeCallbackInternal(uint32 functionMPTR);
