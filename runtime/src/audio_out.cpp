// Audio output for Cemu's snd_core (IAudioAPI): XAudio2 on Windows, a silent device elsewhere.
// snd_core mixes 3 ms frames at 48 kHz and hands over blocks of AX_FRAMES_PER_GROUP frames as
// interleaved 16-bit samples; this queues them on the sound device.
#include "Common/precompiled.h"
#include "audio/IAudioAPI.h"
#include "runtime.h"
#include "config/CemuConfig.h"
#include <algorithm>

#include <array>
#include <atomic>
#include <cstring>
#include <vector>

std::shared_mutex g_audioMutex;
AudioAPIPtr g_tvAudio;
AudioAPIPtr g_padAudio;
AudioAPIPtr g_portalAudio;
std::atomic_int32_t g_padVolume{0};

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xaudio2.h>
#pragma comment(lib, "xaudio2.lib")
#pragma comment(lib, "ole32.lib")

namespace {
class XAudio2Device final : public IAudioAPI {
public:
    XAudio2Device(uint32 rate, uint32 channels, uint32 samplesPerBlock)
        : IAudioAPI(rate, channels, samplesPerBlock, 16) {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        m_comInit = SUCCEEDED(hr);
        if (FAILED(XAudio2Create(&m_xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR)))
            throw std::runtime_error("XAudio2Create failed");
        if (FAILED(m_xaudio->CreateMasteringVoice(&m_master, channels, rate)))
            throw std::runtime_error("could not open the sound device");
        WAVEFORMATEXTENSIBLE fmt{};
        fmt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        fmt.Format.nChannels = (WORD)channels;
        fmt.Format.nSamplesPerSec = rate;
        fmt.Format.wBitsPerSample = 16;
        fmt.Format.nBlockAlign = (WORD)(channels * 2);
        fmt.Format.nAvgBytesPerSec = rate * fmt.Format.nBlockAlign;
        fmt.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        fmt.Samples.wValidBitsPerSample = 16;
        fmt.dwChannelMask = channels == 6 ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT)
                                          : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
        fmt.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
        if (FAILED(m_xaudio->CreateSourceVoice(&m_source, &fmt.Format, 0, XAUDIO2_DEFAULT_FREQ_RATIO, nullptr)))
            throw std::runtime_error("could not create the audio stream");
        m_blockBytes = samplesPerBlock * channels * 2;
        for (auto& b : m_buffers) b.resize(m_blockBytes);
    }
    ~XAudio2Device() override {
        if (m_source) { m_source->Stop(); m_source->FlushSourceBuffers(); m_source->DestroyVoice(); }
        if (m_master) m_master->DestroyVoice();
        if (m_xaudio) m_xaudio->Release();
        if (m_comInit) CoUninitialize();
    }
    void SetVolume(sint32 volume) override {
        IAudioAPI::SetVolume(volume);
        if (m_source) m_source->SetVolume(std::clamp(volume, 0, 100) / 100.0f);
    }
    bool NeedAdditionalBlocks() const override {
        XAUDIO2_VOICE_STATE st{};
        m_source->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return st.BuffersQueued < kTargetQueued;
    }
    bool FeedBlock(sint16* data) override {
        XAUDIO2_VOICE_STATE st{};
        m_source->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (st.BuffersQueued >= kBlockCount) return false;   // too far ahead: drop rather than add latency
        auto& buf = m_buffers[m_next];
        m_next = (m_next + 1) % kBlockCount;
        memcpy(buf.data(), data, m_blockBytes);
        XAUDIO2_BUFFER xb{};
        xb.AudioBytes = m_blockBytes;
        xb.pAudioData = buf.data();
        return SUCCEEDED(m_source->SubmitSourceBuffer(&xb));
    }
    bool Play() override {
        if (m_playing) return true;
        m_playing = SUCCEEDED(m_source->Start());
        return m_playing;
    }
    bool Stop() override {
        if (!m_playing) return true;
        m_playing = false;
        return SUCCEEDED(m_source->Stop());
    }
private:
    static constexpr uint32 kTargetQueued = 3;   // ~3 blocks queued (about 36 ms at 4 frames per block)
    IXAudio2* m_xaudio = nullptr;
    IXAudio2MasteringVoice* m_master = nullptr;
    IXAudio2SourceVoice* m_source = nullptr;
    std::array<std::vector<uint8>, kBlockCount> m_buffers;
    uint32 m_next = 0, m_blockBytes = 0;
    bool m_comInit = false, m_playing = false;
};
}
#endif

namespace {
// Accepts blocks and discards them (no sound device, or not Windows).
class NullDevice final : public IAudioAPI {
public:
    using IAudioAPI::IAudioAPI;
    bool NeedAdditionalBlocks() const override { return false; }
    bool FeedBlock(sint16*) override { return true; }
    bool Play() override { return true; }
    bool Stop() override { return true; }
};

uint32 tvChannels() {
    switch (GetConfig().tv_channels) {
    case kMono: return 2;     // mono is output as stereo
    case kSurround: return 6;
    default: return 2;
    }
}
}

std::unique_ptr<IAudioAPI> IAudioAPI::CreateDeviceFromConfig(AudioType type, sint32 rate, sint32 samplesPerBlock, sint32 bitsPerSample) {
    if (type != AudioType::TV) return nullptr;   // GamePad speaker and Portal aren't output (BotW plays everything on the TV)
    const uint32 channels = tvChannels();
#if defined(_WIN32)
    try {
        auto dev = std::make_unique<XAudio2Device>((uint32)rate, channels, (uint32)samplesPerBlock);
        cafe::log(cafe::Log::Info, "audio: XAudio2, %d Hz, %u channels", rate, channels);
        return dev;
    } catch (const std::exception& e) {
        cafe::log(cafe::Log::Warn, "audio: no sound device (%s), continuing without sound", e.what());
    }
#endif
    return std::make_unique<NullDevice>((uint32)rate, channels, (uint32)samplesPerBlock, (uint32)bitsPerSample);
}

std::unique_ptr<IAudioAPI> IAudioAPI::CreateDeviceFromConfig(AudioType, sint32, sint32, sint32, sint32) {
    return nullptr;   // boot sound: disabled
}
