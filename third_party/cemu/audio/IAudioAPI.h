// Stand-in for Cemu's IAudioAPI.h (botw-recomp, MIT): the audio output interface Cemu's snd_core feeds.
// Implemented in runtime/src/audio_out.cpp (XAudio2 on Windows, a silent device elsewhere).
#pragma once
#include "Common/precompiled.h"
#include <atomic>
#include <memory>
#include <shared_mutex>

class IAudioAPI {
public:
    enum class AudioType { TV, Gamepad, Portal, DRC = Gamepad };
    static constexpr uint32 kBlockCount = 24;   // blocks queued at most (each block = AX_FRAMES_PER_GROUP frames of 3 ms)

    IAudioAPI(uint32 samplerate, uint32 channels, uint32 samplesPerBlock, uint32 bitsPerSample)
        : m_samplerate(samplerate), m_channels(channels), m_samplesPerBlock(samplesPerBlock), m_bitsPerSample(bitsPerSample) {}
    virtual ~IAudioAPI() = default;

    uint32 GetChannels() const { return m_channels; }
    virtual sint32 GetVolume() const { return m_volume; }
    virtual void SetVolume(sint32 volume) { m_volume = volume; }   // 0..100
    void SetAudioDelayOverride(sint32) {}

    virtual bool NeedAdditionalBlocks() const = 0;
    virtual bool FeedBlock(sint16* data) = 0;   // m_samplesPerBlock * m_channels interleaved samples
    virtual bool Play() = 0;
    virtual bool Stop() = 0;

    // Snd_core's call: (type, sample rate, samples per block, bits). The channel count comes from the TV mode setting.
    static std::unique_ptr<IAudioAPI> CreateDeviceFromConfig(AudioType type, sint32 rate, sint32 samplesPerBlock, sint32 bitsPerSample);
    // Boot sound's call (unused: the boot sound is off)
    static std::unique_ptr<IAudioAPI> CreateDeviceFromConfig(AudioType type, sint32 rate, sint32 channels, sint32 samplesPerBlock, sint32 bitsPerSample);

protected:
    uint32 m_samplerate, m_channels, m_samplesPerBlock, m_bitsPerSample;
    sint32 m_volume = 100;
};
using AudioAPIPtr = std::unique_ptr<IAudioAPI>;

extern std::shared_mutex g_audioMutex;
extern AudioAPIPtr g_tvAudio;
extern AudioAPIPtr g_padAudio;
extern AudioAPIPtr g_portalAudio;
extern std::atomic_int32_t g_padVolume;
