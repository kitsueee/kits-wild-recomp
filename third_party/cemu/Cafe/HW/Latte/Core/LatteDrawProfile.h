// recomp: per-stage timing of the GPU thread's draw path (not from Cemu). Written by the GPU thread only,
// read and reset by the status log every few seconds.
#pragma once
#include <atomic>
#include <cstdint>

uint64_t PPCTimer_getRawTsc();
uint64_t PPCTimer_tscToMicroseconds(uint64_t us);

namespace drawprof {
enum Stage {
	kDrawTotal,       // everything inside draw_beginSequence/draw_execute/draw_endSequence
	kShaders,         // LatteSHRC_UpdateActiveShaders
	kRenderTargets,   // LatteMRT::UpdateCurrentFBO + ApplyCurrentState
	kTextures,        // LatteTexture_updateTextures
	kUniforms,        // uniform register data
	kIndices,         // index decode/upload
	kBuffers,         // vertex/uniform buffer sync and bindings
	kPipeline,        // pipeline lookup/creation
	kDescriptors,     // descriptor sets
	kRenderPass,      // render pass begin/end
	kVkCalls,         // binds + vkCmdDraw
	kStageCount
};
inline const char* kStageNames[kStageCount] = {"draw total", "shaders", "render targets", "textures", "uniforms",
	"indices", "buffers", "pipeline", "descriptors", "render pass", "vk calls"};
inline std::atomic<uint64_t> g_ticks[kStageCount];
inline std::atomic<uint64_t> g_draws{0}, g_sequences{0};
// direct memory access checks: buffers the imported range doesn't cover, uniform offsets Vulkan can't use
inline std::atomic<uint64_t> g_dmVbOutside{0}, g_dmUbOutside{0}, g_dmUbMisaligned{0};
inline std::atomic<uint32_t> g_dmLastVbOutside{0}, g_dmLastUbOutside{0}, g_dmLastUbMisaligned{0};

struct Scope {
	Stage s; uint64_t t0;
	explicit Scope(Stage st) : s(st), t0(PPCTimer_getRawTsc()) {}
	~Scope() { g_ticks[s].fetch_add(PPCTimer_getRawTsc() - t0, std::memory_order_relaxed); }
};
// time per PM4 command type (indirect buffers excluded: their contents are counted per command)
inline std::atomic<uint64_t> g_itTicks[256];
inline std::atomic<uint32_t> g_itCount[256];
struct ItScope {
	uint32_t code; uint64_t t0;
	explicit ItScope(uint32_t c) : code(c), t0(c == 0x32 /*IT_INDIRECT_BUFFER_PRIV*/ ? 0 : PPCTimer_getRawTsc()) {}
	~ItScope() { if (t0) { g_itTicks[code].fetch_add(PPCTimer_getRawTsc() - t0, std::memory_order_relaxed); g_itCount[code].fetch_add(1, std::memory_order_relaxed); } }
};
} // namespace drawprof
#define DRAWPROF(stage) drawprof::Scope _drawprof_##stage(drawprof::stage)
