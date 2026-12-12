#include <ctime>
#include <zlib.h>
#include <algorithm>
// Entry point: botw <base-title-dir> <update-title-dir> [dlc-title-dir] [--trace-hle]
// Each title dir is the folder containing code/, content/ and meta/ (e.g. Cemu's mlc01/usr/title/00050000/101c9400).
#include "Common/precompiled.h"
#include "runtime.h"
#include "settings.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
#include "Cafe/OS/libs/TCL/TCL.h"
#include "config/CemuConfig.h"
#include "Cafe/HW/Latte/Core/LattePerformanceMonitor.h"
#include "Cafe/HW/Latte/Core/LatteDrawProfile.h"
#include <atomic>
extern std::atomic<uint64> g_lastPresentUs;   // LatteRenderTarget.cpp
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
void initGuestBacktraceFilter();
void installCrashHandler();
void dumpImportStats();
void gx2RuntimeInit();
std::string gpuStatusLine();
}
namespace TCL { void TCLInit(); }

using namespace cafe;
namespace fs = std::filesystem;

// 24-bit BMP from top-down RGB rows
static void writeBmp(const fs::path& path, const std::vector<uint8>& rgb, int w, int h) {
    uint32_t rowSize = (uint32_t(w) * 3 + 3) & ~3u, dataSize = rowSize * uint32_t(h);
    uint8_t hdr[54] = {'B', 'M'};
    auto put32 = [&](int o, uint32_t v) { for (int i = 0; i < 4; i++) hdr[o + i] = uint8_t(v >> (8 * i)); };
    put32(2, 54 + dataSize); put32(10, 54); put32(14, 40); put32(18, uint32_t(w)); put32(22, uint32_t(h));
    hdr[26] = 1; hdr[28] = 24; put32(34, dataSize);
    FILE* f = fopen(path.string().c_str(), "wb");
    if (!f) return;
    fwrite(hdr, 1, 54, f);
    std::vector<uint8_t> row(rowSize, 0);
    for (int y = h - 1; y >= 0; y--) {
        const uint8_t* src = &rgb[size_t(y) * w * 3];
        for (int x = 0; x < w; x++) { row[x * 3] = src[x * 3 + 2]; row[x * 3 + 1] = src[x * 3 + 1]; row[x * 3 + 2] = src[x * 3]; }
        fwrite(row.data(), 1, rowSize, f);
    }
    fclose(f);
}

// PNG (8-bit RGB) with zlib
static void writePng(const fs::path& path, const std::vector<uint8>& rgb, int w, int h) {
    std::vector<uint8_t> raw;
    raw.reserve(size_t(h) * (size_t(w) * 3 + 1));
    for (int y = 0; y < h; y++) { raw.push_back(0); raw.insert(raw.end(), &rgb[size_t(y) * w * 3], &rgb[size_t(y) * w * 3] + size_t(w) * 3); }
    uLongf zlen = compressBound(uLong(raw.size()));
    std::vector<uint8_t> z(zlen);
    if (compress2(z.data(), &zlen, raw.data(), uLong(raw.size()), 6) != Z_OK) return;
    z.resize(zlen);
    FILE* f = fopen(path.string().c_str(), "wb");
    if (!f) return;
    auto be32 = [](uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); };
    auto chunk = [&](const char* type, const uint8_t* data, uint32_t len) {
        uint8_t hdr[8]; be32(hdr, len); memcpy(hdr + 4, type, 4);
        fwrite(hdr, 1, 8, f);
        if (len) fwrite(data, 1, len, f);
        uLong crc = crc32(0, hdr + 4, 4);
        if (len) crc = crc32(crc, data, len);
        uint8_t c[4]; be32(c, uint32_t(crc)); fwrite(c, 1, 4, f);
    };
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = {};
    be32(ihdr, uint32_t(w)); be32(ihdr + 4, uint32_t(h)); ihdr[8] = 8; ihdr[9] = 2;
    chunk("IHDR", ihdr, 13);
    chunk("IDAT", z.data(), uint32_t(z.size()));
    chunk("IEND", nullptr, 0);
    fclose(f);
}

// F12 (bindable): screenshots/BotW_<date>_<time>.png next to settings.ini
static void requestUserScreenshot() {
    if (!g_renderer) return;
    g_renderer->RequestScreenshot([](const std::vector<uint8>& rgb, int w, int h, bool mainWindow) -> std::optional<std::string> {
        if (!mainWindow) return std::nullopt;
        fs::create_directories("screenshots");
        char name[96];
        time_t t = time(nullptr);
        strftime(name, sizeof name, "screenshots/BotW_%Y-%m-%d_%H-%M-%S.png", localtime(&t));
        writePng(name, rgb, w, h);
        log(Log::Info, "screenshot saved: %s (%dx%d)", name, w, h);
        return std::nullopt;
    });
}

static void requestScreenshot(int index) {
    if (!g_renderer) return;
    g_renderer->RequestScreenshot([index](const std::vector<uint8>& rgb, int w, int h, bool mainWindow) -> std::optional<std::string> {
        if (!mainWindow) return std::nullopt;
        fs::create_directories("screenshots");
        char name[64];
        snprintf(name, sizeof name, "screenshots/frame_%04d.bmp", index);
        writeBmp(name, rgb, w, h);
        log(Log::Info, "saved %s (%dx%d)", name, w, h);
        return std::nullopt;
    });
}

extern uint32_t g_minSwapInterval; // cemu_glue.cpp

int main(int argc, char** argv) {
    cafe::settingsInit();   // creates settings.ini with defaults on first run
    std::vector<std::string> dirs;
    int runSeconds = 0;
    bool fpsArgGiven = false;
    std::string importFrom;
    int screenshotEvery = 0;   // seconds; 0 = off
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--trace-hle")) g_traceHle = true;
        else if (!strcmp(argv[i], "--headless")) g_rendererEnabled = false;
        else if (!strcmp(argv[i], "--screenshots") && i + 1 < argc) screenshotEvery = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sync-shaders")) GetConfig().async_compile = false;   // never skip draws while shaders compile
        else if (!strcmp(argv[i], "--overlay")) {   // Cemu's FPS / draw call overlay, top left
            GetConfig().overlay.position = ScreenPosition::kTopLeft;
            GetConfig().overlay.fps = true;
            GetConfig().overlay.drawcalls = true;
        }
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) runSeconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--import-save") && i + 1 < argc) importFrom = argv[++i];
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) {   // 30 (default, console speed) or 60
            int fps = atoi(argv[++i]);
            fpsArgGiven = true;
            g_minSwapInterval = fps >= 60 ? 1 : 2;
            if (fps >= 60) log(Log::Warn, "--fps 60: BotW's game logic is tied to its frame rate, so the game runs at double speed");
        }
        else dirs.push_back(argv[i]);
    }
    if (fpsPatchActive() && !fpsArgGiven) {
        // FPS++ sets the swap interval itself and scales game speed to the real frame rate
        g_minSwapInterval = 0;
        log(Log::Info, "FPS++ is built in: frame rate is up to FPS++ and the frame rate cap setting");
    }
    // save import: --import-save <folder>, or one queued from the settings menu (applied before the game starts)
    {
        UserSettings s = settingsGet();
        if (importFrom.empty()) importFrom = s.game.importSave;
        if (!importFrom.empty()) {
            importSave(importFrom);
            if (!s.game.importSave.empty()) { s.game.importSave.clear(); settingsSet(s); }
        }
    }
    // game folders: command line, else settings.ini [game], else (Windows) a folder picker; remembered afterwards
    if (!resolveGameFolders(dirs)) {
        fprintf(stderr, "usage: %s [<base-title-dir> <update-title-dir> [dlc-title-dir]] [--seconds N] [--fps 30|60] [--screenshots N] [--headless] [--sync-shaders] [--overlay] [--trace-hle]\n"
                        "Without folders, the ones saved in settings.ini [game] are used.\n", argv[0]);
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
            dumpGuestThreads();
            std::fflush(stderr);
            std::_Exit(0);
        }).detach();
    }
    if (!memoryInit()) return 1;
    gx2RuntimeInit();
    cafe::sndCoreRegister();   // Cemu's AX audio mixer (needs guest memory for its static data)
    cafe::h264Register();      // Cemu's H.264 decoder library (movies)
    installCrashHandler();
    fsSetTitleRoots({(fs::path(base) / "content").string(), (fs::path(update) / "content").string()},
                    dlc.empty() ? "" : (fs::path(dlc) / "content").string());
    cafe::modsApplyAtStartup();   // mods/<name>/content and aoc over the game files

    LoadedExecutable exe;
    if (!loadExecutable(rpx, exe)) return 1;
    buildFunctionTable(exe.textStart, exe.textEnd);
    resolveImports();
    initGuestBacktraceFilter();

    uint32_t arenaStart = (exe.loadEnd + 0xFFFFF) & ~0xFFFFFu;
    heapInitDefault(arenaStart, MEM2_END);
    threadsInit(exe.sdaBase, exe.sda2Base);

    // argv[0] = "U-King.rpx"
    uint32_t argvArr = runtimeAlloc(16), arg0 = runtimeAlloc(16);
    strcpy((char*)gptr(arg0), "U-King.rpx");
    wr32(argvArr, arg0); wr32(argvArr + 4, 0);

    TCL::TCLInit();
    if (g_rendererEnabled) {
        // window + Vulkan renderer + Cemu's GPU thread, which waits for the game's GX2Init
        if (!windowCreate(1280, 720, "kits-wild-recomp")) return 1;
        if (!InitializeGlobalVulkan()) { log(Log::Error, "Vulkan is not available (no Vulkan driver found)"); return 1; }
        try {
            g_renderer = std::make_unique<VulkanRenderer>();
            VulkanRenderer::GetInstance()->InitializeSurface({1280, 720}, true);
        } catch (const std::exception& e) {
            log(Log::Error, "could not initialise the Vulkan renderer: %s", e.what());
            return 1;
        }
        Latte_Start();
    }

    log(Log::Info, "starting game at %08X (SDA %08X, SDA2 %08X)", exe.entry, exe.sdaBase, exe.sda2Base);
    int rc;
    if (g_rendererEnabled) {
        runMainThread(exe.entry, 1, argvArr, exe.stackSize, false);
        auto lastStatus = std::chrono::steady_clock::now();
        auto lastShot = lastStatus;
        int shotIndex = 0;
        while (!mainThreadFinished()) {
            if (!windowPump()) { log(Log::Info, "window closed"); dumpImportStats(); std::_Exit(0); }
            if (std::chrono::steady_clock::now() - lastStatus > std::chrono::seconds(5)) {
                lastStatus = std::chrono::steady_clock::now();
                log(Log::Info, "status: %s", gpuStatusLine().c_str());
                log(Log::Info, "waits (frame thread first, last 5 s):%s", waitProfileTake(5.0).c_str());
                if (std::string hot = frameHotspotsTake(); !hot.empty())
                    log(Log::Info, "frame thread, where it was (last call site, share of samples):%s", hot.c_str());
                auto& pm = performanceMonitor;
                uint32 prevCycle = (pm.cycleIndex + PERFORMANCE_MONITOR_TRACK_CYCLES - 1) % PERFORMANCE_MONITOR_TRACK_CYCLES;
                log(Log::Info, "gpu: %u frames, %u draws in the last second; shaders compiled VS %u PS %u GS %u",
                    pm.cycle[prevCycle].frameCounter, pm.cycle[prevCycle].drawCallCounter, pm.numCompiledVS, pm.numCompiledPS, pm.numCompiledGS);
                auto ms = [](LattePerfStatTimer& t) { return PPCTimer_tscToMicroseconds(t.getPreviousFrameValue()) / 1000.0; };
                {
                    // where the GPU thread's time goes per second (draw path stages; stages overlap "draw total")
                    uint64 t[drawprof::kStageCount];
                    for (int k = 0; k < drawprof::kStageCount; k++) t[k] = drawprof::g_ticks[k].exchange(0);
                    uint64 draws = drawprof::g_draws.exchange(0), seqs = drawprof::g_sequences.exchange(0);
                    std::string line;
                    char b[96];
                    for (int k = 0; k < drawprof::kStageCount; k++) {
                        snprintf(b, sizeof b, "%s%s %.0f", k ? ", " : "", drawprof::kStageNames[k], PPCTimer_tscToMicroseconds(t[k]) / 5000.0);
                        line += b;
                    }
                    {
                        // GPU commands by time (hex PM4 opcode: 0x2D set context reg, 0x6D set resource, 0x69 ALU const,
                        // 0x36 draw index 2, 0x2E draw auto, 0x6F/0x60s HLE commands; see LattePM4.h)
                        std::vector<std::pair<uint64, int>> it;
                        uint32 counts[256];
                        for (int k = 0; k < 256; k++) { uint64 v = drawprof::g_itTicks[k].exchange(0); counts[k] = drawprof::g_itCount[k].exchange(0); if (v) it.push_back({v, k}); }
                        std::sort(it.rbegin(), it.rend());
                        std::string itLine;
                        for (size_t k = 0; k < it.size() && k < 10; k++) {
                            snprintf(b, sizeof b, "%s%02X %.0f ms (%u)", k ? ", " : "", it[k].second, PPCTimer_tscToMicroseconds(it[k].first) / 5000.0, counts[it[k].second] / 5);
                            itLine += b;
                        }
                        log(Log::Info, "gpu commands, ms per second (count per second): %s", itLine.c_str());
                    }
                    double perDraw = draws ? PPCTimer_tscToMicroseconds(t[drawprof::kDrawTotal]) / double(draws) : 0;
                    if (uint64 a = drawprof::g_dmVbOutside.exchange(0), b = drawprof::g_dmUbOutside.exchange(0), c = drawprof::g_dmUbMisaligned.exchange(0); a | b | c)
                        log(Log::Warn, "direct memory: %llu vertex buffers outside game memory (last %08X), %llu uniform buffers outside (last %08X), %llu misaligned uniform buffers (last %08X)",
                            (unsigned long long)a, drawprof::g_dmLastVbOutside.load(), (unsigned long long)b, drawprof::g_dmLastUbOutside.load(),
                            (unsigned long long)c, drawprof::g_dmLastUbMisaligned.load());
                    log(Log::Info, "draw path, ms per second: %s; %.0f draws/s, %.0f draw groups/s, %.1f us per draw",
                        line.c_str(), draws / 5.0, seqs / 5.0, perDraw);
                }
                log(Log::Info, "gpu thread, last frame: total %.2f ms, idle (waiting for CPU) %.2f ms, fence wait %.2f ms, waiting for async/readback %.2f ms, present %.2f ms",
                    ms(pm.gpuTime_frameTime), ms(pm.gpuTime_idleTime), ms(pm.gpuTime_fenceTime), ms(pm.gpuTime_waitForAsync),
                    g_lastPresentUs.load() / 1000.0);
            }
            if (cafe::screenshotKeyTaken()) requestUserScreenshot();
            if (screenshotEvery > 0 && std::chrono::steady_clock::now() - lastShot > std::chrono::seconds(screenshotEvery)) {
                lastShot = std::chrono::steady_clock::now();
                requestScreenshot(shotIndex++);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        rc = mainThreadResult();
    } else {
        rc = runMainThread(exe.entry, 1, argvArr, exe.stackSize);
    }
    log(Log::Info, "main thread returned %d", rc);
    dumpImportStats();
    return rc;
}
