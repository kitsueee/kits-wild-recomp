// Stand-in for Cemu's config/ActiveSettings.h (botw-recomp, MIT).
#pragma once
#include "config/CemuConfig.h"

class ActiveSettings {
public:
    static bool AudioOutputOnlyAux() { return false; }
public:
    template <typename... TArgs> static fs::path GetUserDataPath(TArgs&&... a) { return GetPath("userdata", std::forward<TArgs>(a)...); }
    template <typename... TArgs> static fs::path GetCachePath(TArgs&&... a) { return GetPath("cache", std::forward<TArgs>(a)...); }
    template <typename... TArgs> static fs::path GetConfigPath(TArgs&&... a) { return GetPath("config", std::forward<TArgs>(a)...); }
    template <typename... TArgs> static fs::path GetDataPath(TArgs&&... a) { return GetPath("data", std::forward<TArgs>(a)...); }
    static bool RenderUpsideDownEnabled() { return false; }
    static bool WaitForGX2DrawDoneEnabled() { return false; }
    static GraphicAPI GetGraphicsAPI() { return GraphicAPI::kVulkan; }
    static float GetTVGamma() { return 2.2f; }
    static float GetDRCGamma() { return 2.2f; }
    static uint32 GetPersistentId() { return 0x80000001; }
    static bool DumpShadersEnabled() { static bool e = getenv("CAFE_DUMP_SHADERS") != nullptr; return e; }
    static bool DumpTexturesEnabled() { return false; }
    static bool ShaderPreventInfiniteLoopsEnabled() { return false; }
    // Cemu enables this only for two Pac-Man titles; CAFE_FLUSH_CACHE_ON_SWAP=1 forces it (re-hash cached
    // buffer pages every frame) for debugging stale-data issues.
    static bool FlushGPUCacheOnSwap() { static const bool e = getenv("CAFE_FLUSH_CACHE_ON_SWAP") != nullptr; return e; }
    static bool ForceSamplerRoundToPrecision() { return false; }
    static bool AlphaTestBias() { return false; }
private:
    static fs::path GetPath(const char* root) { return fs::path(root); }
    static fs::path GetPath(const char* root, std::string_view p) { return fs::path(root) / fs::path(std::string(p)); }
    template <typename... TArgs> static fs::path GetPath(const char* root, std::string_view f, TArgs&&... a) {
        return fs::path(root) / fs::path(fmt::format(fmt::runtime(f), std::forward<TArgs>(a)...));
    }
};
