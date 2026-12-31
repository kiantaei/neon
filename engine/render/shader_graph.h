// =============================================================================
// NEON Engine - visual shader graph evaluation (native C++ mirror).
//
// A shader graph (neon.shadergraph.v1 JSON, built in the IDE Shader Graphs
// pane) is a small node graph: constants, colours, time, noise, voronoi,
// waves, checkers, grids, ramps, mix/multiply/add/power/clamp/fresnel, and
// one Output node. This file compiles such a graph into the native PBR
// Material fields the CPU renderer and the Vulkan compute path already
// consume — no shader code, no web assets, and only a handful of cheap
// procedural evaluations per shaded point, so it stays light on integrated
// GPUs and low-spec laptops.
//
// The Rust model in crates/neon-core/src/shadergraph.rs implements the
// identical rules (same defaults, clamps and param fallbacks) for the IDE
// viewport and the exported game, which renders through neon_render.dll.
// This C++ mirror serves the engine CLI renderer and MCP tools.
// =============================================================================
#pragma once

#include "render/render_types.h"
#include "serialization/json.h"

#include <string>

namespace neon {
namespace render {

// Everything a graph node can read about the shaded point. `view_dir` is
// optional; fresnel falls back to ndv = 0.5 when it is not supplied.
struct ShaderGraphContext {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 normal{0.0f, 1.0f, 0.0f};
    math::Vec2 uv{0.0f, 0.0f};
    f32 time = 0.0f;
    bool has_view_dir = false;
    math::Vec3 view_dir{0.0f, 0.0f, 1.0f};
};

// Node kinds the graph editor can create (mirrors the Rust NODE_KINDS list).
bool shader_graph_node_kind_known(const std::string& kind);

// Structural validation, mirroring the Rust validate(): duplicate ids,
// unknown kinds, dangling edges, bad ports, wiring cycles, missing Output
// node and the node/edge caps. Returns "error: ..." / "warning: ..." lines.
std::vector<std::string> validate_shader_graph(const json::Value& graph);

// Evaluates `graph` (a neon.shadergraph.v1 JSON object) at one surface point
// into the graph's material defaults, overwritten by any wired Output
// sockets. Returns false only when the graph is not a JSON object; a broken
// or cyclic graph still yields the defaults (validate_shader_graph reports
// the problems). `pattern` / clearcoat are not part of the C++ Material, so
// only albedo, roughness, metallic and emission are produced here.
bool compile_shader_graph(const json::Value& graph, const ShaderGraphContext& ctx,
                          Material& out, std::string* error = nullptr);

// Same as above, but takes the graph as JSON text.
bool compile_shader_graph_json(const std::string& text, const ShaderGraphContext& ctx,
                               Material& out, std::string* error = nullptr);

} // namespace render
} // namespace neon
