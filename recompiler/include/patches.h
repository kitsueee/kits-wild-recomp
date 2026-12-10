// Cemu-style code patches (graphic pack "patch_*.asm" / "patches.txt" + rules.txt presets), applied at
// recompile time. The patch text is assembled with Cemu's PPC assembler; the result is a list of writes into
// the game's memory (code and data) plus a code cave image placed at kCaveBase.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace recomp {

constexpr uint32_t kCaveBase = 0x01800000;        // same place Cemu puts code caves
constexpr uint32_t kCaveMaxSize = 0x00400000;
constexpr uint32_t kPatchImportBase = 0x017F0000; // placeholder addresses for import.<lib>.<func> references
constexpr uint32_t kBotwV208Module = 0x6267BFD0;  // Cemu's moduleMatches value for U-King.rpx v208 (BotW 1.5.0)

struct PatchOptions {
    std::vector<std::string> packDirs;                 // one folder per pack (each with rules.txt and patch files)
    std::map<std::string, std::string> presetChoice;   // "pack/category" -> preset name (missing = the pack's default)
    std::map<std::string, double> varOverrides;        // "$var" -> value, applied after presets
};

struct PatchWrite { uint32_t address; std::vector<uint8_t> bytes; std::string where; };

struct PatchResult {
    std::vector<PatchWrite> writes;                    // into the game's own memory (code or data)
    std::vector<uint8_t> cave;                         // code cave image at kCaveBase
    std::vector<uint32_t> caveCodeLabels;              // cave labels that are code entry points (branch targets)
    std::vector<uint32_t> resumePoints;                // game addresses that cave code branches back into
    std::map<uint32_t, std::string> imports;           // placeholder address -> "lib.func"
    std::map<std::string, double> vars;                // final preset variables, for the log
    std::vector<std::string> log, errors;
};

bool loadPatches(const PatchOptions& opt, PatchResult& out);

} // namespace recomp
