#pragma once
#include "analyse.h"
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace recomp {

struct CodegenOptions {
    std::string outDir;
    size_t instructionsPerFile = 40000;
    // Functions that call ppcEntryHook(ctx, base, address) when they start (from hooks.txt). The runtime can
    // observe the call or run its own code instead of the game's (hook returns true = skip the original).
    std::unordered_set<uint32_t> entryHooks;

    // Code patches (patches.h), already applied to the module's .text before analysis:
    uint32_t caveBase = 0;                                     // code cave: extra code translated with the game
    std::vector<uint8_t> caveBytes;
    std::vector<Function> caveFunctions;                       // from analysing the cave
    std::vector<uint32_t> resumePoints;                        // game addresses cave code jumps back into
    struct ExtraImport { uint32_t address; std::string library, name; };
    std::vector<ExtraImport> patchImports;                     // import.<lib>.<func> placeholders used by patches
    struct MemoryWrite { uint32_t address; std::vector<uint8_t> bytes; };
    std::vector<MemoryWrite> memoryWrites;
    std::unordered_set<uint32_t> patchedCode;                  // game instructions replaced by code patches
    std::vector<std::string> patchPacks;                       // names of the patch packs applied (for the runtime)                     // written into guest memory at startup (data edits + cave)
};

struct CodegenStats {
    size_t functions = 0, instructions = 0, files = 0;
    std::map<std::string, size_t> unsupported;   // mnemonic/encoding -> count
    size_t importCalls = 0, indirectCalls = 0, tailCalls = 0, switchTables = 0;
    size_t unresolvedBranches = 0, fallthroughs = 0, spinHints = 0;
};

CodegenStats generate(const rpx::Module& m, const Analysis& a, const CodegenOptions& opt);

} // namespace recomp
