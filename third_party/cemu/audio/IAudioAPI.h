// Stand-in for Cemu's IAudioAPI.h (botw-recomp, MIT): no audio device (only used for the boot sound).
#pragma once
#include "Common/precompiled.h"
class IAudioAPI {
public:
    enum class AudioType { TV, DRC, Portal };
    virtual ~IAudioAPI() = default;
    static std::unique_ptr<IAudioAPI> CreateDeviceFromConfig(AudioType, sint32, sint32, sint32, sint32) { return nullptr; }
    void SetAudioDelayOverride(sint32) {}
    bool Play() { return false; }
    bool Stop() { return false; }
    bool NeedAdditionalBlocks() const { return false; }
    bool FeedBlock(sint16*) { return false; }
};
using AudioAPIPtr = std::unique_ptr<IAudioAPI>;
