// cafe-recomp <file.rpx> <out-dir> [hooks.txt]: analyse an RPX and write C++ for every function.
// hooks.txt lists guest function addresses (hex, one per line, '#' comments) that get a runtime entry hook.
#include "codegen.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: cafe-recomp <file.rpx> <out-dir> [hooks.txt]\n"); return 2; }
    try {
        auto m = rpx::Module::load(argv[1]);
        recomp::AnalyseOptions ao;
        ao.maxIterations = 200;
        auto A = recomp::analyse(m, ao);
        printf("analysis: %zu functions, %zu jump tables\n", A.functions.size(), A.jumpTables.size());
        recomp::CodegenOptions co;
        co.outDir = argv[2];
        if (getenv("PER_FILE")) co.instructionsPerFile = strtoul(getenv("PER_FILE"), nullptr, 10);
        if (argc >= 4) {
            std::ifstream hf(argv[3]);
            if (!hf) throw std::runtime_error(std::string("cannot open hooks file ") + argv[3]);
            std::string line;
            while (std::getline(hf, line)) {
                line = line.substr(0, line.find('#'));
                std::istringstream ls(line);
                std::string tok;
                if (ls >> tok) co.entryHooks.insert(uint32_t(strtoul(tok.c_str(), nullptr, 16)));
            }
            printf("entry hooks      : %zu\n", co.entryHooks.size());
        }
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
