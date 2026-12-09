// Stand-in for Cemu's COSModule.h (botw-recomp, MIT): the runtime calls RPLMapped()/rpl_entry() on the
// Cemu library modules it uses (snd_core) so they can register their exports.
#pragma once
#include "Common/precompiled.h"
namespace coreinit { enum class RplEntryReason { Loaded = 1, Unloaded = 2 }; }
class COSModule {
public:
    virtual ~COSModule() = default;
    virtual std::string_view GetName() = 0;
    virtual void RPLMapped() {}
    virtual void RPLUnmapped() {}
    virtual void rpl_entry(uint32 moduleHandle, coreinit::RplEntryReason reason) {}
};
