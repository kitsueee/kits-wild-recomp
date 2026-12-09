// Stand-in for Cemu's config/CemuConfig.h (botw-recomp, MIT): only the settings the renderer reads,
// with Cemu's default values.
#pragma once
#include "Common/precompiled.h"
#include "config/ConfigValue.h"

enum UpscalingFilter { kLinearFilter, kBicubicFilter, kBicubicHermiteFilter, kNearestNeighborFilter };
enum FullscreenScaling { kKeepAspectRatio, kStretch };
enum class ScreenPosition { kDisabled = 0, kTopLeft, kTopCenter, kTopRight, kBottomLeft, kBottomCenter, kBottomRight };
enum class AccurateShaderMulOption { False = 0, True = 1 };
enum AudioChannels { kMono = 0, kStereo, kSurround };
enum class GraphicAPI { kOpenGL = 0, kVulkan, kMetal };

struct CemuConfig {
    ConfigValue<bool> play_boot_sound{false};
    ConfigValue<int> vsync{0};
    ConfigValue<bool> async_compile{true};
    ConfigValue<bool> force_mesh_shaders{false};
    ConfigValue<float> userDisplayGamma{2.2f};
    ConfigValue<bool> vk_accurate_barriers{true};
    struct { ScreenPosition position = ScreenPosition::kDisabled; uint32 text_color = 0xFFFFFFFF; sint32 text_scale = 100;
             bool fps = true, drawcalls = false, cpu_usage = false, cpu_per_core_usage = false, ram_usage = false, vram_usage = false, debug = false; } overlay{};
    struct { ScreenPosition position = ScreenPosition::kTopLeft; uint32 text_color = 0xFFFFFFFF; sint32 text_scale = 100;
             bool controller_profiles = true, controller_battery = false, shader_compiling = true, friends = true; } notification{};
    AudioChannels tv_channels = kStereo, pad_channels = kStereo;
    ConfigValue<sint32> tv_volume{50}, pad_volume{0};
    ConfigValue<sint32> upscale_filter{kBicubicFilter};
    ConfigValue<sint32> downscale_filter{kLinearFilter};
    ConfigValue<sint32> fullscreen_scaling{kKeepAspectRatio};
    ConfigValue<std::string> gpu_capture_dir{""};
    ConfigValue<bool> framebuffer_fetch{true};
    ConfigValue<GraphicAPI> graphic_api{GraphicAPI::kVulkan};
    std::array<uint8, 16> vk_graphic_device_uuid{};
};
CemuConfig& GetConfig();
