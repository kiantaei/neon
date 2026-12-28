// =============================================================================
// NEON Engine - render types implementation (settings JSON, telemetry JSON,
// GPU device probe)
// =============================================================================
#include "render/render_types.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cmath>

#if defined(__linux__)
#include <dirent.h>
#endif

namespace neon {
namespace render {

namespace {

std::string tonemap_to_string(TonemapOperator tonemap) {
    switch (tonemap) {
    case TonemapOperator::None: return "none";
    case TonemapOperator::Reinhard: return "reinhard";
    case TonemapOperator::Aces: return "aces";
    }
    return "aces";
}

TonemapOperator tonemap_from_string(const std::string& name, bool* ok) {
    *ok = true;
    if (name == "none") return TonemapOperator::None;
    if (name == "reinhard") return TonemapOperator::Reinhard;
    if (name == "aces") return TonemapOperator::Aces;
    *ok = false;
    return TonemapOperator::Aces;
}

json::Value vec3_json(const math::Vec3& v) {
    json::Value array(json::Type::Array);
    array.push_back(json::Value(v.x));
    array.push_back(json::Value(v.y));
    array.push_back(json::Value(v.z));
    return array;
}

math::Vec3 vec3_from_json(const json::Value& value, const math::Vec3& fallback) {
    if (!value.is_array() || value.size() != 3) return fallback;
    return math::Vec3(static_cast<f32>(value[0].as_number(fallback.x)),
                      static_cast<f32>(value[1].as_number(fallback.y)),
                      static_cast<f32>(value[2].as_number(fallback.z)));
}

} // namespace

json::Value RenderSettings::to_json() const {
    json::Value root(json::Type::Object);
    root["width"] = json::Value(static_cast<double>(width));
    root["height"] = json::Value(static_cast<double>(height));
    root["samples_per_pixel"] = json::Value(static_cast<double>(samples_per_pixel));
    root["shadow_rays_per_light"] = json::Value(static_cast<double>(shadow_rays_per_light));
    root["max_bounces"] = json::Value(static_cast<double>(max_bounces));
    root["ray_traced_shadows"] = json::Value(ray_traced_shadows);
    root["indirect_diffuse"] = json::Value(indirect_diffuse);
    root["soft_shadows_enabled"] = json::Value(soft_shadows_enabled);
    root["tonemap"] = json::Value(tonemap_to_string(tonemap));
    root["exposure"] = json::Value(static_cast<double>(exposure));
    root["sky_zenith"] = vec3_json(sky_zenith);
    root["sky_horizon"] = vec3_json(sky_horizon);
    root["ground_color"] = vec3_json(ground_color);
    root["sun_disk_enabled"] = json::Value(sun_disk_enabled);
    if (time_of_day >= 0) root["time_of_day"] = json::Value(static_cast<double>(time_of_day));
    root["sky_rotation_deg"] = json::Value(static_cast<double>(sky_rotation_deg));
    root["cloud_cover"] = json::Value(static_cast<double>(cloud_cover));
    root["sun_disk_intensity"] = json::Value(static_cast<double>(sun_disk_intensity));
    root["fog_density"] = json::Value(static_cast<double>(fog_density));
    root["fog_color"] = vec3_json(fog_color);
    root["worker_threads"] = json::Value(static_cast<double>(worker_threads));
    return root;
}

RenderSettings RenderSettings::from_json(const json::Value& value, std::string* error) {
    RenderSettings settings;
    if (value.is_object()) {
        if (value.contains("width")) settings.width = std::clamp(value["width"].as_int(static_cast<int>(settings.width)), 1, 8192);
        if (value.contains("height")) settings.height = std::clamp(value["height"].as_int(static_cast<int>(settings.height)), 1, 8192);
        if (value.contains("samples_per_pixel"))
            settings.samples_per_pixel = std::clamp(value["samples_per_pixel"].as_int(static_cast<int>(settings.samples_per_pixel)), 1, 256);
        if (value.contains("shadow_rays_per_light"))
            settings.shadow_rays_per_light = std::clamp(value["shadow_rays_per_light"].as_int(static_cast<int>(settings.shadow_rays_per_light)), 1, 64);
        if (value.contains("max_bounces"))
            settings.max_bounces = std::clamp(value["max_bounces"].as_int(static_cast<int>(settings.max_bounces)), 0, 16);
        if (value.contains("ray_traced_shadows"))
            settings.ray_traced_shadows = value["ray_traced_shadows"].as_bool(true);
        if (value.contains("indirect_diffuse"))
            settings.indirect_diffuse = value["indirect_diffuse"].as_bool(settings.indirect_diffuse);
        if (value.contains("soft_shadows_enabled"))
            settings.soft_shadows_enabled = value["soft_shadows_enabled"].as_bool(true);
        if (value.contains("tonemap")) {
            bool ok = false;
            settings.tonemap = tonemap_from_string(value["tonemap"].as_string("aces"), &ok);
            if (!ok && error) *error = "unknown tonemap '" + value["tonemap"].as_string() + "'";
        }
        if (value.contains("exposure")) settings.exposure = static_cast<f32>(value["exposure"].as_number(1.0));
        if (value.contains("sky_zenith")) settings.sky_zenith = vec3_from_json(value["sky_zenith"], settings.sky_zenith);
        if (value.contains("sky_horizon")) settings.sky_horizon = vec3_from_json(value["sky_horizon"], settings.sky_horizon);
        if (value.contains("ground_color")) settings.ground_color = vec3_from_json(value["ground_color"], settings.ground_color);
        if (value.contains("sun_disk_enabled")) settings.sun_disk_enabled = value["sun_disk_enabled"].as_bool(true);
        if (value.contains("time_of_day")) {
            const double hour = value["time_of_day"].as_number(-1);
            if (hour >= 0 && hour <= 24) settings.time_of_day = static_cast<f32>(hour);
            else if (error) *error = "time_of_day must be a number from 0 to 24";
        }
        settings.sky_rotation_deg = static_cast<f32>(value["sky_rotation_deg"].as_number(0));
        settings.cloud_cover = static_cast<f32>(std::clamp(value["cloud_cover"].as_number(0.38), 0.0, 1.0));
        if (value.contains("sun_disk_intensity")) settings.sun_disk_intensity = static_cast<f32>(value["sun_disk_intensity"].as_number(4.0));
        if (value.contains("fog_density")) settings.fog_density = static_cast<f32>(value["fog_density"].as_number(0.0));
        if (value.contains("fog_color")) settings.fog_color = vec3_from_json(value["fog_color"], settings.fog_color);
        if (value.contains("worker_threads"))
            settings.worker_threads = std::clamp(value["worker_threads"].as_int(0), 0, 512);
    } else if (error) {
        *error = "render settings must be a JSON object";
    }
    if (settings.exposure < 0.0f) {
        settings.exposure = 0.0f;
        if (error && error->empty()) *error = "exposure must be non-negative";
    }
    return settings;
}

std::string RenderTelemetry::to_json() const {
    json::Value root(json::Type::Object);
    root["backend"] = json::Value(backend);
    root["render_time_ms"] = json::Value(render_time_ms);
    root["primary_rays"] = json::Value(static_cast<double>(primary_rays));
    root["shadow_rays"] = json::Value(static_cast<double>(shadow_rays));
    root["bounce_rays"] = json::Value(static_cast<double>(bounce_rays));
    root["ray_triangle_tests"] = json::Value(static_cast<double>(ray_triangle_tests));
    root["bvh_nodes"] = json::Value(static_cast<double>(bvh_nodes));
    root["meshes"] = json::Value(static_cast<double>(meshes));
    root["triangles"] = json::Value(static_cast<double>(triangles));
    root["lights"] = json::Value(static_cast<double>(lights));
    root["worker_threads"] = json::Value(static_cast<double>(worker_threads));
    root["gpu_devices_detected"] = json::Value(static_cast<double>(gpu_devices_detected));
    root["gpu_backend_status"] = json::Value(gpu_backend_status);
    root["min_luminance"] = json::Value(static_cast<double>(min_luminance));
    root["max_luminance"] = json::Value(static_cast<double>(max_luminance));
    root["average_luminance"] = json::Value(static_cast<double>(average_luminance));
    return json::stringify(root, 2);
}

u32 detect_gpu_devices() {
#if defined(__linux__)
    u32 count = 0;
    // Real enumeration of DRM render nodes; no device is fabricated.
    if (DIR* dir = opendir("/sys/class/drm")) {
        while (dirent* entry = readdir(dir)) {
            const std::string name = entry->d_name;
            if (name.rfind("renderD", 0) == 0) ++count;
            else if (name.rfind("card", 0) == 0 && name.find("card") == 0 &&
                     name.find('-') == std::string::npos)
                ++count;
        }
        closedir(dir);
    }
    return count;
#else
    // Windows GPU enumeration requires a DXGI adapter walk that is not
    // implemented; report zero rather than guessing.
    return 0;
#endif
}

} // namespace render
} // namespace neon
