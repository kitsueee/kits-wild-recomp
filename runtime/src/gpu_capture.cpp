// GPU frame capture for debugging (F9 in the game window).
//
// Records, for one frame, every draw the GPU core executes: primitive, counts, the active vertex/pixel
// shader hashes (they match the file names written by CAFE_DUMP_SHADERS), and every vertex buffer and
// vertex-shader uniform block that is bound, with the first values decoded as floats and counts of
// NaN / infinite / huge values across the whole buffer. Output: capture/capture_NNN.txt.
// The data comes from the game's memory, so captures stay on the user's machine.
#include "Common/precompiled.h"
#include "runtime.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace {
enum : int { IDLE = 0, REQUESTED = 1, CAPTURING = 2 };
std::atomic<int> s_state{IDLE};
FILE* s_file = nullptr;
uint32 s_drawIndex = 0;
int s_captureNumber = 0;

constexpr uint32 kScanLimit = 256 * 1024;   // bytes scanned per buffer for bad values
constexpr int kShowFloats = 16;             // values printed per buffer

float readF32(uint32 addr) {
    uint32 w = _swapEndianU32(*(uint32*)memory_getPointerFromPhysicalOffset(addr));
    float f; memcpy(&f, &w, 4); return f;
}

void describeBuffer(const char* kind, int index, uint32 addr, uint32 size, uint32 stride) {
    fprintf(s_file, "    %s%d addr %08x size %u", kind, index, addr, size);
    if (stride) fprintf(s_file, " stride %u", stride);
    if (!addr || !size || addr >= 0xFFFF0000u) { fprintf(s_file, "\n"); return; }
    uint32 scan = std::min(size, kScanLimit) & ~3u;
    uint32 nan = 0, inf = 0, huge = 0;
    for (uint32 o = 0; o < scan; o += 4) {
        float f = readF32(addr + o);
        if (std::isnan(f)) nan++; else if (std::isinf(f)) inf++; else if (std::fabs(f) > 1e7f) huge++;
    }
    fprintf(s_file, " | scanned %u words: nan %u inf %u huge %u\n      first:", scan / 4, nan, inf, huge);
    for (int i = 0; i < kShowFloats && uint32(i * 4) < scan; i++) fprintf(s_file, " %g", readF32(addr + i * 4));
    fprintf(s_file, "\n");
}
}

namespace cafe {
void gpuCaptureRequest() {
    int expected = IDLE;
    if (s_state.compare_exchange_strong(expected, REQUESTED)) log(Log::Info, "capture: armed, starting at the next frame");
}
}

// Called by the GPU core (LatteCommandProcessor.cpp) when the game requests a buffer swap.
void gpuCaptureFrameBoundary() {
    int st = s_state.load();
    if (st == CAPTURING) {
        fprintf(s_file, "# end of frame, %u draws\n", s_drawIndex);
        fclose(s_file); s_file = nullptr;
        s_state = IDLE;
        cafe::log(cafe::Log::Info, "capture: wrote capture/capture_%03d.txt (%u draws)", s_captureNumber, s_drawIndex);
        s_captureNumber++;
    } else if (st == REQUESTED) {
        std::error_code ec;
        std::filesystem::create_directories("capture", ec);
        char name[64];
        for (;; s_captureNumber++) {
            snprintf(name, sizeof name, "capture/capture_%03d.txt", s_captureNumber);
            if (!std::filesystem::exists(name)) break;
        }
        s_file = fopen(name, "w");
        if (!s_file) { cafe::log(cafe::Log::Warn, "capture: cannot write %s", name); s_state = IDLE; return; }
        s_drawIndex = 0;
        fprintf(s_file, "# GPU capture: one frame. Shader hashes match userdata/dump/shaders/<base>_<aux>_vs.txt\n");
        s_state = CAPTURING;
    }
}

// Called by the GPU core after each draw has been handed to the renderer.
void gpuCaptureDraw(uint32 count, uint32 instances, uint32 baseVertex, uint32 baseInstance, bool indexed) {
    if (s_state.load() != CAPTURING || !s_file) return;
    const uint32* r = LatteGPUState.contextRegister;
    LatteDecompilerShader* vs = LatteSHRC_GetActiveVertexShader();
    LatteDecompilerShader* ps = LatteSHRC_GetActivePixelShader();
    fprintf(s_file, "draw %u: prim %u count %u instances %u baseVertex %u baseInstance %u %s | cb0 %08x\n",
            s_drawIndex++, r[mmVGT_PRIMITIVE_TYPE], count, instances, baseVertex, baseInstance,
            indexed ? "indexed" : "auto", r[mmCB_COLOR0_BASE]);
    fprintf(s_file, "  vs %016llx_%016llx ps %016llx_%016llx%s\n",
            (unsigned long long)(vs ? vs->baseHash : 0), (unsigned long long)(vs ? vs->auxHash : 0),
            (unsigned long long)(ps ? ps->baseHash : 0), (unsigned long long)(ps ? ps->auxHash : 0),
            LatteGPUState.activeShaderHasError ? " SHADER-ERROR" : "");
    for (int i = 0; i < 16; i++) {
        const uint32* vb = r + mmSQ_VTX_ATTRIBUTE_BLOCK_START + i * 7;
        if (vb[0]) describeBuffer("vb", i, vb[0], vb[1] + 1, (vb[2] >> 11) & 0xFFFF);
    }
    bool registerUniforms = LatteGPUState.contextNew.SQ_CONFIG.get_DX9_CONSTS();
    if (registerUniforms) {
        const float* c = (const float*)(r + mmSQ_ALU_CONSTANT0_0 + 0x400);
        fprintf(s_file, "    vs uniform registers c0-c7:");
        for (int i = 0; i < 32; i++) fprintf(s_file, " %g", c[i]);
        fprintf(s_file, "\n");
    } else {
        for (int i = 0; i < 16; i++) {
            uint32 addr = r[mmSQ_VTX_UNIFORM_BLOCK_START + i * 7 + 0];
            uint32 size = r[mmSQ_VTX_UNIFORM_BLOCK_START + i * 7 + 1] + 1;
            if (addr) describeBuffer("vs-ub", i, addr, size, 0);
        }
    }
}
