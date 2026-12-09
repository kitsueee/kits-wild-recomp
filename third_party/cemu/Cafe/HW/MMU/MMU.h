// Stand-in for Cemu's MMU.h (botw-recomp). Cemu maps virtual to physical 1:1; so do we.
#pragma once
#include "Common/precompiled.h"
#define MEMORY_TILINGAPERTURE_AREA_ADDR (0xE8000000)
inline uint32 memory_virtualToPhysical(uint32 v) { return v; }
inline uint32 memory_physicalToVirtual(uint32 p) { return p; }
inline uint8* memory_getPointerFromVirtualOffset(uint32 v) { return memory_base + v; }
inline uint8* memory_getPointerFromVirtualOffsetAllowNull(uint32 v) { return v ? memory_base + v : nullptr; }
inline uint8* memory_getPointerFromPhysicalOffset(uint32 p) { return memory_base + p; }
inline uint32 memory_getVirtualOffsetFromPointer(const void* p) { return p ? uint32((const uint8*)p - memory_base) : 0; }
