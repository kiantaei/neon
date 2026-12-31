//! The NEON hybrid renderer: a deterministic software rasteriser that the IDE
//! (and the MCP server) drive from the CPU, presented through the GPU canvas.
//!
//! The pipeline is deliberately explicit so that it is testable without a GPU,
//! a display or a driver:
//!
//! 1. every instance is baked into world-space triangles,
//! 2. triangles are clipped against the near plane and projected,
//! 3. screen tiles are rasterised by parallel worker bands into their own
//!    depth-sorted colour band (no locks, no shared mutable state),
//! 4. once a band's depth is resolved, each visible sample is shaded exactly
//!    once with a physically based model (GGX distribution, Smith-Slick
//!    geometry, Schlick Fresnel) lit by a directional light and an analytic sky
//!    environment, with ray-traced soft shadows and ambient occlusion from the
//!    bounding volume hierarchies in [`crate::raytrace`], so hidden surfaces
//!    cost no lighting work,
//! 5. bands are concatenated, supersample-resolved, tone mapped (ACES) and
//!    gamma encoded into RGBA8 ready for the GPU canvas or a PNG capture.
//!
//! "GPU and CPU together" in practice: the CPU does geometry, shading and
//! shadows (this module), the GPU does what it is good at — pixel compositing,
//! window presentation and the UI — so the engine gets high sample quality
//! without a render-thread round trip per frame.

use std::cell::RefCell;
use std::io::{self, Write as _};
use std::path::Path;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex, OnceLock};

use crate::mesh::Mesh;
use crate::raytrace::{MeshCache, Occluders};
use crate::texture::Texture;
use crate::viewport::{Camera, Vec3};

/// Reusable BVH and framebuffer scratch buffers kept across frames to avoid
/// per-frame allocations and object-space BVH rebuilds.
#[derive(Default)]
pub struct RenderCache {
    meshes: MeshCache,
    prepared: Vec<Triangle>,
    hdr_full: Vec<[f32; 3]>,
    hdr_down: Vec<[f32; 3]>,
    hdr_scaled: Vec<[f32; 3]>,
    bloom_bright: Vec<[f32; 3]>,
    bloom_temp: Vec<[f32; 3]>,
    pixels: Vec<u8>,
    fxaa_dst: Vec<u8>,
}

/// Shrinks oversized scratch buffers cleanly without thrashing steady-state frames.
#[inline]
fn resize_bounded<T: Clone>(buf: &mut Vec<T>, len: usize, fill: T) {
    buf.resize(len, fill);
    let max_keep = len.saturating_mul(3).max(65_536);
    if buf.capacity() > max_keep {
        buf.shrink_to(len.max(1024));
    }
}

impl RenderCache {
    /// Creates an empty render cache.
    pub fn new() -> Self {
        Self::default()
    }

    /// Drops cached object-space mesh BVHs.
    pub fn clear_meshes(&mut self) {
        self.meshes.clear();
    }

    /// Releases cached buffers back to zero heap footprint.
    pub fn clear_all(&mut self) {
        self.meshes.clear();
        self.prepared = Vec::new();
        self.hdr_full = Vec::new();
        self.hdr_down = Vec::new();
        self.hdr_scaled = Vec::new();
        self.bloom_bright = Vec::new();
        self.bloom_temp = Vec::new();
        self.pixels = Vec::new();
        self.fxaa_dst = Vec::new();
    }
}

/// Horizontal rows per work-stealing task. Small strips stay inside L2 cache
/// and let fast sky strips rebalance cores onto heavy shadow/reflection rows.
const CHUNK_ROWS: usize = 8;

struct PoolShared {
    mu: Mutex<PoolState>,
    work_cv: Condvar,
    done_cv: Condvar,
    next_chunk: AtomicUsize,
}

struct PoolState {
    generation: u64,
    active: bool,
    job_ptr: usize,
    total_chunks: usize,
    max_helpers: usize,
    workers_in_flight: usize,
}

struct RenderPool {
    dispatch_lock: Mutex<()>,
    shared: Arc<PoolShared>,
    max_workers: usize,
}

impl RenderPool {
    fn new() -> Self {
        let avail = std::thread::available_parallelism()
            .map(|n| n.get())
            .unwrap_or(1)
            .clamp(1, 8);
        let max_workers = avail.saturating_sub(1);
        let shared = Arc::new(PoolShared {
            mu: Mutex::new(PoolState {
                generation: 0,
                active: false,
                job_ptr: 0,
                total_chunks: 0,
                max_helpers: 0,
                workers_in_flight: 0,
            }),
            work_cv: Condvar::new(),
            done_cv: Condvar::new(),
            next_chunk: AtomicUsize::new(0),
        });
        for worker_id in 0..max_workers {
            let shared = Arc::clone(&shared);
            let _ = std::thread::Builder::new()
                .name(format!("neon-render-{worker_id}"))
                .spawn(move || {
                    let mut seen_gen = 0u64;
                    loop {
                        let (job_ptr, total_chunks) = {
                            let mut state = shared.mu.lock().unwrap_or_else(|e| e.into_inner());
                            while !(state.active && state.generation != seen_gen) {
                                state = shared.work_cv.wait(state).unwrap_or_else(|e| e.into_inner());
                            }
                            seen_gen = state.generation;
                            if worker_id >= state.max_helpers {
                                continue;
                            }
                            state.workers_in_flight += 1;
                            (state.job_ptr, state.total_chunks)
                        };
                        // SAFETY: `job_ptr` points to the caller's stack reference for as
                        // long as `workers_in_flight > 0` because the caller blocks on `done_cv`.
                        loop {
                            let idx = shared.next_chunk.fetch_add(1, Ordering::Relaxed);
                            if idx >= total_chunks {
                                break;
                            }
                            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                                let job: &&(dyn Fn(usize) + Sync) =
                                    unsafe { &*(job_ptr as *const &(dyn Fn(usize) + Sync)) };
                                job(idx);
                            }));
                        }
                        let mut state = shared.mu.lock().unwrap_or_else(|e| e.into_inner());
                        state.workers_in_flight -= 1;
                        if state.workers_in_flight == 0 {
                            shared.done_cv.notify_all();
                        }
                    }
                });
        }
        Self {
            dispatch_lock: Mutex::new(()),
            shared,
            max_workers,
        }
    }

    fn dispatch(&self, threads: usize, total_chunks: usize, f: &(dyn Fn(usize) + Sync)) {
        if threads <= 1 || total_chunks <= 1 || self.max_workers == 0 {
            for idx in 0..total_chunks {
                f(idx);
            }
            return;
        }
        let Ok(_dispatch_guard) = self.dispatch_lock.try_lock() else {
            for idx in 0..total_chunks {
                f(idx);
            }
            return;
        };
        let max_helpers = (threads - 1).min(self.max_workers).min(total_chunks - 1);
        if max_helpers == 0 {
            for idx in 0..total_chunks {
                f(idx);
            }
            return;
        }
        let job_ref: &(dyn Fn(usize) + Sync) = f;
        let job_ptr = (&job_ref as *const &(dyn Fn(usize) + Sync)) as usize;
        self.shared.next_chunk.store(0, Ordering::Release);
        {
            let mut state = self.shared.mu.lock().unwrap_or_else(|e| e.into_inner());
            state.generation = state.generation.wrapping_add(1);
            state.active = true;
            state.job_ptr = job_ptr;
            state.total_chunks = total_chunks;
            state.max_helpers = max_helpers;
            self.shared.work_cv.notify_all();
        }
        // Caller participates in stealing chunks too.
        loop {
            let idx = self.shared.next_chunk.fetch_add(1, Ordering::Relaxed);
            if idx >= total_chunks {
                break;
            }
            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| f(idx)));
        }
        let mut state = self.shared.mu.lock().unwrap_or_else(|e| e.into_inner());
        state.active = false;
        while state.workers_in_flight > 0 {
            state = self.shared.done_cv.wait(state).unwrap_or_else(|e| e.into_inner());
        }
    }
}

fn global_pool() -> &'static RenderPool {
    static POOL: OnceLock<RenderPool> = OnceLock::new();
    POOL.get_or_init(RenderPool::new)
}

thread_local! {
    static STRIP_SCRATCH: RefCell<(Vec<f32>, Vec<usize>)> = const { RefCell::new((Vec::new(), Vec::new())) };
}

fn srgb_lut() -> &'static [f32; 1025] {
    static LUT: OnceLock<[f32; 1025]> = OnceLock::new();
    LUT.get_or_init(|| {
        let mut table = [0.0f32; 1025];
        for (i, slot) in table.iter_mut().enumerate() {
            let v = i as f32 / 1024.0;
            *slot = if v <= 0.003_130_8 {
                12.92 * v
            } else {
                1.055 * v.powf(1.0 / 2.4) - 0.055
            };
        }
        table
    })
}

#[inline]
fn encode_srgb_fast(v: f32, lut: &[f32; 1025]) -> u8 {
    let clamped = v.clamp(0.0, 1.0) * 1024.0;
    let idx = clamped as usize;
    let frac = clamped - idx as f32;
    let val = if idx >= 1024 {
        lut[1024]
    } else {
        lut[idx] + (lut[idx + 1] - lut[idx]) * frac
    };
    (val * 255.0 + 0.5) as u8
}

/// Near clip distance in view space.
pub const NEAR_PLANE: f32 = 0.05;

/// Highest supersampling factor the renderer resolves (`2` = 4 samples/pixel).
pub const MAX_SAMPLING: u32 = 3;

/// Procedural world-space PBR surface pattern with micro-roughness and normal
/// detail — zero texture memory required.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum SurfacePattern {
    #[default]
    Solid,
    /// Architectural panelled floor with subtle groove bevels and glossy tiles.
    GridTile,
    /// Fine directional brushed streaks for titanium, steel, and aluminum decks.
    BrushedMetal,
    /// Wet asphalt tarmac with gritty aggregate and glossy rain puddles.
    Asphalt,
    /// Diagonal 2x2 twill carbon-fiber weave for vehicles and sci-fi armor.
    CarbonWeave,
    /// Organic veined marble using multi-octave noise.
    Marble,
}

impl SurfacePattern {
    pub const ALL: [Self; 6] = [
        Self::Solid,
        Self::GridTile,
        Self::BrushedMetal,
        Self::Asphalt,
        Self::CarbonWeave,
        Self::Marble,
    ];

    pub fn parse(name: &str) -> Option<Self> {
        let key: String = name
            .chars()
            .filter(|c| !matches!(c, ' ' | '-' | '_'))
            .map(|c| c.to_ascii_lowercase())
            .collect();
        match key.as_str() {
            "solid" | "none" => Some(Self::Solid),
            "gridtile" | "grid" | "tile" | "tiles" => Some(Self::GridTile),
            "brushedmetal" | "brushed" | "metal" => Some(Self::BrushedMetal),
            "asphalt" | "wet" | "road" | "tarmac" => Some(Self::Asphalt),
            "carbonweave" | "carbon" | "weave" => Some(Self::CarbonWeave),
            "marble" | "stone" => Some(Self::Marble),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Solid => "solid",
            Self::GridTile => "grid_tile",
            Self::BrushedMetal => "brushed_metal",
            Self::Asphalt => "asphalt",
            Self::CarbonWeave => "carbon_weave",
            Self::Marble => "marble",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Solid => "Solid",
            Self::GridTile => "Sci-Fi Grid",
            Self::BrushedMetal => "Brushed Metal",
            Self::Asphalt => "Wet Asphalt",
            Self::CarbonWeave => "Carbon Fiber",
            Self::Marble => "Carrara Marble",
        }
    }
}

/// A real-time colored local light source with smooth inverse-square falloff.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PointLight {
    pub position: Vec3,
    pub color: [f32; 3],
    pub intensity: f32,
    pub radius: f32,
}

impl PointLight {
    pub fn new(position: Vec3, color: [f32; 3], intensity: f32, radius: f32) -> Self {
        Self {
            position,
            color,
            intensity: intensity.max(0.0),
            radius: radius.max(0.5),
        }
    }
}

/// An opaque surface description.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Material {
    /// Base colour in linear space.
    pub color: [f32; 3],
    /// Micro-roughness in `0..=1`; low values give sharp highlights.
    pub roughness: f32,
    /// Metallic hint in `0..=1`; boosts specular and tinting.
    pub metallic: f32,
    /// Self illumination in HDR linear units (may exceed 1.0 to drive bloom).
    pub emissive: f32,
    /// Clearcoat dielectric lacquer layer in `0..=1` (sharp wet/car-paint sheen).
    pub clearcoat: f32,
    /// Procedural world-space micro-surface detail and normal perturbation.
    pub pattern: SurfacePattern,
    /// Optional index into [`Scene::textures`] multiplying `color`.
    pub texture: Option<u32>,
    /// Optional index into [`Scene::shader_graphs`]; when set, the graph is
    /// evaluated per-pixel and its compiled PBR values replace the fields
    /// above (texture still multiplies the compiled base colour).
    pub shader_graph: Option<u32>,
}

impl Default for Material {
    fn default() -> Self {
        Self {
            color: [0.72, 0.76, 0.82],
            roughness: 0.42,
            metallic: 0.0,
            emissive: 0.0,
            clearcoat: 0.0,
            pattern: SurfacePattern::Solid,
            texture: None,
            shader_graph: None,
        }
    }
}

impl Material {
    /// A diffuse material with the given linear-sRGB colour.
    pub fn new(color: [f32; 3]) -> Self {
        Self {
            color,
            ..Self::default()
        }
    }

    /// Builder: sets the roughness.
    pub fn with_roughness(mut self, roughness: f32) -> Self {
        self.roughness = roughness.clamp(0.02, 1.0);
        self
    }

    /// Builder: sets the metallic hint.
    pub fn with_metallic(mut self, metallic: f32) -> Self {
        self.metallic = metallic.clamp(0.0, 1.0);
        self
    }

    /// Builder: sets the emissive strength (HDR values > 1.0 trigger bloom).
    pub fn with_emissive(mut self, emissive: f32) -> Self {
        self.emissive = emissive.clamp(0.0, 64.0);
        self
    }

    /// Builder: sets the glossy dielectric clearcoat strength (`0..=1`).
    pub fn with_clearcoat(mut self, clearcoat: f32) -> Self {
        self.clearcoat = clearcoat.clamp(0.0, 1.0);
        self
    }

    /// Builder: sets the procedural world-space surface pattern.
    pub fn with_pattern(mut self, pattern: SurfacePattern) -> Self {
        self.pattern = pattern;
        self
    }

    /// Builder: evaluates a [`Scene::shader_graphs`] entry per-pixel instead
    /// of using the flat fields above.
    pub fn with_shader_graph(mut self, id: u32) -> Self {
        self.shader_graph = Some(id);
        self
    }
}

/// One placed mesh.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Instance {
    /// Index into [`Scene::meshes`].
    pub mesh: usize,
    /// World-space translation.
    pub position: Vec3,
    /// Orientation quaternion `[x, y, z, w]`.
    pub rotation: [f32; 4],
    /// Per-axis scale.
    pub scale: Vec3,
    /// Surface description.
    pub material: Material,
}

impl Instance {
    /// A unit-scaled, unrotated instance of `mesh`.
    pub fn new(mesh: usize, position: Vec3) -> Self {
        Self {
            mesh,
            position,
            rotation: [0.0, 0.0, 0.0, 1.0],
            scale: Vec3::new(1.0, 1.0, 1.0),
            material: Material::default(),
        }
    }

    /// Builder: sets the material.
    pub fn with_material(mut self, material: Material) -> Self {
        self.material = material;
        self
    }

    /// Builder: sets the scale.
    pub fn with_scale(mut self, scale: Vec3) -> Self {
        self.scale = scale;
        self
    }

    /// Builder: sets the rotation.
    pub fn with_rotation(mut self, rotation: [f32; 4]) -> Self {
        self.rotation = rotation;
        self
    }
}

/// Quality tiers inspired by modern AAA engines (RAGE / Unreal Engine),
/// automatically scalable from integrated GPUs / low-end CPUs to high-end rigs.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum QualityPreset {
    /// Fastest real-time mode: reduced internal scale, crisp lighting, no AO/bloom.
    Low,
    /// Balanced real-time mode: shadows, subtle bloom, FXAA, sky clouds.
    Medium,
    /// Sharp modern real-time: full scale, soft shadows, AO, bloom, clouds, FXAA.
    High,
    /// High-fidelity studio quality: 2x supersampling, reflections, rich post.
    VeryHigh,
    /// Maximum cinematic quality: supersampling, full AO, soft shadows, reflections, HDR bloom.
    #[default]
    ExtraHigh,
}

impl QualityPreset {
    /// Every supported preset in ascending quality order.
    pub const ALL: [Self; 5] = [
        Self::Low,
        Self::Medium,
        Self::High,
        Self::VeryHigh,
        Self::ExtraHigh,
    ];

    /// Parses a preset name (`low`, `medium`, `high`, `very_high`, `extra_high`, `cinematic`, `ultra`).
    pub fn parse(name: &str) -> Option<Self> {
        let key: String = name
            .chars()
            .filter(|c| !matches!(c, ' ' | '-' | '_'))
            .map(|c| c.to_ascii_lowercase())
            .collect();
        match key.as_str() {
            "low" | "0" => Some(Self::Low),
            "medium" | "med" | "1" => Some(Self::Medium),
            "high" | "2" => Some(Self::High),
            "veryhigh" | "ultra" | "3" => Some(Self::VeryHigh),
            "extrahigh" | "extra" | "cinematic" | "4" => Some(Self::ExtraHigh),
            _ => None,
        }
    }

    /// Stable CLI/JSON identifier.
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Low => "low",
            Self::Medium => "medium",
            Self::High => "high",
            Self::VeryHigh => "very_high",
            Self::ExtraHigh => "extra_high",
        }
    }

    /// Human-readable UI label.
    pub fn label(self) -> &'static str {
        match self {
            Self::Low => "Low",
            Self::Medium => "Medium",
            Self::High => "High",
            Self::VeryHigh => "Very High",
            Self::ExtraHigh => "Extra High",
        }
    }
}

/// Time-of-day atmospheric lighting presets matching RAGE / Unreal Engine moods.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AtmospherePreset {
    /// Warm low sun, amber horizon scattering, deep cobalt zenith.
    GoldenHour,
    /// Bright crisp daylight with vivid sky and clean shadows.
    HighNoon,
    /// Dramatic twilight neon sunset with magenta-amber haze.
    CyberDusk,
    /// Moody night scene with cool moonlight and atmospheric mist.
    Midnight,
}

impl AtmospherePreset {
    pub const ALL: [Self; 4] = [
        Self::GoldenHour,
        Self::HighNoon,
        Self::CyberDusk,
        Self::Midnight,
    ];

    pub fn parse(name: &str) -> Option<Self> {
        let key: String = name
            .chars()
            .filter(|c| !matches!(c, ' ' | '-' | '_'))
            .map(|c| c.to_ascii_lowercase())
            .collect();
        match key.as_str() {
            "goldenhour" | "golden" | "sunset" => Some(Self::GoldenHour),
            "highnoon" | "noon" | "day" | "daylight" => Some(Self::HighNoon),
            "cyberdusk" | "dusk" | "twilight" | "cyber" => Some(Self::CyberDusk),
            "midnight" | "night" | "moon" => Some(Self::Midnight),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::GoldenHour => "golden_hour",
            Self::HighNoon => "high_noon",
            Self::CyberDusk => "cyber_dusk",
            Self::Midnight => "midnight",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::GoldenHour => "Golden Hour",
            Self::HighNoon => "High Noon",
            Self::CyberDusk => "Cyber Dusk",
            Self::Midnight => "Midnight",
        }
    }
}

/// The single directional light plus the ambient sky that lights the scene.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Light {
    /// Direction **towards** the light (normalised on use).
    pub direction: Vec3,
    /// Light colour in linear space.
    pub color: [f32; 3],
    /// Direct light intensity.
    pub intensity: f32,
    /// Ambient floor colour.
    pub ambient: [f32; 3],
    /// Sky colour above the horizon.
    pub sky_top: [f32; 3],
    /// Sky colour at the horizon.
    pub sky_bottom: [f32; 3],
    /// Fog colour.
    pub fog: [f32; 3],
    /// Fog falloff per squared world unit.
    pub fog_density: f32,
    /// Number of shadow rays per shaded sample (`1..=8`).
    pub shadow_samples: u32,
}

impl Light {
    /// Builds a physically inspired atmospheric light rig for the chosen mood.
    pub fn atmosphere(preset: AtmospherePreset) -> Self {
        match preset {
            AtmospherePreset::GoldenHour => Self {
                direction: Vec3::new(-0.56, 0.56, 0.61).normalized(),
                color: [1.0, 0.78, 0.52],
                intensity: 2.35,
                ambient: [0.19, 0.22, 0.32],
                sky_top: [0.06, 0.16, 0.42],
                sky_bottom: [0.76, 0.48, 0.32],
                fog: [0.56, 0.39, 0.30],
                fog_density: 0.00045,
                shadow_samples: 6,
            },
            AtmospherePreset::HighNoon => Self {
                direction: Vec3::new(-0.38, 0.84, 0.39).normalized(),
                color: [1.0, 0.97, 0.93],
                intensity: 2.25,
                ambient: [0.22, 0.26, 0.35],
                sky_top: [0.08, 0.24, 0.56],
                sky_bottom: [0.48, 0.62, 0.80],
                fog: [0.45, 0.57, 0.72],
                fog_density: 0.00038,
                shadow_samples: 6,
            },
            AtmospherePreset::CyberDusk => Self {
                direction: Vec3::new(0.58, 0.40, 0.71).normalized(),
                color: [1.0, 0.48, 0.72],
                intensity: 2.15,
                ambient: [0.14, 0.16, 0.30],
                sky_top: [0.03, 0.04, 0.15],
                sky_bottom: [0.42, 0.16, 0.38],
                fog: [0.20, 0.11, 0.26],
                fog_density: 0.00060,
                shadow_samples: 6,
            },
            AtmospherePreset::Midnight => Self {
                direction: Vec3::new(-0.42, 0.68, 0.60).normalized(),
                color: [0.68, 0.82, 1.0],
                intensity: 1.55,
                ambient: [0.09, 0.12, 0.22],
                sky_top: [0.015, 0.03, 0.09],
                sky_bottom: [0.08, 0.13, 0.24],
                fog: [0.06, 0.10, 0.19],
                fog_density: 0.00072,
                shadow_samples: 6,
            },
        }
    }

    /// Creates a light direction from elevation and azimuth angles in degrees.
    pub fn with_sun_angles(mut self, elevation_deg: f32, azimuth_deg: f32) -> Self {
        let el = elevation_deg.clamp(4.0, 88.0).to_radians();
        let az = azimuth_deg.to_radians();
        self.direction = Vec3::new(el.cos() * az.sin(), el.sin(), el.cos() * az.cos()).normalized();
        self
    }
}

impl Default for Light {
    fn default() -> Self {
        Self::atmosphere(AtmospherePreset::GoldenHour)
    }
}

/// A renderable scene: meshes, instances, textures, local point lights, and sky light.
#[derive(Clone, Debug, Default)]
pub struct Scene {
    /// Mesh pool.
    pub meshes: Vec<Mesh>,
    /// Placed instances.
    pub instances: Vec<Instance>,
    /// Shared mipmapped colour textures referenced by [`Material::texture`].
    pub textures: Vec<Arc<Texture>>,
    /// Visual shader graphs referenced by [`Material::shader_graph`].
    pub shader_graphs: Vec<crate::shadergraph::ShaderGraph>,
    /// Real-time colored local point lights (orbs, portals, sparks, street lamps).
    pub point_lights: Vec<PointLight>,
    /// The scene directional light & sky dome.
    pub light: Light,
}

impl Scene {
    /// Adds a texture, reusing an existing entry when identical.
    pub fn add_texture(&mut self, texture: Arc<Texture>) -> u32 {
        let found = self.textures.iter().position(|t| Arc::ptr_eq(t, &texture));
        found.unwrap_or_else(|| {
            self.textures.push(texture);
            self.textures.len() - 1
        }) as u32
    }

    /// An empty scene with the default light.
    pub fn new() -> Self {
        Self {
            meshes: Vec::new(),
            instances: Vec::new(),
            textures: Vec::new(),
            shader_graphs: Vec::new(),
            point_lights: Vec::new(),
            light: Light::default(),
        }
    }

    /// Adds a colored local point light.
    pub fn add_point_light(&mut self, light: PointLight) {
        if self.point_lights.len() < 16 {
            self.point_lights.push(light);
        }
    }

    /// Adds a visual shader graph and returns its index for
    /// [`Material::with_shader_graph`].
    pub fn add_shader_graph(&mut self, graph: crate::shadergraph::ShaderGraph) -> u32 {
        self.shader_graphs.push(graph);
        (self.shader_graphs.len() - 1) as u32
    }

    /// Adds a mesh to the pool and returns its index.
    pub fn add_mesh(&mut self, mesh: Mesh) -> usize {
        self.meshes.push(mesh);
        self.meshes.len() - 1
    }

    /// Adds an instance and returns its index.
    pub fn add_instance(&mut self, instance: Instance) -> usize {
        self.instances.push(instance);
        self.instances.len() - 1
    }

    /// Total triangle count of every instance.
    pub fn triangle_count(&self) -> usize {
        self.instances
            .iter()
            .filter_map(|instance| self.meshes.get(instance.mesh))
            .map(|mesh| mesh.triangles())
            .sum()
    }
}

/// Quality and threading knobs for one frame.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Settings {
    /// Output width in pixels.
    pub width: usize,
    /// Output height in pixels.
    pub height: usize,
    /// Supersampling factor (`1..=3`).
    pub sampling: u32,
    /// Worker bands; `0` picks the machine's parallelism.
    pub threads: usize,
    /// Whether shadow rays are cast.
    pub shadows: bool,
    /// Exposure multiplier applied before tone mapping.
    pub exposure: f32,
    /// Ambient-occlusion rays per shaded sample; `0` turns it off.
    pub ambient_occlusion: u32,
    /// Ray-traced glossy reflections for metallic and smooth surfaces.
    pub reflections: bool,
    /// Procedural volumetric-style sky clouds and Mie sun halo.
    pub clouds: bool,
    /// HDR linear-space bloom intensity (`0.0` disables bloom).
    pub bloom: f32,
    /// HDR linear luminance threshold where bloom starts glowing.
    pub bloom_threshold: f32,
    /// Fast luma-based FXAA edge anti-aliasing pass.
    pub fxaa: bool,
    /// Cinematic radial vignette strength (`0.0..=0.8`).
    pub vignette: f32,
    /// Post-tonemap contrast multiplier (`1.0` = neutral).
    pub contrast: f32,
    /// Post-tonemap saturation multiplier (`1.0` = neutral).
    pub saturation: f32,
    /// Subtle lens chromatic aberration in normalized UV units (`0.0` = off).
    pub chromatic_aberration: f32,
    /// Horizontal cinema anamorphic glare streak over bright HDR emitters.
    pub anamorphic: bool,
    /// Internal shading scale (`0.5..=1.0`) for smooth performance on any GPU/CPU.
    pub render_scale: f32,
    /// Game clock in seconds fed to visual shader graphs (animated water,
    /// waves, pulsing glow). `0.0` freezes time-based nodes.
    pub time: f32,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            width: 480,
            height: 270,
            sampling: 2,
            threads: 0,
            shadows: true,
            exposure: 0.78,
            ambient_occlusion: 4,
            reflections: true,
            clouds: true,
            bloom: 0.36,
            bloom_threshold: 0.95,
            fxaa: true,
            vignette: 0.24,
            contrast: 1.06,
            saturation: 1.10,
            chromatic_aberration: 0.0,
            anamorphic: false,
            render_scale: 1.0,
            time: 0.0,
        }
    }
}

impl Settings {
    /// Builds settings tailored to a [`QualityPreset`] at the requested output size.
    pub fn for_preset(preset: QualityPreset, width: usize, height: usize) -> Self {
        match preset {
            QualityPreset::Low => Self {
                width,
                height,
                sampling: 1,
                threads: 0,
                shadows: false,
                exposure: 0.80,
                ambient_occlusion: 0,
                reflections: false,
                clouds: false,
                bloom: 0.0,
                bloom_threshold: 1.3,
                fxaa: false,
                vignette: 0.0,
                contrast: 1.02,
                saturation: 1.04,
                chromatic_aberration: 0.0,
                anamorphic: false,
                render_scale: 0.65,
                time: 0.0,
            },
            QualityPreset::Medium => Self {
                width,
                height,
                sampling: 1,
                threads: 0,
                shadows: true,
                exposure: 0.78,
                ambient_occlusion: 0,
                reflections: false,
                clouds: true,
                bloom: 0.22,
                bloom_threshold: 1.05,
                fxaa: true,
                vignette: 0.14,
                contrast: 1.04,
                saturation: 1.06,
                chromatic_aberration: 0.0,
                anamorphic: false,
                render_scale: 0.85,
                time: 0.0,
            },
            QualityPreset::High => Self {
                width,
                height,
                sampling: 1,
                threads: 0,
                shadows: true,
                exposure: 0.78,
                ambient_occlusion: 2,
                reflections: true,
                clouds: true,
                bloom: 0.34,
                bloom_threshold: 0.95,
                fxaa: true,
                vignette: 0.22,
                contrast: 1.06,
                saturation: 1.10,
                chromatic_aberration: 0.0,
                anamorphic: true,
                render_scale: 1.0,
                time: 0.0,
            },
            QualityPreset::VeryHigh => Self {
                width,
                height,
                sampling: 2,
                threads: 0,
                shadows: true,
                exposure: 0.76,
                ambient_occlusion: 4,
                reflections: true,
                clouds: true,
                bloom: 0.42,
                bloom_threshold: 0.90,
                fxaa: true,
                vignette: 0.28,
                contrast: 1.08,
                saturation: 1.12,
                chromatic_aberration: 0.0012,
                anamorphic: true,
                render_scale: 1.0,
                time: 0.0,
            },
            QualityPreset::ExtraHigh => Self::high_quality(width, height),
        }
    }

    /// High sample counts, used for captures and thumbnails.
    pub fn high_quality(width: usize, height: usize) -> Self {
        Self {
            width,
            height,
            sampling: 3,
            threads: 0,
            shadows: true,
            exposure: 0.76,
            ambient_occlusion: 3,
            reflections: true,
            clouds: true,
            bloom: 0.48,
            bloom_threshold: 0.88,
            fxaa: true,
            vignette: 0.30,
            contrast: 1.09,
            saturation: 1.14,
            chromatic_aberration: 0.0016,
            anamorphic: true,
            render_scale: 1.0,
            time: 0.0,
        }
    }

    /// Playable frame rates: one sample per pixel, crisp FXAA, clouds and bloom
    /// for rich Unreal/RAGE mood without slowing down software shading.
    pub fn realtime(width: usize, height: usize) -> Self {
        Self {
            width,
            height,
            sampling: 1,
            threads: 0,
            shadows: true,
            exposure: 0.78,
            ambient_occlusion: 0,
            reflections: false,
            clouds: true,
            bloom: 0.26,
            bloom_threshold: 1.0,
            fxaa: true,
            vignette: 0.18,
            contrast: 1.05,
            saturation: 1.08,
            chromatic_aberration: 0.0,
            anamorphic: false,
            render_scale: 1.0,
            time: 0.0,
        }
    }
}

/// A resolved RGBA8 image.
#[derive(Clone, Debug, PartialEq)]
pub struct Frame {
    /// Width in pixels.
    pub width: usize,
    /// Height in pixels.
    pub height: usize,
    /// RGBA bytes, row major, top row first.
    pub pixels: Vec<u8>,
    /// Triangles that survived near-plane clipping.
    pub triangles: usize,
}

impl Frame {
    /// One pixel as RGBA.
    pub fn pixel(&self, x: usize, y: usize) -> [u8; 4] {
        let index = (y * self.width + x) * 4;
        [
            self.pixels[index],
            self.pixels[index + 1],
            self.pixels[index + 2],
            self.pixels[index + 3],
        ]
    }

    /// Perceptual luminance of one pixel in `0..=1`.
    pub fn luminance(&self, x: usize, y: usize) -> f32 {
        let pixel = self.pixel(x, y);
        (0.2126 * pixel[0] as f32 + 0.7152 * pixel[1] as f32 + 0.0722 * pixel[2] as f32) / 255.0
    }

    /// Share of pixels that differ from the sky gradient of their own row.
    pub fn coverage(&self, light: &Light, exposure: f32) -> f32 {
        let mut covered = 0usize;
        for y in 0..self.height {
            let vertical = y as f32 / (self.height.max(2) - 1) as f32;
            let sky = sky_color(light, exposure, vertical);
            for x in 0..self.width {
                let pixel = self.pixel(x, y);
                if (pixel[0] as i32 - sky[0] as i32).abs() > 8
                    || (pixel[1] as i32 - sky[1] as i32).abs() > 8
                    || (pixel[2] as i32 - sky[2] as i32).abs() > 8
                {
                    covered += 1;
                }
            }
        }
        covered as f32 / (self.width * self.height).max(1) as f32
    }

    /// Writes the frame as a PNG file (stored deflate blocks, no dependencies).
    pub fn save_png(&self, path: impl AsRef<Path>) -> io::Result<()> {
        let mut file = std::fs::File::create(path)?;
        file.write_all(&self.to_png()?)
    }

    /// Encodes the frame as an in-memory PNG.
    pub fn to_png(&self) -> io::Result<Vec<u8>> {
        let stride = self.width * 4;
        let row_raw_len = stride + 1;
        let raw_len = self.height * row_raw_len;
        let block_count = if raw_len == 0 {
            1
        } else {
            raw_len.div_ceil(65_535)
        };
        let idat_len = 2 + raw_len + block_count * 5 + 4;

        let mut png = Vec::with_capacity(8 + (12 + 13) + (12 + idat_len) + 12);
        png.extend_from_slice(&[0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a]);

        let mut header = Vec::with_capacity(13);
        header.extend_from_slice(&(self.width as u32).to_be_bytes());
        header.extend_from_slice(&(self.height as u32).to_be_bytes());
        header.extend_from_slice(&[8, 6, 0, 0, 0]); // 8-bit RGBA, deflate, no interlace
        push_chunk(&mut png, b"IHDR", &header);

        // Stream IDAT (zlib header + stored deflate blocks + Adler32) directly
        // into `png` so encoding keeps peak memory near 1x the image size.
        png.extend_from_slice(&(idat_len as u32).to_be_bytes());
        let idat_tag = b"IDAT";
        png.extend_from_slice(idat_tag);
        let mut idat_crc = crc32_update(0xffff_ffff, idat_tag);

        let zlib_header = [0x78u8, 0x01];
        png.extend_from_slice(&zlib_header);
        idat_crc = crc32_update(idat_crc, &zlib_header);

        let (mut adler_a, mut adler_b) = (1u32, 0u32);
        if raw_len == 0 {
            let empty_block = [1u8, 0, 0, 0xff, 0xff];
            png.extend_from_slice(&empty_block);
            idat_crc = crc32_update(idat_crc, &empty_block);
        } else {
            let mut cursor = 0usize;
            while cursor < raw_len {
                let block_len = (raw_len - cursor).min(65_535);
                let last = cursor + block_len >= raw_len;
                let len_u16 = block_len as u16;
                let nlen_u16 = !len_u16;
                let block_hdr = [
                    if last { 1 } else { 0 },
                    len_u16 as u8,
                    (len_u16 >> 8) as u8,
                    nlen_u16 as u8,
                    (nlen_u16 >> 8) as u8,
                ];
                png.extend_from_slice(&block_hdr);
                idat_crc = crc32_update(idat_crc, &block_hdr);

                let mut remaining = block_len;
                let mut pos = cursor;
                while remaining > 0 {
                    let row = pos / row_raw_len;
                    let col = pos % row_raw_len;
                    if col == 0 {
                        let filter = [0u8];
                        png.push(0);
                        idat_crc = crc32_update(idat_crc, &filter);
                        adler32_update(&mut adler_a, &mut adler_b, &filter);
                        pos += 1;
                        remaining -= 1;
                    } else {
                        let take = remaining.min(row_raw_len - col);
                        let start = row * stride + (col - 1);
                        let slice = &self.pixels[start..start + take];
                        png.extend_from_slice(slice);
                        idat_crc = crc32_update(idat_crc, slice);
                        adler32_update(&mut adler_a, &mut adler_b, slice);
                        pos += take;
                        remaining -= take;
                    }
                }
                cursor += block_len;
            }
        }
        let adler_bytes = ((adler_b << 16) | adler_a).to_be_bytes();
        png.extend_from_slice(&adler_bytes);
        idat_crc = crc32_update(idat_crc, &adler_bytes);
        png.extend_from_slice(&(!idat_crc).to_be_bytes());
        push_chunk(&mut png, b"IEND", &[]);
        Ok(png)
    }
}

/// Renders `scene` through `camera`.
pub fn render(scene: &Scene, camera: &Camera, settings: Settings) -> Frame {
    let mut cache = RenderCache::new();
    render_cached(scene, camera, settings, &mut cache)
}

/// Renders `scene` through `camera`, reusing cached object-space BVHs and
/// scratch framebuffers stored in `cache` for smooth, low-jitter frame pacing.
pub fn render_cached(
    scene: &Scene,
    camera: &Camera,
    settings: Settings,
    cache: &mut RenderCache,
) -> Frame {
    let out_width = settings.width.max(1);
    let out_height = settings.height.max(1);
    let scale = settings.render_scale.clamp(0.5, 1.0);
    let base_width = ((out_width as f32 * scale).round() as usize).max(1);
    let base_height = ((out_height as f32 * scale).round() as usize).max(1);
    let sampling = settings.sampling.clamp(1, MAX_SAMPLING) as usize;
    let render_width = base_width * sampling;
    let render_height = base_height * sampling;

    let eye = camera.eye();
    let (right, up, forward) = camera.basis();
    let focal = (camera.fov_y * 0.5).tan();
    prepare_triangles_into(scene, camera, render_width, render_height, &mut cache.prepared);
    let tri_count = cache.prepared.len();
    let max_prepared = tri_count.saturating_mul(3).max(4096);
    if cache.prepared.capacity() > max_prepared {
        cache.prepared.shrink_to(tri_count.max(1024));
    }

    let threads = resolve_threads(settings.threads, render_height);
    let light = scene.light;
    let light_dir = light.direction.normalized();
    let neg_light_dir = light_dir.scale(-1.0);
    let shadows = settings.shadows && light.shadow_samples > 0;
    let need_bvh = shadows || settings.ambient_occlusion > 0 || settings.reflections;
    // Object-space mesh hierarchies are reused via `cache.meshes`.
    let occluders = need_bvh.then(|| Occluders::new_cached(&scene.instances, &scene.meshes, &mut cache.meshes));

    let total_pixels = render_width * render_height;
    resize_bounded(&mut cache.hdr_full, total_pixels, [0.0; 3]);
    let total_chunks = render_height.div_ceil(CHUNK_ROWS).max(1);
    let base_band = Band {
        width: render_width,
        height: render_height,
        row_start: 0,
        row_end: 0,
        eye,
        right,
        up,
        forward,
        focal,
        light,
        light_dir,
        neg_light_dir,
        shadows,
        sampling,
        ambient_occlusion: settings.ambient_occlusion.min(16),
        reflections: settings.reflections,
        clouds: settings.clouds,
        time: settings.time,
    };

    // Disjoint horizontal row slices written directly into `hdr_full` (zero copy).
    let hdr_base = cache.hdr_full.as_mut_ptr() as usize;
    let prepared = &cache.prepared;
    let textures = &scene.textures;
    let shader_graphs = &scene.shader_graphs;
    let point_lights = &scene.point_lights;
    let occluders_ref = occluders.as_ref();
    global_pool().dispatch(threads, total_chunks, &|chunk_idx: usize| {
        let row_start = chunk_idx * CHUNK_ROWS;
        let row_end = (row_start + CHUNK_ROWS).min(render_height);
        if row_start >= row_end {
            return;
        }
        let offset = row_start * render_width;
        let len = (row_end - row_start) * render_width;
        // SAFETY: distinct `chunk_idx` values map to strictly non-overlapping row ranges
        // inside `cache.hdr_full`, which stays exclusively borrowed for the dispatch duration.
        let out_slice = unsafe {
            std::slice::from_raw_parts_mut((hdr_base as *mut [f32; 3]).add(offset), len)
        };
        let mut band = base_band;
        band.row_start = row_start;
        band.row_end = row_end;
        render_band_into(band, prepared, textures, shader_graphs, point_lights, occluders_ref, out_slice);
    });

    let active_hdr: &mut Vec<[f32; 3]> = if sampling == 1 {
        cache.hdr_down = Vec::new();
        &mut cache.hdr_full
    } else {
        downsample_hdr_into(
            &cache.hdr_full,
            render_width,
            render_height,
            sampling,
            base_width,
            base_height,
            &mut cache.hdr_down,
        );
        &mut cache.hdr_down
    };

    let final_hdr: &mut Vec<[f32; 3]> = if base_width != out_width || base_height != out_height {
        resample_bilinear_hdr_into(
            active_hdr,
            base_width,
            base_height,
            out_width,
            out_height,
            &mut cache.hdr_scaled,
        );
        &mut cache.hdr_scaled
    } else {
        cache.hdr_scaled = Vec::new();
        active_hdr
    };

    if settings.bloom > 0.0 && out_width >= 8 && out_height >= 8 {
        apply_bloom_cached(
            final_hdr,
            out_width,
            out_height,
            settings.bloom_threshold,
            settings.bloom,
            settings.anamorphic,
            &mut cache.bloom_bright,
            &mut cache.bloom_temp,
        );
    } else {
        cache.bloom_bright = Vec::new();
        cache.bloom_temp = Vec::new();
    }

    postprocess_tonemap_into(final_hdr, out_width, out_height, &settings, &mut cache.pixels);

    let pixels = if settings.fxaa && out_width >= 4 && out_height >= 4 {
        apply_fxaa_into(&cache.pixels, out_width, out_height, &mut cache.fxaa_dst);
        std::mem::take(&mut cache.fxaa_dst)
    } else {
        let out = std::mem::take(&mut cache.pixels);
        cache.fxaa_dst = Vec::new();
        out
    };

    Frame {
        width: out_width,
        height: out_height,
        pixels,
        triangles: tri_count,
    }
}

/// Shades one sample. `visibility` is the shadow term in `0..=1`.
pub fn shade(
    point: Vec3,
    normal: Vec3,
    material: Material,
    light: &Light,
    eye: Vec3,
    visibility: f32,
) -> [f32; 3] {
    shade_full(point, normal, material, light, eye, visibility, 1.0, None, false, true, &[])
}

/// Deterministic 2D hash for procedural clouds and subtle micro-detail.
fn hash2(ix: i32, iy: i32) -> f32 {
    let mut n = (ix.wrapping_mul(374_761_393)) ^ (iy.wrapping_mul(668_265_263));
    n = (n ^ (n >> 13)).wrapping_mul(1_274_126_177);
    ((n ^ (n >> 16)) as u32) as f32 / (u32::MAX as f32)
}

fn value_noise(x: f32, y: f32) -> f32 {
    let ix = x.floor() as i32;
    let iy = y.floor() as i32;
    let fx = x - x.floor();
    let fy = y - y.floor();
    let ux = fx * fx * (3.0 - 2.0 * fx);
    let uy = fy * fy * (3.0 - 2.0 * fy);
    let a = hash2(ix, iy);
    let b = hash2(ix + 1, iy);
    let c = hash2(ix, iy + 1);
    let d = hash2(ix + 1, iy + 1);
    a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy
}

fn fbm_oct(mut x: f32, mut y: f32, octaves: usize) -> f32 {
    let mut sum = 0.0;
    let mut amp = 0.5;
    for _ in 0..octaves {
        sum += amp * value_noise(x, y);
        x = x * 2.03 + 17.1;
        y = y * 2.01 - 11.3;
        amp *= 0.5;
    }
    sum
}

/// Physically inspired procedural sky dome with Rayleigh gradient, warm Mie
/// horizon scatter, glowing sun disk, and layered fBM volumetric-style clouds.
fn sample_sky(dir: Vec3, light: &Light, clouds: bool) -> [f32; 3] {
    let d = dir.normalized();
    let sun = light.direction.normalized();
    let sun_dot = d.dot(sun).max(0.0);

    if d.y < 0.0 {
        let t = (-d.y * 2.8).clamp(0.0, 1.0).sqrt();
        let ground = [
            light.ambient[0] * 0.85 + light.color[0] * light.intensity * 0.04,
            light.ambient[1] * 0.85 + light.color[1] * light.intensity * 0.04,
            light.ambient[2] * 0.90 + light.color[2] * light.intensity * 0.04,
        ];
        return [
            light.sky_bottom[0] * 0.65 * (1.0 - t) + ground[0] * t,
            light.sky_bottom[1] * 0.65 * (1.0 - t) + ground[1] * t,
            light.sky_bottom[2] * 0.65 * (1.0 - t) + ground[2] * t,
        ];
    }

    let elev = d.y.clamp(0.0, 1.0).sqrt();
    let mut sky = [
        light.sky_bottom[0] * (1.0 - elev) + light.sky_top[0] * elev,
        light.sky_bottom[1] * (1.0 - elev) + light.sky_top[1] * elev,
        light.sky_bottom[2] * (1.0 - elev) + light.sky_top[2] * elev,
    ];

    // Fast integer powers replace expensive `powf` in the per-pixel sky loop.
    let one_m = 1.0 - d.y;
    let h2 = one_m * one_m;
    let horizon_band = h2 * h2;
    let sd2 = sun_dot * sun_dot;
    let sd4 = sd2 * sd2;
    let sd8 = sd4 * sd4;
    let sd64 = { let s16 = sd8 * sd8; let s32 = s16 * s16; s32 * s32 };
    let mie = sd8 * sd2 * 0.35 + sd64 * 0.85 + horizon_band * sd2 * 0.45;
    let sun_disk = if sun_dot > 0.9985 {
        let s = ((sun_dot - 0.9985) / 0.0014).min(1.0);
        s * s * 5.2
    } else {
        0.0
    };
    for c in 0..3 {
        sky[c] += light.color[c] * (mie * 0.65 + sun_disk);
    }

    // Subtle multi-magnitude night starfield on dark zenith skies (Midnight / Cyber Dusk).
    let zenith_lum = 0.2126 * light.sky_top[0] + 0.7152 * light.sky_top[1] + 0.0722 * light.sky_top[2];
    if zenith_lum < 0.065 && d.y > 0.06 {
        let su = d.x / (d.y + 0.25) * 48.0;
        let sv = d.z / (d.y + 0.25) * 48.0;
        let ix = su.floor() as i32;
        let iy = sv.floor() as i32;
        let h = hash2(ix, iy);
        if h > 0.990 {
            let fx = (su - su.floor()) - 0.5;
            let fy = (sv - sv.floor()) - 0.5;
            let dist2 = fx * fx + fy * fy;
            if dist2 < 0.08 {
                let falloff = (1.0 - dist2 / 0.08).powi(3);
                let night_vis = ((0.065 - zenith_lum) / 0.055).clamp(0.0, 1.0)
                    * ((d.y - 0.06) / 0.22).clamp(0.0, 1.0);
                let mag = (0.7 + 1.8 * ((h - 0.990) / 0.010)) * falloff * night_vis;
                let tint = hash2(ix + 19, iy - 7);
                sky[0] += mag * (0.85 + 0.25 * tint);
                sky[1] += mag * 0.92;
                sky[2] += mag * (1.10 - 0.25 * tint);
            }
        }
    }

    // Layered procedural fBM clouds with sun silver-lining (3+2+1 octaves for speed).
    if clouds && d.y > 0.03 {
        let proj = 1.0 / (d.y + 0.14);
        let u = d.x * proj * 1.15 + 3.4;
        let v = d.z * proj * 1.15 - 1.7;
        let density = fbm_oct(u, v, 3);
        let detail = fbm_oct(u * 2.1 + 5.2, v * 2.1 - 3.8, 2);
        let raw = density * 0.72 + detail * 0.28;
        let fade = ((d.y - 0.03) / 0.22).clamp(0.0, 1.0);
        let coverage = ((raw - 0.47) / 0.30).clamp(0.0, 1.0) * fade;
        if coverage > 0.001 {
            let sun_step = value_noise(u + sun.x * 0.22, v + sun.z * 0.22);
            let lit = (0.45 + 0.85 * (0.55 - sun_step + sun_dot * 0.45)).clamp(0.2, 1.35);
            let rim = sd8 * 0.9 * (1.0 - coverage * 0.6);
            for c in 0..3 {
                let cloud_col = (light.ambient[c] * 1.9 + light.color[c] * light.intensity * 0.34) * lit
                    + light.color[c] * rim * 0.45;
                sky[c] = sky[c] * (1.0 - coverage * 0.72) + cloud_col * (coverage * 0.72);
            }
        }
    }
    sky
}

/// Fast direct shading used for secondary reflection bounce hits.
fn shade_secondary(hit_point: Vec3, hit_normal: Vec3, mat: Material, light: &Light, occluders: &Occluders, view_dir: Vec3, _clouds: bool) -> [f32; 3] {
    let n = hit_normal.normalized();
    let l = light.direction.normalized();
    let n_l = n.dot(l).max(0.0);
    let vis = if n_l > 0.0 && !occluders.occluded(hit_point.add(n.scale(0.02)), l, f32::INFINITY) {
        1.0
    } else {
        0.0
    };
    let h = l.add(view_dir).normalized();
    let n_h = n.dot(h).max(0.0);
    let rough = mat.roughness.clamp(0.05, 1.0);
    let metal = mat.metallic.clamp(0.0, 1.0);
    let spec = n_h.powf(2.0 / (rough * rough).max(0.01)) * (0.15 + 0.85 * metal);
    let hemi = 0.5 * n.y + 0.5;
    // Skip procedural cloud octaves inside glossy reflection bounces for smooth FPS.
    let sky_env = sample_sky(n.scale(2.0 * n.dot(view_dir)).sub(view_dir), light, false);
    let mut out = [0.0f32; 3];
    for c in 0..3 {
        let albedo = mat.color[c];
        let direct = (albedo * (1.0 - metal) + (0.04 + albedo * metal) * spec) * light.color[c] * light.intensity * n_l * vis;
        let ambient = albedo * light.ambient[c] * (1.3 + 1.4 * hemi) * (1.0 - metal);
        let env = sky_env[c] * (0.04 + (albedo - 0.04) * metal) * (1.0 - rough * 0.6);
        out[c] = direct + ambient + env + albedo * mat.emissive * 2.1;
    }
    out
}

/// Evaluates procedural world-space surface patterns (albedo, roughness, clearcoat,
/// and analytic micro-normal bump perturbation) with zero texture memory cost.
fn apply_surface_pattern(point: Vec3, normal: Vec3, material: &mut Material) -> Vec3 {
    match material.pattern {
        SurfacePattern::Solid => normal,
        SurfacePattern::GridTile => {
            let (u, v) = if normal.y.abs() > 0.7 {
                (point.x * 0.5, point.z * 0.5)
            } else if normal.x.abs() > 0.7 {
                (point.z * 0.5, point.y * 0.5)
            } else {
                (point.x * 0.5, point.y * 0.5)
            };
            let fu = u - u.floor();
            let fv = v - v.floor();
            let edge_u = fu.min(1.0 - fu);
            let edge_v = fv.min(1.0 - fv);
            let seam = (edge_u.min(edge_v) / 0.032).clamp(0.0, 1.0);
            let tile_id = hash2(u.floor() as i32, v.floor() as i32);
            let wet = value_noise(point.x * 0.42 + 4.1, point.z * 0.42 - 2.3);
            let shade = 0.80 + 0.14 * tile_id;
            for c in 0..3 {
                material.color[c] *= shade * (0.48 + 0.52 * seam);
            }
            if wet > 0.60 && normal.y > 0.7 {
                let puddle = ((wet - 0.60) / 0.25).clamp(0.0, 1.0);
                material.roughness = material.roughness * (1.0 - puddle) + 0.08 * puddle;
                material.clearcoat = material.clearcoat.max(0.75 * puddle);
            } else {
                material.roughness = (material.roughness + (1.0 - seam) * 0.35 + (tile_id - 0.5) * 0.12).clamp(0.06, 1.0);
            }
            if seam < 0.99 && normal.y.abs() > 0.7 {
                let bx = if edge_u < 0.032 { if fu < 0.5 { 0.35 } else { -0.35 } } else { 0.0 };
                let bz = if edge_v < 0.032 { if fv < 0.5 { 0.35 } else { -0.35 } } else { 0.0 };
                Vec3::new(normal.x + bx, normal.y, normal.z + bz).normalized()
            } else {
                normal
            }
        }
        SurfacePattern::BrushedMetal => {
            let coord = if normal.y.abs() > 0.7 { point.x } else { point.x + point.z };
            let streak = value_noise(coord * 2.4, point.y * 18.0 + point.z * 18.0);
            let fine = value_noise(coord * 5.2 + 9.0, point.z * 28.0 + point.y * 28.0);
            let grain = 0.86 + 0.22 * (streak * 0.65 + fine * 0.35);
            for c in 0..3 {
                material.color[c] *= grain;
            }
            material.roughness = (material.roughness + (streak - 0.5) * 0.18).clamp(0.05, 1.0);
            normal
        }
        SurfacePattern::Asphalt => {
            let grit = value_noise(point.x * 11.5, point.z * 11.5);
            let coarse = value_noise(point.x * 3.1 + 7.4, point.z * 3.1 - 5.2);
            let puddle = ((value_noise(point.x * 0.45 - 2.0, point.z * 0.45 + 3.0) - 0.56) / 0.24).clamp(0.0, 1.0);
            let mul = (0.76 + 0.24 * coarse + 0.12 * grit) * (1.0 - 0.28 * puddle);
            for c in 0..3 {
                material.color[c] *= mul;
            }
            material.roughness = (0.76 + 0.16 * grit) * (1.0 - puddle) + 0.06 * puddle;
            material.clearcoat = material.clearcoat.max(0.85 * puddle);
            let nx = (grit - 0.5) * 0.14 * (1.0 - puddle);
            let nz = (coarse - 0.5) * 0.14 * (1.0 - puddle);
            Vec3::new(normal.x + nx, normal.y, normal.z + nz).normalized()
        }
        SurfacePattern::CarbonWeave => {
            let u = (point.x + point.z * 0.35) * 10.0;
            let v = (point.y + point.z * 0.95) * 10.0;
            let cell_u = u - u.floor();
            let cell_v = v - v.floor();
            let parity = ((u.floor() as i32 + v.floor() as i32) & 1) == 0;
            let wave = if parity { (cell_u * std::f32::consts::TAU).sin() } else { (cell_v * std::f32::consts::TAU).sin() };
            let shade = 0.72 + 0.34 * (0.5 + 0.5 * wave);
            for c in 0..3 {
                material.color[c] *= shade;
            }
            material.roughness = (0.28 + 0.22 * (0.5 - 0.5 * wave)).clamp(0.08, 0.8);
            material.clearcoat = material.clearcoat.max(0.70);
            Vec3::new(normal.x + wave * 0.08, normal.y, normal.z - wave * 0.08).normalized()
        }
        SurfacePattern::Marble => {
            let swirl = fbm_oct(point.x * 0.9 + 2.0, point.z * 0.9 + point.y * 0.7, 3);
            let vein = ((point.x * 1.4 + point.z * 1.1 + swirl * 4.5).sin() * 0.5 + 0.5).powi(5);
            let factor = 1.0 - vein * 0.42;
            for c in 0..3 {
                material.color[c] *= factor;
            }
            material.roughness = (material.roughness * 0.65 + vein * 0.14).clamp(0.05, 0.65);
            material.clearcoat = material.clearcoat.max(0.60);
            normal
        }
    }
}

/// Cook-Torrance PBR shading — GGX distribution, Smith-Schlick geometry,
/// Schlick Fresnel, dielectric clearcoat lobe, procedural micro-surface
/// patterns, real-time colored local point lights, sky IBL, aerial fog with
/// volumetric Mie sun-shaft glow, and optional ray-traced glossy reflections.
#[allow(clippy::too_many_arguments)]
fn shade_full(
    point: Vec3,
    normal: Vec3,
    mut material: Material,
    light: &Light,
    eye: Vec3,
    visibility: f32,
    occlusion: f32,
    occluders: Option<&Occluders>,
    reflections: bool,
    clouds: bool,
    point_lights: &[PointLight],
) -> [f32; 3] {
    let base_n = normal.normalized();
    let n = apply_surface_pattern(point, base_n, &mut material);
    let l = light.direction.normalized();
    let to_eye = eye.sub(point);
    let v = to_eye.normalized();
    let h = l.add(v).normalized();

    let n_l = n.dot(l).max(0.0);
    let n_v = n.dot(v).max(1e-4);
    let n_h = n.dot(h).max(0.0);
    let v_h = v.dot(h).max(0.0);

    let roughness = material.roughness.clamp(0.05, 1.0);
    let metallic = material.metallic.clamp(0.0, 1.0);
    let clearcoat = material.clearcoat.clamp(0.0, 1.0);
    let alpha2 = roughness.powi(4);
    let d = n_h * n_h * (alpha2 - 1.0) + 1.0;
    let distribution = alpha2 / (std::f32::consts::PI * d * d).max(1e-7);
    let k = (roughness + 1.0).powi(2) / 8.0;
    let geometry = (n_v / (n_v * (1.0 - k) + k)) * (n_l / (n_l * (1.0 - k) + k));
    let lobe = std::f32::consts::PI * distribution * geometry / (4.0 * n_v * n_l + 1e-4);
    let energy_comp = 1.0 + roughness * roughness * 0.25 * metallic;

    let coat_spec = if clearcoat > 0.01 {
        let ca2 = 0.0022;
        let cd = n_h * n_h * (ca2 - 1.0) + 1.0;
        let cdist = ca2 / (std::f32::consts::PI * cd * cd).max(1e-7);
        let cfres = 0.04 + 0.96 * (1.0 - v_h).powi(5);
        (cdist * cfres * clearcoat * 0.35).min(6.0)
    } else {
        0.0
    };

    let reflected = n.scale(2.0 * n.dot(v)).sub(v).normalized();
    let sky_env = sample_sky(reflected, light, clouds);
    let sharp = (1.0 - roughness).max(clearcoat * 0.78);
    let hemisphere = 0.5 * n.y + 0.5;
    let distance = to_eye.length();

    let rt_refl = if reflections && (metallic > 0.14 || roughness < 0.44 || clearcoat > 0.35) {
        occluders.and_then(|occ| {
            occ.closest_hit(point.add(n.scale(0.025)), reflected, 60.0)
                .map(|hit| shade_secondary(hit.point, hit.normal, hit.material, light, occ, reflected.scale(-1.0), clouds))
        })
    } else {
        None
    };

    let mut color = [0.0f32; 3];
    for channel in 0..3 {
        let albedo = material.color[channel];
        let f0 = 0.04 + (albedo - 0.04) * metallic;
        let fresnel = f0 + (1.0 - f0) * (1.0 - v_h).powi(5);
        let diffuse_weight = (1.0 - fresnel) * (1.0 - metallic);
        let radiance = light.color[channel] * light.intensity * n_l * visibility.clamp(0.0, 1.0);
        let direct = (diffuse_weight * albedo + fresnel * lobe * energy_comp + coat_spec) * radiance;

        let ambient = light.ambient[channel];
        let ground_bounce = light.color[channel] * light.intensity * 0.09 * (1.0 - hemisphere);
        let fill_dot = (n.dot(l.scale(-1.0)) * 0.5 + 0.5).max(0.0);
        let sky_hemi = ambient * (1.65 + 1.45 * hemisphere + 0.35 * fill_dot) + ground_bounce;
        let indirect_diffuse = albedo * sky_hemi * (1.0 - 0.65 * metallic);

        let mirror = match rt_refl {
            Some(bounce) => bounce[channel] * sharp + sky_env[channel] * (1.0 - sharp) * 0.45,
            None => sky_env[channel],
        };
        let environment = mirror * sharp + sky_hemi * (1.0 - sharp);
        let grazing = f0.max(sharp);
        let env_fresnel = f0 + (grazing - f0) * (1.0 - n_v).powi(5);
        let indirect_specular = environment * (env_fresnel + clearcoat * 0.14 * (1.0 - n_v).powi(3)) * (1.0 - 0.25 * roughness);
        // Subtle atmospheric rim edge separation from the primary directional light.
        let rim = (1.0 - n_v).powi(3) * (0.25 + 0.75 * fill_dot) * light.color[channel] * 0.11 * visibility.max(0.25);
        let emissive_hdr = albedo * material.emissive * 2.15;

        color[channel] = direct + (indirect_diffuse + indirect_specular) * (0.45 + 0.55 * occlusion) + rim + emissive_hdr;
    }

    for pl in point_lights {
        let to_l = pl.position.sub(point);
        let dist2 = to_l.dot(to_l);
        let r2 = pl.radius * pl.radius;
        if dist2 >= r2 {
            continue;
        }
        let dist = dist2.sqrt().max(1e-4);
        let pl_dir = to_l.scale(1.0 / dist);
        let pn_l = n.dot(pl_dir).max(0.0);
        if pn_l <= 0.0 {
            continue;
        }
        let ratio = dist2 / r2;
        let window = (1.0 - ratio * ratio).max(0.0);
        let atten = pl.intensity * (window * window) / (dist2 + 0.32);
        let ph = pl_dir.add(v).normalized();
        let pn_h = n.dot(ph).max(0.0);
        let pd = pn_h * pn_h * (alpha2 - 1.0) + 1.0;
        let pl_spec = (alpha2 / (std::f32::consts::PI * pd * pd).max(1e-7)) * (0.28 + 0.72 * metallic);
        let spec_clamped = pl_spec.min(14.0);
        let coat_pl = if clearcoat > 0.01 {
            let ca2 = 0.004;
            let cd = pn_h * pn_h * (ca2 - 1.0) + 1.0;
            ((ca2 / (std::f32::consts::PI * cd * cd).max(1e-7)) * 0.12 * clearcoat).min(8.0)
        } else {
            0.0
        };
        for c in 0..3 {
            let albedo = material.color[c];
            let diff = albedo * (1.0 - metallic * 0.82) * pn_l;
            let tint = 0.04 + (albedo - 0.04) * metallic;
            color[c] += pl.color[c] * atten * (diff + (tint * spec_clamped + coat_pl) * pn_l);
        }
    }

    if light.fog_density > 0.0 {
        let view_dir = v.scale(-1.0);
        let sun_scatter = view_dir.dot(l).max(0.0);
        let sd2 = sun_scatter * sun_scatter;
        let god_ray = sd2 * sd2 * sd2 * 0.42;
        let height_factor = (-point.y.max(0.0) * 0.06).exp();
        let fog = (1.0 - (-light.fog_density * distance * distance * (0.65 + 0.55 * height_factor)).exp()).clamp(0.0, 1.0);
        for channel in 0..3 {
            let fog_col = light.fog[channel] + light.color[channel] * god_ray;
            color[channel] = color[channel] * (1.0 - fog) + fog_col * fog;
        }
    }
    color
}

/// ACES-style tone map followed by an sRGB transfer function.
pub fn tonemap(color: [f32; 3], exposure: f32) -> [u8; 4] {
    let mut out = [0u8, 0, 0, 255];
    for channel in 0..3 {
        let x = (color[channel] * exposure).max(0.0);
        let a = 2.51;
        let b = 0.03;
        let c = 2.43;
        let d = 0.59;
        let e = 0.14;
        let mapped = (x * (a * x + b) / (x * (c * x + d) + e)).clamp(0.0, 1.0);
        let encoded = if mapped <= 0.003_130_8 {
            12.92 * mapped
        } else {
            1.055 * mapped.powf(1.0 / 2.4) - 0.055
        };
        out[channel] = (encoded.clamp(0.0, 1.0) * 255.0).round() as u8;
    }
    out
}

/// The sky colour for a vertical position in `0..=1` (0 = top row).
pub fn sky_color(light: &Light, exposure: f32, vertical: f32) -> [u8; 4] {
    let t = vertical.clamp(0.0, 1.0);
    let color = [
        light.sky_top[0] * (1.0 - t) + light.sky_bottom[0] * t,
        light.sky_top[1] * (1.0 - t) + light.sky_bottom[1] * t,
        light.sky_top[2] * (1.0 - t) + light.sky_bottom[2] * t,
    ];
    tonemap(color, exposure)
}

/// A world-space triangle ready for the rasteriser.
#[derive(Clone, Copy, Debug)]
struct Triangle {
    // view-space positions
    va: Vec3,
    vb: Vec3,
    vc: Vec3,
    // view-space normals
    na: Vec3,
    nb: Vec3,
    nc: Vec3,
    // screen-space positions in render resolution
    sa: [f32; 2],
    sb: [f32; 2],
    sc: [f32; 2],
    inv_area: f32,
    // texture coordinates and estimated mipmap level
    uv: [[f32; 2]; 3],
    lod: f32,
    material: Material,
}

/// Everything a worker band needs.
#[derive(Clone, Copy)]
struct Band {
    width: usize,
    height: usize,
    row_start: usize,
    row_end: usize,
    eye: Vec3,
    right: Vec3,
    up: Vec3,
    forward: Vec3,
    focal: f32,
    light: Light,
    light_dir: Vec3,
    neg_light_dir: Vec3,
    shadows: bool,
    sampling: usize,
    ambient_occlusion: u32,
    reflections: bool,
    clouds: bool,
    time: f32,
}


fn mul(a: Vec3, b: Vec3) -> Vec3 {
    Vec3::new(a.x * b.x, a.y * b.y, a.z * b.z)
}


fn resolve_threads(requested: usize, rows: usize) -> usize {
    let threads = if requested == 0 {
        let avail = std::thread::available_parallelism()
            .map(|value| value.get())
            .unwrap_or(1);
        // Reserve one logical thread on 6+ thread machines so OS/UI/GPU/audio
        // stay responsive and frame pacing remains steady.
        if avail >= 6 { avail - 1 } else { avail }.min(8)
    } else {
        requested
    };
    threads.clamp(1, rows.max(1))
}

/// World → view for one point.
fn to_view(point: Vec3, eye: Vec3, right: Vec3, up: Vec3, forward: Vec3) -> Vec3 {
    let relative = point.sub(eye);
    Vec3::new(
        relative.dot(right),
        relative.dot(up),
        relative.dot(forward),
    )
}

/// View → screen for one point; `None` when it is behind the near plane.
fn to_screen(
    view: Vec3,
    width: usize,
    height: usize,
    focal: f32,
) -> Option<[f32; 2]> {
    if view.z < NEAR_PLANE {
        return None;
    }
    let aspect = width as f32 / height.max(1) as f32;
    let x = view.x / (view.z * focal * aspect);
    let y = view.y / (view.z * focal);
    Some([
        (x * 0.5 + 0.5) * width as f32,
        (0.5 - y * 0.5) * height as f32,
    ])
}

fn prepare_triangles_into(
    scene: &Scene,
    camera: &Camera,
    width: usize,
    height: usize,
    triangles: &mut Vec<Triangle>,
) {
    triangles.clear();
    let eye = camera.eye();
    let (right, up, forward) = camera.basis();
    let focal = (camera.fov_y * 0.5).tan();
    let zero_cv = (Vec3::default(), Vec3::default(), [0.0f32; 2]);

    for instance in &scene.instances {
        let Some(mesh) = scene.meshes.get(instance.mesh) else {
            continue;
        };
        let tex_dims = instance
            .material
            .texture
            .and_then(|id| scene.textures.get(id as usize))
            .map(|texture| {
                let (tw, th) = texture.size();
                (tw * th) as f32
            });
        for face in mesh.indices.chunks(3) {
            if face.len() < 3 {
                continue;
            }
            let mut polygon = [zero_cv; 3];
            let mut poly_len = 0usize;
            for (corner_i, &index) in face.iter().enumerate() {
                let Some(vertex) = mesh.vertices.get(index as usize) else {
                    continue;
                };
                let scaled = mul(vertex.position, instance.scale);
                let rotated = scaled.rotate(instance.rotation);
                let world = rotated.add(instance.position);
                let normal = vertex.normal.rotate(instance.rotation).normalized();
                let uv = mesh
                    .uvs
                    .get(index as usize)
                    .copied()
                    .unwrap_or([corner_i as f32 * 0.5, 0.0]);
                polygon[poly_len] = (to_view(world, eye, right, up, forward), normal, uv);
                poly_len += 1;
            }
            if poly_len < 3 {
                continue;
            }
            let (clipped, clip_len) = clip_near_stack(&polygon[..poly_len]);
            if clip_len < 3 {
                continue;
            }
            let anchor = clipped[0];
            for index in 1..clip_len - 1 {
                let a = anchor;
                let b = clipped[index];
                let c = clipped[index + 1];
                let (Some(sa), Some(sb), Some(sc)) = (
                    to_screen(a.0, width, height, focal),
                    to_screen(b.0, width, height, focal),
                    to_screen(c.0, width, height, focal),
                ) else {
                    continue;
                };
                let area = edge(sa, sb, sc);
                if area.abs() < 1e-6 {
                    continue;
                }
                let inv_area = 1.0 / area;
                let uv = [a.2, b.2, c.2];
                let lod = tex_dims.map_or(0.0, |tex_area| {
                    let texels = edge(uv[0], uv[1], uv[2]).abs() * tex_area;
                    0.5 * (texels / area.abs().max(1e-6)).max(1.0).log2()
                });
                triangles.push(Triangle {
                    va: a.0,
                    vb: b.0,
                    vc: c.0,
                    na: a.1,
                    nb: b.1,
                    nc: c.1,
                    sa,
                    sb,
                    sc,
                    inv_area,
                    uv,
                    lod,
                    material: instance.material,
                });
            }
        }
    }
}

/// View-space position, view-space normal, and texture coordinate.
type ClipVertex = (Vec3, Vec3, [f32; 2]);

fn clip_near_stack(polygon: &[ClipVertex]) -> ([ClipVertex; 8], usize) {
    let mut output = [(Vec3::default(), Vec3::default(), [0.0f32; 2]); 8];
    let mut count = 0usize;
    let n = polygon.len();
    for index in 0..n {
        let current = polygon[index];
        let next = polygon[(index + 1) % n];
        let current_inside = current.0.z >= NEAR_PLANE;
        let next_inside = next.0.z >= NEAR_PLANE;
        if current_inside && count < 8 {
            output[count] = current;
            count += 1;
        }
        if current_inside != next_inside && count < 8 {
            let t = (NEAR_PLANE - current.0.z) / (next.0.z - current.0.z);
            let mut position = lerp(current.0, next.0, t);
            position.z = NEAR_PLANE;
            let normal = lerp(current.1, next.1, t).normalized();
            let uv = [
                current.2[0] + (next.2[0] - current.2[0]) * t,
                current.2[1] + (next.2[1] - current.2[1]) * t,
            ];
            output[count] = (position, normal, uv);
            count += 1;
        }
    }
    (output, count)
}

#[cfg(test)]
fn clip_near(polygon: &[ClipVertex]) -> Vec<ClipVertex> {
    let (out, len) = clip_near_stack(polygon);
    out[..len].to_vec()
}

fn lerp(a: Vec3, b: Vec3, t: f32) -> Vec3 {
    Vec3::new(
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
    )
}

fn edge(a: [f32; 2], b: [f32; 2], c: [f32; 2]) -> f32 {
    (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
}

/// Marks a sample that no triangle covers.
const NO_TRIANGLE: usize = usize::MAX;

/// Screen-space barycentric weights of `sample` inside `triangle`.
fn barycentric(triangle: &Triangle, inv_area: f32, sample: [f32; 2]) -> [f32; 3] {
    [
        edge(triangle.sb, triangle.sc, sample) * inv_area,
        edge(triangle.sc, triangle.sa, sample) * inv_area,
        edge(triangle.sa, triangle.sb, sample) * inv_area,
    ]
}

fn render_band_into(
    band: Band,
    triangles: &[Triangle],
    textures: &[Arc<Texture>],
    shader_graphs: &[crate::shadergraph::ShaderGraph],
    point_lights: &[PointLight],
    occluders: Option<&Occluders>,
    hdr: &mut [[f32; 3]],
) {
    let width = band.width;
    let rows = band.row_end.saturating_sub(band.row_start);
    let len = rows * width;

    STRIP_SCRATCH.with(|cell| {
        let mut borrow = cell.borrow_mut();
        let (depth, visible) = &mut *borrow;
        depth.clear();
        resize_bounded(depth, len, f32::INFINITY);
        visible.clear();
        resize_bounded(visible, len, NO_TRIANGLE);

        let aspect = width as f32 / band.height.max(1) as f32;
        let inv_h = 1.0 / band.height.max(1) as f32;
        let inv_w = 1.0 / width.max(1) as f32;
        let f_aspect = band.focal * aspect;
        for y in band.row_start..band.row_end {
            let ny = (1.0 - 2.0 * (y as f32 + 0.5) * inv_h) * band.focal;
            let row_offset = (y - band.row_start) * width;
            let row_dir = band.forward.add(band.up.scale(ny));
            for x in 0..width {
                let nx = (2.0 * (x as f32 + 0.5) * inv_w - 1.0) * f_aspect;
                let ray = row_dir.add(band.right.scale(nx));
                hdr[row_offset + x] = sample_sky(ray, &band.light, band.clouds);
            }
        }

        // Pass 1: incremental edge-function rasterizer into L2-resident strip buffers.
        let wf = width as f32;
        for (id, triangle) in triangles.iter().enumerate() {
            let min_xf = triangle.sa[0].min(triangle.sb[0]).min(triangle.sc[0]).floor();
            let max_xf = triangle.sa[0].max(triangle.sb[0]).max(triangle.sc[0]).ceil();
            if max_xf < 0.0 || min_xf >= wf {
                continue;
            }
            let min_yf = triangle.sa[1].min(triangle.sb[1]).min(triangle.sc[1]).floor();
            let max_yf = triangle.sa[1].max(triangle.sb[1]).max(triangle.sc[1]).ceil();
            let r_start = band.row_start as f32;
            let r_end = band.row_end as f32;
            if max_yf < r_start || min_yf >= r_end {
                continue;
            }
            let min_x = min_xf.clamp(0.0, wf - 1.0) as usize;
            let max_x = max_xf.clamp(0.0, wf - 1.0) as usize;
            let min_y = min_yf.max(r_start).min(r_end - 1.0) as usize;
            let max_y = max_yf.max(r_start).min(r_end - 1.0) as usize;
            if min_x > max_x || min_y > max_y {
                continue;
            }

            let inv_area = triangle.inv_area;
            let inv_za = 1.0 / triangle.va.z;
            let inv_zb = 1.0 / triangle.vb.z;
            let inv_zc = 1.0 / triangle.vc.z;
            let dw0_dx = (triangle.sb[1] - triangle.sc[1]) * inv_area;
            let dw1_dx = (triangle.sc[1] - triangle.sa[1]) * inv_area;
            let dw2_dx = (triangle.sa[1] - triangle.sb[1]) * inv_area;
            let start_x = min_x as f32 + 0.5;
            for y in min_y..=max_y {
                let py = y as f32 + 0.5;
                let row_offset = (y - band.row_start) * width;
                let sample = [start_x, py];
                let mut w0 = edge(triangle.sb, triangle.sc, sample) * inv_area;
                let mut w1 = edge(triangle.sc, triangle.sa, sample) * inv_area;
                let mut w2 = edge(triangle.sa, triangle.sb, sample) * inv_area;
                for x in min_x..=max_x {
                    if w0 >= 0.0 && w1 >= 0.0 && w2 >= 0.0 {
                        let iz = w0 * inv_za + w1 * inv_zb + w2 * inv_zc;
                        if iz > 0.0 && iz.is_finite() {
                            let z = 1.0 / iz;
                            let slot = row_offset + x;
                            if z < depth[slot] {
                                depth[slot] = z;
                                visible[slot] = id;
                            }
                        }
                    }
                    w0 += dw0_dx;
                    w1 += dw1_dx;
                    w2 += dw2_dx;
                }
            }
        }

        // Pass 2: shade each visible pixel exactly once.
        let sampling = band.sampling;
        let inv_sampling_sq = 1.0 / (sampling * sampling) as f32;
        for row in 0..rows {
            let y = band.row_start + row;
            let py = y as f32 + 0.5;
            let ign_y = 0.005_837_15 * y as f32;
            let y_sub = sampling * (y % sampling);
            let row_base = row * width;
            for x in 0..width {
                let slot = row_base + x;
                let id = visible[slot];
                if id == NO_TRIANGLE {
                    continue;
                }
                let triangle = &triangles[id];
                let sample = [x as f32 + 0.5, py];
                let [w0, w1, w2] = barycentric(triangle, triangle.inv_area, sample);
                let z = depth[slot];

                let inv_za = w0 / triangle.va.z;
                let inv_zb = w1 / triangle.vb.z;
                let inv_zc = w2 / triangle.vc.z;
                let x_view = (inv_za * triangle.va.x + inv_zb * triangle.vb.x + inv_zc * triangle.vc.x) * z;
                let y_view = (inv_za * triangle.va.y + inv_zb * triangle.vb.y + inv_zc * triangle.vc.y) * z;
                let normal = Vec3::new(
                    (inv_za * triangle.na.x + inv_zb * triangle.nb.x + inv_zc * triangle.nc.x) * z,
                    (inv_za * triangle.na.y + inv_zb * triangle.nb.y + inv_zc * triangle.nc.y) * z,
                    (inv_za * triangle.na.z + inv_zb * triangle.nb.z + inv_zc * triangle.nc.z) * z,
                )
                .normalized();

                let world = band
                    .eye
                    .add(band.right.scale(x_view))
                    .add(band.up.scale(y_view))
                    .add(band.forward.scale(z));

                let ign = (52.982_918 * (0.067_110_56 * x as f32 + ign_y).fract()).fract();
                let sub = ((x % sampling) + y_sub) as f32 * inv_sampling_sq;
                let turn = (ign + sub).fract();
                let visibility = match occluders {
                    Some(occluders) if band.shadows => {
                        let rays = band
                            .light
                            .shadow_samples
                            .clamp(1, 8)
                            .div_ceil(sampling as u32);
                        shadow_visibility(world, normal, occluders, &band.light, rays, turn)
                    }
                    _ => 1.0,
                };
                let occlusion = match occluders {
                    Some(occluders) if band.ambient_occlusion > 0 => {
                        ambient_visibility(world, normal, occluders, band.ambient_occlusion, turn)
                    }
                    _ => 1.0,
                };
                let mut material = triangle.material;
                if let Some(graph) = material.shader_graph.and_then(|id| shader_graphs.get(id as usize)) {
                    let view = band.eye.sub(world).normalized();
                    let compiled = graph.compile(&crate::shadergraph::EvalContext {
                        position: [world.x, world.y, world.z],
                        normal: [normal.x, normal.y, normal.z],
                        uv: [0.0, 0.0],
                        time: band.time,
                        view_dir: Some([view.x, view.y, view.z]),
                    });
                    material.color = compiled.color;
                    material.roughness = compiled.roughness;
                    material.metallic = compiled.metallic;
                    material.clearcoat = compiled.clearcoat;
                    material.emissive = compiled.emissive;
                    material.pattern = compiled.pattern;
                }
                if let Some(texture) = material.texture.and_then(|id| textures.get(id as usize)) {
                    let uv = [0, 1].map(|k| {
                        (inv_za * triangle.uv[0][k] + inv_zb * triangle.uv[1][k] + inv_zc * triangle.uv[2][k]) * z
                    });
                    let texel = texture.sample(uv, triangle.lod);
                    for (channel, value) in material.color.iter_mut().zip(texel) {
                        *channel *= value;
                    }
                }
                let _ = (band.light_dir, band.neg_light_dir);
                hdr[slot] = shade_full(
                    world,
                    normal,
                    material,
                    &band.light,
                    band.eye,
                    visibility,
                    occlusion,
                    occluders,
                    band.reflections,
                    band.clouds,
                    point_lights,
                );
            }
        }
    });
}

/// The golden angle: successive turns by it never line up.
const GOLDEN_ANGLE: f32 = 2.399_963;

/// Two unit vectors perpendicular to `n` and to each other.
fn tangent_frame(n: Vec3) -> (Vec3, Vec3) {
    let helper = if n.x.abs() < 0.7 {
        Vec3::new(1.0, 0.0, 0.0)
    } else {
        Vec3::new(0.0, 1.0, 0.0)
    };
    let t = helper.cross(n).normalized();
    (t, n.cross(t))
}

/// Fraction of shadow rays that reach the light from `point`.
///
/// The rays fan out over a small disc standing in for the sun, so penumbrae
/// widen with distance from the occluder instead of being a fixed blur.
fn shadow_visibility(
    point: Vec3,
    normal: Vec3,
    occluders: &Occluders,
    light: &Light,
    samples: u32,
    turn: f32,
) -> f32 {
    let direction = light.direction.normalized();
    // A surface facing away gets no direct light whatever the rays say.
    if normal.dot(direction) <= 0.0 {
        return 0.0;
    }
    let samples = samples.clamp(1, 8);
    let origin = point.add(normal.scale(0.02));
    let (side, side_up) = tangent_frame(direction);
    let mut lit = 0;
    for i in 0..samples {
        let radius = 0.05 * ((i as f32 + 0.5) / samples as f32).sqrt();
        let angle = i as f32 * GOLDEN_ANGLE + turn * std::f32::consts::TAU;
        let ray = direction
            .add(side.scale(radius * angle.cos()))
            .add(side_up.scale(radius * angle.sin()))
            .normalized();
        if !occluders.occluded(origin, ray, f32::INFINITY) {
            lit += 1;
        }
    }
    lit as f32 / samples as f32
}

/// How open the hemisphere above `point` is, from short cosine-weighted rays.
fn ambient_visibility(
    point: Vec3,
    normal: Vec3,
    occluders: &Occluders,
    rays: u32,
    turn: f32,
) -> f32 {
    const RADIUS: f32 = 1.2;
    const STRENGTH: f32 = 0.85;
    let origin = point.add(normal.scale(0.02));
    let (t, b) = tangent_frame(normal);
    let mut hits = 0;
    for i in 0..rays {
        let u = (i as f32 + 0.5) / rays as f32;
        let angle = i as f32 * GOLDEN_ANGLE + turn * std::f32::consts::TAU;
        let r = u.sqrt();
        let ray = t
            .scale(r * angle.cos())
            .add(b.scale(r * angle.sin()))
            .add(normal.scale((1.0 - u).sqrt()))
            .normalized();
        if occluders.occluded(origin, ray, RADIUS) {
            hits += 1;
        }
    }
    1.0 - STRENGTH * hits as f32 / rays as f32
}

fn downsample_hdr_into(
    source: &[[f32; 3]],
    render_width: usize,
    render_height: usize,
    sampling: usize,
    width: usize,
    height: usize,
    out: &mut Vec<[f32; 3]>,
) {
    out.resize(width * height, [0.0; 3]);
    let max_keep = (width * height).saturating_mul(3).max(65_536);
    if out.capacity() > max_keep { out.shrink_to((width * height).max(1024)); }
    let inv = 1.0 / (sampling * sampling) as f32;
    for y in 0..height {
        for x in 0..width {
            let mut sum = [0.0f32; 3];
            for sy in 0..sampling {
                let row = (y * sampling + sy).min(render_height - 1);
                for sx in 0..sampling {
                    let col = (x * sampling + sx).min(render_width - 1);
                    let p = source[row * render_width + col];
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                }
            }
            out[y * width + x] = [sum[0] * inv, sum[1] * inv, sum[2] * inv];
        }
    }
}

fn resample_bilinear_hdr_into(
    source: &[[f32; 3]],
    sw: usize,
    sh: usize,
    dw: usize,
    dh: usize,
    out: &mut Vec<[f32; 3]>,
) {
    resize_bounded(out, dw * dh, [0.0; 3]);
    let sx_scale = sw as f32 / dw as f32;
    let sy_scale = sh as f32 / dh as f32;
    for y in 0..dh {
        let fy = (y as f32 + 0.5) * sy_scale - 0.5;
        let y0 = fy.floor().clamp(0.0, (sh - 1) as f32) as usize;
        let y1 = (y0 + 1).min(sh - 1);
        let wy = (fy - fy.floor()).clamp(0.0, 1.0);
        let row_out = y * dw;
        for x in 0..dw {
            let fx = (x as f32 + 0.5) * sx_scale - 0.5;
            let x0 = fx.floor().clamp(0.0, (sw - 1) as f32) as usize;
            let x1 = (x0 + 1).min(sw - 1);
            let wx = (fx - fx.floor()).clamp(0.0, 1.0);
            let p00 = source[y0 * sw + x0];
            let p10 = source[y0 * sw + x1];
            let p01 = source[y1 * sw + x0];
            let p11 = source[y1 * sw + x1];
            let mut c = [0.0f32; 3];
            for k in 0..3 {
                let top = p00[k] * (1.0 - wx) + p10[k] * wx;
                let bot = p01[k] * (1.0 - wx) + p11[k] * wx;
                c[k] = top * (1.0 - wy) + bot * wy;
            }
            out[row_out + x] = c;
        }
    }
}

/// Separable half-res HDR Gaussian bloom with soft luminance knee, optional
/// cinema horizontal anamorphic flare streak, and reused buffers.
#[allow(clippy::too_many_arguments)]
fn apply_bloom_cached(
    hdr: &mut [[f32; 3]],
    width: usize,
    height: usize,
    threshold: f32,
    strength: f32,
    anamorphic: bool,
    bright: &mut Vec<[f32; 3]>,
    temp: &mut Vec<[f32; 3]>,
) {
    let bw = (width / 2).max(1);
    let bh = (height / 2).max(1);
    resize_bounded(bright, bw * bh, [0.0; 3]);
    let knee = threshold * 0.35 + 1e-4;
    for y in 0..bh {
        let sy = (y * 2).min(height - 1);
        for x in 0..bw {
            let sx = (x * 2).min(width - 1);
            let p = hdr[sy * width + sx];
            let lum = 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
            let soft = (lum - threshold + knee).clamp(0.0, 2.0 * knee);
            let contrib = (soft * soft) / (4.0 * knee);
            let weight = (lum - threshold).max(contrib) / lum.max(1e-4);
            let w = weight.clamp(0.0, 1.0);
            bright[y * bw + x] = [p[0] * w, p[1] * w, p[2] * w];
        }
    }

    const KERNEL: [f32; 5] = [0.06136, 0.24477, 0.38774, 0.24477, 0.06136];
    resize_bounded(temp, bw * bh, [0.0; 3]);
    for _pass in 0..2 {
        for y in 0..bh {
            let row = y * bw;
            for x in 0..bw {
                let mut sum = [0.0f32; 3];
                for (i, &w) in KERNEL.iter().enumerate() {
                    let sx = (x as isize + (i as isize - 2)).clamp(0, bw as isize - 1) as usize;
                    let p = bright[row + sx];
                    sum[0] += p[0] * w;
                    sum[1] += p[1] * w;
                    sum[2] += p[2] * w;
                }
                temp[row + x] = sum;
            }
        }
        for y in 0..bh {
            for x in 0..bw {
                let mut sum = [0.0f32; 3];
                for (i, &w) in KERNEL.iter().enumerate() {
                    let sy = (y as isize + (i as isize - 2)).clamp(0, bh as isize - 1) as usize;
                    let p = temp[sy * bw + x];
                    sum[0] += p[0] * w;
                    sum[1] += p[1] * w;
                    sum[2] += p[2] * w;
                }
                bright[y * bw + x] = sum;
            }
        }
    }

    let bx_scale = bw as f32 / width as f32;
    let by_scale = bh as f32 / height as f32;
    for y in 0..height {
        let fy = (y as f32 + 0.5) * by_scale - 0.5;
        let y0 = fy.floor().clamp(0.0, (bh - 1) as f32) as usize;
        let y1 = (y0 + 1).min(bh - 1);
        let wy = (fy - fy.floor()).clamp(0.0, 1.0);
        for x in 0..width {
            let fx = (x as f32 + 0.5) * bx_scale - 0.5;
            let x0 = fx.floor().clamp(0.0, (bw - 1) as f32) as usize;
            let x1 = (x0 + 1).min(bw - 1);
            let wx = (fx - fx.floor()).clamp(0.0, 1.0);
            let dst = &mut hdr[y * width + x];
            for k in 0..3 {
                let top = bright[y0 * bw + x0][k] * (1.0 - wx) + bright[y0 * bw + x1][k] * wx;
                let bot = bright[y1 * bw + x0][k] * (1.0 - wx) + bright[y1 * bw + x1][k] * wx;
                dst[k] += (top * (1.0 - wy) + bot * wy) * strength;
            }
        }
    }

    // Horizontal cinema anamorphic glare streak across super-bright highlights.
    if anamorphic && bw >= 16 {
        let streak_gain = strength * 0.20;
        for y in 0..bh {
            let row = y * bw;
            let mut acc = [0.0f32; 3];
            for x in 0..bw {
                let p = bright[row + x];
                for c in 0..3 {
                    acc[c] = acc[c] * 0.86 + p[c] * 0.14;
                }
                temp[row + x] = acc;
            }
            acc = [0.0; 3];
            for x in (0..bw).rev() {
                let p = bright[row + x];
                for c in 0..3 {
                    acc[c] = acc[c] * 0.86 + p[c] * 0.14;
                    temp[row + x][c] = (temp[row + x][c] + acc[c]) * 0.5;
                }
            }
        }
        for y in 0..height {
            let sy = ((y * bh) / height).min(bh - 1);
            let src_row = sy * bw;
            let dst_row = y * width;
            for x in 0..width {
                let sx = ((x * bw) / width).min(bw - 1);
                let s = temp[src_row + sx];
                let d = &mut hdr[dst_row + x];
                // Slight cool sapphire cinema lens tint on horizontal streak.
                d[0] += s[0] * streak_gain * 0.72;
                d[1] += s[1] * streak_gain * 0.92;
                d[2] += s[2] * streak_gain * 1.25;
            }
        }
    }
}

fn postprocess_tonemap_into(hdr: &[[f32; 3]], width: usize, height: usize, s: &Settings, out: &mut Vec<u8>) {
    resize_bounded(out, width * height * 4, 255);
    let inv_w = 1.0 / width.max(1) as f32;
    let inv_h = 1.0 / height.max(1) as f32;
    let ca = s.chromatic_aberration.clamp(0.0, 0.01);
    let grade_exp = (1.0 / s.contrast.clamp(0.75, 1.4)).clamp(0.78, 1.15);
    let mut grade_lut = [0.0f32; 513];
    for (i, slot) in grade_lut.iter_mut().enumerate() {
        *slot = (i as f32 / 512.0).powf(grade_exp);
    }
    let lut_srgb = srgb_lut();
    let sample_ch = |u: f32, v: f32, ch: usize| -> f32 {
        let sx = (u.clamp(0.0, 1.0) * (width - 1) as f32).round() as usize;
        let sy = (v.clamp(0.0, 1.0) * (height - 1) as f32).round() as usize;
        hdr[sy * width + sx][ch]
    };
    let vig_strength = s.vignette.clamp(0.0, 0.8) * 2.1;
    let exposure = s.exposure;
    let saturation = s.saturation;
    for y in 0..height {
        let v = (y as f32 + 0.5) * inv_h;
        let dy = v - 0.5;
        let dy2 = dy * dy;
        for x in 0..width {
            let u = (x as f32 + 0.5) * inv_w;
            let dx = u - 0.5;
            let dist2 = dx * dx + dy2;
            let base = hdr[y * width + x];
            let linear = if ca > 0.0001 {
                let shift = ca * dist2 * 4.0;
                [
                    sample_ch(u + dx * shift, v + dy * shift, 0),
                    base[1],
                    sample_ch(u - dx * shift, v - dy * shift, 2),
                ]
            } else {
                base
            };

            let vig = (1.0 - vig_strength * dist2).clamp(0.32, 1.0);
            let gain = exposure * vig;
            let mut mapped = [0.0f32; 3];
            for c in 0..3 {
                let x_val = (linear[c] * gain).max(0.0);
                let aces = (x_val * (2.51 * x_val + 0.03) / (x_val * (2.43 * x_val + 0.59) + 0.14))
                    .clamp(0.0, 1.0) * 512.0;
                let idx = aces as usize;
                mapped[c] = if idx >= 512 {
                    grade_lut[512]
                } else {
                    let frac = aces - idx as f32;
                    grade_lut[idx] + (grade_lut[idx + 1] - grade_lut[idx]) * frac
                };
            }
            let luma = 0.2126 * mapped[0] + 0.7152 * mapped[1] + 0.0722 * mapped[2];
            // Subtle IGN film dither eliminates 8-bit banding in dark sky gradients.
            let dither = ((52.982_918 * (0.067_110_56 * x as f32 + 0.005_837_15 * y as f32).fract()).fract() - 0.5) * (0.85 / 255.0);
            let offset = (y * width + x) * 4;
            for c in 0..3 {
                let graded = luma + (mapped[c] - luma) * saturation + dither;
                out[offset + c] = encode_srgb_fast(graded, lut_srgb);
            }
            out[offset + 3] = 255;
        }
    }
}

/// Fast integer-luma FXAA edge smoothing pass reusing `dst`.
fn apply_fxaa_into(src: &[u8], width: usize, height: usize, dst: &mut Vec<u8>) {
    dst.resize(src.len(), 255);
    dst.copy_from_slice(src);
    let luma = |x: usize, y: usize| -> i32 {
        let i = (y * width + x) * 4;
        (77 * src[i] as i32 + 150 * src[i + 1] as i32 + 29 * src[i + 2] as i32) >> 8
    };
    for y in 1..height - 1 {
        for x in 1..width - 1 {
            let lm = luma(x, y);
            let ln = luma(x, y - 1);
            let ls = luma(x, y + 1);
            let lw = luma(x - 1, y);
            let le = luma(x + 1, y);
            let l_min = lm.min(ln.min(ls.min(lw.min(le))));
            let l_max = lm.max(ln.max(ls.max(lw.max(le))));
            let range = l_max - l_min;
            if range < 18 {
                continue;
            }
            let horiz = (lw + le - 2 * lm).abs();
            let vert = (ln + ls - 2 * lm).abs();
            let (ox, oy) = if horiz > vert { (0isize, 1isize) } else { (1isize, 0isize) };
            let i0 = (y * width + x) * 4;
            let ia = ((y as isize - oy) as usize * width + (x as isize - ox) as usize) * 4;
            let ib = ((y as isize + oy) as usize * width + (x as isize + ox) as usize) * 4;
            let blend = ((range as f32 / 255.0) * 0.65).clamp(0.12, 0.36);
            let keep = 1.0 - blend;
            for c in 0..3 {
                let neighbor = 0.5 * (src[ia + c] as f32 + src[ib + c] as f32);
                dst[i0 + c] = (src[i0 + c] as f32 * keep + neighbor * blend + 0.5).clamp(0.0, 255.0) as u8;
            }
        }
    }
}

fn push_chunk(png: &mut Vec<u8>, kind: &[u8; 4], data: &[u8]) {
    png.extend_from_slice(&(data.len() as u32).to_be_bytes());
    let start = png.len();
    png.extend_from_slice(kind);
    png.extend_from_slice(data);
    let crc = !crc32_update(0xffff_ffff, &png[start..]);
    png.extend_from_slice(&crc.to_be_bytes());
}

fn crc32_table() -> &'static [u32; 256] {
    static TABLE: OnceLock<[u32; 256]> = OnceLock::new();
    TABLE.get_or_init(|| {
        let mut table = [0u32; 256];
        for n in 0..256u32 {
            let mut c = n;
            for _ in 0..8 {
                c = if c & 1 != 0 {
                    0xedb8_8320 ^ (c >> 1)
                } else {
                    c >> 1
                };
            }
            table[n as usize] = c;
        }
        table
    })
}

fn crc32_update(mut crc: u32, data: &[u8]) -> u32 {
    let table = crc32_table();
    for &byte in data {
        crc = table[((crc ^ byte as u32) & 0xff) as usize] ^ (crc >> 8);
    }
    crc
}

fn adler32_update(a: &mut u32, b: &mut u32, data: &[u8]) {
    for chunk in data.chunks(5552) {
        for &byte in chunk {
            *a += byte as u32;
            *b += *a;
        }
        *a %= 65_521;
        *b %= 65_521;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::mesh;

    fn ground_and_box() -> Scene {
        let mut scene = Scene::new();
        let plane = scene.add_mesh(mesh::plane(12.0));
        let cube = scene.add_mesh(mesh::box_mesh());
        scene.add_instance(
            Instance::new(plane, Vec3::new(0.0, 0.0, 0.0))
                .with_material(Material::new([0.55, 0.58, 0.62]).with_roughness(0.85)),
        );
        scene.add_instance(
            Instance::new(cube, Vec3::new(0.0, 1.0, 0.0))
                .with_material(Material::new([0.90, 0.42, 0.20]).with_roughness(0.25)),
        );
        scene
    }

    fn camera() -> Camera {
        let mut camera = Camera::default();
        camera.yaw = 0.6;
        camera.pitch = 0.45;
        camera.distance = 7.0;
        camera.target = Vec3::new(0.0, 0.6, 0.0);
        camera
    }

    #[test]
    fn renders_a_lit_scene() {
        let scene = ground_and_box();
        let frame = render(&scene, &camera(), Settings {
            width: 96,
            height: 54,
            sampling: 1,
            threads: 1,
            shadows: true,
            exposure: 1.15,
            ambient_occlusion: 0,
            ..Settings::default()
        });
        assert_eq!(frame.width, 96);
        assert_eq!(frame.height, 54);
        assert_eq!(frame.pixels.len(), 96 * 54 * 4);
        assert!(frame.triangles >= 14, "expected ground and box triangles");
        let coverage = frame.coverage(&scene.light, 1.15);
        assert!(coverage > 0.15, "coverage {coverage} too low");
    }

    #[test]
    fn near_geometry_wins_the_depth_test() {
        // Two upright quads, one at z = 3 and one at z = -3, seen from z = +6.
        let upright = [std::f32::consts::FRAC_1_SQRT_2, 0.0, 0.0, std::f32::consts::FRAC_1_SQRT_2];
        let mut scene = Scene::new();
        let quad = scene.add_mesh(mesh::plane(40.0));
        scene.add_instance(
            Instance::new(quad, Vec3::new(0.0, 1.0, -3.0))
                .with_rotation(upright)
                .with_material(Material::new([4.0, 0.02, 0.02])),
        );
        scene.add_instance(
            Instance::new(quad, Vec3::new(0.0, 1.0, 3.0))
                .with_rotation(upright)
                .with_material(Material::new([0.02, 4.0, 0.02])),
        );
        let mut camera = Camera::default();
        camera.yaw = 0.0;
        camera.pitch = 0.0;
        camera.distance = 6.0;
        camera.target = Vec3::new(0.0, 1.0, 0.0);
        let frame = render(&scene, &camera, Settings {
            width: 32,
            height: 32,
            sampling: 1,
            threads: 1,
            shadows: false,
            exposure: 1.0,
            ambient_occlusion: 0,
            reflections: false,
            bloom: 0.0,
            fxaa: false,
            ..Settings::default()
        });
        let centre = frame.pixel(16, 16);
        assert!(
            centre[1] > centre[0],
            "nearer green quad must win the depth test: {centre:?}"
        );
    }

    #[test]
    fn shadows_darken_the_ground_under_the_box() {
        let scene = ground_and_box();
        let mut camera = Camera::default();
        camera.yaw = 0.35;
        camera.pitch = 0.75;
        camera.distance = 9.0;
        camera.target = Vec3::new(0.0, 0.5, 0.0);
        let settings = Settings {
            width: 96,
            height: 96,
            sampling: 1,
            threads: 1,
            shadows: true,
            exposure: 1.0,
            ambient_occlusion: 0,
            reflections: false,
            bloom: 0.0,
            fxaa: false,
            ..Settings::default()
        };
        let shaded = render(&scene, &camera, settings);
        let lit = render(&scene, &camera, Settings {
            shadows: false,
            ..settings
        });

        let total = |frame: &Frame| {
            let mut sum = 0.0_f32;
            for y in 0..frame.height {
                for x in 0..frame.width {
                    sum += frame.luminance(x, y);
                }
            }
            sum
        };
        let shaded_total = total(&shaded);
        let lit_total = total(&lit);
        assert!(
            shaded_total < lit_total,
            "shadow rays must remove light: {shaded_total} vs {lit_total}"
        );

        let mut darkest = 1.0_f32;
        let mut brightest = 0.0_f32;
        for y in 0..shaded.height {
            for x in 0..shaded.width {
                let luminance = shaded.luminance(x, y);
                darkest = darkest.min(luminance);
                brightest = brightest.max(luminance);
            }
        }
        assert!(brightest > darkest + 0.05, "expected contrast in the frame");
    }

    #[test]
    fn worker_bands_are_deterministic() {
        let scene = ground_and_box();
        let settings = Settings {
            width: 64,
            height: 40,
            sampling: 2,
            threads: 1,
            shadows: true,
            exposure: 1.15,
            ambient_occlusion: 4,
            ..Settings::default()
        };
        let single = render(&scene, &camera(), settings);
        let parallel = render(&scene, &camera(), Settings {
            threads: 4,
            ..settings
        });
        assert_eq!(single.pixels, parallel.pixels);
    }

    #[test]
    fn supersampling_resolves_to_the_requested_size() {
        let scene = ground_and_box();
        let frame = render(&scene, &camera(), Settings {
            width: 40,
            height: 24,
            sampling: 3,
            threads: 2,
            shadows: false,
            exposure: 1.0,
            ambient_occlusion: 0,
            ..Settings::default()
        });
        assert_eq!(frame.pixels.len(), 40 * 24 * 4);
    }

    #[test]
    fn shadows_follow_the_silhouette_not_the_bounding_box() {
        let mut scene = Scene::new();
        let ball = scene.add_mesh(mesh::sphere(1.0, 32, 24));
        scene.add_instance(Instance::new(ball, Vec3::new(0.0, 3.0, 0.0)));
        let occluders = Occluders::new(&scene.instances, &scene.meshes);
        let up = Vec3::new(0.0, 1.0, 0.0);
        assert!(occluders.occluded(Vec3::new(0.0, 0.0, 0.0), up, f32::INFINITY));
        // Inside the sphere's bounding box but outside the sphere itself.
        assert!(!occluders.occluded(Vec3::new(0.9, 0.0, 0.9), up, f32::INFINITY));
        // Nothing within reach.
        assert!(!occluders.occluded(Vec3::new(0.0, 0.0, 0.0), up, 1.5));
    }

    #[test]
    fn occluders_respect_scale_and_rotation() {
        let mut scene = Scene::new();
        let cube = scene.add_mesh(mesh::box_mesh());
        let quarter = std::f32::consts::FRAC_1_SQRT_2;
        // A long bar along X, turned a quarter turn to lie along Z.
        scene.add_instance(
            Instance::new(cube, Vec3::new(0.0, 2.0, 0.0))
                .with_scale(Vec3::new(6.0, 0.5, 0.5))
                .with_rotation([0.0, quarter, 0.0, quarter]),
        );
        let occluders = Occluders::new(&scene.instances, &scene.meshes);
        let up = Vec3::new(0.0, 1.0, 0.0);
        assert!(occluders.occluded(Vec3::new(0.0, 0.0, 2.5), up, f32::INFINITY));
        assert!(!occluders.occluded(Vec3::new(2.5, 0.0, 0.0), up, f32::INFINITY));
    }

    #[test]
    fn ambient_occlusion_darkens_contact_areas() {
        let scene = ground_and_box();
        let occluders = Occluders::new(&scene.instances, &scene.meshes);
        let up = Vec3::new(0.0, 1.0, 0.0);
        let near = ambient_visibility(Vec3::new(0.6, 0.0, 0.0), up, &occluders, 16, 0.0);
        let open = ambient_visibility(Vec3::new(5.0, 0.0, 0.0), up, &occluders, 16, 0.0);
        assert!(near < open, "{near} should be darker than {open}");
        assert_eq!(open, 1.0);
    }

    #[test]
    fn metals_tint_highlights_and_stay_lit_by_the_sky() {
        let light = Light::default();
        let up = Vec3::new(0.0, 1.0, 0.0);
        let eye = light.direction.scale(4.0);
        let gold = Material::new([1.0, 0.7, 0.3]).with_metallic(1.0);
        let lit = shade(Vec3::new(0.0, 0.0, 0.0), up, gold, &light, eye, 1.0);
        assert!(lit[0] > lit[2], "a metal reflects in its own colour: {lit:?}");
        let shadowed = shade(Vec3::new(0.0, 0.0, 0.0), up, gold, &light, eye, 0.0);
        assert!(shadowed[0] > 0.05, "a shadowed metal must not be black");
    }

    #[test]
    fn presets_spend_their_ray_budget_where_it_shows() {
        // Captures can afford occlusion; play mode cannot, and says so.
        assert!(Settings::high_quality(64, 36).ambient_occlusion > 0);
        assert_eq!(Settings::realtime(64, 36).ambient_occlusion, 0);
        assert!(Settings::default().ambient_occlusion > 0);
        assert!(Settings::default().shadows);
    }

    #[test]
    fn tone_mapping_is_monotonic() {
        let mut previous = 0u8;
        for step in 0..40 {
            let value = step as f32 * 0.2;
            let mapped = tonemap([value, value, value], 1.0)[0];
            assert!(mapped >= previous, "tonemap must not go backwards");
            previous = mapped;
        }
        assert_eq!(tonemap([0.0, 0.0, 0.0], 1.0)[0], 0);
        assert_eq!(tonemap([100.0, 100.0, 100.0], 1.0)[0], 255);
    }

    #[test]
    fn shaded_surfaces_respond_to_light_direction() {
        let light = Light::default();
        let eye = Vec3::new(0.0, 2.0, 4.0);
        let material = Material::new([0.8, 0.8, 0.8]);
        let facing = shade(
            Vec3::new(0.0, 0.0, 0.0),
            Vec3::new(0.0, 1.0, 0.0),
            material,
            &light,
            eye,
            1.0,
        );
        let away = shade(
            Vec3::new(0.0, 0.0, 0.0),
            Vec3::new(0.0, -1.0, 0.0),
            material,
            &light,
            eye,
            1.0,
        );
        assert!(facing[1] > away[1], "lit side must be brighter");
        let shadowed = shade(
            Vec3::new(0.0, 0.0, 0.0),
            Vec3::new(0.0, 1.0, 0.0),
            material,
            &light,
            eye,
            0.0,
        );
        assert!(shadowed[1] < facing[1], "shadow term must darken");
    }

    #[test]
    fn png_capture_is_well_formed() {
        let frame = Frame {
            width: 2,
            height: 2,
            pixels: vec![255; 2 * 2 * 4],
            triangles: 0,
        };
        let png = frame.to_png().unwrap();
        assert_eq!(&png[..8], &[0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a]);
        assert_eq!(&png[12..16], b"IHDR");
        assert_eq!(u32::from_be_bytes([png[16], png[17], png[18], png[19]]), 2);
        assert_eq!(u32::from_be_bytes([png[20], png[21], png[22], png[23]]), 2);
        let tail = &png[png.len() - 8..];
        assert_eq!(&tail[..4], b"IEND");
        // The IEND chunk is empty, so its CRC is the well-known constant.
        assert_eq!(
            u32::from_be_bytes([tail[4], tail[5], tail[6], tail[7]]),
            0xae42_6082
        );

        let path = std::env::temp_dir().join(format!("neon-render-{}.png", std::process::id()));
        frame.save_png(&path).unwrap();
        let written = std::fs::metadata(&path).unwrap().len();
        assert!(written > 8);
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn near_plane_clipping_keeps_the_visible_part() {
        let behind = (Vec3::new(0.0, 0.0, -1.0), Vec3::new(0.0, 1.0, 0.0), [0.0, 0.0]);
        let ahead = (Vec3::new(0.0, 1.0, 2.0), Vec3::new(0.0, 1.0, 0.0), [1.0, 0.0]);
        let third = (Vec3::new(1.0, 1.0, 2.0), Vec3::new(0.0, 1.0, 0.0), [0.0, 1.0]);
        let clipped = clip_near(&[behind, ahead, third]);
        assert!(clipped.len() >= 3);
        assert!(clipped.iter().all(|(position, _, _)| position.z >= NEAR_PLANE - 1e-6));
    }

    #[test]
    fn quality_and_atmosphere_presets_scale_honestly() {
        let low = Settings::for_preset(QualityPreset::Low, 640, 360);
        let med = Settings::for_preset(QualityPreset::Medium, 640, 360);
        let high = Settings::for_preset(QualityPreset::High, 640, 360);
        let extra = Settings::for_preset(QualityPreset::ExtraHigh, 640, 360);
        assert!(low.render_scale < med.render_scale && med.render_scale < high.render_scale);
        assert!(!low.shadows && high.shadows && extra.shadows);
        assert!(!low.reflections && high.reflections && extra.reflections);
        assert!(extra.sampling > high.sampling);
        assert_eq!(QualityPreset::parse("cinematic"), Some(QualityPreset::ExtraHigh));
        assert_eq!(QualityPreset::parse("med"), Some(QualityPreset::Medium));
        assert_eq!(AtmospherePreset::parse("golden_hour"), Some(AtmospherePreset::GoldenHour));
        assert_ne!(
            Light::atmosphere(AtmospherePreset::GoldenHour),
            Light::atmosphere(AtmospherePreset::Midnight)
        );
    }

    #[test]
    fn bloom_and_reflections_and_fxaa_render_cleanly() {
        let mut scene = ground_and_box();
        let sphere = scene.add_mesh(mesh::sphere(0.6, 20, 14));
        scene.add_instance(
            Instance::new(sphere, Vec3::new(-1.5, 0.9, 0.3))
                .with_material(Material::new([0.95, 0.96, 1.0]).with_metallic(1.0).with_roughness(0.08)),
        );
        scene.add_instance(
            Instance::new(sphere, Vec3::new(1.5, 0.9, 0.3))
                .with_material(Material::new([0.1, 0.95, 1.0]).with_emissive(1.0)),
        );
        let cam = camera();
        let low = render(&scene, &cam, Settings::for_preset(QualityPreset::Low, 128, 72));
        let high = render(&scene, &cam, Settings::for_preset(QualityPreset::High, 128, 72));
        assert_eq!(low.pixels.len(), 128 * 72 * 4);
        assert_eq!(high.pixels.len(), 128 * 72 * 4);
        assert_ne!(low.pixels, high.pixels);
    }

    #[test]
    fn point_lights_clearcoat_and_patterns_shade_cleanly() {
        let mut scene = Scene::new();
        let plane = scene.add_mesh(mesh::plane(12.0));
        scene.add_instance(
            Instance::new(plane, Vec3::new(0.0, 0.0, 0.0))
                .with_material(
                    Material::new([0.16, 0.18, 0.22])
                        .with_roughness(0.35)
                        .with_clearcoat(0.85)
                        .with_pattern(SurfacePattern::GridTile),
                ),
        );
        let cam = camera();
        let settings = Settings::realtime(96, 54);
        let dark = render(&scene, &cam, settings);

        scene.add_point_light(PointLight::new(Vec3::new(0.0, 1.4, 0.0), [0.1, 0.9, 1.0], 14.0, 12.0));
        let lit = render(&scene, &cam, settings);
        assert_ne!(dark.pixels, lit.pixels, "point light must brighten nearby floor");

        for pattern in SurfacePattern::ALL {
            assert_eq!(SurfacePattern::parse(pattern.as_str()), Some(pattern));
            let mut mat = Material::new([0.4, 0.4, 0.45]).with_pattern(pattern);
            let n = apply_surface_pattern(Vec3::new(1.3, 0.2, -0.7), Vec3::new(0.0, 1.0, 0.0), &mut mat);
            assert!(n.length() > 0.9 && n.length() < 1.1);
        }

        // Regression: negative coordinates must wrap with true Euclidean fraction (no mirroring at 0).
        let mut neg_m = Material::new([0.4, 0.4, 0.45]).with_pattern(SurfacePattern::GridTile);
        let neg_n = apply_surface_pattern(Vec3::new(-0.02, 0.0, 1.0), Vec3::new(0.0, 1.0, 0.0), &mut neg_m);
        let mut pos_m = Material::new([0.4, 0.4, 0.45]).with_pattern(SurfacePattern::GridTile);
        let pos_n = apply_surface_pattern(Vec3::new(1.98, 0.0, 1.0), Vec3::new(0.0, 1.0, 0.0), &mut pos_m);
        assert!(neg_n.x < 0.0 && pos_n.x < 0.0, "negative seam normal must match wrapped positive edge: {neg_n:?} vs {pos_n:?}");
    }

    #[test]
    fn render_cache_shrinks_and_clears_scratch_buffers() {
        let scene = ground_and_box();
        let cam = camera();
        let mut cache = RenderCache::new();

        // Large high-res pass expands internal scratch capacity.
        let big = Settings::for_preset(QualityPreset::ExtraHigh, 320, 180);
        let frame_big = render_cached(&scene, &cam, big, &mut cache);
        assert_eq!(frame_big.pixels.len(), 320 * 180 * 4);
        assert!(cache.hdr_full.capacity() >= 320 * 180);

        // Downscaling to a tiny frame must shrink overly large scratch buffers instead of pinning them.
        let small = Settings::for_preset(QualityPreset::Low, 64, 36);
        let frame_small = render_cached(&scene, &cam, small, &mut cache);
        assert_eq!(frame_small.pixels.len(), 64 * 36 * 4);
        assert!(
            cache.hdr_full.capacity() <= 65_536,
            "oversized hdr_full buffer stayed pinned at {}",
            cache.hdr_full.capacity()
        );
        assert_eq!(cache.hdr_down.capacity(), 0);
        assert!(
            cache.hdr_scaled.capacity() <= 65_536,
            "oversized hdr_scaled buffer stayed pinned at {}",
            cache.hdr_scaled.capacity()
        );
        assert_eq!(cache.bloom_bright.capacity(), 0);
        assert_eq!(cache.bloom_temp.capacity(), 0);
        assert_eq!(cache.fxaa_dst.capacity(), 0);

        // Native-scale pass with bloom/SSAA/FXAA off frees hdr_scaled as well.
        let mut native = small;
        native.render_scale = 1.0;
        let _ = render_cached(&scene, &cam, native, &mut cache);
        assert_eq!(cache.hdr_scaled.capacity(), 0);

        // Clearing releases everything back to zero heap capacity.
        cache.clear_all();
        assert_eq!(cache.hdr_full.capacity(), 0);
        assert_eq!(cache.hdr_scaled.capacity(), 0);
        assert_eq!(cache.bloom_bright.capacity(), 0);
        assert_eq!(cache.bloom_temp.capacity(), 0);
        assert_eq!(cache.prepared.capacity(), 0);
        assert_eq!(cache.pixels.capacity(), 0);
    }

    #[test]
    fn streaming_png_round_trips_across_multiple_deflate_blocks() {
        let (width, height) = (200usize, 100usize);
        let mut pixels = vec![0u8; width * height * 4];
        for y in 0..height {
            for x in 0..width {
                let i = (y * width + x) * 4;
                pixels[i] = ((x * 7 + y * 3) & 255) as u8;
                pixels[i + 1] = ((y * 11) & 255) as u8;
                pixels[i + 2] = ((x * 5 ^ y * 13) & 255) as u8;
                pixels[i + 3] = 255;
            }
        }
        let frame = Frame {
            width,
            height,
            pixels: pixels.clone(),
            triangles: 0,
        };
        let encoded = frame.to_png().unwrap();
        let decoder = png::Decoder::new(std::io::Cursor::new(&encoded));
        let mut reader = decoder.read_info().unwrap();
        let mut decoded = vec![0u8; reader.output_buffer_size()];
        let info = reader.next_frame(&mut decoded).unwrap();
        assert_eq!((info.width as usize, info.height as usize), (width, height));
        assert_eq!(&decoded[..info.buffer_size()], &pixels[..]);
    }
}
