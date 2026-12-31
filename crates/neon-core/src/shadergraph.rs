//! Visual shader graph model (`neon.shadergraph.v1`).
//!
//! A graph is a list of nodes (inputs, math, noise, ramps, output) wired by
//! edges. [`ShaderGraph::compile`] evaluates the graph into the native PBR
//! material the engine already understands — base colour, roughness,
//! metallic, clearcoat, emissive strength and a built-in surface pattern —
//! so the same compiled material renders in the IDE viewport, the C++
//! engine, the Vulkan path and the exported game with zero shader code and
//! zero extra per-pixel cost beyond a handful of cheap procedural nodes.
//!
//! The graph itself is plain JSON (`logic/shaders/<id>.shadergraph.json` in
//! a project) and ships with the game; the exported game compiles it at
//! load time with the same rules implemented here and in
//! `engine/render/shader_graph.cpp`.
use crate::render::{Material, SurfacePattern};
use crate::Json;
use std::collections::HashMap;

/// Hard caps that keep a hostile or broken graph cheap to evaluate.
pub const MAX_NODES: usize = 128;
pub const MAX_EDGES: usize = 256;

/// Every node kind the graph editor can create.
pub const NODE_KINDS: &[&str] = &[
    "constant", "color", "time", "noise", "voronoi", "wave", "checker", "grid",
    "ramp", "mix", "multiply", "add", "power", "clamp", "fresnel", "output",
];

/// Ports each node kind exposes. `color`/`scalar`/`vector` are the value
/// types that flow along edges; `output` exposes the material sockets.
pub fn node_ports(kind: &str) -> (&'static [&'static str], &'static [&'static str]) {
    match kind {
        "constant" => (&[], &["value"]),
        "color" => (&[], &["rgb"]),
        "time" => (&[], &["t"]),
        "noise" => (&["scale", "offset"], &["value"]),
        "voronoi" => (&["scale", "offset"], &["value", "edge"]),
        "wave" => (&["scale", "speed"], &["value"]),
        "checker" => (&["scale"], &["value"]),
        "grid" => (&["scale", "width"], &["line", "cell"]),
        "ramp" => (&["t", "a", "b"], &["rgb"]),
        "mix" => (&["a", "b", "t"], &["value"]),
        "multiply" => (&["a", "b"], &["value"]),
        "add" => (&["a", "b"], &["value"]),
        "power" => (&["base", "exp"], &["value"]),
        "clamp" => (&["value", "min", "max"], &["value"]),
        "fresnel" => (&["power"], &["value"]),
        "output" => (
            &["base_color", "roughness", "metallic", "clearcoat", "emissive"],
            &[],
        ),
        _ => (&[], &[]),
    }
}

#[derive(Debug, Clone)]
pub struct ShaderNode {
    pub id: String,
    pub kind: String,
    pub x: f32,
    pub y: f32,
    /// Editable parameters (numbers or [r,g,b] arrays), keyed by name.
    pub params: HashMap<String, Json>,
}

#[derive(Debug, Clone)]
pub struct ShaderEdge {
    pub from: String,
    pub from_port: String,
    pub to: String,
    pub to_port: String,
}

#[derive(Debug, Clone, Default)]
pub struct ShaderGraph {
    pub id: String,
    pub name: String,
    pub nodes: Vec<ShaderNode>,
    pub edges: Vec<ShaderEdge>,
    /// Built-in surface pattern the compiled material keeps (micro-detail
    /// that a graph cannot express per-pixel without costing GPU time).
    pub pattern: String,
    /// Flat material defaults used for any output socket left unwired.
    pub base_color: [f32; 3],
    pub roughness: f32,
    pub metallic: f32,
    pub clearcoat: f32,
    pub emissive: f32,
}

fn s(v: &Json, k: &str) -> String {
    v.get(k).and_then(Json::as_str).unwrap_or("").to_string()
}
fn arr(v: &Json, k: &str) -> Vec<Json> {
    v.get(k).and_then(Json::as_array).map(|a| a.to_vec()).unwrap_or_default()
}
fn num(v: &Json, k: &str, d: f64) -> f64 {
    v.get(k).and_then(Json::as_f64).unwrap_or(d)
}
fn vec3(v: &Json, k: &str, d: [f32; 3]) -> [f32; 3] {
    v.get(k)
        .and_then(Json::as_vec_n::<3>)
        .map(|a| [a[0], a[1], a[2]])
        .unwrap_or(d)
}
fn jvec3(c: [f32; 3]) -> Json {
    Json::Array(vec![
        Json::number(c[0] as f64),
        Json::number(c[1] as f64),
        Json::number(c[2] as f64),
    ])
}

/// A value flowing through the graph: scalar, colour, or position vector.
#[derive(Clone, Copy, Debug, PartialEq)]
enum Value {
    Scalar(f32),
    Color([f32; 3]),
    Vec3([f32; 3]),
}

impl Value {
    fn as_scalar(self) -> f32 {
        match self {
            Value::Scalar(v) => v,
            Value::Color(c) => (c[0] + c[1] + c[2]) / 3.0,
            Value::Vec3(v) => (v[0] + v[1] + v[2]) / 3.0,
        }
    }
    fn as_color(self) -> [f32; 3] {
        match self {
            Value::Scalar(v) => [v, v, v],
            Value::Color(c) => c,
            Value::Vec3(v) => v,
        }
    }
    fn as_vec3(self) -> [f32; 3] {
        match self {
            Value::Scalar(v) => [v, v, v],
            Value::Color(c) => c,
            Value::Vec3(v) => v,
        }
    }
}

/// Everything a node can read about the shaded point. `time` advances with
/// the game clock; `fresnel` is view-dependent and only meaningful when the
/// caller supplies a view direction (the editor preview does).
#[derive(Clone, Copy, Debug)]
pub struct EvalContext {
    pub position: [f32; 3],
    pub normal: [f32; 3],
    pub uv: [f32; 2],
    pub time: f32,
    pub view_dir: Option<[f32; 3]>,
}

impl Default for EvalContext {
    fn default() -> Self {
        Self {
            position: [0.0, 0.0, 0.0],
            normal: [0.0, 1.0, 0.0],
            uv: [0.0, 0.0],
            time: 0.0,
            view_dir: None,
        }
    }
}

fn hash2(x: i32, y: i32) -> f32 {
    let mut h = (x as u32).wrapping_mul(374761393).wrapping_add((y as u32).wrapping_mul(668265263));
    h = (h ^ (h >> 13)).wrapping_mul(1274126177);
    ((h ^ (h >> 16)) as f32) / u32::MAX as f32
}

fn value_noise(x: f32, y: f32) -> f32 {
    let xi = x.floor() as i32;
    let yi = y.floor() as i32;
    let xf = x - xi as f32;
    let yf = y - yi as f32;
    let u = xf * xf * (3.0 - 2.0 * xf);
    let v = yf * yf * (3.0 - 2.0 * yf);
    let a = hash2(xi, yi);
    let b = hash2(xi + 1, yi);
    let c = hash2(xi, yi + 1);
    let d = hash2(xi + 1, yi + 1);
    a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v
}

fn fbm(x: f32, y: f32, octaves: usize) -> f32 {
    let mut sum = 0.0f32;
    let mut amp = 0.5f32;
    let mut fx = x;
    let mut fy = y;
    for _ in 0..octaves.max(1).min(6) {
        sum += amp * value_noise(fx, fy);
        fx = fx * 2.03 + 11.7;
        fy = fy * 2.01 - 7.3;
        amp *= 0.5;
    }
    sum.clamp(0.0, 1.0)
}

/// The planar coordinates procedural nodes sample: world XZ for up-facing
/// surfaces, otherwise the dominant plane. This matches the engine's
/// world-space surface patterns, so graph materials look identical in the
/// IDE preview and in the exported game.
fn planar(ctx: &EvalContext) -> (f32, f32) {
    let [x, y, z] = ctx.position;
    let n = ctx.normal;
    if n[1].abs() >= n[0].abs() && n[1].abs() >= n[2].abs() {
        (x, z)
    } else if n[0].abs() >= n[2].abs() {
        (z, y)
    } else {
        (x, y)
    }
}

impl ShaderNode {
    pub fn to_json(&self) -> Json {
        let mut params = Json::object();
        let mut keys: Vec<&String> = self.params.keys().collect();
        keys.sort();
        for k in keys {
            params.set(k, self.params[k].clone());
        }
        Json::obj([
            ("id", self.id.clone().into()),
            ("kind", self.kind.clone().into()),
            ("x", Json::number(self.x as f64)),
            ("y", Json::number(self.y as f64)),
            ("params", params),
        ])
    }

    pub fn from_json(v: &Json) -> Self {
        let mut params = HashMap::new();
        if let Some(obj) = v.get("params").and_then(Json::as_object) {
            for (k, val) in obj {
                params.insert(k.clone(), val.clone());
            }
        }
        Self {
            id: s(v, "id"),
            kind: {
                let k = s(v, "kind");
                if k.is_empty() { "constant".into() } else { k }
            },
            x: num(v, "x", 0.0) as f32,
            y: num(v, "y", 0.0) as f32,
            params,
        }
    }

    fn param_f(&self, key: &str, d: f32) -> f32 {
        self.params.get(key).and_then(Json::as_f32).unwrap_or(d)
    }
    fn param_color(&self, key: &str, d: [f32; 3]) -> [f32; 3] {
        self.params
            .get(key)
            .and_then(Json::as_vec_n::<3>)
            .map(|a| [a[0], a[1], a[2]])
            .unwrap_or(d)
    }
    fn param_value(&self, key: &str) -> Option<Value> {
        let v = self.params.get(key)?;
        if let Some(n) = v.as_f32() {
            Some(Value::Scalar(n))
        } else if let Some(c) = v.as_vec_n::<3>() {
            Some(Value::Color([c[0], c[1], c[2]]))
        } else {
            None
        }
    }
}

impl ShaderGraph {
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("format", "neon.shadergraph.v1".into()),
            ("id", self.id.clone().into()),
            ("name", self.name.clone().into()),
            (
                "nodes",
                Json::Array(self.nodes.iter().map(ShaderNode::to_json).collect()),
            ),
            (
                "edges",
                Json::Array(
                    self.edges
                        .iter()
                        .map(|e| {
                            Json::obj([
                                ("from", e.from.clone().into()),
                                ("from_port", e.from_port.clone().into()),
                                ("to", e.to.clone().into()),
                                ("to_port", e.to_port.clone().into()),
                            ])
                        })
                        .collect(),
                ),
            ),
            ("pattern", self.pattern.clone().into()),
            ("base_color", jvec3(self.base_color)),
            ("roughness", Json::number(self.roughness as f64)),
            ("metallic", Json::number(self.metallic as f64)),
            ("clearcoat", Json::number(self.clearcoat as f64)),
            ("emissive", Json::number(self.emissive as f64)),
        ])
    }

    pub fn from_json(v: &Json) -> Result<Self, String> {
        if !v.is_null() {
            let format = s(v, "format");
            if !format.is_empty() && format != "neon.shadergraph.v1" {
                return Err(format!("unsupported shader graph format '{format}'"));
            }
        }
        let mut g = Self {
            id: {
                let id = s(v, "id");
                if id.is_empty() { "material".into() } else { id }
            },
            name: s(v, "name"),
            nodes: arr(v, "nodes").iter().map(ShaderNode::from_json).collect(),
            edges: arr(v, "edges")
                .iter()
                .map(|e| ShaderEdge {
                    from: s(e, "from"),
                    from_port: {
                        let p = s(e, "from_port");
                        if p.is_empty() { "value".into() } else { p }
                    },
                    to: s(e, "to"),
                    to_port: s(e, "to_port"),
                })
                .collect(),
            pattern: {
                let p = s(v, "pattern");
                if p.is_empty() { "solid".into() } else { p }
            },
            base_color: vec3(v, "base_color", [0.72, 0.76, 0.82]),
            roughness: num(v, "roughness", 0.42) as f32,
            metallic: num(v, "metallic", 0.0) as f32,
            clearcoat: num(v, "clearcoat", 0.0) as f32,
            emissive: num(v, "emissive", 0.0) as f32,
        };
        if g.name.is_empty() {
            g.name = g.id.clone();
        }
        Ok(g)
    }

    /// Structural problems: duplicate ids, unknown kinds, dangling or
    /// type-mismatched edges, cycles, and graphs with no output node.
    pub fn validate(&self) -> Vec<String> {
        let mut issues = Vec::new();
        if self.nodes.len() > MAX_NODES {
            issues.push(format!("error: graph has {} nodes (max {MAX_NODES})", self.nodes.len()));
        }
        if self.edges.len() > MAX_EDGES {
            issues.push(format!("error: graph has {} edges (max {MAX_EDGES})", self.edges.len()));
        }
        let mut by_id: HashMap<&str, &ShaderNode> = HashMap::new();
        for n in &self.nodes {
            if n.id.is_empty() {
                issues.push("error: node without an id".into());
                continue;
            }
            if by_id.insert(n.id.as_str(), n).is_some() {
                issues.push(format!("error: duplicate node id '{}'", n.id));
            }
            if !NODE_KINDS.contains(&n.kind.as_str()) {
                issues.push(format!("error: node '{}' has unknown kind '{}'", n.id, n.kind));
            }
        }
        if !self.nodes.iter().any(|n| n.kind == "output") {
            issues.push("error: graph has no Output node".into());
        }
        for e in &self.edges {
            match (by_id.get(e.from.as_str()), by_id.get(e.to.as_str())) {
                (Some(from), Some(to)) => {
                    let (_, outs) = node_ports(&from.kind);
                    let (ins, _) = node_ports(&to.kind);
                    if !outs.contains(&e.from_port.as_str()) {
                        issues.push(format!(
                            "error: '{}' has no output port '{}'",
                            e.from, e.from_port
                        ));
                    }
                    if !ins.contains(&e.to_port.as_str()) {
                        issues.push(format!(
                            "error: '{}' has no input port '{}'",
                            e.to, e.to_port
                        ));
                    }
                }
                _ => issues.push(format!(
                    "error: edge '{}' -> '{}' references a missing node",
                    e.from, e.to
                )),
            }
        }
        if let Some(cycle) = self.find_cycle() {
            issues.push(format!("error: wiring cycle through node '{cycle}'"));
        }
        issues
    }

    pub fn has_errors(&self) -> bool {
        self.validate().iter().any(|i| i.starts_with("error:"))
    }

    fn find_cycle(&self) -> Option<String> {
        // Kahn topological removal over from->to dependencies.
        let mut indeg: HashMap<&str, usize> = HashMap::new();
        for n in &self.nodes {
            indeg.insert(n.id.as_str(), 0);
        }
        let mut adj: HashMap<&str, Vec<&str>> = HashMap::new();
        for e in &self.edges {
            if indeg.contains_key(e.to.as_str()) && indeg.contains_key(e.from.as_str()) {
                *indeg.get_mut(e.to.as_str()).unwrap() += 1;
                adj.entry(e.from.as_str()).or_default().push(e.to.as_str());
            }
        }
        let mut queue: Vec<&str> = indeg
            .iter()
            .filter(|(_, d)| **d == 0)
            .map(|(k, _)| *k)
            .collect();
        let mut removed = 0usize;
        while let Some(id) = queue.pop() {
            removed += 1;
            if let Some(next) = adj.get(id) {
                for m in next {
                    let d = indeg.get_mut(m).unwrap();
                    *d -= 1;
                    if *d == 0 {
                        queue.push(m);
                    }
                }
            }
        }
        if removed < indeg.len() {
            indeg.iter()
                .find(|(_, d)| **d > 0)
                .map(|(k, _)| k.to_string())
        } else {
            None
        }
    }

    /// Evaluates the graph at one surface point and returns the native PBR
    /// material. Unwired output sockets fall back to the graph defaults;
    /// a missing or broken output node yields the defaults unchanged.
    pub fn compile(&self, ctx: &EvalContext) -> Material {
        let mut material = Material {
            color: self.base_color,
            roughness: self.roughness.clamp(0.02, 1.0),
            metallic: self.metallic.clamp(0.0, 1.0),
            emissive: self.emissive.clamp(0.0, 64.0),
            clearcoat: self.clearcoat.clamp(0.0, 1.0),
            pattern: SurfacePattern::parse(&self.pattern).unwrap_or(SurfacePattern::Solid),
            texture: None,
            shader_graph: None,
        };
        let Some(out) = self.nodes.iter().find(|n| n.kind == "output") else {
            return material;
        };
        let mut memo: HashMap<(String, String), Value> = HashMap::new();
        let mut visiting: Vec<(String, String)> = Vec::new();
        for socket in ["base_color", "roughness", "metallic", "clearcoat", "emissive"] {
            if let Some(v) = self.eval_port(&out.id, socket, ctx, &mut memo, &mut visiting) {
                match socket {
                    "base_color" => material.color = v.as_color().map(|c| c.clamp(0.0, 64.0)),
                    "roughness" => material.roughness = v.as_scalar().clamp(0.02, 1.0),
                    "metallic" => material.metallic = v.as_scalar().clamp(0.0, 1.0),
                    "clearcoat" => material.clearcoat = v.as_scalar().clamp(0.0, 1.0),
                    "emissive" => material.emissive = v.as_scalar().clamp(0.0, 64.0),
                    _ => {}
                }
            }
        }
        material
    }

    /// The compiled material as JSON (for previews and export reports).
    pub fn compiled_json(&self, ctx: &EvalContext) -> Json {
        let m = self.compile(ctx);
        Json::obj([
            ("color", jvec3(m.color)),
            ("roughness", Json::number(m.roughness as f64)),
            ("metallic", Json::number(m.metallic as f64)),
            ("clearcoat", Json::number(m.clearcoat as f64)),
            ("emissive", Json::number(m.emissive as f64)),
            ("pattern", m.pattern.as_str().into()),
        ])
    }

    fn eval_port(
        &self,
        node_id: &str,
        port: &str,
        ctx: &EvalContext,
        memo: &mut HashMap<(String, String), Value>,
        visiting: &mut Vec<(String, String)>,
    ) -> Option<Value> {
        let key = (node_id.to_string(), port.to_string());
        if let Some(v) = memo.get(&key) {
            return Some(*v);
        }
        if visiting.contains(&key) {
            return None; // cycle: treated as unwired, validate() reports it
        }
        let node = self.nodes.iter().find(|n| n.id == node_id)?;
        visiting.push(key.clone());
        let result = self.eval_node(node, port, ctx, memo, visiting);
        visiting.pop();
        if let Some(v) = result {
            memo.insert(key, v);
        }
        result
    }

    fn input(
        &self,
        node: &ShaderNode,
        port: &str,
        ctx: &EvalContext,
        memo: &mut HashMap<(String, String), Value>,
        visiting: &mut Vec<(String, String)>,
    ) -> Option<Value> {
        let edge = self
            .edges
            .iter()
            .find(|e| e.to == node.id && e.to_port == port)?;
        self.eval_port(&edge.from.clone(), &edge.from_port.clone(), ctx, memo, visiting)
    }

    fn scalar_input(
        &self,
        node: &ShaderNode,
        port: &str,
        fallback_param: &str,
        fallback: f32,
        ctx: &EvalContext,
        memo: &mut HashMap<(String, String), Value>,
        visiting: &mut Vec<(String, String)>,
    ) -> f32 {
        self.input(node, port, ctx, memo, visiting)
            .map(Value::as_scalar)
            .unwrap_or_else(|| node.param_f(fallback_param, fallback))
    }

    fn eval_node(
        &self,
        node: &ShaderNode,
        port: &str,
        ctx: &EvalContext,
        memo: &mut HashMap<(String, String), Value>,
        visiting: &mut Vec<(String, String)>,
    ) -> Option<Value> {
        let (u, v) = planar(ctx);
        match node.kind.as_str() {
            "constant" => Some(Value::Scalar(node.param_f("value", 0.0))),
            "color" => Some(Value::Color(node.param_color("rgb", [1.0, 1.0, 1.0]))),
            "time" => Some(Value::Scalar(ctx.time.max(0.0))),
            "noise" => {
                let scale = self.scalar_input(node, "scale", "scale", 1.0, ctx, memo, visiting).max(0.0);
                let offset = self.scalar_input(node, "offset", "offset", 0.0, ctx, memo, visiting);
                let oct = node.param_f("octaves", 3.0) as usize;
                Some(Value::Scalar(fbm(u * scale + offset, v * scale - offset, oct)))
            }
            "voronoi" => {
                let scale = self.scalar_input(node, "scale", "scale", 2.0, ctx, memo, visiting).max(0.05);
                let offset = self.scalar_input(node, "offset", "offset", 0.0, ctx, memo, visiting);
                let (f1, f2) = voronoi(u * scale + offset, v * scale - offset);
                match port {
                    "edge" => Some(Value::Scalar((f2 - f1).clamp(0.0, 1.0))),
                    _ => Some(Value::Scalar(f1.clamp(0.0, 1.0))),
                }
            }
            "wave" => {
                let scale = self.scalar_input(node, "scale", "scale", 1.0, ctx, memo, visiting);
                let speed = self.scalar_input(node, "speed", "speed", 0.5, ctx, memo, visiting);
                let phase = u * scale + v * scale * 0.35 + ctx.time.max(0.0) * speed;
                Some(Value::Scalar(0.5 + 0.5 * phase.sin()))
            }
            "checker" => {
                let scale = self.scalar_input(node, "scale", "scale", 1.0, ctx, memo, visiting).max(0.01);
                let on = ((u * scale).floor() as i64 + (v * scale).floor() as i64).rem_euclid(2) == 0;
                Some(Value::Scalar(if on { 1.0 } else { 0.0 }))
            }
            "grid" => {
                let scale = self.scalar_input(node, "scale", "scale", 1.0, ctx, memo, visiting).max(0.01);
                let width = self.scalar_input(node, "width", "width", 0.06, ctx, memo, visiting).clamp(0.001, 0.5);
                let fu = (u * scale).fract();
                let fv = (v * scale).fract();
                let edge = fu.min(1.0 - fu).min(fv.min(1.0 - fv));
                let line = if edge < width { 1.0 } else { 0.0 };
                let cell = hash2((u * scale).floor() as i32, (v * scale).floor() as i32);
                match port {
                    "cell" => Some(Value::Scalar(cell)),
                    _ => Some(Value::Scalar(line)),
                }
            }
            "ramp" => {
                let t = self.scalar_input(node, "t", "t", 0.0, ctx, memo, visiting).clamp(0.0, 1.0);
                let a = self
                    .input(node, "a", ctx, memo, visiting)
                    .map(Value::as_color)
                    .unwrap_or_else(|| node.param_color("a", [0.0, 0.0, 0.0]));
                let b = self
                    .input(node, "b", ctx, memo, visiting)
                    .map(Value::as_color)
                    .unwrap_or_else(|| node.param_color("b", [1.0, 1.0, 1.0]));
                Some(Value::Color([
                    a[0] + (b[0] - a[0]) * t,
                    a[1] + (b[1] - a[1]) * t,
                    a[2] + (b[2] - a[2]) * t,
                ]))
            }
            "mix" => {
                let t = self.scalar_input(node, "t", "t", 0.5, ctx, memo, visiting).clamp(0.0, 1.0);
                let a = self.input(node, "a", ctx, memo, visiting)
                    .or_else(|| node.param_value("a"));
                let b = self.input(node, "b", ctx, memo, visiting)
                    .or_else(|| node.param_value("b"));
                match (a, b) {
                    (Some(x), Some(y)) => {
                        if matches!(x, Value::Color(_) | Value::Vec3(_))
                            || matches!(y, Value::Color(_) | Value::Vec3(_))
                        {
                            let ca = x.as_color();
                            let cb = y.as_color();
                            Some(Value::Color([
                                ca[0] + (cb[0] - ca[0]) * t,
                                ca[1] + (cb[1] - ca[1]) * t,
                                ca[2] + (cb[2] - ca[2]) * t,
                            ]))
                        } else {
                            Some(Value::Scalar(
                                x.as_scalar() + (y.as_scalar() - x.as_scalar()) * t,
                            ))
                        }
                    }
                    (Some(x), None) => Some(x),
                    (None, Some(y)) => Some(y),
                    _ => None,
                }
            }
            "multiply" => {
                let a = self.input(node, "a", ctx, memo, visiting)
                    .or_else(|| node.param_value("a"));
                let b = self.input(node, "b", ctx, memo, visiting)
                    .or_else(|| node.param_value("b"));
                match (a, b) {
                    (Some(x), Some(y)) => {
                        if matches!(x, Value::Color(_) | Value::Vec3(_))
                            || matches!(y, Value::Color(_) | Value::Vec3(_))
                        {
                            let ca = x.as_color();
                            let cb = y.as_color();
                            Some(Value::Color([ca[0] * cb[0], ca[1] * cb[1], ca[2] * cb[2]]))
                        } else {
                            Some(Value::Scalar(x.as_scalar() * y.as_scalar()))
                        }
                    }
                    (Some(x), None) | (None, Some(x)) => Some(x),
                    _ => None,
                }
            }
            "add" => {
                let a = self.input(node, "a", ctx, memo, visiting)
                    .or_else(|| node.param_value("a"));
                let b = self.input(node, "b", ctx, memo, visiting)
                    .or_else(|| node.param_value("b"));
                match (a, b) {
                    (Some(x), Some(y)) => {
                        if matches!(x, Value::Color(_) | Value::Vec3(_))
                            || matches!(y, Value::Color(_) | Value::Vec3(_))
                        {
                            let ca = x.as_color();
                            let cb = y.as_color();
                            Some(Value::Color([ca[0] + cb[0], ca[1] + cb[1], ca[2] + cb[2]]))
                        } else {
                            Some(Value::Scalar(x.as_scalar() + y.as_scalar()))
                        }
                    }
                    (Some(x), None) | (None, Some(x)) => Some(x),
                    _ => None,
                }
            }
            "power" => {
                let base = self.scalar_input(node, "base", "base", 0.0, ctx, memo, visiting);
                let exp = self.scalar_input(node, "exp", "exp", 2.0, ctx, memo, visiting);
                Some(Value::Scalar(base.max(0.0).powf(exp.clamp(0.0, 16.0))))
            }
            "clamp" => {
                let value = self.scalar_input(node, "value", "value", 0.0, ctx, memo, visiting);
                let min = self.scalar_input(node, "min", "min", 0.0, ctx, memo, visiting);
                let max = self.scalar_input(node, "max", "max", 1.0, ctx, memo, visiting);
                Some(Value::Scalar(value.clamp(min.min(max), min.max(max))))
            }
            "fresnel" => {
                let power = self.scalar_input(node, "power", "power", 3.0, ctx, memo, visiting).max(0.1);
                let ndv = match ctx.view_dir {
                    Some(view) => {
                        let n = ctx.normal;
                        let nl = (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt().max(1e-6);
                        let vl = (view[0] * view[0] + view[1] * view[1] + view[2] * view[2]).sqrt().max(1e-6);
                        ((n[0] * view[0] + n[1] * view[1] + n[2] * view[2]) / (nl * vl)).clamp(0.0, 1.0)
                    }
                    None => 0.5,
                };
                Some(Value::Scalar((1.0 - ndv).powf(power)))
            }
            "output" => {
                // Output sockets read their own wired input; handled by compile().
                self.input(node, port, ctx, memo, visiting)
            }
            _ => None,
        }
    }

    /// Built-in starter graphs. Unknown names fall back to `water`.
    pub fn preset(name: &str) -> Self {
        match name {
            "lava" => lava_preset(),
            "glow" => glow_preset(),
            "glass" => glass_preset(),
            "stylized" => stylized_preset(),
            "blank" => blank_preset(),
            _ => water_preset(),
        }
    }
}

fn node(id: &str, kind: &str, x: f64, y: f64, params: Vec<(&str, Json)>) -> ShaderNode {
    let mut map = HashMap::new();
    for (k, v) in params {
        map.insert(k.to_string(), v);
    }
    ShaderNode {
        id: id.to_string(),
        kind: kind.to_string(),
        x: x as f32,
        y: y as f32,
        params: map,
    }
}

fn edge(from: &str, from_port: &str, to: &str, to_port: &str) -> ShaderEdge {
    ShaderEdge {
        from: from.to_string(),
        from_port: from_port.to_string(),
        to: to.to_string(),
        to_port: to_port.to_string(),
    }
}

fn finish(id: &str, name: &str, nodes: Vec<ShaderNode>, edges: Vec<ShaderEdge>, pattern: &str, base: [f32; 3], rough: f32, metal: f32, coat: f32, emis: f32) -> ShaderGraph {
    ShaderGraph {
        id: id.to_string(),
        name: name.to_string(),
        nodes,
        edges,
        pattern: pattern.to_string(),
        base_color: base,
        roughness: rough,
        metallic: metal,
        clearcoat: coat,
        emissive: emis,
    }
}

/// Animated water: slow noise waves mix deep/shallow blues into the base
/// colour and drive roughness down where the wave crests catch the light.
fn water_preset() -> ShaderGraph {
    finish(
        "water", "Water",
        vec![
            node("noise1", "noise", 40.0, 40.0, vec![("scale", Json::number(0.7)), ("octaves", Json::number(3.0))]),
            node("wave1", "wave", 40.0, 180.0, vec![("scale", Json::number(1.2)), ("speed", Json::number(0.6))]),
            node("deep", "color", 40.0, 320.0, vec![("rgb", jvec3([0.015, 0.10, 0.22]))]),
            node("shallow", "color", 40.0, 440.0, vec![("rgb", jvec3([0.10, 0.45, 0.55]))]),
            node("mix1", "mix", 300.0, 240.0, vec![]),
            node("clamp1", "clamp", 300.0, 420.0, vec![("min", Json::number(0.04)), ("max", Json::number(0.4))]),
            node("out", "output", 560.0, 240.0, vec![]),
        ],
        vec![
            edge("noise1", "value", "mix1", "t"),
            edge("deep", "rgb", "mix1", "a"),
            edge("shallow", "rgb", "mix1", "b"),
            edge("mix1", "value", "out", "base_color"),
            edge("wave1", "value", "clamp1", "value"),
            edge("clamp1", "value", "out", "roughness"),
        ],
        "asphalt", [0.02, 0.16, 0.30], 0.15, 0.0, 0.9, 0.0,
    )
}

/// Molten rock: voronoi cells glow orange at their edges over dark crust.
fn lava_preset() -> ShaderGraph {
    finish(
        "lava", "Lava",
        vec![
            node("vor1", "voronoi", 40.0, 60.0, vec![("scale", Json::number(2.2))]),
            node("crust", "color", 40.0, 200.0, vec![("rgb", jvec3([0.05, 0.03, 0.03]))]),
            node("hot", "color", 40.0, 320.0, vec![("rgb", jvec3([1.0, 0.32, 0.02]))]),
            node("mix1", "mix", 300.0, 180.0, vec![]),
            node("pow1", "power", 300.0, 360.0, vec![("exp", Json::number(2.0))]),
            node("mul1", "multiply", 520.0, 320.0, vec![("b", Json::number(2.4))]),
            node("out", "output", 740.0, 200.0, vec![]),
        ],
        vec![
            edge("vor1", "edge", "mix1", "t"),
            edge("crust", "rgb", "mix1", "a"),
            edge("hot", "rgb", "mix1", "b"),
            edge("mix1", "value", "out", "base_color"),
            edge("vor1", "edge", "pow1", "base"),
            edge("pow1", "value", "mul1", "a"),
            edge("mul1", "value", "out", "emissive"),
        ],
        "solid", [0.08, 0.04, 0.03], 0.7, 0.0, 0.0, 0.6,
    )
}

/// Neon glow: a fresnel rim drives HDR emission so edges bloom.
fn glow_preset() -> ShaderGraph {
    finish(
        "glow", "Glow",
        vec![
            node("fres1", "fresnel", 40.0, 80.0, vec![("power", Json::number(2.5))]),
            node("tint", "color", 40.0, 220.0, vec![("rgb", jvec3([0.2, 0.9, 1.0]))]),
            node("mul1", "multiply", 300.0, 160.0, vec![]),
            node("out", "output", 560.0, 180.0, vec![]),
        ],
        vec![
            edge("fres1", "value", "mul1", "a"),
            edge("tint", "rgb", "mul1", "b"),
            edge("mul1", "value", "out", "emissive"),
            edge("tint", "rgb", "out", "base_color"),
        ],
        "solid", [0.05, 0.12, 0.16], 0.3, 0.1, 0.4, 1.2,
    )
}

/// Glass: near-zero roughness, a clearcoat sheen and a fresnel-tinted base.
fn glass_preset() -> ShaderGraph {
    finish(
        "glass", "Glass",
        vec![
            node("fres1", "fresnel", 40.0, 80.0, vec![("power", Json::number(3.0))]),
            node("tint", "color", 40.0, 220.0, vec![("rgb", jvec3([0.55, 0.80, 0.95]))]),
            node("mix1", "mix", 300.0, 160.0, vec![("t", Json::number(0.25))]),
            node("out", "output", 560.0, 180.0, vec![]),
        ],
        vec![
            edge("tint", "rgb", "mix1", "a"),
            edge("fres1", "value", "mix1", "b"),
            edge("mix1", "value", "out", "base_color"),
        ],
        "solid", [0.45, 0.65, 0.80], 0.06, 0.0, 1.0, 0.0,
    )
}

/// Stylized toon-ish paint: banded ramp colour with a matte finish.
fn stylized_preset() -> ShaderGraph {
    finish(
        "stylized", "Stylized",
        vec![
            node("noise1", "noise", 40.0, 80.0, vec![("scale", Json::number(1.4)), ("octaves", Json::number(2.0))]),
            node("pow1", "power", 300.0, 80.0, vec![("exp", Json::number(3.0))]),
            node("clamp1", "clamp", 520.0, 80.0, vec![("min", Json::number(0.0)), ("max", Json::number(1.0))]),
            node("dark", "color", 40.0, 260.0, vec![("rgb", jvec3([0.45, 0.25, 0.55]))]),
            node("bright", "color", 40.0, 380.0, vec![("rgb", jvec3([0.95, 0.55, 0.30]))]),
            node("ramp1", "ramp", 740.0, 220.0, vec![]),
            node("out", "output", 980.0, 220.0, vec![]),
        ],
        vec![
            edge("noise1", "value", "pow1", "base"),
            edge("pow1", "value", "clamp1", "value"),
            edge("clamp1", "value", "ramp1", "t"),
            edge("dark", "rgb", "ramp1", "a"),
            edge("bright", "rgb", "ramp1", "b"),
            edge("ramp1", "rgb", "out", "base_color"),
        ],
        "grid_tile", [0.70, 0.40, 0.42], 0.65, 0.0, 0.1, 0.0,
    )
}

/// Empty graph: one Output node plus flat defaults the user wires up.
fn blank_preset() -> ShaderGraph {
    finish(
        "blank", "Blank material",
        vec![node("out", "output", 320.0, 200.0, vec![])],
        vec![],
        "solid", [0.72, 0.76, 0.82], 0.42, 0.0, 0.0, 0.0,
    )
}

fn voronoi(x: f32, y: f32) -> (f32, f32) {
    let xi = x.floor() as i32;
    let yi = y.floor() as i32;
    let mut f1 = f32::MAX;
    let mut f2 = f32::MAX;
    for oy in -1..=1 {
        for ox in -1..=1 {
            let cx = xi + ox;
            let cy = yi + oy;
            let px = cx as f32 + hash2(cx, cy);
            let py = cy as f32 + hash2(cy, cx + 57);
            let dx = px - x;
            let dy = py - y;
            let d = (dx * dx + dy * dy).sqrt();
            if d < f1 {
                f2 = f1;
                f1 = d;
            } else if d < f2 {
                f2 = d;
            }
        }
    }
    (f1, f2)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ctx_at(x: f32, z: f32) -> EvalContext {
        EvalContext {
            position: [x, 0.0, z],
            normal: [0.0, 1.0, 0.0],
            uv: [0.0, 0.0],
            time: 1.25,
            view_dir: Some([0.0, 0.7, 0.7]),
        }
    }

    #[test]
    fn presets_validate_and_roundtrip() {
        for name in ["water", "lava", "glow", "glass", "stylized", "blank"] {
            let g = ShaderGraph::preset(name);
            assert_eq!(g.validate(), Vec::<String>::new(), "{name}: {:?}", g.validate());
            let parsed = ShaderGraph::from_json(&g.to_json()).unwrap();
            assert_eq!(parsed.id, g.id);
            assert_eq!(parsed.nodes.len(), g.nodes.len());
            assert_eq!(parsed.edges.len(), g.edges.len());
            assert_eq!(parsed.pattern, g.pattern);
        }
    }

    #[test]
    fn water_compiles_to_native_pbr() {
        let g = ShaderGraph::preset("water");
        let a = g.compile(&ctx_at(0.0, 0.0));
        let b = g.compile(&ctx_at(3.7, -2.1));
        assert!(a.roughness >= 0.04 && a.roughness <= 0.4, "roughness {}", a.roughness);
        assert_ne!(a.color, b.color, "water colour should vary across the surface");
        assert_eq!(a.pattern, SurfacePattern::Asphalt);
        assert!(a.clearcoat >= 0.9);
    }

    #[test]
    fn lava_glows_and_glass_is_smooth() {
        let lava = ShaderGraph::preset("lava");
        let glass = ShaderGraph::preset("glass");
        assert!(lava.emissive > 0.0, "lava emissive {}", lava.emissive);
        assert!(glass.roughness <= 0.1, "glass roughness {}", glass.roughness);
        assert!(glass.clearcoat >= 0.99);
    }

    #[test]
    fn validate_flags_cycles_dangling_and_missing_output() {
        let mut g = ShaderGraph::preset("blank");
        g.edges.push(edge("ghost", "value", "out", "base_color"));
        assert!(g.validate().iter().any(|i| i.contains("missing node")));
        let mut g2 = ShaderGraph::preset("water");
        g2.nodes.retain(|n| n.kind != "output");
        assert!(g2.validate().iter().any(|i| i.contains("no Output")));
        let mut g3 = ShaderGraph::preset("blank");
        g3.nodes.push(node("m1", "multiply", 0.0, 0.0, vec![]));
        g3.nodes.push(node("m2", "multiply", 0.0, 0.0, vec![]));
        g3.edges.push(edge("m1", "value", "m2", "a"));
        g3.edges.push(edge("m2", "value", "m1", "a"));
        assert!(g3.validate().iter().any(|i| i.contains("cycle")), "{:?}", g3.validate());
        // A cycle still compiles without hanging.
        let _ = g3.compile(&ctx_at(0.0, 0.0));
    }

    #[test]
    fn compiled_values_are_clamped() {
        let mut g = ShaderGraph::preset("blank");
        g.nodes.push(node("hot", "constant", 0.0, 0.0, vec![("value", Json::number(1.0e9))]));
        g.edges.push(edge("hot", "value", "out", "roughness"));
        g.edges.push(edge("hot", "value", "out", "emissive"));
        let m = g.compile(&ctx_at(0.0, 0.0));
        assert_eq!(m.roughness, 1.0);
        assert_eq!(m.emissive, 64.0);
    }
}
