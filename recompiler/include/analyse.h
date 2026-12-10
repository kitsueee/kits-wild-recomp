#pragma once
#include "rpx/rpx.h"
#include <array>
#include <vector>

namespace recomp {

enum class SeedKind { Entry, Call, DataPointer, CodeAddress, Gap, Manual, Count };

struct Function {
    uint32_t start, end;   // [start, end)
    bool hitZeroWord;      // a path ran into a zero word (possible bad boundary)
    SeedKind kind;
    uint32_t size() const { return end - start; }
};

struct JumpTable {
    uint32_t bctrAddr = 0, tableAddr = 0;
    std::vector<uint32_t> targets;
    bool inCode = false;        // GHS table of 'b' instructions
    bool boundMismatch = false; // table shorter than the cmplwi bound
};

struct AnalyseOptions {
    std::vector<uint32_t> extraFunctions;
    int maxIterations = 16;
    bool verbose = false;
    bool seedGaps = true;      // treat non-zero words after a function as new code (off for code caves, which hold data)
    bool seedEntry = true;
};

struct Analysis {
    uint32_t textStart = 0, textEnd = 0;
    std::vector<Function> functions;
    std::vector<JumpTable> jumpTables;
    std::array<size_t, size_t(SeedKind::Count)> seedCounts{};
    int iterations = 0;
};

Analysis analyse(const rpx::Module& m, const AnalyseOptions& opt = {});

} // namespace recomp
