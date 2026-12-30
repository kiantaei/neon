// =============================================================================
// NEON Engine - graphics quality presets & per-setting graphics configuration
// =============================================================================
// Canonical, platform-independent description of the engine's graphics quality
// presets (Low, Medium, High, Very High, Extra High, Ultra) across every category:
//   - texture quality
//   - shadow quality
//   - anti-aliasing
//   - post-processing
//   - resolution / presentation
//   - visual effects
// Assigning `GraphicsSettings::for_preset(p)` replaces the ENTIRE struct at once,
// guaranteeing no stale values from a previously active preset can survive.
// The GPU renderer and games consume these fields via apply_graphics_settings.
// =============================================================================
#pragma once

#include "core/types.h"

#include <string>
#include <vector>

namespace neon {
namespace render {

struct RenderSettings;

enum class GraphicsQualityPreset : u8 {
    Low = 0,
    Medium = 1,
    High = 2,
    VeryHigh = 3,
    ExtraHigh = 4,
    Custom = 5,
    Ultra = 6
};

struct GraphicsSettings {
    GraphicsQualityPreset preset = GraphicsQualityPreset::ExtraHigh;

    // ---- Texture quality ----
    std::string texture_quality = "extra_high";
    int texture_resolution = 2048;
    f32 anisotropic_filtering = 16.0f;
    bool mipmaps = true;
    bool srgb_textures = true;
    bool normal_maps = true;
    bool emissive_maps = true;

    // ---- Shadow quality ----
    std::string shadow_quality = "extra_high";
    int shadow_map_size = 4096;
    int shadow_pcf_samples = 16;
    f32 shadow_softness = 2.0f;
    f32 shadow_extent = 105.0f; // world-space half-extent of shadow frustum around focus
    bool soft_shadows = true;

    // ---- Anti-aliasing ----
    std::string anti_aliasing = "msaa_4x_fxaa";
    int msaa_samples = 4;       // 0 disables MSAA
    bool fxaa_enabled = true;

    // ---- Post-processing ----
    std::string post_processing = "extra_high";
    bool hdr_enabled = true;
    bool bloom_enabled = true;
    f32 bloom_strength = 0.62f;
    f32 bloom_threshold = 1.05f;
    int bloom_mips = 3;
    std::string tonemapping = "aces";
    f32 vignette = 0.42f;
    f32 chromatic_aberration = 0.12f;

    // ---- Resolution & presentation ----
    int resolution_x = 1920;
    int resolution_y = 1080;
    f32 render_scale = 1.0f;    // internal render target scale relative to client resolution
    bool dynamic_resolution = false;
    f32 min_render_scale = 0.55f;
    f32 target_fps = 60.0f;
    f32 upscale_sharpness = 0.35f;
    bool vsync = true;
    bool fullscreen = false;

    // ---- Visual effects ----
    std::string visual_effects = "extra_high";
    bool volumetric_lighting = true;
    bool water_reflections = true;
    bool wet_road_puddles = true;
    f32 wetness_level = 0.45f;  // minimum wetness floor for asphalt puddles when enabled
    int max_particles = 6000;
    int max_dynamic_lights = 32;
    bool sky_clouds = true;

    // Canonical, freshly-constructed settings for a preset (never returns Custom;
    // unknown input maps to ExtraHigh).
    static GraphicsSettings for_preset(GraphicsQualityPreset p);

    // Recommend a starting preset for detected host hardware (e.g. 8 GB RAM or
    // integrated GPU systems such as Ryzen 5 7520U + Radeon 610M select Low).
    static GraphicsQualityPreset recommended_preset_for_hardware(u64 total_ram_bytes,
                                                                 u32 logical_threads,
                                                                 bool integrated_gpu = false);

    // Apply the still-render budget without changing the scene's camera or lighting.
    void apply_to(RenderSettings& settings) const;
    std::string preset_name() const;
    std::string to_json(bool pretty = false) const;
};

const char* graphics_preset_name(GraphicsQualityPreset p);
GraphicsQualityPreset parse_graphics_preset(const std::string& name, bool* ok = nullptr);
std::vector<std::pair<std::string, std::string>> graphics_preset_options(); // (cli name, label)

// Returns list of human-readable mismatch strings; empty means a == b in EVERY field.
std::vector<std::string> compare_graphics_settings(const GraphicsSettings& actual,
                                                   const GraphicsSettings& expected);

// Serializes a JSON object of per-field differences (actual vs preset) for diagnostics.
std::string graphics_preset_verify_report_json(const GraphicsSettings& applied,
                                               const GraphicsSettings& canonical_preset,
                                               const std::string& previous_preset_name);

} // namespace render
} // namespace neon
