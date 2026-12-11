// Stand-in for Cemu's GraphicPack2.h (botw-recomp, MIT): the internal resolution setting is a built-in pack of
// texture rules, and Cemu graphic packs in mods/ add their texture rules and replacement shaders
// (runtime/src/graphic_packs.cpp). Later packs' rules win, as in Cemu, so mods come after the built-in one.
#pragma once
#include "Common/precompiled.h"
#include "Common/FileStream.h"
#include "settings.h"
#include "graphic_packs.h"
#include <algorithm>
#include <cmath>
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
    // The only "pack" is the built-in internal-resolution setting (settings.ini [graphics] resolution):
    // it scales the game's 1280x720 render targets (and the 854x480 GamePad ones), plus their
    // half/quarter/... sized chains used for bloom, blur and reductions, by the chosen factor.
    static const std::vector<std::shared_ptr<GraphicPack2>>& GetActiveGraphicPacks() {
        static std::vector<std::shared_ptr<GraphicPack2>> v = [] {
            std::vector<std::shared_ptr<GraphicPack2>> packs;
            const float scale = cafe::resolutionScaleAtStartup();
            if (scale != 1.0f) {
                auto pack = std::make_shared<GraphicPack2>();
                pack->BuildResolutionRules(scale);
                packs.push_back(pack);
            }
            for (const auto& gp : cafe::graphicPacksActive()) {
                auto pack = std::make_shared<GraphicPack2>();
                pack->m_name = gp.name;
                for (const auto& r : *gp.rules) pack->m_rules.push_back(fromMod(r));
                packs.push_back(pack);
            }
            return packs;
        }();
        return v;
    }
    static void WaitUntilReady() {}
    static const std::string* FindCustomShaderSource(uint64 base, uint64 aux, GP_SHADER_TYPE type, bool, bool isMetal) {
        if (isMetal) return nullptr;
        return cafe::graphicPacksFindShader(base, aux, int(type));
    }
    const std::vector<TextureRule>& GetTextureRules() const { return m_rules; }
    std::string_view GetName() const { return m_name; }
    static TextureRule fromMod(const cafe::GpTextureRule& m) {
        TextureRule r;
        auto& f = r.filter_settings;
        f.width = m.width; f.height = m.height; f.depth = m.depth;
        f.inMEM1 = m.inMem1 < 0 ? TextureRule::FILTER_SETTINGS::MEM1_FILTER::BOTH
                 : m.inMem1 ? TextureRule::FILTER_SETTINGS::MEM1_FILTER::INSIDE : TextureRule::FILTER_SETTINGS::MEM1_FILTER::OUTSIDE;
        f.format_whitelist.assign(m.formats.begin(), m.formats.end());
        f.format_blacklist.assign(m.formatsExcluded.begin(), m.formatsExcluded.end());
        f.tilemode_whitelist.assign(m.tileModes.begin(), m.tileModes.end());
        f.tilemode_blacklist.assign(m.tileModesExcluded.begin(), m.tileModesExcluded.end());
        auto& o = r.overwrite_settings;
        o.width = m.overwriteWidth; o.height = m.overwriteHeight; o.depth = m.overwriteDepth; o.format = m.overwriteFormat;
        o.lod_bias = m.overwriteLodBias; o.relative_lod_bias = m.overwriteRelativeLodBias; o.anistropic_value = m.overwriteAnisotropy;
        return r;
    }
    void BuildResolutionRules(float scale) {
        auto addChain = [&](int baseW, int baseH) {
            for (int d = 1; d <= 32; d *= 2) {
                const int w = (baseW + d - 1) / d;
                const int hExact = (baseH + d - 1) / d;
                if (w < 16) break;
                std::vector<int> heights = {hExact, (hExact + 7) & ~7, (hExact + 15) & ~15, (hExact + 31) & ~31};
                std::sort(heights.begin(), heights.end());
                heights.erase(std::unique(heights.begin(), heights.end()), heights.end());
                for (int h : heights) {
                    TextureRule r;
                    r.filter_settings.width = w;
                    r.filter_settings.height = h;
                    r.overwrite_settings.width = (sint32)std::lround(w * scale);
                    r.overwrite_settings.height = (sint32)std::lround(h * scale);
                    m_rules.push_back(r);
                }
            }
        };
        addChain(1280, 720);   // TV image and its reduction chain
        addChain(854, 480);    // GamePad image
    }
    std::vector<TextureRule> m_rules;
    std::string m_name = "Internal resolution";
public:
    bool AllowRendertargetSizeOptimization() const { return false; }
    // output shaders: never present since no pack is active; DefaultValue converts to the caller's type
    struct DefaultValue { template <typename T> operator T() const { return T{}; } };
    RendererOutputShader* GetDownscalingShader(bool) const { return nullptr; }
    RendererOutputShader* GetUpscalingShader(bool) const { return nullptr; }
    RendererOutputShader* GetOuputShader(bool) const { return nullptr; }
    DefaultValue GetDownscalingMagFilter() const { return {}; }
    DefaultValue GetUpscalingMagFilter() const { return {}; }
};
