// Stand-in for Cemu's GraphicPack2.h (botw-recomp, MIT): no graphic packs are active.
#pragma once
#include "Common/precompiled.h"
#include "Common/FileStream.h"
class RendererOutputShader;
class GraphicPack2 {
public:
    enum class GP_SHADER_TYPE { VERTEX = 0, PIXEL = 1, GEOMETRY = 2 };
    struct TextureRule {
        struct FILTER_SETTINGS {
            enum class MEM1_FILTER { BOTH, INSIDE, OUTSIDE };
            sint32 width = -1, height = -1, depth = -1;
            MEM1_FILTER inMEM1 = MEM1_FILTER::BOTH;
            std::vector<sint32> format_whitelist{}, format_blacklist{}, tilemode_whitelist{}, tilemode_blacklist{};
        } filter_settings;
        struct OVERWRITE_SETTINGS {
            sint32 width = -1, height = -1, depth = -1, format = -1, lod_bias = -1, relative_lod_bias = -1, anistropic_value = -1;
        } overwrite_settings;
    };
    static const std::vector<std::shared_ptr<GraphicPack2>>& GetActiveGraphicPacks() { static std::vector<std::shared_ptr<GraphicPack2>> v; return v; }
    static void WaitUntilReady() {}
    static const std::string* FindCustomShaderSource(uint64, uint64, GP_SHADER_TYPE, bool, bool) { return nullptr; }
    const std::vector<TextureRule>& GetTextureRules() const { static std::vector<TextureRule> v; return v; }
    std::string_view GetName() const { return {}; }
    bool AllowRendertargetSizeOptimization() const { return false; }
    // output shaders: never present since no pack is active; DefaultValue converts to the caller's type
    struct DefaultValue { template <typename T> operator T() const { return T{}; } };
    RendererOutputShader* GetDownscalingShader(bool) const { return nullptr; }
    RendererOutputShader* GetUpscalingShader(bool) const { return nullptr; }
    RendererOutputShader* GetOuputShader(bool) const { return nullptr; }
    DefaultValue GetDownscalingMagFilter() const { return {}; }
    DefaultValue GetUpscalingMagFilter() const { return {}; }
};
