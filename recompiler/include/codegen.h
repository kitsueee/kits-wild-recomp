#pragma once
#include "analyse.h"
#include <map>
#include <string>
#include <unordered_set>

namespace recomp {

struct CodegenOptions {
    std::string outDir;
    size_t instructionsPerFile = 40000;
    // Functions that call ppcEntryHook(ctx, base, address) when they start (from hooks.txt). The runtime can
    // observe the call or run its own code instead of the game's (hook returns true = skip the original).
    std::unordered_set<uint32_t> entryHooks;
};

struct CodegenStats {
    size_t functions = 0, instructions = 0, files = 0;
    std::map<std::string, size_t> unsupported;   // mnemonic/encoding -> count
    size_t importCalls = 0, indirectCalls = 0, tailCalls = 0, switchTables = 0;
    size_t unresolvedBranches = 0, fallthroughs = 0, spinHints = 0;
};

CodegenStats generate(const rpx::Module& m, const Analysis& a, const CodegenOptions& opt);

} // namespace recomp
