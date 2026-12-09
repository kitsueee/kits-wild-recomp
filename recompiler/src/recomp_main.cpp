// cafe-recomp <file.rpx> <out-dir>: analyse an RPX and write C++ for every function.
#include "codegen.h"
#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: cafe-recomp <file.rpx> <out-dir>\n"); return 2; }
    try {
        auto m = rpx::Module::load(argv[1]);
        recomp::AnalyseOptions ao;
        ao.maxIterations = 200;
        auto A = recomp::analyse(m, ao);
        printf("analysis: %zu functions, %zu jump tables\n", A.functions.size(), A.jumpTables.size());
        recomp::CodegenOptions co;
        co.outDir = argv[2];
        if (getenv("PER_FILE")) co.instructionsPerFile = strtoul(getenv("PER_FILE"), nullptr, 10);
        auto st = recomp::generate(m, A, co);
        printf("functions        : %zu\n", st.functions);
        printf("instructions     : %zu\n", st.instructions);
        printf("files            : %zu\n", st.files);
        printf("import calls     : %zu\n", st.importCalls);
        printf("indirect calls   : %zu\n", st.indirectCalls);
        printf("tail calls       : %zu\n", st.tailCalls);
        printf("switch tables    : %zu\n", st.switchTables);
        printf("fall-throughs    : %zu\n", st.fallthroughs);
        printf("spin-loop hints  : %zu\n", st.spinHints);
        printf("unresolved direct: %zu\n", st.unresolvedBranches);
        size_t unsup = 0;
        for (auto& [k, v] : st.unsupported) unsup += v;
        printf("unsupported      : %zu\n", unsup);
        for (auto& [k, v] : st.unsupported) printf("    %-12s %zu\n", k.c_str(), v);
    } catch (const std::exception& e) { fprintf(stderr, "error: %s\n", e.what()); return 1; }
    return 0;
}
