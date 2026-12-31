// =============================================================================
// NEON Engine - visual shader graph evaluation (native C++ mirror).
// Implements exactly the rules of crates/neon-core/src/shadergraph.rs:
// same node ports, defaults, param fallbacks, colour promotion and clamps,
// so a graph compiles to the same material in the IDE, the exported game
// and the C++ engine renderer. See shader_graph.h.
// =============================================================================
#include "render/shader_graph.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace neon {
namespace render {
namespace {

constexpr size_t kMaxNodes = 128;
constexpr size_t kMaxEdges = 256;

struct Node {
    std::string id;
    std::string kind;
    json::Value params; // object (may be null)
};

struct Edge {
    std::string from;
    std::string from_port;
    std::string to;
    std::string to_port;
};

struct Graph {
    std::string id;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    math::Vec3 base_color{0.72f, 0.76f, 0.82f};
    f32 roughness = 0.42f;
    f32 metallic = 0.0f;
    f32 clearcoat = 0.0f;
    f32 emissive = 0.0f;
};

std::string str_field(const json::Value& v, const char* key) {
    return v[key].as_string("");
}

f32 num_field(const json::Value& v, const char* key, f32 fallback) {
    return static_cast<f32>(v[key].as_number(static_cast<double>(fallback)));
}

math::Vec3 vec3_field(const json::Value& v, const char* key, const math::Vec3& fallback) {
    const json::Value& a = v[key];
    if (!a.is_array() || a.size() != 3) return fallback;
    return math::Vec3(static_cast<f32>(a[0].as_number(fallback.x)),
                      static_cast<f32>(a[1].as_number(fallback.y)),
                      static_cast<f32>(a[2].as_number(fallback.z)));
}

const Node* find_node(const Graph& g, const std::string& id) {
    for (const Node& n : g.nodes) {
        if (n.id == id) return &n;
    }
    return nullptr;
}

void ports_for(const std::string& kind, std::vector<std::string>& inputs,
               std::vector<std::string>& outputs) {
    inputs.clear();
    outputs.clear();
    if (kind == "constant") {
        outputs = {"value"};
    } else if (kind == "color") {
        outputs = {"rgb"};
    } else if (kind == "time") {
        outputs = {"t"};
    } else if (kind == "noise") {
        inputs = {"scale", "offset"};
        outputs = {"value"};
    } else if (kind == "voronoi") {
        inputs = {"scale", "offset"};
        outputs = {"value", "edge"};
    } else if (kind == "wave") {
        inputs = {"scale", "speed"};
        outputs = {"value"};
    } else if (kind == "checker") {
        inputs = {"scale"};
        outputs = {"value"};
    } else if (kind == "grid") {
        inputs = {"scale", "width"};
        outputs = {"line", "cell"};
    } else if (kind == "ramp") {
        inputs = {"t", "a", "b"};
        outputs = {"rgb"};
    } else if (kind == "mix") {
        inputs = {"a", "b", "t"};
        outputs = {"value"};
    } else if (kind == "multiply" || kind == "add") {
        inputs = {"a", "b"};
        outputs = {"value"};
    } else if (kind == "power") {
        inputs = {"base", "exp"};
        outputs = {"value"};
    } else if (kind == "clamp") {
        inputs = {"value", "min", "max"};
        outputs = {"value"};
    } else if (kind == "fresnel") {
        inputs = {"power"};
        outputs = {"value"};
    } else if (kind == "output") {
        inputs = {"base_color", "roughness", "metallic", "clearcoat", "emissive"};
    }
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

f32 clampf(f32 v, f32 lo, f32 hi) { return std::max(lo, std::min(hi, v)); }

f32 hash2(i32 x, i32 y) {
    u32 h = static_cast<u32>(x) * 374761393u + static_cast<u32>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<f32>((h ^ (h >> 16)) & 0xFFFFFFu) / static_cast<f32>(0xFFFFFFu);
}

f32 value_noise(f32 x, f32 y) {
    const i32 xi = static_cast<i32>(std::floor(x));
    const i32 yi = static_cast<i32>(std::floor(y));
    const f32 xf = x - static_cast<f32>(xi);
    const f32 yf = y - static_cast<f32>(yi);
    const f32 u = xf * xf * (3.0f - 2.0f * xf);
    const f32 v = yf * yf * (3.0f - 2.0f * yf);
    const f32 a = hash2(xi, yi);
    const f32 b = hash2(xi + 1, yi);
    const f32 c = hash2(xi, yi + 1);
    const f32 d = hash2(xi + 1, yi + 1);
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}

f32 fbm(f32 x, f32 y, int octaves) {
    f32 sum = 0.0f;
    f32 amp = 0.5f;
    f32 fx = x;
    f32 fy = y;
    const int count = std::max(1, std::min(6, octaves));
    for (int i = 0; i < count; ++i) {
        sum += amp * value_noise(fx, fy);
        fx = fx * 2.03f + 11.7f;
        fy = fy * 2.01f - 7.3f;
        amp *= 0.5f;
    }
    return clampf(sum, 0.0f, 1.0f);
}

std::pair<f32, f32> voronoi(f32 x, f32 y) {
    const i32 xi = static_cast<i32>(std::floor(x));
    const i32 yi = static_cast<i32>(std::floor(y));
    f32 f1 = 8.0f;
    f32 f2 = 8.0f;
    for (i32 j = yi - 1; j <= yi + 1; ++j) {
        for (i32 i = xi - 1; i <= xi + 1; ++i) {
            const f32 px = static_cast<f32>(i) + hash2(i, j);
            const f32 py = static_cast<f32>(j) + hash2(i + 7, j + 13);
            const f32 dx = px - x;
            const f32 dy = py - y;
            const f32 d = std::sqrt(dx * dx + dy * dy);
            if (d < f1) {
                f2 = f1;
                f1 = d;
            } else if (d < f2) {
                f2 = d;
            }
        }
    }
    return {f1, f2};
}

std::pair<f32, f32> planar(const ShaderGraphContext& ctx) {
    const math::Vec3& p = ctx.position;
    const math::Vec3& n = ctx.normal;
    if (std::fabs(n.y) >= std::fabs(n.x) && std::fabs(n.y) >= std::fabs(n.z)) return {p.x, p.z};
    if (std::fabs(n.x) >= std::fabs(n.z)) return {p.z, p.y};
    return {p.x, p.y};
}

// A value flowing through the graph: scalar, colour, or position vector.
struct Value {
    enum class Type { Scalar, Color, Vec3 };
    Type type = Type::Scalar;
    f32 scalar = 0.0f;
    math::Vec3 vec{0.0f, 0.0f, 0.0f};

    static Value make_scalar(f32 v) {
        Value out;
        out.type = Type::Scalar;
        out.scalar = v;
        return out;
    }
    static Value make_color(const math::Vec3& c) {
        Value out;
        out.type = Type::Color;
        out.vec = c;
        return out;
    }
    bool is_colorish() const { return type != Type::Scalar; }
    f32 as_scalar() const {
        return type == Type::Scalar ? scalar : (vec.x + vec.y + vec.z) / 3.0f;
    }
    math::Vec3 as_color() const { return type == Type::Scalar ? math::Vec3(scalar, scalar, scalar) : vec; }
};

f32 param_f(const Node& node, const char* key, f32 fallback) {
    if (!node.params.is_object()) return fallback;
    return static_cast<f32>(node.params[key].as_number(static_cast<double>(fallback)));
}

math::Vec3 param_color(const Node& node, const char* key, const math::Vec3& fallback) {
    if (!node.params.is_object()) return fallback;
    return vec3_field(node.params, key, fallback);
}

bool param_value(const Node& node, const char* key, Value& out) {
    if (!node.params.is_object()) return false;
    const json::Value& v = node.params[key];
    if (v.is_number()) {
        out = Value::make_scalar(static_cast<f32>(v.as_number(0.0)));
        return true;
    }
    if (v.is_array() && v.size() == 3) {
        out = Value::make_color(vec3_field(node.params, key, math::Vec3(0, 0, 0)));
        return true;
    }
    return false;
}

Graph parse_graph(const json::Value& v) {
    Graph g;
    g.id = str_field(v, "id");
    if (g.id.empty()) g.id = "material";
    const json::Value& nodes = v["nodes"];
    if (nodes.is_array()) {
        for (size_t i = 0; i < nodes.size(); ++i) {
            const json::Value& nv = nodes[i];
            if (!nv.is_object()) continue;
            Node n;
            n.id = str_field(nv, "id");
            n.kind = str_field(nv, "kind");
            if (n.kind.empty()) n.kind = "constant";
            n.params = nv["params"];
            g.nodes.push_back(std::move(n));
        }
    }
    const json::Value& edges = v["edges"];
    if (edges.is_array()) {
        for (size_t i = 0; i < edges.size(); ++i) {
            const json::Value& ev = edges[i];
            if (!ev.is_object()) continue;
            Edge e;
            e.from = str_field(ev, "from");
            e.from_port = str_field(ev, "from_port");
            if (e.from_port.empty()) e.from_port = "value";
            e.to = str_field(ev, "to");
            e.to_port = str_field(ev, "to_port");
            g.edges.push_back(std::move(e));
        }
    }
    g.base_color = vec3_field(v, "base_color", math::Vec3(0.72f, 0.76f, 0.82f));
    g.roughness = num_field(v, "roughness", 0.42f);
    g.metallic = num_field(v, "metallic", 0.0f);
    g.clearcoat = num_field(v, "clearcoat", 0.0f);
    g.emissive = num_field(v, "emissive", 0.0f);
    return g;
}

class Evaluator {
public:
    Evaluator(const Graph& graph, const ShaderGraphContext& ctx) : g_(graph), ctx_(ctx) {}

    bool eval_port(const std::string& node_id, const std::string& port, Value& out) {
        const auto key = std::make_pair(node_id, port);
        const auto memo_it = memo_.find(key);
        if (memo_it != memo_.end()) {
            out = memo_it->second;
            return true;
        }
        if (std::find(visiting_.begin(), visiting_.end(), key) != visiting_.end()) {
            return false; // cycle: treated as unwired, validate() reports it
        }
        const Node* node = find_node(g_, node_id);
        if (node == nullptr) return false;
        visiting_.push_back(key);
        const bool ok = eval_node(*node, port, out);
        visiting_.pop_back();
        if (ok) memo_[key] = out;
        return ok;
    }

private:
    bool input(const Node& node, const std::string& port, Value& out) {
        for (const Edge& e : g_.edges) {
            if (e.to == node.id && e.to_port == port) {
                return eval_port(e.from, e.from_port, out);
            }
        }
        return false;
    }

    f32 scalar_input(const Node& node, const std::string& port, const char* fallback_param,
                     f32 fallback) {
        Value v;
        if (input(node, port, v)) return v.as_scalar();
        return param_f(node, fallback_param, fallback);
    }

    bool eval_node(const Node& node, const std::string& port, Value& out) {
        const auto [u, v] = planar(ctx_);
        const std::string& kind = node.kind;
        if (kind == "constant") {
            out = Value::make_scalar(param_f(node, "value", 0.0f));
            return true;
        }
        if (kind == "color") {
            out = Value::make_color(param_color(node, "rgb", math::Vec3(1, 1, 1)));
            return true;
        }
        if (kind == "time") {
            out = Value::make_scalar(std::max(0.0f, ctx_.time));
            return true;
        }
        if (kind == "noise") {
            const f32 scale = std::max(0.0f, scalar_input(node, "scale", "scale", 1.0f));
            const f32 offset = scalar_input(node, "offset", "offset", 0.0f);
            const int octaves = static_cast<int>(param_f(node, "octaves", 3.0f));
            out = Value::make_scalar(fbm(u * scale + offset, v * scale - offset, octaves));
            return true;
        }
        if (kind == "voronoi") {
            const f32 scale = std::max(0.05f, scalar_input(node, "scale", "scale", 2.0f));
            const f32 offset = scalar_input(node, "offset", "offset", 0.0f);
            const auto [f1, f2] = voronoi(u * scale + offset, v * scale - offset);
            out = Value::make_scalar(port == "edge" ? clampf(f2 - f1, 0.0f, 1.0f) : clampf(f1, 0.0f, 1.0f));
            return true;
        }
        if (kind == "wave") {
            const f32 scale = scalar_input(node, "scale", "scale", 1.0f);
            const f32 speed = scalar_input(node, "speed", "speed", 0.5f);
            const f32 phase = u * scale + v * scale * 0.35f + std::max(0.0f, ctx_.time) * speed;
            out = Value::make_scalar(0.5f + 0.5f * std::sin(phase));
            return true;
        }
        if (kind == "checker") {
            const f32 scale = std::max(0.01f, scalar_input(node, "scale", "scale", 1.0f));
            const auto cells = static_cast<int64_t>(std::floor(u * scale)) +
                               static_cast<int64_t>(std::floor(v * scale));
            const bool on = ((cells % 2) + 2) % 2 == 0;
            out = Value::make_scalar(on ? 1.0f : 0.0f);
            return true;
        }
        if (kind == "grid") {
            const f32 scale = std::max(0.01f, scalar_input(node, "scale", "scale", 1.0f));
            const f32 width = clampf(scalar_input(node, "width", "width", 0.06f), 0.001f, 0.5f);
            const f32 fu = u * scale - std::floor(u * scale);
            const f32 fv = v * scale - std::floor(v * scale);
            const f32 edge = std::min(std::min(fu, 1.0f - fu), std::min(fv, 1.0f - fv));
            if (port == "cell") {
                out = Value::make_scalar(hash2(static_cast<i32>(std::floor(u * scale)),
                                              static_cast<i32>(std::floor(v * scale))));
            } else {
                out = Value::make_scalar(edge < width ? 1.0f : 0.0f);
            }
            return true;
        }
        if (kind == "ramp") {
            const f32 t = clampf(scalar_input(node, "t", "t", 0.0f), 0.0f, 1.0f);
            Value av;
            const math::Vec3 a = input(node, "a", av) ? av.as_color()
                                                      : param_color(node, "a", math::Vec3(0, 0, 0));
            Value bv;
            const math::Vec3 b = input(node, "b", bv) ? bv.as_color()
                                                      : param_color(node, "b", math::Vec3(1, 1, 1));
            out = Value::make_color(a + (b - a) * t);
            return true;
        }
        if (kind == "mix" || kind == "multiply" || kind == "add") {
            Value a;
            Value b;
            const bool has_a = input(node, "a", a) || param_value(node, "a", a);
            const bool has_b = input(node, "b", b) || param_value(node, "b", b);
            if (!has_a && !has_b) return false;
            if (!has_a || !has_b) {
                out = has_a ? a : b;
                return true;
            }
            if (kind == "mix") {
                const f32 t = clampf(scalar_input(node, "t", "t", 0.5f), 0.0f, 1.0f);
                if (a.is_colorish() || b.is_colorish()) {
                    out = Value::make_color(a.as_color() + (b.as_color() - a.as_color()) * t);
                } else {
                    out = Value::make_scalar(a.as_scalar() + (b.as_scalar() - a.as_scalar()) * t);
                }
                return true;
            }
            if (a.is_colorish() || b.is_colorish()) {
                const math::Vec3 ca = a.as_color();
                const math::Vec3 cb = b.as_color();
                out = Value::make_color(kind == "multiply" ? ca * cb : ca + cb);
            } else {
                out = Value::make_scalar(kind == "multiply" ? a.as_scalar() * b.as_scalar()
                                                            : a.as_scalar() + b.as_scalar());
            }
            return true;
        }
        if (kind == "power") {
            const f32 base = scalar_input(node, "base", "base", 0.0f);
            const f32 exp = clampf(scalar_input(node, "exp", "exp", 2.0f), 0.0f, 16.0f);
            out = Value::make_scalar(std::pow(std::max(0.0f, base), exp));
            return true;
        }
        if (kind == "clamp") {
            const f32 value = scalar_input(node, "value", "value", 0.0f);
            const f32 lo = scalar_input(node, "min", "min", 0.0f);
            const f32 hi = scalar_input(node, "max", "max", 1.0f);
            out = Value::make_scalar(clampf(value, std::min(lo, hi), std::max(lo, hi)));
            return true;
        }
        if (kind == "fresnel") {
            const f32 power = std::max(0.1f, scalar_input(node, "power", "power", 3.0f));
            f32 ndv = 0.5f;
            if (ctx_.has_view_dir) {
                const f32 nl = std::max(1e-6f, ctx_.normal.length());
                const f32 vl = std::max(1e-6f, ctx_.view_dir.length());
                ndv = clampf(math::dot(ctx_.normal, ctx_.view_dir) / (nl * vl), 0.0f, 1.0f);
            }
            out = Value::make_scalar(std::pow(1.0f - ndv, power));
            return true;
        }
        if (kind == "output") {
            return input(node, port, out);
        }
        return false;
    }

    const Graph& g_;
    const ShaderGraphContext& ctx_;
    std::map<std::pair<std::string, std::string>, Value> memo_;
    std::vector<std::pair<std::string, std::string>> visiting_;
};

} // namespace

bool shader_graph_node_kind_known(const std::string& kind) {
    static const char* kinds[] = {"constant", "color",   "time",   "noise",   "voronoi", "wave",
                                  "checker",  "grid",    "ramp",   "mix",     "multiply", "add",
                                  "power",    "clamp",   "fresnel", "output"};
    return std::find(std::begin(kinds), std::end(kinds), kind) != std::end(kinds);
}

std::vector<std::string> validate_shader_graph(const json::Value& graph_json) {
    std::vector<std::string> issues;
    if (!graph_json.is_object()) {
        issues.push_back("error: shader graph is not a JSON object");
        return issues;
    }
    const Graph g = parse_graph(graph_json);
    if (g.nodes.size() > kMaxNodes) {
        issues.push_back("error: graph has " + std::to_string(g.nodes.size()) +
                         " nodes (max " + std::to_string(kMaxNodes) + ")");
    }
    if (g.edges.size() > kMaxEdges) {
        issues.push_back("error: graph has " + std::to_string(g.edges.size()) +
                         " edges (max " + std::to_string(kMaxEdges) + ")");
    }
    std::set<std::string> ids;
    bool has_output = false;
    for (const Node& n : g.nodes) {
        if (n.id.empty()) {
            issues.push_back("error: node without an id");
            continue;
        }
        if (!ids.insert(n.id).second) {
            issues.push_back("error: duplicate node id '" + n.id + "'");
        }
        if (!shader_graph_node_kind_known(n.kind)) {
            issues.push_back("error: node '" + n.id + "' has unknown kind '" + n.kind + "'");
        }
        if (n.kind == "output") has_output = true;
    }
    if (!has_output) issues.push_back("error: graph has no Output node");
    for (const Edge& e : g.edges) {
        const Node* from = find_node(g, e.from);
        const Node* to = find_node(g, e.to);
        if (from == nullptr || to == nullptr) {
            issues.push_back("error: edge '" + e.from + "' -> '" + e.to +
                             "' references a missing node");
            continue;
        }
        std::vector<std::string> ins;
        std::vector<std::string> outs;
        ports_for(from->kind, ins, outs);
        if (!contains(outs, e.from_port)) {
            issues.push_back("error: '" + e.from + "' has no output port '" + e.from_port + "'");
        }
        ports_for(to->kind, ins, outs);
        if (!contains(ins, e.to_port)) {
            issues.push_back("error: '" + e.to + "' has no input port '" + e.to_port + "'");
        }
    }
    // Kahn topological removal over from->to dependencies (cycle check).
    std::map<std::string, size_t> indeg;
    std::map<std::string, std::vector<std::string>> adj;
    for (const Node& n : g.nodes) {
        if (!n.id.empty()) indeg[n.id] = 0;
    }
    for (const Edge& e : g.edges) {
        if (indeg.count(e.to) != 0 && indeg.count(e.from) != 0) {
            indeg[e.to] += 1;
            adj[e.from].push_back(e.to);
        }
    }
    std::vector<std::string> queue;
    for (const auto& item : indeg) {
        if (item.second == 0) queue.push_back(item.first);
    }
    size_t removed = 0;
    while (!queue.empty()) {
        const std::string id = queue.back();
        queue.pop_back();
        removed += 1;
        for (const std::string& next : adj[id]) {
            if (--indeg[next] == 0) queue.push_back(next);
        }
    }
    if (removed < indeg.size()) {
        for (const auto& item : indeg) {
            if (item.second > 0) {
                issues.push_back("error: wiring cycle through node '" + item.first + "'");
                break;
            }
        }
    }
    return issues;
}

bool compile_shader_graph(const json::Value& graph_json, const ShaderGraphContext& ctx,
                          Material& out, std::string* error) {
    if (!graph_json.is_object()) {
        if (error != nullptr) *error = "shader graph is not a JSON object";
        return false;
    }
    const std::string format = graph_json["format"].as_string("");
    if (!format.empty() && format != "neon.shadergraph.v1") {
        if (error != nullptr) *error = "unsupported shader graph format '" + format + "'";
        return false;
    }
    const Graph g = parse_graph(graph_json);
    out.albedo = g.base_color;
    out.roughness = clampf(g.roughness, 0.02f, 1.0f);
    out.metallic = clampf(g.metallic, 0.0f, 1.0f);
    out.emission = math::Vec3(clampf(g.emissive, 0.0f, 64.0f), clampf(g.emissive, 0.0f, 64.0f),
                              clampf(g.emissive, 0.0f, 64.0f));
    const Node* output = nullptr;
    for (const Node& n : g.nodes) {
        if (n.kind == "output") {
            output = &n;
            break;
        }
    }
    if (output == nullptr) return true;
    Evaluator evaluator(g, ctx);
    static const char* sockets[] = {"base_color", "roughness", "metallic", "clearcoat", "emissive"};
    for (const char* socket : sockets) {
        Value v;
        if (!evaluator.eval_port(output->id, socket, v)) continue;
        const std::string name = socket;
        if (name == "base_color") {
            const math::Vec3 c = v.as_color();
            out.albedo = math::Vec3(clampf(c.x, 0.0f, 64.0f), clampf(c.y, 0.0f, 64.0f),
                                    clampf(c.z, 0.0f, 64.0f));
        } else if (name == "roughness") {
            out.roughness = clampf(v.as_scalar(), 0.02f, 1.0f);
        } else if (name == "metallic") {
            out.metallic = clampf(v.as_scalar(), 0.0f, 1.0f);
        } else if (name == "emissive") {
            const f32 e = clampf(v.as_scalar(), 0.0f, 64.0f);
            out.emission = math::Vec3(e, e, e);
        }
        // "clearcoat" has no field in the C++ Material (the Vulkan packing
        // carries roughness/metallic/emission); it is evaluated for parity
        // and reported by validate()/the Rust compile.
    }
    return true;
}

bool compile_shader_graph_json(const std::string& text, const ShaderGraphContext& ctx,
                               Material& out, std::string* error) {
    std::string parse_error;
    const json::Value graph = json::parse(text, &parse_error);
    if (!graph.is_object()) {
        if (error != nullptr) {
            *error = parse_error.empty() ? "shader graph is not a JSON object" : parse_error;
        }
        return false;
    }
    return compile_shader_graph(graph, ctx, out, error);
}

} // namespace render
} // namespace neon
