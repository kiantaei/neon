// =============================================================================
// NEON Engine GPU Renderer 2.0 - implementation
// =============================================================================
#ifdef _WIN32

#include "renderer.h"
#include "gpu/gl_pipeline.h"
#include "render/png_writer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>

namespace neon {
namespace gpu {
namespace {

constexpr f32 PI = 3.14159265358979323846f;
constexpr u32 INSTANCE_FLOATS = 28; // 16 model + 4 tint + 4 emissive + 4 params

// ---------- GLSL shaders --------------------------------------------------------

const char* WORLD_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUv;
layout(location=3) in vec3 aColor;
layout(location=4) in vec4 iM0;
layout(location=5) in vec4 iM1;
layout(location=6) in vec4 iM2;
layout(location=7) in vec4 iM3;
layout(location=8) in vec4 iTint;
layout(location=9) in vec4 iEmissive;
layout(location=10) in vec4 iParams;

uniform mat4 uViewProj;
uniform vec4 uUvTransform;
uniform mat4 uLightVP;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUv;
out vec3 vColor;
out vec4 vShadowCoord;
flat out int vFlags;
out vec4 vTint;
out vec4 vEmissive;

void main() {
    mat4 model = mat4(iM0, iM1, iM2, iM3);
    vec4 wp = model * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    mat3 m3 = mat3(model);
    vec3 n0 = m3[0] / max(dot(m3[0], m3[0]), 1e-8);
    vec3 n1 = m3[1] / max(dot(m3[1], m3[1]), 1e-8);
    vec3 n2 = m3[2] / max(dot(m3[2], m3[2]), 1e-8);
    vNormal = n0 * aNormal.x + n1 * aNormal.y + n2 * aNormal.z;
    vec2 tiled = aUv * iParams.xy;
    vUv = mat2(uUvTransform.z, uUvTransform.w, -uUvTransform.w, uUvTransform.z) * tiled + uUvTransform.xy;
    vColor = aColor;
    vShadowCoord = uLightVP * wp;
    vFlags = int(iParams.z + 0.5);
    vTint = iTint;
    vEmissive = iEmissive;
    gl_Position = uViewProj * wp;
}
)";

// Shared lighting snippet used by WORLD_FS and WATER_FS.
const char* LIGHT_GLSL = R"(
uniform sampler2D uShadowMap;
uniform sampler2D uNearShadowMap;
uniform mat4 uNearLightVP;
uniform int uLocalShadows;
uniform sampler2D uBaseColorMap;
uniform sampler2D uNormalMap;
uniform sampler2D uEmissiveMap;
uniform int uHasBaseTex;
uniform int uHasNormalTex;
uniform int uHasEmissiveTex;
uniform vec3 uMatAlbedo;
uniform vec3 uMatEmissive;
uniform float uRoughness;
uniform float uMetallic;
uniform float uNormalStrength;
uniform vec3 uCamPos;
uniform vec3 uSunDir;       // toward sun
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundColor;
uniform vec3 uFogColor;
uniform float uFogDensity;
uniform float uNightFactor;
uniform float uWetness;
uniform float uTime;
uniform float uShadowTexel;
uniform float uShadowSoftness;
uniform vec3 uSunFilter; // tangent of angular radius, far map width, near fraction
uniform float uBiasScale;
uniform float uTextureSaturation;
uniform int uShadowSamples;
uniform int uPointCount;
uniform vec4 uPointPos[32];  // xyz, radius
uniform vec4 uPointCol[32];  // rgb, intensity
uniform vec4 uSpotDir[32];   // xyz dir, w spot_cos (<0 omni)

const float PI_ = 3.14159265359;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise2(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash12(i), b = hash12(i + vec2(1.0, 0.0));
    float c = hash12(i + vec2(0.0, 1.0)), d = hash12(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float shadow_sample(sampler2D depthMap, vec4 sc, vec3 N, float coverage) {
    vec3 proj = sc.xyz / sc.w;
    proj = proj * 0.5 + 0.5;
    if (proj.x < 0.002 || proj.x > 0.998 || proj.y < 0.002 || proj.y > 0.998 || proj.z > 0.999 || proj.z < 0.0)
        return 1.0;
    float bias = uBiasScale * max(0.00045, 0.0014 * (1.0 - max(dot(N, uSunDir), 0.0)));
    // Rotated up-to-16-tap Poisson disc PCF (sample count & softness set by graphics quality).
    const vec2 disk[16] = vec2[](
        vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696,  0.457), vec2(-0.203,  0.621),
        vec2( 0.962, -0.195), vec2( 0.473, -0.480), vec2( 0.519,  0.767), vec2( 0.185, -0.893),
        vec2( 0.507,  0.064), vec2( 0.896,  0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598),
        vec2(-0.147, -0.182), vec2(-0.412,  0.912), vec2( 0.836, -0.512), vec2( 0.264,  0.351));
    int samples = clamp(uShadowSamples, 1, 16);
    float ang = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 6.2831853;
    float cs = cos(ang), sn = sin(ang);
    mat2 rot = mat2(cs, -sn, sn, cs);
    float sum = 0.0;
    float radius = uShadowTexel * uShadowSoftness;
    if (uSunFilter.x > 0.0 && samples >= 12) {
        float totalGap = 0.0;
        float blockers = 0.0;
        for (int j = 0; j < 8; ++j) {
            float depth = texture(depthMap, proj.xy + disk[j] * radius * 2.0).r;
            if (depth < proj.z - bias) {
                totalGap += proj.z - depth;
                blockers += 1.0;
            }
        }
        // Orthographic shadow depth spans 680 world units in both cascades.
        float penumbra = totalGap / max(1.0, blockers) * 680.0 * uSunFilter.x / coverage;
        radius += min(penumbra, 12.0 * uShadowTexel);
    }
    for (int i = 0; i < 16; ++i) {
        if (i >= samples) break;
        vec2 off = (rot * disk[i]) * radius;
        float d = texture(depthMap, proj.xy + off).r;
        sum += (proj.z - bias <= d) ? 1.0 : 0.0;
    }
    return sum / float(samples);
}

float shadow_factor(vec3 position, vec3 N) {
    if (uLocalShadows == 0) return shadow_sample(uShadowMap, vShadowCoord, N, uSunFilter.y);
    vec4 nearCoord = uNearLightVP * vec4(position, 1.0);
    float edge = max(abs(nearCoord.x), abs(nearCoord.y));
    if (edge >= 0.98) return shadow_sample(uShadowMap, vShadowCoord, N, uSunFilter.y);
    float close = shadow_sample(uNearShadowMap, nearCoord, N, uSunFilter.y * uSunFilter.z);
    if (edge <= 0.80) return close;
    return mix(close, shadow_sample(uShadowMap, vShadowCoord, N, uSunFilter.y), smoothstep(0.80, 0.98, edge));
}

vec3 f_schlick(vec3 f0, float cos_theta) {
    float m = clamp(1.0 - cos_theta, 0.0, 1.0);
    float m2 = m * m;
    return f0 + (1.0 - f0) * (m2 * m2 * m);
}
float d_ggx(float ndh, float rough) {
    float a = rough * rough;
    float a2 = a * a;
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / max(PI_ * d * d, 0.00001);
}
float v_smith(float ndv, float ndl, float rough) {
    float r = rough + 1.0;
    float k = (r * r) / 8.0;
    float gv = ndv / (ndv * (1.0 - k) + k);
    float gl = ndl / (ndl * (1.0 - k) + k);
    return gv * gl / max(4.0 * ndv * ndl, 0.0001);
}

vec3 perturb_normal(vec3 N, vec3 pos, vec2 uv, vec3 map_n, float strength) {
    vec3 q0 = dFdx(pos);
    vec3 q1 = dFdy(pos);
    vec2 st0 = dFdx(uv);
    vec2 st1 = dFdy(uv);
    vec3 Nn = normalize(N);
    vec3 q1perp = cross(q1, Nn);
    vec3 q0perp = cross(Nn, q0);
    vec3 T = q1perp * st0.x + q0perp * st1.x;
    vec3 B = q1perp * st0.y + q0perp * st1.y;
    float det = max(dot(T, T), dot(B, B));
    float scale = (det == 0.0) ? 0.0 : inversesqrt(det);
    return normalize(T * (map_n.x * strength) * scale + B * (map_n.y * strength) * scale + Nn * map_n.z);
}

vec3 shade_pbr(vec3 world_pos, vec3 N, vec3 albedo, float rough, float metallic, vec3 emissive, float shadow_override) {
    N = normalize(N);
    vec3 V = normalize(uCamPos - world_pos);
    float ndv = max(dot(N, V), 0.001);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    // Shadow (shadow_override >= 0 overrides sun shadow).
    float ndl = max(dot(N, uSunDir), 0.0);
    float sh = 0.0;
    if (ndl > 0.0) {
        sh = shadow_override >= 0.0 ? shadow_override : shadow_factor(world_pos, N);
    }
    vec3 color = vec3(0.0);

    if (ndl > 0.0 && sh > 0.001) {
        vec3 H = normalize(uSunDir + V);
        float ndh = max(dot(N, H), 0.0);
        float vdh = max(dot(V, H), 0.0);
        vec3 F = f_schlick(F0, vdh);
        float D = d_ggx(ndh, rough);
        float Vis = v_smith(ndv, ndl, rough);
        vec3 spec = F * D * Vis;
        vec3 kd = (1.0 - F) * (1.0 - metallic);
        color += (kd * albedo / PI_ + spec) * uSunColor * ndl * sh;
    }

    // Hemisphere sky + ground ambient irradiance and rough sky reflection.
    float hemi = 0.5 + 0.5 * N.y;
    vec3 sky_amb = mix(uGroundColor, mix(uSkyHorizon, uSkyZenith, 0.45) * (1.15 - uNightFactor * 0.3), hemi);
    vec3 ambient_term = albedo * sky_amb * (1.0 - metallic * 0.65) * (0.55 + 0.45 * (1.0 - rough));
    vec3 R = reflect(-V, N);
    vec3 env_sky = mix(uSkyHorizon, uSkyZenith, clamp(R.y * 1.4, 0.0, 1.0));
    // Neon city horizon bounce at night (pink/violet glow reflecting in car paint & glass).
    env_sky += vec3(0.30, 0.06, 0.24) * uNightFactor * (1.0 - clamp(abs(R.y) * 2.5, 0.0, 1.0));
    vec3 F_env = f_schlick(F0, ndv) * (1.0 - rough * 0.65);
    color += ambient_term + env_sky * F_env * mix(1.0, 0.25, metallic) + env_sky * metallic * albedo * F_env * 1.2;

    // Dynamic point / spot lights (capped 32).
    for (int i = 0; i < 32; ++i) {
        if (i >= uPointCount) break;
        vec3 lv = uPointPos[i].xyz - world_pos;
        float radius = uPointPos[i].w;
        float d2 = dot(lv, lv);
        if (d2 > radius * radius) continue;
        float d = sqrt(max(d2, 0.0001));
        vec3 L = lv / d;
        float spot = 1.0;
        float scos = uSpotDir[i].w;
        if (scos >= 0.0) {
            float cd = dot(-L, normalize(uSpotDir[i].xyz));
            spot = smoothstep(scos, mix(1.0, scos, 0.35), cd);
            if (spot <= 0.001) continue;
        }
        float x = clamp(d / radius, 0.0, 1.0);
        float fall = 1.0 - x * x;
        float att = (fall * fall) / (1.0 + 0.22 * d + 0.07 * d2 / max(radius * 0.18, 1.0));
        att *= spot;
        float l_ndl = max(dot(N, L), 0.0);
        if (l_ndl <= 0.001 && uNightFactor < 0.8) continue;
        vec3 H = normalize(L + V);
        float ndh = max(dot(N, H), 0.0);
        vec3 F = f_schlick(F0, max(dot(V, H), 0.0));
        float D = d_ggx(ndh, max(rough, 0.08));
        float Vis = v_smith(ndv, max(l_ndl, 0.01), rough);
        vec3 radiance = uPointCol[i].rgb * uPointCol[i].w * att;
        color += ((1.0 - F) * (1.0 - metallic) * albedo / PI_ * l_ndl * 2.2 + F * D * Vis * l_ndl * 3.5) * radiance;
    }

    color += emissive;
    // Distance + subtle height fog with sun-scatter tint.
    float dist = length(uCamPos - world_pos);
    float fog = 1.0 - exp(-uFogDensity * dist);
    fog *= clamp(1.0 - max(world_pos.y - 80.0, 0.0) * 0.004, 0.35, 1.0);
    float sd = max(dot(-V, uSunDir), 0.0);
    float sd2 = sd * sd;
    float sun_amt = sd2 * sd2 * sd2;
    vec3 fog_col = mix(uFogColor, uSunColor * 0.16, sun_amt * (1.0 - uNightFactor * 0.85) * 0.7);
    color = mix(color, fog_col, clamp(fog, 0.0, 0.96));
    return color;
}
)";

const std::string WORLD_FS = std::string("#version 330 core\n") +
R"(
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;
in vec3 vColor;
in vec4 vShadowCoord;
flat in int vFlags;
in vec4 vTint;
in vec4 vEmissive;
)" + LIGHT_GLSL + R"(
out vec4 fragColor;

void main() {
    int flags = vFlags;
    vec3 albedo_factor = ((flags & 64) != 0) ? vTint.rgb : uMatAlbedo;
    vec3 vcol = ((flags & 2) != 0) ? vec3(1.0) : vColor;
    vec3 albedo = albedo_factor * vcol;
    if (uHasBaseTex == 1) {
        vec3 texel = texture(uBaseColorMap, vUv).rgb;
        float luminance = dot(texel, vec3(0.2126, 0.7152, 0.0722));
        albedo *= max(vec3(0), mix(vec3(luminance), texel, uTextureSaturation));
    }

    vec3 N = normalize(vNormal);
    if (gl_FrontFacing == false) N = -N;
    if (uHasNormalTex == 1) {
        vec3 map_n = texture(uNormalMap, vUv).xyz * 2.0 - 1.0;
        N = perturb_normal(N, vWorldPos, vUv, map_n, uNormalStrength);
    }

    float rough = uRoughness;
    // Wet road puddles on upward-facing ground surfaces.
    if (N.y > 0.75 && vWorldPos.y < 0.35 && uWetness > 0.01) {
        float p = vnoise2(vWorldPos.xz * 0.14) * 0.65 + vnoise2(vWorldPos.xz * 0.41) * 0.35;
        float puddle = smoothstep(0.56, 0.74, p) * uWetness;
        rough = mix(rough, 0.07, puddle);
        albedo *= mix(1.0, 0.72, uWetness * 0.7);
    }

    vec3 em = vEmissive.x >= 0.0 ? vEmissive.xyz : uMatEmissive;
    vec3 emissive = em * vEmissive.w;
    if (uHasEmissiveTex == 1) {
        vec3 et = texture(uEmissiveMap, vUv).rgb;
        if (em.x < 1e-4 && em.y < 1e-4 && em.z < 1e-4) emissive = et * vEmissive.w;
        else emissive *= et;
    }

    float alpha = vTint.a;
    vec3 color;
    if ((flags & 1) != 0) { // Unlit (neon trim, signs, fullbright markers)
        color = albedo + emissive;
        float dist = length(uCamPos - vWorldPos);
        float fog = 1.0 - exp(-uFogDensity * 0.65 * dist);
        color = mix(color, uFogColor, clamp(fog, 0.0, 0.9));
    } else {
        color = shade_pbr(vWorldPos, N, albedo, rough, uMetallic, emissive, -1.0);
    }
    fragColor = vec4(color, alpha);
}
)";

const char* DEPTH_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=4) in vec4 iM0;
layout(location=5) in vec4 iM1;
layout(location=6) in vec4 iM2;
layout(location=7) in vec4 iM3;
uniform mat4 uLightVP;
void main() {
    mat4 model = mat4(iM0, iM1, iM2, iM3);
    gl_Position = uLightVP * model * vec4(aPos, 1.0);
}
)";
const char* DEPTH_FS = R"(
#version 330 core
void main() {}
)";

const char* FS_TRI_VS = R"(
#version 330 core
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char* SKY_FS = R"(
#version 330 core
in vec2 vUv;
uniform mat4 uInvViewProj;
uniform vec3 uCamPos;
uniform vec3 uSunDir;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uSunColor;
uniform float uNightFactor;
uniform float uTime;
uniform float uClouds;
out vec4 fragColor;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1, 0)), f.x),
               mix(hash12(i + vec2(0, 1)), hash12(i + vec2(1, 1)), f.x), f.y);
}
float fbm(vec2 p) {
    float v = 0.0, a = 0.5;
    for (int i = 0; i < 5; ++i) { v += vnoise(p) * a; p = p * 2.03 + vec2(17.1, 9.3); a *= 0.5; }
    return v;
}

void main() {
    vec4 farp = uInvViewProj * vec4(vUv * 2.0 - 1.0, 1.0, 1.0);
    vec3 dir = normalize(farp.xyz / farp.w - uCamPos);
    float y = clamp(dir.y, -0.2, 1.0);
    float horizon_w = pow(1.0 - clamp(y, 0.0, 1.0), 3.2);
    vec3 sky = mix(uSkyZenith, uSkyHorizon, horizon_w);

    // Warm sunset band near sun azimuth.
    float sun_dot = max(dot(dir, uSunDir), 0.0);
    sky += uSunColor * 0.045 * pow(sun_dot, 6.0) * (1.0 - uNightFactor * 0.8);
    sky += uSunColor * 0.11 * pow(sun_dot, 48.0);

    // Sun disc + glow (HDR bright so bloom catches it).
    float disc = smoothstep(0.99955, 0.99985, sun_dot);
    float halo = pow(sun_dot, 350.0) * 1.8;
    sky += uSunColor * (disc * 22.0 + halo) * (1.0 - uNightFactor * 0.9);

    // Moon (cool pale disc offset from sun).
    vec3 moon_dir = normalize(vec3(-uSunDir.x, max(0.25, -uSunDir.y + 0.45), -uSunDir.z));
    float moon_dot = max(dot(dir, moon_dir), 0.0);
    float moon_disc = smoothstep(0.99945, 0.99965, moon_dot);
    sky += vec3(0.75, 0.85, 1.0) * moon_disc * 3.2 * uNightFactor;
    sky += vec3(0.18, 0.26, 0.45) * pow(moon_dot, 90.0) * 0.35 * uNightFactor;

    // Stars at night.
    if (uNightFactor > 0.05 && dir.y > 0.02) {
        vec2 sp = dir.xz / (dir.y + 0.35) * 260.0;
        vec2 cell = floor(sp);
        float h = hash12(cell);
        if (h > 0.993) {
            vec2 f = fract(sp) - 0.5;
            float s = exp(-dot(f, f) * 22.0);
            float tw = 0.75 + 0.25 * sin(uTime * 3.0 + h * 500.0);
            sky += vec3(0.8, 0.88, 1.0) * s * tw * uNightFactor * smoothstep(0.02, 0.2, dir.y) * 2.0;
        }
    }

    // Procedural drifting clouds with sun-lit edges.
    if (dir.y > 0.0 && uClouds > 0.0) {
        vec2 cp = dir.xz / (dir.y + 0.14) * 1.4 + vec2(uTime * 0.012, uTime * 0.004);
        float c = fbm(cp);
        float cov = smoothstep(0.50, 0.76, c);
        float edge = fbm(cp + uSunDir.xz * 0.18);
        vec3 cloud_dark = mix(vec3(0.55, 0.56, 0.64), vec3(0.18, 0.17, 0.28), uNightFactor);
        vec3 cloud_lit = mix(uSunColor * 0.24 + vec3(0.55, 0.55, 0.58), vec3(0.35, 0.30, 0.48), uNightFactor);
        float lit_t = clamp((edge - c) * 3.5 + 0.55, 0.0, 1.0);
        vec3 cloud_col = mix(cloud_dark, cloud_lit, lit_t);
        float fade_horizon = smoothstep(0.0, 0.14, dir.y);
        sky = mix(sky, cloud_col, cov * 0.82 * fade_horizon * uClouds);
    }
    fragColor = vec4(max(sky, vec3(0.0)), 1.0);
}
)";

const std::string WATER_FS = std::string("#version 330 core\n") +
R"(
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;
in vec3 vColor;
in vec4 vShadowCoord;
flat in int vFlags;
in vec4 vTint;
in vec4 vEmissive;
)" + LIGHT_GLSL + R"(
out vec4 fragColor;

vec3 wave_normal(vec2 p, float t) {
    float h = 0.0;
    float dx = 0.0, dz = 0.0;
    // Sum of directional sine waves: analytic gradient -> crisp moving ripples.
    const vec2 dirs[8] = vec2[](
        vec2(0.94, 0.34), vec2(-0.71, 0.70), vec2(0.37, -0.93), vec2(0.98, -0.20),
        vec2(-0.45, -0.89), vec2(0.80, 0.60), vec2(-0.99, 0.12), vec2(0.28, 0.96));
    const float freq[8] = float[](0.32, 0.55, 0.91, 1.45, 2.3, 3.7, 5.6, 8.4);
    const float amp[8]  = float[](0.11, 0.07, 0.045, 0.03, 0.02, 0.013, 0.009, 0.006);
    for (int i = 0; i < 8; ++i) {
        float ph = dot(p, dirs[i]) * freq[i] + t * (0.9 + float(i) * 0.32);
        float c = cos(ph) * amp[i] * freq[i];
        dx += dirs[i].x * c;
        dz += dirs[i].y * c;
    }
    return normalize(vec3(-dx, 1.0, -dz));
}

void main() {
    vec3 N = wave_normal(vWorldPos.xz, uTime);
    vec3 V = normalize(uCamPos - vWorldPos);
    float ndv = max(dot(N, V), 0.0);
    float om = 1.0 - ndv;
    float om2 = om * om;
    float fres = 0.02 + 0.98 * (om2 * om2 * om);

    vec3 deep = mix(vec3(0.008, 0.055, 0.075), vec3(0.004, 0.012, 0.026), uNightFactor);
    // Sunset turquoise shallow tint + neon horizon reflection.
    vec3 refl_dir = reflect(-V, N);
    vec3 refl_sky = mix(uSkyHorizon, uSkyZenith, clamp(refl_dir.y * 1.6, 0.0, 1.0));
    refl_sky += vec3(0.22, 0.05, 0.28) * uNightFactor * (1.0 - clamp(refl_dir.y * 3.0, 0.0, 1.0));

    // Sun specular glints on waves.
    vec3 H = normalize(uSunDir + V);
    float spec = pow(max(dot(N, H), 0.0), 320.0) * 4.5 + pow(max(dot(N, H), 0.0), 40.0) * 0.15;
    vec3 color = mix(deep, refl_sky, fres) + uSunColor * spec * max(uSunDir.y, 0.08);

    // Dynamic lights specular reflections on water (street lights, neon, police).
    for (int i = 0; i < 16; ++i) {
        if (i >= uPointCount) break;
        vec3 lv = uPointPos[i].xyz - vWorldPos;
        float r = uPointPos[i].w;
        float d2 = dot(lv, lv);
        if (d2 > r * r * 2.5) continue;
        vec3 L = normalize(lv);
        vec3 lh = normalize(L + V);
        float s = pow(max(dot(N, lh), 0.0), 160.0);
        float att = exp(-d2 / max(r * r * 0.6, 1.0));
        color += uPointCol[i].rgb * uPointCol[i].w * s * att * 0.9;
    }

    float dist = length(uCamPos - vWorldPos);
    float fog = 1.0 - exp(-uFogDensity * dist);
    color = mix(color, uFogColor, clamp(fog, 0.0, 0.95));
    fragColor = vec4(color, vTint.a);
}
)";

const char* BRIGHT_FS = R"(
#version 330 core
in vec2 vUv;
uniform sampler2D uTex;
uniform float uThreshold;
out vec4 fragColor;
void main() {
    vec3 c = texture(uTex, vUv).rgb;
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float knee = uThreshold * 0.5;
    float soft = clamp(lum - uThreshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / max(4.0 * knee, 0.0001);
    float contrib = max(soft, lum - uThreshold) / max(lum, 0.0001);
    fragColor = vec4(c * contrib, 1.0);
}
)";

const char* BLUR_FS = R"(
#version 330 core
in vec2 vUv;
uniform sampler2D uTex;
uniform vec2 uDir; // (1/w, 0) or (0, 1/h)
out vec4 fragColor;
void main() {
    vec3 c = texture(uTex, vUv).rgb * 0.227027;
    c += texture(uTex, vUv + uDir * 1.384615).rgb * 0.316216;
    c += texture(uTex, vUv - uDir * 1.384615).rgb * 0.316216;
    c += texture(uTex, vUv + uDir * 3.230769).rgb * 0.070270;
    c += texture(uTex, vUv - uDir * 3.230769).rgb * 0.070270;
    fragColor = vec4(c, 1.0);
}
)";

const char* COMP_FS = R"(
#version 330 core
in vec2 vUv;
uniform sampler2D uHdr;
uniform sampler2D uBloom0;
uniform sampler2D uBloom1;
uniform sampler2D uBloom2;
uniform float uExposure;
uniform float uBloomStrength;
uniform int uBloomMips;
uniform float uVignette;
uniform float uChroma;
out vec4 fragColor;

vec3 aces(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}
void main() {
    vec3 hdr;
    if (uChroma > 0.00001) {
        vec2 d = (vUv - 0.5) * uChroma * 0.012;
        hdr.r = texture(uHdr, vUv + d).r;
        hdr.g = texture(uHdr, vUv).g;
        hdr.b = texture(uHdr, vUv - d).b;
    } else {
        hdr = texture(uHdr, vUv).rgb;
    }
    vec3 bloom = texture(uBloom0, vUv).rgb * 0.55;
    if (uBloomMips >= 2) bloom += texture(uBloom1, vUv).rgb * 0.75;
    if (uBloomMips >= 3) bloom += texture(uBloom2, vUv).rgb * 0.95;
    hdr += bloom * uBloomStrength;
    vec3 col = aces(hdr * uExposure);
    // Gentle cinematic saturation + contrast.
    float l = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = mix(vec3(l), col, 1.08);
    col = pow(max(col, vec3(0.0)), vec3(1.0 / 2.2));
    vec2 q = vUv - 0.5;
    float vig = 1.0 - dot(q, q) * uVignette;
    fragColor = vec4(col * vig, 1.0);
}
)";

const char* FXAA_FS = R"(
#version 330 core
in vec2 vUv;
uniform sampler2D uTex;
uniform vec2 uInvRes;
uniform float uSharpness;
uniform int uDoFxaa;
out vec4 fragColor;

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
void main() {
    vec3 rgbM  = texture(uTex, vUv).rgb;
    vec3 outCol = rgbM;
    if (uDoFxaa != 0) {
        vec3 rgbNW = texture(uTex, vUv + vec2(-1.0, -1.0) * uInvRes).rgb;
        vec3 rgbNE = texture(uTex, vUv + vec2( 1.0, -1.0) * uInvRes).rgb;
        vec3 rgbSW = texture(uTex, vUv + vec2(-1.0,  1.0) * uInvRes).rgb;
        vec3 rgbSE = texture(uTex, vUv + vec2( 1.0,  1.0) * uInvRes).rgb;
        float lNW = luma(rgbNW), lNE = luma(rgbNE), lSW = luma(rgbSW), lSE = luma(rgbSE), lM = luma(rgbM);
        float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
        float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
        if (lMax - lMin >= max(0.0312, lMax * 0.125)) {
            vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), ((lNW + lSW) - (lNE + lSE)));
            float dirReduce = max((lNW + lNE + lSW + lSE) * 0.03125, 1.0 / 128.0);
            float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
            dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * uInvRes;
            vec3 rgbA = 0.5 * (texture(uTex, vUv + dir * (1.0 / 3.0 - 0.5)).rgb +
                               texture(uTex, vUv + dir * (2.0 / 3.0 - 0.5)).rgb);
            vec3 rgbB = rgbA * 0.5 + 0.25 * (texture(uTex, vUv + dir * -0.5).rgb +
                                             texture(uTex, vUv + dir * 0.5).rgb);
            float lB = luma(rgbB);
            outCol = (lB < lMin || lB > lMax) ? rgbA : rgbB;
        }
    }
    if (uSharpness > 0.001) {
        // Lightweight RCAS-inspired 5-tap contrast-adaptive sharpen for upscaled frames.
        vec3 n = texture(uTex, vUv + vec2(0.0, -uInvRes.y)).rgb;
        vec3 s = texture(uTex, vUv + vec2(0.0,  uInvRes.y)).rgb;
        vec3 w = texture(uTex, vUv + vec2(-uInvRes.x, 0.0)).rgb;
        vec3 e = texture(uTex, vUv + vec2( uInvRes.x, 0.0)).rgb;
        vec3 minC = min(outCol, min(min(n, s), min(w, e)));
        vec3 maxC = max(outCol, max(max(n, s), max(w, e)));
        vec3 blur = (n + s + w + e) * 0.25;
        vec3 sharp = outCol + (outCol - blur) * (uSharpness * 1.25);
        outCol = clamp(sharp, minC, maxC);
    }
    fragColor = vec4(outCol, 1.0);
}
)";

// Soft additive beams & scrolling mission cylinders (instanced).
const char* CONE_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUv;
layout(location=4) in vec4 iM0;
layout(location=5) in vec4 iM1;
layout(location=6) in vec4 iM2;
layout(location=7) in vec4 iM3;
layout(location=8) in vec4 iTint;
layout(location=9) in vec4 iEmissive;
layout(location=10) in vec4 iParams;
uniform mat4 uViewProj;
out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUv;
out vec4 vTint;
out vec4 vEmissive;
flat out int vFlags;
void main() {
    mat4 m = mat4(iM0, iM1, iM2, iM3);
    vec4 wp = m * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vNormal = normalize(mat3(m) * aNormal);
    vUv = aUv;
    vTint = iTint;
    vEmissive = iEmissive;
    vFlags = int(iParams.z + 0.5);
    gl_Position = uViewProj * wp;
}
)";
const char* CONE_FS = R"(
#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;
in vec4 vTint;
in vec4 vEmissive;
flat in int vFlags;
uniform vec3 uCamPos;
uniform float uTime;
out vec4 fragColor;
void main() {
    vec3 V = normalize(uCamPos - vWorldPos);
    float edge = pow(abs(dot(normalize(vNormal), V)), 1.6); // soft grazing falloff
    vec3 c;
    float a;
    if ((vFlags & 512) != 0) {
        // DF_Marker (1<<9 = 512): scrolling beacon cylinder.
        c = vTint.rgb * 2.4 + vEmissive.xyz * 0.4;
        float scroll = sin(vUv.y * 20.0 - uTime * 5.0) * 0.3 + 0.7;
        float band = smoothstep(0.02, 0.2, vUv.y) * (1.0 - smoothstep(0.8, 1.0, vUv.y));
        a = edge * (0.34 + 0.30 * scroll) * band * vTint.a;
    } else {
        // Volumetric light beam: bright near apex (vUv.y = 1), fading toward base (vUv.y = 0)
        float along = clamp(vUv.y, 0.0, 1.0);
        float fade = pow(along, 1.6) * (0.55 + 0.45 * edge);
        float dust = 0.85 + 0.15 * sin(vUv.x * 50.0 + uTime * 2.0);
        c = vTint.rgb * 1.8;
        a = fade * dust * vTint.a * 0.42;
    }
    fragColor = vec4(c * a, 1.0);
}
)";

// Particle billboards.
const char* PART_VS = R"(
#version 330 core
layout(location=0) in vec2 aCorner; // (-0.5..0.5)
layout(location=1) in vec4 iPosSize;  // xyz pos, size
layout(location=2) in vec4 iColor;    // rgb color, alpha
layout(location=3) in vec2 iRotKind;  // rotation, kind (0 soft, 1 fire, 2 spark, 3 ring)
uniform mat4 uViewProj;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
out vec2 vUv;
out vec4 vColor;
out float vKind;
void main() {
    float c = cos(iRotKind.x), s = sin(iRotKind.x);
    vec2 rc = vec2(aCorner.x * c - aCorner.y * s, aCorner.x * s + aCorner.y * c);
    vec3 wp = iPosSize.xyz + (uCamRight * rc.x + uCamUp * rc.y) * iPosSize.w;
    vUv = aCorner * 2.0; // -1..1
    vColor = iColor;
    vKind = iRotKind.y;
    gl_Position = uViewProj * vec4(wp, 1.0);
}
)";
const char* PART_FS = R"(
#version 330 core
in vec2 vUv;
in vec4 vColor;
in float vKind;
out vec4 fragColor;
float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vn(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f*f*(3.0-2.0*f);
    return mix(mix(hash12(i), hash12(i+vec2(1,0)), f.x), mix(hash12(i+vec2(0,1)), hash12(i+vec2(1,1)), f.x), f.y);
}
void main() {
    float r = length(vUv);
    if (r > 1.0) discard;
    float a = 0.0;
    vec3 c = vColor.rgb;
    int k = int(vKind + 0.5);
    if (k == 3) { // shockwave ring
        a = smoothstep(0.75, 0.92, r) * (1.0 - smoothstep(0.92, 1.0, r));
    } else if (k == 2) { // spark / hot core
        a = pow(max(0.0, 1.0 - r), 2.5);
        c *= 2.5;
    } else if (k == 1) { // fire / explosion puff
        float n = vn(vUv * 4.0 + vColor.r * 3.0) * 0.5 + vn(vUv * 9.0) * 0.5;
        a = smoothstep(1.0, 0.15, r + (n - 0.5) * 0.45);
        c = mix(c, vec3(1.0, 0.92, 0.55) * 2.4, clamp((1.0 - r) * 1.2 - n * 0.4, 0.0, 1.0)) * 1.8;
    } else { // soft smoke / glow
        float n = vn(vUv * 3.5 + vColor.g * 7.0);
        a = smoothstep(1.0, 0.2, r) * (0.65 + 0.35 * n);
    }
    fragColor = vec4(c, a * vColor.a);
}
)";

const char* HUD_VS = R"(
#version 330 core
layout(location=0) in vec2 aPos;
layout(location=1) in vec4 aColor;
uniform vec2 uScreenSize;
out vec4 vColor;
void main() {
    vec2 ndc = vec2(aPos.x / uScreenSize.x * 2.0 - 1.0, 1.0 - aPos.y / uScreenSize.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    vColor = aColor;
}
)";
const char* HUD_FS = R"(
#version 330 core
in vec4 vColor;
out vec4 fragColor;
void main() { fragColor = vColor; }
)";

// 5x7 bitmap font.
struct Glyph { char ch; u8 rows[7]; };
const Glyph FONT[] = {
    {' ', {0,0,0,0,0,0,0}},
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x17,0x0E}},
    {'D', {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {'$', {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}},
    {':', {0,0x0C,0x0C,0,0x0C,0x0C,0}},
    {'/', {0x01,0x01,0x02,0x04,0x08,0x10,0x10}},
    {'-', {0,0,0,0x1F,0,0,0}},
    {'+', {0,0x04,0x04,0x1F,0x04,0x04,0}},
    {'.', {0,0,0,0,0,0x0C,0x0C}},
    {',', {0,0,0,0,0x0C,0x0C,0x08}},
    {'!', {0x04,0x04,0x04,0x04,0x04,0,0x04}},
    {'%', {0x18,0x19,0x02,0x04,0x08,0x13,0x03}},
    {'?', {0x0E,0x11,0x01,0x02,0x04,0,0x04}},
    {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}},
    {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}},
    {'=', {0,0,0x1F,0,0x1F,0,0}},
    {'_', {0,0,0,0,0,0,0x1F}},
    {'#', {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0}},
    {'*', {0x15,0x0E,0x1F,0x0E,0x15,0,0}},
    {'\'', {0x04,0x04,0x08,0,0,0,0}},
};

void push_v(std::vector<f32>& v, f32 x, f32 y, Color4 c) {
    v.push_back(x); v.push_back(y); v.push_back(c.r); v.push_back(c.g); v.push_back(c.b); v.push_back(c.a);
}


} // namespace

int GpuModel::find_part(const std::string& name) const {
    for (usize i = 0; i < names.size(); ++i) if (names[i] == name) return static_cast<int>(i);
    return -1;
}

math::Vec3 GpuModel::part_center(usize index) const {
    return index < part_centers.size() ? part_centers[index] : math::Vec3(0, 0, 0);
}

math::Vec3 GpuModel::part_top(usize index) const {
    return index < part_tops.size() ? part_tops[index] : math::Vec3(0, 0, 0);
}

namespace {

void destroy_mesh_gl(GpuMesh& m) {
    if (m.inst_vbo) { g_gl.DeleteBuffers(1, &m.inst_vbo); m.inst_vbo = 0; }
    if (m.ebo) { g_gl.DeleteBuffers(1, &m.ebo); m.ebo = 0; }
    if (m.vbo) { g_gl.DeleteBuffers(1, &m.vbo); m.vbo = 0; }
    if (m.vao) { g_gl.DeleteVertexArrays(1, &m.vao); m.vao = 0; }
    if (m.owns_textures) {
        unsigned texs[3] = {m.base_tex, m.normal_tex, m.emissive_tex};
        for (unsigned t : texs) if (t) ::glDeleteTextures(1, &t);
    }
    m.base_tex = m.normal_tex = m.emissive_tex = 0;
    m.index_count = 0;
    m.inst_capacity_bytes = 0;
}

void delete_tex(unsigned& t) {
    if (t) { ::glDeleteTextures(1, &t); t = 0; }
}

void delete_fbo(unsigned& f) {
    if (f) { g_gl.DeleteFramebuffers(1, &f); f = 0; }
}

void delete_rb(unsigned& r) {
    if (r) { g_gl.DeleteRenderbuffers(1, &r); r = 0; }
}

void upload_dynamic_vbo(unsigned vbo, usize& capacity_bytes, const void* data, usize bytes) {
    if (bytes == 0) return;
    g_gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
    if (bytes > capacity_bytes) {
        capacity_bytes = std::max(bytes, capacity_bytes + capacity_bytes / 2);
    }
    // Orphan buffer with steady high-water capacity to avoid reallocations and stalls.
    g_gl.BufferData(GL_ARRAY_BUFFER, static_cast<long long>(capacity_bytes), nullptr, GL_DYNAMIC_DRAW);
    g_gl.BufferSubData(GL_ARRAY_BUFFER, 0, static_cast<long long>(bytes), data);
}

const char* kPointPosNames[32] = {
    "uPointPos[0]", "uPointPos[1]", "uPointPos[2]", "uPointPos[3]",
    "uPointPos[4]", "uPointPos[5]", "uPointPos[6]", "uPointPos[7]",
    "uPointPos[8]", "uPointPos[9]", "uPointPos[10]", "uPointPos[11]",
    "uPointPos[12]", "uPointPos[13]", "uPointPos[14]", "uPointPos[15]",
    "uPointPos[16]", "uPointPos[17]", "uPointPos[18]", "uPointPos[19]",
    "uPointPos[20]", "uPointPos[21]", "uPointPos[22]", "uPointPos[23]",
    "uPointPos[24]", "uPointPos[25]", "uPointPos[26]", "uPointPos[27]",
    "uPointPos[28]", "uPointPos[29]", "uPointPos[30]", "uPointPos[31]"
};
const char* kPointColNames[32] = {
    "uPointCol[0]", "uPointCol[1]", "uPointCol[2]", "uPointCol[3]",
    "uPointCol[4]", "uPointCol[5]", "uPointCol[6]", "uPointCol[7]",
    "uPointCol[8]", "uPointCol[9]", "uPointCol[10]", "uPointCol[11]",
    "uPointCol[12]", "uPointCol[13]", "uPointCol[14]", "uPointCol[15]",
    "uPointCol[16]", "uPointCol[17]", "uPointCol[18]", "uPointCol[19]",
    "uPointCol[20]", "uPointCol[21]", "uPointCol[22]", "uPointCol[23]",
    "uPointCol[24]", "uPointCol[25]", "uPointCol[26]", "uPointCol[27]",
    "uPointCol[28]", "uPointCol[29]", "uPointCol[30]", "uPointCol[31]"
};
const char* kSpotDirNames[32] = {
    "uSpotDir[0]", "uSpotDir[1]", "uSpotDir[2]", "uSpotDir[3]",
    "uSpotDir[4]", "uSpotDir[5]", "uSpotDir[6]", "uSpotDir[7]",
    "uSpotDir[8]", "uSpotDir[9]", "uSpotDir[10]", "uSpotDir[11]",
    "uSpotDir[12]", "uSpotDir[13]", "uSpotDir[14]", "uSpotDir[15]",
    "uSpotDir[16]", "uSpotDir[17]", "uSpotDir[18]", "uSpotDir[19]",
    "uSpotDir[20]", "uSpotDir[21]", "uSpotDir[22]", "uSpotDir[23]",
    "uSpotDir[24]", "uSpotDir[25]", "uSpotDir[26]", "uSpotDir[27]",
    "uSpotDir[28]", "uSpotDir[29]", "uSpotDir[30]", "uSpotDir[31]"
};

bool mat_is_identity(const math::Mat4& m) {
    const math::Mat4 id = math::Mat4::identity();
    for (int i = 0; i < 16; ++i) if (std::abs(m.m[i] - id.m[i]) > 1e-7f) return false;
    return true;
}

} // namespace

void GpuModel::destroy() {
    for (auto& m : parts) destroy_mesh_gl(m);
    parts.clear();
    names.clear();
    part_centers.clear();
    part_tops.clear();
    loaded = false;
}

void Renderer::destroy_mesh(GpuMesh& m) {
    if (g_gl.DeleteBuffers) destroy_mesh_gl(m);
}

unsigned Renderer::upload_texture(const render::GlbTexture& tex, bool srgb, bool repeat) {
    if (!tex.valid()) return 0;
    unsigned t = 0;
    ::glGenTextures(1, &t);
    ::glBindTexture(GL_TEXTURE_2D, t);
    ::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const int internal = srgb ? static_cast<int>(GL_SRGB8_ALPHA8) : static_cast<int>(GL_RGBA8);
    ::glTexImage2D(GL_TEXTURE_2D, 0, internal, static_cast<GLsizei>(tex.width),
                   static_cast<GLsizei>(tex.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, tex.rgba.data());
    const int wrap = repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmaps_enabled_ ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (mipmaps_enabled_) g_gl.GenerateMipmap(GL_TEXTURE_2D);
    // Anisotropic filtering driven by the active graphics quality setting.
    const f32 max_an = max_anisotropy();
    if (max_an >= 1.0f) {
        ::glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::max(1.0f, std::min(max_an, anisotropy_)));
    }
    ::glBindTexture(GL_TEXTURE_2D, 0);
    owned_textures_.push_back(t);
    return t;
}

bool Renderer::create_mesh(const render::Mesh& m, const render::Material& mat, GpuMesh& out,
                           const render::GlbTexture* base,
                           const render::GlbTexture* normal,
                           const render::GlbTexture* emissive,
                           std::string* error) {
    if (m.vertices.empty() || m.indices.size() < 3) {
        if (error) *error = "create_mesh: empty geometry";
        return false;
    }
    destroy_mesh_gl(out);

    out.bounds = {};
    const bool has_tf = !mat_is_identity(m.transform);
    std::vector<f32> verts(m.vertices.size() * 11, 0.0f);
    for (usize i = 0; i < m.vertices.size(); ++i) {
        const auto& v = m.vertices[i];
        math::Vec3 p = has_tf ? m.transform.transform_point(v.position) : v.position;
        out.bounds.include(p);
        math::Vec3 n = has_tf ? m.transform.transform_dir(v.normal).normalized() : v.normal;
        f32* d = &verts[i * 11];
        d[0] = p.x; d[1] = p.y; d[2] = p.z;
        d[3] = n.x; d[4] = n.y; d[5] = n.z;
        d[6] = v.uv.x; d[7] = v.uv.y;
        d[8] = v.color.x; d[9] = v.color.y; d[10] = v.color.z;
    }

    g_gl.GenVertexArrays(1, &out.vao);
    g_gl.GenBuffers(1, &out.vbo);
    g_gl.GenBuffers(1, &out.ebo);
    g_gl.GenBuffers(1, &out.inst_vbo);

    g_gl.BindVertexArray(out.vao);
    g_gl.BindBuffer(GL_ARRAY_BUFFER, out.vbo);
    g_gl.BufferData(GL_ARRAY_BUFFER, static_cast<long long>(verts.size() * sizeof(f32)), verts.data(), GL_STATIC_DRAW);
    g_gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.ebo);
    g_gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<long long>(m.indices.size() * sizeof(u32)), m.indices.data(), GL_STATIC_DRAW);

    const int stride = 11 * static_cast<int>(sizeof(f32));
    auto attr = [&](unsigned loc, int count, int offset_bytes) {
        g_gl.EnableVertexAttribArray(loc);
        g_gl.VertexAttribPointer(loc, count, GL_FLOAT, 0, stride, reinterpret_cast<const void*>(static_cast<intptr_t>(offset_bytes)));
        g_gl.VertexAttribDivisor(loc, 0);
    };
    attr(0, 3, 0);
    attr(1, 3, 12);
    attr(2, 2, 24);
    attr(3, 3, 32);

    // Per-instance stream: 7 vec4 attributes at locations 4..10, stride 112 bytes.
    g_gl.BindBuffer(GL_ARRAY_BUFFER, out.inst_vbo);
    out.inst_capacity_bytes = 64 * 28 * sizeof(f32);
    g_gl.BufferData(GL_ARRAY_BUFFER, static_cast<long long>(out.inst_capacity_bytes), nullptr, GL_DYNAMIC_DRAW);
    for (unsigned k = 0; k < 7; ++k) {
        const unsigned loc = 4 + k;
        g_gl.EnableVertexAttribArray(loc);
        g_gl.VertexAttribPointer(loc, 4, GL_FLOAT, 0, 28 * sizeof(f32),
                                 reinterpret_cast<const void*>(static_cast<intptr_t>(k * 16)));
        g_gl.VertexAttribDivisor(loc, 1);
    }
    g_gl.BindVertexArray(0);
    g_gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    g_gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    out.index_count = static_cast<unsigned>(m.indices.size());
    out.material = mat;
    out.double_sided = m.double_sided;
    out.owns_textures = true;
    out.normal_strength = normal ? 1.0f : 1.0f;
    if (base && base->valid()) out.base_tex = upload_texture(*base, true, true);
    if (normal && normal->valid() && normal_maps_enabled_) out.normal_tex = upload_texture(*normal, false, true);
    if (emissive && emissive->valid() && emissive_maps_enabled_) out.emissive_tex = upload_texture(*emissive, true, true);
    return out.vao != 0 && out.index_count > 0;
}

bool Renderer::load_glb_model(const std::string& path, GpuModel& out, f32 target_size,
                              int fit_mode, bool ground_pivot, std::string* error) {
    out.destroy();
    render::GlbDocument doc;
    if (!render::load_glb_file(path, doc, error)) return false;
    if (doc.meshes.empty()) {
        if (error) *error = "load_glb_model: document has no meshes: " + path;
        return false;
    }

    math::Vec3 bmin(1e30f, 1e30f, 1e30f), bmax(-1e30f, -1e30f, -1e30f);
    for (const auto& sub : doc.meshes) {
        GpuMesh gm;
        const render::GlbTexture* bp = sub.base_color_texture.valid() ? &sub.base_color_texture : nullptr;
        const render::GlbTexture* np = sub.normal_texture.valid() ? &sub.normal_texture : nullptr;
        const render::GlbTexture* ep = sub.emissive_texture.valid() ? &sub.emissive_texture : nullptr;
        if (!create_mesh(sub.mesh, sub.material, gm, bp, np, ep, error)) {
            out.destroy();
            return false;
        }
        gm.normal_strength = sub.normal_scale;

        math::Vec3 pmin(1e30f, 1e30f, 1e30f), pmax(-1e30f, -1e30f, -1e30f);
        const bool has_tf = !mat_is_identity(sub.mesh.transform);
        for (const auto& v : sub.mesh.vertices) {
            const math::Vec3 p = has_tf ? sub.mesh.transform.transform_point(v.position) : v.position;
            pmin.x = std::min(pmin.x, p.x); pmin.y = std::min(pmin.y, p.y); pmin.z = std::min(pmin.z, p.z);
            pmax.x = std::max(pmax.x, p.x); pmax.y = std::max(pmax.y, p.y); pmax.z = std::max(pmax.z, p.z);
        }
        bmin.x = std::min(bmin.x, pmin.x); bmin.y = std::min(bmin.y, pmin.y); bmin.z = std::min(bmin.z, pmin.z);
        bmax.x = std::max(bmax.x, pmax.x); bmax.y = std::max(bmax.y, pmax.y); bmax.z = std::max(bmax.z, pmax.z);

        const math::Vec3 c = (pmin + pmax) * 0.5f;
        out.parts.push_back(gm);
        out.names.push_back(sub.name.empty() ? ("Part_" + std::to_string(out.parts.size() - 1)) : sub.name);
        out.part_centers.push_back(c);
        out.part_tops.push_back(math::Vec3(c.x, pmax.y, c.z));
    }

    out.bounds_min = bmin;
    out.bounds_max = bmax;
    const math::Vec3 span = bmax - bmin;
    const f32 sx = std::max(span.x, 1e-4f), sy = std::max(span.y, 1e-4f), sz = std::max(span.z, 1e-4f);

    f32 fit = 1.0f, yaw = 0.0f;
    if (target_size > 0.0f) {
        if (fit_mode == 1) {
            // Vehicle: longest horizontal axis is length -> align to +Z.
            if (sx > sz * 1.12f) yaw = -0.5f * PI;
            fit = target_size / (sx > sz ? sx : sz);
        } else if (fit_mode == 2) {
            fit = target_size / sy; // Height fit (characters, palms, props).
        } else if (fit_mode == 3) {
            fit = target_size / std::max(sx, std::max(sy, sz));
        } else {
            fit = target_size / std::max(sx, std::max(sy, sz));
        }
    }
    // In model space after T(offset): center X/Z at 0, pivot Y at ground (or bbox center).
    const math::Vec3 offset(-(bmin.x + bmax.x) * 0.5f,
                            ground_pivot ? -bmin.y : -(bmin.y + bmax.y) * 0.5f,
                            -(bmin.z + bmax.z) * 0.5f);
    out.fit_scale = fit;
    out.offset = offset;
    out.base_yaw = yaw;
    // Applied right-to-left to raw model-space vertices: T(offset) -> R_y(yaw) -> S(fit).
    out.norm_mat = math::Mat4::scaling(math::Vec3(fit, fit, fit)) *
                   math::Mat4::rotation_axis(math::Vec3(0, 1, 0), yaw) *
                   math::Mat4::translation(offset);
    out.loaded = true;
    return true;
}

bool Renderer::make_fbo_color_tex(int w, int h, int internal_fmt, unsigned& fbo, unsigned& tex,
                                  bool depth_renderbuffer, std::string* error) {
    w = std::max(1, w); h = std::max(1, h);
    ::glGenTextures(1, &tex);
    ::glBindTexture(GL_TEXTURE_2D, tex);
    const int type = (internal_fmt == GL_DEPTH_COMPONENT24 || internal_fmt == GL_DEPTH_COMPONENT32F) ? GL_FLOAT : GL_UNSIGNED_BYTE;
    ::glTexImage2D(GL_TEXTURE_2D, 0, internal_fmt, w, h, 0, GL_RGBA, type, nullptr);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    g_gl.GenFramebuffers(1, &fbo);
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    if (internal_fmt == GL_DEPTH_COMPONENT24 || internal_fmt == GL_DEPTH_COMPONENT32F) {
        g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, tex, 0);
        const unsigned none_buf = 0; // GL_NONE
        g_gl.DrawBuffers(0, &none_buf);
        ::glReadBuffer(GL_NONE);
    } else {
        g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        const unsigned draw_bufs[1] = {GL_COLOR_ATTACHMENT0};
        g_gl.DrawBuffers(1, draw_bufs);
    }

    (void)depth_renderbuffer; // Color-only targets here; hdr_tex_fbo_ owns a depth texture.
    const unsigned status = g_gl.CheckFramebufferStatus(GL_FRAMEBUFFER);
    ::glBindTexture(GL_TEXTURE_2D, 0);
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        if (error) *error = "Framebuffer incomplete (status=0x" + std::to_string(status) + ")";
        g_gl.DeleteFramebuffers(1, &fbo); fbo = 0;
        ::glDeleteTextures(1, &tex); tex = 0;
        return false;
    }
    return true;
}

void Renderer::destroy_fbo(FboTex& f) {
    if (f.tex) { ::glDeleteTextures(1, &f.tex); f.tex = 0; }
    if (f.fbo) { g_gl.DeleteFramebuffers(1, &f.fbo); f.fbo = 0; }
    f.w = f.h = 0;
}

void Renderer::rebuild_targets() {
    if (!ctx_ || !ctx_->valid) return;
    std::string err;
    update_render_dimensions();

    // Clean previous size-dependent targets.
    for (auto& lvl : bloom_) { destroy_fbo(lvl[0]); destroy_fbo(lvl[1]); }
    destroy_fbo(ldr_);
    delete_tex(hdr_tex_);
    delete_tex(hdr_depth_tex_);
    delete_fbo(hdr_tex_fbo_);
    delete_rb(hdr_msaa_color_);
    delete_rb(hdr_msaa_depth_);
    delete_fbo(hdr_msaa_fbo_);

    // Resolved HDR color texture + its FBO (with its own depth texture so non-MSAA
    // rendering can target it directly as a fallback).
    ::glGenTextures(1, &hdr_tex_);
    ::glBindTexture(GL_TEXTURE_2D, hdr_tex_);
    ::glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, render_w_, render_h_, 0, GL_RGBA, GL_FLOAT, nullptr);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    ::glGenTextures(1, &hdr_depth_tex_);
    ::glBindTexture(GL_TEXTURE_2D, hdr_depth_tex_);
    ::glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, render_w_, render_h_, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    ::glBindTexture(GL_TEXTURE_2D, 0);

    g_gl.GenFramebuffers(1, &hdr_tex_fbo_);
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, hdr_tex_fbo_);
    g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hdr_tex_, 0);
    g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, hdr_depth_tex_, 0);
    const unsigned color_att[1] = {GL_COLOR_ATTACHMENT0};
    g_gl.DrawBuffers(1, color_att);
    if (g_gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::cerr << "[neon-gpu] HDR texture FBO incomplete\n";
    }

    // Multisampled HDR FBO (renderbuffers) resolved via BlitFramebuffer.
    msaa_samples_ = requested_msaa_samples_;
    if (ctx_) msaa_samples_ = std::min(msaa_samples_, std::max(0, ctx_->max_samples));
    if (msaa_samples_ > 0) {
        g_gl.GenFramebuffers(1, &hdr_msaa_fbo_);
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, hdr_msaa_fbo_);
        g_gl.GenRenderbuffers(1, &hdr_msaa_color_);
        g_gl.BindRenderbuffer(GL_RENDERBUFFER, hdr_msaa_color_);
        g_gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, msaa_samples_, GL_RGBA16F, render_w_, render_h_);
        g_gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, hdr_msaa_color_);

        g_gl.GenRenderbuffers(1, &hdr_msaa_depth_);
        g_gl.BindRenderbuffer(GL_RENDERBUFFER, hdr_msaa_depth_);
        g_gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, msaa_samples_, GL_DEPTH_COMPONENT24, render_w_, render_h_);
        g_gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, hdr_msaa_depth_);

        g_gl.DrawBuffers(1, color_att);
        if (g_gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            msaa_samples_ = 0;
            delete_rb(hdr_msaa_color_);
            delete_rb(hdr_msaa_depth_);
            delete_fbo(hdr_msaa_fbo_);
        }
        g_gl.BindRenderbuffer(GL_RENDERBUFFER, 0);
    }
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);

    // Bloom mip chain (half, quarter, eighth resolution), ping-pong.
    for (int l = 0; l < 3; ++l) {
        const int w = std::max(1, render_w_ >> (l + 1));
        const int h = std::max(1, render_h_ >> (l + 1));
        for (int p = 0; p < 2; ++p) {
            make_fbo_color_tex(w, h, GL_RGBA16F, bloom_[l][p].fbo, bloom_[l][p].tex, false, &err);
            bloom_[l][p].w = w; bloom_[l][p].h = h;
        }
    }
    make_fbo_color_tex(render_w_, render_h_, GL_RGBA8, ldr_.fbo, ldr_.tex, false, &err);
    ldr_.w = render_w_; ldr_.h = render_h_;
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::update_render_dimensions() {
    render_w_ = std::max(64, static_cast<int>(std::lround(static_cast<f32>(width_) * render_scale_)));
    render_h_ = std::max(64, static_cast<int>(std::lround(static_cast<f32>(height_) * render_scale_)));
}

void Renderer::set_render_scale(f32 scale) {
    const f32 clamped = std::clamp(scale, 0.5f, 1.0f);
    const int prev_w = render_w_, prev_h = render_h_;
    render_scale_ = clamped;
    update_render_dimensions();
    if ((render_w_ != prev_w || render_h_ != prev_h) && ctx_ && ctx_->valid && world_prog_) {
        rebuild_targets();
    }
}

void Renderer::cache_uniform_locations() {
    auto load_world = [](unsigned prog, WorldUniforms& u) {
        u = {};
        auto loc = [prog](const char* name) { return g_gl.GetUniformLocation(prog, name); };
        u.view_proj = loc("uViewProj");
        u.light_vp = loc("uLightVP");
        u.near_light_vp = loc("uNearLightVP");
        u.shadow_map = loc("uShadowMap");
        u.near_shadow_map = loc("uNearShadowMap");
        u.local_shadows = loc("uLocalShadows");
        u.base_color_map = loc("uBaseColorMap");
        u.normal_map = loc("uNormalMap");
        u.emissive_map = loc("uEmissiveMap");
        u.has_base_tex = loc("uHasBaseTex");
        u.has_normal_tex = loc("uHasNormalTex");
        u.has_emissive_tex = loc("uHasEmissiveTex");
        u.uv_transform = loc("uUvTransform");
        u.texture_saturation = loc("uTextureSaturation");
        u.mat_albedo = loc("uMatAlbedo");
        u.mat_emissive = loc("uMatEmissive");
        u.roughness = loc("uRoughness");
        u.metallic = loc("uMetallic");
        u.normal_strength = loc("uNormalStrength");
        u.cam_pos = loc("uCamPos");
        u.sun_dir = loc("uSunDir");
        u.sun_color = loc("uSunColor");
        u.sky_zenith = loc("uSkyZenith");
        u.sky_horizon = loc("uSkyHorizon");
        u.ground_color = loc("uGroundColor");
        u.fog_color = loc("uFogColor");
        u.fog_density = loc("uFogDensity");
        u.night_factor = loc("uNightFactor");
        u.wetness = loc("uWetness");
        u.time = loc("uTime");
        u.shadow_texel = loc("uShadowTexel");
        u.sun_filter = loc("uSunFilter");
        u.bias_scale = loc("uBiasScale");
        u.shadow_softness = loc("uShadowSoftness");
        u.shadow_samples = loc("uShadowSamples");
        u.point_count = loc("uPointCount");
        for (int i = 0; i < 32; ++i) {
            u.pt_pos[i] = loc(kPointPosNames[i]);
            u.pt_col[i] = loc(kPointColNames[i]);
            u.spot_dir[i] = loc(kSpotDirNames[i]);
        }
    };
    load_world(world_prog_, u_world_);
    load_world(water_prog_, u_water_);
    u_depth_.light_vp = g_gl.GetUniformLocation(depth_prog_, "uLightVP");
    u_sky_.inv_view_proj = g_gl.GetUniformLocation(sky_prog_, "uInvViewProj");
    u_sky_.cam_pos = g_gl.GetUniformLocation(sky_prog_, "uCamPos");
    u_sky_.sun_dir = g_gl.GetUniformLocation(sky_prog_, "uSunDir");
    u_sky_.sky_zenith = g_gl.GetUniformLocation(sky_prog_, "uSkyZenith");
    u_sky_.sky_horizon = g_gl.GetUniformLocation(sky_prog_, "uSkyHorizon");
    u_sky_.sun_color = g_gl.GetUniformLocation(sky_prog_, "uSunColor");
    u_sky_.night_factor = g_gl.GetUniformLocation(sky_prog_, "uNightFactor");
    u_sky_.time = g_gl.GetUniformLocation(sky_prog_, "uTime");
    u_sky_.clouds = g_gl.GetUniformLocation(sky_prog_, "uClouds");
    u_bright_.tex = g_gl.GetUniformLocation(bright_prog_, "uTex");
    u_bright_.threshold = g_gl.GetUniformLocation(bright_prog_, "uThreshold");
    u_blur_.tex = g_gl.GetUniformLocation(blur_prog_, "uTex");
    u_blur_.dir = g_gl.GetUniformLocation(blur_prog_, "uDir");
    u_comp_.hdr = g_gl.GetUniformLocation(comp_prog_, "uHdr");
    u_comp_.bloom0 = g_gl.GetUniformLocation(comp_prog_, "uBloom0");
    u_comp_.bloom1 = g_gl.GetUniformLocation(comp_prog_, "uBloom1");
    u_comp_.bloom2 = g_gl.GetUniformLocation(comp_prog_, "uBloom2");
    u_comp_.exposure = g_gl.GetUniformLocation(comp_prog_, "uExposure");
    u_comp_.bloom_strength = g_gl.GetUniformLocation(comp_prog_, "uBloomStrength");
    u_comp_.bloom_mips = g_gl.GetUniformLocation(comp_prog_, "uBloomMips");
    u_comp_.vignette = g_gl.GetUniformLocation(comp_prog_, "uVignette");
    u_comp_.chroma = g_gl.GetUniformLocation(comp_prog_, "uChroma");
    u_fxaa_.tex = g_gl.GetUniformLocation(fxaa_prog_, "uTex");
    u_fxaa_.inv_res = g_gl.GetUniformLocation(fxaa_prog_, "uInvRes");
    u_fxaa_.sharpness = g_gl.GetUniformLocation(fxaa_prog_, "uSharpness");
    u_fxaa_.do_fxaa = g_gl.GetUniformLocation(fxaa_prog_, "uDoFxaa");
    u_part_.view_proj = g_gl.GetUniformLocation(part_prog_, "uViewProj");
    u_part_.cam_right = g_gl.GetUniformLocation(part_prog_, "uCamRight");
    u_part_.cam_up = g_gl.GetUniformLocation(part_prog_, "uCamUp");
    u_cone_.view_proj = g_gl.GetUniformLocation(cone_prog_, "uViewProj");
    u_cone_.cam_pos = g_gl.GetUniformLocation(cone_prog_, "uCamPos");
    u_cone_.time = g_gl.GetUniformLocation(cone_prog_, "uTime");
    u_hud_.screen_size = g_gl.GetUniformLocation(hud_prog_, "uScreenSize");
}

bool Renderer::initialize(GpuGlContext& ctx, int width, int height, std::string* error,
                          int shadow_size, bool msaa) {
    shutdown();
    ctx_ = &ctx;
    if (!ctx.valid) { if (error) *error = "GL context invalid"; return false; }
    width_ = std::max(64, width);
    height_ = std::max(64, height);
    update_render_dimensions();
    shadow_size_ = std::max(512, shadow_size);

    bool failed = false;
    auto link = [&](const char* vs, const char* fs, const char* label) -> unsigned {
        if (failed) return 0;
        std::string local_err;
        unsigned p = ctx_->link_program(vs, fs, &local_err);
        failed = !p;
        if (!p && error) *error = std::string(label) + ": " + local_err;
        return p;
    };
    world_prog_ = link(WORLD_VS, WORLD_FS.c_str(), "world");
    depth_prog_ = link(DEPTH_VS, DEPTH_FS, "depth");
    sky_prog_ = link(FS_TRI_VS, SKY_FS, "sky");
    water_prog_ = link(WORLD_VS, WATER_FS.c_str(), "water");
    bright_prog_ = link(FS_TRI_VS, BRIGHT_FS, "bright");
    blur_prog_ = link(FS_TRI_VS, BLUR_FS, "blur");
    comp_prog_ = link(FS_TRI_VS, COMP_FS, "composite");
    fxaa_prog_ = link(FS_TRI_VS, FXAA_FS, "fxaa");
    part_prog_ = link(PART_VS, PART_FS, "particles");
    cone_prog_ = link(CONE_VS, CONE_FS, "cones");
    hud_prog_ = link(HUD_VS, HUD_FS, "hud");

    if (!world_prog_ || !depth_prog_ || !sky_prog_ || !water_prog_ || !bright_prog_ ||
        !blur_prog_ || !comp_prog_ || !fxaa_prog_ || !part_prog_ || !cone_prog_ || !hud_prog_) {
        shutdown();
        return false;
    }

    cache_uniform_locations();

    // 1x1 white fallback texture.
    const u8 white_px[4] = {255, 255, 255, 255};
    ::glGenTextures(1, &white_tex_);
    ::glBindTexture(GL_TEXTURE_2D, white_tex_);
    ::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    ::glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white_px);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    ::glBindTexture(GL_TEXTURE_2D, 0);

    if (!set_shadow_map_size(shadow_size_, error)) {
        shutdown();
        return false;
    }
    g_gl.GenVertexArrays(1, &fullscreen_vao_);

    // HUD VAO (2D pos + RGBA color).
    g_gl.GenVertexArrays(1, &hud_vao_);
    g_gl.GenBuffers(1, &hud_vbo_);
    g_gl.BindVertexArray(hud_vao_);
    g_gl.BindBuffer(GL_ARRAY_BUFFER, hud_vbo_);
    hud_vbo_capacity_bytes_ = 4096;
    g_gl.BufferData(GL_ARRAY_BUFFER, static_cast<long long>(hud_vbo_capacity_bytes_), nullptr, GL_DYNAMIC_DRAW);
    g_gl.EnableVertexAttribArray(0);
    g_gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, 6 * sizeof(f32), reinterpret_cast<const void*>(0));
    g_gl.EnableVertexAttribArray(1);
    g_gl.VertexAttribPointer(1, 4, GL_FLOAT, 0, 6 * sizeof(f32), reinterpret_cast<const void*>(2 * sizeof(f32)));
    g_gl.BindVertexArray(0);
    g_gl.BindBuffer(GL_ARRAY_BUFFER, 0);

    // Particle billboard VAO: 2D quad corners at loc 0 + per-instance streams at loc 1..3.
    g_gl.GenVertexArrays(1, &part_vao_);
    g_gl.GenBuffers(1, &part_vbo_);
    g_gl.GenBuffers(1, &part_inst_vbo_);
    g_gl.BindVertexArray(part_vao_);
    const f32 corners[12] = {
        -0.5f, -0.5f,  0.5f, -0.5f,  0.5f, 0.5f,
        -0.5f, -0.5f,  0.5f,  0.5f, -0.5f, 0.5f
    };
    g_gl.BindBuffer(GL_ARRAY_BUFFER, part_vbo_);
    g_gl.BufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STATIC_DRAW);
    g_gl.EnableVertexAttribArray(0);
    g_gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, 2 * sizeof(f32), reinterpret_cast<const void*>(0));
    g_gl.VertexAttribDivisor(0, 0);

    g_gl.BindBuffer(GL_ARRAY_BUFFER, part_inst_vbo_);
    part_inst_capacity_bytes_ = 1024 * 10 * sizeof(f32);
    g_gl.BufferData(GL_ARRAY_BUFFER, static_cast<long long>(part_inst_capacity_bytes_), nullptr, GL_DYNAMIC_DRAW);
    g_gl.EnableVertexAttribArray(1);
    g_gl.VertexAttribPointer(1, 4, GL_FLOAT, 0, 10 * sizeof(f32), reinterpret_cast<const void*>(0));
    g_gl.VertexAttribDivisor(1, 1);
    g_gl.EnableVertexAttribArray(2);
    g_gl.VertexAttribPointer(2, 4, GL_FLOAT, 0, 10 * sizeof(f32), reinterpret_cast<const void*>(4 * sizeof(f32)));
    g_gl.VertexAttribDivisor(2, 1);
    g_gl.EnableVertexAttribArray(3);
    g_gl.VertexAttribPointer(3, 2, GL_FLOAT, 0, 10 * sizeof(f32), reinterpret_cast<const void*>(8 * sizeof(f32)));
    g_gl.VertexAttribDivisor(3, 1);
    g_gl.BindVertexArray(0);
    g_gl.BindBuffer(GL_ARRAY_BUFFER, 0);

    requested_msaa_samples_ = msaa ? std::max(0, std::min(ctx.max_samples, 4)) : 0;
    msaa_samples_ = requested_msaa_samples_;
    rebuild_targets();

    ::glDisable(GL_CULL_FACE);
    ::glDisable(GL_BLEND);
    ::glEnable(GL_DEPTH_TEST);
    ::glDepthFunc(GL_LESS);
    return true;
}

void Renderer::shutdown() {
    if (g_gl.DeleteProgram && ctx_ && ctx_->valid) {
        delete_tex(near_shadow_tex_);
        delete_tex(shadow_tex_);
        delete_fbo(shadow_fbo_);
        for (auto& lvl : bloom_) { destroy_fbo(lvl[0]); destroy_fbo(lvl[1]); }
        destroy_fbo(ldr_);
        delete_tex(hdr_tex_);
        delete_tex(hdr_depth_tex_);
        delete_fbo(hdr_tex_fbo_);
        delete_rb(hdr_msaa_color_);
        delete_rb(hdr_msaa_depth_);
        delete_fbo(hdr_msaa_fbo_);
        delete_tex(white_tex_);

        if (hud_vbo_) g_gl.DeleteBuffers(1, &hud_vbo_);
        if (hud_vao_) g_gl.DeleteVertexArrays(1, &hud_vao_);
        if (part_inst_vbo_) g_gl.DeleteBuffers(1, &part_inst_vbo_);
        if (part_vbo_) g_gl.DeleteBuffers(1, &part_vbo_);
        if (part_vao_) g_gl.DeleteVertexArrays(1, &part_vao_);
        if (fullscreen_vao_) g_gl.DeleteVertexArrays(1, &fullscreen_vao_);
    }
    world_prog_ = depth_prog_ = sky_prog_ = water_prog_ = bright_prog_ = blur_prog_ = 0;
    comp_prog_ = fxaa_prog_ = part_prog_ = cone_prog_ = hud_prog_ = post_prog_ = 0;
    near_shadow_tex_ = shadow_fbo_ = shadow_tex_ = 0;
    hdr_msaa_fbo_ = hdr_msaa_color_ = hdr_msaa_depth_ = 0;
    hdr_tex_fbo_ = hdr_tex_ = hdr_depth_tex_ = 0;
    hud_vao_ = hud_vbo_ = part_vao_ = part_vbo_ = part_inst_vbo_ = fullscreen_vao_ = 0;
    hud_vbo_capacity_bytes_ = part_inst_capacity_bytes_ = 0;
    white_tex_ = 0;
    msaa_samples_ = 0;
    u_world_ = {}; u_water_ = {}; u_depth_ = {}; u_sky_ = {}; u_bright_ = {};
    u_blur_ = {}; u_comp_ = {}; u_fxaa_ = {}; u_part_ = {}; u_cone_ = {}; u_hud_ = {};
    items_.clear(); particles_.clear(); lights_.clear();
    owned_textures_.clear();
    shadow_batches_.clear();
    opaque_batches_.clear(); trans_batches_.clear(); water_batches_.clear(); volumetric_batches_.clear();
    opaque_map_.clear(); water_map_.clear(); vol_map_.clear(); shadow_map_.clear();
    transparent_scratch_.clear(); shadow_filtered_.clear(); light_order_.clear();
    shadow_batch_count_ = opaque_batch_count_ = trans_batch_count_ = 0;
    water_batch_count_ = volumetric_batch_count_ = 0;
    ctx_ = nullptr;
}

void Renderer::resize(int width, int height) {
    width = std::max(64, width);
    height = std::max(64, height);
    if (width == width_ && height == height_) return;
    width_ = width; height_ = height;
    update_render_dimensions();
    if (ctx_ && ctx_->valid && world_prog_) rebuild_targets();
}

bool Renderer::set_shadow_map_size(int size, std::string* error) {
    size = std::max(512, std::min(8192, size));
    if (size == shadow_size_ && shadow_tex_ && shadow_fbo_) return true;
    if (!ctx_ || !ctx_->valid) { shadow_size_ = size; return true; }

    const int prev_size = shadow_size_;
    unsigned prev_fbo = shadow_fbo_, prev_tex = shadow_tex_;

    unsigned new_tex = 0, new_fbo = 0, new_near = 0;
    ::glGenTextures(1, &new_tex);
    ::glBindTexture(GL_TEXTURE_2D, new_tex);
    ::glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    ::glBindTexture(GL_TEXTURE_2D, 0);

    g_gl.GenFramebuffers(1, &new_fbo);
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, new_fbo);
    g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, new_tex, 0);
    g_gl.DrawBuffers(0, nullptr);
    ::glReadBuffer(GL_NONE);
    bool ok = g_gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        ::glGenTextures(1, &new_near);
        ::glBindTexture(GL_TEXTURE_2D, new_near);
        ::glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        ::glBindTexture(GL_TEXTURE_2D, 0);
        g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, new_near, 0);
        ok = g_gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!ok) {
        delete_tex(new_near);
        delete_tex(new_tex);
        delete_fbo(new_fbo);
        if (error) *error = "Shadow FBO incomplete at size " + std::to_string(size);
        return false;
    }

    // Swap in the new target and release the previous one.
    shadow_size_ = size;
    delete_tex(near_shadow_tex_);
    near_shadow_tex_ = new_near;
    shadow_tex_ = new_tex;
    shadow_fbo_ = new_fbo;
    unsigned old_tex = prev_tex, old_fbo = prev_fbo;
    if (old_tex) ::glDeleteTextures(1, &old_tex);
    if (old_fbo) g_gl.DeleteFramebuffers(1, &old_fbo);
    (void)prev_size;
    return true;
}

bool Renderer::set_msaa_samples(int samples) {
    if (!ctx_ || !ctx_->valid) return false;
    samples = std::max(0, std::min(samples, std::max(0, ctx_->max_samples)));
    requested_msaa_samples_ = samples;
    msaa_samples_ = samples;
    rebuild_targets();
    return msaa_samples_ == samples;
}

f32 Renderer::max_anisotropy() const {
    float m = 1.0f;
    ::glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &m);
    return m > 1.0f ? m : 1.0f;
}

void Renderer::set_anisotropy(f32 a) {
    anisotropy_ = std::max(1.0f, a);
    if (!ctx_ || !ctx_->valid) return;
    const f32 applied = std::min(max_anisotropy(), anisotropy_);
    std::vector<unsigned> alive;
    alive.reserve(owned_textures_.size());
    for (unsigned t : owned_textures_) {
        if (!t || !::glIsTexture(t)) continue;
        alive.push_back(t);
        ::glBindTexture(GL_TEXTURE_2D, t);
        ::glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, applied);
    }
    ::glBindTexture(GL_TEXTURE_2D, 0);
    owned_textures_.swap(alive);
}

f32 Renderer::query_texture_anisotropy(unsigned tex) const {
    if (!tex || !::glIsTexture(tex)) return -1.0f;
    float val = -1.0f;
    ::glBindTexture(GL_TEXTURE_2D, tex);
    if (g_gl.GetTexParameterfv) g_gl.GetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, &val);
    ::glBindTexture(GL_TEXTURE_2D, 0);
    return val;
}

int Renderer::query_texture_width(unsigned tex) const {
    if (!tex || !::glIsTexture(tex) || !g_gl.GetTexLevelParameteriv) return 0;
    int w = 0;
    ::glBindTexture(GL_TEXTURE_2D, tex);
    g_gl.GetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    ::glBindTexture(GL_TEXTURE_2D, 0);
    return w;
}

int Renderer::query_shadow_map_texture_size() const {
    return query_texture_width(shadow_tex_);
}

int Renderer::max_live_texture_width() const {
    int best = 0;
    for (unsigned t : owned_textures_) {
        if (t && ::glIsTexture(t)) best = std::max(best, query_texture_width(t));
    }
    return best;
}

void Renderer::prepare_batches(const math::Mat4& view_proj) {
    frame_stats_ = {};
    shadow_batch_count_ = opaque_batch_count_ = trans_batch_count_ = 0;
    water_batch_count_ = volumetric_batch_count_ = 0;
    opaque_map_.clear();
    water_map_.clear();
    vol_map_.clear();
    shadow_map_.clear();
    transparent_scratch_.clear();

    auto next_batch = [](std::vector<Batch>& list, usize& count, const GpuMesh* mesh) -> Batch& {
        if (count == list.size()) list.emplace_back();
        Batch& b = list[count++];
        b.mesh = mesh;
        b.draws.clear();
        b.instance_data.clear();
        return b;
    };
    auto push_into = [&](std::vector<Batch>& list, usize& count,
                         std::unordered_map<const GpuMesh*, usize>& map,
                        const DrawItem& item) {
        auto it = map.find(item.mesh);
        usize idx = 0;
        if (it == map.end()) {
            idx = count;
            map[item.mesh] = idx;
            next_batch(list, count, item.mesh);
        } else {
            idx = it->second;
        }
        list[idx].draws.push_back(&item);
    };

    for (const auto& item : items_) {
        if (!item.mesh || !item.mesh->vao || item.mesh->index_count == 0) continue;
        const u32 f = item.flags;
        if ((f & DF_Volumetric) && !volumetric_enabled_) continue;
        if ((f & DF_Water) && !water_enabled_) continue;
        ++frame_stats_.submitted;
        if (!(f & (DF_Volumetric | DF_Marker | DF_Water | DF_Transparent | DF_Additive | DF_NoShadow))
            && item.alpha >= 0.995f) push_into(shadow_batches_, shadow_batch_count_, shadow_map_, item);
        if (!item.mesh->bounds.visible(view_proj * item.matrix)) continue;
        ++frame_stats_.visible;
        if (f & (DF_Volumetric | DF_Marker)) push_into(volumetric_batches_, volumetric_batch_count_, vol_map_, item);
        else if (f & DF_Water) push_into(water_batches_, water_batch_count_, water_map_, item);
        else if ((f & (DF_Transparent | DF_Additive)) || item.alpha < 0.995f)
            transparent_scratch_.push_back(&item);
        else
            push_into(opaque_batches_, opaque_batch_count_, opaque_map_, item);
    }

    // View-space depth preserves the order across different meshes and blend modes.
    std::stable_sort(transparent_scratch_.begin(), transparent_scratch_.end(), [&](const DrawItem* a, const DrawItem* b) {
        const auto depth = [&](const DrawItem* item) {
            const auto& bounds = item->mesh->bounds;
            const auto center = bounds.valid ? (bounds.minimum + bounds.maximum) * 0.5f : math::Vec3{};
            const auto point = item->matrix.transform_point(center);
            return view_proj(3, 0) * point.x + view_proj(3, 1) * point.y +
                   view_proj(3, 2) * point.z + view_proj(3, 3);
        };
        return depth(a) > depth(b);
    });
    for (const DrawItem* item : transparent_scratch_) {
        if (trans_batch_count_ == 0 || trans_batches_[trans_batch_count_ - 1].mesh != item->mesh ||
            ((trans_batches_[trans_batch_count_ - 1].draws.front()->flags ^ item->flags) & (DF_Additive | DF_DoubleSided))) {
            next_batch(trans_batches_, trans_batch_count_, item->mesh);
        }
        trans_batches_[trans_batch_count_ - 1].draws.push_back(item);
    }

    auto pack = [](std::vector<Batch>& list, usize count) {
        for (usize bi = 0; bi < count; ++bi) {
            Batch& b = list[bi];
            b.instance_data.clear();
            b.instance_data.reserve(b.draws.size() * INSTANCE_FLOATS);
            for (const DrawItem* d : b.draws) {
                for (int i = 0; i < 16; ++i) b.instance_data.push_back(d->matrix.m[i]);
                b.instance_data.push_back(d->tint.x);
                b.instance_data.push_back(d->tint.y);
                b.instance_data.push_back(d->tint.z);
                b.instance_data.push_back(d->alpha);
                b.instance_data.push_back(d->emissive.x);
                b.instance_data.push_back(d->emissive.y);
                b.instance_data.push_back(d->emissive.z);
                b.instance_data.push_back(d->emissive_mul);
                b.instance_data.push_back(d->uv_scale.x * b.mesh->uv_scale.x);
                b.instance_data.push_back(d->uv_scale.y * b.mesh->uv_scale.y);
                b.instance_data.push_back(static_cast<f32>(d->flags));
                b.instance_data.push_back(0.0f);
            }
        }
    };
    pack(shadow_batches_, shadow_batch_count_);
    pack(opaque_batches_, opaque_batch_count_);
    pack(trans_batches_, trans_batch_count_);
    pack(water_batches_, water_batch_count_);
    pack(volumetric_batches_, volumetric_batch_count_);
}

void Renderer::draw_batch_list(const std::vector<Batch>& list, usize count, unsigned prog,
                               bool blending, const math::Mat4* shadow_view) {
    const bool is_shadow = shadow_view != nullptr;
    const bool is_world = (prog == world_prog_);
    const bool is_water = (prog == water_prog_);

    for (usize bi = 0; bi < count; ++bi) {
        const Batch& b = list[bi];
        if (b.draws.empty() || !b.mesh) continue;
        const GpuMesh* m = b.mesh;

        const std::vector<f32>* upload = &b.instance_data;
        if (is_shadow) {
            shadow_filtered_.clear();
            for (usize i = 0; i < b.draws.size(); ++i) {
                if (!m->bounds.visible(*shadow_view * b.draws[i]->matrix)) continue;
                const f32* src = &b.instance_data[i * INSTANCE_FLOATS];
                shadow_filtered_.insert(shadow_filtered_.end(), src, src + INSTANCE_FLOATS);
            }
            if (shadow_filtered_.empty()) continue;
            upload = &shadow_filtered_;
            auto& caster_count = shadow_view == &near_light_vp_ ? frame_stats_.near_casters : frame_stats_.far_casters;
            caster_count += shadow_filtered_.size() / INSTANCE_FLOATS;
        }

        if (m->double_sided) {
            ::glDisable(GL_CULL_FACE);
        } else {
            ::glEnable(GL_CULL_FACE);
            ::glCullFace(GL_BACK);
        }

        if (!is_shadow) {
            const WorldUniforms& uniforms = is_water ? u_water_ : u_world_;
            g_gl.Uniform4f(uniforms.uv_transform, m->uv_offset.x, m->uv_offset.y,
                           std::cos(m->uv_rotation), std::sin(m->uv_rotation));
            g_gl.Uniform1f(uniforms.texture_saturation, std::clamp(m->texture_saturation, 0.0f, 3.0f));
            if (is_world) {
                const WorldUniforms& u = u_world_;
                g_gl.Uniform3f(u.mat_albedo, m->material.albedo.x, m->material.albedo.y, m->material.albedo.z);
                g_gl.Uniform3f(u.mat_emissive, m->material.emission.x, m->material.emission.y, m->material.emission.z);
                g_gl.Uniform1f(u.roughness, m->material.roughness);
                g_gl.Uniform1f(u.metallic, m->material.metallic);
                g_gl.Uniform1f(u.normal_strength, m->normal_strength);
            } else if (is_water) {
                const WorldUniforms& u = u_water_;
                g_gl.Uniform3f(u.mat_albedo, m->material.albedo.x, m->material.albedo.y, m->material.albedo.z);
                g_gl.Uniform1f(u.roughness, m->material.roughness);
            }
            // Texture units: 0 = shadow map (kept bound by caller), 1 = base, 2 = normal, 3 = emissive.
            g_gl.ActiveTexture(GL_TEXTURE0 + 1);
            ::glBindTexture(GL_TEXTURE_2D, m->base_tex ? m->base_tex : white_tex_);
            g_gl.ActiveTexture(GL_TEXTURE0 + 2);
            ::glBindTexture(GL_TEXTURE_2D, m->normal_tex ? m->normal_tex : white_tex_);
            g_gl.ActiveTexture(GL_TEXTURE0 + 3);
            ::glBindTexture(GL_TEXTURE_2D, m->emissive_tex ? m->emissive_tex : white_tex_);
            g_gl.ActiveTexture(GL_TEXTURE0);
            if (is_world) {
                g_gl.Uniform1i(u_world_.has_base_tex, m->base_tex ? 1 : 0);
                g_gl.Uniform1i(u_world_.has_normal_tex, m->normal_tex ? 1 : 0);
                g_gl.Uniform1i(u_world_.has_emissive_tex, m->emissive_tex ? 1 : 0);
            }

            if (blending && (m->double_sided || (b.draws[0]->flags & DF_DoubleSided))) {
                ::glDisable(GL_CULL_FACE);
            }
            if (blending && is_world) {
                if (b.draws[0]->flags & DF_Additive)
                    ::glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                else
                    ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
        }

        upload_dynamic_vbo(m->inst_vbo, m->inst_capacity_bytes, upload->data(), upload->size() * sizeof(f32));
        g_gl.BindVertexArray(m->vao);
        g_gl.DrawElementsInstanced(GL_TRIANGLES, static_cast<int>(m->index_count), GL_UNSIGNED_INT, nullptr,
                                   static_cast<int>(upload->size() / INSTANCE_FLOATS));
    }
    g_gl.BindVertexArray(0);
    g_gl.BindBuffer(GL_ARRAY_BUFFER, 0);
}

void Renderer::draw_fullscreen(unsigned prog) {
    (void)prog;
    ::glDisable(GL_DEPTH_TEST);
    ::glDisable(GL_CULL_FACE);
    ::glDisable(GL_BLEND);
    g_gl.BindVertexArray(fullscreen_vao_);
    ::glDrawArrays(GL_TRIANGLES, 0, 3);
    g_gl.BindVertexArray(0);
}

void Renderer::apply_world_uniforms(const CameraView& cam, const Environment& env,
                                    const math::Mat4& view_proj, const math::Mat4& light_vp,
                                    bool volumetric_pass) {
    (void)volumetric_pass;
    // Choose up to 32 most relevant dynamic lights for this frame (near view target,
    // weighted by intensity).
    light_order_.resize(lights_.size());
    for (usize i = 0; i < light_order_.size(); ++i) light_order_[i] = i;
    auto score = [&](usize idx) {
        const auto& l = lights_[idx];
        const float dx = l.pos.x - cam.target.x, dy = l.pos.y - cam.target.y, dz = l.pos.z - cam.target.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        return std::max(0.05f, l.intensity) * (1.0f + l.radius * 0.05f) / (25.0f + d2);
    };
    const int count = std::max(0, std::min(std::min(static_cast<int>(lights_.size()), max_lights_), 32));
    if (count <= 0) {
        // Still bind program matrices/shadow uniforms below with zero lights.
    } else if (static_cast<int>(light_order_.size()) > count) {
        std::partial_sort(light_order_.begin(), light_order_.begin() + count, light_order_.end(),
                          [&](usize a, usize b) { return score(a) > score(b); });
    } else {
        std::sort(light_order_.begin(), light_order_.end(), [&](usize a, usize b) { return score(a) > score(b); });
    }

    unsigned progs[2] = {world_prog_, water_prog_};
    const WorldUniforms* maps[2] = {&u_world_, &u_water_};
    for (int k = 0; k < 2; ++k) {
        unsigned p = progs[k];
        if (!p) continue;
        const WorldUniforms& u = *maps[k];
        g_gl.UseProgram(p);
        g_gl.UniformMatrix4fv(u.view_proj, 1, 0, view_proj.m);
        g_gl.UniformMatrix4fv(u.light_vp, 1, 0, light_vp.m);
        g_gl.Uniform1i(u.shadow_map, 0);
        g_gl.Uniform1i(u.near_shadow_map, 4);
        g_gl.Uniform1i(u.local_shadows, local_shadows_ ? 1 : 0);
        g_gl.UniformMatrix4fv(u.near_light_vp, 1, 0, near_light_vp_.m);
        g_gl.Uniform1i(u.base_color_map, 1);
        g_gl.Uniform1i(u.normal_map, 2);
        g_gl.Uniform1i(u.emissive_map, 3);
        g_gl.Uniform3f(u.cam_pos, cam.position.x, cam.position.y, cam.position.z);
        g_gl.Uniform3f(u.sun_dir, env.sun_dir.x, env.sun_dir.y, env.sun_dir.z);
        g_gl.Uniform3f(u.sun_color, env.sun_color.x, env.sun_color.y, env.sun_color.z);
        g_gl.Uniform3f(u.sky_zenith, env.sky_zenith.x, env.sky_zenith.y, env.sky_zenith.z);
        g_gl.Uniform3f(u.sky_horizon, env.sky_horizon.x, env.sky_horizon.y, env.sky_horizon.z);
        g_gl.Uniform3f(u.ground_color, env.ground_color.x, env.ground_color.y, env.ground_color.z);
        g_gl.Uniform3f(u.fog_color, env.fog_color.x, env.fog_color.y, env.fog_color.z);
        g_gl.Uniform1f(u.fog_density, env.fog_density);
        g_gl.Uniform1f(u.night_factor, env.night_factor);
        g_gl.Uniform1f(u.wetness, env.wetness);
        g_gl.Uniform1f(u.time, env.time_seconds);
        g_gl.Uniform1f(u.shadow_texel, 1.0f / static_cast<float>(shadow_size_));
        g_gl.Uniform3f(u.sun_filter, std::tan(std::clamp(env.sun_angular_radius_deg, 0.0f, 5.0f) * PI / 180.0f),
                       2 * std::max(25.0f, env.shadow_extent), std::clamp(env.near_shadow_fraction, 0.1f, 1.0f));
        g_gl.Uniform1f(u.bias_scale, std::clamp(env.shadow_bias_scale, 0.0f, 8.0f));
        g_gl.Uniform1f(u.shadow_softness, shadow_softness_);
        g_gl.Uniform1i(u.shadow_samples, shadow_pcf_samples_);
        g_gl.Uniform1i(u.point_count, count);
        for (int i = 0; i < count; ++i) {
            const auto& l = lights_[light_order_[i]];
            g_gl.Uniform4f(u.pt_pos[i], l.pos.x, l.pos.y, l.pos.z, std::max(0.5f, l.radius));
            g_gl.Uniform4f(u.pt_col[i], l.color.x, l.color.y, l.color.z, l.intensity);
            g_gl.Uniform4f(u.spot_dir[i], l.dir.x, l.dir.y, l.dir.z, l.spot_cos);
        }
    }
}

void Renderer::draw_cones_and_markers(const CameraView& cam, const math::Mat4& view_proj) {
    if (volumetric_batch_count_ == 0) return;
    g_gl.UseProgram(cone_prog_);
    g_gl.UniformMatrix4fv(u_cone_.view_proj, 1, 0, view_proj.m);
    g_gl.Uniform3f(u_cone_.cam_pos, cam.position.x, cam.position.y, cam.position.z);
    // uTime is set by render() before this call and persists on the program object.
    ::glEnable(GL_BLEND);
    ::glBlendFunc(GL_ONE, GL_ONE); // Premultiplied additive output from CONE_FS.
    ::glDepthMask(GL_FALSE);
    ::glEnable(GL_DEPTH_TEST);
    ::glDisable(GL_CULL_FACE);

    for (usize bi = 0; bi < volumetric_batch_count_; ++bi) {
        const Batch& b = volumetric_batches_[bi];
        if (b.draws.empty()) continue;
        upload_dynamic_vbo(b.mesh->inst_vbo, b.mesh->inst_capacity_bytes,
                           b.instance_data.data(), b.instance_data.size() * sizeof(f32));
        g_gl.BindVertexArray(b.mesh->vao);
        g_gl.DrawElementsInstanced(GL_TRIANGLES, static_cast<int>(b.mesh->index_count), GL_UNSIGNED_INT,
                                   nullptr, static_cast<int>(b.draws.size()));
    }
    g_gl.BindVertexArray(0);
    ::glDepthMask(GL_TRUE);
    ::glDisable(GL_BLEND);
    ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::draw_particles(const CameraView& cam, const math::Mat4& view_proj) {
    if (!particles_enabled_ || max_particles_ <= 0 || particles_.empty()) return;
    part_alpha_buf_.clear();
    part_add_buf_.clear();

    const size_t limit = std::min(particles_.size(), static_cast<size_t>(max_particles_));
    for (size_t pi = 0; pi < limit; ++pi) {
        const auto& p = particles_[pi];
        f32 kind = 0.0f;
        bool additive = false;
        if (p.ring) { kind = 3.0f; additive = true; }
        else if (p.additive) { kind = (p.size < 0.6f) ? 2.0f : 1.0f; additive = true; }
        auto& buf = additive ? part_add_buf_ : part_alpha_buf_;
        buf.push_back(p.pos.x); buf.push_back(p.pos.y); buf.push_back(p.pos.z); buf.push_back(p.size);
        buf.push_back(p.color.x); buf.push_back(p.color.y); buf.push_back(p.color.z); buf.push_back(p.alpha);
        buf.push_back(p.rotation); buf.push_back(kind);
    }

    math::Vec3 fwd = (cam.target - cam.position).normalized();
    math::Vec3 right = math::cross(fwd, cam.up).normalized();
    math::Vec3 up = math::cross(right, fwd);
    if (right.length_sq() < 1e-6f) right = math::Vec3(1, 0, 0);

    g_gl.UseProgram(part_prog_);
    g_gl.UniformMatrix4fv(u_part_.view_proj, 1, 0, view_proj.m);
    g_gl.Uniform3f(u_part_.cam_right, right.x, right.y, right.z);
    g_gl.Uniform3f(u_part_.cam_up, up.x, up.y, up.z);

    ::glEnable(GL_DEPTH_TEST);
    ::glDepthMask(GL_FALSE);
    ::glDisable(GL_CULL_FACE);
    ::glEnable(GL_BLEND);
    g_gl.BindVertexArray(part_vao_);

    if (!part_alpha_buf_.empty()) {
        ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        upload_dynamic_vbo(part_inst_vbo_, part_inst_capacity_bytes_,
                           part_alpha_buf_.data(), part_alpha_buf_.size() * sizeof(f32));
        g_gl.DrawArraysInstanced(GL_TRIANGLES, 0, 6, static_cast<int>(part_alpha_buf_.size() / 10));
    }
    if (!part_add_buf_.empty()) {
        ::glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        upload_dynamic_vbo(part_inst_vbo_, part_inst_capacity_bytes_,
                           part_add_buf_.data(), part_add_buf_.size() * sizeof(f32));
        g_gl.DrawArraysInstanced(GL_TRIANGLES, 0, 6, static_cast<int>(part_add_buf_.size() / 10));
    }

    g_gl.BindVertexArray(0);
    ::glDepthMask(GL_TRUE);
    ::glDisable(GL_BLEND);
    ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::render(const CameraView& cam, const Environment& env) {
    if (!ctx_ || !ctx_->valid || !world_prog_ || width_ < 2 || height_ < 2) return;

    math::Vec3 tgt = cam.target;
    if ((tgt - cam.position).length_sq() < 1e-6f) tgt = cam.position + math::Vec3(0, 0, 1);
    const math::Mat4 view = math::Mat4::look_at(cam.position, tgt, cam.up);
    const math::Mat4 proj = math::Mat4::perspective(cam.fov_deg * (PI / 180.0f),
                                                   static_cast<f32>(width_) / static_cast<f32>(height_),
                                                   0.25f, 1500.0f);
    const math::Mat4 view_proj = proj * view;
    const math::Mat4 inv_view_proj = view_proj.inverted();

    // Directional shadow camera around focus slightly ahead of the viewer.
    math::Vec3 sun_dir = env.sun_dir.normalized();
    math::Vec3 light_dir = sun_dir;
    if (light_dir.y < 0.2f) {
        // Low sun or night: raise shadow light elevation for stable coverage.
        light_dir = math::Vec3(light_dir.x, 0.35f, light_dir.z).normalized();
    }
    math::Vec3 focus = cam.position + (tgt - cam.position).normalized() * 20.0f;
    focus.y = 0.0f;
    const math::Vec3 up_vec = (std::abs(light_dir.y) > 0.95f) ? math::Vec3(0, 0, 1) : math::Vec3(0, 1, 0);
    const math::Mat4 light_view = math::Mat4::look_at(light_dir * 300.0f, math::Vec3(0, 0, 0), up_vec);
    // Texel snapping to avoid shimmering shadow edges as camera moves.
    const f32 extent = std::max(25.0f, env.shadow_extent);
    const f32 texel = (2.0f * extent) / static_cast<f32>(shadow_size_);
    math::Vec3 f_ls = light_view.transform_point(focus);
    f_ls.x = std::floor(f_ls.x / texel) * texel;
    f_ls.y = std::floor(f_ls.y / texel) * texel;
    const math::Mat4 light_proj = math::Mat4::ortho(f_ls.x - extent, f_ls.x + extent,
                                                   f_ls.y - extent, f_ls.y + extent,
                                                   20.0f, 700.0f);
    const math::Mat4 light_vp = light_proj * light_view;

    const f32 near_fraction = std::clamp(env.near_shadow_fraction, 0.1f, 1.0f);
    const f32 near_extent = extent * near_fraction;
    const f32 near_texel = texel * near_fraction;
    const auto near_focus = light_view.transform_point(cam.position + (tgt - cam.position).normalized() * near_extent * 0.5f);
    const f32 cx = std::floor(near_focus.x / near_texel) * near_texel;
    const f32 cy = std::floor(near_focus.y / near_texel) * near_texel;
    near_light_vp_ = math::Mat4::ortho(cx - near_extent, cx + near_extent, cy - near_extent,
                                       cy + near_extent, 20.0f, 700.0f) * light_view;
    prepare_batches(view_proj);

    // ---- Pass 1: shadow map ----
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_);
    ::glViewport(0, 0, shadow_size_, shadow_size_);
    ::glEnable(GL_DEPTH_TEST);
    ::glDepthFunc(GL_LESS);
    ::glDepthMask(GL_TRUE);
    ::glDisable(GL_BLEND);
    ::glEnable(GL_POLYGON_OFFSET_FILL);
    ::glPolygonOffset(1.5f, 4.0f);
    g_gl.UseProgram(depth_prog_);
    const auto shadow_pass = [&](unsigned target, const math::Mat4& matrix) {
        g_gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, target, 0);
        ::glClear(GL_DEPTH_BUFFER_BIT);
        g_gl.UniformMatrix4fv(u_depth_.light_vp, 1, 0, matrix.m);
        draw_batch_list(shadow_batches_, shadow_batch_count_, depth_prog_, false, &matrix);
    };
    shadow_pass(shadow_tex_, light_vp);
    if (local_shadows_) shadow_pass(near_shadow_tex_, near_light_vp_);
    g_gl.ActiveTexture(GL_TEXTURE0 + 4);
    ::glBindTexture(GL_TEXTURE_2D, near_shadow_tex_);
    g_gl.ActiveTexture(GL_TEXTURE0);
    ::glDisable(GL_POLYGON_OFFSET_FILL);
    g_gl.BindVertexArray(0);

    // ---- Pass 2: main HDR scene ----
    const unsigned scene_fbo = (msaa_samples_ > 0 && hdr_msaa_fbo_) ? hdr_msaa_fbo_ : hdr_tex_fbo_;
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, scene_fbo);
    ::glViewport(0, 0, render_w_, render_h_);
    ::glDepthMask(GL_TRUE);
    ::glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    ::glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Sky background.
    neon::gpu::bind_pipeline(g_gl, sky_prog_, neon::gpu::Pass::fullscreen);
    g_gl.UniformMatrix4fv(u_sky_.inv_view_proj, 1, 0, inv_view_proj.m);
    g_gl.Uniform3f(u_sky_.cam_pos, cam.position.x, cam.position.y, cam.position.z);
    g_gl.Uniform3f(u_sky_.sun_dir, env.sun_dir.x, env.sun_dir.y, env.sun_dir.z);
    g_gl.Uniform3f(u_sky_.sky_zenith, env.sky_zenith.x, env.sky_zenith.y, env.sky_zenith.z);
    g_gl.Uniform3f(u_sky_.sky_horizon, env.sky_horizon.x, env.sky_horizon.y, env.sky_horizon.z);
    g_gl.Uniform3f(u_sky_.sun_color, env.sun_color.x, env.sun_color.y, env.sun_color.z);
    g_gl.Uniform1f(u_sky_.night_factor, env.night_factor);
    g_gl.Uniform1f(u_sky_.time, env.time_seconds);
    g_gl.Uniform1f(u_sky_.clouds, sky_clouds_ ? 1.0f : 0.0f);
    ::glDepthMask(GL_FALSE);
    draw_fullscreen(sky_prog_);
    ::glEnable(GL_DEPTH_TEST);
    ::glDepthMask(GL_TRUE);

    // Opaque PBR geometry.
    neon::gpu::bind_pipeline(g_gl, world_prog_, neon::gpu::Pass::opaque);
    apply_world_uniforms(cam, env, view_proj, light_vp);
    g_gl.UseProgram(world_prog_);
    g_gl.ActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, shadow_tex_);
    draw_batch_list(opaque_batches_, opaque_batch_count_, world_prog_, false);

    // Animated water.
    if (water_enabled_ && water_batch_count_ > 0) {
        g_gl.UseProgram(water_prog_);
        g_gl.ActiveTexture(GL_TEXTURE0);
        ::glBindTexture(GL_TEXTURE_2D, shadow_tex_);
        ::glEnable(GL_BLEND);
        ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        draw_batch_list(water_batches_, water_batch_count_, water_prog_, true);
        ::glDisable(GL_BLEND);
        ::glDepthMask(GL_TRUE);
    }

    // Alpha + additive transparent meshes (glass windows etc.).
    if (trans_batch_count_ > 0) {
        g_gl.UseProgram(world_prog_);
        g_gl.ActiveTexture(GL_TEXTURE0);
        ::glBindTexture(GL_TEXTURE_2D, shadow_tex_);
        ::glEnable(GL_BLEND);
        ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        ::glDepthMask(GL_FALSE);
        draw_batch_list(trans_batches_, trans_batch_count_, world_prog_, true);
        ::glDepthMask(GL_TRUE);
        ::glDisable(GL_BLEND);
        ::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }

    // Volumetric light beams & scrolling mission beacons (additive premultiplied).
    if (volumetric_batch_count_ > 0) {
        g_gl.UseProgram(cone_prog_);
        g_gl.Uniform1f(u_cone_.time, env.time_seconds);
        draw_cones_and_markers(cam, view_proj);
    }

    // Billboard particles (smoke alpha first, then additive fire/sparks/shockwaves).
    draw_particles(cam, view_proj);

    // ---- Pass 3: resolve MSAA ----
    if (msaa_samples_ > 0 && hdr_msaa_fbo_) {
        g_gl.BindFramebuffer(GL_READ_FRAMEBUFFER, hdr_msaa_fbo_);
        g_gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, hdr_tex_fbo_);
        g_gl.BlitFramebuffer(0, 0, render_w_, render_h_, 0, 0, render_w_, render_h_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    // ---- Pass 4: bloom bright-pass + multi-mip Gaussian blur ----
    if (bloom_enabled_) {
        g_gl.ActiveTexture(GL_TEXTURE0);
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, bloom_[0][0].fbo);
        ::glViewport(0, 0, bloom_[0][0].w, bloom_[0][0].h);
        g_gl.UseProgram(bright_prog_);
        g_gl.Uniform1i(u_bright_.tex, 0);
        g_gl.Uniform1f(u_bright_.threshold, bloom_threshold_);
        ::glBindTexture(GL_TEXTURE_2D, hdr_tex_);
        draw_fullscreen(bright_prog_);

        for (int l = 0; l < bloom_mips_; ++l) {
            g_gl.UseProgram(blur_prog_);
            g_gl.Uniform1i(u_blur_.tex, 0);
            // Horizontal blur: level 0 from bright output, deeper levels from previous mip.
            const unsigned src_tex = (l == 0) ? bloom_[0][0].tex : bloom_[l - 1][0].tex;
            const int src_w = (l == 0) ? bloom_[0][0].w : bloom_[l - 1][0].w;
            const int src_h = (l == 0) ? bloom_[0][0].h : bloom_[l - 1][0].h;
            g_gl.BindFramebuffer(GL_FRAMEBUFFER, bloom_[l][1].fbo);
            ::glViewport(0, 0, bloom_[l][1].w, bloom_[l][1].h);
            ::glBindTexture(GL_TEXTURE_2D, src_tex);
            g_gl.Uniform2f(u_blur_.dir, 1.0f / static_cast<f32>(src_w), 0.0f);
            draw_fullscreen(blur_prog_);
            // Vertical blur back into [0].
            g_gl.BindFramebuffer(GL_FRAMEBUFFER, bloom_[l][0].fbo);
            ::glViewport(0, 0, bloom_[l][0].w, bloom_[l][0].h);
            ::glBindTexture(GL_TEXTURE_2D, bloom_[l][1].tex);
            g_gl.Uniform2f(u_blur_.dir, 0.0f, 1.0f / static_cast<f32>(src_h));
            draw_fullscreen(blur_prog_);
        }
    }

    // ---- Pass 5: HDR composite (ACES tonemap + bloom + gamma + vignette + optional chroma) ----
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, ldr_.fbo);
    ::glViewport(0, 0, render_w_, render_h_);
    g_gl.UseProgram(comp_prog_);
    g_gl.ActiveTexture(GL_TEXTURE0); ::glBindTexture(GL_TEXTURE_2D, hdr_tex_);
    g_gl.ActiveTexture(GL_TEXTURE0 + 1); ::glBindTexture(GL_TEXTURE_2D, bloom_[0][0].tex);
    g_gl.ActiveTexture(GL_TEXTURE0 + 2); ::glBindTexture(GL_TEXTURE_2D, bloom_[1][0].tex);
    g_gl.ActiveTexture(GL_TEXTURE0 + 3); ::glBindTexture(GL_TEXTURE_2D, bloom_[2][0].tex);
    g_gl.Uniform1i(u_comp_.hdr, 0);
    g_gl.Uniform1i(u_comp_.bloom0, 1);
    g_gl.Uniform1i(u_comp_.bloom1, 2);
    g_gl.Uniform1i(u_comp_.bloom2, 3);
    g_gl.Uniform1f(u_comp_.exposure, env.exposure);
    g_gl.Uniform1f(u_comp_.bloom_strength, bloom_enabled_ ? env.bloom_strength : 0.0f);
    g_gl.Uniform1i(u_comp_.bloom_mips, bloom_mips_);
    g_gl.Uniform1f(u_comp_.vignette, vignette_);
    g_gl.Uniform1f(u_comp_.chroma, chroma_);
    draw_fullscreen(comp_prog_);
    g_gl.ActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, 0);

    // ---- Pass 6: FXAA to backbuffer (or direct blit when FXAA disabled) ----
    const bool upscaling = (render_w_ != width_ || render_h_ != height_);
    const f32 active_sharpness = upscaling ? upscale_sharpness_ : 0.0f;
    if (fxaa_enabled_ || (upscaling && active_sharpness > 0.001f)) {
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        ::glViewport(0, 0, width_, height_);
        g_gl.UseProgram(fxaa_prog_);
        ::glBindTexture(GL_TEXTURE_2D, ldr_.tex);
        g_gl.Uniform1i(u_fxaa_.tex, 0);
        g_gl.Uniform2f(u_fxaa_.inv_res, 1.0f / static_cast<f32>(render_w_), 1.0f / static_cast<f32>(render_h_));
        g_gl.Uniform1f(u_fxaa_.sharpness, active_sharpness);
        g_gl.Uniform1i(u_fxaa_.do_fxaa, fxaa_enabled_ ? 1 : 0);
        draw_fullscreen(fxaa_prog_);
    } else {
        const GLenum blit_filter = upscaling ? GL_LINEAR : GL_NEAREST;
        g_gl.BindFramebuffer(GL_READ_FRAMEBUFFER, ldr_.fbo);
        g_gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        g_gl.BlitFramebuffer(0, 0, render_w_, render_h_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, blit_filter);
        g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    ::glViewport(0, 0, width_, height_);
    ::glDisable(GL_DEPTH_TEST);
    ::glDisable(GL_CULL_FACE);
    ::glDisable(GL_BLEND);
    ::glDepthMask(GL_TRUE);
    g_gl.BindVertexArray(0);
}

// ---- HUD primitives ------------------------------------------------------------

void Renderer::hud_quad(f32 x0, f32 y0, f32 x1, f32 y1, Color4 c) {
    push_v(hud_verts_, x0, y0, c); push_v(hud_verts_, x1, y0, c); push_v(hud_verts_, x1, y1, c);
    push_v(hud_verts_, x0, y0, c); push_v(hud_verts_, x1, y1, c); push_v(hud_verts_, x0, y1, c);
}

void Renderer::hud_rect(float x0, float y0, float x1, float y1, Color4 border, f32 thickness) {
    const f32 t = std::max(1.0f, thickness);
    hud_quad(x0, y0, x1, y0 + t, border);
    hud_quad(x0, y1 - t, x1, y1, border);
    hud_quad(x0, y0 + t, x0 + t, y1 - t, border);
    hud_quad(x1 - t, y0 + t, x1, y1 - t, border);
}

void Renderer::hud_line(f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness, Color4 c) {
    const f32 dx = x1 - x0, dy = y1 - y0;
    const f32 len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-4f) return;
    const f32 h = thickness * 0.5f;
    const f32 nx = -dy / len * h, ny = dx / len * h;
    push_v(hud_verts_, x0 + nx, y0 + ny, c); push_v(hud_verts_, x1 + nx, y1 + ny, c); push_v(hud_verts_, x1 - nx, y1 - ny, c);
    push_v(hud_verts_, x0 + nx, y0 + ny, c); push_v(hud_verts_, x1 - nx, y1 - ny, c); push_v(hud_verts_, x0 - nx, y0 - ny, c);
}

void Renderer::hud_tri(const math::Vec2& a, const math::Vec2& b, const math::Vec2& c, Color4 col) {
    push_v(hud_verts_, a.x, a.y, col); push_v(hud_verts_, b.x, b.y, col); push_v(hud_verts_, c.x, c.y, col);
}

void Renderer::hud_circle(f32 cx, f32 cy, f32 r, Color4 col, int segments) {
    segments = std::max(6, segments);
    for (int i = 0; i < segments; ++i) {
        const f32 a0 = 2.0f * PI * static_cast<f32>(i) / segments;
        const f32 a1 = 2.0f * PI * static_cast<f32>(i + 1) / segments;
        hud_tri({cx, cy}, {cx + std::cos(a0) * r, cy + std::sin(a0) * r},
                {cx + std::cos(a1) * r, cy + std::sin(a1) * r}, col);
    }
}

void Renderer::hud_ring(f32 cx, f32 cy, f32 r, f32 thickness, Color4 col, int segments) {
    hud_arc(cx, cy, r, thickness, 0.0f, 360.0f, col, segments);
}

void Renderer::hud_arc(f32 cx, f32 cy, f32 r, f32 thickness, f32 start_deg, f32 end_deg,
                       Color4 col, int segments) {
    segments = std::max(2, segments);
    const f32 r_in = std::max(0.0f, r - thickness);
    for (int i = 0; i < segments; ++i) {
        const f32 a0 = (start_deg + (end_deg - start_deg) * static_cast<f32>(i) / segments) * (PI / 180.0f);
        const f32 a1 = (start_deg + (end_deg - start_deg) * static_cast<f32>(i + 1) / segments) * (PI / 180.0f);
        const math::Vec2 o0(cx + std::cos(a0) * r, cy + std::sin(a0) * r);
        const math::Vec2 o1(cx + std::cos(a1) * r, cy + std::sin(a1) * r);
        const math::Vec2 i0(cx + std::cos(a0) * r_in, cy + std::sin(a0) * r_in);
        const math::Vec2 i1(cx + std::cos(a1) * r_in, cy + std::sin(a1) * r_in);
        hud_tri(o0, o1, i1, col);
        hud_tri(o0, i1, i0, col);
    }
}

void Renderer::hud_star(f32 cx, f32 cy, f32 r_outer, f32 r_inner, Color4 col) {
    for (int i = 0; i < 10; ++i) {
        const f32 a0 = (-90.0f + i * 36.0f) * (PI / 180.0f);
        const f32 a1 = (-90.0f + (i + 1) * 36.0f) * (PI / 180.0f);
        const f32 ra = (i % 2 == 0) ? r_outer : r_inner;
        const f32 rb = ((i + 1) % 2 == 0) ? r_outer : r_inner;
        hud_tri({cx, cy}, {cx + std::cos(a0) * ra, cy + std::sin(a0) * ra},
                {cx + std::cos(a1) * rb, cy + std::sin(a1) * rb}, col);
    }
}

void Renderer::hud_diamond(f32 cx, f32 cy, f32 r, Color4 col) {
    hud_tri({cx, cy - r}, {cx + r, cy}, {cx, cy + r}, col);
    hud_tri({cx, cy - r}, {cx, cy + r}, {cx - r, cy}, col);
}

void Renderer::hud_text(const ecs::TextRenderer& text, const ecs::Localization& translations) {
    const auto layout = ecs::layout_text(text, translations);
    const auto c = text.color;
    for (const auto& line : layout.lines)
        hud_text(line.position.x, line.position.y, text.scale, line.text,
                 {c.x, c.y, c.z, c.w}, 0, text.outline > 0, text.outline);
}

void Renderer::hud_text(f32 x, f32 y, f32 scale, const std::string& text, Color4 col,
                        int align, bool outline, f32 outline_width) {
    std::string up;
    up.reserve(text.size());
    for (char ch : text) {
        up.push_back((ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch);
    }
    const f32 w = hud_text_width(scale, up);
    f32 x0 = x;
    if (align == 1) x0 -= w * 0.5f;
    else if (align == 2) x0 -= w;

    auto draw_pass = [&](f32 dx, f32 dy, Color4 c) {
        for (usize i = 0; i < up.size(); ++i) {
            const char ch = up[i];
            const Glyph* g = nullptr;
            for (const auto& cand : FONT) {
                if (cand.ch == ch) { g = &cand; break; }
            }
            if (!g) continue;
            const f32 gx = x0 + static_cast<f32>(i) * 6.0f * scale + dx;
            const f32 gy = y + dy;
            for (int row = 0; row < 7; ++row) {
                const u8 bits = g->rows[row];
                if (!bits) continue;
                for (int bit = 0; bit < 5; ++bit) {
                    if (bits & (1u << (4 - bit))) {
                        const f32 px = gx + static_cast<f32>(bit) * scale;
                        const f32 py = gy + static_cast<f32>(row) * scale;
                        hud_quad(px, py, px + scale * 0.96f, py + scale * 0.96f, c);
                    }
                }
            }
        }
    };

    if (outline && col.a > 0.02f) {
        Color4 oc{0.0f, 0.0f, 0.0f, col.a * 0.82f};
        const f32 o = outline_width > 0 ? outline_width : std::max(0.8f, scale * 0.30f);
        draw_pass(-o, 0, oc); draw_pass(o, 0, oc);
        draw_pass(0, -o, oc); draw_pass(0, o, oc);
        draw_pass(-o * 0.7f, -o * 0.7f, oc); draw_pass(o * 0.7f, -o * 0.7f, oc);
        draw_pass(-o * 0.7f, o * 0.7f, oc); draw_pass(o * 0.7f, o * 0.7f, oc);
    }
    draw_pass(0.0f, 0.0f, col);
}

void Renderer::hud_flush() {
    if (hud_verts_.empty() || !ctx_ || !ctx_->valid) return;
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    ::glViewport(0, 0, width_, height_);
    neon::gpu::bind_pipeline(g_gl, hud_prog_, neon::gpu::Pass::overlay);
    g_gl.Uniform2f(u_hud_.screen_size, static_cast<f32>(width_), static_cast<f32>(height_));
    g_gl.BindVertexArray(hud_vao_);
    upload_dynamic_vbo(hud_vbo_, hud_vbo_capacity_bytes_,
                       hud_verts_.data(), hud_verts_.size() * sizeof(f32));
    ::glDrawArrays(GL_TRIANGLES, 0, static_cast<int>(hud_verts_.size() / 6));
    g_gl.BindVertexArray(0);
    ::glDisable(GL_BLEND);
    hud_verts_.clear();
}

bool Renderer::capture_png(const std::string& path, std::string* error) const {
    if (!ctx_ || !ctx_->valid || width_ <= 0 || height_ <= 0) {
        if (error) *error = "capture_png: renderer not initialized";
        return false;
    }
    std::vector<u8> bottom_up(static_cast<usize>(width_) * height_ * 4);
    g_gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    ::glReadBuffer(GL_BACK);
    ::glPixelStorei(GL_PACK_ALIGNMENT, 1);
    ::glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, bottom_up.data());

    std::vector<u8> top_down(bottom_up.size());
    const usize row_bytes = static_cast<usize>(width_) * 4;
    for (int y = 0; y < height_; ++y) {
        std::memcpy(&top_down[static_cast<usize>(y) * row_bytes],
                    &bottom_up[static_cast<usize>(height_ - 1 - y) * row_bytes], row_bytes);
    }
    return render::write_png_file(path, static_cast<u32>(width_), static_cast<u32>(height_), top_down, error);
}

void Renderer::draw_profiler_overlay(const std::vector<std::string>& lines,
                                     f32 x, f32 y, f32 scale) {
    if (lines.empty()) return;
    f32 max_w = 0.0f;
    for (const auto& line : lines) {
        max_w = std::max(max_w, hud_text_width(scale, line));
    }
    const f32 pad = 10.0f;
    const f32 line_h = 10.0f * scale;
    const f32 box_w = max_w + pad * 2.0f;
    const f32 box_h = static_cast<f32>(lines.size()) * line_h + pad * 1.6f;
    hud_quad(x, y, x + box_w, y + box_h, {0.04f, 0.07f, 0.12f, 0.72f});
    hud_rect(x, y, x + box_w, y + box_h, {0.32f, 0.72f, 0.98f, 0.48f}, 1.0f);
    for (usize i = 0; i < lines.size(); ++i) {
        const Color4 col = (i == 0) ? Color4{0.48f, 0.88f, 1.0f, 1.0f} : Color4{0.88f, 0.93f, 0.99f, 0.96f};
        hud_text(x + pad, y + pad * 0.8f + static_cast<f32>(i) * line_h, scale, lines[i], col, 0, true);
    }
}

} // namespace gpu
} // namespace neon

#endif // _WIN32
