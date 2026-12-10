// Function boundary and jump table discovery for Cafe RPX executables.
#include "analyse.h"
#include "ppc_decode.h"
#include <algorithm>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <cstdio>

namespace recomp {

using namespace ppc;

namespace {

struct Ctx {
    const rpx::Module& m;
    const rpx::Section* text;
    uint32_t TS, TE;
    // patched instruction address -> resolved target for HA/LO/ADDR16 relocations
    std::unordered_map<uint32_t, uint32_t> immReloc;
    // data address -> code address for ADDR32 relocations
    std::unordered_map<uint32_t, uint32_t> dataPtr;

    explicit Ctx(const rpx::Module& mod) : m(mod) {
        auto cs = m.codeSections();
        text = nullptr;
        for (auto* s : cs) if (s->name == ".text") text = s;
        if (!text) throw rpx::Error("no .text section");
        TS = text->addr; TE = text->addr + text->size;
        for (auto& r : m.relocations) {
            uint32_t tgt = (r.symbolIndex < m.symbols.size() ? m.symbols[r.symbolIndex].value : 0) + uint32_t(r.addend);
            if (r.type == 4 || r.type == 5 || r.type == 6 || r.type == 3)
                immReloc[r.offset & ~3u] = tgt;
            else if (r.type == 1 && inText(tgt))
                dataPtr[r.offset] = tgt;
        }
    }
    bool inText(uint32_t a) const { return a >= TS && a < TE; }
    uint32_t word(uint32_t a) const {
        const uint8_t* p = &text->data[a - TS];
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }
};

// Detect "lwzx rT,...; mtctr rT; bctr" dispatch through a relocated table of code addresses.
bool detectJumpTable(const Ctx& c, uint32_t bctrPc, JumpTable& out) {
    const int WINDOW = 16;
    uint32_t ctrReg = 99;
    uint32_t tableAddr = 0;
    int bound = -1;
    uint32_t boundReg = 99;
    for (int k = 1; k <= WINDOW; k++) {
        uint32_t pc = bctrPc - 4 * k;
        if (pc < c.TS) break;
        uint32_t w = c.word(pc);
        if (op(w) == 31 && xo10(w) == 467 && spr(w) == SPR_CTR && ctrReg == 99) ctrReg = rS(w);
        else if (op(w) == 31 && xo10(w) == 23 && rD(w) == ctrReg && !tableAddr) {
            // look further back for a relocated immediate naming the table
            for (int j = k + 1; j <= k + WINDOW && bctrPc - 4 * j >= c.TS; j++) {
                auto it = c.immReloc.find(bctrPc - 4 * j);
                if (it != c.immReloc.end() && c.dataPtr.count(it->second)) { tableAddr = it->second; break; }
            }
            if (!tableAddr) return false;
        } else if (op(w) == 10 && tableAddr && bound < 0) { // cmplwi rX, N
            bound = int(uimm(w)) + 1; boundReg = rA(w);
        }
        if (isBCLR(w) || (isB(w) && !lk(w))) break; // left the basic block region
    }
    (void)boundReg;
    if (!tableAddr) return false;
    out.bctrAddr = bctrPc;
    out.tableAddr = tableAddr;
    for (uint32_t a = tableAddr;; a += 4) {
        auto it = c.dataPtr.find(a);
        if (it == c.dataPtr.end()) break;
        if (bound >= 0 && int(out.targets.size()) >= bound) break;
        // case labels live in the same function: reject tables pointing far away (function pointer tables)
        if (it->second + 0x10000 < bctrPc || it->second > bctrPc + 0x10000) return false;
        out.targets.push_back(it->second);
    }
    return !out.targets.empty();
}

// GHS switch pattern: a table of "b case_N" instructions inside the code.
//   cmplwi rI, N ; bgt default ; ... slwi rI,rI,2 ; addis rX,rI,tbl@ha ; addi rX,rX,tbl@l ; mtctr rX ; bctr
//   tbl: b case_0 ; b case_1 ; ...
// targets[] holds the addresses of the table entries (each a "b" instruction).
bool detectBranchTable(const Ctx& c, uint32_t bctrPc, JumpTable& out) {
    const int WINDOW = 12;
    uint32_t ctrReg = 99, table = 0;
    int bound = -1;
    for (int k = 1; k <= WINDOW && bctrPc - 4 * k >= c.TS; k++) {
        uint32_t pc = bctrPc - 4 * k, w = c.word(pc);
        if (ctrReg == 99) {
            if (op(w) == 31 && xo10(w) == 467 && spr(w) == SPR_CTR) ctrReg = rS(w);
            continue;
        }
        if (!table) {
            // addi/addic/ori carrying a relocation that names the word right after the bctr
            auto it = c.immReloc.find(pc);
            if (it != c.immReloc.end() && it->second == bctrPc + 4) table = it->second;
            continue;
        }
        if (table && op(w) == 10 && crfD(w) == 0) { bound = int(uimm(w)) + 1; break; }
        if (isBCLR(w) || (isB(w) && !lk(w)) || isBCCTR(w)) break;
    }
    if (!table) return false;
    out.bctrAddr = bctrPc;
    out.tableAddr = table;
    out.inCode = true;
    for (uint32_t a = table; a < c.TE; a += 4) {
        if (bound >= 0 && int(out.targets.size()) >= bound) break;
        if (!isB(c.word(a)) || lk(c.word(a))) break;
        out.targets.push_back(a);
        if (bound < 0 && out.targets.size() >= 4096) break;
    }
    if (bound >= 0 && int(out.targets.size()) != bound) out.boundMismatch = true;
    return !out.targets.empty();
}

} // namespace

Analysis analyse(const rpx::Module& m, const AnalyseOptions& opt) {
    Ctx c(m);
    Analysis A;
    A.textStart = c.TS; A.textEnd = c.TE;

    // 1. jump tables
    std::unordered_map<uint32_t, size_t> tableAt;
    std::unordered_set<uint32_t> caseTargets;
    for (uint32_t pc = c.TS; pc < c.TE; pc += 4) {
        uint32_t w = c.word(pc);
        if (isBCCTR(w) && !lk(w) && boAlways(w)) {
            JumpTable jt;
            if (detectJumpTable(c, pc, jt) || (jt = JumpTable{}, detectBranchTable(c, pc, jt))) {
                for (auto t : jt.targets) caseTargets.insert(t);
                tableAt[pc] = A.jumpTables.size();
                A.jumpTables.push_back(std::move(jt));
            }
        }
    }

    // 2. seeds
    std::set<uint32_t> seeds;
    std::unordered_map<uint32_t, SeedKind> seedKind;
    auto addSeed = [&](uint32_t a, SeedKind k) {
        if (!c.inText(a) || (a & 3) || (k != SeedKind::Gap && caseTargets.count(a))) return;
        if (seeds.insert(a).second) { A.seedCounts[int(k)]++; seedKind[a] = k; }
    };
    if (opt.seedEntry) addSeed(m.entry, SeedKind::Entry);
    for (uint32_t pc = c.TS; pc < c.TE; pc += 4) {
        uint32_t w = c.word(pc);
        if (isB(w) && lk(w)) addSeed(bTarget(w, pc), SeedKind::Call);
    }
    for (auto& [d, t] : c.dataPtr) addSeed(t, SeedKind::DataPointer);
    for (auto& [pc, t] : c.immReloc) if (c.inText(t)) addSeed(t, SeedKind::CodeAddress);
    for (auto a : opt.extraFunctions) addSeed(a, SeedKind::Manual);

    // 3. explore, then seed gaps, until stable
    std::vector<Function> funcs;
    for (int iter = 0; iter < opt.maxIterations; iter++) {
        funcs.clear();
        std::vector<uint32_t> starts(seeds.begin(), seeds.end());
        std::set<uint32_t> newSeeds; std::vector<std::pair<uint32_t,uint32_t>> branchOut;
        for (size_t i = 0; i < starts.size(); i++) {
            uint32_t start = starts[i];
            uint32_t limit = i + 1 < starts.size() ? starts[i + 1] : c.TE;
            uint32_t maxPc = start;
            std::vector<uint8_t> seen((limit - start) / 4, 0);
            std::deque<uint32_t> work{start};
            bool sawBadWord = false;
            while (!work.empty()) {
                uint32_t pc = work.front(); work.pop_front();
                while (pc < limit) {
                    uint32_t idx = (pc - start) / 4;
                    if (seen[idx]) break;
                    seen[idx] = 1;
                    maxPc = std::max(maxPc, pc);
                    uint32_t w = c.word(pc);
                    if (w == 0) { sawBadWord = true; break; }
                    if (isBCLR(w)) { if (boAlways(w) && !lk(w)) break; }
                    else if (isBCCTR(w)) {
                        if (!lk(w) && boAlways(w)) {
                            auto it = tableAt.find(pc);
                            if (it != tableAt.end())
                                for (auto t : A.jumpTables[it->second].targets) {
                                    if (t >= start && t < limit) work.push_back(t);
                                    else if (!seeds.count(t)) { newSeeds.insert(t); branchOut.push_back({start, t}); }
                                }
                            break;
                        }
                    } else if (isB(w)) {
                        uint32_t t = bTarget(w, pc);
                        if (!lk(w)) {
                            if (t >= start && t < limit) work.push_back(t);
                            else if (c.inText(t) && !seeds.count(t)) { newSeeds.insert(t); branchOut.push_back({start, t}); }
                            break;
                        }
                    } else if (isBC(w)) {
                        uint32_t t = bcTarget(w, pc);
                        if (t >= start && t < limit) work.push_back(t);
                        else if (c.inText(t) && !seeds.count(t)) { newSeeds.insert(t); branchOut.push_back({start, t}); }
                        if (boAlways(w) && !lk(w)) break;
                    } else if (w == 0x7FE00008) break; // trap
                    pc += 4;
                }
            }
            funcs.push_back({start, maxPc + 4, sawBadWord, seedKind[start]});
        }
        // gaps: non-padding code between a function's end and the next start
        for (size_t i = 0; opt.seedGaps && i < funcs.size(); i++) {
            uint32_t a = funcs[i].end;
            uint32_t lim = i + 1 < funcs.size() ? funcs[i + 1].start : c.TE;
            while (a < lim && c.word(a) == 0) a += 4;
            if (a < lim) newSeeds.insert(a);
        }
        if (opt.seedGaps && c.TS < (funcs.empty() ? c.TE : funcs[0].start)) newSeeds.insert(c.TS);
        size_t before = seeds.size();
        if (opt.verbose && iter == 0) { FILE* f = fopen("branchout0.txt", "w"); for (auto& [a, b] : branchOut) fprintf(f, "%08X %08X %d\n", a, b, int(seedKind[a])); fclose(f); }
        for (auto s : newSeeds) addSeed(s, SeedKind::Gap);
        A.iterations = iter + 1;
        if (opt.verbose) fprintf(stderr, "iter %d: %zu functions, %zu new seeds\n", iter, funcs.size(), seeds.size() - before);
        if (seeds.size() == before) break;
    }
    A.functions = std::move(funcs);
    return A;
}

} // namespace recomp
