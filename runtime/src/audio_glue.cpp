// Glue between the runtime and Cemu's snd_core (AX): module registration, the small coreinit pieces it
// uses (host mutexes, guest callbacks on the AX thread) and the volume setting.
#include "Common/precompiled.h"
#include "runtime.h"
#include "settings.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "config/CemuConfig.h"

#include <GLFW/glfw3.h>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace coreinit {
std::recursive_mutex& hostMutexFor(const void* p) {
    static std::mutex s_mapLock;
    static std::unordered_map<const void*, std::unique_ptr<std::recursive_mutex>> s_map;
    std::lock_guard lock(s_mapLock);
    auto& m = s_map[p];
    if (!m) m = std::make_unique<std::recursive_mutex>();
    return *m;
}
}

void PPCCore_executeCallbackInternal(uint32 functionMPTR) {
    PPCContext* ctx = cafe::currentGuestContext();
    if (!ctx) {
        // no guest context on this thread: run it on a temporary one
        PPCCoreCallbackWithArgs(functionMPTR, nullptr, 0);
        return;
    }
    cafe::callGuest(*ctx, functionMPTR);
}

namespace cafe {

namespace {
std::atomic<uint64_t> g_axFrames{0};
std::atomic<int> g_volumeNow{100};
}

void axFrameTick() { g_axFrames++; }
uint64_t axFrameCount() { return g_axFrames.load(); }

// Master volume from the settings, muted while the window is in the background if that's switched on.
// Called from the AX thread every frame; the settings lookup itself is cheap (cached).
int audioVolumeNow() {
    static uint64_t s_tick = 0;
    if ((s_tick++ % 32) == 0) {   // re-evaluate about every 100 ms
        UserSettings s = settingsGet();
        int v = s.audio.mute ? 0 : s.audio.volume;
        if (s.audio.muteInBackground && !windowIsFocused()) v = 0;
        g_volumeNow = v;
    }
    return g_volumeNow.load();
}

void sndCoreRegister() {
    // BotW imports snd_core (the older of the two AX libraries); Cemu implements both on one mixer
    COSModule* m = snd_core::GetModuleSndCore1();
    m->RPLMapped();
    m->rpl_entry(0, coreinit::RplEntryReason::Loaded);
    switch (settingsGet().audio.channels) {
    case 1: GetConfig().tv_channels = kSurround; break;
    case 2: GetConfig().tv_channels = kMono; break;
    default: GetConfig().tv_channels = kStereo; break;
    }
}

} // namespace cafe
