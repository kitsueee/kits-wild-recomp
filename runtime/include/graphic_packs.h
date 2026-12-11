// Cemu graphic packs in mods/ (runtime/src/graphic_packs.cpp)
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace cafe {

struct GpTextureRule {
    int width = -1, height = -1, depth = -1;
    int inMem1 = -1;   // -1 either, 0 outside MEM1, 1 inside
    std::vector<int> formats, formatsExcluded, tileModes, tileModesExcluded;
    int overwriteWidth = -1, overwriteHeight = -1, overwriteDepth = -1, overwriteFormat = -1;
    int overwriteLodBias = -1, overwriteRelativeLodBias = -1, overwriteAnisotropy = -1;
};
struct GpShader { uint64_t base, aux; int type; std::string source; };   // type: 0 vertex, 1 pixel, 2 geometry
struct GpPresetCategory { std::string category; std::vector<std::string> presets; std::string active; };
struct GpPackView { std::string name; const std::vector<GpTextureRule>* rules; };

std::vector<GpPackView> graphicPacksActive();   // enabled packs with texture rules, in load order
const std::string* graphicPacksFindShader(uint64_t base, uint64_t aux, int type);
// presets of a mod folder, with the given choices (category -> preset name) applied
std::vector<GpPresetCategory> graphicPackPresets(const std::string& folder, const std::map<std::string, std::string>& choices);

} // namespace cafe
