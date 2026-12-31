// NEON Engine - visual shader graph tests (C++ mirror).
//
// Mirrors the Rust shadergraph tests: a water-equivalent graph validates and
// compiles to native PBR fields, clamps bound extreme values, a wiring cycle
// is reported by validate() but still compiles to the graph defaults, and
// wrong formats / non-objects are rejected.
#include "catch_amalgamated.hpp"
#include "render/shader_graph.h"

#include <cmath>

using neon::json::Value;
using neon::render::compile_shader_graph;
using neon::render::compile_shader_graph_json;
using neon::render::Material;
using neon::render::ShaderGraphContext;
using neon::render::validate_shader_graph;

namespace {

const char* kWaterGraph = R"({
  "format": "neon.shadergraph.v1", "id": "water", "name": "Water",
  "pattern": "asphalt", "base_color": [0.02, 0.16, 0.30],
  "roughness": 0.15, "metallic": 0.0, "clearcoat": 0.9, "emissive": 0.0,
  "nodes": [
    {"id": "noise", "kind": "noise", "x": 0, "y": 0, "params": {"scale": 1.6, "offset": 0.0, "octaves": 3}},
    {"id": "deep", "kind": "color", "x": 0, "y": 80, "params": {"rgb": [0.015, 0.10, 0.22]}},
    {"id": "shallow", "kind": "color", "x": 0, "y": 160, "params": {"rgb": [0.10, 0.45, 0.55]}},
    {"id": "mix", "kind": "mix", "x": 240, "y": 80, "params": {"t": 0.5}},
    {"id": "wave", "kind": "wave", "x": 0, "y": 240, "params": {"scale": 1.2, "speed": 0.6}},
    {"id": "clamp", "kind": "clamp", "x": 240, "y": 240, "params": {"min": 0.04, "max": 0.40}},
    {"id": "out", "kind": "output", "x": 480, "y": 120, "params": {}}
  ],
  "edges": [
    {"from": "noise", "from_port": "value", "to": "mix", "to_port": "t"},
    {"from": "deep", "from_port": "rgb", "to": "mix", "to_port": "a"},
    {"from": "shallow", "from_port": "rgb", "to": "mix", "to_port": "b"},
    {"from": "wave", "from_port": "value", "to": "clamp", "to_port": "value"},
    {"from": "mix", "from_port": "value", "to": "out", "to_port": "base_color"},
    {"from": "clamp", "from_port": "value", "to": "out", "to_port": "roughness"}
  ]
})";

ShaderGraphContext point_at(float x, float z, float time = 0.0f) {
    ShaderGraphContext ctx;
    ctx.position = {x, 0.0f, z};
    ctx.time = time;
    return ctx;
}

bool has_issue(const std::vector<std::string>& issues, const std::string& needle) {
    for (const std::string& issue : issues) {
        if (issue.find(needle) != std::string::npos) return true;
    }
    return false;
}

bool has_error(const std::vector<std::string>& issues) {
    for (const std::string& issue : issues) {
        if (issue.rfind("error:", 0) == 0) return true;
    }
    return false;
}

} // namespace

TEST_CASE("shader graph water preset compiles to native PBR", "[shadergraph]") {
    const Value graph = neon::json::parse(kWaterGraph);
    REQUIRE(graph.is_object());
    const auto issues = validate_shader_graph(graph);
    REQUIRE_FALSE(has_error(issues));
    Material a;
    Material b;
    const ShaderGraphContext pa = point_at(0.3f, 0.7f);
    const ShaderGraphContext pb = point_at(3.1f, 2.2f);
    const bool oka = compile_shader_graph(graph, pa, a);
    const bool okb = compile_shader_graph(graph, pb, b);
    REQUIRE(oka);
    REQUIRE(okb);
    REQUIRE(a.roughness >= 0.04f);
    REQUIRE(a.roughness <= 0.40f);
    REQUIRE(b.roughness >= 0.04f);
    REQUIRE(b.roughness <= 0.40f);
    // The colour mix varies across the surface (noise-driven).
    const bool varies = std::fabs(a.albedo.x - b.albedo.x) > 0.001f ||
                        std::fabs(a.albedo.y - b.albedo.y) > 0.001f ||
                        std::fabs(a.albedo.z - b.albedo.z) > 0.001f;
    REQUIRE(varies);
    // Unwired metallic/emissive keep the graph defaults.
    REQUIRE(a.metallic == 0.0f);
    REQUIRE(a.emission.x == 0.0f);
}

TEST_CASE("shader graph compile clamps extreme values", "[shadergraph]") {
    const char* text = R"({
      "format": "neon.shadergraph.v1", "id": "hot", "name": "Hot",
      "base_color": [0.5, 0.5, 0.5], "roughness": 0.5,
      "nodes": [
        {"id": "big", "kind": "constant", "x": 0, "y": 0, "params": {"value": 1000000000.0}},
        {"id": "out", "kind": "output", "x": 240, "y": 0, "params": {}}
      ],
      "edges": [
        {"from": "big", "from_port": "value", "to": "out", "to_port": "roughness"},
        {"from": "big", "from_port": "value", "to": "out", "to_port": "emissive"}
      ]
    })";
    Material m;
    std::string error;
    const ShaderGraphContext ctx;
    const bool ok = compile_shader_graph_json(text, ctx, m, &error);
    REQUIRE(ok);
    REQUIRE(m.roughness == 1.0f);
    REQUIRE(m.emission.x == 64.0f);
}

TEST_CASE("shader graph cycle is reported but defaults still compile", "[shadergraph]") {
    const char* text = R"({
      "format": "neon.shadergraph.v1", "id": "loop", "name": "Loop",
      "base_color": [0.2, 0.3, 0.4], "roughness": 0.6,
      "nodes": [
        {"id": "a", "kind": "multiply", "x": 0, "y": 0, "params": {}},
        {"id": "b", "kind": "multiply", "x": 0, "y": 80, "params": {}},
        {"id": "out", "kind": "output", "x": 240, "y": 0, "params": {}}
      ],
      "edges": [
        {"from": "a", "from_port": "value", "to": "b", "to_port": "a"},
        {"from": "b", "from_port": "value", "to": "a", "to_port": "a"},
        {"from": "a", "from_port": "value", "to": "out", "to_port": "base_color"}
      ]
    })";
    const Value graph = neon::json::parse(text);
    const auto issues = validate_shader_graph(graph);
    REQUIRE(has_error(issues));
    REQUIRE(has_issue(issues, "cycle"));
    Material m;
    const ShaderGraphContext ctx;
    const bool ok = compile_shader_graph(graph, ctx, m);
    REQUIRE(ok);
    REQUIRE(m.albedo.x == 0.2f);
    REQUIRE(m.albedo.y == 0.3f);
    REQUIRE(m.albedo.z == 0.4f);
    REQUIRE(m.roughness == 0.6f);
}

TEST_CASE("shader graph validation flags missing nodes and no output", "[shadergraph]") {
    const char* text = R"({
      "format": "neon.shadergraph.v1", "id": "broken", "name": "Broken",
      "nodes": [{"id": "c", "kind": "constant", "x": 0, "y": 0, "params": {"value": 1.0}}],
      "edges": [{"from": "c", "from_port": "value", "to": "ghost", "to_port": "value"}]
    })";
    const Value graph = neon::json::parse(text);
    const auto issues = validate_shader_graph(graph);
    REQUIRE(has_issue(issues, "missing node"));
    REQUIRE(has_issue(issues, "no Output node"));
}

TEST_CASE("shader graph rejects wrong format and non-objects", "[shadergraph]") {
    Material m;
    std::string error;
    const ShaderGraphContext ctx;
    const bool wrong_format =
        compile_shader_graph_json(R"({"format":"other.v9","nodes":[]})", ctx, m, &error);
    REQUIRE_FALSE(wrong_format);
    REQUIRE_FALSE(error.empty());
    const bool array_doc = compile_shader_graph_json("[1,2,3]", ctx, m, &error);
    REQUIRE_FALSE(array_doc);
    const bool garbage = compile_shader_graph_json("not json", ctx, m, &error);
    REQUIRE_FALSE(garbage);
}
