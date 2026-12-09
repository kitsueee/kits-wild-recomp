// Stand-in for Cemu's coreinit_MessageQueue.h (botw-recomp, MIT): only the types snd_core declares.
#pragma once
#include "Common/precompiled.h"
namespace coreinit {
struct OSMessage { uint32be message, data0, data1, data2; };
struct OSMessageQueue { uint8 opaque[0x38]; };
}
