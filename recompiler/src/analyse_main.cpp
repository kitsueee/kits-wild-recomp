// cafe-analyse <file.rpx> <out.txt>: find functions and jump tables, write a list.
#include "analyse.h"
#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: cafe-analyse <file.rpx> <functions.txt>\n"); return 2; }
    try {
        auto m = rpx::Module::load(argv[1]);
        recomp::AnalyseOptions opt; opt.verbose = getenv("VERBOSE") != nullptr; if (getenv("ITERS")) opt.maxIterations = atoi(getenv("ITERS"));
        auto A = recomp::analyse(m, opt);
        uint64_t covered = 0, suspicious = 0;
        uint32_t biggest = 0, biggestAt = 0;
        for (auto& f : A.functions) {
            covered += f.size();
            if (f.hitZeroWord) suspicious++;
            if (f.size() > biggest) { biggest = f.size(); biggestAt = f.start; }
        }
        const char* kinds[] = {"entry", "bl target", "pointer in data", "address in code", "gap", "manual"};
        printf("iterations       : %d\n", A.iterations);
        for (int k = 0; k < int(recomp::SeedKind::Count); k++) printf("seeds %-16s: %zu\n", kinds[k], A.seedCounts[k]);
        printf("functions        : %zu\n", A.functions.size());
        size_t inCode = 0, mism = 0; for (auto& j : A.jumpTables) { inCode += j.inCode; mism += j.boundMismatch; }
        printf("jump tables      : %zu (%zu branch tables in code, %zu bound mismatches)\n", A.jumpTables.size(), inCode, mism);
        printf("text covered     : %.3f%% (%llu of %u bytes)\n", 100.0 * covered / (A.textEnd - A.textStart),
               (unsigned long long)covered, A.textEnd - A.textStart);
        printf("hit zero word    : %llu functions\n", (unsigned long long)suspicious);
        printf("largest function : 0x%08X (%u bytes)\n", biggestAt, biggest);
        FILE* o = fopen(argv[2], "w");
        if (!o) return 1;
        for (auto& f : A.functions) fprintf(o, "F %08X %X %d%s\n", f.start, f.size(), int(f.kind), f.hitZeroWord ? " zero" : "");
        for (auto& j : A.jumpTables) {
            fprintf(o, "J %08X %08X %zu", j.bctrAddr, j.tableAddr, j.targets.size());
            for (auto t : j.targets) fprintf(o, " %08X", t);
            fprintf(o, "\n");
        }
        fclose(o);
    } catch (const std::exception& e) { fprintf(stderr, "error: %s\n", e.what()); return 1; }
    return 0;
}
