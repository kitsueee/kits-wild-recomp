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

// OSEvent used only by host-side library code (h264 decoder): host events keyed by address.
struct OSEvent {
    enum class EVENT_STATE : uint32 { STATE_NOT_SIGNALED = 0, STATE_SIGNALED = 1 };
    enum class EVENT_MODE : uint32 { MODE_MANUAL = 0, MODE_AUTO = 1 };
    uint8 opaque[0x28];
};
void OSInitEvent(OSEvent* ev, OSEvent::EVENT_STATE initialState, OSEvent::EVENT_MODE mode);
void OSSignalEvent(OSEvent* ev);
void OSResetEvent(OSEvent* ev);
void OSWaitEvent(OSEvent* ev);
}

// scheduler hints from Cemu's interpreter; not needed with native threads
inline void PPCCore_boostQuantum(sint32) {}
inline void PPCCore_deboostQuantum(sint32) {}
inline void PPCCore_switchToScheduler() { std::this_thread::yield(); }
// Calls a guest function on the current thread's guest context (registers r3.. already set by the caller).
void PPCCore_executeCallbackInternal(uint32 functionMPTR);
