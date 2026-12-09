#pragma once
#include "analyse.h"
#include <map>
#include <string>

namespace recomp {

struct CodegenOptions {
    std::string outDir;
    size_t instructionsPerFile = 40000;
};

struct CodegenStats {
    size_t functions = 0, instructions = 0, files = 0;
    std::map<std::string, size_t> unsupported;   // mnemonic/encoding -> count
    size_t importCalls = 0, indirectCalls = 0, tailCalls = 0, switchTables = 0;
    size_t unresolvedBranches = 0, fallthroughs = 0, spinHints = 0;
};

CodegenStats generate(const rpx::Module& m, const Analysis& a, const CodegenOptions& opt);

} // namespace recomp
