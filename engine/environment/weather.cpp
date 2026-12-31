#include "environment/weather.h"

#include "core/platform/fs.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace neon {
namespace environment {

namespace {

f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }

f32 rem_euclid(f32 a, f32 b) {
    f32 r = std::fmod(a, b);
    if (r < 0.0f) r += b;
    return r;
}

bool hex_rgb(const std::string& hex, f32 out[3]) {
    std::string h;
    for (char c : hex) {
        if (c != '#' && !std::isspace(static_cast<unsigned char>(c))) h.push_back(c);
    }
    if (h.size() != 6) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int v[6];
    for (int i = 0; i < 6; ++i) {
        v[i] = nib(h[i]);
        if (v[i] < 0) return false;
    }
    out[0] = static_cast<f32>((v[0] << 4) | v[1]) / 255.0f;
    out[1] = static_cast<f32>((v[2] << 4) | v[3]) / 255.0f;
    out[2] = static_cast<f32>((v[4] << 4) | v[5]) / 255.0f;
    return true;
}

void lerp3(const f32 a[3], const f32 b[3], f32 k, f32 out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = a[i] + (b[i] - a[i]) * k;
}

json::Value arr3(const f32 v[3]) {
    json::Value a(json::Type::Array);
    for (int i = 0; i < 3; ++i) a.push_back(json::Value(static_cast<double>(v[i])));
    return a;
}

} // namespace

f32 Weather::hour_at(f32 elapsed_secs) const {
    const f32 cycle_secs = std::max(day_length_hours, 0.01f) * 3600.0f * std::max(cycle_speed, 0.0f);
    const f32 safe = std::max(cycle_secs, 1e-6f);
    const f32 frac = rem_euclid(elapsed_secs / safe, 1.0f);
    return rem_euclid(start_hour + frac * 24.0f, 24.0f);
}

WeatherSample Weather::sample(f32 hour_in) const {
    const f32 hour = rem_euclid(hour_in, 24.0f);
    const f32 pi = 3.14159265358979323846f;
    const f32 sun_angle = (hour - 6.0f) / 12.0f * pi;
    const f32 elevation = std::sin(sun_angle);
    const f32 azimuth = (hour / 24.0f) * 2.0f * pi;
    const f32 tilt = sun_tilt * pi / 180.0f;
    const f32 horiz = std::cos(std::max(elevation, -1.0f));
    WeatherSample s;
    s.hour = hour;
    s.sun_direction[0] = horiz * std::cos(azimuth);
    s.sun_direction[1] = elevation;
    s.sun_direction[2] = horiz * std::sin(azimuth) * std::max(std::cos(tilt), 0.2f);
    s.sun_elevation_deg = elevation * 180.0f / pi;
    const f32 day_k = (clampf(elevation, -0.15f, 1.0f) + 0.15f) / 1.15f;
    const f32 dusk_k = clampf(1.0f - std::fabs(elevation), 0.0f, 1.0f) * (elevation > -0.25f ? 1.0f : 0.0f);
    const f32 rain_c = clampf(rain, 0.0f, 1.0f);
    const f32 clouds_c = clampf(clouds, 0.0f, 1.0f);
    const f32 storm_dim = 1.0f - 0.45f * rain_c - 0.25f * clouds_c;
    s.sun_intensity = clampf(std::max(elevation, 0.0f) * 1.2f * storm_dim, 0.0f, 1.2f);
    s.moon_intensity = clampf((1.0f - day_k) * clampf(moonlight, 0.0f, 1.0f), 0.0f, 1.0f);
    const f32 night[3] = {0.02f, 0.03f, 0.08f};
    const f32 dusk[3] = {0.95f, 0.45f, 0.18f};
    const f32 day[3] = {0.35f, 0.55f, 0.85f};
    f32 sky[3];
    lerp3(night, day, day_k, sky);
    f32 tmp[3];
    lerp3(sky, dusk, dusk_k * 0.55f * (1.0f - rain_c), tmp);
    sky[0] = tmp[0]; sky[1] = tmp[1]; sky[2] = tmp[2];
    const f32 grey[3] = {sky[0] * 0.6f + 0.18f, sky[1] * 0.6f + 0.18f, sky[2] * 0.6f + 0.18f};
    lerp3(sky, grey, rain_c * 0.7f, tmp);
    sky[0] = tmp[0]; sky[1] = tmp[1]; sky[2] = tmp[2];
    for (int i = 0; i < 3; ++i) s.sky_color[i] = sky[i];
    if (hex_rgb(fog_color, s.fog_color)) {
        // override kept
    } else {
        for (int i = 0; i < 3; ++i) s.fog_color[i] = sky[i];
    }
    s.fog_density = clampf(fog, 0.0f, 1.0f);
    s.rain = rain_c;
    s.snow = clampf(snow, 0.0f, 1.0f);
    s.wetness = clampf(wetness, 0.0f, 1.0f);
    s.wind = clampf(wind, 0.0f, 1.0f);
    s.clouds = clouds_c;
    s.perf_cost = clampf(rain_c * 0.35f + s.snow * 0.3f + s.wetness * 0.3f + s.fog_density * 0.15f, 0.0f, 1.0f);
    s.is_night = elevation < 0.0f;
    return s;
}

json::Value Weather::sample_json(f32 hour) const {
    const WeatherSample s = sample(hour);
    json::Value o(json::Type::Object);
    o["hour"] = json::Value(static_cast<double>(s.hour));
    o["sun_elevation_deg"] = json::Value(static_cast<double>(s.sun_elevation_deg));
    o["sun_intensity"] = json::Value(static_cast<double>(s.sun_intensity));
    o["moon_intensity"] = json::Value(static_cast<double>(s.moon_intensity));
    o["sun_direction"] = arr3(s.sun_direction);
    o["sky_color"] = arr3(s.sky_color);
    o["fog_color"] = arr3(s.fog_color);
    o["fog_density"] = json::Value(static_cast<double>(s.fog_density));
    o["rain"] = json::Value(static_cast<double>(s.rain));
    o["snow"] = json::Value(static_cast<double>(s.snow));
    o["wetness"] = json::Value(static_cast<double>(s.wetness));
    o["wind"] = json::Value(static_cast<double>(s.wind));
    o["clouds"] = json::Value(static_cast<double>(s.clouds));
    o["perf_cost"] = json::Value(static_cast<double>(s.perf_cost));
    o["is_night"] = json::Value(s.is_night);
    return o;
}

std::vector<std::string> Weather::validate() const {
    std::vector<std::string> issues;
    auto unit = [&issues](const char* name, f32 v) {
        if (!(v >= 0.0f && v <= 1.0f)) {
            issues.push_back(std::string("warning: ") + name + " is outside 0..1 (it will be clamped)");
        }
    };
    unit("rain", rain); unit("snow", snow); unit("fog", fog);
    unit("wetness", wetness); unit("wind", wind); unit("clouds", clouds); unit("moonlight", moonlight);
    if (day_length_hours <= 0.0f) issues.push_back("error: day_length_hours must be positive");
    if (rain > 0.0f && snow > 0.0f) issues.push_back("warning: rain and snow are both on - the colder one usually wins");
    return issues;
}

bool Weather::has_errors() const {
    for (const auto& i : validate()) {
        if (i.rfind("error:", 0) == 0) return true;
    }
    return false;
}

json::Value Weather::to_json() const {
    json::Value o(json::Type::Object);
    o["format"] = json::Value("neon.weather.v1");
    o["id"] = json::Value(id);
    o["title"] = json::Value(title);
    o["day_length_hours"] = json::Value(static_cast<double>(day_length_hours));
    o["start_hour"] = json::Value(static_cast<double>(start_hour));
    o["cycle_speed"] = json::Value(static_cast<double>(cycle_speed));
    o["sun_tilt"] = json::Value(static_cast<double>(sun_tilt));
    o["rain"] = json::Value(static_cast<double>(rain));
    o["snow"] = json::Value(static_cast<double>(snow));
    o["fog"] = json::Value(static_cast<double>(fog));
    o["fog_color"] = json::Value(fog_color);
    o["wetness"] = json::Value(static_cast<double>(wetness));
    o["wind"] = json::Value(static_cast<double>(wind));
    o["clouds"] = json::Value(static_cast<double>(clouds));
    o["moonlight"] = json::Value(static_cast<double>(moonlight));
    o["ambient"] = json::Value(static_cast<double>(ambient));
    return o;
}

bool Weather::from_json(const json::Value& v, std::string* error) {
    if (!v.is_object()) {
        if (error) *error = "weather JSON must be an object";
        return false;
    }
    Weather d;
    id = v["id"].as_string(d.id);
    title = v["title"].as_string(d.title);
    day_length_hours = static_cast<f32>(v["day_length_hours"].as_number(d.day_length_hours));
    start_hour = static_cast<f32>(v["start_hour"].as_number(d.start_hour));
    cycle_speed = static_cast<f32>(v["cycle_speed"].as_number(d.cycle_speed));
    sun_tilt = static_cast<f32>(v["sun_tilt"].as_number(d.sun_tilt));
    rain = static_cast<f32>(v["rain"].as_number(d.rain));
    snow = static_cast<f32>(v["snow"].as_number(d.snow));
    fog = static_cast<f32>(v["fog"].as_number(d.fog));
    fog_color = v["fog_color"].as_string(d.fog_color);
    wetness = static_cast<f32>(v["wetness"].as_number(d.wetness));
    wind = static_cast<f32>(v["wind"].as_number(d.wind));
    clouds = static_cast<f32>(v["clouds"].as_number(d.clouds));
    moonlight = static_cast<f32>(v["moonlight"].as_number(d.moonlight));
    ambient = static_cast<f32>(v["ambient"].as_number(d.ambient));
    return true;
}

bool Weather::save(const std::string& path, std::string* error) const {
    if (!fs::write_file(path, json::stringify(to_json(), 2) + "\n")) {
        if (error) *error = "could not write weather to '" + path + "'";
        return false;
    }
    return true;
}

bool Weather::load(const std::string& path, std::string* error) {
    std::string text;
    if (!fs::read_file(path, text)) {
        if (error) *error = "could not read weather from '" + path + "'";
        return false;
    }
    return from_json(json::parse(text), error);
}

Weather Weather::make_preset(const std::string& name) {
    Weather w;
    if (name == "sunset_rain") {
        w.id = "sunset_rain"; w.title = "Sunset Rain"; w.start_hour = 18.4f;
        w.rain = 0.8f; w.wetness = 0.85f; w.wind = 0.5f; w.clouds = 0.65f; w.fog = 0.25f;
    } else if (name == "night_fog") {
        w.id = "night_fog"; w.title = "Night Fog"; w.start_hour = 23.0f;
        w.fog = 0.85f; w.moonlight = 0.9f; w.clouds = 0.4f;
    } else if (name == "snow_day") {
        w.id = "snow_day"; w.title = "Snow Day"; w.start_hour = 11.0f;
        w.snow = 0.7f; w.wetness = 0.3f; w.wind = 0.4f; w.clouds = 0.55f; w.fog = 0.35f;
    } else if (name == "storm") {
        w.id = "storm"; w.title = "Storm"; w.start_hour = 16.0f;
        w.rain = 1.0f; w.wetness = 1.0f; w.wind = 1.0f; w.clouds = 0.95f; w.fog = 0.45f;
    } else if (name == "golden_hour") {
        w.id = "golden_hour"; w.title = "Golden Hour"; w.start_hour = 17.6f; w.clouds = 0.25f;
    } else if (name == "midnight") {
        w.id = "midnight"; w.title = "Midnight"; w.start_hour = 0.0f; w.moonlight = 1.0f; w.clouds = 0.1f;
    }
    return w;
}

std::vector<std::string> Weather::preset_names() {
    return {"clear_day", "sunset_rain", "night_fog", "snow_day", "storm", "golden_hour", "midnight"};
}

} // namespace environment
} // namespace neon
