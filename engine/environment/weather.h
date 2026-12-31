// =============================================================================
// NEON Engine - Dynamic weather & day/night cycle (neon.weather.v1)
// =============================================================================
// Fully customizable atmosphere: sun/moon orbit, day length, rain/snow/fog,
// wet ground, wind, clouds and one-click mood presets. `sample(hour)`
// evaluates sun position, sky/lighting colors, precipitation and a
// performance-cost estimate at any time of day so the IDE preview matches the
// game. Mirrors crates/neon-core/src/weather.rs.
// =============================================================================
#pragma once

#include "core/types.h"
#include "serialization/json.h"

#include <string>
#include <vector>

namespace neon {
namespace environment {

struct WeatherSample {
    f32 hour = 0.0f;
    f32 sun_direction[3] = {0.0f, 1.0f, 0.0f};
    f32 sun_elevation_deg = 0.0f;
    f32 sun_intensity = 0.0f;
    f32 moon_intensity = 0.0f;
    f32 sky_color[3] = {0.0f, 0.0f, 0.0f};
    f32 fog_color[3] = {0.0f, 0.0f, 0.0f};
    f32 fog_density = 0.0f;
    f32 rain = 0.0f;
    f32 snow = 0.0f;
    f32 wetness = 0.0f;
    f32 wind = 0.0f;
    f32 clouds = 0.0f;
    f32 perf_cost = 0.0f; // estimated extra frame cost 0..1
    bool is_night = false;
};

class Weather {
public:
    std::string id = "clear_day";
    std::string title = "Clear Day";
    f32 day_length_hours = 24.0f; // hours in a full day cycle
    f32 start_hour = 10.0f;       // starting time of day 0..24
    f32 cycle_speed = 1.0f;       // 0 = frozen time, 1 = normal
    f32 sun_tilt = 23.5f;         // sun orbit tilt in degrees
    f32 rain = 0.0f;              // 0..1
    f32 snow = 0.0f;              // 0..1
    f32 fog = 0.05f;              // fog density 0..1
    std::string fog_color;        // CSS hex override (empty = auto)
    f32 wetness = 0.0f;           // 0..1 wet ground (reflections, GPU cost)
    f32 wind = 0.2f;              // 0..1
    f32 clouds = 0.15f;           // 0..1
    f32 moonlight = 0.6f;         // 0..1 night moonlight strength
    f32 ambient = 1.0f;           // ambient light multiplier

    f32 hour_at(f32 elapsed_secs) const;
    WeatherSample sample(f32 hour) const;
    json::Value sample_json(f32 hour) const;
    std::vector<std::string> validate() const;
    bool has_errors() const;
    json::Value to_json() const;
    bool from_json(const json::Value& value, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool load(const std::string& path, std::string* error = nullptr);
    static Weather make_preset(const std::string& name);
    static std::vector<std::string> preset_names();
};

} // namespace environment
} // namespace neon
