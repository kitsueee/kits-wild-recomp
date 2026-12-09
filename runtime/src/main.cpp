// Entry point: botw <base-title-dir> <update-title-dir> [dlc-title-dir] [--trace-hle]
// Each title dir is the folder containing code/, content/ and meta/ (e.g. Cemu's mlc01/usr/title/00050000/101c9400).
#include "runtime.h"
#include <chrono>
#include <cstdlib>
#include <thread>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace cafe {
void buildFunctionTable(uint32_t textStart, uint32_t textEnd);
void resolveImports();
void installCrashHandler();
void dumpImportStats();
void gx2RuntimeInit();
}

using namespace cafe;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
    std::vector<std::string> dirs;
    int runSeconds = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--trace-hle")) g_traceHle = true;
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) runSeconds = atoi(argv[++i]);
        else dirs.push_back(argv[i]);
    }
    if (dirs.size() < 2) {
        fprintf(stderr, "usage: %s <base-title-dir> <update-title-dir> [dlc-title-dir] [--seconds N] [--trace-hle]\n", argv[0]);
        return 2;
    }
    const std::string base = dirs[0], update = dirs[1], dlc = dirs.size() > 2 ? dirs[2] : "";
    std::string rpx = (fs::path(update) / "code" / "U-King.rpx").string();
    if (!fs::exists(rpx)) { log(Log::Error, "not found: %s", rpx.c_str()); return 1; }

    // --seconds N: stop cleanly after N seconds and print the OS call summary
    if (runSeconds > 0) {
        std::thread([runSeconds] {
            std::this_thread::sleep_for(std::chrono::seconds(runSeconds));
            log(Log::Info, "--seconds %d reached, stopping", runSeconds);
            dumpImportStats();
            std::fflush(stderr);
            std::_Exit(0);
        }).detach();
    }
    if (!memoryInit()) return 1;
    gx2RuntimeInit();
    installCrashHandler();
    fsSetTitleRoots({(fs::path(base) / "content").string(), (fs::path(update) / "content").string()},
                    dlc.empty() ? "" : (fs::path(dlc) / "content").string());

    LoadedExecutable exe;
    if (!loadExecutable(rpx, exe)) return 1;
    buildFunctionTable(exe.textStart, exe.textEnd);
    resolveImports();

    uint32_t arenaStart = (exe.loadEnd + 0xFFFFF) & ~0xFFFFFu;
    heapInitDefault(arenaStart, MEM2_END);
    threadsInit(exe.sdaBase, exe.sda2Base);

    // argv[0] = "U-King.rpx"
    uint32_t argvArr = runtimeAlloc(16), arg0 = runtimeAlloc(16);
    strcpy((char*)gptr(arg0), "U-King.rpx");
    wr32(argvArr, arg0); wr32(argvArr + 4, 0);

    log(Log::Info, "starting game at %08X (SDA %08X, SDA2 %08X)", exe.entry, exe.sdaBase, exe.sda2Base);
    int rc = runMainThread(exe.entry, 1, argvArr, exe.stackSize);
    log(Log::Info, "main thread returned %d", rc);
    dumpImportStats();
    return rc;
}
