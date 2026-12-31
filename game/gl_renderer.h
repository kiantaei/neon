// =============================================================================
// NEON: NIGHT RUN - OpenGL 3.3 GPU renderer + HUD
// =============================================================================
// Shadow-mapped PBR-ish lighting, procedural dusk sky + fog, batched city
// geometry, multi-submesh GLB model rendering, and an immediate-mode 2D HUD
// (speedometer, minimap, wanted stars, objective arrow, message overlay).
// =============================================================================
#pragma once

#include "game/gl_core.h"
#include "game/neon_game.h"
#include "render/glb_io.h"

#include <string>
#include <vector>

namespace neon {
namespace game {

struct GpuMesh {
    unsigned vao = 0, vbo = 0, ebo = 0;
    unsigned texture = 0;
    unsigned emissive_texture = 0;
    unsigned index_count = 0;
    render::Material material;
};

struct GpuModel {
    std::vector<GpuMesh> meshes;
    // Local pre-transform: T(offset) -> R_y(base_yaw) -> S(fit_scale) normalizes
    // arbitrary imported GLB units/pivots/axes so models sit on y=0 at target size.
    math::Vec3 offset{0.0f, 0.0f, 0.0f};
    float base_yaw = 0.0f;
    float fit_scale = 1.0f;
    void destroy(const GlContext& gl);
};

struct LoadedAssets {
    GpuModel interceptor;
    GpuModel runner;
    GpuModel truck;
    GpuModel toy_car;
    GpuModel duck;
    GpuModel helmet;
    GpuModel spin_box;
};

class GlRenderer {
public:
    bool initialize(GlContext& gl, int width, int height, std::string* error);
    void shutdown();
    void resize(int width, int height);

    bool load_assets(const GlContext& gl, const std::string& asset_dir,
                     LoadedAssets& assets, std::string* error);
    bool build_city(const GlContext& gl, const std::vector<Building>& buildings,
                    std::string* error);
    // Streamed city: ground/roads/lamps are baked once (build_city);
    // buildings/windows/accents live in separate meshes rebuilt only when
    // the game's stream revision changes (see Game::stream_stats).
    bool build_streamed_buildings(const GlContext& gl,
                                  const std::vector<Building>& buildings,
                                  u64 revision, std::string* error);
    // Rebuilds the streamed meshes iff `revision` differs from the last one
    // built. Returns true when a rebuild happened.
    bool refresh_streamed_city(const GlContext& gl, const Game& game,
                               std::string* error);
    u64 built_stream_revision() const { return built_stream_revision_; }

    void render(const GlContext& gl, const Game& game, const LoadedAssets& assets,
                const HudSnapshot& hud, float time_seconds);
    bool capture_png(const std::string& path, std::string* error) const;
    int width() const { return width_; }
    int height() const { return height_; }

private:
    int width_ = 1280;
    int height_ = 720;
    unsigned world_program_ = 0;
    unsigned depth_program_ = 0;
    unsigned sky_program_ = 0;
    unsigned hud_program_ = 0;
    unsigned shadow_fbo_ = 0;
    unsigned shadow_tex_ = 0;
    unsigned shadow_size_ = 4096;
    unsigned fullscreen_vao_ = 0;
    unsigned hud_vao_ = 0;
    unsigned hud_vbo_ = 0;
    GpuMesh city_lit_;
    GpuMesh city_emissive_;
    GpuMesh streamed_lit_;
    GpuMesh streamed_emissive_;
    u64 built_stream_revision_ = 0;
    GpuMesh marker_mesh_;
    std::vector<float> hud_vertices_;

    bool upload_mesh(const GlContext& gl, const render::Mesh& src,
                     const render::Material& mat, GpuMesh& out, std::string* error,
                     const render::GlbTexture* texture = nullptr,
                     const render::GlbTexture* emissive_tex = nullptr);
    void draw_mesh(const GlContext& gl, const GpuMesh& mesh) const;
    void draw_model(const GlContext& gl, const GpuModel& model) const;
    void destroy_mesh(const GlContext& gl, GpuMesh& mesh);
    void setup_uniforms(const GlContext& gl, const math::Mat4& model,
                        const math::Mat4& view, const math::Mat4& proj,
                        const math::Mat4& light_vp, const math::Vec3& cam_pos,
                        const GpuMesh& mesh, const math::Vec3& color_override,
                        const math::Vec3& emissive_override, bool use_override) const;
    void build_marker(const GlContext& gl);
    void draw_hud(const GlContext& gl, const Game& game, const HudSnapshot& hud);
    void hud_quad(float x0, float y0, float x1, float y1,
                  float r, float g, float b, float a);
    void hud_text(float x, float y, float scale, const std::string& text,
                  float r, float g, float b, float a = 1.0f);
    void hud_diamond(float cx, float cy, float size,
                     float r, float g, float b, float a);
    void hud_line(float x0, float y0, float x1, float y1, float w,
                  float r, float g, float b, float a);
};

} // namespace game
} // namespace neon
