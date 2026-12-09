// Stand-in (botw-recomp, MIT): the boot sound is never played.
#pragma once
#include "Cafe/Filesystem/fsc.h"
class BootSoundReader {
public:
    BootSoundReader(FSCVirtualFile*, sint32) {}
    sint16* getSamples() { return nullptr; }
};
