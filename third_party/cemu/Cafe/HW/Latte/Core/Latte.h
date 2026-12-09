// Minimal stand-in for Cemu's Cafe/HW/Latte/Core/Latte.h. Part of botw-recomp (MIT).
#pragma once
#include "Common/precompiled.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
// The few GPU-state fields the ported GX2 code writes; the renderer will own these later.
struct LatteGPUStateCompat { bool drcBufferUsesSRGB = false; bool tvBufferUsesSRGB = false; };
extern LatteGPUStateCompat LatteGPUState;
