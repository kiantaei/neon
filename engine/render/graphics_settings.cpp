#include "render/graphics_settings.h"
#include "render/render_types.h"

#include <cmath>
#include <cstdio>
#include <sstream>

namespace neon {
namespace render {

const char* graphics_preset_name(GraphicsQualityPreset p) {
    switch (p) {
        case GraphicsQualityPreset::Low: return "Low";
        case GraphicsQualityPreset::Medium: return "Medium";
        case GraphicsQualityPreset::High: return "High";
        case GraphicsQualityPreset::VeryHigh: return "Very High";
        case GraphicsQualityPreset::ExtraHigh: return "Extra High";
        case GraphicsQualityPreset::Ultra: return "Ultra";
        case GraphicsQualityPreset::Custom: return "Custom";
    }
    return "Extra High";
}

GraphicsQualityPreset parse_graphics_preset(const std::string& name, bool* ok) {
    std::string s;
    for (char c : name) {
        if (c == ' ' || c == '-' || c == '_') continue;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        s.push_back(c);
    }
    GraphicsQualityPreset r = GraphicsQualityPreset::ExtraHigh;
    bool found = true;
    if (s == "low" || s == "0") r = GraphicsQualityPreset::Low;
    else if (s == "medium" || s == "med" || s == "1") r = GraphicsQualityPreset::Medium;
    else if (s == "high" || s == "2") r = GraphicsQualityPreset::High;
    else if (s == "veryhigh" || s == "3") r = GraphicsQualityPreset::VeryHigh;
    else if (s == "extrahigh" || s == "extra" || s == "4") r = GraphicsQualityPreset::ExtraHigh;
    else if (s == "ultra" || s == "6") r = GraphicsQualityPreset::Ultra;
    else found = false;
    if (ok) *ok = found;
    return r;
}

std::vector<std::pair<std::string, std::string>> graphics_preset_options() {
    return {{"low", "Low"}, {"medium", "Medium"}, {"high", "High"},
            {"very_high", "Very High"}, {"extra_high", "Extra High"}, {"ultra", "Ultra"}};
}

void GraphicsSettings::apply_to(RenderSettings& settings) const {
    if (preset == GraphicsQualityPreset::Custom) return;
    settings.width = resolution_x;
    settings.height = resolution_y;
    settings.soft_shadows_enabled = soft_shadows;
    settings.ray_traced_shadows = true;
    settings.indirect_diffuse = preset == GraphicsQualityPreset::ExtraHigh ||
                                preset == GraphicsQualityPreset::Ultra;
    settings.shadow_rays_per_light = settings.indirect_diffuse ? 4 : 1;
    switch (preset) {
        case GraphicsQualityPreset::Low: settings.samples_per_pixel = 1; break;
        case GraphicsQualityPreset::Medium: settings.samples_per_pixel = 2; break;
        case GraphicsQualityPreset::High: settings.samples_per_pixel = 4; break;
        case GraphicsQualityPreset::VeryHigh: settings.samples_per_pixel = 8; break;
        case GraphicsQualityPreset::ExtraHigh: settings.samples_per_pixel = 16; break;
        case GraphicsQualityPreset::Ultra:
            settings.samples_per_pixel = 32;
            settings.max_bounces = 8;
            settings.tonemap = TonemapOperator::Aces;
            break;
        case GraphicsQualityPreset::Custom: break;
    }
}

std::string GraphicsSettings::preset_name() const {
    return graphics_preset_name(preset);
}

GraphicsQualityPreset GraphicsSettings::recommended_preset_for_hardware(u64 total_ram_bytes,
                                                                        u32 logical_threads,
                                                                        bool integrated_gpu) {
    constexpr u64 kGiB = 1024ULL * 1024ULL * 1024ULL;
    if (total_ram_bytes > 0 && total_ram_bytes <= 10ULL * kGiB) {
        return GraphicsQualityPreset::Low;
    }
    if (integrated_gpu) {
        if (logical_threads <= 8 || (total_ram_bytes > 0 && total_ram_bytes <= 12ULL * kGiB)) {
            return GraphicsQualityPreset::Low;
        }
        return GraphicsQualityPreset::Medium;
    }
    if (logical_threads <= 6) {
        return GraphicsQualityPreset::Medium;
    }
    if (logical_threads <= 12 || (total_ram_bytes > 0 && total_ram_bytes <= 16ULL * kGiB)) {
        return GraphicsQualityPreset::High;
    }
    return GraphicsQualityPreset::ExtraHigh;
}

GraphicsSettings GraphicsSettings::for_preset(GraphicsQualityPreset p) {
    GraphicsSettings s;
    switch (p) {
        case GraphicsQualityPreset::Low: {
            s.preset = p;
            s.texture_quality = "low";
            s.texture_resolution = 256;
            s.anisotropic_filtering = 1.0f;
            s.mipmaps = false;
            s.srgb_textures = true;
            s.normal_maps = false;
            s.emissive_maps = true;

            s.shadow_quality = "low";
            s.shadow_map_size = 1024;
            s.shadow_pcf_samples = 4;
            s.shadow_softness = 1.2f;
            s.shadow_extent = 55.0f;
            s.soft_shadows = false;

            s.anti_aliasing = "off";
            s.msaa_samples = 0;
            s.fxaa_enabled = false;

            s.post_processing = "low";
            s.hdr_enabled = true;
            s.bloom_enabled = false;
            s.bloom_strength = 0.25f;
            s.bloom_threshold = 1.40f;
            s.bloom_mips = 1;
            s.tonemapping = "aces";
            s.vignette = 0.0f;
            s.chromatic_aberration = 0.0f;

            s.resolution_x = 1280;
            s.resolution_y = 720;
            s.render_scale = 0.75f;
            s.dynamic_resolution = true;
            s.min_render_scale = 0.55f;
            s.target_fps = 60.0f;
            s.upscale_sharpness = 0.40f;
            s.vsync = false;
            s.fullscreen = false;

            s.visual_effects = "low";
            s.volumetric_lighting = false;
            s.water_reflections = false;
            s.wet_road_puddles = false;
            s.wetness_level = 0.0f;
            s.max_particles = 600;
            s.max_dynamic_lights = 8;
            s.sky_clouds = false;
            break;
        }
        case GraphicsQualityPreset::Medium: {
            s.preset = p;
            s.texture_quality = "medium";
            s.texture_resolution = 512;
            s.anisotropic_filtering = 4.0f;
            s.mipmaps = true;
            s.srgb_textures = true;
            s.normal_maps = true;
            s.emissive_maps = true;

            s.shadow_quality = "medium";
            s.shadow_map_size = 1536;
            s.shadow_pcf_samples = 8;
            s.shadow_softness = 1.6f;
            s.shadow_extent = 68.0f;
            s.soft_shadows = true;

            s.anti_aliasing = "fxaa";
            s.msaa_samples = 0;
            s.fxaa_enabled = true;

            s.post_processing = "medium";
            s.hdr_enabled = true;
            s.bloom_enabled = true;
            s.bloom_strength = 0.40f;
            s.bloom_threshold = 1.25f;
            s.bloom_mips = 2;
            s.tonemapping = "aces";
            s.vignette = 0.25f;
            s.chromatic_aberration = 0.0f;

            s.resolution_x = 1280;
            s.resolution_y = 720;
            s.render_scale = 0.9f;
            s.vsync = false;
            s.fullscreen = false;

            s.visual_effects = "medium";
            s.volumetric_lighting = false;
            s.water_reflections = true;
            s.wet_road_puddles = true;
            s.wetness_level = 0.15f;
            s.max_particles = 1500;
            s.max_dynamic_lights = 16;
            s.sky_clouds = true;
            break;
        }
        case GraphicsQualityPreset::High: {
            s.preset = p;
            s.texture_quality = "high";
            s.texture_resolution = 1024;
            s.anisotropic_filtering = 8.0f;
            s.mipmaps = true;
            s.srgb_textures = true;
            s.normal_maps = true;
            s.emissive_maps = true;

            s.shadow_quality = "high";
            s.shadow_map_size = 2048;
            s.shadow_pcf_samples = 12;
            s.shadow_softness = 2.2f;
            s.shadow_extent = 85.0f;
            s.soft_shadows = true;

            s.anti_aliasing = "msaa_2x_fxaa";
            s.msaa_samples = 2;
            s.fxaa_enabled = true;

            s.post_processing = "high";
            s.hdr_enabled = true;
            s.bloom_enabled = true;
            s.bloom_strength = 0.55f;
            s.bloom_threshold = 1.10f;
            s.bloom_mips = 3;
            s.tonemapping = "aces";
            s.vignette = 0.50f;
            s.chromatic_aberration = 0.0f;

            s.resolution_x = 1280;
            s.resolution_y = 720;
            s.render_scale = 1.0f;
            s.vsync = false;
            s.fullscreen = false;

            s.visual_effects = "high";
            s.volumetric_lighting = true;
            s.water_reflections = true;
            s.wet_road_puddles = true;
            s.wetness_level = 0.25f;
            s.max_particles = 3500;
            s.max_dynamic_lights = 24;
            s.sky_clouds = true;
            break;
        }
        case GraphicsQualityPreset::VeryHigh: {
            s.preset = p;
            s.texture_quality = "very_high";
            s.texture_resolution = 1536;
            s.anisotropic_filtering = 16.0f;
            s.mipmaps = true;
            s.srgb_textures = true;
            s.normal_maps = true;
            s.emissive_maps = true;

            s.shadow_quality = "very_high";
            s.shadow_map_size = 3072;
            s.shadow_pcf_samples = 16;
            s.shadow_softness = 2.0f;
            s.shadow_extent = 98.0f;
            s.soft_shadows = true;

            s.anti_aliasing = "msaa_4x_fxaa";
            s.msaa_samples = 4;
            s.fxaa_enabled = true;

            s.post_processing = "very_high";
            s.hdr_enabled = true;
            s.bloom_enabled = true;
            s.bloom_strength = 0.58f;
            s.bloom_threshold = 1.08f;
            s.bloom_mips = 3;
            s.tonemapping = "aces";
            s.vignette = 0.46f;
            s.chromatic_aberration = 0.08f;

            s.resolution_x = 1600;
            s.resolution_y = 900;
            s.render_scale = 1.0f;
            s.vsync = true;
            s.fullscreen = false;

            s.visual_effects = "very_high";
            s.volumetric_lighting = true;
            s.water_reflections = true;
            s.wet_road_puddles = true;
            s.wetness_level = 0.35f;
            s.max_particles = 5000;
            s.max_dynamic_lights = 28;
            s.sky_clouds = true;
            break;
        }
        case GraphicsQualityPreset::Ultra:
        case GraphicsQualityPreset::ExtraHigh:
        default: {
            s.preset = p == GraphicsQualityPreset::Ultra ? p : GraphicsQualityPreset::ExtraHigh;
            s.texture_quality = "extra_high";
            s.texture_resolution = 2048;
            s.anisotropic_filtering = 16.0f;
            s.mipmaps = true;
            s.srgb_textures = true;
            s.normal_maps = true;
            s.emissive_maps = true;

            s.shadow_quality = "extra_high";
            s.shadow_map_size = 4096;
            s.shadow_pcf_samples = 16;
            s.shadow_softness = 2.0f;
            s.shadow_extent = 105.0f;
            s.soft_shadows = true;

            s.anti_aliasing = "msaa_4x_fxaa";
            s.msaa_samples = 4;
            s.fxaa_enabled = true;

            s.post_processing = "extra_high";
            s.hdr_enabled = true;
            s.bloom_enabled = true;
            s.bloom_strength = 0.62f;
            s.bloom_threshold = 1.05f;
            s.bloom_mips = 3;
            s.tonemapping = "aces";
            s.vignette = 0.42f;
            s.chromatic_aberration = 0.12f;

            s.resolution_x = 1920;
            s.resolution_y = 1080;
            s.render_scale = 1.0f;
            s.vsync = true;
            s.fullscreen = false;

            s.visual_effects = "extra_high";
            s.volumetric_lighting = true;
            s.water_reflections = true;
            s.wet_road_puddles = true;
            s.wetness_level = 0.45f;
            s.max_particles = 6000;
            s.max_dynamic_lights = 32;
            s.sky_clouds = true;
            break;
        }
    }
    return s;
}

static std::string json_escape(const std::string& in) {
    std::string out;
    for (char c : in) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else out.push_back(c);
    }
    return out;
}

static std::string num(f32 v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.3f", static_cast<double>(v));
    std::string r(buf);
    while (!r.empty() && r.back() == '0') r.pop_back();
    if (!r.empty() && r.back() == '.') r.push_back('0');
    return r;
}

std::string GraphicsSettings::to_json(bool pretty) const {
    std::ostringstream o;
    const char* nl = pretty ? "\n" : "";
    const char* ind = pretty ? "  " : "";
    const char* sep = pretty ? ": " : ":";
    auto q = [](const std::string& s) { return "\"" + json_escape(s) + "\""; };
    o << "{" << nl;
    auto field = [&](const char* k, const std::string& val, bool last = false) {
        o << ind << q(k) << sep << val << (last ? "" : ",") << nl;
    };
    field("preset", q(preset_name()));
    field("preset_id", num(static_cast<f32>(static_cast<int>(preset))));
    field("texture_quality", q(texture_quality));
    field("texture_resolution", std::to_string(texture_resolution));
    field("anisotropic_filtering", num(anisotropic_filtering));
    field("mipmaps", mipmaps ? "true" : "false");
    field("srgb_textures", srgb_textures ? "true" : "false");
    field("normal_maps", normal_maps ? "true" : "false");
    field("emissive_maps", emissive_maps ? "true" : "false");
    field("shadow_quality", q(shadow_quality));
    field("shadow_map_size", std::to_string(shadow_map_size));
    field("shadow_pcf_samples", std::to_string(shadow_pcf_samples));
    field("shadow_softness", num(shadow_softness));
    field("shadow_extent", num(shadow_extent));
    field("soft_shadows", soft_shadows ? "true" : "false");
    field("anti_aliasing", q(anti_aliasing));
    field("msaa_samples", std::to_string(msaa_samples));
    field("fxaa_enabled", fxaa_enabled ? "true" : "false");
    field("post_processing", q(post_processing));
    field("hdr_enabled", hdr_enabled ? "true" : "false");
    field("bloom_enabled", bloom_enabled ? "true" : "false");
    field("bloom_strength", num(bloom_strength));
    field("bloom_threshold", num(bloom_threshold));
    field("bloom_mips", std::to_string(bloom_mips));
    field("tonemapping", q(tonemapping));
    field("vignette", num(vignette));
    field("chromatic_aberration", num(chromatic_aberration));
    field("resolution_x", std::to_string(resolution_x));
    field("resolution_y", std::to_string(resolution_y));
    field("render_scale", num(render_scale));
    field("dynamic_resolution", dynamic_resolution ? "true" : "false");
    field("min_render_scale", num(min_render_scale));
    field("target_fps", num(target_fps));
    field("upscale_sharpness", num(upscale_sharpness));
    field("vsync", vsync ? "true" : "false");
    field("fullscreen", fullscreen ? "true" : "false");
    field("visual_effects", q(visual_effects));
    field("volumetric_lighting", volumetric_lighting ? "true" : "false");
    field("water_reflections", water_reflections ? "true" : "false");
    field("wet_road_puddles", wet_road_puddles ? "true" : "false");
    field("wetness_level", num(wetness_level));
    field("max_particles", std::to_string(max_particles));
    field("max_dynamic_lights", std::to_string(max_dynamic_lights));
    field("sky_clouds", sky_clouds ? "true" : "false", true);
    o << "}";
    return o.str();
}

std::vector<std::string> compare_graphics_settings(const GraphicsSettings& a, const GraphicsSettings& b) {
    std::vector<std::string> out;
    auto check_str = [&](const char* k, const std::string& x, const std::string& y) {
        if (x != y) out.push_back(std::string(k) + ": got '" + x + "', expected '" + y + "'");
    };
    auto check_bool = [&](const char* k, bool x, bool y) {
        if (x != y) out.push_back(std::string(k) + ": got " + (x ? "true" : "false") + ", expected " + (y ? "true" : "false"));
    };
    auto check_int = [&](const char* k, int x, int y) {
        if (x != y) out.push_back(std::string(k) + ": got " + std::to_string(x) + ", expected " + std::to_string(y));
    };
    auto check_f32 = [&](const char* k, f32 x, f32 y) {
        if (std::fabs(x - y) > 1e-4f)
            out.push_back(std::string(k) + ": got " + num(x) + ", expected " + num(y));
    };

    check_int("preset_enum", static_cast<int>(a.preset), static_cast<int>(b.preset));
    check_str("texture_quality", a.texture_quality, b.texture_quality);
    check_int("texture_resolution", a.texture_resolution, b.texture_resolution);
    check_f32("anisotropic_filtering", a.anisotropic_filtering, b.anisotropic_filtering);
    check_bool("mipmaps", a.mipmaps, b.mipmaps);
    check_bool("srgb_textures", a.srgb_textures, b.srgb_textures);
    check_bool("normal_maps", a.normal_maps, b.normal_maps);
    check_bool("emissive_maps", a.emissive_maps, b.emissive_maps);
    check_str("shadow_quality", a.shadow_quality, b.shadow_quality);
    check_int("shadow_map_size", a.shadow_map_size, b.shadow_map_size);
    check_int("shadow_pcf_samples", a.shadow_pcf_samples, b.shadow_pcf_samples);
    check_f32("shadow_softness", a.shadow_softness, b.shadow_softness);
    check_f32("shadow_extent", a.shadow_extent, b.shadow_extent);
    check_bool("soft_shadows", a.soft_shadows, b.soft_shadows);
    check_str("anti_aliasing", a.anti_aliasing, b.anti_aliasing);
    check_int("msaa_samples", a.msaa_samples, b.msaa_samples);
    check_bool("fxaa_enabled", a.fxaa_enabled, b.fxaa_enabled);
    check_str("post_processing", a.post_processing, b.post_processing);
    check_bool("hdr_enabled", a.hdr_enabled, b.hdr_enabled);
    check_bool("bloom_enabled", a.bloom_enabled, b.bloom_enabled);
    check_f32("bloom_strength", a.bloom_strength, b.bloom_strength);
    check_f32("bloom_threshold", a.bloom_threshold, b.bloom_threshold);
    check_int("bloom_mips", a.bloom_mips, b.bloom_mips);
    check_str("tonemapping", a.tonemapping, b.tonemapping);
    check_f32("vignette", a.vignette, b.vignette);
    check_f32("chromatic_aberration", a.chromatic_aberration, b.chromatic_aberration);
    check_int("resolution_x", a.resolution_x, b.resolution_x);
    check_int("resolution_y", a.resolution_y, b.resolution_y);
    check_f32("render_scale", a.render_scale, b.render_scale);
    check_bool("dynamic_resolution", a.dynamic_resolution, b.dynamic_resolution);
    check_f32("min_render_scale", a.min_render_scale, b.min_render_scale);
    check_f32("target_fps", a.target_fps, b.target_fps);
    check_f32("upscale_sharpness", a.upscale_sharpness, b.upscale_sharpness);
    check_bool("vsync", a.vsync, b.vsync);
    check_bool("fullscreen", a.fullscreen, b.fullscreen);
    check_str("visual_effects", a.visual_effects, b.visual_effects);
    check_bool("volumetric_lighting", a.volumetric_lighting, b.volumetric_lighting);
    check_bool("water_reflections", a.water_reflections, b.water_reflections);
    check_bool("wet_road_puddles", a.wet_road_puddles, b.wet_road_puddles);
    check_f32("wetness_level", a.wetness_level, b.wetness_level);
    check_int("max_particles", a.max_particles, b.max_particles);
    check_int("max_dynamic_lights", a.max_dynamic_lights, b.max_dynamic_lights);
    check_bool("sky_clouds", a.sky_clouds, b.sky_clouds);
    return out;
}

std::string graphics_preset_verify_report_json(const GraphicsSettings& applied,
                                               const GraphicsSettings& canonical_preset,
                                               const std::string& previous_preset_name) {
    auto diffs = compare_graphics_settings(applied, canonical_preset);
    std::ostringstream o;
    o << "{\n";
    o << "  \"preset\": \"" << canonical_preset.preset_name() << "\",\n";
    o << "  \"previous_preset\": \"" << previous_preset_name << "\",\n";
    o << "  \"passed\": " << (diffs.empty() ? "true" : "false") << ",\n";
    o << "  \"mismatch_count\": " << diffs.size() << ",\n";
    o << "  \"mismatches\": [";
    for (size_t i = 0; i < diffs.size(); ++i) {
        o << (i ? ", " : "") << "\"" << json_escape(diffs[i]) << "\"";
    }
    o << "],\n";
    o << "  \"settings\": " << applied.to_json(true) << "\n";
    o << "}";
    return o.str();
}

} // namespace render
} // namespace neon
