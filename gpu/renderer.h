// =============================================================================
// NEON Engine GPU Renderer 2.0 - HDR PBR OpenGL 3.3 renderer
// =============================================================================
// Features:
//   - MSAA HDR (RGBA16F) render target with resolve + FXAA final anti-aliasing
//   - Cook-Torrance GGX metallic/roughness PBR + tangent normal maps + emissive maps
//   - 2048/4096 PCF soft shadows with rotated Poisson disc
//   - Up to 32 dynamic point & spot lights (headlights, sirens, street lamps,
//     searchlights) with range + cone attenuation
//   - Wet-road puddles & sky-reflection approximation, sun-scatter fog
//   - Procedural atmospheric sky: sun disc + halo, FBM lit clouds, night stars/moon
//   - Animated Fresnel water shader, volumetric light cones, marker cylinders
//   - Billboard particle system (alpha smoke & additive fire/sparks/glow)
//   - Automatic GPU instancing batching by mesh
//   - Vector HUD pass (shapes, stars, rings, outlined 5x7 text)
// =============================================================================
#pragma once
#ifdef _WIN32

#include "gl33.h"
#include "ecs/text.h"
#include "particles/particle_system.h"
#include "render/render_types.h"
#include "render/visibility.h"
#include "render/glb_io.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace neon {
namespace gpu {

enum DrawFlag : u32 {
    DF_Unlit         = 1u << 0,
    DF_NoVertexColor = 1u << 1,
    DF_Transparent   = 1u << 2,
    DF_Additive      = 1u << 3,
    DF_DoubleSided   = 1u << 4,
    DF_NoShadow      = 1u << 5,
    DF_TintPaint     = 1u << 6,
    DF_Water         = 1u << 7,
    DF_Volumetric    = 1u << 8,
    DF_Marker        = 1u << 9
};

struct GpuMesh {
    unsigned vao = 0, vbo = 0, ebo = 0, inst_vbo = 0;
    unsigned index_count = 0;
    unsigned base_tex = 0, normal_tex = 0, emissive_tex = 0;
    render::Material material;
    math::Vec2 uv_scale{1.0f, 1.0f};
    math::Vec2 uv_offset{};
    f32 uv_rotation = 0; // Radians about the UV origin, after tiling.
    f32 texture_saturation = 1;
    f32 normal_strength = 1.0f;
    bool double_sided = false;
    render::MeshBounds bounds;
    bool owns_textures = false; // true when created via create_mesh (not shared)
};

struct GpuModel {
    std::vector<GpuMesh> parts;
    std::vector<std::string> names;
    std::vector<math::Vec3> part_centers; // bbox centre per submesh (model space)
    std::vector<math::Vec3> part_tops;    // (centre.x, max.y, centre.z) per submesh
    math::Vec3 bounds_min{0, 0, 0}, bounds_max{0, 0, 0};
    // Local normalization transform (T(offset) * R_y(yaw) * S(fit)) applied
    // after model-space part transforms: instance_mat * part_local * norm_mat.
    math::Mat4 norm_mat = math::Mat4::identity();
    f32 fit_scale = 1.0f;
    math::Vec3 offset{0.0f, 0.0f, 0.0f};
    f32 base_yaw = 0.0f;
    bool loaded = false;

    int find_part(const std::string& name) const;
    bool has_part(const std::string& name) const { return find_part(name) >= 0; }
    math::Vec3 part_center(usize index) const;   // bbox centre in model space
    math::Vec3 part_top(usize index) const;      // (centre.x, max.y, centre.z)
    void destroy();
};

struct DrawItem {
    const GpuMesh* mesh = nullptr;
    math::Mat4 matrix = math::Mat4::identity();
    math::Vec3 tint{1.0f, 1.0f, 1.0f};
    math::Vec3 emissive{-1.0f, -1.0f, -1.0f}; // negative => use material emission
    f32 emissive_mul = 1.0f;
    math::Vec2 uv_scale{1.0f, 1.0f};
    f32 alpha = 1.0f;
    u32 flags = 0;
};

struct PointLight {
    math::Vec3 pos{0, 5, 0};
    f32 radius = 14.0f;
    math::Vec3 color{1.0f, 1.0f, 1.0f};
    f32 intensity = 1.0f;
    math::Vec3 dir{0.0f, -1.0f, 0.0f};
    f32 spot_cos = -1.0f; // <0 omni point light; >=0 spot cone outer cosine
};

struct CameraView {
    math::Vec3 position{0, 5, -10};
    math::Vec3 target{0, 1, 0};
    math::Vec3 up{0, 1, 0};
    f32 fov_deg = 58.0f;
};

struct Environment {
    math::Vec3 sun_dir{-0.5f, 0.35f, -0.8f}; // unit vector pointing TOWARD the sun
    math::Vec3 sun_color{4.0f, 2.2f, 1.2f};  // linear HDR radiance
    math::Vec3 sky_zenith{0.12f, 0.24f, 0.55f};
    math::Vec3 sky_horizon{1.0f, 0.55f, 0.32f};
    math::Vec3 ground_color{0.12f, 0.11f, 0.14f};
    math::Vec3 fog_color{0.55f, 0.42f, 0.42f};
    f32 fog_density = 0.0028f;
    f32 exposure = 1.0f;
    f32 bloom_strength = 0.65f;
    f32 night_factor = 0.35f; // 0 = full day, 1 = deep night
    f32 wetness = 0.35f;      // wet asphalt puddle specular amount
    f32 time_seconds = 0.0f;
    f32 water_level = -0.65f;
    f32 shadow_extent = 85.0f;
    f32 sun_angular_radius_deg = 0.27f; // Zero disables blocker search.
    f32 shadow_bias_scale = 1;
    f32 near_shadow_fraction = 0.25f;
};

using ParticleDraw = particles::ParticleDraw;

struct Color4 {
    f32 r = 1, g = 1, b = 1, a = 1;
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer() { shutdown(); }

    bool initialize(GpuGlContext& ctx, int width, int height, std::string* error,
                    int shadow_size = 2048, bool msaa = true);
    void shutdown();
    void resize(int width, int height);

    // Mesh / model upload helpers.
    bool create_mesh(const render::Mesh& m, const render::Material& mat, GpuMesh& out,
                     const render::GlbTexture* base = nullptr,
                     const render::GlbTexture* normal = nullptr,
                     const render::GlbTexture* emissive = nullptr,
                     std::string* error = nullptr);
    bool create_mesh_simple(const render::Mesh& m, const render::Material& mat, GpuMesh& out,
                            std::string* error = nullptr) {
        return create_mesh(m, mat, out, nullptr, nullptr, nullptr, error);
    }
    bool load_glb_model(const std::string& path, GpuModel& out, f32 target_size = 0.0f,
                        int fit_mode = 0, bool ground_pivot = true, std::string* error = nullptr);
    unsigned upload_texture(const render::GlbTexture& tex, bool srgb = true, bool repeat = true);
    unsigned white_texture() const { return white_tex_; }
    void destroy_mesh(GpuMesh& m);

    // Frame queue.
    void begin_frame() { items_.clear(); particles_.clear(); lights_.clear(); }
    void draw(const DrawItem& item) { if (item.mesh && item.mesh->vao) items_.push_back(item); }
    void add_particle(const ParticleDraw& p) { particles_.push_back(p); }
    void add_particles(const particles::ParticleSystem& system) {
        if (!particles_enabled_) return;
        for (const auto& particle : system.particles()) {
            if (particles_.size() >= static_cast<usize>(max_particles_)) break;
            add_particle(particle.draw());
        }
    }
    void add_light(const PointLight& l) { lights_.push_back(l); }

    // Render scene through HDR + bloom + tonemap + FXAA to the default framebuffer.
    void render(const CameraView& cam, const Environment& env);

    // HUD drawing (call after render(), then SwapBuffers on window).
    void hud_quad(f32 x0, f32 y0, f32 x1, f32 y1, Color4 c);
    void hud_rect(float x0, float y0, float x1, float y1, Color4 border, f32 thickness = 2.0f);
    void hud_line(f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness, Color4 c);
    void hud_tri(const math::Vec2& a, const math::Vec2& b, const math::Vec2& c, Color4 col);
    void hud_circle(f32 cx, f32 cy, f32 r, Color4 col, int segments = 28);
    void hud_ring(f32 cx, f32 cy, f32 r, f32 thickness, Color4 col, int segments = 36);
    void hud_arc(f32 cx, f32 cy, f32 r, f32 thickness, f32 start_deg, f32 end_deg, Color4 col, int segments = 40);
    void hud_star(f32 cx, f32 cy, f32 r_outer, f32 r_inner, Color4 col);
    void hud_diamond(f32 cx, f32 cy, f32 r, Color4 col);
    // align: 0 = left, 1 = center, 2 = right. Draws soft outline shadow automatically.
    void hud_text(f32 x, f32 y, f32 scale, const std::string& text, Color4 col,
                  int align = 0, bool outline = true, f32 outline_width = 0);
    void hud_text(const ecs::TextRenderer& text, const ecs::Localization& translations);
    f32 hud_text_width(f32 scale, const std::string& text) const { return text.size() * 6.0f * scale; }
    void hud_flush();

    bool capture_png(const std::string& path, std::string* error) const;
    int width() const { return width_; }
    int height() const { return height_; }

    // ---- Runtime graphics quality settings (applied to real GPU passes) ----
    bool set_shadow_map_size(int size, std::string* error = nullptr);
    struct FrameStats {
        usize submitted = 0, visible = 0, near_casters = 0, far_casters = 0;
    };
    const FrameStats& frame_stats() const { return frame_stats_; }
    void set_local_shadows(bool enabled) { local_shadows_ = enabled; }
    int shadow_map_size() const { return shadow_size_; }
    bool set_msaa_samples(int samples);
    int msaa_samples() const { return msaa_samples_; }
    int requested_msaa_samples() const { return requested_msaa_samples_; }
    void set_shadow_pcf_samples(int n) { shadow_pcf_samples_ = std::max(1, std::min(16, n)); }
    int shadow_pcf_samples() const { return shadow_pcf_samples_; }
    void set_shadow_softness(f32 s) { shadow_softness_ = std::max(0.05f, s); }
    f32 shadow_softness() const { return shadow_softness_; }
    void set_anisotropy(f32 a);
    f32 anisotropy() const { return anisotropy_; }
    f32 max_anisotropy() const;
    f32 query_texture_anisotropy(unsigned tex) const;
    int query_texture_width(unsigned tex) const;
    int query_shadow_map_texture_size() const;
    int max_live_texture_width() const;
    void set_mipmaps_enabled(bool e) { mipmaps_enabled_ = e; }
    bool mipmaps_enabled() const { return mipmaps_enabled_; }
    void set_normal_maps_enabled(bool e) { normal_maps_enabled_ = e; }
    bool normal_maps_enabled() const { return normal_maps_enabled_; }
    void set_emissive_maps_enabled(bool e) { emissive_maps_enabled_ = e; }
    bool emissive_maps_enabled() const { return emissive_maps_enabled_; }
    void set_fxaa_enabled(bool e) { fxaa_enabled_ = e; }
    bool fxaa_enabled() const { return fxaa_enabled_; }
    void set_bloom_enabled(bool e) { bloom_enabled_ = e; }
    bool bloom_enabled() const { return bloom_enabled_; }
    void set_bloom_threshold(f32 t) { bloom_threshold_ = t; }
    f32 bloom_threshold() const { return bloom_threshold_; }
    void set_bloom_mips(int m) { bloom_mips_ = std::max(1, std::min(3, m)); }
    int bloom_mips() const { return bloom_mips_; }
    void set_vignette(f32 v) { vignette_ = v; }
    f32 vignette() const { return vignette_; }
    void set_chromatic_aberration(f32 c) { chroma_ = c; }
    f32 chromatic_aberration() const { return chroma_; }
    void set_water_enabled(bool e) { water_enabled_ = e; }
    bool water_enabled() const { return water_enabled_; }
    void set_volumetric_enabled(bool e) { volumetric_enabled_ = e; }
    bool volumetric_enabled() const { return volumetric_enabled_; }
    void set_particles_enabled(bool e) { particles_enabled_ = e; }
    bool particles_enabled() const { return particles_enabled_; }
    void set_max_lights(int n) { max_lights_ = std::max(0, std::min(32, n)); }
    int max_lights() const { return max_lights_; }
    void set_max_particles(int n) { max_particles_ = std::max(0, n); }
    int max_particles() const { return max_particles_; }
    void set_sky_clouds_enabled(bool e) { sky_clouds_ = e; }
    bool sky_clouds_enabled() const { return sky_clouds_; }

private:
    GpuGlContext* ctx_ = nullptr;
    int width_ = 1280, height_ = 720;
    int shadow_size_ = 2048;
    int msaa_samples_ = 0;
    int requested_msaa_samples_ = 0;

    // Runtime graphics quality state.
    int shadow_pcf_samples_ = 12;
    f32 shadow_softness_ = 2.2f;
    f32 anisotropy_ = 8.0f;
    bool mipmaps_enabled_ = true;
    bool normal_maps_enabled_ = true;
    bool emissive_maps_enabled_ = true;
    bool fxaa_enabled_ = true;
    bool bloom_enabled_ = true;
    f32 bloom_threshold_ = 1.05f;
    int bloom_mips_ = 3;
    f32 vignette_ = 0.55f;
    f32 chroma_ = 0.0f;
    bool water_enabled_ = true;
    bool volumetric_enabled_ = true;
    bool particles_enabled_ = true;
    int max_lights_ = 32;
    int max_particles_ = 4096;
    bool sky_clouds_ = true;
    std::vector<unsigned> owned_textures_;

    unsigned world_prog_ = 0, depth_prog_ = 0, sky_prog_ = 0, water_prog_ = 0;
    unsigned post_prog_ = 0, bright_prog_ = 0, blur_prog_ = 0, comp_prog_ = 0, fxaa_prog_ = 0;
    unsigned part_prog_ = 0, cone_prog_ = 0, hud_prog_ = 0;

    // Cached uniform locations.
    struct UniformMap {
        std::unordered_map<std::string, int> locs;
        unsigned prog = 0;
        int get(const char* name) {
            auto it = locs.find(name);
            if (it != locs.end()) return it->second;
            int l = g_gl.GetUniformLocation(prog, name);
            locs[name] = l;
            return l;
        }
    };
    UniformMap u_world_, u_depth_, u_sky_, u_water_, u_bright_, u_blur_, u_comp_, u_fxaa_, u_part_, u_cone_, u_hud_;

    // Uniform array locations cached in contiguous arrays.
    int loc_pt_pos_[32]{}, loc_pt_col_[32]{}, loc_spot_[32]{};

    // Shadow map.
    FrameStats frame_stats_;
    bool local_shadows_ = true;
    unsigned near_shadow_tex_ = 0;
    math::Mat4 near_light_vp_;
    unsigned shadow_fbo_ = 0, shadow_tex_ = 0;

    // HDR MSAA render target + resolved texture target.
    unsigned hdr_msaa_fbo_ = 0, hdr_msaa_color_ = 0, hdr_msaa_depth_ = 0;
    unsigned hdr_tex_fbo_ = 0, hdr_tex_ = 0, hdr_depth_tex_ = 0;
    // Bloom mip chain ping-pong (3 levels, half/quarter/eighth res).
    struct FboTex { unsigned fbo = 0, tex = 0; int w = 0, h = 0; };
    FboTex bloom_[3][2];
    // LDR post-tonemap buffer for FXAA input.
    FboTex ldr_;

    unsigned fullscreen_vao_ = 0;
    unsigned hud_vao_ = 0, hud_vbo_ = 0;
    std::vector<f32> hud_verts_;

    // Instanced particle buffers & textures.
    unsigned part_vao_ = 0, part_vbo_ = 0, part_inst_vbo_ = 0;
    unsigned soft_tex_ = 0, ring_tex_ = 0;
    std::vector<f32> part_alpha_buf_, part_add_buf_;

    unsigned white_tex_ = 0;

    std::vector<DrawItem> items_;
    std::vector<ParticleDraw> particles_;
    std::vector<PointLight> lights_;

    struct Batch {
        const GpuMesh* mesh = nullptr;
        std::vector<const DrawItem*> draws;
        std::vector<f32> instance_data;
    };
    std::vector<Batch> shadow_batches_;
    std::vector<Batch> opaque_batches_, trans_batches_, water_batches_, volumetric_batches_;

    bool make_fbo_color_tex(int w, int h, int internal_fmt, unsigned& fbo, unsigned& tex, bool depth_renderbuffer, std::string* error);
    void destroy_fbo(FboTex& f);
    void rebuild_targets();
    void prepare_batches(const math::Mat4& view_proj);
    void draw_batch_list(const std::vector<Batch>& list, unsigned prog, const math::Mat4* shadow_view = nullptr);
    void draw_fullscreen(unsigned prog);
    void draw_particles(const CameraView& cam);
    void draw_cones_and_markers(const CameraView& cam);
    void apply_world_uniforms(const CameraView& cam, const Environment& env, const math::Mat4& view_proj,
                              const math::Mat4& light_vp, bool volumetric_pass = false);
};

} // namespace gpu
} // namespace neon

#endif // _WIN32
