// cafe-patchcheck <pack folder>...: read Cemu-style code patches (as the recompiler would) and report the result.
#include "patches.h"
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
    for (auto& e : r.errors) printf("ERROR %s\n", e.c_str());
    return ok ? 0 : 1;
}
