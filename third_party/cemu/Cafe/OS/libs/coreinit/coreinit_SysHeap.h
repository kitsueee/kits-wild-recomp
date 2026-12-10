// Stand-in for Cemu's coreinit_SysHeap.h (botw-recomp, MIT): what Cemu's h264 library needs.
#pragma once
#include "Common/precompiled.h"
uint32 coreinit_allocFromSysArea(uint32 size, uint32 alignment);
void coreinit_freeToSysArea(MPTR mem);
namespace coreinit {
inline void* OSAllocFromSystem(uint32 size, uint32 alignment) {
    return memory_getPointerFromVirtualOffset(coreinit_allocFromSysArea(size, alignment));
}
inline void OSFreeToSystem(void* ptr) { coreinit_freeToSysArea(memory_getVirtualOffsetFromPointer(ptr)); }
}
