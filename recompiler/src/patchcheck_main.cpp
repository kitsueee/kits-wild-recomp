// cafe-patchcheck <pack folder>...: read Cemu-style code patches (as the recompiler would) and report the result.
#include "patches.h"
#include "analyse.h"
#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: cafe-patchcheck <pack folder>...\n"); return 2; }
    recomp::PatchOptions opt;
    for (int i = 1; i < argc; i++) opt.packDirs.push_back(argv[i]);
    recomp::PatchResult r;
    bool ok = recomp::loadPatches(opt, r);
    for (auto& l : r.log) printf("%s\n", l.c_str());
    for (auto& [k, v] : r.vars) printf("  %s = %g\n", k.c_str(), v);
    printf("writes into the game:\n");
    for (auto& w : r.writes) printf("  %08X  %zu bytes  (%s)\n", w.address, w.bytes.size(), w.where.c_str());
    printf("code cave: %zu bytes at %08X, %zu entry labels\n", r.cave.size(), recomp::kCaveBase, r.caveCodeLabels.size());
    for (uint32_t a : r.resumePoints) printf("  resume point in the game: %08X\n", a);
    for (auto& [a, n] : r.imports) printf("  import %s -> %08X\n", n.c_str(), a);
    if (!r.cave.empty() && r.errors.empty()) {
        // translate-time view of the cave: the functions the recompiler will emit for it
        rpx::Module cm;
        rpx::Section cs;
        cs.name = ".text"; cs.type = 1; cs.flags = 0x6; cs.addr = recomp::kCaveBase;
        cs.size = uint32_t(r.cave.size()); cs.data = r.cave;
        cm.sections.push_back(cs);
        recomp::AnalyseOptions ao;
        ao.extraFunctions = r.caveCodeLabels; ao.seedGaps = false; ao.seedEntry = false; ao.maxIterations = 50;
        auto A = recomp::analyse(cm, ao);
        size_t words = 0;
        for (auto& f : A.functions) words += f.size() / 4;
        printf("cave functions: %zu (%zu instructions)\n", A.functions.size(), words);
        for (auto& f : A.functions) printf("  %08X..%08X%s\n", f.start, f.end, f.hitZeroWord ? "  (ran into a zero word)" : "");
        // branches from the cave into the game: these must land on function starts after splitting
        for (auto& f : A.functions)
            for (uint32_t pc = f.start; pc < f.end; pc += 4) {
                const uint8_t* b = &r.cave[pc - recomp::kCaveBase];
                uint32_t w = uint32_t(b[0]) << 24 | b[1] << 16 | b[2] << 8 | b[3];
                if ((w >> 26) != 18) continue;
                int32_t li = int32_t(w & 0x03FFFFFC); if (li & 0x02000000) li -= 0x04000000;
                uint32_t t = (w & 2) ? uint32_t(li) : pc + li;
                if (t >= recomp::kCaveBase && t < recomp::kCaveBase + r.cave.size()) continue;
                printf("  cave %08X -> %08X %s%s\n", pc, t, (w & 1) ? "(call)" : "(jump)", r.imports.count(t) ? " import" : "");
            }
    }
    for (auto& e : r.errors) printf("ERROR %s\n", e.c_str());
    return ok ? 0 : 1;
}
