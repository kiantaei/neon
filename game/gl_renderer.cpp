// =============================================================================
// NEON: NIGHT RUN - OpenGL 3.3 GPU renderer + HUD implementation
// =============================================================================
#include "game/gl_renderer.h"
#include "render/png_writer.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>
#include "gpu/gl_pipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>

namespace neon {
namespace game {
namespace {

constexpr f32 PI = 3.14159265358979323846f;
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_LINEAR_MIPMAP_LINEAR
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

struct Glyph { char ch; std::array<unsigned char, 7> rows; };
const Glyph FONT[] = {
    {' ', {0,0,0,0,0,0,0}},
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0E}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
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
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x10,0x1E,0x01,0x01,0x1E}},
    {'6', {0x0E,0x10,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E}},
    {':', {0,0,0x04,0,0x04,0,0}},
    {'/', {0x01,0x01,0x02,0x04,0x08,0x10,0x10}},
    {'-', {0,0,0,0x1F,0,0,0}},
    {'+', {0,0x04,0x04,0x1F,0x04,0x04,0}},
    {'.', {0,0,0,0,0,0x0C,0x0C}},
    {'!', {0x04,0x04,0x04,0x04,0x04,0,0x04}},
    {'%', {0x19,0x19,0x02,0x04,0x08,0x13,0x13}},
    {'?', {0x0E,0x11,0x01,0x02,0x04,0,0x04}},
    {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'_', {0,0,0,0,0,0,0x1F}},
    {'#', {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0}},
    {'*', {0x15,0x0E,0x1F,0x0E,0x15,0,0}},
    {',', {0,0,0,0,0x0C,0x0C,0x08}},
};

const char* WORLD_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUv;
layout(location=3) in vec3 aColor;
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform mat4 uLightVP;
out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUv;
out vec3 vColor;
out vec4 vShadowCoord;
void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vNormal = normalize(mat3(transpose(inverse(uModel))) * aNormal);
    vColor = aColor;
    vUv = aUv;
    vShadowCoord = uLightVP * wp;
    gl_Position = uViewProj * wp;
}
)";

const char* WORLD_FS = R"(
#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;
in vec3 vColor;
in vec4 vShadowCoord;
uniform sampler2D uBaseColorMap;
uniform sampler2D uEmissiveMap;
uniform int uHasTexture;
uniform int uHasEmissiveMap;
uniform vec3 uBaseColor;
uniform vec3 uEmissive;
uniform float uRoughness;
uniform float uMetallic;
uniform int uUseVertexColor;
uniform vec3 uCamPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uFogColor;
uniform float uFogDensity;
uniform vec3 uSkyTop;
uniform vec3 uSkyHorizon;
uniform sampler2D uShadowMap;
uniform int uUnlit;
uniform int uPointCount;
uniform vec4 uPointPos[20];
uniform vec3 uPointCol[20];
out vec4 fragColor;

float shadow_factor(vec4 sc, vec3 n) {
    vec3 p = sc.xyz / sc.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
    float bias = max(0.0018, 0.006 * (1.0 - max(dot(n, -uSunDir), 0.0)));
    float sum = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y) {
            float depth = texture(uShadowMap, p.xy + vec2(x, y) / vec2(textureSize(uShadowMap, 0))).r;
            sum += (p.z - bias <= depth) ? 1.0 : 0.0;
        }
    return sum / 9.0;
}
vec3 aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}
void main() {
    vec3 albedo = uUseVertexColor == 1 ? vColor : uBaseColor * vColor;
    if (uHasTexture == 1) {
        // glTF UV origin is top-left; OpenGL texture origin is bottom-left.
        vec3 tex = texture(uBaseColorMap, vec2(vUv.x, 1.0 - vUv.y)).rgb;
        albedo *= pow(tex, vec3(2.2));
    }
    vec3 emissive = uEmissive;
    if (uHasEmissiveMap == 1) {
        vec3 etex = texture(uEmissiveMap, vec2(vUv.x, 1.0 - vUv.y)).rgb;
        emissive *= pow(etex, vec3(2.2));
    }
    float dist = length(uCamPos - vWorldPos);
    if (uUnlit == 1) {
        vec3 neon_col = albedo + emissive;
        neon_col += neon_col * neon_col * 0.45; // soft HDR bloom lift
        float nfog = 1.0 - exp(-uFogDensity * 0.75 * dist);
        neon_col = mix(neon_col, uFogColor, clamp(nfog, 0.0, 0.9));
        fragColor = vec4(pow(aces(neon_col * 1.05), vec3(1.0 / 2.2)), 1.0);
        return;
    }
    vec3 n = normalize(vNormal);
    vec3 v = normalize(uCamPos - vWorldPos);
    vec3 l = normalize(-uSunDir);
    float ndl = max(dot(n, l), 0.0);
    float sh = shadow_factor(vShadowCoord, n);
    float hemi = 0.5 + 0.5 * n.y;
    vec3 ambient = mix(vec3(0.030, 0.034, 0.062), uSkyHorizon * 1.4 + uSkyTop * 1.2, hemi);
    float rough = uRoughness;
    float wet = (n.y > 0.85 && vWorldPos.y < 0.3) ? 1.0 : 0.0;
    if (wet > 0.5) rough = 0.20; // rain-slick asphalt reflections
    vec3 diffuse = albedo * (ambient + uSunColor * ndl * sh);
    vec3 h = normalize(l + v);
    float shininess = mix(140.0, 10.0, rough);
    float spec = pow(max(dot(n, h), 0.0), shininess) * (0.22 + uMetallic * 0.65) * sh * ndl;
    vec3 color = diffuse + uSunColor * spec * mix(vec3(1.0), albedo, uMetallic);

    // Procedural sodium streetlamp pools along the city grid (roads every 44m, lamps every 22m).
    {
        float rx = floor(vWorldPos.x / 44.0 + 0.5) * 44.0;
        float rz = floor(vWorldPos.z / 44.0 + 0.5) * 44.0;
        float lz = floor(vWorldPos.z / 22.0 + 0.5) * 22.0;
        float lx = floor(vWorldPos.x / 22.0 + 0.5) * 22.0;
        vec2 lamps[4] = {
            vec2(rx + 5.8, lz), vec2(rx - 5.8, lz),
            vec2(lx, rz + 5.8), vec2(lx, rz - 5.8)
        };
        vec3 warm = vec3(1.0, 0.70, 0.34);
        for (int i = 0; i < 4; ++i) {
            vec3 lp = vec3(lamps[i].x, 3.6, lamps[i].y);
            vec3 lv = lp - vWorldPos;
            float d2 = dot(lv, lv);
            if (d2 > 460.0) continue;
            vec3 ld = lv * inversesqrt(max(d2, 0.01));
            float att = 1.0 / (1.0 + d2 * 0.085);
            att *= smoothstep(460.0, 200.0, d2);
            float l_ndl = max(dot(n, ld), 0.0);
            vec3 lh = normalize(ld + v);
            float l_spec = pow(max(dot(n, lh), 0.0), mix(90.0, 8.0, rough)) * (0.15 + wet * 1.3);
            color += warm * att * (albedo * (0.25 + l_ndl * 3.2) + vec3(l_spec));
        }
    }

    // Dynamic lights: player headlights, police sirens, checkpoint beacons.
    for (int i = 0; i < 20; ++i) {
        if (i >= uPointCount) break;
        vec3 lv = uPointPos[i].xyz - vWorldPos;
        float d2 = dot(lv, lv);
        float r = uPointPos[i].w;
        if (d2 > r * r) continue;
        float d = sqrt(max(d2, 0.0001));
        float att = 1.0 - d / r;
        att = att * att;
        vec3 ld = lv / d;
        float p_ndl = max(dot(n, ld), 0.0);
        vec3 ph = normalize(ld + v);
        float p_spec = pow(max(dot(n, ph), 0.0), mix(120.0, 10.0, rough)) * (0.3 + uMetallic * 0.5 + wet * 1.5);
        color += uPointCol[i] * att * (albedo * p_ndl + vec3(p_spec) * mix(vec3(1.0), albedo, uMetallic));
    }

    color += emissive;
    float neon = max(0.0, 1.0 - vWorldPos.y / 10.0) * (0.35 + 0.25 * sin(vWorldPos.x * 0.17 + vWorldPos.z * 0.13));
    color += albedo * vec3(0.05, 0.02, 0.09) * neon;
    float fog = 1.0 - exp(-uFogDensity * dist);
    color = mix(color, uFogColor, clamp(fog, 0.0, 0.95));
    color = pow(aces(color * 1.25), vec3(1.0 / 2.2));
    fragColor = vec4(color, 1.0);
}
)";

const char* DEPTH_VS = R"(
#version 330 core
layout(location=0) in vec3 aPos;
uniform mat4 uModel;
uniform mat4 uLightVP;
void main() { gl_Position = uLightVP * uModel * vec4(aPos, 1.0); }
)";
const char* DEPTH_FS = R"(
#version 330 core
void main() {}
)";

const char* SKY_VS = R"(
#version 330 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.9999, 1.0);
}
)";
const char* SKY_FS = R"(
#version 330 core
uniform mat4 uInvViewProj;
uniform vec3 uCamPos;
uniform vec3 uSunDir;
uniform vec3 uSkyTop;
uniform vec3 uSkyHorizon;
uniform vec2 uResolution;
out vec4 fragColor;
void main() {
    vec2 uv = gl_FragCoord.xy / uResolution;
    vec4 far = uInvViewProj * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec3 dir = normalize(far.xyz / far.w - uCamPos);
    float t = clamp(dir.y * 1.4, 0.0, 1.0);
    vec3 col = mix(uSkyHorizon, uSkyTop, pow(t, 0.55));
    float moon = pow(max(dot(dir, -uSunDir), 0.0), 700.0);
    float halo = pow(max(dot(dir, -uSunDir), 0.0), 20.0);
    col += vec3(0.25, 0.34, 0.65) * halo * 0.10 + vec3(0.65, 0.76, 1.0) * moon * 0.9;
    vec2 sp = dir.xz / max(dir.y + 0.25, 0.08) * 85.0;
    vec2 cell = floor(sp);
    vec2 f = fract(sp) - 0.5;
    float h = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);
    if (h > 0.982 && dir.y > 0.1) {
        float s = exp(-dot(f, f) * 40.0);
        col += vec3(0.55, 0.62, 0.85) * s * 0.35 * smoothstep(0.1, 0.35, dir.y);
    }
    fragColor = vec4(pow(col, vec3(1.0 / 2.2)), 1.0);
}
)";

const char* HUD_VS = R"(
#version 330 core
layout(location=0) in vec2 aPos;
layout(location=1) in vec4 aColor;
out vec4 vColor;
void main() { vColor = aColor; gl_Position = vec4(aPos, 0.0, 1.0); }
)";
const char* HUD_FS = R"(
#version 330 core
in vec4 vColor;
out vec4 fragColor;
void main() { fragColor = vColor; }
)";

struct CityBuilder {
    render::Mesh lit;
    render::Mesh emissive;
    void quad(render::Mesh& mesh, const math::Vec3& a, const math::Vec3& b,
              const math::Vec3& c, const math::Vec3& d, const math::Vec3& color) {
        const math::Vec3 n = math::cross(b - a, c - a).normalized();
        const u32 base = static_cast<u32>(mesh.vertices.size());
        const math::Vec3 pts[4] = {a, b, c, d};
        for (int i = 0; i < 4; ++i) {
            render::Vertex v; v.position = pts[i]; v.normal = n; v.color = color;
            mesh.vertices.push_back(v);
        }
        mesh.indices.push_back(base); mesh.indices.push_back(base + 1); mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base); mesh.indices.push_back(base + 2); mesh.indices.push_back(base + 3);
    }
    void box(render::Mesh& mesh, const math::Vec3& center, const math::Vec3& half,
             const math::Vec3& color) {
        const math::Vec3 p[8] = {
            {center.x - half.x, center.y - half.y, center.z - half.z},
            {center.x + half.x, center.y - half.y, center.z - half.z},
            {center.x + half.x, center.y + half.y, center.z - half.z},
            {center.x - half.x, center.y + half.y, center.z - half.z},
            {center.x - half.x, center.y - half.y, center.z + half.z},
            {center.x + half.x, center.y - half.y, center.z + half.z},
            {center.x + half.x, center.y + half.y, center.z + half.z},
            {center.x - half.x, center.y + half.y, center.z + half.z},
        };
        quad(mesh, p[4], p[5], p[6], p[7], color);
        quad(mesh, p[1], p[0], p[3], p[2], color * 0.82f);
        quad(mesh, p[5], p[1], p[2], p[6], color * 0.9f);
        quad(mesh, p[0], p[4], p[7], p[3], color * 0.9f);
        quad(mesh, p[7], p[6], p[2], p[3], color * 1.08f);
        quad(mesh, p[0], p[1], p[5], p[4], color * 0.6f);
    }
};

f32 wrap_pi(f32 a) {
    while (a > PI) a -= 2 * PI;
    while (a < -PI) a += 2 * PI;
    return a;
}

} // namespace

void GpuModel::destroy(const GlContext& gl) {
    for (auto& m : meshes) {
        if (m.vao) gl.DeleteVertexArrays(1, &m.vao);
        if (m.vbo) gl.DeleteBuffers(1, &m.vbo);
        if (m.ebo) gl.DeleteBuffers(1, &m.ebo);
        if (m.texture) ::glDeleteTextures(1, &m.texture);
        if (m.emissive_texture) ::glDeleteTextures(1, &m.emissive_texture);
    }
    meshes.clear();
}

bool GlRenderer::initialize(GlContext& gl, int width, int height, std::string* error) {
    width_ = std::max(320, width);
    height_ = std::max(240, height);

    world_program_ = gl.link_program(WORLD_VS, WORLD_FS, error);
    if (!world_program_) {
        if (error) *error = "world: " + *error;
        return false;
    }
    depth_program_ = gl.link_program(DEPTH_VS, DEPTH_FS, error);
    if (!depth_program_) {
        if (error) *error = "depth: " + *error;
        return false;
    }
    sky_program_ = gl.link_program(SKY_VS, SKY_FS, error);
    if (!sky_program_) {
        if (error) *error = "sky: " + *error;
        return false;
    }
    hud_program_ = gl.link_program(HUD_VS, HUD_FS, error);
    if (!hud_program_) {
        if (error) *error = "hud: " + *error;
        return false;
    }

    gl.GenVertexArrays(1, &fullscreen_vao_);
    gl.GenVertexArrays(1, &hud_vao_);
    gl.GenBuffers(1, &hud_vbo_);
    gl.BindVertexArray(hud_vao_);
    gl.BindBuffer(GL_ARRAY_BUFFER, hud_vbo_);
    gl.BufferData(GL_ARRAY_BUFFER, 1024 * 1024, nullptr, GL_DYNAMIC_DRAW);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(0));
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
    gl.BindVertexArray(0);

    gl.GenFramebuffers(1, &shadow_fbo_);
    gl.BindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_);
    ::glGenTextures(1, &shadow_tex_);
    ::glBindTexture(GL_TEXTURE_2D, shadow_tex_);
    ::glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, static_cast<int>(shadow_size_),
                  static_cast<int>(shadow_size_), 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadow_tex_, 0);
    gl.DrawBuffers(0, nullptr);
    ::glReadBuffer(GL_NONE);
    const unsigned int status = gl.CheckFramebufferStatus(GL_FRAMEBUFFER);
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        if (error) *error = "shadow framebuffer incomplete";
        return false;
    }

    ::glEnable(GL_DEPTH_TEST);
    ::glDepthFunc(GL_LEQUAL);
    ::glEnable(GL_CULL_FACE);
    ::glCullFace(GL_BACK);
    ::glFrontFace(GL_CCW);
    resize(width_, height_);
    build_marker(gl);
    return true;
}

void GlRenderer::shutdown() {
    world_program_ = depth_program_ = sky_program_ = hud_program_ = 0;
    shadow_fbo_ = shadow_tex_ = fullscreen_vao_ = hud_vao_ = hud_vbo_ = 0;
    city_lit_ = GpuMesh{};
    city_emissive_ = GpuMesh{};
    streamed_lit_ = GpuMesh{};
    streamed_emissive_ = GpuMesh{};
    built_stream_revision_ = 0;
    marker_mesh_ = GpuMesh{};
}

void GlRenderer::resize(int width, int height) {
    width_ = std::max(320, width);
    height_ = std::max(240, height);
    glViewport(0, 0, width_, height_);
}

bool GlRenderer::upload_mesh(const GlContext& gl, const render::Mesh& src,
                             const render::Material& mat, GpuMesh& out, std::string* error,
                             const render::GlbTexture* texture, const render::GlbTexture* emissive_tex) {
    if (src.vertices.empty() || src.indices.size() < 3) return false;
    std::vector<float> data;
    data.reserve(src.vertices.size() * 11);
    for (const auto& v : src.vertices) {
        data.push_back(v.position.x); data.push_back(v.position.y); data.push_back(v.position.z);
        data.push_back(v.normal.x); data.push_back(v.normal.y); data.push_back(v.normal.z);
        data.push_back(v.uv.x); data.push_back(v.uv.y);
        data.push_back(v.color.x); data.push_back(v.color.y); data.push_back(v.color.z);
    }
    gl.GenVertexArrays(1, &out.vao);
    gl.GenBuffers(1, &out.vbo);
    gl.GenBuffers(1, &out.ebo);
    gl.BindVertexArray(out.vao);
    gl.BindBuffer(GL_ARRAY_BUFFER, out.vbo);
    gl.BufferData(GL_ARRAY_BUFFER, static_cast<long long>(data.size() * sizeof(float)),
                  data.data(), GL_STATIC_DRAW);
    gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.ebo);
    gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<long long>(src.indices.size() * sizeof(u32)),
                  src.indices.data(), GL_STATIC_DRAW);
    constexpr unsigned int stride = 11 * sizeof(float);
    gl.EnableVertexAttribArray(0); gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
    gl.EnableVertexAttribArray(1); gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(3 * sizeof(float)));
    gl.EnableVertexAttribArray(2); gl.VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(6 * sizeof(float)));
    gl.EnableVertexAttribArray(3); gl.VertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(8 * sizeof(float)));
    gl.BindVertexArray(0);
    out.index_count = static_cast<unsigned>(src.indices.size());
    out.material = mat;
    if (emissive_tex && emissive_tex->valid()) {
        ::glGenTextures(1, &out.emissive_texture);
        ::glBindTexture(GL_TEXTURE_2D, out.emissive_texture);
        ::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        ::glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<int>(emissive_tex->width),
                       static_cast<int>(emissive_tex->height), 0, GL_RGBA, GL_UNSIGNED_BYTE, emissive_tex->rgba.data());
        gl.GenerateMipmap(GL_TEXTURE_2D);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        ::glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (texture && texture->valid()) {
        ::glGenTextures(1, &out.texture);
        ::glBindTexture(GL_TEXTURE_2D, out.texture);
        ::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        ::glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<int>(texture->width),
                       static_cast<int>(texture->height), 0, GL_RGBA, GL_UNSIGNED_BYTE, texture->rgba.data());
        gl.GenerateMipmap(GL_TEXTURE_2D);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        ::glBindTexture(GL_TEXTURE_2D, 0);
        const unsigned int err = ::glGetError();
        (void)err;
    }
    (void)error;
    return true;
}

bool GlRenderer::load_assets(const GlContext& gl, const std::string& asset_dir,
                             LoadedAssets& assets, std::string* error) {
    // target_size = desired length along forward (Z) for vehicles, height for duck,
    // or max dimension for props. native_yaw_left = +1 if native +X should map to +Z.
    auto load = [&](const std::string& name, GpuModel& model, float target_size, int mode,
                    bool ground_pivot) -> bool {
        render::GlbDocument doc;
        if (!render::load_glb_file(asset_dir + "/" + name, doc, error)) return false;
        for (const auto& sub : doc.meshes) {
            GpuMesh gpu;
            if (!upload_mesh(gl, sub.mesh, sub.material, gpu, error, &sub.base_color_texture, &sub.emissive_texture)) {
                if (error) *error = "GPU upload failed for " + name;
                return false;
            }
            model.meshes.push_back(gpu);
        }
        if (doc.has_bounds && mode != 0) {
            const math::Vec3 sz = doc.bounds_max - doc.bounds_min;
            const f32 sx = std::max(sz.x, 1e-4f), sy = std::max(sz.y, 1e-4f), sz_z = std::max(sz.z, 1e-4f);
            const f32 cx = (doc.bounds_min.x + doc.bounds_max.x) * 0.5f;
            const f32 cz = (doc.bounds_min.z + doc.bounds_max.z) * 0.5f;
            const f32 cy = ground_pivot ? doc.bounds_min.y : (doc.bounds_min.y + doc.bounds_max.y) * 0.5f;
            model.offset = math::Vec3(-cx, -cy, -cz);
            if (mode == 1) {
                // Vehicle: align longest horizontal axis to Z, scale to target length, wheels on ground.
                if (sx > sz_z) model.base_yaw = -PI * 0.5f; // maps +X to +Z
                const f32 length = std::max(sx, sz_z);
                model.fit_scale = target_size / length;
            } else if (mode == 2) {
                model.fit_scale = target_size / sy; // target height
            } else {
                model.fit_scale = target_size / std::max(sx, std::max(sy, sz_z)); // max dimension
            }
        }
        std::cout << "Loaded " << name << ": submeshes=" << model.meshes.size()
                  << " fit_scale=" << model.fit_scale << " base_yaw=" << model.base_yaw << "\n";
        return !model.meshes.empty();
    };
    std::cout << "Loading GLB assets from " << asset_dir << "\n";
    return load("NeonInterceptor.glb", assets.interceptor, 0.0f, 0, true) &&
           load("NeonRunner.glb", assets.runner, 0.0f, 0, true) &&
           load("CesiumMilkTruck.glb", assets.truck, 7.2f, 1, true) &&
           load("ToyCar.glb", assets.toy_car, 4.3f, 1, true) &&
           load("Duck.glb", assets.duck, 1.55f, 2, true) &&
           load("DamagedHelmet.glb", assets.helmet, 1.45f, 3, true) &&
           load("BoxAnimated.glb", assets.spin_box, 1.1f, 3, false);
}

bool GlRenderer::build_city(const GlContext& gl, const std::vector<Building>& buildings,
                            std::string* error) {
    (void)buildings; // buildings stream via build_streamed_buildings()
    CityBuilder cb;
    cb.quad(cb.lit, {-200, -0.06f, 200}, {200, -0.06f, 200}, {200, -0.06f, -200}, {-200, -0.06f, -200},
            math::Vec3(0.055f, 0.06f, 0.075f));
    for (int k = -3; k <= 3; ++k) {
        const f32 c = k * CELL_SIZE;
        const f32 r = ROAD_HALF + 0.3f;
        cb.quad(cb.lit, {-180, 0.0f, c + r}, {180, 0.0f, c + r}, {180, 0.0f, c - r}, {-180, 0.0f, c - r},
                math::Vec3(0.09f, 0.095f, 0.115f));
        cb.quad(cb.lit, {c - r, 0.001f, 180}, {c + r, 0.001f, 180}, {c + r, 0.001f, -180}, {c - r, 0.001f, -180},
                math::Vec3(0.09f, 0.095f, 0.115f));
        for (f32 t = -168; t < 168; t += 12.0f) {
            cb.quad(cb.emissive, {t, 0.02f, c + 0.12f}, {t + 5.0f, 0.02f, c + 0.12f},
                    {t + 5.0f, 0.02f, c - 0.12f}, {t, 0.02f, c - 0.12f},
                    math::Vec3(1.0f, 0.72f, 0.16f) * 0.35f);
            cb.quad(cb.emissive, {c - 0.12f, 0.02f, t + 5.0f}, {c + 0.12f, 0.02f, t + 5.0f},
                    {c + 0.12f, 0.02f, t}, {c - 0.12f, 0.02f, t},
                    math::Vec3(1.0f, 0.72f, 0.16f) * 0.35f);
        }
        for (int j = -3; j <= 3; ++j) {
            const f32 z = j * CELL_SIZE;
            const math::Vec3 lamp_pos(c + ROAD_HALF + 0.6f, 3.6f, z + ROAD_HALF + 0.6f);
            cb.box(cb.lit, {lamp_pos.x, 1.8f, lamp_pos.z}, {0.09f, 1.8f, 0.09f},
                   math::Vec3(0.22f, 0.25f, 0.30f));
            cb.box(cb.emissive, lamp_pos, {0.28f, 0.12f, 0.28f},
                   math::Vec3(0.95f, 0.80f, 0.55f) * 0.9f);
        }
    }
    // Central plaza monument (always drawn).
    cb.box(cb.lit, {-22.0f, 0.6f, -22.0f}, {5.0f, 0.6f, 5.0f}, math::Vec3(0.18f, 0.20f, 0.26f));
    cb.box(cb.emissive, {-22.0f, 1.22f, -22.0f}, {5.1f, 0.04f, 5.1f}, math::Vec3(0.2f, 0.9f, 1.0f) * 0.5f);

    const render::Material white{math::Vec3(1, 1, 1), 0.85f, 0.05f, math::Vec3(0, 0, 0)};
    const render::Material glow{math::Vec3(1, 1, 1), 0.4f, 0.0f, math::Vec3(0.2f, 0.4f, 0.6f)};
    destroy_mesh(gl, city_lit_);
    destroy_mesh(gl, city_emissive_);
    return upload_mesh(gl, cb.lit, white, city_lit_, error) &&
           upload_mesh(gl, cb.emissive, glow, city_emissive_, error);
}

void GlRenderer::destroy_mesh(const GlContext& gl, GpuMesh& mesh) {
    if (mesh.vao) gl.DeleteVertexArrays(1, &mesh.vao);
    if (mesh.vbo) gl.DeleteBuffers(1, &mesh.vbo);
    if (mesh.ebo) gl.DeleteBuffers(1, &mesh.ebo);
    if (mesh.texture) ::glDeleteTextures(1, &mesh.texture);
    if (mesh.emissive_texture) ::glDeleteTextures(1, &mesh.emissive_texture);
    mesh = GpuMesh{};
}

bool GlRenderer::build_streamed_buildings(const GlContext& gl,
                                          const std::vector<Building>& buildings,
                                          u64 revision, std::string* error) {
    CityBuilder cb;

    const std::array<math::Vec3, 4> neon_colors = {{
        {0.12f, 0.85f, 1.0f}, {1.0f, 0.35f, 0.65f}, {0.95f, 0.72f, 0.25f}, {0.45f, 0.95f, 0.55f}
    }};
    for (const auto& b : buildings) {
        cb.box(cb.lit, {b.center.x, b.half.y, b.center.z}, b.half, b.tint);
        const math::Vec3 accent = neon_colors[b.style % neon_colors.size()];
        const f32 top_y = b.half.y * 2.0f + 0.08f;
        cb.box(cb.emissive, {b.center.x, top_y, b.center.z + b.half.z}, {b.half.x + 0.06f, 0.06f, 0.06f}, accent * 0.5f);
        cb.box(cb.emissive, {b.center.x, top_y, b.center.z - b.half.z}, {b.half.x + 0.06f, 0.06f, 0.06f}, accent * 0.5f);
        cb.box(cb.emissive, {b.center.x + b.half.x, top_y, b.center.z}, {0.06f, 0.06f, b.half.z + 0.06f}, accent * 0.5f);
        cb.box(cb.emissive, {b.center.x - b.half.x, top_y, b.center.z}, {0.06f, 0.06f, b.half.z + 0.06f}, accent * 0.5f);
        const f32 floors = std::floor(b.half.y * 2.0f / 3.4f);
        for (int f = 1; f < static_cast<int>(floors); ++f) {
            const f32 y = f * 3.4f;
            if (((b.seed >> f) & 3u) == 0) continue;
            const math::Vec3 glow = accent * (0.18f + 0.22f * (((b.seed >> (f + 2)) & 3u) / 3.0f));
            for (int side = 0; side < 4; ++side) {
                if (side == 0 || side == 1) {
                    const f32 zf = b.center.z + (side == 0 ? (b.half.z + 0.05f) : -(b.half.z + 0.05f));
                    const f32 w = b.half.x * 0.8f;
                    const f32 y0 = y - 0.35f, y1 = y + 0.35f;
                    cb.quad(cb.emissive, {b.center.x - w, y0, zf}, {b.center.x + w, y0, zf},
                            {b.center.x + w, y1, zf}, {b.center.x - w, y1, zf}, glow);
                } else {
                    const f32 xf = b.center.x + (side == 2 ? (b.half.x + 0.05f) : -(b.half.x + 0.05f));
                    const f32 w = b.half.z * 0.8f;
                    const f32 y0 = y - 0.35f, y1 = y + 0.35f;
                    cb.quad(cb.emissive, {xf, y0, b.center.z - w}, {xf, y0, b.center.z + w},
                            {xf, y1, b.center.z + w}, {xf, y1, b.center.z - w}, glow);
                }
            }
        }
    }
    const render::Material white{math::Vec3(1, 1, 1), 0.85f, 0.05f, math::Vec3(0, 0, 0)};
    const render::Material glow{math::Vec3(1, 1, 1), 0.4f, 0.0f, math::Vec3(0.2f, 0.4f, 0.6f)};
    // Free the previous resident set first: on an 8 GB laptop the streamed
    // meshes must never double-resident during a rebuild.
    destroy_mesh(gl, streamed_lit_);
    destroy_mesh(gl, streamed_emissive_);
    bool ok = true;
    if (!cb.lit.vertices.empty())
        ok = upload_mesh(gl, cb.lit, white, streamed_lit_, error);
    if (ok && !cb.emissive.vertices.empty())
        ok = upload_mesh(gl, cb.emissive, glow, streamed_emissive_, error);
    if (ok) built_stream_revision_ = revision;
    return ok;
}

bool GlRenderer::refresh_streamed_city(const GlContext& gl, const Game& game,
                                       std::string* error) {
    const u64 revision = game.stream_stats().revision;
    if (revision == built_stream_revision_) return false;
    return build_streamed_buildings(gl, game.active_buildings(), revision, error);
}

void GlRenderer::build_marker(const GlContext& gl) {
    render::Mesh m;
    const math::Vec3 pts[6] = {{0,1,0}, {0,-1,0}, {1,0,0}, {-1,0,0}, {0,0,1}, {0,0,-1}};
    const int tris[8][3] = {{0,2,4},{0,4,3},{0,3,5},{0,5,2},{1,4,2},{1,3,4},{1,5,3},{1,2,5}};
    for (auto& t : tris) {
        const math::Vec3 a = pts[t[0]], b = pts[t[1]], c = pts[t[2]];
        const math::Vec3 n = math::cross(b - a, c - a).normalized();
        const u32 base = static_cast<u32>(m.vertices.size());
        for (const math::Vec3& p : {a, b, c}) {
            render::Vertex v; v.position = p * 0.6f; v.normal = n; v.color = math::Vec3(1, 1, 1);
            m.vertices.push_back(v);
        }
        m.indices.push_back(base); m.indices.push_back(base + 1); m.indices.push_back(base + 2);
    }
    upload_mesh(gl, m, render::Material{}, marker_mesh_, nullptr);
}

void GlRenderer::draw_mesh(const GlContext& gl, const GpuMesh& mesh) const {
    if (!mesh.vao || !mesh.index_count) return;
    gl.BindVertexArray(mesh.vao);
    ::glDrawElements(GL_TRIANGLES, static_cast<int>(mesh.index_count), GL_UNSIGNED_INT, nullptr);
}

void GlRenderer::draw_model(const GlContext& gl, const GpuModel& model) const {
    for (const auto& m : model.meshes) draw_mesh(gl, m);
}

void GlRenderer::setup_uniforms(const GlContext& gl, const math::Mat4& model,
                                const math::Mat4& view, const math::Mat4& proj,
                                const math::Mat4& light_vp, const math::Vec3& cam_pos,
                                const GpuMesh& mesh, const math::Vec3& color_override,
                                const math::Vec3& emissive_override, bool use_override) const {
    const auto set_mat = [&](const char* name, const math::Mat4& m) {
        gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, name), 1, GL_FALSE, m.m);
    };
    set_mat("uModel", model);
    set_mat("uViewProj", proj * view);
    set_mat("uLightVP", light_vp);
    const math::Vec3 base = use_override ? color_override : mesh.material.albedo;
    const math::Vec3 em = use_override ? emissive_override : mesh.material.emission;
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uBaseColor"), base.x, base.y, base.z);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uEmissive"), em.x, em.y, em.z);
    gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uRoughness"), mesh.material.roughness);
    gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uMetallic"), mesh.material.metallic);
}

void GlRenderer::render(const GlContext& gl, const Game& game, const LoadedAssets& assets,
                        const HudSnapshot& hud, float time_seconds) {
    const math::Vec3 sun_dir = math::Vec3(-0.55f, -0.62f, -0.42f).normalized();
    const math::Vec3 sun_color(1.6f, 1.05f, 0.72f);
    const math::Vec3 sky_top(0.06f, 0.11f, 0.30f);
    const math::Vec3 sky_horizon(0.78f, 0.42f, 0.30f);
    const math::Vec3 fog_color(0.36f, 0.26f, 0.32f);

    const math::Vec3 focus = math::Vec3(game.camera_target.x, 0.0f, game.camera_target.z);
    const math::Mat4 light_view = math::Mat4::look_at(focus - sun_dir * 110.0f, focus, math::Vec3(0, 1, 0));
    const math::Mat4 light_proj = math::Mat4::ortho(-70, 70, -70, 70, 1.0f, 240.0f);
    const math::Mat4 light_vp = light_proj * light_view;

    const math::Vec3 view_dir = (game.camera_target - game.camera_position).normalized();
    const math::Mat4 view = math::Mat4::look_at(game.camera_position,
                                                game.camera_position + view_dir, math::Vec3(0, 1, 0));
    const f32 aspect = static_cast<f32>(width_) / static_cast<f32>(height_);
    const math::Mat4 proj = math::Mat4::perspective(58.0f * (PI / 180.0f), aspect, 0.25f, 700.0f);

    // Collect dynamic models to draw in both passes.
    struct DrawItem { const GpuModel* model; math::Mat4 mat; math::Vec3 tint; math::Vec3 em; bool override_mat; f32 scale; };
    std::vector<DrawItem> items;

    const auto& vehicles = game.vehicles();
    for (size_t i = 0; i < vehicles.size(); ++i) {
        const auto& v = vehicles[i];
        if (!v.active) continue;
        math::Mat4 mat = math::Mat4::translation(v.position) *
                         math::Mat4::rotation_axis({0, 1, 0}, v.yaw) *
                         math::Mat4::rotation_axis({0, 0, 1}, v.body_roll) *
                         math::Mat4::rotation_axis({1, 0, 0}, v.body_pitch);
        if (v.role == VehicleRole::Player || v.role == VehicleRole::Police) {
            math::Vec3 tint = v.role == VehicleRole::Police ? math::Vec3(0.12f, 0.22f, 0.55f) : v.paint;
            items.push_back({&assets.interceptor, mat, tint, {}, true, 1.0f});
        } else if (v.model_kind == 1) {
            items.push_back({&assets.truck, mat * math::Mat4::scaling({0.88f, 0.88f, 0.88f}), {}, {}, false, 0.88f});
        } else if (v.model_kind == 2) {
            items.push_back({&assets.toy_car, mat * math::Mat4::scaling({26.0f, 26.0f, 26.0f}), {}, {}, false, 26.0f});
        } else {
            items.push_back({&assets.interceptor, mat, v.paint, {}, true, 1.0f});
        }
    }

    // Landmarks from online GLB assets in the central plaza.
    items.push_back({&assets.helmet, math::Mat4::translation({-22.0f, 2.6f, -22.0f}) *
                        math::Mat4::rotation_axis({0, 1, 0}, time_seconds * 0.25f) *
                        math::Mat4::scaling({1.8f, 1.8f, 1.8f}), {}, {}, false, 1.8f});
    items.push_back({&assets.duck, math::Mat4::translation({-28.5f, 0.0f, -17.0f}) *
                      math::Mat4::rotation_axis({0, 1, 0}, 0.7f) *
                      math::Mat4::scaling({1.7f, 1.7f, 1.7f}), {}, {}, false, 1.7f});
    items.push_back({&assets.spin_box, math::Mat4::translation({-15.5f, 1.6f, -17.0f}) *
                        math::Mat4::rotation_axis({0, 1, 0}, time_seconds * 1.2f) *
                        math::Mat4::scaling({1.3f, 1.3f, 1.3f}), {}, {}, false, 1.3f});

    if (game.runner().active)
        items.push_back({&assets.runner, math::Mat4::translation(game.runner().position) *
                            math::Mat4::rotation_axis({0, 1, 0}, game.runner().yaw), {}, {}, false, 1.0f});

    // Collect glowing markers for shadow pass (lightweight).
    struct GlowItem { math::Mat4 mat; math::Vec3 color; math::Vec3 emissive; };
    std::vector<GlowItem> glows;
    const i32 next_cp = hud.checkpoint_index;
    for (size_t i = 0; i < game.checkpoints().size(); ++i) {
        const auto& cp = game.checkpoints()[i];
        if (cp.reached || i != static_cast<size_t>(next_cp)) continue;
        for (int k = 0; k < 14; ++k) {
            const f32 a = time_seconds * 1.1f + k * (2.0f * PI / 14.0f);
            const f32 rad = 4.6f;
            const math::Mat4 m = math::Mat4::translation({cp.position.x + std::sin(a) * rad,
                                                          0.8f + std::sin(time_seconds * 2.5f + k) * 0.25f,
                                                          cp.position.z + std::cos(a) * rad}) *
                                 math::Mat4::scaling({0.75f, 0.75f, 0.75f});
            glows.push_back({m, {0.1f, 0.9f, 1.0f}, {0.3f, 1.8f, 2.4f}});
        }
    }
    for (const auto& p : game.pickups()) {
        if (p.taken) continue;
        const math::Vec3 col = p.type == 0 ? math::Vec3(1.0f, 0.2f, 0.25f) : math::Vec3(0.2f, 0.8f, 1.0f);
        const math::Mat4 m = math::Mat4::translation({p.position.x, 0.9f + std::sin(time_seconds * 2.5f + p.position.x) * 0.2f, p.position.z}) *
                             math::Mat4::rotation_axis({0, 1, 0}, time_seconds * 1.8f);
        glows.push_back({m, col, col * 0.9f});
    }
    // Police roof sirens (flashing red/blue).
    for (const auto& v : vehicles) {
        if (!v.active || v.role != VehicleRole::Police) continue;
        const bool phase_a = std::sin(v.siren_phase) > 0.0f;
        glows.push_back({math::Mat4::translation({v.position.x, 1.52f, v.position.z}) *
                         math::Mat4::scaling({0.55f, 0.18f, 0.32f}),
                         phase_a ? math::Vec3(1, 0.05f, 0.1f) : math::Vec3(0.1f, 0.3f, 1),
                         phase_a ? math::Vec3(3, 0.1f, 0.2f) : math::Vec3(0.2f, 0.6f, 3)});
    }

    // ---- 1. Shadow map pass --------------------------------------------------
    gl.BindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_);
    ::glViewport(0, 0, static_cast<int>(shadow_size_), static_cast<int>(shadow_size_));
    gpu::bind_pipeline(gl, depth_program_, gpu::Pass::shadow, GL_LEQUAL);
    ::glClear(GL_DEPTH_BUFFER_BIT);
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, depth_program_, "uLightVP"), 1, GL_FALSE, light_vp.m);
    const auto draw_depth_model = [&](const math::Mat4& m, const GpuModel& model) {
        gl.UniformMatrix4fv(gl.shaders.uniform(gl, depth_program_, "uModel"), 1, GL_FALSE, m.m);
        draw_model(gl, model);
    };
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, depth_program_, "uModel"), 1, GL_FALSE, math::Mat4::identity().m);
    draw_mesh(gl, city_lit_);
    draw_mesh(gl, streamed_lit_); // resident streamed buildings cast shadows
    for (const auto& item : items) draw_depth_model(item.mat, *item.model);
    for (const auto& g : glows) {
        gl.UniformMatrix4fv(gl.shaders.uniform(gl, depth_program_, "uModel"), 1, GL_FALSE, g.mat.m);
        draw_mesh(gl, marker_mesh_);
    }

    // ---- 2. Main color pass --------------------------------------------------
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    ::glViewport(0, 0, width_, height_);
    ::glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Sky (drawn behind everything, depth disabled).
    gpu::bind_pipeline(gl, sky_program_, gpu::Pass::fullscreen);
    const math::Mat4 inv_vp = (proj * view).inverted();
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, sky_program_, "uInvViewProj"), 1, GL_FALSE, inv_vp.m);
    gl.Uniform3f(gl.shaders.uniform(gl, sky_program_, "uCamPos"),
                 game.camera_position.x, game.camera_position.y, game.camera_position.z);
    gl.Uniform3f(gl.shaders.uniform(gl, sky_program_, "uSunDir"), sun_dir.x, sun_dir.y, sun_dir.z);
    gl.Uniform3f(gl.shaders.uniform(gl, sky_program_, "uSkyTop"), sky_top.x, sky_top.y, sky_top.z);
    gl.Uniform3f(gl.shaders.uniform(gl, sky_program_, "uSkyHorizon"), sky_horizon.x, sky_horizon.y, sky_horizon.z);
    gl.Uniform2f(gl.shaders.uniform(gl, sky_program_, "uResolution"),
                 static_cast<f32>(width_), static_cast<f32>(height_));
    gl.BindVertexArray(fullscreen_vao_);
    ::glDrawArrays(GL_TRIANGLES, 0, 3);
    gpu::bind_pipeline(gl, world_program_, gpu::Pass::opaque, GL_LEQUAL);
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uLightVP"), 1, GL_FALSE, light_vp.m);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uCamPos"),
                 game.camera_position.x, game.camera_position.y, game.camera_position.z);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uSunDir"), sun_dir.x, sun_dir.y, sun_dir.z);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uSunColor"), sun_color.x, sun_color.y, sun_color.z);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uFogColor"), fog_color.x, fog_color.y, fog_color.z);
    gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uFogDensity"), 0.0020f);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uSkyTop"), sky_top.x, sky_top.y, sky_top.z);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uSkyHorizon"), sky_horizon.x, sky_horizon.y, sky_horizon.z);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uUseVertexColor"), 1);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasTexture"), 0);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasEmissiveMap"), 0);
    gl.ActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, shadow_tex_);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uShadowMap"), 0);

    gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uModel"), 1, GL_FALSE, math::Mat4::identity().m);
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uViewProj"), 1, GL_FALSE, (proj * view).m);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uEmissive"), 0.0f, 0.0f, 0.0f);
    gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uRoughness"), 0.85f);
    gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uMetallic"), 0.05f);
    draw_mesh(gl, city_lit_);
    draw_mesh(gl, streamed_lit_); // resident streamed buildings

    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uUseVertexColor"), 0);
    for (const auto& item : items) {
        const math::Mat4 mv = proj * view;
        gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uViewProj"), 1, GL_FALSE, mv.m);
        for (size_t sub_i = 0; sub_i < item.model->meshes.size(); ++sub_i) {
            const auto& m = item.model->meshes[sub_i];
            GpuMesh temp = m;
            gl.ActiveTexture(GL_TEXTURE0 + 1);
            ::glBindTexture(GL_TEXTURE_2D, m.texture);
            gl.ActiveTexture(GL_TEXTURE0 + 2);
            ::glBindTexture(GL_TEXTURE_2D, m.emissive_texture);
            gl.ActiveTexture(GL_TEXTURE0);
            gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uBaseColorMap"), 1);
            gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uEmissiveMap"), 2);
            gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasTexture"), m.texture ? 1 : 0);
            gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasEmissiveMap"), m.emissive_texture ? 1 : 0);
            const bool body_paint = item.override_mat && sub_i == 0 && item.model == &assets.interceptor;
            if (body_paint) {
                gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uBaseColor"), item.tint.x, item.tint.y, item.tint.z);
                gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uEmissive"), 0.0f, 0.0f, 0.0f);
            } else {
                gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uBaseColor"),
                             m.material.albedo.x, m.material.albedo.y, m.material.albedo.z);
                gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uEmissive"),
                             m.material.emission.x, m.material.emission.y, m.material.emission.z);
            }
            gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uRoughness"), m.material.roughness);
            gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uMetallic"), m.material.metallic);
            gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uModel"), 1, GL_FALSE, item.mat.m);
            draw_mesh(gl, temp);
        }
    }

    // Emissive city windows/lanes (unlit look via high emissive).
    gl.UseProgram(world_program_);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasTexture"), 0);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasEmissiveMap"), 0);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uUseVertexColor"), 1);
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uModel"), 1, GL_FALSE, math::Mat4::identity().m);
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uViewProj"), 1, GL_FALSE, (proj * view).m);
    gl.UniformMatrix4fv(gl.shaders.uniform(gl, world_program_, "uLightVP"), 1, GL_FALSE, light_vp.m);
    gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uRoughness"), 0.5f);
    gl.Uniform1f(gl.shaders.uniform(gl, world_program_, "uMetallic"), 0.0f);
    gl.Uniform3f(gl.shaders.uniform(gl, world_program_, "uEmissive"), 0.0f, 0.0f, 0.0f);
    ::glDisable(GL_CULL_FACE);
    draw_mesh(gl, city_emissive_);
    draw_mesh(gl, streamed_emissive_); // resident windows/accents
    ::glEnable(GL_CULL_FACE);

    // Glowing markers / sirens.
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasTexture"), 0);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uHasEmissiveMap"), 0);
    gl.Uniform1i(gl.shaders.uniform(gl, world_program_, "uUseVertexColor"), 0);
    for (const auto& g : glows) {
        setup_uniforms(gl, g.mat, view, proj, light_vp, game.camera_position, marker_mesh_,
                       g.color, g.emissive, true);
        draw_mesh(gl, marker_mesh_);
    }
    gl.BindVertexArray(0);

    // ---- 3. 2D HUD -----------------------------------------------------------
    draw_hud(gl, game, hud);
}

void GlRenderer::hud_quad(float x0, float y0, float x1, float y1,
                          float r, float g, float b, float a) {
    const float sx0 = x0 / static_cast<float>(width_) * 2.0f - 1.0f, sy0 = 1.0f - y0 / static_cast<float>(height_) * 2.0f;
    const float sx1 = x1 / static_cast<float>(width_) * 2.0f - 1.0f, sy1 = 1.0f - y1 / static_cast<float>(height_) * 2.0f;
    const float verts[6][6] = {
        {sx0, sy1, r, g, b, a}, {sx1, sy1, r, g, b, a}, {sx1, sy0, r, g, b, a},
        {sx0, sy1, r, g, b, a}, {sx1, sy0, r, g, b, a}, {sx0, sy0, r, g, b, a},
    };
    for (const auto& v : verts) hud_vertices_.insert(hud_vertices_.end(), v, v + 6);
}

void GlRenderer::hud_diamond(float cx, float cy, float size,
                             float r, float g, float b, float a) {
    const auto p = [&](float x, float y) {
        return std::array<float, 2>{x / width_ * 2.0f - 1.0f, 1.0f - y / height_ * 2.0f};
    };
    const auto c = p(cx, cy - size), l = p(cx - size, cy), bot = p(cx, cy + size), rt = p(cx + size, cy);
    auto tri = [&](std::array<float, 2> p1, std::array<float, 2> p2, std::array<float, 2> p3) {
        for (auto q : {p1, p2, p3}) {
            hud_vertices_.push_back(q[0]); hud_vertices_.push_back(q[1]);
            hud_vertices_.push_back(r); hud_vertices_.push_back(g); hud_vertices_.push_back(b);
            hud_vertices_.push_back(a);
        }
    };
    tri(c, l, bot);
    tri(c, bot, rt);
}

void GlRenderer::hud_line(float x0, float y0, float x1, float y1, float w,
                          float r, float g, float b, float a) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-3f) return;
    const float nx = -dy / len * w * 0.5f, ny = dx / len * w * 0.5f;
    auto push = [&](float px, float py) {
        hud_vertices_.push_back(px / width_ * 2.0f - 1.0f);
        hud_vertices_.push_back(1.0f - py / height_ * 2.0f);
        hud_vertices_.push_back(r); hud_vertices_.push_back(g);
        hud_vertices_.push_back(b); hud_vertices_.push_back(a);
    };
    push(x0 + nx, y0 + ny); push(x1 + nx, y1 + ny); push(x1 - nx, y1 - ny);
    push(x0 + nx, y0 + ny); push(x1 - nx, y1 - ny); push(x0 - nx, y0 - ny);
}

void GlRenderer::hud_text(float x, float y, float scale, const std::string& text,
                          float r, float g, float b, float a) {
    float cursor = x;
    for (char ch : text) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        const Glyph* glyph = nullptr;
        for (const auto& entry : FONT) if (entry.ch == ch) { glyph = &entry; break; }
        if (glyph) {
            for (int row = 0; row < 7; ++row) {
                for (int col = 0; col < 5; ++col) {
                    if (glyph->rows[row] & (1 << (4 - col)))
                        hud_quad(cursor + col * scale, y + row * scale,
                                 cursor + (col + 0.92f) * scale, y + (row + 0.92f) * scale, r, g, b, a);
                }
            }
        }
        cursor += 6.0f * scale;
    }
}

void GlRenderer::draw_hud(const GlContext& gl, const Game& game, const HudSnapshot& hud) {
    hud_vertices_.clear();
    const float W = static_cast<float>(width_), H = static_cast<float>(height_);
    (void)W; (void)H;

    // ---- Minimap (bottom-left, heading-up) -----------------------------------
    const float map_cx = 106.0f, map_cy = static_cast<float>(height_) - 118.0f, map_half = 86.0f;
    const float scale_px = 0.95f;
    hud_quad(map_cx - map_half - 4, map_cy - map_half - 4, map_cx + map_half + 4, map_cy + map_half + 4,
             0.06f, 0.85f, 1.0f, 0.85f);
    hud_quad(map_cx - map_half, map_cy - map_half, map_cx + map_half, map_cy + map_half,
             0.05f, 0.07f, 0.11f, 0.88f);
    const math::Vec3 center = game.runner().active ? game.runner().position : game.vehicles()[0].position;
    const float cs = std::cos(game.camera_yaw), sn = std::sin(game.camera_yaw);
    const auto to_map = [&](float wx, float wz) {
        const float dx = wx - center.x, dz = wz - center.z;
        // Heading-up: camera forward maps to up (-Y on screen).
        const float rx = dx * cs - dz * sn;
        const float rz = dx * sn + dz * cs;
        return std::array<float, 2>{map_cx + rx * scale_px, map_cy - rz * scale_px};
    };
    for (const auto& b : game.buildings()) {
        // Four corners rotated around player; draw interior bounds.
        const float hx = b.half.x, hz = b.half.z;
        const auto tl = to_map(b.center.x - hx, b.center.z - hz);
        const auto tr = to_map(b.center.x + hx, b.center.z - hz);
        const auto br = to_map(b.center.x + hx, b.center.z + hz);
        const auto bl = to_map(b.center.x - hx, b.center.z + hz);
        // Axis-aligned screen rectangle from the rotated footprint, clamped to radar.
        float minx = tl[0], maxx = tl[0], miny = tl[1], maxy = tl[1];
        for (const auto& q : {tr, br, bl}) {
            minx = std::min(minx, q[0]); maxx = std::max(maxx, q[0]);
            miny = std::min(miny, q[1]); maxy = std::max(maxy, q[1]);
        }
        minx = std::max(map_cx - map_half, std::min(map_cx + map_half, minx));
        maxx = std::max(map_cx - map_half, std::min(map_cx + map_half, maxx));
        miny = std::max(map_cy - map_half, std::min(map_cy + map_half, miny));
        maxy = std::max(map_cy - map_half, std::min(map_cy + map_half, maxy));
        hud_quad(minx, miny, maxx, maxy, 0.16f, 0.19f, 0.26f, 0.95f);
    }
    for (const auto& cp : game.checkpoints()) {
        if (cp.reached) continue;
        const auto p = to_map(cp.position.x, cp.position.z);
        if (p[0] > map_cx - map_half && p[0] < map_cx + map_half && p[1] > map_cy - map_half && p[1] < map_cy + map_half)
            hud_diamond(p[0], p[1], 4.0f, 0.15f, 0.95f, 1.0f, 1.0f);
    }
    for (const auto& v : game.vehicles()) {
        if (!v.active) continue;
        const auto p = to_map(v.position.x, v.position.z);
        const float r = v.role == VehicleRole::Police ? 1.0f : (v.role == VehicleRole::Traffic ? 0.95f : 0.3f);
        const float g = v.role == VehicleRole::Police ? 0.15f : (v.role == VehicleRole::Traffic ? 0.95f : 1.0f);
        const float b = v.role == VehicleRole::Police ? 0.25f : (v.role == VehicleRole::Traffic ? 0.3f : 0.4f);
        if (p[0] > map_cx - map_half && p[0] < map_cx + map_half && p[1] > map_cy - map_half && p[1] < map_cy + map_half)
            hud_diamond(p[0], p[1], v.role == VehicleRole::Player ? 4.5f : 3.0f, r, g, b, 1.0f);
    }
    hud_text(map_cx - map_half, map_cy - map_half - 16, 1.6f, "RADAR", 0.5f, 0.95f, 1.0f, 0.95f);

    // ---- Speedometer + bars (bottom-right) -----------------------------------
    const float bx = static_cast<float>(width_) - 290.0f, by = static_cast<float>(height_) - 132.0f;
    hud_quad(bx - 14.0f, by - 26.0f, static_cast<float>(width_ - 20), static_cast<float>(height_ - 18), 0.05f, 0.06f, 0.10f, 0.82f);
    const std::string speed_text = std::to_string(static_cast<int>(hud.speed_kmh));
    hud_text(bx, by - 18, 4.2f, speed_text, 1.0f, 0.95f, 0.95f, 1.0f);
    hud_text(bx + static_cast<float>(speed_text.size()) * 25.2f + 6.0f, by - 6, 2.2f, "KM/H", 0.5f, 0.9f, 1.0f, 0.95f);

    hud_text(bx, by + 24, 1.6f, "HP", 1.0f, 0.35f, 0.35f, 1.0f);
    hud_quad(bx + 30, by + 24, bx + 260, by + 34, 0.25f, 0.06f, 0.08f, 0.9f);
    hud_quad(bx + 30, by + 24, bx + 30 + 230 * (hud.health / 100.0f), by + 34,
             0.95f, 0.22f, 0.26f, 1.0f);
    hud_text(bx, by + 40, 1.6f, "N2O", 0.35f, 0.9f, 1.0f, 1.0f);
    hud_quad(bx + 30, by + 40, bx + 260, by + 50, 0.05f, 0.2f, 0.28f, 0.9f);
    if (hud.in_vehicle)
        hud_quad(bx + 30, by + 40, bx + 30 + 230 * (hud.nitro / 100.0f), by + 50, 0.2f, 0.85f, 1.0f, 1.0f);

    // ---- Top-left mission / wanted / timer / score ---------------------------
    hud_quad(18, 16, 360, 108, 0.05f, 0.06f, 0.10f, 0.80f);
    hud_text(28, 26, 2.2f, "WANTED", 1.0f, 0.85f, 0.35f, 1.0f);
    for (int s = 0; s < 5; ++s) {
        const bool lit = s < hud.wanted_level;
        hud_diamond(static_cast<float>(126 + s * 24), 36.0f, 8.0f, lit ? 1.0f : 0.25f, lit ? 0.82f : 0.28f, lit ? 0.2f : 0.32f, 1.0f);
    }
    const int secs = static_cast<int>(hud.time_remaining);
    const int mm = secs / 60, ss = secs % 60;
    std::string time_str = (mm < 10 ? "0" : "") + std::to_string(mm) + ":" + (ss < 10 ? "0" : "") + std::to_string(ss);
    hud_text(28, 54, 2.4f, "TIME " + time_str, hud.time_remaining < 30 ? 1.0f : 0.95f, hud.time_remaining < 30 ? 0.3f : 0.95f, 0.95f, 1.0f);
    hud_text(28, 80, 2.0f, "SCORE " + std::to_string(hud.score), 0.35f, 0.95f, 1.0f, 1.0f);

    // ---- Top-center objective + arrow ----------------------------------------
    if (hud.phase == GamePhase::Playing && hud.checkpoint_index < hud.checkpoint_total) {
        const std::string obj = "OBJECTIVE " + std::to_string(hud.checkpoint_index + 1) + "/" + std::to_string(hud.checkpoint_total) +
                                "  " + std::to_string(static_cast<int>(hud.checkpoint_distance)) + "M";
        const float ow = static_cast<float>(obj.size()) * 14.4f;
        hud_quad(width_ * 0.5f - ow * 0.5f - 16, 20, width_ * 0.5f + ow * 0.5f + 16, 62, 0.04f, 0.08f, 0.14f, 0.82f);
        hud_text(width_ * 0.5f - ow * 0.5f, 32, 2.4f, obj, 0.35f, 0.98f, 1.0f, 1.0f);

        // Direction arrow at screen centre-top pointing toward the checkpoint.
        const float b = hud.checkpoint_bearing;
        const float ax = width_ * 0.5f + std::sin(b) * 74.0f;
        const float ay = 96.0f - std::cos(b) * 10.0f;
        hud_diamond(ax, ay, 9.0f, 0.15f, 1.0f, 0.95f, 0.95f);
    }

    // ---- Controls hint -------------------------------------------------------
    hud_text(218.0f, static_cast<float>(height_) - 32.0f, 1.4f,
             hud.in_vehicle ? "WASD DRIVE  SHIFT NITRO  SPACE DRIFT  F EXIT CAR  R RESET  ESC PAUSE"
                            : "WASD MOVE  SPACE JUMP  SHIFT SPRINT  F ENTER VEHICLE  R RESET  ESC PAUSE",
             0.75f, 0.82f, 0.92f, 0.85f);

    // ---- Centre message banner ----------------------------------------------
    if (hud.message_timer > 0.0f && !hud.message.empty()) {
        const float tw = static_cast<float>(hud.message.size()) * 18.0f;
        const float cx = width_ * 0.5f;
        hud_quad(cx - tw * 0.5f - 18, 118, cx + tw * 0.5f + 18, 162, 0.04f, 0.05f, 0.12f, 0.85f);
        hud_text(cx - tw * 0.5f, 130, 3.0f, hud.message, 1.0f, 0.9f, 0.4f, 1.0f);
    }

    // ---- Pause / end overlays ------------------------------------------------
    if (hud.phase != GamePhase::Playing) {
        hud_quad(0, 0, W, H, 0.02f, 0.02f, 0.05f, 0.55f);
        std::string title = "PAUSED";
        std::string sub = "PRESS ESC TO RESUME";
        if (hud.phase == GamePhase::Won) { title = "MISSION COMPLETE"; sub = "PRESS R FOR A NEW RUN"; }
        if (hud.phase == GamePhase::Lost) { title = "WASTED"; sub = "MISSION FAILED - PRESS R FOR A NEW RUN"; }
        const float tw = static_cast<float>(title.size()) * 42.0f;
        hud_text((W - tw) * 0.5f, H * 0.38f, 6.0f, title, 1.0f, 0.25f, 0.35f, 1.0f);
        const float sw = static_cast<float>(sub.size()) * 12.0f;
        hud_text((W - sw) * 0.5f, H * 0.38f + 66.0f, 2.0f, sub, 0.85f, 0.92f, 1.0f, 1.0f);
    }

    gpu::bind_pipeline(gl, hud_program_, gpu::Pass::overlay);
    gl.BindVertexArray(hud_vao_);
    gl.BindBuffer(GL_ARRAY_BUFFER, hud_vbo_);
    if (!hud_vertices_.empty()) {
        const long long bytes = static_cast<long long>(hud_vertices_.size() * sizeof(float));
        gl.BufferData(GL_ARRAY_BUFFER, bytes, hud_vertices_.data(), GL_DYNAMIC_DRAW);
        ::glDrawArrays(GL_TRIANGLES, 0, static_cast<int>(hud_vertices_.size() / 6));
    }
    ::glEnable(GL_DEPTH_TEST);
    ::glEnable(GL_CULL_FACE);
    ::glDisable(GL_BLEND);
    gl.BindVertexArray(0);
}

bool GlRenderer::capture_png(const std::string& path, std::string* error) const {
    const int w = width_, h = height_;
    std::vector<u8> raw(static_cast<usize>(w) * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
    // OpenGL is bottom-up; PNG expects top-down rows.
    std::vector<u8> flipped(raw.size());
    const usize row_bytes = static_cast<usize>(w) * 4;
    for (int y = 0; y < h; ++y)
        std::memcpy(&flipped[static_cast<usize>(y) * row_bytes],
                    &raw[static_cast<usize>(h - 1 - y) * row_bytes], row_bytes);
    return render::write_png_file(path, static_cast<u32>(w), static_cast<u32>(h), flipped, error);
}

} // namespace game
} // namespace neon
