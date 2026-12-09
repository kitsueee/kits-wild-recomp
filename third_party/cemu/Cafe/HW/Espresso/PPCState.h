// Stand-in for Cemu's PPCState.h (botw-recomp, MIT): Cemu's CPU context is our PPCContext.
#pragma once
#include "ppc_context.h"
using PPCInterpreter_t = PPCContext;
uint32 PPCInterpreter_getCurrentCoreIndex();
PPCInterpreter_t* PPCInterpreter_getCurrentInstance();
uint64 PPCInterpreter_getMainCoreCycleCounter();
uint64 PPCTimer_getRawTsc();
uint64 PPCTimer_tscToMicroseconds(uint64 us);
uint64 PPCTimer_getFromRDTSC();
