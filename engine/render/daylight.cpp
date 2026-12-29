#include "render/daylight.h"
#include "render/primitives.h"

#include <algorithm>
#include <cmath>

namespace neon::render {
namespace {
using math::Vec3;
constexpr float pi = 3.14159265f;

float smooth(float lo, float hi, float x) {
    const float t = std::clamp((x-lo)/(hi-lo), 0.f, 1.f);
    return t*t*(3-2*t);
}

Vec3 mix(Vec3 a, Vec3 b, float weight) {
    return a + (b-a)*weight;
}

Vec3 rotate(Vec3 v, float angle) {
    return {v.x*std::cos(angle)-v.z*std::sin(angle), v.y,
            v.z*std::cos(angle)+v.x*std::sin(angle)};
}

float star(u32 x, u32 y) {
    u32 bits = x*374761393u + y*668265263u;
    bits = (bits ^ (bits >> 13))*1274126177u;
    return static_cast<float>(bits >> 8) / 16777216.f;
}
} // namespace

void Daylight::prepare(RenderSettings& s, std::vector<Light>& lights) {
    sky.clear();
    if (s.time_of_day < 0) return;

    // Artistic orbits, with a lower moon arc so it stays visible in wide shots.
    const float phase = (std::fmod(s.time_of_day,24.f)-12.f)*pi/12.f;
    const float yaw = s.sky_rotation_deg*pi/180.f;
    const float arc = std::cos(phase);
    const auto sun = rotate({std::sin(phase),0.84f*arc,-0.543f*arc},yaw).normalized();
    const auto moon = rotate({-std::sin(phase),-0.23f*arc,0.973f*arc},yaw+0.24f).normalized();
    const float day = smooth(-0.12f,0.18f,sun.y);
    const float twilight = 1-smooth(0.0f,0.33f,std::abs(sun.y));
    const float night = 1-smooth(-0.22f,-0.035f,sun.y);
    const Vec3 warmth = mix({1,0.32f,0.085f},{1,0.94f,0.83f},smooth(0,0.55f,sun.y));
    s.sky_zenith = mix({0.002f,0.005f,0.019f},{0.045f,0.185f,0.52f},day);
    s.sky_horizon = mix({0.042f,0.074f,0.14f},{0.76f,0.88f,1.02f},day);
    s.sky_horizon = mix(s.sky_horizon,{0.91f,0.36f,0.17f},twilight*0.8f);
    s.ground_color = mix({0.008f,0.012f,0.025f},{0.26f,0.235f,0.205f},day);
    s.fog_color = s.sky_horizon;

    std::erase_if(lights, [](const Light& l){ return l.type == LightType::Directional; });
    auto add_key = [&](Vec3 direction, Vec3 color, float power, float radius) {
        if (power <= 0) return;
        Light light;
        light.type = LightType::Directional;
        light.direction = -direction;
        light.color = color;
        light.intensity = power;
        light.sun_angular_radius_deg = radius;
        lights.push_back(light);
    };
    add_key(sun, warmth, smooth(0,0.09f,sun.y)*(2.7f+sun.y)*(1-0.42f*s.cloud_cover),0.65f);
    add_key(moon,{0.52f,0.70f,1},0.34f*night,1.35f);

    sky.resize(width*height);
    for (u32 y=0; y<height; ++y) {
        const float latitude = y*(pi/2)/(height-1);
        const float up = std::sin(latitude), ring = std::cos(latitude);
        const Vec3 base = mix(s.sky_horizon,s.sky_zenith,1-std::exp(-4.8f*up));
        for (u32 x=0; x<width; ++x) {
            const float az = (2*pi)*x/width-pi;
            const Vec3 d{ring*std::sin(az),up,-ring*std::cos(az)};
            const float ds = std::max(0.f,1-math::dot(d,sun));
            const float dm = std::max(0.f,1-math::dot(d,moon));
            Vec3 color = base;
            color += warmth * (day*(0.012f/(0.009f+ds)+0.24f*std::exp(-6*ds)));
            color += Vec3{0.38f,0.58f,1} * (night*0.00045f/(0.003f+dm));
            const float brightness = star(x,y);
            if (brightness > 0.996f)
                color += Vec3{0.86f,0.92f,1} * (night*ring*smooth(0,0.2f,up)*0.42f*smooth(0.996f,1,brightness));
            if (s.sun_disk_enabled) {
                const float intensity = std::max(0.f,s.sun_disk_intensity);
                color += warmth * (intensity*day*(1-smooth(0.00004f,0.000085f,ds)));
                if (dm < 0.00036f) {
                    const float maria = fbm_noise_2d(d.x*165,d.y*165,4,23);
                    color += Vec3{0.77f,0.88f,1} * (intensity*night*(0.12f+0.62f*maria)*
                                                       (1-smooth(0.00023f,0.00036f,dm)));
                }
            }
            if (s.cloud_cover > 0) {
                const float scale = 2.8f/(up+0.075f);
                const float noise = fbm_noise_2d(d.x*scale,d.z*scale,5,17);
                const float detail = fbm_noise_2d(d.x*scale*2.1f+3.7f,d.z*scale*2.1f-2.1f,3,29);
                const float density = noise*0.76f + detail*0.24f;
                const float threshold = 0.9f-0.72f*s.cloud_cover;
                const float cloud = smooth(threshold-0.10f,threshold+0.12f,density)*smooth(0,0.10f,up);
                const float sun_dot = std::max(0.f, math::dot(d, sun));
                const float silver_lining = std::pow(sun_dot, 8.0f) * day * (1.0f - 0.55f * cloud);
                const float rim_step = fbm_noise_2d(d.x*scale + sun.x*0.24f, d.z*scale + sun.z*0.24f, 3, 17);
                const float lit_ratio = std::clamp(0.45f + 0.95f*(density - rim_step*0.45f), 0.25f, 1.45f);
                const Vec3 lit = base*0.58f + warmth*(day*(0.45f*lit_ratio + 0.72f*noise + 0.55f*silver_lining) + 0.34f*twilight);
                color = mix(color,lit,cloud*0.86f);
            }
            sky[y*width+x] = math::Vec4(color,0);
        }
    }
}

math::Vec3 Daylight::sample(math::Vec3 d) const {
    const float x = (std::atan2(d.x,-d.z)/(2*pi)+0.5f)*width;
    const float y = std::asin(std::clamp(d.y,0.f,1.f))*(2/pi)*(height-1);
    const u32 col = static_cast<u32>(x)%width;
    const u32 row = std::min(static_cast<u32>(y),height-1);
    auto read = [&](u32 i, u32 j) {
        const auto& v = sky[j*width+i];
        return Vec3{v.x,v.y,v.z};
    };
    auto line = [&](u32 j){ return mix(read(col,j),read((col+1)%width,j),x-std::floor(x)); };
    return mix(line(row),line(std::min(row+1,height-1)),y-row);
}
} // namespace neon::render
